#!/usr/bin/env python3
"""SEG-154-T009 (ADR 0371): a project-authored disc that measures the console it runs on, for the regional profiles of the native firmware. Stdlib only; no BIOS or commercial byte.

The IP runs at $FF0000 and leaves words at RESULT ($FFC000):
  +$10  the version register $A10001 (byte)            +$12  the VDP status word's low byte
  +$14  the register cache of VDP register 3           +$16  the ROM shape's region letter ($1F0)
  +$20  the ROM shape's profile name ($1A0, 16 bytes)
  +$30  level-2 interrupts the sub has seen after four vertical blanks under the DEFAULT V-INT handler (the sub's usercall2 counts in COMSTAT2)
  +$40  the 224-line display: the V counter's value at the vertical-blank flag's rise, the number of V counter changes to the next rise (= lines per frame), its value when the flag falls
  +$48  level-4 interrupts in that display's frame with register 10 = 0 (one per active line and one at the first blank line)
  +$50  across 100 vertical interrupts of a handler of its own: 75 Hz drive ticks (the sub's level-4 slot, hooked), timer interrupts (reload 255: every 98,304 sub cycles)
  +$54  LEDSET mode 0: after how many level-2 ticks the LEDs change the first and the second time
  +$60  (--v30) the 240-line display: the same three words as +$40, and its level-4 interrupts at +$68
Then VRAM $9E00-$FFFF is filled with $FFFF and CLEAR_TABLES is called; with --v30 plane A's row 29 (display lines 232-239, outside a 224-line display) becomes white. Main and sub stop for good.

usage: sega_cd_native_region_fixture.py build --out DIR --region J|U|E|JE|... [--v30 | --busreq idle|vsync|vsync-loop]
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

F.BIOS_HEADER = True
RESULT, DONE = 0xFFC000, 0xFFC0FE
GA_MAIN, GA_SUB = 0xA12000, 0xFF8000
VDP_DATA, VDP_CTRL, HV = 0xC00000, 0xC00004, 0xC00008
FRAMES = 100
HINTS, VINTS = 0xFFC100, 0xFFC102
SECTORS = 48


def flag_wait(m, name, want):
    m.label(name)
    m.move("w", F.absl(VDP_CTRL), F.d(1))
    m.btst(3, F.d(1))
    m.bcc("eq" if want else "ne", name)


def measure(m, tag, at, register1):
    """One whole frame between two rises of the vertical-blank flag, counted by the V counter; every line changes it."""
    m.move("w", F.imm(0x8100 | register1), F.absl(VDP_CTRL))
    for k in range(3):                                             # the display height is taken over at a vertical blank
        flag_wait(m, f"{tag}_low{k}", 0)
        flag_wait(m, f"{tag}_high{k}", 1)
    m.move("b", F.absl(HV), F.d(4))
    m.moveq(0, 3)
    m.move("b", F.d(4), F.d(3))
    m.move("w", F.d(3), F.absl(at))
    m.moveq(0, 5)
    for phase, want in (("blank", 0), ("active", 1)):              # until the flag falls, then until it rises
        m.label(f"{tag}_{phase}")
        m.move("b", F.absl(HV), F.d(0))
        m.alu("cmp", "b", F.d(4), 0)
        m.bcc("eq", f"{tag}_{phase}_same")
        m.move("b", F.d(0), F.d(4))
        m.quick("add", "w", 1, F.d(5))
        m.label(f"{tag}_{phase}_same")
        m.move("w", F.absl(VDP_CTRL), F.d(1))
        m.btst(3, F.d(1))
        m.bcc("eq" if want else "ne", f"{tag}_{phase}")
        if phase == "blank":
            m.moveq(0, 3)
            m.move("b", F.absl(HV), F.d(3))
            m.move("w", F.d(3), F.absl(at + 4))
    m.move("b", F.absl(HV), F.d(0))                                # the line on which the flag rose
    m.alu("cmp", "b", F.d(4), 0)
    m.bcc("eq", f"{tag}_whole")
    m.quick("add", "w", 1, F.d(5))
    m.label(f"{tag}_whole")
    m.move("w", F.d(5), F.absl(at + 2))
    # the line interrupts of one frame: level 4 alone, between the middles of two vertical blanks
    m.move("l", F.imm(0x80148A00), F.absl(VDP_CTRL))               # IE1, register 10 = 0
    flag_wait(m, f"{tag}_h_low", 0)
    flag_wait(m, f"{tag}_h_high", 1)
    m.move("w", F.imm(400), F.d(0))                                # about ten lines into the blank
    m.label(f"{tag}_h_in")
    m.dbra(0, f"{tag}_h_in")
    m.move_sr(0x2300)
    m.nop()
    m.nop()
    m.clr("w", F.absl(HINTS))
    m.label(f"{tag}_h_l")
    m.btst(3, F.absl(VDP_CTRL + 1))
    m.bcc("ne", f"{tag}_h_l")
    m.label(f"{tag}_h_h")
    m.btst(3, F.absl(VDP_CTRL + 1))
    m.bcc("eq", f"{tag}_h_h")
    m.move("w", F.imm(400), F.d(0))
    m.label(f"{tag}_h_out")
    m.dbra(0, f"{tag}_h_out")
    m.move_sr(0x2700)
    m.move("w", F.absl(HINTS), F.absl(at + 8))
    m.move("l", F.imm(0x80048AFF), F.absl(VDP_CTRL))


def ip_program(v30):
    m = F.Asm(F.ip_base())
    m.jsr(F.absl(0x000364))                                        # the startup presentation entry every disc's security block calls
    m.label("wait")                                                # V-INT is unmasked with the firmware's own handler in its slot
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move("w", F.imm(3), F.d(2))
    m.label("four")
    flag_wait(m, "four_low", 0)
    flag_wait(m, "four_high", 1)
    m.dbra(2, "four")
    m.move("w", F.imm(400), F.d(0))
    m.label("settle")
    m.dbra(0, "settle")
    m.move_sr(0x2700)
    m.move("w", F.absl(GA_MAIN + 0x24), F.absl(RESULT + 0x30))
    m.moveq(0, 0)
    m.move("b", F.absl(0xA10001), F.d(0))
    m.move("w", F.d(0), F.absl(RESULT + 0x10))
    m.move("w", F.absl(VDP_CTRL), F.d(0))
    m.immop("and", "w", 0x00FF, F.d(0))
    m.move("w", F.d(0), F.absl(RESULT + 0x12))
    m.move("w", F.absl(0xFFFDB4 + 6), F.absl(RESULT + 0x14))
    m.move("w", F.absl(0x0001F0), F.absl(RESULT + 0x16))
    for k in range(4):
        m.move("l", F.absl(0x0001A0 + 4 * k), F.absl(RESULT + 0x20 + 4 * k))
    m.lea(F.absl("hint"), 1)
    m.jsr(F.absl(0x000294))                                        # SET_HBLANK: the Gate Array's H-INT vector and the level-4 slot
    measure(m, "v28", RESULT + 0x40, 0x44)
    # 100 vertical interrupts against the clocks of the sub side
    m.move("l", F.imm("vint"), F.absl(0xFFFD08))
    m.move("w", F.imm(0x8164), F.absl(VDP_CTRL))
    m.clr("w", F.absl(VINTS))
    m.move_sr(0x2000)
    m.label("first")
    m.immop("cmp", "w", 2, F.absl(VINTS))                          # the second: the first may have been pending since before the unmasking, in the middle of a frame
    m.bcc("cs", "first")
    m.move("l", F.absl(GA_MAIN + 0x26), F.d(6))                   # drive ticks : timer interrupts at its end
    m.label("hundred")
    m.immop("cmp", "w", FRAMES + 2, F.absl(VINTS))
    m.bcc("cs", "hundred")
    m.move("l", F.absl(GA_MAIN + 0x26), F.d(7))
    m.move_sr(0x2700)
    m.alu("sub", "w", F.d(6), 7)                                   # the timer's difference, then the drive's
    m.move("w", F.d(7), F.absl(RESULT + 0x52))
    m.w(0x4846, 0x4847)                                            # SWAP D6 / SWAP D7
    m.alu("sub", "w", F.d(6), 7)
    m.move("w", F.d(7), F.absl(RESULT + 0x50))
    m.move("l", F.absl(GA_MAIN + 0x2A), F.absl(RESULT + 0x54))     # the LED pattern's two changes
    if v30:
        measure(m, "v30", RESULT + 0x60, 0x4C)
    m.move("w", F.imm(0x8F02), F.absl(VDP_CTRL))
    m.move("l", F.imm(0x5E000002), F.absl(VDP_CTRL))               # VRAM write at $9E00
    m.move("w", F.imm((0x10000 - 0x9E00) // 2 - 1), F.d(7))
    m.label("fill")
    m.move("w", F.imm(0xFFFF), F.absl(VDP_DATA))
    m.dbra(7, "fill")
    m.jsr(F.absl(0x0002A4))                                        # CLEAR_TABLES
    if v30:
        m.move("w", F.imm(0x814C), F.absl(VDP_CTRL))               # the library wrote register 1 back from its cache
        m.move("l", F.imm(0xC01E0000), F.absl(VDP_CTRL))           # colour 15: white
        m.move("w", F.imm(0x0EEE), F.absl(VDP_DATA))
        m.move("l", F.imm(0x4E800003), F.absl(VDP_CTRL))           # plane A's row 29, display lines 232-239: the tile at $9E00, which the fill made solid colour 15
        m.move("w", F.imm(63), F.d(7))
        m.label("row29")
        m.move("w", F.imm(0x9E00 // 32), F.absl(VDP_DATA))
        m.dbra(7, "row29")
        for k in range(4):                                         # whole frames of the 240-line display, with a settled picture
            flag_wait(m, f"end_low{k}", 0)
            flag_wait(m, f"end_high{k}", 1)
    m.move("w", F.imm(0xD00E), F.absl(GA_MAIN + 0x12))             # COMCMD1: the sub stops for good
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    m.label("vint")
    m.quick("add", "w", 1, F.absl(VINTS))
    m.immop("or", "b", 1, F.absl(GA_MAIN))                         # IFL2: the sub's level 2, whose ticks time the LEDs
    m.rte()
    m.label("hint")
    m.quick("add", "w", 1, F.absl(HINTS))
    m.rte()
    return m.assemble()


def sp_program():
    table_offset = 0x20
    code = F.Asm(0x6000 + table_offset + 8)
    code.label("init")
    code.move("w", F.imm(0x4EF9), F.absl(0x5F82))                  # the _LEVEL3 slot: the timer's handler
    code.move("l", F.imm("timer"), F.absl(0x5F84))
    code.move("l", F.absl(0x5F8A), F.absl("old4"))                 # the _LEVEL4 slot: the drive's, counted on its way to the kernel's
    code.move("l", F.imm("drive"), F.absl(0x5F8A))
    code.rts()
    code.label("main")
    code.move("b", F.imm(0xFF), F.absl(GA_SUB + 0x31))
    code.immop("or", "b", 0x08, F.absl(GA_SUB + 0x33))
    code.move("w", F.imm(0x5A5A), F.absl(GA_SUB + 0x22))
    code.moveq(0, 0)
    code.moveq(0, 1)
    code.move("w", F.imm(0x95), F.d(0))                            # LEDSET, mode 0: both LEDs, then the green one
    code.jsr(F.absl(0x5F22))
    code.move_sr(0x2700)
    code.clr("w", F.absl("ticks"))
    code.move("b", F.absl(GA_SUB), F.absl("lit"))
    code.move_sr(0x2000)
    code.label("alive")
    code.immop("cmp", "w", 0xD00E, F.absl(GA_SUB + 0x12))
    code.bcc("ne", "alive")
    code.stop(0x2700)
    code.label("int2")
    code.quick("add", "w", 1, F.absl(GA_SUB + 0x24))
    code.quick("add", "w", 1, F.absl("ticks"))
    code.move("b", F.absl(GA_SUB), F.d(0))
    code.alu("cmp", "b", F.absl("lit"), 0)
    code.bcc("eq", "int2_end")
    code.move("b", F.d(0), F.absl("lit"))
    code.tst("w", F.absl(GA_SUB + 0x2A))
    code.bcc("ne", "second")
    code.move("w", F.absl("ticks"), F.absl(GA_SUB + 0x2A))
    code.rts()
    code.label("second")
    code.tst("w", F.absl(GA_SUB + 0x2C))
    code.bcc("ne", "int2_end")
    code.move("w", F.absl("ticks"), F.absl(GA_SUB + 0x2C))
    code.label("int2_end")
    code.rts()
    code.label("ticks")
    code.w(0)
    code.label("lit")
    code.w(0)
    code.label("timer")
    code.quick("add", "w", 1, F.absl(GA_SUB + 0x28))
    code.rte()
    code.label("drive")
    code.quick("add", "w", 1, F.absl(GA_SUB + 0x26))
    code.move("l", F.absl("old4"), ("dec", 7))
    code.rts()
    code.label("old4")
    code.w(0, 0)
    body = code.assemble()
    base = 0x6000 + table_offset
    table = b"".join(struct.pack(">H", o) for o in [code.labels[k] - base for k in ("init", "main", "int2")] + [0])
    header = b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIIII", 0x0100, 0, 0, table_offset + len(table) + len(body), table_offset, 0)
    return header + table + body


def busreq_programs(wait):
    """The IP takes the sub's bus while the sub program waits in the firmware's kernel - its usermain returned (`idle`), called _WAITVSYNC once (`vsync`) or calls it for ever (`vsync-loop`) - and nothing raises level 2. RESULT+$10: 1 = granted."""
    m = F.Asm(F.ip_base())
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move_sr(0x2700)
    m.move("w", F.imm(20000), F.d(0))
    m.label("settle")                                             # the sub reaches its wait
    m.dbra(0, "settle")
    m.clr("w", F.absl(RESULT + 0x10))
    m.immop("or", "b", 2, F.absl(GA_MAIN + 1))
    m.move("w", F.imm(20000), F.d(0))
    m.label("poll")
    m.btst(1, F.absl(GA_MAIN + 1))
    m.bcc("ne", "granted")
    m.dbra(0, "poll")
    m.bra("end")
    m.label("granted")
    m.move("w", F.imm(1), F.absl(RESULT + 0x10))
    m.label("end")
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    table_offset = 0x20
    code = F.Asm(0x6000 + table_offset + 8)
    code.label("init")
    code.rts()
    code.label("main")
    code.move("w", F.imm(0x5A5A), F.absl(GA_SUB + 0x22))
    if wait == "vsync":
        code.jsr(F.absl(0x5F10))                                  # _WAITVSYNC
    elif wait == "vsync-loop":
        code.label("again")
        code.jsr(F.absl(0x5F10))
        code.bra("again")
    code.rts()
    code.label("int2")
    code.rts()
    body = code.assemble()
    base = 0x6000 + table_offset
    table = b"".join(struct.pack(">H", o) for o in [code.labels[k] - base for k in ("init", "main", "int2")] + [0])
    header = b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIIII", 0x0100, 0, 0, table_offset + len(table) + len(body), table_offset, 0)
    return m.assemble(), header + table + body


def build(out, region, v30, busreq=None):
    area, _ = F.system_area(*(busreq_programs(busreq) if busreq else (ip_program(v30), sp_program())), "REGIONS")
    area = bytearray(area)
    area[0x1F0:0x1F3] = region.ljust(3).encode("ascii")
    out.mkdir(parents=True, exist_ok=True)
    (out / "track01.bin").write_bytes(bytes(area) + bytes(2048 * (SECTORS - 16)))
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n', newline="\n")
    return {"result": RESULT, "done": DONE, "frames": FRAMES}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build",))
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--region", required=True)
    ap.add_argument("--v30", action="store_true", help="also the 240-line display (a 50 Hz console only)")
    ap.add_argument("--busreq", choices=("idle", "vsync", "vsync-loop"), help="instead: main requests the sub's bus while the sub waits in the kernel")
    args = ap.parse_args(argv)
    print(json.dumps(build(args.out, args.region, args.v30, args.busreq), sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
