#!/usr/bin/env python3
"""Reference conformance of the native Sega CD firmware's sub side: _CDBIOS and _BURAM (SEG-154-T008, docs/testing/sega-cd-native-firmware-reference.md).

    sega_cd_reference_cdbios_check.py --local <ignored directory> --tool <segarecomp> [--report <json>] [--results <json>] [--jobs N] [case ...]

Every case is a project-written sub program: calls, waits in level-2 ticks, and traces that store _CDSTAT (with _BOOTSTAT) once per tick. The same disc runs under the operator's original BIOS on the
independent emulator and under the native firmware.

The rules, fixed before the comparison:
  * every call: the carry, and the results a case names (D0, D1.B, D1.W, A0 relative to its input);
  * every trace: the sequence of settled states - _CDSTAT's status word, LED word and volume long, and _BOOTSTAT - with repetitions removed. Not compared: how long a state lasts, the states on the way
    (bit 15 set, seeking, TOC reading), the raw drive report (it changes every tick);
  * music positions: after a play settles, the absolute and track-relative times and the track number must be consistent with the disc's layout on both sides;
  * a block read: every byte, its header, and the state after the last block;
  * _BURAM: carry, D0 and D1 where a case names them, the data read, and every block of the medium that is in use (files, directory, footer; block 0 and free blocks hold leftovers).
Only names, verdicts and counts are reported.
"""
import argparse
import concurrent.futures
import hashlib
import json
import pathlib
import struct
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_native_firmware_fixture as N  # noqa: E402
import sega_cd_native_services_fixture as S  # noqa: E402
import sega_cd_reference_probe as P  # noqa: E402

LOG, RECORD, DATA, HEADERS = 0x020000, 64, 0x030000, 0x040000
WAITVSYNC, CDBIOS, CDSTAT = 0x5F10, 0x5F22, 0x5E80
DONE_WORD = 0xFFC0FE


