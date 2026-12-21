# ADR 0378 · Guest-computed Saturn code derived by an isolated call

Accepted. Supersedes decision 4 of ADR 0376 (materialized segments and memory dumps);
builds on ADR 0377 (position-independent code).

## Question

Some executable bytes are not in any file: the firmware unpacks a block into Work RAM, a
title decompresses or relocates a module before running it. ADR 0376 left these as
`materialized` segments filled from memory dumps of earlier runs of the title. A dump ties
the build to a run that must reach the code, holds the whole of Work RAM and makes the
result depend on timing and input. The build must instead work from the player's disc and
firmware alone, without a broad ahead-of-time pass over data, and without the map storing
any game bytes or knowing any codec.

## Decision

1. **A derivation is one call, not a run.** The map records the call that produces the
   bytes: the stage whose compiled code performs it, its entry, the 16 general registers,
   `sr`, `gbr`, its inputs and the output range with its digest. The output is a source
   like a file; images and `code` entries use it in the same way.
2. **The call is isolated.** It runs the already-compiled code of its stage on a blank
   SH-2 whose memory holds only the firmware, the declared inputs (literal words or ranges
   of declared files) and what the call itself writes. `pr` holds a sentinel; returning to
   it completes the call. Any device or cache-control access, exception, firmware write,
   read of a byte that is neither declared nor written, code that is not compiled or an
   exhausted budget fails it, naming the reason and the address. The output must match its
   digest. Nothing the title does at run time, and no timing, enters the result.
3. **Data stays data.** Only the call's code is executed, by the same generated bodies as
   the program; the codec is whatever the firmware or title already contains, never
   reimplemented. Compressed or packed inputs are read as data, and outputs that are not
   code need no derivation: they are produced at run time as usual. Inputs are bounded (64
   derivations, 64 inputs each, 4,096 words a literal input).
4. **Two passes, no dumps.** `saturn-aot --map` builds with derived images pending and
   embeds the derivation table; `saturn-reset --derive=FILE` runs every derivation and
   writes the outputs in map order; `saturn-aot --map ... FILE` uses each output whose
   digest matches. `materialized` segments and `saturn-reset --dump-ram` are removed.
5. **Producers find the call.** A maintainer locates the call that writes an unexplained
   code run (an entry/exit trace and a write watch in a private observer), records its
   registers, and grows the inputs from the refusal messages until the call completes.
   Literal input words are parameters such as pointers and lengths, not game content.

## Consequences

- The fixture test derives code from firmware bytes, checks the undeclared-read, device and
  firmware-write refusals, and checks declared literal words.
- One commercial title (aggregate only): two derivations, each an isolated call of one
  firmware routine with 32 literal parameter words. One fills the firmware's unpacked block
  of 128 KiB; the other fills about 14 KiB of title code in low Work RAM. Each completes
  its digest matches the bytes the old dump-based build used. With them, its SH-2 code
  builds with no memory dump and runs 1,547 fields at the same budget with Work RAM
  digests identical to the dump-based build. The root-less image the old map kept for a
  header copy is gone.
- Code that appears only after player input still needs its call found; recording it is
  the same derivation, and requires no new format.
- **This covers SH-2 code only.** The measured run still linked a sound program and an SCU
  DSP program compiled from captured sound RAM and DSP program RAM, as the earlier builds
  did. Until the map names those programs too, the title does not build from its map, disc
  and firmware alone.
- Not hardware-qualified: derivations reproduce the recompiled program's own behaviour,
  which is itself validated only against the existing fixtures and observed runs.
