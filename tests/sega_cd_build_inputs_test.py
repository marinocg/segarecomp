#!/usr/bin/env python3
"""SEG-148-T007/T012 (ADR 0329): `sega-cd build` never creates, truncates or removes anything when one of its inputs is one of its own outputs.

FABRICATED inputs only (tools/sega_cd_bios_loader_fixture.py case `mod_game` and the Sega CD gameplay example). Every vector puts one input (the mod package, the BIOS, the CUE, a disc file the CUE
names, the input script or the backup RAM) where a fixed output is written or inside a folder the build replaces: by the same path, an equivalent spelling, a hard link, a symbolic link, or a link
that sits inside a kept output folder. Each must end in the stable class E_OUTPUT_IS_INPUT with every file under the scratch folder byte-for-byte unchanged and nothing created. A legitimate build
and its rebuild into the same folder still work.
usage: sega_cd_build_inputs_test.py <segarecomp-cli> <C compiler> <repo-root>"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

EXE, CC, ROOT = Path(sys.argv[1]).resolve(), sys.argv[2], Path(sys.argv[3]).resolve()
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


tmp = Path(tempfile.mkdtemp(prefix="segarecomp-scd-inputs-"))
subprocess.run([sys.executable, str(ROOT / "tools/sega_cd_bios_loader_fixture.py"), "build", "--case", "mod_game", "--out", str(tmp / "fx")], check=True, capture_output=True, text=True)
EXAMPLE = ROOT / "platforms/sega-cd/sdk/examples/gameplay"
subprocess.run([str(EXE), "mod", "pack", str(EXAMPLE), "--out", str(tmp / "mod.segapatch")], check=True, capture_output=True, text=True, timeout=300)
# the patched disc the package needs: the example's one extent edit, applied here (the product's own `disc-build` route is covered by mod_scd_gameplay_test)
shutil.copytree(tmp / "fx/disc", tmp / "patched")
track = bytearray((tmp / "patched/track01.bin").read_bytes())
track[122880:122882] = (EXAMPLE / "disc/step.dat").read_bytes()
(tmp / "patched/track01.bin").write_bytes(bytes(track))
IDENTITY = __import__("json").loads(subprocess.run([str(EXE), "mod", "check", str(EXAMPLE)], check=True, capture_output=True, text=True).stdout)["package_identity"]


def snapshot(root):
    """Every entry under `root`: its kind and, for a file or a link, its bytes or target."""
    out = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            out[name] = "link " + os.readlink(path)
        elif path.is_dir():
            out[name] = "dir"
        else:
            out[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    return out


def scenario(name):
    """A private copy of every input: (folder, {role: path})."""
    d = tmp / ("v-" + name)
    shutil.copytree(tmp / "patched", d / "disc")
    shutil.copy(tmp / "fx/bios.bin", d / "bios.bin")
    shutil.copy(tmp / "mod.segapatch", d / "mod.segapatch")
    (d / "input.txt").write_text("segarecomp-input-script 1\n", newline="\n")
    (d / "backup.dat").write_bytes(bytes(8192))
    return d, {"cue": d / "disc/disc.cue", "track": d / "disc/track01.bin", "bios": d / "bios.bin", "package": d / "mod.segapatch", "script": d / "input.txt", "backup": d / "backup.dat"}


def build(inputs, output, extra=(), mod=True):
    argv = [EXE, "sega-cd", "build", "--cue", inputs["cue"], "--bios", inputs["bios"], "--output", output, "--runtime-dir", ROOT, "--cc", CC, "--budget", "3000000", "--optimize", "0",
            "--cache-dir", tmp / "objects", *extra]
    if mod:
        argv += ["--variant-identity", "a" * 64, "--mod-package", inputs["package"], "--mod-identity", IDENTITY]
    return subprocess.run(list(map(str, argv)), capture_output=True, text=True, timeout=1200)


def refused(label, d, inputs, output, extra=(), mod=True):
    before = snapshot(d)
    p = build(inputs, output, extra, mod)
    check(p.returncode == 3 and "@result failed stage=setup class=E_OUTPUT_IS_INPUT " in p.stdout, f"{label}: E_OUTPUT_IS_INPUT (rc={p.returncode} {p.stdout[-200:]})")
    after = snapshot(d)
    check(after == before, f"{label}: every input is unchanged and nothing was created: {sorted(set(before.items()) ^ set(after.items()))[:4]}")


def move_into(inputs, role, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(inputs[role], destination)
    inputs[role] = destination


# ---- a valid package inside the folder the mod step replaces ----
d, i = scenario("package-in-scd-mod")
move_into(i, "package", d / "out/scd-mod/mod.segapatch")
refused("the package inside <out>/scd-mod", d, i, d / "out")

# ---- an input that IS a fixed output ----
for role, name in (("bios", "build.log"), ("cue", "build.log"), ("bios", "status.json"), ("package", "emit.json"), ("script", "link-mod.log"), ("backup", "epoch0.bin"), ("bios", "program"),
                   ("package", "program-viewer.rsp"), ("script", "static-scan.json"), ("backup", "produced8.bin")):
    d, i = scenario(f"fixed-{role}-{name}")
    if role == "cue":   # the CUE keeps naming its track beside it
        (d / "out").mkdir()
        shutil.copy(i["track"], d / "out/track01.bin")
    move_into(i, role, d / "out" / name)
    extra = ("--input-script", i["script"]) if role == "script" else ("--backup-ram", i["backup"]) if role == "backup" else ()
    refused(f"the {role} at <out>/{name}", d, i, d / "out", extra)
d, i = scenario("vanilla")
move_into(i, "bios", d / "out/build.log")
refused("a build without a mod is protected too", d, i, d / "out", mod=False)
d, i = scenario("track-is-output")
(d / "out").mkdir()
shutil.move(i["track"], d / "out/program")
(d / "disc/disc.cue").unlink()
(d / "out/disc.cue").write_text('FILE "program" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n', newline="\n")
i["cue"] = d / "out/disc.cue"
refused("a disc file the CUE names is a fixed output", d, i, d / "out")

# ---- inside every folder the build replaces or writes into ----
for tree in ("src", "pass", "confirm", "passes", "generated-z80", "scd-mod"):
    d, i = scenario("tree-" + tree)
    move_into(i, "bios", d / "out" / tree / "nested/bios.bin")
    refused(f"the BIOS inside <out>/{tree}", d, i, d / "out")
d, i = scenario("tree-disc")
(d / "out/src").mkdir(parents=True)
shutil.move(d / "disc", d / "out/src/disc")
i["cue"] = d / "out/src/disc/disc.cue"
refused("the disc inside <out>/src", d, i, d / "out")

# ---- equivalent spellings ----
d, i = scenario("spelled")
move_into(i, "bios", d / "out/build.log")
(d / "out/sub").mkdir()
refused("another spelling of the same output folder", d, i, str(d / "out/sub/.."))
d, i = scenario("through")
move_into(i, "package", d / "out/scd-mod/mod.segapatch")
refused("an output spelled through a folder that does not exist yet", d, i, str(d / "out/new/.."))
d, i = scenario("relative")
move_into(i, "bios", d / "out/status.json")
if os.path.splitdrive(i["bios"])[0] == os.path.splitdrive(os.getcwd())[0]:   # no relative spelling exists across Windows drives
    i["bios"] = Path(os.path.relpath(i["bios"]))
    refused("a relative spelling of the input", d, i, d / "out")

# ---- aliases ----
d, i = scenario("hardlink")
(d / "out").mkdir()
os.link(i["bios"], d / "out/build.log")
refused("a fixed output that is a hard link of the BIOS", d, i, d / "out")
if os.name != "nt":
    d, i = scenario("symlink")
    (d / "out").mkdir()
    (d / "out/emit.json").symlink_to(i["package"])
    refused("a fixed output that is a symbolic link to the package", d, i, d / "out")
    d, i = scenario("symlinked-input")
    move_into(i, "bios", d / "out/status.json")
    (d / "bios-link").symlink_to(i["bios"])
    i["bios"] = d / "bios-link"
    refused("an input that is a symbolic link to a fixed output", d, i, d / "out")
    d, i = scenario("symlinked-tree")
    (d / "out").mkdir()
    (d / "out/scd-mod").symlink_to(d)
    refused("a replaced folder that is a symbolic link to the inputs' folder", d, i, d / "out")
    d, i = scenario("symlinked-output")
    move_into(i, "bios", d / "real/status.json")
    (d / "out-link").symlink_to(d / "real")
    refused("an output folder reached through a symbolic link", d, i, d / "out-link")
d, i = scenario("alias-in-kept-tree")
(d / "out/passes/0").mkdir(parents=True)
os.link(i["bios"], d / "out/passes/0/capture.json")   # <out>/passes is written into, never removed: a copy would go through this link
refused("a file inside a kept output folder that is a hard link of the BIOS", d, i, d / "out")

# ---- legitimate builds: inputs beside (not on) the outputs, then a rebuild into the same folder ----
d, i = scenario("legitimate")
move_into(i, "package", d / "out/mod.segapatch")          # inside the output folder, but not a path the build writes
move_into(i, "bios", d / "out/inputs/bios.bin")
originals = {k: i[k].read_bytes() for k in i}
with_mod = os.name != "nt"   # the runtime mod's own Windows build is not covered here (every refusal above is); the guard's legitimate path is the same without it
for attempt in ("first build", "rebuild into the same folder"):
    p = build(i, d / "out", mod=with_mod)
    check(p.returncode == 0 and "@result ok" in p.stdout and (d / "out" / ("program" + (".exe" if os.name == "nt" else ""))).is_file(), f"{attempt} succeeds: {p.stdout[-300:]}")
    check({k: i[k].read_bytes() for k in i} == originals, f"{attempt} leaves every input unchanged")

if not failures:
    shutil.rmtree(tmp, ignore_errors=True)
print("%d failure(s)" % len(failures))
sys.exit(1 if failures else 0)
