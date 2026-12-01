#!/usr/bin/env python3
"""SEG-144-T006: the API drift gate of the SDK stability policy (docs/product/sdk-stability.md).

docs/product/sdk-api-versions.json names every public list the policy makes promises about (the Luau API, the native headers, the schema 3 manifest, the capability catalogue, the CLI usage
and the catalog entry fields) and keeps, per list, an append-only log of {revision, sha256, change, note}. The gate fails when:

  1. a list's current definition (its tier and source selectors) or text differs from the sha256 of its newest log entry (a change without a version note: narrowing what is monitored, or moving a list
     to another tier, is a policy amendment and needs an entry like any other change);
  2. a log entry is malformed (revisions 1..n, the tier it was recorded under, a known change class, a real note; `breaking` needs an existing migration document and is refused when the list is,
     or was just before, frozen or deprecated; the list's tier is its newest entry's tier);
  3. with --base <git ref>: a list was removed, or an entry that exists at <ref> was edited or dropped (a note rewritten in place instead of added);
  4. the support-level table of the policy differs from docs/product/mod-support-matrix.json.

It checks that a change was NOTED. It cannot check that the note is true, that the declared change class is right, or any release window: those stay review rules.

Record a change:  python3 tools/check_api_stability.py --record <list> --change <class> --note "<what changed and what a user must do>" [--migration <document>]
Public files only; no network.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import subprocess
import sys

VERSIONS = "docs/product/sdk-api-versions.json"
POLICY = "docs/product/sdk-stability.md"
MATRIX = "docs/product/mod-support-matrix.json"
TIERS = ("frozen", "stable-additive", "beta", "deprecated")
CHANGES = ("baseline", "additive", "clarification", "deprecation", "breaking")
MIN_NOTE = 20
BEGIN, END = "<!-- support:begin -->", "<!-- support:end -->"


class GateError(Exception):
    pass


def source_text(root: pathlib.Path, source: dict) -> str:
    path = root / source["path"]
    if not path.is_file():
        raise GateError(f"{source['path']}: listed source is missing")
    text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    if "between" in source:
        start, end = source["between"]
        first = text.find(start)
        last = text.find(end, first + len(start)) if first >= 0 else -1
        if first < 0 or last < 0 or text.count(start) != 1:
            raise GateError(f"{source['path']}: the markers {source['between']!r} do not select one block")
        return text[first:last]
    if "lines_containing" in source:
        lines = [line for line in text.split("\n") if source["lines_containing"] in line]
        if not lines:
            raise GateError(f"{source['path']}: no line contains {source['lines_containing']!r}")
        return "\n".join(lines) + "\n"
    return text


def digest(root: pathlib.Path, surface: dict) -> str:
    h = hashlib.sha256()
    # the definition first: the tier and the selectors are part of what a log entry attests (SEG-144-T006)
    h.update(json.dumps({"tier": surface.get("tier"), "sources": surface["sources"]}, sort_keys=True, separators=(",", ":")).encode() + b"\0")
    for source in surface["sources"]:
        h.update(source["path"].encode() + b"\n" + source_text(root, source).encode() + b"\0")
    return h.hexdigest()


def load(root: pathlib.Path) -> dict:
    try:
        data = json.loads((root / VERSIONS).read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise GateError(f"{VERSIONS}: {error}") from None
    if data.get("schema") != "segarecomp-sdk-api-versions" or data.get("schema_version") != 1 or not data.get("lists"):
        raise GateError(f"{VERSIONS}: unknown schema or no list")
    ids = [s.get("id") for s in data["lists"]]
    if len(set(ids)) != len(ids):
        raise GateError(f"{VERSIONS}: a list id is repeated")
    return data


def check_log(root: pathlib.Path, surface: dict) -> list[str]:
    problems = []
    name = surface["id"]
    if surface.get("tier") not in TIERS:
        problems.append(f"{name}: tier must be one of {TIERS}")
    history = surface.get("history") or []
    if not history:
        return problems + [f"{name}: no log entry"]
    for number, entry in enumerate(history, 1):
        where = f"{name} revision {number}"
        if entry.get("revision") != number:
            problems.append(f"{where}: revisions count 1, 2, 3 ... without gaps")
        change = entry.get("change")
        tier = entry.get("tier")
        if tier not in TIERS:
            problems.append(f"{where}: the entry records the tier it was made under, one of {TIERS}")
        if change not in CHANGES or (change == "baseline") != (number == 1):
            problems.append(f"{where}: change must be one of {CHANGES[1:]} ('baseline' is the first entry only)")
        if len(str(entry.get("note", "")).strip()) < MIN_NOTE:
            problems.append(f"{where}: the note must say what changed and what a user must do")
        if change == "breaking":
            # the tier before the entry counts too: leaving `frozen` or `deprecated` in the same step as breaking would defeat the rule
            closed = [t for t in (history[number - 2].get("tier") if number > 1 else None, tier) if t in ("frozen", "deprecated")]
            if closed:
                problems.append(f"{where}: a {closed[0]} list takes no breaking change; changing that rule needs a new decision and its own earlier entry under the new tier")
            migration = entry.get("migration")
            if not migration or not (root / migration).is_file():
                problems.append(f"{where}: a breaking change names an existing migration document")
    if history[-1].get("tier") != surface.get("tier"):
        problems.append(f"{name}: the list's tier differs from the tier of its newest log entry; record the tier change as its own entry")
    return problems


def support_table(root: pathlib.Path) -> str:
    matrix = json.loads((root / MATRIX).read_text(encoding="utf-8"))
    platforms = [(p["id"], p["name"]) for p in matrix["platforms"]]
    levels = {(r["platform"], r["capability"]): r["level"] for r in matrix["rows"]}
    out = ["| Capability | " + " | ".join(name for _, name in platforms) + " |", "| --- |" + " --- |" * len(platforms)]
    for capability in matrix["capabilities"]:
        out.append("| " + capability["name"] + " | " + " | ".join(levels[(pid, capability["id"])] for pid, _ in platforms) + " |")
    return "\n".join(out) + "\n"


def check_policy(root: pathlib.Path, data: dict) -> list[str]:
    text = (root / POLICY).read_text(encoding="utf-8").replace("\r\n", "\n")
    problems = [f"{POLICY}: does not name the list `{s['id']}`" for s in data["lists"] if f"`{s['id']}`" not in text]
    if text.count(BEGIN) != 1 or text.count(END) != 1 or text.split(BEGIN, 1)[1].split(END, 1)[0].strip() != support_table(root).strip():
        problems.append(f"{POLICY}: the support-level table differs from {MATRIX} (python3 tools/check_api_stability.py --render-support prints it)")
    return problems


def base_data(root: pathlib.Path, ref: str) -> dict | None:
    resolved = subprocess.run(["git", "-C", str(root), "rev-parse", "--verify", "--quiet", ref + "^{commit}"], capture_output=True, text=True)
    if resolved.returncode != 0:
        raise GateError(f"--base {ref}: not a commit of this repository")
    shown = subprocess.run(["git", "-C", str(root), "show", f"{ref}:{VERSIONS}"], capture_output=True, text=True, encoding="utf-8")
    return json.loads(shown.stdout) if shown.returncode == 0 else None   # the log did not exist yet at <ref>


def check_append_only(data: dict, old: dict) -> list[str]:
    problems = []
    current = {s["id"]: s for s in data["lists"]}
    for before in old["lists"]:
        now = current.get(before["id"])
        if now is None:
            problems.append(f"{before['id']}: the list was removed from the log")
        elif now.get("history", [])[: len(before["history"])] != before["history"]:
            problems.append(f"{before['id']}: an earlier log entry was edited or dropped; add a new entry instead")
    return problems


def run(root: pathlib.Path, base: str | None = None) -> list[str]:
    data = load(root)
    problems: list[str] = []
    for surface in data["lists"]:
        log = check_log(root, surface)
        problems += log
        if not log and surface["history"][-1].get("sha256") != digest(root, surface):
            problems.append(f"{surface['id']}: the list changed without a version note (its text, its source selectors or its tier). Record it: python3 tools/check_api_stability.py --record {surface['id']} --change <class> --note \"...\" "
                            f"(sources: {', '.join(s['path'] for s in surface['sources'])})")
    problems += check_policy(root, data)
    if base is not None:
        old = base_data(root, base)
        if old is not None:
            problems += check_append_only(data, old)
    return problems


def record(root: pathlib.Path, name: str, change: str, note: str, migration: str | None) -> None:
    data = load(root)
    matches = [s for s in data["lists"] if s["id"] == name]
    if not matches:
        raise GateError(f"unknown list {name}")
    surface = matches[0]
    current = digest(root, surface)
    history = surface.setdefault("history", [])
    if history and history[-1]["sha256"] == current:
        raise GateError(f"{name}: unchanged since revision {history[-1]['revision']}")
    entry = {"revision": len(history) + 1, "tier": surface.get("tier"), "sha256": current, "change": change, "note": note}
    if migration:
        entry["migration"] = migration
    history.append(entry)
    problems = check_log(root, surface)
    if problems:
        raise GateError("; ".join(problems))
    (root / VERSIONS).write_text(json.dumps(data, indent=1) + "\n", encoding="utf-8", newline="\n")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--base", help="git ref whose log entries must be unchanged here (append-only)")
    parser.add_argument("--record", metavar="LIST")
    parser.add_argument("--change", choices=CHANGES)
    parser.add_argument("--note")
    parser.add_argument("--migration")
    parser.add_argument("--render-support", action="store_true")
    args = parser.parse_args(argv)
    try:
        if args.render_support:
            print(support_table(args.root), end="")
            return 0
        if args.record:
            if not args.change or not args.note:
                parser.error("--record needs --change and --note")
            record(args.root, args.record, args.change, args.note, args.migration)
            print(f"recorded {args.record}")
            return 0
        problems = run(args.root, args.base)
    except GateError as error:
        problems = [str(error)]
    for problem in problems:
        print(f"api stability: {problem}", file=sys.stderr)
    if not problems:
        print("api stability: ok")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
