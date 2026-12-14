#!/usr/bin/env python3
"""SEG-148-T003 (ADR 0328): main-M68K guest patching of disc-resident code, and the precise rejection of every other code class.

Project-authored BIOS image and disc (tools/sega_cd_bios_loader_fixture.py, cases `main_patch` and `main_decoded`). `mod disc-build` builds the ORIGINAL disc itself, judges every write against
what that build proved, materializes the patched disc, builds it and judges again. The positive case patches one proven main-module instruction run (a declared extent edit) and injects a routine
into the module's free area; `mod disc-diff-run` must report the expected divergence. Each rejected class has a negative vector with its exact diagnostic.
usage: mod_disc_code_test.py <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

try:
    import resource
except ImportError:   # not on Windows
    resource = None

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import sega_cd_disc_oracle as oracle  # noqa: E402
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_overlay as overlay  # noqa: E402

FIXTURE = ROOT / "tools" / "sega_cd_bios_loader_fixture.py"
BUDGET = "3000000"
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def fixture(tmp, case):
    out = tmp / ("fx-" + case)
    truth = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", case, "--out", str(out)], check=True, capture_output=True, text=True).stdout)
    return out, truth


def cli(*args, timeout=1800):
    done = subprocess.run([SEGARECOMP, "mod", *map(str, args)], capture_output=True, text=True, timeout=timeout)
    try:
        return done.returncode, json.loads(done.stdout), done.stderr
    except json.JSONDecodeError:
        return done.returncode, {}, done.stdout + done.stderr


class Mod:
    """A mod project written from keyword parts; the disc identity and every original digest come from the independent oracle and the fixture bytes."""

    def __init__(self, tmp, fx):
        self.tmp, self.fx, self.n = tmp, fx, 0
        self.disc = oracle.read_disc(fx / "disc" / "disc.cue")
        self.track = (fx / "disc" / "track01.bin").read_bytes()
        self.bios_sha = sha((fx / "bios.bin").read_bytes())

    def project(self, edits=(), guest=None, symbols=(), cpu="m68k"):
        """edits: (offset, replacement bytes, {extra source fields})"""
        self.n += 1
        d = self.tmp / ("%s-mod-%d" % (self.fx.name, self.n))
        (d / "disc").mkdir(parents=True)
        text = '[mod]\nid = "disc-code"\nversion = "1.0.0"\nname = "disc code"\nlicense = "CC0-1.0"\n\n[target]\nplatform = "sega-cd"\ndisc_identity = "%s"\n\n' % self.disc["identity"]
        text += '[bios]\nrequirement = "digest"\nsha256s = ["%s"]\n' % self.bios_sha
        for i, (offset, value, fields) in enumerate(edits):
            (d / "disc" / ("e%d.bin" % i)).write_bytes(value)
            fields = dict(fields)
            original = fields.pop("original", self.track[offset:offset + len(value)])
            text += '\n[[source]]\nkind = "disc-extent-edit"\npath = "disc/e%d.bin"\ntarget = 0\nstart = %d\noriginal_sha256 = "%s"\n' % (i, offset, sha(original))
            for key, v in fields.items():
                text += "%s = %s\n" % (key, json.dumps(v))
        if guest is not None:
            (d / "code").mkdir()
            (d / "code" / "main.asm").write_text(guest, newline="\n")
            text += '\n[[source]]\nkind = "guest-asm"\npath = "code/main.asm"\ncpu = "%s"\n' % cpu
        for y in symbols:
            text += "\n[[symbol]]\n" + "".join("%s = %s\n" % (k, json.dumps(v)) for k, v in y.items())
        (d / "mod.toml").write_text(text, newline="\n")
        return d


def refused(result, klass, label, contains=None):
    code, doc, err = result
    ok = code == 1 and doc.get("ok") is False and doc.get("class") == klass and (contains is None or contains in doc.get("error", ""))
    check(ok, "%s -> %s (got %s %s %s)" % (label, klass, code, doc.get("class"), doc.get("error", err[-300:])))


def jsr(address):
    a = F.Asm(0)
    a.jsr(F.absl(address))
    return a.assemble()


def differential_inputs(tmp, fx, mods, build, p):
    """disc-diff-run compares only the inputs the build was made from, and only runs that ended in a comparable outcome."""
    good = tmp / "good"
    cue, bios = fx / "disc" / "disc.cue", fx / "bios.bin"

    def diff(build_dir=good, original=cue, image=bios, budget=BUDGET):
        return cli("disc-diff-run", build_dir, "--cue", original, "--bios", image, "--budget", budget, "--timeout", "120")

    def not_run(result, klass, label):
        for name in ("vanilla-report.json", "modded-report.json"):
            (good / name).unlink(missing_ok=True)
        refused(result(), klass, label)
        check(not (good / "vanilla-report.json").exists() and not (good / "modded-report.json").exists(), label + ": no program ran")

    # A CUE that does not exist, in a folder that holds the right BIN files: the folder is never enough.
    not_run(lambda: diff(original=fx / "disc" / "nope.cue"), "E_DISC_LOAD", "a nonexistent original CUE beside the correct BIN files")
    alt = tmp / "alt-disc"
    shutil.copytree(fx / "disc", alt)
    (alt / "other.cue").write_text((alt / "disc.cue").read_text().replace("    INDEX 01", "    PREGAP 00:02:00\n    INDEX 01"), newline="\n")
    not_run(lambda: diff(original=alt / "other.cue"), "E_DISC_IDENTITY", "another layout in the same folder as the right files")
    copy = overlay.materialize(good, cue, tmp / "patched-copy")
    not_run(lambda: diff(original=copy / "disc.cue"), "E_DISC_IDENTITY", "the patched disc given as the original")

    patched = good / "disc-overlay.bin"
    saved = patched.read_bytes()
    blob = bytearray(saved)
    blob[-40] ^= 1
    patched.write_bytes(bytes(blob))
    not_run(diff, "E_DISC_IDENTITY", "an overlay modified after the build")
    patched.unlink()
    not_run(diff, "E_DISC_IDENTITY", "a missing overlay")
    patched.write_bytes(saved)

    other = tmp / "diff-bios.bin"
    rom = bytearray(bios.read_bytes())
    rom[-1] ^= 1
    other.write_bytes(bytes(rom))
    not_run(lambda: diff(image=other), "E_DISC_BIOS", "a BIOS the build was not made with")
    not_run(lambda: diff(image=tmp / "no-bios.bin"), "E_DISC_BIOS", "a missing BIOS")

    # A bounded run that exhausts its budget is a legitimate, comparable outcome.
    code, doc, err = diff(budget="100")
    check(code == 0 and doc.get("ok") is True and (doc.get("vanilla_result"), doc.get("modded_result")) == ("budget_exhausted", "budget_exhausted"),
          "a budget-bounded run stays comparable: %s %s" % (doc, err[-300:]))

    # An input refusal by the runtime: the Vanilla program put in the Patched program's place refuses the patched disc.
    program = good / "modded" / ("program" + (".exe" if os.name == "nt" else ""))
    saved = program.read_bytes()
    program.write_bytes((good / "vanilla" / program.name).read_bytes())
    refused(diff(), "E_DISC_RUN", "a program that refuses its disc", "status 20")
    if os.name != "nt":   # a failure AFTER a well-formed report was written, and a report whose result contradicts the exit status
        for status, result, label in ((1, "idle", "a failure after a report was written"), (20, "idle", "a refusal status beside a report"), (0, "disc_refused", "a refusal result with a success status"),
                                      (0, "budget_exhausted", "a result that contradicts the status")):
            program.write_text('#!/bin/sh\nfor a; do if [ "$prev" = "--report" ]; then echo \'{"result":"%s","stop":{"class":"none"}}\' > "$a"; fi; prev="$a"; done\nexit %d\n' % (result, status), newline="\n")
            refused(diff(), "E_DISC_RUN", label)
    program.write_bytes(saved)

    # A real typed stop of the Patched program (proven bytes redirected to code no disc extent provides) is not a successful comparison.
    stops = mods.project(edits=[(p["module_offset"] + p["sled_at"], jsr(0xFF8000), {"code_cpu": "main", "load_address": "0x%x" % (p["main_base"] + p["sled_at"])})])
    code, doc, err = build(stops, "stops")
    check(code == 0 and doc.get("ok") is True, "a patch that later leaves compiled code still builds (the build records its frontier): %s %s" % (doc, err[-300:]))
    refused(cli("disc-diff-run", tmp / "stops", "--cue", cue, "--bios", bios, "--budget", BUDGET, "--timeout", "120"), "E_DISC_RUN", "a Patched run that ends in a typed stop", "typed stop")


def no_retained_copy(build, fx, doc):
    """ADR 0363: a finished build folder holds no patched disc, no generated C and no file the size of a disc track; what play reads beside the user's disc is the overlay."""
    check(doc.get("disc_overlay") == "disc-overlay.bin" and doc.get("overlay_sha256") == sha((build / "disc-overlay.bin").read_bytes()), "the record names the overlay and its digest")
    check(not (build / "disc").exists() and not list(build.glob("*/src")) and not list(build.glob("*/pass")) and not list(build.glob("*/confirm")), "no patched disc and no build intermediates are kept")
    track = (fx / "disc" / "track01.bin").stat().st_size
    check(not [p for p in build.rglob("*") if p.is_file() and p.suffix in (".bin", ".iso", ".cue") and p.stat().st_size == track], "no file in the build folder is a copy of a track")
    files, ranges = overlay.read(build / "disc-overlay.bin")
    size = (build / "disc-overlay.bin").stat().st_size
    check(sum(len(r[2]) for r in ranges) == doc.get("bytes_written") and size == 16 + 72 * len(files) + 24 * len(ranges) + doc.get("bytes_written") + 32,
          "the overlay holds exactly the written bytes (%d bytes, %d ranges)" % (size, len(ranges)))


