#!/usr/bin/env python3
"""SEG-154-T009 (ADR 0371): the regional profiles of the native Sega CD firmware, on a project-authored disc that measures its own console (tools/sega_cd_native_region_fixture.py).

Every expectation is derived here from the public hardware numbers, never from the code under test:
  - 50 Hz machine: 53,203,424 Hz, 3,420 master clocks per line, 313 lines per frame; 60 Hz machine: 53,693,175 Hz, 262 lines. 100 frames are then 2.01217 s or 1.66882 s, in which a
    75 Hz drive ticks 150.9 or 125.2 times and a timer of 256 x 384 cycles of the 12.5 MHz sub processor expires 255.9 or 212.2 times: the two clocks with crystals of their own do not
    follow the television standard;
  - the version register's territory bits, status bit 0, the V counter at the two edges of the vertical-blank flag, one line interrupt per active line and one at the first blank line;
  - the profile's data: VDP register 3, what CLEAR_TABLES clears, whether the default V-INT handler raises level 2 of the sub;
  - the 240-line display: its lines, and a picture whose only non-black rows are 232-239;
  - the profile is in the program identity, --describe, the report and the build status; runs are identical across scheduler partitions;
  - whether main's bus request is granted while the sub program waits in the firmware, as the originals do it (_WAITVSYNC, the kernel loop);
  - a state saved by a program of one profile is refused by a program of another profile of the SAME disc, and a 50 Hz program's states restore exactly.
usage: sega_cd_native_region_test.py <segarecomp> <cc> <source-root>
"""
import json
import math
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_snapshot_test as S  # noqa: E402  (same arguments)

FIXTURE = S.ROOT / "tools" / "sega_cd_native_region_fixture.py"
BUDGET = "40000000"
check = S.check


class Profile:
    def __init__(self, name, letter, version, pal, register3, window_table, ifl2):
        self.name, self.letter, self.version, self.pal, self.register3, self.window_table, self.ifl2 = name, letter, version, pal, register3, window_table, ifl2
        self.master, self.lines = (53203424, 313) if pal else (53693175, 262)

    def hundred_frames(self):
        return 100 * self.lines * 3420 / self.master


# $A10001: bit 7 overseas, bit 6 PAL, bit 5 no drive (0 here), version 0
PROFILES = [Profile("us-model1", "U", 0x80, False, 0x34, False, True), Profile("us-model2", "U", 0x80, False, 0x28, True, True), Profile("jp-model1", "J", 0x00, False, 0x28, True, False),
            Profile("jp-model2", "J", 0x00, False, 0x28, True, False), Profile("eu-model1", "E", 0xC0, True, 0x34, False, True), Profile("eu-model2", "E", 0xC0, True, 0x28, True, True)]


def build_disc(tmp, region, v30):
    out = tmp / ("disc-" + region + ("-v30" if v30 else ""))
    if not out.exists():
        subprocess.run([sys.executable, str(FIXTURE), "build", "--out", str(out), "--region", region, *(["--v30"] if v30 else [])], check=True, capture_output=True, text=True)
    return out


