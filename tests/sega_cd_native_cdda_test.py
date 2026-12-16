#!/usr/bin/env python3
"""SEG-154 (ADR 0366 section 2.9): the native Sega CD firmware's CD-DA and fader-change _CDBIOS selectors on project-authored discs with audio
tracks (tools/sega_cd_native_firmware_fixture.py, cases cdda_*: data track 1, audio track 2 at LBA 48-67, audio track 3 with a 10-sector in-file
INDEX 00 pregap at 68-77 and INDEX 01 at 78-97, lead-out 98).

Expectations are hand-derived from the fixture's disc layout and the BIOS manual's selector descriptions, never from the code under test:
  - the audio the machine produced (`--cdda-log` runs: first LBA, end LBA exclusive) shows what the firmware asked the drive for: MSCPLAY1 plays
    track 2 whole and nothing of track 3 (it pauses in track 3's silent pregap), MSCSEEK1 + MSCPAUSEOFF plays track 3 once, MSCPLAYR replays track
    3 from its start (at least two complete passes) until MSCPAUSEON, MSCPLAYT plays from its time on through the later tracks to the disc's end,
    MSCSEEK / MSCSEEKT play nothing until MSCPAUSEOFF resumes at the seek target;
  - _CDSTAT (CDBSTAT) reports playing / paused / stopped in bios_status, the song number (BP3), the absolute time of a seek target, the TOC's tracks
    and lead-out, and the fader volume;
  - FDRCHG ramps the volume by its rate once per drive tick through the fader register ($FF8034: the run log's fader targets), `$0400` takes one
    tick, and the output is the volume scaled by the master volume;
  - invalid requests are the typed class-3 fault: a number that is no track number, a time that is none (they close the three sequences, after their
    results); a track or time the disc does not have is played as the original plays it (ADR 0370);
  - reports (with the CD-DA digest) are identical under four scheduler partitions.
usage: sega_cd_native_cdda_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import re
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
FIXTURE = ROOT / "tools" / "sega_cd_native_firmware_fixture.py"
BUDGET = "30000000"
CDD_TICK = 357954500000   # machine ticks per 75 Hz drive tick (scd_runtime.h SCD_CDD_TICK_TICKS)
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def build_disc(tmp, case):
    out = tmp / case
    expect = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", case, "--out", str(out)], check=True, capture_output=True,
                                       text=True).stdout)
    return out, expect


def build_program(tmp, disc, name):
    out = tmp / ("build-" + name)
    subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--output", str(out), "--runtime-dir", str(ROOT),
                    "--cc", CC, "--budget", BUDGET, "--cache-dir", str(tmp / "objects")], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return out / status.get("program", "program"), status


def run(program, disc, *extra):
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", BUDGET, "--cdda-digest", "1", *extra], capture_output=True,
                          text=True, timeout=300)
    try:
        return json.loads(done.stdout)
    except ValueError:
        return {"result": "unparsable", "stdout": done.stdout[:500], "exit": done.returncode}


def be16(b, at):
    return (b[at] << 8) | b[at + 1]


def be32(b, at):
    return int.from_bytes(b[at:at + 4], "big")


def parse_log(text):
    """CD-DA runs (first LBA, end LBA exclusive) and fader writes (tick, target) from the product's run log."""
    runs, start, faders = [], None, []
    for line in text.splitlines():
        m = re.match(r"(start|jump|track|stop) frame=\d+ tick=\d+ (?:lba=(-?\d+)|next_lba=(-?\d+))", line)
        if m:
            if m.group(1) in ("start", "jump"):   # a jump (discontinuity) ends the open run where its end is unknown
                if start is not None:
                    runs.append((start, None))
                start = int(m.group(2))
            elif m.group(1) == "stop" and start is not None:
                runs.append((start, int(m.group(3))))
                start = None
            continue
        f = re.match(r"fader frame=\d+ tick=(\d+) target=(\d+)", line)
        if f:
            faders.append((int(f.group(1)), int(f.group(2))))
    if start is not None:
        runs.append((start, None))
    return runs, faders


