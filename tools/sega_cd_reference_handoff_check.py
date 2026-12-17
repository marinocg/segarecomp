#!/usr/bin/env python3
"""What a program finds at its start beyond the library (SEG-154 stabilization; docs/testing/sega-cd-native-firmware-reference.md): the PRG-RAM write protection and what a write into the protected
area does for each processor, the communication flags, whether the disc's sub program was started and what main has to do for it, and the same after a sub reset. One project-written disc under an
original BIOS on an independent emulator and under the native firmware; only register values, counts and yes/no answers leave the two runs. Nothing here runs in the product build or CI.

usage: sega_cd_reference_handoff_check.py --local <dir> --tool <segarecomp> [--variant NAME]... [--stimulus none|ifl2|start] [--frames N] [--json FILE]

The stimuli (what the main program does while it waits, `--stimulus`): `none` nothing; `ifl2` (default) level 2 to the sub once a frame; `start` ifl2 and repeated START presses."""
import argparse
import json
import pathlib
import struct
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_native_firmware_fixture as N  # noqa: E402
import sega_cd_reference_probe as R  # noqa: E402

OUT = 0xFF9000                                   # main's record: WORDS words
GA, GAS = 0xA12000, 0xFF8000
SUB_TESTS = (0x1000, 0x53FE, 0x5400, 0x5800)     # PRG-RAM words the sub program writes and puts back
MAIN_TEST = 0x1000                               # the word main writes through the PRG-RAM window
FIELDS = ["entry_wp_mode", "entry_flags", "started", "frames_to_start", "wp_mode", "flags", "sub_wp_mode", "sub_flags", "sub_protected", "main_window_writes", "after_reset_wp_mode",
          *["entry_comstat%d" % i for i in range(8)], *["entry_comcmd%d" % i for i in range(8)], "after_reset_comstat1", "after_reset_flags"]


def sub_hook(c):
    c.move("w", F.absl(GAS + 0x02), F.absl(GAS + 0x24))          # COMSTAT2: write protection and memory mode as the sub reads them
    c.move("w", F.absl(GAS + 0x0E), F.absl(GAS + 0x26))          # COMSTAT3: the two flag bytes
    c.move_sr(0x2700)
    c.moveq(0, 4)
    for bit, address in enumerate(SUB_TESTS):
        c.move("w", F.absl(address), F.d(2))
        c.move("w", F.d(2), F.d(3))
        c.immop("eor", "w", 0xFFFF, F.d(3))
        c.move("w", F.d(3), F.absl(address))
        c.alu("cmp", "w", F.absl(address), 2)
        c.bcc("ne", f"open{bit}")
        c.immop("or", "w", 1 << bit, F.d(4))                     # the write left the old value: protected
        c.label(f"open{bit}")
        c.move("w", F.d(2), F.absl(address))
    c.move("w", F.d(4), F.absl(GAS + 0x28))                      # COMSTAT4
    c.move_sr(0x2000)
    c.move("w", F.imm(0x5A5A), F.absl(GAS + 0x22))              # COMSTAT1; then stay runnable: a STOPped sub grants no bus request
    c.label("stay")
    c.bra("stay")


