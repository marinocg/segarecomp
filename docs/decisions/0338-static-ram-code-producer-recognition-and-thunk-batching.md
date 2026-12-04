# ADR 0338: static producer recognition and verified thunk-table batching for work-RAM executable code (Flicky, Rocket Knight Adventures)

- Status: **Proposed** (evidence and a ranked recommendation; no production behavior is changed or accepted by this record)
- Date: 2026-12-03
- Task: SEG-153-T041 (delivery G09); evidence base: product revision `83592c9` (G08 merged)
- Follows: ADR 0336 (static-first direction). Related, unchanged: ADR 0049, 0097, 0270, 0271, ADR 0335 D1

Aggregate evidence only: no ROM bytes, addresses, opcode values, traces, disassembly or generated code are recorded.

## Question

ADR 0336 showed that the existing one-frontier-per-round preparation handles Flicky's `JMP abs.L` thunk table (15 rounds input-free, 19 with an input route) and only *observes* Rocket Knight Adventures' constructed routine, and decided on a static-first direction. This task measures three options and ranks them:

- **A** static producer recognition: recover the thunk table from the immutable cartridge code that constructs it, with no observation and no input.
- **B** bounded batch discovery from existing observation evidence: after one observation, materialize the whole table as one batch.
- **C** the existing single-frontier preparation (fallback).

## Method (local, ephemeral; reproduction in the last section)

- **A prototype** (local Python, not committed): a bounded concrete evaluator over a closed instruction subset (constants, address loads, ROM reads, register moves, immediate stores, post-increment stores, counted loops, `RTS`). From every aligned candidate entry it evaluates the routine; it accepts a result only when the routine stays in the subset, terminates in `RTS` within a step bound, reads only the immutable image and writes only inside work RAM. A separate **verifier V** admits a produced slot only if it is exactly a six-byte absolute-long `JMP` whose even target lies in the image and decodes as an instruction.
- **B prototype**: after the build's observation pass, scan the live work RAM for six-byte slots of the same shape (V applied) and batch every one of them.
- Both options were integrated by a **local build overlay** (not committed) that seeds the first preparation round with the recovered thunk set; the existing recognizers, alias identity guard, fixed point and compile were untouched. Builds are input-free with the shipped 600-frame pass: **no route and no extended window**, so the effect of a longer window and of scripted input does not arise for these options.

## Results: Flicky

The thunk table is constructed by one ROM-resident routine called once during boot, before any input: a counted loop that copies a ROM table of 16-bit entry addresses into work RAM, storing the constant opcode word and the zero-extended entry as a long for each of **58 entries** (six-byte stride). One later immediate-long store in the aliased code image overwrites the operand of one slot (the only direct writer into the table range found in the image; indirect writers cannot be excluded statically and remain covered by the ADR 0049 byte guard).

| | C (existing, input-free) | C (route, ADR 0336) | A static producer | B snapshot batch |
| --- | --- | --- | --- | --- |
| Thunks materialized | 14 | 18 | 57 (58 minus the one slot with a second writer) + 1 found by one observed round | 58 |
| Preparation rounds (alias + thunk rounds) | 15 | 19 | **2** | **1** |
| Route independent discovery | yes (but one thunk per round) | **no** (needs START input) | **yes** (static, no run needed) | yes for this table, because it is built at boot; B itself does not prove independence in general |
| Whole build time (one host, indicative; baseline built concurrently with other builds, compile caches differ) | about 420 s (this run; 586 s in G08, built concurrently) | 642 s (G08) | about 117 s | about 111 s |
| Runtime coverage (play route 2,400 frames; deep route 5,504 frames) | stop at about frame 404 | removed | removed | removed |
| Frame and audio digests on both routes | n/a | reference | **identical to the G08 route-observed build** | **identical** |
| Reproducibility (two builds) | identical (G08) | identical (G08) | **identical generated C and Z80 sources (two A builds; B's final program equals A's)** | identical |
| Verified candidates | 14 | 18 | 58 recognized, 58 decode | 62 slot-shaped (58 + 4, see negative corpus) |

- **Soundness of the recovered set.** 17 of the 18 thunks observed on the route (the 14 of the input-free pass are a subset of them) match the statically produced bytes exactly; the one other is the slot overwritten by the later immediate store. A snapshot of the final work RAM equals the static table except for exactly that slot's operand bytes. All 58 targets decode in the image. The 18 observed thunks are a strict subset of the 58 statically recovered ones: observation discovers only the entries executed so far.
- **Property 1 (rounds saved):** 15 -> 2 (A), 15 -> 1 (B); the input-aware route needed 19.
- **Property 2 (route-independent discovery):** A: **yes, proven statically** (the producer is recognized in the cartridge code; nothing is run). B: the batch requires an observation that reaches the table's construction; for this title that is boot, but B decides by RAM *content* and carries no provenance, so it cannot be treated as route-independent discovery in general and is not recommended as the primary mechanism.
- A's one observed round exists only because the later immediate-long store changes one slot; a design that models writers (below) removes it.

