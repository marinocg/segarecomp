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
from sega_cd_native_common import BramModel, be16, backup_ram_tool, be32, build_disc, build_program, check, failures, run  # noqa: E402


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)

    # SEG-154 slice 4: the _BURAM service against the public backup RAM format. The expected image is produced by BramModel (tools/sega_cd_bram_model.py) - an
    # independent Python implementation of the published format math (footer and repeat codes, ECC-encoded directory, contiguous data, delete
    # compaction, free-space rule) written from the format description, not from the C codec - starting from the formatted-empty image of
    # tools/sega_cd_backup_ram.py (itself the independent GPGX layout).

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
    FE = 0xFE0000          # BRMSERCH answers with the even address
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
    check(prg[g["str"]:g["str"] + 12] == b"SEGA_CD_ROM\0", f"bram: BRMINIT/BRMSTAT display string = the format's name + 0, as observed (ADR 0372) ({prg[g['str']:g['str'] + 12]})")
    rb = g["rbuf"]
    check(prg[rb[0]:rb[0] + 96] == data["B"] and prg[rb[0] + 96:rb[0] + 128] == bytes(32), "bram: BRMREAD of the protected file: 3 x $20 decoded bytes, nothing beyond")
    check(prg[rb[1]:rb[1] + 128] == data["A"] and prg[rb[1] + 128:rb[1] + 160] == bytes(32), "bram: BRMREAD of the plain file: 2 x $40 bytes, nothing beyond")
    check(prg[rb[2]:rb[2] + 64] == data["C"], "bram: BRMREAD after the delete: the moved file's data intact")

    def rec(name, start, size, protected=False):
        return name.encode() + (b"\xff" if protected else b"\0") + struct.pack(">HH", start, size)
    db = g["dirbuf"]
    check(prg[db[0]:db[0] + 64] == rec("SAVE_PLAIN_", 1, 2) + rec("SAVE_PROT__", 3, 3, True) + rec("SAVE_THIRD_", 6, 1) + bytes(16),
          f"bram: BRMDIR 'SAVE_*': three records (name, protection, start, size) in directory order ({prg[db[0]:db[0] + 64].hex()})")
    check(prg[db[1]:db[1] + 32] == rec("SAVE_PROT__", 3, 3, True) + bytes(16), "bram: BRMDIR skip 1 / capacity 1: the second match only, carry set (more remain)")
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
    check(recs[2][0] == 0x2000 and prg[g["dirbuf"][0]:g["dirbuf"][0] + 48] == rec(files[0][0], 1, 2) + rec(files[1][0], 3, 2, True) + bytes(16),
          "bram_import: BRMDIR '*' lists the model's two files")
    check(recs[3][0] == 0x2000 and prg[g["rbuf"][0]:g["rbuf"][0] + 128] == files[0][2] and recs[4][0] == 0x2000 and prg[g["rbuf"][1]:g["rbuf"][1] + 64] == files[1][2]
          and recs[4][2] & 0xFF == 0xFF, "bram_import: BRMREAD returns the model's plain and protected data")
    check(recs[5][0] == 0x2000 and recs[5][3] == FE + 128 * 3 and recs[5][1] & 0xFFFF == 2, "bram_import: BRMSERCH of the protected file: 2 blocks at block 3")
    check(image_out == bytes(imp.b), "bram_import: reading changes no byte of the medium")

    # A medium whose counters contradict its directory, every block correctly encoded: its files are still found and read, and nothing is written to it.
    def counters(free, files):
        m = BramModel(bytes(imp.b))
        m.put_counters(free, files)
        return bytes(m.b)
    right = (imp.counter(0x10), imp.counter(0x18))
    for label, image, mutable in (("consistent", bytes(imp.b), True), ("free counter too high", counters(right[0] + 3, right[1]), False), ("free counter too low", counters(right[0] - 3, right[1]), False),
                                  ("file count too low", counters(right[0], right[1] - 1), False)):
        d, e, program, r, prg, image_out, image_in = bram_run("bram_mutate", image)
        g = e["bram"]
        recs = bram_records(prg, g)
        carries = [rec_[0] & 1 for rec_ in recs]
        check(r.get("result") == "idle" and be16(prg, g["flag_res"]) == g["ok"] and len(carries) == 8, f"bram_mutate ({label}): completes ({r.get('result')}, {r.get('firmware', {}).get('fault')})")
        data = bytes.fromhex(g["import"][0][2])
        check(carries[:4] == [0, 0, 0, 0] and prg[g["rbuf"][0]:g["rbuf"][0] + 128] == data, f"bram_mutate ({label}): the file is found and read ({carries})")
        if mutable:
            check(carries[4:] == [0, 0, 0, 1] and image_out != image, f"bram_mutate ({label}): write, overwrite and delete succeed ({carries})")
        else:
            check(carries[4:] == [1, 1, 1, 0] and image_out == image and prg[g["rbuf"][1]:g["rbuf"][1] + 128] == data,
                  f"bram_mutate ({label}): write, overwrite and delete are refused (carry set), the medium is byte-identical and the file still reads ({carries})")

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