class Program:
    """A sub program as a list of operations; every operation leaves one or more 64-byte records at LOG."""

    def __init__(self):
        self.code, self.ops, self.tables, self.count = F.Asm(0x6000 + 0x28), [], [], 0
        c = self.code
        c.label("init")
        c.rts()
        c.label("main")
        c.move("l", F.imm(LOG), F.a(5))

    def name(self):
        self.count += 1
        return f"L{self.count}"

    def store(self, label, out=()):
        c = self.code
        c.w(0x40ED, 0)                                             # MOVE SR,(0,A5)
        c.w(0x48ED, 0x0303, 4)                                     # MOVEM.L D0-D1/A0-A1,(4,A5)
        c.w(0xDBFC, 0, RECORD)                                     # ADDA.L #RECORD,A5
        self.ops.append(("call", label, out))

    def call(self, fn, d1=0xD1D1D1D1, a0=0x00012340, out=(), label=None):
        c = self.code
        if isinstance(a0, (list, tuple)):
            name = self.name()
            self.tables.append((name, a0))
            a0 = name
        c.move("l", F.imm(a0), F.a(0))
        c.move("l", F.imm(0x00012344), F.a(1))
        c.move("l", F.imm(d1), F.d(1))
        c.move("l", F.imm(0xD0D00000 | fn), F.d(0))
        c.jsr(F.absl(CDBIOS))
        self.store(label or f"{fn:02x}", out)

    def loop(self, times, body):
        c, label = self.code, self.name()
        c.move("w", F.imm(times - 1), F.d(7))
        c.label(label)
        body()
        c.dbra(7, label)

    def wait(self, ticks):
        self.loop(ticks, lambda: self.code.jsr(F.absl(WAITVSYNC)))

    def status(self):
        self.code.move("w", F.imm(0x81), F.d(0))
        self.code.jsr(F.absl(CDBIOS))

    def idle(self, limit=900):
        """Until CDBCHK answers with the carry clear."""
        c, label, out = self.code, self.name(), self.name()
        c.move("w", F.imm(limit), F.d(7))
        c.label(label)
        c.jsr(F.absl(WAITVSYNC))
        c.move("w", F.imm(0x80), F.d(0))
        c.jsr(F.absl(CDBIOS))
        c.bcc("cc", out)
        c.dbra(7, label)
        c.label(out)

    def until(self, status, limit=900):
        """Until _CDSTAT's first byte has this value."""
        c, label, out = self.code, self.name(), self.name()
        c.move("w", F.imm(limit), F.d(7))
        c.label(label)
        c.jsr(F.absl(WAITVSYNC))
        self.status()
        c.immop("cmp", "b", status, F.absl(CDSTAT))
        c.bcc("eq", out)
        c.dbra(7, label)
        c.label(out)

    def drvinit(self, first=1, last=0xFF):
        self.call(0x10, a0=[first << 8 | last])
        self.idle()
        self.until(0x05)

    def trace(self, ticks, label):
        c = self.code

        def body():
            c.jsr(F.absl(WAITVSYNC))
            self.status()
            for i in range(0, 36, 4):
                c.move("l", F.absl(CDSTAT + i), F.d(0))
                c.w(0x2B40, 16 + i)                                # MOVE.L D0,(16+i,A5)
            c.w(0xDBFC, 0, RECORD)
        self.loop(ticks, body)
        self.ops.append(("trace", label, ticks))

    def block(self, k):
        """CDCSTAT until a block is ready (or not, for a while), CDCREAD, CDCTRN to the next 2 KiB of DATA, CDCACK."""
        c, label, out = self.code, self.name(), self.name()
        c.move("w", F.imm(240), F.d(6))
        c.label(label)
        c.move("w", F.imm(0x8A), F.d(0))
        c.jsr(F.absl(CDBIOS))
        c.bcc("cc", out)
        c.jsr(F.absl(WAITVSYNC))
        c.dbra(6, label)
        c.label(out)
        self.store("cdcstat")
        self.call(0x8B, out=("D0",) if k is not None else (), label="cdcread")
        if k is not None:
            c.move("l", F.imm(DATA + 2048 * k), F.a(0))
            c.move("l", F.imm(HEADERS + 4 * k), F.a(1))
            c.move("w", F.imm(0x8C), F.d(0))
            c.jsr(F.absl(CDBIOS))
            self.store("cdctrn", ("A0",))
            c.move("w", F.imm(0x8D), F.d(0))
            c.jsr(F.absl(CDBIOS))

    def module(self):
        c = self.code
        c.move("w", F.imm(0x5A5A), F.absl(0xFF8022))
        c.label("end")
        c.jsr(F.absl(WAITVSYNC))
        c.bra("end")
        c.label("int2")
        c.rts()
        for name, words in self.tables:
            c.label(name)
            c.w(*words)
        body = c.assemble()
        offset = lambda label: c.labels[label] - 0x6000 - 0x20
        table = struct.pack(">HHHH", offset("init"), offset("main"), offset("int2"), 0)
        return b"MAIN-SUBCPU\0" + struct.pack(">HHIIII", 0x100, 0, 0, 0x28 + len(body), 0x20, 0) + table + body

    def disc(self, out):
        m = F.Asm(F.ip_base())
        m.move_sr(0x2000)
        m.label("wait")
        m.immop("cmp", "w", 0x5A5A, F.absl(0xA12022))
        m.bcc("ne", "wait")
        m.move("w", F.imm(0xA55A), F.absl(DONE_WORD))
        m.label("halt")
        m.bra("halt")
        area, _ = F.system_area(m.assemble(), self.module(), "SUBPROBE")
        S.build("scan", out)                                       # track 1 data, tracks 2 and 3 audio
        track = (out / "track01.bin").read_bytes()
        (out / "track01.bin").write_bytes(area + track[len(area):])
        return out / "disc.cue"

    def records(self, out):
        prg, at, rows = (out / "prg_ram.bin").read_bytes(), LOG, []
        for op in self.ops:
            if op[0] == "call":
                sr, d0, d1, a0, _ = struct.unpack_from(">HxxIIII", prg, at)
                rows.append(("call", op[1], {"C": sr & 1, "D0": d0, "D1.B": d1 & 0xFF, "D1.W": d1 & 0xFFFF, "A0": a0}, op[2]))
                at += RECORD
            else:
                rows.append(("trace", op[1], [prg[at + RECORD * k + 16:at + RECORD * k + 52] for k in range(op[2])]))
                at += RECORD * op[2]
        return rows, prg


