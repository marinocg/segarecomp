"""An authored GD-ROM image through dreamcast-aot: the C compiled strictly, run on the Dreamcast machine, and what it drew and did."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))
from chd_test import image
from host_cc import STRICT_C11

BASE, DATA, COPY = 0x8C010000, 0x8C020000, 0x8C020100


def both(n, size=4):
    return n.to_bytes(size, "little") + n.to_bytes(size, "big")


def record(name, block, size, flags=0):
    data = bytearray((34 + len(name)) & ~1)
    data[0] = len(data)
    data[2:18] = both(block) + both(size)
    data[25] = flags
    data[28:32] = both(1, 2)
    data[32] = len(name)
    data[33:33 + len(name)] = name
    return data


def guest():
    """A switch through a byte table, a routine copied elsewhere and called there, a vertical-blank wait, then a call of nowhere."""
    code, labels, fixes = bytearray(), {}, []

    def op(*words):
        for w in words:
            code.extend(struct.pack("<H", w))

    def label(name):
        labels[name] = len(code)

    def literal(reg, name):  # MOV.L @(disp,PC),Rn
        fixes.append((len(code), 0xD000 | reg << 8, name))
        op(0)

    def branch(first, name):
        fixes.append((len(code), first, name))
        op(0)

    op(0xE202)                          # mov #2,r2
    literal(0, "table address")
    op(0x012C, 0x611C, 0x0123, 0x0009)  # mov.b @(r0,r2),r1; extu.b; braf r1; nop
    label("table")
    table = len(code)
    op(0, 0)                            # three entries and a zero byte of padding
    for n in range(3):
        label(f"case {n}")
        op(0xE307 + n)                  # mov #7+n,r3
        branch(0xA000, "out")
        op(0x0009)
    label("out")
    literal(4, "data")
    op(0x1431)                          # mov.l r3,@(4,r4)
    # The routine goes to COPY, eight bytes, and is called there.
    literal(5, "routine address")
    literal(6, "copy")
    op(0x6052, 0x2602, 0x5051, 0x1601)  # mov.l @r5,r0; mov.l r0,@r6; mov.l @(4,r5),r0; mov.l r0,@(4,r6)
    op(0x460B, 0x0009)                  # jsr @r6
    # A constant of the code is changed through its address, as interrupt entries do with theirs, and then loaded: r1 goes to DATA+16.
    literal(0, "patched address")
    op(0xE137, 0x2012)                  # mov #0x37,r1; mov.l r1,@r0
    literal(1, "patched")
    op(0x1414)                          # mov.l r1,@(16,r4)
    # Count until the test clears the word at DATA+12, then call an address where nothing is.
    label("loop")
    op(0x6042, 0x7001, 0x2402, 0x5143, 0x2118)  # count the word at r4; mov.l @(12,r4),r1; tst r1,r1
    branch(0x8B00, "loop")
    literal(1, "nowhere")
    op(0x410B, 0x0009)
    while len(code) % 4:
        op(0x0009)
    label("routine")
    op(0xE02A, 0x1402, 0x000B, 0x0009)  # mov #42,r0; mov.l r0,@(8,r4); rts; nop
    for name, value in (("table address", BASE + table), ("data", DATA), ("routine address", BASE + labels["routine"]), ("copy", COPY), ("nowhere", 0x8C030000),
                        ("patched address", 0), ("patched", 1)):
        label(name)
        code.extend(struct.pack("<I", value))
    struct.pack_into("<I", code, labels["patched address"], BASE + labels["patched"])
    for n in range(3):
        code[table + n] = labels[f"case {n}"] - table
    for at, first, name in fixes:
        to = labels[name]
        if first >> 12 == 0xD:
            disp = (to - (at & ~3) - 4) // 4
        else:
            disp = (to - at - 4) // 2 & (0xFFF if first >> 12 == 0xA else 0xFF)
        struct.pack_into("<H", code, at, first | disp)
    return bytes(code), labels["routine"]


def disc(program, mark=b"SEGA SEGAKATANA ", start=45000):
    area = bytearray(32 * 2048)
    area[:16] = mark
    area[0x60:0x70] = b"1ST_READ.BIN    "
    p = 16 * 2048
    area[p:p + 7] = b"\x01CD001\x01"
    area[p + 80:p + 88] = both(45032)
    area[p + 120:p + 132] = both(1, 2) * 2 + both(2048, 2)
    root = record(b"\0", 45018, 2048, 2)
    area[p + 156:p + 190] = root
    area[p + 881] = 1
    area[p + 2048:p + 2055] = b"\xffCD001\x01"
    directory = root + record(b"\1", 45018, 2048, 2) + record(b"1ST_READ.BIN;1", 45019, len(program))
    area[18 * 2048:18 * 2048 + len(directory)] = directory
    area[19 * 2048:19 * 2048 + len(program)] = program
    # The first two tracks are empty; their hunks all refer to the first.
    sectors = [bytes(2352)] * start + [bytes(16) + bytes(area[k:k + 2048]) + bytes(288) for k in range(0, len(area), 2048)]
    hunks = (len(sectors) + 7) // 8
    text = "TRACK:{} TYPE:{} SUBTYPE:NONE FRAMES:{} PAD:{} PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"
    texts = [text.format(1, "MODE1_RAW", 600, 0), text.format(2, "AUDIO", start - 600, start - 1000), text.format(3, "MODE1_RAW", 32, 0)]
    kinds = ["stored"] + [0] * (start // 8 - 1) + ["stored"] * (hunks - start // 8)
    return image(sectors, kinds, tag=b"CHGD", texts=texts)[0]


def main(aot, cc):
    program, routine = guest()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        chd, roots, out = tmp / "game.chd", tmp / "roots.txt", tmp / "out"
        chd.write_bytes(disc(program))
        roots.write_text(f"copy {COPY:#x} {BASE + routine:#x} 0x8\n")
        command = [aot, chd, out, "--units", "1", "--roots", roots]
        subprocess.run(command, check=True, timeout=60, stdout=subprocess.DEVNULL)
        units = sorted(out.glob("program_*.c"))
        first = [u.read_bytes() for u in units]
        subprocess.run(command, check=True, timeout=60, stdout=subprocess.DEVNULL)
        if [u.read_bytes() for u in units] != first:
            raise AssertionError("two translations differ")
        (tmp / "program.bin").write_bytes(program)
        board = ROOT / "platforms/dreamcast"
        exe = tmp / "machine"
        subprocess.run([cc, *STRICT_C11, "-O1", "-ffp-contract=off", "-I", board, "-I", ROOT / "libs/codegen/c11/include", *units, HERE / "dreamcast_machine_test.c",
                        *[board / f for f in ("cpu.c", "machine.c", "firmware.c", "video.c")], "-lm", "-o", exe], check=True, timeout=300)
        subprocess.run([exe, tmp / "program.bin"], check=True, timeout=60)
        for bad, why in ((disc(program, mark=b"SEGA SEGASATURN "), "another console's disc"), (disc(program, start=44000), "a misplaced area"),
                         (chd.read_bytes()[:-400], "a cut image")):
            chd.write_bytes(bad)
            ran = subprocess.run(command, capture_output=True, timeout=60)
            if ran.returncode != 1 or not ran.stderr:
                raise AssertionError(f"{why} admitted: {ran.returncode}")


if __name__ == "__main__":
    main(*sys.argv[1:])
