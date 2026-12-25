#!/usr/bin/env python3
"""SEG-148-T016 (ADR 0359): mods of a Sega CD game through the REAL launcher window (dummy video and audio drivers, software renderer, scripted), with the real product builds and the real SDL3 viewer.

One synthetic disc and test BIOS (`mod_game` of tools/sega_cd_bios_loader_fixture.py) with three packages made from the SDK examples: `present` (native, presentation only: no disc edit), `enhanced`
(native gameplay twin: one disc extent edit) and `script` (the Luau gameplay example: the same edit, no native code). Proved here:
  refuse     a package for another disc, one for another BIOS and one for another console are refused with their reason and nothing is stored
  approve    native code needs the approval sheet; declining stores nothing; a Luau package needs no native approval
  fail       the selected mod's failed build leaves Play disabled and starts nothing (never the ready Vanilla program); a running build can be cancelled
  build/play the package without disc edits is built from the original disc, the one with edits from a patched copy; each variant plays its own program with the mod loaded
  isolate    backup RAM, save states and recordings of Vanilla and of each mod live in separate folders and never change each other
  change     a stored package or a program that changed afterwards is refused, again without running Vanilla
  update     a new version is a separate package that needs its own approval; the previous one stays selectable (rollback)
  catalog    an official entry is matched by the canonical disc identity and installed through the ordinary sheet
  remove     removing a mod keeps the viewer's settings, every save and Vanilla's program; the user's disc, BIOS and package files are never changed

Skipped (exit 77) without SDL3 or off Linux. Every launched program ends by its scripted quit and the window by a timeout.
usage: launcher_sega_cd_mods_gui_test.py <Segarecomp> <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

import launcher_sega_cd_gui_test as scd   # the Sega CD window runner (it reads the same arguments)

SEGARECOMP, CC, ROOT = scd.SEGARECOMP, scd.CC, scd.ROOT
EXAMPLES = ROOT / "platforms/sega-cd/sdk/examples"
REPOSITORY = "https://github.com/marinocg/segarecomp-patches"
OPEN = ["frames 12", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details"]
BUILD = ["build", "frames 6", "expect scd_building=1", "wait_scd", "frames 20", "expect scd_building=0"]
FAILED = ["build", "frames 6", "wait_scd", "frames 20", "expect scd_building=0"]   # it may be over before the first look
PLAY = ["play", "frames 4", "wait_scd", "wait_play_end", "frames 12"]
PLAY_ALL = PLAY + ["scd_record on"] + PLAY + ["scd_record off"]   # a recorded session keeps no save and offers no states: a plain one first
check = scd.check


def expect(**kw):
    return ["expect %s=%s" % (k, v) for k, v in kw.items()]


def install(package):
    return ["patch_pick %s" % package, "frames 4", "wait_scd", "frames 8"]


CONFIRM = ["patch_confirm", "frames 4", "wait_scd", "frames 10"]


def sha(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def tree(folder):
    """{relative name: digest} of the files below a folder ({} when it does not exist)."""
    folder = pathlib.Path(folder)
    return {str(p.relative_to(folder)): sha(p) for p in sorted(folder.rglob("*")) if p.is_file() and not p.is_symlink()}


def manifest_of(package):
    with zipfile.ZipFile(package) as z:
        data = z.read("manifest.json")
    return json.loads(data), hashlib.sha256(data).hexdigest()


def catalog_entry(package, capabilities):
    m, identity = manifest_of(package)
    return {"id": m["id"], "version": m["version"], "name": m["name"], "platform": "sega-cd", "source_identity_kind": "disc-image-identity", "bios_requirement": "required", "game": "Synthetic disc",
            "game_path": "patches/sega-cd/synthetic", "source_path": "patches/sega-cd/synthetic/one", "release": "v1.0.0", "schema_version": 3, "native_abi": 2, "capabilities": capabilities,
            "trust": "trusted-native-source", "executable_code": True, "package_sha256": sha(package), "package_size": package.stat().st_size, "package_identity": identity,
            "images": [{"label": "fixture", "sha256": m["source"]["disc_identity"]}], "license": m["license"], "evidence_tier": "synthetic-only", "gameplay": "Unchanged",
            "supported_scope": "A synthetic fixture mod for the launcher tests.", "limitations": ["Synthetic only: no real game is involved."],
            "source_revision": {"repository": REPOSITORY, "commit": "a" * 40}, "build": {"writer": "segarecomp mod pack", "writer_ref": "b" * 40, "deterministic": True},
            "asset": {"name": m["id"] + ".segapatch", "url": REPOSITORY + "/releases/download/v1.0.0/" + m["id"] + ".segapatch"}}


def main():
    if sys.platform != "linux" or scd.build_driver.find_sdl3() is None:
        print("SKIP: SDL3 or a Linux host is not available")
        return 77
    with tempfile.TemporaryDirectory(prefix="scd-mods-gui-") as tmp:
        tmp = pathlib.Path(tmp)
        fixture = tmp / "fx"
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_game", "--out", str(fixture)], check=True, capture_output=True)
        bios, cue = fixture / "bios.bin", fixture / "disc/disc.cue"
        home = scd.common.stage_launcher_package(tmp / "package", SEGARECOMP, CC, os.environ.get("SDL3_PREFIX", "/usr"))
        if not (home / "runtime/third_party").exists():
            (home / "runtime/third_party").symlink_to(ROOT / "third_party")   # the Luau VM sources of a script mod
        enhanced_toml = (EXAMPLES / "gameplay-native/mod.toml").read_text()
        present_toml = (EXAMPLES / "widescreen-native/mod.toml").read_text()

        def field(text, name):
            return next(l.split('"')[1] for l in text.splitlines() if l.startswith(name))

        disc_id, bios_id = field(enhanced_toml, "disc_identity"), field(enhanced_toml, "sha256s")
        present_toml = present_toml.replace(field(present_toml, "disc_identity"), disc_id).replace(field(present_toml, "sha256s"), bios_id).replace('license = "CC0-1.0"', 'license = "MIT"')   # a license the catalog admits

        def pack(name, example, text):
            project = tmp / "projects" / name
            shutil.copytree(EXAMPLES / example, project)
            (project / "mod.toml").write_text(text)
            out = tmp / (name + ".segapatch")
            done = subprocess.run([SEGARECOMP, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0, done.stdout + done.stderr
            return out

        present = pack("present", "widescreen-native", present_toml)
        enhanced = pack("enhanced", "gameplay-native", enhanced_toml)
        script = pack("script", "gameplay", (EXAMPLES / "gameplay/mod.toml").read_text())
        present2 = pack("present2", "widescreen-native", present_toml.replace('version = "1.0.0"', 'version = "1.1.0"'))
        wrong_disc = pack("wrong-disc", "widescreen-native", (EXAMPLES / "widescreen-native/mod.toml").read_text())
        wrong_bios = pack("wrong-bios", "widescreen-native", present_toml.replace(bios_id, "0" * 64))
        ids = {p.stem: manifest_of(p)[1] for p in (present, enhanced, script, present2)}
        originals = {str(p): sha(p) for p in [bios, *sorted((fixture / "disc").iterdir()), present, enhanced, script, present2]}

        keys = tmp / "keys.txt"
        keys.write_text("3 down Right\n11 up Right\n20 down F5\n21 up F5\n60 quit x\n")
        server = tmp / "server"
        server.mkdir()
        base = {"SEGARECOMP_HOME": str(home), "SEGARECOMP_SCD_BUILD_ARGS": "--budget 3000000", "SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys), "SEGARECOMP_CATALOG_FIXTURE": str(server)}
        lib = tmp / "m"

        def window(name, steps, **extra):
            trace, _ = scd.run_window(tmp, "m", steps + ["quit"], dict(base, **extra), timeout=900)   # a mod with disc edits is two builds
            bad = [l for l in trace if l.startswith("expect FAIL")]
            good, wanted = sum(l.startswith("expect ok") for l in trace), sum(l.startswith("expect ") for l in steps)
            check(not bad and good == wanted, "%s: every expectation held (%s)" % (name, bad or "%d of %d" % (good, wanted)))
            if bad or good != wanted:
                print("\n".join(trace[-60:]))
            return trace

        def stored(package):
            return lib / "patches" / (ids[package] + ".segapatch")

        def started(trace, variant):
            """The variants the window started a program for."""
            runs = [l for l in trace if l.startswith("scd=run_started windowless=0")]
            return bool(runs) and all(("variant=modded" in l) == (variant == "modded") for l in runs)

        # ---- Vanilla: the reference every later step must leave as it is ----
        window("vanilla", ["frames 8", *scd.add(bios, cue)] + expect(mods_available=1, patches=0, variant="vanilla") + BUILD + expect(scd_state="Ready to play", can_play=1)
               + PLAY_ALL + expect(scd_recordings=1))
        game = next((lib / "sega-cd").glob("*"))
        vanilla = {k: v for k, v in tree(game).items() if not k.startswith("run.log")}
        check(any(k.startswith("recordings/") for k in vanilla) and any(k.startswith("states/") for k in vanilla) and "backup-ram.bin" in vanilla,
              "vanilla: the run left a recording, a save state and the backup RAM (%s)" % sorted(k for k in vanilla if not k.startswith("build/")))
        vanilla_data = {k: v for k, v in vanilla.items() if not k.startswith("build/")}

        def vanilla_intact(label):
            now = tree(game)
            changed = sorted(k for k, v in vanilla.items() if now.get(k) != v and k != "last-report.json")
            check(not changed, "%s: Vanilla's program, saves, states and recordings are unchanged (%s)" % (label, changed or "ok"))

        # ---- compatibility: refused with the reason, nothing stored ----
        for label, package, notice in (("another disc", wrong_disc, "This mod was"), ("another BIOS", wrong_bios, "This mod nee")):
            trace = window("refused, " + label, OPEN + install(package) + expect(modal=1, patch_notice=notice, refusal=1) + ["key Escape", "frames 6"] + expect(modal=0, patches=0, can_play=1))
            check("patch=installed" not in trace and not list((lib / "patches").glob("*.segapatch")), "refused, %s: nothing is stored" % label)

        # ---- approval ----
        trace = window("declined", OPEN + install(present) + expect(modal=1, modal_code=1) + ["patch_cancel", "frames 8"] + expect(modal=0, patches=0, variant="vanilla"))
        check("patch=declined_approval" in trace and not stored("present").exists(), "declined: native code that is not approved is not stored")
        window("approved", OPEN + install(present) + expect(modal=1, modal_code=1) + CONFIRM + expect(modal=0, patches=1, variant="patched", mod_status="selected_needs_preparation", can_play=0))
        check(stored("present").is_file() and sha(stored("present")) == sha(present), "approved: the stored copy is byte for byte the verified package")
        window("two more", OPEN + install(enhanced) + expect(modal=1, modal_code=1) + CONFIRM + install(script) + expect(modal=1, modal_code=0) + CONFIRM
               + expect(patches=3, mod_status="installed,installed,selected_needs_preparation", variant="patched"))

        broken = {"SEGARECOMP_SCD_BUILD_ARGS": "--budget 3000000 --cc-arg -include --cc-arg fixture_missing.h"}   # every compile fails
        # ---- selection and a failed build: never Vanilla instead ----
        trace = window("failed build", OPEN + ["variant patched", "frames 20"] + expect(variant="patched", mod_status="selected_needs_preparation,installed,installed", can_play=0, vanilla_ready=1)
                       + ["play", "frames 12"] + expect(playing=0) + FAILED + expect(can_play=0, variant="patched") + ["play", "frames 12"] + expect(playing=0),
                       **broken)
        failure = next((l for l in trace if l.startswith("build=failed platform=sega-cd")), "")
        check(not any(l.startswith("scd=run_started") for l in trace) and "compiling" in failure, "failed build: reported with its reason, and no program was started (%s)" % failure[:300])
        trace = window("failed build with disc edits", OPEN + ["variant patched=1", "frames 20"] + FAILED + expect(can_play=0, variant="patched") + ["play", "frames 12"] + expect(playing=0) + ["variant patched", "frames 8"], **broken)
        failure = next((l for l in trace if l.startswith("build=failed platform=sega-cd")), "")
        check(not any(l.startswith("scd=run_started") for l in trace) and "compiling" in failure, "failed build with disc edits: the same (%s)" % failure[:300])
        leftover = sorted(p.name for p in (game / "variants" / ids["enhanced"][:32] / "build.failed").iterdir())
        check(leftover and all(n.endswith((".log", ".json")) for n in leftover), "failed build with disc edits: only its logs are kept, no copy of the disc (%s)" % leftover)
        # The cancel must land while the build runs: every compiler call of this build first waits 20 s (on a fast host the fixture otherwise finishes within the 30 frames before the cancel)
        slow_cc = tmp / "slow-zig"
        slow_cc.write_text('#!/bin/sh\nsleep 20\nexec "%s" "$@"\n' % (home / "toolchain" / "zig"))
        slow_cc.chmod(0o755)
        trace = window("cancelled build", OPEN + ["build", "frames 30"] + expect(scd_building=1) + ["cancel_build", "wait_scd", "frames 10"] + expect(scd_building=0, can_play=0, variant="patched"),
                       SEGARECOMP_SCD_BUILD_ARGS="--budget 3000000 --cc " + str(slow_cc))
        check("build=cancelled platform=sega-cd" in "\n".join(trace), "cancelled build: the trace shows it")
        vanilla_intact("after a failed and a cancelled Modded build")

        # ---- each mod is built and played ----
        def variant_dir(name):
            return game / "variants" / ids[name][:32]

        def player_data(name):
            return {k: v for k, v in tree(variant_dir(name)).items() if k.startswith(("recordings/", "states/")) or k == "backup-ram.bin"}

        kept = {}
        for index, name in enumerate(("present", "enhanced", "script")):
            select = "variant patched" + ("=%d" % index if index else "")
            trace = window("build and play " + name, OPEN + [select, "frames 20"] + expect(variant="patched", can_play=0) + BUILD + expect(scd_state="Ready to play", can_play=1, scd_recordings=0) + PLAY_ALL
                           + expect(scd_recordings=1))
            check(started(trace, "modded"), "%s: the Modded program was started (%s)" % (name, [l for l in trace if l.startswith("scd=run")]))
            folder = variant_dir(name)
            log = (folder / "run.log").read_text(errors="replace") if (folder / "run.log").exists() else ""
            check("MOD_LOADED" in log and ids[name] in log, "%s: the program loaded exactly this package" % name)
            changed = folder / "build/disc-overlay.bin"
            track = next((fixture / "disc").glob("*.bin")).stat().st_size
            check(changed.is_file() == (name != "present") and not (folder / "build/disc").exists() and not (folder / "build/vanilla").exists()
                  and not [f for f in folder.rglob("*.bin") if f.is_file() and f.stat().st_size == track], "%s: %s" % (name, "no overlay for a package without disc edits" if name == "present" else "keeps an overlay over the user's disc, no patched copy"))
            kept[name] = player_data(name)
            check("backup-ram.bin" in kept[name] and any(k.startswith("states/") for k in kept[name]) and any(k.startswith("recordings/") for k in kept[name]),
                  "%s: its saves, states and recordings are in its own folder (%s)" % (name, sorted(kept[name])))
            vanilla_intact("after " + name)
        check(all(player_data(n) == kept[n] for n in kept), "isolation: no mod's play changed another mod's data")
        trace = window("back to Vanilla", OPEN + ["variant vanilla", "frames 20"] + expect(variant="vanilla", can_play=1, scd_recordings=1, mod_status="installed_prepared,installed_prepared,installed_prepared") + PLAY)
        check(started(trace, "vanilla") and all(player_data(n) == kept[n] for n in kept), "isolation: playing Vanilla starts Vanilla and leaves every mod's data")
        vanilla = {k: v for k, v in tree(game).items() if not k.startswith(("run.log", "variants/"))}

        # ---- the game's build mode reaches a disc-edit build; a rebuild that cannot be made says why and keeps this mod's own previous program ----
        trace = window("rebuild file-first", OPEN + ["variant patched=1", "frames 20", "scd_mode file_first", "frames 6"] + FAILED + expect(can_play=1, variant="patched") + PLAY)
        check(started(trace, "modded") and any(l.startswith("build=failed platform=sega-cd message=File-first build failed") for l in trace),
              "rebuild file-first: the mode reaches the build, which says this disc cannot be inventoried; the previous Modded program plays (%s)" % [l for l in trace if l.startswith("build=")])
        trace = window("rebuild optimized", OPEN + ["variant patched=1", "frames 20", "scd_mode optimized", "frames 6"] + FAILED + expect(can_play=1, variant="patched")
                       + ["scd_mode compatibility", "variant vanilla", "frames 10"])
        check(any("Optimized build is not available for a mod that edits the disc" in l for l in trace), "rebuild optimized: refused with its reason for a mod with disc edits")
        kept["enhanced"] = player_data("enhanced")

        # ---- a changed stored package, a changed program, a missing approval: refused, and Vanilla does not run ----
        def blocked(label, want):
            trace = window(label, OPEN + ["variant patched", "frames 20", "play", "frames 4", "wait_scd", "frames 20"] + expect(playing=0, variant="patched"))
            check(not any(l.startswith("scd=run_started") for l in trace) and any(want in l for l in trace), "%s: refused with its reason, nothing was started (%s)" % (label, [l for l in trace if "refus" in l]))

        good = stored("present").read_bytes()
        stored("present").write_bytes(present2.read_bytes())
        blocked("changed package", "mod_package_changed")
        stored("present").write_bytes(good)
        program = variant_dir("present") / "build/program-viewer"
        good, stamp = program.read_bytes(), program.stat()

        def restore_program():   # the same bytes and time stamp: the next step sees the program exactly as it was built
            program.write_bytes(good)
            os.utime(program, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        program.write_bytes(good + b"\0")
        trace = window("changed program", OPEN + ["variant patched", "frames 20", "play", "frames 4", "wait_scd", "frames 20"] + expect(playing=0, can_play=0, scd_refusal="program_changed"))
        check(not any(l.startswith("scd=run_started") for l in trace), "changed program: nothing was started")
        # SEG-148-T016: any other program in this mod's place is the same refusal: the original game's, another mod's, or one of the same size
        for label, other in (("the original game's program", game / "build/program-viewer"), ("another mod's program", variant_dir("enhanced") / "build/modded/program-viewer"), ("a same-size changed program", None)):
            program.write_bytes(other.read_bytes() if other else good[:-1] + bytes([good[-1] ^ 1]))
            trace = window(label, OPEN + ["variant patched", "frames 20", "play", "frames 4", "wait_scd", "frames 20"] + expect(playing=0, scd_refusal="program_changed"))
            check(not any(l.startswith("scd=run_started") for l in trace), "%s: nothing was started" % label)
        restore_program()

        def flipped(path, label, index, variant_steps):
            """One byte of an input differs (same size) while the selected variant is played: the run is refused, by the launcher or by the program itself, and the original game never runs instead."""
            good = path.read_bytes()
            at = len(good) // 2 if index is None else index
            path.write_bytes(good[:at] + bytes([good[at] ^ 1]) + good[at + 1:])
            try:
                trace = window(label, OPEN + variant_steps + ["play", "frames 4", "wait_scd", "wait_play_end", "frames 20"] + expect(playing=0))
            finally:
                path.write_bytes(good)
            return trace

        trace = flipped(bios, "changed BIOS", None, ["variant patched", "frames 20"] + expect(can_play=0, scd_refusal="bios_changed"))
        check(not any(l.startswith("scd=run_started") for l in trace), "changed BIOS: nothing was started")
        # ADR 0363: the overlay is the one the build recorded, or nothing starts; a changed disc is refused by the program itself
        trace = flipped(variant_dir("enhanced") / "build/disc-overlay.bin", "changed disc overlay", None, ["variant patched=1", "frames 20"])
        check(not any(l.startswith("scd=run_started") for l in trace) and any("program_changed" in l for l in trace), "changed disc overlay: refused before launch, nothing was started (%s)" % [l for l in trace if "refus" in l])
        check(player_data("enhanced") == kept["enhanced"], "changed disc overlay: the mod's saves are unchanged")
        for label, track, steps, saves in (("same-size changed disc track under an overlay", sorted((fixture / "disc").glob("*.bin"))[0], ["variant patched=1", "frames 20"], "enhanced"),
                                           ("same-size changed disc track", sorted((fixture / "disc").glob("*.bin"))[0], ["variant patched", "frames 20"], "present")):
            trace = flipped(track, label, None, steps)
            exits = [l for l in trace if l.startswith("scd=run_exited")]
            check(started(trace, "modded") and exits and not any("code=0" in l for l in exits),
                  "%s: the mod's program refuses the disc itself, and the original game never runs instead (%s)" % (label, [l for l in trace if l.startswith("scd=run")]))
            check(player_data(saves) == kept[saves], "%s: the mod's saves are unchanged" % label)

        # SEG-148-T016: cancelling the rebuild of a prepared mod keeps that mod's own previous program
        trace = window("cancelled rebuild", OPEN + ["variant patched", "frames 20", "build", "frames 30"] + expect(scd_building=1) + ["cancel_build", "wait_scd", "frames 10"] + expect(scd_building=0, can_play=1, variant="patched") + PLAY,
                       SEGARECOMP_SCD_BUILD_ARGS="--budget 3000000 --cc " + str(slow_cc))
        check("build=cancelled platform=sega-cd" in "\n".join(trace) and started(trace, "modded"), "cancelled rebuild: the previous Modded program plays")
        kept["present"] = player_data("present")
        library = lib / "library.json"
        good = library.read_text()
        doc = json.loads(good)
        for record in doc["games"][0]["patches"]:
            if record["identity"] == ids["present"]:
                record["native_approved"] = 0
        library.write_text(json.dumps(doc))
        trace = window("unapproved", OPEN + ["variant patched", "frames 20", "play", "frames 12", "build", "frames 12"] + expect(playing=0, can_play=0, scd_building=0, scd_refusal="mod_not_approved"))
        check(not any(l.startswith("scd=run_started") for l in trace), "unapproved: nothing was started")
        library.write_text(good)

        # ---- update and rollback ----
        before = player_data("present")
        window("update", OPEN + install(present2) + expect(modal=1, modal_code=1) + CONFIRM + expect(patches=4) + ["variant patched=3", "frames 20"] + expect(variant="patched", can_play=0)
               # SEG-148-T016: the selection cannot move while a build runs: one operation keeps the identity it was started with
               + ["build", "frames 6"] + expect(scd_building=1) + ["variant vanilla", "frames 6"] + expect(variant="patched") + ["wait_scd", "frames 20"] + expect(scd_building=0, variant="patched", can_play=1))
        check((variant_dir("present2") / "build/program-viewer").is_file() and player_data("present") == before, "update: the build went to the mod it was started for")
        trace = window("rollback", OPEN + ["variant patched", "frames 20", "build", "frames 6", "wait_scd", "frames 20"] + expect(can_play=1) + PLAY)
        check(started(trace, "modded") and ids["present"] in (variant_dir("present") / "run.log").read_text(errors="replace"), "rollback: the previous version plays again")
        kept["present"] = player_data("present")

        # ---- removal ----
        settings = lib / "viewer-settings.cfg"   # the file the launcher hands to every viewer it starts
        if not settings.exists():
            settings.write_text("video.scanlines=0\n")
        before = sha(settings)
        window("remove", OPEN + ["patch_remove 0", "frames 10"] + expect(modal=1) + ["patch_confirm delete", "wait_idle", "frames 20"] + expect(modal=0, patches=3, variant="vanilla", can_play=1))
        check(not stored("present").exists() and not (variant_dir("present") / "build").exists(), "remove: the package and its build are gone")
        check(settings.exists() and sha(settings) == before and player_data("present") == kept["present"], "remove: presentation settings and the mod's own saves are kept")
        check(all(tree(game).get(k) == v for k, v in vanilla.items() if k != "last-report.json"), "remove: Vanilla's program and data are unchanged")
        check(all((variant_dir(n) / "build").is_dir() for n in ("enhanced", "script", "present2")), "remove: the other mods stay prepared")

        # ---- the official catalog, matched by the canonical disc identity ----
        capabilities = manifest_of(present)[0].get("capabilities", [])
        mine = catalog_entry(present, capabilities)
        other = dict(catalog_entry(wrong_disc, capabilities), id="scd-fixture-other-disc", game=mine["game"], license="MIT")
        other["asset"] = {"name": other["id"] + ".segapatch", "url": REPOSITORY + "/releases/download/v1.0.0/" + other["id"] + ".segapatch"}
        (server / "index-4.json").write_text(json.dumps({"catalog_format": 3, "packages": [mine, other]}))
        shutil.copyfile(present, server / (mine["id"] + ".segapatch"))
        clean = OPEN + ["patch_remove 2", "frames 10"] + expect(modal=1) + ["patch_confirm delete", "wait_idle", "frames 20"] + expect(patches=2)   # 1.1.0 would make 1.0.0 an older version
        trace = window("catalog", clean + ["details_tab mods", "frames 6", "catalog_open game", "catalog_refresh", "catalog_wait", "frames 8"] + expect(catalog_entries=1, catalog_status="not_installed")
                       + ["catalog_back", "frames 8"] + expect(mod_offers=mine["id"]) + ["mod_offer_install 0", "catalog_wait", "wait_scd", "frames 12"] + expect(modal=1, modal_code=1, patches=2) + CONFIRM
                       + expect(modal=0, patches=3, mod_offers="-"))
        check("patch=installed" in trace and stored("present").is_file(), "catalog: the verified download is installed after its approval")
        requests = (server / "requests.log").read_text()
        check(other["id"] not in requests, "catalog: the package of another disc was never downloaded")

        changed = sorted(p for p, digest in originals.items() if sha(p) != digest)
        check(not changed and not (set(p.name for p in (fixture / "disc").iterdir()) - {pathlib.Path(p).name for p in originals}), "the user's disc, BIOS and package files were never changed (%s)" % (changed or "ok"))
        check(vanilla_data.keys() <= tree(game).keys(), "Vanilla's player data is still there")
    print("launcher_sega_cd_mods_gui_test: every section ran")
    print("%d failures" % len(scd.failures))
    return 1 if scd.failures else 0


if __name__ == "__main__":
    sys.exit(main())
