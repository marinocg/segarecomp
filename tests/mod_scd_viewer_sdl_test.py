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
sys.path.insert(0, str(ROOT / "tests"))
import sega_cd_overlay as overlay  # noqa: E402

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


def read_bmp(path):
    data = pathlib.Path(path).read_bytes()
    offset = int.from_bytes(data[10:14], "little")
    width, height = int.from_bytes(data[18:22], "little", signed=True), int.from_bytes(data[22:26], "little", signed=True)
    bpp = int.from_bytes(data[28:30], "little")
    assert data[:2] == b"BM" and bpp in (24, 32), (bpp, data[:2])
    step = bpp // 8
    stride = (width * step + 3) & ~3
    rows = []
    for y in range(abs(height)):
        src = (abs(height) - 1 - y) if height > 0 else y
        raw = data[offset + src * stride: offset + src * stride + width * step]
        rows.append([(raw[x * step + 2], raw[x * step + 1], raw[x * step]) for x in range(width)])
    return rows


def presentation(found, tmp):
    """SEG-148-T015: the headless artifacts of a presented frame are what the REAL viewer window shows. A game sprite that the provider's HUD replaces is suppressed in both. (What the window alone withdraws because a view cannot show it
    whole is covered at the host level: libs/viewer/test/sv_vsprite_admission_test.c.) Headless files: present_<n>.rgb = the wide surface as produced (scenery, the picture without the suppressed
    sprites, virtual sprites composed); hud_<n>.rgba = the fixed overlay, not composited; positioned layers have no headless file; the final picture exists only in the window."""
    fx = tmp / "wide-fx"
    subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_widescreen_hud", "--out", str(fx)], check=True, capture_output=True, text=True)
    truth = json.loads((fx / "expected.json").read_text())
    project = tmp / "wide-project"
    project.mkdir()
    source = ROOT / "tests/fixtures/mod_sdk"
    shutil.copy(source / "widescreen_artist_scd.c", project / "main.c")
    header = (source / "widescreen_artist.h").read_text()
    changed = header.replace("WidescreenState WS_STATE;\n", "WidescreenState WS_STATE = {.suppress_count = 1U};   /* names sprite-table entry 0 */\n")
    check(changed != header, "the provider names the game's sprite")
    (project / "widescreen_artist.h").write_text(changed, newline="\n")
    sys.path.insert(0, str(ROOT / "tests"))
    import sega_cd_disc_oracle as oracle
    identity = oracle.read_disc(fx / "disc/disc.cue")["identity"]
    (project / "mod.toml").write_text(
        '[mod]\nauthor = "segarecomp tests"\nid = "scd-wide-hud"\nversion = "1.0.0"\nname = "sdl presentation"\nlicense = "CC0-1.0"\n\n[target]\nplatform = "sega-cd"\ndisc_identity = "%s"\n\n[bios]\nrequirement = "digest"\n'
        'sha256s = ["%s"]\n\n[abi]\nnative = 2\nminor = 7\n\n[capabilities]\nrequired = ["frame.vdp", "frame.work_ram", "overlay.rgba", "scenery.words"]\n\n[[source]]\nkind = "native-c11"\npath = "main.c"\n\n'
        '[[source]]\nkind = "native-c11"\npath = "widescreen_artist.h"\n' % (identity, truth["rom_sha256"]), newline="\n")
    out = tmp / "wide-build"
    p = subprocess.run([SEGARECOMP, "mod", "disc-build", str(project), "--cue", str(fx / "disc/disc.cue"), "--bios", str(fx / "bios.bin"), "--out", str(out), "--runtime-dir", str(ROOT), "--cc", CC,
                        "--budget", "3000000", "--optimize", "0", "--cache-dir", str(tmp / "objects"), "--viewer", "1", *sdl_arguments(found)], capture_output=True, text=True, timeout=1500)
    ok = p.returncode == 0 and (out / "modded/program-viewer").is_file()
    check(ok, "the widescreen presentation program and its viewer build" + ("" if ok else ": " + p.stdout[-600:] + p.stderr[-600:]))
    if not ok:
        return
    width, height, side, hx, hy = 320, 224, 39, *truth["widescreen"]["hud_sprite"]   # 39 = the planned columns per side of 16:9 for 320 x 224
    total = width + 2 * side
    shots = tmp / "wide-shots"
    shots.mkdir()
    r = subprocess.run([str(out / "modded/program"), *overlay.disc_args(out, fx / "disc" / "disc.cue"), "--bios", str(fx / "bios.bin"), "--instruction-budget", BUDGET, "--mod-frames", "40", "--mod-margin", str(side),
                        "--mod-present-dir", str(shots)], capture_output=True, text=True, timeout=300)
    records = [json.loads(line) for line in (shots / "present.jsonl").read_text().splitlines()]
    last = records[-1]
    ow, oh = last["overlay"]
    check(r.returncode == 11 and last["sprites_suppressed"] == 1 and last["side"] == side and ow >= 8 and oh >= 8, f"headless: the sprite is suppressed and the HUD served: {last} {r.stderr[-300:]}")
    surface = (shots / f"present_{last['onset']}.rgb").read_bytes()
    hud = (shots / f"hud_{last['onset']}.rgba").read_bytes()

    def headless(x, y):   # the documented composition: the surface, then the fixed overlay at the left edge of the visible surface
        if x < ow and y < oh and hud[(y * ow + x) * 4 + 3] == 255:
            return tuple(hud[(y * ow + x) * 4:(y * ow + x) * 4 + 3])
        return tuple(surface[(y * total + x) * 3:(y * total + x) * 3 + 3])

    def window(style, tag, mode="enhanced_gameplay"):
        cfg, cap, script = tmp / (tag + ".cfg"), tmp / (tag + "-cap"), tmp / (tag + ".keys")
        cap.mkdir()
        cfg.write_text("video.widescreen=%s\nvideo.widescreen_side_style=%s\nvideo.widescreen_ratio=16:9\nvideo.scale=1\nvideo.aspect=0\n" % (mode, style), newline="\n")
        script.write_text(keys((60, "quit")))
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SEGARECOMP_VIEWER_UNTHROTTLED="1", SEGARECOMP_VIEWER_NO_STOP_SCREEN="1", SEGARECOMP_VIEWER_SETTINGS=str(cfg),
                   SEGARECOMP_VIEWER_KEY_SCRIPT=str(script), SEGARECOMP_VIEWER_CAPTURE_DIR=str(cap), SEGARECOMP_VIEWER_CAPTURE_FRAMES="40")
        v = subprocess.run([str(out / "modded/program-viewer"), *overlay.disc_args(out, fx / "disc" / "disc.cue"), "--bios", str(fx / "bios.bin"), "--instruction-budget", BUDGET],
                           capture_output=True, text=True, timeout=300, env=env)   # bounded: instruction budget, scripted quit and timeout
        shot = cap / "frame-40.bmp"
        check(v.returncode == 0 and shot.is_file(), f"{tag}: the viewer captured a frame: rc={v.returncode} {v.stderr[-600:]}")
        if not shot.is_file():
            return None
        rows = read_bmp(shot)
        shown = total if mode != "original" else width
        scale = min(len(rows[0]) // shown, len(rows) // height)
        left, top = (len(rows[0]) - shown * scale) // 2, (len(rows) - height * scale) // 2
        check(scale >= 1, f"{tag}: the window holds the whole picture at an integer scale: {len(rows[0])}x{len(rows)}")
        if scale < 1:
            return None
        return lambda x, y: rows[top + y * scale + scale // 2][left + x * scale + scale // 2]

    raw = window("raw", "raw")
    if raw is None:
        return
    # every 3rd column and 5th row, and the HUD, sprite and virtual-sprite cells whole; the host's once-per-run notice lies at the top right
    points = {(x, y) for x in range(0, total, 3) for y in range(0, height, 5)}
    points |= {(x, y) for x in range(8) for y in range(8)} | {(side + hx + i, hy + j) for i in range(8) for j in range(8)} | {(side - 16 + i, 8 + j) for i in range(8) for j in range(8)}
    points = sorted(q for q in points if not (q[0] >= total // 2 and q[1] < 40))
    differing = [(q, headless(*q), raw(*q)) for q in points if headless(*q) != raw(*q)]
    check(not differing, f"Raw: the window shows the headless surface and HUD, pixel for pixel ({len(points)} points): {differing[:4]}")
    sprite_colour = tuple(headless(2, 100))   # the scenery's left colour is pattern 2's: the game's sprite would show it
    check(raw(side + hx + 3, hy + 3) != sprite_colour, "the window does not show the game's sprite")
    # Original: the picture alone, the HUD inside it where the provider put it, the game's sprite still replaced: what `--mod-margin 0` records
    zero = tmp / "wide-shots-original"
    zero.mkdir()
    subprocess.run([str(out / "modded/program"), *overlay.disc_args(out, fx / "disc" / "disc.cue"), "--bios", str(fx / "bios.bin"), "--instruction-budget", BUDGET, "--mod-frames", "40", "--mod-margin", "0",
                    "--mod-present-dir", str(zero)], capture_output=True, text=True, timeout=300)
    last = json.loads((zero / "present.jsonl").read_text().splitlines()[-1])
    side, total = last["side"], width + 2 * last["side"]
    surface = (zero / f"present_{last['onset']}.rgb").read_bytes()
    hud = (zero / f"hud_{last['onset']}.rgba").read_bytes()
    ow, oh = last["overlay"]
    original = window("raw", "original", "original")
    if original is None:
        return

    def picture(x, y):
        if x < ow and y < oh and hud[(y * ow + x) * 4 + 3] == 255:
            return tuple(hud[(y * ow + x) * 4:(y * ow + x) * 4 + 3])
        return tuple(surface[(y * total + side + x) * 3:(y * total + side + x) * 3 + 3])

    points = {(x, y) for x in range(0, width, 3) for y in range(0, height, 5)} | {(x, y) for x in range(8) for y in range(8)} | {(hx + i, hy + j) for i in range(8) for j in range(8)}
    points = sorted(q for q in points if not (q[0] >= width // 2 and q[1] < 40))
    differing = [(q, picture(*q), original(*q)) for q in points if picture(*q) != original(*q)]
    check(last["sprites_suppressed"] == 1 and not differing, f"Original: the window shows the headless picture and HUD ({len(points)} points): {last['sprites_suppressed']} {differing[:4]}")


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
            r = subprocess.run([str(build / "modded/program-viewer"), *overlay.disc_args(build, cue), "--bios", str(bios), "--instruction-budget", BUDGET, "--mod-ram", "0xc100:10"],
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

        presentation(found, tmp)

    print("mod_scd_viewer_sdl_test: SDL3 viewer section ran")
    print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
