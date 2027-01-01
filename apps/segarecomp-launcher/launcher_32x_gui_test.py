#!/usr/bin/env python3
"""ADR 0421: 32X games in the launcher, on the real window with the product and game doubles and an authored cartridge.

A cartridge is recognised by its header, also inside a ZIP. Its recompilation map is found without a question, beside the file or in the official catalog, and the build gets exactly these files;
the program gets the cartridge and a save file of its own. A cartridge without a map says so and builds nothing.
"""
import hashlib
import json
import pathlib
import sys
import tempfile
import zipfile

from launcher_import_review_gui_test import Profile

ROOT = pathlib.Path(sys.argv[4])
sys.path.insert(0, str(ROOT / "tests"))
import s32x_build_test  # noqa: E402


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

    rom = s32x_build_test.fix(s32x_build_test.cartridge())
    sha = hashlib.sha256(rom).hexdigest()
    document = json.dumps(s32x_build_test.document(rom)).encode()
    install = ["wait_import", "frames 6", "expect review=valid", "review_prepare", "frames 10", "map wait", "frames 4", "wait_idle", "frames 40"]
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)

        # The map lies beside the cartridge.
        p = Profile(tmp, "beside", exe, fake_cli, fake_game)
        folder = p.dir / "games"
        folder.mkdir()
        (folder / "game.32x").write_bytes(rom)
        (folder / "game.map.json").write_bytes(document)
        args_log, run_log = p.dir / "build-args.log", p.dir / "run-args.log"
        env = {"FAKE_BUILD_ARGS_LOG": str(args_log), "FAKE_GAME_ARGS_LOG": str(run_log)}
        trace = p.run([f"import_files {folder / 'game.32x'}", *install, "expect build_outcome=ok", "expect library_size=1", "quit"], env)
        check("beside", trace, 3)
        games = p.catalog()
        expect(len(games) == 1 and games[0]["platform"] == "32x" and games[0]["sha256"] == sha, f"wrong library entry: {games}")
        expect(json.loads((p.lib / "library.json").read_text())["schema"] == 7, "a library with a 32X game must not be opened for writing by an older release")
        built = args_log.read_text().split() if args_log.exists() else []
        installed = p.lib / "maps" / "32x" / (hashlib.sha256(document).hexdigest() + ".json")
        expect(built[:2] == ["32x", "build"] and built[built.index("--rom") + 1] == str(folder / "game.32x") and built[built.index("--map") + 1] == str(installed), f"the build received other inputs: {built}")
        trace = p.run(["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "expect can_play=1", "details_tab settings", "frames 6", "play", "wait_idle", "frames 30",
                       "details_tab advanced", "frames 6", "quit"], env)
        check("play", trace, 2)
        ran = run_log.read_text().splitlines() if run_log.exists() else []
        save = p.lib / "saves" / "32x" / sha / "cartridge.srm"
        expect(ran == [str(folder / "game.32x"), "--instruction-budget", "0", "--save", str(save)] and save.parent.is_dir(), f"the program received {ran}")
        trace = p.run(["frames 6", "platform_filter 5", "frames 6", "expect platform_filter=5", "quit"])
        check("filter", trace, 1)

        # In a ZIP, with the map from the official catalog; then a cartridge nobody has a map for.
        served = tmp / "served"
        served.mkdir()
        (served / installed.name).write_bytes(document)
        (served / "index.json").write_text(json.dumps({"format": 1, "platform": "32x", "maps": [{"cartridge_sha256": sha, "map_sha256": hashlib.sha256(document).hexdigest()}]}))
        for name, data, wanted in (("catalog", rom, ["expect build_outcome=ok"]), ("unknown", rom[:-4] + bytes(4), ["expect modal_title=This game cannot be installed yet", "expect build_count=0"])):
            q = Profile(tmp, name, exe, fake_cli, fake_game)
            with zipfile.ZipFile(q.dir / "game.zip", "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr("game.32x", data)
            check(name, q.run([f"import_files {q.dir / 'game.zip'}", *install, *wanted, "quit"], {"SEGARECOMP_CATALOG_FIXTURE": str(served)}), 1 + len(wanted))
    print("\n".join(failures) if failures else "32X launcher flow: ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
