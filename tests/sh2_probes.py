"""Build independent big-endian SH7604 RAM probes for debugger capture (MPL-2.0)."""
from hashlib import sha256
from pathlib import Path
import json
import struct
import sys

BASE = 0x060ff800
STOP = bytes.fromhex("affe0009")  # BRA . / NOP
MASK = 0xffffffff


def image(sr, op, slot, high=0, low=0):
    data = bytearray(0x800)
    # PC-relative loads from +0x40 onwards. All tested instructions are at +0x18.
    # R15, VBR, R1, R2, MACH, MACL, SR. Separate LDC SR from the test by a NOP.
    values = (BASE + len(data), BASE + 0x100, BASE + 0x80, BASE + 0x90, high, low, sr)
    words = [0xdf0f, 0xd010, 0x402e, 0xd110, 0xd210, 0xd011, 0x400a,
             0xd011, 0x401a, 0xd011, 0x400e, 0x0009, op, slot]
    struct.pack_into(">14H", data, 0, *words)
    struct.pack_into(">7I", data, 0x40, *values)
    data[0x1c:0x20] = STOP
    for vector in (4, 6, 9, 11):
        offset = 0x500 + vector * 4
        struct.pack_into(">I", data, 0x100 + vector * 4, BASE + offset)
        data[offset:offset+4] = STOP
    return data


def cases():
    for branch, opcode in (("bt", 0x8d00), ("bf", 0x8f00)):
        for t in (0, 1):
            for name, slot in (("illegal", 0), ("branch", 0xa000), ("sleep", 0x001b)):
                yield f"{branch}-t{t}-{name}", image(0xf0 | t, opcode, slot)
    yield "sleep", image(0xf0, 0x001b, 9)
    for width, opcode in ((2, 0x412f), (4, 0x012f)):
        for alias in (False, True):
            for negative in (False, True):
                for sat in (False, True):
                    for altered in ([False, True] if width == 4 else [False]):
                        if width == 2:
                            high, low = 0xa5a50000, 0x80000000 if negative else 0x7fffffff
                        else:
                            high, low = (0xffff8000, 0) if negative else (0x7fff, MASK)
                            if altered:
                                high ^= 0x80000000
                        data = image(0x3f1 | (sat << 1), opcode - (0x10 if alias else 0),
                                     9, high, low)
                        second = 0x80 + width if alias else 0x90
                        data[0x80:0x80+width] = (-1 if negative else 1).to_bytes(width, "big", signed=True)
                        data[second:second+width] = (1).to_bytes(width, "big")
                        yield (f"mac{width}-alias{int(alias)}-neg{int(negative)}-"
                               f"s{int(sat)}-flip{int(altered)}"), data


def build(out):
    manifest = {}
    for name, data in cases():
        # Check each literal against the aligned SH-2 PC, independently of the emitter.
        loads = [(i, data[i+1]) for i in range(0, 24, 2) if data[i] >> 4 == 13]
        addresses = [((i + 4) & ~3) + 4 * disp for i, disp in loads]
        if addresses != list(range(0x40, 0x5c, 4)) or name in manifest or len(data) != 2048:
            raise ValueError(name)
        manifest[name] = sha256(data).hexdigest()
        if out:
            (out / (name + ".bin")).write_bytes(data)
    if len(manifest) != 37:
        raise ValueError("incomplete SH7604 probe set")
    return json.dumps(manifest, indent=2, sort_keys=True) + "\n"


if __name__ == "__main__":
    directory = Path(sys.argv[1])
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "sha256.json").write_text(build(directory), encoding="ascii")
