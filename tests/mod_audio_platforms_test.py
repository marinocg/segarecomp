#!/usr/bin/env python3
"""SEG-145-T013 / SEG-145-T012 (ADR 0331): the audio API on the Master System and the Sega CD, end to end in real generated-native programs of project-authored fixtures
(platforms/{master-system,sega-cd}/sdk/examples/audio-api, tools/sega_cd_bios_loader_fixture.py case `mod_audio`; FABRICATED data only: no console BIOS, no commercial input).
The Genesis counterpart is tests/mod_audio_api_test.py.

Each fixture program has its OWN tiny PSG driver behind three work-RAM bytes (effect mailbox, music mailbox, last accepted command). Per platform this proves: (1) deterministic packaging;
(2) the example Luau mod and its C11 twin reach that driver only through the declared mappings: the driver's own record equals the hand-derived command sequence, and both give the SAME PCM digest,
committed-write witness, event log and work RAM, and a PCM digest different from Vanilla; (3) replay, and save/restore in a fresh process (Sega CD also rewind), are deterministic;
(4) a call the static check cannot see (computed name, aliased channel, wrong phase) faults only the mod, with the same cause for Luau and C11, commits nothing and leaves guest and audio Vanilla;
(5) every platform or game without a verified mapping is refused fail-closed before a program exists, and an OPTIONAL audio capability without one is simply not granted.
usage: mod_audio_platforms_test.py <segarecomp-cli> <platforms-dir> <C compiler> <repo-root> [genesis|master-system|sega-cd]  (genesis: the portable part only)"""
import importlib.util
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, write  # noqa: E402

cli = Cli(sys.argv[1])
EXE, SDK, CC, ROOT = cli.exe, Path(sys.argv[2]).resolve(), sys.argv[3], Path(sys.argv[4]).resolve()
ONLY = sys.argv[5] if len(sys.argv) > 5 else None
tmp = Path(tempfile.mkdtemp(prefix="segarecomp-audio-platforms-"))
IGNORE = shutil.ignore_patterns("README.md", "__pycache__")


def invoke(*args):
    p = subprocess.run([EXE, *map(str, args)], capture_output=True, text=True, timeout=1500)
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
              f"{what}: expected {code}, got rc={rc} {doc and (doc.get('class'), doc.get('error'))} {p.stderr[-300:]}")


def mod_lines(stderr):
    lines = {}
    for line in stderr.splitlines():
        key, _, rest = line.partition(" ")
        if key in ("MOD_SUMMARY", "MOD_LOADED", "MOD_LOG", "MOD_REFUSED"):
            lines.setdefault(key, []).append(json.loads(rest))
    return lines


def distinct(frames):
    """The distinct consecutive non-zero values of the third sampled byte (the driver's "last accepted command") over the per-frame work-RAM samples."""
    out = []
    for sample in frames:
        value = int(sample[4:6], 16) if sample else 0
        if value and (not out or out[-1] != value):
            out.append(value)
    return out


def no_mappings(toml):
    """The manifest without any [[audio.mapping]] table: a game for which the mod has no verified audio interface."""
    return toml.split("# The declared, verified audio interface")[0]


def optional_audio(toml):
    toml = no_mappings(toml).replace('"audio.command.send", "audio.event.read", ', "")
    return toml.replace('required = ["host.log", "input.read", "state.mod"]', 'required = ["host.log", "input.read", "state.mod"]\noptional = ["audio.command.send", "audio.event.read"]')


class Platform:
    """What differs between the two platforms; every scenario below is written once."""

    def __init__(self, name):
        self.name = name
        self.examples = ROOT / "platforms" / name / "sdk/examples/audio-api"

    def project(self, tag, kind="luau", toml=None, script=None, source=None):
        d = tmp / f"{self.name}-{tag}"
        shutil.copytree(self.examples / kind, d, ignore=IGNORE)
        if toml:
            write(d / "mod.toml", toml((d / "mod.toml").read_text()).encode("utf-8"))
        if script is not None:
            write(d / "scripts/main.luau", script.encode("utf-8"))
        if source is not None:
            write(d / "src/provider.c", source((d / "src/provider.c").read_text()).encode("utf-8"))
        return d

    def pack(self, tag, directory):
        out = tmp / f"{self.name}-{tag}.segapatch"
        doc = ok(f"{self.name}: pack {tag}", "mod", "pack", directory, "--out", out)
        return out, doc.get("package_identity", "")


