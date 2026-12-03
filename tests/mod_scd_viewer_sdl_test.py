#!/usr/bin/env python3
"""SEG-148-T006/T007/T012 (ADR 0329): a Sega CD program with a runtime mod in the REAL SDL3 viewer process (dummy video and audio drivers). One bounded smoke test over the viewer's existing automation
seams, exactly as tests/sega_cd_viewer_states_test.py uses them: scripted keys (SEGARECOMP_VIEWER_KEY_SCRIPT) are real queued SDL key events, and SEGARECOMP_VIEWER_STATE_REPORT gives the canonical
state digest, which includes the mod's MODSTATE section.

The gameplay example (project-authored disc and test BIOS) is built by `mod disc-build --viewer 1` with the Luau VM linked into the SDL3 viewer. While the keyboard's C is held only the mod can move
the player (it shows the game Right instead of C and writes speed 3: 6 per frame with the edited step 2). Proved: the viewer variant compiles and links; the mod runs in it; F5 in one process and F8 in
another continue exactly like the uninterrupted run, mod state included; the rewind ring restores an earlier moment deterministically and cancelling changes nothing; and a guest-affecting mod without
`state.mod` offers no save state and no rewind capture in that viewer, while the game and the mod keep running.

Skipped (exit 0, "SKIP") without SDL3 or off Linux. CI runs it on Linux in the SDL3 job and fails if it skips: it looks for the line "mod_scd_viewer_sdl_test: SDL3 viewer section ran".
usage: mod_scd_viewer_sdl_test.py <segarecomp> <c-compiler> <source-root>"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_bios_build as build_driver  # noqa: E402  (find_sdl3: the one SDL3 discovery rule)

EXAMPLE = ROOT / "platforms/sega-cd/sdk/examples/gameplay"
BUDGET = "400000000"
failures = []


def check(ok, label):
    print("%-5s %s" % ("ok" if ok else "FAIL", label))
    if not ok:
        failures.append(label)


def sdl_arguments(found):
    """find_sdl3()'s (compile flags, link flags) as the product build's options: one include folder, one library folder, every other link flag as --link-arg."""
    compile_flags, link_flags = found

    def split(flags, prefix):
        folder, rest, i = None, [], 0
        while i < len(flags):
            flag = flags[i]
            if flag == prefix:
                flag, i = prefix + flags[i + 1], i + 1
            if flag.startswith(prefix) and folder is None:
                folder = flag[len(prefix):]
            else:
                rest.append(flag)
            i += 1
        return folder, rest

    include, defines = split(compile_flags, "-I")
    library, others = split(link_flags, "-L")
    out = ["--sdl3-include", include, "--sdl3-lib", library]
    for flag in defines:
        out += ["--cc-arg", flag]
    for flag in others:   # the product adds -L, -lSDL3 and a static SDL3's private libraries (its pkg-config file) to the viewer link itself; --link-arg also
        # reaches the headless link, which has no -L, so no library (-l) flag is forwarded: a static SDL3 whose package file names fribidi made the vanilla
        # (headless) disc link fail with "cannot find -lfribidi". Only non-library flags (for example an rpath) are forwarded.
        if not flag.startswith("-l"):
            out += ["--link-arg", flag]
    return out


def keys(*events):
    """(poll, "down"|"up"|"tap"|"quit"|"rewind_yes"|"rewind_no", key) -> the viewer's key script."""
    out = []
    for poll, action, *key in events:
        if action in ("quit", "rewind_yes", "rewind_no"):
            out.append("%d %s x" % (poll, action))
        elif action == "tap":
            out += ["%d down %s" % (poll, key[0]), "%d up %s" % (poll, key[0])]
        else:
            out.append("%d %s %s" % (poll, action, key[0]))
    return "\n".join(out) + "\n"


