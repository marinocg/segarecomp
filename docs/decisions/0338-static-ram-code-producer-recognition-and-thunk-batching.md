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

## Addendum A (G09 review): BPS compatibility repairs for Flicky and Rocket Knight Adventures (USA), through the existing schema 3 data-only route

**Status of this section.** Experimental compatibility-repair evidence. It is **not** implemented production support, **not** original-ROM equivalence and **not** a vanilla compatibility-ledger claim. The two repaired images are *experimentally qualified compatibility variants*: modified executable images, built by the unmodified product from a data-only package, for the exact images named. Aggregate evidence only; the packages are retained privately and are not published (see "Custody").

### Workflow actually used

Each repair is a schema 3 mod project with exactly one `bps-image` source (no native source, no Luau, no runtime capability), made with the existing `segarecomp mod` commands and built with `segarecomp build --rom <original> --data-package <package> --data-identity <identity>` (SEG-143-T008). The earlier experiment's legacy schema 2 packages carried the SDK sample native provider only because the legacy packager requires a native payload; that was unnecessary and is superseded. No product change was needed.

| Check | Flicky (JUE) | Rocket Knight Adventures (USA) |
| --- | --- | --- |
| `mod check` | trust class `data`, no capabilities, one payload | same |
| Install sheet / approval | "modifies the game image; no code runs", `approval_kind` none | same |
| Deterministic packaging | two `mod pack` runs byte-identical | same |
| Source identity | exactly one declared revision (the original image's SHA-256) | same (USA image only) |
| Effective image | derived by the build from the original; **byte-identical to the experiment image** (SHA-256 equal) | same |
| Wrong revision | `E_IMAGE_MISMATCH` (also for a different game's image) | `E_IMAGE_MISMATCH` for the Europe image and for Flicky's |
| Modified package (one payload byte flipped) | refused (`E_PAYLOAD_DIGEST` / "payload SHA-256 differs from the manifest") | same |
| Wrong package identity | refused ("changed after it was selected") | same |
| `mod variant` | miss then hit; the variant key names original image, effective image and package identity | same |
| Build through `--data-package` (original ROM as input) | OK: the program's ROM identity equals the effective image; **1 preparation round (the verbatim alias only), 0 thunk rounds** | OK; 0 preparation rounds |
| Vanilla isolation | the vanilla build of the same ROM is unchanged (original identity, 15 rounds, 14 thunks); the original image file is never written; only `<library>/mods` and the variant cache are created | not repeated (same mechanism) |

Launcher installation was exercised through the CLI commands the launcher uses (`mod install`, `mod variant`); the launcher UI itself was not driven (no display session).

### Flicky: what the neutralized write is, and what the patch does

The earlier experiment neutralized one runtime store and changed timing; that is corrected: **the original store is kept** (a harmless write into the now-unused RAM slot), so the program-start instruction stream is unchanged. Execution timing is **not** claimed unchanged: the repair executes fewer dispatches per frame and the sampled-frame evidence below is what is established. The repair only (a) places a static copy of the 58-entry thunk table in existing ROM padding, (b) retargets the 89 absolute-short call sites and the three interrupt vectors that referenced the RAM table, and (c) recomputes the header checksum that the boot code verifies.

- **Purpose of the write.** The table is produced with a default `rte` handler in every slot; the program's start code (before the interrupt mask is lowered) stores the real level-6 (vertical interrupt) handler into one slot. The other two interrupt levels keep the `rte` default. The ROM table encodes the post-start value of that slot.
- **Single destination, established dynamically.** On the original-semantics (static-seeded, G09) build, hardware write watchpoints over that entry (two aligned 8-byte windows) during the 5,504-frame deep route logged writes **only during boot** (the table producer, then the one start store) and none afterwards; whole-table RAM snapshots at frames 300, 420, 900, 2,400 and 5,504 equal the patch's static table byte for byte. The static scan finds exactly one direct absolute writer into the table range. Indirect writers cannot be excluded statically, so this is route evidence, not a proof, and the patch does not claim the destination is constant for every possible play path.
- **Residual difference.** Between program entry and the start store, an interrupt would reach `rte` in the original and the real handler in the repair; interrupts are masked throughout that window (the boot code sets the mask before the first store and the start code lowers it only afterwards).
- **Behavior against the original-semantics build.** With a fine input-application slice (1,024 dispatches), the play route and the deep route (direction input, progression, pause) give **identical frame digests at all 22 + 22 sampled frames** between the static-seeded original and the repair (the first 16 sampled frames, before any input, are identical with the default slice too). With the default slice (65,536 dispatches, about 5 to 6 frames) the same scripted inputs land at different guest times because the repair executes about 2.6% fewer dispatches per frame, and the screens then differ in 128 to 282 pixels (chick positions), with the same screen, round, pause and progression: this is input-timing granularity of the capture seam, not a game divergence (shown by the fine-slice rerun). An independent full reference emulator was **not** run for Flicky (only a CPU core is available locally); the comparison is against the static-seeded original in the same product.
- **Not claimed:** original-ROM architectural equivalence, equivalence on play paths outside the exercised routes, or support for any other revision.

### Rocket Knight Adventures (USA): the stub, operation level and routes

The repair is a ROM-resident stub (existing padding) that replaces the five `JSR` sites to the four-byte RAM routine. It saves the condition codes, compares the **whole live four-byte routine** with each admitted form, and for an admitted shift form drops the saved codes and executes the same shift instruction itself; the bare-return form restores the codes and returns; **any other live contents restore the codes and jump to the RAM routine itself**, so an unadmitted value behaves exactly like the original program (and, in the product, takes the existing typed stop). Nothing is decoded at run time.

- **Operation-level reference.** The stub and the original routine were compared on an independent 68000 core (the Genesis Plus GX Musashi-derived core, local ignored tooling, built only as a CPU test harness): 7 admitted forms and 8 unadmitted contents, 400 random contexts each (random D0-D7, A0-A6 and X/N/Z/V/C), 6,000 cases: **0 differences** in every data and address register, the full status register including X, the stack pointer, the return flow and all memory outside the stub and scratch stack words.
- **Unadmitted encodings.** With all six shift records in the ROM mutated to an unadmitted shift, the product's program stops at frame 1,251 with the existing typed stop (the original frontier): the unadmitted value neither executes an arbitrary default nor appears to succeed.
- **Callers.** Five redirected callers; per-caller coverage: three of the five callers are exercised by the play and deep routes (leaving any one of them on the original RAM call restores the original typed stop at about frame 1,232); the other two are not reached by either route and rest on the operation-level equivalence and their identical call form only
- **Real routes.** Play route (2,400 frames) and deep route (about 5,500 frames): no stop, non-silent audio, first stage played (score and lives change, pause reached).
- **Limits.** USA image only (the Europe image is a different ROM and is not qualified); the stub is a ROM-resident dispatcher for a family of seven known forms, not an equivalent of the original mechanism; no independent whole-system reference was run.

### Production design constraints for SEG-153-T043 (replaces the evaluator-first reading above)

The offline whole-ROM concrete evaluator was a research instrument. It is **not** promoted into production, and its aligned whole-image candidate scan is not a design input. Investigation of existing owners shows a narrower path:

1. **ADR 0271 already admits static work-RAM `JMP (xxx).L` thunks with a live operand** from a *reachable constant `MOVE.W #$4EF9,(xxx)` store*, guarded at run time on the opcode word only, with the operand read live. Flicky's table constructor differs only in that the store is a post-incrementing store inside a counted loop. Because the operand is live, a slot whose operand changes later (the one-store case measured above) needs **no writer model**.
2. The pieces the extension needs exist: finite-address proofs (ADR 0009, 0030: constant `LEA` into the address registers), per-invocation finite counted-loop completion (ADR 0016, 0035), immutable in-cartridge offset-table finite values (ADR 0022, with the loop bound and the table in the immutable image), and the materialized RAM-thunk path (ADR 0097 amendment, 0270, 0271). ADR 0277 (Z80 static-first production) is a precedent for a *narrow, closed recognizer* of a counted constant copy loop with typed refusal of everything else.
3. **Production target:** a narrow constructor recognizer for the counted store-and-copy shape, producing the slot set for the existing ADR 0271 path, so route-independent Flicky discovery needs **at most two preparation rounds** (alias, then nothing), with the exact instruction-byte guards and admission authority unchanged.
4. **Not in scope:** a new evaluator, symbolic execution, an aligned whole-ROM candidate scan, raised ceilings, input-aware preparation. If investigation in T043 shows a bounded evaluator is genuinely required, it must first establish **global deterministic analysis limits (instruction, step, byte and wall budgets with typed exhaustion), provenance for every admitted slot (the producer's address and the reachability it was found through), and a measured build cost** on the corpus, before implementation.
5. The offline measurements above (2 or 1 rounds, identical production-route digests, reproducible output) remain the acceptance targets, not a design.

### Disposition of related records (recorded in the harness backlog)

SEG-153-T039 (input-aware preparation) is unnecessary for the demonstrated mechanism; SEG-153-T036 (`(d16,An)` call tables) stays conditional on actual RAM-thunk support from T043; Rocket Knight's larger executable-slot mechanism (a parameterized copier into a reused slot) is **not** defined: the evidence supports a small ROM repair for the seven-form family, not a product mechanism, and defining one needs evidence that a product title requires it.

### Custody

All four G09 repairs (these two, validated experimentally, and the two of ADR 0339, unqualified) are retained **only** in the private harness repository under the operator-authorized exception recorded there (covering those four repairs and their regeneration material only; no licence field, no redistribution rights implied; retention is not qualification) (restricted, commercial-derived deltas; never published, never added to a public catalogue or mirror, no redistribution rights implied). No ROM, patched full image, routine dump or trace is committed anywhere.