class MasterSystem(Platform):
    SPACE, WIDTH_LIMIT = "z80.work_ram", True
    FRAMES = 64
    INPUT = "10 -----2 ------ -\n12 ------ ------ -\n32 ---R-- ------ -\n34 ------ ------ -\n"
    SEQUENCE = [1, 4, 2, 5, 127]   # the program's own theme, then: effect "drum" (button 2), music "alt" (frame 24), effect "chime" (Right), "stop" (frame 44)

    def __init__(self):
        super().__init__("master-system")
        spec = importlib.util.spec_from_file_location("sms_audio_fixture", self.examples / "fixture_rom.py")
        fixture = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(fixture)
        self.rom = write(tmp / "audio.sms", fixture.build())
        cli.check(fixture.build() == fixture.build() and f'sha256 = "{sha(self.rom.read_bytes())}"' in (self.examples / "luau/mod.toml").read_text(), "master-system: the manifest names the deterministic fixture")

    def build(self, tag, directory=None, kind="luau"):
        out = tmp / ("sms-p-" + tag)
        args = [EXE, "build", "--rom", self.rom, "--output", out, "--cc", CC, "--runtime-dir", SDK / "master-system", "--platform", "master-system", "--optimize", "0"]
        identity = None
        if directory is None:
            args += ["--mapper", "rom_only"]
        else:
            package, identity = self.pack(tag, directory)
            args += ["--native-package" if kind == "native" else "--luau-package", package, "--native-identity" if kind == "native" else "--luau-identity", identity]
        p = subprocess.run(list(map(str, args)), text=True, capture_output=True, timeout=900)
        status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
        return p, out, status

    def run(self, out, tag="a", extra=(), modded=True):
        work = tmp / (out.name + "-run-" + tag)
        shutil.rmtree(work, ignore_errors=True)
        work.mkdir()
        (work / "input.txt").write_text(self.INPUT)
        observe = ("--mod-ram", "32:3") if modded else ()
        p = subprocess.run([str(out / "game"), "--frames", str(self.FRAMES), "--cycle-budget", "20000000", "--input", str(work / "input.txt"), "--artifacts", str(work), *observe, *map(str, extra)],
                           text=True, capture_output=True, timeout=120)   # bounded: frames, cycle budget and timeout
        lines = mod_lines(p.stderr)
        pcm = (work / "audio.pcm").read_bytes() if (work / "audio.pcm").exists() else b""
        ram = (work / "ram.bin").read_bytes() if (work / "ram.bin").exists() else b""
        mod = (lines.get("MOD_SUMMARY") or [None])[-1]
        return {"rc": p.returncode, "pcm": sha(pcm) if pcm else "", "sound": len({pcm[i:i + 2] for i in range(0, len(pcm), 2)}) > 1, "ram": sha(ram), "mod": mod,
                "frames": (mod or {}).get("ram_frames", []), "log": [e["line"] for e in lines.get("MOD_LOG", [])], "loaded": (lines.get("MOD_LOADED") or [{}])[0],
                "refusal": (lines.get("MOD_REFUSED") or [{}])[-1].get("class"), "stderr": p.stderr[-600:]}

    @staticmethod
    def vanilla_sound(run, vanilla):
        return run["pcm"] == vanilla["pcm"]

    def state_runs(self, program, straight):
        state = tmp / "sms-mid.state"
        saving = self.run(program, "save", ("--mod-checkpoint", "30", "--mod-state-save", state))
        resumed = self.run(program, "load", ("--mod-state-load", state))
        cli.check(saving["rc"] == 0 and state.is_file() and saving["pcm"] == straight["pcm"] and saving["mod"]["write_digest"] == straight["mod"]["write_digest"],
                  f"master-system: saving does not perturb the run: {saving['rc']} {saving['refusal']} {saving['stderr']}")
        cli.check(resumed["rc"] == 0 and not resumed["refusal"] and resumed["ram"] == straight["ram"] and resumed["mod"]["write_digest"] == straight["mod"]["write_digest"],
                  f"master-system: a state loaded in a fresh process ends in the same RAM and command witness: {resumed['rc']} {resumed['refusal']} {resumed['stderr']}")
        # the whole canonical state (CPU, RAM, PSG, VDP and the mod section) at a LATER barrier, after the remaining commands (state.sha256 also covers traces since boot, so it is not compared)
        whole = self.run(program, "whole", ("--mod-checkpoint", "56"))["mod"]["roundtrip"]
        later = self.run(program, "later", ("--mod-state-load", state, "--mod-checkpoint", "56"))["mod"]["roundtrip"]
        cli.check(whole["status"] == later["status"] == "ok" and whole["state_sha256"] == later["state_sha256"], f"master-system: canonical state equality after the resumed commands: {whole} {later}")
        return state


