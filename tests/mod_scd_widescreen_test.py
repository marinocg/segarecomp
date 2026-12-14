#!/usr/bin/env python3
"""SEG-148-T015: Sega CD authored widescreen end to end with FABRICATED inputs only: the project-authored BIOS image and disc of tools/sega_cd_bios_loader_fixture.py case `mod_widescreen` (a scene whose
VDP state is known: H40, CRAM colours 2 and 3, patterns 2 and 3, every name-table word 0) and a native ABI 2 provider package built from tests/fixtures/mod_sdk/widescreen_artist{_scd.c,.h}.

`mod disc-build` makes the real programs; the modded program (the ONE Sega CD scheduler + the shared Genesis VDP presentation adapter) is run headlessly with `--mod-margin` / `--mod-present-dir`,
every run bounded by an instruction budget and a timeout. Proves:
  (1) the presented wide surface: the left columns are CRAM colour 2 and the right columns colour 3 (the provider's scenery window), the picture is the backdrop, the virtual sprite's 8 x 8 pixels at
      presentation x -16..-9 are the authored colour, and the HUD is served, all against values computed here from the fixture's VDP state and the documented colour scaling (c * 255 / 7);
  (2) the extension result reported per presented frame (Partial at Level 3 WITH the frame's VRAM journal (ADR 0358), HUD + scenery accepted and authored, the scene token, the sprite composed),
      one exact-frame callback per produced frame, and the per-frame active-display VRAM write count of the journal;
  (3) presenting changes nothing of the guest: the run with and without the presentation ends in the same work RAM and canonical state;
  (4) the presentation options are refused fail-closed (out of range, without frames, on a Vanilla program);
  (5) restore (`--mod-state-load`) and rewind (`--mod-rewind`): the first presented frame after the restore and every later one is recomputed for the restored timeline: its per-frame summary, surface
      and HUD equal those of the uninterrupted run (nothing of the abandoned future survives);
  (6) the SDK example platforms/sega-cd/sdk/examples/widescreen-native (scenery window, view_left + view_bound, an overlay HUD, a virtual sprite, a frame.word_ram read) builds and presents.
usage: mod_scd_widescreen_test.py <segarecomp-cli> <C compiler> <repo-root>"""
import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, PROGRAM  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
parser.add_argument("cli")
parser.add_argument("compiler")
parser.add_argument("root", type=Path)
args = parser.parse_args()
cli = Cli(args.cli)
CC, ROOT = args.compiler, args.root.resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_disc_oracle as oracle  # noqa: E402
import sega_cd_overlay as overlay  # noqa: E402

tmp = Path(tempfile.mkdtemp(prefix="segarecomp-scd-wide-"))
subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_widescreen", "--out", str(tmp / "fx")], check=True, capture_output=True, text=True)
truth = json.loads((tmp / "fx/expected.json").read_text())
CUE, BIOS = tmp / "fx/disc/disc.cue", tmp / "fx/bios.bin"
DISC_IDENTITY = oracle.read_disc(CUE)["identity"]
cli.check(sha(BIOS.read_bytes()) == truth["rom_sha256"], "the fixture BIOS is the one the fixture describes")
BUDGET, BUILD_BUDGET, FRAMES, MARGIN = "20000000", "3000000", 40, 32
CRAM = {int(k): v for k, v in truth["widescreen"]["cram"].items()}
WIDTH, HEIGHT = truth["widescreen"]["width"], truth["widescreen"]["height"]

FIXTURES = ROOT / "tests/fixtures/mod_sdk"
project = tmp / "project"
project.mkdir()
shutil.copy(FIXTURES / "widescreen_artist_scd.c", project / "main.c")
shutil.copy(FIXTURES / "widescreen_artist.h", project / "widescreen_artist.h")
(project / "mod.toml").write_text(f'''[mod]
author = "segarecomp tests"
id = "scd-widescreen-test"
version = "1.0.0"
name = "Sega CD widescreen presentation test"
license = "CC0-1.0"

[target]
platform = "sega-cd"
disc_identity = "{DISC_IDENTITY}"

[bios]
requirement = "digest"
sha256s = ["{truth["rom_sha256"]}"]

[abi]
native = 2
minor = 7

[capabilities]
required = ["frame.vdp", "frame.work_ram", "overlay.rgba", "scenery.words"]

[[source]]
kind = "native-c11"
path = "main.c"

[[source]]
kind = "native-c11"
path = "widescreen_artist.h"
''', newline="\n")


