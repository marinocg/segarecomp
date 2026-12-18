#!/usr/bin/env python3
"""SEG-154 (ADR 0365): validate the Sega CD firmware ABI inventory and generate the firmware capability report. Stdlib only, deterministic.

The inventory (platforms/sega-cd/firmware/abi/inventory.json) lists every documented firmware entry point, selector and work area with its
sources and three independent statuses:

  documentation   agreed | single_source | disputed | unresolved          (what the public sources establish)
  implementation  not_implemented | implemented | not_applicable | unsupported   (what the native firmware does)
  validation      not_validated | synthetic | bounded | reference          (how the implemented behaviour was checked)

Honesty rules enforced here (a violation is an error, exit 1):
  - `implemented` requires at least one test id in `tests`; a stub or an unconditional success is not `implemented`;
  - `unsupported` and `not_applicable` require a `reason`;
  - a validation other than `not_validated` requires `implemented` and at least one `evidence` entry;
  - `reference` validation requires evidence whose kind is `reference` (an independent execution of an authorized original firmware) and whose `cases` are `equal` or `accepted` in
    reference-results.json, written for the inventory's firmware version;
  - every source key exists, every selector names an inventoried entry point, ids are unique, profiles are declared.

Consistency with the runtime (the default inventory only): the version and ABI of scd_native_abi.h are the inventory's; every `_CDBIOS`, `_CDBOOT` and `_BURAM` selector
and every boot-ROM library entry the runtime source dispatches is `implemented`, and nothing else is; the profiles are those of scd_native_abi.h, all supported, and each one's
`capability` is its row of scd_native_capability.h, the one statement of what is known about a profile.

Outstanding research questions (`open_questions`) are objects {id, question, status, ...}: `open` (nothing is decided; the services concerned stop typed or are not reached),
`choice` (the firmware does something documented where the sources disagree or are silent; `choice` says what, `affects` names the items) or `resolved` (`evidence` says how).
A choice is never counted as validated behaviour.

usage:
  sega_cd_firmware_report.py check  [--inventory FILE] [--qualification FILE]
  sega_cd_firmware_report.py report [--inventory FILE] [--qualification FILE] [--format json|markdown] [--out FILE]
"""
import argparse
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_INVENTORY = ROOT / "platforms" / "sega-cd" / "firmware" / "abi" / "inventory.json"
REFERENCE_RESULTS = ROOT / "platforms" / "sega-cd" / "firmware" / "abi" / "reference-results.json"
DEFAULT_QUALIFICATION = ROOT / "platforms" / "sega-cd" / "firmware" / "abi" / "qualification.json"
SCHEMA = "segarecomp.sega-cd.firmware-abi.v1"
QUAL_SCHEMA = "segarecomp.sega-cd.firmware-qualification.v1"

DOC = ("agreed", "single_source", "disputed", "unresolved")
IMPL = ("not_implemented", "implemented", "not_applicable", "unsupported")
VAL = ("not_validated", "synthetic", "bounded", "reference")
CPUS = ("main", "sub")
ENTRY_KINDS = ("jump_table_slot", "vector_slot", "rom_routine", "work_area", "status_structure", "header_field", "hardware_convention")
EVIDENCE_KINDS = ("synthetic", "reference", "commercial", "specification")
QUAL_STATES = ("not_available", "not_attempted", "boot_failure", "title", "menu", "gameplay", "bounded_gameplay", "qualified")


class InventoryError(Exception):
    pass


