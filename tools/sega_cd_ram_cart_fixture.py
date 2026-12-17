#!/usr/bin/env python3
"""ADR 0372: project-authored discs whose main program calls _mburam, the backup RAM cartridge's service at $FFFDAE. Stdlib only; no BIOS byte.

  sega_cd_ram_cart_fixture.py build --case <case> --out <dir>      prints the JSON expectations (addresses, the sequence, the caller data)

The program runs a fixed sequence of calls with every condition code set beforehand, records SR / D0 / D1 / A0 / A1 after each, and stops. The medium is the machine's: the test (or
tools/sega_cd_reference_cart_check.py, which runs the same discs under an original BIOS) supplies the cartridge, or none. Cases:
  cart        BRMINIT, BRMSTAT, BRMFORMAT, then writes, search, read, directory, verify, delete, overwrite, a write that is too large (a blank cartridge)
  cart_edit   on a medium with the files of `cart`: every reading selector, a new file, an overwrite, a delete, the directory
  cart_all    every selector once: no cartridge, an unformatted one
  cart_info   the selectors that only read, the files of `cart` (a medium with something wrong in it)
  cart_full   writes up to the last block, and over it (a formatted 16 KiB cartridge)
  cart_big    search, verify, read, delete of files with large sizes and positions (a medium of the test's format model)
  cart_vint   `cart` with a V-INT handler that counts frames (a call is interrupted between its steps)
  cart_large  files of 255, 256 and more blocks written, found, verified, deleted (a formatted 128 KiB cartridge)
  cart_move   the same with a delete in front of two files of more than 255 blocks
  cart_busy   every working selector over and over for many frames (a frame barrier falls inside a call)
  cart_flush  a first 7-block write and its delete, over and over: the write's new directory block is flushed before the call ends
  cart_device  the device alone: reads and writes of every width, lane and area by the main program (no firmware call); each read stored as a long at RES + 4k
  cart_noinit, cart_selector, cart_flag, cart_zero, cart_nested   one typed firmware fault each
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_native_firmware_fixture as N  # noqa: E402

MBURAM, VINT_SLOT = 0xFFFDAE, 0xFFFD06
RES, REC = 0xFF9000, 20                        # {SR.w, 0, D0, D1, A0, A1} per call
STR = 0xFF9400                                 # 16 bytes per call: the display string of BRMINIT and BRMSTAT
SCRATCH = 0xFF9800                             # BRMINIT's work area, $640 bytes; the original keeps using it
SOURCE, SOURCE_BYTES = 0xFFA000, 0x400         # the caller's data, written by the program
RBUF, RBUF_BYTES = 0xFFB000, 0x200             # read buffers
DIRBUF, DIRBUF_BYTES = 0xFFC200, 0x80          # directory buffers
SENTINELS, FRAMES, DONE = 0xFFC180, 0xFFC1C0, 0xFFC0FE
INIT, STAT, SERCH, READ, WRITE, DEL, FORMAT, DIR, VERIFY = range(9)
BIG = [("BIG_FILE___", 0x00, 900), ("SECOND_PROT", 0xFF, 40), ("THIRD______", 0x00, 6)]


def source(first, length):
    """The caller's data at SOURCE + first."""
    return b"".join(struct.pack(">H", (o * 0x1F3 + 0x1234) & 0xFFFF) for o in range(0, SOURCE_BYTES, 2))[first:first + length]


def table(name, flag=0, blocks=0):
    return name.encode("ascii") + bytes([flag]) + struct.pack(">H", blocks)