def overlay_runs(tmp, fx, build, copy):
    """The patched program over the user's disc plus the overlay is the patched program over a full patched copy; anything else is refused before the first guest instruction."""
    suffix = ".exe" if os.name == "nt" else ""
    program, vanilla = build / "modded" / ("program" + suffix), build / "vanilla" / ("program" + suffix)
    cue, bios = fx / "disc" / "disc.cue", fx / "bios.bin"
    good = build / "disc-overlay.bin"

    def run(exe, disc, *extra):
        report = tmp / "overlay-run.json"
        report.unlink(missing_ok=True)
        done = subprocess.run([str(exe), "--disc-dir", str(disc), "--bios", str(bios), "--instruction-budget", BUDGET, "--report", str(report), *map(str, extra)], capture_output=True, text=True, timeout=300)
        return done.returncode, report.read_text() if report.exists() else "", done.stdout

    over = run(program, cue.parent, "--disc-overlay", good)
    full = run(program, copy)
    check(over[0] == full[0] == 0 and over[1] == full[1] and over[1], "the run over the overlay equals the run over the materialized copy (%d %d)" % (over[0], full[0]))

    def refuses(exe, disc, extra, error, label):
        code, report, out = run(exe, disc, *extra)
        check(code == 20 and '"error":"%s"' % error in out and not report, "%s is refused: %s %s" % (label, code, out.strip()[:200]))

    refuses(program, cue.parent, (), "disc_identity_mismatch", "the original disc without the overlay")
    refuses(program, copy, ("--disc-overlay", good), "disc_identity_mismatch", "an already patched disc under the overlay")
    refuses(vanilla, cue.parent, ("--disc-overlay", good), "disc_overlay_mismatch", "the Vanilla program with the overlay")
    refuses(program, cue.parent, ("--disc-overlay", tmp / "no-overlay.bin"), "disc_overlay_invalid", "a missing overlay file")
    blob = good.read_bytes()
    for label, bad in (("a flipped data byte", blob[:-33] + bytes([blob[-33] ^ 1]) + blob[-32:]), ("a truncated overlay", blob[:-1]), ("an extended overlay", blob + b"\0"), ("an empty overlay", b"")):
        (tmp / "bad.bin").write_bytes(bad)
        refuses(program, cue.parent, ("--disc-overlay", tmp / "bad.bin"), "disc_overlay_invalid", label)
    body = blob[:-33] + bytes([blob[-33] ^ 1])   # a consistent overlay of other bytes: its own digest is right, the disc it makes is not the program's
    (tmp / "bad.bin").write_bytes(body + hashlib.sha256(body).digest())
    refuses(program, cue.parent, ("--disc-overlay", tmp / "bad.bin"), "disc_overlay_mismatch", "another overlay with a consistent digest")
    changed = tmp / "changed-original"
    shutil.copytree(cue.parent, changed, dirs_exist_ok=True)
    data = bytearray((changed / "track01.bin").read_bytes())
    data[-1] ^= 1
    (changed / "track01.bin").write_bytes(bytes(data))
    refuses(program, changed, ("--disc-overlay", good), "disc_identity_mismatch", "a changed original disc")


