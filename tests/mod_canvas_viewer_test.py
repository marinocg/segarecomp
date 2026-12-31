#!/usr/bin/env python3
"""ADR 0419: the SDK's canvas example (platforms/genesis/sdk/examples/canvas-native, ABI 2 minor 9, render.canvas) in BUILT programs. FABRICATED gameplay fixture only (no commercial image).

Proves: (1) a mod describes a picture in a headless program and a played one alike, twice the same, and the guest ends exactly as in Vanilla; (2) without a graphics processor the played program shows the
game's own picture and says so, never a fault; (3) with one (a software Vulkan counts) the mod's picture is drawn, F2's setting shows the original's exact pixels, and no choice of the player changes the
guest or what the mod described; where the machine has none this part is reported as skipped; (4) a call outside the render phase, a bad number or an unknown mesh faults only the mod, and the game goes
on; (5) a package of an older minor that asks for the canvas is refused.
usage: mod_canvas_viewer_test.py <segarecomp-cli> <C compiler> <source root> <SDL3 prefix>"""
import importlib.util
import json
import pathlib
import shutil
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from viewer_mod_support import Harness, read_bmp  # noqa: E402

PAD = "10:1:0x20,20:1:0x00"


def main():
    cli, compiler, root, sdl = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve(), sys.argv[4]
    if sys.platform != "linux":
        print("mod_canvas_viewer_test: skipped (the generated-native build is exercised on Linux)")
        return 77
    examples = root / "platforms/genesis/sdk/examples"
    spec = importlib.util.spec_from_file_location("fixture_rom", examples / "gameplay/fixture_rom.py")
    fixture = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fixture)
    with tempfile.TemporaryDirectory(prefix="segarecomp-canvas-") as directory:
        tmp = pathlib.Path(directory)
        h = Harness(cli, compiler, root, sdl, tmp)
        check = h.check
        rom = tmp / "fixture.rom"
        rom.write_bytes(fixture.make_rom())

        def program(name, viewer, edit=None, toml=None, builds=True):
            d = tmp / (name + "-src")
            shutil.copytree(examples / "canvas-native", d, ignore=shutil.ignore_patterns("README.md"))
            for path, change in ((d / "src/provider.c", edit), (d / "mod.toml", toml)):
                if change is not None:
                    text = path.read_text()
                    assert change[0] in text, change
                    path.write_text(text.replace(change[0], change[1], 1))
            out = tmp / (name + ".segapatch")
            r = h.run_cli("mod", "pack", d, "--out", out)
            doc = json.loads(r.stdout)
            check(r.returncode == 0 and doc.get("ok"), f"pack {name}: {r.stdout[:300]}")
            r = h.build(rom, tmp / name, out, doc.get("package_identity"), viewer=viewer, native=True)
            check((r.returncode == 0) == builds, f"{name} {'builds' if builds else 'is refused'}: {r.stdout[-400:]}{r.stderr[-400:]}")
            return tmp / name

        broken = {"phase": ("  (void)state;\n  if (host->phase", "  (void)state;\n  if (host->phase == SEGA_MOD_PHASE_FRAME_END) (void)f->canvas->show();\n  if (host->phase"),
                  "range": ("{{0, 5, 13}", "{{0, 5, 1.0e30f}"), "mesh": ("canvas->draw(CUBE,", "canvas->draw(9U,")}
        with ThreadPoolExecutor(3) as pool:   # independent builds
            vanilla_build = pool.submit(h.build, rom, tmp / "vanilla", viewer=False)
            headless, played = pool.submit(program, "canvas-h", False), pool.submit(program, "canvas-v", True)
            bad = {name: pool.submit(program, "bad-" + name, False, edit=edit) for name, edit in broken.items()}
            old = pool.submit(program, "old", False, toml=("minor = 9", "minor = 8"), builds=False)
        check(vanilla_build.result().returncode == 0, "the Vanilla program builds")
        headless, played, bad, old = headless.result(), played.result(), {k: v.result() for k, v in bad.items()}, old.result()
        if h.failures:
            return 1

        # ---- (1) recorded headless: the same twice, and the guest as in Vanilla ----
        guest = lambda lines: {k: lines["CAPTURE_SUMMARY"][0].get(k) for k in ("ram_frames", "digests", "final_work_ram_sha256", "dispatches")}
        _, vanilla = h.headless(tmp / "vanilla", "vanilla", PAD)
        _, first = h.headless(headless, "first", PAD)
        _, second = h.headless(headless, "second", PAD)
        mod = first["MOD_SUMMARY"][0]
        canvas = mod.get("canvas", {})
        check(mod["faulted"] is False and canvas.get("scenes", 0) >= 60 and canvas["uploads"] == 3 and canvas["draws"] == 2 and canvas["instances"] == 5, f"the headless program records the picture: {mod}")
        check(second["MOD_SUMMARY"][0].get("canvas") == canvas, "the same run describes the same pictures")
        check(guest(first) == guest(vanilla) and guest(first)["digests"], "the guest's frames and RAM are Vanilla's")

        # ---- (2) no graphics processor ----
        run, off, frame_off, ram_off = h.play(played, "off", extra={"SEGARECOMP_VIEWER_GPU": "off", "SEGARECOMP_VIEWER_FINAL_FRAME_NO_NOTICES": "1"})
        summary = off["MOD_SUMMARY"][0]
        check(summary["faulted"] is False and summary["canvas"]["scenes"] >= 60, f"without a graphics processor the mod runs on: {summary}")
        original = read_bmp(frame_off)

        # ---- (3) with one ----
        shown = {}
        for name, settings in (("mod", "video.canvas=1\n"), ("original", "video.canvas=0\n"), ("retro", "video.canvas=1\nvideo.resolution=1\nvideo.antialias=0\nvideo.canvas_choices=2\n"),
                               ("television", "video.canvas=1\nvideo.tv=1\n"), ("television-original", "video.canvas=0\nvideo.tv=1\n")):
            cfg = tmp / (name + ".cfg")
            cfg.write_text(settings)
            run, lines, frame, ram = h.play(played, "gpu-" + name, extra={"SEGARECOMP_VIEWER_GPU": "any", "SDL_VIDEODRIVER": "offscreen", "SDL_RENDER_DRIVER": "", "SEGARECOMP_VIEWER_FINAL_FRAME_NO_NOTICES": "1", "SEGARECOMP_VIEWER_SETTINGS": str(cfg)})
            shown[name] = (lines, frame, ram)
            check(lines["MOD_SUMMARY"][0]["faulted"] is False and lines["MOD_SUMMARY"][0]["canvas"]["digest"] == summary["canvas"]["digest"], f"{name}: what the player chose never reaches the mod")
            check(ram.read_bytes() == ram_off.read_bytes(), f"{name}: the guest's RAM is the same")
        state = lambda lines: lines.get("VIEWER_CANVAS", [{}])[0].get("state")
        check(state(off) == "no-graphics-processor", f"the program says that it found no graphics processor: {off.get('VIEWER_CANVAS')}")
        gpu = state(shown["mod"][0]) == "ready"
        pictures = {name: read_bmp(entry[1]) for name, entry in shown.items()}
        if gpu:
            colours = {name: len({p for row in picture for p in row}) for name, picture in pictures.items()}
            check(pictures["mod"] != pictures["original"] and colours["mod"] > 20 * colours["original"], f"the mod's picture is drawn: {colours}")
            check(pictures["retro"] != pictures["mod"], "another resolution and camera draw another picture")
            check(pictures["television"] == pictures["mod"] and pictures["television-original"] != original, "CRT Television (ADR 0418) shares the graphics processor: it changes the game's own picture, not the mod's")
        else:
            check(state(shown["mod"][0]) == "no-graphics-processor" and pictures["mod"] == original, "a machine without one shows the game's own picture")
        check(pictures["original"] == original, "the original picture is exactly the one shown without a graphics processor")

        # ---- (4) broken rules fault the mod alone ----
        for name, path in bad.items():
            _, lines = h.headless(path, "bad-" + name, PAD)
            check(lines["MOD_SUMMARY"][0]["faulted"] is True and guest(lines) == guest(vanilla), f"{name}: the mod faults, the game goes on: {lines['MOD_SUMMARY'][0]}")

        # ---- (5) an older minor: the program is not made ----
        check(not (old / "game").exists(), "a package of minor 8 cannot ask for the canvas")
        print(f"mod_canvas_viewer_test: {'FAILED' if h.failures else 'ok'} (graphics processor: {'used' if gpu else 'none here, only the original picture was compared'})")
        return 1 if h.failures else 0


if __name__ == "__main__":
    sys.exit(main())
