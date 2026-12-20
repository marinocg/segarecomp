"""Compare palette sprite attributes with a separate pinned Yabause process on Linux.

Run python3 tests/saturn_sprite_oracle.py /tmp/yab using the sh2_oracle.py checkout.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

from sh2_oracle import REV

DRIVER = r"""
#include <stdio.h>
#include <string.h>
#ifdef REFERENCE
#include "vidshared.h"
#else
#include "video.c"
#endif
int main(void) {
  for (unsigned type = 0; type < 16; ++type) {
    for (unsigned value = 0; value < (type < 8 ? 65536 : 256); ++value) {
#ifdef REFERENCE
      u16 color = value;
      spritepixelinfo_struct s;
      Vdp1GetSpritePixelInfo(type, &color, &s);
      unsigned fields[] = {color, s.priority, s.colorcalc, s.normalshadow, s.msbshadow};
#else
      sprite_info s = sprite_attributes(type, value);
      unsigned fields[] = {s.color, s.priority, s.calculation, s.normal_shadow, s.msb_shadow};
#endif
      if (fwrite(fields, sizeof fields, 1, stdout) != 1)
        return 1;
    }
  }
}
"""


def compare(checkout):
    git = ["git", "-C", checkout]
    if (subprocess.check_output([*git, "rev-parse", "HEAD"]).decode().strip() != REV
            or subprocess.check_output([*git, "status", "--porcelain", "--", "yabause/src"])):
        raise ValueError(f"expected clean Yabause {REV}")
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        unit = Path(tmp) / "probe.c"
        unit.write_text(DRIVER)
        results = []
        for args in (["-DREFERENCE", "-I", checkout / "yabause/src"],
                     ["-I", root / "platforms/saturn", "-I", root / "libs/codegen/c11/include"]):
            exe = Path(tmp) / "probe"
            subprocess.run(["gcc", "-O2", "-ffunction-sections", "-fdata-sections",
                            "-Wl,--gc-sections", unit, *args, "-o", exe], check=True, timeout=60)
            results.append(subprocess.check_output([exe], timeout=10))
        count = 8 * (65536 + 256)
        if any(len(data) != 20 * count for data in results):
            raise AssertionError("incomplete sprite output or unsupported unsigned width")
        if results[0] != results[1]:
            index = next(i for i, pair in enumerate(zip(*results)) if pair[0] != pair[1]) // 20
            kind, value = divmod(index, 65536) if index < 524288 else divmod(index - 524288, 256)
            raise AssertionError((kind + 8 if index >= 524288 else kind, hex(value)))
        print(count, "sprite attributes matched", REV)


if __name__ == "__main__":
    compare(Path(sys.argv[1]))
