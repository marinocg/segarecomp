#!/usr/bin/env python3
"""SEG-144-T006: the schema 1/2 -> 3 migration guide (docs/product/migration-schema-2-to-3.md) runs as written, on synthetic images.

A legacy package is made with the product's legacy writer: a ROM change alone (schema 1, which records no author or license) and a ROM change plus the project's ABI 1 sample provider (schema 2). The guide's own manifest blocks, with the
placeholders filled from the old package, and the ABI 2 sample provider then give a schema 3 project that checks, builds (the native one with a compile check), packs and installs, and whose
effective image is byte-identical to the schema 2 package's patched image. The provider port itself is not proved equivalent here (the ABI parity suites own that).

usage: mod_migration_guide_test.py <segarecomp> <c-compiler> <source root>
"""
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.dont_write_bytecode = True
CLI, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "apps/segarecomp-launcher"))
from launcher_mods_gui_test import synthetic_rom  # noqa: E402

GUIDE = ROOT / "docs/product/migration-schema-2-to-3.md"
SEGAPATCH = ROOT / "tools/segapatch.py"
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def command(*args):
    p = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=600)
    try:
        doc = json.loads(p.stdout)
    except ValueError:
        doc = None
    return p, doc


def template(name):
    found = re.findall(r"<!-- migrate-template: %s -->\n```toml\n(.*?)```" % name, GUIDE.read_text(encoding="utf-8"), re.S)
    if len(found) != 1:
        sys.exit("the guide must hold exactly one '%s' manifest block" % name)
    return found[0]


with tempfile.TemporaryDirectory(prefix="mod-migration-") as tmp:
    tmp = pathlib.Path(tmp)
    # the legacy writer refuses to make a schema 1 package the product would refuse (SEG-144-T007: found while writing the guide)
    (tmp / "a.bin").write_bytes(bytes(65536))
    (tmp / "b.bin").write_bytes(b"\x01" + bytes(65535))
    for flag in ("--author", "--license"):
        p, _ = command(sys.executable, "-B", SEGAPATCH, "create", "--source", tmp / "a.bin", "--target", tmp / "b.bin", "--id", "x", "--name", "X", "--version", "1.0.0", "--out", tmp / "x.segapatch", flag, "x")
        check(p.returncode != 0 and "schema 1" in p.stderr and not (tmp / "x.segapatch").exists(), "%s on a data-only legacy package is refused by the writer (%s)" % (flag, p.stderr[-200:]))
    original = bytes(synthetic_rom(1))
    edited = bytearray(original)
    edited[0x1000] ^= 0x55
    edited[0x1001] ^= 0x11
    (tmp / "game.bin").write_bytes(original)
    (tmp / "edited.bin").write_bytes(edited)
    for kind in ("data", "native"):
        work = tmp / kind
        project = work / "project"
        (project / "bps").mkdir(parents=True)
        old = work / "old.segapatch"
        extra = [] if kind == "data" else ["--native-source", ROOT / "docs/product/sdk-sample/provider.c", "--native-caps", "frame.work_ram,frame.vdp,scenery.words,overlay.rgba",
                                           "--author", "segarecomp examples", "--license", "CC0-1.0"]
        p, _ = command(sys.executable, "-B", SEGAPATCH, "create", "--source", tmp / "game.bin", "--target", tmp / "edited.bin", "--id", "migrate-sample", "--name", "Migration sample",
                       "--version", "1.0.0", "--out", old, *extra)
        check(p.returncode == 0, "%s: the legacy package is written (%s)" % (kind, p.stderr[-300:]))
        # step 1: the parts of the old package
        p, info = command(CLI, "patch", "inspect", old)
        check(p.returncode == 0 and info and info.get("schema_version") == (1 if kind == "data" else 2) and info.get("has_native") is (kind == "native"), "%s: inspect reads the old package (%s%s)" % (kind, p.stdout[-300:], p.stderr[-300:]))
        with zipfile.ZipFile(old) as archive:
            (project / "bps/game.bps").write_bytes(archive.read("game.bps"))
        # step 2: the guide's manifest, placeholders filled from the old package
        manifest = template("data")
        for placeholder, value in (("<id>", info["id"]), ("<new version>", "2.0.0"), ("<name>", info["name"]), ("<license>", "CC0-1.0"), ("<author>", "segarecomp examples"),
                                   ("<source_sha256>", info["source_sha256"]), ("<target_sha256>", info["target_sha256"])):
            manifest = manifest.replace(placeholder, value)
        if kind == "native":
            manifest += "\n" + template("native")
            (project / "src").mkdir()
            shutil.copy(ROOT / "docs/product/sdk-sample/abi2/src/provider.c", project / "src/provider.c")
        check(not re.search(r"<[a-z_ ]+>", manifest), "%s: the filled manifest has no placeholder left" % kind)
        (project / "mod.toml").write_bytes(manifest.encode("ascii"))
        # step 3: check, build, install, compare
        p, doc = command(CLI, "mod", "check", project)
        check(p.returncode == 0 and doc and doc["ok"] and doc["trust_class"] == ("data" if kind == "data" else "native"), "%s: mod check (%s)" % (kind, p.stdout[-400:]))
        new = work / "new.segapatch"
        toolchain = [] if kind == "data" else ["--cc", CC, "--sdk-dir", ROOT / "platforms"]
        p, built = command(CLI, "mod", "build", project, "--out", new, *toolchain)
        check(p.returncode == 0 and built and built["ok"] and new.is_file(), "%s: mod build (%s)" % (kind, p.stdout[-400:]))
        p, installed = command(CLI, "mod", "install", new, "--rom", tmp / "game.bin", "--library", work / "library")
        check(p.returncode == 0 and installed and installed.get("effective_image") == info["target_sha256"] == hashlib.sha256(edited).hexdigest(),
              "%s: the migrated package's effective image equals the legacy patched image (%s)" % (kind, p.stdout[-400:]))
        check(built is not None and built["package_identity"] != info["package_identity"], "%s: the migrated package is a different package with its own identity" % kind)
        p, applied = command(CLI, "patch", "apply", old, "--rom", tmp / "game.bin", "--out", work / "old-image.bin")
        check(p.returncode == 0 and (work / "old-image.bin").read_bytes() == bytes(edited), "%s: the old package still applies unchanged" % kind)

print("mod_migration_guide_test: %s" % ("ok" if not failures else "%d FAILED" % len(failures)))
sys.exit(1 if failures else 0)