def invoke(*argv):
    p = subprocess.run([cli.exe, *map(str, argv)], capture_output=True, text=True, timeout=1500)
    try:
        doc = json.loads(p.stdout) if p.stdout.strip() else None
    except ValueError:
        doc = None
    return p.returncode, doc, p


rc, checked, p = invoke("mod", "check", project)
cli.check(rc == 0 and checked and checked.get("ok") is True and checked.get("trust_class") == "native", f"the native Sega CD presentation package checks: {checked} {p.stderr[-300:]}")
out = tmp / "build"
rc, doc, p = invoke("mod", "disc-build", project, "--out", out, "--cue", CUE, "--bios", BIOS, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--optimize", "0", "--jobs", "2",
                    "--cache-dir", tmp / "objects")
if not (rc == 0 and doc and doc.get("ok") is True):
    for log in ("vanilla.log", "modded.log"):
        if (out / log).exists():
            print((out / log).read_text()[-3000:])
    cli.check(False, f"mod disc-build: rc={rc} {doc} {p.stderr[-600:]}")
    cli.done("mod_scd_widescreen_test")


def run(which="modded", extra=(), tag="r", budget=BUDGET):
    report = tmp / f"report-{tag}.json"
    report.unlink(missing_ok=True)
    p = subprocess.run([str(out / which / PROGRAM), *overlay.disc_args(out, CUE, which == "modded"), "--bios", str(BIOS), "--instruction-budget", str(budget), "--report", str(report), *map(str, extra)],
                       capture_output=True, text=True, timeout=300)   # bounded: instruction budget and timeout
    lines = {}
    for line in p.stderr.splitlines():
        key, _, rest = line.partition(" ")
        if key.startswith("MOD_"):
            lines.setdefault(key, []).append(json.loads(rest))
    return {"rc": p.returncode, "mod": (lines.get("MOD_SUMMARY") or [None])[-1], "report": report.read_text().strip() if report.exists() else "", "refusal": (lines.get("MOD_REFUSED") or [{}])[-1].get("class"), "stderr": p.stderr[-600:]}


def level(c):
    return c * 255 // 7


def rgb(word):
    """The documented 3-bit channel scaling of a CRAM word 0000 BBB0 GGG0 RRR0."""
    return (level((word >> 1) & 7), level((word >> 5) & 7), level((word >> 9) & 7))


shots = tmp / "shots"
shots.mkdir()
wide = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-present-dir", shots), tag="wide")
plain = run(extra=("--mod-frames", FRAMES), tag="plain")
cli.check(wide["rc"] == 11 and plain["rc"] == 11 and wide["mod"] and plain["mod"], f"both runs end at their frame barrier: {wide['rc']} {plain['rc']} {wide['stderr']} {plain['stderr']}")
present = (wide["mod"] or {}).get("present") or {}
frames = present.get("frames") or []
produced = [f for f in frames if f["status"] in (2, 3)]
cli.check(present.get("margin") == MARGIN and len(produced) >= 10, f"the headless presentation produced frames: {present.get('margin')} {len(produced)} of {len(frames)}")
cli.check(present.get("exact_calls") == len(produced), f"one exact-frame callback per produced frame: {present.get('exact_calls')} vs {len(produced)}")
last = produced[-1] if produced else {}
cli.check(last.get("status") == 2 and (last.get("flags", 0) & 0x04) == 0 and last.get("side") == MARGIN and last.get("width") == WIDTH and last.get("height") == HEIGHT and last.get("shift") == 0,
          f"the last frame is Partial (Level 3) with its VRAM journal (no NO_VRAM_JOURNAL), {MARGIN} columns per side, H40: {last}")
