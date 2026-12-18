#!/usr/bin/env python3
"""SEG-154 (ADR 0373): Sega CD mods on the native firmware, end to end with project-authored inputs only (tools/sega_cd_native_firmware_fixture.py case `mod_game`, the two gameplay examples).
No BIOS file of any kind exists in this test; the digest the packages require is an invented one.

Proves: (1) a package runs on the native firmware only when it says so, and every other combination is refused before a program exists; (2) a disc edit and a runtime mod (Luau and C11) have the
derived effect, frame by frame, and the two languages agree; (3) a build without the mod is the plain game; (4) runs are deterministic, a checkpoint resumes in a fresh process with the same final
state, and a state of another program is refused; (5) `mod disc-diff-run` and `mod test` take the native firmware and never exchange it with a BIOS.
usage: mod_scd_native_firmware_test.py <segarecomp-cli> <C compiler> <repo-root>"""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, PROGRAM  # noqa: E402

cli, CC, ROOT = Cli(sys.argv[1]), sys.argv[2], Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_disc_oracle as oracle  # noqa: E402

EXAMPLES = ROOT / "platforms/sega-cd/sdk/examples"
FIXTURE = ROOT / "tools/sega_cd_native_firmware_fixture.py"
BUDGET, DIGEST = "20000000", "5" * 64
EDIT_AT = 16 * 2048                   # the step word: the first word of LBA 16 of a cooked track
LENGTH = 200                          # the firmware and the drive take about 150 frames to start the game
EVENTS = {170: 0x20, 175: 0x10, 178: 0x08, 180: 0x00}
PAD = ",".join(f"{f}:1:0x{v:02x}" for f, v in EVENTS.items())

tmp = Path(tempfile.mkdtemp(prefix="segarecomp-scd-native-mod-"))
expect = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", "mod_game", "--out", str(tmp / "disc")], check=True, capture_output=True, text=True).stdout)
CUE = tmp / "disc/disc.cue"
IDENTITY = oracle.read_disc(CUE)["identity"]
STEP = int.from_bytes((tmp / "disc/track01.bin").read_bytes()[EDIT_AT:EDIT_AT + 2], "big")
cli.check(STEP == 1, "the fixture's step word is 1")


def invoke(*args):
    p = subprocess.run([cli.exe, *map(str, args)], capture_output=True, text=True, timeout=1500)
    try:
        return p.returncode, json.loads(p.stdout) if p.stdout.strip() else None, p
    except ValueError:
        return p.returncode, None, p


def ok(what, *args):
    rc, doc, p = invoke(*args)
    cli.check(rc == 0 and doc and doc.get("ok") is True, f"{what}: expected ok, got rc={rc} {doc} {p.stderr[-300:]}")
    return doc or {}


def refused(what, code, *args, contains=""):
    rc, doc, p = invoke(*args)
    cli.check(rc == 1 and doc and doc.get("ok") is False and doc.get("class") == code and contains in doc.get("error", ""), f"{what}: expected {code}, got rc={rc} {doc} {p.stderr[-200:]}")


def usage(what, *args):
    rc, _, p = invoke(*args)
    cli.check(rc == 2 and "usage" in p.stderr, f"{what}: expected a usage error, got rc={rc}")


def project(name, source="gameplay", bios=None, identity=IDENTITY):
    d = tmp / name
    shutil.copytree(EXAMPLES / source, d, ignore=shutil.ignore_patterns("README.md", "__pycache__", "tests.toml"))
    lines, out = (d / "mod.toml").read_text().splitlines(), []
    for line in lines:
        if line.startswith("disc_identity"):
            line = f'disc_identity = "{identity}"'
        elif line.startswith("requirement"):
            line = bios or f'requirement = "digest"\nsha256s = ["{DIGEST}"]\nnative_firmware = "supported"'
        elif line.startswith("sha256s"):
            continue
        elif line.startswith("start = "):
            line = f"start = {EDIT_AT}"
        out.append(line)
    (d / "mod.toml").write_text("\n".join(out) + "\n", newline="\n")
    return d


COMMON = ["--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--optimize", "0", "--jobs", "2", "--cache-dir", tmp / "objects"]
NATIVE = ["--firmware", "native"]


def build(name, target):
    out = tmp / ("build-" + name)
    doc = ok(f"disc-build {name}", "mod", "disc-build", target, "--cue", CUE, *NATIVE, "--out", out, *COMMON)
    if not doc.get("ok"):
        for log in ("vanilla.log", "modded.log"):
            if (out / log).exists():
                print((out / log).read_text()[-3000:])
        raise SystemExit(f"{name} did not build")
    return out, doc


