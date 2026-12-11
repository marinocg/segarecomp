#!/usr/bin/env python3
"""SEG-153-T085 (ADR 0355): a native provider reads its package's own `data` assets (SegaGenesisFeatures::asset, ABI minor 7) as installed resource files loaded on demand, and requests
gamepad rumble (output.rumble), in BUILT programs, with FABRICATED inputs only (the gameplay fixture image, synthetic asset bytes).

Proves: (1) no asset byte reaches generated C: the artifact holds descriptors (payload path, installed file, size, SHA-256) and the bytes are files under <output>/mod-assets/m<i>/; (2) a
single-mod build and a set resolve them, two set members declaring the same path with different contents each get their own bytes; (3) loading is on demand: an asset nobody requests is never
read (its file may even be absent), a program without assets loads nothing; (4) a missing or modified installed file is ASSET_MISSING / ASSET_CORRUPT with one MOD_ASSET diagnostic, an undeclared
path is ASSET_UNDECLARED, the guest runs on; (5) the installed program works after its whole folder is moved; (6) an asset-only package change keeps every compiled input except the small
descriptor unit (the generated game C and the provider objects are byte-identical), while the package identity changes and the old approval is refused; (7) older-ABI packages still build and
run; image assets and Luau packages with a data asset still fail closed; (8) committed rumble is counted and guest-neutral; (9) the minor gate; (10) a set shares each controller port by
last writer wins: a stop (a member's cancellation on fault) is forwarded only from the member that made the latest request. Prints the build time and executable size.
usage: mod_native_asset_rumble_test.py <segarecomp-cli> <platforms-dir> <C compiler> <repo-root>"""
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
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
ART = bytes((i * 37 + 11) & 0xFF for i in range(70000))   # every byte value present
ART2 = bytes((i * 53 + 7) & 0xFF for i in range(70000))   # same size, other contents
TABLE = b"\x00\x01\x02\xff"
UNUSED = b"never requested"
ASSET_UNDECLARED, ASSET_MISSING, ASSET_CORRUPT = 11, 12, 13

PROVIDER = r"""#include <segarecomp_mod_genesis.h>
#include <stddef.h>
static uint32_t sum(const uint8_t *d, uint32_t n) { uint32_t s = 0U, i; for (i = 0U; i < n; ++i) s = s * 31U + d[i]; return s; }
static void hex(char *out, uint32_t v) { static const char k[] = "0123456789abcdef"; int i; for (i = 0; i < 8; ++i) out[i] = k[(v >> (28 - 4 * i)) & 15U]; }
static void report(const SegaModHost *host, char tag, const char *path) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  const uint8_t *d = NULL; uint32_t n = 0U; char line[24]; int st;
  if (f == NULL || f->size < offsetof(SegaGenesisFeatures, rumble) + sizeof f->rumble || f->asset == NULL) { line[0] = tag; line[1] = '-'; host->log(line, 2U); return; }
  st = f->asset(path, &d, &n);
  line[0] = tag; line[1] = st == SEGA_MOD_OK ? '+' : 'x'; hex(line + 2, st == SEGA_MOD_OK ? n : (uint32_t)st); line[10] = ' '; hex(line + 11, st == SEGA_MOD_OK ? sum(d, n) : 0U);
  host->log(line, 19U);
}
static int provider_init(void *state, const SegaModHost *host) { (void)state; (void)host; return 0; }
static void provider_phase(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_FRAME_END) return;
  if (host->frame == 2U) report(host, 'A', "assets/art.bin");
  if (host->frame == 3U) { report(host, 'T', "assets/table.bin"); report(host, 'U', "assets/none.bin"); report(host, 'P', "../assets/art.bin"); }
  if (host->frame == 5U) report(host, 'B', "assets/art.bin");   /* cached: the same bytes, no second read */
  if (RUMBLE && f->rumble != NULL && host->frame >= 4U && host->frame < 10U) (void)f->rumble(1U, 40000U, (uint32_t)host->frame * 1000U, 120U);
}
static const SegaModProvider provider = { sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "NAME", 1U, provider_init, provider_phase, NULL, NULL, NULL, {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL} };
const SegaModProvider *segarecomp_mod_provider(void **state_out) { if (state_out != NULL) *state_out = NULL; return &provider; }
"""
OLD = r"""#include <segarecomp_mod_genesis.h>
static int provider_init(void *state, const SegaModHost *host) { (void)state; host->log("O:init", 6U); return 0; }
static void provider_phase(void *state, const SegaModHost *host) { (void)state; (void)host; }
static const SegaModProvider provider = { sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 0U, SEGA_MOD_PLATFORM, "old", 1U, provider_init, provider_phase, NULL, NULL, NULL, {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL} };
const SegaModProvider *segarecomp_mod_provider(void **state_out) { if (state_out != NULL) *state_out = NULL; return &provider; }
"""


