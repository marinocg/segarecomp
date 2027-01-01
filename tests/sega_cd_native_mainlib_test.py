#!/usr/bin/env python3
"""SEG-154 slice 3 (ADR 0366 section 2.11): the native Sega CD firmware's main boot-ROM library ($280-$3A3) on a project-authored disc.

The IP (tools/sega_cd_native_mainlib_fixture.py, via tools/sega_cd_native_firmware_fixture.py case `mainlib`) calls each implemented entry with
D0-D7/A0-A6 loaded with per-call sentinels (inputs overriding them) and stores D0-D7/A0-A7 right after the call. Expectations are derived in the
fixture from the public contracts, never from the firmware's code:
  - every documented effect, read back through the VDP ports (VRAM / VSRAM / CRAM read commands), work RAM (VDP register cache $FFFDB4, plane
    width $FFFE2E, palette cache $FFFB80, joypad bytes $FFFE20-$FFFE23, PRNG $FFFE2A, COMM caches) and the gate array (COMCMD, H-INT vector,
    the sub's level-2 count): the VDP register list entries, display on/off, the VRAM / VSRAM / nametable clears, the data-port and DMA-clear
    fills, the five nametable rectangle entries, 68000->VDP DMA from work RAM and from Word RAM (the one-word delay compensated), the palette
    loaders and the CRAM copy, the sprite-list copy, RAM clear, PRINT, 1bpp tile expansion, PRNG / PRNG_MOD, BCD conversion, the H-INT and V-INT
    entries, controller detection and the joypad read (input script: A on pad 1), CLEAR_COMM and TRIGGER_IFL2;
  - multi-step entries (a 103-word register list, a 600-word fill, a 400-cell rectangle, a 200-long RAM clear, CLEAR_VRAM / CLEAR_TABLES) give
    the same result as one long operation, and CLEAR_VRAM with V-INT unmasked - a handler that moves the VDP address between two steps - still
    clears all 32768 VRAM words;
  - every register except the entry's documented outputs is unchanged, and SP is balanced, after every call;
  - after DONE the IP calls $288 (no usable contract): the typed firmware fault class 1 naming it; case `mainlib_invalid`
    calls PRNG_MOD with a modulus of 0: class 3;
  - case `pads` (ADR 0426): a six-button pad read by the program itself and through READ_JOYPAD, DETECT_CONTROLLER and VBLANK_HANDLER, in a row and in
    the middle of its sequence, without the program setting up the port; and the same program with a three-button pad;
  - the report and the work RAM are identical across repeated runs and under four scheduler partitions.
usage: sega_cd_native_mainlib_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import re
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
FIXTURE = ROOT / "tools" / "sega_cd_native_firmware_fixture.py"
BUDGET = "20000000"
REGS = [f"D{i}" for i in range(8)] + [f"A{i}" for i in range(8)]
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def build_disc(tmp, case):
    out = tmp / case
    expect = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", case, "--out", str(out)], check=True, capture_output=True,
                                       text=True).stdout)
    return out, expect


def build_program(tmp, disc, name):
    out = tmp / ("build-" + name)
    subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--output", str(out), "--runtime-dir", str(ROOT),
                    "--cc", CC, "--budget", BUDGET, "--cache-dir", str(tmp / "objects")], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return out / status.get("program", "program"), status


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


def fault_matches(r, want):
    fault = r.get("firmware", {}).get("fault") or {}
    return r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == want[key] for key in want), fault


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)
    disc, expect = build_disc(tmp, "mainlib")
    program, status = build_program(tmp, disc, "mainlib")
    check(status.get("status") == "ok", f"mainlib: native build ({status.get('status')})")
    ml = expect["mainlib"]
    script = tmp / "input.txt"
    script.write_text(ml["script"])
    dump = tmp / "dump"
    dump.mkdir()
    r = run(program, disc, "--input-script", str(script), "--dump-dir", str(dump))
    ok, fault = fault_matches(r, expect["fault"])
    check(ok, f"mainlib: the run ends with the typed class-1 fault of BIOS_INIT ({r.get('result')}, {fault})")
    work = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(0x10000)
    check(work[ml["done"] & 0xFFFF] == 0xA5, "mainlib: the IP made every library call and reached DONE")
    res = ml["res"] & 0xFFFF
    for k, want, label in ml["checks"]:
        got = be16(work, res + 2 * k)
        if k == ml["prng_check"]:
            check(got != 0, f"{label} ({got:#06x})")
        elif k == ml["vint_check"]:
            check(got >= 1, f"{label} ({got})")
        else:
            check(got == want, f"{label} ({got:#06x}, expected {want:#06x})")
    for i, s in enumerate(ml["snaps"]):
        at = (ml["snap"] & 0xFFFF) + 64 * i
        post = [be32(work, at + 4 * reg) for reg in range(16)]
        want = list(s["pre"]) + [ml["stack"]]
        for reg, value in s["out"].items():
            want[int(reg)] = post[int(reg)] if value is None else value   # None: an output whose value is timing
        diff = [f"{REGS[reg]}={post[reg]:#010x} (expected {want[reg]:#010x})" for reg in range(16) if post[reg] != want[reg]]
        outs = ",".join(REGS[int(reg)] for reg in s["out"]) or "none"
        check(not diff, f"registers of call {i} ${s['entry']:03X} {s['name']}: outputs {outs}, every other register and SP preserved {diff}")
    base = dict(r)
    again = run(program, disc, "--input-script", str(script))
    check(again == base, "mainlib: repeated runs give identical reports")
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        pdump = tmp / ("dump" + "".join(extra).replace("-", "_"))
        pdump.mkdir()
        s = run(program, disc, "--input-script", str(script), "--dump-dir", str(pdump), *extra)
        same_ram = (pdump / "work_ram.bin").exists() and (pdump / "work_ram.bin").read_bytes() == work
        check(s == base and same_ram, "mainlib: identical report and work RAM under scheduler partition " + " ".join(extra))

    # ADR 0369: the decompressors, the font, VDP fill / copy / queue, the fades, input repeat, the COMM exchange and VBLANK_HANDLER
    disc, expect = build_disc(tmp, "mainlib_more")
    program, status = build_program(tmp, disc, "mainlib_more")
    ml = expect["mainlib"]
    dump = tmp / "dump-more"
    dump.mkdir()
    r = run(program, disc, "--dump-dir", str(dump))
    ok, fault = fault_matches(r, expect["fault"])
    check(status.get("status") == "ok" and ok, f"mainlib_more: the run ends with the typed class-1 fault of BIOS_INIT ({r.get('result')}, {r.get('stop', {}).get('class')}, {fault})")
    work = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(0x10000)
    check(work[ml["done"] & 0xFFFF] == 0xA5, "mainlib_more: every call was made")
    for address, want, label in ml["dumps"]:
        got = work[address & 0xFFFF:][:len(want) // 2].hex()
        first = next((i for i in range(0, len(want), 2) if got[i:i + 2] != want[i:i + 2]), None)
        check(first is None, f"{label}" + ("" if first is None else f" (first difference at byte {first // 2}: {got[first:first + 8]}, expected {want[first:first + 8]})"))
    for k, want, label in ml["checks"]:
        got = be16(work, (ml["res"] & 0xFFFF) + 2 * k)
        check(got == want, f"{label} ({got:#06x}, expected {want:#06x})")
    for i, s in enumerate(ml["snaps"]):
        at = (ml["snap"] & 0xFFFF) + 64 * i
        post = [be32(work, at + 4 * reg) for reg in range(16)]
        want = list(s["pre"]) + [ml["stack"]]
        for reg, value in s["out"].items():
            want[int(reg)] = post[int(reg)] if value is None else value   # None: an output whose value is timing
        diff = [f"{REGS[reg]}={post[reg]:#010x} (expected {want[reg]:#010x})" for reg in range(16) if post[reg] != want[reg]]
        check(not diff, f"registers of call {i} ${s['entry']:03X} {s['name']}: every register but the outputs preserved {diff}")
    rows = [[int(v, 16) for v in re.findall(r"0x([0-9A-F]{2})", line)] for line in (ROOT / "platforms/sega-cd/runtime/scd_native_font.h").read_text().splitlines() if line.startswith("    {")]
    for place, (paper, ink) in zip(ml["font"], ((0, 1), (2, 3))):
        want = b"".join(bytes(((ink if b >> (7 - x) & 1 else paper) << 4) | (ink if b >> (6 - x) & 1 else paper) for x in (0, 2, 4, 6)) for glyph in rows for b in glyph)
        check(len(rows) == 96 and work[place & 0xFFFF:][:len(want)] == want, f"LOAD_FONT: 96 characters in colours {paper} and {ink}")
    for extra in (["--slice-ticks", "123456789011"], ["--slice-seed", "1"]):
        check(run(program, disc, *extra) == run(program, disc), "mainlib_more: identical report under scheduler partition " + " ".join(extra))

    # ADR 0426: a six-button pad under the native firmware; with a three-button pad the same program sees none of its buttons
    disc, expect = build_disc(tmp, "pads")
    program, status = build_program(tmp, disc, "pads")
    check(status.get("status") == "ok", f"pads: native build ({status.get('status')})")
    ml = expect["mainlib"]
    for pad, text in ((6, ml["script"]), (3, ml["script"].replace("pads 6 3\n", "").replace("A,X,MODE", "A"))):
        script = tmp / f"pads-{pad}.txt"
        script.write_text(text)
        dump = tmp / f"dump-pads-{pad}"
        dump.mkdir()
        run(program, disc, "--input-script", str(script), "--dump-dir", str(dump))
        work = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(0x10000)
        check(work[ml["done"] & 0xFFFF] == 0xA5, f"{pad}-button pad: the program reached its end")
        for k, want, label in ml["checks"]:
            want = ml["three"].get(str(k), want) if pad == 3 else want
            got = be16(work, (ml["res"] & 0xFFFF) + 2 * k)
            check(got == want, f"{pad}-button pad: {label} ({got:#06x}, expected {want:#06x})")
        for i, s in enumerate(ml["snaps"]):
            at = (ml["snap"] & 0xFFFF) + 64 * i
            post = [be32(work, at + 4 * reg) for reg in range(16)]
            want = list(s["pre"]) + [ml["stack"]]
            for reg, value in s["out"].items():
                want[int(reg)] = post[int(reg)] if value is None else value
            check(post == want, f"{pad}-button pad: registers of call {i} {s['name']}")

    for case in ("mainlib_invalid", "mainlib_endless"):
        disc, expect = build_disc(tmp, case)
        program, status = build_program(tmp, disc, case)
        ok, fault = fault_matches(run(program, disc), expect["fault"])
        check(status.get("status") == "ok" and ok, f"{case}: data the decoder cannot read is the typed invalid request {expect['fault']} ({fault})")

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
