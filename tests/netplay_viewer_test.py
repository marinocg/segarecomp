#!/usr/bin/env python3
"""ADR 0427: online play and the picture for each player in BUILT programs: the SDK's players example (platforms/genesis/sdk/examples/players-native) on the FABRICATED gameplay fixture (no commercial image).

Proves: (1) two programs on this computer, connected over loopback UDP, end with the same work RAM though each player holds other buttons, mod state and rollbacks included, and that RAM is not what either would
have alone; (2) each window shows its own player's picture (a widescreen one too) with the other's in the corner, side by side or not at all as chosen, and a shared screen shows both side by side; (3) a wrong code, another game, a
mod without state.mod and a bad option are refused with a reason; (4) a call in another phase or with a wrong size faults only the mod; (5) a package of an older minor cannot ask for render.players;
(6) ADR 0428: a rehearsal finds the mod that keeps something outside its saved state and nothing in the others, tools/netplay_perf.py measures both parts.
usage: netplay_viewer_test.py <segarecomp-cli> <C compiler> <source root> <SDL3 prefix>"""
import hashlib
import importlib.util
import json
import pathlib
import shutil
import socket
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from viewer_mod_support import Harness, read_bmp  # noqa: E402

TURNS = 700   # frames the fixture plays: some seconds at the console's speed


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def word(ram, at):
    return int.from_bytes(ram.read_bytes()[at:at + 2], "big")