def ref_sum(data):
    s = 0
    for b in data:
        s = (s * 31 + b) & 0xFFFFFFFF
    return s


def ok_line(tag, data):
    return f"{tag}+{len(data):08x} {ref_sum(data):08x}"


def fail_line(tag, status):
    return f"{tag}x{status:08x} 00000000"


def manifest(mod_id, caps, assets=("art", "table", "unused"), minor=7, kind="native-c11", src="src/provider.c", asset_class="data"):
    text = (f'[mod]\nid = "{mod_id}"\nversion = "1.0.0"\nname = "{mod_id}"\nlicense = "CC0-1.0"\nauthor = "tests"\n\n[target]\nplatform = "genesis"\n\n[[target.revision]]\nlabel = "fixture"\nsha256 = "{sha(ROM)}"\n'
            f'\n[[source]]\nkind = "{kind}"\npath = "{src}"\n')
    for name in assets:
        extra = 'format = "raw"\n' if asset_class == "data" else 'format = "rgba8"\nwidth = 1\nheight = 1\n'
        text += f'\n[[source]]\nkind = "asset"\npath = "assets/{name}.bin"\nasset_class = "{asset_class}"\n{extra}'
    if kind == "native-c11":
        text += "\n[abi]\nnative = 2\n" + (f"minor = {minor}\n" if minor else "")
    return text + "\n[capabilities]\nrequired = [" + ", ".join(f'"{c}"' for c in caps) + "]\n"


def project(mod_id, rumble=True, assets=("art", "table", "unused"), minor=7, source=None, caps=None, art=ART, asset_class="data"):
    d = tmp / mod_id
    shutil.rmtree(d, ignore_errors=True)
    write(d / "src" / "provider.c", (source or PROVIDER.replace("NAME", mod_id).replace("RUMBLE", "1" if rumble else "0")).encode())
    data = {"art": art, "table": TABLE, "unused": UNUSED}
    for name in assets:
        write(d / "assets" / f"{name}.bin", data[name] if asset_class == "data" else b"\0\0\0\0")
    write(d / "mod.toml", manifest(mod_id, caps if caps is not None else (["host.log", "output.rumble"] if rumble else ["host.log"]), assets, minor, asset_class=asset_class))
    return d


def ok(what, *args):
    rc, doc, p = cli.run(*args)
    cli.check(rc == 0 and doc and doc.get("ok") is True, f"{what}: expected ok, got rc={rc} {doc} {p.stderr[-600:]}")
    return doc or {}


def packed(d, name=None):
    out = tmp / ((name or d.name) + ".segapatch")
    doc = ok(f"pack {d.name}", "mod", "pack", d, "--out", out)
    return out, doc.get("package_identity", "")


def build(name, pkg, ident, kind="native"):
    out = tmp / ("build-" + name)
    start = time.monotonic()
    rc, _, p = cli.run("build", "--rom", ROM_PATH, "--output", out, "--cc", CC, "--runtime-dir", ROOT / "platforms/genesis", "--optimize", "0", "--runtime-optimize", "1",
                       f"--{kind}-package", pkg, f"--{kind}-identity", ident, "--keep-work", "1")   # obj/ is kept to compare the compiled inputs of an asset-only update
    return rc, out, time.monotonic() - start, p


