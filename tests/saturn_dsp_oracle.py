"""Compare the authored LPS program with a separate pinned Yabause process on Linux."""
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile

from sh2_oracle import REV

REFERENCE = r"""
#include "scu.c"
int main(void) {
  static Scu board;
  static scudspregs_struct d;
  static scubp_struct bp;
  ScuRegs = &board;
  ScuDsp = &d;
  ScuBP = &bp;
  board.IMS = 0xbfff;
  d.jmpaddr = 0xffffffff;
  d.MD[0][0] = 7;
  d.ProgControlPort.part.EX = 1;
  for (int i = 0; i < 6; i++)
    if (scanf("%x", &d.ProgramRam[i]) != 1)
      return 2;
  for (int i = 0; i < 10; i++) {
    ScuExec(2);
    printf("%u %u %u %u %u %u %u %u\n", d.PC, (unsigned)d.AC.part.L,
           (unsigned)d.P.part.L, d.LOP, d.MD[1][0], d.MD[1][1], d.MD[1][2],
           d.ProgControlPort.all & 0x740000);
  }
}
SH2_struct *MSH2;
yabsys_struct yabsys;
int sh2_check_wait(SH2_struct *s, u32 a, int n) { abort(); }
void SH2SendInterrupt(SH2_struct *s, u8 v, u8 l) { abort(); }
#define BUS(T, N)                                                              \
  T FASTCALL MappedMemoryRead##N##Nocache(SH2_struct *s, u32 a) { abort(); }   \
  void FASTCALL MappedMemoryWrite##N##Nocache(SH2_struct *s, u32 a, T v) {     \
    abort();                                                                   \
  }
BUS(u8, Byte)
BUS(u16, Word)
BUS(u32, Long)
"""

BOARD = r"""
#include "dsp.h"
#include <stdio.h>
int main(void) {
  sat_dsp d = {0};
  d.ram[0][0] = 7;
  for (int i = 0; i < 10; ++i) {
    sat_compiled_dsp.step(&d);
    printf("%u %u %u %u %u %u %u %u\n", d.pc, d.a, d.p, d.loops, d.ram[1][0], d.ram[1][1],
           d.ram[1][2], d.flags & 0x740000);
  }
}
"""


def compare(checkout, compiler):
    git = ["git", "-C", checkout]
    if (subprocess.check_output([*git, "rev-parse", "HEAD"]).decode().strip() != REV
            or subprocess.check_output([*git, "status", "--porcelain", "--", "yabause/src"])):
        raise ValueError(f"expected clean Yabause {REV}")
    words = "94000005 00060000 a8000002 e8000000 10043109 f8000000"
    board = Path(__file__).resolve().parents[1] / "platforms/saturn"
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        data = bytes.fromhex(words)
        image = path / "image.bin"
        image.write_bytes(data)
        native = path / "native.c"
        native.write_bytes(subprocess.check_output(
            [compiler, "--dsp", image, sha256(data).hexdigest()], timeout=15))
        results = []
        for name, source, args in (
            ("reference", REFERENCE, ["-DHAVE_STDINT_H", "-I", checkout / "yabause/src"]),
            ("board", BOARD, ["-I", board, native]),
        ):
            unit = path / (name + ".c")
            unit.write_text(source)
            subprocess.run(["gcc", "-O3", "-flto", "-fwrapv", "-ffunction-sections",
                            "-fdata-sections", "-Wl,--gc-sections", unit, *args, "-o", path / name],
                           check=True, timeout=60)
            results.append(subprocess.check_output([path / name], input=words.encode(), timeout=10))
        if results[0] != results[1] or len(results[0].splitlines()) != 10:
            raise AssertionError(results)
        print("10 DSP steps matched", REV)


if __name__ == "__main__":
    compare(Path(sys.argv[1]), sys.argv[2])
