# ADR 0424 · Saturn builds without a recompilation map

Accepted. Changes ADR 0385 (a tie between images no longer refuses) and ADR 0389 (`--map` is optional, and a build
without one runs the title for a moment; decision 2 there still holds for a build with a map).

## Question

A Saturn title needs a recompilation map (ADR 0384) that somebody made for that disc. Genesis games need none:
they build in Compatibility (everything that could be code) or Optimized (what analysis found). Can a Saturn disc
nobody has looked at be built the same way, without an interpreter and without knowing the title?

## Decision

1. **The map is made from the disc.** `segarecomp saturn build` without `--map` writes `automatic.map.json`, an
   ordinary map that goes through the same checks as any other. Nothing in it is particular to a title. An official
   map stays the better choice where one exists.
2. **What every title shares comes from the firmware.** `platforms/saturn/firmware` holds a map of each supported BIOS
   alone: digests, offsets, addresses and derivations, no byte of it. Two versions exist, 1.00 (Japan) and 1.01a (US).
   Another version is refused by name.
3. **Every file is searched for functions** (`discover.hpp`). A guess is a whole function: its flow is followed to the
   end, and one illegal word, illegal delay slot, step out of the file or overlap of code and literals drops all of
   it. Starts come from a compiler's first instructions, from literals and tables that point at them once the file's
   load address is known (the one most of its own pointers agree on), and from what is left between functions.
4. **Two modes.** *Optimized* compiles what was found. *Compatibility*, the default without a map, also admits every
   other offset from which straight flow reaches a transfer. Data that reads as code costs size, never correctness: a
   compiled word runs only where the live word is the same.
5. **Sound programs are found by their vector table** (a stack, an entry and handlers that are MC68000 code, one of
   which returns with RTE) and compiled whole in both modes, in pages, because drivers jump through tables. The
   drivers blank out instructions of their own with NOPs, so a live NOP is accepted at every even address; one
   self-advancing operand they share gets its values as variants.
6. **Equal images are not ambiguous.** Overlays carry the same library code, and equal runs hold the same bytes, so
   the first match runs. One that did not compile the PC is passed over for the next, at most eight.
7. **Packed programs are met, not guessed.** Code that is on no file of the disc (packed on it, or written by the
   program) can only be compiled once somebody unpacked it, and the title does that itself. A program that stops on
   code it does not know can leave the memory it stopped in (`--found=DIR`). The build runs the title without a window
   or input for 2,400 fields, bounded by instructions and time as well, takes the unknown program around that place,
   compiles it like a file, and repeats. After a run without a stop it goes on with 4,800 fields in which Start, A and
   C are pressed in turn: most titles load what they play behind a menu. There are at most twelve runs (`--explore`),
   and no more once the second kind ends without a stop or a stop teaches nothing. A place execution entered is code
   for certain, so it is compiled as far as it runs even where a guess would be dropped, such as before text behind a
   call. This is how Sega CD builds find their modules (ADR 0255). What only a player reaches is left behind in play
   the same way, and the next build has it. The folder holds the title's memory: it is private to the player, never
   part of a map, and never published.
   A stop on a file of the disc whose words the program changed is learned too: the changed words of its found code,
   there and within 4 KiB, may have both values from then on (`variants`, now up to 256 in a code entry).
8. **Nothing is interpreted.** Running unknown memory from the table of instruction words would need no rebuild, and
   would be an interpreter, which ADR 0002 rules out. Unknown code stops the program, as before.
9. **What the wider set of titles needed of the machine**, each with a fixture test:
   - INTBACK takes a quarter of a millisecond and no longer one tick. A common library notes that it asked only after
     asking, and lost an answer that came first. Meanwhile the ports and the input registers answer. The length is an
     estimate, not measured on hardware.
   - A write to IREG0 that is neither *continue* nor *break* is only stored.
   - `defer_slot_irq` covers on-chip interrupts as well as external ones (SH7604 manual 4.6.1).
   - The SH-2 DMA controller drives 27 address lines, so a cache-through address is the same place.
   - A sound or reset-button command written while INTBACK is at work waits for its turn.
   - The bus controller's registers can be read as the 16 bits they are.
   - A transfer may start while the interrupt of the last one is still wanted and held off.
   - The chip keeps reading a VDP1 list that has no end, so a program that ends it meanwhile gets its answer.
   - Vertical cell scroll takes as many table entries a column as the VRAM cycle pattern has accesses.
   - The VDP1 clipping areas and local origin stay from one list to the next.
   - The two low bits of a VDP1 command link are no part of an address.
   - An SCU DMA level that the program starts can be enabled first and started later.
   - A write to the SH-2's reserved area 100 reaches the cache data array, as a read does.
   - The 4 MiB Extended RAM Cartridge, for a title that names both its memory and its identification port. A map says
     so with `ram_cartridge`. Its memory is part of a save state. Nothing is hardware-qualified here, and code that
     runs from the cartridge is not covered.

The launcher looks for a map first, as before. When there is none and the disc's area fits a supported BIOS, it asks for
that BIOS and offers the two modes on the game's settings page.


## Consequences

- Nine discs were built in both modes and ran 2,500 fields without a stop. The four that
  have a map ended on the same tick as their map build.
- Played with scripted buttons for 20,000 fields from the first Compatibility build, eight of the nine did not stop.
  NiGHTS into Dreams did, on words it changes in its own code; its map knows them, and a second build learns them.
- A build takes two to thirteen minutes in Compatibility and up to 25 in Optimized, because each run may ask for
  another pass. A map is still faster to build and the only way to widescreen hints.
- ADR 0389 says that the build never runs the title. That now holds for builds from a map only.
- Limits: two BIOS versions, NTSC, files of more than 1 MiB are not searched for code, and what only play reaches
  needs another build. A clean run is no claim that a title can be finished.
