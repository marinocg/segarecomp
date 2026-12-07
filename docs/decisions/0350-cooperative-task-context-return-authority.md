# ADR 0350: Return authority for cooperative task contexts (feasibility)

- Status: **Proposed.** Go, conditional on operator approval of the return-authority amendment in section 5. Nothing in this ADR
  is implemented; the implementation is SEG-153-T040, activated only after that approval.
- Task: SEG-153-T038.
- Resolves: ADR 0335 D5 (the evidence it asked for, and a decision).
- Would amend: ADR 0011 (whole-program return set), ADR 0121 section 5 (a block-route RTS keeps static continuation authority).
- Unchanged: ADR 0048 (push-then-RTS window), ADR 0049 (`PEA`), ADR 0345 (`MOVE.L #imm,-(A7)`).

## 1. Question

An original, DAT-matched Genesis image (Comix Zone (USA)) stops at frame 7 with `unsupported_memory_region` /
`return_target_mismatch`. Its main loop is a cooperative task scheduler. Can an `RTS` that resumes or ends a task be given the
authority it needs, without weakening the fail-closed return guard and without admitting arbitrary code addresses as return
targets?

## 2. Measured mechanisms (aggregate; local diagnostics only)

Diagnostics: the generated program under gdb (stop provenance, guest registers, a watchpoint on the guest stack slot) and static
inspection of the decoded code, local only. Five shapes of one mechanism, each attributed at a measured stop or in the code that
reaches it:

1. **Task creation.** A creation routine builds the task's initial frame through a register other than A7. It pushes two code
   addresses with `MOVE.L #imm,-(An)`: first the task-exit routine (deepest slot), then the start trampoline. It pushes one saved
   register. In the same block it stores the frame pointer into the task record (`MOVE.L An,d_sp(Am)`) and the task entry into
   another field (`MOVE.L Ar,d_e(Am)`), with the same record base Am throughout.
2. **Task resume.** The scheduler stores the record pointer, loads `MOVEA.L d_sp(Am),A7` (the same displacement as the
   publication), pops one saved register with `MOVEA.L (A7)+,An` and executes `RTS`. This is the frame-7 stop; the popped value is
   the start trampoline from shape 1.
3. **USP resume.** A second scheduler exit loads A7 with `MOVE USP,A7`, pops and returns. The popped value is the continuation of
   the call that entered the scheduler (the scheduler stored A7 in USP on entry), so the existing continuation set already covers
   it. **No new authority is needed for this shape.**
4. **Event delivery.** The scheduler writes a *computed* resume address into a task's frame: `MOVEQ #k,Dn; ADD.L d_e(Am),Dn`,
   `MOVE.L Dn,-(Aj)`, then publishes the frame with `MOVE.L Aj,d_sp(Am)`. The address is the task entry plus a fixed offset (k =
   10), and no static constant names it. The next shape-2 resume pops it. This is the stop in the first playable panel (about frame
   2,025 on a START route) once shapes 1 and 2 are admitted.
5. **Task exit.** A task's top-level routine ends with an ordinary `RTS`, which pops the task-exit address from shape 1. This is
   the stop at about frame 645 when only shape 2 is admitted.

Yields (a task calling the scheduler) leave a genuine `JSR` continuation on the frame, so the existing set already covers them.

## 3. Counts (aggregate)

- Long-immediate pre-decrement stores of code addresses through any register: 5 sites, all through one non-A7 register, none
  through A7. Four of them form the two creation blocks of shape 1: two immediates each, then a frame publication and an entry
  store in the same block. The fifth pushes an address that is already a `JSR` continuation, with no publication in its block.
- Context-switch resume sites with the record's saved-SP displacement: 1 (shape 2). USP resume sites in the scheduler: 1
  (shape 3, no new authority).
- Computed resume construction sites: 1 (k = 10).
- Calls into the creation routine variants: 10 direct calls. In 8 of them the entry register is set by a block-local
  `LEA d16(PC),An` immediately before the call; in 2 it comes from earlier code.
- Raw-word scans of the image find many coincidental `MOVEA.L d16(An),A7` / `MOVE.L A7,d16(An)` patterns in data. Matching save
  and load sites by displacement alone would therefore be weak evidence, so the rule below never relies on it.

## 4. Rejected rules

- **Any `MOVE.L #imm,-(An)` immediate joins the return set** (the earlier candidate, implemented locally and withdrawn). A
  pre-decrement store through a non-A7 register is not inherently a stack push; ordinary data structures are built that way, so
  ordinary data stores would create return authority. Rejected.
- **An RTS within 8 instructions after any A7 load gets compiled-entry authority** (the earlier candidate). Block proximity is not
  stack provenance: an A7 load from an alias of the current stack, or from an unrelated pointer, would gain the authority to reach
  any compiled routine. Rejected.
- **Displacement-only pairing of save and load sites.** Too weak (section 3). Rejected.
- **A shadow call stack, a task-scheduler model, runtime provenance tags, interpreting the scheduler.** Out of scope by policy.

## 5. Proposed rule (requires operator approval: it amends ADR 0011 and ADR 0121 section 5)