def sequence(case):
    """(selector, the bytes A0 points to, A1, D1) per call."""
    data, rbuf, dirbuf = (lambda o: SOURCE + o), (lambda k: RBUF + RBUF_BYTES * k), (lambda k: DIRBUF + DIRBUF_BYTES * k)
    plain, prot, third, third2, missing = table("SAVE_PLAIN_", 0, 2), table("SAVE_PROT__", 0xFF, 3), table("SAVE_THIRD_", 0, 1), table("SAVE_THIRD_", 0, 2), table("MISSING____", 0, 1)
    some, every = b"SAVE_*" + bytes(8), b"*" + bytes(13)
    info = (STAT, None, None, None)
    if case in ("cart", "cart_vint"):
        return [(INIT, None, None, None), info, (FORMAT, None, None, None), (INIT, None, None, None), info,
                (WRITE, plain, data(0), 0), (WRITE, prot, data(0x100), 0), (WRITE, third, data(0x200), 0), info, (SERCH, prot, None, None), (SERCH, missing, None, None),
                (READ, prot, rbuf(0), None), (READ, plain, rbuf(1), None), (READ, missing, rbuf(2), None),
                (DIR, some, dirbuf(0), 8), (DIR, some, dirbuf(1), 1 << 16 | 1), (DIR, every, dirbuf(2), 2), (DIR, missing, dirbuf(3), 2),
                (VERIFY, prot, data(0x100), None), (VERIFY, prot, data(0x110), None), (VERIFY, plain, data(0), None), (VERIFY, missing, data(0), None),
                (DEL, plain, None, None), (DEL, plain, None, None), info, (READ, third, rbuf(3), None), (WRITE, third2, data(0), 0), info, (SERCH, third, None, None),
                (WRITE, table("TOO_LARGE__", 0, 0x3FFF), data(0), 0), info]
    if case == "cart_edit":
        new = table("NEW_FILE___", 0xFF, 4)
        return [(INIT, None, None, None), info, (DIR, every, dirbuf(0), 7), (SERCH, prot, None, None), (READ, prot, rbuf(0), None), (READ, third, rbuf(1), None), (VERIFY, third2, data(0), None),
                (WRITE, new, data(0x80), 0), info, (WRITE, table("SAVE_PROT__", 0, 5), data(0x40), 0), (READ, prot, rbuf(2), None), (DEL, third, None, None), (DIR, every, dirbuf(1), 7),
                (READ, new, rbuf(3), None), info]
    if case == "cart_all":
        return [(INIT, None, None, None), info, (SERCH, prot, None, None), (READ, prot, rbuf(0), None), (DEL, prot, None, None), (DIR, every, dirbuf(0), 2), (VERIFY, prot, data(0), None),
                (WRITE, prot, data(0), 0), info, (FORMAT, None, None, None), (INIT, None, None, None), info]
    if case == "cart_info":
        return [(INIT, None, None, None), info, (DIR, every, dirbuf(0), 7), (SERCH, prot, None, None), (READ, prot, rbuf(0), None), (READ, third2, rbuf(1), None), (VERIFY, prot, data(0x100), None),
                (VERIFY, third2, data(0), None)]
    if case == "cart_full":
        size = lambda name, blocks: (WRITE, table(name, 0, blocks), ZEROS, 0)
        a, b, c = "A__________", "B__________", "C__________"
        return [(INIT, None, None, None), size(a, 254), info, size(a, 253), info, size(a, 252), info, size(b, 1), info, size(c, 1), size(a, 252), info, size(a, 251), info, size(b, 2), info,
                (SERCH, table(a), None, None), (SERCH, table(b), None, None), (DEL, table(a), None, None), info, (INIT, None, None, None)]
    if case == "cart_big":
        big, second, last = (table(*f) for f in BIG)
        return [(INIT, None, None, None), info, (SERCH, big, None, None), (SERCH, last, None, None), (READ, last, rbuf(0), None), (VERIFY, last, SOURCE, None), (DIR, every, dirbuf(0), 7), (DEL, big, None, None), info,
                (SERCH, last, None, None), (READ, last, rbuf(1), None), (WRITE, table("NEW_FILE___", 0xFF, 16), SOURCE, 0), (VERIFY, table("NEW_FILE___", 0xFF, 16), SOURCE, None), info]
    if case in ("cart_large", "cart_move"):
        gone, kept = (3, 2) if case == "cart_large" else (1, 3)
        big = [table("SIZE_255___", 0, 255), table("SIZE_256___", 0, 256), table("SIZE_300___", 0xFF, 300), table("SIZE_500___", 0xFF, 500)]
        return [(INIT, None, None, None)] + [c for t in big for c in ((WRITE, t, ZEROS, 0), info)] + [(SERCH, big[3], None, None), (VERIFY, big[2], ZEROS, None), (DIR, every, dirbuf(0), 7), (DEL, big[gone], None, None), info,
                (SERCH, big[kept], None, None), (VERIFY, big[kept], ZEROS, None), (VERIFY, big[0], ZEROS, None)]
    if case == "cart_busy":
        wide = table("BUSY_FILE__", 0xFF, 30)
        return [(INIT, None, None, None), (WRITE, plain, data(0), 0), (WRITE, wide, data(0), 0), (VERIFY, wide, data(0), None), (READ, wide, rbuf(0), None), (DIR, every, dirbuf(0), 7), (SERCH, third, None, None),
                (DEL, plain, None, None), info]
    if case == "cart_flush":
        seven = table("SEVEN______", 0, 7)
        return [(INIT, None, None, None), (WRITE, seven, SOURCE, 0), (DEL, seven, None, None)]
    if case == "cart_noinit":
        return [info]
    if case == "cart_selector":
        return [(INIT, None, None, None), (9, None, None, None)]
    if case in ("cart_flag", "cart_zero"):
        return [(INIT, None, None, None), (WRITE, table("SAVE_PLAIN_", *((0x55, 1) if case == "cart_flag" else (0, 0))), data(0), 0)]
    if case == "cart_nested":
        return [(INIT, None, None, None)] + [(DIR, every, dirbuf(0), 2)] * 400
    raise SystemExit(f"unknown case {case}")