## Results: Rocket Knight Adventures

The stop (about frame 1,251, ADR 0336) targets a **four-byte routine** in work RAM (a one-bit shift followed by `RTS`). Findings:

- It is **not** produced by a closed constant routine: the same work-RAM slot is written **repeatedly** (in the prefix up to the stop the first byte of the slot alternates among several values: the slot is cleared and rewritten with different routines) by a **shared, parameterized ROM-to-RAM copy owner** called with arguments chosen at run time; the ROM holds a small family of such shift routines (differing only in the shift amount or the bare return) as records inside a data block.
- The recognizer found 28 constant-input producers in the image (initialization of work RAM, tables), **none** of which writes the routine; no static single-writer proof exists.
- The slot therefore holds **different code at different times**: a single immutable alias is wrong for it (the copied block also contains mutable fields next to the routine, which is why the existing verbatim-copy recognizer rejects it: `frontier_not_verbatim_copy`).
- Option A as defined (closed producer) is **not applicable**; B (observation snapshot) would admit whichever variant is live at the build's observation point and miss the others; C stops.
- **Out of scope for the Flicky mechanism.** It needs the *finite variant* idea of ADR 0337/0339 (a bounded set of admitted encodings per slot, guarded at run time), plus a proof that the writer is the shared copier with a bounded set of ROM sources. That is a distinct, larger design and is not committed to here.

## Negative corpus (false-positive rejection)

| Case | Result |
| --- | --- |
| Opcode word of the stored thunk replaced by a different instruction (JSR-shaped) | producer recognized, **0 of 58 slots admitted** by V |
| One table entry replaced by an odd or out-of-range target | that slot rejected, **57 of 58 admitted**, the bad entry is never materialized |
| Count word enlarged so the loop would run past the table / off RAM | producer **rejected** (write outside work RAM) |
| Destination retargeted into ROM address space | producer **rejected** |
| Source displacement beyond the image | producer **rejected** |
| Seven further images (six at 512 KiB, plus Rocket Knight at 1 MiB) scanned with the same evaluator | **0 thunk-shaped outputs from any recognized producer** (the recognizer reported work-RAM initializers and tables only) |
| B content scan on the Flicky work RAM at the end of the route | 62 slot-shaped words: 58 table slots plus **4 `JMP abs.L` instructions inside the already admitted verbatim alias image**; B has no provenance to distinguish a thunk written by a producer from live code that happens to have the same shape, which is why B must not be the primary rule |

No option admits code that no recognized producer wrote, **provided A's verifier V and the provenance requirement are applied**; B without provenance does not satisfy this and is ranked below A.

## Ranked recommendation

1. **A (static producer recognition) with batch materialization, GO** for the Flicky class (a counted copy of a ROM table of targets into work RAM with a constant opcode word), as SEG-153-T043. It is the simplest option that succeeds, is route independent, saves the preparation rounds (2 instead of 15-19) and was validated on the production routes.
2. **B only as an observation-assisted completion** of A (for example to confirm a slot written by a producer outside the closed subset), never as the admission rule.
3. **C remains the fallback** for everything that no recognizer proves.
4. **Input-aware preparation (SEG-153-T039) is not activated.** The evidence under which it would be: a title whose thunk or routine producer is provably outside the closed subset of A *and* whose table is built only after input. None of the three measured cases qualifies.

### Minimum design for SEG-153-T043 (Proposed)

