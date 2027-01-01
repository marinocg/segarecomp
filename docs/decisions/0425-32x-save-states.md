# ADR 0425 · 32X save states and rewind

- Status: accepted
- Date: 2027-01-01
- Context: ADR 0278, 0279 (shared states and rewind), 0393 (Saturn), 0421 (32X).

## Decision

1. **A state is taken where a picture ends.** There every processor has reached the machine's clock and no access, slice or
   transfer is open. Going on from it ends in the same machine, picture and sound as never having stopped.
2. **The Genesis part is the Genesis snapshot**, unchanged, with its own checks and its sound devices. The adapter, both SH-2
   with their caches and devices, SDRAM, the frame buffers and the sound not yet handed over are the machine's own structures,
   packed as on Saturn. The packing is now one header both use (`state_pack.h`).
3. **Links are not saved.** They are made again when a state is loaded, like the 68000's exception handlers, which follow from
   the adapter's registers. Two runs at different addresses give the same bytes.
4. **A state belongs to one program and one layout of the runtime**: the cartridge, the code and the spaces of its map, and
   the size of every structure. Another build refuses it; the game's own save is kept. A mod or a newer map therefore does
   not take states along.
5. **Loading decides before it changes anything.** Checksum, every value used as an index or a length, and every clock that
   something would have to catch up with are checked on a copy.
6. **Battery memory is part of a state**, as on Genesis. Leaving after an earlier state was loaded writes that memory; the file
   of before stays as `cartridge.srm.prev`.
7. The shared viewer does the rest: quick state, five slots, Resume, and one rewind moment each half second. A run with
   `--pads` has none of them. Headless: `--save-state FRAME:FILE` and `--load-state FILE`.

## Evidence

- `s32x_build_test`: an authored cartridge goes on from a state to the same report, and byte for byte the same sound; equal
  states from two runs; damaged, cut, foreign and re-sealed wrong states are refused or do no harm.
- `s32x_viewer_states_test`: quick save and load in two processes, rewind taken and left, in the real window program. Each
  session ends in the machine of a headless run of as many frames.
- Locally, each of the four games with a map went on from two states to the same machine, picture and sound as without a stop.
  A capture took 2 to 2.6 ms on the development computer and a state 0.1 to 0.4 MB.
