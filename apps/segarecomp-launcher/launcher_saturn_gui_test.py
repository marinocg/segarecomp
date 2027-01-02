#!/usr/bin/env python3
"""ADR 0390: Saturn games in the launcher, on the real window with the product and game doubles and a synthetic disc.

One disc is one game whether it is added as ISO, CUE or CHD; its recompilation map is found without a question (beside the disc, then in the official
catalog, whose documents are checked by digest); the BIOS image is asked for once and only the exact one is accepted; the build and the program receive
exactly these files; a disc without a map says so and builds nothing. A mod (ADR 0403) is made for one disc and BIOS, is built and saved apart from the original,
and goes without a trace. The official catalog offers one for that disc, on the Mods tab and the Mods page (ADR 0415).
"""

import copy
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

from launcher_import_review_gui_test import Profile
from launcher_mods_gui_test import press, seek

ROOT = pathlib.Path(sys.argv[4])
sys.path.insert(0, str(ROOT / "tests"))
import chd_test  # noqa: E402
import saturn_native_test  # noqa: E402

FIRMWARE = bytes(range(256)) * 2048


def sha(data):
    return hashlib.sha256(bytes(data)).hexdigest()


def map_document(disc, firmware=FIRMWARE):
    return {"format": "segarecomp-recompilation-map", "schema": 1, "platform": "saturn", "identity": {"disc": sha(disc), "firmware": sha(firmware)},
            "provenance": {"tool": "test", "tool_version": "1", "human_reviewed": False, "evidence": "static-proven"},
            "sources": [{"id": "ip", "kind": "system-area", "size": "0x800", "sha256": sha(disc[:2048])}],
            "stages": [{"images": [{"base": "0x6002000", "segments": [{"source": "ip", "offset": "0x0", "length": "0x800"}], "sha256": sha(disc[:2048])}], "roots": ["0x6002100"]}]}


def write_disc(folder, disc):
    folder.mkdir()
    (folder / "game.iso").write_bytes(disc)
    (folder / "game.cue").write_text('FILE "game.iso" BINARY\n TRACK 01 MODE1/2048\n INDEX 01 00:00:00\n')
    frames = [bytes(16) + bytes(disc[i:i + 2048]) + bytes(288) for i in range(0, len(disc), 2048)]
    (folder / "game.chd").write_bytes(chd_test.image(frames, ["cdlz", "cdzl", "stored"])[0])


