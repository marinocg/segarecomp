#!/usr/bin/env python3
"""SEG-154 (ADR 0368): project-authored discs for the native Sega CD firmware's drive, subcode, _CDBOOT and restart services. Stdlib only; no BIOS or commercial byte.

Disc: track 1 data (48 sectors), track 2 audio at LBA 48-347, track 3 audio with a pause (INDEX 00, in the file) at 348-422 and INDEX 01 at 423-572; lead-out 573.
The SP stores its results in PRG RAM at RES (words and longs, see each case) and $600D at RES + $FE when its sequence completed.

Cases:
  scan        MSCPLAY {2}; MSCSCANFF for a while, MSCSCANOFF (plays on); MSCPAUSEON; MSCSCANFR from the pause, MSCSCANOFF (paused again). _CDSTAT's first word after each step at RES + 2k.
  standby     CDBPAUSE $1194 (60 s); MSCPLAY {2}, MSCPAUSEON (+$00 status), 62 s later (+$02 status), MSCPAUSEOFF (+$04 status); then CDBPAUSE $1000: the typed invalid request.
  toc_mixed   CDBTOCWRITE of early starts for tracks 2 and 3, then DRVINIT {1, 2}: the disc's own track 2 comes back behind the written track 3; CDBTOCREAD 2, 3 (+$04, +$0C), then 40 frames.
  tocwrite    DRVINIT {1, 1}: the TOC of track 1 only; CDBTOCREAD 2 (+$00 carry); CDBTOCWRITE of tracks 2 and 3; CDBTOCREAD 2, 3 (+$04 D0, +$08 D1.B, +$0C D0, +$10 D1.B); MSCPLAY {3} plays; then a
              table whose track 3 does not come after track 2: the typed invalid request.
  subcode     SCDPQ / SCDPQL / SCDREAD before any code (+$00, +$02, +$04 carries); SCDSTART {2}, MSCPLAYT inside track 2 shortly before track 3's pause; 160 Q codes by SCDPQ at QBUF; SCDPQL at QLAST;
              A0 after a call (+$08); SCDSTAT (+$0C D0, +$10 D1); a stall that fills the queue, SCDSTAT (+$14 D1); SCDSTOP, SCDREAD (+$18 carry).
  cdboot, cdboot_boot   _CDBOOT: CBTINIT; CBTCHKSTAT (+$00 carry, +$02 D0.W); CBTCHKDISC (+$04 carry) twice (+$06 carry; the second starts again); CBTINT per frame until CBTCHKSTAT answers (+$08 D0.W, +$0A calls); the block at BUF.
              cdboot_boot: the disc's identifier is SEGABOOTDISC.
  tray        CBTOPENDISC (+$00 carry), CBTINT per frame until CBTOPENSTAT is complete; CDBSTAT (+$02); CDBTOCREAD 1 (+$04 carry); CBTCHKDISC, CBTINT per frame until it answers (+$06 D0.W) - which needs
              the program option --tray-close.
  restart     the IP leaves marks in work RAM, video RAM, colour RAM and 1M Word RAM and returns to the firmware by the _reset slot, then by $284, then by $280; at the fourth boot it stores what it found
              (RESULT + 2k) and stops. The SP counts its starts in PRG RAM at STARTS, which no boot clears.
  subreset    the IP resets the sub alone while its program reads the disc; the program starts again (STARTS) and its read completes.

usage: sega_cd_native_services_fixture.py build --case CASE --out DIR   -> DIR/disc.cue and its tracks; prints expected JSON
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

F.BIOS_HEADER = True
import sega_cd_native_firmware_fixture as N  # noqa: E402

CASES = ("scan", "standby", "tocwrite", "toc_race", "toc_mixed", "subcode", "cdboot", "cdboot_boot", "tray", "restart", "subreset")
TRACK2, TRACK2_N = N.SECTORS, 300
PAUSE3, TRACK3_N = 75, 150
TRACK3 = TRACK2 + TRACK2_N + PAUSE3
LEADOUT = TRACK3 + TRACK3_N
CDBOOT = 0x5F1C
RES, QBUF, QLAST, BUF = 0x008200, 0x030000, 0x031000, 0x010000
STARTS = 0x070000
Q_COUNT = 160
Q_FROM = TRACK2 + TRACK2_N - 40
call, request, request_word, wait_idle, carry_to, stall, wait_cdstat = N.call, N.request, N.request_word, N.wait_idle, N.carry_to, N.stall, N.wait_cdstat


def boot_call(code, fn):
    code.move("w", F.imm(fn), F.d(0))
    code.jsr(F.absl(CDBOOT))


def status_to(code, at):
    call(code, 0x0081)
    code.move("w", F.absl(N.CDSTAT), F.absl(RES + at))


def frames(code, tag, n):
    code.move("w", F.imm(n - 1), F.d(5))
    code.label(tag)
    code.jsr(F.absl(N.WAITVSYNC))
    code.dbra(5, tag)


def scan_main(code):
    wait_idle(code, "toc0")
    request_word(code, 0x0011, 2)
    wait_idle(code, "w1")
    wait_cdstat(code, "playing", 0, 0x01)
    request(code, 0x0005)
    wait_idle(code, "w2")
    frames(code, "f1", 8)
    status_to(code, 0)
    request(code, 0x0007)
    wait_idle(code, "w3")
    frames(code, "f2", 4)
    status_to(code, 2)
    request(code, 0x0003)
    wait_idle(code, "w4")
    frames(code, "f3", 4)
    request(code, 0x0006)
    wait_idle(code, "w5")
    frames(code, "f4", 4)
    status_to(code, 4)
    request(code, 0x0007)
    wait_idle(code, "w6")
    frames(code, "f5", 4)
    status_to(code, 6)


def standby_main(code):
    wait_idle(code, "toc0")
    code.move("w", F.imm(0x1194), F.d(1))
    call(code, 0x0084)
    request_word(code, 0x0011, 2)
    wait_idle(code, "w1")
    wait_cdstat(code, "playing", 0, 0x01)
    request(code, 0x0003)
    wait_idle(code, "w2")
    frames(code, "f1", 8)
    status_to(code, 0)
    code.move("l", F.absl(N.CDSTAT + 8), F.absl(RES + 8))
    frames(code, "f2", 3720)
    status_to(code, 2)
    request(code, 0x0004)
    wait_idle(code, "w3")
    wait_cdstat(code, "again", 0, 0x01)
    status_to(code, 4)
    frames(code, "f3", 4)
    call(code, 0x0081)
    code.move("l", F.absl(N.CDSTAT + 8), F.absl(RES + 12))


def drvinit(code, first, last, tag):
    code.move("w", F.imm((first << 8) | last), F.absl(N.PARAM))
    code.lea(F.absl(N.PARAM), 0)
    call(code, 0x0010)
    wait_idle(code, tag)


def tocread_to(code, track, at):
    code.move("w", F.imm(track), F.d(1))
    call(code, 0x0083)
    code.move("l", F.d(0), F.absl(RES + at))
    code.move("b", F.d(1), F.absl(RES + at + 4))


def tocwrite_main(code):
    wait_idle(code, "toc0")
    drvinit(code, 1, 1, "w1")
    code.move("w", F.imm(2), F.d(1))
    call(code, 0x0083)
    carry_to(code, "none", F.absl(RES))
    for i, v in enumerate((N.bcd_time(TRACK2) | 2, N.bcd_time(TRACK3) | 3, 0xFFFFFFFF)):
        code.move("l", F.imm(v), F.absl(N.PARAM + 4 * i))
    code.lea(F.absl(N.PARAM), 0)
    call(code, 0x0082)
    tocread_to(code, 2, 4)
    tocread_to(code, 3, 12)
    request_word(code, 0x0011, 3)
    wait_idle(code, "w2")
    wait_cdstat(code, "playing", 0, 0x01)
    frames(code, "f1", 6)
    request(code, 0x0002)
    wait_idle(code, "w3")


def toc_race_main(code):
    """CDBTOCWRITE of the disc's own track 2 while a second DRVINIT reads the table again; then CDBTOCREAD 1..3 (+$00, +$08, +$10: D0, D1.B)."""
    wait_idle(code, "toc0")
    drvinit(code, 1, 0xFF, "i")
    code.move("w", F.imm(0x01FF), F.absl(N.PARAM))
    code.lea(F.absl(N.PARAM), 0)
    call(code, 0x0010)
    frames(code, "d", 3)
    code.move("l", F.imm(N.bcd_time(TRACK2) | 2), F.absl(N.PARAM + 8))
    code.move("l", F.imm(0xFFFFFFFF), F.absl(N.PARAM + 12))
    code.lea(F.absl(N.PARAM + 8), 0)
    call(code, 0x0082)
    frames(code, "w", 40)
    for track in (1, 2, 3):
        tocread_to(code, track, 8 * (track - 1))