def diagnostic(out):
    return json.loads((out / "status.json").read_text()).get("diagnostic") if (out / "status.json").exists() else None


def single(name, d):
    pkg, ident = packed(d, name)
    rc, out, seconds, p = build(name, pkg, ident)
    cli.check(rc == 0 and (out / GAME).is_file(), f"{name}: builds: {(p.stdout + p.stderr)[-600:]}")
    return out, seconds, ident


def run(out, frames=24, budget=20000000):
    frames_dir = Path(tempfile.mkdtemp(dir=tmp))
    env = {k: v for k, v in os.environ.items() if not k.startswith("SEGARECOMP_")}
    env.update({"SEGARECOMP_CAPTURE_DIR": str(frames_dir), "SEGARECOMP_CAPTURE_FIRST": "1", "SEGARECOMP_CAPTURE_COUNT": str(frames), "SEGARECOMP_CAPTURE_SLICE": "16", "SEGARECOMP_CAPTURE_STRIDE": "1",
                "SEGARECOMP_PAD_SCRIPT": "10:1:0x00", "SEGARECOMP_CAPTURE_RAM": "16:4,64:2"})
    p = subprocess.run([str(out / GAME), "--instruction-budget", str(budget)], capture_output=True, text=True, env=env, timeout=600, cwd=tmp)
    logs, lines, diags = [], {}, []
    for line in (p.stdout + p.stderr).splitlines():
        tag, _, rest = line.partition(" ")
        if tag == "MOD_LOG":
            logs.append(json.loads(rest)["line"])
        elif tag == "MOD_ASSET":
            diags.append(json.loads(rest))
        elif tag in ("MOD_SUMMARY", "MOD_SET_SUMMARY", "CAPTURE_SUMMARY") and rest.startswith("{"):
            lines[tag] = json.loads(rest)
    return logs, lines, diags


def guest(lines):
    c = lines.get("CAPTURE_SUMMARY", {})
    return c.get("digests"), c.get("dispatches"), c.get("ram")


# ---- (1)/(2)/(3) single-mod build: descriptors only, files installed, on-demand reads ----
out, seconds_a, first_id = single("assets", project("asset-probe"))
art_c = (out / "native-mod" / "native_artifact.c").read_text()
cli.check("segarecomp_mod_asset_count = 3UL" in art_c and f'{{"assets/art.bin", "mod-assets/m0/assets/art.bin", 70000UL, "{hashlib.sha256(ART).hexdigest()}"}}' in art_c,
          "the artifact describes each data asset: payload path, installed file, size and SHA-256")
needle = ",".join(str(b) for b in ART[:24])
generated = "".join(p.read_text(errors="replace") for p in out.rglob("*.c"))
cli.check(needle not in generated, "no generated C file holds asset bytes")
cli.check((out / "mod-assets/m0/assets/art.bin").read_bytes() == ART and (out / "mod-assets/m0/assets/table.bin").read_bytes() == TABLE, "the verified bytes are installed as resource files")
logs, lines, diags = run(out)
cli.check(ok_line("A", ART) in logs and ok_line("B", ART) in logs and ok_line("T", TABLE) in logs, f"the provider reads its assets by payload path ({logs})")
cli.check(fail_line("U", ASSET_UNDECLARED) in logs and fail_line("P", ASSET_UNDECLARED) in logs, f"an undeclared or traversing path is ASSET_UNDECLARED ({logs})")
summary = lines.get("MOD_SUMMARY", {})
cli.check(summary.get("faulted") is False and summary.get("asset_loads") == 2 and diags == [], f"two requested assets loaded once each, the unused one never read: {summary} {diags}")
cli.check(summary.get("rumble_requests") == 6, f"six committed rumble requests: {summary}")
exe_size = (out / GAME).stat().st_size

