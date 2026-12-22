# ADR 0381 · `segarecomp saturn build`: a title from its disc, firmware and map

Accepted.

## Question

The Saturn pipeline had separate generators, a runner and CMake options. How does a user, or
the launcher on their behalf, make a program from a disc they own?

## Decision

1. **One command, following `sega-cd build`** (ADR 0205): the disc (CHD, CUE/BIN or ISO), the
   firmware, a recompilation map, a compiler and the installed runtime sources go in; a
   program, the data track as 2048-byte blocks, `status.json` and a log come out. Progress
   uses the same `@stage` and `@result` lines, so the launcher needs no second protocol.
2. **The build never runs the title.** The first pass runs only the map's isolated
   derivations; the second uses their outputs. No capture is an input.
3. **Identity is checked before anything is generated.** The digest of the data track, not
   its container, selects the map. A map for another disc or firmware is refused by name.
4. **The map states the console.** `machine` holds the area code and the two opt-in runtime
   assumptions a title may need. The user is not asked.
5. **The program describes itself** (`--describe`), so the launcher can check that it was
   built from the files it has. A new save file starts as formatted backup RAM.
6. **The viewer is the shared in-game host** (`libs/viewer`, ADR 0120), compiled with the program
   like every other console's. `display.hpp` is the Saturn adapter: it converts a finished field to
   RGB, maps the shared controls to the pad, paces fields and shows a stop. The host gained a
   `saturn` control set: X, Y, Z, L and R, with the analog triggers bindable as buttons (so the
   two-trigger rewind chord is off here). A press lasts at least four fields, because a program
   slower than the console would otherwise shorten a quick tap until the title misses it. Save
   states, rewind and reset are shown as unavailable: the machine has no snapshot or proven reset.

7. **The generated C carries code, not the disc.** A position-independent image keeps the
   instruction word at each admitted offset and one bit saying it is one; one table maps a
   word to its shared body. The bytes of a disc file, which binding compares with memory, are
   read from the verified data track instead of being compiled in.

## Consequences

- The fixture builds from all three containers to the same behaviour, and refuses another
  disc, firmware, an invalid map and an output given as an input.
- One commercial title builds from its CHD in about 90 seconds on a 16-thread machine
  (aggregate) and reproduces the reference run's Work RAM digests.
- **Known limits.** The runtime schedules every bus access exactly and runs that title at
  about a fifth of console speed on the same machine; ADR 0383 brings it above full speed. Sound programs execute, but the
  sound chip's output is not synthesised, so a program is silent.
