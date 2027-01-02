# ADR 0433 · One program for a Saturn game on several discs

Accepted. Extends ADR 0384 (the map), 0389 (the build), 0390 (the launcher), 0393 (save states) and 0403 (mods).

## Question

A game on several discs was several games: a map, a program, a library entry and a save for each. At the end of a disc
the program showed a picture of the next one and nothing could follow. The programs are nearly the same one, compiled
again for every disc.

## Decision

1. **A map may name further discs** in `identity.discs`, in order, and a source may say which of them holds it
   (`"disc": 2`). The first disc stays the game's identity: its map, mods and saves are found by it. A build needs
   every disc of the map, checks each digest, and refuses others.
2. **Code is compiled once.** A program is bound to live memory by its bytes (ADR 0385), not to a disc, so a file that is
   on several discs is one source. The code of a further disc is kept in the program, as derived code is; that of the
   first is read from its track, as before.
3. **`segarecomp saturn build` takes `--disc` once for each disc.** The data track and the later tracks of disc *n* become
   `disc<n>.track` and `disc<n>.audio` beside the first. The discs are not merged: two discs may have different files of
   one name, and programs place reads by sector. Without a map, each disc's automatic map is made and they are joined.
4. **One disc is in memory.** It is read and its digest is checked when it is put in.
5. **Changing the disc is switching the console off and on with the other disc in it.** That is what the player of the
   console can do at any time, and every game of this kind starts from its save afterwards. Backup RAM and the console's
   settings stay. An open lid while the game runs is not modelled: the drive has no such state here.
6. **A mod decides when** (`disc.change`; ABI minor 10; `sega.disc`). Only knowledge of the title tells its request for a
   disc from any other picture, and ADR 0403 already gives that knowledge a place. The change happens after the callback
   ends well, `reset` runs again, and what the script remembers stays, so it can carry on from before the change.
7. **A save state knows its disc** (its number behind the machine's and the mod's part) and brings it back. Rewind crosses
   a change the same way.
8. **The launcher** takes the further discs from the library by their digests and says which one is missing.

9. **What the maps of five more titles asked of the runtime.** All of it holds without a map too:
   - A sound program that blanks out its own instructions with `NOP` runs on: the word is the same whatever stood
     there. A map no longer lists such places.
   - A sound processor that runs into cleared memory executes the zeros (`ORI.B #0,D0`), as it does when a game clears
     the sound RAM under a running driver.
     Once the first stack and first instruction are wiped too, it is lost: time passes, and nothing else, until the game
     resets it. A processor whose program is still there stops at unknown code as before.
   - `MAC` may read its operands from devices and empty space, one after the other, like any other load. The SMPC's
     registers stay refused.
   - A status flag of the SH-2's timer, DMA, serial port or watchdog that the program has read as one stays read until it
     is raised again. Another write in between, by an interrupt that writes all flags back, no longer makes the
     program's own write miss. Otherwise one processor takes the other's last "done" for the next one, and the two drift
     apart (Mednafen reference, not hardware-qualified).
   - The break controller's address, mask and data registers take half-word accesses (SH7604 manual): the firmware clears them
     so on a soft reset. Its system menu, which then opens, is a program no build covers yet.
   - "Play on with nothing changed" after that play has ended ends again at once. It used to read the range once more, and
     its sector then lay in front of the next file (Mednafen reference, not hardware-qualified).
   - A load from the cache's purge area (`40000000`) drops the line and gives ones, where it was a bus error.
   - A window whose line ends at `380` or beyond is no window on that line. Titles write `FFFF` (Mednafen reference, not
     hardware-qualified).
   - `wide` of a map also admits `SUB`: a program that computes the edges of its view once, for all its comparisons,
     needs two places instead of hundreds. Such a view follows a new window shape when the game next sets it up.
   - A sound program with more than 256 roots in a map is compiled in pages, as one without a map is.

## Consequences

- A program of a game on one disc and its states are unchanged.
- A game on several discs takes the space of all its discs. Equal sectors could be stored once; on the one title
  measured that saves 15 percent, which does not pay for another container.
- Tested by a made-up game on two discs: refusals, a change by a script, states across it, and a wrong file in place of
  the second disc.
