# ADR 0378: Genesis viewer - an optional faster M68K clock

Accepted.

## Context

Games slow down when the 68000 does not finish a frame's work before the vertical blank. A generated program has the time to spare, but it charges the hardware's cycles faithfully, so it slows down in
the same places.

## Decision

1. `GenesisRuntime.m68k_cycle_ticks` is the number of master ticks one M68K cycle takes: 0 or 7 is the hardware, 6, 5, 4 and 3 are 117 %, 140 %, 175 % and 233 % of its speed. Any other value counts as 7.
   Whole ticks leave no remainder, so there is no new machine state and a save state made at one speed loads at any other.
2. Only the CPU's cycles change. The video, vertical and horizontal interrupt, Z80, FM, PSG and DMA schedules stay on the master clock. Music keeps its tempo and the game keeps its frame rate.
3. It is a player's choice: **Processor Speed** in the video menu (`system.cpu_speed`), Original by default, and never set by a package or by the program.
4. A recorded or replayed session always runs at the hardware's speed, so a session file does not depend on the setting. Headless programs do not read the setting.

## Consequences

This is the one entry of the Enhancements section that changes the game: work that did not fit now fits, and code that counts CPU cycles for a raster effect or a delay runs early. That is why it is off
by default and says so in the menu.
