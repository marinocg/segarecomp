#!/usr/bin/env python3
"""SEG-153-T085 (ADR 0355): a native provider reads its package's own `data` assets (SegaGenesisFeatures::asset, ABI minor 7) and requests gamepad rumble (output.rumble), in BUILT programs, with
FABRICATED inputs only (the gameplay fixture image, synthetic asset bytes).

Proves: (1) a single-mod build embeds exactly the declared asset bytes and the provider reads them by payload path in init and in a phase (an unknown path is a status, not a fault); (2) the same through
`mod set build` for a native member, while another native member without assets sees no asset entry; (3) committed rumble requests are counted in the mod summary and change nothing in the guest
(the final work RAM equals the same program without the requests); (4) a source using the minor 7 entries without `abi.minor = 7` fails with E_ABI_MINOR_UNDECLARED, and output.rumble is a known
capability of the Genesis adapter.
usage: mod_native_asset_rumble_test.py <segarecomp-cli> <platforms-dir> <C compiler> <repo-root>"""
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mod_test_support import Cli, sha, write, GAME  # noqa: E402

cli = Cli(sys.argv[1])
SDK, CC, ROOT = Path(sys.argv[2]).resolve(), sys.argv[3], Path(sys.argv[4]).resolve()
if sys.platform != "linux":
    print("mod_native_asset_rumble_test: skipped (the generated-native build is exercised on Linux)")
    sys.exit(77)

spec = importlib.util.spec_from_file_location("fixture_rom", ROOT / "platforms/genesis/sdk/examples/gameplay/fixture_rom.py")
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
tmp = Path(tempfile.mkdtemp(prefix="segarecomp-asset-rumble-"))
ROM = fixture.make_rom()
ROM_PATH = write(tmp / "fixture.rom", ROM)
ART = bytes((i * 37 + 11) & 0xFF for i in range(70000))   # larger than one generated line block, every byte value present
TABLE = b"\x00\x01\x02\xff"

PROVIDER = r"""#include <segarecomp_mod_genesis.h>
#include <stddef.h>
static uint32_t sum(const uint8_t *d, uint32_t n) { uint32_t s = 0U, i; for (i = 0U; i < n; ++i) s = s * 31U + d[i]; return s; }
static void hex(char *out, uint32_t v) { static const char k[] = "0123456789abcdef"; int i; for (i = 0; i < 8; ++i) out[i] = k[(v >> (28 - 4 * i)) & 15U]; }
static void report(const SegaModHost *host, char tag, const char *path) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  const uint8_t *d = NULL; uint32_t n = 0U; char line[24]; int st;
  if (f == NULL || f->size < offsetof(SegaGenesisFeatures, rumble) + sizeof f->rumble || f->asset == NULL) { line[0] = tag; line[1] = '-'; host->log(line, 2U); return; }
  st = f->asset(path, &d, &n);
  line[0] = tag; line[1] = st == SEGA_MOD_OK ? '+' : 'x'; hex(line + 2, n); line[10] = ' '; hex(line + 11, st == SEGA_MOD_OK ? sum(d, n) : 0U);
  host->log(line, 19U);
}
static int provider_init(void *state, const SegaModHost *host) { (void)state; report(host, 'I', "assets/art.bin"); return 0; }
static void provider_phase(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_FRAME_END) return;
  if (host->frame == 3U) { report(host, 'T', "assets/table.bin"); report(host, 'U', "assets/none.bin"); }
  if (RUMBLE && f->rumble != NULL && host->frame >= 4U && host->frame < 10U) (void)f->rumble(1U, 40000U, (uint32_t)host->frame * 1000U, 120U);
}
static const SegaModProvider provider = { sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "NAME", 1U, provider_init, provider_phase, NULL, NULL, NULL, {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL} };
const SegaModProvider *segarecomp_mod_provider(void **state_out) { if (state_out != NULL) *state_out = NULL; return &provider; }
"""
PLAIN = r"""#include <segarecomp_mod_genesis.h>
#include <stddef.h>
static int provider_init(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  host->log(f != NULL && f->asset == NULL && f->rumble == NULL ? "P:none" : "P:some", 6U);
  return 0;
}
static void provider_phase(void *state, const SegaModHost *host) { (void)state; (void)host; }
static const SegaModProvider provider = { sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "plain", 1U, provider_init, provider_phase, NULL, NULL, NULL, {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL} };
const SegaModProvider *segarecomp_mod_provider(void **state_out) { if (state_out != NULL) *state_out = NULL; return &provider; }
"""