All facts come from block-local static shapes in the immutable image and from existing finite-value proofs. Every admitted value
must also be a final emitted code address. The `RTS` still reads the real stack slot, and its target is checked at run time
against the stated finite set. Anything outside that set keeps the `return_target_mismatch` stop, with the `RTS` uncommitted.

**R1 - Task-frame construction (static recognition).** A *frame block* is one block in which, with a single record base register
Am and a frame register An (An ≠ A7), neither rewritten in between:
(a) at least two consecutive `MOVE.L #imm,-(An)` pushes whose immediates are all emitted code addresses, optionally followed by
register pushes `MOVE.L Rx,-(An)`;
(b) a publication `MOVE.L An,d_sp(Am)`.
An optional `MOVE.L Ar,d_e(Am)` in the same block records the entry field. The block defines a layout (d_sp, d_e) and two finite
sets: EXIT = the first immediate pushed (deepest slot), and RESUME = the other immediates.

**R2 - Task exit.** EXIT values join the whole-program return set: an ordinary `RTS` may return to them, exactly as to a `JSR`
continuation. RESUME values do **not** join it, so an ordinary `RTS` that pops a start trampoline still stops.

**R3 - Context-switch RTS.** A block-route or AOT `RTS` is a context-switch RTS when the same block contains
`MOVEA.L d_sp(Ak),A7`, for a d_sp defined by some R1 layout, followed only by long pops `MOVEA.L (A7)+,An` or `MOVE.L (A7)+,<ea>`
(no other A7 write, no push, no call, no branch) before the `RTS`. Its authority is the whole-program return set ∪ RESUME(d_sp) ∪
COMPUTED(d_sp). It is never the full compiled-entry set.

**R4 - Computed resume.** A *resume construction* is one block that, with one record base Am, computes `Dn := k + (d_e)(Am)`
(`MOVEQ #k,Dn` or `ADDQ`/`ADDI`, plus `ADD.L d_e(Am),Dn`), pushes `MOVE.L Dn,-(Aj)` and publishes `MOVE.L Aj,d_sp(Am)`, for an
R1 layout (d_sp, d_e) with *both* displacements equal. COMPUTED(d_sp) = { e + k : e ∈ ENTRY(layout) }, where ENTRY is the union of
the finite values proven by the existing finite-register analysis (including the call-context-sensitive proof of ADR 0030) for
Ar at the layout's entry stores. A store whose Ar is not proven finite contributes nothing, so events for that task stop, typed;
nothing is guessed. If no store is proven, COMPUTED is empty.

**Bounds and reasons.** Every rule is block-local. R1 needs two code-address immediates and a publication of the same pointer,
which separates a constructed frame from an ordinary data store. R3 is tied to an R1 layout by displacement *and* by the
publication shape, not by displacement alone. R4 is tied by two displacements and by its own publication. ENTRY uses existing proof
limits, and no ceiling is raised. No discovery round, root or ceiling is added; no runtime decoding or per-title code.

**Treatment of the computed resume.** It is admitted only through R4, as a finite set computed at build time. If the existing
finite proof cannot bound the entries, the event-delivery stop remains, typed. On this image that is the first-panel stop. The
milestone records it rather than broadening authority.

## 6. Negative cases the rule must keep failing closed (T040 regression plan)

These must stop with `return_target_mismatch` (or the existing typed stop), with no committed return, no PC advance and the slot
not consumed:

- an odd value, or an even value that is not emitted;
- an unrelated but compiled routine popped at a context-switch RTS (not in return set ∪ RESUME ∪ COMPUTED);
- a corrupted task-frame slot naming an unrelated compiled routine;
- `MOVE.L #imm,-(An)` into an ordinary data structure (no publication, or a single immediate);
- an A7 load from an alias of A7 (`MOVEA.L (A7),A7`, `MOVEA.L An,A7` with An = A7), from a displacement not defined by any R1
  layout, or in a different block;
- an unclassified stack or control effect between the A7 load and the `RTS`;
- an ordinary `RTS` popping a RESUME value (the start trampoline);
- an unsupported computed resume (a different arithmetic shape, a mismatched displacement, an unproven entry, a different k);
- an alternate entry into the resume block past its A7 load (the authority is a property of the RTS identity, so it must be
  shown not to exceed the stated finite set, never the compiled-entry set).

Positive cases: creation then first resume; resume after a saved-register pop; USP resume (existing authority); event resume with a
proven entry; task exit; an ordinary `JSR`/`RTS` unchanged. Compatibility and Optimized emission paths, strict C11, deterministic
output, fail-before/pass-after.

## 7. Decision

- **Go**, conditional on operator approval of the section 5 amendment. Until then SEG-153-T040 stays a draft, nothing is
  implemented, and Comix Zone stays at its frame-7 frontier.
- Expected reach if approved (from the measured candidate runs, which used broader rules): R1 + R2 + R3 clear the frame-7 and
  frame-645 stops. R4 clears the first-panel event stop only if ENTRY is provable for the delivered task; otherwise that stop
  remains typed.
- A bounded data-only BPS experiment is not proposed here. It would be a modified-image result and could not substitute for
  vanilla compatibility.
