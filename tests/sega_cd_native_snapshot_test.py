#!/usr/bin/env python3
"""SEG-154 (ADR 0366 section 2.12): snapshots of native-firmware programs. The host, the log format and the comparisons are tests/sega_cd_snapshot_test.py's: the machine is
compared with itself on another path through time, and never with the code under test's own tables.

  - cases `ring` (the boot, the level-4 / level-5 processes, a held ring), `cdda_repeat` (a music request replayed by the drive process) and `bram` (the _BURAM steps): snapshot
    and restore windows over the whole run, the firmware's own bootstrap included, leave every frame's state, picture, audio and RAM equal to a run that never restored;
  - a state saved in one process loads in another and continues as the reference;
  - impossible states with a correct digest - in the boot, the request queue, the TOC, the read ring, the music modes and inside _BURAM calls - are refused and leave the machine
    unchanged; a state without the section, or of another disc, is refused.
usage: sega_cd_native_snapshot_test.py <segarecomp> <cc> <source-root>
"""
import pathlib
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_snapshot_test as S  # noqa: E402  (same arguments)
from sega_cd_native_common import BramModel, backup_ram_tool  # noqa: E402

SEC_NATIVE = 20
SERVICES = S.ROOT / "tools" / "sega_cd_native_services_fixture.py"
FIXTURE = S.ROOT / "tools" / "sega_cd_native_firmware_fixture.py"


def build(tmp, case, fixture=FIXTURE):
    out = tmp / case
    subprocess.run([sys.executable, str(fixture), "build", "--case", case, "--out", str(out / "disc")], check=True, capture_output=True, text=True)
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


BOOT = "main_phase main_index main_result warm sub_phase sub_index int2_count read_phase read_lba read_count read_done read_offset read_last_pt sp_address sp_size sp_start boot_blocks".split()
DRIVE = ("queue_head queue_count busy sent last_fn ticks rs0 rs1 abs_msf rel_msf song report state expect expect_since led_mode led_manual led_ticks led_lit toc_phase toc_valid toc_track first_track last_track toc_end leadout toc_read_last toc_written rom_active rom_any rom_held reading rom_next "
         "rom_end ring_head ring_count last_header cur_header ring_gen hold_paused volume master_volume cdc_mode autoplay resume_lba resume_rest resume_plain sent_code msc_active msc_mode msc_track msc_armed "
         "drive_track fade_target fade_rate scan_paused standby_after pause_ticks standby standby_lba scd_mode scd_head scd_count scd_have_last scd_crc_errors scd_lost cbt_phase cbt_type cbt_buffer "
         "cbt_done").split()
CALL = "blocks initialized busy phase index carry sp a0 a1 d1 mode size start found_start found_size out_mask out_d0 out_d1 out_a0".split()


def layout():
    """Byte offset and width of every field of the section, in the documented order (ADR 0366 2.12)."""
    at, out = 4, {"schema": (0, 4)}
    def words(names):
        nonlocal at
        for name in names:
            out[name] = (at, 4)
            at += 4
    def octets(name, n):
        nonlocal at
        for j in range(n):
            out["%s_%d" % (name, j)] = (at + j, 1)
        at += n
    words(BOOT)
    at += 8                                                       # read_since
    words(["q%d_%s" % (j, f) for j in range(2) for f in ("fn", "a", "b")])
    words(DRIVE)
    words(["track_start_%d" % j for j in range(100)])
    octets("track_data", 100)
    words(["ring%d_%s" % (j, f) for j in range(6) for f in ("pt", "header")])
    octets("scd_q", 96)
    octets("scd_last", 12)
    words(["bram_" + name for name in CALL])
    octets("name", 12)
    octets("loaded", 128)
    octets("dirty", 128)
    octets("media", 8192)
    words(["mburam_" + name for name in CALL])                    # _mburam (ADR 0372); the cartridge's blocks follow only inside a call
    octets("mburam_name", 12)
    octets("subcode", 128)
    return out, at


FIELDS, SECTION_BYTES = layout()


def field(data, name):
    at, width = FIELDS[name]
    return int.from_bytes(data[S.sections(data)[SEC_NATIVE][0] + at:][:width], "little")


