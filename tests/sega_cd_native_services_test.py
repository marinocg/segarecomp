#!/usr/bin/env python3
"""SEG-154 (ADR 0368): the native Sega CD firmware's scan, stand-by, tray, TOC write, subcode and _CDBOOT services, the program's return to the firmware and a reset of the sub alone, on
project-authored discs (tools/sega_cd_native_services_fixture.py). Expectations come from the fixture's disc layout, the BIOS manual's descriptions and the Red Book description of the Q
channel, never from the code under test. Every case's report is identical under four scheduler partitions.
usage: sega_cd_native_services_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from sega_cd_native_common import CC, ROOT, SEGARECOMP, be16, be32, check, failures  # noqa: E402

FIXTURE = ROOT / "tools" / "sega_cd_native_services_fixture.py"
BUDGET = "150000000"
CDD_TICK = 357954500000


def execute(program, disc, dump, *extra):
    dump.mkdir(exist_ok=True)
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", BUDGET, "--dump-dir", str(dump), *extra], capture_output=True, text=True, timeout=600)
    try:
        report = json.loads(done.stdout)
    except ValueError:
        report = {"result": "unparsable", "stdout": done.stdout[:300], "stderr": done.stderr[:300]}
    read = lambda name, n: (dump / name).read_bytes() if (dump / name).exists() else bytes(n)
    return report, read("prg_ram.bin", 0x80000), read("work_ram.bin", 0x10000)


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)

    def case(name, *extra, fault=None):
        disc = tmp / name
        e = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", name, "--out", str(disc)], check=True, capture_output=True, text=True).stdout)
        out = tmp / ("build-" + name)
        subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--output", str(out), "--runtime-dir", str(ROOT), "--cc", CC, "--budget", "20000000",
                        "--cache-dir", str(tmp / "objects")], capture_output=True, text=True, timeout=900)
        status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
        program = out / status.get("program", "program")
        log = tmp / (name + ".log")
        r, prg, work = execute(program, disc, tmp / ("dump-" + name), *extra, "--cdda-digest", "1", "--cdda-log", str(log))
        got = r.get("firmware", {}).get("fault") or {}
        done = be16(prg, e["res"] + 0xFE) == 0x600D
        if fault is None:
            check(status.get("status") == "ok" and done and r.get("result") == "idle", f"{name}: the sequence completes ({status.get('status')}, {r.get('result')}, {be16(prg, e['res'] + 0xFE):#x}, {r.get('stop', {}).get('class')}, {got})")
        else:
            check(done and all(got.get(k) == v for k, v in fault.items()), f"{name}: the sequence completes and ends with the typed fault {fault} ({r.get('result')}, {be16(prg, e['res'] + 0xFE):#x}, {got})")
        if name != "standby":
            base, _, _ = execute(program, disc, tmp / ("dump-" + name), *extra)
            same = [execute(program, disc, tmp / ("dump-" + name), *extra, *part)[0] == base for part in (("--slice-ticks", "1000000000"), ("--slice-ticks", "123456789011"), ("--slice-seed", "1"), ("--slice-seed", "99"))]
            check(all(same), f"{name}: identical reports under four scheduler partitions ({same})")
        return e, r, prg, work, log.read_text() if log.exists() else "", program, disc

    e, r, prg, work, log, program, disc = case("scan")
    res = e["res"]
    st = [be16(prg, res + 2 * k) >> 8 for k in range(4)]
    check(st == [0x03, 0x01, 0x03, 0x05], f"scan: _CDSTAT: scanning, playing after MSCSCANOFF, scanning, paused again after the scan that began in a pause ({[hex(v) for v in st]})")
    jumps = [int(m.group(2)) for m in re.finditer(r"(start|jump) frame=\d+ tick=\d+ lba=(-?\d+)", log)]
    steps = [b - a for a, b in zip(jumps, jumps[1:])]
    forward, back = [s for s in steps if s == 30], [s for s in steps if s == -30]
    check(len(forward) >= 4 and len(back) >= 2 and all(e["track2"] <= v < e["leadout"] for v in jumps), f"scan: the audible positions move 30 sectors a tick forwards, then backwards, inside the music ({jumps})")

    e, r, prg, work, log, program, disc = case("standby", fault={"cpu": "sub", "class": 3, "selector": 0x84, "detail": 0x1000})
    st = [be16(prg, res + 2 * k) >> 8 for k in range(3)]
    check(st[0] == 0x05 and st[1] == 0x00 and st[2] == 0x01, f"standby: paused; after CDBPAUSE's 60 s the drive is stopped; MSCPAUSEOFF plays again ({[hex(v) for v in st]})")
    bcd = lambda v: (v >> 4) * 10 + (v & 15)
    lba = lambda v: bcd(v >> 24) * 4500 + bcd(v >> 16 & 255) * 75 + bcd(v >> 8 & 255) - 150
    before, after = lba(be32(prg, res + 8)), lba(be32(prg, res + 12))
    check(0 <= after - before <= 40, f"standby: it plays on from the pause position (LBA {before}, then {after})")

    e, r, prg, work, log, program, disc = case("tocwrite", fault={"cpu": "sub", "class": 3, "selector": 0x82, "detail": 3})
    check(be16(prg, res) == 0 and be32(prg, res + 4) == e["toc2"] and prg[res + 8] == 0 and be32(prg, res + 12) == e["toc3"] and prg[res + 16] == 0,
          f"tocwrite: track 2 still known after DRVINIT {{1, 1}} (the first TOC read had it), both tracks as CDBTOCWRITE wrote them ({be16(prg, res)}, {be32(prg, res + 4):#x}, {be32(prg, res + 12):#x})")
    check(f"start frame" in log and f"lba={e['track3']} " in log, "tocwrite: MSCPLAY {3} plays from the written start")

    e, r, prg, work, log, program, disc = case("toc_race")
    bcd_time = lambda at, track: int(f"{(at + 150) // 4500:02d}{(at + 150) // 75 % 60:02d}{(at + 150) % 75:02d}{track:02d}", 16)
    got = [be32(prg, res + 8 * k) for k in range(3)]
    check(got == [bcd_time(at, k + 1) for k, at in enumerate((0, e["track2"], e["track3"]))] and prg[res + 20] == 0,
          f"toc_race: a CDBTOCWRITE during a second DRVINIT leaves the running read's entries the disc's own ({[hex(v) for v in got]})")

    e, r, prg, work, log, program, disc = case("toc_mixed")
    bcd2 = lambda n: (n // 10) << 4 | n % 10
    time = lambda at, track: bcd2((at + 150) // 4500) << 24 | bcd2((at + 150) // 75 % 60) << 16 | bcd2((at + 150) % 75) << 8 | track
    check(be32(prg, res + 4) == time(e["track2"], 2) and be32(prg, res + 12) == time(30, 3), f"toc_mixed: the disc's own track 2, the written track 3 ({be32(prg, res + 4):#x}, {be32(prg, res + 12):#x})")

    e, r, prg, work, log, program, disc = case("subcode")
    check([be16(prg, res + 2 * k) for k in range(3)] == [1, 1, 1], "subcode: no code before SCDSTART (carry set from SCDPQ, SCDPQL and SCDREAD)")
    codes = [prg[e["qbuf"] + 12 * k:e["qbuf"] + 12 * k + 12].hex() for k in range(e["q_count"])]
    known = {q: k for k, q in enumerate(e["q"])}
    at = [known.get(q) for q in codes]
    check(None not in at and at == list(range(at[0], at[0] + len(at))), f"subcode: {len(codes)} successive sectors' P and Q codes, each as the Red Book describes it, none missing (first bad {[c for c, a in zip(codes, at) if a is None][:2]})")
    kinds = {(bytes.fromhex(c)[1], bytes.fromhex(c)[2], bytes.fromhex(c)[6]) for c in codes}
    check(kinds >= {(2, 1, 0), (3, 0, 1), (3, 1, 0)}, f"subcode: they cover the end of track 2, track 3's pause (index 0, P set, time counting down) and its start ({sorted(kinds)})")
    check(be32(prg, res + 8) == e["qbuf"] + 12 * e["q_count"], "subcode: SCDPQ leaves A0 behind each code")
    last = prg[e["qlast"]:e["qlast"] + 12].hex()
    check(last in known and known[last] >= at[-1], "subcode: SCDPQL is the last code received")
    check(be32(prg, res + 12) == 0x00000100 and be32(prg, res + 16) == 0, f"subcode: SCDSTAT: no CRC error, running, nothing lost ({be32(prg, res + 12):#x}, {be32(prg, res + 16):#x})")
    lost = be32(prg, res + 20) >> 8
    check(25 <= lost <= 35 and be32(prg, res + 20) & 0xFFFF00FF == 0, f"subcode: a full queue loses the oldest codes and SCDSTAT counts them ({lost})")
    check(be16(prg, res + 24) == 1 and r["sub_interrupts_taken"][6] >= 160, f"subcode: level 6 per sector ({r['sub_interrupts_taken'][6]}); SCDREAD has no pack")

    for name, kind in (("cdboot", 4), ("cdboot_boot", 6)):
        e, r, prg, work, log, program, disc = case(name)
        check(be16(prg, res) == 0 and be16(prg, res + 2) == 0xFFFF, f"{name}: CBTCHKSTAT before any request: -1")
        check(be16(prg, res + 4) == 0 and be16(prg, res + 6) == 0, f"{name}: CBTCHKDISC is accepted, and a second one starts the check again")
        check(be16(prg, res + 8) == kind and 4 <= be16(prg, res + 10) < 600, f"{name}: the disc type is {kind} ({be16(prg, res + 8)}, after {be16(prg, res + 10)} CBTINT calls)")
        check(prg[e["buf"]:e["buf"] + 2048].hex() == e["block0"], f"{name}: the caller's buffer holds the disc's first block")

    e, r, prg, work, log, program, disc = case("tray", "--tray-close", str(CDD_TICK * 600))
    check(be16(prg, res) == 0 and be16(prg, res + 2) >> 8 in (0x40, 0x85) and be16(prg, res + 4) == 1, f"tray: opened (_CDSTAT $40, or the request not in effect yet), its TOC forgotten ({be16(prg, res + 2):#x}, {be16(prg, res + 4)})")
    check(be16(prg, res + 6) == 4, f"tray: after the user closed it the disc is checked again ({be16(prg, res + 6)})")
    r, prg, work = execute(program, disc, tmp / "dump-tray-open")
    check(be16(prg, res + 0xFC) == 0x600D and be16(prg, res + 0xFE) == 0, f"tray: left open, the program keeps waiting for a disc ({r.get('result')})")

    e, r, prg, work, log, program, disc = case("restart")
    at = e["result"] & 0xFFFF
    check(be32(prg, e["starts"]) == 4, f"restart: the disc was booted four times: by _reset, $284 and $280 ({be32(prg, e['starts'])})")
    check([be16(work, at + 2 * k) for k in range(3)] == [0, 0, 0] and be16(work, at + 8) == 0x2222 and work[e["done"] & 0xFFFF] == 0xA5, f"restart: the last boot found work RAM, video RAM and colours as after power-on ({work[at:at + 10].hex()})")

    e, r, prg, work, log, program, disc = case("subreset")
    check(be32(prg, e["starts"]) == 2 and be16(work, at + 8) == 0x2222, f"subreset: the program's initialization ran again and main went on ({be32(prg, e['starts'])})")
    check(prg[e["buf"]:e["buf"] + 8 * 2048].hex() == e["blocks"], "subreset: the second start's disc read is complete and correct")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
