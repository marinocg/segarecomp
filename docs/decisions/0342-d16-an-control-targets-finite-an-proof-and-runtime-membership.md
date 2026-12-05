# ADR 0342: `JSR/JMP (d16,An)` control targets through the finite-An proof and the runtime membership guard (SEG-153-T036)

- Status: **Accepted** (implemented behind the existing proof and admission authority; focused generated-native fixtures; no ceiling is raised)
- Date: 2026-12-04
- Task: SEG-153-T036. Follows: ADR 0341 (the attribution), ADR 0009/0030 (finite-An proof), SEG-021-T034 (runtime lowering of `d16(An)` control EAs). Unchanged: ADR 0049, 0271, 0340, the compiled-entry authority.

Aggregate evidence only: no ROM bytes, addresses, register dumps or traces from a commercial image are recorded.

## Decision

ADR 0341 required comparing three mechanisms and taking the smallest that meets the acceptance criteria. Result:

- **A (existing local constant propagation): used.** The existing finite-An lattice (with its callee register-write footprints, ADR 0030) already proves a set of values for `An` at a site. `JSR/JMP (d16,An)` is routed to the same producer as the pure `(An)` form, and the candidate set is the CPU-owned effective address of each proven value: `(An + sign_extend(d16)) & 0xFFFFFF` (the 24-bit program bus). A7 stays excluded. No new analysis, evaluator or framework.
- **B (a statically established candidate with a run-time check before any side effect): used, and it is the soundness argument.** The existing emission for `d16(An)` control EAs (SEG-021-T034) recomputes the effective address from the live register at run time with the shared CPU-owned helper and checks it against the candidate set (or the compiled-entry authority) **before** any push, register or program-counter effect; a mismatch takes the existing typed unresolved-indirect stop with nothing committed. Because of this guard, a candidate is a *compiled-ahead hypothesis*, not an assumption about the register: if the register is not what the proof said, the run fails closed instead of running wrong code. JSR continuation and stack behavior and the instruction timing are the existing lowering's, unchanged.
- **C (a proven global-register invariant): not used and not needed.** Absence of a discovered writer is not a proof (unresolved indirect calls, interrupt handlers, alternate entries, register restoration, incomplete discovery). The existing lattice already treats an unresolved indirect call as clobbering and merges paths, so a base that is not constant on every path reaching the site, or that an unresolved call may have changed, is simply not proven.
- A site the proof cannot establish keeps the existing Tier-2 fact (a frontier whose run-time guard compares the computed target with the compiled set), exactly as the pure `(An)` form does. This is not a new refusal: before this change every `(d16,An)` site was a refusal.

## Implementation (small)

- Discovery: `JMP/JSR (d16,An)` dispatches to the existing `(An)` producer, whose candidate computation adds the sign-extended displacement; the supported-computed-control predicate and the three C4 computed-control classifications (machine frontend; two codegen sites) include the shape; the Tier-2 frontier stop computes `An + sign_extend(d16)`.
- No change to the lowering, the typed stops, the exact instruction-byte guards or any other addressing mode. Output for images without the shape is byte-identical (Sonic The Hedgehog, Golden Axe, Aladdin and Flicky emit identical bytes before and after).

## Evidence

**Generated-native fixture** (`genesis_d16_an_control_target_generated_test`, project-authored images, strict C11 with `-Werror`; it **fails on the unmodified product**):

- *Positive:* a constant base with a positive displacement, with a **negative** displacement, and `JMP`, each yields **exactly the proven candidate**; deterministic emission; no run-time opcode decoding.
- *Run time:* the call reaches the callee, pushes the continuation once (the exact return address) and `A7` falls by four; `JMP` pushes nothing; the equivalent absolute call as ordinary ROM code has identical timing (a self-consistency check of the product's own table, not an independent oracle).
- *Runtime base mismatch:* with the register holding any of five other values (near, far, zero, a work-RAM address, all-ones) the typed unresolved-indirect stop occurs with pc, registers, memory and the scheduler **untouched**; an odd stack also stops before any effect.
- *Refused proofs (no candidate; the frontier remains):* a base-register write between the load and the call; a non-constant load; an **unresolved indirect call between the load and the call** (it may clobber the register); and an **alternate entry that bypasses the initialization** (a path with no load).

**Taz-Mania (authorized local image).** The first frontier (the first reachable `JSR (d16,A5)`, a few instructions after the constant load) is **cleared**: generation no longer stops there. The **actual next frontier** is a call through an **immutable ROM pointer** (`MOVEA.L abs.W,An ; JSR (An)` where the pointer word lies in cartridge space) inside an interrupt-handler stub; it is **not** the RAM-resident function-pointer call that ADR 0341 expected later in the discovery order. It is reported, not fixed here. A follow-up task (a finite-address proof through an immutable ROM longword load for a pure `(An)` call) addresses it.

## Limits

The proof establishes only what the existing lattice establishes: here, the sites with a constant base on every path in the discovered code. That the base register held one constant at 935,576 observed transfers (ADR 0341) is observation, not a proof, and is not used as one; far call sites whose base the lattice does not prove remain Tier-2 frontiers. Taz-Mania generation does not complete: the next frontier above blocks it.

## Non-goals preserved

No RAM-code support of any kind (the targets are ROM), no pattern rewrite of the ROM, no global-invariant analysis, no interprocedural framework, no interpreter, JIT or runtime opcode decoding, no per-title rule, no raised ceilings.
