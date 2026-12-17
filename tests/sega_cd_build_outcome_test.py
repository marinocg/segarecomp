#!/usr/bin/env python3
"""SEG-154 stabilization: `segarecomp sega-cd build` says what a produced executable is (`status.json.outcome`, `@outcome`), on project-authored discs only.

Each class on a synthetic disc, with the original-firmware path (the project's fixture BIOS) and the native firmware:
  executable_qualified                        the bounded no-input run finished without a stop (exit 0);
  executable_unresolved_frontier              it stopped: a RAM frontier no disc span explains, a native firmware fault, an entry that was not compiled, a device that was not there
                                              (exit 0 and a program all the same - the reproduced stop is evidence, not success);
  executable_qualification_unavailable        a completed build whose program was not itself run: a mod program (checked in mod_scd_gameplay_test.py);
  build_failed                                no executable.
Also: without --backup-ram the passes get the formatted empty scratch image (the same bytes tools/sega_cd_backup_ram.py writes), `--backup-ram none` is the absent input.
usage: sega_cd_build_outcome_test.py <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_backup_ram  # noqa: E402

EXE = ".exe" if os.name == "nt" else ""
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def fixture(tool, tmp, case):
    out = tmp / (tool + "-" + case)
    subprocess.run([sys.executable, str(ROOT / "tools" / (tool + ".py")), "build", "--case", case, "--out", str(out)], check=True, capture_output=True, text=True, timeout=300)
    return out


def build(tmp, name, cue, *firmware, budget="3000000", extra=(), cc=CC):
    out = tmp / ("build-" + name)
    done = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(cue), *firmware, "--output", str(out), "--runtime-dir", str(ROOT), "--cc", cc, "--budget", budget,
                           "--jobs", "4", "--cache-dir", str(tmp / "objects"), *extra], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return out, done, status


def common(name, done, status, out, kind):
    o = status.get("outcome", {})
    lines = done.stdout.splitlines()
    check(o.get("schema") == "segarecomp.sega_cd.build_outcome.v1" and o.get("class") == kind, f"{name}: outcome class {kind} (got {o.get('class')})")
    check(any(l.startswith("@outcome class=" + kind) for l in lines), f"{name}: the @outcome line names the class")
    if kind == "build_failed":
        return o
    # the existing contract is unchanged: exit 0, status "ok", a program, the final @result
    check(done.returncode == 0 and status["status"] == "ok" and (out / ("program" + EXE)).is_file() and lines[-1] == "@result ok", f"{name}: exit 0, status ok, an executable and @result ok")
    c = o["configuration"]
    check(c["instruction_budget"] > 0 and c["controller_input"] is False and c["mod"] is False and o["confirmation"]["reproduced"] and o["confirmation"]["runs"] == 2
          and len(o["confirmation"]["report_sha256"]) == 64 and status["firmware"]["kind"] in ("native", "original"), f"{name}: budget, configuration, firmware identity and confirmation are recorded")
    return o


def main():
    with tempfile.TemporaryDirectory(prefix="scd-outcome-") as tmp:
        tmp = pathlib.Path(tmp)
        # ---- the original-firmware path (the project's fixture BIOS) ----
        fx = fixture("sega_cd_bios_loader_fixture", tmp, "direct")
        out, done, st = build(tmp, "orig-ok", fx / "disc/disc.cue", "--bios", str(fx / "bios.bin"))
        o = common("original, clean run", done, st, out, "executable_qualified")
        check(o.get("stop") is None and o["unresolved_device_requirements"] == [] and o["unresolved_discovery_requirements"] == [], "original, clean run: no stop, no unresolved requirement")
        check(o["configuration"]["backup_ram"] == "formatted_scratch" and o["configuration"]["backup_ram_sha256"] == hashlib.sha256(sega_cd_backup_ram.formatted_empty()).hexdigest()
              and (out / "build-backup-ram.bin").read_bytes() == sega_cd_backup_ram.formatted_empty(), "the passes' scratch image is the formatted empty backup RAM, unchanged by them")

        fx = fixture("sega_cd_bios_loader_fixture", tmp, "duplicates")
        out, done, st = build(tmp, "orig-frontier", fx / "disc/disc.cue", "--bios", str(fx / "bios.bin"))
        o = common("original, unexplained frontier", done, st, out, "executable_unresolved_frontier")
        check(o["stop"] and o["stop"]["owner"] == "executable_discovery" and any(r.get("refusal") == "ambiguous_source" for r in o["unresolved_discovery_requirements"]),
              f"original, unexplained frontier: stop ownership and the discovery requirement ({o.get('stop')} {o.get('unresolved_discovery_requirements')})")

        # ---- the native firmware ----
        nat = fixture("sega_cd_native_firmware_fixture", tmp, "boot")
        out, done, st = build(tmp, "native-ok", nat / "disc.cue", "--firmware", "native", budget="20000000")
        o = common("native, clean run", done, st, out, "executable_qualified")
        check(o.get("stop") is None and st["firmware"]["identity"], "native, clean run: no stop; the firmware identity is recorded")

        nat = fixture("sega_cd_native_firmware_fixture", tmp, "bad_selector")
        out, done, st = build(tmp, "native-fault", nat / "disc.cue", "--firmware", "native", budget="20000000")
        o = common("native, firmware fault", done, st, out, "executable_unresolved_frontier")
        need = o.get("unresolved_device_requirements") or [{}]
        check(o["stop"] and (o["stop"]["class"], o["stop"]["owner"]) == ("firmware_fault", "firmware") and need[0].get("selector") == 1 and "fault_class" in need[0],
              f"native, firmware fault: owned by the firmware, with the fault ({o.get('stop')} {need})")

        nat = fixture("sega_cd_native_firmware_fixture", tmp, "marker")
        out, done, st = build(tmp, "native-entry", nat / "disc.cue", "--firmware", "native", budget="20000000")
        o = common("native, entry not compiled", done, st, out, "executable_unresolved_frontier")
        check(o["stop"] and o["stop"]["owner"] == "executable_discovery" and o["unresolved_discovery_requirements"], f"native, entry not compiled: a discovery requirement ({o.get('stop')})")

        nat = fixture("sega_cd_native_firmware_fixture", tmp, "bram_import")
        out, done, st = build(tmp, "native-nobram", nat / "disc.cue", "--firmware", "native", budget="20000000", extra=("--backup-ram", "none"))
        o = common("native, no backup RAM", done, st, out, "executable_unresolved_frontier")
        check(o["stop"] and (o["stop"]["class"], o["stop"]["owner"]) == ("backup_ram_unsupported", "device_model") and o["unresolved_device_requirements"]
              and o["configuration"]["backup_ram"] == "none" and st["inventory"]["device_stop"] is True, f"native, no backup RAM: an unresolved device requirement ({o.get('stop')})")
        out, done, st = build(tmp, "native-bram", nat / "disc.cue", "--firmware", "native", budget="20000000")
        o = st.get("outcome", {})
        check((o.get("stop") or {}).get("class") != "backup_ram_unsupported", f"native, default backup RAM: the passes no longer stop for want of backup RAM ({o.get('class')} {o.get('stop')})")

        # ---- no executable ----
        out, done, st = build(tmp, "failed", nat / "disc.cue", "--firmware", "native", cc=str(tmp / "no-such-compiler"))
        o = common("failed build", done, st, out, "build_failed")
        check(done.returncode == 3 and st["status"] == "failed" and o.get("stage") == "setup" and o["configuration"]["instruction_budget"] > 0 and not (out / ("program" + EXE)).exists(),
              "failed build: exit 3, status failed, the stage and the configuration, no program")
    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
