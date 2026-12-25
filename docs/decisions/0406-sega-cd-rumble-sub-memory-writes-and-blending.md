# ADR 0406 · Sega CD: mod rumble, sub-memory writes and dither blending

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0329 (Sega CD mods), 0355 (rumble), 0377 (viewer effects), 0405

## Context

A Sega CD title can keep its whole game state on the second processor. A mod that offers what Genesis mods offer (a pause menu with options, rumble on a hit, a level choice) has to read that state every
frame and, when the player asks, change it. The Sega CD mod surface wrote main work RAM only, read sub PRG RAM only through main's window, had no rumble, and the viewer offered no picture effects.

## Decision

1. `memory.write.sub.prg_ram` (native, ABI 2 minor 8). Declared `sub.prg_ram` ranges with write access are written at the write phases, atomically with the callback, and hashed into the write stream.
   With this capability the declared sub PRG ranges are also read directly at any non-render phase. Both processors are stopped before the onset, so an access takes no guest time and synchronises
   nothing. A write is noted like a guest write, so a code image it changes is seen. The capability counts as guest-affecting.
2. `output.rumble` on the Sega CD (native): the Genesis contract of ADR 0355. A request is staged, committed with the callback and passed to the viewer; a fault, a restore or detach stops it.
3. The Sega CD viewer offers dither blending only (ADR 0377), fed with each composed frame's per-line state. The other effects are not offered: they are unproven on this console.

## Consequences

- A mod with this capability can break the game it changes, as with main work RAM. It is trusted native code that the user approves.
- Luau mods get neither service.