def toc_mixed_main(code):
    wait_idle(code, "toc0")
    drvinit(code, 1, 0xFF, "w1")
    frames(code, "f0", 30)
    for i, v in enumerate((N.bcd_time(20) | 2, N.bcd_time(30) | 3, 0xFFFFFFFF)):
        code.move("l", F.imm(v), F.absl(N.PARAM + 4 * i))
    code.lea(F.absl(N.PARAM), 0)
    call(code, 0x0082)
    drvinit(code, 1, 2, "w2")
    frames(code, "f2", 30)
    tocread_to(code, 2, 4)
    tocread_to(code, 3, 12)
    frames(code, "f1", 40)


def subcode_main(code):
    wait_idle(code, "toc0")
    code.lea(F.absl(BUF), 0)
    call(code, 0x008E)                                            # SCDINIT
    for k, fn in enumerate((0x0093, 0x0094, 0x0092)):
        code.lea(F.absl(QLAST), 0)
        call(code, fn)
        carry_to(code, "empty%d" % k, F.absl(RES + 2 * k))
    code.move("w", F.imm(2), F.d(1))
    call(code, 0x008F)                                            # SCDSTART: P and Q
    request(code, 0x0014, N.bcd_time(Q_FROM))                     # MSCPLAYT
    code.lea(F.absl(QBUF), 0)
    code.move("w", F.imm(Q_COUNT - 1), F.d(6))
    code.label("next")
    call(code, 0x0093)                                            # SCDPQ: A0 advances by 12 with each code
    code.bcc("cs", "next")
    code.dbra(6, "next")
    code.move("l", F.a(0), F.absl(RES + 8))
    code.lea(F.absl(QLAST), 0)
    call(code, 0x0094)                                            # SCDPQL
    call(code, 0x0091)                                            # SCDSTAT
    code.move("l", F.d(0), F.absl(RES + 12))
    code.move("l", F.d(1), F.absl(RES + 16))
    frames(code, "f1", 30)                                        # about 37 sectors: the queue overflows
    call(code, 0x0091)
    code.move("l", F.d(1), F.absl(RES + 20))
    call(code, 0x0090)                                            # SCDSTOP
    call(code, 0x0092)
    carry_to(code, "nopack", F.absl(RES + 24))