def word(report, address):
    at = 2 * (address - 0xFFC000)
    return int(report["result_block"][at:at + 4], 16)


def file_first_patch(tmp, cache):
    """SEG-148-T015 (ADR 0361): a declared main patch of a NAMED ISO9660 file whose code no disc extent proves, because the build serves it from a file-first image."""
    fx, truth = fixture(tmp, "main_file")
    p = truth["patch"]
    module, base, mark = p["module_offset"], p["main_base"], p["main_mark"]
    mods = Mod(tmp, fx)
    disc_args = ["--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", cache]
    named = {"iso_file": "/STAGE.BIN;1", "code_cpu": "main", "load_address": "0x%x" % (base + 2), "original": mods.track[module + 2:module + 4]}
    project = mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), named)])

    # the build pass of this command never reaches the module (its budget ends first): without file-first nothing proves the file's bytes, refused exactly as before
    short = [a if a != BUDGET else "2000" for a in disc_args]
    refused(cli("disc-build", project, "--out", tmp / "ff-off", *short, "--file-first", "off"), "unsupported_code_class:not_disc_proven", "a named file the build never reaches, with --file-first off")
    code, doc, err = cli("disc-build", project, "--out", tmp / "ff-default", *short)   # ADR 0363: File-first is the default where the disc's files can be listed
    check(code == 0 and doc.get("file_first") == "structural" and doc.get("file_first_patched") == 1, "without any --file-first option the build is File-first: %s %s" % (doc, err[-600:]))
    code, doc, err = cli("disc-build", project, "--out", tmp / "ff-unreached", *short, "--file-first", "structural")
    check(code == 0 and doc.get("ok") is True and doc.get("file_first_patched") == 1, "the same file is eligible as a file-first image although no pass ever executed it: %s %s" % (doc, err[-800:]))

    code, doc, err = cli("disc-build", project, "--out", tmp / "ff", *disc_args, "--file-first", "structural")
    check(code == 0 and doc.get("ok") is True and doc.get("code_patched") is True and doc.get("file_first_patched") == 1, "the patch of a file-first stage file builds: %s %s" % (doc, err[-800:]))
    if not doc.get("ok"):
        return
    before = json.loads((tmp / "ff" / "vanilla" / "status.json").read_text())
    after = json.loads((tmp / "ff" / "modded" / "status.json").read_text())
    check(not [e for e in before["disc_sources"]["extents"] if e["cpu"] == "main"] and not [e for e in after["disc_sources"]["extents"] if e["cpu"] == "main"],
          "no disc extent proves the main module: it is served by the file-first image only")
    patched_disc = (overlay.materialize(tmp / "ff", fx / "disc" / "disc.cue", tmp / "ff-copy") / "track01.bin").read_bytes()
    check([(f["offset"], f["length"], f["sha256"]) for f in before["disc_sources"]["files"]] == [(module, 4096, sha(mods.track[module:module + 4096]))]
          and [(f["offset"], f["length"], f["sha256"]) for f in after["disc_sources"]["files"]] == [(module, 4096, sha(patched_disc[module:module + 4096]))]
          and after["disc_sources"]["files"][0]["compiled"] > 0, "each build states the file it compiled, with the digest of the bytes on its own disc")
    code, diff, err = cli("disc-diff-run", tmp / "ff", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--budget", BUDGET, "--timeout", "120")
    check(code == 0 and diff.get("identical") is False and (diff.get("vanilla_result"), diff.get("modded_result")) == ("idle", "idle"), "both programs run to the end and differ: %s %s" % (diff, err[-300:]))
    old = json.loads((tmp / "ff" / "vanilla-report.json").read_text())
    new = json.loads((tmp / "ff" / "modded-report.json").read_text())
    check((word(old, mark), word(new, mark)) == (0xA001, 0xB007) and new["dynamic"]["binds_main"] == 1 and new["dynamic"]["binds_sub"] == 0 and new["dynamic"]["bindings"][0]["base"] == base,
          "the patched instruction runs at run time, from the image bound by the main processor at the declared base")

    # the Vanilla identity is the one of a plain file-first build: asking about files changes no program
    plain = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(fx / "disc" / "disc.cue"), "--bios", str(fx / "bios.bin"), "--output", str(tmp / "ff-plain"), "--runtime-dir", str(ROOT),
                            "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", str(cache), "--file-first", "structural"], capture_output=True, text=True, timeout=1800)
    identity = json.loads((tmp / "ff-plain" / "status.json").read_text()).get("program_identity") if plain.returncode == 0 else None
    check(identity is not None and identity == before["program_identity"] != after["program_identity"], "Vanilla identity unchanged; the Patched program has its own")

    # a wrong declared address never runs stale or unchecked code: the patched image is refused elsewhere, and the build is not accepted as proven
    wrong = mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), dict(named, load_address="0x%x" % (base + 0x1002)))])
    result = cli("disc-build", wrong, "--out", tmp / "ff-wrong", *disc_args, "--file-first", "structural")
    refused(result, "unsupported_code_class:not_disc_proven", "a file patch declared at an address the program does not load it to")
    check(not (tmp / "ff-wrong" / "modded").exists() and not (tmp / "ff-wrong" / "disc").exists(), "no patched disc or program is kept")

    # the refusals of the other classes are unchanged for a named file, and a file the disc does not have is refused
    refused(cli("disc-build", mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), dict(named, load_address="0x%x" % (base + 3)))]), "--out", tmp / "ff-odd", *disc_args, "--file-first", "structural"),
            "unsupported_code_class:not_disc_proven", "an odd base")
    refused(cli("disc-build", mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), dict(named, iso_file="/NOPE.BIN;1"))]), "--out", tmp / "ff-nofile", *disc_args, "--file-first", "structural"),
            "E_DISC_ISO_FILE", "a file the disc does not have")