def _status(item, where, errors):
    st = item.get("status")
    if not isinstance(st, dict):
        errors.append(f"{where}: missing status object")
        return
    doc, impl, val = st.get("documentation"), st.get("implementation"), st.get("validation")
    if doc not in DOC:
        errors.append(f"{where}: documentation status {doc!r} not in {DOC}")
    if impl not in IMPL:
        errors.append(f"{where}: implementation status {impl!r} not in {IMPL}")
    if val not in VAL:
        errors.append(f"{where}: validation status {val!r} not in {VAL}")
    tests = item.get("tests", [])
    evidence = item.get("evidence", [])
    if not isinstance(tests, list) or not isinstance(evidence, list):
        errors.append(f"{where}: tests and evidence must be lists")
        return
    if impl == "implemented" and not tests:
        errors.append(f"{where}: implemented without a test id (a stub is not an implementation)")
    if impl in ("unsupported", "not_applicable") and not str(item.get("reason", "")).strip():
        errors.append(f"{where}: {impl} without a reason")
    if val != "not_validated":
        if impl != "implemented":
            errors.append(f"{where}: validation {val} on a service that is not implemented")
        if not evidence:
            errors.append(f"{where}: validation {val} without evidence")
    for e in evidence:
        if not isinstance(e, dict) or e.get("kind") not in EVIDENCE_KINDS or not str(e.get("ref", "")).strip():
            errors.append(f"{where}: evidence entries need kind in {EVIDENCE_KINDS} and a ref")
    if val == "reference" and not any(isinstance(e, dict) and e.get("kind") == "reference" for e in evidence):
        errors.append(f"{where}: reference validation without reference evidence")


def validate(inv):
    errors = []
    if inv.get("schema") != SCHEMA:
        errors.append(f"schema must be {SCHEMA}")
    sources = {s.get("key") for s in inv.get("sources", [])}
    if None in sources or len(sources) != len(inv.get("sources", [])):
        errors.append("sources: every source needs a unique key")
    profiles = {p.get("id") for p in inv.get("profiles", [])}
    if not profiles:
        errors.append("profiles: at least one firmware profile must be declared")
    seen = set()

    def common(item, where):
        iid = item.get("id")
        if not iid or iid in seen:
            errors.append(f"{where}: missing or duplicate id {iid!r}")
        seen.add(iid)
        if item.get("cpu") not in CPUS:
            errors.append(f"{where}: cpu must be one of {CPUS}")
        srcs = item.get("sources", [])
        if not srcs and item.get("status", {}).get("documentation") != "unresolved":
            errors.append(f"{where}: no source (only an unresolved item may have none)")
        for s in srcs:
            if s not in sources:
                errors.append(f"{where}: unknown source {s!r}")
        for p in item.get("profiles", []):
            if p not in profiles:
                errors.append(f"{where}: unknown profile {p!r}")
        _status(item, where, errors)

    entries = {}
    for i, e in enumerate(inv.get("entry_points", [])):
        where = f"entry_points[{i}] {e.get('id')}"
        common(e, where)
        if e.get("kind") not in ENTRY_KINDS:
            errors.append(f"{where}: kind {e.get('kind')!r} not in {ENTRY_KINDS}")
        addr = e.get("address")
        if addr is not None and not (isinstance(addr, str) and addr.startswith("0x")):
            errors.append(f"{where}: address must be a 0x-prefixed string or null")
        entries[e.get("name")] = e
    for i, s in enumerate(inv.get("selectors", [])):
        where = f"selectors[{i}] {s.get('id')}"
        common(s, where)
        if s.get("entry") not in entries:
            errors.append(f"{where}: entry {s.get('entry')!r} is not an inventoried entry point")
        if not (isinstance(s.get("selector"), str) and s["selector"].startswith("0x")):
            errors.append(f"{where}: selector must be a 0x-prefixed string")
    keyed = {}
    for s in inv.get("selectors", []):
        k = (s.get("entry"), s.get("selector"))
        if k in keyed:
            errors.append(f"selectors: duplicate selector {k} ({keyed[k]} and {s.get('id')})")
        keyed[k] = s.get("id")
    for i, w in enumerate(inv.get("work_areas", [])):
        common(w, f"work_areas[{i}] {w.get('id')}")
    for i, u in enumerate(inv.get("undocumented", [])):
        where = f"undocumented[{i}] {u.get('id')}"
        common(u, where)
        if not u.get("observed_in"):
            errors.append(f"{where}: an undocumented interface needs the class of software it was observed in")
    return errors