def main():
    found = build_driver.find_sdl3() if sys.platform == "linux" else None
    if found is None:
        print("SKIP: mod_scd_viewer_sdl_test needs Linux and SDL3 (SDL3_PREFIX); the SDL3 CI job on Linux runs it")
        return 77
    with tempfile.TemporaryDirectory(prefix="scd-mod-viewer-") as tmp:
        tmp = pathlib.Path(tmp)
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_game", "--out", str(tmp / "fx")], check=True, capture_output=True, text=True)
        cue, bios = tmp / "fx/disc/disc.cue", tmp / "fx/bios.bin"

        def disc_build(name, project):
            out = tmp / name
            argv = [SEGARECOMP, "mod", "disc-build", str(project), "--cue", str(cue), "--bios", str(bios), "--out", str(out), "--runtime-dir", str(ROOT), "--cc", CC, "--budget", "3000000", "--optimize", "0",
                    "--cache-dir", str(tmp / "objects"), "--viewer", "1", *sdl_arguments(found)]
            p = subprocess.run(argv, capture_output=True, text=True, timeout=1500)
            ok = p.returncode == 0 and (out / "modded/program-viewer").is_file()
            logs = "" if ok else "".join((out / n).read_text()[-1500:] for n in ("vanilla.log", "modded.log") if (out / n).exists())
            check(ok, f"{name}: the SDL3 viewer with the runtime mod compiles and links" + ("" if ok else f": {p.stdout[-300:]} {logs}"))
            return out if ok else None

        built = disc_build("with-state", EXAMPLE)
        if built is None:
            return 1
        work = tmp / "run"
        work.mkdir()

        def session(build, script, save=None, env_extra=None, tag="s"):
            script_file, report = work / (tag + ".keys"), work / (tag + ".json")
            script_file.write_text(script)
            report.unlink(missing_ok=True)
            env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SEGARECOMP_VIEWER_UNTHROTTLED="1", SEGARECOMP_VIEWER_NO_STOP_SCREEN="1",
                       SEGARECOMP_VIEWER_SETTINGS=str(work / (tag + "-settings.cfg")), SEGARECOMP_VIEWER_KEY_SCRIPT=str(script_file), SEGARECOMP_VIEWER_STATE_REPORT=str(report))
            for name in ("SEGARECOMP_SAVE_DIR", "SEGARECOMP_REWIND", "SEGARECOMP_REWIND_INTERVAL_MS"):
                env.pop(name, None)
            if save is not None:
                env["SEGARECOMP_SAVE_DIR"] = str(save)
            env.update(env_extra or {})
            r = subprocess.run([str(build / "modded/program-viewer"), "--disc-dir", str(build / "disc"), "--bios", str(bios), "--instruction-budget", BUDGET, "--mod-ram", "0xc100:10"],
                               capture_output=True, text=True, timeout=300, env=env)   # bounded: instruction budget, scripted quit and timeout
            lines = {}
            for line in r.stderr.splitlines():
                key, _, rest = line.partition(" ")
                if key in ("VIEWER_STATE", "MOD_SUMMARY", "MOD_LOADED", "VIEWER_REWIND_STATS"):
                    lines.setdefault(key, []).append(json.loads(rest))
            return {"rc": r.returncode, "report": json.loads(report.read_text()) if report.exists() else None, "events": lines.get("VIEWER_STATE", []), "mod": (lines.get("MOD_SUMMARY") or [None])[-1],
                    "loaded": bool(lines.get("MOD_LOADED")), "rewind": (lines.get("VIEWER_REWIND_STATS") or [{}])[-1], "stderr": r.stderr[-600:]}

        def positions(result):
            return [int(f[4:8], 16) for f in result["mod"]["ram_frames"] if f]

        # ---- the mod runs in the viewer: C held at polls 40..79 and again 95..104 ----
        play = [(40, "down", "C"), (80, "up", "C")]
        later = [(95, "down", "C"), (105, "up", "C")]
        plain = session(built, keys(*play, *later, (120, "quit")), tag="plain")
        ok = plain["rc"] == 0 and plain["loaded"] and plain["mod"] is not None and plain["report"] is not None
        check(ok, "the viewer runs with the mod attached" + ("" if ok else f": rc={plain['rc']} {plain['stderr']}"))
        if not ok:
            return 1
        steps = sorted(set(b - a for a, b in zip(positions(plain), positions(plain)[1:])))
        check(not plain["mod"]["faulted"] and steps == [0, 6] and positions(plain)[-1] >= 6 * 40 and plain["mod"]["committed_writes"] >= 40,
              f"the mod's effect is in the game: the player moves 6 per boosted frame only (steps {steps}, position {positions(plain)[-1]}, writes {plain['mod']['committed_writes']})")
        check(len(plain["report"]["canonical_sha256"]) == 64, "a canonical state with the mod can be captured")
        again = session(built, keys(*play, *later, (120, "quit")), tag="plain2")
        check(again["report"] == plain["report"] and again["mod"]["write_digest"] == plain["mod"]["write_digest"], "the modded viewer run is deterministic")

        # ---- F5 in one process, F8 in a fresh one; the mod keeps playing identically afterwards ----
        save = tmp / "save"
        saved = session(built, keys(*play, (90, "tap", "F5"), *later, (120, "quit")), save, tag="save")
        check(saved["report"] == plain["report"] and [e["status"] for e in saved["events"] if e["event"] == "save"] == ["ok"] and (save / "states/quick.sgstate").is_file(),
              f"F5 saves without perturbing the run: {saved['events']}")
        loaded = session(built, keys((5, "tap", "F8"), (10, "down", "C"), (20, "up", "C"), (35, "quit")), save, tag="load")
        check([e["status"] for e in loaded["events"] if e["event"] == "load"] == ["ok"], f"F8 in a fresh process loads the state: {loaded['events']}")
        check(loaded["report"] is not None and loaded["report"]["canonical_sha256"] == plain["report"]["canonical_sha256"] and loaded["report"]["onsets"] == plain["report"]["onsets"],
              f"loaded and played on, the canonical state (mod data included) equals the uninterrupted run's: onset {loaded['report'] and loaded['report']['onsets']} vs {plain['report']['onsets']}")
        check(loaded["mod"] is not None and not loaded["mod"]["faulted"] and loaded["mod"]["write_digest"] == plain["mod"]["write_digest"], "the mod's write witness is the uninterrupted run's")

        # ---- the rewind ring ----
        env = {"SEGARECOMP_REWIND_INTERVAL_MS": "100"}
        cancelled = session(built, keys(*play, (88, "rewind_no"), *later, (120, "quit")), tmp / "rw", env, tag="cancel")
        check(cancelled["report"] == plain["report"] and not [e for e in cancelled["events"] if e["event"] == "rewind"], "rewind browsing and Escape change nothing")
        back = session(built, keys(*play, (88, "rewind_yes"), (120, "quit")), tmp / "rw", env, tag="back")
        back2 = session(built, keys(*play, (88, "rewind_yes"), (120, "quit")), tmp / "rw", env, tag="back2")
        check([e["status"] for e in back["events"] if e["event"] == "rewind"] == ["ok"] and back["report"] is not None and back["report"]["onsets"] < plain["report"]["onsets"]
              and back["rewind"].get("captures", 0) >= 5 and back["rewind"].get("restores") == 1, f"the rewind ring restores an earlier moment: {back['events']} {back['rewind']}")
        check(back2["report"] == back["report"] and back2["mod"]["write_digest"] == back["mod"]["write_digest"] and not back["mod"]["faulted"], "the rewound future, mod included, is deterministic")

        # ---- a guest-affecting mod without state.mod ----
        unsaved_project = tmp / "unsaved-project"
        shutil.copytree(EXAMPLE, unsaved_project, ignore=shutil.ignore_patterns("README.md", "__pycache__"))
        toml = (unsaved_project / "mod.toml").read_text()
        changed = toml.replace(', "state.mod"]', "]").replace("[state]\nschema = 1\n\n", "")
        check(changed != toml and "state" not in changed.split("[capabilities]")[1].split("[[memory]]")[0], "the variant declares no state.mod")
        (unsaved_project / "mod.toml").write_text(changed, newline="\n")
        unsaved = disc_build("without-state", unsaved_project)
        if unsaved is None:
            return 1
        nostate = tmp / "nostate"
        r = session(unsaved, keys(*play, (60, "tap", "F5"), (70, "tap", "F8"), (88, "rewind_yes"), *later, (120, "quit")), nostate, env, tag="unsaved")
        check(r["rc"] == 0 and r["mod"] is not None and not r["mod"]["faulted"] and positions(r) == positions(plain), "the game and the mod run on exactly as with state.mod")
        check(not [e for e in r["events"] if e["status"] == "ok"] and not (nostate / "states/quick.sgstate").exists(), f"F5, F8 and rewind succeed at nothing and no state is written: {r['events']}")
        check(r["rewind"].get("captures") == 0 and r["rewind"].get("restores") == 0 and r["report"] is not None and r["report"]["canonical_sha256"] == "",
              f"the viewer holds no rewind moment and no state of this session can be captured: {r['rewind']}")

    print("mod_scd_viewer_sdl_test: SDL3 viewer section ran")
    print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
