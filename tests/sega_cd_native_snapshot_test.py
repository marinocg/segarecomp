#!/usr/bin/env python3
"""SEG-154 (ADR 0366 section 2.12): snapshots of native-firmware programs. The host, the log format and the comparisons are tests/sega_cd_snapshot_test.py's: the machine is
compared with itself on another path through time, and never with the code under test's own tables.

  - cases `ring` (the boot, the level-4 / level-5 processes, a held ring), `cdda_repeat` (a music request replayed by the drive process) and `bram` (the _BURAM steps): snapshot
    and restore windows over the whole run, the firmware's own bootstrap included, leave every frame's state, picture, audio and RAM equal to a run that never restored;
  - a state saved in one process loads in another and continues as the reference;
  - the native section is bound to the machine: a damaged phase, table index, volume or section schema is refused, the machine unchanged; a state without the section, or of another
    disc, is refused.
usage: sega_cd_native_snapshot_test.py <segarecomp> <cc> <source-root>
"""
import pathlib
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_snapshot_test as S  # noqa: E402  (same arguments)

SEC_NATIVE = 20
FIXTURE = S.ROOT / "tools" / "sega_cd_native_firmware_fixture.py"


def build(tmp, case):
    out = tmp / case
    subprocess.run([sys.executable, str(FIXTURE), "build", "--case", case, "--out", str(out / "disc")], check=True, capture_output=True, text=True)
    done = subprocess.run([S.SEGARECOMP, "sega-cd", "build", "--cue", str(out / "disc" / "disc.cue"), "--firmware", "native", "--output", str(out / "out"), "--runtime-dir", str(S.ROOT), "--cc", S.CC,
                           "--budget", "30000000", "--jobs", "4", "--cache-dir", str(tmp / "cache"), "--viewer", "1", "--viewer-host-source", str(S.HOST)], capture_output=True, text=True, timeout=3000)
    S.check(done.returncode == 0 and "@result ok" in done.stdout, "%s: the native program builds with the test-host viewer variant%s" % (case, "" if done.returncode == 0 else ": " + (done.stdout + done.stderr)[-400:]))
    extra = []
    if case == "bram":
        blank = tmp / "blank.brm"
        blank.write_bytes(bytes(8192))
        extra = ["--backup-ram", str(blank)]
    return {"exe": out / "out" / ("program-viewer" + S.EXE), "disc": out / "disc", "bios": None, "dir": out, "args": ["--instruction-budget", "30000000", *extra], "set": "main:d7=0"}


def sweep(tmp, prog, case, window, limit):
    code, ref = S.session(prog, ["%d quit" % limit], 0, tmp, case + "-ref")
    frames = max(ref["H"]) if ref and ref["H"] else 0
    S.check(frames >= 20 and len({h[0] for h in ref["H"].values()}) == len(ref["H"]), "%s: the reference run has %d frame barriers with distinct states (exit %d)" % (case, frames, code))
    for phase in range(2):
        plan, t = [], 1 + phase
        while t + window < frames - 1:
            plan += ["%d snap 1" % t, "%d restore 1" % (t + window - 1)]
            t += window
        plan.append("%d quit" % (frames - 1))
        _, obs = S.session(prog, plan, 0, tmp, "%s-sweep%d" % (case, phase))
        ok = obs is not None and len(obs["S"]) == len(plan) - 1 and all(" ok" in x for x in obs["S"])
        S.check(ok, "%s sweep %d: every snapshot and restore succeeded (%d operations)" % (case, phase, len(obs["S"]) if obs else 0))
        if obs:
            S.consistent(obs, ref, "%s sweep %d" % (case, phase))
    return ref, frames


def main():
    with tempfile.TemporaryDirectory(prefix="scd-native-snap-") as tmp:
        tmp = pathlib.Path(tmp)
        ring = build(tmp, "ring")
        ref, frames = sweep(tmp, ring, "ring", 4, 200)
        for case, limit in (("cdda_repeat", 160), ("bram", 160)):
            sweep(tmp, build(tmp, case), case, 5, limit)

        at = frames // 2
        S.session(ring, ["%d snap 1" % at, "%d dump 1 %s" % (at, tmp / "ring.scd"), "%d quit" % (at + 1)], 0, tmp, "dump")
        base = (tmp / "ring.scd").read_bytes()
        sec = S.sections(base)
        S.check(SEC_NATIVE in sec and sec[SEC_NATIVE][1] > 8192, "the state carries the native-firmware section (%s)" % (sec.get(SEC_NATIVE),))
        _, other = S.session(ring, ["2 slurp 1 %s" % (tmp / "ring.scd"), "3 restore 1", "%d quit" % (frames - 1)], 0, tmp, "load")
        S.check(other is not None and len(other["S"]) >= 1 and " ok" in other["S"][-1] and max(other["H"]) >= frames - 2, "a separate process loads the state and runs on (%s)" % (other["S"] if other else None))
        S.consistent(other, ref, "a separate process continues as the reference")

        # Offsets inside the section: schema, 15 boot words, read_since, 4 queue entries, then the drive words (scd_native_state_visit order).
        words = 4 + 15 * 4 + 8 + 4 * 12
        for label, offset in (("section schema", 0), ("main bootstrap phase", 4), ("request queue head", words), ("TOC track", words + 11 * 4), ("ring head", words + 23 * 4), ("volume", words + 29 * 4)):
            data = bytearray(base)
            struct.pack_into("<I", data, sec[SEC_NATIVE][0] + offset, 0x7FFFFFFF)
            path = tmp / "bad.scd"
            path.write_bytes(S.sha_fix(data))
            _, obs = S.session(ring, ["4 slurp 3 %s" % path, "5 validate 3", "5 restore 3", "9 quit"], 0, tmp, "bad")
            texts = [x for x in obs["S"] if "validate 3" in x or "restore 3" in x] if obs else []
            S.check(len(texts) == 2 and all("values the console cannot have" in x for x in texts), "refused (%s): %s" % (label, texts))
            S.check(all(v[0] == ref["H"][k][0] for k, v in obs["H"].items() if k in ref["H"]), "refused (%s): the machine is unchanged" % label)
        data = bytearray(base)
        flags = struct.unpack_from("<H", data, 12)[0]
        struct.pack_into("<H", data, 12, flags & ~0x40)
        (tmp / "flag.scd").write_bytes(S.sha_fix(data))
        boot = build(tmp, "skip")
        for label, prog, path in (("a state without the native flag", ring, tmp / "flag.scd"), ("a state of another disc", boot, tmp / "ring.scd")):
            _, obs = S.session(prog, ["4 slurp 3 %s" % path, "5 restore 3", "7 quit"], 0, tmp, "foreign")
            texts = [x for x in obs["S"] if "restore 3" in x] if obs else []
            S.check(len(texts) == 1 and " ok" not in texts[0], "refused: %s (%s)" % (label, texts))
    print("%d failure(s)" % len(S.failures))
    return 1 if S.failures else 0


if __name__ == "__main__":
    sys.exit(main())
