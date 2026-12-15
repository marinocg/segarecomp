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
SECTORS = 24
CASES = ("boot", "large_ip", "not_bootable", "bad_sp", "bad_sp_table")


def ip_program(pad):
    m = F.Asm(0xFF0000)
    m.move("w", F.imm(0x1111), F.absl(RESULT))
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))      # COMSTAT1
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(RESULT + 2))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    code = m.assemble()
    return code + bytes(pad)


def sp_program(bad_table=False):
    table_offset = 0x20
    code = F.Asm(0x6000 + table_offset + 8)
    code.label("init")
    code.move("w", F.imm(0x3333), F.absl(SUB_MARK))
    code.rts()
    code.label("main")
    code.move("w", F.imm(0x4444), F.absl(SUB_MARK + 2))
    code.move("w", F.imm(0x5A5A), F.absl(GA_SUB + 0x22))     # COMSTAT1
    code.stop(0x2700)
    code.label("int2")
    code.rts()
    body = code.assemble()
    base = 0x6000 + table_offset
    offsets = [code.labels[k] - base for k in ("init", "main", "int2")] + [0]
    table = b"".join(struct.pack(">H", o) for o in offsets)
    size = table_offset + len(table) + len(body)
    header = b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIII I", 0x0100, 0, 0, size, 0x7FF0 if bad_table else table_offset, 0)
    assert len(header) == table_offset
    return header + table + body


def build(case, out, variant="cooked"):
    if case not in CASES:
        raise SystemExit(f"unknown case {case}")
    ip = ip_program(0x700 if case == "large_ip" else 0)
    sp = sp_program(bad_table=(case == "bad_sp_table"))
    area, extents = F.system_area(ip, sp, case.upper()[:11])
    area = bytearray(area)
    if case == "not_bootable":
        area[0:16] = b"NOT A BOOT DISC "
    if case == "bad_sp":
        struct.pack_into(">I", area, 0x44, 0x00100000)
    users = [bytes(area[i * 2048:(i + 1) * 2048]) for i in range(16)] + [bytes(((i * 7 + lba) & 0xFF) for i in range(2048)) for lba in range(16, SECTORS)]
    out.mkdir(parents=True, exist_ok=True)
    track = b"".join(F.raw_sector(lba, u) if variant == "raw" else u for lba, u in enumerate(users))
    (out / "track01.bin").write_bytes(track)
    mode = "MODE1/2352" if variant == "raw" else "MODE1/2048"
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\n' % mode, newline="\n")
    expect = {"case": case, "extents": extents, "ip": ip.hex(), "sp": sp.hex(), "result": RESULT, "done": DONE, "sub_mark": SUB_MARK,
              "boot_result": {"boot": 1, "large_ip": 1, "not_bootable": 0x8003, "bad_sp": 0x8004, "bad_sp_table": 0x8005}[case]}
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