def validate_qualification(q, profiles):
    errors = []
    if q.get("schema") != QUAL_SCHEMA:
        errors.append(f"qualification schema must be {QUAL_SCHEMA}")
    for i, g in enumerate(q.get("titles", [])):
        where = f"titles[{i}] {g.get('title')}"
        for mode in ("original", "native"):
            st = g.get(mode, {}).get("state")
            if st not in QUAL_STATES:
                errors.append(f"{where}: {mode}.state {st!r} not in {QUAL_STATES}")
        if g.get("native", {}).get("state") == "qualified" and g.get("original", {}).get("state") not in ("qualified",):
            errors.append(f"{where}: native cannot be qualified without an authentic baseline at the same depth")
        if g.get("profile") is not None and g.get("profile") not in profiles:
            errors.append(f"{where}: unknown profile {g.get('profile')!r}")
    return errors


RUNTIME = ROOT / "platforms" / "sega-cd" / "runtime"


def _function_body(source, name):
    at = source.index(f"static int {name}(ScdNativeCtx *x")
    return source[at:source.index("\n}\n", at)]


def runtime_facts():
    """What the runtime source implements, read from its dispatchers: version, ABI, selectors by entry, library addresses, profiles."""
    abi = (RUNTIME / "scd_native_abi.h").read_text(encoding="utf-8")
    src = (RUNTIME / "scd_native.c").read_text(encoding="utf-8")
    number = lambda name: int(re.search(rf"#define {name} (\d+)", abi).group(1))
    selectors = {}
    for entry, function in (("_CDBIOS", "scd_native_cdbios"), ("_CDBOOT", "scd_native_cdboot")):
        body = _function_body(src, function) if f"static int {function}(ScdNativeCtx *x" in src else ""
        selectors[entry] = {int(v, 16) for v in re.findall(r"case 0x([0-9A-Fa-f]{4})U:", body)}
    brm = re.search(r"enum \{ SCD_BRM_INIT = 0,([^}]*)\}", src).group(1)
    selectors["_BURAM"] = set(range(1 + len([x for x in brm.split(",") if x.strip()])))
    named = {k: int(v, 16) for k, v in re.findall(r"(LIB_[A-Z0-9_]+) = 0x([0-9A-Fa-f]+)", src)}
    library = {named[n] for n in re.findall(r"case (LIB_[A-Z0-9_]+):", _function_body(src, "lib_work")) if n in named}
    library |= {named[n] for n in re.findall(r"x->pc == (LIB_[A-Z0-9_]+)", src)}   # served outside lib_work
    library.add(int(re.search(r"#define SCD_NATIVE_MAIN_SEGA_LOGO 0x([0-9A-Fa-f]+)U", abi).group(1), 16))
    profiles = {i: True for i in re.findall(r'\{"([a-z0-9-]+)", SCD_NATIVE_REGION_\w+, ', abi)}   # the one table (ADR 0371): what it lists is implemented
    header = (RUNTIME / "scd_native_capability.h").read_text(encoding="utf-8")
    areas = {int(v, 16): n.lower() for n, v in re.findall(r"#define SCD_NATIVE_AREA_(\w+) 0x([0-9A-Fa-f]+)U", header)}
    named_areas = lambda mask: [name for bit, name in sorted(areas.items()) if mask & bit]
    capability = {}
    for profile, synthetic, reference, not_comparable, titles, deviations in re.findall(r'\{"([a-z0-9-]+)", (\d)U, 0x([0-9A-Fa-f]+)U, 0x([0-9A-Fa-f]+)U, (\d+)U, "((?:[^"\\]|\\.)*)"\}', header):
        capability[profile] = {"implemented": profile in profiles, "synthetic_validated": synthetic == "1", "reference_validated": named_areas(int(reference, 16)),
                               "not_comparable": named_areas(int(not_comparable, 16)), "commercially_qualified_titles": int(titles), "known_deviations": deviations}
    return {"capability": capability, "version": ".".join(str(number(f"SCD_NATIVE_VERSION_{p}")) for p in ("MAJOR", "MINOR", "PATCH")), "abi": int(re.search(r"#define SCD_NATIVE_ABI_VERSION (\d+)U", abi).group(1)),
            "selectors": selectors, "library": library, "profiles": profiles}


