#!/usr/bin/env python3
"""ADR 0425: save states and rewind of a 32X game in its real window (SDL3's dummy video and sound), with real key events.

usage: s32x_viewer_states_test.py SEGARECOMP CC ROOT

A forced include gives the keys to SDL just before the host is serviced in a chosen frame. Every session has to end in exactly the machine that a run without a window has after as many frames.
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(sys.argv[3])
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests")]
import genesis_startup_bridge as bridge  # noqa: E402
import s32x_build_test  # noqa: E402

KEYS = """#ifdef S32X_DISPLAY
#include "sv_host.h"
#include <SDL3/SDL.h>
#include <cstdlib>
#include <fstream>
inline void serviced(SvHost *host, SvSample *sample) {
  static int frame = 0;
  ++frame;
  std::ifstream in(std::getenv("TEST_KEYS"));
  bool rewind = false;
  for (int at = 0, key = 0; in >> at >> key;)
    if (at == frame && key == SDL_SCANCODE_F7)
      rewind = true;
    else
      for (int down = 1; at == frame && down >= 0; --down) {
        SDL_Event e{};
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.scancode = static_cast<SDL_Scancode>(key);
        e.key.down = down != 0;
        SDL_PushEvent(&e);
      }
  if (rewind) // what F7 does; pressed, it would take the keys behind it from the queue before its screen is there
    (void)sv_host_open_rewind(host);
  sv_host_service(host, sample);
}
#define sv_host_service serviced
#endif
"""
F5, F7, F8, LEFT, RETURN, ESCAPE = 62, 64, 65, 80, 40, 41   # SDL scancodes


def main():
    sdl = bridge.find_sdl3()
    if sys.platform != "linux" or sdl is None:
        print("SKIP: this test needs SDL3 on a Linux host")
        return 77
    tool, cc = sys.argv[1:3]
    with tempfile.TemporaryDirectory() as name:
        tmp = pathlib.Path(name)
        rom = s32x_build_test.fix(s32x_build_test.cartridge())
        (tmp / "game.32x").write_bytes(rom)
        (tmp / "map.json").write_text(json.dumps(s32x_build_test.document(rom)))
        (tmp / "keys.h").write_text(KEYS)

        def build(out, *more):
            run = subprocess.run([tool, "32x", "build", "--rom", tmp / "game.32x", "--map", tmp / "map.json", "--output", tmp / out, "--runtime-dir", ROOT, "--cache-dir", tmp / "cache",
                                  "--cc", cc, "--optimize", "1", *more], capture_output=True, text=True, timeout=900)
            assert run.returncode == 0, run.stdout + run.stderr + ((tmp / out / "build.log").read_text()[-3000:] if (tmp / out / "build.log").exists() else "")
            return next(p for p in (tmp / out).iterdir() if p.stem.startswith("program") and p.suffix in ("", ".exe"))

        plain = build("plain")
        window = build("window", "--viewer", "1", "--sdl3-include", sdl[0][1], "--sdl3-lib", sdl[1][1], "--cxx", "c++", "--cxx-arg", "-include", "--cxx-arg", tmp / "keys.h")

        def headless(frames):
            return json.loads(subprocess.run([plain, tmp / "game.32x", "--instruction-budget", "90000000", "--frames", str(frames)], capture_output=True, text=True, timeout=120, check=True).stdout)

        def play(frames, keys=(), save=None, *more, **env):
            (tmp / "keys.txt").write_text("".join(f"{at} {key}\n" for at, key in keys))
            run = subprocess.run([window, tmp / "game.32x", "--instruction-budget", "90000000", "--frames", str(frames), *(["--save", save / "cartridge.srm"] if save else []), *more],
                                 capture_output=True, text=True, timeout=120,
                                 env={**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy", "SEGARECOMP_VIEWER_UNTHROTTLED": "1", "TEST_KEYS": str(tmp / "keys.txt"),
                                      "SEGARECOMP_VIEWER_SETTINGS": str(tmp / "viewer.cfg"), **env})
            assert run.returncode == 0, run.stdout + run.stderr + ((tmp / out / "build.log").read_text()[-3000:] if (tmp / out / "build.log").exists() else "")
            end = json.loads(run.stdout)
            assert end == headless(end["frames"]), (keys, end)
            return end["frames"]

        game = tmp / "save"
        game.mkdir()
        slot = game / "states" / "quick.sgstate"
        assert play(150) == 150
        assert play(60, [(20, F5)], game) == 60 and slot.is_file(), "the quick save wrote nothing"
        assert play(30, [(10, F8)], game) == 40, "another session did not go on from the saved frame"
        kept = slot.read_bytes()
        assert play(150, [(140, F7), (140, LEFT), (140, LEFT), (140, ESCAPE)], game) == 150, "looking back changed the game"
        back = play(150, [(140, F7), (140, LEFT), (140, LEFT), (140, RETURN)], game)
        assert 40 < back < 130, back
        assert play(150, [(140, F7), (140, LEFT), (140, LEFT), (140, RETURN)], game) == back, "rewinding is not reproducible"
        assert play(150, [(140, F7), (140, LEFT), (140, RETURN)], None, SEGARECOMP_REWIND="off") == 150, "rewind is there although it is switched off"
        assert slot.read_bytes() == kept and len(list(slot.parent.iterdir())) == 1, "rewind wrote a file"
        slot.write_bytes(kept[:-9] + bytes(9))
        assert play(30, [(10, F8)], game) == 30, "a damaged state was loaded"
        (tmp / "pads").write_text("1 0\n")
        slot.write_bytes(kept)
        assert play(30, [(5, F5), (10, F8)], game, "--pads", tmp / "pads") == 30 and slot.read_bytes() == kept, "a replay has states"
        # ADR 0426: the window plugs in the pad the header names, or the one the player chose.
        rom = s32x_build_test.pad_cartridge(rom)
        (tmp / "game.32x").write_bytes(rom)
        (tmp / "map.json").write_text(json.dumps(s32x_build_test.document(rom)))
        plain = build("plain-pads")
        window = build("window-pads", "--viewer", "1", "--sdl3-include", sdl[0][1], "--sdl3-lib", sdl[1][1], "--cxx", "c++", "--cxx-arg", "-include", "--cxx-arg", tmp / "keys.h")
        ends = {}
        for pads, setting in (("6", ""), ("3", "input.pad_type1=1\n"), ("6", "input.pad_type1=2\n")):
            (tmp / "viewer.cfg").write_text(setting)
            os.environ["SEGARECOMP_GENESIS_PADS"] = pads   # what the run without a window gets
            ends[pads] = headless(20)["digest"]
            play(20, SEGARECOMP_GENESIS_PADS="")
        assert ends["3"] != ends["6"], "the program does not tell the pads apart"
    print("32x viewer states test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
