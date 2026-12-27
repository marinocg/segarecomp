# ADR 0412 · A fourth Saturn title, and widescreen for a 2D map

- Status: accepted
- Date: 2026-12-27
- Extends: ADR 0401 and 0402 (widescreen edges of a map), 0391 (the scheduler's lead), 0384 (map format)

## Context

Sonic 3D Blast (USA) draws its acts from a map of 32-dot blocks that it copies into a scroll layer as it moves, and its objects from windows
around the screen; only its special stage is 3D. Four things were missing.

1. **An edge is not always compared.** The title adds a margin to a coordinate and then compares the sum without sign, or masks it to 16 bits
   first. It counts the map in blocks: 39 dots more on a side are two blocks, not 39.
2. **A layer has an end.** The layer holds 16 blocks. Beside the 320 dots there is room for 64 dots on each side, and no more: beyond that the
   title would overwrite blocks that are still shown.
3. **The sound CPU starved.** An SH-2 may run up to 256 cycles ahead (ADR 0391). A running sound CPU was then given its next instruction at the
   moment the SH-2s had reached, not at its own, so it lost time whenever they were ahead. Here it stopped answering at all, and the
   title waited for it on a black screen.
4. **The pad was not read at first.** The title looks at bit 6 of the SMPC's status, which marks the first packet of the peripheral
   data. It was never set.

## Decision

1. `wide` also admits additions (`ADD Rm,Rn`, `ADD #imm,Rn`), `AND Rm,Rn` and `EXTU.W`. An instruction that writes the named register keeps
   what it computed; any other register keeps its value as before.
2. An edge may have a step, `per` (2 to 256): the register moves by `scale` for every *started* `per` dots. The limit of `scale` is
   ±1048576, for blocks in 16.16.
3. `machine.side` (optional, `0x1` to `0x200`) is the most dots the title can fill on one side. The hardware renderer shows no more than that
   in *Enhanced*; a wider choice shows black beside it.
4. A sound CPU that runs is due at its own time. One that was stopped wakes at the moment reached, as before.
5. Bit 6 of the peripheral status is set for the first packet and clear for the ones that follow.

Launchers before this change refuse a map with `per` or `machine.side`: the format is closed, and an older build would draw wrongly.

## Consequences

- With `sh2_side` 0, runs in four acts and one special stage (12,100 fields each) end in the same state with and without the edges.
- The title takes 84 edges: 72 for the acts and 12 for the special stage.
- In *Enhanced*, enemies and rings at the sides start to act a little earlier than on the console, because the title treats them as on the
  screen. The same button presses can therefore lead to another result than in 4:3.
- The two corrections of the machine hold for every title. `saturn_native_test` compares the speed of a sound CPU beside a busy SH-2 with the
  reference scheduler; without the correction that test fails.
- NiGHTS into Dreams, Panzer Dragoon and Cotton 2 were built and run again from power-on into play, with button
  presses that worked: 22,100 fields of the first and 15,100 of each of the others, without a stop. Their sound was not compared.
