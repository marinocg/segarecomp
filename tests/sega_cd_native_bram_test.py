#!/usr/bin/env python3
"""SEG-154 slice 4 (ADR 0366 section 2.10): the native Sega CD firmware's backup RAM service. Expectations are hand-derived from the fixture
(tools/sega_cd_native_firmware_fixture.py) and an independent model of the public format, never from the code under test:
  - slice 4 `_BURAM` (cases bram, bram_import, bram_selector, bram_noinit; run with --backup-ram): every BRM call's carry / D0 / D1 / A0 against
    hand-derived values, D2-D7 / A2-A6 preserved, BRMREAD / BRMDIR buffers, the final 8 KiB image byte-compared with an independent Python model of
    the public on-media format (and parsed by it), an image the model wrote read by the firmware, identical reports under partitions, the typed
    stop backup_ram_unsupported without --backup-ram, and the typed faults (selector 9: class 2; a call before BRMINIT: class 3);
usage: sega_cd_native_bram_test.py <segarecomp> <cc> <source-root>
"""
import pathlib
import struct
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from sega_cd_native_common import ROOT, be16, be32, build_disc, build_program, check, failures, run  # noqa: E402


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)

    # SEG-154 slice 4: the _BURAM service against the public backup RAM format. The expected image is produced by BramModel below - an
    # independent Python implementation of the published format math (footer and repeat codes, ECC-encoded directory, contiguous data, delete
    # compaction, free-space rule) written from the format description, not from the C codec - starting from the formatted-empty image of
    # tools/sega_cd_backup_ram.py (itself the independent GPGX layout).
    sys.path.insert(0, str(ROOT / "tools"))
    import sega_cd_backup_ram as backup_ram_tool  # noqa: E402

    class BramModel:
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

    def bram_records(prg, g):
        return [(be16(prg, g["res"] + g["rec"] * k), be32(prg, g["res"] + g["rec"] * k + 4), be32(prg, g["res"] + g["rec"] * k + 8),
                 be32(prg, g["res"] + g["rec"] * k + 12)) for k in range(len(g["sequence"]))]

    def bram_run(case, image, *extra):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        dd = tmp / ("dump-" + case)
        dd.mkdir(exist_ok=True)
        inp, out = tmp / (case + "-in.bin"), tmp / (case + "-out.bin")
        inp.write_bytes(image)
        program = o / st.get("program", "program")
        r = run(program, d, "--dump-dir", str(dd), "--backup-ram", str(inp), "--backup-ram-out", str(out), *extra)
        prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
        return d, e, program, r, prg, (out.read_bytes() if out.exists() else b""), inp

    d, e, program, r, prg, image_out, image_in = bram_run("bram", bytes(0x2000))
    g = e["bram"]
    data = {k: bytes.fromhex(v) for k, v in g["data"].items()}
    check(r.get("result") == "idle" and be16(prg, g["flag_res"]) == g["ok"],
          f"bram: the SP's _BURAM sequence completes ({r.get('result')}, {r.get('stop')}, {r.get('firmware', {}).get('fault')})")
    recs = bram_records(prg, g)
    FE = 0xFE0001
    # (carry, D0.W or None, D1 low byte/word as (mask, value) or None, A0 or None) per call - hand-derived from the format rules
    want = [(1, 2, (0xFFFF, 1), None), (0, None, None, None), (0, 2, None, None), (0, 125, (0xFFFF, 0), None),
            (0, None, None, None), (0, None, None, None), (0, None, None, None), (0, 125 - 2 - 1 - 3 - 1, (0xFFFF, 3), None),
            (0, 3, (0xFF, 0xFF), FE + 128 * 3), (1, None, None, None), (0, 3, (0xFF, 0xFF), None), (0, 2, (0xFF, 0x00), None),
            (0, None, None, None), (1, None, None, None),
            (0, None, None, None), (1, 0xFFFF, None, None), (1, 0x0000, None, None),
            (0, None, None, None), (1, None, None, None), (0, 120, (0xFFFF, 2), None), (0, 1, (0xFF, 0x00), None), (0, 3, (0xFF, 0xFF), FE + 128 * 1),
            (0, None, None, None), (0, 119, (0xFFFF, 2), None), (0, None, None, None)]
    names = ["BRMINIT", "BRMSTAT", "BRMSERCH", "BRMREAD", "BRMWRITE", "BRMDEL", "BRMFORMAT", "BRMDIR", "BRMVERIFY"]
    for k, (fn, w) in enumerate(zip(g["sequence"], want)):
        sr, d0, d1, a0 = recs[k]
        carry, w0, w1, wa = w
        ok = sr == 0x2000 | carry and (w0 is None or d0 & 0xFFFF == w0) and (w1 is None or d1 & w1[0] == w1[1]) and (wa is None or a0 == wa)
        check(ok, f"bram: call {k} {names[fn]}: carry {carry} only, outputs as documented (SR {sr:#06x}, D0 {d0:#x}, D1 {d1:#x}, A0 {a0:#x})")
    check([be32(prg, g["sentinels"] + 4 * i) for i in range(6)] == [0x11111111 * i for i in range(2, 8)]
          and [be32(prg, g["sentinels"] + 24 + 4 * i) for i in range(5)] == [0x0A0A0000 + i * 0x101 for i in range(2, 7)],
          "bram: D2-D7 / A2-A6 survive every _BURAM call")
    check(prg[g["str"]:g["str"] + 12] == b"_" * 11 + b"\0", f"bram: BRMINIT/BRMSTAT display string = the footer volume field + 0 ({prg[g['str']:g['str'] + 12]})")
    rb = g["rbuf"]
    check(prg[rb[0]:rb[0] + 96] == data["B"] and prg[rb[0] + 96:rb[0] + 128] == bytes(32), "bram: BRMREAD of the protected file: 3 x $20 decoded bytes, nothing beyond")
    check(prg[rb[1]:rb[1] + 128] == data["A"] and prg[rb[1] + 128:rb[1] + 160] == bytes(32), "bram: BRMREAD of the plain file: 2 x $40 bytes, nothing beyond")
    check(prg[rb[2]:rb[2] + 64] == data["C"], "bram: BRMREAD after the delete: the moved file's data intact")

    def rec(name, start, size):
        return name.encode() + b"\0" + struct.pack(">HH", start, size)
    db = g["dirbuf"]
    check(prg[db[0]:db[0] + 64] == rec("SAVE_PLAIN_", 1, 2) + rec("SAVE_PROT__", 3, 3) + rec("SAVE_THIRD_", 6, 1) + bytes(16),
          f"bram: BRMDIR 'SAVE_*': three records (name, 0, start, size) in directory order ({prg[db[0]:db[0] + 64].hex()})")
    check(prg[db[1]:db[1] + 32] == rec("SAVE_PROT__", 3, 3) + bytes(16), "bram: BRMDIR skip 1 / capacity 1: the second match only, carry set (more remain)")
    model = BramModel(backup_ram_tool.formatted_empty())
    model.append("SAVE_PLAIN_", 0x00, data["A"])
    model.append("SAVE_PROT__", 0xFF, data["B"])
    model.append("SAVE_THIRD_", 0x00, data["C"])
    model.delete("SAVE_PLAIN_")
    model.delete("SAVE_THIRD_")              # BRMWRITE over an existing name: delete, then append
    model.append("SAVE_THIRD_", 0x00, data["A"])
    diff = [i for i in range(0x2000) if i >= len(image_out) or image_out[i] != model.b[i]]
    check(len(image_out) == 0x2000 and not diff, f"bram: the final image equals the independent Python format model byte for byte (first differing bytes {diff[:8]})")
    reader = BramModel(image_out)
    ents = reader.entries()
    check(ents == [("SAVE_PROT__", 0xFF, 1, 3), ("SAVE_THIRD_", 0x00, 4, 2)] and reader.counter(0x10) == 119 and reader.counter(0x18) == 2,
          f"bram: the Python reader parses the firmware's image: directory and counters ({ents})")
    check(reader.read("SAVE_PROT__")[1] == data["B"] and reader.read("SAVE_THIRD_")[1] == data["A"], "bram: the Python reader decodes both files' data")
    base = run(program, d, "--backup-ram", str(image_in))
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        check(run(program, d, "--backup-ram", str(image_in), *extra) == base, "bram: identical report (backup RAM digest included) under scheduler partition " + " ".join(extra))
    r = run(program, d)
    check(r.get("result") == "stopped" and r.get("stop", {}).get("class") == "backup_ram_unsupported" and r.get("firmware", {}).get("fault") is None,
          f"bram: without --backup-ram the first _BURAM access is the typed stop backup_ram_unsupported, never a pretended medium ({r.get('stop')})")

    # The other direction: an image the Python model wrote, read by the native firmware.
    imp = BramModel(backup_ram_tool.formatted_empty())
    for name, mode, payload in e["bram"]["import"]:
        imp.append(name, mode, bytes.fromhex(payload))
    d, e, program, r, prg, image_out, image_in = bram_run("bram_import", bytes(imp.b))
    g = e["bram"]
    recs = bram_records(prg, g)
    files = [(n, m, bytes.fromhex(p)) for n, m, p in g["import"]]
    check(r.get("result") == "idle" and be16(prg, g["flag_res"]) == g["ok"], f"bram_import: completes ({r.get('result')}, {r.get('firmware', {}).get('fault')})")
    check(recs[0][0] == 0x2000 and recs[0][1] & 0xFFFF == 2, "bram_import: BRMINIT: formatted (carry clear), D0.W = 2")
    check(recs[1][1] & 0xFFFF == 125 - 2 - 1 - 2 and recs[1][2] & 0xFFFF == 2, f"bram_import: BRMSTAT: 120 free, 2 files ({recs[1]})")
    check(recs[2][0] == 0x2000 and prg[g["dirbuf"][0]:g["dirbuf"][0] + 48] == rec(files[0][0], 1, 2) + rec(files[1][0], 3, 2) + bytes(16),
          "bram_import: BRMDIR '*' lists the model's two files")
    check(recs[3][0] == 0x2000 and prg[g["rbuf"][0]:g["rbuf"][0] + 128] == files[0][2] and recs[4][0] == 0x2000 and prg[g["rbuf"][1]:g["rbuf"][1] + 64] == files[1][2]
          and recs[4][2] & 0xFF == 0xFF, "bram_import: BRMREAD returns the model's plain and protected data")
    check(recs[5][0] == 0x2000 and recs[5][3] == FE + 128 * 3 and recs[5][1] & 0xFFFF == 2, "bram_import: BRMSERCH of the protected file: 2 blocks at block 3")
    check(image_out == bytes(imp.b), "bram_import: reading changes no byte of the medium")

    for case in ("bram_selector", "bram_noinit"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        inp = tmp / (case + "-in.bin")
        inp.write_bytes(backup_ram_tool.formatted_empty())
        r = run(o / st.get("program", "program"), d, "--backup-ram", str(inp))
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == e["fault"][key] for key in e["fault"]),
              f"{case}: the typed _BURAM fault {e['fault']} ({fault})")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
