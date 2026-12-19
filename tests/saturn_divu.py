"""Optional Linux/GCC differential, separate processes and no emulator code in the board."""
from pathlib import Path
import random
import subprocess
import sys
import tempfile

from sh2_oracle import REV

ROOT = Path(__file__).resolve().parents[1]
REFERENCE = r"""
#include "sh2core.c"
static SH2_struct c;
int main(void) {
  unsigned d,h,l,w;
  while(scanf("%x%x%x%x",&d,&h,&l,&w)==4) {
    c.onchip.DVCR=0;
    OnchipWriteLong(&c,0x100,d);
    OnchipWriteLong(&c,0x110,h);
    if(w) OnchipWriteLong(&c,0x114,l); else OnchipWriteLong(&c,0x104,l);
    printf("%08x %08x %u\n",OnchipReadLong(&c,0x114),OnchipReadLong(&c,0x110),
           OnchipReadLong(&c,0x108));
  }
}
"""
BOARD = r"""
#include "machine.h"
#include <assert.h>
#include <stdio.h>
static sat_machine m;
static unsigned reg(unsigned offset,int write,unsigned value) {
  assert(sat_bus(m.chip,0xffffff00u+offset,4,write,&value)==SH2_OK);
  return value;
}
int main(void) {
  const sat_vector vectors[]={{1,2,0x6100000,SAT_LOW,0,0,0},{2,2,0x60ff000,SAT_LOW+1024,0,0,0}};
  assert(sat_init(&m,vectors,SAT_HZ)==SH2_OK);
  unsigned d,h,l,w;
  while(scanf("%x%x%x%x",&d,&h,&l,&w)==4) {
    reg(0,1,d);
    reg(16,1,h);
    reg(w?20:4,1,l);
    printf("%08x %08x %u\n",reg(20,0,0),reg(16,0,0),reg(8,0,0));
  }
}
"""


def compare(checkout):
    git = ["git", "-C", checkout]
    if (subprocess.check_output([*git, "rev-parse", "HEAD"]).decode().strip() != REV
            or subprocess.check_output([*git, "status", "--porcelain", "--", "yabause/src"])):
        raise ValueError(f"expected clean Yabause {REV}")
    rng = random.Random(0x7604)
    rows, expected = [], []
    # Exclude zero and unrepresentable signed quotients in the C reference.
    for wide in (0, 1):
        for i in range(2048):
            d = rng.randrange(1, 1 << 31) * (-1 if i & 1 else 1)
            n = rng.randrange(-(1 << 31), 1 << 31)
            if wide:
                n = n * abs(d) // 2
            q = abs(n) // abs(d) * (-1 if (n < 0) != (d < 0) else 1)
            rows.append(f"{d & 0xffffffff:x} {(n >> 32) & 0xffffffff:x} {n & 0xffffffff:x} {wide}")
            expected.append(f"{q & 0xffffffff:08x} {(n - q*d) & 0xffffffff:08x} 0")
    data = ("\n".join(rows) + "\n").encode()
    board = ROOT / "platforms/saturn"
    flags = ["gcc", "-O3", "-flto", "-fwrapv", "-ffunction-sections", "-fdata-sections",
             "-Wl,--gc-sections"]
    with tempfile.TemporaryDirectory() as tmp:
        for name, source, args in (
            ("reference", REFERENCE, ["-DHAVE_STDINT_H", "-I", checkout / "yabause/src"]),
            ("board", BOARD, ["-I", board, "-I", ROOT / "libs/codegen/c11/include",
                              *(board / (unit + ".c") for unit in ("machine", "chip", "cache", "cd", "video", "smpc", "scu"))]),
        ):
            path = Path(tmp) / (name + ".c")
            path.write_text(source)
            exe = Path(tmp) / name
            subprocess.run([*flags, path, *args, "-o", exe], check=True, timeout=60)
            actual = subprocess.check_output([exe], input=data, timeout=10).decode().splitlines()
            for row, want, got in zip(rows, expected, actual, strict=True):
                if want != got:
                    raise ValueError((name, row, want, got))
            print(name, len(actual), "DIVU results matched")


if __name__ == "__main__":
    compare(Path(sys.argv[1]).resolve())