def validate_runtime(inv, facts):
    errors = []
    fw = inv.get("firmware", {})
    if fw.get("implementation_version") != facts["version"]:
        errors.append(f"firmware: implementation_version {fw.get('implementation_version')!r} is not the runtime's {facts['version']!r} (scd_native_abi.h)")
    if fw.get("abi_version") != facts["abi"] or inv.get("abi_version") != facts["abi"]:
        errors.append(f"firmware: abi_version is not the runtime's {facts['abi']}")
    listed = {}
    unsupported = {(s["entry"], int(s["selector"], 16)) for s in inv.get("selectors", []) if s["status"]["implementation"] == "unsupported"}   # answered, and said to be unsupported with its reason
    for s in inv.get("selectors", []):
        if s["status"]["implementation"] == "implemented":
            listed.setdefault(s["entry"], set()).add(int(s["selector"], 16))
    for entry, runtime in facts["selectors"].items():
        for v in sorted(v for v in runtime - listed.get(entry, set()) if (entry, v) not in unsupported):
            errors.append(f"{entry} {v:#06x}: the runtime dispatches it, the inventory does not say implemented")
        for v in sorted(listed.get(entry, set()) - runtime):
            errors.append(f"{entry} {v:#06x}: the inventory says implemented, the runtime does not dispatch it")
    inventory = {int(e["address"], 16) for e in inv.get("entry_points", []) if e["cpu"] == "main" and e.get("address") and e["status"]["implementation"] == "implemented" and 0x280 <= int(e["address"], 16) < 0x3A4}
    for v in sorted(facts["library"] ^ inventory):
        errors.append(f"boot-ROM library {v:#05x}: {'implemented in the runtime only' if v in facts['library'] else 'implemented in the inventory only'}")
    if set(facts["capability"]) != set(facts["profiles"]):
        errors.append("profiles: scd_native_capability.h does not have exactly one row per profile")
    for p in inv.get("profiles", []):
        row = facts["capability"].get(p.get("id"))
        if row is not None and p.get("capability") != row:
            errors.append(f"profiles: {p.get('id')}: capability is not scd_native_capability.h's {json.dumps(row)}")
        if row is not None and set(row["reference_validated"]) & set(row["not_comparable"]):
            errors.append(f"profiles: {p.get('id')}: an area is both reference-validated and not comparable")
    supported = {p["id"]: bool(p.get("supported")) for p in inv.get("profiles", [])}
    if supported != facts["profiles"]:
        errors.append(f"profiles: the inventory's {supported} are not scd_native_abi.h's {facts['profiles']}")
    return errors


QUESTION_STATES = ("open", "choice", "resolved")


def validate_reference(inv, path=None):
    """Every item validated by `reference` names cases that the committed results have as `equal` or `accepted`, for the firmware version of the inventory."""
    path = path or REFERENCE_RESULTS
    items = [(i["id"] if "id" in i else f"{i['entry']} {i['selector']}", i) for group in ("entry_points", "selectors", "work_areas") for i in inv.get(group, []) if i["status"]["validation"] == "reference"]
    if not items:
        return []
    if not path.exists():
        return [f"reference validation without {path.name}"]
    results, errors = json.loads(path.read_text(encoding="utf-8")), []
    if results.get("firmware_version") != inv["firmware"]["implementation_version"]:
        errors.append(f"{path.name} is for firmware {results.get('firmware_version')}, the inventory for {inv['firmware']['implementation_version']}: run the reference checks again")
    verdicts = {}
    for name, section in sorted(results.get("sections", {}).items()):   # one section per original BIOS: a case passes only when it passes in every section that has it
        for c, v in sorted(section["cases"].items()):
            if v not in ("equal", "accepted"):
                errors.append(f"{path.name}: {name}: case {c} is {v}")
            if verdicts.get(c) in (None, "equal", "accepted"):
                verdicts[c] = v
    for name, item in items:
        cases = [c for e in item["evidence"] if e["kind"] == "reference" for c in e.get("cases", [])]
        missing = [c for c in cases if verdicts.get(c) not in ("equal", "accepted")]
        if not cases or missing:
            errors.append(f"{name}: reference evidence without a passing case {missing}")
    return errors


