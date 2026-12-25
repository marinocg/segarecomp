# ADR 0405 · Sega CD presentation providers can read the sub processor's memory

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0329 (Sega CD mods), 0358 (Sega CD presentation)

## Context

A widescreen provider draws beside the picture from the game's own level data. On the Sega CD a game often keeps that data with the sub processor: in PRG RAM, and in Word
RAM that the sub processor holds. A mod could read PRG RAM only through the main processor's 128 KiB window, which a game need not ever open, and could not read Word RAM the
main processor did not own.

## Decision

1. A new capability `frame.sub_ram` (ABI 2 minor 8, native providers) lets `render` read the declared `sub.prg_ram` ranges and ranges of a new read-only space
   `sub.word_ram`, at most 393216 bytes in all, from a host copy taken at the end of the frame.
2. The copy does not depend on who holds the bus: it is host memory, so nothing is synchronised and the guest cannot observe it. Word RAM is offered in 2M mode only; in 1M
   mode its reads report `SEGA_MOD_E_NOT_OWNER` without a fault.
3. There is no live read of `sub.word_ram` and no write of either space. Callbacks that can change the game see exactly what they saw before.

## Consequences

- A provider declines a frame it cannot derive; the capability gives it the data, not the proof that the data is what the frame shows.
- The copy costs a `memcpy` of the declared ranges per frame, only for packages that ask.
