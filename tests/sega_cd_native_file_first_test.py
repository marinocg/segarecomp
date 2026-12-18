#!/usr/bin/env python3
"""SEG-154 (ADR 0366, ADR 0367): the native Sega CD firmware with file-first broad AOT, on a project-authored disc with an ISO9660 volume
(tools/sega_cd_native_firmware_fixture.py case `boot_copy`): the IP copies an 80-byte routine of its own to work RAM and runs it there; the routine
holds an assertion (a conditional branch over one trap word).

  - without file-first the copy costs a discovery round; with file-first (the default of a native build) the boot area is a candidate image, the copy binds to it at run time,
    and the first program is the final one (one round, no extent beyond the boot images);
  - the machine's end state is the same either way;
  - the native entries are looked up before the dynamic images: the firmware's own vectors and continuations never cause an image search;
  - reports are identical across repeated runs and scheduler partitions.
usage: sega_cd_native_file_first_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
FIXTURE = ROOT / "tools" / "sega_cd_native_firmware_fixture.py"
BUDGET = "20000000"
COPY = 0xFF9000
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def build(disc, out, cache, *extra):
    subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", "--output", str(out), "--runtime-dir", str(ROOT), "--cc", CC,
                    "--budget", BUDGET, "--jobs", "4", "--cache-dir", str(cache), *extra], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return out / status.get("program", "program"), status


def run(program, disc, dump, *extra):
    dump.mkdir(exist_ok=True)
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", BUDGET, "--dump-dir", str(dump), *extra], capture_output=True, text=True, timeout=300)
    try:
        return json.loads(done.stdout), (dump / "work_ram.bin").read_bytes()
    except (ValueError, OSError):
        return {"result": "unparsable", "stdout": done.stdout[:500], "exit": done.returncode}, bytes(0x10000)


def machine(report):
    return {k: v for k, v in report.items() if k not in ("program_identity", "dynamic")}


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)
    disc = tmp / "disc"
    expect = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", "boot_copy", "--out", str(disc)], check=True, capture_output=True, text=True).stdout)
    at = expect["result"] & 0xFFFF
    ff, sff = build(disc, tmp / "ff", tmp / "cache", "--static-producers", "0", "--reconstruction", "0")
    ctl, sctl = build(disc, tmp / "ctl", tmp / "cache", "--file-first", "off", "--reconstruction", "0", "--static-producers", "0")
    covers = lambda e: (lambda f: f[0] == "main" and int(f[2]) <= COPY < int(f[2]) + int(f[3]))(e.split(":"))   # main:<track offset>:<base>:<length>
    copied = [e for e in sctl.get("extents", []) if covers(e)]
    check(sctl.get("status") == "ok" and sctl.get("rounds", 0) >= 2 and len(copied) == 1, f"control: without file-first the copied routine is a discovered extent and a build round ({sctl.get('rounds')}, {sctl.get('extents')})")
    info = sff.get("file_first") or {}
    check(sff.get("status") == "ok" and sff.get("rounds") == 1 and not [e for e in sff.get("extents", []) if covers(e)],
          f"file-first: one round, the copied routine is no extent ({sff.get('status')}, {sff.get('rounds')}, {sff.get('extents')})")
    check(info.get("images") == 1 and info.get("files") == 1 and info.get("no_structure_files") == 1 and info.get("boot_area_offsets", 0) > 0 and info.get("complete") is True,
          f"file-first: the boot area is the one candidate image; the data-only file has no structure ({info})")
    r, w = run(ff, disc, tmp / "d0")
    c, cw = run(ctl, disc, tmp / "d1")
    words = [int.from_bytes(w[at + 2 * i:at + 2 * i + 2], "big") for i in range(3)]
    check(r.get("result") == "idle" and words == [0x1111, 0x2222, 0xA0A0] and w[expect["done"] & 0xFFFF] == 0xA5, f"file-first: the IP, its copied routine and the SP ran ({r.get('result')}, {words})")
    check(machine(r) == machine(c) and w == cw, "the run report and work RAM equal the control program's (static extent)")
    d = r.get("dynamic") or {}
    check(d.get("binds") == 1 and len(d.get("bindings", [])) == 1 and d["bindings"][0]["run_lo"] <= COPY < d["bindings"][0]["run_hi"] and d["bindings"][0]["cpu"] == 0, f"the copy bound once, at the address the IP chose ({d.get('bindings')})")
    check(d.get("refusals") == {} and d.get("scans", 99) <= 3, f"the native entries never reach the image search ({d.get('refusals')}, {d.get('scans')} scans)")
    again, _ = run(ff, disc, tmp / "d2")
    check(again == r, "repeated runs give identical reports")
    for k, extra in enumerate((["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"])):
        s, sw = run(ff, disc, tmp / f"p{k}", *extra)
        check(s == r and sw == w, "identical report and work RAM under scheduler partition " + " ".join(extra))

print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