def mods(p, disc, env, args_log, run_log, expect, check):
    """A mod: refused for another disc or BIOS, then installed, built and played with a save of its own; the original stays as it was."""
    def pack(name, disc_id, bios_id):
        project = p.dir / name
        shutil.copytree(ROOT / "platforms/saturn/sdk/examples/widescreen-hud", project)
        text = (project / "mod.toml").read_text()
        (project / "mod.toml").write_text(text.replace("1" * 64, disc_id).replace("2" * 64, bios_id))
        done = subprocess.run([sys.argv[5], "mod", "pack", project, "--out", p.dir / (name + ".segapatch")], capture_output=True, text=True, timeout=60)
        if done.returncode:
            raise SystemExit(f"{name}: {done.stdout} {done.stderr}")
        return p.dir / (name + ".segapatch"), json.loads(done.stdout)["package_identity"]
    details = ["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "details_tab mods", "frames 6"]
    for name, ids, text in (("other-disc", ("3" * 64, sha(FIRMWARE)), "made for a different disc"), ("other-bios", (sha(disc), "3" * 64), "needs a different BIOS")):
        trace = p.run([*details, f"patch_pick {pack(name, *ids)[0]}", "frames 12", "expect modal=1", "expect refusal=1", f"expect modal_has={text}", "key Escape", "frames 6", "expect patches=0", "quit"], env)
        check(name, trace, 5)
    package, identity = pack("hud", sha(disc), sha(FIRMWARE))
    original = [(f, f.read_bytes()) for f in sorted(p.builds()[0].rglob("*")) if f.is_file()]
    args_log.unlink(), run_log.unlink()
    trace = p.run([*details, f"patch_pick {package}", "frames 14", "expect modal=1", "patch_confirm", "frames 20", "expect patches=1", "expect variant=patched", "build",
                   "frames 10", "map wait", "wait_idle", "frames 40", "expect build_outcome=ok", "expect can_play=1", "play", "wait_idle", "frames 30", "quit"], env)
    check("mod", trace, 6)
    built = args_log.read_text().split() if args_log.exists() else []
    expect("--mod-package" in built and built[built.index("--mod-identity") + 1] == identity and pathlib.Path(built[built.index("--mod-package") + 1]).read_bytes() == package.read_bytes(),
           f"the build did not get the approved package: {built}")
    ran = run_log.read_text().splitlines() if run_log.exists() else []
    expect(f"--backup={p.lib / 'saves' / 'saturn' / sha(disc) / 'mods' / identity / 'backup.sav'}" in ran, f"the mod does not play with its own save: {ran}")
    # ADR 0435: a mod that only edits the disc is turned on beside it, and both are built into one program that starts with a copy of the save.
    text = p.dir / "text"
    (text / "disc").mkdir(parents=True)
    (text / "disc/new.bin").write_bytes(b"TEXT")
    (text / "mod.toml").write_text(f"""[mod]\nid = "text"\nversion = "1.0.0"\nname = "Text"\nlicense = "CC0-1.0"\n[target]\nplatform = "saturn"\ndisc_identity = "{sha(disc)}"
[bios]\nrequirement = "digest"\nsha256s = ["{sha(FIRMWARE)}"]\n[[source]]\nkind = "disc-extent-edit"\npath = "disc/new.bin"\ntarget = 0\niso_file = "/BOOT.BIN;1"\nstart = 0\noriginal_sha256 = "{sha(b'abcd')}"\n""")
    told = json.loads(subprocess.check_output([sys.argv[5], "mod", "pack", text, "--out", p.dir / "text.segapatch"], timeout=60))
    saves = p.lib / "saves" / "saturn" / sha(disc) / "mods"
    (saves / identity).mkdir(parents=True, exist_ok=True)
    (saves / identity / "backup.sav").write_bytes(b"my save")
    args_log.unlink(), run_log.unlink()
    trace = p.run([*details, f"patch_pick {p.dir / 'text.segapatch'}", "frames 14", "expect modal=1", "patch_confirm", "frames 20", "expect patches=2", "expect mods_on=2", "build",
                   "frames 10", "map wait", "wait_idle", "frames 40", "expect build_outcome=ok", "expect can_play=1", "play", "wait_idle", "frames 30", "quit"], env)
    check("two mods", trace, 6)
    built = args_log.read_text().split() if args_log.exists() else []
    expect([built[i + 1] for i, a in enumerate(built) if a == "--mod-identity"] == [identity, told["package_identity"]], f"the build did not get both mods: {built}")
    ran = [line for line in run_log.read_text().splitlines() if line.startswith("--backup=")] if run_log.exists() else []
    expect(len(ran) == 1 and identity not in ran[0] and pathlib.Path(ran[0][9:]).read_bytes()[:7] == b"my save", f"the set does not start with the save: {ran}")
    trace = p.run([*details, "expect mods_on=2", "mod_off 0", "frames 10", "expect mods_on=1", "mod_on 0", "frames 10", "expect mods_on=2", "expect can_play=1", "patch_remove 1", "frames 10", "patch_confirm", "frames 20",
                   "expect patches=1", "expect mods_on=1", "expect can_play=1", "quit"], env)
    check("one of two mods", trace, 8)
    trace = p.run([*details, "variant vanilla", "frames 10", "expect can_play=1", "patch_remove 0", "frames 10", "patch_confirm", "frames 20", "expect patches=0", "expect can_play=1", "quit"], env)
    check("mod removed", trace, 4)
    expect(all(f.is_file() and f.read_bytes() == data for f, data in original), "a mod changed the original's program")


def catalog(p, disc, env, package, check):
    """The official catalog (format 4) lists a script made for this disc and one for another: only the first is offered, and Install brings it in."""
    from launcher_catalog_gui_test import entry_for
    server = p.dir / "server"
    server.mkdir()

    def listed(file, name):
        e = entry_for(file, "Synthetic disc")
        e.update({"name": name, "platform": "saturn", "source_identity_kind": "disc-image-identity", "bios_requirement": "required", "trust": "trusted-luau-source"})
        del e["native_abi"]
        return e
    mine, other = listed(package, "Mine"), listed(p.dir / "other-disc.segapatch", "Other")
    other["id"], other["images"] = "other-hud", [{"label": "Other", "sha256": "3" * 64}]
    other["asset"] = {key: value.replace(mine["id"], other["id"]) for key, value in other["asset"].items()}
    (server / "index-4.json").write_text(json.dumps({"catalog_format": 4, "packages": [mine, other]}))
    shutil.copy(package, server / mine["asset"]["name"])
    env = dict(env, SEGARECOMP_CATALOG_FIXTURE=str(server))
    details = ["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "details_tab mods", "frames 6"]
    trace = p.run([*details, "online_catalog 1", "catalog_refresh", "catalog_wait", "frames 12", "expect catalog_state=fresh", f"expect mod_offers={mine['id']}", "catalog_open game", "frames 12",
                   "expect catalog_entries=1", "expect catalog_status=not_installed", "catalog_only 0", "mods_tab 1", "frames 6", "expect catalog_entries=2", "expect catalog_status=not_installed,no_match",
                   "catalog_back", "frames 8", "mod_offer_install 0", "catalog_wait", "frames 14", "expect modal=1", "expect modal_has=includes Luau scripts", "patch_confirm", "frames 20", "expect patches=1",
                   "expect mod_offers=-", "expect variant=patched", "quit"], env)
    check("official catalog", trace, 12)


def finish(failures):
    print("\n".join(failures) if failures else "saturn launcher flow: ok")
    return 1 if failures else 0


def main():
    exe, fake_cli, fake_game = sys.argv[1:4]
    failures = []

    def expect(condition, message):
        if not condition:
            failures.append(message)

    def check(name, trace, expected):
        failures.extend(f"{name}: {line}" for line in trace if line.startswith("expect FAIL"))
        ok = sum(1 for line in trace if line.startswith("expect ok"))
        if ok != expected:
            failures.append(f"{name}: {ok} of {expected} expectations ran: {trace!r}")

    disc = bytes(saturn_native_test.media())
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)

        # 1. The CHD with a map beside it: recognised, prepared after the one BIOS question, played with the disc track, the BIOS and a save of its own.
        p = Profile(tmp, "beside", exe, fake_cli, fake_game)
        write_disc(p.dir / "disc", disc)
        (p.dir / "disc" / "other.map.json").write_text(json.dumps(map_document(b"another disc" * 512)))
        (p.dir / "disc" / "game.map.json").write_text(json.dumps(map_document(disc)))
        bios, wrong = p.dir / "bios.bin", p.dir / "wrong.bin"
        bios.write_bytes(FIRMWARE)
        wrong.write_bytes(bytes(524288))
        args_log, run_log = p.dir / "build-args.log", p.dir / "run-args.log"
        # The BIOS question opens a file chooser; the system one on macOS blocks the window until somebody answers it.
        env = {"FAKE_BUILD_ARGS_LOG": str(args_log), "FAKE_GAME_ARGS_LOG": str(run_log), "SEGARECOMP_FILE_PICKER": "builtin"}
        # ADR 0404: the review already asks for it, and takes only a version Segarecomp knows: a wrong file is not remembered. Closing it changes nothing.
        trace = p.run([f"import_files {p.dir / 'disc' / 'game.chd'}", "wait_import", "frames 6", "expect review=valid", "pad_attach", "frames 20"] + seek("add_saturn_bios", "dpad_down", 12) + press("south") +
                      ["frames 4", "expect modal_title=Add your Saturn BIOS", f"import_files {bios}", "frames 4", "expect modal=1", "expect modal_has=not a Saturn BIOS version Segarecomp knows",
                       "key Escape", "frames 4", "expect modal=0", "expect library_size=0", "quit"], env)
        check("the review's BIOS step", trace, 7)
        trace = p.run([f"import_files {p.dir / 'disc' / 'game.chd'}", "wait_import", "frames 6", "expect review=valid", "review_prepare", "frames 10", "map wait", "frames 10",
                       "expect library_size=1", "expect build_count=0", "expect modal_title=One more file: your Saturn BIOS", f"saturn_firmware {wrong}", "frames 4", "expect modal_title=One more file: your Saturn BIOS",
                       "expect modal_has=This is not the BIOS version this game needs", f"import_files {p.dir / 'disc' / 'game.cue'}", "frames 4", "expect modal_has=exactly 512 KiB",
                       "key Escape", "wait_idle", "frames 10", "expect modal=0", "expect main_action=Add BIOS", "main_action game", "frames 4", "expect modal=1",
                       f"import_files {bios}", "wait_idle", "frames 60", "expect build_outcome=ok", "expect main_action=Play", "quit"], env)   # it was asked to play, so the finished build starts by itself
        check("beside the disc", trace, 12)
        for line in ("map=lookup", "map=beside", "saturn=firmware_needed", "saturn=firmware_refused", "saturn=firmware_later", "saturn=firmware_accepted", "build=started", "run=started"):
            expect(any(t.startswith(line) for t in trace), f"beside the disc: no {line}: {trace!r}")
        games = p.catalog()
        expect(len(games) == 1 and games[0]["platform"] == "saturn" and games[0]["sha256"] == sha(disc), f"wrong library entry: {games}")
        expect(json.loads((p.lib / "library.json").read_text())["schema"] == 6, "a library with a Saturn game must not be opened for writing by an older release")
        built = args_log.read_text().split()
        installed = p.lib / "maps" / "saturn" / (sha((p.dir / "disc" / "game.map.json").read_bytes()) + ".json")
        expect(built[built.index("--disc") + 1] == str(p.dir / "disc" / "game.chd") and built[built.index("--firmware") + 1] == str(bios) and
               built[built.index("--map") + 1] == str(installed), f"the build received other inputs: {built}")
        ran = run_log.read_text().splitlines() if run_log.exists() else []
        save = p.lib / "saves" / "saturn" / sha(disc) / "backup.sav"
        expect(len(p.builds()) == 1 and ran == [str(bios), str(p.builds()[0] / "disc.track"), "--clock-set", f"--backup={save}"], f"the program received {ran}")

        if sys.argv[6:] == ["mods"]:
            mods(p, disc, env, args_log, run_log, expect, check)
            catalog(p, disc, env, p.dir / "hud.segapatch", check)
            return finish(failures)

        # The same disc from its CUE sheet or ISO is the same game: nothing is added.
        for name in ("game.cue", "game.iso"):
            trace = p.run([f"import_files {p.dir / 'disc' / name}", "wait_import", "frames 6", "expect review=duplicate", "expect library_size=1", "quit"])
            check(name, trace, 2)

        # A second disc needing the same BIOS is not asked about it again; its map comes from the official catalog.
        second = bytearray(disc)
        second[-1] ^= 1
        write_disc(p.dir / "second", bytes(second))
        served = p.dir / "served"
        served.mkdir()
        document = json.dumps(map_document(bytes(second))).encode()
        (served / f"{sha(document)}.json").write_bytes(document)
        index = {"format": 1, "platform": "saturn", "maps": [{"disc_sha256": sha(second), "firmware_sha256": sha(FIRMWARE), "map_sha256": sha(document)}]}
        (served / "index.json").write_text(json.dumps(index))
        trace = p.run([f"import_files {p.dir / 'second' / 'game.iso'}", "wait_import", "frames 6", "review_prepare", "frames 10", "map wait", "frames 4", "wait_idle", "frames 40",
                       "expect build_outcome=ok", "expect library_size=2", "quit"], dict(env, SEGARECOMP_CATALOG_FIXTURE=str(served)))
        check("official catalog", trace, 2)
        expect(not any(t.startswith("saturn=firmware_needed") for t in trace) and len(p.builds()) == 2, f"the BIOS was asked for again: {trace!r}")
        expect((served / "requests.log").read_text().splitlines() == [f"https://marinocg.github.io/segarecomp-patches/maps/saturn/{n}" for n in ("index.json", f"{sha(document)}.json")],
               "unexpected catalog requests")

        # A corrected map in the catalog replaces the installed one at the next build. Without a connection the installed one is used.
        corrected = map_document(bytes(second))
        corrected["provenance"]["tool_version"] = "2"
        newer = json.dumps(corrected).encode()
        (served / f"{sha(newer)}.json").write_bytes(newer)
        index["maps"][0]["map_sha256"] = sha(newer)
        (served / "index.json").write_text(json.dumps(index))
        for source, name in ((str(served), "newer"), (str(p.dir / "nowhere"), "offline")):
            given = {}
            for card in (0, 1):   # both games: the first keeps the map beside its disc
                args_log.unlink(missing_ok=True)
                trace = p.run(["frames 10", f"focus_card {card}", "frames 4", "key Return", "frames 8", "expect page=details", "build", "frames 10", "map wait", "frames 4", "wait_idle",
                               "frames 40", "expect build_outcome=ok", "quit"], dict(env, SEGARECOMP_CATALOG_FIXTURE=source))
                check(f"{name} {card}", trace, 2)
                built = args_log.read_text().split() if args_log.exists() else ["--disc", "", "--map", ""]
                given[pathlib.Path(built[built.index("--disc") + 1]).parent.name] = pathlib.Path(built[built.index("--map") + 1]).name
            expect(given == {"disc": installed.name, "second": sha(newer) + ".json"}, f"{name}: the builds used other maps: {given}")
        index["maps"][0]["map_sha256"] = sha(document)

        # A map whose bytes differ from the catalog, or none at all: a plain message, no build.
        for name, change, text in (("tampered", lambda i: None, "does not match the official SHA-256"), ("unknown", lambda i: i.update(maps=[]), "no recompilation map for it")):
            q = Profile(tmp, name, exe, fake_cli, fake_game)
            write_disc(q.dir / "disc", bytes(second))
            served = q.dir / "served"
            served.mkdir()
            listed = copy.deepcopy(index)
            change(listed)
            (served / "index.json").write_text(json.dumps(listed))
            (served / f"{sha(document)}.json").write_bytes(document + b" ")
            trace = q.run([f"import_files {q.dir / 'disc' / 'game.chd'}", "wait_import", "frames 6", "review_prepare", "frames 10", "map wait", "frames 6",
                           "expect modal_title=This game cannot be installed yet", f"expect modal_has={text}", "expect build_count=0", "quit"], {"SEGARECOMP_CATALOG_FIXTURE": str(served)})
            check(name, trace, 3)
            kept = [f.relative_to(q.lib / "maps").as_posix() for f in (q.lib / "maps").rglob("*.json")]   # the official list as last read (ADR 0413) is not a map
            expect(not q.builds() and kept == ["saturn/official.json"], f"{name}: something was built or installed: {kept}")

        # ADR 0424: nobody made a map for this disc, but its area fits a BIOS version Segarecomp has a profile of: it asks for that one and builds without a map.
        q = Profile(tmp, "automatic", exe, fake_cli, fake_game)
        american = bytearray(disc)
        american[0x40:0x4a] = b"U         "
        write_disc(q.dir / "disc", bytes(american))
        profiles = pathlib.Path(__file__).resolve().parents[2] / "platforms" / "saturn" / "firmware"
        known = (pathlib.Path(__file__).resolve().parent / "saturn.cpp").read_text().split("profiled[]")[1].split("};")[0]
        for profile in profiles.glob("*.json"):
            expect(json.loads(profile.read_text())["identity"]["firmware"] in known, f"the launcher does not know {profile.name}")
        qlog = q.dir / "build-args.log"
        env2 = dict(env, FAKE_BUILD_ARGS_LOG=str(qlog))
        trace = q.run([f"import_files {q.dir / 'disc' / 'game.chd'}", "wait_import", "frames 6", "review_prepare", "frames 10", "map wait", "frames 10", "expect build_count=0",
                       "expect modal_title=One more file: your Saturn BIOS", f"saturn_firmware {bios}", "frames 4", "expect modal_has=for US and European consoles", "quit"], env2)
        check("automatic, wrong BIOS", trace, 3)
        expect(any(t.startswith("saturn=automatic_map") for t in trace), f"no automatic map: {trace!r}")
        # The authored image stands in for the real one, whose digest no test can have: the library says where it is.
        real = next(json.loads(f.read_text())["identity"]["firmware"] for f in profiles.glob("*-u.map.json"))
        (q.lib / "saturn").mkdir(exist_ok=True)
        (q.lib / "saturn" / "index.json").write_text(json.dumps({"schema": 1, "firmware": [{"sha256": real, "path": str(bios)}]}))
        made = set()
        for mode, label in (("compatibility", "Compatibility"), ("optimized", "Optimized")):
            qlog.unlink(missing_ok=True)
            trace = q.run(["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "details_tab settings", *([f"mode {mode}"] if mode == "optimized" else []),
                           "frames 80", f"expect mode={label}", "build", "frames 10", "map wait", "frames 4", "wait_idle", "frames 40", "expect build_outcome=ok", "quit"], env2)
            check(f"automatic {mode}", trace, 3)
            built = qlog.read_text().split() if qlog.exists() else []
            expect("--map" not in built and "--mode" in built and built[built.index("--mode") + 1] == mode, f"automatic {mode}: the build received {built}")
            made.update(b.name for b in q.builds())
        expect(len(made) == 2, "the two modes share a program")

        # ADR 0433: a game on two discs is built from both, once the other one is in the library.
        q = Profile(tmp, "discs", exe, fake_cli, fake_game)
        write_disc(q.dir / "one", disc)
        write_disc(q.dir / "two", bytes(second))
        both = map_document(disc)
        both["identity"]["discs"] = [{"sha256": sha(second)}]
        (q.dir / "one" / "game.map.json").write_text(json.dumps(both))
        qlog = q.dir / "build-args.log"
        (q.lib / "saturn").mkdir(parents=True, exist_ok=True)
        (q.lib / "saturn" / "index.json").write_text(json.dumps({"schema": 1, "firmware": [{"sha256": sha(FIRMWARE), "path": str(bios)}]}))
        env3 = dict(env, FAKE_BUILD_ARGS_LOG=str(qlog), SEGARECOMP_CATALOG_FIXTURE=str(q.dir / "nowhere"))
        trace = q.run([f"import_files {q.dir / 'one' / 'game.chd'}", "wait_import", "frames 6", "review_prepare", "frames 10", "map wait", "frames 10",
                       "expect modal_title=Add the other discs", "expect build_count=0", "quit"], env3)
        check("one of two discs", trace, 2)
        expect(any(t.startswith("saturn=disc_needed number=2") for t in trace), f"the second disc was not asked for: {trace!r}")
        trace = q.run([f"import_files {q.dir / 'two' / 'game.chd'}", "wait_import", "frames 6", "review_add", "frames 10", "expect library_size=2", "quit"], env3)
        check("the other disc", trace, 1)
        trace = q.run(["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "build", "frames 10", "map wait", "frames 4", "wait_idle", "frames 40",
                       "expect build_outcome=ok", "quit"], env3)
        check("both discs", trace, 2)
        built = qlog.read_text().split() if qlog.exists() else []
        expect([built[i + 1] for i, one in enumerate(built) if one == "--disc"] == [str(q.dir / "one" / "game.chd"), str(q.dir / "two" / "game.chd")], f"both discs: the build received {built}")

        # Another console's or a damaged disc image is refused at the door.
        (p.dir / "plain.iso").write_bytes(bytes(4096))
        (p.dir / "broken.chd").write_bytes((p.dir / "disc" / "game.chd").read_bytes()[:3000])
        for name in ("plain.iso", "broken.chd"):
            trace = p.run([f"import_files {p.dir / name}", "wait_import", "frames 6", "expect review=invalid", "quit"])
            check(name, trace, 1)

    return finish(failures)


if __name__ == "__main__":
    sys.exit(main())