def until_checked(code, tag):
    """CBTINT per frame until CBTCHKSTAT answers; D3 counts the frames."""
    code.moveq(0, 3)
    code.label(tag)
    code.jsr(F.absl(N.WAITVSYNC))
    boot_call(code, 1)
    code.quick("add", "w", 1, F.d(3))
    boot_call(code, 5)
    code.bcc("cs", tag)


def cdboot_main(code):
    wait_idle(code, "toc0")
    boot_call(code, 0)
    boot_call(code, 5)
    code.move("w", F.d(0), F.absl(RES + 2))
    boot_call(code, 5)
    carry_to(code, "c0", F.absl(RES))
    code.lea(F.absl(BUF), 0)
    boot_call(code, 4)
    carry_to(code, "c1", F.absl(RES + 4))
    boot_call(code, 4)
    carry_to(code, "c2", F.absl(RES + 6))
    until_checked(code, "chk")
    code.move("w", F.d(0), F.absl(RES + 8))
    code.move("w", F.d(3), F.absl(RES + 10))


def tray_main(code):
    wait_idle(code, "toc0")
    boot_call(code, 0)
    boot_call(code, 2)
    carry_to(code, "c0", F.absl(RES))
    code.label("opening")
    code.jsr(F.absl(N.WAITVSYNC))
    boot_call(code, 1)
    boot_call(code, 3)
    code.bcc("cs", "opening")
    status_to(code, 2)
    code.move("w", F.imm(1), F.d(1))
    call(code, 0x0083)
    carry_to(code, "c1", F.absl(RES + 4))
    code.move("w", F.imm(0x600D), F.absl(RES + 0xFC))             # the tray is open: what a run without --tray-close reaches
    code.lea(F.absl(BUF), 0)
    boot_call(code, 4)
    until_checked(code, "chk")
    code.move("w", F.d(0), F.absl(RES + 6))


