# ADR 0421 · The six-button pad on Genesis and Sega CD

- Status: accepted
- Date: 2027-01-01
- Relates to: ADR 0149 (Sega CD input scripts), 0316 (session recordings), 0346 (input at frame boundaries), 0381 (settings kept with a game)

## Context

Both controller ports held a three-button pad. Fighting games and others that support X, Y, Z and Mode ran with half their buttons missing. A six-button pad cannot simply replace the old one: it answers a longer sequence, and some older
games read the port so often within a frame that they meet the later answers and misread them. That is what its Mode button was for.

## Decision

1. **One pad, in the shared controller device.** The protocol ([reference](../references/genesis-six-button-pad.md)) lives in the Genesis runtime. Sega CD programs reach the same device, so both consoles have it. The pad's state is a count of falls and
   the time of the last one, in guest time. A three-button port never changes it.
2. **Which pad a port has** is a property of the runtime, three-button when nobody says anything, so every existing headless run, recording and test stays what it was. `SEGARECOMP_GENESIS_PADS` (`auto`, `3`, `6`, or one per port: `6,3`) chooses it
   without a window.
3. **In the viewer the default is Automatic**: six buttons when the game's own header names them, three otherwise. Controls has a **Controller type** for each player, kept with the game, because a header can be wrong in both directions. A change
   acts at once.
4. **X, Y, Z and Mode can be bound like every other button.** Defaults: A, S, D and Q on the keyboard (Player 2: Y, G, H and T); left shoulder, top face button, right shoulder and left trigger on a gamepad. In a settings file from before, a default
   never takes an input the player already uses; that button then starts unbound. Holding both triggers still opens the rewind, unless both are bound to the game.
5. **Recordings say which pads they were made with.** A session file gets a line `pads 6 3` and a Sega CD input script the same line, only when a port has a six-button pad: files without it mean what they always meant. During a session the pads
   cannot be changed, and a replay plugs the recorded ones in.
6. **Save states** hold the count only while it is not zero, as extra bytes at the end of the controller section. Older states load as before. A state saved within a poll by this version is refused by older versions.
7. **Mods keep their eight buttons.** The mod interface is unchanged. While a mod changes the input, X, Y, Z and Mode go to the game as the player holds them.

## Consequences

- Games that look for the pad find it. Nothing has to be rebuilt by hand, but an installed game needs **Update** once, since the controller device is part of its program.
- The Sega CD viewer still drives Player 1 only. The experimental Segarecomp firmware's own joypad calls report the three-button buttons; a game that reads the port itself gets all of them.
- The evidence is the sequence of a well-known emulator and synthetic programs, not a console. No commercial game was run for this record.