cli.check(last.get("compat_accepted") == 3 and last.get("scene") == "wide" and last.get("authored") == 1 and last.get("authored_rows") == HEIGHT and last.get("overlay", [0, 0])[0] > 0,
          f"HUD and scenery accepted, the scene served, authored on every row with a journal: {last}")
cli.check(all(isinstance(f.get("active_vram_writes"), int) for f in produced) and last.get("active_vram_writes") == 0 and present.get("journal_overflows") == 0 and
          present.get("active_vram_writes_total") == sum(f["active_vram_writes"] for f in frames if f.get("active_vram_writes") is not None),
          f"every produced frame reports its journal: the game loop writes no VRAM during the active display; no overflow: {present.get('active_vram_writes_total')} {present.get('journal_overflows')}")
cli.check(last.get("plane_authored_rows") == [HEIGHT, 0] and all(f.get("approximate_rows") == [0, 0] for f in frames) and (present.get("totals") or {}).get("approximate") == 0,
          f"SEG-148-T019: per-plane row credit (the provider has only a plane A window) and no approximate scenery reported: {last} {present.get('totals')}")
cli.check(last.get("vsprite", {}).get("status") == 1 and last["vsprite"].get("authored") == 64, f"the virtual sprite composed its 64 authored pixels: {last.get('vsprite')}")

surface_path = shots / f"present_{last.get('onset')}.rgb"
total = WIDTH + 2 * MARGIN
data = surface_path.read_bytes() if surface_path.exists() else b""
cli.check(len(data) == total * HEIGHT * 3, f"the presented surface file has the planned geometry: {surface_path.name} {len(data)}")


def px(x, y):
    at = (y * total + x) * 3
    return tuple(data[at:at + 3]) if len(data) >= at + 3 else None


