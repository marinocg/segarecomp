"""Regenerate or verify the independent SH-2 expected states on Linux (GCC).

git clone https://github.com/Yabause/yabause.git /tmp/yab
git -C /tmp/yab checkout 7e38821dbac265490f115e163c523a939acda759
python3 tests/sh2_oracle.py /tmp/yab  # add --write to regenerate
python3 tests/sh2_oracle.py /tmp/yab --fixture build/dev/tests/sh2_fixture

This separate GPL-2.0-or-later reference process includes Yabause's unmodified
yabause/src/sh2int.c to reach its static decode(SHMT_SH2, ...) and SH2delay.
No emulator source or linked binary is redistributed. CI replays numeric
expectations against the generated program only. Each input line is a
big-endian opcode and either its slot or padding. BT/S and BF/S use a compare
in the slot. For ordinary two-instruction sequences the second word is a successor, not a slot. JMP and JSR mutate their target register in the slot.

Scope: aligned accesses, TRAPA and RTE, no caches, waits or asynchronous interrupts. Yabause
provides a regression check on nominal cycles only, not hardware timing. Taken slot literals are deliberately absent because
Yabause disagrees with the documented PC base (docs/references/sh2.md).
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

REV = "7e38821dbac265490f115e163c523a939acda759"
HERE = Path(__file__).resolve().parent


def check_catalog(exe, fixture):
    """Compare acceptance, never infer legality from an emulator alone."""
    oracle = subprocess.check_output([exe, "--catalog"], timeout=10)
    rows = subprocess.check_output([fixture, "--catalog"], timeout=10).decode().splitlines()
    if len(oracle) != 65536 or len(rows) != 65536:
        raise SystemExit("incomplete SH-2 catalog")
    # Yabause ignores bits 11..8 in these eight fixed, operandless forms.
    # Require the stricter manual encoding in production (0n09 is not NOP).
    aliases = {n << 8 | op for n in range(1, 16)
               for op in (8, 9, 11, 24, 25, 27, 40, 43)}
    for word, (entry, bit) in enumerate(zip(rows, oracle)):
        legal = entry.split()[0] not in {"reserved", "variant"}
        if (word in aliases and legal) or (legal or word in aliases) != (bit == ord("1")):
            raise SystemExit(f"unexpected SH-2 legality discrepancy at {word:04x}")
    print("65536 words checked, 120 known Yabause aliases rejected")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--fixture", type=Path, help="also cross-check instruction legality")
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    git = ["git", "-C", str(args.checkout)]
    if subprocess.check_output(git + ["rev-parse", "HEAD"]).decode().strip() != REV:
        raise SystemExit(f"expected Yabause {REV}")
    if subprocess.check_output(git + ["status", "--porcelain", "--", "yabause/src"]):
        raise SystemExit("use a clean Yabause source tree")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "yabause-vectors"
        subprocess.run([
            "gcc", "-O2", "-fwrapv", "-DHAVE_STDINT_H", "-ffunction-sections",
            "-fdata-sections", "-Wl,--gc-sections", "-I", args.checkout / "yabause/src",
            HERE / "sh2_oracle_yabause.c", "-o", exe,
        ], check=True, timeout=60)
        if args.fixture:
            check_catalog(exe, args.fixture)
        rows = (HERE / "sh2_oracle.txt").read_bytes()
        output = subprocess.check_output([exe], input=rows, timeout=10).decode("ascii")
    path = HERE / "sh2_oracle_expected.inc"
    if args.write:
        path.write_text(output, encoding="ascii")
    elif path.read_text(encoding="ascii") != output:
        raise SystemExit("independent SH-2 vectors differ")
    print(f"{output.count('{')} SH-2 cases from Yabause {REV}")


if __name__ == "__main__":
    main()