def ref_sum(data):
    s = 0
    for b in data:
        s = (s * 31 + b) & 0xFFFFFFFF
    return s


def expected(tag, data):
    return f"{tag}+{len(data):08x} {ref_sum(data):08x}"


def manifest(mod_id, caps, assets=True, minor=7):
    text = (f'[mod]\nid = "{mod_id}"\nversion = "1.0.0"\nname = "{mod_id}"\nlicense = "CC0-1.0"\nauthor = "tests"\n\n[target]\nplatform = "genesis"\n\n[[target.revision]]\nlabel = "fixture"\nsha256 = "{sha(ROM)}"\n'
            '\n[[source]]\nkind = "native-c11"\npath = "src/provider.c"\n')
    if assets:
        text += '\n[[source]]\nkind = "asset"\npath = "assets/art.bin"\nasset_class = "data"\nformat = "raw"\n\n[[source]]\nkind = "asset"\npath = "assets/table.bin"\nasset_class = "data"\nformat = "raw"\n'
    text += "\n[abi]\nnative = 2\n" + (f"minor = {minor}\n" if minor else "")
    return text + "\n[capabilities]\nrequired = [" + ", ".join(f'"{c}"' for c in caps) + "]\n"


def project(mod_id, rumble=True, assets=True, minor=7, source=None, caps=None):
    d = tmp / mod_id
    shutil.rmtree(d, ignore_errors=True)
    write(d / "src" / "provider.c", (source or PROVIDER.replace("NAME", mod_id).replace("RUMBLE", "1" if rumble else "0")).encode())
    if assets:
        write(d / "assets" / "art.bin", ART)
        write(d / "assets" / "table.bin", TABLE)
    write(d / "mod.toml", manifest(mod_id, caps if caps is not None else (["host.log", "output.rumble"] if rumble else ["host.log"]), assets, minor))
    return d


def ok(what, *args):
    rc, doc, p = cli.run(*args)
    cli.check(rc == 0 and doc and doc.get("ok") is True, f"{what}: expected ok, got rc={rc} {doc} {p.stderr[-600:]}")
    return doc or {}


def packed(d):
    out = tmp / (d.name + ".segapatch")
    doc = ok(f"pack {d.name}", "mod", "pack", d, "--out", out)
    return out, doc.get("package_identity", "")


def run(out, frames=24, budget=20000000):
    frames_dir = out / "frames"
    shutil.rmtree(frames_dir, ignore_errors=True)
    frames_dir.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("SEGARECOMP_")}
    env.update({"SEGARECOMP_CAPTURE_DIR": str(frames_dir), "SEGARECOMP_CAPTURE_FIRST": "1", "SEGARECOMP_CAPTURE_COUNT": str(frames), "SEGARECOMP_CAPTURE_SLICE": "16", "SEGARECOMP_CAPTURE_STRIDE": "1",
                "SEGARECOMP_PAD_SCRIPT": "10:1:0x00", "SEGARECOMP_CAPTURE_RAM": "16:4,64:2"})
    p = subprocess.run([str(out / GAME), "--instruction-budget", str(budget)], capture_output=True, text=True, env=env, timeout=600)
    logs, lines = [], {}
    for line in (p.stdout + p.stderr).splitlines():
        tag, _, rest = line.partition(" ")
        if tag == "MOD_LOG":
            logs.append(json.loads(rest)["line"])
        elif tag in ("MOD_SUMMARY", "MOD_SET_SUMMARY", "CAPTURE_SUMMARY") and rest.startswith("{"):
            lines[tag] = json.loads(rest)
    return logs, lines


def single(name, d):
    pkg, ident = packed(d)
    out = tmp / ("build-" + name)
    rc, _, p = cli.run("build", "--rom", ROM_PATH, "--output", out, "--cc", CC, "--runtime-dir", ROOT / "platforms/genesis", "--optimize", "0", "--runtime-optimize", "1",
                       "--native-package", pkg, "--native-identity", ident)
    cli.check(rc == 0 and (out / GAME).is_file(), f"{name}: builds: {(p.stdout + p.stderr)[-600:]}")
    return out