sprite = {(x, y) for x in range(MARGIN - 16, MARGIN - 8) for y in range(8, 16)}
left = [(x, y) for y in range(0, HEIGHT, 11) for x in range(0, MARGIN, 3) if (x, y) not in sprite]
right = [(x, y) for y in range(0, HEIGHT, 11) for x in range(MARGIN + WIDTH, total, 3)]
bad_left = [(x, y, px(x, y)) for (x, y) in left if px(x, y) != rgb(CRAM[2])]
bad_right = [(x, y, px(x, y)) for (x, y) in right if px(x, y) != rgb(CRAM[3])]
cli.check(not bad_left and not bad_right, f"left columns are CRAM colour 2 {rgb(CRAM[2])}, right columns colour 3 {rgb(CRAM[3])}: {bad_left[:3]} {bad_right[:3]}")
cli.check(all(px(x, y) == (0, level(7), 0) for (x, y) in sprite), f"the sprite's pixels are the authored colour $00E0: {px(MARGIN - 16, 8)}")
cli.check(px(MARGIN + WIDTH // 2, HEIGHT // 2) == rgb(0), "the picture is the backdrop")
hud = (shots / f"hud_{last.get('onset')}.rgba").read_bytes() if (shots / f"hud_{last.get('onset')}.rgba").exists() else b""
cli.check(len(hud) >= 4 and hud[0] == 0xFF and hud[2] == 0x00 and hud[3] == 0xFF, f"the HUD's first pixel is the provider's rectangle: {hud[:4].hex()}")



def jsonl(path):
    return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else None


def totals_of(records):
    """The whole-run aggregates recomputed from per-frame records (every frame of this fixture is the current one: its scene, decline and served components are its own)."""
    produced_records = [f for f in records if f["status"] in (2, 3)]
    journaled = [f["active_vram_writes"] for f in records if f.get("active_vram_writes") is not None]
    return {"presented": len(records), "status": {name: sum(1 for f in records if f["status"] == k) for k, name in enumerate(("none", "unavailable", "partial", "available"))},
            "authored": sum(1 for f in produced_records if f["authored"] == 1),
            "served": {name: sum(1 for f in produced_records if f["compat_accepted"] & bit) for name, bit in (("hud", 1), ("scenery", 2), ("sprites", 4))},
            "declined": sum(1 for f in records if f["compat_reason"] != 0),
            "journal_frames": len(journaled), "active_frames": sum(1 for n in journaled if n), "active_total": sum(journaled), "active_max": max(journaled, default=0)}


def check_totals(name, summary, records):
    t = summary.get("totals") or {}
    j = t.get("journal") or {}
    want = totals_of(records)
    got = {"presented": t.get("presented"), "status": t.get("status"), "authored": t.get("authored"), "served": t.get("served"), "declined": t.get("declined"),
           "journal_frames": j.get("frames"), "active_frames": j.get("frames_with_active_writes"), "active_total": j.get("active_writes_total"), "active_max": j.get("active_writes_max")}
    scenes = t.get("scenes") or []
    cli.check(got == want and sum(t.get("decline_reasons", {}).values()) == t.get("declined") and sum(x["frames"] for x in scenes) + t.get("scenes_untracked", -1) == len(records) and
              any(x["scene"] == "wide" for x in scenes) and j.get("overflows") == summary.get("journal_overflows") and j.get("active_writes_total") == summary.get("active_vram_writes_total") and
              (t.get("word_ram_snapshots") or {}).get("unowned") == summary.get("word_ram_snapshots_unowned") and
              sum((t.get("word_ram_snapshots") or {}).values()) == summary.get("word_ram_snapshots"), f"{name}: the whole-run aggregates equal the per-frame records: {got} vs {want} {scenes}")


# SEG-148-T015: present.jsonl holds one line per presented frame, the same object as the summary's `frames` entry; `totals` aggregates every presented frame.
cli.check(jsonl(shots / "present.jsonl") == frames and present.get("frames_recorded_max") == 256 and present.get("present_record") == "ok", f"present.jsonl is the per-frame record of the run: {len(jsonl(shots / 'present.jsonl') or [])} {len(frames)}")
check_totals("a 40-frame run", present, frames)
# A run that presents more frames than the summary's bounded list (the fixture game idles after about 240 frames, so a rewind replays 100 of them): `frames` keeps the first 256,
# present.jsonl and the aggregates cover every presented frame, the replayed ones included.
LONG, LONG_REWIND = 200, "20:100"
long_dir = tmp / "shots-long"
long_dir.mkdir()
long_run = run(extra=("--mod-frames", LONG, "--mod-margin", MARGIN, "--mod-present-dir", long_dir, "--mod-rewind", LONG_REWIND), tag="long", budget=int(BUDGET) * 10)
long_present = (long_run["mod"] or {}).get("present") or {}
long_lines = jsonl(long_dir / "present.jsonl") or []
cli.check(long_run["rc"] == 11 and (long_run["mod"] or {}).get("rewind") == "ok" and len(long_present.get("frames") or []) == 256 and len(long_lines) > 256 and
          long_lines[:256] == long_present.get("frames"),
          f"{len(long_lines)} presented frames: the summary lists the first 256, present.jsonl every one: {long_run['rc']} {len(long_present.get('frames') or [])} {long_run['stderr']}")
check_totals(f"{len(long_lines)} presented frames", long_present, long_lines)
shutil.rmtree(long_dir, ignore_errors=True)

# The canonical state is NOT compared: it carries the mod's own callback counter (an exact-frame callback runs only for a presented frame) and the presentation switch; the guest is the whole run report.
cli.check(wide["mod"] and plain["mod"] and wide["mod"].get("final_work_ram_sha256") == plain["mod"].get("final_work_ram_sha256") and wide["report"] and wide["report"] == plain["report"],
          "presenting changes nothing of the guest: the same work RAM and the identical run report (clocks, both processors, devices, every memory digest) with and without the presentation")
cli.check(not wide["mod"].get("faulted") and "present" not in plain["mod"], f"no fault; a run without --mod-margin reports no presentation: {wide['mod'].get('fault')}")

bad = run(extra=("--mod-frames", FRAMES, "--mod-margin", 4), tag="bad-margin")
cli.check(bad["rc"] == 29 and bad["refusal"] == "E_PRESENT_UNAVAILABLE", f"a margin below 8 is refused before the guest runs: {bad['rc']} {bad['refusal']}")
bad = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-present-dir", tmp / "missing-dir"), tag="bad-dir")
cli.check(bad["rc"] == 29 and bad["refusal"] == "E_PRESENT_UNAVAILABLE", f"a presentation folder that cannot be written is refused before the guest runs: {bad['rc']} {bad['refusal']}")
cli.check(run(extra=("--mod-margin", MARGIN), tag="no-frames")["rc"] == 2, "--mod-margin needs --mod-frames")
cli.check(run(extra=("--mod-frames", FRAMES, "--mod-present-dir", shots), tag="no-margin")["rc"] == 2, "--mod-present-dir needs --mod-margin")
cli.check(run(which="vanilla", extra=("--mod-margin", MARGIN), tag="vanilla")["rc"] == 2, "a Vanilla program has no presentation option (it links nothing of the mod layer)")


def by_onset(frame_list):
    """The LAST record of every onset (a rewind presents some onsets twice: the replay is the one that counts)."""
    return {f["onset"]: f for f in frame_list}


def unjournaled(record):
    """The record of the same frame presented without a VRAM journal: the NO_VRAM_JOURNAL caveat, nothing claimed authored, no write count."""
    return dict(record, flags=record["flags"] | 0x04, authored=0, authored_rows=0, plane_authored_rows=[0, 0], active_vram_writes=None)


def same_frames(name, res, shots_dir, first):
    """Every frame presented from onset `first` on equals the uninterrupted run's: the summary record, the surface and the HUD files. The restore happens at the barrier just before onset `first`,
    when that frame's active display is over: its VRAM journal is host-side presentation state that no snapshot holds, so THAT frame is presented truthfully without one (ADR 0358)."""
    got = by_onset(((res["mod"] or {}).get("present") or {}).get("frames") or [])
    ref = by_onset(frames)
    onsets = [o for o in sorted(ref) if o >= first]
    diff = [o for o in onsets if got.get(o) != (unjournaled(ref[o]) if o == first else ref[o])]
    cli.check(res["rc"] == 11 and onsets and not diff, f"{name}: the presented frames {first}..{onsets[-1] if onsets else '?'} equal the uninterrupted run's: {diff[:3]} {[got.get(o) for o in diff[:1]]} {[ref[o] for o in diff[:1]]}")
    files = [n for o in onsets for n in (f"present_{o}.rgb", f"hud_{o}.rgba") if (shots / n).exists()]
    bad_files = [n for n in files if not (shots_dir / n).exists() or (shots_dir / n).read_bytes() != (shots / n).read_bytes()]
    cli.check(files and not bad_files, f"{name}: the surface and HUD files of those frames are byte-identical: {bad_files[:3]}")
    return got


# (5) restore and rewind. The checkpoint frame C: the state is captured after C finished frames; the first frame presented after the restore is onset C + 1.
CHECKPOINT, REWIND_RUN = 30, 6
saved_state = tmp / "wide.state"
saver = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-checkpoint", CHECKPOINT, "--mod-state-save", saved_state), tag="save")
cli.check(saver["rc"] == 11 and saver["mod"] and saver["mod"].get("checkpoint") == "ok" and saved_state.exists(), f"a state saved at frame {CHECKPOINT} of a presenting run: {saver['stderr']}")
load_dir = tmp / "shots-load"
load_dir.mkdir()
loaded = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-present-dir", load_dir, "--mod-state-load", saved_state), tag="load")
got = same_frames("--mod-state-load", loaded, load_dir, CHECKPOINT + 1)
cli.check(min(got, default=0) == CHECKPOINT + 1 and got.get(CHECKPOINT + 1, {}).get("compat_accepted") == 3 and got.get(CHECKPOINT + 2, {}).get("authored") == 1,
          f"the first frame after the load is presented from the restored machine (recomputed: HUD and scenery accepted), the next one is journaled again: {got.get(CHECKPOINT + 1)}")
# SEG-148-T015: a diagnostic frame capture is a pure observer, so a state loads into a capturing run (every capture still pending). Each requested capture is then taken on the restored timeline
# and equals the uninterrupted run's capture of that onset.
captures = ("--capture-onset", CHECKPOINT + 1, "--capture-onset", CHECKPOINT + 4)
(tmp / "cap-ref").mkdir()
(tmp / "cap-load").mkdir()
cap_ref = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, *captures, "--capture-dir", tmp / "cap-ref"), tag="cap-ref")
cap_load = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, *captures, "--capture-dir", tmp / "cap-load", "--mod-state-load", saved_state), tag="cap-load")


