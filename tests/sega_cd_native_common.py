"""SEG-154 (ADR 0366): shared helpers of the native Sega CD firmware tests (fixture discs, native builds, runs). Arguments: <segarecomp> <cc> <source-root>."""
import json
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
FIXTURE = ROOT / "tools" / "sega_cd_native_firmware_fixture.py"
BUDGET = "20000000"
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def build_disc(tmp, case, variant="cooked"):
    out = tmp / f"{case}-{variant}"
    expect = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", case, "--out", str(out), "--variant", variant],
                                       check=True, capture_output=True, text=True).stdout)
    return out, expect


def build_program(tmp, disc, name):
    out = tmp / ("build-" + name)
    done = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--output", str(out), "--runtime-dir", str(ROOT),
                           "--cc", CC, "--budget", BUDGET, "--cache-dir", str(tmp / "objects")], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return out, done, status


def run(program, disc, *extra):
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", BUDGET, *extra], capture_output=True, text=True, timeout=300)
    try:
        return json.loads(done.stdout)
    except ValueError:
        return {"result": "unparsable", "stdout": done.stdout[:500], "exit": done.returncode}


def be16(b, at):
    return (b[at] << 8) | b[at + 1]


def be32(b, at):
    return int.from_bytes(b[at:at + 4], "big")


sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_backup_ram as backup_ram_tool  # noqa: E402


