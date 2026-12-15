#!/usr/bin/env python3
"""SEG-154-T002 (ADR 0365): project-authored synthetic discs for the native Sega CD firmware. Stdlib only; no BIOS or commercial byte.

The disc's IP and SP are written against the documented firmware ABI, not against a BIOS-specific layout: the SP starts with the documented
module header ("MAIN-SUBCPU", start offset to a jump-offset table of usercall entries), the IP runs at $FF0000.

Cases:
  boot        IP marks main work RAM, waits for the SP's main routine to publish COMSTAT1 = $5A5A, writes DONE, stops. SP: usercall0 marks PRG
              RAM $8000, usercall1 publishes COMSTAT1 and stops. Expected: both markers, DONE, the firmware placed IP/SP from the disc.
  large_ip    the same with an IP area that spills into sector 1 and the SP at $1000 (the larger-security-block header form).
  not_bootable  sector 0 lacks the disc identification: the firmware must refuse with FW_BOOT_NOT_BOOTABLE (a firmware fault, no game code runs).
  bad_sp      the SP descriptor's size is absurd (larger than PRG RAM): FW_BOOT_BAD_HEADER.
  bad_sp_table  the SP header's start offset points outside the module: FW_BOOT_SP_INVALID.
  cdbios      (SEG-154-T003/T004) the SP's main routine uses the documented CD-BIOS calls the way a game does: DRVINIT {1,$FF} then CDBCHK until done,
              CDBTOCREAD track 1, ROMREADN {16, 4} with the CDC destination set to the sub CPU and CDCSTAT / CDCREAD / CDCTRN / CDCACK per
              block into PRG RAM, CDBCHK until done, FDRSET $0200, CDBSTAT. Expected: the four blocks' user data and headers in PRG RAM, the TOC
              answer, the CDBSTAT table address, then the handshake.
  cdrom       (SEG-154-T004) the other CD-ROM / CDC / LED / drive calls: LEDSET, CDCSETMODE $000C, ROMSEEK {20}, ROMREAD {20} for one block, ROMPAUSEON,
              ROMPAUSEOFF and the next block, ROMREADE {22, 23} for two blocks, CDCSTOP, CDCSTART and one block (whatever the drive delivers next:
              the caller checks its header), MSCSTOP, CDBSTAT. Expected: blocks 20, 21, 22, 23 and a block whose data matches its own header,
              the LED mode and the drive stopped in _CDSTAT.
  kernel      (SEG-154-T003) the kernel's interrupt processing under load: the SP's init installs its own level-3 handler by rewriting the
              documented _LEVEL3 jump slot ($5F82) and its usercall2 counts level-2 interrupts; main starts the timer (IEN3 added with OR,
              as documented) and runs the cdbios read sequence while the IP raises IFL2 three times. Expected: 5 timer interrupts through the
              guest slot, 3 level-2 usercalls, _INT2FLAG counting, and the read data intact (levels 2, 3, 4 and 5 interleave).
  ring        (SEG-154-T003/T004 validation) DRVINIT {$81, $FF} (auto-play track 1), CDBSTAT after the documented settle, then ROMREAD {16},
              a stall of many drive ticks without reading (the kernel must hold the drive without losing a block), then 16 blocks.
  bad_selector  the SP's main routine calls _CDBIOS with an undocumented selector ($0001): the typed firmware fault (unknown selector).

usage: sega_cd_native_firmware_fixture.py build --case CASE --out DIR [--variant cooked|raw]   -> DIR/disc.cue, DIR/track01.bin; prints expected JSON
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

RESULT = 0xFFC000          # main work RAM result block (IP)
DONE = RESULT + 0xFE
SUB_MARK = 0x008000        # PRG RAM marker (SP)
GA_MAIN, GA_SUB = 0xA12000, 0xFF8000
SECTORS = 48
STRIDE = 2336             # CDCTRN advances A0 by the documented $920 bytes per block
CASES = ("boot", "large_ip", "not_bootable", "bad_sp", "bad_sp_table", "cdbios", "cdrom", "kernel", "ring", "bad_selector")
RING_FIRST, RING_COUNT = 16, 16
COUNT3, COUNT2 = 0x008300, 0x008302
CDBIOS = 0x5F22
BUF, HDR, PARAM, RES = 0x010000, 0x020000, 0x008100, 0x008200   # PRG RAM: read buffer, headers, request tables, results
READ_FIRST, READ_COUNT = 16, 4


def ip_program(pad, ifl2=0):
    m = F.Asm(0xFF0000)
    m.move("w", F.imm(0x1111), F.absl(RESULT))
    if ifl2:
        m.move("w", F.imm(ifl2 - 1), F.d(2))
        m.label("pulse")
        m.move("b", F.imm(0x01), F.absl(GA_MAIN))                # IFL2: level 2 to the sub
        m.label("acked")
        m.btst(0, F.absl(GA_MAIN))
        m.bcc("ne", "acked")
        m.dbra(2, "pulse")
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))      # COMSTAT1
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(RESULT + 2))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    code = m.assemble()
    return code + bytes(pad)


def call(code, fn):
    code.move("w", F.imm(fn), F.d(0))
    code.jsr(F.absl(CDBIOS))


def cdbios_main(code):
    """The CD-BIOS sequence a game's SP performs (documented calling conventions only)."""
    code.move("w", F.imm(0x01FF), F.absl(PARAM))                 # DRVINIT {startTNO 1, endTNO $FF}
    code.lea(F.absl(PARAM), 0)
    call(code, 0x0010)
    code.label("toc")
    call(code, 0x0080)                                            # CDBCHK: carry set while busy
    code.bcc("cs", "toc")
    code.move("w", F.imm(1), F.d(1))
    call(code, 0x0083)                                            # CDBTOCREAD track 1
    code.move("l", F.d(0), F.absl(RES))
    code.move("b", F.d(1), F.absl(RES + 4))
    code.move("l", F.imm(READ_FIRST), F.absl(PARAM + 4))           # ROMREADN {sector, count}
    code.move("l", F.imm(READ_COUNT), F.absl(PARAM + 8))
    code.lea(F.absl(PARAM + 4), 0)
    call(code, 0x0020)
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))               # CDC destination (DD): sub CPU read
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    code.move("w", F.imm(READ_COUNT - 1), F.d(5))
    code.label("block")
    call(code, 0x008A)                                            # CDCSTAT
    code.bcc("cs", "block")
    call(code, 0x008B)                                            # CDCREAD
    code.bcc("cs", "block")
    code.move("l", F.a(2), F.a(0))
    code.move("l", F.a(3), F.a(1))
    call(code, 0x008C)                                            # CDCTRN
    code.bcc("cs", "fail")
    code.move("l", F.a(0), F.a(2))
    code.move("l", F.a(1), F.a(3))
    call(code, 0x008D)                                            # CDCACK
    code.dbra(5, "block")
    code.label("idle")
    call(code, 0x0080)
    code.bcc("cs", "idle")
    code.move("w", F.imm(0x0200), F.d(1))
    call(code, 0x0085)                                            # FDRSET
    call(code, 0x0081)                                            # CDBSTAT (after FDRSET: the table shows the new volume)
    code.move("l", F.a(0), F.absl(RES + 8))
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def read_block(code, tag):
    """CDCSTAT / CDCREAD / CDCTRN / CDCACK for one block into (A2) with its header at (A3); A2/A3 advance."""
    code.label(tag)
    call(code, 0x008A)
    code.bcc("cs", tag)
    call(code, 0x008B)
    code.bcc("cs", tag)
    code.move("l", F.a(2), F.a(0))
    code.move("l", F.a(3), F.a(1))
    call(code, 0x008C)
    code.bcc("cs", "fail")
    code.move("l", F.a(0), F.a(2))
    code.move("l", F.a(1), F.a(3))
    call(code, 0x008D)