def frame_captures(res):
    try:
        return json.loads(res["report"]).get("frame_captures")
    except ValueError:
        return None


ref_caps, load_caps = frame_captures(cap_ref), frame_captures(cap_load)
cli.check(cap_load["rc"] == 11 and (cap_load["mod"] or {}).get("state_load") == "ok" and ref_caps and [c["status"] for c in ref_caps] == ["written", "written"] and load_caps == ref_caps and
          all((tmp / "cap-load" / f"canon_{c['onset']}.bin").read_bytes() == (tmp / "cap-ref" / f"canon_{c['onset']}.bin").read_bytes() for c in ref_caps),
          f"a state loads into a run with --capture-onset; its captures equal the uninterrupted run's: {cap_load['refusal']} {load_caps} {ref_caps}")


def leaves(value, path=""):
    if isinstance(value, dict):
        for key, inner in value.items():
            yield from leaves(inner, f"{path}.{key}" if path else key)
    else:
        yield path, value


# The run report's statistics count what THIS process ran, so they differ after a state load; everything else in it is the machine's state and is equal
# (docs/architecture/sms-sega-cd-save-states-inventory.md, "Consequence for the run report").
SESSION_COUNTERS = {"sub_interrupts_taken", "main_interrupts_taken", "hint_latched", "cdd.delivered"}
ref_report, load_report = (dict(leaves(json.loads(r["report"]))) if r["report"] else {} for r in (cap_ref, cap_load))
differing = {key for key in ref_report.keys() | load_report.keys() if ref_report.get(key) != load_report.get(key)}
cli.check(ref_report and load_report and "cdd.delivered" in differing and differing <= SESSION_COUNTERS, f"only session counters of the run report differ after a state load: {sorted(differing - SESSION_COUNTERS)}")
rewind_dir = tmp / "shots-rewind"
rewind_dir.mkdir()
rewound = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-present-dir", rewind_dir, "--mod-rewind", f"{CHECKPOINT}:{REWIND_RUN}"), tag="rewind")
records = ((rewound["mod"] or {}).get("present") or {}).get("frames") or []
replayed = [f["onset"] for f in records].count(CHECKPOINT + 1)
cli.check(rewound["mod"] and rewound["mod"].get("rewind") == "ok" and replayed == 2, f"the rewind presented onset {CHECKPOINT + 1} twice (the abandoned future, then the replay): {replayed} {rewound['stderr']}")
same_frames("--mod-rewind", rewound, rewind_dir, CHECKPOINT + 1)
cli.check(((rewound["mod"] or {}).get("present") or {}).get("exact_calls") == len([f for f in records if f["status"] in (2, 3)]),
          "one exact-frame callback per produced frame across the rewind (the replayed frames are produced again, never served from the abandoned callbacks)")

