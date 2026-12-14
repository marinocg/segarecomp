#!/usr/bin/env python3
"""SEG-145-T007 (ADR 0330): Sega CD sound DATA modifications through verified disc extent edits, on a synthetic disc.

Project-authored BIOS image, disc and Z80 driver (tools/sega_cd_bios_loader_fixture.py, case `sound_banks`): the sub program loads an RF5C164 sample bank, a Z80 sound table and a sub-CPU
module from the data track, plays the bank, and the main program runs the Z80 driver over the table. No product code is specific to sound: the edits are ordinary `disc-extent-edit` data
edits. Checked:

  * PCM bank: a replaced bank is what reaches PCM wave RAM, and it changes the RF5C164 audio artifact deterministically. With the Genesis sound devices off (`--z80-audio 0`) the artifact is
    the RF5C164 output alone and equals a Python model of the chip replaying the run's own register trace (tools/sega_cd_audio_expect.py; shares no code with the runtime);
  * Z80 table: the edit is asserted against the original bytes, only the declared bytes change, and the unchanged generated-native Z80 driver reads the new table (its reported sum and the
    PSG stream follow). FM/PSG output is not reference-checked (SEG-115 open): only change and determinism are claimed, never correctness of the sound;
  * the RF5C164 stream is unaffected by the table edit, and the guest's run (ticks, result markers) keeps the same shape;
  * non-eligible edits are refused with their stable classes: Z80 driver code (declared or injected), writes over the proven sub-CPU module, sample data declared as main code, a wrong
    original and a changed size.
usage: mod_disc_sound_test.py <segarecomp> <c-compiler> <source-root>
"""
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

SEGARECOMP, CC, ROOT = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import sega_cd_disc_oracle as oracle  # noqa: E402
import sega_cd_overlay as overlay  # noqa: E402
from sega_cd_audio_expect import parse_trace, pcm_reference  # noqa: E402

FIXTURE = ROOT / "tools" / "sega_cd_bios_loader_fixture.py"
BUDGET = "3000000"
EXE = ".exe" if os.name == "nt" else ""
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


class Mods:
    def __init__(self, tmp, fx):
        self.tmp, self.n = tmp, 0
        self.identity = oracle.read_disc(fx / "disc" / "disc.cue")["identity"]
        self.track = (fx / "disc" / "track01.bin").read_bytes()
        self.bios_sha = sha((fx / "bios.bin").read_bytes())

    def project(self, edits=(), guest=None):
        """edits: (offset, replacement bytes, {extra source fields})"""
        self.n += 1
        d = self.tmp / ("mod-%d" % self.n)
        (d / "disc").mkdir(parents=True)
        text = '[mod]\nid = "disc-sound"\nversion = "1.0.0"\nname = "disc sound"\nlicense = "CC0-1.0"\n\n[target]\nplatform = "sega-cd"\ndisc_identity = "%s"\n\n' % self.identity
        text += '[bios]\nrequirement = "digest"\nsha256s = ["%s"]\n' % self.bios_sha
        for i, (offset, value, fields) in enumerate(edits):
            (d / "disc" / ("e%d.bin" % i)).write_bytes(value)
            fields = dict(fields)
            original = fields.pop("original", self.track[offset:offset + len(value)])
            text += '\n[[source]]\nkind = "disc-extent-edit"\npath = "disc/e%d.bin"\ntarget = 0\nstart = %d\noriginal_sha256 = "%s"\n' % (i, offset, sha(original))
            text += "".join("%s = %s\n" % (k, json.dumps(v)) for k, v in fields.items())
        if guest is not None:
            (d / "code").mkdir()
            (d / "code" / "driver.asm").write_text(guest, newline="\n")
            text += '\n[[source]]\nkind = "guest-asm"\npath = "code/driver.asm"\ncpu = "z80"\n'
        (d / "mod.toml").write_text(text, newline="\n")
        return d


def run(tmp, program, disc, bios, name, *extra):
    files = {k: tmp / ("%s.%s" % (name, k)) for k in ("mix", "trace", "json")}
    done = subprocess.run([str(program), "--disc-dir", str(disc), "--bios", str(bios), "--instruction-budget", BUDGET, "--audio-pcm", str(files["mix"]), "--pcm-trace", str(files["trace"]),
                           "--report", str(files["json"]), *map(str, extra)], capture_output=True, text=True, timeout=600)
    report = json.loads(files["json"].read_text()) if files["json"].exists() else {}
    return done.returncode, report, files["mix"].read_bytes() if files["mix"].exists() else b"", files["trace"].read_text() if files["trace"].exists() else ""


