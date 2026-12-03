# ADR 0337: classification of modified work-RAM executable copies (Gunstar Heroes, Dynamite Headdy)

- Status: **Proposed** (evidence for a decision; a precompiled-variant mechanism is only drafted here, not implemented)
- Date: 2026-12-03
- Task: SEG-153-T035 (delivery G08); evidence base: product revision `0e0bad3` (G02 head, ADR 0334 in effect)
- Related, unchanged: ADR 0049 (immutable-copy alias and per-instruction byte guard), ADR 0097, ADR 0122 (general RAM-code variants: not adopted), ADR 0335 D1

Aggregate evidence only: no ROM bytes, addresses, traces, disassembly or opcode values are recorded.

## Observation (local and ephemeral)

A temporary local overlay in the headless capture loop compared the alias span (the 1,008-byte work-RAM copy found by the build-time preparation, ADR 0334) with its cartridge source after **every single runner dispatch** (slice of one dispatch) up to the typed stop, logging aggregate change records only. The overlay was removed before this record. The generated programs and routes are the G02 head builds (startup route, no input).

| | Gunstar Heroes | Dynamite Headdy |
| --- | --- | --- |
| Copy completes (span equals its source, 0 differing bytes) | frame 404 (a ROM-resident word-copy loop) | frame 190 |
| Distinct modified byte windows | **1** (one 16-bit word) | **1** (one 16-bit word) |
| Distinct states the word takes before the stop | **2** (the copied form and one other) | **2** |
| First modification | frame 406 after about 15,000 dispatches of execution from the copy | frame 192 after about 14,000 dispatches |
| Modification timing relative to the stop | 8 dispatches before the typed stop (the modified word is the next instruction fetched) | same shape |
| Execution from the copy before the first modification | yes, the span was entered and executed at least once unmodified (guard satisfied) | yes |
| Writer class | **self-modifying opcode word**: code inside the copied span stores an immediate 16-bit value into one instruction word of the same span (an operation selector: the inner-loop operation of a routine is swapped between two forms) | same |
| Writer site shape | four direct `MOVE.W #imm,abs.L` stores to the same destination, two per value (set/restore pattern) and one compare of the current value; no register-indirect store into the span was found in the span's own code | same |

**One routine for both games.** The two 1,008-byte sources are the same routine from a shared library/toolchain: they differ in exactly nine bytes, all of them the work-RAM base used in absolute operands (and the jump continuation), nothing else. The modified word has the same span-relative offset, the same two values and the same writer sites in both images.

Limits of the observation: execution cannot continue past the typed stop (the identity guard fails closed on the modified word), so only the first modification is observed dynamically; the full set of values is established statically from the routine's own immediate stores (above). A store into the span from code outside the span (register-indirect) cannot be excluded statically for the whole program; the run-time byte guard remains the authority for that.

## Conclusion

**(a) A small, bounded, statically enumerable set.** One opcode word with exactly two states, selected by absolute-immediate stores inside the same routine, identical in both qualified images. It is not (b) (the region is not reused as data after the code is dead: the code is live and entered again) and not (c) (it is not unbounded or dynamic). The stop is therefore a **coverage limit of the identity guard**, not evidence of unsoundness.

## Drafted (not implemented) proposal: precompiled operand-variant

For a verified immutable-copy alias, allow the **per-instruction byte guard** to accept a declared finite set of alternative encodings of **one instruction word** whose alternatives are proven by static discovery:

- the alternatives are exactly the immediates stored by `MOVE.W #imm,abs` into the aliased span by code inside the same alias (a bounded, syntactic proof);
- each alternative decodes (CPU decoder) to a valid instruction of the same length as the original; the emitter compiles one variant per alternative for that address, keyed in the ADR 0049 identity (alias, address, encoding) and selected at run time by comparing the **live** word, with any other live value failing closed exactly as today;
- no interpreter, JIT or runtime decoding: the variants are build-time proven and compiled; an unproven word still stops with the existing typed stop;
- non-goals: generic RAM-code variants (ADR 0122 stays not adopted), changing the alias identity guard for unproven writes, any title-specific rule (the proof is syntactic and applies to any routine of this shape).

Evidence needed before acceptance: the decoder-validated length equality of the two forms, the interplay with the emitter's per-address variants (units, block-route and linking), and a differential test (a synthetic routine that patches one word between two forms, executed under both variants) plus the two qualified images' startup route past frame 405 / 191. Expected benefit: removes the stop at about frame 405 (Gunstar Heroes) and 191 (Dynamite Headdy); the next frontier is unknown until then.

## Disposition

Titles stay blocked at their typed stop until a separate task implements and validates the variant mechanism above (or the proposal is rejected). No production behavior changes here.
