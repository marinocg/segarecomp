# ADR 0340: narrow RAM-code support - counted thunk constructors (SEG-153-T043) and finite instruction-word variants of immutable-copy aliases (SEG-153-T044)

- Status: **Accepted** (both mechanisms are implemented, behind the existing admission authority, with focused generated-native tests; no ceiling is raised and no route is required)
- Date: 2026-12-04
- Delivery: G10 (SEG-153-T043, SEG-153-T044). Follows: ADR 0336-0339 (G08/G09 research)
- Related, unchanged: ADR 0049 (immutable-copy alias and per-instruction byte guard), ADR 0097 amendment, ADR 0270, ADR 0271, ADR 0009/0016/0022/0030/0035, ADR 0277

Aggregate evidence only: no ROM bytes, addresses, opcode values, traces, disassembly or generated code from a commercial image are recorded. The experimental BPS compatibility repairs of ADR 0338/0339 are modified executable images and are kept distinct from the original-ROM results below.

## T043: counted-constructor recognition extending the ADR 0271 static producer

### Investigation of existing owners (required before any new code)

| Owner | What it can prove | Why it is not enough alone | Used by T043 |
| --- | --- | --- | --- |
| Admitted code and producer entry points (the discovered instruction graph and resolved vectors consumed by `populate_immutable_rom_aot_entries`) | which operations are reachable cartridge code | ADR 0271 only looks for the constant opcode store at an **immutable interrupt-vector target** | yes: the recognizer reads the same discovered instructions |
| Finite-address and constant propagation (ADR 0009, 0030) | a register holds a constant address | needs the producer's address register to be loaded by a constant `LEA` immediately before | yes, narrowly: the two `LEA` constants of the closed prologue |
| Counted-loop recognition (ADR 0016, 0035) | per-invocation finite `DBRA` completion | proves progress, not what the loop writes | yes: the loop shape and its immutable bound |
| Immutable table facts (ADR 0022) | an in-cartridge word is an immutable fact | | yes: the loop count word and the table extent are read from the owned cartridge image |
| Static RAM-thunk materialization (ADR 0097 amendment, 0270, 0271) | an entry for `JMP (xxx).L` with a **live operand**, guarded on the opcode word only | admits only vector-root slots | yes: the recognizer produces slot addresses, ADR 0271 produces the entries |
| Z80 static-first production (ADR 0277) | precedent for a narrow closed recognizer of a counted constant copy loop with typed refusal of everything else | different CPU | precedent only |

A new evaluator, symbolic execution or a whole-ROM scan is **not** needed and is not added. The offline research evaluator of G09 is not promoted.

### Decision

`genesis_static_ram_jmp_thunk_candidates` (Genesis machine frontend) gains one narrow recognizer, `genesis_static_ram_jmp_thunk_constructor_slots`, over the already discovered operations. It recognizes exactly one closed shape:

```
LEA <const>,As ; LEA <const>,Ad ; MOVE.W (As)+,Dc          the closed prologue (contiguous, count load last)
L: MOVE.W #$4EF9,(Ad)+ ; MOVEQ #0,Dt ; MOVE.W (As)+,Dt ; MOVE.L Dt,(Ad)+ ; DBRA Dc,L
```

and admits each constructed slot through the **existing ADR 0271 live-operand entry**: structural identity = the opcode word and the instruction form, operand live (never a fixed successor, never a guard byte), run-time guard on the opcode word only, dispatch through the compiled-entry authority. Conditions (any failure yields nothing for the affected slots, never a partial admission):

- the destination is a constant, even, inside the 64 KiB work RAM, and `base + 6 x slots` does not leave it;
- the count is the immutable cartridge word at the table address; the slot count of **one constructor** is bounded (**256**; this is a per-constructor limit, not a global one) and the table words lie wholly in the owned cartridge image;
- the prologue is exactly the three instructions and the loop body is exactly the five; no other direct control transfer enters the sequence (it is entered by falling through);
- a slot whose opcode word is named by any other reachable absolute-destination operation is ambiguous and excluded (the ADR 0271 conflict rule), while a store that only changes a slot's operand excludes nothing (the operand is live).

Because the operand is live, **no writer model is needed**: a destination changed after construction reaches its new compiled target through the unchanged authority. **Work bound (deterministic, no new global ceiling).** The recognizer builds three small indexes once per call (the operation ending at an address, the sorted direct control-transfer targets, the sorted absolute writes), O(n log n) in the discovered operations n; each recognized constructor then costs O(slots x log n) (prologue by predecessor lookup, foreign entry by one range query over the sorted targets, one conflict query per slot). The number of constructors is bounded by the number of matching opcode stores (at most n / 5) and each admits at most 256 slots, so the total work and the admitted slots are bounded by the discovered instruction count alone. No global slot ceiling was introduced: an image with several constructors admits each of them, and no compatibility is restricted by a new limit. (An earlier revision rescanned all operations for every constructor; the indexed form is what is measured below.) A bounded evaluator was not necessary, so the preconditions that ADR 0338 set for one (global limits, provenance, measured cost) were not triggered.