def file_first_large_file(tmp, cache):
    """A named file larger than any file-first image (512 KiB): --file-first neither compiles nor asks about it, and a patch a disc extent proves builds as without the option."""
    fx, truth = fixture(tmp, "main_bigfile")
    p = truth["patch"]
    module, base = p["module_offset"], p["main_base"]
    mods = Mod(tmp, fx)
    disc_args = ["--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", cache]
    named = {"iso_file": "/STAGE.BIN;1", "code_cpu": "main", "load_address": "0x%x" % (base + 2), "original": mods.track[module + 2:module + 4]}
    project = mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), named)])
    for name, extra in (("big-plain", []), ("big-ff", ["--file-first", "structural"])):
        code, doc, err = cli("disc-build", project, "--out", tmp / name, *disc_args, *extra)
        check(code == 0 and doc.get("ok") is True and doc.get("file_first_patched") == 0, "an extent-proven patch of a 576 KiB named file builds (%s): %s %s" % (name, doc, err[-600:]))


def file_first_twin_file(tmp, cache):
    """ADR 0361: the original disc's witness is by length and digest, so a file whose bytes another file also has is eligible; its patched bytes are its own image. The budget ends before the module runs, so
    no disc extent proves it and this route decides."""
    fx, truth = fixture(tmp, "main_twin")
    p = truth["patch"]
    module, base, mark = p["module_offset"], p["main_base"], p["main_mark"]
    mods = Mod(tmp, fx)
    named = {"iso_file": "/STAGE.BIN;1", "code_cpu": "main", "load_address": "0x%x" % (base + 2), "original": mods.track[module + 2:module + 4]}
    code, doc, err = cli("disc-build", mods.project(edits=[(2, (0xB007).to_bytes(2, "big"), named)]), "--out", tmp / "twin", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin",
                         "--runtime-dir", ROOT, "--cc", CC, "--budget", "2000", "--jobs", "4", "--cache-dir", cache, "--file-first", "structural")
    check(code == 0 and doc.get("ok") is True and doc.get("file_first_patched") == 1, "a patched file with an identical twin is eligible through the twin's image: %s %s" % (doc, err[-600:]))


def file_first_named_limit(tmp):
    """One build takes up to 256 files by name (a disc with a program per stage names over seventy). The arguments are read before the disc: 2 = usage."""
    def emit(count):
        args = [a for i in range(count) for a in ("--file-first-witness", "%d:16" % (i * 2048))]
        return subprocess.run([SEGARECOMP, "sega-cd", "emit", "--cue", str(tmp / "no.cue"), "--bios", str(tmp / "no.bin"), "--out", str(tmp / "none.c"), "--file-first", "structural", *args], capture_output=True, text=True, timeout=120)
    for count, usage in ((73, False), (256, False), (257, True)):
        done = emit(count)
        check((done.returncode == 2) == usage and done.returncode != 0, "%d named files: %s: rc %d %s" % (count, "usage" if usage else "accepted by the argument reader", done.returncode, done.stderr[-300:]))


