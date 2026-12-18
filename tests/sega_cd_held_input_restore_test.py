#!/usr/bin/env python3
"""SEG-154 stabilization: a button held across a quick load (F8 in another viewer process) reaches the guest exactly as in a run that never restored.

usage: sega_cd_held_input_restore_test.py <segarecomp> <c-compiler> <source-root>

The pad is host input, not machine state (ADR 0279): after a restore the guest reads what the host holds NOW, from the first input sample of the restored machine on. So a
session that loads the state saved before sample S and holds input X is, frame for frame, the uninterrupted session that holds X from sample S on - whatever the host keyboard
did to the loading process before, how late it is, or whether the key repeats (the scripted keyboard never repeats, like a gamepad).

Both firmware paths run the project-authored per-frame game `mod_game` (a supplied BIOS image: tools/sega_cd_bios_loader_fixture.py; the native firmware:
tools/sega_cd_native_firmware_fixture.py). It reads port 1 every frame and accumulates a position while Right is held, so one lost frame of input stays in the final state.
Each comparison is repeated over different scheduler partitions of the two processes (--slice-ticks, --slice-seed). Skipped (exit 77) without Linux and SDL3.
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_bios_build as build_driver  # noqa: E402

BUDGET = "60000000"
SAVE, END, LOAD = 60, 100, 5     # input samples: the state is saved before sample SAVE; the loading process restores it before its sample LOAD
failures = []


def check(ok, label):
    print("%-5s %s" % ("ok" if ok else "FAIL", label), flush=True)
    if not ok:
        failures.append(label)


def script(*lines):
    """(poll, action, key) rows -> the SEGARECOMP_VIEWER_KEY_SCRIPT text, in poll order (same poll: the order written)."""
    return "".join("%d %s %s\n" % row for row in sorted(lines, key=lambda r: r[0]))


def sdl_arguments(found):
    """find_sdl3()'s flags as the product build's options (the include folder, the library folder and an rpath)."""
    compile_flags, link_flags = found
    flags = []
    for i, flag in enumerate(compile_flags):
        flags.append(flag if flag != "-I" else "-I" + compile_flags[i + 1])
    include = next(f[2:] for f in flags if f.startswith("-I") and len(f) > 2)
    library = next((f[2:] if len(f) > 2 else link_flags[i + 1]) for i, f in enumerate(link_flags) if f.startswith("-L"))
    return ["--sdl3-include", include, "--sdl3-lib", library, *[a for f in link_flags if f.startswith("-Wl,-rpath") for a in ("--link-arg", f)]]


def main():
    if sys.platform != "linux" or build_driver.find_sdl3() is None:
        print("SKIP: sega_cd_held_input_restore_test needs Linux and SDL3 (SDL3_PREFIX); the SDL3 CI job on Linux runs it")
        return 77
    with tempfile.TemporaryDirectory(prefix="scd-held-restore-") as tmp:
        tmp = pathlib.Path(tmp)
        programs = []
        sdl = sdl_arguments(build_driver.find_sdl3())
        # ---- original firmware path: a supplied (project-authored) BIOS image ----
        fx = tmp / "bios-fx"
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_game", "--out", str(fx)], check=True, capture_output=True, text=True)
        p = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(fx / "disc/disc.cue"), "--bios", str(fx / "bios.bin"), "--output", str(tmp / "bios-out"), "--runtime-dir", str(ROOT),
                            "--cc", CC, "--budget", "30000000", "--viewer", "1", "--jobs", "4", *sdl], capture_output=True, text=True, timeout=3000)
        check(p.returncode == 0 and (tmp / "bios-out/program-viewer").is_file(), "original: the viewer program builds" + ("" if p.returncode == 0 else ": " + (p.stdout + p.stderr)[-500:]))
        if p.returncode == 0:
            programs.append(("original", tmp / "bios-out/program-viewer", fx / "disc/disc.cue", ["--bios", str(fx / "bios.bin")]))
        # ---- native firmware path ----
        fx = tmp / "native-fx"
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_native_firmware_fixture.py"), "build", "--case", "mod_game", "--out", str(fx)], check=True, capture_output=True, text=True)
        p = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(fx / "disc.cue"), "--firmware", "native", "--output", str(tmp / "native-out"), "--runtime-dir", str(ROOT),
                            "--cc", CC, "--budget", "30000000", "--viewer", "1", "--jobs", "4", *sdl], capture_output=True, text=True, timeout=3000)
        check(p.returncode == 0 and (tmp / "native-out/program-viewer").is_file(), "native: the viewer program builds" + ("" if p.returncode == 0 else ": " + (p.stdout + p.stderr)[-500:]))
        if p.returncode == 0:
            programs.append(("native", tmp / "native-out/program-viewer", fx / "disc.cue", []))

        for name, program, cue, firmware in programs:
            work = tmp / (name + "-run")
            work.mkdir()

            def session(tag, text, save=None, partition=()):
                keys, report = work / (tag + ".keys"), work / (tag + ".json")
                keys.write_text(text)
                env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SEGARECOMP_VIEWER_UNTHROTTLED="1", SEGARECOMP_VIEWER_NO_STOP_SCREEN="1",
                           SEGARECOMP_VIEWER_SETTINGS=str(work / (tag + ".cfg")), SEGARECOMP_VIEWER_KEY_SCRIPT=str(keys), SEGARECOMP_VIEWER_STATE_REPORT=str(report), SEGARECOMP_REWIND="0")
                env.pop("SEGARECOMP_SAVE_DIR", None)
                if save is not None:
                    env["SEGARECOMP_SAVE_DIR"] = str(save)
                r = subprocess.run([str(program), "--disc-dir", str(cue.parent), *firmware, "--instruction-budget", BUDGET, *partition], capture_output=True, text=True, timeout=300, env=env)
                got = json.loads(report.read_text()) if report.exists() else None
                events = [json.loads(line.split(" ", 1)[1]) for line in r.stderr.splitlines() if line.startswith("VIEWER_STATE ")]
                if r.returncode != 0 or got is None:
                    check(False, "%s/%s runs: exit %d %s" % (name, tag, r.returncode, r.stderr[-400:]))
                    return None, events
                return (got["onsets"], got["ticks"], got["canonical_sha256"]), events

            # ---- the same input through a recording with a backup RAM cartridge (ADR 0372): the script names it, and the replay on a blank one of that capacity is the same run ----
            trailer = bytearray(b"_" * 11 + bytes((0, 0, 0, 0, 0x40)) + bytes(16) + b"SEGA_CD_ROM\0\1\0\0\0RAM_CARTRIDGE___")
            trailer[0x10:0x18] = (0x20000 // 64 - 3).to_bytes(2, "big") * 4
            cart, script_file = work / "blank.brm", work / "cart.rec"
            cart.write_bytes(bytes(0x20000 - 64) + bytes(trailer))
            reports = []
            for tag, extra, text in (("record", ["--record-input", str(script_file)], script((30, "down", "Right"), (70, "up", "Right"), (400, "quit", "x"))),
                                     ("replay", ["--input-script", str(script_file), "--slice-seed", "11"], script((400, "quit", "x")))):
                out = work / (tag + "-run.json")
                session(tag, text, partition=["--ram-cartridge", str(cart), "--report", str(out), *extra])
                reports.append({k: v for k, v in json.loads(out.read_text()).items() if k != "live"} if out.exists() else None)
            lines = script_file.read_text().splitlines() if script_file.exists() else []
            check(lines[1:2] == ["ram-cartridge 131072"] and any("press RIGHT" in line for line in lines) and reports[0] is not None and "ram_cartridge" in reports[0] and reports[0] == reports[1],
                  "%s: a recording with a cartridge names it and its replay reports the same run" % name)

            right = [(30, "down", "Right")]
            released, _ = session("released", script(*right, (SAVE, "up", "Right"), (END, "quit", "x")))
            held, _ = session("held", script(*right, (END, "quit", "x")))
            turned, _ = session("turned", script(*right, (SAVE, "up", "Right"), (SAVE, "down", "Left"), (END, "quit", "x")))
            check(None not in (held, released, turned) and len({held[2], released[2], turned[2]}) == 3,
                  "%s: the game's final state tells apart what is held after sample %d (Right, nothing, Left)" % (name, SAVE))
            partitions = [("one run per frame", (), ()), ("ticks then seed", ("--slice-ticks", "4099000007"), ("--slice-seed", "7")), ("seed then ticks", ("--slice-seed", "991"), ("--slice-ticks", "65521000003"))]
            for n, (label, at_save, at_load) in enumerate(partitions):
                save = work / ("save%d" % n)
                saved, ev = session("save%d" % n, script(*right, (SAVE, "down", "F5"), (SAVE, "up", "F5"), (END, "quit", "x")), save, at_save)
                check(saved == held and ev and ev[0]["event"] == "save" and ev[0]["status"] == "ok", "%s, %s: F5 does not perturb the run: %s" % (name, label, ev))
                load = [(LOAD, "down", "F8"), (LOAD, "up", "F8"), (LOAD + END - SAVE, "quit", "x")]
                for what, before, want in (("Right held since before the load", [(3, "down", "Right")], held), ("Right pressed in the load's own sample", [(LOAD, "down", "Right")], held),
                                           ("nothing held", [], released), ("Left held", [(3, "down", "Left")], turned)):
                    got, ev = session("load%d" % n, script(*before, *load), save, at_load)
                    check(ev and ev[0]["event"] == "load" and ev[0]["status"] == "ok" and got == want, "%s, %s: loaded with %s, the run equals the uninterrupted one" % (name, label, what))

    print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