def model_pcm(trace, n_bytes):
    return b"".join(struct.pack("<hh", max(-32768, min(32767, left)), max(-32768, min(32767, right))) for left, right in pcm_reference(trace, n_bytes // 4))


def main():
    with tempfile.TemporaryDirectory(prefix="scd-modsound-") as tmp:
        tmp = pathlib.Path(tmp)
        fx = tmp / "fx"
        truth = json.loads(subprocess.run([sys.executable, str(FIXTURE), "build", "--case", "sound_banks", "--out", str(fx)], check=True, capture_output=True, text=True).stdout)
        s = truth["sound"]
        disc, bios, cue, cache = fx / "disc", fx / "bios.bin", fx / "disc" / "disc.cue", tmp / "objects"
        mods = Mods(tmp / "projects", fx)
        bank_at, bank_n, table_at, table_n, sum_at = s["bank_offset"], s["bank_length"], s["table_offset"], s["table_length"], s["sum_address"] - 0xFFC000
        old_bank, old_table = mods.track[bank_at:bank_at + bank_n], mods.track[table_at:table_at + table_n]
        # Mod-owned replacements: a different wave with the loop marker kept at its end, and other PSG periods.
        new_bank = bytes(0x80 | ((i % 24) * 5) for i in range(bank_n - 1)) + b"\xff"
        new_table = bytes([0x85, 0x04, 0x92, 0xA3, 0x02, 0xB5, 0xC7, 0x05, 0xD6, 0xE5, 0xF4, 0x85, 0x04, 0xA3, 0x02, 0x9F])
        assert len(new_table) == table_n and sum(new_table) % 256 != sum(old_table) % 256

        # ---- non-eligible edits ----
        z80_edit = {"code_cpu": "z80", "load_address": "0xa00000"}
        refused(cli("check", mods.project(edits=[(table_at, new_table, z80_edit)])), "unsupported_code_class:z80", "a table edit declared as Z80 code")
        refused(cli("check", mods.project(guest="free * 0x%x 0x100 0x00\norg * 0x%x at 0x0\n  ret\n" % (table_at, table_at))), "unsupported_code_class:z80", "Z80 driver code injection")
        refused(cli("apply", mods.project(edits=[(bank_at, new_bank, {"original": new_bank})]), "--cue", cue, "--out", tmp / "o-original"), "E_DISC_ORIGINAL_MISMATCH", "a wrong original bank")
        refused(cli("apply", mods.project(edits=[(table_at, new_table, {"original": new_table})]), "--cue", cue, "--out", tmp / "o-table"), "E_DISC_ORIGINAL_MISMATCH", "a wrong original table")
        refused(cli("check", mods.project(edits=[(table_at, new_table + b"\0", {"length": table_n})])), "E_DISC_PAYLOAD_SIZE", "a table that changes size")

        # ---- the supported route: each edit alone through `mod disc-build` ----
        build_args = ["--cue", cue, "--bios", bios, "--runtime-dir", ROOT, "--cc", CC, "--budget", BUDGET, "--jobs", "4", "--cache-dir", cache]
        built = {}
        for name, edits in (("bank", [(bank_at, new_bank, {})]), ("table", [(table_at, new_table, {})])):
            code, doc = cli("disc-build", mods.project(edits=edits), "--out", tmp / name, *build_args, timeout=3000)
            if code == 0:
                check(not (tmp / name / "disc").exists() and (tmp / name / "disc-overlay.bin").stat().st_size < 65536, "disc-build keeps an overlay of the changed bytes, no patched disc (%s)" % name)
                overlay.materialize(tmp / name, cue, tmp / name / "disc")   # the test's own copy, for the independent checks below
            check(code == 0 and doc.get("ok") is True and doc.get("code_patched") is False and doc.get("edits_applied") == 1 and doc.get("effective_disc_identity") != doc.get("original_disc_identity"),
                  "disc-build: the %s edit builds as a data edit under a new identity: %s" % (name, doc))
            built[name] = code == 0
        if not all(built.values()):
            return finish()
        patched_bank, patched_table = (tmp / "bank" / "disc" / "track01.bin").read_bytes(), (tmp / "table" / "disc" / "track01.bin").read_bytes()
        check(patched_bank == mods.track[:bank_at] + new_bank + mods.track[bank_at + bank_n:] and patched_table == mods.track[:table_at] + new_table + mods.track[table_at + table_n:],
              "only the declared sample bank / table bytes differ")

        # The proven sub module is not data, and bank bytes are not proven main code.
        sub_at = s["sub_offset"] + 8
        refused(cli("disc-build", mods.project(edits=[(sub_at, b"\x4e\x71", {})]), "--out", tmp / "o-sub", *build_args), "unsupported_code_class:sub_m68k", "a write over the proven sub-CPU module")
        refused(cli("disc-build", mods.project(edits=[(bank_at, new_bank, {"code_cpu": "main", "load_address": "0x200000"})]), "--out", tmp / "o-bankcode", *build_args),
                "unsupported_code_class:not_disc_proven", "sample data declared as main code")
        check(not (tmp / "o-sub" / "disc").exists() and not (tmp / "o-bankcode" / "disc").exists(), "refused edits leave no patched disc")

        vanilla = tmp / "bank" / "vanilla" / ("program" + EXE)
        vc, vr, vmix, vtrace = run(tmp, vanilla, disc, bios, "vanilla")
        check(vc == 0 and vr.get("result") == "idle" and vr["audio"]["pcm_frames"] > 1000 and vr["z80"]["state"] == "modelled" and vr["z80"]["fm_psg"]["z80_psg_writes"] == table_n,
              "Vanilla: PCM plays and the Z80 driver sends the whole table to the PSG (%s)" % vr.get("result"))
        check(bytes.fromhex(vr["result_block"])[sum_at] == sum(old_table) % 256, "Vanilla: the Z80 read the original table")

        def modded(name, label, *extra):
            return run(tmp, tmp / name / "modded" / ("program" + EXE), disc, bios, label, "--disc-overlay", tmp / name / "disc-overlay.bin", *extra)

        bc, br, bmix, btrace = modded("bank", "bank")
        bc2, br2, bmix2, _ = modded("bank", "bank2", "--slice-seed", 7)
        check(bc == bc2 == 0 and br == br2 and bmix == bmix2, "PCM bank: the patched run is deterministic across scheduler partitions")
        check(br["audio"]["pcm_sha256"] == sha(bmix) != vr["audio"]["pcm_sha256"] == sha(vmix), "PCM bank: the audio artifact digest changes")
        check(br["ticks"] == vr["ticks"] and br["result_block"] == vr["result_block"] and br["z80"]["fm_psg"] == vr["z80"]["fm_psg"] and br["audio"]["frames"] == vr["audio"]["frames"],
              "PCM bank: guest time, results and the FM/PSG device state are unchanged")

        tc, tr, tmix, ttrace = modded("table", "table")
        tc2, tr2, tmix2, _ = modded("table", "table2", "--slice-ticks", 12345)
        check(tc == tc2 == 0 and tr == tr2 and tmix == tmix2, "Z80 table: the patched run is deterministic across scheduler partitions")
        check(tr["z80"]["state"] == "modelled" and tr["z80"]["fault"] == 0 and tr["z80"]["fm_psg"]["z80_psg_writes"] == table_n and bytes.fromhex(tr["result_block"])[sum_at] == sum(new_table) % 256,
              "Z80 table: the unchanged native Z80 driver read the new table (healthy, same number of PSG writes, the new sum)")
        check(tr["z80"]["fm_psg"]["mixer_sha256"] != vr["z80"]["fm_psg"]["mixer_sha256"] and ttrace == vtrace and tr["audio"]["pcm_frames"] == vr["audio"]["pcm_frames"],
              "Z80 table: the PSG stream changes (change only; FM/PSG correctness is not claimed) and the RF5C164 accesses do not")

        # ---- the RF5C164 artifact alone against the independent chip model ----
        alone = {}
        for name, source in (("orig", disc), ("new", tmp / "bank" / "disc")):
            out = tmp / ("pcm-only-" + name)
            done = subprocess.run([SEGARECOMP, "sega-cd", "build", "--cue", str(source / "disc.cue"), "--bios", str(bios), "--output", str(out), "--runtime-dir", str(ROOT), "--cc", CC,
                                   "--budget", BUDGET, "--jobs", "4", "--cache-dir", str(cache), "--z80-audio", "0"], capture_output=True, text=True, timeout=1800)
            check(done.returncode == 0, "the %s disc builds without the Genesis sound devices: %s" % (name, done.stdout[-300:]))
            if done.returncode != 0:
                return finish()
            code, report, mix, trace = run(tmp, out / ("program" + EXE), source, bios, "alone-" + name)
            check(code == 0 and mix == model_pcm(trace, len(mix)) and any(mix) and report["audio"]["pcm_sha256"] == sha(mix),
                  "the %s RF5C164 artifact equals the independent chip model over the run's register trace" % name)
            code2, report2, mix2, _ = run(tmp, out / ("program" + EXE), source, bios, "again-" + name, "--slice-seed", 11)
            check(code2 == 0 and mix2 == mix and report2 == report, "the %s RF5C164 artifact is identical for another scheduler partition" % name)
            alone[name] = (mix, trace)
        check(alone["orig"][0] != alone["new"][0] and sha(alone["orig"][0]) != sha(alone["new"][0]), "a replaced PCM bank changes the RF5C164 artifact digest")
        check(alone["orig"][1] != alone["new"][1], "the new bank is what the program wrote into PCM wave RAM")
        wave = {name: parse_wave(v[1]) for name, v in alone.items()}
        check(wave["orig"] == old_bank and wave["new"] == new_bank, "the wave RAM writes of each run are exactly its disc's bank")
    return finish()


def parse_wave(trace):
    """The bytes the run wrote into the wave RAM window (bank 0 only here), in offset order, from its register-access trace."""
    cells = {}
    for _, reset, register, value in parse_trace(trace):
        if not reset and register >= 0x1000:
            cells[register - 0x1000] = value
    return bytes(cells[i] for i in sorted(cells))


def finish():
    print("%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
