#!/usr/bin/env python3
"""ADR 0383: recompilation maps through the real launcher window (SDL dummy video, software renderer). Synthetic games and maps only.

  beside     Prepare finds `*.map.json` beside the game and builds with it; switching the map off or on needs a new preparation, and the previous program stays playable until then
  catalog    without one, the official list is asked once per session (SEGARECOMP_CATALOG_FIXTURE replaces the transport) and the checked map is installed and used
  offline    an unreachable list, or the online catalog switched off (not one request), builds without a map
  stop       an Optimized program that reaches code its map left out restarts once in Compatibility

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
        script = OPEN + ["mode optimized", "frames 6"] + PREPARE + expect(status="Ready") + ["play", "frames 30", "wait_idle", "frames 40"] + expect(mode="Compatibility", status="Ready")
        script += ["quit"]
        trace = p.run(script, {"FAKE_GENESIS_STOP": "1"})
        r.check("stop", script, trace)
        r.expect(sum(1 for l in trace if l.startswith("run=started")) == 2 and any(l.startswith("restart=compatibility") for l in trace), f"stop: {trace!r}")
        r.expect(len(p.args()) == 2 and "--recompilation-map" not in p.args()[1], f"stop: {p.args()!r}")

    if r.failures:
        print("\n".join(r.failures))
        return 1
    print("launcher_maps_gui_test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