def subreset_main(code):
    wait_idle(code, "toc0")
    request(code, 0x0020, 16, 8)
    code.move("b", F.imm(3), F.absl(N.GA_SUB + 0x04))
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(N.HDR), 3)
    N.read_block(code, "b0")
    code.move("w", F.absl(STARTS + 2), F.absl(N.GA_SUB + 0x24))   # COMSTAT2: this start has read its first block
    for k in range(1, 8):
        N.read_block(code, "b%d" % k)


def sp_program(case):
    code = F.Asm(0x6000 + 0x28)
    code.label("init")
    code.immop("add", "l", 1, F.absl(STARTS))
    code.rts()
    code.label("main")
    mains = {"scan": scan_main, "standby": standby_main, "tocwrite": tocwrite_main, "toc_race": toc_race_main, "toc_mixed": toc_mixed_main, "subcode": subcode_main, "cdboot": cdboot_main, "cdboot_boot": cdboot_main, "tray": tray_main,
             "subreset": subreset_main}
    if case in mains:
        mains[case](code)
    code.move("w", F.imm(0x600D), F.absl(RES + 0xFE))
    if case == "standby":
        code.move("w", F.imm(0x1000), F.d(1))
        call(code, 0x0084)
    if case == "tocwrite":
        drvinit(code, 1, 1, "w9")
        code.move("l", F.imm(N.bcd_time(TRACK2) | 3), F.absl(N.PARAM))   # track 3 where track 2 starts
        code.move("l", F.imm(0), F.absl(N.PARAM + 4))
        code.lea(F.absl(N.PARAM), 0)
        call(code, 0x0082)
    code.bra("end")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 0xFE))
    code.label("end")
    if case == "restart":                                         # 1M Word RAM, sound channels on and the decoder running: what a restart must undo
        code.move("w", F.absl(STARTS + 2), F.absl(N.GA_SUB + 0x24))
        code.move("b", F.imm(0x00), F.absl(0xFF0011))
        request(code, 0x0017, 16)
        code.move("b", F.imm(0x04), F.absl(N.GA_SUB + 0x03))
    code.move("w", F.imm(0x5A5A), F.absl(N.GA_SUB + 0x22))
    code.stop(0x2700)
    code.label("int2")
    code.rts()
    body = code.assemble()
    base = 0x6000 + 0x20
    table = b"".join(struct.pack(">H", o) for o in [code.labels[k] - base for k in ("init", "main", "int2")] + [0])
    size = 0x20 + len(table) + len(body)
    return b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIIII", 0x0100, 0, 0, size, 0x20, 0) + table + body


MARK = 0xFF8000           # restart: a work RAM word the program leaves