# ---- cases
CASES = {}


def case(f):
    CASES[f.__name__] = f
    return f


@case
def music(p):
    p.drvinit()
    p.call(0x12, a0=[2])                                           # MSCPLAY1
    p.until(0x01)
    p.trace(60, "play")
    p.call(0x03)
    p.wait(20)
    p.trace(20, "pause")
    p.call(0x04)
    p.wait(20)
    p.trace(20, "resume")
    p.call(0x02)
    p.wait(20)
    p.trace(20, "stop")


@case
def music_seek(p):
    p.drvinit()
    p.call(0x19, a0=[3])                                           # MSCSEEK1
    p.until(0x05)
    p.trace(10, "seek")
    p.call(0x04)
    p.wait(20)
    p.trace(10, "on")
    p.call(0x16, a0=[0x0003, 0x0500])                              # MSCSEEKT 00:03:05
    p.wait(40)
    p.trace(10, "seekt")


@case
def music_end(p):
    p.drvinit()
    p.call(0x14, a0=[0x0009, 0x2000])                              # MSCPLAYT shortly before the lead-out
    p.until(0x01)
    p.wait(90)
    p.trace(20, "end")


@case
def music_other_tracks(p):
    """A data track, a track the disc does not have and track 0: where the original goes."""
    p.drvinit()
    for track in (1, 4, 0):
        p.call(0x11, a0=[track])
        p.wait(40)
        p.trace(6, f"track {track}")


def first_pauseoff(*requests):
    """The first MSCPAUSEOFF of a program, then a second one after another stop."""
    def program(p):
        p.drvinit()
        for fn, a0 in requests:
            p.call(fn, a0=a0)
            p.wait(40)
        p.call(0x04)
        p.wait(20)
        p.trace(3, "first MSCPAUSEOFF")
        p.call(0x02)
        p.wait(20)
        p.call(0x04)
        p.wait(20)
        p.trace(3, "second, after a stop")
    return program


STOP = (0x02, [0])
for _name, _requests in {"init": (), "play": ((0x11, [3]),), "play_stop": ((0x11, [3]), STOP), "time_stop": ((0x14, [0x0003, 0x0500]), STOP), "once": ((0x12, [2]),), "once_stop": ((0x12, [2]), STOP),
                         "seek_stop": ((0x15, [2]), STOP), "read": ((0x17, [0, 24]),), "read_stop": ((0x17, [0, 24]), STOP), "paused_before": ((0x11, [3]), (0x03, [0]), STOP),
                         "scanned_before": ((0x11, [3]), (0x05, [0]), (0x07, [0]), STOP)}.items():
    CASES["pauseoff_" + _name] = first_pauseoff(*_requests)


@case
def pauseoff_once_ended(p):
    """The first MSCPAUSEOFF after a one-track play that reached its end by itself."""
    p.drvinit()
    p.call(0x12, a0=[2])
    p.wait(40)
    p.until(0x05)
    p.wait(20)
    p.trace(3, "ended by itself")
    p.call(0x04)
    p.wait(40)
    p.trace(6, "MSCPAUSEOFF")


@case
def drvinit_again(p):
    """DRVINIT while music plays, without and with auto-play."""
    p.drvinit()
    p.call(0x11, a0=[3])
    p.wait(40)
    p.call(0x10, a0=[0x01FF])
    p.wait(60)
    p.trace(4, "the drive rests at the start")
    p.call(0x04)
    p.wait(20)
    p.trace(3, "and plays from there")
    p.call(0x11, a0=[3])
    p.wait(40)
    p.call(0x10, a0=[0x82FF])
    p.wait(60)
    p.trace(4, "auto-play goes on")


@case
def requests_replace(p):
    p.drvinit()
    p.call(0x11, a0=[2])
    p.call(0x11, a0=[3])
    p.wait(40)
    p.trace(6, "last play wins")
    p.wait(1)                                                      # the burst inside one drive tick: a tick in its middle would take some of the requests
    for fn in (0x03, 0x04, 0x02, 0x03):
        p.call(fn)
    p.wait(20)
    p.trace(6, "last of four wins")