def disc_with_files(fx, out, files):
    """A copy of the fixture disc whose ISO9660 root (rewritten past the end of the track) also names `files` = {name: (lba or None, bytes)}; None = append. Returns (cue, {name: (offset, length)})."""
    shutil.copytree(fx / "disc", out)
    track = bytearray((out / "track01.bin").read_bytes())
    pvd = 16 * 2048
    old_root = int.from_bytes(track[pvd + 158:pvd + 162], "little")
    records, at = {}, old_root * 2048
    while track[at]:
        n = track[at + 32]
        name = bytes(track[at + 33:at + 33 + n])
        if name not in (b"\x00", b"\x01"):
            records[name.decode()] = (int.from_bytes(track[at + 2:at + 6], "little"), int.from_bytes(track[at + 10:at + 14], "little"))
        at += track[at]
    for name, (lba, data) in files.items():
        if lba is None:
            lba = len(track) // 2048
            track += bytes(-(-len(data) // 2048) * 2048)
        track[lba * 2048:lba * 2048 + len(data)] = data
        records[name] = (lba, len(data))
    root = len(track) // 2048
    sectors = [bytearray()]
    for name, lba, size in [(b"\x00", root, 0), (b"\x01", root, 0)] + [(n.encode(), *records[n]) for n in sorted(records)]:
        rec = F.iso_record(name, lba, size, directory=name in (b"\x00", b"\x01"))
        if len(sectors[-1]) + len(rec) > 2048:
            sectors.append(bytearray())
        sectors[-1] += rec
    size = 2048 * len(sectors)
    for dot in (0, sectors[0][0]):   # "." and ".." state the root's length
        sectors[0][dot + 10:dot + 18] = F.iso_both32(size)
    for sector in sectors:
        track += bytes(sector).ljust(2048, b"\x00")
    track[pvd + 80:pvd + 88] = F.iso_both32(len(track) // 2048)
    track[pvd + 156:pvd + 190] = F.iso_record(b"\x00", root, size, directory=True)
    (out / "track01.bin").write_bytes(bytes(track))
    return out / "disc.cue", {n: (lba * 2048, length) for n, (lba, length) in records.items()}


def emit_file_first(tmp, cue, bios, extra):
    done = subprocess.run([SEGARECOMP, "sega-cd", "emit", "--cue", str(cue), "--bios", str(bios), "--out", str(tmp / "emit.c"), "--file-first", "structural", "--partition-window", "65536", *extra], capture_output=True, text=True, timeout=1800)
    try:
        return done.returncode, json.loads(done.stdout)
    except json.JSONDecodeError:
        return done.returncode, {"error": done.stdout[-300:] + done.stderr[-300:]}


def file_first_levels(tmp, cache):
    """ADR 0361: "the file compiled" is what a build proves. It does not prove that the patched instruction has a body (the run stops, typed), nor that the patched bytes are ever executed (a patch of
    data that happens to compile builds and changes nothing)."""
    fx, truth = fixture(tmp, "main_file")
    p = truth["patch"]
    module, base = p["module_offset"], p["main_base"]
    mods = Mod(tmp, fx)
    disc_args = ["--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", cache, "--file-first", "structural"]
    for name, at, value, label in (("illegal", p["sled_at"], b"\x4a\xfc", "a patch that leaves the flow with no body"), ("data", p["free_at"], b"\x4e\x75", "a patch of bytes the program never executes")):
        fields = {"iso_file": "/STAGE.BIN;1", "code_cpu": "main", "load_address": "0x%x" % (base + at), "original": mods.track[module + at:module + at + 2]}
        # the flow with no body: the build's pass ends before the module runs (one that reaches it proves the bytes by a disc extent instead, and the two builds then disagree: refused)
        args = [a if a != BUDGET else "2000" for a in disc_args] if name == "illegal" else disc_args
        code, doc, err = cli("disc-build", mods.project(edits=[(at, value, fields)]), "--out", tmp / ("levels-" + name), *args)
        check(code == 0 and doc.get("ok") is True and doc.get("file_first_patched") == 1, "%s is admitted by the file's compilation alone: %s %s" % (label, doc, err[-600:]))
        result = cli("disc-diff-run", tmp / ("levels-" + name), "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--budget", BUDGET, "--timeout", "120")
        if name == "illegal":
            refused(result, "E_DISC_RUN", "the run of " + label, "typed stop")
        else:   # only the memory that holds the changed bytes differs
            old, new = (json.loads((tmp / ("levels-" + name) / (v + "-report.json")).read_text()) for v in ("vanilla", "modded"))
            check(result[0] == 0 and old["result_block"] == new["result_block"] and new["dynamic"]["binds_main"] == 1, "the run of %s computes what the Vanilla run computes: %s" % (label, result[1]))


def file_first_identical_files(tmp):
    """Two files with the same bytes at different extents share one image; the binding restriction is placed by the position of the patched file."""
    fx, truth = fixture(tmp, "main_twin")
    module = truth["patch"]["module_offset"]
    cue, bios, base = fx / "disc" / "disc.cue", fx / "bios.bin", truth["patch"]["main_base"]
    track = (fx / "disc" / "track01.bin").read_bytes()
    twin, stage = 30 * 2048, module
    size = 4096
    check(track[twin:twin + size] == track[stage:stage + size] and twin < stage, "the fixture's two files are identical, the copy first")
    code, doc = emit_file_first(tmp, cue, bios, ["--file-first-witness", "%d:%d" % (twin, size), "--file-first-witness", "%d:%d" % (stage, size)])
    w = doc.get("file_first", {}).get("witness", [])
    check(code == 0 and doc["file_first"]["duplicate_files"] == 1 and [(f["offset"], f["sha256"]) for f in w] == [(twin, sha(track[twin:twin + size])), (stage, sha(track[stage:stage + size]))],
          "each extent is reported with its own identity, one compiled image: %s %s" % (code, doc.get("error", w)))
    code, doc = emit_file_first(tmp, cue, bios, ["--file-first-bind", "%d:%d:%d" % (twin, size, base)])
    check(code == 0, "the first of two identical files can be bound (the restriction then covers the other's bytes too): %s %s" % (code, doc.get("error", "")))
    code, doc = emit_file_first(tmp, cue, bios, ["--file-first-bind", "%d:%d:%d" % (stage, size, base)])
    check(code != 0 and doc.get("error") == "patched_file_not_compiled", "a file whose bytes an earlier file also holds cannot be bound at its own position: refused, never bound to the wrong one: %s %s" % (code, doc))


def file_first_many_files(tmp):
    """A disc with a program per stage: 256 named files (past the former 64) are compiled and reported one by one; more are refused by the argument reader (file_first_named_limit)."""
    fx, truth = fixture(tmp, "main_file")
    stage = truth["patch"]["module_offset"]
    programs = {}
    for i in range(255):
        a = F.Asm(0x200000)
        a.move("w", F.imm(0x1000 + i), F.absl(0xFFC000))
        a.rts()
        programs["P%03d.BIN;1" % i] = (None, a.assemble().ljust(2048, b"\x00"))
    cue, where = disc_with_files(fx, tmp / "many", programs)
    track = (tmp / "many" / "track01.bin").read_bytes()
    spans = [where[n] for n in sorted(where)]
    check(len(spans) == 256 and (stage, 4096) in spans, "256 files on the disc")
    args = [a for o, n in spans for a in ("--file-first-witness", "%d:%d" % (o, n))]
    started = time.monotonic()
    code, doc = emit_file_first(tmp, cue, fx / "bios.bin", args)
    seconds = time.monotonic() - started
    w = doc.get("file_first", {}).get("witness", [])
    check(code == 0 and [(f["offset"], f["length"], f["sha256"]) for f in w] == [(o, n, sha(track[o:o + n])) for o, n in spans] and all(f["compiled"] > 0 for f in w),
          "256 named files compile, each reported with its identity: %s %s" % (code, doc.get("error", len(w))))
    peak = "not measured on this host"
    if resource is not None:
        peak = "%d MiB peak of any child so far" % (resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss // (1024 * 1024 if sys.platform == "darwin" else 1024))
    print("note  emit of 256 named files: %.1f s, %s, %d bytes of C" % (seconds, peak, doc.get("c_bytes", 0)))


def main():
    with tempfile.TemporaryDirectory(prefix="scd-modcode-") as tmp:
        tmp = pathlib.Path(tmp)
        cache = tmp / "objects"
        fx, truth = fixture(tmp, "main_patch")
        p = truth["patch"]
        module, base, mark = p["module_offset"], p["main_base"], p["main_mark"]
        sled, free = p["sled_at"], p["free_at"]
        mods = Mod(tmp, fx)
        original_files = {f.name: f.read_bytes() for f in (fx / "disc").iterdir()}
        disc_args = ["--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", cache]

        def build(project, name):
            return cli("disc-build", project, "--out", tmp / name, *disc_args)

        main_edit = {"code_cpu": "main", "load_address": "0x%x" % (base + sled)}
        guest = ("free * 0x%x 0x%x 0x00\norg * 0x%x at 0x%x\n  move.w #0xc0de,0x%x\n  rts\n"
                 % (module + free, p["free_len"], module + free, base + free, mark + 2))
        call = jsr(base + free)
        edits = [(module + sled, call, main_edit), (module + 2, (0xB007).to_bytes(2, "big"), {"code_cpu": "main", "load_address": "0x%x" % (base + 2)})]

        # ---- declaration and source-level rejections (no build) ----
        z80 = mods.project(edits=[(module + sled, call, {"code_cpu": "z80", "load_address": "0xa00000"})])
        refused(cli("check", z80), "unsupported_code_class:z80", "an extent edit declared as Z80 code")
        refused(cli("check", mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x100\n  ret\n" % (module + free, module + free), cpu="z80")), "unsupported_code_class:z80", "Z80 guest code")
        refused(cli("check", mods.project(edits=[(module + sled, call, {"code_cpu": "main", "load_address": "0xa00010"})])), "unsupported_code_class:z80", "a main patch placed in the Z80 area")
        refused(cli("check", mods.project(edits=[(module + sled, call, {"code_cpu": "sub", "load_address": "0x%x" % (base + sled)})])), "unsupported_code_class:sub_m68k", "an extent edit declared as sub-CPU code")
        sub_symbol = {"name": "sub_entry", "address": "0x%x" % p["sub_base"], "provenance": "verified", "cpu": "sub", "module": "boot"}
        refused(cli("check", mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x%x\n  jsr @sub_entry\n  rts\n" % (module + free, module + free, base + free), symbols=[sub_symbol])),
                "unsupported_code_class:sub_m68k", "injected main code naming a sub-CPU symbol")
        refused(cli("check", mods.project(edits=[(module + sled, call, dict(main_edit, length=len(call) + 2))])), "unsupported_code_class:layout_changing", "a code patch whose replacement changes the size")
        refused(cli("check", mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x\n  rts\n" % (module + free, module + free))), "E_GUEST_ADDRESS", "Sega CD code without an execution address")

        # ---- image-level rejections (before any build) ----
        refused(build(mods.project(edits=[(len(mods.track) - 2, b"\x4e\x71\x4e\x71", dict(main_edit, original=b""))]), "o-grow"), "unsupported_code_class:layout_changing", "a code patch that would grow the file")
        refused(build(mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x%x\n  rts\n" % (len(mods.track) - 16, len(mods.track) - 16, base)), "o-growfree"),
                "unsupported_code_class:layout_changing", "injection past the end of track 1")
        refused(build(mods.project(guest=guest.replace(" 0x00\n", " 0xff\n", 1)), "o-notfree"), "E_GUEST_RANGE_NOT_FREE", "a free range whose original bytes are not the fill")
        refused(build(mods.project(edits=[(module + free, b"\x00\x01", {})], guest=guest), "o-collide"), "E_GUEST_COLLISION", "a data edit inside the injection's free range")
        refused(build(mods.project(edits=[(module + sled, call, dict(main_edit, original=b"\0" * len(call)))]), "o-mismatch"), "E_DISC_ORIGINAL_MISMATCH", "an expected-value mismatch")
        check(not any((tmp / n).exists() for n in ("o-grow", "o-growfree", "o-notfree", "o-collide", "o-mismatch")), "a refused plan creates no build folder at all")
        refused(cli("apply", mods.project(edits=edits), "--cue", fx / "disc" / "disc.cue", "--out", tmp / "o-apply"), "E_DISC_CODE_EVIDENCE", "`mod apply` refuses a code patch")

        # ---- the supported patch: the Vanilla build proves the bytes, the Patched build changes behavior ----
        good = mods.project(edits=edits, guest=guest)
        code, doc, err = build(good, "good")
        check(code == 0 and doc.get("ok") is True and doc.get("code_patched") is True and doc.get("blocks_injected") == 1 and doc.get("edits_applied") == 2,
              "a proven main-code patch with bounded injection builds: %s %s" % (doc, err[-500:]))
        if not doc.get("ok"):
            return finish()
        built = tmp / "good"
        copy = overlay.materialize(built, fx / "disc" / "disc.cue", tmp / "good-copy")
        check(doc["original_disc_identity"] == mods.disc["identity"] and doc["effective_disc_identity"] == oracle.read_disc(copy / "disc.cue")["identity"] != mods.disc["identity"],
              "the patched disc has its own identity (independent oracle)")
        no_retained_copy(built, fx, doc)
        # ADR 0363: this disc has no ISO9660 volume, so the default is built without file-first and both the record and `sega-cd build --file-first auto` say so; an explicit structural is still refused (below)
        check(doc.get("file_first") == "unavailable" and json.loads((built / "modded" / "status.json").read_text()).get("file_first") is None, "a disc without a listable file system: File-first is recorded as unavailable")
        auto = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(fx / "disc" / "disc.cue"), "--bios", str(fx / "bios.bin"), "--output", str(tmp / "auto"), "--runtime-dir", str(ROOT), "--cc", CC,
                               "--budget", BUDGET, "--jobs", "4", "--cache-dir", str(cache), "--file-first", "auto"], capture_output=True, text=True, timeout=1800)
        status = json.loads((tmp / "auto" / "status.json").read_text())
        check(auto.returncode == 0 and status.get("file_first") is None and status.get("file_first_unavailable") == "iso9660" and "@note file_first_unavailable iso9660" in auto.stdout,
              "`--file-first auto` builds such a disc without file-first and says why: %s" % auto.stdout[-300:])
        overlay_runs(tmp, fx, built, copy)
        vanilla_status = json.loads((tmp / "good" / "vanilla" / "status.json").read_text())
        modded_status = json.loads((tmp / "good" / "modded" / "status.json").read_text())
        check(vanilla_status["program_identity"] != modded_status["program_identity"], "the Patched program has its own identity")
        proven = [e for e in vanilla_status["disc_sources"]["extents"] if e["cpu"] == "main"]
        check([(e["offset"], e["base"], e["length"]) for e in proven] == [(module, base, 4096)], "the evidence is exactly the main module's disc extent: %s" % proven)
        described = json.loads(subprocess.run([str(tmp / "good" / "modded" / ("program" + (".exe" if os.name == "nt" else ""))), "--describe"], capture_output=True, text=True, timeout=60).stdout)
        check(described["disc_identity"] == doc["effective_disc_identity"], "the Patched program embeds the effective disc identity")

        code, diff, err = cli("disc-diff-run", tmp / "good", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--budget", BUDGET, "--timeout", "120")
        check(code == 0 and diff.get("ok") is True and diff.get("identical") is False, "the differential run reports a divergence: %s %s" % (diff, err[-300:]))
        fields = {d["field"]: d for d in diff.get("differences", [])}
        report = json.loads((tmp / "good" / "modded-report.json").read_text())
        before = json.loads((tmp / "good" / "vanilla-report.json").read_text())

        def word(r, address):
            at = 2 * (address - 0xFFC000)
            return int(r["result_block"][at:at + 4], 16)

        check(report["result"] == before["result"] == "idle" and (diff.get("vanilla_result"), diff.get("modded_result")) == ("idle", "idle"), "both programs run to the end")
        check((word(before, mark), word(before, mark + 2), word(before, mark + 4)) == (0xA001, 0, p["data_word"]), "Vanilla: the original marker, no injected word, the original data word")
        check((word(report, mark), word(report, mark + 2), word(report, mark + 4)) == (0xB007, 0xC0DE, p["data_word"]),
              "Patched: the edited immediate and the injected routine's word (the generated-native program runs both patches)")
        check("result_block" in fields and "disc_identity" not in fields and "program_identity" not in fields, "the divergence names the result block, never the identities: %s" % sorted(fields))
        check({f.name: f.read_bytes() for f in (fx / "disc").iterdir()} == original_files, "the original disc is never written")

        differential_inputs(tmp, fx, mods, build, p)

        # A data edit beside the patch: visible in the run, allowed because the build proved no code there.
        data = mods.project(edits=[(p["data_offset"], (0x5678).to_bytes(2, "big"), {})])
        code, doc, err = build(data, "data")
        check(code == 0 and doc.get("code_patched") is False, "a data edit outside every proven code extent builds: %s %s" % (doc, err[-300:]))
        if doc.get("ok"):
            code, diff, _ = cli("disc-diff-run", tmp / "data", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--budget", BUDGET, "--timeout", "120")
            report = json.loads((tmp / "data" / "modded-report.json").read_text())
            check(code == 0 and diff.get("identical") is False and word(report, mark + 4) == 0x5678, "its run reads the new data word")
        refused(build(data, "data"), "E_DISC_OUTPUT", "an existing build folder is not reused")

        # ---- evidence rejections ----
        def evidence_refused(project, name, klass, label):
            refused(build(project, name), klass, label)
            check((tmp / name / "vanilla" / "status.json").exists() and not (tmp / name / "disc").exists() and not (tmp / name / "modded").exists() and not (tmp / name / "disc-mod.json").exists(),
                  label + ": refused from the Vanilla evidence; no patched disc or program exists")

        sub_at = p["sub_offset"] + 8
        evidence_refused(mods.project(edits=[(sub_at, b"\x4e\x71", {"code_cpu": "main", "load_address": "0x%x" % (p["sub_base"] + 8)})]), "o-sub", "unsupported_code_class:sub_m68k",
                         "sub-CPU module bytes declared as main code")
        evidence_refused(mods.project(edits=[(sub_at, b"\x4e\x71", {})]), "o-subdata", "unsupported_code_class:sub_m68k", "sub-CPU module bytes written as `data`")
        evidence_refused(mods.project(edits=[(module + sled, b"\x4e\x71", {})]), "o-undeclared", "unsupported_code_class:undeclared_code", "proven main code written as `data`")
        evidence_refused(mods.project(edits=[(p["data_offset"] + 2, b"\x4e\x71", {"code_cpu": "main", "load_address": "0x%x" % (base + 0x4002)})]), "o-unproven",
                         "unsupported_code_class:not_disc_proven", "disc bytes no build proved to be code")
        evidence_refused(mods.project(edits=[(module + sled, b"\x4e\x71", {"code_cpu": "main", "load_address": "0x%x" % (base + sled + 2)})]), "o-placement",
                         "unsupported_code_class:not_disc_proven", "proven bytes at an address the build did not prove")
        evidence_refused(mods.project(edits=[(module + sled, b"\x4e\x71", {"code_cpu": "main", "load_address": "0xff8000"})]), "o-ramonly", "unsupported_code_class:not_disc_proven",
                         "a RAM address no disc extent reaches")
        # An injected @symbol whose module context the evidence does not support.
        wrong_module = {"name": "entry", "address": "0x%x" % base, "provenance": "verified", "cpu": "main", "module": "boot"}
        evidence_refused(mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x%x\n  jsr @entry\n  rts\n" % (module + free, module + free, base + free), symbols=[wrong_module]), "o-module",
                         "unsupported_code_class:unrecognized_module", "a symbol whose module context the build does not prove")
        evidence_refused(mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x%x\n  jsr @entry\n  rts\n" % (module + free, module + free, base + free),
                                      symbols=[dict(wrong_module, module="/NOPE.BIN;1")]), "o-module2", "unsupported_code_class:unrecognized_module", "a symbol naming a module the disc does not have")

        # The module rule reads what the ASSEMBLER resolved: whitespace the assembler drops (`@ entry`) cannot hide a symbol from it.
        for i, operand in enumerate(("@ entry", "@\tentry", "@en try")):
            evidence_refused(mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x%x\n  jsr %s\n  rts\n" % (module + free, module + free, base + free, operand),
                                          symbols=[dict(wrong_module, module="/NOPE.BIN;1"), dict(wrong_module, name="en")]), "o-space%d" % i,
                             "unsupported_code_class:unrecognized_module", "the symbol written as %r" % operand)

        # Nothing is ever created in the original disc's folder, by the output folder or the object cache.
        listing = sorted(p.name for p in (fx / "disc").iterdir())
        refused(cli("disc-build", good, "--out", fx / "disc" / "sub" / "deeper", *disc_args), "E_DISC_OUTPUT", "a nested output inside the original disc's folder")
        refused(cli("disc-build", good, "--out", tmp / "o-cache", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET,
                    "--cache-dir", fx / "disc" / "cachehere"), "E_DISC_OUTPUT", "an object cache inside the original disc's folder")
        check(sorted(p.name for p in (fx / "disc").iterdir()) == listing and not (tmp / "o-cache").exists(), "neither refusal creates anything")
        # A spelling that passes THROUGH the originals' folder (`<originals>/new/../../x`) resolves outside it: the build uses the resolved form, so `new` is never created.
        through = str(fx / "disc") + "/new/../../through-out"
        code, doc, err = cli("disc-build", good, "--out", through, "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4",
                             "--cache-dir", str(fx / "disc") + "/new2/../../../objects")
        check(code == 0 and (fx / "through-out" / "disc-mod.json").exists() and sorted(p.name for p in (fx / "disc").iterdir()) == listing,
              "a path through the originals' folder builds at its resolved place and creates nothing in that folder: %s %s" % (doc, err[-300:]))

        # No option that turns a proof source off, and no test-only control, is forwarded to the build.
        for option in ("--static-boot", "--static-discovery", "--boot-fixture-profiles", "--pass-set", "--viewer-host-source"):
            code, _, _ = cli("disc-build", good, "--out", tmp / "o-option", *disc_args, option, "0")
            check(code == 2 and not (tmp / "o-option").exists(), "`%s` is not accepted" % option)

        # SEG-148-T015: the file-first options of `sega-cd build` (a disc whose code the game loads from files) are forwarded to the builds (the same option list feeds the build of the original
        # and of the patched disc). An option this command did not accept is its own usage error (exit 2) before any build; a forwarded one is judged by the build of the original: this fixture
        # disc has no ISO9660 file system, so file-first compilation fails there and names its stage; a limit the generator refuses stops the build before that stage.
        for n, (extra, limit_refused) in enumerate(((("--file-first-max-bytes", "65536", "--file-first-max-offsets", "4096"), False), (("--file-first-max-bytes", "1"), True),
                                                    (("--file-first-max-offsets", "x"), True))):
            out_dir = tmp / ("o-filefirst%d" % n)
            result = cli("disc-build", good, "--out", out_dir, *disc_args, "--file-first", "structural", *extra)
            refused(result, "E_DISC_BUILD", "`--file-first structural %s` is forwarded to the build of the original" % " ".join(extra))
            log = (out_dir / "vanilla.log").read_text(errors="replace") if (out_dir / "vanilla.log").exists() else ""
            check("@result failed stage=generate" in log and ('"stage":"file_first"' in log) != limit_refused,
                  "`%s` reached the generator (%s): %s" % (" ".join(extra), "refused limit" if limit_refused else "file-first ran", log[-300:]))

        # A required other mod is never silently absent.
        needy = mods.project(edits=[(p["data_offset"], (0x5678).to_bytes(2, "big"), {})])
        with open(needy / "mod.toml", "a") as f:
            f.write('\n[[dependency]]\nid = "other-mod"\n')
        refused(cli("disc-build", needy, "--out", tmp / "o-needy", *disc_args), "E_SET_MISSING_DEPENDENCY", "a disc mod with an unmet dependency")

        # The differential run executes only the two programs a build writes, whatever a folder's record says.
        record = (tmp / "good" / "disc-mod.json").read_text()
        for old, new in (('"vanilla/program"', '"/bin/true"'), ('"modded/program"', '"modded/../../program"'), ('"disc-overlay.bin"', '"../disc-overlay.bin"')):
            if old not in record:
                continue   # the Windows program names carry .exe
            forged = tmp / "forged"
            forged.mkdir(exist_ok=True)
            (forged / "disc-mod.json").write_text(record.replace(old, new))
            refused(cli("disc-diff-run", forged, "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--budget", BUDGET, "--timeout", "60"), "E_DISC_BUILD", "a forged record naming %s" % new)

        # ---- dynamic code: the bytes that run are made in RAM ----
        dfx, dtruth = fixture(tmp, "main_decoded")
        dp = dtruth["patch"]
        dmods = Mod(tmp, dfx)
        dynamic = dmods.project(edits=[(dp["module_offset"] + dp["decode_at"], b"\x4e\x71", {"code_cpu": "main", "load_address": "0x%x" % dp["produced_base"]})])
        refused(cli("disc-build", dynamic, "--out", tmp / "o-dynamic", "--cue", dfx / "disc" / "disc.cue", "--bios", dfx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET,
                    "--jobs", "4", "--cache-dir", cache), "unsupported_code_class:dynamic", "a patch of code that is decoded into RAM at run time")
        status = json.loads((tmp / "o-dynamic" / "vanilla" / "status.json").read_text())
        check(any(d["cpu"] == "main" and d["kind"] == "produced" and d["base"] == dp["produced_base"] for d in status["disc_sources"]["dynamic"]) and not (tmp / "o-dynamic" / "disc").exists(),
              "the Vanilla build reports the main-side produced image as non-disc code")

        # ---- the BIOS requirement and manual evidence ----
        other = tmp / "other-bios.bin"
        blob = bytearray((fx / "bios.bin").read_bytes())
        blob[-1] ^= 1
        other.write_bytes(bytes(blob))
        refused(cli("disc-build", good, "--out", tmp / "o-bios", "--cue", fx / "disc" / "disc.cue", "--bios", other, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET), "E_DISC_BIOS", "another BIOS")
        code, _, err = cli("disc-build", good, "--out", tmp / "o-emit", *disc_args, "--emit-arg", "--disc-image")
        check(code == 2 and not (tmp / "o-emit").exists(), "`--emit-arg` (hand-admitted extents are never evidence) is not accepted")
        code, _, _ = cli("disc-build", good, "--out", tmp / "o-nobudget", "--cue", fx / "disc" / "disc.cue", "--bios", fx / "bios.bin", "--runtime-dir", ROOT, "--cc", CC)
        check(code == 2, "an explicit instruction budget is required")
        refused(cli("session", good, "--rom", fx / "bios.bin"), "E_SOURCE_PLATFORM", "a cartridge command on a disc package")
        file_first_patch(tmp, cache)
        file_first_large_file(tmp, cache)
        file_first_twin_file(tmp, cache)
        file_first_named_limit(tmp)
        for sub in ("levels", "identical", "many"):
            (tmp / sub).mkdir()
        file_first_levels(tmp / "levels", cache)
        file_first_identical_files(tmp / "identical")
        file_first_many_files(tmp / "many")
    return finish()


def finish():
    print("%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