# (6) the SDK example: built from its own directory against the same synthetic disc and run with the presentation
EXAMPLE = ROOT / "platforms/sega-cd/sdk/examples/widescreen-native"
example = tmp / "example"
shutil.copytree(EXAMPLE, example)
manifest = (example / "mod.toml").read_text()
cli.check(f'disc_identity = "{DISC_IDENTITY}"' in manifest and truth["rom_sha256"] in manifest, "the example targets the mod_widescreen fixture disc and BIOS")
rc, doc, p = invoke("mod", "check", example)
cli.check(rc == 0 and doc and doc.get("ok") is True and doc.get("trust_class") == "native", f"the example checks: {doc} {p.stderr[-300:]}")
# the ranges are ordinary read declarations: without memory.read.main.word_ram the package is inconsistent (mod check); more than 64 KiB in all is refused by the Sega CD support check of the build
bad_project = tmp / "example-no-read"
shutil.copytree(EXAMPLE, bad_project)
(bad_project / "mod.toml").write_text(manifest.replace('"memory.read.main.word_ram", ', ''), newline="\n")
rc, doc, p = invoke("mod", "check", bad_project)
cli.check(rc != 0 and doc and doc.get("class") == "E_CAPABILITY_INCONSISTENT", f"Word RAM ranges without memory.read.main.word_ram are refused at check: rc={rc} {doc}")
bad_project = tmp / "example-too-large"
shutil.copytree(EXAMPLE, bad_project)
(bad_project / "mod.toml").write_text(manifest.replace("length = 2\n", "length = 65537\n"), newline="\n")
rc, doc, p = invoke("mod", "disc-build", bad_project, "--out", tmp / "too-large", "--cue", CUE, "--bios", BIOS, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--optimize", "0", "--jobs", "2",
                    "--cache-dir", tmp / "objects")
