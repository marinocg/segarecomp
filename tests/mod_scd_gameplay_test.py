#!/usr/bin/env python3
"""SEG-148-T005/T006/T007/T012 (ADR 0329): Sega CD mods end to end with FABRICATED inputs only (platforms/sega-cd/sdk/examples/gameplay and gameplay-native, a project-authored BIOS image and disc from
tools/sega_cd_bios_loader_fixture.py case `mod_game`; no console BIOS, no commercial data).

The developer workflow runs on the real product: init -> check -> build -> pack -> install -> test, then the REAL programs `mod disc-build` makes (the original disc built Vanilla; the patched disc
built with the ONE Sega CD mod scheduler and either the Luau VM with the verified scripts or the package's C11 provider), every run bounded by an instruction budget and a timeout.

Proves: (1) deterministic packaging with pinned identities; (2) the gameplay effect against an independent hand derivation (the disc extent edit and the script's effect together); (3) Luau and C11 identical
(write witness, work RAM, every frame); (4) a program without a mod reports exactly what the product reported BEFORE the mod layer existed, and a mod that only logs leaves every guest artifact identical;
(5) replay, save/restore in a FRESH process and rewind end in the identical canonical state; foreign, damaged and other-disc states are refused; a guest-affecting mod without state.mod never produces a
state; (6) faults (non-owner Word RAM, undeclared range, illegal phase, read-only space, undeclared space) disable only the mod, deterministically, and the guest ends exactly as without it;
(7) every unsupported or undeclared declaration is refused before a program exists.
usage: mod_scd_gameplay_test.py <segarecomp-cli> <C compiler> <repo-root> [all|workflow|gameplay|faults]"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, PROGRAM  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
parser.add_argument("cli")
parser.add_argument("compiler")
parser.add_argument("root", type=Path)
parser.add_argument("part", choices=("all", "workflow", "gameplay", "faults"), default="all", nargs="?")
args = parser.parse_args()
cli = Cli(args.cli)
VIEWER_PROGRAM = "program-viewer" + (".exe" if sys.platform == "win32" else "")
EXE, CC, ROOT = cli.exe, args.compiler, args.root.resolve()
sys.path.insert(0, str(ROOT / "tools"))
import sega_cd_disc_oracle as oracle  # noqa: E402
import sega_cd_overlay as overlay  # noqa: E402

EXAMPLES = ROOT / "platforms/sega-cd/sdk/examples"
tmp = Path(tempfile.mkdtemp(prefix="segarecomp-scd-mod-"))
subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_game", "--out", str(tmp / "fx")], check=True, capture_output=True, text=True)
truth = json.loads((tmp / "fx/expected.json").read_text())
CUE, BIOS = tmp / "fx/disc/disc.cue", tmp / "fx/bios.bin"
BUDGET, BUILD_BUDGET = "20000000", "3000000"

# ---- pinned values (a change of the fixture, the example, the packer or the trusted compiler changes them on purpose) ----
DISC_IDENTITY = "ec3e0826db0524bd91a033c6945eb3af77dea3f17fe55ef41522421760a701e2"
BIOS_SHA = "2d54d11db971067a9b8cde05246b3e712dfe4fa23c816d0a884310c5dd8e5b8a"
PINNED = {"luau": ("a2f4415dc9ea4be5a0182c317de1486aafd8e5a21f69c659b491308d846c47ce", "c48f4705560ace658abe387b4bc4bb0aec747e54f5b6c2613c124b47bd1539de"),
          "native": ("82ef80de6efb7013d5a14d85b6a252122c9538088726ecd42a1474098b5c658d", "c7a309802f327809517e3a687893032dca2117dcc6d99fbbf07ed3d1eb1fffed")}
# The Vanilla program's complete run report of this fixture, recorded with the product and runtime of main@79b88d4 (before the mod layer): a program without a mod is unchanged, byte for byte.
VANILLA_GOLDEN_REPORT = "7e15827b722a4e68e964b13ed3fdf25b12847f025752b6cd4b130f3a442e46d7"   # SEG-175-T001: the status bits follow the machine's own vertical blank (one more onset in this run)

cli.check(oracle.read_disc(CUE)["identity"] == DISC_IDENTITY and sha(BIOS.read_bytes()) == BIOS_SHA == truth["rom_sha256"], "the fixture disc and BIOS are deterministic and pinned")


def invoke(*args):
    """The CLI with a timeout long enough for the commands that build programs."""
    p = subprocess.run([cli.exe, *map(str, args)], capture_output=True, text=True, timeout=1500)
    try:
        doc = json.loads(p.stdout) if p.stdout.strip() else None
    except ValueError:
        doc = None
    return p.returncode, doc, p


def ok(what, *args):
    rc, doc, p = invoke(*args)
    cli.check(rc == 0 and doc and doc.get("ok") is True, f"{what}: expected ok, got rc={rc} {doc} {p.stderr[-300:]}")
    return doc or {}


def refused(what, code, *args, contains=None):
    rc, doc, p = invoke(*args)
    cli.check(rc == 1 and doc and doc.get("ok") is False and doc.get("class") == code and (contains is None or contains in doc.get("error", "")),
              f"{what}: expected {code}, got rc={rc} {doc and (doc.get('class'), doc.get('error'))} {p.stderr[-200:]}")


def example(name, source="gameplay", mutate=None, script=None, edits=True):
    d = tmp / name
    shutil.copytree(EXAMPLES / source, d, ignore=shutil.ignore_patterns("README.md", "__pycache__"))
    toml = (d / "mod.toml").read_text()
    if not edits:   # drop the disc extent edit: the Patched disc is the original disc
        head, tail = toml.split("# The verified disc extent edit", 1)
        toml = head + tail[tail.index('[[source]]\nkind = "luau-source"'):]
        shutil.rmtree(d / "disc")
    if mutate:
        toml = mutate(toml)
    (d / "mod.toml").write_text(toml, newline="\n")
    if script is not None:
        (d / "scripts/main.luau").write_text(script, newline="\n")
    return d


BUILD_ARGS = ["--cue", CUE, "--bios", BIOS, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--optimize", "0", "--jobs", "2", "--cache-dir", tmp / "objects"]


def disc_build(name, project):
    out = tmp / ("build-" + name)
    doc = ok(f"disc-build {name}", "mod", "disc-build", project, "--out", out, *BUILD_ARGS)
    if not doc.get("ok"):
        for log in ("vanilla.log", "modded.log"):
            if (out / log).exists():
                print((out / log).read_text()[-3000:])
        raise SystemExit(f"mod_scd_gameplay_test: {name} did not build")
    cli.check(not (out / "disc").exists() and (out / "disc-overlay.bin").is_file(), f"disc-build {name} keeps an overlay and no patched disc")
    overlay.materialize(out, CUE, out / "disc")   # the test's own patched copy: the oracle and the ordinary `sega-cd build` read it; programs run with the overlay
    return out, doc


def program(build, which="modded"):
    return build / which / PROGRAM


def run(build, extra=(), which="modded", disc=None, budget=BUDGET, tag="r"):
    report = tmp / f"report-{tag}.json"
    report.unlink(missing_ok=True)
    args = ["--disc-dir", str(disc)] if disc else overlay.disc_args(build, CUE, which == "modded")
    p = subprocess.run([str(program(build, which)), *args, "--bios", str(BIOS), "--instruction-budget", budget, "--report", str(report), *map(str, extra)],
                       capture_output=True, text=True, timeout=300)   # bounded: instruction budget and timeout
    lines = {}
    for line in p.stderr.splitlines():
        key, _, rest = line.partition(" ")
        if key.startswith("MOD_"):
            lines.setdefault(key, []).append(json.loads(rest))
    return {"rc": p.returncode, "lines": lines, "mod": (lines.get("MOD_SUMMARY") or [None])[-1], "report": report.read_text().strip() if report.exists() else "",
            "refusal": (lines.get("MOD_REFUSED") or [{}])[-1].get("class"), "log": [e["line"] for e in lines.get("MOD_LOG", [])], "stderr": p.stderr[-600:]}


START, LENGTH, PAD = 25, 45, "30:1:0x20,35:1:0x10,38:1:0x08,40:1:0x00"


def derived(step, modded):
    """The ten bytes at $FFC100..$FFC109 after each frame, from the rules alone (the one measured fact: the game's first step is in frame 25)."""
    pad, position, score, speed, count, out = 0, 0, 0, 0, 0, []
    events = {30: 0x20, 35: 0x10, 38: 0x08, 40: 0x00}
    for f in range(LENGTH):
        pad = events.get(f, pad)
        running = modded and bool(pad & 0x20)
        seen = (pad & ~0x20) | 0x08 if running else pad
        if f < START - 1:
            out.append("0" * 20)
            continue
        if f < START:   # the game's record is set up one frame before its first step
            out.append("%04x%04x%02x%02x%04x%04x" % (0, 0, 1, 0, step, 0))
            continue
        speed = 3 if running else 1
        count += 1
        position += speed * step if seen & 0x08 else 0
        score += 1 if seen & 0x10 else 0
        out.append("%04x%04x%02x%02x%04x%04x" % (count, position, speed, seen, step, score))
    return out


OBSERVE = ("--mod-frames", LENGTH, "--mod-pad", PAD, "--mod-ram", "0xc100:10")


def guest(report):
    """The run report without the process-lifetime counters the Sega CD codec deliberately does not save (ADR 0279): sectors delivered to the CDC, latched H-interrupt requests and the live-input
    tallies. Everything else (clocks, both processors, devices, every memory digest) must be equal."""
    doc = json.loads(report)
    del doc["input"], doc["hint_latched"], doc["cdd"]["delivered"]
    return doc


def pack_gameplay_examples():
    packages = {}
    for kind, source in (("luau", "gameplay"), ("native", "gameplay-native")):
        project = example(kind, source)
        packed = tmp / f"{kind}.segapatch"
        doc = ok(f"pack {kind} for gameplay", "mod", "pack", project, "--out", packed)
        cli.check((doc["package_identity"], doc["content_digest"]) == PINNED[kind], f"{kind}: pinned gameplay package")
        packages[kind] = (project, packed, doc["package_identity"])
    return packages


# SEG-144-T007: a `load` that exhausts the VM memory quota ONLY in a fresh program (no guest frame has run: restore itself calls save() first, so "never saved" would not tell), so the checkpoint's own
# round trip passes and a later restore is refused by a host-time-dependent fault
HOG_ON_FRESH_LOAD = """
local ran_a_frame = false
local inner_post_input, inner_load = post_input, load
function post_input(frame) ran_a_frame = true return inner_post_input(frame) end
function load(s)
  if not ran_a_frame then local keep = {} for i = 1, 4096 do keep[i] = buffer.create(1048576) end end
  inner_load(s)
end
"""


def check_workflow():
    initialised = tmp / "initialised"
    ok("mod init", "mod", "init", initialised, "--platform", "sega-cd", "--id", "my-scd-mod", "--template", "luau")
    cli.check((initialised / "mod.toml").is_file() and 'platform = "sega-cd"' in (initialised / "mod.toml").read_text() and (initialised / "types/segarecomp.d.luau").is_file(), "init writes a Sega CD project with declarations")
    refused("an unfilled disc template does not check", "E_FIELD_MISSING", "mod", "check", initialised)
    template = (initialised / "mod.toml").read_text().replace('# disc_identity = "<64 hex digits>"', f'disc_identity = "{DISC_IDENTITY}"').replace(
        '# [bios]\n# requirement = "digest"\n# sha256s = ["<64 hex digits>"]', f'[bios]\nrequirement = "digest"\nsha256s = ["{BIOS_SHA}"]')
    (initialised / "mod.toml").write_text(template, newline="\n")
    ok("the filled template checks", "mod", "check", initialised)
    ok("... builds", "mod", "build", initialised, "--out", tmp / "initialised-built.segapatch")
    ok("... and packs", "mod", "pack", initialised, "--out", tmp / "initialised.segapatch")
    cli.check('export type SegaCdSpace = "main.work_ram" | "main.word_ram" | "sub.prg_ram" | "gate.comm"' in (initialised / "types/segarecomp.d.luau").read_text(), "the declarations carry the Sega CD space enum")

    packages = {}
    for kind, source in (("luau", "gameplay"), ("native", "gameplay-native")):
        project = example(kind, source)
        checked = ok(f"check {kind}", "mod", "check", project)
        built = tmp / f"{kind}-built.segapatch"
        ok(f"build {kind}", "mod", "build", project, "--out", built, "--cc", CC, "--sdk-dir", ROOT / "platforms")
        packed = tmp / f"{kind}.segapatch"
        doc = ok(f"pack {kind}", "mod", "pack", project, "--out", packed)
        cli.check(built.read_bytes() == packed.read_bytes() and doc["package_identity"] == checked["package_identity"] and checked["trust_class"] == kind, f"{kind}: packaging is deterministic: {checked.get('trust_class')}")
        cli.check(b"BIOS-IMAGE" not in packed.read_bytes() and packed.stat().st_size < 16384, f"{kind}: the package carries neither the BIOS nor disc content")
        sheet = ok(f"install {kind}", "mod", "install", packed, "--cue", CUE, "--library", tmp / "lib", "--approve", doc["package_identity"])
        cli.check(sheet.get("approved") is True and sheet.get("approval_kind") == ("consent" if kind == "luau" else "native") and sheet.get("original_disc_identity") == DISC_IDENTITY
                  and ("memory.write.main.work_ram" if kind == "luau" else "native code") in sheet.get("install_sheet", ""), f"{kind}: install sheet: {sheet}")
        cli.check((tmp / "lib/mods" / (doc["package_identity"] + ".segapatch")).read_bytes() == packed.read_bytes(), f"{kind}: the installed package is the verified bytes")
        tested = ok(f"test {kind}", "mod", "test", project, "--cue", CUE, "--bios", BIOS, "--cc", CC, "--sdk-dir", str(ROOT / "platforms") + "/")
        cli.check([(s["name"], s["passed"]) for s in tested.get("scenarios", [])] == [("run-while-c-held", True), ("walk-without-c", True)], f"{kind}: the hand-derived scenarios pass, checkpoint included: {tested}")
        cli.check(all(s["observed"].get("nondeterministic") is False for s in tested.get("scenarios", [])), f"{kind}: mod test reports the non-determinism marker: {tested}")
        packages[kind] = (project, packed, doc["package_identity"])
        cli.check((checked["package_identity"], checked["content_digest"]) == PINNED[kind], f"{kind}: pinned identity: {checked['package_identity']} {checked['content_digest']}")

    wrong = example("wrong-expectation")
    text = (wrong / "tests.toml").read_text()
    head, walk = text.split('name = "walk-without-c"', 1)
    (wrong / "tests.toml").write_text(head + 'name = "walk-without-c"' + walk.replace('"00010000010000020000"', '"00010009010000020000"', 1))
    rc, doc, _ = invoke("mod", "test", wrong, "--cue", CUE, "--bios", BIOS, "--cc", CC, "--sdk-dir", ROOT / "platforms", "--scenario", "walk-without-c")
    cli.check(rc == 1 and doc and doc.get("class") == "E_TEST_FAILED" and doc["scenarios"][0]["first_divergence"].get("frame") == 25, f"a failing expectation names its frame: {doc}")

    # another disc: install refuses it
    other_disc = tmp / "other-disc"
    shutil.copytree(CUE.parent, other_disc)
    blob = bytearray((other_disc / "track01.bin").read_bytes())
    blob[-1] ^= 1
    (other_disc / "track01.bin").write_bytes(bytes(blob))
    refused("install against another disc", "E_DISC_IDENTITY", "mod", "install", packages["luau"][1], "--cue", other_disc / "disc.cue", "--library", tmp / "lib2")
    refused("a cartridge-style install of a disc package", "E_SOURCE_PLATFORM", "mod", "install", packages["luau"][1], "--rom", CUE, "--library", tmp / "lib2")
    refused("`mod apply` would silently drop the runtime mod", "E_DISC_RUNTIME_PAYLOAD", "mod", "apply", packages["luau"][0], "--cue", CUE, "--out", tmp / "o-apply")
    cli.check(not (tmp / "o-apply").exists() and not (tmp / "lib2/mods").exists(), "the refusals write nothing")

    # `mod test` resumes a checkpoint in a FRESH process: the hog's restore is refused there, and the scenario carries the marker of that second run
    hog = example("hog", script=(EXAMPLES / "gameplay/scripts/main.luau").read_text() + HOG_ON_FRESH_LOAD)
    rc, doc, _ = invoke("mod", "test", hog, "--cue", CUE, "--bios", BIOS, "--cc", CC, "--sdk-dir", ROOT / "platforms")
    resumed_scenarios = [s for s in (doc or {}).get("scenarios", []) if not s["passed"]]
    cli.check(rc == 1 and resumed_scenarios and all(s["first_divergence"].get("class") == "E_MOD_REFUSED" and s["observed"].get("nondeterministic") is True for s in resumed_scenarios),
              f"a checkpoint resume refused by a memory fault is marked non-deterministic: {doc}")

    # a memory-faulted run that the instruction budget ends before its frames: still a failure (E_RUN_INCOMPLETE), and the marker is read before that refusal
    greedy = example("greedy", script='local keep = {}\nfunction input(frame) end\nfunction render(frame) end\nfunction save() return {} end\nfunction load(s) end\n'
                     'function post_input(frame) if frame == 30 then for i = 1, 4096 do keep[i] = buffer.create(1048576) end end end\n')
    (greedy / "tests.toml").write_text('[[scenario]]\nname = "greedy-incomplete"\nframes = 64\nbudget = 800000\ntimeout = 120\n', newline="\n")
    rc, doc, _ = invoke("mod", "test", greedy, "--cue", CUE, "--bios", BIOS, "--cc", CC, "--sdk-dir", ROOT / "platforms")
    scenario = ((doc or {}).get("scenarios") or [{}])[0]
    cli.check(rc == 1 and scenario.get("passed") is False and scenario.get("first_divergence", {}).get("class") == "E_RUN_INCOMPLETE" and scenario.get("observed", {}).get("nondeterministic") is True,
              f"an incomplete, memory-faulted Sega CD run is a failure that carries the marker: {doc}")
    return packages


def check_faults():
    faults = [
        ("owner", "function frame_end(frame) sega.mem.read(\"main.word_ram\", 0x4000, 2) end", "memory.read.main.word_ram", "main.word_ram", "read"),
        ("range", "function post_input(frame) if frame == 30 then sega.mem.write(\"main.work_ram\", 0xC105, 1, 3) end end", "memory.write.main.work_ram", "main.work_ram", "write"),
        ("phase", "function input(frame) if frame == 30 then sega.mem.write(\"main.work_ram\", 0xC104, 1, 3) end end", "memory.write.main.work_ram", "main.work_ram", "write"),
        ("readonly", "function post_input(frame) if frame == 30 then sega.mem.write(\"gate\" .. \".comm\", 0, 1, 3) end end", "memory.write.main.work_ram", "main.work_ram", "write"),
        ("space", "function post_input(frame) if frame == 30 then sega.mem.write(\"z80\" .. \".ram\", 0, 1, 3) end end", "memory.write.main.work_ram", "main.work_ram", "write"),
    ]
    for cause, script, capability, space, access in faults:
        offset, length = (0x4000, 2) if space == "main.word_ram" else (0xC104, 1)
        body = lambda t, c=capability, s=space, a_=access, o=offset, n=length: t.split("[capabilities]")[0] + (
            f'[capabilities]\nrequired = ["{c}"]\n\n[[memory]]\nspace = "{s}"\noffset = {o}\nlength = {n}\naccess = "{a_}"\n\n[[source]]\nkind = "luau-source"\npath = "scripts/main.luau"\n')
        project = example("fault-" + cause, mutate=body, script=script + "\n", edits=False)
        build, _ = disc_build("fault-" + cause, project)
        first, second = run(build, OBSERVE, tag="f1"), run(build, OBSERVE, tag="f2")
        mod = first["mod"] or {}
        cli.check(first["rc"] == 11 and mod.get("faulted") is True and f"E_MOD_FAULT cause={cause} " in mod.get("fault", "") and first["mod"] == second["mod"],
                  f"{cause}: a deterministic {cause} fault: {mod.get('fault')} {first['stderr'][-300:]}")
        cli.check(mod.get("ram_frames") == derived(1, False) and mod.get("committed_writes") == 0, f"{cause}: nothing was committed and the guest runs exactly as without the mod")


def check_gameplay(packages):
    luau, ldoc = disc_build("luau", packages["luau"][1])
    native, ndoc = disc_build("native", packages["native"][0])
    status = json.loads((luau / "modded/status.json").read_text())
    vanilla_status = json.loads((luau / "vanilla/status.json").read_text())
    cli.check(ldoc["runtime_mod"] is True and ldoc["edits_applied"] == 1 and ldoc["effective_disc_identity"] == oracle.read_disc(luau / "disc/disc.cue")["identity"] != DISC_IDENTITY, f"the disc edit is applied: {ldoc}")
    cli.check(status["mod"]["package_identity"] == packages["luau"][2] and status["mod"]["runtime"] == "luau-source" and "mod" not in vanilla_status
              and json.loads((native / "modded/status.json").read_text())["mod"]["abi"] == 2, "status.json records the verified mod, only on the Patched program")
    cli.check((status["outcome"]["class"], status["outcome"].get("reason")) == ("executable_qualification_unavailable", "mod_program_not_run") and vanilla_status["outcome"]["class"] == "executable_qualified",
              f"a mod program is never reported as qualified by the passes that ran without its mod layer: {status['outcome']['class']} / {vanilla_status['outcome']['class']}")
    vbytes = program(luau, "vanilla").read_bytes()
    cli.check(b"E_MOD_FAULT" not in vbytes and b"lua_newstate" not in vbytes and b"lua_newstate" not in program(native).read_bytes(), "a Vanilla program links no mod layer and no VM; a native mod program no VM")
    refusal = run(luau, which="vanilla", extra=("--mod-frames", "3"), tag="v-flag")
    cli.check(refusal["rc"] == 2 and not refusal["mod"], "a Vanilla program has no mod options")

    vanilla = run(luau, which="vanilla", budget="4000000", tag="vanilla")
    cli.check(vanilla["rc"] == 0 and hashlib.sha256(vanilla["report"].encode()).hexdigest() == VANILLA_GOLDEN_REPORT,
              "a program without a mod reports exactly what the product reported before the mod layer existed: " + hashlib.sha256(vanilla["report"].encode()).hexdigest())

    a = run(luau, OBSERVE, tag="a")
    again = run(luau, OBSERVE, tag="again")
    c = run(native, OBSERVE, tag="c")
    cli.check(a["rc"] == c["rc"] == 11 and a["mod"] and c["mod"] and not a["mod"]["faulted"] and not c["mod"]["faulted"], f"both programs run their frames: {a['rc']} {a['stderr']}")
    cli.check(a["mod"]["ram_frames"] == derived(2, True), "the Patched game follows the rules with the edited step 2 and the mod's speed: " + str([i for i, (x, y) in enumerate(zip(a["mod"]["ram_frames"], derived(2, True))) if x != y][:3]))
    cli.check(derived(2, True) != derived(1, False), "the expected effect differs from the unmodded rules")
    cli.check(a["log"] == c["log"] == ["frame 40: position 34, boosted frames 5"], f"render reads the work-RAM copy: {a['log']} {c['log']}")
    cli.check(all(a["mod"][k] == c["mod"][k] for k in ("ram_frames", "write_digest", "committed_writes", "final_work_ram_sha256")), "Luau and C11 are identical")
    cli.check(a["mod"] == again["mod"] and a["report"] == again["report"], "replay: a second process is identical, canonical state included")

    # ---- save / restore in a fresh process, rewind, refusals ----
    state = tmp / "mid.scdstate"
    saving = run(luau, (*OBSERVE, "--mod-checkpoint", "33", "--mod-state-save", state), tag="save")
    resumed = run(luau, (*OBSERVE, "--mod-state-load", state), tag="load")
    rewound = run(luau, (*OBSERVE, "--mod-rewind", "32:6"), tag="rewind")
    cli.check(saving["rc"] == 11 and saving["mod"]["checkpoint"] == "ok" and state.read_bytes()[:8] == b"SCDSTAT\x00" and saving["mod"]["state_sha256"] == a["mod"]["state_sha256"], "saving does not perturb the run")
    cli.check(resumed["rc"] == 11 and resumed["mod"]["state_load"] == "ok" and all(resumed["mod"][k] == a["mod"][k] for k in ("state_sha256", "final_work_ram_sha256", "write_digest")) and guest(resumed["report"]) == guest(a["report"]),
              f"a state saved mid-boost and loaded in a fresh process ends identically: {resumed['refusal']} {resumed['stderr']}")
    cli.check(resumed["mod"]["ram_frames"][33:] == a["mod"]["ram_frames"][33:], "the resumed frames are the straight run's frames")
    cli.check(rewound["rc"] == 11 and rewound["mod"]["rewind"] == "ok" and all(rewound["mod"][k] == a["mod"][k] for k in ("state_sha256", "write_digest", "ram_frames")) and guest(rewound["report"]) == guest(a["report"]),
              f"rewind: capture, run on, restore and replay is exact: {rewound['refusal']}")
    past = run(luau, ("--mod-frames", "20", "--mod-checkpoint", "20", "--mod-state-save", tmp / "never", "--mod-rewind", "10:40"), budget="20000", tag="short")
    cli.check(past["rc"] == 30 and past["refusal"] == "E_RUN_INCOMPLETE", f"a state operation the run never reaches is not a success: {past['rc']} {past['refusal']}")

    damaged = tmp / "damaged.scdstate"
    blob = bytearray(state.read_bytes())
    blob[-48] ^= 1
    damaged.write_bytes(bytes(blob))
    for label, build, file, expected in (("a damaged state", luau, damaged, "E_STATE_REFUSED"), ("another package's state (same patched disc)", native, state, "E_STATE_MOD_MISMATCH")):
        r = run(build, (*OBSERVE, "--mod-state-load", file), tag="refused")
        cli.check(r["rc"] == 30 and r["refusal"] == expected and not r["report"], f"{label} is refused before the guest runs: {r['rc']} {r['refusal']}")
        cli.check(r["lines"]["MOD_REFUSED"][-1].get("nondeterministic") is False, f"{label}: the refusal is deterministic: {r['lines']['MOD_REFUSED']}")

    # ---- a mod that only logs changes nothing in the guest ----
    QUIET = "function frame_end(frame) if frame == 3 then sega.log(\"quiet\") end end\n"
    quiet_caps = lambda t: t.replace('required = ["frame.work_ram", "host.log", "input.intercept", "input.read", "memory.write.main.work_ram", "state.mod"]', 'required = ["host.log"]').split("# The ONE byte")[0] + '[[source]]\nkind = "luau-source"\npath = "scripts/main.luau"\n'
    quiet = example("quiet", mutate=quiet_caps, script=QUIET, edits=False)
    quiet_build, _ = disc_build("quiet", quiet)
    diff = ok("disc-diff-run of a log-only mod", "mod", "disc-diff-run", quiet_build, "--cue", CUE, "--bios", BIOS, "--budget", "4000000", "--timeout", "120")
    cli.check(diff.get("identical") is True and (diff.get("vanilla_result"), diff.get("modded_result")) == ("idle", "idle"), f"every reported guest artifact is identical with a log-only mod: {diff}")
    quiet_run = run(quiet_build, OBSERVE, tag="quiet")
    cli.check(quiet_run["mod"]["ram_frames"] == derived(1, False) and quiet_run["log"] == ["quiet"], "without the edit and the effect the game follows the original rules")
    r = run(quiet_build, (*OBSERVE, "--mod-state-load", state), tag="otherdisc")
    cli.check(r["rc"] == 30 and r["refusal"] == "E_STATE_WRONG_DISC", f"a state of another (patched) disc identity is refused: {r['refusal']}")
    diff = ok("disc-diff-run of the example", "mod", "disc-diff-run", luau, "--cue", CUE, "--bios", BIOS, "--budget", "4000000", "--timeout", "120")
    cli.check(diff.get("identical") is False and "result_block" not in {d["field"] for d in diff.get("differences", [])} and "digests" in {d["field"] for d in diff["differences"]},
              f"the example's disc edit is a visible divergence: {diff.get('differences', [])[:2]}")

    # ---- a guest-affecting mod without state.mod never produces a state ----
    unsaved = example("unsaved", mutate=lambda t: t.replace(', "state.mod"]', "]").replace("[state]\nschema = 1\n\n", ""))
    unsaved_build, _ = disc_build("unsaved", unsaved)
    r = run(unsaved_build, (*OBSERVE, "--mod-checkpoint", "33", "--mod-state-save", tmp / "unsaved.scdstate"), tag="unsaved")
    cli.check(r["rc"] == 30 and r["refusal"] == "E_STATE_UNAVAILABLE" and not (tmp / "unsaved.scdstate").exists(), f"save-state-unsupported is declared, never silently dropped: {r['rc']} {r['refusal']}")

    # ---- the viewer's live driver (an injected project test host instead of SDL3): the same mod layer, the host's pad sampled at the frame barrier ----
    viewer_out = tmp / "viewer-build"
    p = subprocess.run(list(map(str, [EXE, "sega-cd", "build", "--cue", luau / "disc/disc.cue", "--bios", BIOS, "--output", viewer_out, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET,
                                      "--optimize", "0", "--jobs", "2", "--cache-dir", tmp / "objects", "--variant-identity", ldoc["variant_key"], "--mod-package", luau / "mod.segapatch",
                                      "--mod-identity", packages["luau"][2], "--viewer", "1", "--viewer-host-source", ROOT / "tests/tools/sega_cd_live_test_host.c"])),
                       capture_output=True, text=True, timeout=1500)
    cli.check(p.returncode == 0 and (viewer_out / VIEWER_PROGRAM).is_file(), f"the viewer variant of a mod program links: {p.stdout[-600:]}")
    if p.returncode == 0:
        polls = ["00"] * LENGTH   # poll i samples the pad of frame i + 1
        for first, last, mask in ((30, 34, "20"), (35, 37, "10"), (38, 39, "08")):
            for frame in range(first, last + 1):
                polls[frame - 1] = mask
        script_file = tmp / "live.keys"
        script_file.write_text("\n".join(polls) + "\n")
        live = subprocess.run([str(viewer_out / VIEWER_PROGRAM), "--disc-dir", str(luau / "disc"), "--bios", str(BIOS), "--instruction-budget", BUDGET, "--mod-ram", "0xc100:10", "--report", str(tmp / "live.json"), "--record-input", str(tmp / "recorded.txt")],
                              capture_output=True, text=True, timeout=300, env={**__import__("os").environ, "SCD_TEST_HOST_SCRIPT": str(script_file), "SCD_TEST_HOST_LOG": str(tmp / "live.log")})
        summary = [json.loads(l.split(" ", 1)[1]) for l in live.stderr.splitlines() if l.startswith("MOD_SUMMARY ")]
        cli.check(live.returncode == 0 and summary and summary[0]["ram_frames"] == derived(2, True)[:len(summary[0]["ram_frames"])] and len(summary[0]["ram_frames"]) >= LENGTH - 1 and summary[0]["write_digest"] == a["mod"]["write_digest"],
                  f"the live driver plays the mod exactly as the frame driver does: rc={live.returncode} {len(summary and summary[0]['ram_frames'] or [])} {live.stderr[-400:]}")
        # the recording of that live session holds the PHYSICAL pad; replayed headless with the same mod to the same machine time it reproduces the run, however the host slices it
        ticks = json.loads((tmp / "live.json").read_text())["ticks"]
        replayed = []
        for slicing in ((), ("--slice-ticks", "7777777777"), ("--slice-seed", "1"), ("--slice-seed", "7")):
            r = run(luau, ("--input-script", tmp / "recorded.txt", "--until-tick", ticks + 1, "--mod-ram", "0xc100:10", *slicing), tag="replayed")
            replayed.append((r["rc"], r["report"], r["mod"] and (r["mod"]["write_digest"], r["mod"]["final_work_ram_sha256"], r["mod"]["callbacks"], r["mod"]["ram_frames"])))
        cli.check(len(set(map(repr, replayed))) == 1, "a replay does not depend on deadline slices")
        live_doc, replay_doc = json.loads((tmp / "live.json").read_text()), json.loads(replayed[0][1])
        cli.check(replayed[0][0] == 11 and summary and replayed[0][2] == (summary[0]["write_digest"], summary[0]["final_work_ram_sha256"], summary[0]["callbacks"], summary[0]["ram_frames"])
                  and all(live_doc[k] == replay_doc[k] for k in ("cpus", "digests", "device_log", "result_block")), "the replayed recording is the live session, mod included")

    # ---------------------------------------------------------------- refusals before any program
    def check_refused(label, code, mutate=None, script=None, source="gameplay"):
        refused(label, code, "mod", "check", example("refuse-%d" % len(list(tmp.glob("refuse-*"))), source, mutate=mutate, script=script))


    check_refused("an overlay capability of a Luau package (the Sega CD presentation is native-only, SEG-148-T015)", "E_CAPABILITY_UNSUPPORTED", lambda t: t.replace('"host.log", ', '"host.log", "overlay.rgba", '))
    check_refused("function hooks", "E_CAPABILITY_UNSUPPORTED", lambda t: t.replace('"host.log", ', '"hook.function", "host.log", '))
    check_refused("a Z80 RAM read capability", "E_CAPABILITY_UNSUPPORTED", lambda t: t.replace('"input.read", ', '"input.read", "memory.read.z80.ram", '))
    check_refused("an undeclared space in a memory range", "E_MEMORY_SPACE", lambda t: t.replace('space = "main.work_ram"', 'space = "sub.pcm_ram"'))
    check_refused("a writable Word RAM range", "E_MEMORY_ACCESS", lambda t: t.replace('space = "main.work_ram"', 'space = "main.word_ram"'))
    check_refused("a range outside its space", "E_MEMORY_RANGE", lambda t: t.replace("offset = 49412", "offset = 65536"))
    check_refused("an API the platform does not have", "E_LUAU_API", script="function render(frame) sega.overlay.rect(0, 0, 1, 1, 0) end\n")
    check_refused("a script naming a space whose capability is not declared", "E_LUAU_CAPABILITY", lambda t: t.replace('"input.read", ', '"input.read", "memory.read.main.work_ram", ').replace('access = "write"', 'access = "read-write"'),
                  script="function frame_end(frame) sega.mem.read(\"sub.prg_ram\", 0, 2) end\n")
    check_refused("a script naming a space that does not exist", "E_LUAU_CAPABILITY", script="function post_input(frame) sega.mem.write(\"nonsense.space\", 0, 1, 1) end\n")
    for label, disc_cue, bios_file, code in (("the unpatched original disc", CUE, BIOS, "E_DISC_IDENTITY"), ("another BIOS", luau / "disc/disc.cue", tmp / "other-bios.bin", "E_DISC_BIOS")):
        (tmp / "other-bios.bin").write_bytes(BIOS.read_bytes()[:-1] + b"\x01")
        direct = subprocess.run(list(map(str, [EXE, "sega-cd", "build", "--cue", disc_cue, "--bios", bios_file, "--output", tmp / "direct", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET,
                                               "--variant-identity", "a" * 64, "--mod-package", luau / "mod.segapatch", "--mod-identity", packages["luau"][2]])), capture_output=True, text=True, timeout=600)
        cli.check(direct.returncode == 3 and "stage=mod" in direct.stdout and code in direct.stdout and not (tmp / "direct" / PROGRAM).exists(), f"a direct build on {label} is refused ({code}): {direct.stdout[-300:]}")
    check_refused("a memory read without any read capability", "E_LUAU_CAPABILITY", script="function frame_end(frame) sega.mem.read(\"main.work_ram\", 0, 1) end\n")
    missing = example("no-range", mutate=lambda t: t[:t.index("# The ONE byte")] + t[t.index("[state]"):])
    refused("a memory capability without a declared range", "E_RANGE_DECLARATION", "mod", "disc-build", missing, "--out", tmp / "o-range", *BUILD_ARGS)
    cli.check(not (tmp / "o-range").exists() or not (tmp / "o-range/vanilla").exists(), "refused before any build")


if args.part == "all":
    packages = check_workflow()
    check_gameplay(packages)
    check_faults()
elif args.part == "workflow":
    check_workflow()
elif args.part == "gameplay":
    check_gameplay(pack_gameplay_examples())
else:
    check_faults()

if not cli.failures:
    shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_scd_gameplay_test")
