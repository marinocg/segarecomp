# ADR 0339: finite instruction-word variants for immutable-copy aliases (feasibility; Gunstar Heroes, Dynamite Headdy)

- Status: **Proposed** (feasibility established for the narrow mechanism; nothing is implemented and no production behavior changes)
- Date: 2026-12-03
- Task: SEG-153-T042 (delivery G09); evidence base: product revision `83592c9`
- Follows: ADR 0337 (the modification is one two-state opcode word). Related, unchanged: ADR 0049 (immutable-copy alias and per-instruction byte guard), ADR 0097, ADR 0122 (general RAM-code variants: **not adopted**), ADR 0335 D1

Aggregate evidence only: no ROM bytes, addresses, opcode values, traces, disassembly or generated code are recorded.

## Question

ADR 0337 found that both images run one shared 1,008-byte routine from a work-RAM copy and swap **one 16-bit instruction word** between two forms with immediate stores executed from the copy, which the ADR 0049 per-instruction guard (one admitted encoding per address) refuses at about frames 405 and 191. Can the guard admit a **statically established finite set of encodings of one instruction word** without becoming a generic mutable executable-image framework?

## Method (local, ephemeral)

An executable proof sketch (local Python, not committed) with these steps:

1. **Derive** the admitted encodings **syntactically**: the immediates stored by a word move of an immediate into an absolute destination that falls inside the alias span at a decoded instruction boundary (boundaries by linear decode from the span start), plus the encoding the copy already holds.
2. **Check** each encoding decodes (capstone 68000 decoder here; the product decoder at build time) to a legal instruction with the same length as the original.
3. Classify the **effect footprint**, **control-flow neutrality**, and model the **guard** (admitted encodings run, every other live value is refused).

It was run first on a **synthetic fixture** (a self-contained routine whose store sites write two immediates to one of its own words, and a twin whose store takes a register value) and then on the two images' routine bytes. The routine bytes themselves are not recorded.

## Results

| Item | Synthetic fixture | Gunstar Heroes | Dynamite Headdy |
| --- | --- | --- | --- |
| 1. Variant encodings proven syntactically (finite, not from observation alone) | 2 | **2** (four immediate stores to one destination, two per value, plus one compare) | **2** (same) |
| Non-provable twin (store from a register) | **0 variants derived** (no admission) | n/a | n/a |
| 2. Legality, length, boundary | both legal, 2 bytes, on boundary | both legal, same length, on a decoded instruction boundary | same |
| 3. Semantics and footprint | see below | see below | same |
| 4. Control flow / block ownership | no branch, no terminator | **neither variant transfers control**; successors, terminators and the block partition are unchanged | same |
| 5. Guard model: admitted values run; a third value and an unrelated instruction word are refused with the existing typed stop | yes | yes | yes |

**Item 3 (semantics, timing, footprint), established from the decoder/lifter families, not assumed.** The two forms are a long-word register store through a post-incremented address register and the long-word logical AND of the same register into the same post-incremented memory operand. Both exist as product IR kinds (`write_move` and `logical_and`) with complete emission. They differ in three ways that the variant mechanism must preserve exactly per variant, never merge: (a) the logical form is a read-modify-write memory operation: an **additional bus read** of the destination before the write; (b) its **retirement timing is longer** (the manual gives 12 versus 20 cycles; T044 must take the values from the product timing tables, not from this record); (c) the condition-code values differ in data (both set N/Z and clear V/C, X untouched) because the stored value differs. In both images the instruction after the varying word overwrites every condition code before any consumer, so the flag difference is not observable there; the mechanism must still compute flags per variant (it cannot rely on that).

**Item 4.** Because every instruction is its own AOT entry, a variant of one instruction does not alter its neighbours' entries, successors or the block partition.

## Items 5 and 6: identity, guard and emitter representation (design)

- **Identity.** The ADR 0049 identity names alias, address **and the admitted encoding**. The set of admitted encodings for one address is part of the alias's build identity (a function of ROM identity, product revision and region only; no route).
- **Guard.** The entry's generated guard compares the live work-RAM word with the **exact admitted encodings**: today it is `if (live != expected) stop;`. With a finite set it becomes a two-way selection: the live word equal to admitted encoding *k* selects body *k*; any other value takes the existing typed unemitted-target stop. The guard remains the authority: the two proven alternatives do **not** exclude every possible external writer (any other store into the span, including a register-indirect store from code outside it, cannot be excluded statically). Nothing in RAM is decoded at run time; the bodies are build-time compiled.
- **Emitter.** The existing emitter already produces **one entry per instruction address** (`genesis_aot_entry_<address>`), each with its own guard and body. The mechanism therefore only changes that one entry: it holds N (here 2) bodies emitted by the **unchanged** per-instruction emitter, each retired with its own timing expression and effects; the remainder of the block is shared automatically. No code is duplicated beyond the one varying instruction. The entry map that currently requires one decoded identity per address must allow a bounded list of variants for an alias address, keeping the existing refusal of two different identities at any address that is not an admitted variant set.
- **Fail closed everywhere else:** a live value outside the admitted set stops exactly as today; a store pattern the syntactic derivation cannot prove yields **no variants** and no admission (the register-store twin).

## Decision

**GO for a narrow implementation (SEG-153-T044), with these limits:**

