#!/usr/bin/env python3
"""SEG-148-T016 (ADR 0359): the PICTURE of a Sega CD widescreen mod launched from the real launcher window (dummy video and audio drivers, software renderer, scripted), real product builds, real SDL3 viewer.

Synthetic disc and test BIOS only (`mod_widescreen_hud` of tools/sega_cd_bios_loader_fixture.py: a backdrop picture with one game sprite) and a native package built from the project's own artist provider
(tests/fixtures/mod_sdk/widescreen_artist.h) that declares a geometry of at most 16:9 and suppresses that sprite. Every assertion reads the pixels of the frame the viewer composed for its window:
  wide      the package's own defaults (the global settings stay Original) show 16:9: extra columns with the provider's two colours, its HUD and virtual sprite, the game sprite suppressed
  ratio     at 21:9, outside the declared range, only the native picture is shown: no provider pixel, the game sprite restored
  variant   a profile of one mod (Original) makes that mod native and leaves the other mod wide
  vanilla   the original game is native with its sprite
  remove    removing a mod leaves the global viewer settings byte for byte

Skipped (exit 77) without SDL3 or off Linux. Every program ends by its scripted quit and the window by a timeout.
usage: launcher_sega_cd_picture_gui_test.py <Segarecomp> <segarecomp> <c-compiler> <source-root>
"""
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import launcher_sega_cd_gui_test as scd  # noqa: E402  (the Sega CD window runner; it reads the same arguments)
import launcher_sega_cd_mods_gui_test as mods  # noqa: E402  (the same window steps as the mod flow test)

SEGARECOMP, ROOT, check = scd.SEGARECOMP, scd.ROOT, scd.check
FRAME = 40
PICTURE_W, PICTURE_H = 320, 224


def bmp(path):
    """(width, height, rows of (r, g, b)) of an uncompressed 24 or 32 bit BMP."""
    data = pathlib.Path(path).read_bytes()
    offset = struct.unpack_from("<I", data, 10)[0]
    width, height, _, bits, compression = struct.unpack_from("<iiHHI", data, 18)
    assert data[:2] == b"BM" and bits in (24, 32) and compression in (0, 3)
    masks = struct.unpack_from("<III", data, 54) if compression == 3 else (0x00FF0000, 0x0000FF00, 0x000000FF)
    shifts = [(m & -m).bit_length() - 1 for m in masks]
    step, stride = bits // 8, (width * bits + 31) // 32 * 4
    rows = []
    for y in range(abs(height)):
        at = offset + stride * (abs(height) - 1 - y if height > 0 else y)
        line = data[at:at + stride]
        values = (int.from_bytes(line[x * step:x * step + step], "little") for x in range(width))
        rows.append([tuple((v >> s) & 0xFF for s in shifts) for v in values])
    return width, abs(height), rows


def box(rows, wanted):
    """(left, top, right, bottom) half-open box of the pixels `wanted` accepts, or None."""
    xs, ys = [], []
    for y, row in enumerate(rows):
        hit = [x for x, p in enumerate(row) if wanted(p)]
        if hit:
            xs += (hit[0], hit[-1] + 1)
            ys.append(y)
    return (min(xs), ys[0], max(xs), ys[-1] + 1) if xs else None


def near(colour):
    return lambda p: all(abs(a - b) <= 3 for a, b in zip(p, colour))


