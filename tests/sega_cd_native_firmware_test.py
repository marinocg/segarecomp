#!/usr/bin/env python3
"""SEG-154-T002 (ADR 0365): the native Sega CD firmware boots project-authored discs with no BIOS file anywhere.

Expectations are hand-derived from the fixture (tools/sega_cd_native_firmware_fixture.py), never from the code under test:
  - `segarecomp sega-cd build --firmware native` (no --bios) builds a program whose status records the native firmware identity, `bios_sha256`
    null, the static boot images admitted under the `verified_native` profile;
  - the program runs with no --bios, ends `idle`, and its RAM shows the IP and SP markers, the SP usercalls (init before main) and the IP/SP handshake,
    for cooked and raw Mode 1 images and for the larger IP header form;
  - malformed discs stop with the typed `firmware_fault` and the documented boot result in the fault record (not bootable, bad SP descriptor, bad
    SP jump table), before any game code runs;
  - reports are identical under fixed and seeded scheduler partitions and across repeated runs; `--describe` names the native firmware;
  - `--firmware native` with a --bios is refused; a different firmware image is not treated as native.
usage: sega_cd_native_firmware_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
FIXTURE = ROOT / "tools" / "sega_cd_native_firmware_fixture.py"
FIRMWARE_TOOL = ROOT / "tools" / "sega_cd_firmware_build.py"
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
        return {"result": "unparsable", "stdout": done.stdout[:500]}


def be16(b, at):
    return (b[at] << 8) | b[at + 1]


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)
    FIRMWARE = tmp / "native.bin"
    subprocess.run([sys.executable, str(FIRMWARE_TOOL), "extract", "--out", str(FIRMWARE)], check=True, capture_output=True)
    disc, expect = build_disc(tmp, "boot")
    out, done, status = build_program(tmp, disc, "boot")
    check(done.returncode == 0 and status.get("status") == "ok", "native build succeeds with no BIOS")
    fw = status.get("firmware", {})
    check(fw.get("kind") == "native" and fw.get("abi_version") == 1 and status.get("bios_sha256") is None, "status: native firmware identity, no BIOS digest")
    check(status.get("static_boot", {}).get("authority") == "verified_native" and status.get("static_boot", {}).get("state") == "admitted",
          "static boot images admitted under the verified native profile")
    program = out / status.get("program", "program")
    describe = json.loads(subprocess.run([str(program), "--describe"], capture_output=True, text=True, timeout=60).stdout)
    written = out / "firmware" / "segarecomp-scd-firmware.bin"
    check(written.exists() and written.read_bytes() == FIRMWARE.read_bytes(), "the build wrote the embedded firmware image (equal to the committed one)")
    img = FIRMWARE.read_bytes()
    lib_ok = all(img[a] == 0x60 and img[a + 1] == 0x00 for a in range(0x280, 0x3A4, 4))
    check(lib_ok and img[0x200:0x280] == b"\x4a\xfc" * 0x40, "image: the 73 boot-ROM library entries are BRA.W at $280-$3A0, $200-$27F are ILLEGAL words")
    check(describe.get("bios") is None and describe.get("firmware", {}).get("kind") == "native", "--describe names the native firmware and no BIOS")
    dump = tmp / "dump"
    dump.mkdir()
    r = run(program, disc, "--dump-dir", str(dump))
    check(r.get("result") == "idle" and r.get("firmware", {}).get("fault") is None, f"boot: idle without a BIOS file ({r.get('result')})")
    work = (dump / "work_ram.bin").read_bytes()
    prg = (dump / "prg_ram.bin").read_bytes()
    off = expect["result"] & 0xFFFF
    check(be16(work, off) == 0x1111 and be16(work, off + 2) == 0x2222 and work[expect["done"] & 0xFFFF] == 0xA5, "IP ran at $FF0000 and saw the SP's handshake")
    check(be16(prg, expect["sub_mark"]) == 0x3333 and be16(prg, expect["sub_mark"] + 2) == 0x4444, "SP usercall0 (init) then usercall1 (main) ran")
    ip = bytes.fromhex(expect["ip"])
    check(work[:len(ip)] == ip, "IP area placed at $FF0000 from the disc")
    sp = bytes.fromhex(expect["sp"])
    check(prg[0x6000:0x6000 + len(sp)] == sp, "SP placed at $6000 from its descriptor")
    check(prg[0x5F22:0x5F24] == b"\x4e\xf9" and prg[0x5F28:0x5F2A] == b"\x4e\xf9", "documented jump-table slots are JMP abs.L")
    uc = [int.from_bytes(prg[0x5F2A + 6 * i:0x5F2E + 6 * i], "big") for i in range(3)]
    table = 0x6020
    offs = [be16(sp, 0x20 + 2 * i) for i in range(3)]
    check(uc == [table + o for o in offs], "_SETJMPTBL installed the usercalls relative to the table start")
    again = run(program, disc)
    check(again == run(program, disc), "repeated runs give identical reports")
    base = {k: v for k, v in again.items()}
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "448020000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        s = run(program, disc, *extra)
        check(s == base, "identical report under scheduler partition " + " ".join(extra))

    for case, variant in (("boot", "raw"), ("large_ip", "cooked")):
        d, e = build_disc(tmp, case, variant)
        o, done, st = build_program(tmp, d, f"{case}-{variant}")
        r = run(o / st.get("program", "program"), d)
        check(st.get("status") == "ok" and r.get("result") == "idle", f"{case}/{variant}: boots to idle")

    for case in ("not_bootable", "bad_sp", "bad_sp_table"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("result") == "stopped" and r.get("stop", {}).get("class") == "firmware_fault" and fault.get("class") == 5 and fault.get("detail") == e["boot_result"],
              f"{case}: typed firmware_fault with boot result {e['boot_result']:#x} ({fault})")

    # SEG-154-T003/T004: the CD-BIOS calls a game's SP makes, through the kernel's level-4 drive and level-5 CDC processes (cooked and raw).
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
        check(r.get("result") == "idle" and be16(prg, res + 12) == c["ok"], f"cdbios/{variant}: the SP's CD-BIOS sequence completes ({r.get('result')}, {be16(prg, res + 12):#x})")
        check(int.from_bytes(prg[res:res + 4], "big") == c["toc_track1"] and prg[res + 4] == c["track1_data"], f"cdbios/{variant}: CDBTOCREAD track 1 = 00:02:00, data track")
        blocks_ok = all(prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048] == data[2048 * i:2048 * (i + 1)] for i in range(4))
        check(blocks_ok, f"cdbios/{variant}: ROMREADN + CDCREAD/CDCTRN/CDCACK delivered the four blocks' user data in order, A0 advancing by $920")
        check(prg[c["hdr"]:c["hdr"] + len(headers)] == headers, f"cdbios/{variant}: CDCTRN stored each block's header")
        st_tab = prg[c["cdstat"]:c["cdstat"] + 32]
        check(int.from_bytes(prg[res + 8:res + 12], "big") == c["cdstat"], f"cdbios/{variant}: CDBSTAT returned the _CDSTAT table address")
        check(st_tab[1] == 0x00 and st_tab[16] == 1 and st_tab[17] == 1 and st_tab[20:23] == bytes(c["leadout"]) and st_tab[28:32] == headers[-4:],
              f"cdbios/{variant}: _CDSTAT: read complete, tracks 1-1, lead-out = the disc's end, last header ({st_tab.hex()})")
        check(st_tab[24:28] == bytes([0x04, 0x00, 0x20, 0x00]), f"cdbios/{variant}: _CDSTAT volume: master $400, FDRSET $200 (vvvf)")
    d, e = build_disc(tmp, "kernel")
    o, done, st = build_program(tmp, d, "kernel")
    dd = tmp / "dump-kernel"
    dd.mkdir()
    program = o / st.get("program", "program")
    r = run(program, d, "--dump-dir", str(dd))
    c, k = e["cdbios"], e["kernel"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    data = bytes.fromhex(c["data"])
    check(r.get("result") == "idle" and be16(prg, c["res"] + 12) == c["ok"]
          and all(prg[c["buf"] + c["stride"] * i:c["buf"] + c["stride"] * i + 2048] == data[2048 * i:2048 * (i + 1)] for i in range(4)),
          "kernel: the CD-ROM read completes intact while levels 2, 3, 4 and 5 interleave")
    check(be16(prg, k["count3"]) == k["timer"], f"kernel: 5 timer interrupts reached the handler the guest installed in the _LEVEL3 slot ({be16(prg, k['count3'])})")
    vints = (r.get("main_interrupts_taken") or [0] * 8)[6]   # the firmware's V-INT also raises IFL2 (a V-INT latched during boot fires at IP entry)
    want2 = k["int2"] + vints
    check(be16(prg, k["count2"]) == want2 and be16(prg, k["int2flag"]) == want2,
          f"kernel: each IFL2 (3 from the IP, {vints} from the firmware V-INT) ran usercall2 once and counted in _INT2FLAG ({be16(prg, k['count2'])})")
    base = run(program, d)
    for extra in (["--slice-ticks", "123456789011"], ["--slice-seed", "7"]):
        check(run(program, d, *extra) == base, "kernel: identical report under scheduler partition " + " ".join(extra))

    d, e = build_disc(tmp, "cdrom")
    o, done, st = build_program(tmp, d, "cdrom")
    dd = tmp / "dump-cdrom"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    c = e["cdrom"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle" and be16(prg, c["res"] + 12) == c["ok"], "cdrom: the SP's CD-ROM sequence completes")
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

    d, e = build_disc(tmp, "ring")
    o, done, st = build_program(tmp, d, "ring")
    dd = tmp / "dump-ring"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    g = e["ring"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle" and be16(prg, g["res"] + 12) == g["ok"], "ring: 16 blocks read after a long stall")
    bad = [g["first"] + i for i in range(g["count"]) if prg[g["buf"] + g["stride"] * i:g["buf"] + g["stride"] * i + 2048].hex() != g["data"][str(g["first"] + i)]]
    check(not bad, f"ring: the held drive lost or overwrote no block (wrong: {bad})")
    check(prg[g["res"] + 18] == g["playing"], f"ring: DRVINIT {{$81,$FF}} auto-played track 1 after its settle ({prg[g['res'] + 18]:#x})")

    # SEG-154-T007: the main boot-ROM library (results read back by the IP; hand-derived expectations in the fixture)
    d, e = build_disc(tmp, "mainlib")
    o, done, st = build_program(tmp, d, "mainlib")
    dd = tmp / "dump-mainlib"
    dd.mkdir()
    ml = e["mainlib"]
    script = tmp / "mainlib-input.txt"
    script.write_text(ml["script"], newline="\n")
    r = run(o / st.get("program", "program"), d, "--input-script", str(script), "--dump-dir", str(dd))
    work = (dd / "work_ram.bin").read_bytes() if (dd / "work_ram.bin").exists() else bytes(0x10000)
    base = ml["result"] & 0xFFFF
    names = {"0": "LOAD_DEFAULT_VDP_REGS plane width 128", "1": "LOAD_DEFAULT_VDP_REGS cache", "2": "LOAD_VDP_REGS $8C00", "3": "LOAD_VDP_REGS $8F04",
             "4": "DISP_ENABLE", "5": "DISP_DISABLE", "6": "CLEAR_VRAM $0000", "7": "CLEAR_VRAM $FFFE", "8": "CLEAR_VRAM -> VSRAM", "9": "CLEAR_TABLES plane A",
             "10": "CLEAR_TABLES plane B", "11": "CLEAR_TABLES window", "12": "CLEAR_TABLES sprite entry", "13": "CLEAR_TABLES leaves other VRAM",
             "14": "CLEAR_VSRAM", "15": "DETECT_CONTROLLER port 1 = pad $0D", "16": "DETECT_CONTROLLER port 2 = pad $0D", "17": "READ_JOYPAD A held+hit",
             "18": "READ_JOYPAD A held, hit cleared", "19": "CLEAR_COMM COMCMD0", "20": "CLEAR_COMM cache", "21": "TRIGGER_IFL2 x2 -> 2 usercall2",
             "22": "VBLANK_WAIT_DEFAULT flags 3", "23": "VBLANK_WAIT flags from D0"}
    check(r.get("result") == "idle" and work[ml["done"] & 0xFFFF] == 0xA5, f"mainlib: the IP ran every library call and finished ({r.get('result')})")
    for k, v in sorted(ml["words"].items(), key=lambda x: int(x[0])):
        got = be16(work, base + 2 * int(k))
        check(got == v, f"mainlib: {names[k]} ({got:#x}, expected {v:#x})")
    check(int.from_bytes(work[base + 0x40:base + 0x44], "big") == ml["a1_after"], "mainlib: LOAD_VDP_REGS leaves A1 after the terminator")
    check(int.from_bytes(work[base + 0x44:base + 0x48], "big") == ml["vint_target"], "mainlib: SET_VBLANK points the _mlevel6 slot at the handler")
    check(be16(work, base + 48) != 0, "mainlib: the V-INT wait advanced the PRNG")

    d, e = build_disc(tmp, "bad_selector")
    o, done, st = build_program(tmp, d, "bad_selector")
    r = run(o / st.get("program", "program"), d)
    fault = r.get("firmware", {}).get("fault") or {}
    check(r.get("stop", {}).get("class") == "firmware_fault" and fault.get("cpu") == "sub" and fault.get("class") == 2 and fault.get("entry") == 0x5F22 and fault.get("selector") == 1,
          f"bad_selector: an undocumented _CDBIOS selector is the typed fault, never a silent success ({fault})")

    bad = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--bios", str(FIRMWARE), "--output", str(tmp / "x"),
                          "--runtime-dir", str(ROOT), "--cc", CC, "--budget", BUDGET], capture_output=True, text=True, timeout=60)
    check(bad.returncode == 2, "--firmware native with --bios is refused")
    other = tmp / "other.bin"
    image = bytearray(FIRMWARE.read_bytes())
    image[0x1F0] ^= 0xFF   # a byte of the identification padding: a different image
    other.write_bytes(bytes(image))
    contract = subprocess.run([SEGARECOMP, "sega-cd", "boot-contract", "--cue", str(disc / "disc.cue"), "--bios", str(other)], capture_output=True, text=True, timeout=60)
    check('"authority":"verified_native"' not in contract.stdout and "bios_not_verified" in contract.stdout, "a modified image is not the verified native profile")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