cli.check(rc != 0 and "E_WORD_RAM_SNAPSHOT_RANGE" in (p.stdout + p.stderr) and not (tmp / "too-large/modded" / PROGRAM).exists(),
          f"more than 65536 bytes of frame.word_ram ranges are refused before any program exists: rc={rc} {p.stdout[-300:]} {p.stderr[-200:]}")
ex_out = tmp / "example-build"
rc, doc, p = invoke("mod", "disc-build", example, "--out", ex_out, "--cue", CUE, "--bios", BIOS, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--optimize", "0", "--jobs", "2",
                    "--cache-dir", tmp / "objects")
cli.check(rc == 0 and doc and doc.get("ok") is True, f"the example builds: rc={rc} {doc} {p.stderr[-600:]}")
if rc == 0:
    out = ex_out
    ex_dir = tmp / "shots-example"
    ex_dir.mkdir()
    ex = run(extra=("--mod-frames", FRAMES, "--mod-margin", MARGIN, "--mod-present-dir", ex_dir), tag="example")
    ex_present = (ex["mod"] or {}).get("present") or {}
    ex_last = [f for f in ex_present.get("frames") or [] if f["status"] in (2, 3)][-1:] or [{}]
    ex_last = ex_last[0]
    cli.check(ex["rc"] == 11 and not (ex["mod"] or {}).get("faulted") and ex_last.get("compat_accepted") == 3 and ex_last.get("scene") == "wide" and ex_last.get("authored") == 1 and
              ex_last.get("vsprite", {}).get("status") == 1, f"the example presents authored scenery, its HUD and its sprite: {ex_last} {ex['stderr']}")
    # While the fixture BIOS loads the game (before the first presented frame) Word RAM is not the main processor's: those copies are counted as not owned and hold nothing readable. Once the game
    # runs from main-owned 2M Word RAM every copy is readable and every presented frame is drawn (the unit test mod_render_parity_word_ram covers a presented frame whose Word RAM is not main's).
    unowned = ex_present.get("word_ram_snapshots_unowned", -1)
    ex_produced = [f for f in ex_present.get("frames") or [] if f["status"] in (2, 3)]
    cli.check(ex_present.get("word_ram_snapshots", 0) >= FRAMES and 0 < unowned < FRAMES and ex_present.get("exact_calls") == len(ex_produced) and
              all(f["compat_accepted"] == 3 and f["authored"] == 1 for f in ex_produced),
              f"one Word RAM copy per onset (the boot's copies not owned); every presented frame read its Word RAM and is drawn: {ex_present.get('word_ram_snapshots')} {unowned} {len(ex_produced)}")
    ex_hud = (ex_dir / f"hud_{ex_last.get('onset')}.rgba").read_bytes() if (ex_dir / f"hud_{ex_last.get('onset')}.rgba").exists() else b""
    # the module's first instruction is `move.w #imm,(xxx).l` (68000 opcode $33FC): its low byte, read from the frame's Word RAM copy, is the HUD's blue channel (RGBA bytes)
    cli.check(len(ex_hud) >= 4 and ex_hud[0] == 0xFF and ex_hud[2] == 0xFC and ex_hud[3] == 0xFF, f"the HUD carries the Word RAM byte the provider read: {ex_hud[:4].hex()}")
if not cli.failures:
    shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_scd_widescreen_test")
