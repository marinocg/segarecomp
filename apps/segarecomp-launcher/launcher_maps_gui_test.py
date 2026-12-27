#!/usr/bin/env python3
"""ADR 0383: recompilation maps through the real launcher window (SDL dummy video, software renderer). Synthetic games and maps only.

  beside     Prepare finds `*.map.json` beside the game and builds with it; switching the map off or on needs a new preparation, and the previous program stays playable until then
  catalog    without one, the official list is asked once per session (SEGARECOMP_CATALOG_FIXTURE replaces the transport) and the checked map is installed and used
  newer      a newer official map: Refresh (and the daily look) says so and installs nothing, Update uses it, and any build of a game takes the newest map; a player's own file is left alone
  offline    an unreachable list, or the online catalog switched off (not one request), builds without a map
  stop       a program that reaches code its build left out asks first: without the map, then Compatibility, resuming the kept moment; report only when nothing is broader

usage: launcher_maps_gui_test.py <Segarecomp> <fake_segarecomp> <fake_game>
"""
import json
import pathlib
import sys
import tempfile

from launcher_mods_gui_test import OPEN, Profile, Runner, expect, sha, synthetic_rom


def document(rom, roots=("0x200",)):
    return json.dumps({"format": "segarecomp-recompilation-map", "schema": 1, "platform": "genesis", "identity": {"cartridge": sha(rom)},
                       "provenance": {"tool": "test", "tool_version": "1", "human_reviewed": False, "evidence": "static-proven"},
                       "sources": [{"id": "rom", "kind": "cartridge", "size": hex(len(rom)), "sha256": sha(rom)}], "code": [{"source": "rom", "roots": list(roots)}]}).encode()


