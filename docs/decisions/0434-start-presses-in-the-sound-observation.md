# ADR 0434 · Genesis: the build looks for sound programs behind a menu

- Status: accepted
- Date: 2027-01-02
- Extends: ADR 0073 (sound programs found by running the game while it is built)
- Relates to: ADR 0336, which refused input as a way to find code in work memory. That decision stands.

## Context

The build runs a game for 600 frames without input and compiles every sound program that it uploads. A cartridge that opens with a menu
waits there with a small program, or an empty one, and uploads its real driver only after a button. The build then finished without a word,
and the game stopped at the first note.

## Decision

1. When the window ends and **exactly one** sound program was seen, the run goes on for at most the same time again, with Start held for 6
   of every 90 frames on the first pad.
2. It ends early at four programs, half of what the registry holds, or at any stop or fault. What ends it is not reported as
   the outcome of the window.
3. What is found goes the ordinary way: the program is materialized and the run begins again from reset, so the result does not depend on the
   worker count or on time.
4. No pad script, no option and no route of a player. ADR 0336 refused those because a build must not need a recording of play; a few
   presses of one button that every menu understands are the same for every game.

## Consequences

- A game with one sound program pays for up to 600 more frames in the last run of its build.
- A driver that is uploaded late but without input, within those frames, is found too; it was a stop at run time.
- A menu that wants another button is as before.
- Tests: the `smc` group of `genesis_z80_build_pipeline_test` has a program that waits for Start, and one whose second upload comes after the
  extension.
