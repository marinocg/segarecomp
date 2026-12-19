"""SPDX-License-Identifier: MPL-2.0. Linux, GNU binutils 2.44 and SDL3 dummy output."""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
DIGEST = "2a06c84f902be333e2c24d584e00ef8fc9d34e6377a74b16ae103bd73981b8f0"


def build(aot):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        for source in ("pad.s", "pad.ld"):
            (path / source).write_bytes((HERE / source).read_bytes())
        for tool, args in (
            ("as", "--big --isa=sh2 -o pad.o pad.s"),
            ("ld", "-EB -T pad.ld -Map pad.map -o pad.elf pad.o"),
            ("objcopy", "-O binary pad.elf pad.bin"),
        ):
            exe = "sh4-linux-gnu-" + tool
            version = subprocess.check_output([exe, "--version"], text=True).splitlines()[0]
            if not version.endswith(" 2.44"):
                raise ValueError(version)
            subprocess.run([exe, *args.split()], check=True, cwd=path, timeout=15)
        layout = (path / "pad.map").read_text()
        symbols = {k: int(v, 16) for v, k in re.findall(r"(0x[0-9a-f]+)\s+(_start|code_end)\b", layout)}
        if symbols != {"_start": 0x201000, "code_end": 0x201066}:
            raise ValueError(symbols)
        image = path / "pad.bin"
        if sha256(image.read_bytes()).hexdigest() != DIGEST:
            raise ValueError("unexpected guest identity")
        return layout, subprocess.check_output([aot, image, "102"], timeout=15)


def compare(directory):
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_RENDER_DRIVER="software")
    for mask, color in (("0", 31), ("400", 992), ("none", 31744)):
        field = bytearray(352 * 224 * 2)
        for y in range(16):
            field[y*704:y*704+32] = color.to_bytes(2, "big") * 16
        digest = sha256(field).hexdigest()
        results = []
        for name in ("saturn-headless", "saturn-viewer"):
            args = [directory / name, "2", "--pad1", mask, "--checkpoints"]
            results.append(subprocess.check_output(args, text=True, env=env, timeout=30))
        if results[0] != results[1] or [line.split()[-1] for line in results[0].splitlines()] != [digest]*2:
            raise AssertionError(results)
        print(mask, digest)
    with tempfile.TemporaryDirectory() as work:
        schedule = Path(work) / "inputs"
        schedule.write_text("0 400 none 0")
        def play(name):
            args = [directory / name, "4", "--inputs", schedule, "--checkpoints"]
            return subprocess.check_output(args, text=True, env=env, timeout=30).splitlines()
        fields = play("saturn-headless")
        if len(fields) != 4 or fields != play("saturn-viewer"):
            raise AssertionError(fields)
        if any(len(line.split()) != 5 or len(line.split()[3]) != 64 for line in fields):
            raise AssertionError("missing checkpoint")
        schedule.write_text("0 400 0 0")
        changed = play("saturn-headless")
        if changed[:2] != fields[:2] or changed[2].split()[3] == fields[2].split()[3]:
            raise AssertionError("input edge missing or applied early")


if __name__ == "__main__":
    if len(sys.argv) == 2:
        compare(Path(sys.argv[1]))
    else:
        first = build(Path(sys.argv[1]).resolve())
        if build(Path(sys.argv[1]).resolve()) != first:
            raise AssertionError("map or generated unit differs between clean builds")
        Path(sys.argv[2]).write_bytes(first[1])
