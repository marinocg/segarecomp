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
  - reports are identical across repeated runs and under fixed and seeded scheduler partitions; `--describe` names the native firmware;
  - `--firmware native` with a --bios is refused; a BIOS file is never the native boot profile.
Slice 1 scope: the CD-BIOS (cases cdbios, cdrom, ring) and the main boot-ROM library (case mainlib) are not implemented yet (SEG-154 slices 2/3):
those cases are EXPECTED to stop at their first call with the typed firmware fault `unimplemented` naming that entry and selector.
usage: sega_cd_native_firmware_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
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

    # The kernel's interrupt processing: level 2 from the IP's IFL2 and from the firmware's V-INT, a guest-owned level-3 slot.
    d, e = build_disc(tmp, "kernel")
    o, done, st = build_program(tmp, d, "kernel")
    dd = tmp / "dump-kernel"
    dd.mkdir()
    program = o / st.get("program", "program")
    r = run(program, d, "--dump-dir", str(dd))
    k = e["kernel"]
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle", f"kernel: idle ({r.get('result')}, {r.get('stop')})")
    check(be16(prg, k["count3"]) == k["timer"], f"kernel: 5 timer interrupts reached the handler the guest installed in the _LEVEL3 slot ({be16(prg, k['count3'])})")
    vints = (r.get("main_interrupts_taken") or [0] * 8)[6]   # the firmware's V-INT also raises IFL2 (a V-INT latched during boot fires at IP entry)
    want2 = k["int2"] + vints
    sub2 = (r.get("sub_interrupts_taken") or [0] * 8)[2] if isinstance(r.get("sub_interrupts_taken"), list) else None
    check(be16(prg, k["count2"]) == want2 and be16(prg, k["int2flag"]) == want2,
          f"kernel: each IFL2 (3 from the IP, {vints} from the firmware V-INT) ran usercall2 once and counted in _INT2FLAG ({be16(prg, k['count2'])}, {be16(prg, k['int2flag'])}, sub level 2 taken {sub2})")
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

    # Slice 1: the CD-BIOS and the boot-ROM library are not implemented - each case stops, typed, at its first call (expected; slices 2/3 replace this).
    for case in ("cdbios", "cdrom", "ring", "mainlib"):
        d, e = build_disc(tmp, case)
        o, done, st = build_program(tmp, d, case)
        r = run(o / st.get("program", "program"), d)
        fault = r.get("firmware", {}).get("fault") or {}
        want = e["first_stop"]
        check(st.get("status") == "ok" and r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == want[key] for key in want),
              f"{case}: expected slice-1 typed stop at the first unimplemented service {want} ({fault})")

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
