#!/usr/bin/env python3
"""SEG-154 (ADR 0365): build the project-owned Sega CD firmware image reproducibly from platforms/sega-cd/firmware/src. Stdlib only.

Two stages, both with the pinned GNU m68k cross toolchain (assembler, C compiler for -mcpu=68000, linker, objcopy):
  1. the sub kernel (sub/*.s, sub/*.c, common/*.c) linked at its PRG-RAM address by link/sub.ld -> sub_kernel.bin
  2. the main image (main/*.s, main/*.c, common/*.c) linked at $000000 by link/main.ld; main/payload.s `.incbin`s sub_kernel.bin
The result is a flat image padded to a whole number of KiB with $FF, plus firmware.json (version, ABI version, size, SHA-256, sub kernel extent and
digest, toolchain versions). Nothing time- or path-dependent enters the image (-ffile-prefix-map, no debug sections, sorted inputs).

usage:
  sega_cd_firmware_build.py build  [--out DIR]          build into DIR (default: a temporary directory) and print the manifest
  sega_cd_firmware_build.py check                       rebuild and require byte equality with the committed manifest and C include (exit 77 = toolchain absent: skipped)
  sega_cd_firmware_build.py install                     rebuild and overwrite the committed manifest, image include and identity header
  sega_cd_firmware_build.py extract --out FILE          write the committed image (from the C include) as a flat file, no toolchain needed

The committed form of the image is scd_firmware_image.inc (the repository never stores *.bin files); segarecomp embeds it.
"""
import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW = ROOT / "platforms" / "sega-cd" / "firmware"
SRC = FW / "src"
MANIFEST = FW / "firmware.json"
INCLUDE = FW / "scd_firmware_image.inc"
IDENTITY = FW / "scd_firmware_identity.h"
PREFIX = "m68k-linux-gnu-"
TOOLS = ("as", "gcc", "ld", "objcopy")
SKIP = 77
CFLAGS = ["-mcpu=68000", "-Os", "-ffreestanding", "-fno-builtin", "-fno-pic", "-fno-pie", "-fomit-frame-pointer", "-fno-common", "-fno-asynchronous-unwind-tables",
          "-fno-ident", "-fno-tree-loop-distribute-patterns", "-nostdlib", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g0", "-ffunction-sections", "-fdata-sections"]
ASFLAGS = ["-mcpu=68000", "--register-prefix-optional"]


def tool(name):
    return PREFIX + name


def toolchain_present():
    return all(shutil.which(tool(t)) for t in TOOLS)


def toolchain_versions():
    out = {}
    for t in ("as", "gcc", "ld"):
        first = subprocess.run([tool(t), "--version"], capture_output=True, text=True, check=True).stdout.splitlines()[0]
        out[t] = first
    return out


def run(cmd, cwd):
    done = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if done.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + done.stdout + done.stderr)
        raise SystemExit(f"firmware build failed: {pathlib.Path(cmd[0]).name}")


def compile_set(work, dirs, tag, defines):
    objs = []
    inc = ["-I", str(SRC / "include")]
    for d in dirs:
        for src in sorted((SRC / d).glob("*.s")) + sorted((SRC / d).glob("*.S")) + sorted((SRC / d).glob("*.c")):
            obj = work / f"{tag}-{d}-{src.stem}.o"
            if src.suffix == ".c":
                run([tool("gcc"), *CFLAGS, *defines, *inc, f"-ffile-prefix-map={SRC}=fw", "-c", str(src), "-o", str(obj)], work)
            elif src.suffix == ".S":
                run([tool("gcc"), "-mcpu=68000", "-x", "assembler-with-cpp", *defines, *inc, "-Wa,--register-prefix-optional",
                     f"-ffile-prefix-map={SRC}=fw", "-c", str(src), "-o", str(obj)], work)
            else:
                run([tool("as"), *ASFLAGS, "-I", str(work), "-I", str(SRC / "include"), str(src), "-o", str(obj)], work)
            objs.append(obj)
    return objs


def link(work, objs, script, name):
    elf = work / f"{name}.elf"
    run([tool("ld"), "-nostdlib", "--no-dynamic-linker", "-static", "--build-id=none", "--gc-sections", "-T", str(SRC.parent / "link" / script), "-o", str(elf),
         *[str(o) for o in objs], "-Map", str(work / f"{name}.map")], work)
    out = work / f"{name}.bin"
    run([tool("objcopy"), "-O", "binary", str(elf), str(out)], work)
    return out


def symbols(work, name):
    done = subprocess.run([tool("objdump") if shutil.which(tool("objdump")) else tool("nm"), "-t", str(work / f"{name}.elf")], capture_output=True, text=True, check=True)
    syms = {}
    for line in done.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and len(parts[0]) == 8 and parts[-1].startswith("fw_"):
            try:
                syms[parts[-1]] = int(parts[0], 16)
            except ValueError:
                pass
    return syms