@case
def toc(p):
    p.drvinit()
    for track in (0, 1, 2, 3, 4, 99):
        p.call(0x83, d1=track, out=("D0", "D1.B"), label=f"track {track}")
    p.call(0x10, a0=[0x0102])
    p.call(0x83, d1=3, out=("D0", "D1.B"), label="while the TOC is read again")
    p.until(0x05)
    p.call(0x83, d1=3, out=("D0", "D1.B"), label="beyond DRVINIT's last track")


@case
def fader(p):
    p.drvinit()
    for level in (0x200, 0x8200, 0x400, 0x8400, 0):
        p.call(0x85, d1=level)
        p.trace(2, f"set {level:x}")
    p.call(0x85, d1=0x400)
    for target, rate in ((0x100, 0x100), (0x300, 0x400), (0, 0x200)):
        p.call(0x86, d1=target << 16 | rate)
        p.wait(12)
        p.trace(2, f"fade to {target:x}")
    p.call(0x85, d1=0x400)
    p.call(0x86, d1=1)
    p.wait(8)
    p.call(0x85, d1=0x8400)                                        # ends the fade: the volume stays where it is (its value is timing)
    p.call(0x85, d1=0x300)
    p.wait(12)
    p.trace(4, "set ends a fade")


@case
def leds(p):
    p.drvinit()
    p.call(0x12, a0=[2])
    p.until(0x01)
    for mode in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0x0B, 0x0F, 0xFF):
        p.call(0x95, d1=mode)
        p.trace(45, f"mode {mode:x}")
        if mode == 3:
            p.call(0x11, a0=[3])
            p.until(0x01)
    p.call(0x03)
    p.wait(20)
    p.trace(10, "the program's LEDs stay")


@case
def read_bounded(p):
    p.drvinit()
    p.code.move("b", F.imm(3), F.absl(0xFF8004))
    p.call(0x20, a0=[0, 16, 0, 5])                                 # ROMREADN
    for k in range(5):
        p.block(k)
    p.wait(20)
    p.trace(10, "after the last block")
    p.block(None)


@case
def read_range(p):
    p.drvinit()
    p.code.move("b", F.imm(3), F.absl(0xFF8004))
    p.call(0x21, a0=[0, 20, 0, 22 + 150])                          # ROMREADE: the original's last sector is an absolute frame number
    for k in range(3):
        p.block(k)
    p.wait(20)
    p.trace(10, "after the last block")
    p.block(None)


@case
def read_range_sector(p):
    """ROMREADE as the manual words it, with a sector number: one block."""
    p.drvinit()
    p.code.move("b", F.imm(3), F.absl(0xFF8004))
    p.call(0x21, a0=[0, 20, 0, 22])
    p.block(0)
    p.wait(20)
    p.trace(10, "after the last block")
    p.block(None)
    p.call(0x20, a0=[0, 30, 0, 0])
    p.block(1)
    p.wait(20)
    p.block(None)


@case
def seeks(p):
    p.drvinit()
    for fn, a0 in ((0x16, [0x0003, 0x0500]), (0x15, [2]), (0x18, [0, 20])):
        p.call(fn, a0=a0)
        p.wait(40)
        p.trace(4, f"seek {fn:x}")


@case
def read_paused(p):
    p.drvinit()
    p.code.move("b", F.imm(3), F.absl(0xFF8004))
    p.call(0x17, a0=[0, 24])                                       # ROMREAD
    for k in range(3):
        p.block(k)
    p.call(0x08)
    p.wait(20)
    p.trace(6, "ROMPAUSEON")
    p.call(0x02)
    p.wait(20)
    p.trace(6, "MSCSTOP")


@case
def read_past_the_end(p):
    p.drvinit()
    p.call(0x17, a0=[0, 1000])
    p.wait(400)
    p.trace(6, "gives up")


