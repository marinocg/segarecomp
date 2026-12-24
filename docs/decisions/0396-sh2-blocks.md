# ADR 0396 · SH-2 code compiled in blocks beside its single instructions

- Status: accepted
- Date: 2026-12-24
- Amends: ADR 0385 (shared bodies), 0391 (the inner loop), 0392 (`sh2_burst`).

## Context

Each SH-2 instruction was a function of its own. Finding it, comparing its word with the cache and storing
its registers cost far more than what it does: in play about 280 host instructions for one of the console's, of which
the instruction itself was a tenth. A well-known emulator ran the same title twice as fast.

## Decision

1. **A `code` entry is also compiled in blocks**: runs of up to 32 instructions that end at an unconditional transfer
   or before an instruction that needs the machine (SLEEP, TRAPA, RTE, TAS, byte updates, a load of SR, a rewritten
   word). Guest registers are C variables inside. Blocks do not overlap and can be entered at any instruction but a
   delay slot, and a branch to somewhere in the same block stays in it.
2. **The single bodies stay and remain the authority.** A block returns with the state they would have left after a whole
   number of instructions. Whatever it cannot do, it leaves to them before any effect: a refused access, code that is not
   what was compiled, uncached code, an image that is not placed at a multiple of 16.
3. **Code is compared a cache line at a time** as the block enters the line, and again after an access to the same cache set,
   the only thing that can move or change it. Replacement order and line fills are kept.
4. **Time stays exact.** Cycles are constants, bus waits are added as they come, and a block starts only if its last
   instruction would issue before the next event.
5. **The inner loop leaves less often.** Reads that change nothing (the CD block's status, the video status), CD data,
   sprite memory, the frame buffer and colour RAM are served inside it. Refresh counter matches that only set a flag are
   applied at once. A loop found at work is looked at again only after 1, 3, 7, 15 and then every 31 turns.

## Consequences

- `--lockstep` gives the same machine state with and without blocks: at five points up to 6,700 fields of one title, play
  included. A test runs 400,000 stretches of a random program both ways and compares registers, cycles, waits, memory and the whole cache.
  It found a block that did not store the T flag, which the titles had not shown.
- A build takes about half as long again (89 to 134 seconds for one title on a 16-thread desktop, about twice the
  processor time), and the program grows from 21 to 47 MB.
- Images with fixed addresses (the firmware's own code) are not compiled in blocks.
- One title on a Ryzen 7 5800X: loading and movies run at 132 fields a second in the window instead of 65, play at 136
  instead of 126 (97 instead of 87 on one thread). In play the picture is now what the rest waits for.
