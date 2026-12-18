"""Compile one generated image set and replay the synthetic Saturn board."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BOARD = ROOT / "platforms/saturn"
sys.path.insert(0, str(ROOT / "tools"))
from host_cc import STRICT_C11


def run(generator, cc):
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        subprocess.run([generator, out, "--saturn"], check=True, timeout=15)
        units = sorted(out.glob("*.c"))
        definitions = sum(len(re.findall(r"sh2_stop\s+sh2_run\s*\([^;]*?\)\s*\{",
                                         unit.read_text())) for unit in units)
        if definitions != 1:
            raise RuntimeError(f"expected one SH-2 dispatcher, got {definitions}")
        exe = out / "saturn.exe"
        subprocess.run([cc, *STRICT_C11, "-I", ROOT / "libs/codegen/c11/include",
                        "-I", out, "-I", BOARD, *units, BOARD / "machine.c",
                        HERE / "saturn_native.c", "-o", exe], check=True, timeout=60)
        subprocess.run([exe], check=True, timeout=10)


if __name__ == "__main__":
    run(*sys.argv[1:])