def wait_idle(code, tag):
    code.label(tag)
    call(code, 0x0080)
    code.bcc("cs", tag)


def request(code, fn, *longs):
    for i, v in enumerate(longs):
        code.move("l", F.imm(v), F.absl(PARAM + 4 * i))
    code.lea(F.absl(PARAM), 0)
    call(code, fn)


def cdrom_main(code):
    code.move("w", F.imm(0x0005), F.d(1))
    call(code, 0x0095)                                            # LEDSET mode 5
    code.move("w", F.imm(0x000C), F.d(1))
    call(code, 0x0096)                                            # CDCSETMODE: Mode 1, deliver error blocks, re-read
    wait_idle(code, "toc")                                        # the kernel's initial TOC read
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))               # CDC destination (DD): sub CPU read
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    request(code, 0x0018, 20)                                     # ROMSEEK 20
    wait_idle(code, "seek")
    request(code, 0x0017, 20)                                     # ROMREAD 20
    read_block(code, "b20")
    request(code, 0x0008)                                         # ROMPAUSEON
    wait_idle(code, "pause")
    call(code, 0x0081)                                            # CDBSTAT while paused: rom status byte
    code.lea(F.absl(0x5E81), 1)
    code.move("b", ("ind", 1), F.absl(RES + 16))
    request(code, 0x0009)                                         # ROMPAUSEOFF
    read_block(code, "b21")
    request(code, 0x0021, 22, 23)                                 # ROMREADE 22..23
    read_block(code, "b22")
    read_block(code, "b23")
    call(code, 0x0089)                                            # CDCSTOP
    request(code, 0x0017, 17)                                     # ROMREAD 17: the drive plays again ...
    wait_idle(code, "replay")
    call(code, 0x0089)                                            # ... CDCSTOP: no data kept ...
    call(code, 0x0087)                                            # ... CDCSTART: the next block, whichever it is
    read_block(code, "bany")
    call(code, 0x0089)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "stop")
    call(code, 0x0081)                                            # CDBSTAT
    code.move("l", F.a(0), F.absl(RES + 8))
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def ring_main(code):
    code.move("w", F.imm(0x81FF), F.absl(PARAM))                 # DRVINIT {$81: auto-play track 1, $FF}
    code.lea(F.absl(PARAM), 0)
    call(code, 0x0010)
    wait_idle(code, "drvinit")
    code.label("seeking")                                         # auto-play: the drive seeks, then plays
    call(code, 0x0081)
    code.move("b", ("ind", 0), F.absl(RES + 18))
    code.immop("cmp", "b", 0x08, F.absl(RES + 18))
    code.bcc("eq", "seeking")                  # drive status byte after the settle (auto-play: playing)
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    request(code, 0x0017, RING_FIRST)                             # ROMREAD (continuous)
    code.move("w", F.imm(15), F.d(6))                             # stall: many drive ticks without taking a block
    code.label("stall_o")
    code.move("w", F.imm(0xFFFF), F.d(7))
    code.label("stall_i")
    code.dbra(7, "stall_i")
    code.dbra(6, "stall_o")
    code.move("w", F.imm(RING_COUNT - 1), F.d(5))
    code.label("rblock")
    read_block(code, "rb")
    code.dbra(5, "rblock")
    call(code, 0x0089)
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def sp_program(bad_table=False, case="boot"):
    table_offset = 0x20
    code = F.Asm(0x6000 + table_offset + 8)
    code.label("init")
    code.move("w", F.imm(0x3333), F.absl(SUB_MARK))
    if case == "kernel":
        code.clr("w", F.absl(COUNT3))
        code.clr("w", F.absl(COUNT2))
        code.move("w", F.imm(0x4EF9), F.absl(0x5F82))               # _LEVEL3 slot: JMP int3 (the documented way to own a level)
        code.move("l", F.imm("int3"), F.absl(0x5F84))
    code.rts()
    code.label("main")
    if case == "kernel":
        code.move("b", F.imm(9), F.absl(GA_SUB + 0x31))             # timer: every 10 x 384 sub cycles
        code.immop("or", "b", 0x08, F.absl(GA_SUB + 0x33))          # IEN3, keeping the kernel's IEN2/IEN4
    if case in ("cdbios", "kernel"):
        cdbios_main(code)
    if case == "kernel":
        code.label("w3")
        code.immop("cmp", "w", 5, F.absl(COUNT3))
        code.bcc("cs", "w3")
        code.label("w2")
        code.immop("cmp", "w", 3, F.absl(COUNT2))
        code.bcc("cs", "w2")
    if case == "cdrom":
        cdrom_main(code)
    if case == "ring":
        ring_main(code)
    if case == "bad_selector":
        call(code, 0x0001)
    code.move("w", F.imm(0x4444), F.absl(SUB_MARK + 2))
    code.move("w", F.imm(0x5A5A), F.absl(GA_SUB + 0x22))     # COMSTAT1
    code.stop(0x2700)
    code.label("int2")
    if case == "kernel":
        code.quick("add", "w", 1, F.absl(COUNT2))
    code.rts()
    if case == "kernel":
        code.label("int3")
        code.quick("add", "w", 1, F.absl(COUNT3))
        code.immop("cmp", "w", 5, F.absl(COUNT3))
        code.bcc("ne", "int3_done")
        code.move("b", F.imm(0), F.absl(GA_SUB + 0x31))
        code.immop("and", "b", 0xF7, F.absl(GA_SUB + 0x33))
        code.label("int3_done")
        code.rte()
    body = code.assemble()
    base = 0x6000 + table_offset
    offsets = [code.labels[k] - base for k in ("init", "main", "int2")] + [0]
    table = b"".join(struct.pack(">H", o) for o in offsets)
    size = table_offset + len(table) + len(body)
    header = b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIII I", 0x0100, 0, 0, size, 0x7FF0 if bad_table else table_offset, 0)
    assert len(header) == table_offset
    return header + table + body


