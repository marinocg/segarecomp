#!/usr/bin/env python3
"""SEG-147-T013 (ADR 0357): a Master System native provider reads manifest-declared `z80.rom` ranges of the EFFECTIVE cartridge image in `render`. FABRICATED inputs only (the gameplay example's fixture
cartridge, platforms/master-system/sdk/examples/gameplay/fixture_rom.py; no commercial image).

Proves, on the REAL generated-native program (bounded by --frames, a cycle budget and a timeout): (1) widths 1 and 2 little-endian return the fixture image's bytes at byte offsets that are NOT Z80
addresses (one range lies in the second 16 KiB bank); (2) each violation (undeclared offset, straddling read, wrong phase, write) is a stable fault cause that disables only the mod while the guest runs to
its own stop exactly as Vanilla; (3) a range past the image is refused at build with E_MEMORY_RANGE and no program; (4) the declaration rules (read-only, named revision, non-empty, the 32768-byte total,
the capability) are stable package classes; (5) `mod inspect` lists the ranges and the platform's limit.
usage: mod_sms_rom_read_test.py <segarecomp-cli> <platforms-dir> <C compiler> <repo-root>"""
import importlib.util
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, write, GAME  # noqa: E402

cli = Cli(sys.argv[1])
SDK, CC, ROOT = Path(sys.argv[2]).resolve(), sys.argv[3], Path(sys.argv[4]).resolve()
spec = importlib.util.spec_from_file_location("sms_runner_fixture", ROOT / "platforms/master-system/sdk/examples/gameplay/fixture_rom.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
tmp = Path(tempfile.mkdtemp(prefix="segarecomp-sms-rom-read-"))
image = fixture.build()
rom = write(tmp / "runner.sms", image)
IMAGE_SHA = sha(image)

PROVIDER = r'''/* Synthetic z80.rom read probe (SEG-147-T013, ADR 0357). */
#include <segarecomp_mod_sms.h>

static int done;
static const char digits[] = "0123456789abcdef";

static uint32_t put_hex(char *out, uint32_t value, uint32_t nibbles) {
  uint32_t i;
  for (i = 0U; i < nibbles; ++i) out[i] = digits[(value >> (4U * (nibbles - 1U - i))) & 15U];
  return nibbles;
}

static void phase(void *state, const SegaModHost *host) {
  (void)state;
  if (host->phase != PROBE_PHASE || host->frame != 5U || done) return;
  done = 1;
  {
    uint32_t a = 0U, b = 0U, c = 0U, d = 0U, n = 0U;
    char line[64];
    PROBE
    line[n++] = 'R'; line[n++] = ':';
    n += put_hex(line + n, a, 2U); line[n++] = ' ';
    n += put_hex(line + n, b, 4U); line[n++] = ' ';
    n += put_hex(line + n, c, 2U); line[n++] = ' ';
    n += put_hex(line + n, d, 4U);
    host->log(line, n);
  }
}

static const SegaModProvider provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "rom-read-probe", 1U, NULL, phase, NULL, NULL, NULL, {NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = NULL;
  return &provider;
}
'''
RENDER = "SEGA_MOD_PHASE_RENDER"
OK_PROBE = ("host->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U, 1U, &a); host->read(SEGA_SMS_SPACE_Z80_ROM, 0x10EU, 2U, &b);"
            " host->read(SEGA_SMS_SPACE_Z80_ROM, 0x4005U, 1U, &c); host->read(SEGA_SMS_SPACE_Z80_ROM, 0x4006U, 2U, &d);")
RANGES = [(0x100, 16), (0x4000, 8)]


def manifest(ranges, caps='"frame.work_ram", "host.log", "memory.read.z80.rom"', revision='"fixture"', access="read"):
    memory = "".join(f'\n[[memory]]\nrevision = {revision}\nspace = "z80.rom"\noffset = {o}\nlength = {n}\naccess = "{access}"\n' for o, n in ranges)
    return f"""[mod]
id = "sms-rom-read-probe"
author = "segarecomp tests"
version = "0.1.0"
name = "SMS ROM read probe"
license = "CC0-1.0"

[target]
platform = "master-system"

[[target.revision]]
label = "fixture"
sha256 = "{IMAGE_SHA}"
mapper = "rom_only"

[abi]
native = 2
minor = 7

[capabilities]
required = [{caps}]
{memory}
[[source]]
kind = "native-c11"
path = "src/main.c"
"""


def project(name, probe=OK_PROBE, ranges=RANGES, phase=RENDER, **kw):
    d = tmp / name
    (d / "src").mkdir(parents=True)
    (d / "mod.toml").write_text(manifest(ranges, **kw))
    (d / "src/main.c").write_text(PROVIDER.replace("PROBE_PHASE", phase).replace("PROBE", probe))
    return d


def ok(what, *args):
    rc, doc, p = cli.run(*args)
    cli.check(rc == 0 and doc and doc.get("ok") is True, f"{what}: expected ok, got rc={rc} {doc} {p.stderr[-300:]}")
    return doc or {}


def refused(what, code, *args):
    rc, doc, _p = cli.run(*args)
    cli.check(rc == 1 and doc and doc.get("ok") is False and doc.get("class") == code, f"{what}: expected {code}, got rc={rc} {doc and (doc.get('class'), doc.get('error'))}")


def pack(name, directory):
    out = tmp / (name + ".segapatch")
    return out, ok(f"pack {name}", "mod", "pack", directory, "--out", out).get("package_identity", "")


def build(name, package=None, ident=None):
    out = tmp / ("p-" + name)
    args = [cli.exe, "build", "--rom", rom, "--output", out, "--cc", CC, "--runtime-dir", SDK / "master-system", "--platform", "master-system", "--optimize", "0"]
    args += ["--mapper", "rom_only"] if package is None else ["--native-package", package, "--native-identity", ident]
    p = subprocess.run(list(map(str, args)), text=True, capture_output=True, timeout=900)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return p, out, status


def run(out, tag):
    work = tmp / (out.name + "-" + tag)
    work.mkdir()
    p = subprocess.run([str(out / GAME), "--frames", "12", "--cycle-budget", "5000000", "--artifacts", str(work)], text=True, capture_output=True, timeout=120)   # bounded
    lines = {}
    for line in p.stderr.splitlines():
        key, _, rest = line.partition(" ")
        if key in ("MOD_SUMMARY", "MOD_LOG"):
            lines.setdefault(key, []).append(json.loads(rest))
    return p.returncode, lines, (work / "ram.bin").read_bytes() if (work / "ram.bin").exists() else None


p_, vanilla, _s = build("vanilla")
cli.check(p_.returncode == 0, f"the Vanilla program builds: {p_.stdout[-300:]}")
vrc, _vl, vram = run(vanilla, "v")

# (1) the values: little-endian, byte offsets of the image (0x4005 is in the second bank: not a Z80 address)
good = project("good")
ok("check", "mod", "check", good)
inspect = ok("inspect", "mod", "inspect", good)
cli.check(inspect.get("rom_read") == {"ranges": [{"revision": "fixture", "offset": 0x100, "length": 16}, {"revision": "fixture", "offset": 0x4000, "length": 8}],
                                      "totals": [{"revision": "fixture", "bytes": 24}], "limit_bytes": 32768}, f"inspect lists the ranges and the 32 KiB limit: {inspect.get('rom_read')}")
package, ident = pack("good", good)
p_, prog, status = build("good", package, ident)
cli.check(p_.returncode == 0, f"the probe program builds: {p_.stdout[-300:]}")
rc, lines, ram = run(prog, "a")
want = "R:%02x %04x %02x %04x" % (image[0x100], image[0x10E] | image[0x10F] << 8, image[0x4005], image[0x4006] | image[0x4007] << 8)
logged = [e["line"] for e in lines.get("MOD_LOG", [])]
summary = (lines.get("MOD_SUMMARY") or [{}])[0]
cli.check(rc == vrc and logged == [want] and summary.get("faulted") is False, f"the provider reads the image's bytes little-endian: {logged} want {want} {summary.get('fault')}")
cli.check(ram == vram, "the guest is untouched (presentation-only reads)")

# (2) violations fault the mod only, with stable causes
FAULTS = {
    "undeclared": ("host->read(SEGA_SMS_SPACE_Z80_ROM, 0x110U, 1U, &a);", RENDER, "range"),
    "straddle": ("host->read(SEGA_SMS_SPACE_Z80_ROM, 0x10FU, 2U, &a);", RENDER, "range"),
    "phase": ("host->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U, 1U, &a);", "SEGA_MOD_PHASE_FRAME_END", "phase"),
    "width": ("host->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U, 4U, &a);", RENDER, "range"),
}
for name, (probe, phase, cause) in FAULTS.items():
    pkg, pid = pack("f-" + name, project("f-" + name, probe=probe, phase=phase))
    p_, out, _s = build("f-" + name, pkg, pid)
    cli.check(p_.returncode == 0, f"fault probe {name} builds")
    rc, lines, ram = run(out, "f")
    m = (lines.get("MOD_SUMMARY") or [{}])[0]
    cli.check(rc == vrc and m.get("faulted") is True and f"cause={cause} " in (m.get("fault") or "") and ram == vram,
              f"fault {name}: cause {cause}, the guest runs exactly as Vanilla: {m.get('fault')}")

# (3) a range past the image: no program
pkg, pid = pack("outside", project("outside", ranges=[(len(image) - 4, 8)]))
p_, out, status = build("outside", pkg, pid)
cli.check(p_.returncode != 0 and status.get("diagnostic") == "E_MEMORY_RANGE" and not (out / GAME).exists(), f"a range past the image is E_MEMORY_RANGE at build: {status.get('diagnostic')}")

# (4) declaration classes
refused("a z80.rom range is read-only", "E_MEMORY_ACCESS", "mod", "check", project("c-write", access="read-write", caps='"host.log", "memory.read.z80.rom", "memory.write.z80.work_ram"'))
refused("a z80.rom range names its revision", "E_MEMORY_REVISION", "mod", "check", project("c-rev", revision='""'))
refused("a z80.rom range is non-empty", "E_MEMORY_RANGE", "mod", "check", project("c-empty", ranges=[(0x100, 0)]))
refused("at most 32768 declared bytes per revision", "E_MEMORY_ROM_BUDGET", "mod", "check", project("c-budget", ranges=[(0, 16384), (16384, 16385)]))
ok("exactly 32768 declared bytes", "mod", "check", project("c-budget-ok", ranges=[(0, 16384), (16384, 16384)]))
refused("a readable range needs the capability", "E_CAPABILITY_INCONSISTENT", "mod", "check", project("c-cap", caps='"host.log"'))

shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_sms_rom_read_test")
