"""Linux probe: python3 tools/sh2_measure.py build/dev/tests/sh2_fixture"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from host_cc import STRICT_C11

ROOT = Path(__file__).resolve().parents[1]
MAIN = """
#include "native.h"
#include <stdio.h>
int main(void){
 sh2_state s={0};
 s.image=1;s.pc=0x06000000;s.r[3]=s.pc+32;
 sh2_stop stop=sh2_run(&s,3);
 if(stop!=SH2_BUDGET && stop!=SH2_MISSING)return 1;
 printf("%d",stop==SH2_MISSING);
 return 0;
}
"""


def measure(size, strategy):
    import resource
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        starts, entries = map(int, subprocess.check_output(
            [sys.argv[1], d, strategy, str(size)], timeout=30).split())
        units = sorted(d.glob("*.c"))
        source = sum(p.stat().st_size for p in [*units, d/"native.h"])
        (d/"main.c").write_text(MAIN)
        start = time.monotonic()
        subprocess.run(["cc", *STRICT_C11, "-O0", "-I", ROOT/"libs/codegen/c11/include",
                        *units, d/"main.c", "-o", d/"probe"], check=True, timeout=180)
        seconds = round(time.monotonic()-start, 3)
        peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        missing = int(subprocess.check_output([d/"probe", "--instruction-budget", "3"], timeout=5))
        assert missing == (strategy == "reach")
        print(json.dumps(dict(size=size, strategy=strategy, candidates=starts, entries=entries,
                              source=source, units=len(units), seconds=seconds, peak_kib=peak,
                              executable=(d/"probe").stat().st_size, missing=missing)), flush=True)


if __name__ == "__main__":
    if len(sys.argv) == 2:
        for size in (4096, 32768):
            for mode in ("reach", "hybrid", "broad"):
                subprocess.run([sys.executable, __file__, sys.argv[1], str(size), mode], check=True)
    else:
        measure(int(sys.argv[2]), sys.argv[3])
