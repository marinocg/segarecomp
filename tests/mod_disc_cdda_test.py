#!/usr/bin/env python3
"""SEG-145-T005/T006 (ADR 0330): CD-DA track replacement (`disc-track-replace`) on synthetic multi-track discs.

Discs: the project-authored CD-DA fixture (tools/sega_cd_cdda_fixture.py: three FILEs, a data track, an audio track behind a virtual PREGAP and an audio track with an in-file INDEX 00
pregap) and a single-BIN raw image of the same shape built here. Replacement samples are closed-form values written here. Checked against oracles that share no code with the product
(tests/sega_cd_disc_oracle.py for identity and layout, the fixture's and this file's sample functions for the audio):

  * package: a replacement is data-only, needs a license, is whole sectors carried inline, and changes the content digest with every field that decides which disc bytes are written;
  * disc: only the replaced track's program area differs, the identity changes, the layout does not, two runs are bit-identical; a wrong disc, a wrong original track, a changed length,
    a data track, a pregap start and the track's own samples are refused before any byte exists; every layout change of the patched disc is refused by `mod verify-disc`;
  * size: a replacement above 16 MiB, in a package above the 32 MiB cartridge archive cap, packs, re-reads and applies;
  * conversion: `mod convert-audio --format cdda` is the WAV's data chunk, byte for byte, for 44.1 kHz stereo whole sectors, and refuses everything else;
  * runtime: the generated-native Patched program plays the replacement through the unchanged CD-DA reader (a changed, deterministic CD-DA digest; every other sector identical) with the same
    run log (video frame, machine tick, LBA), ticks and machine report as the Vanilla program.
usage: mod_disc_cdda_test.py <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import sega_cd_cdda_fixture as fx  # noqa: E402
import sega_cd_disc_oracle as oracle  # noqa: E402
import sega_cd_overlay as overlay  # noqa: E402
import sega_cd_fixture_disc as F  # noqa: E402

SECTOR = 2352
BUILD_BUDGET, RUN_BUDGET, FRAMES = "60000000", "200000000", 400
BIOS_SHA = hashlib.sha256(b"synthetic-bios-requirement").hexdigest()
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def cli(*args, timeout=1800):
    done = subprocess.run([SEGARECOMP, "mod", *map(str, args)], capture_output=True, text=True, timeout=timeout)
    try:
        return done.returncode, json.loads(done.stdout)
    except json.JSONDecodeError:
        return done.returncode, {"error": done.stdout + done.stderr}


def refused(result, klass, label):
    code, doc = result
    check(code == 1 and doc.get("ok") is False and doc.get("class") == klass, "%s -> %s (got %s %s %s)" % (label, klass, code, doc.get("class"), doc.get("error", "")[:200]))


def digests(directory):
    return {p.name: sha(p.read_bytes()) for p in pathlib.Path(directory).iterdir()}


def new_sector(lba):
    """The mod-owned replacement: a closed form of its own (a left and a right ramp that never equal the fixture's samples as a sector)."""
    return b"".join(struct.pack("<hh", ((lba * 131 + f * 17) % 60000) - 30000, 30000 - ((lba * 53 + f * 29) % 60000)) for f in range(588))


def replacement_for(first_lba, sectors):
    return b"".join(new_sector(first_lba + i) for i in range(sectors))


class Projects:
    def __init__(self, tmp):
        self.tmp, self.n = tmp, 0

    def make(self, identity, sources, bios=BIOS_SHA, license_line='license = "CC0-1.0"\n', extra=""):
        """sources: (payload bytes, {source fields}); `original` bytes become `original_sha256`."""
        self.n += 1
        d = self.tmp / ("mod-%d" % self.n)
        (d / "audio").mkdir(parents=True)
        text = '[mod]\nid = "cd-music"\nversion = "1.0.0"\nname = "cd music"\n%s\n[target]\nplatform = "sega-cd"\ndisc_identity = "%s"\n\n[bios]\nrequirement = "digest"\nsha256s = ["%s"]\n' % (
            license_line, identity, bios)
        for i, (data, fields) in enumerate(sources):
            (d / "audio" / ("t%d.cdda" % i)).write_bytes(data)
            fields = dict(fields)
            kind = fields.pop("kind", "disc-track-replace")
            if "original" in fields:
                fields["original_sha256"] = sha(fields.pop("original"))
            text += '\n[[source]]\nkind = "%s"\npath = "audio/t%d.cdda"\n' % (kind, i)
            text += "".join("%s = %s\n" % (k, json.dumps(v)) for k, v in fields.items() if v is not None)
        (d / "mod.toml").write_text(text + extra, newline="\n")
        return d


def track(data, original, target, number, start=0, **fields):
    return data, dict(target=target, track=number, start=start, original=original, **fields)


def package_vectors(tmp, projects, identity, t2):
    new = replacement_for(fx.T2_FIRST, fx.T2_N)
    mod = projects.make(identity, [track(new, t2, 1, 2)])
    code, doc = cli("check", mod)
    check(code == 0 and doc.get("trust_class") == "data" and doc.get("source_identity_kind") == "disc-image" and doc.get("capabilities") == [],
          "a disc-track-replace project is a data-only sega-cd package: %s" % doc.get("error", ""))
    first = tmp / "pack-a.segapatch"
    second = tmp / "pack-b.segapatch"
    check(cli("pack", mod, "--out", first)[0] == 0 and cli("pack", mod, "--out", second)[0] == 0 and first.read_bytes() == second.read_bytes(), "packing is deterministic")
    code, inspected = cli("inspect", first)
    check(code == 0 and inspected.get("content_digest") == doc.get("content_digest") and inspected.get("package_identity") == doc.get("package_identity"), "the package re-reads with the same identity")
    for fields, label in ((dict(track=3), "track"), (dict(target=2), "CUE FILE"), (dict(start=SECTOR), "start"), (dict(original_sha256="0" * 64), "original digest")):
        data, base = track(new, t2, 1, 2)
        base = dict(base, **fields)
        if "original_sha256" in fields:
            base.pop("original")
        other = cli("check", projects.make(identity, [(data, base)]))[1]
        check(other.get("content_digest") not in (None, doc.get("content_digest")), "the content digest covers the %s" % label)

    refused(cli("check", projects.make(identity, [track(new, t2, 1, 2)], license_line="")), "E_FIELD_MISSING", "a replacement without a license statement")
    refused(cli("check", projects.make(identity, [track(new[:-1], t2, 1, 2)])), "E_DISC_TRACK_LENGTH", "a replacement that is not whole sectors")
    refused(cli("check", projects.make(identity, [track(new, t2, 1, 2, length=len(new) + SECTOR)])), "E_DISC_PAYLOAD_SIZE", "a stated length the payload does not have")
    refused(cli("check", projects.make(identity, [track(new, t2, 1, 2, replacement="bps")])), "E_FIELD_VALUE", "a delta over the original audio")
    refused(cli("check", projects.make(identity, [track(new, t2, 1, 0)])), "E_FIELD_VALUE", "track 0")
    carries = projects.make(identity, [track(t2, t2, 1, 2)])
    refused(cli("pack", carries, "--out", tmp / "carries.segapatch"), "E_DISC_ORIGINAL_CONTENT", "packing the original track")
    check(not (tmp / "carries.segapatch").exists(), "nothing is written when the declared digest shows the payload is the original track")
    forged = projects.make(identity, [track(t2, bytes(len(t2)), 1, 2)])
    check(cli("check", forged)[0] == 0, "without the disc a false original digest cannot be seen by check (it is refused as soon as the disc is read, below)")
    for field in ("iso_file", "code_cpu", "load_address"):
        refused(cli("check", projects.make(identity, [track(new, t2, 1, 2, **{field: "main"})])), "E_FIELD_UNKNOWN", "a replacement carrying %s" % field)
    refused(cli("check", projects.make(identity, [track(new, t2, 1, 2), track(new, t2, 1, 2)])), "E_DISC_OVERLAP", "one track replaced twice")
    cartridge = projects.make(identity, [track(new, t2, 1, 2)])
    text = (cartridge / "mod.toml").read_text()
    text = text.replace('platform = "sega-cd"\ndisc_identity = "%s"' % identity, 'platform = "genesis"\n\n[[target.revision]]\nlabel = "a"\nsha256 = "%s"' % ("1" * 64))
    (cartridge / "mod.toml").write_text(re.sub(r"\n\[bios\]\n.*\n.*\n", "\n", text), newline="\n")
    code, result = cli("check", cartridge)
    check(code == 1 and result.get("class") == "E_PAYLOAD_PLATFORM", "a cartridge package cannot carry a track replacement: %s" % result)


def disc_vectors(tmp, projects, disc):
    cue = disc / "disc.cue"
    original = oracle.read_disc(cue)
    identity = original["identity"]
    before = digests(disc)
    t2 = (disc / "track02.bin").read_bytes()
    t3_file = (disc / "track03.bin").read_bytes()
    t3 = t3_file[fx.T3_PRE * SECTOR:]
    new2 = replacement_for(fx.T2_FIRST, fx.T2_N)
    new3 = replacement_for(fx.T3_FIRST, fx.T3_N)

    out = tmp / "applied"
    code, doc = cli("apply", projects.make(identity, [track(new2, t2, 1, 2)]), "--cue", cue, "--out", out)
    check(code == 0 and doc.get("tracks_replaced") == 1 and doc.get("edits_applied") == 0 and doc.get("bytes_written") == len(new2), "a track replacement applies: %s" % doc)
    patched = oracle.read_disc(out / "disc.cue")
    check(patched["identity"] == doc.get("effective_disc_identity") != identity == doc.get("original_disc_identity"), "the effective disc identity changes (independent oracle)")
    layout = lambda d: ([(t["number"], t["type"], t["file"], t["file_offset"], t["sector_size"], t["pregap"], t["index0"], t["first_lba"], t["sector_count"]) for t in d["tracks"]],
                        [(f["name"], f["size"]) for f in d["files"]])
    check(layout(patched) == layout(original), "files, sizes, tracks, LBAs, PREGAP and INDEX 00 are unchanged")
    check((out / "track02.bin").read_bytes() == new2 and (out / "track01.bin").read_bytes() == (disc / "track01.bin").read_bytes() and (out / "track03.bin").read_bytes() == t3_file
          and (out / "disc.cue").read_bytes() == cue.read_bytes(), "only the replaced track differs; the other FILEs and the CUE are identical")
    check(digests(disc) == before, "the original disc is only read")

    # An INDEX 00 track keeps its pregap bytes: only the program area after INDEX 01 is written.
    both = projects.make(identity, [track(new2, t2, 1, 2), track(new3, t3, 2, 3, start=fx.T3_PRE * SECTOR)])
    package = tmp / "both.segapatch"
    check(cli("pack", both, "--out", package)[0] == 0, "two replacements pack")
    runs = []
    for name in ("both-a", "both-b"):
        code, doc = cli("apply", package if name == "both-a" else both, "--cue", cue, "--out", tmp / name)
        runs.append((code, doc.get("effective_disc_identity"), digests(tmp / name) if code == 0 else None, doc.get("error")))
    check(runs[0][0] == 0 and runs[0][:3] == runs[1][:3], "two runs (package and project) are bit-for-bit identical: %s" % (runs[0][3],))
    check((tmp / "both-a" / "track03.bin").read_bytes() == t3_file[:fx.T3_PRE * SECTOR] + new3, "the INDEX 00 pregap of the replaced track is untouched")
    code, doc = cli("verify-disc", package, "--cue", cue, "--patched", tmp / "both-a" / "disc.cue")
    check(code == 0 and doc.get("effective_disc_identity") == runs[0][1], "verify-disc accepts the patched disc")

    def apply(sources, name, who=identity, source_cue=cue):
        return cli("apply", projects.make(who, sources), "--cue", source_cue, "--out", tmp / name)

    changed = tmp / "changed-disc"
    shutil.copytree(disc, changed)
    blob = bytearray(t3_file)
    blob[-1] ^= 1
    (changed / "track03.bin").write_bytes(bytes(blob))
    refused(apply([track(new2, t2, 1, 2)], "o-identity", source_cue=changed / "disc.cue"), "E_DISC_IDENTITY", "another disc")
    refused(apply([track(new2, bytes(len(t2)), 1, 2)], "o-original"), "E_DISC_ORIGINAL_MISMATCH", "a wrong original track digest")
    refused(apply([track(new2 + new_sector(0), t2, 1, 2)], "o-longer"), "E_DISC_TRACK_LENGTH", "a replacement one sector longer")
    refused(apply([track(new2[:-SECTOR], t2, 1, 2)], "o-shorter"), "E_DISC_TRACK_LENGTH", "a replacement one sector shorter")
    refused(apply([track(replacement_for(0, F.TRACK1_SECTORS)[:len((disc / "track01.bin").read_bytes()) // SECTOR * SECTOR], t2, 0, 1)], "o-data"), "E_DISC_DATA_TARGET", "the data track")
    refused(apply([track(new2, t2, 2, 2)], "o-file"), "E_DISC_RANGE", "a track that is not in the targeted FILE")
    refused(apply([track(new2, t2, 7, 2)], "o-nofile"), "E_DISC_RANGE", "a CUE FILE the disc does not have")
    refused(apply([track(new3, t3, 2, 3, start=0)], "o-pregap"), "E_DISC_PREGAP", "a replacement that starts in the INDEX 00 pregap")
    refused(apply([track(new2, t2, 1, 2, start=SECTOR)], "o-start"), "E_DISC_RANGE", "a start that is not the track's INDEX 01")
    refused(apply([track(t2, t2, 1, 2)], "o-same"), "E_DISC_ORIGINAL_CONTENT", "a package carrying the original track")
    refused(apply([track(t2, bytes(len(t2)), 1, 2)], "o-forged"), "E_DISC_ORIGINAL_MISMATCH", "the original track under a false digest is never applied")
    refused(apply([(new2[:SECTOR], dict(kind="disc-extent-edit", target=1, start=0, original=t2[:SECTOR]))], "o-extent"), "E_DISC_AUDIO_TARGET", "a data extent edit still cannot touch audio")
    check(not any(p.name.startswith("o-") for p in tmp.iterdir()), "a refused replacement creates no output")

    # Every layout change of a patched disc is refused; metadata is never rewritten to fit.
    cue_text = cue.read_text()
    third = 'FILE "track03.bin" BINARY\n  TRACK 03 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n'
    second = 'FILE "track02.bin" BINARY\n  TRACK 02 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n'
    assert third in cue_text and second in cue_text
    single = projects.make(identity, [track(new2, t2, 1, 2)])
    n = [0]

    def variant(klass, label, text=None, files=None):
        n[0] += 1
        folder = tmp / ("layout-%d" % n[0])
        shutil.copytree(out, folder)
        if text is not None:
            (folder / "disc.cue").write_text(text, newline="\n")
        for name, data in (files or {}).items():
            (folder / name).write_bytes(data)
        refused(cli("verify-disc", single, "--cue", cue, "--patched", folder / "disc.cue"), klass, label)

    variant("E_DISC_FILE_SIZE", "a longer track file", files={"track02.bin": new2 + new_sector(0)})
    variant("E_DISC_FILE_SIZE", "a shorter track file", files={"track02.bin": new2[:-SECTOR]})
    variant("E_DISC_FILE_SIZE", "a removed track", text=cue_text.replace(third, ""))
    variant("E_DISC_TRACK_COUNT", "an added track", text=cue_text.replace("    INDEX 01 00:02:00\n", "    INDEX 01 00:02:00\n  TRACK 04 AUDIO\n    INDEX 01 00:03:00\n"))
    variant("E_DISC_PREGAP", "a changed PREGAP", text=cue_text.replace("PREGAP 00:02:00", "PREGAP 00:03:00"))
    variant("E_DISC_PREGAP", "a moved INDEX 00 / INDEX 01 split", text=cue_text.replace("INDEX 01 00:02:00", "INDEX 01 00:01:00"))
    variant("E_DISC_INDEX_UNSUPPORTED", "an added INDEX 02", text=cue_text.replace("    INDEX 01 00:02:00\n", "    INDEX 01 00:02:00\n    INDEX 02 00:03:00\n"))
    variant("E_DISC_UNDECLARED_CHANGE", "a changed sample in another track", files={"track03.bin": bytes(blob)})
    other = bytearray(new2)
    other[100] ^= 1
    variant("E_DISC_UNDECLARED_CHANGE", "a replaced track that does not hold the declared samples", files={"track02.bin": bytes(other)})

    single_bin(tmp, projects, disc)


def single_bin(tmp, projects, disc):
    """The other common shape: one raw BIN holding the data track, an INDEX 00 pregap and two audio tracks. A replacement addresses a range in the middle of the file."""
    raw = tmp / "raw-disc"
    F.build("comm", tmp / "raw-src", "raw", False)
    data = (tmp / "raw-src" / "track01.bin").read_bytes()
    sectors = len(data) // SECTOR
    pre, a, b = b"\x55" * (SECTOR * 150), b"".join(fx.sector(i) for i in range(90)), b"".join(fx.sector(1000 + i) for i in range(60))
    raw.mkdir()
    (raw / "all.bin").write_bytes(data + pre + a + b)
    msf = lambda s: "%02d:%02d:%02d" % (s // 75 // 60, s // 75 % 60, s % 75)
    (raw / "disc.cue").write_text('FILE "all.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 00 %s\n    INDEX 01 %s\n  TRACK 03 AUDIO\n    INDEX 01 %s\n'
                                  % (msf(sectors), msf(sectors + 150), msf(sectors + 240)), newline="\n")
    raw_cue_text = (raw / "disc.cue").read_text()
    identity = oracle.read_disc(raw / "disc.cue")["identity"]
    start = (sectors + 150) * SECTOR
    new = replacement_for(7000, 90)
    code, doc = cli("apply", projects.make(identity, [track(new, a, 0, 2, start=start)]), "--cue", raw / "disc.cue", "--out", tmp / "raw-out")
    check(code == 0 and (tmp / "raw-out" / "all.bin").read_bytes() == data + pre + new + b, "single-BIN image: exactly the middle track's program area is replaced: %s" % doc.get("error", ""))
    check(code == 0 and oracle.read_disc(tmp / "raw-out" / "disc.cue")["identity"] == doc["effective_disc_identity"] != identity, "single-BIN image: a new identity")
    swapped = raw_cue_text.replace("TRACK 03 AUDIO\n    INDEX 01 %s" % msf(sectors + 240), "TRACK 03 AUDIO\n    INDEX 01 %s" % msf(sectors + 210))
    assert swapped != raw_cue_text   # tracks 2 and 3 exchange their lengths (90 and 60 sectors)
    single = projects.make(identity, [track(new, a, 0, 2, start=start)])
    (tmp / "raw-out" / "disc.cue").write_text(swapped, newline="\n")
    refused(cli("verify-disc", single, "--cue", raw / "disc.cue", "--patched", tmp / "raw-out" / "disc.cue"), "E_DISC_TRACK_ORDER", "single-BIN image: reordered tracks")
    refused(cli("apply", projects.make(identity, [track(replacement_for(0, 150), a + b, 0, 2, start=start)]), "--cue", raw / "disc.cue", "--out", tmp / "o-raw-span"), "E_DISC_TRACK_LENGTH",
            "single-BIN image: a replacement running into the next track")
    refused(cli("apply", projects.make(identity, [track(new, a, 0, 2, start=start - SECTOR)]), "--cue", raw / "disc.cue", "--out", tmp / "o-raw-pre"), "E_DISC_PREGAP",
            "single-BIN image: a replacement starting in the stored pregap")


def large_track(tmp, projects):
    """The disc size model: nothing needs the 16 MiB cartridge image cap or the 32 MiB cartridge archive cap."""
    big = tmp / "big-disc"
    F.build("comm", big, "cooked", False)
    sectors = 14400   # 3:12 of audio, 33,868,800 bytes
    original = bytes(SECTOR * sectors)
    (big / "track02.bin").write_bytes(original)
    (big / "disc.cue").write_text((big / "disc.cue").read_text() + 'FILE "track02.bin" BINARY\n  TRACK 02 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n', newline="\n")
    unit = replacement_for(0, 75)
    new = unit * (sectors // 75)
    check(len(new) == len(original) and len(new) > 32 << 20, "the fixture replacement is larger than both cartridge caps")
    mod = projects.make(oracle.read_disc(big / "disc.cue")["identity"], [track(new, original, 1, 2)])
    package = tmp / "big.segapatch"
    code, doc = cli("pack", mod, "--out", package)
    check(code == 0 and package.stat().st_size > 32 << 20, "a package above 32 MiB packs: %s" % doc.get("error", ""))
    code, doc = cli("apply", package, "--cue", big / "disc.cue", "--out", tmp / "big-out")
    check(code == 0 and sha((tmp / "big-out" / "track02.bin").read_bytes()) == sha(new), "it re-reads and applies: %s" % doc.get("error", ""))
    package.unlink()


def wav(rate, channels, data):
    block = 2 * channels
    return b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * block, block, 16) + b"data" + struct.pack("<I", len(data)) + data


def conversion(tmp):
    samples = replacement_for(3, 40)   # 40 sectors
    source = tmp / "song.wav"
    source.write_bytes(wav(44100, 2, samples))
    results = []
    for i in range(3):
        code, doc = cli("convert-audio", source, "--out", tmp / ("song%d.cdda" % i), "--format", "cdda")
        results.append((code, doc.get("sectors"), doc.get("output_sha256")))
    check(results == [(0, 40, sha(samples))] * 3 and (tmp / "song2.cdda").read_bytes() == samples, "the CD-DA conversion is the WAV's data chunk, identical over three runs: %s" % results)
    for data, label in ((wav(48000, 2, samples), "48 kHz"), (wav(44100, 1, samples), "mono"), (wav(44100, 2, samples[:-4]), "a partial sector"), (samples, "headerless input")):
        (tmp / "bad.wav").write_bytes(data)
        refused(cli("convert-audio", tmp / "bad.wav", "--out", tmp / "bad.cdda", "--format", "cdda"), "E_FIELD_VALUE", "the CD-DA conversion of " + label)
    check(not (tmp / "bad.cdda").exists(), "a refused conversion writes nothing")
    code, doc = cli("convert-audio", source, "--out", tmp / "mono.u8")
    check(code == 0 and doc.get("target") == "u8-mono", "the default conversion is still u8-mono")
    check(cli("convert-audio", source, "--out", tmp / "x", "--format", "mp3")[0] == 2 and cli("check", tmp, "--format", "cdda")[0] == 2, "an unknown format, or --format elsewhere, is a usage error")


def parse_runs(log):
    """Runs (first LBA, end LBA exclusive) from the product's CD-DA run log."""
    runs, start, last = [], None, None
    for line in log.splitlines():
        m = re.match(r"(start|jump|stop) frame=\d+ tick=\d+ (?:lba=(-?\d+)|next_lba=(-?\d+))", line)
        if not m:
            continue
        if m.group(1) == "stop":
            runs.append((start, int(m.group(3))))
            start = None
        else:
            if start is not None:
                runs.append((start, last))
            start, last = int(m.group(2)), None
    return runs


def runtime(tmp, projects, fixture):
    disc, bios = fixture / "disc", fixture / "bios.bin"
    t2 = (disc / "track02.bin").read_bytes()
    mod = projects.make(oracle.read_disc(disc / "disc.cue")["identity"], [track(replacement_for(fx.T2_FIRST, fx.T2_N), t2, 1, 2)], bios=sha(bios.read_bytes()))
    code, doc = cli("disc-build", mod, "--out", tmp / "built", "--cue", disc / "disc.cue", "--bios", bios, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--jobs", "4",
                    "--cache-dir", tmp / "objects", timeout=3000)
    check(code == 0 and doc.get("ok") is True and doc.get("tracks_replaced") == 1 and doc.get("code_patched") is False, "disc-build builds the Vanilla and the Patched program: %s" % doc)
    if code != 0:
        return
    exe = ".exe" if os.name == "nt" else ""

    def run(which, directory, name):
        files = {k: tmp / ("%s.%s" % (name, k)) for k in ("pcm", "log", "json", "mix")}
        discs = overlay.disc_args(directory[1], disc / "disc.cue") if isinstance(directory, tuple) else ["--disc-dir", str(directory)]   # ("overlay", build): the original disc plus that build's overlay
        done = subprocess.run([str(tmp / "built" / which / ("program" + exe)), *discs, "--bios", str(bios), "--instruction-budget", RUN_BUDGET,
                               "--set", "main:d6=%d" % FRAMES, "--cdda-pcm", str(files["pcm"]), "--cdda-log", str(files["log"]), "--audio-pcm", str(files["mix"]), "--report", str(files["json"])],
                              capture_output=True, text=True, timeout=900)
        report = json.loads(files["json"].read_text()) if files["json"].exists() else {}
        files["output"] = done.stdout + done.stderr
        return done.returncode, report, files

    vc, vr, vf = run("vanilla", disc, "vanilla")
    check(not (tmp / "built" / "disc").exists() and (tmp / "built" / "disc-overlay.bin").stat().st_size < len(t2) + 1024, "the replaced track is kept as an overlay, not as a patched disc")
    patched = overlay.materialize(tmp / "built", disc / "disc.cue", tmp / "patched-copy")
    mc, mr, mf = run("modded", ("overlay", tmp / "built"), "modded")
    mc2, mr2, mf2 = run("modded", patched, "modded2")   # the materialized copy: the same run as over the overlay
    check(vc == mc == mc2 == 0 and vr.get("result") == mr.get("result") == "idle", "both programs run to the end (%s %s)" % (vc, mc))
    if not (vc == mc == 0):
        return
    runs = parse_runs(vf["log"].read_text())
    lbas = [lba for s, e in runs for lba in range(s, e)]
    in_t2 = [lba for lba in lbas if fx.T2_FIRST <= lba < fx.T2_FIRST + fx.T2_N]
    check(len(runs) == 5 and in_t2 and len(in_t2) < len(lbas), "the script plays sectors of the replaced track and of another track (%d of %d)" % (len(in_t2), len(lbas)))
    check(vf["pcm"].read_bytes() == b"".join(fx.sector(lba) for lba in lbas), "Vanilla plays the original sectors")
    want = b"".join(new_sector(lba) if fx.T2_FIRST <= lba < fx.T2_FIRST + fx.T2_N else fx.sector(lba) for lba in lbas)
    check(mf["pcm"].read_bytes() == want, "Patched plays the replacement for the replaced track and every other sector unchanged")
    check(mr["cdda"]["pcm_sha256"] == sha(want) != vr["cdda"]["pcm_sha256"] and mr["audio"]["pcm_sha256"] != vr["audio"]["pcm_sha256"], "the CD-DA and mixed digests change")
    check(mr == mr2 and mf["pcm"].read_bytes() == mf2["pcm"].read_bytes() and mf["mix"].read_bytes() == mf2["mix"].read_bytes(), "the Patched run is deterministic")

    def timing_view(report):
        """Everything but what the samples themselves and the two identities decide."""
        r = json.loads(json.dumps(report))
        r.pop("disc_identity", None)
        r.pop("program_identity", None)
        r["cdda"].pop("pcm_sha256")
        for key in ("pcm_sha256", "saturated"):
            r["audio"].pop(key)
        return r

    check(vf["log"].read_bytes() == mf["log"].read_bytes() and timing_view(vr) == timing_view(mr) and vr["ticks"] == mr["ticks"] and mf["pcm"].stat().st_size == vf["pcm"].stat().st_size
          and mf["mix"].stat().st_size == vf["mix"].stat().st_size,
          "playback timing is unchanged: the same video frame, tick and LBA of every run event, the same ticks, counters, sample counts and machine report")
    runtime_part(tmp, projects, disc, bios, t2, want, run)
    refused_vanilla, report, _ = run("vanilla", patched, "cross")
    refused_overlaid, report, _ = run("vanilla", ("overlay", tmp / "built"), "cross1")
    check(refused_vanilla == 20 and refused_overlaid == 20, "the Vanilla program refuses the patched disc (%s)" % refused_vanilla)
    refused_modded, report, _ = run("modded", disc, "cross2")
    check(refused_modded == 20, "the Patched program refuses the original disc (%s)" % refused_modded)


def runtime_part(tmp, projects, disc, bios, t2, want, run):
    """A track replacement beside one runtime part (ADR 0329): accepted wherever the package goes, and both reach the Patched program."""
    mod = projects.make(oracle.read_disc(disc / "disc.cue")["identity"], [track(replacement_for(fx.T2_FIRST, fx.T2_N), t2, 1, 2)], bios=sha(bios.read_bytes()),
                        extra='\n[[source]]\nkind = "luau-source"\npath = "scripts/main.luau"\n\n[capabilities]\nrequired = ["host.log"]\n')
    (mod / "scripts").mkdir()
    (mod / "scripts" / "main.luau").write_text('function reset()\n  sega.log("track replacement mod")\nend\n', newline="\n")
    package = tmp / "with-script.segapatch"
    code, doc = cli("pack", mod, "--out", package)
    check(code == 0 and doc.get("trust_class") == "luau", "a track replacement with a Luau part packs: %s" % doc)
    code, doc = cli("install", package, "--cue", disc / "disc.cue", "--library", tmp / "library")
    check(code == 0 and doc.get("installed") is True, "it installs against the original disc: %s" % doc)
    refused(cli("apply", package, "--cue", disc / "disc.cue", "--out", tmp / "o-script"), "E_DISC_RUNTIME_PAYLOAD", "`mod apply` would drop its runtime part")
    if sys.platform == "win32":   # as tests/mod_scd_gameplay_test.py: generated programs with the Luau VM run on the Linux and macOS runners
        print("SKIP: the combined program build (Windows)")
        return
    code, doc = cli("disc-build", package, "--out", tmp / "with-script", "--cue", disc / "disc.cue", "--bios", bios, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUILD_BUDGET, "--jobs", "4",
                    "--cache-dir", tmp / "objects", timeout=3000)
    check(code == 0 and doc.get("tracks_replaced") == 1 and doc.get("runtime_mod") is True, "disc-build builds the replacement and the runtime part together: %s" % doc)
    if code != 0:
        return
    shutil.rmtree(tmp / "built" / "combined", ignore_errors=True)
    shutil.copytree(tmp / "with-script" / "modded", tmp / "built" / "combined")
    status, report, files = run("combined", ("overlay", tmp / "with-script"), "combined")
    check(status == 0 and report.get("result") == "idle" and files["pcm"].read_bytes() == want, "the combined program plays the replacement")
    out = files["output"]
    check("MOD_LOADED " in out and "track replacement mod" in out and '"faulted":false' in out, "and its script ran, unfaulted: %s" % out[-600:])


def main():
    with tempfile.TemporaryDirectory(prefix="scd-modcdda-") as tmp:
        tmp = pathlib.Path(tmp)
        fixture = tmp / "fx"
        subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_cdda_fixture.py"), "build", "--out", str(fixture)], check=True, capture_output=True, text=True)
        projects = Projects(tmp / "projects")
        (tmp / "projects").mkdir()
        disc = fixture / "disc"
        package_vectors(tmp, projects, oracle.read_disc(disc / "disc.cue")["identity"], (disc / "track02.bin").read_bytes())
        disc_vectors(tmp, projects, disc)
        large_track(tmp, projects)
        conversion(tmp)
        runtime(tmp, projects, fixture)
    print("%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