def main():
    cli, compiler, root, sdl = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve(), sys.argv[4]
    if sys.platform != "linux":
        print("netplay_viewer_test: skipped (the generated-native build is exercised on Linux)")
        return 77
    examples = root / "platforms/genesis/sdk/examples"
    spec = importlib.util.spec_from_file_location("fixture_rom", examples / "gameplay/fixture_rom.py")
    fixture = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fixture)
    short_sha = hashlib.sha256(fixture.make_rom()).hexdigest()
    fixture.TURNS = TURNS
    image = fixture.make_rom()
    sha = hashlib.sha256(image).hexdigest()
    with tempfile.TemporaryDirectory(prefix="segarecomp-netplay-") as directory:
        tmp = pathlib.Path(directory)
        h = Harness(cli, compiler, root, sdl, tmp)
        check = h.check
        rom = tmp / "fixture.rom"
        rom.write_bytes(image)

        def program(name, viewer=True, edits=(), builds=True):
            d = tmp / (name + "-src")
            shutil.copytree(examples / "players-native", d, ignore=shutil.ignore_patterns("README.md"))
            for file, old, new in (("mod.toml", short_sha, sha), *edits):
                text = (d / file).read_text()
                assert old in text, old
                (d / file).write_text(text.replace(old, new, 1))
            out = tmp / (name + ".segapatch")
            r = h.run_cli("mod", "pack", d, "--out", out)
            doc = json.loads(r.stdout)
            check(r.returncode == 0 and doc.get("ok"), f"pack {name}: {r.stdout[:300]}")
            r = h.build(rom, tmp / name, out, doc.get("package_identity"), viewer=viewer, native=True)
            check((r.returncode == 0) == builds, f"{name} {'builds' if builds else 'is refused'}: {r.stdout[-400:]}{r.stderr[-400:]}")
            return tmp / name

        source = "src/provider.c"
        broken = {"phase": (source, "    play(host);\n", "    play(host);\n    { static uint8_t p[4]; (void)((const SegaGenesisFeatures *)host->platform_features)->players->view(1U, 1U, 1U, p, 0U); }\n"),
                  "range": (source, "view(2U, VIEW_W", "view(3U, VIEW_W"),
                  "odd": (source, "view(2U, VIEW_W, VIEW_H, rgba, 0U)", "view(2U, 321U, 1U, rgba, 0U)"),   # a widescreen picture has two equal sides
                  "small": (source, "view(2U, VIEW_W, VIEW_H, rgba, 0U)", "view(2U, 322U, 1U, rgba, SEGA_MOD_PLAYERS_SMALL)")}
        # player 2's picture as wide as the view is: gold in the middle 320 columns, violet beside them; and a green one for the corner
        wide = (source, "  (void)f->players->view(2U, VIEW_W, VIEW_H, rgba, 0U);\n", """  {
    static uint8_t big[1664 * 224 * 4], little[320 * 224 * 4];
    const uint32_t side = f->frame->side > 672U ? 672U : f->frame->side, w = 320U + 2U * side;
    uint32_t i;
    for (i = 0U; i < w * 224U; ++i) { const int in = i % w >= side && i % w < side + 320U; big[4U * i] = 250U; big[4U * i + 1U] = in ? 200U : 0U; big[4U * i + 2U] = in ? 60U : 250U; }
    for (i = 0U; i < 320U * 224U; ++i) { little[4U * i] = 10U; little[4U * i + 1U] = 220U; little[4U * i + 2U] = 30U; }
    (void)f->players->view(2U, w, 224U, big, 0U);
    (void)f->players->view(2U, 320U, 224U, little, SEGA_MOD_PLAYERS_SMALL);
  }
""")
        outside = (source, "  uint32_t pad = 0U, score = 0U;\n", "  uint32_t pad = 0U, score = 0U;\n  static uint32_t calls;\n  if (++calls % 50U == 0U) partner.x ^= 1U;\n")   # a rule that depends on how often it was asked
        stateless = (("mod.toml", ', "state.mod"]', "]"), ("mod.toml", "[state]\nschema = 1\n", ""))
        with ThreadPoolExecutor(3) as pool:   # independent builds
            vanilla = pool.submit(h.build, rom, tmp / "vanilla", viewer=True)
            players = pool.submit(program, "players")
            no_state = pool.submit(program, "no-state", edits=stateless)
            bad = {name: pool.submit(program, "bad-" + name, True, (edit,)) for name, edit in broken.items()}
            forgetful = pool.submit(program, "forgetful", True, (outside,))
            wide = pool.submit(program, "wide", True, (wide,))
            old = pool.submit(program, "old", False, (("mod.toml", "minor = 10", "minor = 9"),), False)
        check(vanilla.result().returncode == 0, "the Vanilla program builds")
        vanilla, players, wide, no_state, forgetful, bad, old = tmp / "vanilla", players.result(), wide.result(), no_state.result(), forgetful.result(), {k: v.result() for k, v in bad.items()}, old.result()
        if h.failures:
            return 1

        def settings(name, other, widescreen="original"):
            path = tmp / (name + ".cfg")
            path.write_text(f"video.other_player={other}\nvideo.widescreen={widescreen}\nvideo.widescreen_ratio=16:9\n")
            return {"SEGARECOMP_VIEWER_SETTINGS": str(path), "SEGARECOMP_VIEWER_FINAL_FRAME_NO_NOTICES": "1", "SEGARECOMP_ROM_SHA256": sha}

        def player(out, name, pad, other=0, widescreen="original", **extra):   # at the console's speed: the two must keep up with each other
            return h.play(out, name, pad=pad, budget=200_000_000, extra={**settings(name, other, widescreen), "SEGARECOMP_VIEWER_UNTHROTTLED": "0", **extra})

        def together(host_out, join_out, name, pads, other=(0, 0), codes=("", ""), widescreen="original"):
            port = free_port()
            with ThreadPoolExecutor(2) as pool:
                a = pool.submit(player, host_out, name + "-host", pads[0], other[0], widescreen, SEGARECOMP_NET_HOST=str(port), SEGARECOMP_NET_CODE=codes[0], SEGARECOMP_NET_DELAY="0")
                b = pool.submit(player, join_out, name + "-join", pads[1], other[1], widescreen, SEGARECOMP_NET_JOIN=f"127.0.0.1:{port}", SEGARECOMP_NET_CODE=codes[1])
                return a.result(), b.result()

        def alternating(keys, step):   # many changes: each one is a chance to guess wrong
            return "0 -\n" + "".join(f"{n} {keys[(n // step) % len(keys)]}\n" for n in range(step, TURNS + 60, step))

        first, second = alternating(["R", "B", "RB", "-"], 7), alternating(["R", "R", "RB", "L", "B"], 11)
        with ThreadPoolExecutor(3) as pool:   # each pair sleeps most of its time
            mod = pool.submit(together, players, players, "mod", (first, second))
            beside = pool.submit(together, players, players, "beside", (first, second), (2, 3), ("moon", "moon"))
            plain = pool.submit(together, vanilla, vanilla, "plain", (first, second))
            mod, beside, plain = mod.result(), beside.result(), plain.result()

        # ---- (1) the two machines are one ----
        for name, pair in (("mod", mod), ("beside", beside), ("plain", plain)):
            (run_a, a, _, ram_a), (run_b, b, _, ram_b) = pair
            stats = [lines.get("NETPLAY_SUMMARY", [{}])[0] for lines in (a, b)]
            print(name, json.dumps(stats))
            check(all(s.get("sessions") == 1 and s.get("frames", 0) > 300 and s.get("checks", 0) >= 3 and "no longer the same" not in s.get("end", "") for s in stats), f"{name}: both play together: {stats} {run_a.stderr[-300:]} {run_b.stderr[-300:]}")
            check(ram_a.exists() and ram_b.exists() and ram_a.read_bytes() == ram_b.read_bytes(), f"{name}: both end with the same work RAM")
        check(any(s["NETPLAY_SUMMARY"][0]["rollbacks"] > 0 for pair in (mod, beside, plain) for s in (pair[0][1], pair[1][1])), "guesses were corrected")
        score, position = word(mod[0][3], 0x10), word(mod[0][3], 0x12)
        check(position > 100 and score > word(plain[0][3], 0x10) - 60 and score > 200, f"both players' buttons count: score {score}, position {position}")
        check(all(lines["MOD_SUMMARY"][0]["faulted"] is False for lines in (mod[0][1], mod[1][1])), f"the mod never faults: {mod[0][1]['MOD_SUMMARY']}")

        # ---- (2) the pictures ----
        shared = {}
        runs = {"automatic": 0, "small": 1, "off": 3}
        with ThreadPoolExecutor(3) as pool:
            jobs = {name: pool.submit(h.play, players, "shared-" + name, first, budget=200_000_000, extra=settings("shared-" + name, other)) for name, other in runs.items()}
            jobs["vanilla"] = pool.submit(h.play, vanilla, "shared-vanilla", first, budget=200_000_000, extra=settings("shared-vanilla", 0))
            shared = {name: read_bmp(job.result()[2]) for name, job in jobs.items()}
        gold = (250, 200, 60)
        count = lambda picture: sum(p == gold for row in picture for p in row)
        height, width = len(shared["off"]), len(shared["off"][0])
        half = lambda picture, right: [row[width // 2:] if right else row[:width // 2] for row in picture]
        check(count(shared["off"]) == 0 and shared["off"] == shared["vanilla"], "hidden: the game's own picture, untouched")
        check(count(half(shared["automatic"], True)) > 0 and count(half(shared["automatic"], False)) == 0, "a shared screen shows both, player 2 on the right")
        small = shared["small"]
        check(0 < count(small) < count(shared["automatic"]) and all(small[y] == shared["off"][y] for y in range(height // 2)), "the small picture stands in a lower corner and leaves the rest alone")
        host, join = read_bmp(mod[0][2]), read_bmp(mod[1][2])
        check(0 < count(host) < count(join), "online: player 2's picture is small for player 1 and the whole window for player 2")
        check(count(half(read_bmp(beside[0][2]), True)) > 0 and count(half(read_bmp(beside[0][2]), False)) == 0, "online side by side where chosen")
        check(count(read_bmp(beside[1][2])) > 0 and read_bmp(beside[1][2]) != join, "online with the other's picture hidden")

        # a widescreen picture: whole in the window of its player, and in its half of a shared one; its middle without a widescreen setting; the corner has the picture made for it
        gold, violet, green = (250, 200, 60), (250, 0, 250), (10, 220, 30)
        with ThreadPoolExecutor(4) as pool:
            online = pool.submit(together, wide, wide, "wide", (first, second), widescreen="enhanced_gameplay")
            narrow = pool.submit(together, wide, wide, "wide-original", (first, second))
            halves = pool.submit(h.play, wide, "wide-shared", first, budget=200_000_000, extra=settings("wide-shared", 0, "enhanced_gameplay"))
            sides = pool.submit(h.play, wide, "wide-sides", first, budget=200_000_000, extra=settings("wide-sides", 2, "enhanced_gameplay"))
            online, narrow, halves, sides = online.result(), narrow.result(), read_bmp(halves.result()[2]), read_bmp(sides.result()[2])
        count = lambda picture, colour: sum(p == colour for row in picture for p in row)
        host, join, join_narrow = read_bmp(online[0][2]), read_bmp(online[1][2]), read_bmp(narrow[1][2])
        row = join[len(join) // 3]
        check(violet in row[:len(row) // 8] and violet in row[-len(row) // 8:] and row[len(row) // 2] == gold and count(join, green) == 0, f"player 2 has a widescreen picture of their own: {count(join, violet)} {count(join, gold)}")
        check(count(host, green) > 0 and count(host, gold) == 0 and count(host, violet) == 0, "player 1 sees the small picture that was made for the corner")
        check(count(join_narrow, gold) > 0 and count(join_narrow, violet) == 0, "without a widescreen setting its middle is the picture")
        upper, lower = halves[:len(halves) // 2], halves[len(halves) // 2:]
        check(count(upper, gold) == 0 and count(lower, gold) > 0 and count(lower, violet) > count(lower, gold) and count(halves, green) == 0, f"one above the other each half has its widescreen picture: {count(lower, violet)} {count(lower, gold)}")
        check(count(half(sides, True), gold) > 0 and count(half(sides, False), gold) == 0 and count(sides, violet) == 0 and count(sides, green) == 0, "side by side in 16:9 each half is 4:3: its middle is the picture")
        check(online[0][3].read_bytes() == online[1][3].read_bytes() and all(run[1]["MOD_SUMMARY"][0]["faulted"] is False for run in online), "both still end with the same work RAM")

        # ---- (3) refusals ----
        run, lines, _, _ = h.play(no_state, "no-state", extra={**settings("no-state", 0), "SEGARECOMP_NET_HOST": str(free_port())})
        check(run.returncode == 7 and "state.mod" in run.stderr, f"a mod that cannot be saved: {run.returncode} {run.stderr[-200:]}")
        run, lines, _, _ = h.play(vanilla, "bad-port", extra={**settings("bad-port", 0), "SEGARECOMP_NET_HOST": "70000"})
        check(run.returncode == 7, "a port that is none")
        for name, other_program, codes, reason in (("code", players, ("moon", "sun"), "code"), ("game", vanilla, ("", ""), "game")):
            (_, a, _, _), (run_b, b, _, _) = together(players, other_program, name, (first, second), codes=codes)
            check(a["NETPLAY_SUMMARY"][0]["sessions"] == 0 and b["NETPLAY_SUMMARY"][0]["sessions"] == 0 and reason in b["NETPLAY_SUMMARY"][0]["end"].lower(), f"{name}: refused with the reason: {b.get('NETPLAY_SUMMARY')}")

        # ---- (4) broken rules fault the mod alone ----
        for name, path in bad.items():
            run, lines, _, ram = h.play(path, "bad-" + name, first, budget=200_000_000, extra=settings("bad-" + name, 0))
            check(lines["MOD_SUMMARY"][0]["faulted"] is True and word(ram, 0x12) > 100, f"{name}: the mod faults, the game goes on: {lines['MOD_SUMMARY'][0]}")
        # ---- (5) ----
        check(not (old / "game").exists(), "a package of minor 9 cannot ask for a picture for each player")
        # ---- (6) ----
        def measure(out, name, *options):
            result = tmp / (name + ".json")
            run = subprocess.run([sys.executable, str(root / "tools/netplay_perf.py"), str(out), "--seconds", "6", "--jobs", "1", "--json", str(result), *options], text=True, capture_output=True, env=h.env(), timeout=200)
            return run, json.loads(result.read_text()) if result.exists() else {}

        with ThreadPoolExecutor(2) as pool:
            jobs = [pool.submit(measure, players, "perf-players", "--depths", "0,3", "--lines", "home"), pool.submit(measure, forgetful, "perf-forgetful", "--depths", "3", "--lines", "none")]
            (run, d), (run_f, f) = (job.result() for job in jobs)
        check(run.returncode == 0 and d["rehearsal"]["3"]["net"]["frames_different"] == 0 and d["rehearsal"]["3"]["net"]["frames_again"] > 300 and set(d["rehearsal"]["3"]["one"]) == {"save", "load", "again"},
              f"a rehearsal of the example: {run.stdout}{run.stderr[-600:]}")
        check(all(s["net"]["ping_avg_ms"] >= 60 and s["net"]["frames"] > 100 and s["net"]["sent"] > 100 and s["one"]["check"] > 0 for s in (d["lines"]["home"][x] for x in ("host", "join"))), f"a line that is measured: {d.get('lines')}")
        check(run_f.returncode == 1 and f["rehearsal"]["3"]["net"]["frames_different"] > 0 and "came out different" in run_f.stderr, f"a rule outside of the saved state is found: {run_f.stdout}{run_f.stderr[-600:]}")
        print(f"netplay_viewer_test: {'FAILED' if h.failures else 'ok'}")
        return 1 if h.failures else 0


if __name__ == "__main__":
    sys.exit(main())