def run(out, which="modded", extra=(), tag="r"):
    report = tmp / f"report-{tag}.json"
    report.unlink(missing_ok=True)
    args = [str(out / which / PROGRAM), "--disc-dir", str(CUE.parent)]
    if which == "modded":
        args += ["--disc-overlay", str(out / "disc-overlay.bin")]
    p = subprocess.run([*args, "--instruction-budget", BUDGET, "--report", str(report), *map(str, extra)], capture_output=True, text=True, timeout=300)
    lines = {}
    for line in p.stderr.splitlines():
        key, _, rest = line.partition(" ")
        if key.startswith("MOD_"):
            lines.setdefault(key, []).append(json.loads(rest))
    return {"rc": p.returncode, "mod": (lines.get("MOD_SUMMARY") or [{}])[-1], "refusal": (lines.get("MOD_REFUSED") or [{}])[-1].get("class"),
            "report": json.loads(report.read_text()) if report.exists() else {}, "stderr": p.stderr[-600:]}


def derived(start, step, modded):
    """The ten bytes at $FFC100..$FFC109 after each frame, from the rules of the game and the mod alone; `start` is the game's first frame (the one measured fact)."""
    pad, position, score, speed, count, out = 0, 0, 0, 0, 0, []
    for f in range(start, LENGTH):
        pad = EVENTS.get(f, pad)
        running = modded and bool(pad & 0x20)
        seen = (pad & ~0x20) | 0x08 if running else pad
        speed = 3 if running else 1
        count += 1
        position += speed * step if seen & 0x08 else 0
        score += 1 if seen & 0x10 else 0
        out.append("%04x%04x%02x%02x%04x%04x" % (count, position, speed, seen, step, score))
    return out


OBSERVE = ("--mod-frames", LENGTH, "--mod-pad", PAD, "--mod-ram", "0xc100:10")


def check_frames(what, result, step):
    """Every frame from the game's first one on is exactly the derived row. Returns the first frame."""
    frames = result["mod"].get("ram_frames", [])
    start = next((i for i, row in enumerate(frames) if int(row[:4], 16) == 1), None)
    cli.check(start is not None and start < min(EVENTS) and len(frames) == LENGTH and frames[start:] == derived(start, step, True),
              f"{what}: the frames follow from the rules (first game frame {start}) {frames[-6:]} {result['stderr'][-300:]}")
    return start


# ---- (1) what is accepted
plain = project("plain", bios=f'requirement = "digest"\nsha256s = ["{DIGEST}"]')
luau = project("luau")
native = project("native", "gameplay-native", bios='requirement = "class"\nclass = "segarecomp_native_us_model1"')
ids = {}
for name, d in (("plain", plain), ("luau", luau), ("native", native)):
    ids[name] = ok(f"pack {name}", "mod", "pack", d, "--out", tmp / f"{name}.segapatch").get("package_identity")
cli.check(ids["plain"] != ids["luau"], "declaring the native firmware is part of the package identity")
bad = project("bad-value", bios=f'requirement = "digest"\nsha256s = ["{DIGEST}"]\nnative_firmware = "yes"')
refused("another value of native_firmware", "E_FIELD_VALUE", "mod", "check", bad, contains="native_firmware")
out = ["--out", tmp / "never"]
refused("a package that only names a BIOS", "E_DISC_BIOS", "mod", "disc-build", plain, "--cue", CUE, *NATIVE, *out, *COMMON, contains="does not say that it supports the native firmware")
refused("a class that is a BIOS profile", "E_DISC_BIOS", "mod", "disc-build", project("bios-class", bios='requirement = "class"\nclass = "sega_cd_model1_v110_us"'), "--cue", CUE, *NATIVE, *out, *COMMON)
usage("both a BIOS and the native firmware", "mod", "disc-build", luau, "--cue", CUE, *NATIVE, "--bios", tmp / "none.bin", *out, *COMMON)
usage("neither", "mod", "disc-build", luau, "--cue", CUE, *out, *COMMON)
usage("a firmware profile without the native firmware", "mod", "disc-build", luau, "--cue", CUE, "--bios", tmp / "none.bin", "--firmware-profile", "us-model1", *out, *COMMON)
shutil.copytree(tmp / "disc", tmp / "disc-noregion")
track = bytearray((tmp / "disc-noregion/track01.bin").read_bytes())
track[0x1F0:0x1F3] = b"X  "
(tmp / "disc-noregion/track01.bin").write_bytes(track)
nowhere = tmp / "disc-noregion/disc.cue"
refused("a disc the native firmware does not serve", "E_DISC_BIOS", "mod", "disc-build", project("noregion", identity=oracle.read_disc(nowhere)["identity"]), "--cue", nowhere, *NATIVE, *out, *COMMON,
        contains="region_unrecognized")
