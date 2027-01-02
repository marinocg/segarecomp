# ADR 0433 · Genesis: a cartridge in two pieces, and start code written for other consoles

- Status: accepted
- Date: 2027-01-02
- Extends: ADR 0049 (mirrors), 0098 (cartridge memory declared by the header), 0354 (stores into ROM), 0383 (recompilation maps)

## Context

Some cartridges do not show their ROM in one piece. Two chips of the same size stand at addresses far apart, and the program jumps between
them. The image file holds the chips one after the other, so its second half was taken for a mirror at the wrong place and the program was
refused before a line of it was compiled. The start code of such programs also does four harmless things that the translation refused.

## Decision

1. **The header says it, or nobody does.** The ROM range at `$1A0` ends past the image, and the words at `$1E0` name the range between the
   two pieces. Both must agree with the size of the image to the byte: two pieces of the same power-of-two size, steps of 64 KiB, the gap
   right after the first piece. Anything else is an ordinary cartridge, exactly as before.
2. **Two mappings, one image.** Each piece is mapped at its own address. The first one repeats in the gap, as a chip does, up to the second.
   An offset in the file and an address are different things for the second piece; a recompilation map keeps naming offsets in the image.
3. **A static store into ROM is discarded, like the same store through a register** (ADR 0354). It was a refusal of the whole program. The
   strict policy still stops at it, and a store that leaves the cartridge is still refused.
4. **The long store of the licence word at `$A14000`** stands behind a test of the version register that the modelled console never passes.
   It is accepted in a program; reaching it is still a typed stop.
5. **A byte read of a serial control register** gives its idle value, the only one it can hold here. A 68000 reads before it clears.
6. **A discovery that starts from one address tolerates a loose end** that one started from several already tolerated: a place that became an
   ordinary block, or that no remaining edge leads to. Only programs that were refused as a whole reach this rule.

## Consequences

- No list of titles, no option and no digest: the header is the declaration.
- `header_repair` of a mod would describe one piece; a mod for such a cartridge turns it off.
- A cartridge that is split without saying so is still unsupported, and so are pieces of different sizes.
- Tests: `genesis_cartridge_sram_test` (the header), `genesis_two_piece_cartridge_generated_test` (points 2 to 5 as a program),
  `genesis_lock_on_cartridge_test` (the store that is now discarded).
