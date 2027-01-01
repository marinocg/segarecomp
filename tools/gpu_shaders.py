#!/usr/bin/env python3
"""Builds the shaders.h of a hardware renderer from its shaders folder (ADR 0398, 0429).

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

PLATFORMS = pathlib.Path(__file__).resolve().parent.parent / "platforms"
COMMON = PLATFORMS / "saturn/shaders"  # bind.glsl and full.vert are for both consoles
# name, SPIR-V set of its resources, uniform blocks, storage images
FULL = ("full.vert", 0, 0, 0)
SHADERS = {
    "saturn": [FULL, ("picture.frag", 2, 1, 4), ("sprite.vert", 0, 1, 0), ("sprite.frag", 2, 1, 0),
               ("resolve.frag", 2, 1, 1)],
    "dreamcast": [FULL, ("polygon.vert", 0, 1, 0), ("polygon.frag", 2, 1, 0), ("average.frag", 2, 1, 0)],
}


def source(console, name):
    own = PLATFORMS / console / "shaders" / name
    return own if own.exists() else COMMON / name


def digest(console):
    seen = hashlib.sha256()
    names = {p.name for p in (PLATFORMS / console / "shaders").iterdir()} | {"bind.glsl"} | {name for name, *_ in SHADERS[console]}
    for path in (source(console, name) for name in sorted(names)):
        seen.update(path.name.encode() + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return seen.hexdigest()


def compiled(folder, console, name, stage_set, uniforms, images, metal):
    out = folder / (name + (".metal.spv" if metal else ".spv"))
    command = ["glslangValidator", "-V", "-Os", f"-DSTAGE_SET={stage_set}", f"-DUNIFORM_COUNT={uniforms}",
               f"-DIMAGE_COUNT={images}", "-P#extension GL_GOOGLE_include_directive : require",
               f"-I{COMMON}", str(source(console, name)), "-o", str(out)]
    if metal:
        command.insert(2, "-DMETAL=1")
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
    return out


def build(console):
    lines = ["// Made by tools/gpu_shaders.py from shaders/. Do not edit.", "#pragma once",
             "#include <cstdint>", f"// sources {digest(console)}", "namespace shaders {"]
    with tempfile.TemporaryDirectory() as temporary:
        folder = pathlib.Path(temporary)
        for name, *place in SHADERS[console]:
            words = compiled(folder, console, name, *place, False).read_bytes()
            symbol = name.replace(".", "_")
            numbers = [f"0x{int.from_bytes(words[i:i + 4], 'little'):x}" for i in range(0, len(words), 4)]
            lines.append(f"inline constexpr uint32_t {symbol}_spv[] = {{")
            lines += [",".join(numbers[i:i + 12]) + "," for i in range(0, len(numbers), 12)]
            lines.append("};")
            metal = compiled(folder, console, name, *place, True)
            text = subprocess.run(["spirv-cross", str(metal), "--msl", "--msl-version", "20100",
                                   "--msl-decoration-binding"], check=True, capture_output=True, text=True).stdout
            lines.append(f"inline constexpr const char *{symbol}_msl[] = {{")  # by lines: compilers limit a string
            lines += ['"' + line.replace("\\", "\\\\").replace('"', '\\"') + '\\n",' for line in text.splitlines()]
            lines.append("nullptr};")
    return "\n".join(lines + ["} // namespace shaders", ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    options = parser.parse_args()
    for console in SHADERS:
        target = PLATFORMS / console / "shaders.h"
        if not options.check:
            target.write_text(build(console))
        elif f"// sources {digest(console)}\n" not in target.read_text():
            sys.exit(f"{console}: shaders.h is older than shaders/: run tools/gpu_shaders.py")


if __name__ == "__main__":
    main()
