#!/usr/bin/env python3
"""ADR 0432: Dreamcast games in the launcher, on the real window with the product and game doubles and an authored disc.

A GD-ROM image is recognised as a Dreamcast disc, not as another console's. Its recompilation map is found without a question, beside the file or in the official catalog, and the build gets exactly
these files; no BIOS is asked for, and the program gets the disc. A disc without a map says so and builds nothing, and neither does a damaged one.
"""
import hashlib
import json
import pathlib
import subprocess
import sys
import tempfile

from launcher_import_review_gui_test import Profile

ROOT, TOOL = pathlib.Path(sys.argv[4]), sys.argv[5]
sys.path.insert(0, str(ROOT / "tests"))
import dreamcast_native_test as authored  # noqa: E402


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

    program = authored.guest()[0]
    disc = authored.disc(program)
    install = ["wait_import", "frames 6", "expect review=valid", "review_prepare", "frames 10", "map wait", "frames 4", "wait_idle", "frames 40"]
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)

        # The map lies beside the disc.
        p = Profile(tmp, "beside", exe, fake_cli, fake_game)
        folder = p.dir / "games"
        folder.mkdir()
        game = folder / "game.chd"
        game.write_bytes(disc)
        document = subprocess.run([TOOL, "dreamcast", "map-new", "--disc", str(game)], check=True, capture_output=True, timeout=60).stdout
        identity = json.loads(document)["identity"]["disc"]
        (folder / "game.map.json").write_bytes(document)
        args_log, run_log = p.dir / "build-args.log", p.dir / "run-args.log"
        env = {"FAKE_BUILD_ARGS_LOG": str(args_log), "FAKE_GAME_ARGS_LOG": str(run_log)}
        trace = p.run([f"import_files {game}", *install, "expect build_outcome=ok", "expect library_size=1", "quit"], env)
        check("beside", trace, 3)
        games = p.catalog()
        expect(len(games) == 1 and games[0]["platform"] == "dreamcast" and games[0]["sha256"] == identity, f"wrong library entry: {games}")
        expect(json.loads((p.lib / "library.json").read_text())["schema"] == 8, "a library with a Dreamcast game must not be opened for writing by an older release")
        built = args_log.read_text().split() if args_log.exists() else []
        installed = p.lib / "maps" / "dreamcast" / (hashlib.sha256(document).hexdigest() + ".json")
        expect(built[:2] == ["dreamcast", "build"] and "--firmware" not in built and built[built.index("--disc") + 1] == str(game) and built[built.index("--map") + 1] == str(installed), f"the build received other inputs: {built}")
        trace = p.run(["frames 10", "focus_card 0", "frames 4", "key Return", "frames 8", "expect page=details", "expect can_play=1", "details_tab settings", "frames 6", "play", "wait_idle", "frames 30",
                       "details_tab advanced", "frames 6", "quit"], env)
        check("play", trace, 2)
        ran = run_log.read_text().splitlines() if run_log.exists() else []
        expect(ran == [str(game), "--instruction-budget", "0"], f"the program received {ran}")
        trace = p.run(["frames 6", "platform_filter 6", "frames 6", "expect platform_filter=6", "quit"])
        check("filter", trace, 1)

        # With the map from the official catalog; then a disc nobody has a map for, and one that is cut off.
        served = tmp / "served"
        served.mkdir()
        (served / installed.name).write_bytes(document)
        (served / "index.json").write_text(json.dumps({"format": 1, "platform": "dreamcast", "maps": [{"disc_sha256": identity, "map_sha256": hashlib.sha256(document).hexdigest()}]}))
        for name, data, wanted in (("catalog", disc, ["expect build_outcome=ok"]),
                                   ("unknown", authored.disc(program[:-1] + b"\1"), ["expect modal_title=This game cannot be installed yet", "expect build_count=0"])):
            q = Profile(tmp, name, exe, fake_cli, fake_game)
            (q.dir / "game.chd").write_bytes(data)
            check(name, q.run([f"import_files {q.dir / 'game.chd'}", *install, *wanted, "quit"], {"SEGARECOMP_CATALOG_FIXTURE": str(served)}), 1 + len(wanted))
        q = Profile(tmp, "another", exe, fake_cli, fake_game)
        (q.dir / "game.chd").write_bytes(authored.disc(program, mark=b"SEGA SOMETHING  "))
        check("another", q.run([f"import_files {q.dir / 'game.chd'}", "wait_import", "frames 6", "expect review=invalid", "expect library_size=0", "quit"]), 2)
    print("\n".join(failures) if failures else "Dreamcast launcher flow: ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
