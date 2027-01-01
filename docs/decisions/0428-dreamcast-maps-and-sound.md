# ADR 0428 · Dreamcast: recompilation maps and sound

- Status: accepted, still as an experiment
- Date: 2027-01-01
- Changes: ADR 0427 (points 1, 4 and 8: the tool, the file of roots and the stand-in for the sound driver are gone)
- Relates to: ADR 0421 (32X maps and the shared build), ADR 0383 (map envelope)

## Context

The experiment took its roots from a text file and had no sound: for one driver, known by name, the machine pretended that it ran. Two retail titles need five roots and copies between them, and both bring the same family of sound driver, in two versions.

## Decision

1. **A map like those of the other consoles**, [schema 1](../product/dreamcast-recompilation-map.md): no bytes of the game, closed and strict, made for one exact disc. The identity is the digest of the boot header and the boot program, because an image's own digest
   depends on its compression.
2. **`segarecomp dreamcast`** makes, checks and builds. What its build shares with `segarecomp 32x build` (object cache, compile, link, status) moved to `apps/segarecomp/program_build.cpp`.
3. **The sound processor's program is compiled ahead of time too, whole.** A driver is small (33 to 37 KiB) and keeps code, tables and variables side by side, so every word is translated as an instruction. Entering any word works, and nothing has to say which are code.
4. **Changed words stop.** A driver writes its variables into its own image. Each word is compared with the compiled one when it is written, and running one that differs is a typed stop.
5. **The processors take turns.** At every picture line of the SH-4 the sound side catches up, one sample at a time: timers, 128 ARM instructions, voices, effects. 128 is an estimate (512 cycles a sample, about four an instruction); the real number varies with
   memory use.
6. **The synthesizer is complete for what programs can set**: 64 voices (16-bit, 8-bit and the chip's 4-bit ADPCM, with its stream mode), envelopes, rate scaling, vibrato and tremolo, the filter with its own envelope, the 128-step effect processor with delay memory
   in sound memory, and the mixer. Its rules come from the published register description, the SCSP it descends from, and public descriptions of the chip.
7. **Sound always runs**, heard or not, so that a run is the same either way.

## What it showed

- Both titles run their own driver unchanged, with music and effects, in scripted play. The answers games wait for are now the driver's.
- The ARM translation agrees with QEMU on an authored program of 6,559 results. Misaligned loads, processor modes, interrupts and the stops are checked by authored cases from the data sheet.
- The ADPCM rules were checked on a long one-shot sample: decoded, it ends within 0.2% of zero after some 38,000 steps, which a wrong step table or nibble order does not.
- Sound takes an eighth of the processor time in the 3D title, most of it for the voices, and less in the other.
- A field of the 3D title takes 8.0 ms of processor time (median) and 38 ms at most, sound included, on the server core of ADR 0427; waits are still not passed over.
- Each read of the disc had opened the image and parsed its index again, a third of the time of the runs that were measured. An image now stays open.

## Consequences

- **Not compared with a console or a recording.** The speed of the filter's envelope, its resonance, and the output's 18-bit mode are the least certain.
- Not there: the chip's own DMA (a typed stop), MIDI, CD audio tracks.
- A driver that loads further code from another file is not covered by schema 1, which has one driver.
- Still no window or launcher entry (both since ADR 0429), memory card or saved state.
