#!/usr/bin/env python3
"""Builds libs/viewer/src/sv_tv_shaders.h from libs/viewer/shaders (ADR 0418).

The compiled shaders are committed, so that a program needs no shader compiler. `--check` compares
the digest of the sources only and needs no tools either; building needs glslangValidator and
spirv-cross.
"""
import argparse
import hashlib
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent / "libs/viewer"
SHADERS = ("pattern", "patch", "signal", "glow", "tube")


def digest():
    seen = hashlib.sha256()
    for path in sorted((ROOT / "shaders").iterdir()):
        seen.update(path.name.encode() + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return seen.hexdigest()


def build():
    lines = ["/* Made by tools/viewer_shaders.py from libs/viewer/shaders/. Do not edit. */",
             "#ifndef SEGARECOMP_VIEWER_SV_TV_SHADERS_H", "#define SEGARECOMP_VIEWER_SV_TV_SHADERS_H",
             "#include <stdint.h>", f"/* sources {digest()} */"]
    with tempfile.TemporaryDirectory() as temporary:
        for name in SHADERS:
            out = pathlib.Path(temporary) / f"{name}.spv"
            subprocess.run(["glslangValidator", "-V", "-Os", str(ROOT / "shaders" / f"{name}.frag"), "-o", str(out)],
                           check=True, stdout=subprocess.DEVNULL)
            words = out.read_bytes()
            numbers = [f"0x{int.from_bytes(words[i:i + 4], 'little'):x}" for i in range(0, len(words), 4)]
            lines.append(f"static const uint32_t sv_tv_{name}_spv[] = {{")
            lines += [",".join(numbers[i:i + 16]) + "," for i in range(0, len(numbers), 16)]
            lines.append("};")
            text = subprocess.run(["spirv-cross", str(out), "--msl", "--msl-version", "20100", "--msl-decoration-binding"],
                                  check=True, capture_output=True, text=True).stdout
            lines.append(f"static const char *const sv_tv_{name}_msl[] = {{")  # by lines: compilers limit a string
            lines += ['"' + line.replace("\\", "\\\\").replace('"', '\\"') + '\\n",' for line in text.splitlines()]
            lines.append("0};")
    return "\n".join(lines + ["#endif", ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    options = parser.parse_args()
    target = ROOT / "src/sv_tv_shaders.h"
    if options.check:
        if f"/* sources {digest()} */\n" not in target.read_text():
            sys.exit("sv_tv_shaders.h is older than libs/viewer/shaders/: run tools/viewer_shaders.py")
        return
    target.write_text(build(), newline="\n")


if __name__ == "__main__":
    main()
