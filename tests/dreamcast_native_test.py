"""An authored GD-ROM image and its recompilation map through `segarecomp dreamcast`: the C compiled strictly, run on the Dreamcast machine, and what it drew, played and did."""
from pathlib import Path
import copy
import json
import os
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))
from chd_test import image
from dreamcast_map import adopt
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


# The sound driver. It keys the first voice on, lets a timer interrupt it, and counts at 0x20000; an interrupt's level and number go behind that.
DRIVER = struct.pack("<41I",
    0xea000014, 0, 0, 0, 0, 0, 0,  # b start
    # 1c, fast interrupt
    0xe59f808c,  # ldr r8,registers
    0xe2888c2d,  # add r8,r8,#0x2d00
    0xe5989000,  # ldr r9,[r8]             the level
    0xe59fa084,  # ldr r10,memory
    0xe58a9004,  # str r9,[r10,#4]
    0xe59ab008, 0xe28bb001, 0xe58ab008,  # ldr r11,[r10,#8]; add r11,r11,#1; str r11,[r10,#8]
    0xe3a0b040, 0xe508b45c,  # mov r11,#0x40; str r11,[r8,#-0x45c]    the timer's is done
    0xe3a0b020, 0xe508b448,  # mov r11,#0x20; str r11,[r8,#-0x448]    one for the SH-4
    0xe3a0b001, 0xe588b004,  # mov r11,#1; str r11,[r8,#4]
    0xe25ef004,  # subs pc,lr,#4
    # 58, start
    0xe59f0050, 0xe2801b0a,  # ldr r0,registers; add r1,r0,#0x2800
    0xe3a020c0, 0xe5812090,  # mov r2,#0xc0; str r2,[r1,#0x90]       the timer: 64 samples to the first
    0xe3a02040, 0xe581209c, 0xe58120a8, 0xe58120ac,  # mov r2,#0x40; str r2,[r1,#0x9c], #0xa8, #0xac    enabled, at level 3
    0xe3a02020, 0xe58120b4,  # mov r2,#0x20; str r2,[r1,#0xb4]
    0xe3a02903, 0xe2822c02, 0xe2822001, 0xe5802000,  # r2=0xc201; str r2,[r0]    key on
    0xe10f2000, 0xe3c22040, 0xe121f002,  # mrs r2,cpsr; bic r2,r2,#0x40; msr cpsr_c,r2
    0xe59f3010,  # ldr r3,memory
    0xe5934000,  # a0: ldr r4,[r3]
    ) + struct.pack("<5I", 0xe2844001, 0xe5834000, 0xeafffffb, 0x00800000, 0x00020000)  # add r4,r4,#1; str r4,[r3]; b a0