class BramModel:
    """An independent Python implementation of the published backup RAM format math, written from the format description, not from the C codec."""

    def __init__(self, image):
        self.b = bytearray(image)
        self.blocks = len(image) // 64
        self.f6, self.f8 = self.field(0x43, 6), self.field(0x11D, 8)

    @staticmethod
    def field(poly, bits):
        n = (1 << bits) - 1
        exp, log, x = [0] * (2 * n), [0] * (n + 1), 1
        for i in range(n):
            exp[i], log[x] = x, i
            x <<= 1
            if x >> bits:
                x ^= poly
        for i in range(n, 2 * n):
            exp[i] = exp[i - n]
        return exp, log, n

    @staticmethod
    def mul(f, c, g):
        exp, log, n = f
        return 0 if c == 0 else exp[(log[c] + g) % n]

    @staticmethod
    def crc(data):
        c = 0
        for byte in data:
            c ^= byte << 8
            for _ in range(8):
                c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
        return c

    G6, G8 = [20, 58, 56, 18, 26, 6, 59, 57, 19, 27, 7, 1], [87, 166, 113, 75, 198, 25, 167, 114, 76, 199, 26, 1]
    L6 = [0x2D, 0x2E, 0x2F, 0x08, 0x11, 0x1A, 0x23, 0x2C]

    def rs6_pos(self, b):
        return [b + 9 * i for i in range(5)] + [self.L6[b], 0x30 + b, 0x38 + b]

    def column(self, raw, b):
        return [sum(((raw[b + 8 * r] >> (7 - j)) & 1) << (7 - r) for r in range(8)) for j in range(8)]

    def encode(self, payload):
        c = self.crc(payload)
        frame = bytes([c >> 8, c & 0xFF]) + payload + bytes([(~c >> 8) & 0xFF, ~c & 0xFF])
        bits = int.from_bytes(frame, "big")
        raw = [((bits >> (288 - 6 * (k + 1))) & 63) << 2 for k in range(48)] + [0] * 16
        for b in range(8):
            pos = self.rs6_pos(b)
            sym = [raw[i] >> 2 for i in pos[:6]]
            p6 = p7 = 0
            for i in range(6):
                p6 ^= self.mul(self.f6, sym[i], self.G6[i])
                p7 ^= self.mul(self.f6, sym[i], self.G6[i + 6])
            raw[pos[6]], raw[pos[7]] = p6 << 2, p7 << 2
        for b in range(8):
            sym = self.column(raw, b)
            p6 = p7 = 0
            for i in range(6):
                p6 ^= self.mul(self.f8, sym[i], self.G8[i])
                p7 ^= self.mul(self.f8, sym[i], self.G8[i + 6])
            for r in range(8):
                raw[b + 8 * r] = (raw[b + 8 * r] & 0xFC) | (((p6 >> (7 - r)) & 1) << 1) | ((p7 >> (7 - r)) & 1)
        return bytes(raw)

    def decode(self, raw):   # a clean block only (this test's images need no correction): the CRC matches and the block is its own encoding
        bits = 0
        for k in range(48):
            bits = (bits << 6) | (raw[k] >> 2)
        payload = bits.to_bytes(36, "big")[2:34]
        return payload if self.encode(payload) == bytes(raw) else None

    def counter(self, off):
        words = [be16(self.b, len(self.b) - 64 + off + 2 * i) for i in range(4)]
        for v in words[:2]:
            if words.count(v) >= 3:
                return v
        return -1

    def put_counters(self, free, files):
        at = len(self.b) - 64
        self.b[at + 0x10:at + 0x18] = struct.pack(">H", free) * 4
        self.b[at + 0x18:at + 0x20] = struct.pack(">H", files) * 4

    def dir_block(self, k):
        return self.blocks - 2 - k // 2

    def entries(self):
        out = []
        for k in range(self.counter(0x18)):
            at = 64 * self.dir_block(k)
            payload = self.decode(self.b[at:at + 64])
            if payload is None:
                return None
            e = payload[16:32] if k % 2 == 0 else payload[0:16]
            out.append((e[:11].decode("ascii"), e[11], be16(e, 12), be16(e, 14)))
        return out

    def write_dir(self, entries, first_slot, last_slot):   # every block holding a slot in [first, last] rewritten; unused halves zero
        def rec(e):
            return e[0].encode("ascii") + bytes([e[1]]) + struct.pack(">HH", e[2], e[3])
        for blk in sorted({self.dir_block(k) for k in range(first_slot, last_slot + 1)}):
            even = 2 * (self.blocks - 2 - blk)
            payload = (rec(entries[even + 1]) if even + 1 < len(entries) else bytes(16)) + (rec(entries[even]) if even < len(entries) else bytes(16))
            self.b[64 * blk:64 * blk + 64] = self.encode(payload)

    def append(self, name, mode, data):
        es = self.entries()
        free, n = self.counter(0x10), len(es)
        unit = 64 if mode == 0 else 32
        size = len(data) // unit
        start = 1 if not es else es[-1][2] + es[-1][3]
        for i in range(size):
            chunk = data[unit * i:unit * (i + 1)]
            self.b[64 * (start + i):64 * (start + i + 1)] = chunk if mode == 0 else self.encode(chunk)
        es.append((name, mode, start, size))
        self.write_dir(es, n, n)
        self.put_counters(free - (1 if n % 2 else 0) - size, n + 1)

    def delete(self, name):
        es = self.entries()
        free, n = self.counter(0x10), len(es)
        k = [e[0] for e in es].index(name)
        gone = es[k][3]
        moved = []
        for e in es[k + 1:]:
            for blk in range(e[2], e[2] + e[3]):
                self.b[64 * (blk - gone):64 * (blk - gone + 1)] = self.b[64 * blk:64 * (blk + 1)]
            moved.append((e[0], e[1], e[2] - gone, e[3]))
        es = es[:k] + moved
        self.write_dir(es, k, n - 1)
        self.put_counters(free + (1 if (n - 1) % 2 else 0) + gone, n - 1)

    def read(self, name):
        for e in self.entries():
            if e[0] == name:
                data = b""
                for blk in range(e[2], e[2] + e[3]):
                    raw = bytes(self.b[64 * blk:64 * blk + 64])
                    data += raw if e[1] == 0 else (self.decode(raw) or b"?")
                return e, data
        return None, None
