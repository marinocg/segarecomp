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
  - `reference` validation requires evidence whose kind is `reference` (an independent execution of an authorized original firmware);
  - every source key exists, every selector names an inventoried entry point, ids are unique, profiles are declared.

usage:
  sega_cd_firmware_report.py check  [--inventory FILE] [--qualification FILE]
  sega_cd_firmware_report.py report [--inventory FILE] [--qualification FILE] [--format json|markdown] [--out FILE]
"""
import argparse
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_INVENTORY = ROOT / "platforms" / "sega-cd" / "firmware" / "abi" / "inventory.json"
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
        "profiles": [{"id": p["id"], "status": p.get("status")} for p in inv.get("profiles", [])],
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
    for p in r["profiles"]:
        lines.append(f"- `{p['id']}`: {p['status']}")
    if r["qualification"] is not None:
        lines += ["", "## Commercial qualification", "", "| title | original firmware | native firmware |", "| --- | --- | --- |"]
        for t, v in r["qualification"]["titles"].items():
            lines.append(f"| {t} | {v['original']} | {v['native']} |")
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
    args = ap.parse_args(argv)
    try:
        inv = load(args.inventory)
        qpath = args.qualification or (str(DEFAULT_QUALIFICATION) if DEFAULT_QUALIFICATION.exists() and args.inventory == str(DEFAULT_INVENTORY) else None)
        qual = load(qpath) if qpath else None
    except InventoryError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    errors = validate(inv)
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
