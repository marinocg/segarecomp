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
- **Static population.** About 1,000 `JSR/JMP (d16,An)` sites in the image, nearly all through A5 (a linear decode over-counts because it includes data; the figure is an upper bound).
- **Runtime attribution (the new evidence).** In a 200-million-instruction run the core executed **935,576** `(d16,An)` transfers at **148 distinct sites**, all through **A5**, with **one single base value** (a ROM-class address near the start of the image) for every execution, and **82 distinct effective targets, all in ROM**. **Zero targets in work RAM, device space or anywhere else.** A5 is written 75 times early in startup (the startup routine uses it as a temporary pointer), then set once by the `LEA` and **never changes again** for the rest of the run.
- **Where RAM enters.** A5 is a *split data/code base*: the displacements used for **calls are positive** (ROM routines within a few kilobytes of the base), while **negative displacements address variables in the top of work RAM** (the base plus a negative displacement wraps into work RAM). A5-relative *variables* hold, among other things, **function pointers** that startup stores and later calls (`MOVEA.L -d16(A5),A0 ; JSR (A0)`).
- **Reconciliation of ADR 0335 D2.** The measured targets of the `(d16,A5)` call table are **ordinary ROM routines at a constant base**, not RAM thunks. The RAM-thunk inference is **not supported**; it most probably came from the work-RAM variables addressed through the same base register. No part of the call table's static targets needs RAM-code support, and none of the existing RAM-code mechanisms (ADR 0049, 0271, 0340) applies to it.

## Bounded BPS experiment (T045 scope item 5c; local, no artifact retained)

A same-size, timing-identical rewrite exists for a constant base: `JSR d16(A5)` (18 cycles) becomes `JSR abs.W` (18), `JMP d16(A5)` (10) becomes `JMP abs.W` (10), with the absolute word equal to base plus displacement. Rewriting only the **148 executed sites** (exactly the ones the run proved at the constant base) and iterating the product's successive generation rejections:

1. The first frontier (a `(d16,A5)` site) is cleared.
2. The next rejection is a **call through an immutable ROM pointer** (`MOVEA.L abs.W,An ; JSR (An)`, six bytes; rewritten to a six-byte `JSR abs.L`).
3. The next is **`MOVEA.L -d16(A5),A0 ; JSR (A0)` through a RAM-resident function pointer** that the program stores at run time: a genuinely dynamic indirect call, which no static byte rewrite can remove.

The experiment therefore **stops at a different, generic frontier** (an unresolved indirect call through a RAM variable), and it is **not complete** for the `(d16,A5)` family either: the product stops at the first rejection, so unexecuted `(d16,A5)` sites later in discovery order remain unseen. A BPS repair is **no-go as a standalone fix** for Taz-Mania generation: it clears the first frontier only.

## What the measurements are, and are not

The counts above are **observed execution** on one stubbed run, not a static proof of every possible path. "One constant base" means the base register held one value at every executed transfer; it is not a proof that no path can change it (unresolved indirect calls, interrupt handlers, alternate entries, register restoration and incomplete discovery can all invalidate an invariant that merely was not seen to break).

## Decision and ranked response

1. **The correct response for the first frontier is a narrow `(d16,An)` control-target mechanism for ROM targets, not RAM-code support.** Three mechanisms are compared; SEG-153-T036 must investigate them in this order and take the **smallest that meets its acceptance criteria**:
   - **A. Existing local constant propagation** (ADR 0009, 0030): the constant `LEA` in the same straight-line context gives `base + displacement` (the CPU-owned signed displacement and 24-bit address semantics). Sound, but it covers only the sites that have such a nearby constant, which is a small minority.
   - **B. A statically established candidate target, compiled ahead of time, with a runtime check of the actual effective target before any control-transfer side effect.** The candidate is a *hypothesis for discovery and compilation* (for example `base + displacement` for the constant the program loads into the register), not a proof. At run time the CPU-owned effective address is computed exactly as today and compared with the compiled-entry authority; a target that is not an admitted compiled entry takes the existing typed stop with nothing committed (failure atomic; no push, no continuation, no timing). This needs **no invariant proof**: if the register differs from the hypothesis, the run fails closed instead of running wrong code. It reuses the dynamic-indirect membership machinery that already serves `(An)` and `(d8,An,Xn)`.
   - **C. A proven global-register invariant**, only where the discovered graph and the register-write authority are *sufficient* to establish it soundly. Absence of a discovered writer is **not** a proof (unresolved indirect calls, interrupt handlers, alternate entries that bypass the initialization, register restoration and incomplete discovery all matter), so C is used only if B is insufficient and the soundness conditions can actually be met; it is not assumed and not a generalized interprocedural framework.
2. **Routing to an existing RAM-code mechanism: rejected.** The measured targets are not RAM thunks.
3. **BPS repair: no-go as a complete fix** (above).
4. **The subsequent frontiers are reported, not assumed.** The experiment met (1) `(d16,A5)` transfers, (2) a call through an immutable ROM pointer, (3) a call through a RAM-resident function pointer. SEG-153-T036 addresses (1) and reports whichever frontier actually occurs next; (3) does not necessarily follow immediately. Runtime function pointers are not claimed to be impossible to support: a bounded statically admitted target set with the existing runtime membership authority may suffice, to be investigated only if it becomes the actual frontier.

### Minimum acceptance for SEG-153-T036 (re-scoped)

- Synthetic generated-native fixtures: the accepted mechanism's positive case (constant base at several distances, signed displacements including negative, `JSR` and `JMP`); equal timing to the equivalent absolute call; the JSR continuation and stack behavior of the original; **negatives**: a **runtime base mismatch** (the register holds a different value at run time: typed stop, nothing committed), an **alternate entry that bypasses the initialization**, an **unresolved path that can invalidate** a proposed invariant, a register write after the load, a non-constant load, and a target that is not an admitted compiled entry (typed refusal).
- Taz-Mania generation advances past the first frontier; the actual next frontier is reported and not fixed in the same task.
- Typed refusals and exact instruction-byte guards unchanged; existing compiled-entry authority; no runtime opcode decoding, interpreter or JIT; no per-title rule; images without the pattern emit byte-identical output.

## Non-goals preserved

No speculative RAM-code support, no new RAM-code architecture, no per-title heuristic in the core, no retained restricted artifact (the experiment images were not saved).
