#!/usr/bin/env python3
"""Builds libs/viewer/src/sv_canvas_shaders.h from libs/viewer/canvas_shaders (ADR 0419).

The compiled shaders are committed, so that neither a build nor a program needs a shader compiler. `--check`
compares the digest of the sources only and needs no tools; building needs glslangValidator and spirv-cross.
"""
import argparse
import hashlib
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent / "libs/viewer"
SOURCES, TARGET = ROOT / "canvas_shaders", ROOT / "src/sv_canvas_shaders.h"


def digest():
    seen = hashlib.sha256()
    for path in sorted(SOURCES.iterdir()):
        seen.update(path.name.encode() + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return seen.hexdigest()


def compiled(folder, name, metal):
    out = folder / (name + (".metal.spv" if metal else ".spv"))
    command = ["glslangValidator", "-V", "-Os", f"-DSTAGE_SET={0 if name.endswith('.vert') else 2}",
               f"-I{SOURCES}", str(SOURCES / name), "-o", str(out)]
    if metal:
        command.insert(2, "-DMETAL=1")
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
    return out


def build():
    lines = ["/* Made by tools/canvas_shaders.py from libs/viewer/canvas_shaders. Do not edit. */",
             f"/* sources {digest()} */", "#include <stdint.h>"]
    with tempfile.TemporaryDirectory() as temporary:
        folder = pathlib.Path(temporary)
        for path in sorted(SOURCES.iterdir()):
            if path.suffix == ".glsl":
                continue
            words = compiled(folder, path.name, False).read_bytes()
            symbol = "sv_" + path.name.replace(".", "_")
            numbers = [f"0x{int.from_bytes(words[i:i + 4], 'little'):x}U" for i in range(0, len(words), 4)]
            lines.append(f"static const uint32_t {symbol}_spv[] = {{")
            lines += [",".join(numbers[i:i + 16]) + "," for i in range(0, len(numbers), 16)]
            lines.append("};")
            text = subprocess.run(["spirv-cross", str(compiled(folder, path.name, True)), "--msl", "--msl-version",
                                   "20100", "--msl-decoration-binding"], check=True, capture_output=True, text=True).stdout
            lines.append(f"static const char *const {symbol}_msl[] = {{")  # by lines: compilers limit a string
            lines += ['"' + line.replace("\\", "\\\\").replace('"', '\\"') + '\\n",' for line in text.splitlines()]
            lines.append("0};")
    return "\n".join(lines + [""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    if parser.parse_args().check:
        if f"/* sources {digest()} */\n" not in TARGET.read_text():
            sys.exit("sv_canvas_shaders.h is older than libs/viewer/canvas_shaders: run tools/canvas_shaders.py")
        return
    TARGET.write_text(build())


if __name__ == "__main__":
    main()
