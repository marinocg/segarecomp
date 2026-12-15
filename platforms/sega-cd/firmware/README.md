# Segarecomp Sega CD firmware (SEG-154)

An independently authored replacement for the Sega CD / Mega-CD BIOS, executed generated-native through the existing BIOS-image profile
(ADR 0365). **Status: boot, sub kernel and CD-ROM services (SEG-154-T002..T004).** `segarecomp sega-cd build --cue <disc.cue> --firmware native ...` boots a disc with no BIOS file:
the main bootstrap and the sub kernel load the IP and SP from the disc and run both processors' application code (contract section 24). The sub kernel
runs the drive (level 4) and CDC (level 5) processes and the CD-ROM, CDC, status, LED and fader calls of `_CDBIOS` (contract section 24). CD-DA,
subcode, CDBOOT, backup RAM and the main boot-ROM library are not implemented yet: a call is the typed stop `firmware_fault`. Commercial discs boot
through the firmware (IP and SP placed, SP init run) and stop at their first boot-ROM library call.

- `abi/inventory.json`: the firmware ABI inventory (entry points, jump-table slots, selectors of `_CDBIOS`, `_CDBOOT`, `_BURAM`, work areas, boot
  header, backup RAM format), each item with its public sources and its documentation / implementation / validation status.
- `tools/sega_cd_firmware_report.py check|report`: validates the inventory and produces the capability report (JSON or Markdown). It refuses to count
  a service as implemented without a test, or as validated without evidence.

Provenance: public documentation and open-source headers only; no BIOS image, disassembly, decompressed firmware or trace is an input. See ADR 0365
section 4 for the process and its limits (not a formal clean-room certification).

## Building the image

The image (`segarecomp-scd-firmware.bin`), its manifest (`firmware.json`) and the generated `scd_firmware_identity.h` / `scd_firmware_image.inc` are
committed, so the product needs no cross toolchain. After changing `src/` or `link/`, run `python3 tools/sega_cd_firmware_build.py install` with
the Ubuntu 24.04 `gcc-m68k-linux-gnu` / `binutils-m68k-linux-gnu` packages; CI and CTest `sega_cd_firmware_image_test` rebuild it and require a
byte-identical result (skipped, never passed, where the toolchain is absent).

- `src/main/`: vectors, identification header, boot-ROM library table ($280-$3A0), main bootstrap.
- `src/sub/`: the sub kernel: vectors, the documented ABI page ($5E80-$5FFF), boot loader, usercall loop.
- `src/common/`: MC68000 arithmetic helpers and memory primitives (no C library is linked).