class Handoff(R.Probe):
    def __init__(self, stimulus, frames):
        self.m = m = F.Asm(F.ip_base())
        self.tables, self.calls = [], 0
        field = {name: OUT + 2 * i for i, name in enumerate(FIELDS)}
        m.move("w", F.absl(GA + 0x02), F.absl(field["entry_wp_mode"]))
        m.move("w", F.absl(GA + 0x0E), F.absl(field["entry_flags"]))
        for i in range(8):
            m.move("w", F.absl(GA + 0x20 + 2 * i), F.absl(field["entry_comstat%d" % i]))
            m.move("w", F.absl(GA + 0x10 + 2 * i), F.absl(field["entry_comcmd%d" % i]))
        m.move_sr(0x2700)
        m.clr("w", F.absl(field["started"]))
        m.clr("w", F.absl(field["frames_to_start"]))
        m.move("w", F.imm(frames - 1), F.d(6))
        m.label("frame")
        m.label("blank_off")
        m.btst(3, F.absl(0xC00005))
        m.bcc("ne", "blank_off")
        m.label("blank_on")
        m.btst(3, F.absl(0xC00005))
        m.bcc("eq", "blank_on")
        if stimulus != "none":
            m.move("b", F.imm(1), F.absl(GA))
        m.immop("cmp", "w", 0x5A5A, F.absl(GA + 0x22))
        m.bcc("eq", "up")
        m.quick("add", "w", 1, F.absl(field["frames_to_start"]))
        m.dbra(6, "frame")
        m.bra("waited")
        m.label("up")
        m.move("w", F.imm(1), F.absl(field["started"]))
        m.label("waited")
        m.move("w", F.absl(GA + 0x02), F.absl(field["wp_mode"]))
        m.move("w", F.absl(GA + 0x0E), F.absl(field["flags"]))
        m.move("w", F.absl(GA + 0x24), F.absl(field["sub_wp_mode"]))
        m.move("w", F.absl(GA + 0x26), F.absl(field["sub_flags"]))
        m.move("w", F.absl(GA + 0x28), F.absl(field["sub_protected"]))
        # main writes a protected word through the window (the sub's bus requested, bank 0)
        m.move("b", F.imm(3), F.absl(GA + 1))
        m.label("grant")
        m.btst(1, F.absl(GA + 1))
        m.bcc("eq", "grant")
        m.move("w", F.absl(0x020000 + MAIN_TEST), F.d(2))
        m.move("w", F.d(2), F.d(3))
        m.immop("eor", "w", 0xFFFF, F.d(3))
        m.move("w", F.d(3), F.absl(0x020000 + MAIN_TEST))
        m.moveq(0, 4)
        m.alu("cmp", "w", F.absl(0x020000 + MAIN_TEST), 3)
        m.bcc("ne", "kept")
        m.moveq(1, 4)
        m.label("kept")
        m.move("w", F.d(2), F.absl(0x020000 + MAIN_TEST))
        m.move("w", F.d(4), F.absl(field["main_window_writes"]))
        # a reset of the sub processor, twice: what the register reads afterwards
        for k in range(2):
            m.move("b", F.imm(0), F.absl(GA + 1))
            m.move("w", F.imm(2000), F.d(0))
            m.label(f"held{k}")
            m.dbra(0, f"held{k}")
            m.move("b", F.imm(1), F.absl(GA + 1))
            m.move("w", F.imm(300), F.d(1))                     # until the restarted program has published again (the originals clear COMSTAT1 on the way)
            m.label(f"run{k}")
            m.label(f"off{k}")
            m.btst(3, F.absl(0xC00005))
            m.bcc("ne", f"off{k}")
            m.label(f"on{k}")
            m.btst(3, F.absl(0xC00005))
            m.bcc("eq", f"on{k}")
            m.move("b", F.imm(1), F.absl(GA))
            m.dbra(1, f"run{k}")
        m.move("w", F.absl(GA + 0x02), F.absl(field["after_reset_wp_mode"]))
        m.move("w", F.absl(GA + 0x22), F.absl(field["after_reset_comstat1"]))
        m.move("w", F.absl(GA + 0x0E), F.absl(field["after_reset_flags"]))

    def disc(self, out, sub_case=None):
        with R.LOCK:
            N.SUB_HOOK = sub_hook
            sp = N.sp_program(case="handoff")
            N.SUB_HOOK = None
        area, _ = F.system_area(self.image(), sp, "PROBE")
        out.mkdir(parents=True, exist_ok=True)
        (out / "track01.bin").write_bytes(area + bytes(2048 * 300))
        (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n')
        return out / "disc.cue"


def values(out):
    work = (out / "work_ram.bin").read_bytes()
    prg = (out / "prg_ram.bin").read_bytes()
    got = {name: struct.unpack_from(">H", work, (OUT & 0xFFFF) + 2 * i)[0] for i, name in enumerate(FIELDS)}
    got["done"] = work[R.DONE & 0xFFFF:][:2] == b"\xa5\x5a"
    for label, base in (("sub_init", 0x8004), ("sub_reinit", 0x8024)):
        got[label + "_wp_mode"], got[label + "_flags"] = struct.unpack_from(">HH", prg, base)
        for i in range(8):
            got[label + "_comstat%d" % i] = struct.unpack_from(">H", prg, base + 4 + 2 * i)[0]
    got["sp_loaded"] = prg[0x6000:0x600B] == b"MAIN-SUBCPU"
    got["sp_table_installed"] = struct.unpack_from(">I", prg, 0x5F2A)[0] >= 0x6000
    return got


def run_reference(local, variant, stimulus, frames, tag):
    probe = Handoff(stimulus, frames)
    out = local / ("probe-" + variant.name) / tag
    cue = variant.dress(probe.disc(out))
    args = [str(local / "reference"), str(variant.system), str(local / "save"), str(cue), str(frames + 2500), str(out), "--until", "%X=A55A" % (R.DONE & 0xFFFF), *variant.pads()]
    if stimulus == "start":
        for k in range(0, 40):
            args += ["--pad", "%d-%d:80" % (800 + 60 * k, 820 + 60 * k)]
    subprocess.run(args, check=True, timeout=600, capture_output=True)
    return values(out)


def run_native(local, tool, variant, stimulus, frames, tag):
    probe = Handoff(stimulus, frames)
    return values(R.native(probe, local, tag, tool, variant).out)


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--local", type=pathlib.Path, required=True)
    ap.add_argument("--tool", type=pathlib.Path)
    ap.add_argument("--variant", action="append")
    ap.add_argument("--stimulus", default="ifl2", choices=("none", "ifl2", "start"))
    ap.add_argument("--frames", type=int, default=120)
    ap.add_argument("--json", type=pathlib.Path)
    args = ap.parse_args(argv)
    local = args.local.resolve()
    F.IP_PREFIX = (local / "security-us.bin").read_bytes()      # every variant's program lies at the same address (Variant.dress swaps the block)
    rows = {}
    for name in args.variant or ["us110"]:
        variant = R.Variant(local, name)
        tag = f"handoff-{args.stimulus}-{args.frames}"
        row = {"original": run_reference(local, variant, args.stimulus, args.frames, tag)}
        if args.tool:
            row["native"] = run_native(local, args.tool.resolve(), variant, args.stimulus, args.frames, tag)
        rows[name] = row
        print(name)
        keys = sorted(set().union(*[set(v) for v in row.values()]))
        for key in FIELDS + [k for k in keys if k not in FIELDS]:
            line = " ".join(f"{side}={row[side][key]:#06x}" if not isinstance(row[side][key], bool) else f"{side}={row[side][key]}" for side in row)
            mark = "" if len(row) < 2 or row["original"][key] == row["native"][key] else "   <-- differs"
            print(f"  {key:22} {line}{mark}", flush=True)
    if args.json:
        args.json.write_text(json.dumps(rows, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