# ---- (1) single-mod build: embedded bytes, reads in init and in a phase; (3) rumble is counted and guest-neutral ----
out = single("assets", project("asset-probe"))
art = (out / "native-mod" / "native_artifact.c").read_text()
cli.check("segarecomp_mod_asset_count = 2UL" in art and '{"assets/art.bin", segarecomp_mod_asset_0, 70000UL}' in art and '{"assets/table.bin", segarecomp_mod_asset_1, 4UL}' in art,
          "the artifact declares both data assets by payload path, in manifest order, with their sizes")
logs, lines = run(out)
cli.check(expected("I", ART) in logs, f"init reads assets/art.bin: the declared bytes exactly ({logs})")
cli.check(expected("T", TABLE) in logs, f"a phase reads assets/table.bin ({logs})")
cli.check("Ux00000000 00000000" in logs, f"an unknown path is a status ({logs})")
summary = lines.get("MOD_SUMMARY", {})
cli.check(summary.get("faulted") is False and summary.get("rumble_requests") == 6, f"six committed rumble requests, no fault: {summary}")
quiet = single("quiet", project("asset-quiet", rumble=False))
_, quiet_lines = run(quiet)
cli.check(quiet_lines.get("MOD_SUMMARY", {}).get("rumble_requests") == 0, f"no request without output.rumble: {quiet_lines.get('MOD_SUMMARY')}")
guest = lambda doc: (doc.get("CAPTURE_SUMMARY", {}).get("digests"), doc.get("CAPTURE_SUMMARY", {}).get("dispatches"), doc.get("CAPTURE_SUMMARY", {}).get("ram"))
cli.check(guest(lines)[0] and guest(lines) == guest(quiet_lines), "rumble requests never change guest state (identical frame digests, dispatch count and RAM samples)")

# ---- a package without assets: no asset table, the entry is NULL ----
bare = single("bare", project("asset-bare", rumble=False, assets=False))
cli.check("segarecomp_mod_asset" not in (bare / "native-mod" / "native_artifact.c").read_text(), "a package without data assets generates no asset table")
bare_logs, _ = run(bare)
cli.check("I-" in bare_logs, f"without data assets SegaGenesisFeatures::asset is NULL ({bare_logs})")

# ---- (2) the same through a set: the member's own assets; another native member has none ----
a_pkg, a_id = packed(project("set-assets"))
b_pkg, b_id = packed(project("set-plain", source=PLAIN, assets=False, caps=["host.log"]))
set_out = tmp / "build-set"
ok("the set builds", "mod", "set", "build", a_pkg, b_pkg, "--rom", ROM_PATH, "--out", set_out, "--cc", CC, "--sdk-dir", SDK, "--optimize", "0", "--runtime-optimize", "1", "--approve", a_id, "--approve", b_id)
set_art = (set_out / "set-mod" / "mod_set_artifact.c").read_text()
cli.check('{"assets/art.bin", asset_0_0, 70000UL}' in set_art and "2UL, assets_0}" in set_art and "0UL, 0}" in set_art, "the set artifact gives the first member its two assets and the second none")
set_logs, set_lines = run(set_out)
cli.check(expected("I", ART) in set_logs and expected("T", TABLE) in set_logs, f"the set member reads its own assets ({set_logs})")
cli.check("P:none" in set_logs, f"the member without assets and without output.rumble sees neither entry ({set_logs})")
members = {m.get("mod"): m for m in set_lines.get("MOD_SET_SUMMARY", {}).get("members", [])}
cli.check(members.get("set-assets", {}).get("rumble_requests") == 6 and members.get("set-plain", {}).get("rumble_requests") == 0, f"per-member rumble counts: {members}")

# ---- (4) the minor gate ----
rc, doc, _ = cli.run("mod", "build", project("asset-minor6", minor=6), "--out", tmp / "minor6.segapatch", "--cc", CC, "--sdk-dir", SDK)
cli.check(rc == 1 and doc and doc.get("class") == "E_ABI_MINOR_UNDECLARED", f"a source using the minor 7 entries under abi.minor 6 is E_ABI_MINOR_UNDECLARED: {doc and (doc.get('class'), doc.get('error'))}")
rc, doc, _ = cli.run("mod", "build", project("asset-minor7"), "--out", tmp / "minor7.segapatch", "--cc", CC, "--sdk-dir", SDK)
cli.check(rc == 0 and doc and doc.get("ok") is True, f"the same source under abi.minor 7 builds: {doc and (doc.get('class'), doc.get('error'))}")

shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_native_asset_rumble_test")