cli.check(not (tmp / "never").exists(), "a refused build leaves no folder")

# ---- (2) + (3) the effect
builds, starts, states = {}, {}, {}
for name, target in (("luau", tmp / "luau.segapatch"), ("native", native)):
    builds[name], doc = build(name, target)
    cli.check(doc.get("firmware") == "native" and len(doc.get("firmware_identity", "")) == 64 and "bios_sha256" not in doc, f"{name}: the build record names the firmware, and no BIOS")
    status = json.loads((builds[name] / "modded/status.json").read_text())
    cli.check(status["firmware"]["kind"] == "native" and status["firmware"]["identity"] == doc["firmware_identity"] and status["bios_sha256"] is None, f"{name}: the program is a native-firmware program")
    first, second = run(builds[name], extra=OBSERVE, tag=name), run(builds[name], extra=OBSERVE, tag=name + "2")
    starts[name] = check_frames(name, first, 2)
    cli.check(first["mod"] == second["mod"] and first["report"] == second["report"] and not first["mod"].get("faulted"), f"{name}: deterministic, no fault")
    states[name] = first["mod"]
cli.check(starts["luau"] == starts["native"] and states["luau"]["final_work_ram_sha256"] == states["native"]["final_work_ram_sha256"], "Luau and C11 agree")
vanilla = run(builds["luau"], "vanilla", tag="vanilla")
cli.check(vanilla["report"].get("result") == "idle" or vanilla["report"].get("result") == "budget_exhausted", f"the original's program runs to its end ({vanilla['report'].get('result')}) {vanilla['stderr']}")
cli.check(run(builds["luau"], extra=("--bios", tmp / "disc/track01.bin"), tag="bios")["rc"] not in (0, 10, 11), "a native program takes no BIOS")

# ---- (4) state
state = tmp / "luau.scdstate"
saved = run(builds["luau"], extra=(*OBSERVE, "--mod-checkpoint", 173, "--mod-state-save", state), tag="save")
resumed = run(builds["luau"], extra=(*OBSERVE, "--mod-state-load", state), tag="load")
cli.check(saved["mod"].get("checkpoint") == "ok" and resumed["mod"].get("state_load") == "ok" and resumed["mod"]["state_sha256"] == saved["mod"]["state_sha256"] == states["luau"]["state_sha256"] and
          resumed["mod"]["final_work_ram_sha256"] == states["luau"]["final_work_ram_sha256"], f"a checkpoint resumes in a fresh process {resumed['stderr']}")
foreign = run(builds["native"], extra=(*OBSERVE, "--mod-state-load", state), tag="foreign")
cli.check(foreign["mod"].get("state_load") != "ok", "a state of another mod's program is refused")

# ---- (5) the other commands
diff = ok("disc-diff-run", "mod", "disc-diff-run", builds["luau"], "--cue", CUE, *NATIVE, "--budget", BUDGET, "--timeout", "300")
cli.check(diff.get("identical") is False, "the diff sees the mod")
(tmp / "some.bin").write_bytes(b"\0" * 0x20000)
refused("a diff with a BIOS of a native build", "E_DISC_BIOS", "mod", "disc-diff-run", builds["luau"], "--cue", CUE, "--bios", tmp / "some.bin", "--budget", BUDGET, "--timeout", "300", contains="native firmware")
usage("a diff without a firmware", "mod", "disc-diff-run", builds["luau"], "--cue", CUE, "--budget", BUDGET, "--timeout", "300")
rows = states["luau"]["ram_frames"][:starts["luau"]] + derived(starts["luau"], 2, True)
(luau / "tests.toml").write_text('[[scenario]]\nname = "run"\nframes = %d\nbudget = %s\ntimeout = 120\ninput = "%s"\nram = ["0xc100:10"]\ncheckpoint = 173\nexpect_ram_frames = %s\n' % (LENGTH, BUDGET, PAD, json.dumps(rows)), newline="\n")
done = ok("mod test", "mod", "test", luau, "--cue", CUE, *NATIVE, "--cc", CC, "--sdk-dir", ROOT / "platforms")
cli.check([s["passed"] for s in done.get("scenarios", [])] == [True], "the scenario passes with its checkpoint")
usage("mod test with both", "mod", "test", luau, "--cue", CUE, *NATIVE, "--bios", tmp / "some.bin", "--cc", CC, "--sdk-dir", ROOT / "platforms")
shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_scd_native_firmware_test")
