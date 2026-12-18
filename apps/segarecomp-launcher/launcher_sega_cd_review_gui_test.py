#!/usr/bin/env python3
"""SEG-150-T005: a Sega CD disc in the ONE Add game review, on the real window (dummy video driver, scripted; the GUI commands are the actions the buttons run).

Synthetic only: a project-authored fixture disc (tools/sega_cd_fixture_disc.py) and BIOS doubles (a few hundred bytes with a Genesis-style header that only
names a region). Covers: a complete disc versus missing tracks and unsupported layouts (typed reasons), no BIOS -> the native firmware is preselected for a US disc and a BIOS is requested
for any other (nothing is addable), switching between the two, adding / preparing / playing with no BIOS (product and program doubles), a verified BIOS
remembered as a local profile (identity + location, never trust), reuse only after revalidation, moved / changed / different BIOS files with their explicit state
and next action, several remembered BIOS (the user chooses, nothing is guessed), a BIOS that changes between choosing and adding, cancelling the disc check, and
that a duplicate never replaces anything (the game's save data and recordings stay byte for byte).

usage: launcher_sega_cd_review_gui_test.py <Segarecomp> <source-root> <fake_segarecomp> <fake_scd_program>
"""
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

LAUNCHER, ROOT, FAKE_CLI, FAKE_SCD = sys.argv[1], pathlib.Path(sys.argv[2]).resolve(), sys.argv[3], sys.argv[4]
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def bios_bytes(region, tag):
    image = bytearray(0x400)
    image[:len(tag)] = tag
    if region:
        image[0x100:0x104] = b"SEGA"
        image[0x1F0] = ord(region)
    return bytes(image)


ABI_HEADER = (ROOT / "platforms" / "sega-cd" / "runtime" / "scd_native_abi.h").read_text()
FIRMWARE_VERSION = ".".join(re.search(r"define SCD_NATIVE_VERSION_%s\s+(\d+)" % part, ABI_HEADER).group(1) for part in ("MAJOR", "MINOR", "PATCH"))
FIRMWARE_ABI = int(re.search(r"SCD_NATIVE_ABI_VERSION\s+(\d+)", ABI_HEADER).group(1))


def firmware_statement(version=FIRMWARE_VERSION, abi=FIRMWARE_ABI, profile="us-model1"):   # what a genuine native program states (ADR 0366 2.13)
    text = "segarecomp.sega_cd.native_firmware\nabi %d\nimplementation %s\nprofile %s\n" % (abi, version, profile)
    return {"kind": "native", "implementation_version": version, "abi_version": abi, "compatibility_profile": profile, "identity": hashlib.sha256(text.encode()).hexdigest()}


def build_disc(directory, variant="cooked", note="", region=""):
    subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_fixture_disc.py"), "build", "--fixture", "comm", "--variant", variant, "--out", str(directory)], check=True, capture_output=True)
    if note:   # a different CUE sheet (so a different game) over the same tracks
        cue = directory / "disc.cue"
        cue.write_text(cue.read_text() + "REM %s\n" % note)
    if region:   # the disc header's own region field ($1F0 of the first 2,048-byte sector)
        track = bytearray((directory / "track01.bin").read_bytes())
        assert track[0x1F0:0x1F3] == b"U  "
        track[0x1F0:0x1F3] = region.ljust(3).encode()
        (directory / "track01.bin").write_bytes(track)
    return directory / "disc.cue"


def installation(root):
    """A launcher installation whose product CLI is the double (no compiler, no disc run)."""
    for rel in ("toolchain/zig", "runtime/platforms/genesis/runtime/runtime.c", "runtime/platforms/genesis/viewer/viewer_sdl3.c", "runtime/platforms/genesis/runtime/vdp_render.c",
                "runtime/platforms/master-system/viewer/sms_viewer_sdl3.c", "runtime/platforms/sega-cd/runtime/scd_main.c", "runtime/platforms/sega-cd/viewer/scd_viewer.c",
                "runtime/libs/viewer/src/sv_host.c", "runtime/libs/viewer/src/sv_input_diag.c", "sdl3/include/SDL3/SDL.h", "sdl3/lib/libSDL3.so.0"):
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_text("x")
    (root / "bin").mkdir()
    shutil.copy(FAKE_CLI, root / "bin" / "segarecomp")
    return root