# (3) the unused asset's file may be absent: nothing reads it
(out / "mod-assets/m0/assets/unused.bin").unlink()
_, lines_u, diags_u = run(out)
cli.check(lines_u.get("MOD_SUMMARY", {}).get("asset_loads") == 2 and diags_u == [], f"an asset nobody requests is never opened: {diags_u}")
(out / "mod-assets/m0/assets/unused.bin").write_bytes(UNUSED)

# (4) missing and modified installed files
broken = tmp / "broken"
shutil.copytree(out, broken, symlinks=True)
(broken / "mod-assets/m0/assets/art.bin").unlink()
tampered = bytearray(TABLE)
tampered[0] ^= 1
(broken / "mod-assets/m0/assets/table.bin").write_bytes(bytes(tampered))
logs_b, lines_b, diags_b = run(broken)
cli.check(fail_line("A", ASSET_MISSING) in logs_b and fail_line("B", ASSET_MISSING) in logs_b and fail_line("T", ASSET_CORRUPT) in logs_b, f"missing / modified files are ASSET_MISSING / ASSET_CORRUPT, remembered ({logs_b})")
cli.check(sorted((d["path"], d["status"]) for d in diags_b) == [("assets/art.bin", "missing"), ("assets/table.bin", "corrupt")], f"one diagnostic per failed asset: {diags_b}")
cli.check(lines_b.get("MOD_SUMMARY", {}).get("faulted") is False and guest(lines_b) == guest(lines), "a failed asset is not a fault and changes nothing in the guest")
shutil.rmtree(broken)

# (5) relocation of the whole installed program
moved = tmp / "relocated" / "deep" / "variant"
moved.parent.mkdir(parents=True)
shutil.copytree(out, moved, symlinks=True)
(out / "mod-assets").rename(out / "mod-assets.away")   # the original location no longer serves anything
logs_m, _, diags_m = run(moved)
cli.check(ok_line("A", ART) in logs_m and ok_line("T", TABLE) in logs_m and diags_m == [], f"the moved program reads its own installed assets ({logs_m} {diags_m})")
(out / "mod-assets.away").rename(out / "mod-assets")
shutil.rmtree(moved)

# (8) rumble is guest-neutral; a program without assets loads nothing
quiet, _, _ = single("quiet", project("asset-quiet", rumble=False))
_, quiet_lines, _ = run(quiet)
cli.check(quiet_lines.get("MOD_SUMMARY", {}).get("rumble_requests") == 0, f"no request without output.rumble: {quiet_lines.get('MOD_SUMMARY')}")
cli.check(guest(lines)[0] and guest(lines) == guest(quiet_lines), "rumble requests never change guest state (identical frame digests, dispatch count and RAM samples)")
bare, _, _ = single("bare", project("asset-bare", rumble=False, assets=()))
cli.check("segarecomp_mod_asset" not in (bare / "native-mod" / "native_artifact.c").read_text() and not (bare / "mod-assets" / "m0").exists(), "a package without data assets has no asset table and no resources")
bare_logs, bare_lines, _ = run(bare)
cli.check("A-" in bare_logs and bare_lines.get("MOD_SUMMARY", {}).get("asset_loads") == 0, f"without data assets SegaGenesisFeatures::asset is NULL and nothing loads ({bare_logs})")

# (7) an older-ABI package (no minor, no asset, no rumble) is unchanged
old, _, _ = single("old", project("asset-old", rumble=False, assets=(), minor=0, source=OLD, caps=["host.log"]))
old_logs, old_lines, _ = run(old)
cli.check("O:init" in old_logs and old_lines.get("MOD_SUMMARY", {}).get("faulted") is False, f"an ABI 2 minor 0 package builds and runs ({old_logs})")

# admission under an older minor: output.rumble is admitted (as the audio capabilities are), but only a minor 7 source can reach the entry
old_rumble, _, _ = single("old-rumble", project("asset-old-rumble", rumble=False, assets=(), minor=3, source=OLD, caps=["host.log", "output.rumble"]))
or_logs, or_lines, _ = run(old_rumble)
cli.check("O:init" in or_logs and or_lines.get("MOD_SUMMARY", {}).get("rumble_requests") == 0, f"a minor 3 package that declares output.rumble builds and runs without rumbling ({or_logs})")