def main():
    exe, fake_cli, fake_game = sys.argv[1:4]
    r = Runner()
    PREPARE = ["build", "frames 4", "wait_idle", "frames 6"]
    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)

        def profile(name, seed):
            p = Profile(tmp, name, exe, fake_cli, fake_game, synthetic_rom(seed), "game.md")
            server = p.dir / "server"
            server.mkdir()
            p.env["SEGARECOMP_CATALOG_FIXTURE"] = str(server)
            p.requests = lambda: [l for l in (server / "requests.log").read_text().splitlines() if "/maps/" in l] if (server / "requests.log").exists() else []
            p.args = lambda: p.args_log.read_text().splitlines() if p.args_log.exists() else []
            p.server = server
            return p

        p = profile("beside", 11)
        text = document(p.source)
        (p.dir / "game.map.json").write_bytes(text)
        script = OPEN + ["mode optimized", "frames 6"] + expect(map="none") + PREPARE + expect(map="file", status="Ready")
        script += ["map off", "frames 10"] + expect(map="off", status="Playable (older build)") + PREPARE + expect(status="Ready") + ["map on", "frames 10"] + expect(map="file", status="Playable (older build)")
        script += ["mode compatibility", "frames 6"] + PREPARE + expect(status="Ready", map="file")
        script += ["quit"]
        r.check("beside", script, p.run(script))
        args = p.args()
        r.expect(len(args) == 3 and "--recompilation-map" in args[0] and sha(text) + ".json" in args[0] and not any("--recompilation-map" in a for a in args[1:]), f"beside: build arguments {args!r}")
        r.expect(p.requests() == [], "beside: nobody was asked")

        p = profile("catalog", 12)
        text = document(p.source, ("0x200", "0x300"))
        (p.server / "index.json").write_text(json.dumps({"format": 1, "platform": "genesis", "maps": [{"game": "g", "title": "G", "cartridge_sha256": sha(p.source), "map_sha256": sha(text), "size": len(text), "path": "g/g.map.json"}]}))
        (p.server / (sha(text) + ".json")).write_bytes(text)
        script = OPEN + ["mode optimized", "frames 6"] + PREPARE + expect(map="catalog", status="Ready") + ["map check", "frames 4", "map wait", "frames 4"] + expect(map="catalog", status="Ready")
        script += ["quit"]
        r.check("catalog", script, p.run(script))
        base = "https://marinocg.github.io/segarecomp-patches/maps/genesis/"
        r.expect(p.requests() == [base + "index.json", base + sha(text) + ".json", base + "index.json"], f"catalog: requests {p.requests()!r}")
        r.expect("--recompilation-map" in p.args()[0], "catalog: the build uses the map")

        # A newer official map (ADR 0413). `serve` publishes one; the mod list is empty here.
        p = profile("newer", 17)
        def serve(p, text):
            (p.server / "index.json").write_text(json.dumps({"format": 1, "platform": "genesis", "maps": [{"game": "g", "title": "G", "cartridge_sha256": sha(p.source), "map_sha256": sha(text), "size": len(text), "path": "g/g.map.json"}]}))
            (p.server / (sha(text) + ".json")).write_bytes(text)
            return sha(text) + ".json"
        (p.server / "index-4.json").write_text(json.dumps({"catalog_format": 4, "packages": []}))
        REFRESH = ["catalog_refresh", "catalog_wait", "frames 20"]
        one, two, three = (document(p.source, ("0x200", root)) for root in ("0x300", "0x400", "0x500"))
        old = serve(p, one)
        script = OPEN + ["mode optimized", "frames 6"] + REFRESH + PREPARE + REFRESH + expect(map="catalog", status="Ready", map_update=0) + ["quit"]
        r.check("newer: first", script, p.run(script))
        r.expect(p.requests() == [base + "index.json", base + old, base + "index.json"], f"newer: only an installed game is worth a request: {p.requests()!r}")
        new, before = serve(p, two), len(p.requests())
        script = OPEN + REFRESH + expect(map_update=1, status="Ready", can_play=1) + REFRESH + ["quit"]
        trace = p.run(script)
        r.check("newer: told", script, trace)
        r.expect(trace.count("news=maps 1") == 1 and p.requests()[before:] == [base + "index.json"] * 2 and len(p.args()) == 1, f"newer: told once, nothing installed: {trace!r} {p.requests()[before:]!r}")
        before = len(p.requests())
        script = OPEN + expect(map_update=1) + PREPARE + expect(map_update=0, status="Ready", map="catalog") + ["quit"]
        r.check("newer: update", script, p.run(script))
        r.expect(p.requests()[before:] == [base + "index.json", base + new] and new in p.args()[-1], f"newer: Update builds with it: {p.requests()[before:]!r} {p.args()!r}")
        new = serve(p, three)   # nobody has looked since: the build finds it by itself
        script = OPEN + PREPARE + expect(status="Ready") + PREPARE + expect(status="Ready") + ["quit"]
        r.check("newer: any build", script, p.run(script))
        r.expect(all(new in a for a in p.args()[-2:]), f"newer: a build takes the newest map: {p.args()!r}")
        (p.server / "index.json").unlink()
        script = OPEN + PREPARE + expect(status="Ready", map="catalog") + ["quit"]
        r.check("newer: no list", script, p.run(script))
        r.expect(new in p.args()[-1], "newer: without the list the installed map is used")
        # the daily look asks too, by itself
        serve(p, one)
        news = p.lib / "news.json"
        state = json.loads(news.read_text())
        state["version_checked"] = state["mods_checked"] = 0
        news.write_text(json.dumps(state))
        script = OPEN + ["frames 20", "catalog_wait", "frames 20"] + expect(map_update=1) + ["quit"]
        trace = p.run(script, {"SEGARECOMP_NEWS_CHECK": "1"})
        r.check("newer: daily", script, trace)
        r.expect("catalog=daily_refresh" in trace and "news=maps 1" in trace, f"newer: the daily look: {trace!r}")

        p = profile("own-file", 18)
        (p.server / "index-4.json").write_text(json.dumps({"catalog_format": 4, "packages": []}))
        serve(p, document(p.source, ("0x200", "0x300")))
        (p.dir / "game.map.json").write_bytes(document(p.source))
        script = OPEN + ["mode optimized", "frames 6"] + PREPARE + REFRESH + expect(map="file", map_update=0) + PREPARE + expect(map="file", status="Ready") + ["quit"]
        r.check("own file", script, p.run(script))
        r.expect(p.requests() == [base + "index.json"], f"own file: only the list is read: {p.requests()!r}")

        p = profile("offline", 13)
        script = OPEN + ["mode optimized", "frames 6"] + PREPARE + expect(map="none", status="Ready")
        script += ["quit"]
        r.check("offline", script, p.run(script))
        r.expect(len(p.requests()) == 1 and "--recompilation-map" not in p.args()[0], f"offline: {p.requests()!r} {p.args()!r}")
        p = profile("switched-off", 14)
        script = ["frames 10", "online_catalog 0"] + OPEN + ["mode optimized", "frames 6"] + PREPARE + expect(map="none", status="Ready")
        script += ["quit"]
        r.check("switched off", script, p.run(script))
        r.expect(p.requests() == [], "switched off: not one request")

        p = profile("stop", 15)
        (p.dir / "game.map.json").write_bytes(document(p.source))
        # A stop on missing code asks; nothing restarts by itself. With a map: first without it, then only Compatibility is left, each resuming the kept moment.
        WAIT = ["frames 30", "wait_idle", "frames 40"]
        script = OPEN + ["mode optimized", "frames 6"] + PREPARE + expect(status="Ready") + ["play"] + WAIT + expect(modal="1", modal_title="The game stopped")
        script += ["recover report", "frames 4"] + expect(modal="1")
        script += ["recover without_map"] + WAIT + expect(modal="1", map="off")
        script += ["recover without_map", "frames 4"] + expect(modal="1")   # no longer offered: nothing happens
        script += ["recover compatibility"] + WAIT + expect(modal="0", mode="Compatibility", status="Ready")
        script += ["quit"]
        resumes = p.dir / "resume.log"
        trace = p.run(script, {"FAKE_GENESIS_STOP": "1", "FAKE_KEEP_MOMENT": "1", "FAKE_GAME_RESUME_LOG": str(resumes)})
        r.check("stop", script, trace)
        offers = [l for l in trace if l.startswith("recovery=offered")]
        r.expect(len(offers) == 2 and "without_map=1 compatibility=1 moment=1" in offers[0] and "without_map=0 compatibility=1 moment=1" in offers[1], f"stop: offers {offers!r}")
        r.expect(any(l.startswith("report_url=") and "template=bug_report.yml" in l for l in trace), "stop: the report opens the bug form")
        r.expect(sum(1 for l in trace if l.startswith("run=started")) == 3, f"stop: {trace!r}")
        r.expect(resumes.read_text().split("\n")[:3] == ["optimized resume=-", "optimized resume=1", "compatibility resume=1"], f"stop: {resumes.read_text()!r}")
        builds = p.args()
        r.expect(len(builds) == 3 and "--recompilation-map" in builds[0] and not any("--recompilation-map" in a for a in builds[1:]), f"stop: {builds!r}")

        # Compatibility has no broader build: only the report. Without a kept moment nothing claims one.
        p = profile("stop-compat", 16)
        script = OPEN + ["mode compatibility", "frames 6"] + PREPARE + ["play"] + WAIT + expect(modal="1") + ["recover compatibility", "frames 4"] + expect(modal="1") + ["recover close", "frames 4"] + expect(modal="0")
        script += ["quit"]
        trace = p.run(script, {"FAKE_GENESIS_STOP": "all"})
        r.check("stop-compat", script, trace)
        r.expect(any("without_map=0 compatibility=0 moment=0" in l for l in trace) and sum(1 for l in trace if l.startswith("run=started")) == 1, f"stop-compat: {trace!r}")

    if r.failures:
        print("\n".join(r.failures))
        return 1
    print("launcher_maps_gui_test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