def build_program(tmp, disc, tag, profile=None, viewer=False):
    out = tmp / ("build-" + tag)
    done = subprocess.run([S.SEGARECOMP, "sega-cd", "build", "--cue", str(disc / "disc.cue"), "--firmware", "native", *(["--firmware-profile", profile] if profile else []), "--output", str(out), "--runtime-dir",
                           str(S.ROOT), "--cc", S.CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", str(tmp / "objects"), *(["--viewer", "1", "--viewer-host-source", str(S.HOST)] if viewer else [])],
                          capture_output=True, text=True, timeout=1500)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    check(done.returncode == 0 and status.get("status") == "ok", f"{tag}: the native program builds" + ("" if done.returncode == 0 else ": " + (done.stdout + done.stderr)[-400:]))
    return out, status


def run(program, disc, *extra):
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--instruction-budget", BUDGET, *extra], capture_output=True, text=True, timeout=300)
    try:
        return json.loads(done.stdout)
    except ValueError:
        return {"result": "unparsable", "stdout": done.stdout[:500], "exit": done.returncode}


def measure(tmp, p):
    disc = build_disc(tmp, p.letter, p.pal)
    model2 = p.name.endswith("2")
    out, status = build_program(tmp, disc, p.name, p.name if model2 else None)   # Model 1 is what the disc's region chooses by itself
    program = out / status.get("program", "program")
    dump = tmp / ("dump-" + p.name)
    dump.mkdir()
    r = run(program, disc, "--dump-dir", str(dump), "--audio-pcm", str(tmp / "audio.pcm"))
    ram = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(65536)
    word = lambda at: int.from_bytes(ram[0xC000 + at:0xC002 + at], "big")
    name = p.name
    check(r["result"] == "idle" and ram[0xC0FE] == 0xA5, f"{name}: the disc's program ran to its end ({r['result']}, {r.get('stop')})")
    check(r.get("firmware", {}).get("profile") == name and status.get("firmware", {}).get("compatibility_profile") == name and status["firmware"]["timing"] == ("pal" if p.pal else "ntsc")
          and status["firmware"]["hardware_model"] == ("model2" if model2 else "model1"), f"{name}: the profile in the report and the build status ({status.get('firmware')})")
    said = json.loads(subprocess.run([str(program), "--describe"], capture_output=True, text=True, timeout=60).stdout)
    check(said["firmware"]["compatibility_profile"] == name and said["firmware"]["identity"] == status["firmware"]["identity"], f"{name}: --describe names the profile and the same identity")
    check(word(0x10) == p.version and word(0x12) & 1 == (1 if p.pal else 0), f"{name}: version register {word(0x10):#x}, status bit 0 {word(0x12) & 1}")
    check(ram[0xC016] == ord(p.letter) and ram[0xC020:0xC030] == name.upper().ljust(16).encode(), f"{name}: the ROM shape names region and profile ({ram[0xC016:0xC018]!r}, {ram[0xC020:0xC030]!r})")
    check(word(0x14) == 0x8300 | p.register3, f"{name}: default VDP register 3 ({word(0x14):#x})")
    check((4 <= word(0x30) <= 5) if p.ifl2 else word(0x30) == 0, f"{name}: level 2 of the sub under the default V-INT handler, over four vertical blanks: {word(0x30)}")
    # the display
    check(word(0x42) == p.lines, f"{name}: {word(0x42)} lines per frame by the V counter")
    if p.pal:   # the 60 Hz machine's flag has an older phase of its own (contract section 18), so its edges and the interrupts between them are not this test's
        check((word(0x40), word(0x44)) == (224, 255), f"{name}: the vertical-blank flag rises in line 224 and falls in the frame's last line ({word(0x40)}, {word(0x44)})")
        check(word(0x48) == 225, f"{name}: 224 line interrupts in the display and one at the first blank line ({word(0x48)})")
        check((word(0x60), word(0x62), word(0x64), word(0x68)) == (240, 313, 255, 241), f"{name}: the 240-line display has 313 lines, 240 of them active ({[word(a) for a in (0x60, 0x62, 0x64, 0x68)]})")
    on, period = (17, 25) if p.pal else (20, 30)                                  # half a second in frames: ADR 0371 section 3
    check(abs(word(0x54) - on) <= 1 and word(0x56) - word(0x54) == period - on, f"{name}: LED mode 0 changes after {word(0x54)} and {word(0x56)} level-2 ticks")
    # the clocks that are not the television's
    seconds = p.hundred_frames()
    for at, what, expected in ((0x50, "75 Hz drive ticks", seconds * 75), (0x52, "timer interrupts", seconds * 12500000 / (256 * 384))):
        check(math.floor(expected) <= word(at) <= math.ceil(expected), f"{name}: {word(at)} {what} in 100 frames (expected {expected:.2f})")
    frames = r["ticks"] / (p.master * 500000) * 44100                            # a tick is 1/500,000 master clock
    display = 44100 * p.lines * 3420 / p.master                                  # the mix is brought forward at the machine's events, so the end of a stopped program may be missing: less than a frame
    check(all(-display < r["audio"][k] - frames <= 2 for k in ("frames", "fm_frames")), f"{name}: 44,100 audio frames per second of this master clock ({r['audio']['frames']}, {r['audio']['fm_frames']}; {frames:.1f})")
    # CLEAR_TABLES over a VRAM full of $FF: the first sprite's two words, planes A and B with what lies between, and with the window table at $A000 its 64 x 28 cells
    vram = (dump / "vram.bin").read_bytes() if (dump / "vram.bin").exists() else bytes(65536)
    cleared = [(0xA000, 0xAE00)] * p.window_table + [(0xB800, 0xB804), (0xC000, 0x10000)]
    expected = bytearray(b"\xff" * (0x10000 - 0x9E00))
    for a, b in cleared:
        expected[a - 0x9E00:b - 0x9E00] = bytes(b - a)
    if p.pal:
        expected[0xCE80 - 0x9E00:0xCF00 - 0x9E00] = (0x9E00 // 32).to_bytes(2, "big") * 64
    check(vram[0x9E00:] == bytes(expected), f"{name}: CLEAR_TABLES clears {[f'{a:x}-{b - 1:x}' for a, b in cleared]} and nothing else")
    return disc, program, r, status


def picture(tmp, p, disc, program):
    """The 240-line picture: white in rows 232-239, the backdrop elsewhere, from the final state and from the lines sampled while it was displayed; --slice runs are the same run."""
    ppm = tmp / "frame.ppm"
    r = run(program, disc, "--frame", str(ppm))
    magic, size, _, pixels = ppm.read_bytes().split(b"\n", 3)
    width, height = map(int, size.split())
    rows = [set(pixels[3 * width * y + 3 * x:3 * width * y + 3 * x + 3] for x in range(width)) for y in range(height)]
    check((magic, width, height) == (b"P6", 320, 240) and all(len(row) == 1 for row in rows) and [y for y in range(height) if rows[y] == {b"\xff\xff\xff"}] == list(range(232, 240)) and rows[0] == {b"\0\0\0"},
          f"{p.name}: the final picture is 320 x {height}, white in rows 232-239 only")
    last = r["bios_profile"]["vblank_onsets"]
    captures = tmp / "captures"
    captures.mkdir()
    c = run(program, disc, "--capture-onset", "60", "--capture-onset", str(last), "--capture-dir", str(captures))["frame_captures"]
    check([(x["status"], x["height"]) for x in c] == [("written", 224), ("written", 240)], f"{p.name}: a frame of the 224-line part and one of the 240-line part are captured with their own height ({c})")
    canon = captures / f"canon_{last}.bin"                                        # width, height, then a word per pixel: $200 | 9-bit colour
    derived = (320).to_bytes(2, "little") + (240).to_bytes(2, "little") + b"".join((0x3FF if 232 <= y else 0x200).to_bytes(2, "little") * 320 for y in range(240))
    check(canon.exists() and canon.read_bytes() == derived, f"{p.name}: the last captured frame, sampled line by line, is the same picture")
    same = {json.dumps(run(program, disc, *slices), sort_keys=True) for slices in ((), ("--slice-ticks", "777777"), ("--slice-ticks", "1710000001"), ("--slice-seed", "5"))}
    check(len(same) == 1, f"{p.name}: four scheduler partitions give one report")


def snapshots(tmp):
    """The 50 Hz machine through the state codec, and the refusal across profiles."""
    disc = build_disc(tmp, "E", True)
    out, _ = build_program(tmp, disc, "eu-viewer", viewer=True)
    prog = {"exe": out / ("program-viewer" + S.EXE), "disc": disc, "bios": None, "dir": out, "args": ["--instruction-budget", BUDGET], "set": "main:d7=0"}
    _, ref = S.session(prog, ["154 quit"], 0, tmp, "eu-ref")
    check(ref is not None and max(ref["H"]) >= 150, f"eu-model1 states: the reference run ({max(ref['H']) if ref else None} frames)")
    for phase, window in ((0, 7), (3, 7)):
        plan, t = [], 1 + phase
        while t + window < 150:
            plan += [f"{t} snap 1", f"{t + window - 1} restore 1"]
            t += window
        _, obs = S.session(prog, plan + ["150 quit"], 0, tmp, f"eu-sweep{phase}")
        check(obs is not None and len(obs["S"]) == len(plan) and all(" ok" in x for x in obs["S"]), f"eu-model1 states: every snapshot and restore of sweep {phase} succeeds")
        if obs:
            S.consistent(obs, ref, f"eu-model1 states, sweep {phase}, over both display heights")
    # states a 50 Hz machine cannot have, with a correct digest
    S.session(prog, ["150 snap 1", f"150 dump 1 {tmp / 'tall.scd'}", "151 quit"], 0, tmp, "tall")
    data = (tmp / "tall.scd").read_bytes()
    at, length = S.sections(data)[20]
    tall = 1 + 16 * (24 * 2 + 128 + 80)                                          # the height and sixteen lines of 24 registers, colours and vertical scroll
    check(data[at + length - tall] == 1, "eu-model1 states: the section of the 240-line display ends with the display's height and its last 16 lines")
    for label, value in (("a display height that does not exist", 2), ("224 lines with the state of 240", 0)):
        bad = bytearray(data)
        bad[at + length - tall] = value
        (tmp / "bad.scd").write_bytes(S.sha_fix(bad))
        _, obs = S.session(prog, [f"4 slurp 3 {tmp / 'bad.scd'}", "5 restore 3", "9 quit"], 0, tmp, "bad")
        check(obs is not None and any("restore 3" in x and "values the console cannot have" in x for x in obs["S"]) and all(v[0] == ref["H"][k][0] for k, v in obs["H"].items()), f"eu-model1 states: refused ({label}), the machine unchanged")
    # one disc, two profiles
    disc = build_disc(tmp, "U", False)
    programs = []
    for name in ("us-model1", "us-model2"):
        out, _ = build_program(tmp, disc, name + "-viewer", name, viewer=True)
        programs.append({"exe": out / ("program-viewer" + S.EXE), "disc": disc, "bios": None, "dir": out, "args": ["--instruction-budget", BUDGET], "set": "main:d7=0"})
    S.session(programs[0], ["20 snap 1", f"20 dump 1 {tmp / 'us1.scd'}", "21 quit"], 0, tmp, "us1")
    _, own = S.session(programs[0], [f"4 slurp 3 {tmp / 'us1.scd'}", "5 restore 3", "9 quit"], 0, tmp, "us1-own")
    check(own is not None and any("restore 3 ok" in x for x in own["S"]), "a state of us-model1 loads in another process of the same program")
    _, clean = S.session(programs[1], ["9 quit"], 0, tmp, "us2")
    _, other = S.session(programs[1], [f"4 slurp 3 {tmp / 'us1.scd'}", "5 restore 3", "9 quit"], 0, tmp, "us2-other")
    said = [x for x in other["S"] if "restore 3" in x] if other else []
    check(len(said) == 1 and " ok" not in said[0] and other["H"] == clean["H"], f"us-model2 refuses the state of us-model1 for the same disc and is unchanged ({said})")


def bus_request(tmp):
    """Main takes the sub's bus with no level 2 raised. Expected values are what the originals do (ADR 0371 section 3, observed black box): _WAITVSYNC never STOPs, so the grant arrives; a US or
    European kernel loop STOPs, so there it does not; a Japanese one spins, as that region's security block needs the grant."""
    for region, wait, granted in (("J", "idle", 1), ("J", "vsync", 1), ("U", "vsync-loop", 1), ("E", "vsync-loop", 1), ("U", "idle", 0), ("E", "idle", 0)):
        name = f"busreq-{region}-{wait}"
        disc = tmp / ("disc-" + name)
        subprocess.run([sys.executable, str(FIXTURE), "build", "--out", str(disc), "--region", region, "--busreq", wait], check=True, capture_output=True, text=True)
        out, status = build_program(tmp, disc, name)
        dump = tmp / ("dump-" + name)
        dump.mkdir()
        r = run(out / status.get("program", "program"), disc, "--dump-dir", str(dump))
        ram = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(65536)
        check(ram[0xC0FE] == 0xA5 and ram[0xC010:0xC012] == granted.to_bytes(2, "big"), f"region {region}, sub program {wait}: main's bus request is {'granted' if granted else 'not granted'} ({r['result']}, {ram[0xC010:0xC012].hex()})")


def main():
    with tempfile.TemporaryDirectory(prefix="scd-native-region-") as tmp:
        tmp = pathlib.Path(tmp)
        identities = {}
        for p in PROFILES:
            disc, program, r, status = measure(tmp, p)
            identities[p.name] = (r.get("disc_identity"), r.get("program_identity"), status.get("firmware", {}).get("identity"))
            if p.name == "eu-model1":
                picture(tmp, p, disc, program)
        check(len({i[2] for i in identities.values()}) == len(PROFILES) and len({i[1] for i in identities.values()}) == len(PROFILES), "six profiles, six firmware identities and six program identities")
        for region in "UJE":
            one, two = (identities[p.name] for p in PROFILES if p.letter == region)
            check(one[0] == two[0], f"region {region}: Model 1 and Model 2 ran the same disc")
        snapshots(tmp)
        bus_request(tmp)
    print(f"{len(S.failures)} failure(s)")
    return 1 if S.failures else 0


if __name__ == "__main__":
    sys.exit(main())