def bcd3(v):
    return [(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF]


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)

    def positive(case):
        d, e = build_disc(tmp, case)
        program, st = build_program(tmp, d, case)
        dd = tmp / ("dump-" + case)
        dd.mkdir()
        log = tmp / (case + ".log")
        r = run(program, d, "--dump-dir", str(dd), "--cdda-log", str(log))
        prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
        c = e["cdda"]
        fault = r.get("firmware", {}).get("fault") or {}
        check(st.get("status") == "ok" and be16(prg, c["res"] + 12) == c["ok"], f"{case}: the SP's CD-DA sequence completes ({be16(prg, c['res'] + 12):#x}, {fault})")
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == e["fault"][key] for key in e["fault"]),
              f"{case}: its closing invalid request is the typed _CDBIOS fault {e['fault']} ({fault})")
        runs, faders = parse_log(log.read_text() if log.exists() else "")
        snaps = {o: prg[c["res"] + o:c["res"] + o + 32] for o in (0x20, 0x40, 0x60, 0x80, 0xA0)}
        base = run(program, d)
        for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
            check(run(program, d, *extra) == base, f"{case}: identical report (CD-DA digest included) under scheduler partition " + " ".join(extra))
        return e, c, r, prg, runs, faders, snaps

    # MSCPLAY1 / MSCSEEK1: one track, then pause; MSCPAUSEOFF continues from the pause point.
    e, c, r, prg, runs, faders, s = positive("cdda_once")
    res = c["res"]
    check(be32(prg, res + 0x10) == c["toc2"] and prg[res + 0x14] == 0 and be32(prg, res + 0x18) == c["toc3"] and prg[res + 0x1C] == 0,
          f"cdda_once: CDBTOCREAD 2 / 3 = 00:02:48 / 00:03:03 (track 3's INDEX 01), audio tracks ({be32(prg, res + 0x10):#x}, {be32(prg, res + 0x18):#x})")
    t2, t2e, t3, lead = c["track2"], c["track2_end"], c["track3"], c["leadout"]
    check(len(runs) == 3 and runs[0] == (t2, t2e), f"cdda_once: MSCPLAY1 {{2}} played track 2 whole and nothing after it ({runs})")
    check(len(runs) == 3 and runs[1][0] == t3 and runs[1][1] is not None and t3 < runs[1][1] <= lead,
          f"cdda_once: MSCPAUSEOFF continued from the pause point through track 3's silent pregap into track 3 ({runs[1:2]})")
    check(len(runs) == 3 and runs[2] == (t3, lead), f"cdda_once: MSCSEEK1 {{3}} + MSCPAUSEOFF played track 3 once, to the disc's end ({runs[2:]})")
    check((r.get("cdda") or {}).get("pregap_ticks", 0) > 0, "cdda_once: the drive crossed track 3's pregap (never heard: the runs skip 68-77)")
    check(s[0x20][0] == 0x01 and s[0x20][7] == 2, f"cdda_once: _CDSTAT while MSCPLAY1 plays: playing, song 2 ({s[0x20][:8].hex()})")
    check(s[0x40][0] == 0x05 and s[0x40][16:18] == bytes([1, 3]) and list(s[0x40][20:23]) == bcd3(c["abs_leadout"]),
          f"cdda_once: _CDSTAT after track 2: paused; tracks 1-3, lead-out 00:03:23 ({s[0x40].hex()})")
    check(s[0x60][0] == 0x05 and s[0x60][7] == 3 and list(s[0x60][8:11]) == bcd3(c["abs_track3"]),
          f"cdda_once: _CDSTAT after MSCSEEK1 {{3}}: paused at 00:03:03, song 3 ({s[0x60][:12].hex()})")
    check(s[0x80][0] == 0x05 and s[0x80][7] == 3, f"cdda_once: _CDSTAT after the once-play: paused, song 3 ({s[0x80][:8].hex()})")
    check(s[0xA0][0] == 0x01 and (r.get("cdda") or {}).get("commands", {}).get("resume", 3) == 3,
          f"cdda_once: MSCPAUSEOFF with no music position (after MSCSTOP) is the drive's resume ({s[0xA0][:8].hex()}, {(r.get('cdda') or {}).get('commands')})")

    # MSCPLAYR: repeat; MSCPLAYT: from a time, on through the later tracks.
    e, c, r, prg, runs, faders, s = positive("cdda_repeat")
    t2, t2e, t3, lead = c["track2"], c["track2_end"], c["track3"], c["leadout"]
    rep, tail = runs[:-2], runs[-2:]
    check(tail == [(c["playt"], t2e), (t3, lead)], f"cdda_repeat: MSCPLAYT {{00:02:58}} played LBA 58 on through track 3 to the disc's end ({tail})")
    check(len(rep) >= 3 and all(a == t3 and b is not None and b <= lead for a, b in rep) and sum(1 for run_ in rep if run_ == (t3, lead)) >= 2,
          f"cdda_repeat: MSCPLAYR {{3}} replayed track 3 from its start, at least two complete passes, nothing beyond it ({rep})")
    check(len(rep) >= 1 and rep[-1][1] is not None and rep[-1][1] < lead, f"cdda_repeat: MSCPAUSEON stopped the audio inside a pass ({rep[-1:]})")
    check((r.get("cdda") or {}).get("commands", {}).get("play", 0) >= len(rep) + 1, f"cdda_repeat: each pass is a drive play command ({(r.get('cdda') or {}).get('commands')})")
    check(s[0x20][0] == 0x05 and s[0x20][7] == 3, f"cdda_repeat: _CDSTAT after MSCPAUSEON: paused, song 3 ({s[0x20][:8].hex()})")
    check(s[0x40][0] == 0x05 and s[0x40][4] == 0x0C, f"cdda_repeat: _CDSTAT at the disc's end: at rest, drive status end ({s[0x40][:8].hex()})")

    # MSCSEEK / MSCSEEKT, then FDRCHG and the master volume.
    e, c, r, prg, runs, faders, s = positive("cdda_seek_fader")
    lead = c["leadout"]
    check(len(runs) == 1 and runs[0][0] == c["seekt"] and runs[0][1] is not None and c["seekt"] < runs[0][1] <= lead,
          f"cdda_seek_fader: the seeks played nothing; MSCPAUSEOFF resumed at the MSCSEEKT target ({runs})")
    check(s[0x20][0] == 0x05 and s[0x20][7] == 2 and list(s[0x20][8:11]) == bcd3(c["abs_track2"]),
          f"cdda_seek_fader: MSCSEEK {{2}}: paused at 00:02:48, song 2 ({s[0x20][:12].hex()})")
    check(s[0x40][0] == 0x05 and s[0x40][7] == 3 and list(s[0x40][8:11]) == bcd3(c["abs_seekt"]),
          f"cdda_seek_fader: MSCSEEKT {{00:03:05}}: paused there, song 3 ({s[0x40][:12].hex()})")
    targets = [v for _, v in faders]
    check(targets == c["fader"], f"cdda_seek_fader: fader register: FDRCHG {{$100, $40}} steps $40 per tick to $100, {{$300, $400}} in one step, master $200 halves it ({targets})")
    ramp = [tk for tk, _ in faders[:12]]
    deltas = [b - a for a, b in zip(ramp, ramp[1:])]
    check(len(deltas) == 11 and all(abs(dl - CDD_TICK) * 50 < CDD_TICK for dl in deltas),
          f"cdda_seek_fader: one FDRCHG step per drive tick (13.3 ms, within 2%: {[round(dl / CDD_TICK, 3) for dl in deltas]})")
    check(be16(s[0x60], 26) == 0x1000 and s[0x60][0] == 0x01 and be16(s[0x80], 26) == 0x3000,
          f"cdda_seek_fader: _CDSTAT volume $100 after the ramp (playing), $300 one tick after FDRCHG {{$300, $400}} ({s[0x60][24:28].hex()}, {s[0x80][24:28].hex()})")
    check(be16(s[0xA0], 24) == 0x0200 and be16(s[0xA0], 26) == 0x1800 and (r.get("cdda") or {}).get("fader", {}).get("register") == 0x1800,
          f"cdda_seek_fader: FDRSET master $200: _CDSTAT master $200, the output is the volume scaled by it ({s[0xA0][24:28].hex()}, {(r.get('cdda') or {}).get('fader')})")

    for case, want in (("cdda_bad_track", "from the disc's start: the data track silent, then track 2"), ("cdda_data_time", "from inside the data track: silent, then track 2"), ("cdda_bad_time", "nothing to hear")):
        d, e = build_disc(tmp, case)
        program, st = build_program(tmp, d, case)
        log = tmp / (case + ".log")
        r = run(program, d, "--cdda-log", str(log))
        runs, _ = parse_log(log.read_text() if log.exists() else "")
        ok = runs == [] if case == "cdda_bad_time" else runs[:1] == [(48, 68)]
        check(not (r.get("firmware", {}).get("fault")) and ok, f"{case}: no fault; the drive plays {want} ({runs})")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
