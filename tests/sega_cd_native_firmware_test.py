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

    # The CD layer is bookkeeping of what it asked the devices: it reaches the drive and the decoder only through their registers (rd/wr), never
    # through the machine's CDD/CDC/disc state or the device functions.
    native_src = (ROOT / "platforms" / "sega-cd" / "runtime" / "scd_native.c").read_text()
    direct = sorted(set(re.findall(r"->(?:cdd|cdc|disc|cdda|ga|pcm)\b|\bscd_(?:cdd|cdc|disc|cdda|ga)_\w+", native_src)))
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
