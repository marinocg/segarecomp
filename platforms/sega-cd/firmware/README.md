# Segarecomp Sega CD native firmware (SEG-154)

The Sega CD / Mega-CD firmware ABI served natively: host C11 in the runtime (`platforms/sega-cd/runtime/scd_native.c`, entry table
`scd_native_abi.h`), operating on guest-visible state like the native GEMS driver (ADR 0291). No firmware code exists: nothing is recompiled,
interpreted or emulated for it; the game's IP, SP and modules are recompiled as always (ADR 0366, contract section 24).

**Status: boot, sub kernel, the CD-BIOS read path, CD-DA, backup RAM and the main boot-ROM library.** `segarecomp sega-cd build --cue <disc.cue> --firmware native ...` boots a disc
with no BIOS file: the main reset and the sub boot load the IP and SP from the disc through the real drive and decoder registers and run both
processors' application code (usercalls, level-2 processing, `_SETJMPTBL`, `_WAITVSYNC`). The sub kernel's level-4 drive and level-5 CDC processes
and the CD-ROM / CDC / status subset of `_CDBIOS` (DRVINIT, ROMREAD/ROMREADN/ROMREADE/ROMSEEK, ROMPAUSEON/OFF, MSCSTOP, CDBCHK, CDBSTAT, CDBTOCREAD,
FDRSET, CDCSTART/CDCSTOP/CDCSTAT/CDCREAD/CDCTRN/CDCACK, LEDSET, CDCSETMODE) serve a game's disc reads (ADR 0366 section 2.8). The CD-DA
selectors MSCPLAY, MSCPLAY1, MSCPLAYR, MSCPLAYT, MSCSEEK, MSCSEEK1, MSCSEEKT, MSCPAUSEON/OFF and the fader ramp FDRCHG play a disc's audio tracks
through the same drive process (ADR 0366 section 2.9). `_BURAM` (BRMINIT, BRMSTAT, BRMSERCH, BRMREAD, BRMWRITE, BRMDEL, BRMFORMAT, BRMDIR,
BRMVERIFY) works over the public backup RAM on-media format (`platforms/sega-cd/runtime/scd_native_bram.c`; the internal 8 KiB medium is the
`--backup-ram` machine input; ADR 0366 section 2.10), and `_mburam` over an external backup RAM cartridge (`--ram-cartridge`; ADR 0372). Scan, stand-by, tray, TOC write, P/Q subcode, `_CDBOOT` 0-5,
the return to the firmware and a reset of the sub alone are ADR 0368. 64 entries of the main boot-ROM library at `$280` work. The contract of the library, `_CDBIOS`, `_CDBOOT` and `_BURAM` was compared with original US 1.00 and 1.10 firmware on an independent emulator (ADR 0370; `docs/testing/sega-cd-native-firmware-reference.md`). The undocumented selectors and the
remaining library entries (system initialization, those without any public description) are not implemented: a call is the typed stop `firmware_fault` (class 1
documented-unimplemented, class 2 unknown selector, class 3 invalid request).

- `abi/inventory.json`: the firmware ABI inventory (entry points, jump-table slots, selectors of `_CDBIOS`, `_CDBOOT`, `_BURAM`, work areas, boot
  header, backup RAM format), each item with its public sources and its documentation / implementation / validation status.
- `tools/sega_cd_firmware_report.py check|report`: validates the inventory and produces the capability report (JSON or Markdown). It refuses to count
  a service as implemented without a test, or as validated without evidence.
- `tools/sega_cd_native_firmware_fixture.py` (with `tools/sega_cd_native_mainlib_fixture.py`) and the tests `sega_cd_native_firmware_test`,
  `_cdbios_`, `_services_`, `_cdda_`, `_bram_` (and `sega_cd_ram_cartridge_test`), `_mainlib_`, `_file_first_`, `_region_` and `_snapshot_test`: project-authored synthetic discs and the
  behavioural tests.

The disc's region chooses the firmware profile: US, Japan or Europe Model 1, Europe with 50 Hz timing; `--firmware-profile us-model2|jp-model2|eu-model2` asks for a Model 2 (ADR 0371).

A native build compiles the disc's files before the first run (file-first, ADR 0367), so a title usually needs one to three build rounds. Use
`--file-first off` only as a control.

Provenance: public documentation and open-source headers only; no BIOS image, disassembly, decompressed firmware or trace is an input. See ADR 0365
section 4 for the process and its limits (not a formal clean-room certification).
