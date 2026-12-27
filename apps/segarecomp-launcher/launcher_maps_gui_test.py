#!/usr/bin/env python3
"""ADR 0383: recompilation maps through the real launcher window (SDL dummy video, software renderer). Synthetic games and maps only.

  beside     Prepare finds `*.map.json` beside the game and builds with it; switching the map off or on needs a new preparation, and the previous program stays playable until then
  catalog    without one, the official list is asked once per session (SEGARECOMP_CATALOG_FIXTURE replaces the transport) and the checked map is installed and used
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