class SegaCd(Platform):
    SPACE = "main.work_ram"
    PAD = "30:1:0x20,32:1:0x00,50:1:0x08,52:1:0x00"
    FRAMES = 80
    SEQUENCE = [1, 4, 2, 5, 127]   # as above; the game starts at frame 24, so its music commands are at frames 40 and 60

    def __init__(self):
        super().__init__("sega-cd")
        subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_audio", "--out", str(tmp / "fx")], check=True, capture_output=True, text=True, timeout=300)
        self.cue, self.bios = tmp / "fx/disc/disc.cue", tmp / "fx/bios.bin"
        sys.path.insert(0, str(ROOT / "tools"))
        import sega_cd_disc_oracle as oracle
        toml = (self.examples / "luau/mod.toml").read_text()
        cli.check(f'disc_identity = "{oracle.read_disc(self.cue)["identity"]}"' in toml and sha(self.bios.read_bytes()) in toml, "sega-cd: the manifest names the deterministic fixture disc and BIOS")
        self.vanilla = None

    def build(self, tag, directory=None, kind="luau"):
        """`mod disc-build` makes both programs: the Vanilla one is kept from the first build."""
        out = tmp / ("scd-p-" + tag)
        rc, doc, p = invoke("mod", "disc-build", directory, "--out", out, "--cue", self.cue, "--bios", self.bios, "--runtime-dir", ROOT, "--cc", CC, "--budget", "3000000", "--optimize", "0",
                            "--cache-dir", tmp / "objects")
        p.doc = doc
        p.returncode = rc
        if rc == 0 and self.vanilla is None:
            self.vanilla = out / "vanilla"
        modded = out / "modded"
        status = json.loads((modded / "status.json").read_text()) if (modded / "status.json").exists() else {}
        return p, out, status

    def run(self, out, tag="a", extra=(), modded=True):
        program = out / "modded/program" if modded else self.vanilla / "program"
        disc = out / "disc" if modded else self.cue.parent
        pcm, report = tmp / f"scd-{tag}.pcm", tmp / f"scd-{tag}.json"
        for f in (pcm, report):
            f.unlink(missing_ok=True)
        args = [str(program), "--disc-dir", str(disc), "--bios", str(self.bios), "--instruction-budget", "20000000", "--report", str(report), "--audio-pcm", str(pcm), *map(str, extra)]
        if modded:
            args += ["--mod-frames", str(self.FRAMES), "--mod-pad", self.PAD, "--mod-ram", "0xc110:3"]
        p = subprocess.run(args, capture_output=True, text=True, timeout=300)   # bounded: instruction budget, frames and timeout
        lines = mod_lines(p.stderr)
        mod = (lines.get("MOD_SUMMARY") or [None])[-1]
        data = pcm.read_bytes() if pcm.exists() else b""
        doc = json.loads(report.read_text()) if report.exists() else {}
        if data:
            cli.check(doc.get("audio", {}).get("pcm_sha256") == sha(data), f"sega-cd {tag}: the report digest is the digest of the PCM artifact")
        return {"rc": p.returncode, "pcm": sha(data) if data else "", "sound": len({data[i:i + 2] for i in range(0, len(data), 2)}) > 1, "mod": mod, "frames": (mod or {}).get("ram_frames", []),
                "ram": (mod or {}).get("final_work_ram_sha256"), "log": [e["line"] for e in lines.get("MOD_LOG", [])], "loaded": (lines.get("MOD_LOADED") or [{}])[0],
                "refusal": (lines.get("MOD_REFUSED") or [{}])[-1].get("class"), "stderr": p.stderr[-600:], "report": doc, "data": data}

    @staticmethod
    def vanilla_sound(run, vanilla):
        """The Vanilla program has no frame bound of its own and runs to the end of the game: a mod run's stream (the same machine, a shorter run) must be exactly its beginning."""
        return len(run["data"]) > 100000 and vanilla["data"].startswith(run["data"])

    def state_runs(self, program, straight):
        state = tmp / "scd-mid.state"
        saving = self.run(program, "save", ("--mod-checkpoint", "45", "--mod-state-save", state))
        resumed = self.run(program, "load", ("--mod-state-load", state))
        rewound = self.run(program, "rewind", ("--mod-rewind", "38:25"))
        cli.check(saving["rc"] == 11 and saving["mod"]["checkpoint"] == "ok" and saving["mod"]["state_sha256"] == straight["mod"]["state_sha256"] and saving["pcm"] == straight["pcm"],
                  f"sega-cd: saving does not perturb the run: {saving['rc']} {saving['refusal']} {saving['stderr']}")
        same = ("state_sha256", "final_work_ram_sha256", "write_digest")
        cli.check(resumed["rc"] == 11 and resumed["mod"]["state_load"] == "ok" and all(resumed["mod"][k] == straight["mod"][k] for k in same),
                  f"sega-cd: a state loaded in a fresh process ends identically, commands included: {resumed['refusal']} {resumed['stderr']}")
        cli.check(rewound["rc"] == 11 and rewound["mod"]["rewind"] == "ok" and all(rewound["mod"][k] == straight["mod"][k] for k in same), f"sega-cd: rewind replays the commands exactly: {rewound['refusal']}")
        return state