def validate_questions(inv):
    errors, ids = [], {x["id"] for k in ("entry_points", "selectors", "work_areas") for x in inv.get(k, [])}
    seen = set()
    for i, q in enumerate(inv.get("open_questions", [])):
        where = f"open_questions[{i}] {q.get('id') if isinstance(q, dict) else q!r}"
        if not isinstance(q, dict) or not q.get("id") or q["id"] in seen or not str(q.get("question", "")).strip() or q.get("status") not in QUESTION_STATES:
            errors.append(f"{where}: needs a unique id, a question and a status in {QUESTION_STATES}")
            continue
        seen.add(q["id"])
        if q["status"] == "choice" and not str(q.get("choice", "")).strip():
            errors.append(f"{where}: a choice says what the firmware does")
        if q["status"] == "resolved" and not str(q.get("evidence", "")).strip():
            errors.append(f"{where}: a resolved question says by what evidence")
        for a in q.get("affects", []):
            if a not in ids:
                errors.append(f"{where}: affects unknown item {a!r}")
    return errors


def _count(items, key, value):
    return sum(1 for x in items if x.get("status", {}).get(key) == value)


def report(inv, qual):
    entries = [e for e in inv.get("entry_points", []) if e.get("kind") in ("jump_table_slot", "vector_slot", "rom_routine")]
    sels = inv.get("selectors", [])
    def block(items):
        return {
            "total": len(items),
            "documentation": {d: _count(items, "documentation", d) for d in DOC},
            "implementation": {d: _count(items, "implementation", d) for d in IMPL},
            "validation": {d: _count(items, "validation", d) for d in VAL},
            "independently_validated": _count(items, "validation", "reference"),
            "partially_validated": _count(items, "validation", "synthetic") + _count(items, "validation", "bounded"),
        }
    per_entry = {}
    for s in sels:
        b = per_entry.setdefault(s["entry"], {"total": 0, "implemented": 0, "reference_validated": 0, "unsupported": 0, "not_applicable": 0})
        b["total"] += 1
        st = s["status"]
        b["implemented"] += st["implementation"] == "implemented"
        b["reference_validated"] += st["validation"] == "reference"
        b["unsupported"] += st["implementation"] == "unsupported"
        b["not_applicable"] += st["implementation"] == "not_applicable"
    hw = sorted(s["id"] for s in sels if s.get("hardware_dependent"))
    out = {
        "schema": "segarecomp.sega-cd.firmware-capability-report.v1",
        "firmware": inv.get("firmware", {}),
        "entry_points": block(entries),
        "selectors": block(sels),
        "selectors_by_entry": dict(sorted(per_entry.items())),
        "work_areas": block(inv.get("work_areas", [])),
        "hardware_dependent_selectors": hw,
        "undocumented_interfaces": {"observed": len(inv.get("undocumented", [])), "implemented": _count(inv.get("undocumented", []), "implementation", "implemented")},
        "profiles": [{"id": p["id"], "supported": bool(p.get("supported")), "status": p.get("status"), "capability": p.get("capability")} for p in inv.get("profiles", [])],
        "open_questions": {s: [q["id"] for q in inv.get("open_questions", []) if q.get("status") == s] for s in QUESTION_STATES},
        "qualification": None,
        "blockers": list(inv.get("blockers", [])),
        "coverage_note": "Coverage counts only `implemented` items backed by tests; stubs, unconditional successes, unsupported and not-applicable selectors are never counted as implemented. ABI coverage is measured separately from game compatibility.",
    }
    if qual is not None:
        states = {}
        for g in qual.get("titles", []):
            states[g["title"]] = {"original": g["original"]["state"], "native": g["native"]["state"]}
        out["qualification"] = {"titles": dict(sorted(states.items())), "native_qualified": sum(1 for v in states.values() if v["native"] == "qualified")}
    return out


