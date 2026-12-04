# ADR 0341: Taz-Mania `JSR/JMP (d16,An)` frontier attribution (SEG-153-T045)

- Status: **Proposed** (measured attribution and a ranked response; no production behavior is changed by this record)
- Date: 2026-12-04
- Task: SEG-153-T045; evidence base: product revision `7dae0e6` (G10 merged)
- Amends the attribution (not the mechanism) of ADR 0335 D2. Related, unchanged: ADR 0009, 0030, 0049, 0271, ADR 0340

Aggregate evidence only: no ROM bytes, addresses, register dumps or traces are recorded.

## Question

ADR 0335 D2 recorded that Taz-Mania is rejected at generation with `reached_unresolved_direct_edge` on `JSR (d16,A5)` with a nearby constant `LEA`, about a thousand call sites, and **inferred** that the targets are work-RAM thunks. SEG-153-T036 was left conditional on RAM-code support for that reason. The G10 review showed the implemented counted-constructor support cannot cover this image (no `MOVE.W #$4EF9` store, no `MOVE.L #$4EF9xxxx` immediate, no run of consecutive thunk slots in the ROM). What are the targets?

## Method (local, ephemeral)

1. The product's own first rejection (`emit-general-startup-bridge-c`, diagnostic JSON) gives the first rejected instruction.
2. **Actual register values and effective targets**, by execution on an independent 68000 core (the Genesis Plus GX Musashi-derived core, built only as a local CPU harness) with a minimal Genesis memory map (ROM, work RAM, stubbed VDP status/version/Z80-bus reads, a periodic vertical interrupt; no controller input). Every executed `JSR/JMP (d16,An)` was logged with the base register, displacement and effective target, and the base register's value changes were recorded. The run is not a full machine: coverage is what the stubbed startup reaches (it reached a steady loop), so counts below are lower bounds on the static set.
3. A bounded BPS experiment (below) driven by the product's successive rejections.

## Results

- **First frontier.** The product's first rejection is the very first reachable `JSR (d16,A5)`, a few instructions after the `LEA $xxx.W,A5` that sets the base: the "nearby constant `LEA`" of ADR 0335 is correct.
- **Static population.** About 1,000 `JSR/JMP (d16,An)` sites in the image, about 18 in 20 through A5 (a linear decode over-counts because it includes data; the figure is an upper bound).
- **Runtime attribution (the new evidence).** In a 200-million-instruction run the core executed **935,576** `(d16,An)` transfers at **148 distinct sites**, all through **A5**, with **one single base value** (a ROM-class address near the start of the image) for every execution, and **82 distinct effective targets, all in ROM**. **Zero targets in work RAM, device space or anywhere else.** A5 is written 75 times early in startup (the startup routine uses it as a temporary pointer), then set once by the `LEA` and **never changes again** for the rest of the run.
- **Where RAM enters.** A5 is a *split data/code base*: the displacements used for **calls are positive** (ROM routines within a few kilobytes of the base), while **negative displacements address variables in the top of work RAM** (the base plus a negative displacement wraps into work RAM). A5-relative *variables* hold, among other things, **function pointers** that startup stores and later calls (`MOVEA.L -d16(A5),A0 ; JSR (A0)`).
- **Reconciliation of ADR 0335 D2.** The measured targets of the `(d16,A5)` call table are **ordinary ROM routines at a constant base**, not RAM thunks. The RAM-thunk inference is **not supported**; it most probably came from the work-RAM variables addressed through the same base register. No part of the call table's static targets needs RAM-code support, and none of the existing RAM-code mechanisms (ADR 0049, 0271, 0340) applies to it.

## Bounded BPS experiment (T045 scope item 5c; local, no artifact retained)

A same-size, timing-identical rewrite exists for a constant base: `JSR d16(A5)` (18 cycles) becomes `JSR abs.W` (18), `JMP d16(A5)` (10) becomes `JMP abs.W` (10), with the absolute word equal to base plus displacement. Rewriting only the **148 executed sites** (exactly the ones the run proved at the constant base) and iterating the product's successive generation rejections:

1. The first frontier (a `(d16,A5)` site) is cleared.
2. The next rejection is a **call through an immutable ROM pointer** (`MOVEA.L abs.W,An ; JSR (An)`, six bytes; rewritten to a six-byte `JSR abs.L`).
3. The next is **`MOVEA.L -d16(A5),A0 ; JSR (A0)` through a RAM-resident function pointer** that the program stores at run time: a genuinely dynamic indirect call, which no static byte rewrite can remove.

The experiment therefore **stops at a different, generic frontier** (an unresolved indirect call through a RAM variable), and it is **not complete** for the `(d16,A5)` family either: the product stops at the first rejection, so unexecuted `(d16,A5)` sites later in discovery order remain unseen. A BPS repair is **no-go as a standalone fix** for Taz-Mania generation: it clears the first frontier only.

## Decision and ranked response

1. **(a) A narrow `(d16,An)` finite-target extension is the correct generic response for the first frontier**, because the base is a *global constant register* and the targets are ROM. It must **not** be a pattern rewrite and must not assume RAM: the target is `base + displacement` when the base is proven constant. The proof obligation that makes it sound is the part that needs design: a plain nearby-`LEA` proof (ADR 0030) covers only the site in the same straight line; the other ~99% of sites rely on A5 being invariant after startup, which is not a property the current finite-address proofs establish. The minimum design for SEG-153-T036: derive the base only when (i) a single constant `LEA`/`MOVEA` dominates the site's whole call context and (ii) **no reachable instruction after it can write the register** (checked over the discovered graph with the existing register-write footprints); a site that fails either condition keeps its refusal. The base is also a ROM or work-RAM class value, so the resulting target is classified and a RAM target is routed only to an existing RAM-code authority that actually covers it (none does today).
2. **(b) Routing to an existing RAM-code mechanism: rejected.** The targets are not RAM thunks.
3. **(c) BPS repair: no-go as a complete fix** (above); a partial rewrite is useful only as a measurement instrument.
4. **(d) The second frontier (an indirect call through a RAM-resident function pointer) is a different, generic problem** (an unresolved `JSR (An)` whose pointer is not provable) and is not part of SEG-153-T036; whether the product's existing indirect-call handling (a runtime membership check against the compiled-entry authority) can be applied during discovery is for its own bounded attribution after the first frontier is resolved.

### Minimum acceptance for SEG-153-T036 (re-scoped)

- A synthetic generated-native fixture: a global constant base register with `JSR/JMP (d16,An)` call sites at distances, a register write after the base load (the proof must refuse), a base that is a non-constant load (refuse), a write on one path only (refuse), a RAM-class target (typed refusal with no RAM-code claim), and equal timing to the equivalent absolute call.
- Taz-Mania generation advances past the first frontier; the **next** frontier (expected: the RAM-resident function-pointer call) is reported and **not** fixed in the same task.
- Typed refusals and exact instruction-byte guards unchanged; no interpreter, JIT, runtime decoding or per-title rule.

## Non-goals preserved

No speculative RAM-code support, no new RAM-code architecture, no per-title heuristic in the core, no retained restricted artifact (the experiment images were not saved).
