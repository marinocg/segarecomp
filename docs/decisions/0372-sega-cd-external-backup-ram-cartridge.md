# ADR 0372: Sega CD - the external backup RAM cartridge

- Status: Accepted (SEG-154). Adds a machine device, the native firmware's `_mburam` and the launcher's cartridge file. Corrects ADR 0366 section 2.10, choices 4, 5 and 8, for `_BURAM` too.
- Sources: the emulator Genesis Plus GX (`core/cd_hw/cd_cart.c`: decode and registers; behaviour restated, no code copied), Sega's technical bulletins (the main processor owns the cartridge and serves it
  through `_mburam`; BRMINIT, carry clear, says that it is there), the public format sources of ADR 0366 section 2.10.
- Method: ADR 0370's. `tools/sega_cd_reference_cart_check.py` runs project-written discs under the operator's original BIOS on the emulator and under the native firmware, each with the same cartridge image.
  No BIOS code was read; every statement below about an original is an input and an output. The device's decode is the emulator's, so agreement on it is no hardware evidence.
- The firmware version is 0.12.0: a slot, the display strings and the full-medium rule changed, and the native snapshot section has schema 5.

## 1. The device

- A machine input: `--ram-cartridge <file>`, and `--ram-cartridge-out <file>` for its contents after the run. The file is the memory, byte for byte: 16, 32, 64, 128, 256 or 512 KiB. Any other size is refused
  before the guest runs (exit 22). `sega-cd build` takes `--ram-cartridge` for its passes. Without the option nothing changes: the slot is open bus, with an original BIOS and with the native firmware.
- `$400000`-`$5FFFFF`: the identification, n for 8 KiB x 2^n. `$600000`-`$6FFFFF`: the memory, mirrored by its size. `$700000`-`$7FFFFF`: the write-protect register; bit 0 lets writes through; it reads back
  and is 1 at power-on. All three are on the odd byte lane: an even byte reads `$FF` and its write does nothing, a word is `$FF` and the byte.
- 8 KiB (n = 0) is not offered: the emulator uses 0 for "no cartridge", although an original firmware accepts it.
- The original sees an empty slot as "bit 7 of the identification is set".

## 2. `_mburam`

`$FFFDAE` (the megadev headers' address; observed). The call is `_BURAM`'s: D0.W 0 to 8, the same registers, the same format, for every size from 8 to 512 KiB. Observed on ten originals (US, Japanese, European, models
1 and 2, CDX):

- BRMINIT answers D0.W = the size in `$1000` units, and leaves the cartridge write-protected. Writing calls enable it only while they write.
- The footer decides. One of the first three long words of `RAM_CARTRIDGE___` must be there and the format name must be made of `A-Z 0-9 _`, or the medium is unformatted (D1.W = 1); then the name `SEGA_CD_ROM`
  and its 0 decide between Sega's format and another one (D1.W = 2). The version bytes and the volume name do not count.
- The display string at A1, 12 bytes: BRMINIT leaves the format's name, `UNFORMAT___` or `NOT_EXIST__`; BRMSTAT leaves `SEGA_CD_ROM`, or nothing when a counter is lost.
- BRMSTAT reads the counters of an unformatted medium too (0 and 0 on a blank one).
- The free counter may become -1: the second file of a pair needs no new directory block, so a file as large as the free count fits. BRMSTAT shows 0 then. An overwrite gets the free blocks and the old file's, not a
  directory block the deletion would free.
- A file of 256 blocks and more can be written, found, read and verified (deleting in front of it is another matter, section 3). BRMWRITE needs D1 = 0 (documented); with anything else an original writes a damaged directory. The native firmware ignores D1.
- Without a cartridge: BRMINIT carry set, D0.W = 0, D1.W = 0; BRMSTAT carry clear, D0.W = 0; BRMDIR carry clear and no file; every other selector carry set (BRMVERIFY with D0.W = 0).

These rules hold for `_BURAM` and the internal memory as well, and replace what ADR 0366 2.10 had chosen without an observation: the display string (choice 5), the classification (choice 4) and the admission (choice 8).

The native service is one implementation over two media (`scd_native.c`). A 512 KiB cartridge is not read whole: a call loads the footer, then the directory the footer describes, then the blocks its work reads.
Steps, typed faults (nested call, before BRMINIT, bad flag, no blocks, unknown selector) and the rule that nothing is written to a medium whose counters contradict its directory are those of ADR 0366 2.10.

## 3. Where the native firmware differs on purpose

| case | original | native |
| --- | --- | --- |
| a delete or overwrite in front of a file of 256 blocks or more | the later file's data is not moved, or a later position is wrong (seen on six versions; the bulletins tell developers to keep files under 256 blocks) | the medium stays right |
| reading files after BRMINIT said "no Sega format", or after BRMSTAT lost a counter | goes on and finds them | carry set |
| BRMDIR with an unreadable directory block | lists what it decoded | carry set |
| BRMREAD of a file with an undecodable block | carry set, the data already copied | carry set, the buffer untouched |
| the empty half of the last directory block | keeps the deleted entry | zeros |

## 4. Snapshots

A machine with a cartridge carries section 21 (`CART`, flag `$0080`): size, write-protect register, memory. Presence and size are part of what a state belongs to: it is refused by a machine without a cartridge or
with another size, and the other way round. The native section (schema 5) has `_mburam`'s call, and inside one the blocks it holds; it is judged like a `_BURAM` call. As with the internal backup RAM, restoring a
state changes only the memory of the running machine, never a file.

## 5. The launcher

- Off by default. One row on the game's Advanced page, for the game and its mods (`library.json`, `ram_cartridge`, written only when on).
- The file is `ram-cartridge.bin` beside `backup-ram.bin` (a mod has its own), under the same rules (ADR 0252): created formatted (128 KiB) when missing, any supported size accepted unchanged, anything else refused and
  never replaced; a clean exit stores it by rename and keeps `.prev`; any other end keeps the previous one; counted and protected as the player's data.
- **Recordings name their cartridge.** A cartridge is hardware the game sees. With the setting on, a recording starts from a *freshly formatted* cartridge of the player's capacity (a scratch file, never the player's, no save data goes into the recording) and the input script carries `ram-cartridge <bytes>` between its header and first event. The program refuses to record on a cartridge that is not blank (exit 26), and runs a script that names a cartridge only with a blank one of that capacity (exit 23: `ram_cartridge_required`, `ram_cartridge_size`, `ram_cartridge_not_blank`, or `bad_cartridge` for a malformed declaration). The launcher gives a replay the machine its recording names, whatever the setting says now, and never exports it. A script without the line declares none: recordings of earlier releases replay without a cartridge, as before (a hand-written script run with `--ram-cartridge` from the command line is the caller's choice, as before). A program of an earlier release cannot read the line (it refuses the script), and the launcher does not record or replay with a cartridge on a program whose `--describe` lacks `input_script_cartridge`. A recording of a session on the player's *own* cartridge contents is not supported: it would need the saves inside a distributable file.
- `import_ram_cartridge` copies a cartridge between two firmware versions of one disc, whole, and keeps a replaced one as `ram-cartridge.kept-<n>.bin`.
- A program prepared by an earlier release does not know the option and stops with status 2 before the guest runs; the launcher says to prepare the game again.

## 6. Not shown

No retail cartridge and no commercial game was used. The decode (mirrors, the width of the write-protect area) and the state of the write-protect register at power-on rest on one emulator. ROM cartridges, and booting from a cartridge
(mode 1), are out of scope.
