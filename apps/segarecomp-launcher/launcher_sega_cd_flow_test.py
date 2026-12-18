#!/usr/bin/env python3
"""SEG-078-T002 (ADR 0204): launcher -> verified program -> SDL viewer -> input -> stop / exit, on a project-authored fixture.

The launcher is run without a window (`Segarecomp --sega-cd ...`: the same core and the same process orchestration as the Play button) against
  * the REAL viewer variant of the live fixture (tools/sega_cd_bios_live_fixture.py built with `sega_cd_bios_build.py --viewer`, SDL3, dummy
    video/audio drivers; keys are pushed by the viewer's automation seam), and
  * the program double (apps/segarecomp-launcher/fake_scd_program.cpp) for typed stops and refusal shapes a real build cannot produce on demand.
Checked: the program is verified against the BIOS and the disc before it starts; the viewer opens, the arrow keys reach the pad, closing the window
is "Closed", the recording replays to the identical report; a mismatched BIOS, a missing disc file, a headless-only build, a program that cannot state
itself (an older build), a changed program and an absent program are typed refusals; the automatic build is the typed unsupported state; a typed
execution stop is reported with its class. SEG-154-T010: a disc without any BIOS file is added, built with the native firmware and played; mixing the two is refused.

Skipped (exit 0) without SDL3 or off Linux.

usage: launcher_sega_cd_flow_test.py <Segarecomp> <fake_scd_program> <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

LAUNCHER, FAKE, SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], pathlib.Path(sys.argv[5]).resolve()
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_common as common  # noqa: E402
import sega_cd_bios_build as build_driver  # noqa: E402
_argv, sys.argv = sys.argv, [sys.argv[0], SEGARECOMP, CC, str(ROOT)]   # the helpers read their own argument order
import sega_cd_native_common as native_common  # noqa: E402
sys.argv = _argv

FRAME = 262 * 3420 * 500_000
FIRST_ONSET = 111_858 * 500_000
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def lines(out):
    result = {}
    for line in out.splitlines():
        if "=" in line:
            key, _, value = line.partition("=")
            result.setdefault(key.split()[0], value)
    return result


def launch(tmp, args, env=None, name="lib"):
    library = tmp / name
    library.mkdir(exist_ok=True)
    full = {**os.environ, "SEGARECOMP_LIBRARY_DIR": str(library), "SEGARECOMP_HOME": str(tmp / "no-home"), "SDL_VIDEODRIVER": "dummy",
            "SDL_AUDIODRIVER": "dummy", "SEGARECOMP_VIEWER_UNTHROTTLED": "1", "SEGARECOMP_VIEWER_NO_STOP_SCREEN": "1",
            "SEGARECOMP_VIEWER_SETTINGS": str(tmp / "settings.cfg"), **(env or {})}
    out = subprocess.run([LAUNCHER, "--sega-cd", *map(str, args)], capture_output=True, text=True, timeout=600, env=full)
    return out.returncode, out.stdout, out.stderr, library


def main():
    if sys.platform != "linux" or build_driver.find_sdl3() is None:
        print("SKIP: SDL3 or a Linux host is not available")
        return 77
    with tempfile.TemporaryDirectory(prefix="scd-flow-") as tmp:
        tmp = pathlib.Path(tmp)
        disc = tmp / "disc"
        common.build_disc(disc, "comm")
        fx = tmp / "fx"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_live_fixture.py"), "build", "--out", str(fx)], check=True, capture_output=True)
        bios = fx / "bios.bin"
        built = subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_build.py"), "--segarecomp", SEGARECOMP, "--cc", CC, "--cue", str(disc / "disc.cue"),
                                "--bios", str(bios), "--work", str(tmp / "work"), "--pass-set", "main:d6=3", "--viewer"], capture_output=True, text=True, timeout=1800)
        summary = json.loads(built.stdout) if built.stdout.strip() else {}
        check(built.returncode == 0 and summary.get("ok"), "the fixture program and its viewer variant build")
        if not summary.get("ok"):
            return 1
        headless, viewer = pathlib.Path(summary["program"]), pathlib.Path(summary["viewer"]["program"])
        cue = disc / "disc.cue"
        keys = tmp / "keys.txt"
        keys.write_text("3 down Right\n11 up Right\n14 down Up\n18 up Up\n25 quit x\n")
        rec = tmp / "session.txt"

        # ---- the good path: add, verify, run in the viewer, press keys, close ----
        code, out, err, library = launch(tmp, ["--bios", bios, "--cue", cue, "--program", viewer, "--record", rec], {"SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys)})
        got = lines(out)
        check(code == 0 and got.get("program") == "verified" and got.get("state") == "Ready to play" and got.get("platform") == "sega-cd",
              "launcher: the viewer program is verified against the BIOS and the disc and Ready to play (%s)" % out.replace("\n", " | ")[:300])
        check(got.get("run", "").startswith("exited code=0") and got.get("outcome") == "Closed." and got.get("live", "").startswith("quit frames=25 presented=24"),
              "launcher: the viewer opened, ran 25 frames, presented 24, and closing the window is 'Closed.'")
        lib = json.loads((library / "library.json").read_text())
        entry = lib["games"][0]
        check(lib["schema"] == 2 and entry["platform"] == "sega-cd" and "sega_cd" in entry and entry["sha256"] == got["entry"].split(":")[1], "library: a Sega CD entry under schema 2")
        text = (library / "library.json").read_text()
        check(str(bios) in text and str(viewer) in text and "SEGA" not in text, "library: only references and digests are stored")
        lines_rec = rec.read_text().splitlines()
        check(lines_rec[0] == "segarecomp-input-script 1" and lines_rec[1:] == ["%d 1 press RIGHT" % (FIRST_ONSET + 3 * FRAME), "%d 1 release RIGHT" % (FIRST_ONSET + 11 * FRAME),
                                                                               "%d 1 press UP" % (FIRST_ONSET + 14 * FRAME), "%d 1 release UP" % (FIRST_ONSET + 18 * FRAME)],
              "recording: the four key transitions at their frame boundaries")
        report1 = json.loads(next((library / "sega-cd").glob("*/last-report.json")).read_text())

        # ---- replay without a window: the recorded script reproduces the run ----
        code, out, err, library2 = launch(tmp, ["--bios", bios, "--cue", cue, "--program", viewer, "--replay", rec, "--windowless"], {"SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys)}, "lib2")
        got2 = lines(out)
        report2 = json.loads(next((library2 / "sega-cd").glob("*/last-report.json")).read_text())
        strip = lambda r: {k: v for k, v in r.items() if k != "live"}   # noqa: E731
        check(code == 0 and got2.get("live", "").startswith("quit frames=25 presented=24") and strip(report1)["input"]["events"] == 4 and strip(report1) == strip(report2),
              "replay: the recording replays to the identical report (registers, digests, input counters)")

        # ---- a replay without a window ends by itself shortly after its last event (nobody closes a window that is not there) ----
        code, out, err, library3 = launch(tmp, ["--bios", bios, "--cue", cue, "--program", viewer, "--replay", rec, "--windowless"], name="lib2b")
        got3 = lines(out)
        report3 = json.loads(next((library3 / "sega-cd").glob("*/last-report.json")).read_text())
        last_event = FIRST_ONSET + 18 * FRAME
        check(code == 0 and report3["result"] == "deadline" and report3["ticks"] < last_event + 121 * FRAME and 130 <= report3["live"]["frames"] <= 141,
              "replay without a window: ends at its last event + 120 frames by itself (%s frames), reported as the time limit" % report3["live"]["frames"])
        check("time limit" in got3.get("outcome", ""), "replay without a window: the outcome says the time limit was reached")

        # ---- typed refusals ----
        other_bios = tmp / "other-bios.bin"
        other_bios.write_bytes(bios.read_bytes()[:-1] + b"\xff")
        code, out, _, _ = launch(tmp, ["--bios", other_bios, "--cue", cue, "--program", viewer], name="lib3")
        got = lines(out)
        check(code == 5 and got.get("program", "").startswith("refused program_bios_mismatch") and got.get("state") == "No program yet (can be built)" and got.get("build") == "unsupported_build",
              "refusal: a program built for another BIOS is program_bios_mismatch, and the automatic build is the typed unsupported state")
        moved = tmp / "disc2"
        shutil.copytree(disc, moved)
        victim = [p for p in moved.iterdir() if p.suffix != ".cue"][0]
        victim.rename(victim.with_name("renamed" + victim.suffix))
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", moved / "disc.cue", "--program", viewer], name="lib4")
        check(code == 5 and lines(out).get("program", "").startswith("refused disc_file_missing"), "refusal: a disc file the program names is missing beside the CUE")
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--program", headless], name="lib5")
        got = lines(out)
        check(code == 5 and got.get("program", "").startswith("refused program_headless_only"), "refusal: the headless build of the same program is not playable in the viewer")
        old = tmp / "old-program"
        old.write_text("#!/bin/sh\nexit 2\n")
        old.chmod(0o755)
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--program", old], name="lib6")
        check(code == 5 and lines(out).get("program", "").startswith("refused program_unverifiable"), "refusal: a program that cannot state itself (an older build) is unverifiable, never trusted")
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue], name="lib7")
        got = lines(out)
        check(code == 0 and got.get("program") == "none" and got.get("state") == "No program yet (can be built)" and got.get("build") == "unsupported_build" and "run" not in got,
              "no program: the entry is added, nothing is run, and the automatic build is the typed unsupported state")
        code, out, _, _ = launch(tmp, ["--bios", tmp / "absent.bin", "--cue", cue, "--program", viewer], name="lib8")
        check(code == 3 and "refusal=bios_missing" in out, "refusal: a missing BIOS file refuses the whole add")

        # ---- a program that changed after it was verified is stale and is not started ----
        mutable = tmp / "mutable-program"
        shutil.copy(viewer, mutable)
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--program", mutable, "--windowless"], {"SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys)}, "lib11")
        check(code == 0 and lines(out).get("program") == "verified", "a copy of the program is verified and run")
        with open(mutable, "ab") as f:
            f.write(b"\0")
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--windowless"], {"SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys)}, "lib11")
        got = lines(out)
        check(code == 5 and got.get("state") == "Stale program" and got.get("refusal") == "program_changed" and "run" not in got,
              "stale: the program changed after it was verified - it is not started (program_changed)")

        # ---- a typed execution stop, with the program double ----
        double = tmp / "double"
        shutil.copy(FAKE, double)
        statement = {"describe": 1, "runtime_abi": 1, "profile": "bios_image", "viewer": True, "program_identity": "7" * 64, "disc_identity": "8" * 64,
                     "bios": {"size": bios.stat().st_size, "sha256": hashlib.sha256(bios.read_bytes()).hexdigest()}, "disc_files": []}
        for f in sorted(p for p in disc.iterdir() if p.suffix != ".cue"):
            statement["disc_files"].append({"name": f.name, "size": f.stat().st_size, "sha256": hashlib.sha256(f.read_bytes()).hexdigest()})
        pathlib.Path(str(double) + ".describe").write_text(json.dumps(statement) + "\n")
        stop_report = tmp / "stop.json"
        stop_report.write_text(json.dumps({"result": "stopped", "stop": {"class": "entry_not_compiled", "cpu": 0, "pc": 1}, "input": {"events": 0}, "live": {"outcome": "machine_stop", "frames": 957, "presented": 956}}))
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--program", double], {"FAKE_SCD_EXIT": "10", "FAKE_SCD_REPORT": str(stop_report)}, "lib9")
        got = lines(out)
        check(code == 0 and got.get("stop") == "entry_not_compiled" and "Typed execution stop: entry_not_compiled" in out and got.get("run", "").startswith("exited code=10"),
              "typed stop: the class of the program's stop is reported (entry_not_compiled), exit 10 is a stop, not a crash")
        code, out, _, _ = launch(tmp, ["--bios", bios, "--cue", cue, "--program", double], {"FAKE_SCD_EXIT": "21"}, "lib10")
        check(code == 4 and "BIOS image does not match" in out, "typed refusal exit 21 of the program: reported as the BIOS refusal, a failure status for the launcher")

        # ---- SEG-078-T003 (ADR 0205): BIOS + disc -> automatic build (extent discovery) -> verified viewer program -> run in the SDL3 viewer ----
        # The loader fixture's modules reach the sub CPU only through the CD data path, so the build must DISCOVER where they came from. The launcher is
        # given nothing but the two files: no program, no extent, no recipe.
        package = common.stage_launcher_package(tmp / "package", SEGARECOMP, CC, os.environ.get("SDL3_PREFIX", "/usr"))
        loader = tmp / "loader"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_loader_fixture.py"), "build", "--case", "overlay", "--out", str(loader)], check=True, capture_output=True)
        env = {"SEGARECOMP_HOME": str(package), "SEGARECOMP_CACHE_DIR": str(tmp / "cache"), "SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys), "SEGARECOMP_SCD_BUILD_ARGS": "--budget 3000000"}
        code, out, err, library = launch(tmp, ["--bios", loader / "bios.bin", "--cue", loader / "disc" / "disc.cue", "--build"], env, "lib-build")
        got = lines(out)
        check(code == 0 and got.get("build") == "ok" and "\nprogram=verified\n" in out and got.get("program") == "none" and got.get("state") == "Ready to play",
              "automatic build: BIOS + disc -> built, verified and Ready to play with no program, extent or recipe given (%s)" % out.replace("\n", " | ")[:400])
        check("No unexplained code region" in got.get("build_summary", "") and got.get("run", "").startswith("exited code="), "automatic build: the build reports full coverage and the viewer ran the built program (%s)" % got.get("run"))
        entry_dir = next((library / "sega-cd").glob("*"))
        status = json.loads((entry_dir / "build" / "status.json").read_text())
        check(status["status"] == "ok" and len(status["extents"]) == 2 and status["frontier"] is None and status["viewer"] is True and not (entry_dir / "build.partial").exists(),
              "automatic build: the product recorded two discovered disc extents, no unexplained frontier, a viewer variant, and left no partial folder")
        text = (library / "library.json").read_text()
        check(str(entry_dir / "build") in text and "SEGA" not in text, "automatic build: the library stores only the reference to the built program")
        # an unsupported installation is a typed refusal, not a crash
        code, out, _, _ = launch(tmp, ["--bios", loader / "bios.bin", "--cue", loader / "disc" / "disc.cue", "--build"], {"SEGARECOMP_HOME": str(tmp / "no-home")}, "lib-nobuild")
        check(code == 5 and lines(out).get("build") == "unsupported_build", "automatic build: an installation without the Sega CD runtime refuses with the typed unsupported_build")
        # a disc whose code is not on the disc builds, stops honestly, and the program says so
        gen = tmp / "generated"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_loader_fixture.py"), "build", "--case", "generated", "--out", str(gen)], check=True, capture_output=True)
        code, out, _, library2 = launch(tmp, ["--bios", gen / "bios.bin", "--cue", gen / "disc" / "disc.cue", "--build"], env, "lib-build2")
        got = lines(out)
        check(code == 0 and got.get("build") == "ok" and "stops at the first code it cannot" in got.get("build_summary", "") and got.get("stop") == "entry_not_compiled",
              "automatic build: generated code is never guessed - the build says where it stops and the program ends with the typed stop (%s)" % got.get("build_summary", "")[:200])
        # ---- SEG-097-T003 (ADR 0208): the EXPERIMENTAL Optimized choice. Off by default (the build above is Compatibility); chosen explicitly it is the product's own
        # option, the summary says it is experimental, status.json records the effective policy, and the program stops only at a typed uncompiled entry. ----
        code, out, err, library3 = launch(tmp, ["--bios", loader / "bios.bin", "--cue", loader / "disc" / "disc.cue", "--build", "--aot-policy", "optimized"], env, "lib-build-exp")
        got = lines(out)
        status = json.loads(next((library3 / "sega-cd").glob("*")).joinpath("build", "status.json").read_text())
        check(code == 0 and got.get("build") == "ok" and "experimental_optimized" in got.get("build_policy", "") and "Experimental Optimized" in got.get("build_summary", ""),
              "experimental build: the summary says it is the experimental policy (%s)" % got.get("build_policy"))
        check(status["aot_policy"]["requested"] == "optimized" and status["aot_policy"]["effective"] == "selective" and not status["aot_policy"]["fallback"] and
              status["aot_policy"]["m3_admitted_entries"] <= status["aot_policy"]["m3_broad_entries"] and status["aot_policy"]["m3_images"] >= 1,
              "experimental build: status.json records the product's effective policy (game modules: %s of %s entries)" % (status["aot_policy"]["m3_admitted_entries"], status["aot_policy"]["m3_broad_entries"]))
        check(got.get("stop") in (None, "entry_not_compiled", "image_entry_not_compiled"), "experimental build: the program ends normally or at a typed uncompiled entry (%s)" % got.get("stop"))
        library_text = (library3 / "library.json").read_text()
        check('"experimental_m3": true' in library_text and '"program_experimental": true' in library_text, "experimental build: the library records the choice and the program's policy")
        check('experimental' not in (library / "library.json").read_text(), "the default (Compatibility) build leaves no experimental member in the library record")

        # ---- SEG-103-T007: File-first (structural) through the launcher, end to end. A project-authored BIOS + disc (ISO9660 volume) whose game loads module C
        # only after START on pad 1 (a controller transition the no-input build run never takes; the module's load address comes from a register no static
        # analysis can know). The SAME input script runs under the legacy Compatibility build and under the launcher-built file-first program. ----
        pad = tmp / "padfx"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_unvisited_fixture.py"), "build", "--out", str(pad), "--case", "unknown_lba", "--iso", "--pad", "3"], check=True, capture_output=True)
        start = tmp / "start.script"
        start.write_text("segarecomp-input-script 1\n%d 1 press START\n%d 1 release START\n%d 1 press A\n%d 1 release A\n" %
                         (FIRST_ONSET + 8 * FRAME, FIRST_ONSET + 14 * FRAME, FIRST_ONSET + 300 * FRAME, FIRST_ONSET + 302 * FRAME))
        build_env = {k: v for k, v in env.items() if k != "SEGARECOMP_VIEWER_KEY_SCRIPT"}   # the replay is driven by the script, not by the earlier tests' key script
        pargs = ["--bios", pad / "bios.bin", "--cue", pad / "disc" / "disc.cue"]

        def result_words(report):
            block = bytes.fromhex(report.get("result_block", "")).ljust(16, b"\0")
            return [int.from_bytes(block[2 * i:2 * i + 2], "big") for i in range(8)]

        code, out, err, lib_legacy = launch(tmp, [*pargs, "--build", "--aot-policy", "compatibility", "--replay", start, "--windowless"], build_env, "lib-ff-legacy")
        legacy = lines(out)
        legacy_report = json.loads(next((lib_legacy / "sega-cd").glob("*/last-report.json")).read_text())
        check(code == 0 and legacy.get("build") == "ok" and legacy.get("build_mode_requested") == "compatibility" and legacy.get("build_mode_effective") == "compatibility" and "file_first_inventory" not in legacy,
              "T007 legacy: an explicit Compatibility builds the legacy program and reports requested = effective = compatibility, no file-first inventory (%s)" % out.replace("\n", " | ")[:300])
        check(legacy.get("stop") == "entry_not_compiled" and result_words(legacy_report)[:3] == [0, 0, 0],
              "T007 legacy: the same START script stops the legacy program at an uncompiled entry; nothing ran the module and no authority was guessed (%s)" % legacy.get("stop"))

        code, out, err, lib_ff = launch(tmp, [*pargs, "--build", "--file-first", "structural", "--replay", start, "--windowless"], build_env, "lib-ff")
        ff = lines(out)
        ff_report = json.loads(next((lib_ff / "sega-cd").glob("*/last-report.json")).read_text())
        ff_status = json.loads(next((lib_ff / "sega-cd").glob("*")).joinpath("build", "status.json").read_text())
        check(code == 0 and ff.get("build") == "ok" and ff.get("build_mode_requested") == "file_first" and ff.get("build_mode_effective") == "file_first" and ff.get("file_first_inventory", "").startswith("complete"),
              "T007 file-first: --file-first structural reaches the product; requested and effective mode, and the product's inventory status, are reported (%s)" % out.replace("\n", " | ")[:400])
        check(ff_status["file_first"] and ff_status["file_first"]["policy"].startswith("file_first.v2:structural:") and ff_status["aot_policy"]["requested"] == "compatibility" and ff_status["aot_policy"]["effective"] == "broad",
              "T007 file-first: status.json carries file_first while its aot_policy stays Compatibility (the two are independent members)")
        check(ff.get("stop") in (None, "") and ff_report["result"] != "stopped" and result_words(ff_report)[2] == 2 and result_words(ff_report)[5] == 0xCCCC,
              "T007 file-first: the same START script runs the module the legacy build could not compile, at both bases the loader chose (result words %s)" % result_words(ff_report))
        dyn = ff_report["dynamic"]
        check(dyn["binds"] == 3 and len({b["image"] for b in dyn["bindings"]}) == 2 and dyn["refusals"] == {} and dyn["retired"] > 0 and dyn["last_refusal"] == "none",
              "T007 file-first: execution used verified dynamic binding of precompiled bodies (the boot-area image once, ADR 0367, and the module at two bases; no refusal)")
        lib_text = (lib_ff / "library.json").read_text()
        check('"file_first": true' in lib_text and '"program_built_mode": "file_first"' in lib_text and '"program_file_first_inventory": "complete"' in lib_text and "experimental_m3" not in lib_text,
              "T007 file-first: the library stores the selection and the built mode (file_first, inventory complete)")
        legacy_text = (lib_legacy / "library.json").read_text()
        check('"program_built_mode": "compatibility"' in legacy_text and '"compatibility_chosen": true' in legacy_text and '"file_first"' not in legacy_text,
              "T007 legacy: the library stores the built mode compatibility, the explicit choice and no file-first member")
        # ADR 0363: without an option the game is built File-first; no choice is recorded
        code, out, err, lib_default = launch(tmp, [*pargs, "--build"], build_env, "lib-ff-default")
        default_text = (lib_default / "library.json").read_text()
        check(code == 0 and lines(out).get("build_mode_requested") == "file_first" and lines(out).get("build_mode_effective") == "file_first" and '"program_built_mode": "file_first"' in default_text
              and '"file_first": true' not in default_text and "compatibility_chosen" not in default_text, "default: an unchosen Sega CD game is built File-first (%s)" % out.replace("\n", " | ")[:300])
        code, out, err, _ = launch(tmp, [*pargs, "--build"], build_env, "lib-ff-legacy")
        check(code == 0 and lines(out).get("build_mode_requested") in (None, "compatibility"), "default: the saved explicit Compatibility is kept by a later build (%s)" % out.replace("\n", " | ")[:300])
        prog = next((lib_ff / "sega-cd").glob("*/build/program-viewer"))
        recorded = json.loads((lib_ff / "library.json").read_text())["games"][0]["sega_cd"]["program"]["sha256"]
        check(hashlib.sha256(prog.read_bytes()).hexdigest() == recorded, "T007 file-first: after the replay the stored program is byte-identical to the one verified at attach (nothing is compiled or rewritten at run time)")

        # exclusivity and usage
        code, out, err, _ = launch(tmp, [*pargs, "--build", "--file-first", "structural", "--aot-policy", "optimized"], build_env, "lib-ff-excl")
        check(code == 2 and "exclusive" in err, "T007 headless: --file-first with --aot-policy optimized is refused as usage (the product CLI refuses the same pair)")
        code, out, err, _ = launch(tmp, [*pargs, "--file-first", "structural"], build_env, "lib-ff-nobuild")
        check(code == 2, "T007 headless: --file-first without --build is a usage error")

        # inventory failure: a disc without an ISO9660 volume cannot be inventoried; typed failure, no silent fallback, nothing attached
        noiso = tmp / "noisofx"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_bios_unvisited_fixture.py"), "build", "--out", str(noiso), "--case", "unknown_lba", "--pad", "3"], check=True, capture_output=True)
        code, out, err, lib_noiso = launch(tmp, ["--bios", noiso / "bios.bin", "--cue", noiso / "disc" / "disc.cue", "--build", "--file-first", "structural"], build_env, "lib-ff-noiso")
        bad = lines(out)
        entry = json.loads((lib_noiso / "library.json").read_text())["games"][0]["sega_cd"]
        check(code == 7 and bad.get("build") == "failed" and "File-first build failed" in bad.get("message", "") and "ISO9660" in bad.get("message", "") and "Compatibility" in bad.get("message", "") and not entry["program"].get("path"),
              "T007 inventory failure: an actionable file-first failure that names the cause and offers Compatibility; no program was substituted or attached (%s)" % bad.get("message", "")[:200])
        code, out, err, lib_noiso2 = launch(tmp, ["--bios", noiso / "bios.bin", "--cue", noiso / "disc" / "disc.cue", "--build"], build_env, "lib-ff-noiso2")
        check(code == 0 and lines(out).get("build") == "ok" and lines(out).get("build_mode_effective") == "compatibility" and lines(out).get("file_first_inventory") == "unavailable"
              and '"program_file_first_inventory": "unavailable"' in (lib_noiso2 / "library.json").read_text(), "default on a disc without ISO9660: built as Compatibility, and it says so (%s)" % out.replace("\n", " | ")[:300])

        # ---- SEG-154-T010 (ADR 0366): no BIOS file at all. A project-authored disc written against the documented firmware ABI is added, built with the native firmware, verified and
        # played in the SDL3 viewer. ----
        nodisc = tmp / "native" / "disc"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_native_firmware_fixture.py"), "build", "--case", "boot", "--out", str(nodisc)], check=True, capture_output=True)
        native = ["--firmware", "native", "--cue", nodisc / "disc.cue"]
        code, out, err, lib_native = launch(tmp, [*native, "--build"], env, "lib-native")
        got = lines(out)
        check(code == 0 and got.get("build") == "ok" and "\nprogram=verified\n" in out and got.get("state") == "Ready to play" and got.get("run", "").startswith("exited code=0") and got.get("outcome") == "Closed.",
              "native firmware: the disc alone is built, verified, opened in the viewer and closed (%s)" % (out + err).replace("\n", " | ")[:500])
        entry = json.loads((lib_native / "library.json").read_text())["games"][0]
        check(got.get("build_outcome") == "executable_qualified" and entry["sega_cd"].get("program_outcome") == "executable_qualified" and "program_stop" not in entry["sega_cd"],
              "native firmware: the build's outcome is reported and recorded with the program (%s)" % got.get("build_outcome"))
        digest = hashlib.sha256((nodisc / "disc.cue").read_bytes()).hexdigest()
        check(entry["sega_cd"].get("firmware") == "native" and not [k for k in entry["sega_cd"] if k.startswith("bios")]
              and entry["sha256"] == hashlib.sha256(("segarecomp-sega-cd-entry-1\nfirmware native\ncue %s\n" % digest).encode()).hexdigest(), "native firmware: the library entry has its documented identity and no BIOS field")
        native_dir = next((lib_native / "sega-cd").glob("*"))
        native_report = json.loads((native_dir / "last-report.json").read_text())
        native_status = json.loads((native_dir / "build" / "status.json").read_text())
        check(native_status["firmware"]["kind"] == "native" and native_status["bios_sha256"] is None and native_report["firmware"]["fault"] is None and all(n > 0 for n in native_report["firmware"]["steps"]),
              "native firmware: both processors ran native firmware steps without a fault")
        native_program = native_dir / "build" / "program-viewer"
        code, out, err, _ = launch(tmp, ["--bios", bios, "--cue", nodisc / "disc.cue", "--program", native_program], name="lib-native-mixed")
        check(code == 5 and lines(out).get("program", "").startswith("refused program_bios_mismatch"), "native firmware: its program is refused for a game with a BIOS")
        code, out, err, _ = launch(tmp, ["--firmware", "native", "--cue", cue, "--program", viewer], name="lib-native-mixed2")
        check(code == 5 and lines(out).get("program", "").startswith("refused program_bios_mismatch"), "native firmware: a program built with a BIOS is refused for a game without one")
        code, out, err, _ = launch(tmp, [*native, "--bios", bios], name="lib-native-both")
        check(code == 2 and "exclusive" in err, "native firmware: --bios and --firmware native are a usage error")
        japan = tmp / "native" / "japan"
        shutil.copytree(nodisc, japan)
        track = bytearray((japan / "track01.bin").read_bytes())
        track[0x1F0:0x1F3] = b"J  "
        (japan / "track01.bin").write_bytes(track)
        code, out, err, lib_japan = launch(tmp, ["--firmware", "native", "--cue", japan / "disc.cue", "--build"], env, "lib-native-japan")
        check(code != 3 and "refusal=firmware_region_" not in out and "entry=sega-cd:" in out, "native firmware: a Japanese disc is accepted (ADR 0371) (%s)" % (out + err).replace("\n", " | ")[:300])
        track[0x1F0:0x1F3] = b"   "
        (japan / "track01.bin").write_bytes(track)
        code, out, err, lib_none = launch(tmp, ["--firmware", "native", "--cue", japan / "disc.cue", "--build"], env, "lib-native-noregion")
        check(code == 3 and "refusal=firmware_region_unrecognized" in out and not (lib_none / "library.json").exists(), "native firmware: a disc that names no region is refused, never assumed to be a US disc")

        # ---- moving in-game saves between the BIOS version and the native version of one disc, both ways, with real programs on the native side ----
        def saves_of(library, native_entry):
            for game in json.loads((library / "library.json").read_text())["games"]:
                if (game["sega_cd"].get("firmware") == "native") == native_entry:
                    return library / "sega-cd" / game["sha256"][:16] / "backup-ram.bin"
            return None

        def result_line(text):
            found = [l for l in text.splitlines() if l.startswith("saves=")]
            return found[0] if len(found) == 1 else ""

        # native -> BIOS: the game itself formats, writes, deletes and overwrites files through the firmware; the BIOS version then holds them
        close = tmp / "close.txt"   # the window is closed long after the fixture's firmware calls have ended
        close.write_text("600 quit x\n")
        env = {**env, "SEGARECOMP_SCD_BUILD_ARGS": "--budget " + native_common.BUDGET, "SEGARECOMP_VIEWER_KEY_SCRIPT": str(close)}
        writer = tmp / "saves-writer"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_native_firmware_fixture.py"), "build", "--case", "bram", "--out", str(writer)], check=True, capture_output=True)
        with_bios, without = ["--bios", bios, "--cue", writer / "disc.cue"], ["--firmware", "native", "--cue", writer / "disc.cue"]
        code, out, err, lib_saves = launch(tmp, [*without, "--build"], env, "lib-saves")
        check(code == 0 and lines(out).get("save") == "stored", "saves: the native program ran and its save was stored (%s)" % (out + err).replace("\n", " | ")[:400])
        written = saves_of(lib_saves, True).read_bytes()
        files = [e[0] for e in native_common.BramModel(written).entries()]
        check(files == ["SAVE_PROT__", "SAVE_THIRD_"], "saves: the independent format model reads the files the game wrote (%s)" % files)
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "native"], env, "lib-saves")
        check(code == 0 and result_line(out).startswith("saves=imported reason=imported files=2 from=sega-cd:") and "kept=" not in out and "run=" not in out, "saves: native -> BIOS, into a game without a save (%s)" % out.replace("\n", " | "))
        check(saves_of(lib_saves, False).read_bytes() == written and saves_of(lib_saves, True).read_bytes() == written, "saves: the BIOS version holds the same 8 KiB, the source is unchanged")
        # ADR 0372: the backup RAM cartridge moves with the saves: never over another one without --replace-saves, which keeps it
        theirs_cart, ours_cart = saves_of(lib_saves, True).with_name("ram-cartridge.bin"), saves_of(lib_saves, False).with_name("ram-cartridge.bin")
        theirs_cart.write_bytes(b"\x11" * 0x8000)
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "native"], env, "lib-saves")
        check(code == 0 and "cartridge=imported reason=imported" in out and ours_cart.read_bytes() == b"\x11" * 0x8000, "cartridge: copied into a game without one (%s)" % out.replace("\n", " | "))
        ours_cart.write_bytes(b"\x22" * 0x8000)
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "native"], env, "lib-saves")
        check(code == 5 and "cartridge=refused reason=needs_replace" in out and ours_cart.read_bytes() == b"\x22" * 0x8000, "cartridge: another one is not replaced without a word (%s)" % out.replace("\n", " | "))
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "native", "--replace-saves"], env, "lib-saves")
        check(code == 0 and "kept=ram-cartridge.kept-1.bin" in out and ours_cart.read_bytes() == b"\x11" * 0x8000 and ours_cart.with_name("ram-cartridge.kept-1.bin").read_bytes() == b"\x22" * 0x8000 and
              theirs_cart.read_bytes() == b"\x11" * 0x8000, "cartridge: --replace-saves keeps the previous one and replaces it")
        theirs_cart.unlink()
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "native"], env, "lib-saves")
        check(code == 0 and result_line(out).startswith("saves=unchanged reason=identical"), "saves: identical media: nothing to do")
        code, out, err, _ = launch(tmp, [*with_bios, "--import-saves-from", "bios"], env, "lib-saves")
        check(code == 5 and result_line(out) == "saves=refused reason=no_such_version", "saves: no other BIOS version of this disc")

        # BIOS -> native: the save a BIOS-run game left (written by the independent model); the native program then reads both files
        reader = tmp / "saves-reader"
        made = subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_native_firmware_fixture.py"), "build", "--case", "bram_import", "--out", str(reader)], check=True, capture_output=True, text=True)
        facts = json.loads(made.stdout)["bram"]
        with_bios, without = ["--bios", bios, "--cue", reader / "disc.cue"], ["--firmware", "native", "--cue", reader / "disc.cue"]
        launch(tmp, with_bios, env, "lib-saves2")
        code, out, err, lib_saves2 = launch(tmp, [*without, "--build"], env, "lib-saves2")
        check(code == 0 and lines(out).get("save") == "stored", "saves: the native version is built and has its own, empty save (%s)" % (out + err).replace("\n", " | ")[:400])
        model = native_common.BramModel(native_common.backup_ram_tool.formatted_empty())
        for name, mode, payload in facts["import"]:
            model.append(name, mode, bytes.fromhex(payload))
        theirs, ours = saves_of(lib_saves2, False), saves_of(lib_saves2, True)
        theirs.parent.mkdir(parents=True, exist_ok=True)
        theirs.write_bytes(model.b)
        code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios"], env, "lib-saves2")
        check(code == 0 and result_line(out).startswith("saves=imported") and ours.read_bytes() == bytes(model.b), "saves: BIOS -> native, over an empty backup RAM (%s)" % out.replace("\n", " | "))
        code, out, err, _ = launch(tmp, without, env, "lib-saves2")
        check(code == 0 and lines(out).get("save") == "stored" and ours.read_bytes() == bytes(model.b), "saves: the native version runs with the imported saves and keeps them")
        dump = tmp / "saves-dump"
        dump.mkdir()
        subprocess.run([str(ours.parent / "build" / "program"), "--disc-dir", str(reader), "--backup-ram", str(ours), "--instruction-budget", "50000000", "--dump-dir", str(dump)], check=False, capture_output=True, timeout=300)
        prg = (dump / "prg_ram.bin").read_bytes()
        want = [bytes.fromhex(payload) for _, _, payload in facts["import"]]
        check(all(prg[at:at + len(data)] == data for at, data in zip(facts["rbuf"], want)), "saves: the same program, headless, read both imported files: their data is in its memory")
        # a native version with saves of its own is replaced only on request, and kept
        changed = native_common.BramModel(bytes(model.b))
        changed.append("LATER_SAVE_", 0, bytes(64))
        theirs.write_bytes(changed.b)
        code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios"], env, "lib-saves2")
        check(code == 5 and result_line(out).startswith("saves=refused reason=needs_replace files=3") and ours.read_bytes() == bytes(model.b), "saves: existing saves are not replaced without --replace-saves")
        for number in (1, 2):
            held = ours.read_bytes()
            code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios", "--replace-saves"], env, "lib-saves2")
            check(code == 0 and result_line(out).endswith("kept=backup-ram.kept-%d.bin" % number) and (ours.parent / ("backup-ram.kept-%d.bin" % number)).read_bytes() == held and ours.read_bytes() == bytes(changed.b),
                  "saves: --replace-saves keeps the previous saves as copy %d and replaces them" % number)
            changed.append("SAVE_NO_%d__" % number, 0, bytes(64))
            theirs.write_bytes(changed.b)
        changed.put_counters(changed.counter(0x10) + 3, changed.counter(0x18))
        theirs.write_bytes(changed.b)
        held = ours.read_bytes()
        code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios", "--replace-saves"], env, "lib-saves2")
        check(code == 5 and result_line(out).startswith("saves=refused reason=source_inconsistent") and ours.read_bytes() == held and theirs.read_bytes() == bytes(changed.b), "saves: a source whose counters contradict its directory is never imported")
        theirs.write_bytes(model.b)
        location = tmp / "profile" / "data-location.json"   # another Segarecomp is open on the same data location (this test's own process stands in for it)
        (location.parent / (location.name + ".instances")).mkdir(parents=True)
        marker = location.parent / (location.name + ".instances") / str(os.getpid())
        marker.write_text("segarecomp-instance 1\n")
        shared = {"SEGARECOMP_DATA_BOOTSTRAP": str(location), "SEGARECOMP_HOME": str(package)}
        code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios", "--replace-saves"], shared, "lib-saves2")
        check(code == 5 and result_line(out) == "saves=refused reason=other_instance_running" and ours.read_bytes() == held, "saves: refused while another Segarecomp is open")
        marker.unlink()
        code, out, err, _ = launch(tmp, [*without, "--import-saves-from", "bios", "--replace-saves"], shared, "lib-saves2")
        check(code == 0 and result_line(out).startswith("saves=imported") and ours.read_bytes() == bytes(model.b), "saves: and copied once it is closed")
        for extra in (["--replace-saves"], ["--import-saves-from", "bios", "--build"], ["--import-saves-from", "other"]):
            code, out, err, _ = launch(tmp, [*without, *extra], env, "lib-saves2")
            check(code == 2, "saves: usage error: %s" % " ".join(extra))
    print("%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