# ---- comparison
def positions_ok(rows):
    """Absolute time - track start = relative time + at most three report ticks, in the track the report names, for every settled music position."""
    starts = {1: 0, 2: S.TRACK2, 3: S.TRACK3}
    for row in rows:
        if row[0] != "trace":
            continue
        for s in row[2]:
            if s[0] not in (1, 5) or s[6:8] == b"\xff\xff" or s[8] == 0xFF or s[12] == 0xFF:
                continue
            bcd = lambda b: (b >> 4) * 10 + (b & 15)
            lba = (bcd(s[8]) * 60 + bcd(s[9])) * 75 + bcd(s[10]) - 150
            rel = (bcd(s[12]) * 60 + bcd(s[13])) * 75 + bcd(s[14])
            track = s[7]
            if track not in starts or not (lba >= S.LEADOUT - 1 or abs(abs(lba - starts[track]) - rel) <= 8 or abs(abs(lba - starts.get(track + 1, starts[track])) - rel) <= 8
                                       or (lba < starts[track] and track - 1 in starts and abs((lba - starts[track - 1]) - rel) <= 8)):  # in the named track's pregap the relative time may still be the previous track's
                return False
    return True


def settled(samples):
    out = []
    for s in samples:
        if s[0] & 0x80 or s[0] in (0x08, 0x20):
            continue
        key = (s[0:2].hex(), s[2:4].hex(), s[24:28].hex(), s[32:34].hex())
        if not out or out[-1] != key:
            out.append(key)
    return out


def rest(samples):
    """The track of the last settled sample (stopped, playing or paused), and - paused - the sector the drive rests at. None: the trace shows no settled drive at all."""
    for s in reversed(samples):
        if s[0] in (0x00, 0x01, 0x05) and any(s):
            bcd = lambda b: (b >> 4) * 10 + (b & 15)
            at = (bcd(s[8]) * 60 + bcd(s[9])) * 75 + bcd(s[10]) if s[0] == 0x05 and s[8] != 0xFF else None
            return s[0], s[7] if s[7] != 0xFF else None, at
    return None


def same_rest(a, b):
    """The same state and track (a track the drive has not reported yet says nothing); two resting positions at most 8 sectors apart (the drive's landing and report delays)."""
    return a is not None and b is not None and a[0] == b[0] and (None in (a[1], b[1]) or a[1] == b[1]) and (None in (a[2], b[2]) or abs(a[2] - b[2]) <= 8)


def compare(reference, native):
    (a, pa), (b, pb) = reference, native
    different = []
    for x, y in zip(a, b):
        if x[0] == "call":
            for k in ("C",) + tuple(x[3]):
                if x[2][k] != y[2][k]:
                    different.append((f"{x[1]}: {k}", hex(x[2][k]), hex(y[2][k])))
        elif settled(x[2]) != settled(y[2]):
            different.append((f"{x[1]}: settled states", settled(x[2]), settled(y[2])))
        elif not same_rest(rest(x[2]), rest(y[2])):
            different.append((f"{x[1]}: where it ends", rest(x[2]), rest(y[2])))
    for side, rows in (("reference", a), ("native", b)):
        if not positions_ok(rows):
            different.append((f"{side}: positions", "", ""))
    for name, at, size in (("data", DATA, 2048 * 5), ("headers", HEADERS, 20)):
        if pa[at:at + size] != pb[at:at + size]:
            different.append((name, "", ""))
    return different


def run_reference(cue, local, out, variant, frames, extra=()):
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(local / "reference"), str(variant.system), str(local / "save"), str(variant.dress(cue)), str(frames), str(out), *variant.pads(), *extra], check=True, capture_output=True, timeout=900)


def run_native(cue, local, out, tool, variant, budget, extra=(), reuse=False):
    out.mkdir(parents=True, exist_ok=True)
    if reuse and (out / "prg_ram.bin").exists():
        return {}
    build = out / "build"
    subprocess.run([str(tool), "sega-cd", "build", "--firmware", "native", "--firmware-profile", variant.profile, "--cue", str(variant.dress(cue)), "--output", str(build), "--runtime-dir", str(HERE.parent), "--cc", "cc", "--budget", "3000000",
                    "--cache-dir", str(local / "cache")], capture_output=True, timeout=900)
    status = json.loads((build / "status.json").read_text())
    done = subprocess.run([str(build / status.get("program", "program")), "--disc-dir", str(cue.parent), "--instruction-budget", str(budget), "--dump-dir", str(out), *extra], capture_output=True, text=True,
                          timeout=900)
    return json.loads(done.stdout)


