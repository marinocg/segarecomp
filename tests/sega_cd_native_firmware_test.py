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
The other services have their own tests: sega_cd_native_{cdbios,cdda,bram,mainlib,file_first,snapshot}_test.py.
usage: sega_cd_native_firmware_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from sega_cd_native_common import BUDGET, CC, ROOT, SEGARECOMP, be16, be32, build_disc, build_program, check, failures, run  # noqa: E402
import sega_cd_native_firmware_fixture as F  # noqa: E402  (on the path the common module set up)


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
        check(st.get("status") == "ok" and r.get("result") == "idle" and r.get("prg_write_protect_drops") == 0, f"{case}/{variant}: boots to idle, the firmware writing nothing it protected")

    # The state at the program's start, as observed on every original firmware (ADR 0370 section 1): 1M Word RAM with RET = 1 (mode byte 5, DMNA 0) for the SP's init
    # and for the IP, and main's bank holding the IP image.
    d, e = build_disc(tmp, "handoff")
    o, done, st = build_program(tmp, d, "handoff")
    dd = tmp / "dump-handoff"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    work = (dd / "work_ram.bin").read_bytes() if (dd / "work_ram.bin").exists() else bytes(0x10000)
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    check(r.get("result") == "idle", f"handoff: idle ({r.get('result')}, {r.get('stop')}, {r.get('firmware', {}).get('fault')})")
    check(work[off + 4] == 0x2A and prg[e["sub_mark"] + 4] == 0x2A, f"handoff: PRG-RAM write protection $2A at the IP and at the SP's init (main {work[off + 4]:#04x}, sub {prg[e['sub_mark'] + 4]:#04x})")
    check(be16(prg, e["sub_mark"] + 6) == 0x8000, f"handoff: main's flag byte $80 and the sub's 0 at the SP's init ({be16(prg, e['sub_mark'] + 6):#06x})")
    check(work[off + 5] == 0x05 and prg[e["sub_mark"] + 5] == 0x05,
          f"handoff: 1M Word RAM with RET = 1 at the IP's first instruction and at the SP's init (main {work[off + 5]:#04x}, sub {prg[e['sub_mark'] + 5]:#04x})")
    check(be16(work, off + 6) == 0 and work[:0x20] == bytes.fromhex(e["ip"])[:0x20], f"handoff: main's Word RAM bank holds the IP image ({be16(work, off + 6)} long words differ)")

    # $39C: two BCD minute:second words and the X flag; a digit that is none is typed.
    d, e = build_disc(tmp, "add_time")
    o, done, st = build_program(tmp, d, "add_time")
    dd = tmp / "dump-add-time"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    work = (dd / "work_ram.bin").read_bytes() if (dd / "work_ram.bin").exists() else bytes(0x10000)
    rows = [(be16(work, off + 0x10 + 8 * k), (be16(work, off + 0x10 + 8 * k + 2) & 0x11), be16(work, off + 0x10 + 8 * k + 4)) for k in range(len(F.ADD_TIMES))]
    want = [(result, 0x11 if x_out else 0, (F.RESULT + 0x10 + 8 * k + 6) & 0xFFFF) for k, (_, _, _, result, x_out) in enumerate(F.ADD_TIMES)]
    fault = r.get("firmware", {}).get("fault") or {}
    check(rows == want, f"add_time: results, X and C, and A2 moved down ({rows} for {want})")
    check(r.get("stop", {}).get("class") == "firmware_fault" and fault.get("class") == 3 and fault.get("entry") == 0x39C and fault.get("detail") == 0x0A000A00,
          f"add_time: a digit that is none is the typed invalid request ({fault})")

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
    check(be16(prg, k["count2"]) == want2 and be16(prg, k["int2flag"]) == 0,
          f"kernel: each IFL2 (3 from the IP, {vints} from the firmware V-INT) ran usercall2 once; _INT2FLAG stays 0 ({be16(prg, k['count2'])}, {be16(prg, k['int2flag'])}, sub level 2 taken {sub_taken[2]})")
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

    # The same write with the protection the firmware sets (ADR 0370 section 7): ignored and counted, and nothing else in a run writes below $5400.
    d, e = build_disc(tmp, "protected")
    o, done, st = build_program(tmp, d, "protected")
    dd = tmp / "dump-protected"
    dd.mkdir()
    r = run(o / st.get("program", "program"), d, "--dump-dir", str(dd))
    prg = (dd / "prg_ram.bin").read_bytes() if (dd / "prg_ram.bin").exists() else bytes(0x80000)
    entry = be32(prg, e["marker"]["slot"] + 2)
    check(r.get("result") == "idle" and r.get("prg_write_protect_drops") == 1 and prg[entry:entry + 2] == b"\x4a\xfc",
          f"protected: a sub write below $5400 is ignored and the entry stays the firmware's ({r.get('result')}, {r.get('stop')}, drops {r.get('prg_write_protect_drops')})")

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

    # The CD layer is bookkeeping of what it asked the devices: it reaches the drive and the decoder only through their registers (rd/wr), never
    # through the machine's CDD/CDC/disc state or the device functions.
    native_src = (ROOT / "platforms" / "sega-cd" / "runtime" / "scd_native.c").read_text()
    direct = sorted(set(re.findall(r"->(?:cdd|cdc|disc|cdda|ga|pcm|backup_ram\w*)\b|\bscd_(?:cdd|cdc|disc|cdda|ga|backup_ram)_\w+", native_src)))
    check(not direct, f"the native firmware reads no device model state directly ({direct})")

    # The regional rule (ADR 0366 2.13) is the same in the build, the emitter and the boot contract, and refuses before anything is compiled.
    def region_disc(name, field):
        out = tmp / ("region-" + name)
        out.mkdir()
        track = bytearray((disc / "track01.bin").read_bytes())
        track[0x1F0:0x1F3] = field.ljust(3).encode()
        (out / "track01.bin").write_bytes(bytes(track))
        (out / "disc.cue").write_text((disc / "disc.cue").read_text(), newline="\n")
        return out / "disc.cue"
    for name, field, profile, code in (("blank", "", None, "firmware_region_unrecognized"), ("unknown", "X", None, "firmware_region_unrecognized"), ("japan", "J", None, None),
                                       ("europe", "E", None, None), ("japan-digit", "1", None, None), ("no-such", "U", "us-model9", "firmware_profile_unknown"),
                                       ("model2", "U", "us-model2", None), ("mismatch-europe", "U", "eu-model1", "firmware_profile_region_mismatch"), ("mismatch", "J", "us-model1", "firmware_profile_region_mismatch"),
                                       ("all", "JUE", None, None), ("digit", "4", "us-model1", None)):
        cue = region_disc(name, field)
        option = ["--firmware-profile", profile] if profile else []
        contract_run = subprocess.run([SEGARECOMP, "sega-cd", "boot-contract", "--cue", str(cue), "--firmware", "native", *option], capture_output=True, text=True, timeout=60)
        emit_run = subprocess.run([SEGARECOMP, "sega-cd", "emit", "--cue", str(cue), "--firmware", "native", *option, "--partition-window", "8192", "--out", str(tmp / ("emit-" + name + ".c"))], capture_output=True, text=True, timeout=120)
        if code is None:
            chosen = profile or {"J": "jp-model1", "1": "jp-model1", "E": "eu-model1"}.get(field, "us-model1")   # ADR 0371: a region's Model 1; a disc of every region is American
            emitted = (tmp / ("emit-" + name + ".c")).read_text() if emit_run.returncode == 0 else ""
            check(contract_run.returncode == 0 and f'segarecomp_native_{chosen.replace("-", "_")}"' in contract_run.stdout and f'"{chosen}"}};' in emitted, f"region {field!r} profile {profile}: the boot contract and the emitter choose {chosen}")
            continue
        build_run = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(cue), "--firmware", "native", *option, "--output", str(tmp / ("refused-" + name)), "--runtime-dir", str(ROOT), "--cc", CC, "--budget", BUDGET],
                                   capture_output=True, text=True, timeout=120)
        refused = json.loads((tmp / ("refused-" + name) / "status.json").read_text())
        check(code in contract_run.stdout and code in emit_run.stdout and contract_run.returncode != 0 and emit_run.returncode != 0, f"region {field!r} profile {profile}: {code} from the boot contract and the emitter")
        check(build_run.returncode == 3 and refused["status"] == "failed" and refused["stage"] == "firmware" and refused["message"].startswith(code + ": ") and not (tmp / ("refused-" + name) / "src").exists(),
              f"region {field!r} profile {profile}: the build refuses before it compiles anything ({refused['message'][:90]})")
    other = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--bios", str(disc / "track01.bin"), "--firmware-profile", "us-model1", "--output", str(tmp / "y"), "--runtime-dir", str(ROOT),
                            "--cc", CC, "--budget", BUDGET], capture_output=True, text=True, timeout=60)
    check(other.returncode == 2 and not (tmp / "y").exists(), "--firmware-profile without --firmware native is a usage error")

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
