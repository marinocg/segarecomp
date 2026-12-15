#!/usr/bin/env python3
"""SEG-154 (ADR 0366): the native Sega CD firmware - host C11 in the runtime, no firmware code anywhere - boots project-authored discs with no
BIOS file.

Expectations are hand-derived from the fixture (tools/sega_cd_native_firmware_fixture.py), never from the code under test:
  - `segarecomp sega-cd build --firmware native` (no --bios) builds a program whose status records the native firmware identity, `bios_sha256`
    null, the static boot images admitted under the `verified_native` profile, no firmware image compiled and no epoch round;
  - the program runs with no --bios (and refuses one), ends `idle`, and its RAM shows the IP and SP markers, the SP usercalls (init before main)
    and the IP/SP handshake, for cooked and raw Mode 1 images and for the larger IP header form;
  - malformed discs stop with the typed `firmware_fault` and the documented boot result (not bootable, bad SP descriptor, bad SP jump table),
    before any game code runs;
  - the kernel's interrupt processing (IFL2 from the IP and from the firmware's V-INT, a guest-installed _LEVEL3 handler) is exact;
  - a guest that overwrites a native entry's marker reaches the generated dispatch and stops typed (entry_not_compiled at that entry);
  - an undocumented _CDBIOS selector is the typed fault `unknown selector`;
  - the CD-BIOS subset (slice 2): the SP's _CDBIOS sequences (cases cdbios cooked/raw, cdrom, ring, and kernel under interleaved levels 2-5) read
    the disc's blocks through the level-4 drive and level-5 CDC processes, and _CDSTAT / CDBTOCREAD report the fixture's TOC; cdbios, cdrom and ring are
    identical under scheduler partitions;
  - slice 2 corrections: ROMPAUSEOFF and CDCSTART after the kernel's ring hold (no undelivered block overwritten, no silent stall), a CDCTRN
    interrupted by a drive tick that clears the ring (carry clear only with the prepared block's header), CDBTOCREAD refuses unread tracks,
    the register / CCR contract of the 20 selectors, a CDCTRN into Word RAM that must wait, nested _CDBIOS from an interrupt, and the typed
    invalid requests (sector range, open-ended ROMREADN, LED mode, queue overflow); the CD layer reaches the drive and decoder only through their registers (no direct device state);
  - slice 4 `_BURAM` (cases bram, bram_import, bram_selector, bram_noinit; run with --backup-ram): every BRM call's carry / D0 / D1 / A0 against
    hand-derived values, D2-D7 / A2-A6 preserved, BRMREAD / BRMDIR buffers, the final 8 KiB image byte-compared with an independent Python model of
    the public on-media format (and parsed by it), an image the model wrote read by the firmware, identical reports under partitions, the typed
    stop backup_ram_unsupported without --backup-ram, and the typed faults (selector 9: class 2; a call before BRMINIT: class 3);
  - reports are identical across repeated runs and under fixed and seeded scheduler partitions; `--describe` names the native firmware;
  - `--firmware native` with a --bios is refused; a BIOS file is never the native boot profile.
The main boot-ROM library (case mainlib) is not implemented yet (SEG-154 slice 3): that case is EXPECTED to stop at its first call with the typed
firmware fault `unimplemented` naming that entry.
usage: sega_cd_native_firmware_test.py <segarecomp> <cc> <source-root>
"""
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
                           "--cc", CC, "--budget", BUDGET], capture_output=True, text=True, timeout=900)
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


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)
    disc, expect = build_disc(tmp, "boot")
    out, done, status = build_program(tmp, disc, "boot")
    check(done.returncode == 0 and status.get("status") == "ok", "native build succeeds with no BIOS")
    fw = status.get("firmware", {})
    check(fw.get("kind") == "native" and fw.get("abi_version") == 1 and len(fw.get("identity", "")) == 64 and status.get("bios_sha256") is None,
          "status: native firmware identity (ABI + implementation version), no BIOS digest")
    check(status.get("static_boot", {}).get("authority") == "verified_native" and status.get("static_boot", {}).get("state") == "admitted",
          "static boot images admitted under the verified native profile")
    emitted = json.loads((out / "emit.json").read_text()) if (out / "emit.json").exists() else {}
    names = [i.get("name") for i in emitted.get("images", [])]
    check(emitted.get("ok") is True and "bios" not in names and not any(n.startswith(("epoch", "copy")) for n in names),
          f"no firmware code is compiled: no bios, copy or epoch image ({names})")
    check(emitted.get("templates") == 30 + 41, f"the documented main ($FFFD00) and sub ($5F0A) slot pages are static operand templates ({emitted.get('templates')})")
    check(not any(h.get("admitted") == "epoch" for h in status.get("history", [])), "no epoch round")
    check(not (out / "firmware").exists(), "the build writes no firmware image")
    program = out / status.get("program", "program")
    describe = json.loads(subprocess.run([str(program), "--describe"], capture_output=True, text=True, timeout=60).stdout)
    check(describe.get("bios") is None and describe.get("firmware", {}).get("kind") == "native" and describe["firmware"].get("identity") == fw.get("identity"),
          "--describe names the native firmware and no BIOS")
    dump = tmp / "dump"
    dump.mkdir()
    r = run(program, disc, "--dump-dir", str(dump))
    check(r.get("result") == "idle" and r.get("firmware", {}).get("fault") is None, f"boot: idle without a BIOS file ({r.get('result')}, {r.get('stop')})")
    steps = r.get("firmware", {}).get("steps") or [0, 0]
    check(steps[0] > 0 and steps[1] > 0, f"both processors ran native firmware steps ({steps})")
    work = (dump / "work_ram.bin").read_bytes()
    prg = (dump / "prg_ram.bin").read_bytes()
    off = expect["result"] & 0xFFFF
    check(be16(work, off) == 0x1111 and be16(work, off + 2) == 0x2222 and work[expect["done"] & 0xFFFF] == 0xA5, "IP ran at $FF0000 and saw the SP's handshake")
    check(be16(prg, expect["sub_mark"]) == 0x3333 and be16(prg, expect["sub_mark"] + 2) == 0x4444, "SP usercall0 (init) then usercall1 (main) ran")
    ip = bytes.fromhex(expect["ip"])
    check(work[:len(ip)] == ip, "IP area placed at $FF0000 from the disc")
    sp = bytes.fromhex(expect["sp"])
    check(prg[0x6000:0x6000 + len(sp)] == sp, "SP placed at $6000 from its descriptor")
    slots = expect["slots"]
    check(all(prg[a:a + 2] == b"\x4e\xf9" for a in range(0x5F0A, 0x6000, 6)), "the documented sub jump table $5F0A-$5FFF is 41 JMP abs.L slots")
    check(all(work[a:a + 2] == b"\x4e\xf9" for a in range(0xFD00, 0xFDB4, 6)), "the documented main slot page $FFFD00-$FFFDB3 is 30 JMP abs.L slots")
    check(be32(prg, 4 * 26) == slots["level2"] and be32(prg, 4 * 27) == slots["level3"], "sub level-2/3 autovectors route through the documented slots")
    marker = be32(prg, slots["cdbios"] + 2)
    check(marker < 0x5E80 and prg[marker:marker + 2] == b"\x4a\xfc", "the _CDBIOS slot names a native entry marked in the sub firmware page")
    uc = [be32(prg, slots["usercall0"] + 2 + 6 * i) for i in range(3)]
    table = 0x6020
    offs = [be16(sp, 0x20 + 2 * i) for i in range(3)]
    check(uc == [table + o for o in offs], "_SETJMPTBL installed the usercalls relative to the table start")
    again = run(program, disc)
    check(again == run(program, disc), "repeated runs give identical reports")
    base = dict(again)
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "448020000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        s = run(program, disc, *extra)
        check(s == base, "identical report under scheduler partition " + " ".join(extra))
    refused = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", "1000", "--bios", str(disc / "track01.bin")], capture_output=True, text=True, timeout=60)
    check(refused.returncode == 21 and "bios_not_accepted_by_native_firmware" in refused.stdout, "a native program run with --bios is refused")

    for case, variant in (("boot", "raw"), ("large_ip", "cooked")):
        d, e = build_disc(tmp, case, variant)
        o, done, st = build_program(tmp, d, f"{case}-{variant}")
        r = run(o / st.get("program", "program"), d)
        check(st.get("status") == "ok" and r.get("result") == "idle", f"{case}/{variant}: boots to idle")

    for case in ("not_bootable", "bad_sp", "bad_sp_table", "bad_sp_wrap"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("result") == "stopped" and r.get("stop", {}).get("class") == "firmware_fault" and fault.get("class") == 5 and fault.get("detail") == e["boot_result"]
              and fault.get("cpu") == "sub", f"{case}: typed firmware_fault with boot result {e['boot_result']:#x} ({fault})")

    # The kernel's interrupt processing under load: level 2 from the IP's IFL2 and from the firmware's V-INT, a guest-owned level-3 slot, and the
    # cdbios read sequence through levels 4 and 5 at the same time.
    d, e = build_disc(tmp, "kernel")
    o, done, st = build_program(tmp, d, "kernel")
    dd = tmp / "dump-kernel"
    dd.mkdir()
    program = o / st.get("program", "program")
    r = run(program, d, "--dump-dir", str(dd))
    c, k = e["cdbios"], e["kernel"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    data = bytes.fromhex(c["data"])
    check(r.get("result") == "idle", f"kernel: idle ({r.get('result')}, {r.get('stop')}, {r.get('firmware', {}).get('fault')})")
    check(be16(prg, c["res"] + 12) == c["ok"] and all(prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048] == data[2048 * i:2048 * (i + 1)] for i in range(4)),
          "kernel: the CD-ROM read completes intact while levels 2, 3, 4 and 5 interleave")
    check(be16(prg, k["count3"]) == k["timer"], f"kernel: 5 timer interrupts reached the handler the guest installed in the _LEVEL3 slot ({be16(prg, k['count3'])})")
    vints = (r.get("main_interrupts_taken") or [0] * 8)[6]   # the firmware's V-INT also raises IFL2 (a V-INT latched during boot fires at IP entry)
    want2 = k["int2"] + vints
    sub_taken = r.get("sub_interrupts_taken") if isinstance(r.get("sub_interrupts_taken"), list) else [0] * 8
    check(be16(prg, k["count2"]) == want2 and be16(prg, k["int2flag"]) == want2,
          f"kernel: each IFL2 (3 from the IP, {vints} from the firmware V-INT) ran usercall2 once and counted in _INT2FLAG ({be16(prg, k['count2'])}, {be16(prg, k['int2flag'])}, sub level 2 taken {sub_taken[2]})")
    check(sub_taken[4] > 0 and sub_taken[5] > 0, f"kernel: the sub took level-4 (drive) and level-5 (CDC) interrupts ({sub_taken})")
    base = run(program, d)
    for extra in (["--slice-ticks", "123456789011"], ["--slice-seed", "7"], ["--slice-seed", "3"], ["--slice-ticks", "1000000000"]):
        check(run(program, d, *extra) == base, "kernel: identical report under scheduler partition " + " ".join(extra))

    # A guest write over a native entry: the address is no longer the firmware's, the generated dispatch owns it and stops typed.
    d, e = build_disc(tmp, "marker")
    o, done, st = build_program(tmp, d, "marker")
    dd = tmp / "dump-marker"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    entry = be32(prg, e["marker"]["slot"] + 2)
    stop = r.get("stop", {})
    check(r.get("result") == "stopped" and stop.get("class") in ("entry_not_compiled", "code_bytes_mismatch") and stop.get("pc") == entry
          and prg[entry:entry + 2] == b"\x4e\x71", f"marker: an overwritten native entry is not run natively ({stop}, entry {entry:#x})")

    d, e = build_disc(tmp, "bad_selector")
    o, done, st = build_program(tmp, d, "bad_selector")
    r = run(o / st.get("program", "program"), d)
    fault = r.get("firmware", {}).get("fault") or {}
    check(r.get("stop", {}).get("class") == "firmware_fault" and fault.get("cpu") == "sub" and fault.get("class") == 2 and fault.get("entry") == 0x5F22 and fault.get("selector") == 1,
          f"bad_selector: an undocumented _CDBIOS selector is the typed fault, never a silent success ({fault})")
    for case in ("bad_request", "cdda_selector"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == e["fault"][key] for key in e["fault"]),
              f"{case}: the typed _CDBIOS fault {e['fault']} ({fault})")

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
        st_tab = prg[c["cdstat"]:c["cdstat"] + 32]
        check(be32(prg, res + 8) == c["cdstat"], f"cdbios/{variant}: CDBSTAT returned the _CDSTAT table address")
        check(st_tab[1] == 0x00 and st_tab[16] == 1 and st_tab[17] == 1 and st_tab[20:23] == bytes(c["leadout"]) and st_tab[28:32] == headers[-4:],
              f"cdbios/{variant}: _CDSTAT: read complete, tracks 1-1, lead-out = the disc's end, last header ({st_tab.hex()})")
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
    check(tab[0] == 0x00 and be16(tab, 2) == c["led"], f"cdrom: _CDSTAT after MSCSTOP: drive stopped, LED mode {c['led']} ({tab[:4].hex()})")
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
    # the typed invalid requests (range, open-ended read, LED mode, queue overflow).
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
    check(be16(prg, c["res"] + 20) == 1 and be32(prg, c["res"] + 24) == 0, "toc: CDBTOCREAD of a track beyond the disc: carry set, D0 = 0")
    check(be16(prg, c["res"] + 28) == 1, "toc: CDBTOCREAD while DRVINIT re-reads the TOC: carry set (no stale or mixed answer)")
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

    for case in ("bad_range", "bad_open", "bad_led", "queue_overflow"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == e["fault"][key] for key in e["fault"]),
              f"{case}: the typed _CDBIOS fault {e['fault']} ({fault})")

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

    # The CD layer is bookkeeping of what it asked the devices: it reaches the drive and the decoder only through their registers (rd/wr), never
    # through the machine's CDD/CDC/disc state or the device functions.
    native_src = (ROOT / "platforms" / "sega-cd" / "runtime" / "scd_native.c").read_text()
    direct = sorted(set(re.findall(r"->(?:cdd|cdc|disc|cdda|ga|pcm|backup_ram\w*)\b|\bscd_(?:cdd|cdc|disc|cdda|ga|backup_ram)_\w+", native_src)))
    check(not direct, f"the native firmware reads no device model state directly ({direct})")

    # The boot-ROM library is not implemented yet (slice 3): the case stops, typed, at its first call.
    for case in ("mainlib",):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        want = e["first_stop"]
        check(st.get("status") == "ok" and r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == want[key] for key in want),
              f"{case}: expected typed stop at the first unimplemented service {want} ({fault})")

    bad = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--bios", str(disc / "track01.bin"), "--output", str(tmp / "x"),
                          "--runtime-dir", str(ROOT), "--cc", CC, "--budget", BUDGET], capture_output=True, text=True, timeout=60)
    check(bad.returncode == 2 and not (tmp / "x").exists(), "--firmware native with --bios is refused before anything is written")
    native_contract = subprocess.run([SEGARECOMP, "sega-cd", "boot-contract", "--cue", str(disc / "disc.cue"), "--firmware", "native"], capture_output=True, text=True, timeout=60)
    check('"authority":"verified_native"' in native_contract.stdout and '"refusal":"none"' in native_contract.stdout, "boot-contract --firmware native: the verified native profile")
    # A file that looks like a BIOS image (vectors, "SEGA" header) is only ever an original firmware: never the native profile.
    image = bytearray(0x800)
    struct.pack_into(">II", image, 0, 0xFFFD00, 0x400)
    image[0x100:0x110] = b"SEGARECOMP MEGA-"
    other = tmp / "lookalike.bin"
    other.write_bytes(bytes(image))
    contract = subprocess.run([SEGARECOMP, "sega-cd", "boot-contract", "--cue", str(disc / "disc.cue"), "--bios", str(other)], capture_output=True, text=True, timeout=60)
    check('"authority":"verified_native"' not in contract.stdout and "bios_not_verified" in contract.stdout, "a BIOS file is never the verified native profile")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
