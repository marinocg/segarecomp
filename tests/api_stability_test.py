#!/usr/bin/env python3
"""SEG-144-T006: the API drift gate (tools/check_api_stability.py) passes on this tree and fails closed on each defect it exists to catch. Works on a copy; writes nothing in the source tree.

usage: api_stability_test.py <source root>
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parents[1]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
import check_api_stability as gate  # noqa: E402

failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def problems(root, base=None):
    try:
        return gate.run(root, base)
    except gate.GateError as error:
        return [str(error)]


def refused(root, needle, label, base=None):
    found = problems(root, base)
    check(any(needle in p for p in found), "%s (%s)" % (label, found))


check(problems(ROOT) == [], "the repository passes: %s" % problems(ROOT))
data = gate.load(ROOT)
needed = {gate.VERSIONS, gate.POLICY, gate.MATRIX} | {s["path"] for surface in data["lists"] for s in surface["sources"]}
check({"luau-api", "native-abi-2", "native-abi-1", "package-schema-3", "capability-catalogue", "cli", "catalog-entry-fields"} <= {s["id"] for s in data["lists"]}, "every list the policy promises about is logged")

with tempfile.TemporaryDirectory(prefix="api-stability-") as tmp:
    copy = pathlib.Path(tmp) / "tree"
    for relative in needed | {"docs/product/migration-guide-template.md"}:
        (copy / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / relative, copy / relative)

    def git(*args):
        subprocess.run(["git", "-C", str(copy), "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "core.autocrlf=false", "-c", "commit.gpgsign=false", *args], check=True, capture_output=True)

    git("init", "-q")
    git("add", "-A")
    git("commit", "-qm", "base")
    check(problems(copy, "HEAD") == [], "an unchanged copy passes against its own base: %s" % problems(copy, "HEAD"))
    pristine = {relative: (copy / relative).read_bytes() for relative in needed}

    def restore():
        for relative, content in pristine.items():
            (copy / relative).write_bytes(content)

    # every list: one changed line without a note is refused, and names the list
    for surface in data["lists"]:
        source = surface["sources"][0]
        path = copy / source["path"]
        text = path.read_text(encoding="utf-8")
        if "between" in source:
            changed = text.replace(source["between"][0], source["between"][0] + " ", 1)
            changed = changed if changed.count(source["between"][0]) == 1 else None
        elif "lines_containing" in source:
            changed = text.replace(source["lines_containing"], source["lines_containing"] + " changed", 1)
        else:
            changed = text + "\n"
        path.write_text(changed, encoding="utf-8", newline="\n")
        refused(copy, surface["id"] + ": the list changed without a version note", "%s: an unrecorded change is refused" % surface["id"])
        restore()

    api = copy / "docs/product/luau/api.json"
    api.write_text(api.read_text(encoding="utf-8") + "\n", encoding="utf-8", newline="\n")
    for change, migration, needle, label in (("breaking", None, "names an existing migration document", "a breaking change without a migration document"),
                                             ("breaking", "docs/product/no-such-guide.md", "names an existing migration document", "a breaking change naming a missing document"),
                                             ("baseline", None, "'baseline' is the first entry only", "a second baseline")):
        try:
            gate.record(copy, "luau-api", change, "a long enough note for this refused entry", migration)
            check(False, label + " is refused")
        except gate.GateError as error:
            check(needle in str(error), "%s is refused (%s)" % (label, error))
    try:
        gate.record(copy, "luau-api", "additive", "short", None)
        check(False, "an empty note is refused")
    except gate.GateError:
        check(True, "an empty note is refused")
    gate.record(copy, "luau-api", "additive", "added a trailing newline for this test", None)
    check(problems(copy, "HEAD") == [], "the recorded change passes, also against the base: %s" % problems(copy, "HEAD"))
    logged = json.loads((copy / gate.VERSIONS).read_text(encoding="utf-8"))
    luau = next(s for s in logged["lists"] if s["id"] == "luau-api")
    before = next(s for s in json.loads(pristine[gate.VERSIONS])["lists"] if s["id"] == "luau-api")["history"]
    check(luau["history"][:-1] == before and luau["history"][-1]["revision"] == len(before) + 1, "the new entry is the next revision")

    # rewriting the existing entry in place satisfies the digest but not the append-only rule
    restore()
    api.write_text(api.read_text(encoding="utf-8") + "\n", encoding="utf-8", newline="\n")
    forged = json.loads(pristine[gate.VERSIONS])
    target = next(s for s in forged["lists"] if s["id"] == "luau-api")
    target["history"][-1]["sha256"] = gate.digest(copy, target)
    (copy / gate.VERSIONS).write_text(json.dumps(forged), encoding="utf-8")
    check(problems(copy) == [], "without a base a rewritten entry is not detectable (stated in the policy)")
    refused(copy, "luau-api: an earlier log entry was edited or dropped", "a rewritten entry is refused against the base", base="HEAD")
    forged["lists"] = [s for s in forged["lists"] if s["id"] != "luau-api"]
    (copy / gate.VERSIONS).write_text(json.dumps(forged), encoding="utf-8")
    refused(copy, "luau-api: the list was removed", "a removed list is refused against the base", base="HEAD")
    refused(copy, "not a commit", "an unknown base fails closed", base="no-such-ref")
    restore()
    header = copy / "platforms/genesis/sdk/segarecomp_genesis_patch.h"
    header.write_text(header.read_text(encoding="utf-8") + "\n", encoding="utf-8", newline="\n")
    try:
        gate.record(copy, "native-abi-1", "breaking", "a long enough note for this refused entry", "docs/product/migration-guide-template.md")
        check(False, "a deprecated list takes no breaking change")
    except gate.GateError as error:
        check("takes no breaking change" in str(error), "a deprecated list takes no breaking change (%s)" % error)
    restore()
    # the definition is guarded like the text: narrowing what is monitored or moving a tier needs its own entry
    def with_list(name, mutate):
        doc = json.loads(pristine[gate.VERSIONS])
        mutate(next(s for s in doc["lists"] if s["id"] == name))
        (copy / gate.VERSIONS).write_text(json.dumps(doc), encoding="utf-8")

    with_list("luau-api", lambda s: s["sources"].pop())
    refused(copy, "luau-api: the list changed without a version note", "dropping a monitored source is refused", base="HEAD")
    with_list("native-abi-2", lambda s: s["sources"].__setitem__(0, dict(s["sources"][0], lines_containing="#define")))
    refused(copy, "native-abi-2: the list changed without a version note", "narrowing a source selector is refused", base="HEAD")
    with_list("native-abi-1", lambda s: s.__setitem__("tier", "beta"))
    refused(copy, "native-abi-1: the list's tier differs from the tier of its newest log entry", "changing a tier without an entry is refused", base="HEAD")
    # leaving `deprecated` and breaking in one step is refused; the tier change as its own entry is a visible, allowed amendment
    with_list("native-abi-1", lambda s: s.__setitem__("tier", "beta"))
    try:
        gate.record(copy, "native-abi-1", "breaking", "a long enough note for this refused entry", "docs/product/migration-guide-template.md")
        check(False, "leaving deprecated and breaking in one entry is refused")
    except gate.GateError as error:
        check("takes no breaking change" in str(error), "leaving deprecated and breaking in one entry is refused (%s)" % error)
    gate.record(copy, "native-abi-1", "clarification", "tier amendment recorded by this test as its own entry", None)
    check(problems(copy, "HEAD") == [], "a tier change recorded as its own entry passes: %s" % problems(copy, "HEAD"))
    restore()
    # every line of each monitored CLI usage text counts, not only the first line of a multi-line statement
    cli = next(s for s in data["lists"] if s["id"] == "cli")
    monitored = "".join(gate.source_text(ROOT, s) for s in cli["sources"])
    for needle in ("segarecomp mod init", "segarecomp mod verify-bps", "segarecomp mod set variant", "segarecomp patch apply", "segarecomp sega-cd", "mod disc-build", "genesis-rom-startup", "--keep-work"):
        check(needle in monitored, "the CLI list monitors the usage line naming '%s'" % needle)
    mod_command = copy / "apps/segarecomp/mod_command.cpp"
    text = mod_command.read_text(encoding="utf-8")
    check(text.count("segarecomp mod verify-bps") == 1, "one usage line names mod verify-bps")
    mod_command.write_text(text.replace("segarecomp mod verify-bps", "segarecomp mod verify-bps2", 1), encoding="utf-8", newline="\n")
    refused(copy, "cli: the list changed without a version note", "changing a middle line of the mod usage is refused")
    restore()
    matrix = json.loads((copy / gate.MATRIX).read_text(encoding="utf-8"))
    matrix["rows"][0]["level"] = "experimental" if matrix["rows"][0]["level"] != "experimental" else "unsupported"
    (copy / gate.MATRIX).write_text(json.dumps(matrix), encoding="utf-8")
    refused(copy, "support-level table differs", "a support table that disagrees with the matrix is refused")

print("api_stability_test: %s" % ("ok" if not failures else "%d FAILED" % len(failures)))
sys.exit(1 if failures else 0)