def portable(name, examples):
    """Needs no compiler and no program build, so it also runs on Windows: every audio example packs deterministically, and the static refusals have the same stable classes on every platform."""
    platform = Platform(name)
    platform.examples = examples
    for kind in ("luau", "native"):
        first, second = platform.project("det1-" + kind, kind), platform.project("det2-" + kind, kind)
        (a, ida), (b, idb) = platform.pack("det1-" + kind, first), platform.pack("det2-" + kind, second)
        cli.check(a.read_bytes() == b.read_bytes() and ida == idb, f"{name}: the {kind} audio example packs deterministically")
    base = (examples / "luau/scripts/main.luau").read_text()
    for tag, cls, text in (("literal-name", "E_AUDIO_NAME", base.replace('play_sfx("drum")', 'play_sfx("gong")')), ("literal-event", "E_AUDIO_TARGET", base.replace('event("accepted")', 'event("nothing")')),
                           ("volume", "E_LUAU_API", base + "function reset() sega.audio.set_music_volume(1) end\n")):
        refused(f"{name}: mod check refuses {tag}", cls, "mod", "check", platform.project(tag, script=text))
    refused(f"{name}: a call without its capability", "E_LUAU_CAPABILITY", "mod", "check",
            platform.project("nocap", toml=lambda t: no_mappings(t).replace('"audio.command.send", "audio.event.read", ', "")))
    refused(f"{name}: no raw audio-bus mapping", "E_SPACE_READONLY", "mod", "check",
            platform.project("bus", toml=lambda t: re.sub(r'(id = "sfx"\nkind = "command"\nspace = )"[^"]+"', r'\1"z80.ram"', t)))


def program_of(platform, tag, directory=None, kind="luau"):
    p, out, status = platform.build(tag, directory, kind)
    if p.returncode != 0:
        for log in (out / "build.log", out / "modded.log", out / "vanilla.log"):
            if log.exists():
                print(log.read_text()[-3000:])
        raise SystemExit(f"mod_audio_platforms_test: {platform.name} {tag} did not build: {p.stdout[-600:]} {p.stderr[-600:]}")
    return out, status


def same_run(a, b):
    keys = ("write_digest", "committed_writes", "ram_frames", "faulted", "fault")
    return a["pcm"] == b["pcm"] and a["log"] == b["log"] and a["ram"] == b["ram"] and all(a["mod"][k] == b["mod"][k] for k in keys)


