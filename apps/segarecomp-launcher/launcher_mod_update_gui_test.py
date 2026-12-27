#!/usr/bin/env python3
"""ADR 0414: adding a newer version of a mod through the real launcher window (SDL dummy video, software renderer) and the product doubles. Synthetic identities only.

  offer     the sheet of the first version offers nothing; with saves in 1.0.0 the sheet of 1.1.0 offers them, ticked
  copy      confirming copies the battery save, the save states and the options, names the older version for the program, and changes nothing in 1.0.0
  decline   with the box cleared the newer version starts empty
  waiting   while a game of the older version is being prepared nothing is copied; it is when the newer version turns on

usage: launcher_mod_update_gui_test.py <Segarecomp> <fake_segarecomp> <fake_game> <segarecomp-cli> <source root>
Review captures: UPDATE_SHOTS=<dir>.
"""
import concurrent.futures
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

from launcher_mods_gui_test import MODS, OPEN, Profile, Runner, expect, manifest_identity, sha, synthetic_rom


def main():
    exe, fake_cli, fake_game, real_cli, root = sys.argv[1:6]
    fixtures = pathlib.Path(root) / "tests/fixtures/mod_scenery"
    r = Runner()
    shots = os.environ.get("UPDATE_SHOTS")

    def shot(name):
        return [f"shot {pathlib.Path(shots) / (name + '.png')}", "frames 3"] if shots else []

    with tempfile.TemporaryDirectory() as d:
        tmp = pathlib.Path(d)

        def pack(version):
            project = tmp / ("project-" + version)
            (project / "src").mkdir(parents=True)
            shutil.copy(fixtures / "provider.c", project / "src/provider.c")
            (project / "mod.toml").write_text((fixtures / "mod.toml").read_text().replace("@@SHA@@", sha(synthetic_rom(1))).replace('version = "0.1.0"', f'version = "{version}"'))
            out = tmp / (version + ".segapatch")
            done = subprocess.run([real_cli, "mod", "pack", str(project), "--out", str(out)], text=True, capture_output=True, timeout=300)
            assert done.returncode == 0 and json.loads(done.stdout)["ok"], done.stdout
            return out

        old, new = pack("1.0.0"), pack("1.1.0")
        old_id, new_id = manifest_identity(old), manifest_identity(new)
        size = os.environ.get("UPDATE_SIZE", "720x520")

        def profile(name):
            p = Profile(tmp, name, exe, fake_cli, fake_game, synthetic_rom(1), "game0.md", size)
            script = OPEN + MODS + [f"patch_pick {old}", "frames 12"] + expect(modal=1, modal_carry="-") + ["patch_confirm", "frames 20"] + expect(patches=1, variant="patched") + ["quit"]
            r.check(name + ": first version", script, p.run(script))
            saves = p.lib / "saves/genesis" / sha(p.source) / "mods"
            options = p.lib / "viewer-widescreen"
            files = {saves / old_id / "cartridge.srm": b"battery", saves / old_id / "states/quick.sgstate": b"quick", saves / old_id / "states/slot-1.sgstate": b"one",
                     saves / old_id / "states/auto.sgstate": b"auto", options / f"genesis-{sha(p.source)}+{old_id}.cfg": b"widescreen_width = 40\n"}
            for path, data in files.items():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            return p, files

        def copied(p, files):
            return {path: pathlib.Path(str(path).replace(old_id, new_id)) for path in files}

        def copy():   # offered, ticked, copied
            p, files = profile("copy")
            script = OPEN + MODS + [f"patch_pick {new}", "frames 12"] + expect(modal=1, modal_carry="on:1.0.0") + shot("update-sheet") + ["patch_confirm", "frames 20"]
            script += expect(modal=0, patches=2, variant="patched", patch_notice="Scenery fixt") + shot("updated") + ["quit"]
            trace = p.run(script)
            r.check("copy", script, trace)
            r.expect("carry=done battery=1 states=2 options=1" in trace and
                     "toast=Scenery fixture (native) 1.1.0 was added and is on. It has your saves, 2 save states and options from version 1.0.0." in trace, f"the player is told: {trace!r}")
            for path, target in copied(p, files).items():
                r.expect(path.read_bytes() == files[path], f"1.0.0 keeps {path.name}")
                if path.name == "auto.sgstate":
                    r.expect(not target.exists(), "Resume belongs to 1.0.0")
                else:
                    r.expect(target.is_file() and target.read_bytes() == files[path], f"1.1.0 has {path.name}")
            states = p.lib / "saves/genesis" / sha(p.source) / "mods" / new_id / "states"
            r.expect((states / "carried-from").read_text() == old_id + "\n", "the program is told where the states came from")

        def decline():   # the box cleared
            p, files = profile("decline")
            script = OPEN + MODS + [f"patch_pick {new}", "frames 12", "patch_carry 0", "frames 4"] + expect(modal_carry="off:1.0.0") + ["patch_confirm", "frames 20"] + expect(patches=2, variant="patched") + ["quit"]
            trace = p.run(script)
            r.check("decline", script, trace)
            r.expect(not any(line.startswith("carry=") for line in trace) and not any(t.exists() for t in copied(p, files).values()), "nothing is copied")

        def waiting():   # something of this game runs: the copy waits with the switch
            p, files = profile("waiting")
            hold = tmp / "hold"
            hold.write_text("x")
            script = OPEN + MODS + ["build", "frames 30"] + expect(building=1) + [f"patch_pick {new}", "frames 12"] + expect(modal_carry="on:1.0.0") + ["patch_confirm", "frames 20"] + expect(patches=2, building=1)
            script += ["cancel_build", "wait_idle", "frames 20", "quit"]
            trace = p.run(script, {"FAKE_BUILD_HOLD": str(hold), "FAKE_HOLD_MS": "240000"})
            r.check("waiting", script, trace)
            r.expect("carry=done battery=1 states=2 options=1" in trace, f"copied when the newer version turned on: {trace!r}")
            r.expect((p.lib / "saves/genesis" / sha(p.source) / "mods" / new_id / "cartridge.srm").is_file(), "and the save is there")

        with concurrent.futures.ThreadPoolExecutor(3) as pool:   # three profiles of their own
            for done in [pool.submit(part) for part in (copy, decline, waiting)]:
                done.result()

    for failure in r.failures:
        print("FAIL", failure)
    print("launcher_mod_update_gui_test:", "FAILED" if r.failures else "ok")
    return 1 if r.failures else 0


if __name__ == "__main__":
    sys.exit(main())
