# ADR 0426 · The six-button pad on Genesis, Sega CD and 32X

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
8. **The Segarecomp firmware (Sega CD without a BIOS) works with both pads.** It starts the game with both ports ready to be read (TH an output, high), as its own pad call leaves them; before, a game that did not set the direction itself saw
   neither the added buttons nor A and Start. READ_JOYPAD, DETECT_CONTROLLER and VBLANK_HANDLER give the right answer at any point of the sequence: when D3-D0 are all 1 with TH low the pad is late in it, and the directions stay as last read.
   Each call makes TH fall once, so a game that reads the pad right after one finds the sequence one step on, as after any other read.
9. **32X games use the same device** (ADR 0421), so they have the same pads: the window follows Controls and the cartridge's header, a run without one `SEGARECOMP_GENESIS_PADS`. A replay with `--pads` keeps three-button pads unless that
   variable says otherwise; its masks may now be up to `fff`.

## Consequences

- Games that look for the pad find it. Nothing has to be rebuilt by hand, but an installed game needs **Update** once, since the controller device is part of its program.
- The Sega CD viewer still drives Player 1 only. The firmware's pad call has one byte per pad, all eight bits used, so a game can read X, Y, Z and Mode only
  from the port itself, with and without a BIOS.
- The firmware keeps version 0.13.0: a new version needs the comparison with original firmware (ADR 0370) again, for which no original was at hand. That the originals leave the ports ready is inferred (they read the pads before they start a
  disc), not observed.
- The evidence is the sequence of a well-known emulator and synthetic programs, not a console. No commercial game was run for this record.