- Variants are admitted only when proven by **immediate-word stores to a destination that resolves inside the same alias span, on a decoded instruction boundary, executed by code inside the same alias**, at most a small fixed bound (proposed: 4 encodings per address, 8 varying addresses per alias); every encoding decodes to a legal instruction of the **same length**, and none is a control-flow, trap, or instruction that changes the block partition (otherwise the address is not eligible and the alias stays refused as today).
- It supports **one instruction word at a time**; it is not a generic mutable executable-image framework, it does not change the alias identity guard for unproven writes, it is not ADR 0122, and it adds no interpreter, JIT or runtime decoding.
- The mechanism is syntactic and applies to any routine of this shape, not to a named title.

### Minimum acceptance for SEG-153-T044

1. A **synthetic generated-native fixture** (a routine that copies itself to work RAM and swaps one instruction word between two legal encodings, plus a twin with a non-immediate store) built and run end to end; behavior of both variants compared with the existing oracle where applicable (the two forms are in the oracle's covered family).
2. A **refusal test**: a third live value and an unrelated instruction word stop with the existing typed stop; a non-provable store yields no admission; two aliases of the same routine at different bases both derive the variants from their own base (the two images differ in the work-RAM base and so in the destination operand).
3. Per-variant timing, bus-access and condition-code expectations asserted from the product tables (not this record).
4. Strict-C11 compile of the generated output on gcc and clang; the guard text for a non-variant alias is **byte-identical** to today's (no change to the existing admitted corpus: the G02 and G08 digests of ordinary aliases are unchanged).
5. The qualified images' stops at about frames 405 and 191 are removed or replaced by the next typed frontier, which is then reported without batching further scope into this task.
6. Aggregate-only evidence, an ADR status update, and no title-specific rule.

### Honest limits

- The 1,008-byte routine is shared by two images; the variant proof shows the two states are bounded, not that the images then run further: the next frontier is unknown until T044 is run.
- Only the first modification is observed dynamically (execution cannot continue past the typed stop); the full variant set rests on the static derivation above, as ADR 0337 stated.
- Rocket Knight Adventures' slot (ADR 0338) is a different case: several different routines are written into the same slot by a parameterized copier. The finite-variant guard could in principle represent a small bounded family there, but that needs a proof of the copier's bounded sources and is **not** claimed here.

## Reproduction (authorized local images; bytes stay local)

1. Extract the routine span from the build's alias record (execution base, source base, length) for each image from the cartridge image.
2. Run the sketch: derive the immediate-store destinations in the span, check decode/length/boundary of each encoding, classify control flow, and exercise the guard model with a third value and an unrelated word. Run it first on the synthetic fixture and its non-provable twin.
3. Compare the destination operand with the alias base of each image to confirm each derives its own variant word.

## Addendum: Gunstar Heroes and Dynamite Headdy through the modding SDK (ROM-patch route; experiment, partial)

Question: can the two images run past their typed stops by a ROM patch (SDK BPS route) that removes the self-modification, with no product change? Local, ephemeral experiment; aggregate results only.

**Patch design (both images).** Two ROM copies of the routine, one per state of the varying word. In each copy the four stores that swap the word become a jump to the same offset in the *other* copy; the compare of the word becomes a condition-code set that is constant per copy; the copy's own entry jump points at itself. Copy A overwrites the ROM source span in place (the RAM copy is no longer executed); copy B uses existing ROM padding. Header checksums were recomputed (Gunstar Heroes: over the declared range; **Dynamite Headdy: over the first 384 KiB**, discovered from its boot code, because its header field does not match the declared range). A deliberately invalid checksum, and any write into Headdy's checked range without recomputing it, produce the same solid failure screen in both images. The patches keep the image size (copy A overwrites the source span, copy B uses existing padding).

**Result: not achieved.** Callers must be redirected to copy A, and this is where the experiment stops:

- The routine's RAM base is **also used as a data buffer** (map and tile buffers; in Headdy a double-buffer pointer variable that alternates between two buffers). Retargeting every absolute reference to the base, by instruction pattern, redirects buffer uses into ROM: Gunstar Heroes then stops earlier (about frame 357, `unsupported_memory_region`), and Dynamite Headdy runs its opening demo past the old stop (about frame 2,400, non-silent audio, checked visually) but stops at about frame 2,051 on the deep route with the same typed stop.
- Retargeting only `lea` sites (Gunstar) also fails at about frame 357; the `lea` sites are buffer uses too.
- The real code entry into the RAM copy was not found by static pattern (no absolute call, jump or 24-bit pointer to the routine exists outside the routine itself). It needs dynamic call-site identification (for example the stack or the instruction ring at the guard's stop), per call site.
- The Headdy opening-demo result must therefore **not be read as the routine working**: the redirected pointer is a data buffer, so the routine may simply not have run in that window.

**What this adds to the feasibility.** The variant structure itself (two same-length states of one word, per-copy constant compare) is expressible as two code copies without self-modification, which is what an emitted per-entry variant selection (above) does inside the product with the existing emitter; the ROM-patch route cannot do it without per-title call-site reverse engineering. This supports the decision above (GO for the narrow in-product mechanism, T044) and the "honest limits": the qualified images' next frontier is unknown until T044 runs.
