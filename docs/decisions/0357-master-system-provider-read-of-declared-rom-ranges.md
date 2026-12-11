# ADR 0357: Master System provider read of declared ROM ranges (`z80.rom`)

- Status: accepted (SEG-147-T013). The Master System counterpart of [ADR 0321](0321-provider-read-of-declared-rom-ranges.md) (Genesis `m68k.rom`), for the authored widescreen of [ADR 0356](0356-master-system-authored-widescreen.md).
- Scope: ABI 2 minor 7 (the shared unreleased minor of ADR 0355 and ADR 0356; no separate bump). One appended enum value (`SEGA_SMS_SPACE_Z80_ROM`), one catalogue row (`memory.read.z80.rom`, id 7 like every memory read). No write access, no live-phase read, no Luau binding, no game-specific product code.

## Context

A Master System game keeps much of what a widescreen provider must reconstruct only in its cartridge: block mappings, per-block attributes, tile tables that the game reads directly through the mapper and never copies to RAM. A provider had no source for those bytes other than embedding them, and the patches repository never stores cartridge bytes.

Unlike a Genesis program, a generated Master System program already holds its whole effective cartridge image at run time (`sms_rom_data`: the mapper serves banked ROM reads from it). It is the image the program was compiled from, verified by digest, with typed edits and `bps-image` payloads applied.

## Decision

1. `[[memory]]` accepts `space = "z80.rom"` on the Master System, with the same rules as `m68k.rom`:
   - `access = "read"` only (`E_MEMORY_ACCESS`);
   - a non-empty `revision` (`E_MEMORY_REVISION`);
   - a non-empty length (`E_MEMORY_RANGE`);
   - the capability `memory.read.z80.rom` (`E_CAPABILITY_INCONSISTENT` without it).

   The sum of one revision's `z80.rom` lengths is at most 32768 bytes (`E_MEMORY_ROM_BUDGET`). This is a generic bound (two 16 KiB banks), not a game rule. The 16-range cap, canonical order and duplicate rules apply.
2. Offsets are byte offsets into the revision's effective image. They are not Z80 addresses: banking plays no part. At build time, a range outside the effective image is `E_MEMORY_RANGE` and no program is produced. The generated mod table carries the ranges with space id 3.

   No bytes are materialised: the scheduler reads the program's own image. Nothing enters the package, repository, catalogue or release.
3. At attach time, the scheduler refuses with `E_RANGE_DECLARATION`:
   - a `z80.rom` range with a write mode;
   - one that is empty or lies outside the machine's image;
   - one declared without `memory.read`;
   - a declared total over 32768 bytes.
4. `host->read` of `SEGA_SMS_SPACE_Z80_ROM`:
   - render phase only;
   - width 1 or 2, little-endian;
   - inside ONE declared range;
   - at most `SEGA_SMS_ROM_READS_MAX` (4096) reads and `SEGA_SMS_ROM_READ_BYTES_MAX` (8192) bytes per callback.

   Checks run in this order: capability, phase, width, range, budget. Every violation faults the callback (`capability`, `phase`, `range`, `budget`). A write to the space is `readonly` in a write phase (in `render` the phase check answers first).
5. Identity. The bytes are immutable and a pure function of the effective image, and the effective image digest is part of the variant identity. The ranges are part of the scheduler configuration digest.

   Reads happen in `render`, outside guest time. They read no clock, bank register or guest state. Save states, rewind and replay are unaffected, and no state data is added.
6. Old hosts refuse the package at the reader (unknown capability). Providers that do not name the capability are untouched.

## Consequences

The catalogue lists `memory.read.z80.rom` as `experimental` on the Master System and `unsupported` elsewhere; it is native only.

Evidence:
- the scheduler paths: `tests/sms_widescreen_test.cpp` `test_rom_reads`;
- the generated-native program, build refusal, package classes and `mod inspect`: `tests/mod_sms_rom_read_test.py` (fabricated cartridge).

The first user is the Sonic the Hedgehog widescreen package in the patches repository (SEG-147-T014).