# (7) unsupported asset class / Luau with a data asset: fail closed
img_pkg, img_id = packed(project("asset-image", rumble=False, assets=("art",), asset_class="image"))
rc, img_out, _, _ = build("image", img_pkg, img_id)
cli.check(rc != 0 and not (img_out / GAME).exists() and diagnostic(img_out) == "E_LIVE_PAYLOAD", f"an image asset is refused (E_LIVE_PAYLOAD): {diagnostic(img_out)}")
lu = tmp / "luau-asset"
write(lu / "scripts" / "main.luau", b"function frame_end(frame: number) end\n")
write(lu / "assets" / "art.bin", TABLE)
write(lu / "mod.toml", manifest("luau-asset", ["host.log"], ("art",), kind="luau-source", src="scripts/main.luau"))
lu_pkg, lu_id = packed(lu)
rc, lu_out, _, _ = build("luau", lu_pkg, lu_id, kind="luau")
cli.check(rc != 0 and not (lu_out / GAME).exists() and diagnostic(lu_out) == "E_LIVE_PAYLOAD", f"a Luau package with a data asset is refused (E_LIVE_PAYLOAD): {diagnostic(lu_out)}")

# (6) asset-only update: compiled inputs unchanged, identity changed, approval bound to the identity
upd_pkg, upd_id = packed(project("asset-probe", art=ART2), "asset-update")
cli.check(upd_id != first_id, "a changed asset changes the package identity")
rc, refused_out, _, _ = build("stale-approval", upd_pkg, first_id)
cli.check(rc != 0 and not (refused_out / GAME).exists(), "the previous identity's approval does not build the updated package")
# the first build's folder is moved aside and the update is built into the SAME folder: some generated objects embed the output path, so only same-folder builds are comparable
first_objects = {o.relative_to(out).as_posix(): hashlib.sha256(o.read_bytes()).hexdigest() for o in (out / "obj").rglob("*.o")}
kept = tmp / "build-assets.first"
out.rename(kept)
rc, upd_out, seconds_b, p = build("assets", upd_pkg, upd_id)
cli.check(rc == 0, f"the updated package builds with its own approval: {(p.stdout + p.stderr)[-300:]}")
upd_objects = {o.relative_to(upd_out).as_posix(): hashlib.sha256(o.read_bytes()).hexdigest() for o in (upd_out / "obj").rglob("*.o")}
changed = sorted(k for k in first_objects if upd_objects.get(k) != first_objects[k])
cli.check(len(first_objects) > 10 and set(first_objects) == set(upd_objects) and changed == ["obj/mod-native-artifact.o"],
          f"only the descriptor unit's object differs; the generated game and the provider objects are byte-identical ({len(first_objects)} objects, changed: {changed})")
upd_logs, _, _ = run(upd_out)
cli.check(ok_line("A", ART2) in upd_logs, "the updated program serves the updated bytes")

# (2) a set: two members declare the same paths with different contents; each gets its own
p1, i1 = packed(project("set-one", art=ART))
p2, i2 = packed(project("set-two", rumble=False, art=ART2))
set_out = tmp / "build-set"
ok("the set builds", "mod", "set", "build", p1, p2, "--rom", ROM_PATH, "--out", set_out, "--cc", CC, "--sdk-dir", SDK, "--optimize", "0", "--runtime-optimize", "1", "--approve", i1, "--approve", i2)
set_c = (set_out / "set-mod" / "mod_set_artifact.c").read_text()
cli.check('"mod-assets/m0/assets/art.bin"' in set_c and '"mod-assets/m1/assets/art.bin"' in set_c and needle not in set_c, "the set artifact describes each member's assets under its own folder, without bytes")
cli.check((set_out / "mod-assets/m0/assets/art.bin").read_bytes() == ART and (set_out / "mod-assets/m1/assets/art.bin").read_bytes() == ART2, "each member's bytes are installed in its own folder")
set_logs, set_lines, _ = run(set_out)
cli.check(set_logs.count(ok_line("A", ART)) == 1 and set_logs.count(ok_line("A", ART2)) == 1, f"the same payload path resolves to each member's own bytes ({set_logs})")
members = {m.get("mod"): m for m in set_lines.get("MOD_SET_SUMMARY", {}).get("members", [])}
cli.check(members.get("set-one", {}).get("rumble_requests") == 6 and members.get("set-two", {}).get("rumble_requests") == 0, f"per-member rumble counts: {members}")