def forged(tmp, prog, ref, where, base, cases):
    """Each case changes the named fields of a real state, recomputes the file's digest and must be refused, the machine unchanged."""
    start = S.sections(base)[SEC_NATIVE][0]
    for label, change in cases.items():
        data = bytearray(base)
        for name, value in change.items():
            for item in ["loaded_%d" % j for j in range(128)] if name == "loaded_all" else [name]:
                at, width = FIELDS[item]
                data[start + at:start + at + width] = value.to_bytes(width, "little")
        if bytes(data) == base:
            S.check(False, "%s: %s changes nothing" % (where, label))
            continue
        path = tmp / "bad.scd"
        path.write_bytes(S.sha_fix(data))
        _, obs = S.session(prog, ["4 slurp 3 %s" % path, "5 validate 3", "5 restore 3", "9 quit"], 0, tmp, "bad")
        texts = [x for x in obs["S"] if "validate 3" in x or "restore 3" in x] if obs else []
        S.check(len(texts) == 2 and all("values the console cannot have" in x for x in texts), "%s: refused (%s): %s" % (where, label, [x.split(" ", 4)[-1][:60] for x in texts]))
        S.check(obs is not None and all(v[0] == ref["H"][k][0] for k, v in obs["H"].items() if k in ref["H"]), "%s: refused (%s): the machine is unchanged" % (where, label))