def ip_program(case):
    m = F.Asm(F.ip_base())
    if not F.IP_PREFIX:                                           # a real security block has called it with its own arguments
        m.jsr(F.absl(0x000364))
    if case == "restart":
        m.move("w", F.absl(MARK), F.d(5))                         # what this boot found, before anything is written
        m.move("l", F.imm(0x10000000), F.absl(0xC00004))          # VRAM $1000
        m.move("w", F.absl(0xC00000), F.d(6))
        m.move("l", F.imm(0x00020020), F.absl(0xC00004))          # CRAM 1
        m.move("w", F.absl(0xC00000), F.d(7))
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(N.GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    if case == "restart":
        m.immop("cmp", "w", 4, F.absl(N.GA_MAIN + 0x24))
        m.bcc("eq", "last")
        m.move_sr(0x2700)
        m.move("w", F.imm(0x1234), F.absl(MARK))
        m.move("l", F.imm(0x50000000), F.absl(0xC00004))
        m.move("w", F.imm(0x5678), F.absl(0xC00000))
        m.move("l", F.imm(0xC0020000), F.absl(0xC00004))
        m.move("w", F.imm(0x0EEE), F.absl(0xC00000))
        m.immop("cmp", "w", 1, F.absl(N.GA_MAIN + 0x24))
        m.bcc("eq", "slot")
        m.immop("cmp", "w", 2, F.absl(N.GA_MAIN + 0x24))
        m.bcc("eq", "reset")
        m.jsr(F.absl(0x000280))
        m.label("slot")
        m.jsr(F.absl(0xFFFD00))
        m.label("reset")
        m.jsr(F.absl(0x000284))
        m.label("last")
        for k, reg in enumerate((5, 6, 7)):
            m.move("w", F.d(reg), F.absl(N.RESULT + 2 * k))
    if case == "subreset":
        m.label("first")
        m.immop("cmp", "w", 1, F.absl(N.GA_MAIN + 0x24))
        m.bcc("ne", "first")
    m.move("w", F.imm(0x2222), F.absl(N.RESULT + 8))
    if case == "subreset":
        m.move("w", F.absl(N.GA_MAIN + 0x24), F.absl(N.RESULT + 6))
    m.move("b", F.imm(0xA5), F.absl(N.DONE))
    m.stop(0x2700)
    return m.assemble()


def ip_subreset():
    """The sub has read its first block: main resets it, releases it, and waits for the second start's first block and its end."""
    m = F.Asm(F.ip_base())
    if not F.IP_PREFIX:                                           # a real security block has called it with its own arguments
        m.jsr(F.absl(0x000364))
    m.label("first")
    m.immop("cmp", "w", 1, F.absl(N.GA_MAIN + 0x24))
    m.bcc("ne", "first")
    m.move("b", F.imm(0x00), F.absl(N.GA_MAIN + 0x01))            # SRES = 0
    m.move("w", F.imm(200), F.d(0))
    m.label("hold")
    m.dbra(0, "hold")
    m.move("b", F.imm(0x01), F.absl(N.GA_MAIN + 0x01))            # SRES = 1
    m.label("second")
    m.immop("cmp", "w", 2, F.absl(N.GA_MAIN + 0x24))
    m.bcc("ne", "second")
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(N.GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(N.RESULT + 8))
    m.move("b", F.imm(0xA5), F.absl(N.DONE))
    m.stop(0x2700)
    return m.assemble()


def q_code(lba):
    """The Q channel (mode 1) and P flag of a sector, from the Red Book description, as SCDPQ's 12 bytes."""
    if lba < TRACK2:
        track, start, control = 1, 0, 4
    elif lba < TRACK2 + TRACK2_N:
        track, start, control = 2, TRACK2, 0
    else:
        track, start, control = 3, TRACK3, 0
    rel, absolute = abs(lba - start), lba + 150
    msf = lambda v: [F.bcd(v // 4500), F.bcd(v // 75 % 60), F.bcd(v % 75)]
    return bytes([(control << 4) | 1, F.bcd(track), 0 if lba < start else 1, *msf(rel), 1 if lba < start else 0, *msf(absolute), 0, 0])


def build(case, out):
    ip = ip_subreset() if case == "subreset" else ip_program(case)
    sp = sp_program(case)
    area, _ = F.system_area(ip, sp, case.upper()[:11])
    area = bytearray(area)
    if case == "cdboot_boot":
        area[0:16] = b"SEGABOOTDISC    "
    users = [bytes(area[i * 2048:(i + 1) * 2048]) for i in range(16)] + [N.user_data(lba) for lba in range(16, N.SECTORS)]
    out.mkdir(parents=True, exist_ok=True)
    (out / "track01.bin").write_bytes(b"".join(users))
    (out / "track02.bin").write_bytes(b"".join(N.audio_sector(TRACK2 + i) for i in range(TRACK2_N)))
    (out / "track03.bin").write_bytes(b"\x55" * 2352 * PAUSE3 + b"".join(N.audio_sector(TRACK3 + i) for i in range(TRACK3_N)))
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\nFILE "track02.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n'
                                  'FILE "track03.bin" BINARY\n  TRACK 03 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:01:00\n', newline="\n")
    return {"case": case, "res": RES, "qbuf": QBUF, "qlast": QLAST, "buf": BUF, "starts": STARTS, "result": N.RESULT, "done": N.DONE, "track2": TRACK2, "track2_end": TRACK2 + TRACK2_N, "track3": TRACK3,
            "leadout": LEADOUT, "q_from": Q_FROM, "q": [q_code(lba).hex() for lba in range(Q_FROM, LEADOUT)], "q_count": Q_COUNT, "toc2": N.bcd_time(TRACK2) | 2, "toc3": N.bcd_time(TRACK3) | 3,
            "block0": users[0].hex(), "blocks": b"".join(users[16:24]).hex()}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build",))
    ap.add_argument("--case", required=True, choices=CASES)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    args = ap.parse_args(argv)
    print(json.dumps(build(args.case, args.out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
