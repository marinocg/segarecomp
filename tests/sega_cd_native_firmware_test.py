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
