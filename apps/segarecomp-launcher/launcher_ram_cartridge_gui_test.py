#!/usr/bin/env python3
"""ADR 0372: the backup RAM cartridge setting of a Sega CD game on the real window (SDL dummy driver), with the program double and fixtures of launcher_parity_gui_test.py.

usage: launcher_ram_cartridge_gui_test.py <Segarecomp> <fake_segarecomp> <fake_game> <fake_scd_program>
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import launcher_parity_gui_test as P  # noqa: E402

PLAY = ["play", "frames 4", "wait_play_end", "frames 10", "expect playing=0"]


def main(argv):
    r = P.Report()
    with tempfile.TemporaryDirectory(prefix="launcher-cart-") as tmp:
        tmp = pathlib.Path(tmp)
        c = P.Case(*argv[:4], tmp, None)
        log = tmp / "run-args.txt"
        env = {"FAKE_SCD_ARGS": str(log), "FAKE_SCD_WRITE_SAVE": "1"}

        def session(name, script, extra=None):
            log.unlink(missing_ok=True)
            trace = c.run(P.START + P.open_game("sega-cd") + script + ["quit"], {**env, **(extra or {})})
            r.trace(name, trace)
            return trace, log.read_text() if log.exists() else ""

        _, args = session("off", ["build", "wait_idle", "frames 6", "expect can_play=1", "details_tab advanced", "frames 6", "expect scd_cartridge=Off.", *PLAY])
        cart = c.scd_dir() / "ram-cartridge.bin"
        r.ok("--backup-ram" in args and "--ram-cartridge" not in args and not cart.exists(), "off by default: no option, no file")

        trace, args = session("on", ["details_tab advanced", "frames 6", "scd_cartridge on", "frames 4", *PLAY])
        r.ok("--ram-cartridge\n%s\n" % cart in args and "--ram-cartridge-out\n" in args and any(line == "scd=cartridge_stored" for line in trace), f"on: the run gets the cartridge and it is stored: {trace}")
        data = cart.read_bytes()
        r.ok(len(data) == 0x20000 and data[100] == 0x5A and data[-32:-21] == b"SEGA_CD_ROM" and cart.with_suffix(".bin.prev").stat().st_size == 0x20000, "the game's write is in the file; the previous copy is kept")
        r.ok(c.games()["sega-cd"]["sega_cd"].get("ram_cartridge") is True, "the setting is in the library")

        trace, _ = session("a failed run", PLAY, {"FAKE_SCD_EXIT": "10", "FAKE_SCD_WRITE_SAVE": ""})
        r.ok(cart.read_bytes() == data and any(line == "scd=cartridge_kept" for line in trace), "a run that does not end cleanly changes nothing")
        trace, _ = session("an earlier release's program", [*PLAY, "expect failure=1"], {"FAKE_SCD_EXIT": "2"})
        r.ok(cart.read_bytes() == data, "a program that refuses the option changes nothing")

        _, args = session("recording", ["scd_record on", *PLAY], {"FAKE_SCD_RECORD": "segarecomp-input-script 1\n"})
        r.ok("--record-input" in args and "--ram-cartridge" not in args and cart.read_bytes() == data, "a recording runs without a cartridge")

        _, args = session("off again", ["scd_cartridge off", "frames 4", *PLAY])
        r.ok("--ram-cartridge" not in args and cart.read_bytes() == data, "off again: no option, the file stays")

        cart.write_bytes(data[:5000])
        trace, args = session("a damaged file", ["scd_cartridge on", "frames 4", "play", "frames 8", "expect modal=1"])
        r.ok("--backup-ram" not in args and cart.read_bytes() == data[:5000] and any(line == "scd=cartridge_refused" for line in trace), "a file of no supported size: the game is not started, the file untouched")
    for failure in r.failures:
        print("FAIL", failure)
    print(f"{r.checked} checks, {len(r.failures)} failure(s)")
    return 1 if r.failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