# (10) one controller port shared by two members: last writer wins, a stop only from the port's owner
OWNER = r"""#include <segarecomp_mod_genesis.h>
static int provider_init(void *state, const SegaModHost *host) { (void)state; (void)host; return 0; }
static void provider_phase(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_FRAME_END || f->rumble == NULL) return;
  if (host->frame == START) (void)f->rumble(1U, LOW, LOW, 1500U);
  if (FAULT && host->frame == 8U) (void)f->rumble(9U, 1U, 1U, 1U);   /* a range fault: the scheduler cancels this member's running rumble */
}
static const SegaModProvider provider = { sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "NAME", 1U, provider_init, provider_phase, NULL, NULL, NULL, {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL} };
const SegaModProvider *segarecomp_mod_provider(void **state_out) { if (state_out != NULL) *state_out = NULL; return &provider; }
"""


def owner_set(name, b_start):
    pa, ia = packed(project("own-a-" + name, assets=(), caps=["output.rumble"], source=OWNER.replace("NAME", "own-a").replace("START", "4U").replace("LOW", "1000U").replace("FAULT", "1")))
    pb, ib = packed(project("own-b-" + name, assets=(), caps=["output.rumble"], source=OWNER.replace("NAME", "own-b").replace("START", f"{b_start}U").replace("LOW", "2000U").replace("FAULT", "0")))
    out = tmp / ("build-own-" + name)
    ok(f"owner set {name} builds", "mod", "set", "build", pa, pb, "--rom", ROM_PATH, "--out", out, "--cc", CC, "--sdk-dir", SDK, "--optimize", "0", "--runtime-optimize", "1", "--approve", ia, "--approve", ib)
    return run(out)[1].get("MOD_SET_SUMMARY", {})


later = owner_set("later", 6)   # B rumbles after A: B owns the port when A's fault cancels A's rumble
cli.check(later.get("rumble_output") == {"forwarded": 2, "ignored_stops": 1}, f"a member's cancellation does not cut another member's newer rumble: {later.get('rumble_output')}")
cli.check([m.get("faulted") for m in later.get("members", [])] == [True, False], f"member A faulted, B did not: {later.get('members')}")
earlier = owner_set("earlier", 3)   # B rumbled first: A owns the port, its cancellation is forwarded
cli.check(earlier.get("rumble_output") == {"forwarded": 3, "ignored_stops": 0}, f"the owner's cancellation is forwarded: {earlier.get('rumble_output')}")

# (9) the minor gate
rc, doc, _ = cli.run("mod", "build", project("asset-minor6", minor=6), "--out", tmp / "minor6.segapatch", "--cc", CC, "--sdk-dir", SDK)
cli.check(rc == 1 and doc and doc.get("class") == "E_ABI_MINOR_UNDECLARED", f"a source using the minor 7 entries under abi.minor 6 is E_ABI_MINOR_UNDECLARED: {doc and (doc.get('class'), doc.get('error'))}")

print(f"MEASURE asset build {seconds_a:.1f} s, asset-only rebuild {seconds_b:.1f} s, executable {exe_size} bytes, asset bytes {len(ART) + len(TABLE) + len(UNUSED)} installed beside it")
shutil.rmtree(tmp, ignore_errors=True)
cli.done("mod_native_asset_rumble_test")