BUSY = 80                                      # rounds of cart_busy
ZEROS = 0xFF2000                               # 16 KiB behind the program: zeros of the disc's boot area
FAULTS = {"cart_noinit": (3, 1, 0x0200), "cart_selector": (2, 9, 0), "cart_flag": (3, WRITE, 0x0355), "cart_zero": (3, WRITE, 0x0400), "cart_nested": (3, STAT, 0x0100)}


# (size, address, None for a read or the value written): the identification, the memory with its lanes and mirrors (a 16 KiB cartridge: $8000 addresses), the write-protect register
DEVICE = [("b", 0x7FFFFF, None), ("b", 0x7FFFFF, 1), ("b", 0x400001, None), ("w", 0x400000, None), ("b", 0x400000, None), ("b", 0x5FFFFF, None), ("b", 0x400001, 0x55), ("b", 0x400001, None),
          ("b", 0x600001, 0xA1), ("b", 0x600000, 0x77), ("w", 0x600002, 0x12B2), ("l", 0x600004, 0x34C356D4), ("b", 0x600001, None), ("b", 0x600000, None), ("w", 0x600002, None), ("l", 0x600004, None),
          ("b", 0x608001, None), ("b", 0x6F8003, None), ("b", 0x610001, 0xE5), ("b", 0x600001, None), ("b", 0x7FFFFF, None), ("w", 0x7FFFFE, None), ("w", 0x700000, None),
          ("b", 0x7FFFFE, 0), ("b", 0x600001, 0xE6), ("b", 0x600001, None), ("b", 0x7FFFFF, 0), ("b", 0x600001, 0x11), ("w", 0x600002, 0x2222), ("l", 0x600004, 0x33334444),
          ("l", 0x600000, None), ("b", 0x7FFFFF, None), ("b", 0x700001, 0x81), ("b", 0x7FFFFF, None), ("b", 0x600001, 0x99), ("b", 0x600001, None), ("w", 0x7FFFFE, 0xFF02), ("b", 0x600001, 0x98),
          ("b", 0x600001, None), ("b", 0x7FFFFF, None)]


def device_program():
    m = F.Asm(F.ip_base())
    m.move_sr(0x2700)
    k = 0
    for size, address, value in DEVICE:
        if value is not None:
            m.move(size, F.imm(value), F.absl(address))
            continue
        m.move("l", F.imm(0), F.d(0))
        m.move(size, F.absl(address), F.d(0))
        m.move("l", F.d(0), F.absl(RES + 4 * k))
        k += 1
    m.move("w", F.imm(0xA55A), F.absl(DONE))
    m.label("halt")
    m.stop(0x2700)
    m.bra("halt")
    return m.assemble(), []


