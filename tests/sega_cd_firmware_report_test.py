#!/usr/bin/env python3
"""SEG-154-T001 (ADR 0365): the firmware ABI inventory is valid and the capability report is deterministic and honest.

Checks: the committed inventory passes `check`; `report` is byte-identical across two runs and in both formats; every honesty rule of
tools/sega_cd_firmware_report.py rejects a mutated inventory (implemented without a test, validated without evidence, reference validation
without reference evidence, unsupported without a reason, unknown source / entry / profile, duplicate selector, bad schema); coverage counts
never include unsupported or not-applicable selectors.
usage: sega_cd_firmware_report_test.py <source-root>
"""
import copy
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(sys.argv[1]).resolve()
TOOL = ROOT / "tools" / "sega_cd_firmware_report.py"
INV = ROOT / "platforms" / "sega-cd" / "firmware" / "abi" / "inventory.json"
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def run(*args):
    return subprocess.run([sys.executable, str(TOOL), *args], capture_output=True, text=True, timeout=60)


r = run("check")
check(r.returncode == 0, "committed inventory passes check: " + (r.stdout.strip() or r.stderr.strip()[:300]))
a, b = run("report"), run("report")
check(a.returncode == 0 and a.stdout == b.stdout, "report is deterministic (json)")
m1, m2 = run("report", "--format", "markdown"), run("report", "--format", "markdown")
check(m1.returncode == 0 and m1.stdout == m2.stdout and "# Sega CD native firmware capability report" in m1.stdout, "report is deterministic (markdown)")
rep = json.loads(a.stdout)
inv = json.loads(INV.read_text(encoding="utf-8"))
impl = sum(1 for s in inv["selectors"] if s["status"]["implementation"] == "implemented")
check(rep["selectors"]["implementation"]["implemented"] == impl, "implemented selector count equals the inventory's tested implementations")
check(rep["selectors"]["total"] == len(inv["selectors"]), "every inventoried selector is counted once")
entries = {e["name"] for e in inv["entry_points"]}
for name in ("_CDBIOS", "_CDBOOT", "_BURAM", "_USERCALL0", "_USERCALL1", "_USERCALL2", "_USERCALL3"):
    check(name in entries, f"inventory names {name}")
check(len(inv["selectors"]) >= 60, f"inventory carries the documented selector families ({len(inv['selectors'])} selectors)")


def mutated(fn, label, *options):
    m = copy.deepcopy(inv)
    fn(m)
    with tempfile.TemporaryDirectory() as tmp:
        p = pathlib.Path(tmp) / "inv.json"
        p.write_text(json.dumps(m), encoding="utf-8")
        r = run("check", "--inventory", str(p), *options)
        check(r.returncode == 1 and "error:" in r.stderr, "rejects: " + label)


def first_sel(m):
    return m["selectors"][0]


mutated(lambda m: first_sel(m)["status"].update(implementation="implemented") or first_sel(m).update(tests=[]), "implemented without a test")
mutated(lambda m: first_sel(m)["status"].update(implementation="implemented", validation="synthetic") or first_sel(m).update(tests=["t"], evidence=[]), "validated without evidence")
mutated(lambda m: first_sel(m)["status"].update(implementation="implemented", validation="reference") or first_sel(m).update(tests=["t"], evidence=[{"kind": "synthetic", "ref": "x"}]), "reference validation without reference evidence")
mutated(lambda m: first_sel(m)["status"].update(implementation="not_implemented", validation="synthetic") or first_sel(m).update(evidence=[{"kind": "synthetic", "ref": "x"}]), "validation of an unimplemented selector")
mutated(lambda m: first_sel(m)["status"].update(implementation="unsupported") or first_sel(m).update(reason=""), "unsupported without a reason")
mutated(lambda m: first_sel(m).update(sources=["no-such-source"]), "unknown source")
mutated(lambda m: first_sel(m).update(entry="_NOPE"), "selector of an unknown entry point")
mutated(lambda m: m["selectors"].append(dict(copy.deepcopy(m["selectors"][0]), id="dup")), "duplicate selector")
mutated(lambda m: first_sel(m).update(profiles=["no-such-profile"]), "unknown profile")
mutated(lambda m: m.update(schema="other"), "wrong schema")
mutated(lambda m: m["entry_points"][0].update(address=0x5F22), "numeric address")


def selector(m, sid):
    return next(s for s in m["selectors"] if s["id"] == sid)


# the inventory against the runtime source
mutated(lambda m: m["firmware"].update(implementation_version="0.0.1"), "another implementation version than the runtime's", "--against-runtime")
mutated(lambda m: (m.update(abi_version=2), m["firmware"].update(abi_version=2)), "another ABI version than the runtime's", "--against-runtime")
mutated(lambda m: selector(m, "sel.cdbios_0x0000").update(status={"documentation": "unresolved", "implementation": "implemented", "validation": "synthetic"}, tests=["t"], evidence=[{"kind": "synthetic", "ref": "x"}]),
        "an implemented selector the runtime does not dispatch", "--against-runtime")
mutated(lambda m: selector(m, "sel.cdbios_0x0017").update(status={"documentation": "agreed", "implementation": "not_implemented", "validation": "not_validated"}, tests=[], evidence=[]),
        "a dispatched selector the inventory calls not implemented", "--against-runtime")
mutated(lambda m: next(e for e in m["entry_points"] if e["id"] == "main.bios_load_vdp_regs").update(status={"documentation": "single_source", "implementation": "not_implemented", "validation": "not_validated"}, tests=[], evidence=[]),
        "a library entry the runtime serves and the inventory does not", "--against-runtime")
mutated(lambda m: m["profiles"][1].update(supported=False), "a profile whose support the inventory and the runtime's table disagree on", "--against-runtime")
mutated(lambda m: selector(m, "sel.cdbios_0x0002").update(evidence=[{"kind": "reference", "ref": "x", "cases": ["no such case"]}]), "reference evidence that names no passing case", "--against-runtime")
mutated(lambda m: selector(m, "sel.cdbios_0x0002").update(evidence=[{"kind": "reference", "ref": "x"}]), "reference evidence without a case", "--against-runtime")
# research questions
mutated(lambda m: m["open_questions"].append("a plain sentence"), "a question without a status")
mutated(lambda m: next(q for q in m["open_questions"] if q["status"] == "choice").update(choice=""), "a choice that does not say what the firmware does")
mutated(lambda m: m["open_questions"].append({"id": "x", "question": "?", "status": "resolved"}), "a resolved question without evidence")
mutated(lambda m: m["open_questions"].append({"id": "x", "question": "?", "status": "open", "affects": ["nothing"]}), "a question about an unknown item")
check(rep["selectors"]["independently_validated"] == sum(1 for s in inv["selectors"] if s["status"]["validation"] == "reference"), "only reference evidence counts as independently validated")

m = copy.deepcopy(inv)
for s in m["selectors"]:
    s["status"]["implementation"] = "unsupported"
    s["status"]["validation"] = "not_validated"   # a validation needs an implementation
    s["evidence"] = []
    s["reason"] = "test"
with tempfile.TemporaryDirectory() as tmp:
    p = pathlib.Path(tmp) / "inv.json"
    p.write_text(json.dumps(m), encoding="utf-8")
    r = run("report", "--inventory", str(p))
    rr = json.loads(r.stdout) if r.returncode == 0 else {}
    check(rr.get("selectors", {}).get("implementation", {}).get("implemented") == 0, "unsupported selectors are never counted as implemented")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
