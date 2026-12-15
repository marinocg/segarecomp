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


def mutated(fn, label):
    m = copy.deepcopy(inv)
    fn(m)
    with tempfile.TemporaryDirectory() as tmp:
        p = pathlib.Path(tmp) / "inv.json"
        p.write_text(json.dumps(m), encoding="utf-8")
        r = run("check", "--inventory", str(p))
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

m = copy.deepcopy(inv)
for s in m["selectors"]:
    s["status"]["implementation"] = "unsupported"
    s["status"]["validation"] = "not_validated"   # a validation needs an implementation (the inventory now has validated selectors)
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