- **Producer shape:** a straight-line or single counted-loop routine in the immutable image, closed over constants (PC-relative or absolute table address, absolute work-RAM destination, a counted loop whose bound is a ROM word or constant), writing only inside work RAM, terminating in a return within a fixed step bound. The evaluator is a **bounded concrete evaluator over a closed subset**, not a symbolic-execution engine, not unrestricted RAM disassembly.
- **Verification (V):** a slot is admitted only if it is exactly the six-byte absolute-long `JMP` form, the target is even, inside the image and decodes; any ill-formed slot is skipped (never partially admitted).
- **Writer modelling:** every other direct writer into the produced range found in the image must be recognized (here: one immediate-long store that rewrites a slot's operand); a slot with an unrecognized writer is excluded from the batch and left to C/B. Indirect writers are not provable; the runtime guard is the authority.
- **Batch materialization:** all verified slots enter the first preparation round together as the existing materialized RAM thunk records (ADR 0097 amendment); no new runtime mechanism.
- **Identity under ADR 0049:** unchanged. Each thunk keeps the whole-instruction runtime byte guard (execution address, admitted six bytes). The generated program is a function of ROM identity, product revision and region only (no route, no window); the producer evaluator is deterministic, so two builds are identical (measured).
- **Fail closed:** a thunk whose live bytes differ at run time still stops with the existing typed stop; nothing is decoded or interpreted at run time.
- **Acceptance for T043:** the production build of Flicky removes the stop with <= 2 preparation rounds, identical digests on the play and deep routes, a corpus negative test (disturbed constructor cases above), a synthetic generated fixture, strict-C11 compile of the generated output, and no per-title rule.

## Non-goals preserved

No production behavior change; no interpreter, JIT or runtime opcode decoding; ADR 0049/0097/0270/0271 unchanged; no round or window limit raised; no mandatory route; no per-title rule; no model retraining.

## Reproduction (authorized local images; all bytes, addresses and traces stay local)

1. Build the product CLI at `83592c9` with a local overlay that (a) logs the preparation's thunk records and (b) merges an externally supplied thunk list into the first preparation round.
2. Run the closed-subset evaluator over the image to recover producers; keep the recovered thunks; cross-check them against the observed set of the input-free and route builds and a work-RAM snapshot at the end of the route (debugger memory dump).
3. Build twice with the seeded list (input-free); compare `status.json` rounds and the generated-source digests; run the play and deep routes through the compat driver and compare the frame/audio digests against the route-observed build.
4. Apply the negative cases by editing a private copy of the image (constructor opcode, count, entry, destination, source) and re-running the evaluator and V.
5. For Rocket Knight Adventures, attach a debugger to the route build's stop (the stop function's runtime and next-PC arguments) and set a write watchpoint on the first byte of the routine slot to list its writers.

## Addendum: the same two titles through the modding SDK (ROM-patch route; experiment, no product change)

Question: can Flicky and Rocket Knight Adventures be made to run past their typed stops **without any product change**, by shipping a ROM patch through the existing SDK (`segapatch` package with a BPS target), so that the unmodified product builds the patched image? Local, ephemeral experiment; the patched images, deltas and scripts stay local. Aggregate results only.

| | Flicky | Rocket Knight Adventures (USA image) |
| --- | --- | --- |
| Patch class | a static ROM copy of the 58-entry thunk table in existing ROM padding; every absolute-short call site into the RAM table (89) and the three interrupt vectors that pointed into it retargeted in place (same instruction sizes); the one runtime store into the table neutralized; header checksum recomputed (the boot code verifies it) | the single call site class that jumps to the four-byte RAM routine (5 sites) retargeted to a ROM stub in existing padding that selects, by comparing the live RAM routine word with the six same-family shift forms, the equivalent shift and returns; the stub preserves every other register |
| Image size | unchanged | unchanged |
| Build by the unmodified product (no seeding, no route, shipped 600-frame pass) | OK; **1 preparation round** (the verbatim alias only), **0 thunk rounds** (15 for the unmodified image) | OK; 0 preparation rounds |
| Production routes (play 2,400 frames, deep about 5,500 frames) | no stop on either route; real gameplay frames (checked visually); audio non-silent | **the stop at about frame 1,251 is gone**; no stop on either route; the first stage is played (score and lives change; pause screen reached on the deep route); audio non-silent |
| SDK packaging | `segapatch create` accepts the patched image as the BPS target only together with a native-source payload (a BPS-only package is schema 1 and is refused: no author or license); the reference reader applies the package to the original image and reproduces the patched image **byte for byte** | same route (not repeated) |
| Frame digests vs the static-seeded build (T041) | differ, as expected: the call no longer pays the RAM thunk's extra jump, so timing shifts | n/a |

Findings:

1. **The SDK can carry the fix, but only as a ROM patch.** The Luau mod API can read and write work RAM and the pad but cannot add executable code, and the native provider interface is read-only for the guest; neither can clear a typed unemitted-target stop. A BPS target changes what the game executes, so it is the only SDK route that works, and it is a game-specific modified image (not a general mechanism). The full `--patch-package` viewer build was not run locally (the SDL3 development files are not installed here); the generated-native build of the effective image, which is the same bytes, was.
2. **Image identity matters.** The Europe and USA Rocket Knight Adventures images differ; the first attempt used the wrong one and "worked" as a stuck logo screen. Every patch must be derived from the exact declared image.
3. **Integrity checks.** Flicky's boot code verifies the header checksum over the declared range; a patched image must recompute it (Gunstar Heroes and Dynamite Headdy below verify checksums too, over different ranges).
4. **No image growth is needed**: each patch fits existing ROM padding and keeps the size and the header range. (Early attempts that appended space showed bad results, but those were confounded by a wrong image and a script defect, so growth itself was not shown to be harmful or safe.)
5. **Relation to the recommendation.** The ROM patches are equivalent to what option A materializes (a static thunk table; a closed variant family) but they move the proof out of the product and into a per-title artifact, and they change timing. They do not replace the product mechanism recommended above; they show the same two stops are removable without product code when a patch package is acceptable.
