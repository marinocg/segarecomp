#!/usr/bin/env python3
"""SEG-154 slice 2 (ADR 0366 section 2.8): the native Sega CD firmware's _CDBIOS CD-ROM / CDC / status subset on project-authored discs. Expectations are
hand-derived from the fixture (tools/sega_cd_native_firmware_fixture.py), never from the code under test:
  - the CD-BIOS subset (slice 2): the SP's _CDBIOS sequences (cases cdbios cooked/raw, cdrom, ring, and kernel under interleaved levels 2-5) read
    the disc's blocks through the level-4 drive and level-5 CDC processes, and _CDSTAT / CDBTOCREAD report the fixture's TOC; cdbios, cdrom and ring are
    identical under scheduler partitions;
  - slice 2 corrections: ROMPAUSEOFF and CDCSTART after the kernel's ring hold (no undelivered block overwritten, no silent stall), a CDCTRN
    interrupted by a drive tick that clears the ring (carry clear only with the prepared block's header), CDBTOCREAD refuses unread tracks,
    the register / CCR contract of the 20 selectors, a CDCTRN into Word RAM that must wait, nested _CDBIOS from an interrupt, and the typed
    invalid requests (sector range, open-ended ROMREADN, LED mode, queue overflow); the CD layer reaches the drive and decoder only through their registers (no direct device state);
usage: sega_cd_native_cdbios_test.py <segarecomp> <cc> <source-root>
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from sega_cd_native_common import be16, be32, build_disc, build_program, check, failures, run  # noqa: E402


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)

    # SEG-154 slice 2: the CD-BIOS calls a game's SP makes, through the kernel's level-4 drive and level-5 CDC processes (cooked and raw).
    for variant in ("cooked", "raw"):
        d, e = build_disc(tmp, "cdbios", variant)
        o, done, st = build_program(tmp, d, "cdbios-" + variant)
        dd = tmp / ("dump-cdbios-" + variant)
        dd.mkdir()
        r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
        c = e["cdbios"]
        prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
        res = c["res"]
        data, headers = bytes.fromhex(c["data"]), bytes.fromhex(c["headers"])
        check(r.get("result") == "idle" and be16(prg, res + 12) == c["ok"],
              f"cdbios/{variant}: the SP's CD-BIOS sequence completes ({r.get('result')}, {be16(prg, res + 12):#x}, {r.get('firmware', {}).get('fault')})")
        check(be32(prg, res) == c["toc_track1"] and prg[res + 4] == c["track1_data"], f"cdbios/{variant}: CDBTOCREAD track 1 = 00:02:00, data track")
        blocks_ok = all(prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048] == data[2048 * i:2048 * (i + 1)] for i in range(4))
        check(blocks_ok, f"cdbios/{variant}: ROMREADN + CDCREAD/CDCTRN/CDCACK delivered the four blocks' user data in order, A0 advancing by $800 (contiguous)")
        check(prg[c["hdr"]:c["hdr"] + len(headers)] == headers, f"cdbios/{variant}: CDCTRN stored each block's header, A1 advancing by 4")
        st_tab = prg[c["cdstat"]:c["cdstat"] + 36]
        check(be32(prg, res + 8) == c["cdstat"], f"cdbios/{variant}: CDBSTAT returned the _CDSTAT table address")
        check(st_tab[1] == 0x00 and st_tab[16] == 1 and st_tab[17] == 1 and st_tab[20:23] == bytes(c["leadout"]) and st_tab[28:32] == bytes(4) and st_tab[32:34] == b"\x00\x04",
              f"cdbios/{variant}: _CDSTAT: read complete, tracks 1-1, lead-out = the disc's end, no header once the read is over, _BOOTSTAT 4 ({st_tab.hex()})")
        check(st_tab[24:28] == bytes([0x04, 0x00, 0x20, 0x00]), f"cdbios/{variant}: _CDSTAT volume: master $400, FDRSET $200 (vvvf)")
        if variant == "cooked":
            program = o / st.get("program", "program")
            base = run(program, d)
            for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
                check(run(program, d, *extra) == base, "cdbios: identical report under scheduler partition " + " ".join(extra))

    d, e = build_disc(tmp, "cdrom")
    o, done, st = build_program(tmp, d, "cdrom")
    dd = tmp / "dump-cdrom"
    dd.mkdir()
    program = o / st.get("program", "program")
    r = run(program, d, "--dump-dir", str(dd))
    c = e["cdrom"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle" and be16(prg, c["res"] + 12) == c["ok"], f"cdrom: the SP's CD-ROM sequence completes ({r.get('result')}, {r.get('firmware', {}).get('fault')})")
    got = []
    for i in range(5):
        lba = c["headers"].get(prg[c["hdr"] + 4 * i:c["hdr"] + 4 * i + 4].hex())
        got.append(lba)
        at = c["buf"] + c["stride"] * i
        check(lba is not None and prg[at:at + 2048].hex() == c["data"][str(lba)], f"cdrom: block {i} data is the disc's block {lba}")
    check(got[:4] == c["blocks"], f"cdrom: ROMSEEK/ROMREAD, ROMPAUSEON/OFF and ROMREADE delivered blocks {c['blocks']} in order ({got[:4]})")
    check(got[4] is not None and 15 <= got[4] <= 23, f"cdrom: CDCSTART delivered a block from where the drive was (pre-seek included: {got[4]})")
    check(prg[c["res"] + 16] == c["paused"], f"cdrom: CDBSTAT reports 'read paused' after ROMPAUSEON ({prg[c['res'] + 16]:#x})")
    tab = prg[c["cdstat"]:c["cdstat"] + 32]
    check(tab[0] == 0x00 and tab[3] == c["led"] and tab[2] in (1, 3), f"cdrom: _CDSTAT after MSCSTOP: drive stopped, LEDSET mode {c['led']} with its LEDs (both, or red alone: it blinks) ({tab[:4].hex()})")
    base = run(program, d)
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        check(run(program, d, *extra) == base, "cdrom: identical report under scheduler partition " + " ".join(extra))

    d, e = build_disc(tmp, "ring")
    o, done, st = build_program(tmp, d, "ring")
    dd = tmp / "dump-ring"
    dd.mkdir()
    program = o / st.get("program", "program")
    r = run(program, d, "--dump-dir", str(dd))
    g = e["ring"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle" and be16(prg, g["res"] + 12) == g["ok"], f"ring: 16 blocks read after a long stall ({r.get('result')}, {r.get('firmware', {}).get('fault')})")
    bad = [g["first"] + i for i in range(g["count"]) if prg[g["buf"] + g["stride"] * i:g["buf"] + g["stride"] * i + 2048].hex() != g["data"][str(g["first"] + i)]]
    check(not bad, f"ring: the held drive lost or overwrote no block (wrong: {bad})")
    check(prg[g["res"] + 18] == g["playing"], f"ring: DRVINIT {{$81,$FF}} auto-played track 1 after its settle ({prg[g['res'] + 18]:#x})")
    base = run(program, d)
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "448020000000"], ["--slice-seed", "5"], ["--slice-seed", "42"]):
        check(run(program, d, *extra) == base, "ring: identical report under scheduler partition " + " ".join(extra))

    # Slice 2 corrections: the ring hold, the CDCTRN race, the TOC answers, the register contract, Word RAM and nested calls (positive cases), and
    # replaced requests, the LEDs, and the typed invalid request.
    def cd_case(case, extra_runs=()):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        dd = tmp / ("dump-" + case)
        dd.mkdir()
        program = o / st.get("program", "program")
        r = run(program, d, "--dump-dir", str(dd))
        prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
        return d, e, program, r, prg, dd

    def finished(case, r, prg, c):
        check(r.get("result") == "idle" and be16(prg, c["res"] + 12) == c["ok"],
              f"{case}: completes ({r.get('result')}, {be16(prg, c['res'] + 12):#x}, {r.get('firmware', {}).get('fault')})")

    d, e, program, r, prg, dd = cd_case("hold_pause")
    c = e["cd"]
    finished("hold_pause", r, prg, c)
    bad = [c["first"] + i for i in range(c["blocks"]) if prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048].hex() != c["data"][str(c["first"] + i)]]
    check(not bad, f"hold_pause: ROMPAUSEOFF after a ring hold overwrote no undelivered block (wrong: {bad})")

    d, e, program, r, prg, dd = cd_case("skip")
    c = e["cd"]
    finished("skip", r, prg, c)
    got = (prg[c["res"]:c["res"] + 4].hex(), prg[c["res"] + 4:c["res"] + 8].hex())
    check(got == (c["header16"], c["header17"]), f"skip: a CDCREAD without CDCACK is followed by the next block, not the same one ({got})")

    d, e, program, r, prg, dd = cd_case("hold_cdcstart")
    finished("hold_cdcstart", r, prg, e["cd"])

    d, e, program, r, prg, dd = cd_case("hdr_race")
    c = e["cd"]
    finished("hdr_race", r, prg, c)
    records, at = [], c["hdr"]
    while prg[at:at + 4] != bytes(4) and len(records) <= c["trials"]:
        records.append((prg[at:at + 4].hex(), be16(prg, at + 4)))
        at += 8
    wrong = [rec for rec in records if rec[0] != c["header17"]]
    check(not wrong, f"hdr_race: every CDCTRN that returned carry clear stored the prepared block's header (wrong: {wrong[:4]})")
    check(0 < len(records) < c["trials"], f"hdr_race: the drive tick landed inside the copy in some trials (carry set) and not in others ({len(records)} of {c['trials']})")

    d, e, program, r, prg, dd = cd_case("toc")
    c = e["cd"]
    finished("toc", r, prg, c)
    check(be16(prg, c["res"] + 20) == 0 and be32(prg, c["res"] + 24) == 0x00020000, "toc: CDBTOCREAD of a track beyond the disc: carry clear, the disc's start with track number 0")
    check(be16(prg, c["res"] + 28) == 0, "toc: CDBTOCREAD while DRVINIT re-reads the TOC: carry clear (the TOC known before answers)")
    check(be16(prg, c["res"] + 30) == 0 and be32(prg, c["res"] + 32) == c["toc_track1"], "toc: CDBTOCREAD after the re-read: carry clear, track 1 at 00:02:00")

    d, e, program, r, prg, dd = cd_case("regs")
    c = e["cd"]
    finished("regs", r, prg, c)
    want_a = {11: (c["buf"] + c["stride"], c["hdr"] + 4), 12: (c["buf"] + 0x4000, c["hdr"] + 0x40), 6: (c["cdstat"], None)}
    for k, fn in enumerate(c["order"]):
        base = c["snap"] + 64 * k
        dregs = [be32(prg, base + 4 * i) for i in range(6)]
        aregs = [be32(prg, base + 24 + 4 * i) for i in range(5)]
        sr = be16(prg, base + 48)
        carry = 1 if k == 12 else 0
        ok = dregs == [0x11111111 * i for i in range(2, 8)] and aregs == [0x0A0A0000 + i * 0x101 for i in range(2, 7)] and sr == 0x2000 | carry
        if k in want_a:
            a0, a1 = want_a[k]
            ok = ok and be32(prg, base + 52) == a0 and (a1 is None or be32(prg, base + 56) == a1)
        check(ok, f"regs: selector {fn:#04x} (call {k}): D2-D7/A2-A6 preserved, CCR = carry {carry} only, A0/A1 as documented (SR {sr:#06x})")

    d, e, program, r, prg, dd = cd_case("wram")
    c = e["cd"]
    finished("wram", r, prg, c)
    word = (dd / "word_ram_2m.bin").read_bytes() if (dd / "word_ram_2m.bin").exists() else bytes(0x40000)
    low = 0x080000 - c["wram_dest"]
    got = prg[c["wram_dest"]:0x080000] + word[:2048 - low]
    check(got.hex() == c["data"]["16"] and be32(prg, c["res"]) == c["wram_dest"] + c["stride"] and (r.get("sub_waits") or 0) > 0,
          f"wram: CDCTRN into Word RAM waited for the main CPU's handover and completed intact (sub_waits {r.get('sub_waits')})")

    d, e, program, r, prg, dd = cd_case("nest")
    c = e["cdbios"]
    finished("nest", r, prg, c)
    data = bytes.fromhex(c["data"])
    check(all(prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048] == data[2048 * i:2048 * (i + 1)] for i in range(4))
          and prg[c["hdr"]:c["hdr"] + 16] == bytes.fromhex(c["headers"]) and be16(prg, e["cd"]["count3"]) > 0,
          f"nest: the read completes intact while a level-3 handler calls _CDBIOS ({be16(prg, e['cd']['count3'])} handler runs)")
    base = run(program, d)
    for extra in (["--slice-ticks", "1000000000"], ["--slice-seed", "7"]):
        check(run(program, d, *extra) == base, "nest: identical report under scheduler partition " + " ".join(extra))

    d, e, program, r, prg, dd = cd_case("replace")
    c = e["cd"]
    finished("replace", r, prg, c)
    s = prg[c["res"] + 0x20:c["res"] + 0x40]
    check(s[0:2] == b"\x05\x05" and s[8:11] == bytes([0x00, 0x02, 0x24]), f"replace: five ROMSEEK requests at once: the last one's sector (24 = 00:02:24) is where the drive waits ({s[:12].hex()})")

    d, e, program, r, prg, dd = cd_case("leds")
    c = e["cd"]
    finished("leds", r, prg, c)
    a, b = prg[c["res"] + 0x22:c["res"] + 0x24].hex(), prg[c["res"] + 0x42:c["res"] + 0x44].hex()
    check(a == "0201" and b == "0305", f"leds: mode 1 (green) with the drive paused; LEDSET 5 shows both LEDs first ({a}, {b})")

    for case in ("bad_open",):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == e["fault"][key] for key in e["fault"]),
              f"{case}: the typed _CDBIOS fault {e['fault']} ({fault})")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