class Window:
    def __init__(self, tmp, name):
        self.tmp, self.name = tmp, name
        self.lib = tmp / (name + "-lib")
        self.lib.mkdir(exist_ok=True)
        self.n = 0

    def run(self, script, extra_env=None):
        self.n += 1
        script_path, trace_path = self.tmp / ("%s-%d.script" % (self.name, self.n)), self.tmp / ("%s-%d.trace" % (self.name, self.n))
        script_path.write_text("\n".join(script) + "\n")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software", SEGARECOMP_LIBRARY_DIR=str(self.lib),
                   SEGARECOMP_CACHE_DIR=str(self.tmp / (self.name + "-cache")), SEGARECOMP_HOME=str(self.tmp / "no-home"), SEGARECOMP_NO_COVER_FETCH="1",
                   SEGARECOMP_SHOT_SIZE="1080x740", SEGARECOMP_GUI_SCRIPT=str(script_path), SEGARECOMP_GUI_TRACE=str(trace_path))
        env.update(extra_env or {})
        subprocess.run([LAUNCHER], env=env, timeout=300, check=True, capture_output=True)
        return trace_path.read_text().splitlines() if trace_path.exists() else []

    def games(self):
        f = self.lib / "library.json"
        return json.loads(f.read_text())["games"] if f.exists() else []

    def profiles(self):
        f = self.lib / "sega-cd-bios.json"
        return json.loads(f.read_text())["profiles"] if f.exists() else []


def held(trace, label):
    bad = [l for l in trace if l.startswith("expect FAIL")]
    ok = sum(l.startswith("expect ok") for l in trace)
    check(not bad and ok > 0, "%s (%s)" % (label, bad or "%d expectations held" % ok))


def inspect(cue, *more):
    return ["page import", "frames 4", "import_files %s" % cue, "wait_scd_inspect", "frames 4", *more]