### Evidence

- **Focused generated-native test** (`genesis_static_ram_jmp_thunk_constructor_generated_test`, project-authored synthetic images): every slot of the loop has a static entry in the first emission; deterministic emission; opcode-only guard, live operand; a destination changed after construction reaches the new target with identical timing; odd, device-space, beyond-the-image and work-RAM destinations stop with the existing typed stop (nothing committed); a corrupted opcode word (JSR, JMP.W, NOP, JMP (A0), a flipped bit, zero) and a never-installed slot stop with the existing typed stop; ten unrecognized or unbounded shapes (extra prologue instruction, missing count load, non-constant destination, different opcode, different MOVEQ value, BRA instead of DBRA, odd destination, ROM destination, count over the bound, count running past the work RAM, a foreign entry) admit nothing; an overwritten opcode word excludes exactly its slot; the unreachable construction is not evidence; the ADR 0271 vector-root producer is unchanged next to it. The test **fails on the unmodified product** and passes on the change; the existing ADR 0271 generated test passes unchanged.
- **Flicky (JUE), the original image, no route, no seeded thunks, no raised ceilings:** **1 preparation round** (the verbatim alias) and **0 thunk rounds**, down from 15 (19 with an input route); whole build 82 s against 421 s on the same host. The play route (2,400 frames) and the deep route (5,504 frames) give frame and audio digests **identical to the G09 static-seeded reference** (and to the G08 route-observed build on the deep route). No stop on either route.
- The thunk table of the original image is established **route independently** from the cartridge code; the interrupt-vector entries and the call-table entries of the same constructor are the same ADR 0271 entries.

### Limits

Positive evidence only: the proof is that reachable cartridge code contains the closed constructor, not that the opcode is installed before the first use or that no other writer exists; the run-time guard stays authoritative. Constructors of any other shape (a different loop form, a computed destination, a source table in RAM, nested loops) are not recognized and fall back to the existing single-frontier preparation. No input-aware preparation, no raised round or window ceiling.

## T044: finite instruction-word variants for immutable-copy aliases

### Decision

For an ADR 0049 immutable-copy alias, the per-instruction guard may admit **a fixed small set of exact encodings of one instruction word**, derived syntactically, with one complete body per admitted encoding.

- **Evidence (positive only).** Constant `MOVE.W #imm,(xxx)` operations of the alias's own decoded instructions whose absolute destination is the first word of another instruction of the same alias. Never observation, never a data scan.
- **Eligibility.** Each alternate is decoded by the **one existing decoder** (build time) from the alias bytes with only the primary word replaced: same address, **same length, unchanged extension words**, lifted by the one existing lifter, passing the same immutable-ROM AOT safety predicate, with a complete C emission and accounted timing. The primary and every alternate must be **advance-only** (no control transfer, no stack effect): successors, terminators and the block partition are unchanged. Bounds: **3 alternates per address, 8 varying addresses per alias**; any failure keeps the ordinary single-encoding entry.
- **Identity and guard.** The entry names alias, address and the admitted encodings. The generated guard compares the live bytes with the exact admitted encodings; **every other value takes the existing typed unemitted-target stop** with nothing committed. The guard of every non-variant instruction is **byte-identical to today's** (verified: a non-variant alias emits the same bytes before and after).
- **Emitter.** The body of one encoding is the existing lowering, split out unchanged into `emit_immutable_rom_aot_core`; an entry with alternates emits one such body per encoding inside `if (live == encoding)` blocks, each with **its own operation's effects, flags, bus accesses and timing** from the product tables. Only the one varying instruction has per-variant bodies; nothing else is duplicated. No run-time opcode decoding, interpreter or JIT exists (the generated program contains no decoder).
- **Eligibility is reconciled across the two layers.** The machine frontend derives candidates cheaply and bounded: the alternate count and the per-alias address bound are checked **before any decode** (an over-limit candidate set costs nothing, and processing stops once the per-alias bound is reached), each alternate is decoded in a fixed 12-byte scratch window (no copy of the image slice) and must satisfy the same-length, unchanged-extension-word, safety and advance-only requirements; any failure keeps the ordinary single-encoding entry. The codegen entry validator is **strict about the consistency of an admitted record** (address, length, extension words, distinct word, independent decode and lift, safety, advance-only, bound) and rejects the program only for a malformed or inconsistent record. **Capability** (complete C emission, accounted timing) is deliberately not a consistency property: if an alternate cannot be emitted the emitter keeps the ordinary single exact-byte guard for that entry, so an unsupported alternate never fails an otherwise valid program. (A probe of all 65,536 two-byte words found no instruction that is safe and advance-only yet unemittable except the DIV family, which has its own routed-only completeness predicate; the fallback is therefore defensive and has no synthetic trigger.)
- Not added: a generic mutable executable-image framework, ADR 0122 general RAM-code variants, any change to the guard for unproven writes, any title-specific rule. The store evidence is not a proof that no other writer exists and not an ordering proof.