def run_case(name, local, tool, variant, reuse):
    sides = []
    for side in ("reference", "native"):
        p = Program()
        CASES[name](p)
        home = (local / ("cdbios-" + variant.name) if side == "reference" else variant.native(local, "cdbios")) / name
        out = home / side
        cue = p.disc(home)
        if side == "reference":
            run_reference(cue, local, out, variant, 5000, ("--until", "%X=A55A" % (DONE_WORD & 0xFFFF)))
            if not P.sub_started(out):
                return None
        else:
            report = run_native(cue, local, out, tool, variant, 600000000, reuse=reuse)
            if report.get("stop", {}).get("class") == "firmware_fault":
                return [("native stops", "", json.dumps(report["firmware"]["fault"]))]
        sides.append(p.records(out))
    return compare(*sides)


def run_bram(name, local, tool, variant, reuse):
    """The backup RAM sequences of the native fixture, on a blank medium: results, data and the final medium."""
    out, home = variant.native(local, "cdbios") / name, local / ("cdbios-" + variant.name) / name
    expect = N.build(name, out)["bram"]
    N.build(name, home)
    blank = local / "blank.bram"
    blank.write_bytes(bytes(8192))
    medium = blank if name == "bram" else variant.native(local, "cdbios") / "bram" / "native" / "medium.bin"
    ready = medium.exists()                                        # only a compared `bram` leaves its medium; without it this run still shows whether the sub program starts
    run_reference(home / "disc.cue", local, home / "reference", variant, 4000, ("--bram", str(medium if ready else blank)))
    if not P.sub_started(home / "reference"):
        return None
    if not ready:
        raise SystemExit(f"{name}: run the case `bram` of this profile first, it writes the medium")
    run_native(out / "disc.cue", local, out / "native", tool, variant, 400000000, ("--backup-ram", str(medium), "--backup-ram-out", str(out / "native" / "medium.bin")), reuse)
    images = [(home / "reference" / "bram.bin").read_bytes(), (out / "native" / "medium.bin").read_bytes()]
    programs = [p.read_bytes() for p in (home / "reference" / "prg_ram.bin", out / "native" / "prg_ram.bin")]
    different = []
    named = {2: ("A0",), 3: ("D0", "D1.B"), 1: ("D0", "D1.W"), 0: ("D0",)}
    for k, fn in enumerate(expect["sequence"]):
        rows = []
        for prg in programs:
            sr, d0, d1, a0 = struct.unpack_from(">HxxIII", prg, expect["res"] + k * expect["rec"])
            rows.append({"C": sr & 1, "D0": d0 & 0xFFFF, "D1.B": d1 & 0xFF, "D1.W": d1 & 0xFFFF, "A0": a0 & 0x3FFF})
        for key in ("C",) + (named.get(fn, ()) if not rows[0]["C"] else ()):
            if rows[0][key] != rows[1][key]:
                different.append((f"call {k} (selector {fn}): {key}", hex(rows[0][key]), hex(rows[1][key])))
    for at in expect["dirbuf"]:                                    # BRMDIR: {name, protection, start block, blocks} per file
        if programs[0][at:at + 32] != programs[1][at:at + 32]:
            different.append((f"directory buffer {at:x}", programs[0][at:at + 32].hex(), programs[1][at:at + 32].hex()))
    for at in expect["rbuf"]:
        if programs[0][at:at + 128] != programs[1][at:at + 128]:
            different.append((f"read buffer {at:x}", "", ""))
    free, files = struct.unpack_from(">H", images[0], 8192 - 48)[0], struct.unpack_from(">H", images[0], 8192 - 40)[0]
    directory = (files + 1) // 2                                   # what is in use: the files, the directory's blocks, the footer; free blocks hold leftovers
    used = list(range(1, 126 - free - directory)) + list(range(127 - directory, 128))
    blocks = [i for i in used if images[0][64 * i:64 * i + 64] != images[1][64 * i:64 * i + 64]]
    if blocks:
        different.append(("medium", f"blocks {blocks[:8]}", len(blocks)))
    return different