def main():
    if sys.platform != "linux":
        print("SKIP: a Linux host is not available")
        return 77
    with tempfile.TemporaryDirectory(prefix="scd-review-") as tmp:
        tmp = pathlib.Path(tmp)
        usa, eur, jpn = tmp / "bios-usa.bin", tmp / "bios-eur.bin", tmp / "bios-jpn.bin"
        usa.write_bytes(bios_bytes("U", b"SYNTHETIC USA DOUBLE"))
        eur.write_bytes(bios_bytes("E", b"SYNTHETIC EUROPE DOUBLE"))
        jpn.write_bytes(bios_bytes("J", b"SYNTHETIC JAPAN DOUBLE"))
        cue1 = build_disc(tmp / "disc1")
        cue2 = build_disc(tmp / "disc2", note="second")
        cue3 = build_disc(tmp / "disc3", note="third")
        cue4 = build_disc(tmp / "disc4", note="fourth")

        # ---- A0: no remembered BIOS: a Japanese disc is offered the native firmware (ADR 0371); a disc that names no region is not, and nothing is addable until a BIOS is chosen ----
        w0 = Window(tmp, "a0")
        cue_j = build_disc(tmp / "discj", note="japan", region="J")
        t = w0.run(inspect(cue_j, "expect page=import", "expect review=needs_choice", "expect review_disc.0=ok", "expect review_bios.0=none", "expect review_selected=0",
                           "review_use_native 0", "frames 2", "expect review_bios.0=native", "expect review=valid",
                           "review_bios 0 %s" % jpn, "frames 2", "expect review_bios.0=chosen:Japan", "expect review=valid", "quit"))
        held(t, "A0: a Japanese disc without a BIOS -> nothing is preselected; the experimental firmware and the user's BIOS are explicit choices")
        check(w0.games() == [], "A0: nothing was added")
        cue_u = build_disc(tmp / "discu", note="unknown region", region="   ")
        t = w0.run(inspect(cue_u, "expect review=needs_choice", "expect review_bios.0=none", "review_use_native 0", "frames 2", "expect review_bios.0=none", "expect review=needs_choice",
                           "review_bios 0 %s" % usa, "frames 2", "expect review_bios.0=chosen:USA", "expect review=valid", "quit"))
        held(t, "A0: a disc whose header names no region is not assumed to be a US disc; the user's BIOS makes it addable")
        check("scd=native_refused reason=firmware_region_unrecognized" in "\n".join(t), "A0: the refusal is the contract's code")

        # ---- A: a complete US disc, no remembered BIOS: nothing is preselected; the native firmware is an explicit choice, and both ways back work ----
        w = Window(tmp, "a")
        t = w.run(inspect(cue1, "expect page=import", "expect review=needs_choice", "expect review_disc.0=ok", "expect review_bios.0=none", "expect review_options.0=-", "expect review_selected=0",
                          "review_add", "frames 4", "expect page=import", "expect review=needs_choice",   # Add alone never picks the experimental firmware
                          "review_use_native 0", "frames 2", "expect review_bios.0=native", "expect review=valid", "expect review_selected=1",
                          "review_bios 0 %s" % (tmp / "missing.bin"), "frames 2", "expect review_bios.0=native",
                          "review_bios 0 %s" % usa, "frames 4", "expect review_bios.0=chosen:USA", "review_use_native 0", "frames 4", "expect review=valid", "expect review_bios.0=native",
                          "review_bios 0 %s" % usa, "frames 4", "expect review=valid", "expect review_bios.0=chosen:USA", "expect review_selected=1", "expect scd_profiles=0",
                          "review_add", "frames 8", "expect page=library", "expect scd_profiles=1", "quit"))
        held(t, "A: no BIOS -> nothing is preselected and Add alone adds nothing; a missing BIOS file is refused; switching between the firmware and a verified BIOS works; the BIOS chosen last is used")
        text = "\n".join(t)
        check("scd=inspected total=1 cancelled=0" in text and "scd=bios_refused reason=bios_missing" in text and "scd=bios_chosen region=USA via=choose" in text and "scd=added program=none new=1 region=USA" in text,
              "A: the trace shows the disc check, the refused file, the chosen BIOS and the add")
        games = w.games()
        check(len(games) == 1 and games[0]["platform"] == "sega-cd", "A: exactly one Sega CD game was added (with the BIOS that was chosen)")
        profiles = w.profiles()
        check(len(profiles) == 1 and profiles[0]["sha256"] == hashlib.sha256(usa.read_bytes()).hexdigest() and profiles[0]["region"] == "USA" and pathlib.Path(profiles[0]["path"]) == usa and set(profiles[0]) == {"sha256", "size", "region", "path", "verified_at"},
              "A: the BIOS is remembered as a local profile: verified identity (SHA-256), region and location only - no trust flag")
        check(not list(w.lib.glob("*.tmp")) and not list(w.lib.glob("*.new")), "A: the profile store left no temporary file")

        # ---- B: the disc verdicts: missing tracks (named), unsupported layouts (typed reasons) ----
        broken = tmp / "broken"
        shutil.copytree(tmp / "disc1", broken)
        (broken / "track02.bin").unlink()
        raw = tmp / "rawdisc"
        raw.mkdir()
        (raw / "x.cue").write_text('FILE "x.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
        (raw / "x.bin").write_bytes(b"x" * 2352 * 20)
        w = Window(tmp, "b")
        t = w.run(inspect(broken / "disc.cue", "expect review=invalid", "expect review_disc.0=tracks_missing", "expect review_bios.0=none", "review_add", "review_prepare", "frames 4", "expect review=invalid", "review_decline", "frames 2", "expect review=-",
                          "import_files %s" % (raw / "x.cue"), "wait_scd_inspect", "frames 4", "expect review=invalid", "expect review_disc.0=raw_sync",
                          "review_decline", "frames 2", "import_files %s" % (tmp / "nothing.cue"), "wait_scd_inspect", "frames 4", "expect review=invalid", "expect review_disc.0=cue_unreadable", "quit"))
        held(t, "B: missing tracks, an unsupported layout and an unreadable CUE are refused with their typed reasons and cannot be added")
        check(w.games() == [] and w.profiles() == [], "B: nothing was added and no BIOS was remembered")

        # ---- C: reuse only after revalidation: the remembered BIOS is measured again; one verified BIOS is offered but never added silently ----
        wa = Window(tmp, "a")
        t = wa.run(inspect(cue2, "expect review_options.0=ok", "expect review_bios.0=chosen:USA", "expect review=valid", "expect review_selected=1", "review_add", "frames 8", "expect scd_profiles=1", "quit"))
        held(t, "C: a remembered, still verified BIOS is revalidated, offered as the choice (one profile, no ambiguity) and used on Add")
        check(len(wa.games()) == 2 and len(wa.profiles()) == 1, "C: the second disc was added and the profile was refreshed, not duplicated")
        # the same BIOS and disc again: already in the library, nothing replaced; the game's own data stays byte for byte
        game_dir = tmp / "a-lib" / "sega-cd" / ("%s" % wa.games()[0]["sha256"][:16])
        (game_dir / "recordings").mkdir(parents=True, exist_ok=True)
        (game_dir / "backup-ram.bin").write_bytes(b"\x5a" * 8192)
        (game_dir / "recordings" / "session-1.txt").write_text("1 down Right\n")
        before = {p.name: p.read_bytes() for p in (game_dir / "backup-ram.bin", game_dir / "recordings" / "session-1.txt")}
        catalog_before = (wa.lib / "library.json").read_bytes()
        t = wa.run(inspect(cue1, "expect review_bios.0=chosen:USA", "expect review=duplicate", "expect review_selected=0", "review_add", "review_prepare", "frames 6",
                           "review_use_native 0", "frames 4", "expect review_bios.0=native", "expect review=valid", "expect review_selected=1", "quit"))
        held(t, "C: the same BIOS and disc again is 'already in your library'; the same disc with the native firmware is another game, one choice away")
        check((wa.lib / "library.json").read_bytes() == catalog_before and all((game_dir / n).read_bytes() == b for n, b in (("backup-ram.bin", before["backup-ram.bin"]),)) and
              (game_dir / "recordings" / "session-1.txt").read_bytes() == before["session-1.txt"], "C: a duplicate changes nothing: the library file, the backup RAM and the recording are byte for byte the same")

        # ---- D: a moved BIOS: explicit state and next action; locating needs the very same file; another file is refused ----
        moved = tmp / "moved-bios-usa.bin"
        shutil.move(str(usa), str(moved))
        t = wa.run(inspect(cue3, "expect review=needs_choice", "expect review_options.0=bios_missing", "expect review_bios.0=none", "review_add", "frames 2", "expect review=needs_choice",
                           "review_locate_profile 0 0 %s" % eur, "frames 2", "expect review_bios.0=none", "expect review=needs_choice",
                           "review_locate_profile 0 0 %s" % moved, "frames 4", "expect review_bios.0=chosen:USA", "expect review=valid", "review_add", "frames 8", "expect scd_profiles=1", "quit"))
        held(t, "D: a moved BIOS is 'missing' (nothing chosen for the user); a different file is refused; the same file located again is used and Add works")
        check("scd=bios_refused reason=bios_changed" in "\n".join(t), "D: the different file was refused as a different BIOS (its SHA-256 differs)")
        prof = wa.profiles()
        check(len(prof) == 1 and pathlib.Path(prof[0]["path"]) == moved and len(wa.games()) == 3, "D: the profile follows the BIOS to its new location (same identity); the third disc was added")

        # ---- E: changed content at the remembered place -> 'changed'; two remembered BIOS of different regions -> the user chooses ----
        moved.write_bytes(bios_bytes("U", b"SYNTHETIC USA DOUBLE, EDITED"))
        t = wa.run(inspect(cue4, "expect review_options.0=bios_changed", "expect review_bios.0=none", "expect review=needs_choice", "review_add", "frames 2", "expect review=needs_choice", "quit"))
        held(t, "E: a BIOS file whose content changed is 'changed', never used")
        moved.write_bytes(bios_bytes("U", b"SYNTHETIC USA DOUBLE"))   # restored byte for byte
        wb = Window(tmp, "a")
        t = wb.run(inspect(cue4, "expect review_options.0=ok", "expect review_bios.0=chosen:USA", "quit"))
        held(t, "E: the restored file revalidates again (identity, not history)")
        # add a second, different-region BIOS through the review of disc 5, then the next disc sees two
        cue5 = build_disc(tmp / "disc5", note="fifth")
        t = wb.run(inspect(cue5, "review_bios 0 %s" % eur, "frames 4", "expect review=valid", "expect review_bios.0=chosen:Europe", "review_add", "frames 8", "expect scd_profiles=2", "quit"))
        held(t, "E: a second BIOS (Europe) is chosen explicitly in the review and remembered next to the first")
        check(sorted(p["region"] for p in wb.profiles()) == ["Europe", "USA"], "E: two profiles are stored, keyed by identity, each with its own region")
        cue6 = build_disc(tmp / "disc6", note="sixth")
        t = wb.run(inspect(cue6, "expect review_options.0=ok,ok", "expect review_bios.0=none", "expect review=needs_choice", "expect review_selected=0", "review_add", "frames 2", "expect review=needs_choice",
                           "review_use_profile 0 1", "frames 4", "expect review_bios.0=chosen:USA", "expect review=valid", "review_add", "frames 8", "expect page=library", "quit"))
        held(t, "E: two verified BIOS of different regions -> no choice is made for the user; choosing one explicitly then adds the game")

        # ---- F: a BIOS that changes between the choice and Add is revalidated at use time and refused; the row stays with its state ----
        cue7 = build_disc(tmp / "disc7", note="seventh")
        wf = Window(tmp, "f")
        scratch = tmp / "bios-scratch.bin"
        scratch.write_bytes(bios_bytes("J", b"SYNTHETIC SCRATCH"))
        script = inspect(cue7, "review_bios 0 %s" % scratch, "frames 4", "expect review=valid", "wait_file %s" % (tmp / "go-ahead"), "review_add", "frames 4", "expect review=needs_choice", "expect review_bios.0=none", "expect scd_profiles=0", "quit")
        import threading
        trace_file = tmp / "f-1.trace"

        def edit_after_choice():   # the BIOS file is edited from outside once the window has chosen it, then the script is released
            import time
            for _ in range(600):
                if trace_file.exists() and "scd=bios_chosen" in trace_file.read_text():
                    scratch.write_bytes(bios_bytes("J", b"SYNTHETIC SCRATCH, EDITED"))
                    (tmp / "go-ahead").write_text("go")
                    return
                time.sleep(0.05)
        editor = threading.Thread(target=edit_after_choice)
        editor.start()
        t = wf.run(script)
        editor.join()
        held(t, "F: a BIOS that changed after it was chosen is not added; the row asks for the BIOS again")
        check("scd=add_refused refusal=bios_changed" in "\n".join(t) and wf.games() == [] and wf.profiles() == [], "F: the add was refused as bios_changed; nothing was added or remembered")

        # ---- I: one remembered BIOS whose header region differs from the disc: offered, never chosen silently ----
        wi = Window(tmp, "i")
        t = wi.run(inspect(cue1, "review_bios 0 %s" % eur, "frames 4", "expect review_bios.0=chosen:Europe", "review_add", "frames 8", "quit"))
        t += wi.run(inspect(cue2, "expect review_options.0=ok", "expect review_bios.0=none", "expect review=needs_choice", "review_use_profile 0 0", "frames 4", "expect review_bios.0=chosen:Europe", "expect review=valid", "quit"))
        held(t, "I: a remembered BIOS declaring another region than the disc is not chosen for the user; using it is an explicit step")

        # ---- G: cancelling the disc check: no item, nothing added, the window stays responsive ----
        wg = Window(tmp, "g")
        t = wg.run(["page import", "frames 4", "import_files %s" % cue1, "frames 3", "scd_inspect_cancel", "wait_scd_inspect", "frames 6", "expect review=-", "expect page=import", "quit"], {"SEGARECOMP_SCD_CHECK_HOLD_MS": "5000"})
        held(t, "G: Cancel stops the disc check: no review item and the page stays usable")
        check("scd=inspected total=1 cancelled=1" in "\n".join(t) and wg.games() == [], "G: the trace says the check was cancelled; nothing was added")

        # ---- H: Add & prepare in an installation without the Sega CD runtime: only Add only is available (typed, explained), then the game is added ----
        wh = Window(tmp, "h")
        t = wh.run(inspect(cue1, "review_bios 0 %s" % eur, "frames 4", "expect review=valid", "review_prepare", "frames 4", "expect review=valid", "expect page=import", "review_add", "frames 8", "expect page=library", "quit"))
        held(t, "H: Add & prepare is refused where this installation cannot prepare Sega CD games; Add only still works")
        check(len(wh.games()) == 1, "H: the game was added by Add only")

        # ---- J: attach / re-verify of a prebuilt program (Game > Advanced) is refused with a typed, plain-language reason; a running check can be cancelled and changes nothing ----
        wj = Window(tmp, "h")
        open_game = ["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "expect scd_state=No program yet (can be built)"]
        t = wj.run(open_game + ["scd_attach %s" % eur, "wait_scd", "frames 6", "expect modal=1", "key Escape", "frames 6", "expect modal=0", "expect scd_state=No program yet (can be built)",
                                "scd_verify", "wait_scd", "frames 6", "expect modal=1", "key Escape", "frames 4", "quit"])
        held(t, "J: a file that is not a program is refused with a message (never trusted); the game stays as it was")
        check("scd=program_refused refusal=program_unverifiable" in "\n".join(t), "J: the refusal is the typed program_unverifiable class")
        before = (wj.lib / "library.json").read_bytes()
        t = wj.run(open_game + ["scd_attach %s" % eur, "frames 3", "scd_cancel", "wait_scd", "frames 6", "expect modal=0", "expect scd_state=No program yet (can be built)", "quit"], {"SEGARECOMP_SCD_CHECK_HOLD_MS": "5000"})
        held(t, "J: cancelling a running program check ends it quietly (no refusal sheet) and the window stays responsive")
        check("scd=verify_cancelled" in "\n".join(t) and (wj.lib / "library.json").read_bytes() == before, "J: the cancelled check changed nothing in the library")

        # ---- K: no BIOS anywhere: add, prepare, play a US disc with the native firmware (product and program doubles) ----
        wk = Window(tmp, "k")
        statement, args_log, run_log = tmp / "native.describe", tmp / "build-args.txt", tmp / "run-args.txt"
        sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()   # noqa: E731
        files = [{"name": n, "size": (tmp / "disc1" / n).stat().st_size, "sha256": sha(tmp / "disc1" / n)} for n in ("track01.bin", "track02.bin")]
        statement.write_text(json.dumps({"describe": 1, "runtime_abi": 1, "profile": "bios_image", "viewer": True, "program_identity": "7" * 64, "disc_identity": "8" * 64, "bios": None,
                                         "firmware": firmware_statement(), "disc_files": files}))
        env = {"SEGARECOMP_HOME": str(installation(tmp / "install")), "FAKE_BUILD_ARGS_LOG": str(args_log), "FAKE_SCD_PROGRAM": FAKE_SCD, "FAKE_SCD_DESCRIBE": str(statement), "FAKE_SCD_ARGS": str(run_log),
               "SEGARECOMP_VIEWER_SETTINGS": str(tmp / "viewer.cfg")}
        open_card = ["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details"]
        t = wk.run(inspect(cue1, "expect review_bios.0=none", "review_use_native 0", "frames 4", "expect review=valid", "expect review_bios.0=native", "review_prepare", "frames 8", "wait_idle", "wait_scd", "frames 8", "expect build_outcome=ok", "expect page=library", "expect scd_profiles=0",
                           *open_card, "expect scd_state=Ready to play", "expect scd_refusal=none", "expect can_play=1", "play", "frames 6", "wait_play_end", "frames 10", "expect playing=0", "quit"), env)
        held(t, "K: with no BIOS the disc is added, prepared, verified and played")
        text = "\n".join(t)
        check("scd=added program=none new=1 firmware=native" in text and "scd=run_exited code=0" in text, "K: the trace shows the native add and a clean run")
        build_args, run_args = args_log.read_text(), run_log.read_text()
        check(" --firmware native " in build_args and "--bios" not in build_args and "--bios" not in run_args and "--instruction-budget" in run_args, "K: neither the build nor the run names a BIOS")
        record = wk.games()[0]["sega_cd"]
        check(record.get("firmware") == "native" and not [k for k in record if k.startswith("bios")] and wk.profiles() == [], "K: the record says native and holds no BIOS field; no BIOS is remembered")
        t = wk.run(inspect(cue1, "review_use_native 0", "frames 4", "expect review_bios.0=native", "expect review=duplicate", "review_bios 0 %s" % moved, "frames 4", "expect review_bios.0=chosen:USA", "expect review=valid", "quit"), env)
        held(t, "K: the same disc again is already in the library; with a BIOS it is another game that can still be added")

        # ---- L: the program carries another firmware version: it plays, is labelled, and the cheap check knows it from the record; another ABI is refused and needs a rebuild ----
        wl = Window(tmp, "l")

        def state(firmware):
            statement.write_text(json.dumps({"describe": 1, "runtime_abi": 1, "profile": "bios_image", "viewer": True, "program_identity": "7" * 64, "disc_identity": "8" * 64, "bios": None, "firmware": firmware, "disc_files": files}))
        state(firmware_statement("0.0.9"))
        t = wl.run(inspect(cue1, "review_use_native 0", "frames 4", "review_prepare", "frames 8", "wait_idle", "wait_scd", "frames 8", "expect build_outcome=ok", *open_card, "expect scd_state=Ready to play", "expect scd_outdated=0.0.9", "expect can_play=1",
                           "play", "frames 6", "wait_play_end", "frames 10", "expect failure=0", "expect scd_outdated=0.0.9", "quit"), env)
        held(t, "L: a program with an older firmware is verified, labelled outdated and still plays")
        check("scd=run_exited code=0" in "\n".join(t) and wl.games()[0]["sega_cd"]["program"]["firmware"] == {k: v for k, v in firmware_statement("0.0.9").items() if k != "kind"}, "L: it ran, and the record holds what it stated")
        program = pathlib.Path(wl.games()[0]["sega_cd"]["program"]["path"])
        record = json.loads((wl.lib / "library.json").read_text())   # as an earlier release wrote it: without the statement
        del record["games"][0]["sega_cd"]["program"]["firmware"]
        (wl.lib / "library.json").write_text(json.dumps(record))
        pathlib.Path(str(program) + ".describe").write_text(json.dumps(dict(json.loads(statement.read_text()), firmware=firmware_statement(abi=FIRMWARE_ABI + 1))))
        state(firmware_statement())
        t = wl.run([*open_card, "expect scd_state=Ready to play", "play", "frames 6", "wait_scd", "frames 10", "expect failure=1", "expect scd_state=Stale program", "expect scd_refusal=program_firmware_stale", "expect can_play=0",
                    "build", "frames 6", "wait_idle", "wait_scd", "frames 10", "expect build_outcome=ok", "expect scd_state=Ready to play", "expect scd_outdated=-", "quit"], env)
        held(t, "L: a program with another firmware interface is refused at launch, then known to the status check; a rebuild fixes it")
        check("scd=launch_refused refusal=program_firmware_stale" in "\n".join(t), "L: the refusal is the typed program_firmware_stale class")

        # ---- M: in-game saves between the two versions of one disc: offered when the second one is added, on the game page, in both directions, by keyboard, kept before they are replaced ----
        wm = Window(tmp, "m")
        sys.path.insert(0, str(ROOT / "tests"))
        saved_argv, sys.argv = sys.argv, [sys.argv[0], FAKE_CLI, "cc", str(ROOT)]   # the helper module reads its own argument order
        import sega_cd_native_common as native_common
        sys.argv = saved_argv

        def medium(*names):
            m = native_common.BramModel(native_common.backup_ram_tool.formatted_empty())
            for name in names:
                m.append(name, 0, bytes(128))
            return bytes(m.b)

        def save_of(native):
            game = next(g for g in wm.games() if (g["sega_cd"].get("firmware") == "native") == native)
            path = wm.lib / "sega-cd" / game["sha256"][:16] / "backup-ram.bin"
            path.parent.mkdir(parents=True, exist_ok=True)
            return path
        t = wm.run(inspect(cue1, "review_use_native 0", "frames 4", "expect review_bios.0=native", "review_add", "frames 8", "expect page=library", "expect modal=0", "quit"), env)
        held(t, "M: the first version of a disc: nothing to offer")
        mine = save_of(True)
        mine.write_bytes(medium("GAME_SAVE_A", "GAME_SAVE_B"))
        (mine.parent / "states").mkdir()
        (mine.parent / "states" / "quick.sgstate").write_bytes(b"state")
        statement.write_text(json.dumps(dict(json.loads(statement.read_text()), bios={"size": moved.stat().st_size, "sha256": sha(moved)}, firmware={"kind": "original", "size": moved.stat().st_size, "sha256": sha(moved)})))
        t = wm.run(inspect(cue1, "review_bios 0 %s" % moved, "frames 4", "review_prepare", "frames 4", "expect modal=1", "expect modal_title=Copy saves?", "expect modal_has=GAME_SAVE_A (2 blocks), GAME_SAVE_B (2 blocks)",
                           "expect modal_has=Save states, rewind data and recordings belong", "expect build_count=1", "key Tab", "frames 2", "expect focus_id=mod_cancel", "key Tab", "frames 2", "expect focus_id=mod_ok", "key Return", "frames 8",
                           "expect modal=0", "wait_idle", "wait_scd", "frames 6", "expect modal=0", "expect build_outcome=ok", "quit"), env)
        held(t, "M: adding the BIOS version offers the native version's saves first (its build waits); the sheet lists them and is answered by keyboard")
        theirs = save_of(False)
        check("scd=saves_asked step=ready files=2" in "\n".join(t) and "scd=saves_imported" in "\n".join(t) and theirs.read_bytes() == mine.read_bytes() == medium("GAME_SAVE_A", "GAME_SAVE_B") and not (theirs.parent / "states").exists(),
              "M: the BIOS version has the same 8 KiB, the source is unchanged, and no save state moved")
        # the other direction, from the game page: the native version holds older saves; they are kept, then replaced
        theirs.write_bytes(medium("GAME_SAVE_A", "GAME_SAVE_B", "GAME_SAVE_C"))
        before = mine.read_bytes()
        open_native = ["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "details_tab advanced", "frames 4"]
        probe = wm.run([*open_native, "expect scd_saves=BIOS (%s):needs_replace" % moved.name, "quit"], env)
        if any(l.startswith("expect FAIL") for l in probe):   # the cards are sorted by the last build: the other one is the native version
            open_native[1] = "focus_card 1"
        t = wm.run([*open_native, "expect scd_saves=BIOS (%s):needs_replace" % moved.name, "scd_copy_saves", "frames 4", "expect modal_title=Replace this game's saves?", "expect modal_has=kept first as backup-ram.kept-1.bin",
                    "key Escape", "frames 4", "expect modal=0", "quit"], env)
        held(t, "M: the game page offers the other version's saves; replacing asks, and says what is kept and where")
        check("scd=saves_declined" in "\n".join(t) and mine.read_bytes() == before and not list(mine.parent.glob("backup-ram.kept-*")), "M: declining changes nothing")
        t = wm.run([*open_native, "scd_copy_saves", "frames 4", "expect focus_id=mod_cancel", "key Tab", "frames 2", "expect focus_id=mod_ok", "key Return", "frames 6", "expect modal=0", "frames 70", "expect scd_saves=-", "quit"], env)
        held(t, "M: confirmed: the saves are replaced, and identical saves are offered no more")
        check(mine.read_bytes() == theirs.read_bytes() and (mine.parent / "backup-ram.kept-1.bin").read_bytes() == before and "scd=saves_imported kept=backup-ram.kept-1.bin" in "\n".join(t), "M: the previous saves are kept beside the new ones")
        damaged = bytearray(theirs.read_bytes())
        damaged[0x1FD0:0x1FD8] = bytes([0, 1]) * 4
        theirs.write_bytes(damaged)
        t = wm.run([*open_native, "expect scd_saves=BIOS (%s):source_inconsistent" % moved.name, "scd_copy_saves", "frames 4", "expect modal_title=The saves cannot be copied", "quit"], env)
        held(t, "M: damaged backup RAM is never copied, and the page says so")
        check(mine.read_bytes() != bytes(damaged), "M: the native version's saves are as they were")

        # ---- N: the backup RAM cartridge between the two versions (ADR 0372), through the real Copy... button of the game page: offered, declined, copied and turned on, kept before it is replaced, never a file of no supported size ----
        wn = Window(tmp, "n")

        def cartridge(mark):
            image = bytearray(0x10000)   # 64 KiB: another size than the one the launcher creates
            image[-64:] = native_common.backup_ram_tool.formatted_empty()[-64:]
            image[100] = mark
            return bytes(image)

        def folder(native):
            game = next(g for g in wn.games() if (g["sega_cd"].get("firmware") == "native") == native)
            path = wn.lib / "sega-cd" / game["sha256"][:16]
            path.mkdir(parents=True, exist_ok=True)
            return path

        def setting(native):
            return next(g for g in wn.games() if (g["sega_cd"].get("firmware") == "native") == native)["sega_cd"].get("ram_cartridge", False)

        press_copy = ["pad_attach", "frames 10", "pad_seek copy_saves_0 dpad_down 60", "pad south", "frames 10", "expect modal=1"]
        answer_yes = ["expect focus_id=mod_cancel", "key Tab", "frames 2", "expect focus_id=mod_ok", "key Return", "frames 8", "expect modal=0"]
        statement.write_text(json.dumps({"describe": 1, "runtime_abi": 1, "profile": "bios_image", "viewer": True, "program_identity": "7" * 64, "disc_identity": "8" * 64, "bios": None,
                                         "firmware": firmware_statement(), "disc_files": files}))
        held(wn.run(inspect(cue1, "expect review_bios.0=none", "review_use_native 0", "frames 4", "expect review_bios.0=native", "review_add", "frames 8", "expect modal=0", "quit"), env), "N: the first version is added")
        held(wn.run(["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "details_tab advanced", "frames 4", "scd_cartridge on", "frames 4", "expect scd_cartridge=On. A new 128.0 KiB cartridge is created on the next play.", "quit"], env), "N: its cartridge is turned on")
        native_dir = folder(True)
        (native_dir / "ram-cartridge.bin").write_bytes(cartridge(0x11))
        t = wn.run(inspect(cue1, "review_bios 0 %s" % moved, "frames 4", "review_add", "frames 8", "expect modal=1", "expect modal_title=Copy saves?", "expect modal_has=backup RAM cartridge of the Segarecomp firmware version is copied", "key Tab", "frames 2", *answer_yes, "quit"), env)
        held(t, "N: adding the other version offers the cartridge; answered by keyboard")
        bios_dir = folder(False)
        check((bios_dir / "ram-cartridge.bin").read_bytes() == (native_dir / "ram-cartridge.bin").read_bytes() == cartridge(0x11) and setting(False) and "scd=cartridge_import reason=imported" in "\n".join(t),
              "N: the cartridge moved byte for byte, is turned on, and the source is unchanged")
        (bios_dir / "ram-cartridge.bin").write_bytes(cartridge(0x22))   # the two versions have gone their own ways
        native_page = None
        for index in (0, 1):
            script = ["frames 10", "focus_card %d" % index, "frames 4", "key Return", "frames 8", "expect page=details", "details_tab advanced", "frames 6"]
            if not any(line.startswith("expect FAIL") for line in wn.run([*script, "expect scd_saves=BIOS (%s):source_missing" % moved.name, "quit"], env)):
                native_page = script
                break
        check(native_page is not None, "N: the native version's page offers the BIOS version's cartridge")
        t = wn.run([*native_page, *press_copy, "expect modal_title=Replace this game's saves?", "expect modal_has=kept first as a ram-cartridge.kept file", "key Escape", "frames 4", "expect modal=0", "quit"], env)
        held(t, "N: the Copy... button asks before it replaces a cartridge; Escape declines")
        check((native_dir / "ram-cartridge.bin").read_bytes() == cartridge(0x11) and not list(native_dir.glob("ram-cartridge.kept-*")), "N: declining changes nothing")
        t = wn.run([*native_page, *press_copy, *answer_yes, "quit"], env)
        held(t, "N: confirmed with the Copy... button and the keyboard")
        check((native_dir / "ram-cartridge.bin").read_bytes() == cartridge(0x22) == (bios_dir / "ram-cartridge.bin").read_bytes() and (native_dir / "ram-cartridge.kept-1.bin").read_bytes() == cartridge(0x11) and
              "scd=cartridge_import reason=imported kept=ram-cartridge.kept-1.bin" in "\n".join(t), "N: the previous cartridge is kept beside the new one, the source is unchanged")
        (bios_dir / "ram-cartridge.bin").write_bytes(cartridge(0x33)[:5000])
        t = wn.run([*native_page, "expect scd_saves=-", "quit"], env)
        held(t, "N: a cartridge file of no supported size is not offered")
        check((native_dir / "ram-cartridge.bin").read_bytes() == cartridge(0x22), "N: and nothing changed")
    print("%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