### Evidence

**Synthetic generated-native fixture** (`genesis_alias_instruction_variant_generated_test`, the actual product decoder, lifter and emitter; strict-C11 with `-Werror`; no commercial data):

- Both encodings run with their own semantics: `MOVE.L D2,(A6)+` and `AND.L D2,(A6)+` give the expected memory, A6 post-increment and N/Z/V/C with X preserved (the alternate also differs in the memory it reads: a zero destination sets Z), and each retires with the same timing as the identical instruction run as ordinary ROM code in the same generated program (a **self-consistency check of the product's own timing table, not an independent CPU oracle**; the two forms have different timing); the architectural successor is the next instruction in both.
- Refusal: eight other live values (a NOP, near misses of both words, an RTS word, zero, all-ones) take the existing typed stop with registers, memory and the scheduler untouched. Forty-eight single-bit tampers of a non-variant setup instruction and one of the first setup instruction fail closed before any effect (the unchanged exact-byte guard).
- Negatives admit no variant: a register-sourced store, a different-length alternate, a control-flow alternate (RTS and JSR (A0)), a store naming an address outside the alias, a data table that merely contains the alternate word, and **four alternates (over the bound)**; exactly **three** alternates admit all of them.
- **Guest-executed switching and persistence:** the word is switched by the routine's own `MOVE.W #imm,(xxx).L` instructions (executed entry by entry through the generated program); each resulting encoding runs; the selected encoding **persists across three repeated entries** at the word with no store in between, and again after the restoring guest store; a value stored by the guest that the proof never admitted takes the existing typed stop with registers, memory and the scheduler untouched.
- **Multiword variant:** a six-byte `MOVE.L #imm,Dn` whose alternate changes only the first word (the destination register) with the two extension words unchanged: both encodings execute with the correct destination; corrupting any of the 32 extension bits under either admitted first word refuses before any effect; an unrelated first word with intact extension words refuses.
- **Bounds:** nine varying words, each with one stored alternate, admit exactly eight (the per-alias address bound, in ascending address order) and the ninth keeps its single encoding; four alternates (over the per-address bound) admit none, exactly three admit all.
- **Strict record validation** (C++ `m68k_pipeline_tests --check-immutable-copy-alias-variant-records`): a well-formed record emits both encodings; a wrong address, a different length, a control transfer, a repeated word and more than three alternates each reject the program; exactly three are accepted.
- **Independent CPU reference (local, ephemeral):** the pinned Musashi tool is not present in this environment, so the admitted forms were compared with the independent Genesis Plus GX 68000 core (a Musashi-derived core, built only as a local CPU harness and never committed): the copied and the alternate single-word forms and the multiword form, **1,200 random contexts (random registers, X/N/Z/V/C, destination memory), 0 differences** in the data registers, the destination address register, the status flags, the stored memory, the program-counter advance and the cycle count (12 and 20 cycles; 12 for the multiword form).
- Independent aliases: two aliases of the same routine at different bases each derive their own variant word and both run correctly.
- Deterministic emission; no run-time decoding in the generated program. The test **fails on the unmodified product**.

**Original images (Gunstar Heroes, Dynamite Headdy)** - see the section "Original-image results" below.

### Limits and honest scope

The variant set is route-independent evidence, not an ordering or exclusivity proof; the run-time guard is the authority. Only advance-only same-length alternates of one word are supported; a variant that transfers control, traps, changes length or the block partition makes the address ineligible. Selective (optimized/ML) admission policies are not changed: they admit entries by their own authority and an admitted entry carries its variants.

## Original-image results

Original, unmodified images built by the product from this change (compatibility policy, no route, no seeding, no raised ceilings, the shipped 600-frame pass):

| | Gunstar Heroes (USA) | Dynamite Headdy (UE) |
| --- | --- | --- |
| Build | OK; **1 preparation round** (the 1,008-byte verbatim alias) | OK; **1 preparation round** (the 1,008-byte verbatim alias) |
| Play route (2,400 frames) | no stop, audio non-silent | no stop, audio non-silent |
| Deep route (about 5,500 frames) | no stop, audio non-silent; gameplay frames | no stop, audio non-silent; stage and boss frames |
| Former typed stop | about frame 405: removed | about frame 191: removed |
| Next frontier | none within the exercised routes (window end) | none within the exercised routes (window end) |

The runtime behaviour of the swapped word is the original's by construction: the guard compares the **live** RAM word at every entry, so whichever admitted encoding the program last stored is the one that executes, and the state persists across routine entries exactly as it does in RAM.

**Comparison with the experimental BPS repairs (ADR 0339 Addendum A; modified images, same product).** The repairs enter a fixed ROM copy at every entry, so the question was whether the selected operation persisting across repeated entries matters on the routes. Rerun with a fine input-application slice (1,024 dispatches) and 22 sampled frames across the deep route:

- **Gunstar Heroes: 22 of 22 sampled frames identical and an identical audio digest** between the original-ROM build and the repair (also identical at the two default-slice samples). No persistence-dependent divergence was observed on these routes.
- **Dynamite Headdy: 21 of 22 sampled frames identical** (every sample from frame 550 to the end of the route); the first sampled frame differs in 49 pixels of one small animated element and the whole-run audio digests differ. The repair's swap is a jump instead of a store, which changes the cycle count at startup; no later divergence was found. The one early difference is not fully attributed.
- This is route evidence, not a proof of persistence equivalence: other routes may enter the routine in a state the exercised routes never produce. The original-ROM builds are the qualification route; the BPS repairs remain unqualified modified images.

**Optimized-mode checks (bounded, same product revision).** The Compatibility results above are unchanged. With `--aot-policy optimized` the three images build and behave as follows; the RAM-copy frontier that T044 corrects is distinguished from the separate Optimized selective-admission frontier:

| Optimized | Flicky (JUE) | Gunstar Heroes (USA) | Dynamite Headdy (UE) |
| --- | --- | --- | --- |
| Build (1 round, alias only) | OK, 135 s | OK, 195 s; preparation ends `route_advanced` (**before: `frontier_not_verbatim_copy`**) | OK, 199 s; preparation ends `route_advanced` (**before: `frontier_not_verbatim_copy`**, unmodified product) |
| Play / deep route | **no stop; digests identical to Compatibility** (play and deep) | stops at about frame **1,793** (play) and **1,561** (deep): `unresolved_indirect_target` (`reached_unresolved_direct_edge`) | stops at about frame **848** (both routes): `unresolved_indirect_target` (`reached_unresolved_direct_edge`) |
| RAM-copy frontier | n/a | **corrected**: the startup stop at about frame 405 (`known_but_unemitted_target`) is gone | **corrected**: the startup stop at frame 191 (`known_but_unemitted_target`, measured on the unmodified product) is gone |
| Separate selective-admission frontier | none | **unchanged**: the same two stop frames and class as the G02 Optimized baseline | a different, later `unresolved_indirect_target` stop at about frame 848 (no earlier Optimized baseline exists for this image) |

The Optimized selective-admission frontier is the existing policy's own limitation (an indirect target outside the plan's admitted regions) and is **not** addressed by G10; neither the 1,793/1,561 nor the 848 stop involves the swapped word. No attempt was made to solve it here.