def build(out_dir):
    meta = json.loads((SRC / "firmware.meta.json").read_text(encoding="utf-8"))
    work = pathlib.Path(out_dir)
    work.mkdir(parents=True, exist_ok=True)
    sub_objs = compile_set(work, ["sub", "common"], "sub", ["-DFW_CPU_SUB=1"])
    sub_bin = link(work, sub_objs, "sub.ld", "sub_kernel")
    sub_syms = symbols(work, "sub_kernel")
    shutil.copyfile(sub_bin, work / "sub_kernel.payload")
    main_objs = compile_set(work, ["main", "common"], "main", ["-DFW_CPU_MAIN=1"])
    main_bin = link(work, main_objs, "main.ld", "main")
    main_syms = symbols(work, "main")
    image = bytearray(main_bin.read_bytes())
    if len(image) > meta["max_size"]:
        raise SystemExit(f"firmware image {len(image)} bytes exceeds {meta['max_size']}")
    pad = (-len(image)) % 1024
    image += b"\xff" * pad
    sub = sub_bin.read_bytes()
    manifest = {
        "schema": "segarecomp.sega-cd.firmware-image.v1",
        "name": meta["name"],
        "implementation_version": meta["implementation_version"],
        "abi_version": meta["abi_version"],
        "compatibility_profile": meta["compatibility_profile"],
        "size": len(image),
        "sha256": hashlib.sha256(image).hexdigest(),
        "sub_kernel": {"base": sub_syms.get("fw_sub_base", 0), "size": len(sub), "sha256": hashlib.sha256(sub).hexdigest(),
                       "rom_offset": main_syms.get("fw_sub_payload", 0)},
        "symbols": {"main": dict(sorted(main_syms.items())), "sub": dict(sorted(sub_syms.items()))},
        "toolchain": toolchain_versions(),
    }
    (work / "image.bin").write_bytes(bytes(image))
    (work / "firmware.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return bytes(image), manifest


def identity_header(manifest):
    return "\n".join([
        "/* Generated by tools/sega_cd_firmware_build.py from platforms/sega-cd/firmware (ADR 0365). Do not edit. Valid C11 and C++. */",
        "#ifndef SCD_FIRMWARE_IDENTITY_H", "#define SCD_FIRMWARE_IDENTITY_H",
        f"#define SCD_FIRMWARE_IMAGE_SIZE {manifest['size']}U",
        f"#define SCD_FIRMWARE_IMAGE_SHA256 \"{manifest['sha256']}\"",
        f"#define SCD_FIRMWARE_IMPLEMENTATION_VERSION \"{manifest['implementation_version']}\"",
        f"#define SCD_FIRMWARE_ABI_VERSION {manifest['abi_version']}U",
        f"#define SCD_FIRMWARE_COMPATIBILITY_PROFILE \"{manifest['compatibility_profile']}\"",
        f"#define SCD_FIRMWARE_MAIN_FAULT_HALT 0x{manifest['symbols']['main'].get('fw_main_fault_halt', 0):06X}U",
        f"#define SCD_FIRMWARE_SUB_FAULT_HALT 0x{manifest['symbols']['sub'].get('fw_sub_fault_halt', 0):06X}U",
        f"#define SCD_FIRMWARE_MAIN_FAULT_RECORD 0x{manifest['symbols']['main'].get('fw_main_fault_record', 0):06X}U",
        f"#define SCD_FIRMWARE_SUB_FAULT_RECORD 0x{manifest['symbols']['sub'].get('fw_sub_fault_record', 0):06X}U",
        "#endif", ""])


def c_include(image, manifest):
    lines = ["/* Generated by tools/sega_cd_firmware_build.py from platforms/sega-cd/firmware (ADR 0365). Do not edit. */",
             "static const unsigned char scd_firmware_image[SCD_FIRMWARE_IMAGE_SIZE] = {"]
    for i in range(0, len(image), 16):
        lines.append("  " + ",".join(f"0x{b:02x}" for b in image[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build", "check", "install", "extract"))
    ap.add_argument("--out")
    args = ap.parse_args(argv)
    if args.command == "extract":
        text = INCLUDE.read_text(encoding="utf-8")
        body = text[text.index("{") + 1:text.rindex("}")]
        data = bytes(int(v, 16) for v in body.replace("\n", "").split(",") if v.strip())
        manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
        if len(data) != manifest["size"] or hashlib.sha256(data).hexdigest() != manifest["sha256"]:
            print("error: the committed include does not match the manifest", file=sys.stderr)
            return 1
        pathlib.Path(args.out).write_bytes(data)
        print(f"wrote {len(data)} bytes sha256 {manifest['sha256']}")
        return 0
    if not toolchain_present():
        print(f"skipped: the {PREFIX}{{{','.join(TOOLS)}}} toolchain is not installed")
        return SKIP if args.command == "check" else 1
    with tempfile.TemporaryDirectory() as tmp:
        image, manifest = build(args.out or tmp)
        if args.command == "build":
            print(json.dumps(manifest, indent=2, sort_keys=True))
            return 0
        include = c_include(image, manifest)
        if args.command == "install":
            MANIFEST.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
            INCLUDE.write_text(include, encoding="utf-8")
            IDENTITY.write_text(identity_header(manifest), encoding="utf-8")
            print(f"installed {manifest['size']} bytes sha256 {manifest['sha256']}")
            return 0
        committed = json.loads(MANIFEST.read_text(encoding="utf-8"))
        problems = []
        drop = lambda m: {k: v for k, v in m.items() if k != "toolchain"}
        if drop(committed) != drop(manifest):
            problems.append("manifest differs from the rebuilt manifest")
        if committed.get("toolchain") != manifest["toolchain"]:
            print(f"note: toolchain differs from the recorded one ({committed.get('toolchain')} vs {manifest['toolchain']})")
        if INCLUDE.read_text(encoding="utf-8") != include:
            problems.append("image include differs from the image")
        if IDENTITY.read_text(encoding="utf-8") != identity_header(manifest):
            problems.append("identity header differs from the manifest")
        for p in problems:
            print("FAIL  " + p)
        print("ok    firmware image reproduces byte-identically" if not problems else f"{len(problems)} failure(s)")
        return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