def program(case):
    if case == "cart_device":
        return device_program()
    m, calls, tables = F.Asm(F.ip_base()), sequence(case), {}
    interrupted = case in ("cart_vint", "cart_nested")
    m.move_sr(0x2700)
    m.move("l", F.imm(SOURCE), F.a(0))
    m.move("w", F.imm(SOURCE_BYTES // 2 - 1), F.d(7))
    m.move("w", F.imm(0x1234), F.d(0))
    m.label("fill")
    m.move("w", F.d(0), ("inc", 0))
    m.immop("add", "w", 2 * 0x1F3, F.d(0))
    m.dbra(7, "fill")
    m.move("l", F.imm(RBUF), F.a(0))                               # what an original firmware leaves in work RAM is not the buffers' content
    m.move("w", F.imm((DIRBUF + 4 * DIRBUF_BYTES - RBUF) // 2 - 1), F.d(7))
    m.label("clear")
    m.clr("w", ("inc", 0))
    m.dbra(7, "clear")
    if interrupted:
        m.move("w", F.imm(0x4EF9), F.absl(VINT_SLOT))
        m.move("l", F.imm("vint"), F.absl(VINT_SLOT + 2))
    for i in range(2, 8):
        m.move("l", F.imm(0x11111111 * i), F.d(i))
    for i in range(2, 7):
        m.move("l", F.imm(0x0A0A0000 + i * 0x101), F.a(i))
    m.move("w", F.imm(BUSY), F.absl(FRAMES)) if case in ("cart_busy", "cart_flush") else None
    for k, (fn, text, a1, d1) in enumerate(calls):
        if case in ("cart_busy", "cart_flush") and k == 1:
            m.label("again")
        a0 = SCRATCH if text is None else tables.setdefault(text, f"t{len(tables)}")
        m.move("l", F.imm(a0), F.a(0))
        m.move("l", F.imm(STR + 16 * min(k, 63) if a1 is None else a1), F.a(1))
        m.move("l", F.imm(0xD1D1D1D1 if d1 is None else d1), F.d(1))
        m.move("l", F.imm(0xD0D00000 | fn), F.d(0))
        m.move_sr(0x201F if interrupted else 0x271F)
        m.jsr(F.absl(MBURAM))
        if case == "cart_nested":
            continue
        at = RES + REC * k
        m.w(0x40F9)                                                # MOVE.W SR,abs.L
        m.lw(at)
        for i, ea in enumerate((F.d(0), F.d(1), F.a(0), F.a(1))):
            m.move("l", ea, F.absl(at + 4 + 4 * i))
    if case in ("cart_busy", "cart_flush"):
        m.quick("sub", "w", 1, F.absl(FRAMES))
        m.bcc("ne", "again")
        m.move("w", F.imm(0xFFFF), F.d(0))                         # and some frames without a call
        m.label("rest")
        m.dbra(0, "rest")
    m.move_sr(0x2700)
    for i in range(2, 8):
        m.move("l", F.d(i), F.absl(SENTINELS + 4 * (i - 2)))
    for i in range(2, 7):
        m.move("l", F.a(i), F.absl(SENTINELS + 24 + 4 * (i - 2)))
    m.move("w", F.imm(0xA55A), F.absl(DONE))
    m.label("halt")
    m.stop(0x2700)
    m.bra("halt")
    m.label("vint")
    if interrupted:
        m.quick("add", "w", 1, F.absl(FRAMES))
        if case == "cart_nested":
            m.move("w", F.imm(STAT), F.d(0))
            m.jsr(F.absl(MBURAM))
    m.rte()
    for text, label in tables.items():
        m.label(label)
        text += bytes(len(text) & 1)
        m.w(*struct.unpack(">%dH" % (len(text) // 2), text))
    return m.assemble(), calls


def build(case, out):
    image, calls = program(case)
    area, _ = F.system_area(image, N.sp_program(case="boot"), "RAMCART")
    out.mkdir(parents=True, exist_ok=True)
    (out / "track01.bin").write_bytes(area + bytes(2048 * 300))
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n')
    fault = FAULTS.get(case)
    return {"case": case, "sequence": [fn for fn, *_ in calls], "res": RES & 0xFFFF, "rec": REC, "str": STR & 0xFFFF, "rbuf": [(RBUF + RBUF_BYTES * k) & 0xFFFF for k in range(4)],
            "dirbuf": [(DIRBUF + DIRBUF_BYTES * k) & 0xFFFF for k in range(4)], "sentinels": SENTINELS & 0xFFFF, "frames": FRAMES & 0xFFFF, "done": DONE & 0xFFFF, "source": source(0, SOURCE_BYTES).hex(),
            "reads": [[size, address] for size, address, value in DEVICE if value is None] if case == "cart_device" else None,
            "fault": fault and {"cpu": "main", "class": fault[0], "entry": MBURAM, "selector": fault[1], "detail": fault[2]}}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["build"])
    ap.add_argument("--case", required=True)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    args = ap.parse_args(argv)
    print(json.dumps(build(args.case, args.out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