def rgb(word):
    return tuple(((word >> s) & 7) * 255 // 7 for s in (1, 5, 9))


def main():
    if sys.platform != "linux" or scd.build_driver.find_sdl3() is None:
        print("SKIP: SDL3 or a Linux host is not available")
        return 77
    import sega_cd_disc_oracle as oracle
    with tempfile.TemporaryDirectory(prefix="scd-picture-gui-") as tmp:
        tmp = pathlib.Path(tmp)
        fx = tmp / "fx"
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_widescreen_hud", "--out", str(fx)], check=True, capture_output=True)
        truth = json.loads((fx / "expected.json").read_text())
        bios, cue = fx / "bios.bin", fx / "disc/disc.cue"
        left_colour, right_colour = (rgb(truth["widescreen"]["cram"][k]) for k in ("2", "3"))
        sprite_x, sprite_y = truth["widescreen"]["hud_sprite"]
        home = scd.common.stage_launcher_package(tmp / "package", SEGARECOMP, scd.CC, os.environ.get("SDL3_PREFIX", "/usr"))
        if not (home / "runtime/third_party").exists():
            (home / "runtime/third_party").symlink_to(ROOT / "third_party")

        def pack(name, version):
            project = tmp / "projects" / name
            project.mkdir(parents=True)
            shutil.copy(ROOT / "tests/fixtures/mod_sdk/widescreen_artist.h", project / "widescreen_artist.h")
            # mode 5: scenery, HUD and virtual sprite bound to the view; the one game sprite (entry 0) is suppressed
            (project / "main.c").write_text((ROOT / "tests/fixtures/mod_sdk/widescreen_artist_scd.c").read_text() + "WidescreenState g_widescreen_scd = {.mode = 5, .suppress_count = 1U};\n")
            (project / "mod.toml").write_text('''[mod]
author = "segarecomp tests"
id = "scd-picture-%s"
version = "%s"
name = "Sega CD picture test %s"
license = "CC0-1.0"

[target]
platform = "sega-cd"
disc_identity = "%s"

[bios]
requirement = "digest"
sha256s = ["%s"]

[abi]
native = 2
minor = 7

[capabilities]
required = ["frame.vdp", "frame.work_ram", "overlay.rgba", "scenery.words"]

[geometry]
aspect_max = "16:9"

[[scene]]
id = "wide"
components = ["hud", "scenery"]

[[source]]
kind = "native-c11"
path = "main.c"

[[source]]
kind = "native-c11"
path = "widescreen_artist.h"
''' % (name, version, name, oracle.read_disc(cue)["identity"], truth["rom_sha256"]), newline="\n")
            out = tmp / (name + ".segapatch")
            done = subprocess.run([SEGARECOMP, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0, done.stdout + done.stderr
            return out

        first, second = pack("first", "1.0.0"), pack("second", "1.0.0")
        ids = {p.stem: mods.manifest_of(p)[1] for p in (first, second)}
        keys = tmp / "keys.txt"
        keys.write_text("60 quit x\n")
        base = {"SEGARECOMP_HOME": str(home), "SEGARECOMP_SCD_BUILD_ARGS": "--budget 3000000", "SEGARECOMP_VIEWER_KEY_SCRIPT": str(keys)}
        lib = tmp / "m"
        settings = lib / "viewer-settings.cfg"

        def window(name, steps, **extra):
            trace, _ = scd.run_window(tmp, "m", steps + ["quit"], dict(base, **extra), timeout=900)
            bad = [l for l in trace if l.startswith("expect FAIL")]
            good, wanted = sum(l.startswith("expect ok") for l in trace), sum(l.startswith("expect ") for l in steps)
            check(not bad and good == wanted, "%s: every expectation held (%s)" % (name, bad or "%d of %d" % (good, wanted)))
            if bad or good != wanted:
                print("\n".join(trace[-60:]))
            return trace

        def picture(name, select, build=False):
            """Plays the selected variant in the launcher and returns the composed window of frame FRAME."""
            shots = tmp / ("shots-" + name)
            shots.mkdir()
            steps = mods.OPEN + [select, "frames 20"] + (mods.BUILD if build else []) + mods.expect(can_play=1) + mods.PLAY
            trace = window(name, steps, SEGARECOMP_VIEWER_CAPTURE_DIR=str(shots), SEGARECOMP_VIEWER_CAPTURE_FRAMES=str(FRAME))
            check(any(l.startswith("scd=run_started windowless=0") for l in trace), "%s: the program ran" % name)
            path = shots / ("frame-%d.bmp" % FRAME)
            check(path.is_file(), "%s: the frame was captured" % name)
            return bmp(path) if path.is_file() else (1, 1, [[(0, 0, 0)]])

        def native(label, shot):
            width, height, rows = shot
            sprite = box(rows, near(right_colour))
            check(sprite is not None and box(rows, near(left_colour)) is None and box(rows, near((0, 255, 0))) is None and box(rows, lambda p: p[0] > 250 and p[2] < 8 and p[1] < 8) is None,
                  "%s: no pixel of the provider (scenery, virtual sprite, HUD)" % label)
            if sprite is None:
                return
            scale = (sprite[2] - sprite[0]) / 8.0   # the one thing in the native picture: the 8 x 8 game sprite
            origin = ((width - PICTURE_W * scale) / 2, (height - PICTURE_H * scale) / 2)
            want = (origin[0] + sprite_x * scale, origin[1] + sprite_y * scale)
            check(scale >= 1 and abs(sprite[3] - sprite[1] - 8 * scale) <= 1 and all(abs(sprite[i] - want[i]) <= scale + 1 for i in (0, 1)),
                  "%s: the game sprite is shown at its place of a centred %d x %d picture (%s, expected %s)" % (label, PICTURE_W, PICTURE_H, sprite, want))

        def wide(label, shot):
            width, height, rows = shot
            left, right = box(rows, near(left_colour)), box(rows, near(right_colour))
            check(left is not None and right is not None, "%s: the provider's columns are on both sides" % label)
            if left is None or right is None:
                return
            scale = (left[3] - left[1]) / PICTURE_H
            sides = ((left[2] - left[0]) / scale, (right[2] - right[0]) / scale)
            picture_w = (right[0] - left[2]) / scale
            aspect = (right[2] - left[0]) / (left[3] - left[1])
            check(abs(picture_w - PICTURE_W) <= 1.5 and all(36 <= s <= 41 for s in sides) and aspect <= 16 / 9 + 0.01 and aspect >= 16 / 9 - 0.04,
                  "%s: the native picture plus %.1f and %.1f extra columns, %.3f:1 (16:9 is 1.778)" % (label, sides[0], sides[1], aspect))
            at = (int(left[2] + (sprite_x + 4) * scale), int(left[1] + (sprite_y + 4) * scale))
            check(rows[at[1]][at[0]] == (0, 0, 0), "%s: the game sprite is suppressed (backdrop at its place: %s)" % (label, rows[at[1]][at[0]]))
            green, hud = box(rows, near((0, 255, 0))), box(rows, lambda p: p[0] > 250 and p[2] < 8 and p[1] < 8)
            check(green is not None and green[0] < left[2] and hud is not None, "%s: the virtual sprite left of the picture and the replacement HUD are drawn (%s %s)" % (label, green, hud))

        window("add and install", ["frames 8", *scd.add(bios, cue)] + mods.install(first) + mods.CONFIRM + mods.install(second) + mods.CONFIRM + mods.expect(patches=2, variant="vanilla"))
        settings.write_text("video.scanlines=0\n")   # the player's own global settings: no widescreen, so only the package's defaults can turn it on
        wide("package defaults", picture("first", "variant patched", build=True))
        check("video.widescreen=enhanced_gameplay" not in settings.read_text(), "package defaults: the global settings were not turned to widescreen (%r)" % settings.read_text()[:200])
        native("Vanilla", picture("vanilla", "variant vanilla", build=True))

        settings.write_text("video.widescreen_ratio=21:9\n")
        native("21:9, outside the declared 16:9", picture("too-wide", "variant patched"))
        settings.write_text("video.scanlines=0\n")

        game = json.loads((lib / "library.json").read_text())["games"][0]
        profiles = lib / "viewer-widescreen"
        profiles.mkdir(exist_ok=True)
        (profiles / ("sega-cd-%s+%s.cfg" % (game["sha256"], ids["first"]))).write_text("video.widescreen=original\n")
        native("the first mod's own profile (Original)", picture("profile-first", "variant patched"))
        wide("the second mod keeps its defaults", picture("profile-second", "variant patched=1", build=True))
        native("Vanilla after the profile", picture("profile-vanilla", "variant vanilla"))

        settings.write_text("video.widescreen=extended_backgrounds\nvideo.scanlines=0\n")
        before = settings.read_bytes()
        window("remove", mods.OPEN + ["patch_remove 0", "frames 10"] + mods.expect(modal=1) + ["patch_confirm delete", "wait_idle", "frames 20"] + mods.expect(modal=0, patches=1, variant="vanilla"))
        check(settings.read_bytes() == before, "remove: the global viewer settings are unchanged")
    print("launcher_sega_cd_picture_gui_test: every section ran")
    print("%d failures" % len(scd.failures))
    return 1 if scd.failures else 0


if __name__ == "__main__":
    sys.exit(main())
