"""Generate and execute the authored post-firmware board and disc fixtures."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import sh2_probes

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
BOARD = ROOT / "platforms/saturn"
sys.path.insert(0, str(ROOT / "tools"))
from host_cc import STRICT_C11


def both(n, size=4):
    return n.to_bytes(size, "little") + n.to_bytes(size, "big")


def record(name, block, size=8, flags=0):
    data = bytearray((34 + len(name)) & ~1)
    data[0] = len(data)
    data[2:18] = both(block) + both(size)
    data[25] = flags
    data[28:32] = both(1, 2)
    data[32] = len(name)
    data[33:33 + len(name)] = name
    return data


def media():
    data = bytearray(22 * 2048)
    data[:16] = b"SEGA SEGASATURN "
    data[224:248] = bytes.fromhex("00000800 00000000 06100000 060ff000 06000000 00000000")
    p = 16 * 2048
    data[p:p+7] = b"\x01CD001\x01"
    data[p+80:p+88] = both(22)
    data[p+120:p+132] = both(1, 2) * 2 + both(2048, 2)
    root = record(b"\0", 18, 2048, 2)
    data[p+156:p+190] = root
    data[p+881] = 1
    data[p+2048:p+2055] = b"\xffCD001\x01"
    directory = (root + record(b"\1", 18, 2048, 2) + record(b"BOOT.BIN;1", 19)
                 + record(b"NEXT.BIN;1", 20) + record(b"DATA.BIN;1", 21))
    data[18*2048:18*2048+len(directory)] = directory
    for block, first in [(19, 1), (20, 2), (21, 3)]:
        data[block*2048:block*2048+8] = bytes([225, first]) + bytes.fromhex("7104001b0009")
    return data


def disc(generator, out):
    cue = out / "fixture.cue"
    cue.write_text('FILE "fixture.bin" BINARY\n TRACK 01 MODE1/2048\n INDEX 01 00:00:00\n')
    path = out / "fixture.bin"
    data = media()
    cmd = [generator, out, "--disc", cue]
    for offset, replacement in [(0, b"?"), (224, bytes.fromhex("fffffffc")),
                                (240, bytes.fromhex("fffffffc")), (243, b"\2"),
                                (data.index(b"DATA.BIN"), b"BOOT"),
                                (data.index(b"NEXT.BIN") - 31, both(19)),
                                (data.index(b"BOOT.BIN") - 23, both(0xfffffffc)),
                                (19 * 2048, data[21 * 2048:21 * 2048 + 8]), (247, None)]:
        bad = data.copy()
        if replacement is None:
            bad = bad[:offset]
        else:
            bad[offset:offset+len(replacement)] = replacement
        path.write_bytes(bad)
        if subprocess.run(cmd, timeout=10).returncode != 2:
            raise RuntimeError(f"invalid media at {offset} did not fail cleanly")
    path.write_bytes(data)
    lines = subprocess.check_output(cmd, timeout=15, text=True).splitlines()
    for i, block in enumerate((19, 20)):
        digest = sha256(data[block*2048:block*2048+8]).hexdigest()
        if lines[i] != f"{block} 100663296 8 {digest}":
            raise RuntimeError(lines)
    return path


def compile_run(cc, out, name, *args, extra=()):
    units = sorted(out.glob("*.c"))
    definitions = sum(len(re.findall(r"sh2_stop\s+sh2_run\s*\([^;]*?\)\s*\{",
                                     unit.read_text())) for unit in units)
    if definitions != 1:
        raise RuntimeError(f"expected one SH-2 dispatcher, got {definitions}")
    exe = out / f"{name}.exe"
    subprocess.run([cc, *STRICT_C11, "-I", ROOT / "libs/codegen/c11/include",
                    "-I", out, "-I", BOARD, *units, BOARD / "machine.c", BOARD / "cache.c", BOARD / "chip.c", BOARD / "cd.c",
                    BOARD / "smpc.c", BOARD / "scu.c", BOARD / "video.c", BOARD / "synth.c", BOARD / "state.c", HERE / f"{name}.c", *extra, "-o", exe], check=True, timeout=60)
    subprocess.run([exe, *args], check=True, timeout=60)


def reference(rows):
    # Independent literal output, including every black pixel outside the scene.
    pixels = bytearray(352 * 224 * 2)
    for y, row in enumerate(rows):
        for x, color in enumerate(row):
            offset = 2 * (y * 352 + x)
            pixels[offset:offset+2] = color.to_bytes(2, "big")
    return pixels


def run(generator, cc, cxx, aot, sound, cli):
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        inputs, code = out / "probes.bin", out / "probes.txt"
        images = [data for _, data in sh2_probes.cases()]
        inputs.write_bytes(b"".join(images))
        code.write_text("\n".join(image[:32].hex(" ", 2) for image in images))
        subprocess.run([generator, out, "--saturn", code], check=True, timeout=15)
        compile_run(cc, out, "saturn_native", inputs)
        compile_run(cc, out, "saturn_devices")
        compile_run(cc, out, "saturn_synth")
        compile_run(cc, out, "saturn_state")
        compile_run(cc, out, "saturn_raster")
        compile_run(cc, out, "saturn_mod", extra=(BOARD / "mod/sat_mod.c", "-I", BOARD / "sdk", "-I", ROOT / "platforms/sdk"))
        compile_run(cc, out, "saturn_video", out / "frames")
        background = reference([[31], [0, 31744, 992, 31744, 31744],
                                [0, 992, 992, 992, 992], [0, 992, 992, 992, 992]])
        composed = reference([[31], [1, 2, 992, 4, 31744, 6],
                              [0, 16, 8, 18, 19, 20], [0, 992, 16, 18, 19, 20]])
        if (out / "frames").read_bytes() != (background + composed) * 3:
            raise RuntimeError("frame mismatch")
        print("RGB555", sha256(background).hexdigest(), sha256(composed).hexdigest())
        cd = out / "disc"
        cd.mkdir()
        compile_run(cc, cd, "saturn_disc", disc(generator, cd))
        import saturn_guest
        saturn_guest.run(cd, cc, cxx, aot, ROOT, media, sound, cli)


if __name__ == "__main__":
    run(*sys.argv[1:])