def refused_before_program(platform, tag, directory, cls, kind="luau"):
    """The build refuses with the stable class and leaves no program behind."""
    p, out, _ = platform.build(tag, directory, kind)
    text = p.stdout + p.stderr + ((out / "status.json").read_text() if (out / "status.json").exists() else "")
    exe = [out / "game", out / "modded/program"]
    cli.check(p.returncode != 0 and cls in text and not any(f.exists() for f in exe), f"{platform.name} {tag}: refused with {cls} before a program exists: rc={p.returncode} {text[-500:]}")


def scenarios(platform):
    name = platform.name
    # ---- the example and its C11 twin reach the game's own driver through the declared mailboxes ----
    luau, status = program_of(platform, "luau", platform.project("luau"))
    native, _ = program_of(platform, "native", platform.project("native", "native"), "native")
    if platform.vanilla_needs_build:
        vanilla, _ = program_of(platform, "vanilla")
    else:
        vanilla = None
    v = platform.run(vanilla, "vanilla", modded=False)
    a, again, c = platform.run(luau, "a"), platform.run(luau, "again"), platform.run(native, "c")
    done = 0 if name == "master-system" else 11
    cli.check(v["rc"] == 0 and a["rc"] == c["rc"] == done and a["mod"] and c["mod"], f"{name}: all programs run: {v['rc']} {a['rc']} {c['rc']} {v['stderr']} {a['stderr']} {c['stderr']}")
    if not (a["mod"] and c["mod"]):
        return
    for r, label in ((a, "Luau"), (c, "C11")):
        cli.check(not r["mod"]["faulted"] and distinct(r["frames"]) == platform.SEQUENCE, f"{name} {label}: the driver accepted exactly the hand-derived command sequence: {r['mod']['fault']} {distinct(r['frames'])}")
        cli.check(r["log"] == ["accepted theme", "accepted drum", "accepted alt", "accepted chime", "accepted stop"], f"{name} {label}: the read-only event levels: {r['log']}")
        cli.check(r["mod"]["committed_writes"] == 4 and all(cap in r["loaded"].get("capabilities", "") for cap in ("audio.command.send", "audio.event.read")),
                  f"{name} {label}: four commands, nothing else, with both audio capabilities granted: {r['mod']['committed_writes']} {r['loaded']}")
    cli.check(same_run(a, c), f"{name}: Luau and C11 give identical PCM, write witness, event log and work RAM: {a['pcm']} {c['pcm']}")
    cli.check(a["sound"] and v["sound"] and not platform.vanilla_sound(a, v), f"{name}: the commands are audible: Vanilla {v['pcm']}, modded {a['pcm']}")
    cli.check(same_run(a, again), f"{name}: replay in a second process is identical")
    platform.state_runs(luau, a)

    # ---- faults: only the mod is disabled, nothing is committed, the guest and its audio are Vanilla; the same cause from Luau and C11 ----
    faults = [
        ("audio-name", 'function post_input(frame) if frame == 30 then sega.audio.play_sfx("dr" .. "ums") end end\n', 'audio->play_sfx("drums")', "SEGA_MOD_PHASE_POST_INPUT"),
        ("audio-target", 'function frame_end(frame) if frame == 30 then sega.audio.event("sf" .. "x") end end\n', '{ char out[SEGA_MOD_AUDIO_NAME_BYTES]; (void)audio->read_event("sfx", out); }', "SEGA_MOD_PHASE_FRAME_END"),
        ("phase", 'function input(frame) if frame == 30 then sega.audio.play_sfx("drum") end end\n', 'audio->play_sfx("drum")', "SEGA_MOD_PHASE_INPUT"),
    ]
    for cause, script, call, phase in faults:
        def source(text, call=call, phase=phase):
            head = text.split("static void phase(")[0]
            tail = "static int save_state(" + text.split("static int save_state(")[1]
            return (head + "static void phase(void *state, const SegaModHost *host) {\n  const SegaModAudioApi *audio = audio_of(host);\n  (void)state;\n"
                    f"  if (audio != 0 && host->phase == {phase} && host->frame == 30U) {{ (void){call}; }}\n}}\n\n".replace("(void){ ", "{ ") + tail)
        runs = []
        for kind in ("luau", "native"):
            project = platform.project(f"fault-{cause}-{kind}", kind, script=script if kind == "luau" else None, source=source if kind == "native" else None)
            build, _ = program_of(platform, f"fault-{cause}-{kind}", project, kind)
            runs.append(platform.run(build, f"fault-{cause}-{kind}"))
        for r, label in zip(runs, ("Luau", "C11")):
            mod = r["mod"] or {}
            cli.check(r["rc"] == done and mod.get("faulted") is True and f"E_MOD_FAULT cause={cause} " in mod.get("fault", ""), f"{name} {label}: a {cause} fault: {mod.get('fault')} {r['stderr']}")
            cli.check(mod.get("committed_writes") == 0 and distinct(r["frames"]) == [1] and platform.vanilla_sound(r, v), f"{name} {label}: {cause}: nothing committed, the game and its audio are Vanilla")
        twin = [r["mod"] and (re.sub(r" mod=\S+", "", r["mod"]["fault"]), r["mod"]["write_digest"]) for r in runs]   # the two examples have different mod ids
        cli.check(twin[0] is not None and twin[0] == twin[1], f"{name}: {cause}: the identical diagnostic from Luau and C11: {twin}")

    # ---- no verified mapping: fail closed, per platform ----
    refused_before_program(platform, "unmapped-luau", platform.project("unmapped-luau", toml=no_mappings, script="function reset() sega.log(\"x\") end\n"), "E_AUDIO_TARGET")
    refused_before_program(platform, "unmapped-native", platform.project("unmapped-native", "native", toml=no_mappings), "E_AUDIO_TARGET", "native")
    other_channel = platform.project("other-channel", toml=lambda t: t.replace('id = "sfx"', 'id = "voice"'), script="function reset() sega.log(\"x\") end\n")
    refused_before_program(platform, "other-channel", other_channel, "E_AUDIO_TARGET")
    optional = platform.project("optional", toml=optional_audio, script="function reset() sega.log(\"no audio here\") end\n")
    build, _ = program_of(platform, "optional", optional)
    r = platform.run(build, "optional")
    cli.check(r["rc"] == done and r["mod"] and not r["mod"]["faulted"] and "audio" not in r["loaded"].get("capabilities", "audio") and platform.vanilla_sound(r, v) and r["log"] == ["no audio here"],
              f"{name}: an optional audio capability without a mapping is not granted and the mod runs: {r['loaded']} {r['log']} {r['stderr']}")
    for kind in ("luau", "native"):   # `mod build` (native sources compiled by the host's compiler) gives the packed bytes
        built = tmp / f"{name}-built-{kind}.segapatch"
        ok(f"{name}: mod build {kind}", "mod", "build", platform.project("build-" + kind, kind), "--out", built, "--cc", CC, "--sdk-dir", ROOT / "platforms")
        packed, _ = platform.pack("build-pack-" + kind, platform.project("build-again-" + kind, kind))
        cli.check(built.read_bytes() == packed.read_bytes(), f"{name}: mod build and mod pack of the {kind} example agree")
    old = platform.project("old-minor", "native", toml=lambda t: t.replace("minor = 6", "minor = 5"))
    rc, doc, p = invoke("mod", "build", old, "--out", tmp / f"{name}-old.segapatch", "--cc", CC, "--sdk-dir", ROOT / "platforms")
    cli.check(rc == 1 and doc and doc.get("class") == "E_ABI_MINOR_UNDECLARED" and "abi.minor" in doc.get("error", ""), f"{name}: a C11 source below abi.minor 6 does not see the audio table: {doc and (doc.get('class'), doc.get('error', '')[:300])}")


EXAMPLE_ROOTS = {"genesis": ROOT / "platforms/genesis/sdk/examples/sound", "master-system": ROOT / "platforms/master-system/sdk/examples/audio-api",
                 "sega-cd": ROOT / "platforms/sega-cd/sdk/examples/audio-api"}
for name, examples in EXAMPLE_ROOTS.items():
    if ONLY in (None, name):
        portable(name, examples)
if sys.platform == "win32":   # the headless program builds with the Luau VM are exercised on Linux and macOS (as the other platform lifecycle suites; Genesis: tests/mod_audio_api_test.py)
    print("mod_audio_platforms_test: program builds skipped on Windows")
else:
    MasterSystem.vanilla_needs_build = True
    SegaCd.vanilla_needs_build = False
    for name, cls in (("master-system", MasterSystem), ("sega-cd", SegaCd)):
        if ONLY in (None, name):
            scenarios(cls())
shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_audio_platforms_test")
