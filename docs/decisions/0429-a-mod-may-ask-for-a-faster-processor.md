# ADR 0429 · A mod for two players may ask for a faster processor

- Status: accepted
- Date: 2027-01-01
- Amends: ADR 0378 (the faster M68K clock), 0427 (online play)

## Context

A co-op mod that lets two players go their own way makes the game run its world in two places. The console's processor does not always finish that in a frame, and the game skips frames: one in eight in a busy
act. The player's own Processor Speed option helps on one computer, but online it is off, because a setting of one computer would make the two machines differ, and nobody should have to find an option
to get what the mod promises.

## Decision

1. `SegaModPlayersApi::processor(percent)` asks for the main processor at no less than `percent` of its speed, 100 to 233. On Genesis that is a whole number of master ticks per cycle, as in ADR 0378: 140 is 5 of 7.
   Video, sound, interrupts and DMA keep their time.
2. It goes with `render.players`, not with a capability of its own: it is there for games that run two players' worlds. It is a call of the phases of a frame, never of `render`, and is committed with the callback.
3. **It is state.** It follows from the game alone, holds until it is asked for again, is saved and restored in the mod's section of a state, and ends with a reset, a fault or the mod. So both computers change
   it at the same instruction, and a frame that is run again runs as fast as before. The unused high half of the `started` byte holds it; a state without it reads as before.
4. The player's option stays as it is, off online and in recorded sessions. Where both are there the faster one counts.

## Consequences

- ADR 0378 said that no package sets the speed. That still holds for one player: the mod that asks should do so only while two players are in play.
- A game or mod that counts cycles for a delay or a raster effect runs early while it is on, as with the option. The mod's author has to check that.
- The change is part of the machine that both computers compare, so a mod that asks for it from something other than the game's state is found like any other mistake.
- An older build of the same minor lacks the entry: `size` tells. No release has had `render.players` yet.

## Evidence

`genesis_mod_state_tests` (the speed, the faster of two, save, restore, refusals, faults), `genesis_netplay_tests` (two machines whose mod changes the speed from frame to frame, with late and lost packets: equal byte for byte).