def markdown(r):
    lines = ["# Sega CD native firmware capability report", "", f"Firmware: `{json.dumps(r['firmware'], sort_keys=True)}`", ""]
    for name in ("entry_points", "selectors", "work_areas"):
        b = r[name]
        lines.append(f"## {name.replace('_', ' ').capitalize()}: {b['total']} documented")
        lines.append("")
        lines.append("| | " + " | ".join(IMPL) + " |")
        lines.append("| --- |" + " --- |" * len(IMPL))
        lines.append("| implementation | " + " | ".join(str(b["implementation"][k]) for k in IMPL) + " |")
        lines.append("")
        lines.append(f"Documentation: {', '.join(f'{k} {v}' for k, v in b['documentation'].items())}. Validation: {', '.join(f'{k} {v}' for k, v in b['validation'].items())}.")
        lines.append("")
    lines.append("## Selectors by entry point")
    lines.append("")
    lines.append("| entry | total | implemented | reference-validated | unsupported | not applicable |")
    lines.append("| --- | --- | --- | --- | --- | --- |")
    for k, v in r["selectors_by_entry"].items():
        lines.append(f"| {k} | {v['total']} | {v['implemented']} | {v['reference_validated']} | {v['unsupported']} | {v['not_applicable']} |")
    lines += ["", f"Hardware-dependent selectors: {len(r['hardware_dependent_selectors'])}. Observed undocumented interfaces: {r['undocumented_interfaces']['observed']} "
              f"({r['undocumented_interfaces']['implemented']} implemented).", "", "## Profiles", ""]
    lines.append("| profile | implemented | synthetic-validated | reference-validated | not comparable | commercially qualified | known deviations |")
    lines.append("| --- | --- | --- | --- | --- | --- | --- |")
    for p in r["profiles"]:
        c = p["capability"] or {}
        lines.append(f"| `{p['id']}` | {'yes' if c.get('implemented') else 'no'} | {'yes' if c.get('synthetic_validated') else 'no'} | {', '.join(c.get('reference_validated', [])) or 'nothing'} "
                     f"| {', '.join(c.get('not_comparable', [])) or '-'} | {c.get('commercially_qualified_titles', 0)} titles | {c.get('known_deviations') or 'none recorded'} |")
    if r["qualification"] is not None:
        lines += ["", "## Commercial qualification", "", "| title | original firmware | native firmware |", "| --- | --- | --- |"]
        for t, v in r["qualification"]["titles"].items():
            lines.append(f"| {t} | {v['original']} | {v['native']} |")
    lines += ["", "## Research questions", ""] + [f"- {s}: {', '.join(v) or 'none'}" for s, v in r["open_questions"].items()]
    lines += ["", "## Outstanding blockers", ""] + [f"- {b}" for b in r["blockers"]] + ["", r["coverage_note"], ""]
    return "\n".join(lines)


def load(path):
    try:
        return json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise InventoryError(f"{path}: {exc}") from exc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("check", "report"))
    ap.add_argument("--inventory", default=str(DEFAULT_INVENTORY))
    ap.add_argument("--qualification", default=None)
    ap.add_argument("--format", choices=("json", "markdown"), default="json")
    ap.add_argument("--out")
    ap.add_argument("--against-runtime", action="store_true", help="also compare a given --inventory with the runtime source (always done for the default inventory)")
    args = ap.parse_args(argv)
    try:
        inv = load(args.inventory)
        qpath = args.qualification or (str(DEFAULT_QUALIFICATION) if DEFAULT_QUALIFICATION.exists() and args.inventory == str(DEFAULT_INVENTORY) else None)
        qual = load(qpath) if qpath else None
    except InventoryError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    errors = validate(inv) + validate_questions(inv)
    if (args.against_runtime or args.inventory == str(DEFAULT_INVENTORY)) and not errors:
        errors += validate_runtime(inv, runtime_facts()) + validate_reference(inv)
    if qual is not None:
        errors += validate_qualification(qual, {p.get("id") for p in inv.get("profiles", [])})
    if errors:
        for e in errors:
            print(f"error: {e}", file=sys.stderr)
        return 1
    if args.command == "check":
        print(f"ok: {len(inv.get('entry_points', []))} entry points, {len(inv.get('selectors', []))} selectors, {len(inv.get('work_areas', []))} work areas")
        return 0
    r = report(inv, qual)
    text = json.dumps(r, indent=2, sort_keys=True) + "\n" if args.format == "json" else markdown(r)
    if args.out:
        pathlib.Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