def main():
    with tempfile.TemporaryDirectory(prefix="scd-native-snap-") as tmp:
        tmp = pathlib.Path(tmp)
        ring = build(tmp, "ring")
        ref, frames = sweep(tmp, ring, "ring", 4, 200)
        programs = {}
        for case, limit in (("cdda_repeat", 160), ("bram", 160)):
            programs[case] = build(tmp, case)
            sweep(tmp, programs[case], case, 5, limit)
        for case, limit in (("subcode", 200), ("restart", 200), ("toc_mixed", 120)):   # level 6 and the Q queue; the three returns to the firmware; a TOC half the program's, half the disc's
            sweep(tmp, build(tmp, case, SERVICES), case, 5, limit)

        at = frames // 2
        S.session(ring, ["%d snap 1" % at, "%d dump 1 %s" % (at, tmp / "ring.scd"), "%d quit" % (at + 1)], 0, tmp, "dump")
        base = (tmp / "ring.scd").read_bytes()
        sec = S.sections(base)
        S.check(SEC_NATIVE in sec and sec[SEC_NATIVE][1] == SECTION_BYTES, "the state carries the native-firmware section (%s)" % (sec.get(SEC_NATIVE),))
        _, other = S.session(ring, ["2 slurp 1 %s" % (tmp / "ring.scd"), "3 restore 1", "%d quit" % (frames - 1)], 0, tmp, "load")
        S.check(other is not None and len(other["S"]) >= 1 and " ok" in other["S"][-1] and max(other["H"]) >= frames - 2, "a separate process loads the state and runs on (%s)" % (other["S"] if other else None))
        S.consistent(other, ref, "a separate process continues as the reference")

        forged(tmp, ring, ref, "ring", base, {
            "section schema": {"schema": 2}, "unknown bootstrap phase": {"main_phase": 17},
            # the two bootstraps
            "main bootstrap not finished while the game runs": {"main_phase": 12}, "sub bootstrap not finished while the game runs": {"sub_phase": 5},
            "a finished bootstrap with another boot result": {"main_result": 0x8002}, "a boot read that did not finish": {"read_phase": 1}, "blocks that do not follow from the SP": {"boot_blocks": 9},
            "an SP table outside the SP": {"sp_start": 0x7000}, "a copy that stopped short": {"sub_index": 1},
            # the request queue
            "queue head": {"queue_head": 2}, "a queued selector that is never queued": {"queue_count": 1, "queue_head": 0, "q0_fn": 0x81}, "a queued read outside any disc": {"queue_count": 1, "queue_head": 0, "q0_fn": 0x17, "q0_a": 449850, "q0_b": 0},
            "a queued play of track 100": {"queue_count": 1, "queue_head": 0, "q0_fn": 0x12, "q0_a": 100, "q0_b": 0}, "busy against what runs": {"busy": 1 - field(base, "busy")}, "the kernel's own TOC read that is not busy": {"toc_phase": 2, "busy": 0, "last_fn": 0xFFFF},
            # the TOC
            "a TOC read for a program that keeps CDBCHK busy": {"toc_phase": 2, "busy": 1}, "a TOC without tracks": {"first_track": 0}, "a written TOC that is none": {"toc_written": 2}, "a lead-out before the first track": {"leadout": 0}, "a track the TOC does not have": {"track_start_40": 5},
            # the data read
            "a hold without a read": {"rom_active": 0, "rom_held": 1}, "more blocks than the hold allows": {"ring_count": 4}, "a ring block without a header": {"ring_count": 1, "ring_head": 0, "ring0_header": 0x00990001},
            "a bounded read past its end": {"rom_active": 1, "rom_any": 0, "rom_held": 0, "rom_next": 20, "rom_end": 18}, "Mode 2 decoding": {"cdc_mode": 1}, "a prepared block without a header": {"reading": 1, "cur_header": 0},
            # music and fader
            "a repeat of track 100": {"msc_active": 1, "msc_mode": 2, "msc_track": 100}, "a one-track mode without music": {"msc_active": 0, "msc_mode": 1}, "volume": {"volume": 0x10000}, "a drive command this layer never sends": {"sent": 5},
            # the status _CDSTAT shows, the LEDs
            "a drive state that does not exist": {"state": 2}, "LEDs that are not the mode's": {"led_lit": field(base, "led_lit") ^ 1}, "a blink past its period": {"led_ticks": 30}, "a report that does not exist": {"report": 3},
            "a request with no such end": {"expect": 8},
            # scan, stand-by, subcode, _CDBOOT
            "a stand-by delay outside CDBPAUSE's range": {"standby_after": 100}, "stand-by without music": {"standby": 1, "msc_active": 0}, "a subcode mode that does not exist": {"scd_mode": 4},
            "queued subcode never received": {"scd_count": 1, "scd_have_last": 0}, "a subcode queue past its end": {"scd_head": 8}, "a disc type that does not exist": {"cbt_type": 9},
            "a disc check that has copied all and goes on": {"cbt_phase": 6, "cbt_done": 2048}, "an odd disc-check buffer": {"cbt_buffer": 0x10001},
            # _BURAM
            "a backup RAM call without backup RAM": {"bram_blocks": 128, "bram_initialized": 1, "bram_busy": 4, "bram_phase": 2, "loaded_all": 1}, "a call before BRMINIT": {"bram_busy": 2, "bram_initialized": 0}})
        # ---- during the boot: the CD layer and the backup RAM service do not exist yet ----
        S.session(ring, ["3 snap 1", "3 dump 1 %s" % (tmp / "boot.scd"), "4 quit"], 0, tmp, "bootdump")
        early = (tmp / "boot.scd").read_bytes()
        S.check(field(early, "sub_phase") < 11, "a state of frame 3 is inside the bootstrap (main phase %d, sub phase %d)" % (field(early, "main_phase"), field(early, "sub_phase")))
        forged(tmp, ring, ref, "boot", early, {
            "a CD layer before the sub program": {"volume": 0x400}, "a backup RAM service before the sub program": {"bram_initialized": 1}, "the sub ahead of the handshake": {"sub_phase": 10},
            "the game entered during the boot": {"main_phase": 16, "main_index": 0x8000, "main_result": 1}, "video cleared by a cold start": {"main_phase": 6, "main_index": 0}, "a boot read of another block": {"read_lba": 7}, "a read that has read more than it asked": {"read_done": 600}})
        # ---- inside _BURAM calls: every state of the run that is in a call, then that call's fields contradicted one at a time ----
        bram = programs["bram"]
        S.session(bram, [line for k in range(2, 43) for line in ("%d snap 1" % k, "%d dump 1 %s" % (k, tmp / ("bram%d.scd" % k)))] + ["44 quit"], 0, tmp, "bramdump")
        inside = {}
        for k in range(2, 43):
            path = tmp / ("bram%d.scd" % k)
            if path.exists() and field(path.read_bytes(), "bram_busy"):
                data = path.read_bytes()
                inside.setdefault((field(data, "bram_busy") - 1, field(data, "bram_phase")), data)
        S.check(len(inside) >= 1, "states inside _BURAM calls, as (selector, phase): %s" % sorted(inside))
        _, bref = S.session(bram, ["38 quit"], 0, tmp, "bramref")
        # A frame barrier rarely falls inside a call, so the other phases are built here from the independent format model: each must first be accepted, then contradicted.
        model = BramModel(backup_ram_tool.formatted_empty())
        model.append("OLDER______", 0, bytes(128))
        before = bytes(model.b)
        model.append("SAVE_A_____", 0, bytes(range(128)))
        real = next(iter(inside.values()))
        def state(fn, phase, name, media, **fields):
            data = bytearray(real)
            start = S.sections(real)[SEC_NATIVE][0]
            values = {"bram_blocks": 128, "bram_busy": fn + 1, "bram_phase": phase, "bram_index": 0, "bram_carry": 0, "bram_out_mask": 0, **fields}
            for name_, value in values.items():
                at, width = FIELDS[name_]
                data[start + at:start + at + width] = value.to_bytes(width, "little")
            for first, blob in (("name_0", name.encode() + b"\0"), ("loaded_0", b"\1" * 128), ("media_0", media)):
                data[start + FIELDS[first][0]:start + FIELDS[first][0] + len(blob)] = blob
            return S.sha_fix(data)
        built = {(4, 3): state(4, 3, "SAVE_A_____", before, bram_mode=0, bram_size=2, bram_start=3, bram_index=1, dirty_3=1),
                 (4, 4): state(4, 4, "SAVE_A_____", before, bram_mode=0, bram_size=2, bram_start=3, bram_index=2, dirty_3=1, dirty_4=1),
                 (4, 7): state(4, 7, "SAVE_A_____", bytes(model.b), bram_mode=0, bram_size=2, dirty_126=1, dirty_127=1),
                 (5, 7): state(5, 7, "SAVE_A_____", before, dirty_126=1, dirty_127=1),
                 (8, 5): state(8, 5, "SAVE_A_____", bytes(model.b), bram_mode=0, bram_size=2, bram_found_start=3, bram_index=1),
                 (3, 6): state(3, 6, "SAVE_A_____", bytes(model.b), bram_mode=0, bram_found_start=3, bram_found_size=2, bram_index=1, bram_out_mask=3),
                 (7, 6): state(7, 6, "*\0\0\0\0\0\0\0\0\0\0", bytes(model.b), bram_index=1)}
        for key, data in built.items():
            (tmp / "good.scd").write_bytes(data)
            _, obs = S.session(bram, ["4 slurp 3 %s" % (tmp / "good.scd"), "5 validate 3", "6 quit"], 0, tmp, "good")
            S.check(obs is not None and any("validate 3 ok" in x for x in obs["S"]), "a possible state inside _BURAM selector %d phase %d is accepted (%s)" % (*key, obs["S"][-1:] if obs else None))
        inside.update(built)
        for (fn, phase), data in sorted(inside.items()):
            changes = {"a phase the selector does not have": {"bram_phase": 5 if fn != 8 else 3}, "a selector that does not exist": {"bram_busy": 10}, "a dirty reserved block": {"dirty_0": 1},
                       "a written block outside a write": {"dirty_5": 1} if phase < 3 else {"bram_phase": 2}, "a result from a call that still loads": {"bram_out_mask": 15, "bram_phase": 1}, "a terminator in the name": {"name_11": 1}, "a medium of another size": {"bram_blocks": 256}}
            if phase == 1:
                changes["blocks loaded out of order"] = {"loaded_126": 1, "loaded_3": 0}
            else:
                changes["a medium only partly loaded"] = {"loaded_7": 0} if fn not in (0, 1, 6) else {"loaded_7": 1}
            if phase in (3, 4, 5, 6):
                if phase != 4:
                    changes["a result from a call that still works"] = {"bram_carry": 1}
                changes["an index past the file"] = {"bram_index": 4000}
                changes["a directory that does not decode"] = {"media_%d" % (126 * 64 + j): 0xA5 for j in range(64)}
                changes["a file count that contradicts the directory"] = {"media_%d" % (127 * 64 + 0x18 + j): (0, 9)[j & 1] for j in range(8)}
            if (fn, phase) in ((4, 3), (4, 4)):
                changes["a file start that is not the next free block"] = {"bram_start": 4}
                changes["a file larger than the free space"] = {"bram_size": 126, "bram_index": 126 if phase == 4 else 0}
            if (fn, phase) == (4, 4):
                changes["a commit before all the data"] = {"bram_index": 1}
            if (fn, phase) in ((8, 5), (3, 6)):
                changes["a file position the directory does not have"] = {"bram_found_start": 2}
                changes["a mode the file does not have"] = {"bram_mode": 0xFF}
            if phase == 7:
                changes["nothing left to write"] = {"dirty_126": 0, "dirty_127": 0}
                changes["a free counter that contradicts the directory"] = {"media_%d" % (127 * 64 + 0x10 + j): (0, 3)[j & 1] for j in range(8)}
            forged(tmp, bram, bref, "_BURAM selector %d phase %d" % (fn, phase), data, changes)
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
