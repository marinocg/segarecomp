# ADR 0430 · Dreamcast: an experiment with static SH-4 translation

- Status: accepted as an experiment; the tool, the file of roots and the missing sound were replaced by [ADR 0431](0431-dreamcast-maps-and-sound.md)
- Date: 2027-01-01
- Relates to: ADR 0421 (32X), the SH-2 decoder and emitter that the SH-4 ones extend

## Context

The Dreamcast is a new generation for this project: an SH-4 with floating point at 200 MHz, an ARM7 for sound, and a 3D chip that is sent lists of polygons. Before building a product we need to know whether a real game can be translated ahead of
time, and at what speed.

## Decision

1. **The same rule as everywhere: no decoding at run time.** `dreamcast-aot` translates a disc's boot program to C11. Control that reaches an address without translated code stops and names it. At every field the translated bytes are compared
   with memory, and a program that changed them stops.
2. **SH-4 extends SH-2.** `libs/cpu/sh4` adds its instructions to the SH-2 decoder's. The emitter is new, because speed decides here: blocks that jump to each other become one C function, registers are C variables within it, and the two
   FPSCR bits that change what an instruction means (PR and SZ) give each block its own versions.
3. **The search guesses, then checks.** Besides calls, constants and switch tables, every aligned word that could be a pointer to code is followed. A guess that meets something that is no instruction is dropped whole; a routine it calls is judged
   by itself.
4. **Code that the program copies** and then runs (interrupt entries, for example) is named as base, source and size. It is translated for the address it runs at, and compared with memory whenever it is entered.
5. **No firmware image.** The machine starts as the disc's own boot sectors leave it. The firmware calls a game makes for the drive, settings and font are answered by our code.
6. **Time is approximate**: one instruction is one cycle, and devices finish after plausible delays.
7. **The picture comes from the lists as they were sent**, drawn in software, with translucent polygons ordered for each pixel. It is a reference to test a hardware renderer against, not a product's renderer.
8. **The sound processor is absent.** Its memory and registers only store. Games wait for their sound driver to start, so for the most common driver, recognised by its own name, the machine sets the few words that say it runs.

## What it showed

- **A 2D title**, a retail collection of arcade games, runs from boot through its menus into play in each of its six games.
- **A 3D title**, a retail vertical shooter, runs from boot through its menus into its first stage, to game over and the ranking, about 6,600 fields without a stop. It needed four general additions: constants that a program changes through their address,
  address translation for the store queues, the report of an empty display list, and a stand-in for the sound driver's signs of life.
- Both were driven by scripted input, and the pictures were judged by eye. Nothing was compared with a console or an emulator.
- The SH-4 code agrees with QEMU on an authored program of 16,401 results, apart from 68 that follow the manual where QEMU 8.2 does not. FSCA, FSRRA, FIPR and FTRV approximate on the console and were not compared.
- **Speed**, on one core of a 2.3 GHz server, over 4,000 fields of the 3D title, most of them play. As built here, a field takes 7.3 ms of processor time (median), 12.4 ms at the 99th percentile; one field took 336 ms and was not looked into. Most of that is the game waiting for the next field. In an
  experiment over the first 2,800 of them that recognises such waits and passes over them, a field takes 2.2 ms (median) and 3.8 ms at most, with the same pictures where compared. The aim is a third of a field, 5.5 ms.

## Consequences

- On this evidence static translation is fast enough, **once waits are passed over**. That is not in the code yet: the experiment compared registers only, and a product has to prove that a loop has no other effect.
- Nothing here is in a release, the launcher or the compatibility ledger. There is no sound, window, memory card or saved state, and the software renderer is far from real time.
