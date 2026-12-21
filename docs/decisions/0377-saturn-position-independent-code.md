# ADR 0377 · Position-independent Saturn code bound by live bytes

Accepted. Extends ADR 0376 (recompilation map) and reuses the file-first model of the Sega
CD (ADR 0207 address-independent bodies, ADR 0222–0224 content binding, ADR 0363).

## Question

ADR 0376 describes each stage's executable RAM as images at fixed addresses. A title that
loads the same program file at another address, or several overlays into one region, needs
a new image for every placement, and code the producer only saw in a RAM snapshot is tied
to that snapshot. One commercial title's map compiled 233 MB of C for six stages, most of
it the same files at the same places once per stage. The result must extend to whole
titles, not only to their start, without compiling data or the whole disc.

## Decision

1. **Code belongs to a source, not to an address.** A map may list `code` entries: a source
   and the source offsets of its roots. `saturn-aot` admits the source's code from those
   offsets alone: fall-through, delay slots and PC-relative branches inside the source.
   PC-relative literals are marked data (assuming a word-aligned base, which binding
   enforces). A root that runs into data, an illegal slot or a conflicting literal refuses
   the build with the offset and its root. Flow leaving the source is not followed; the
   image owning the target is chosen at run time. A literal-loaded or register target is
   not followed either: it needs its own root, which the producer proposes.
2. **Only reachable code is compiled.** Bytes no root reaches are data and are never
   compiled; files without roots are not compiled at all. Broad compilation of every file
   is not part of the build.
3. **Bodies are shared per instruction word.** An SH-2 instruction is one word, so its body
   depends only on that word and its runtime PC. Every PC-derived literal is derived
   relative to `pc0` (the ADR 0207 derivation at three sentinel PCs); all 65,536 words
   derive. A dynamic image is a sorted table of admitted offsets and one shared body per
   distinct word; dispatch is a binary search on `pc - base`. Every body still compares the
   live word before any effect.
4. **Binding by live bytes.** When the selected image misses or its bytes changed, the
   machine tries, in order: the static stage (advanced if the PC is its entry), the chip's
   recently bound dynamic images (16, most recent first), then identification. The
   identification takes a 32-byte anchor at the PC in Work RAM, finds it in each dynamic
   source (at most 64 occurrences), extends each match both ways and requires at least
   64 equal bytes covering the PC at an even offset with a word-aligned base. The longest
   run wins; a tie between two bindings is ambiguous and binds nothing. Retries happen only
   at a clean boundary: no delay slot, access, exception entry, reset or planned access.
5. **Stages stay coherent.** The static stage still advances at its guest-selected entry
   while a dynamic image runs. A slave is released into the master's static stage and
   binds dynamic images itself.
6. **Static images remain** for code that is not a verbatim source range (firmware copies,
   materialized code), for the reset and for the differential reference.

## Consequences

- One commercial title's map (aggregate only): every instruction the static stages admitted
  in verbatim file code moves to five code entries; fewer than 600 static roots remain
  (firmware copies and materialized code). The generated C falls from 233 MB to 36 MB, and
  the build runs the same 1.5e9-instruction budget to the same 1,547 fields with Work RAM
  digests identical to the snapshot-built program.
- A producer resolves code/data conflicts from the refusal: it names the other root and
  whether that root used the location as code or as data. Roots that run into a literal
  pool (typically pointer-scan guesses) are the ones to drop.
- Materialized code (unpacked by the firmware or the game) still needs ADR 0376's dumps.
  Replacing them by a declared, isolated derivation is the next decision.
- A source shorter than 64 bytes cannot bind. Identification scans every dynamic source;
  it runs only after the cheap choices fail.