# sequences of tools/sega_cd_native_services_fixture.py: the byte ranges of its records both sides must agree on, and whether the disc block it copied is compared
SERVICES = {
    "scan": (((0, 8),), False),                                    # scanning, playing, scanning, paused again
    "standby": (((0, 6), (8, 16)), False),                         # CDBPAUSE: at rest after 60 s, then on from the same position
    "tocwrite": (((0, 2), (4, 9), (12, 17)), False),
    "cdboot": (((0, 10),), True),                                  # _CDBOOT: the answers and the disc type, not how many CBTINT calls it took
    "cdboot_boot": (((0, 10),), True),
}


def run_service(name, local, tool, variant, reuse):
    out, home = variant.native(local, "cdbios") / ("service-" + name), local / ("cdbios-" + variant.name) / ("service-" + name)
    S.build(name, out)
    S.build(name, home)
    run_reference(home / "disc.cue", local, home / "reference", variant, 9000 if name == "standby" else 4000)
    if not P.sub_started(home / "reference"):
        return None
    run_native(out / "disc.cue", local, out / "native", tool, variant, 400000000, reuse=reuse)
    programs = [p.read_bytes() for p in (home / "reference" / "prg_ram.bin", out / "native" / "prg_ram.bin")]
    ranges, block = SERVICES[name]
    different = [(f"{name}: record bytes {a}-{b - 1}", *(p[S.RES + a:S.RES + b].hex() for p in programs)) for a, b in ranges if len({p[S.RES + a:S.RES + b] for p in programs}) != 1]
    if any(p[S.RES + 0xFE:S.RES + 0x100] != b"\x60\x0d" for p in programs):
        different.append((f"{name}: the sequence does not complete", "", ""))
    if block and programs[0][S.BUF:S.BUF + 2048] != programs[1][S.BUF:S.BUF + 2048]:
        different.append((f"{name}: the disc block", "", ""))
    return different


BRAM = ("bram", "bram_mutate")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--local", required=True, type=pathlib.Path)
    ap.add_argument("--tool", required=True, type=pathlib.Path)
    ap.add_argument("--report", type=pathlib.Path)
    ap.add_argument("--results", type=pathlib.Path, help="the committed results file to update (a run of every case)")
    ap.add_argument("--variant", default="us110", help="which original BIOS of <local>/variants.json")
    ap.add_argument("--reuse-native", action="store_true", help="compare with the native dumps of the last run (they depend on the variant's firmware profile only)")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--details", action="store_true", help="print both sides of a difference (local diagnosis only)")
    ap.add_argument("case", nargs="*")
    args = ap.parse_args(argv)
    local, tool = args.local.resolve(), args.tool.resolve()
    F.IP_PREFIX = (local / "security-us.bin").read_bytes()
    variant = P.Variant(local, args.variant)
    more = (local, tool, variant, args.reuse_native)
    names = args.case or list(CASES)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(names, pool.map(lambda n: run_case(n, *more) if n in CASES else None, names)))
    for name in (n for n in (args.case or BRAM) if n in BRAM):
        results[name] = run_bram(name, *more)
    for name in (n for n in (args.case or SERVICES) if n in SERVICES):
        results[name] = run_service(name, *more)
    rows = [{"case": n, "verdict": "not_comparable", "reason": P.NOT_STARTED} if d is None else {"case": n, "verdict": "different" if d else "equal", **({"differences": [x[0] for x in d]} if d else {})} for n, d in results.items()]
    for row in rows:
        print(json.dumps(row))
        if args.details:
            for what, a, b in results[row["case"]] or ():
                print("   ", what, "\n      reference", a, "\n      native   ", b)
    count = {v: sum(r["verdict"] == v for r in rows) for v in ("equal", "different", "not_comparable")}
    bios = variant.bios.read_bytes()
    if args.report:
        args.report.write_text(json.dumps({"schema": 1, "reference": {"bios_sha256": hashlib.sha256(bios).hexdigest(), "machine": "Genesis Plus GX"}, "cases": len(rows), "verdicts": count, "results": rows}, indent=1) + "\n")
    if args.results and not args.case:
        P.write_results(args.results, "cdbios", rows, variant)
    print(json.dumps({"cases": len(rows), **count}))
    return 1 if count["different"] else 0


if __name__ == "__main__":
    sys.exit(main())
