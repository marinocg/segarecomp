# ADR 0387 · A recompilation map names the sound and SCU DSP programs

Accepted. Extends ADR 0384 and ADR 0386 to the Saturn's two other program processors.

## Question

After ADR 0386 a title's SH-2 code came from its map, disc and firmware, but its MC68EC000
sound program and SCU DSP program were still compiled from captured sound RAM and DSP
program RAM. A title therefore could not be built by its owner.

## Decision

1. **`sound` lists what the guest uploads.** Up to eight programs, each a set of placements
   in sound RAM: a range of a declared or derived source, or literal words. Everything else
   is zero. The reset vector gives the entry; `roots` are the targets of computed jumps.
   `saturn-sound-aot --map MAP FIRMWARE TRACK DERIVED` generates the program.
2. **Literal words are bounded and are not title code.** At most 64 a program. They express
   what an SH-2 stores itself: a reset vector, or no-operation patches over driver calls.
   A driver may rewrite an operand in its own code, for example a step it advances every tick.
   `variants` declares the values such a word takes, and each gets its own byte-guarded form.
3. **`dsp` lists source ranges of 1 to 256 words.** `saturn-aot --map-dsp` compiles them and
   the board starts whichever program the guest has loaded, so a title may use several.
   `reserved_x` states that a program uses the reserved X-bus selector, which is then taken
   to leave P unchanged (the existing `--dsp-compat` profile; not hardware-qualified). It is
   declared, never applied silently.
4. **A wrong map still only stops.** Every generated sound instruction compares its bytes
   with sound RAM before any effect, and a DSP start compares the whole program.
5. **A stop names its processor.** `saturn-reset` reports which part of the machine stopped.
   The SH-2 PCs alone do not say, and had been misread as missing SH-2 code.

## Consequences

- The fixture proves that a mapped sound program generates exactly the C of the equivalent
  sound RAM image, that each of two DSP programs starts when loaded, in any order, and that
  malformed entries are refused.
- For one commercial title (aggregate only) the firmware's sound driver is the output of
  the firmware unpack call that already produces its SH-2 block, the title's driver is one
  disc file with seven no-operation words and one rewritten operand, and the DSP program lies inside that same block.
- Jump tables of a driver are read statically by the producer, so targets no run has reached
  are compiled as well.