def disc(program, mark=b"SEGA SEGAKATANA ", start=45000, sound=b"SDRV" + bytes(28) + DRIVER):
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
    directory = root + record(b"\1", 45018, 2048, 2) + record(b"1ST_READ.BIN;1", 45019, len(program)) + record(b"SOUND.DRV;1", 45025, len(sound))
    area[18 * 2048:18 * 2048 + len(directory)] = directory
    area[19 * 2048:19 * 2048 + len(program)] = program
    area[25 * 2048:25 * 2048 + len(sound)] = sound
    # The first two tracks are empty; their hunks all refer to the first.
    sectors = [bytes(2352)] * start + [bytes(16) + bytes(area[k:k + 2048]) + bytes(288) for k in range(0, len(area), 2048)]
    hunks = (len(sectors) + 7) // 8
    text = "TRACK:{} TYPE:{} SUBTYPE:NONE FRAMES:{} PAD:{} PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"
    texts = [text.format(1, "MODE1_RAW", 600, 0), text.format(2, "AUDIO", start - 600, start - 1000), text.format(3, "MODE1_RAW", 32, 0)]
    kinds = ["stored"] + [0] * (start // 8 - 1) + ["stored"] * (hunks - start // 8)
    return image(sectors, kinds, tag=b"CHGD", texts=texts)[0]


def run(*command, code=0):
    ran = subprocess.run([str(c) for c in command], capture_output=True, text=True, timeout=600)
    assert ran.returncode == code, (ran.returncode, ran.stdout[-2000:], ran.stderr[-2000:])
    return ran.stdout


SPOIL = [
    lambda d: d.update(platform="saturn"), lambda d: d.update(extra=1), lambda d: d["identity"].update(disc="0"), lambda d: d["identity"].update(cartridge="0" * 64), lambda d: d.pop("sound"),
    lambda d: d["sources"][0].update(kind="cartridge"), lambda d: d["sources"][0].update(path="1ST_READ.BIN;1"), lambda d: d["sources"][0].update(size="0x0"), lambda d: d["sources"].pop(1),
    lambda d: d["sources"][1].update(id="program"), lambda d: d["sources"][1].update(path=d["sources"][0]["path"]), lambda d: d.update(sound=[]), lambda d: d["main"].append(d["main"][0]),
    lambda d: d["main"][0].update(address="0x8c008000"), lambda d: d["main"][0].update(roots=["0x8c010001"]), lambda d: d["main"][0].update(roots=["0x8c00fffe"]),
    lambda d: d["main"][0].update(roots=["0x8c010002", "0x8c010002"]), lambda d: d["main"][0]["copies"][0].update(length="0x7"), lambda d: d["main"][0]["copies"][0].update(length="0x0"),
    lambda d: d["main"][0]["copies"][0].update(offset="0xfffffffc"), lambda d: d["main"][0]["copies"][0].update(address="0x8c010000"), lambda d: d["main"][0]["copies"][0].update(address="0x8cfffffc"),
    lambda d: d["main"][0]["copies"].append(d["main"][0]["copies"][0]), lambda d: d["sound"][0].update(address="0x10"), lambda d: d["sound"][0].update(address="0x200000"),
    lambda d: d["sound"][0].update(offset="0x24"), lambda d: d["sound"][0].update(length="0x2"), lambda d: d["sound"][0].update(source="other"), lambda d: d["sound"].append(d["sound"][0]),
]


def main(tool, cc, cxx):
    program, routine = guest()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        chd, map_file, out = tmp / "game.chd", tmp / "map.json", tmp / "out"
        whole = disc(program)
        chd.write_bytes(whole)
        doc = json.loads(run(tool, "dreamcast", "map-new", "--disc", chd))
        assert doc["sound"] == [{"source": "driver", "offset": "0x20", "length": hex(len(DRIVER)), "address": "0x0"}], doc

        def write(d):
            map_file.write_text(json.dumps(d))

        # What a stop says completes a map.
        stop = f"stop: missing code {COPY:#x} at {COPY:#x}, called from 0x8c010000\ncopy {COPY:#x} {BASE + routine:#x} 0x8\n"
        assert adopt(doc, stop) and not adopt(copy.deepcopy(doc), "stop: missing code 0x8c030000 at 0x8c030000, called from 0x8c010000\n")
        more = copy.deepcopy(doc)
        assert adopt(more, f"stop: missing code {BASE + routine + 0x20000000:#x} at 0x0") and more["main"][0]["roots"] == [hex(BASE + routine)] and not adopt(more, f"stop: missing code {BASE + routine:#x} at 0x0")
        write(doc)
        assert json.loads(run(tool, "dreamcast", "map-info", "--map", map_file)) == {"ok": True, "platform": "dreamcast", "disc": doc["identity"]["disc"]}
        for i, change in enumerate(SPOIL):
            bad = copy.deepcopy(doc)
            change(bad)
            write(bad)
            assert not json.loads(run(tool, "dreamcast", "map-info", "--map", map_file, code=8))["ok"], i
        write(doc)

        command = [tool, "dreamcast", "emit", "--disc", chd, "--map", map_file, "--output", out]
        run(*command)
        units = sorted(out.glob("program_*.c"))
        first = [u.read_bytes() for u in units]
        run(*command)
        assert [u.read_bytes() for u in units] == first, "two translations differ"
        (tmp / "program.bin").write_bytes(program)
        (tmp / "driver.bin").write_bytes(b"SDRV" + bytes(28) + DRIVER)
        board = ROOT / "platforms/dreamcast"
        exe = tmp / "machine.exe"
        run(cc, *STRICT_C11, "-O1", "-ffp-contract=off", "-I", board, "-I", ROOT / "libs/codegen/c11/include", *units, HERE / "dreamcast_machine_test.c", *sorted(board.glob("*.c")), *([] if os.name == "nt" else ["-lm"]), "-o", exe)
        run(exe, tmp / "program.bin", tmp / "driver.bin")

        # The whole program: it stops where the authored one calls nothing, and is made and runs only with its own disc.
        build = [tool, "dreamcast", "build", "--disc", chd, "--map", map_file, "--output", tmp / "built", "--runtime-dir", ROOT, "--cc", cc, "--cxx", cxx, "--optimize", "1"]
        run(*build)
        status = json.loads((tmp / "built/status.json").read_text())
        assert status["status"] == "ok" and status["sound_driver"] and status["disc"] == doc["identity"]["disc"], status
        made = next(p for p in (tmp / "built").iterdir() if p.stem == "program")
        said = run(made, chd, "--instruction-budget", 10 ** 9, "--sound", tmp / "a.wav", code=3)
        assert "stop: missing code 0x8c030000" in said, said
        wave = (tmp / "a.wav").read_bytes()
        assert wave[:4] == b"RIFF" and struct.unpack_from("<I", wave, 40)[0] == len(wave) - 44, len(wave)
        run(made, chd, "--fields", 1, code=1)  # no budget
        for bad, why in ((disc(program, mark=b"SEGA SEGASATURN "), "another console's disc"), (disc(program, start=44000), "a misplaced area"), (whole[:-400], "a cut image"),
                         (disc(program[:-1] + b"\1"), "another program"), (disc(program, sound=b"SDRV" + bytes(29) + DRIVER[1:]), "another driver")):
            chd.write_bytes(bad)
            run(*command, code=8)
            run(made, chd, "--instruction-budget", 1000, code=1)
            assert why
        run(*build, code=3)
        assert json.loads((tmp / "built/status.json").read_text())["stage"] == "analyze"


if __name__ == "__main__":
    main(*sys.argv[1:])
