#!/usr/bin/env python3
"""SEG-153-T051: MULU/MULS/DIVU/DIVS.W with a statically foldable source, compiled and executed.

The four instructions are lowered from `(xxx).W` and `(xxx).L` (work RAM) and `(d16,PC)` (an immutable cartridge word). Every one of them
used to become a typed `c4_lowering_gap` stop because no retained source fact existed for the family. The expected results are computed
here from the MC68000 definition of each instruction (32-bit product; remainder:quotient; overflow leaves Dn unchanged).
With the retained fact removed the generated program must still stop honestly.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
KINDS = ("mulu", "muls", "divu", "divs")
SOURCES = ("absolute-word", "absolute-long", "pc-relative")
ROM_WORD = 0x8007
VECTORS = ((0x0007, 0x12340003), (0xFFFE, 0x0001FFFF), (0x8000, 0xFFFF8000), (0x0003, 0xFFFFFFF4), (0x0001, 0x00010000))

ACTUAL = r'''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"
#include "generated.c"
int main(int argc, char **argv) {
  int i;
  for (i = 1; i + 1 < argc; i += 2) {
    GenesisRuntime r = {0};
    GenesisControlTransfer t;
    const uint32_t word = (uint32_t)strtoul(argv[i], NULL, 0);
    r.pc = UINT32_C(0x00000B00); r.d[0] = (uint32_t)strtoul(argv[i + 1], NULL, 0); r.a[7] = UINT32_C(0x00FF0100); r.sr = UINT32_C(0x2700);
    r.work_ram[UINT32_C(0x8080)] = (uint8_t)(word >> 8U); r.work_ram[UINT32_C(0x8081)] = (uint8_t)word;
    t = genesis_bridge_dispatch(&r);
    printf("%08X %X %d\n", (unsigned)r.d[0], (unsigned)(r.sr & UINT32_C(0xF)), t.stop.diagnostic_category == GENESIS_DIAG_C4_LOWERING_GAP);
  }
  return 0;
}
'''


def signed(value, bits):
    return value - (1 << bits) if value >> (bits - 1) else value


def expected(kind, source, dn):
    """(Dn, NZVC); NZ after an overflowing division are undefined on the MC68000 and returned as None."""
    if kind in ("mulu", "muls"):
        a, b = source, dn & 0xFFFF
        product = (signed(a, 16) * signed(b, 16) if kind == "muls" else a * b) & 0xFFFFFFFF
        return product, (8 if product >> 31 else 0) | (4 if product == 0 else 0)
    if kind == "divu":
        quotient, remainder = divmod(dn, source)
        if quotient > 0xFFFF:
            return dn, None
    else:
        n, d = signed(dn, 32), signed(source, 16)
        quotient = abs(n) // abs(d) * (1 if (n < 0) == (d < 0) else -1)
        remainder = n - quotient * d
        if not -0x8000 <= quotient <= 0x7FFF:
            return dn, None
    quotient &= 0xFFFF
    return (remainder & 0xFFFF) << 16 | quotient, (8 if quotient >> 15 else 0) | (4 if quotient == 0 else 0)


def checked(args, **kwargs):
    result = subprocess.run(args, text=True, capture_output=True, **kwargs)
    assert result.returncode == 0, (args, result.stdout[-2000:], result.stderr[-2000:])
    return result


def main():
    executable, compiler = sys.argv[1:]
    environment = os.environ.copy()
    if not environment.get("SDKROOT") and shutil.which("xcrun"):
        environment["SDKROOT"] = checked(["xcrun", "--show-sdk-path"]).stdout.strip()
    flags = [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic"]
    include = ["-I", str(ROOT / "platforms/genesis/runtime")]
    with tempfile.TemporaryDirectory() as directory:
        temp = pathlib.Path(directory)
        runtime = temp / "runtime.o"
        checked(flags + include + ["-c", str(ROOT / "platforms/genesis/runtime/runtime.c"), "-o", str(runtime)], env=environment)

        def run(kind, source, *forge):
            generated = checked([executable, "--emit-general-startup-runtime-c4-muldiv", kind, source, *forge]).stdout
            (temp / "generated.c").write_text(generated)
            (temp / "actual.c").write_text(ACTUAL)
            checked(flags + include + ["-I", str(temp), str(temp / "actual.c"), str(runtime), "-o", str(temp / "actual")], env=environment)
            rows = checked([str(temp / "actual")] + [f"{v:#x}" for pair in VECTORS for v in pair]).stdout.split("\n")
            return generated, [row.split() for row in rows if row]

        for kind in KINDS:
            for source in SOURCES:
                _, rows = run(kind, source)
                assert len(rows) == len(VECTORS)
                for (word, dn), (value, flags_out, stopped) in zip(VECTORS, rows):
                    operand = ROM_WORD if source == "pc-relative" else word
                    want, nzvc = expected(kind, operand, dn)
                    assert stopped == "0", (kind, source, "still stops at a lowering gap")
                    assert int(value, 16) == want, (kind, source, hex(operand), hex(dn), value, hex(want))
                    if nzvc is None:
                        assert int(flags_out, 16) & 3 == 2, (kind, source, "overflow sets V and clears C", flags_out)
                    else:
                        assert int(flags_out, 16) == nzvc, (kind, source, hex(operand), hex(dn), flags_out, nzvc)
            generated, rows = run(kind, "absolute-word", "missing-fact")
            assert f"GENESIS_C4_LOWERING_DIMENSIONS_{kind.upper()}_MISSING_FACT" in generated
            assert all(row[2] == "1" for row in rows), (kind, "a missing fact must stay an honest stop", rows)
    print(f"{len(KINDS) * len(SOURCES)} multiply/divide forms with a static source match over {len(VECTORS)} vectors each")


if __name__ == "__main__":
    main()