**Regression (generated output).** The images of three other games (Sonic The Hedgehog, Golden Axe, Aladdin), which contain neither a recognized constructor nor an alias variant, emit **byte-identical** generated output with and without this change; a non-variant alias emits byte-identical output. **Flicky is not in that group**: its generated program intentionally changes (the thunk table is admitted statically), and it is validated by its routes (identical production-route digests to the G09 static-seeded reference, one preparation round). The existing ADR 0271 generated test passes unchanged.

**Product revisions of the measurements.** The first Compatibility measurements were taken at code revision `6456795` (the T043 and T044 implementation commits). After the review corrections (early variant bounds, bounded decode window, capability fallback, indexed constructor analysis) **every Compatibility measurement above was repeated at code revision `77b1b89`** and is unchanged: one preparation round for Flicky, Gunstar Heroes and Dynamite Headdy, and identical frame digests on the play and deep routes of all three. The Optimized measurements were taken at `77b1b89`. The unmodified-product baselines (Dynamite Headdy Optimized before, the old-CLI byte comparison of other images) used product `main` `df77b00`, documentation-only over `83592c9` (the executable code of G08). Build wall times depend on host load (82 s for Flicky unloaded at the first revision; 296 s when built concurrently with the full strict-preset gate); the preparation round counts are the measurement. The strict `dev` preset (fast preset 312/312, focused suites 25/25) passed at `77b1b89`; the exact final head and its CI are recorded in the pull request.

## Relation to the BPS compatibility repairs

The BPS repairs of ADR 0338/0339 are modified images and are not original-ROM support. Where the original-ROM builds of this ADR succeed they are the better qualification route, and the original builds are used below to compare against the experimental repairs (in particular instruction-mode persistence across routine entries).

## Non-goals preserved

No generalized RAM-code analysis framework, no evaluator or whole-ROM scan, no input-aware preparation, no raised preparation ceilings, no interpreter, JIT or runtime opcode decoding, no generic mutable executable-image framework, no title-specific rule.