def user_data(lba):
    return bytes(((i * 7 + lba) & 0xFF) for i in range(2048))


def header(lba):
    msf = lba + 150
    return bytes([F.bcd(msf // 4500), F.bcd((msf // 75) % 60), F.bcd(msf % 75), 1])


def build(case, out, variant="cooked"):
    if case not in CASES:
        raise SystemExit(f"unknown case {case}")
    ip = ip_program(0x700 if case == "large_ip" else 0, ifl2=3 if case == "kernel" else 0)
    sp = sp_program(bad_table=(case == "bad_sp_table"), case=case)
    area, extents = F.system_area(ip, sp, case.upper()[:11])
    area = bytearray(area)
    if case == "not_bootable":
        area[0:16] = b"NOT A BOOT DISC "
    if case == "bad_sp":
        struct.pack_into(">I", area, 0x44, 0x00100000)
    users = [bytes(area[i * 2048:(i + 1) * 2048]) for i in range(16)] + [user_data(lba) for lba in range(16, SECTORS)]
    out.mkdir(parents=True, exist_ok=True)
    track = b"".join(F.raw_sector(lba, u) if variant == "raw" else u for lba, u in enumerate(users))
    (out / "track01.bin").write_bytes(track)
    mode = "MODE1/2352" if variant == "raw" else "MODE1/2048"
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\n' % mode, newline="\n")
    expect = {"case": case, "extents": extents, "ip": ip.hex(), "sp": sp.hex(), "result": RESULT, "done": DONE, "sub_mark": SUB_MARK,
              "boot_result": {"not_bootable": 0x8003, "bad_sp": 0x8004, "bad_sp_table": 0x8005}.get(case, 1)}
    if case in ("cdbios", "kernel"):
        lead = SECTORS + 150
        expect["cdbios"] = {"leadout": [F.bcd(lead // 4500), F.bcd((lead // 75) % 60), F.bcd(lead % 75)], "stride": STRIDE, "buf": BUF, "hdr": HDR, "res": RES, "data": b"".join(user_data(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "headers": b"".join(header(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "toc_track1": (F.bcd(0) << 24) | (F.bcd(2) << 16) | (F.bcd(0) << 8) | F.bcd(1), "track1_data": 0xFF,
                            "cdstat": 0x5E80, "ok": 0x600D}
    if case == "ring":
        expect["ring"] = {"buf": BUF, "hdr": HDR, "res": RES, "ok": 0x600D, "first": RING_FIRST, "count": RING_COUNT, "stride": STRIDE,
                          "data": {str(l): users[l][:2048].hex() for l in range(SECTORS)}, "playing": 0x01}
    if case == "kernel":
        expect["kernel"] = {"count3": COUNT3, "count2": COUNT2, "timer": 5, "int2": 3, "int2flag": 0x5EA4}
    if case == "cdrom":
        expect["cdrom"] = {"stride": STRIDE, "paused": 0x05, "buf": BUF, "hdr": HDR, "res": RES, "blocks": [20, 21, 22, 23], "cdstat": 0x5E80, "ok": 0x600D, "led": 5,
                           "data": {str(l): users[l].hex() for l in range(SECTORS)}, "headers": {header(l).hex(): l for l in range(SECTORS)}}
    if case == "bad_selector":
        expect["fault"] = {"cpu": "sub", "class": 2, "entry": CDBIOS, "selector": 1}
    return expect


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build",))
    ap.add_argument("--case", required=True, choices=CASES)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--variant", choices=("cooked", "raw"), default="cooked")
    args = ap.parse_args(argv)
    print(json.dumps(build(args.case, args.out, args.variant), sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
