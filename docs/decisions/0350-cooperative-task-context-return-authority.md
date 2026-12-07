# ADR 0350: Return authority for cooperative task contexts (feasibility)

- Status: **Proposed; decision: no-go under the current architecture** (section 8, SEG-153-T061). The operator did not approve
  the R2' and R3 contract departures of the first decision (section 7, kept for the record). Nothing is implemented; SEG-153-T040
  stays a draft. Section 8.5 lists the three missing capabilities that would each need separate architecture approval.
- Tasks: SEG-153-T038 (feasibility, sections 1-7), SEG-153-T061 (bounded refinement and decision, section 8).
- Resolves: ADR 0335 D5 (the evidence it asked for, and a decision).
- First proposal (section 7) would have amended, if approved: ADR 0011 (whole-program return set: its "only proven continuation addresses are members" property no
  longer holds for R2'); ADR 0121 section 5 (a block-route RTS gains authority beyond its static continuation for R3); **the
  SEG-153-T038 contract itself**: the non-goal "no admission of code-address immediates as global return targets" and scope item 4
  "never a global set of immediates" (R2' admits a bounded global class), and scope item 4 "only values stored by the dominating
  pushes of the same stack region to that RTS" together with item 3's dominance question (R3 pairs by decoded-code displacement;
  no dominance or same-region proof is established). R4 would additionally need an ADR 0030
  amendment (section 5) and is not proposed for approval now.
- Unchanged: ADR 0048 (push-then-RTS window), ADR 0049 (`PEA`), ADR 0345 (`MOVE.L #imm,-(A7)`). R3 is a new window kind keyed to
  the RTS identity, not part of ADR 0048.

## 1. Question

An original, DAT-matched Genesis image (Comix Zone (USA)) stops at frame 7 with `unsupported_memory_region` /
`return_target_mismatch`. Its main loop is a cooperative task scheduler. Can an `RTS` that resumes or ends a task be given the
authority it needs, without weakening the fail-closed return guard and without admitting arbitrary code addresses as return
targets?

## 2. Measured mechanisms (aggregate; local diagnostics only)

Diagnostics: the generated program under gdb (stop provenance, guest registers, a watchpoint on the guest stack slot) and static
inspection of the decoded code, local only. Five shapes of one mechanism, each attributed at a measured stop or in the code that
reaches it:

1. **Task creation.** A creation routine derives a frame pointer An (An ≠ A7) from the task record base Am by an address
   computation in the same block. It pushes two code addresses with `MOVE.L #imm,-(An)`: first the task-exit routine (deepest slot),
   then a start trampoline. It pushes one saved register, then in the same block stores the frame pointer into the record
   (`MOVE.L An,d_sp(Am)`) and the task entry into another field (`MOVE.L Ar,d_e(Am)`).
2. **Task resume.** In one block, the scheduler stores the record pointer to absolute memory, loads `MOVEA.L d_sp(Am),A7` (the same displacement as the
   publication), pops one saved register into an address register and executes `RTS`. This is the frame-7 stop; the popped value is
   the start trampoline from shape 1.
3. **USP resume.** A second scheduler exit loads A7 with `MOVE USP,A7`, pops and returns. The popped value is the continuation of
   the call that entered the scheduler (the scheduler stored A7 in USP on entry), so the existing continuation set already covers
   it. **No new authority is needed for this shape.**
4. **Event delivery.** The scheduler writes a *computed* resume address into a task's frame: `MOVEQ #k,Dn; ADD.L d_e(Am),Dn` with
   a small fixed constant k, then `MOVE.L Dn,-(Aj)` and the publication `MOVE.L Aj,d_sp(Am)`. The address is the task entry plus
   k, and no static constant names it. The next shape-2 resume pops it; on the measured route that resume is the first-panel stop
   (about frame 2,025, measured with only the withdrawn global-immediate rule admitted). On the measured Compatibility build that address
   is a compiled identity; whether it is one in general depends on the build's identity set (no new roots are proposed).
5. **Task exit.** A task's top-level routine ends with an ordinary `RTS`, which pops the task-exit address from shape 1. This is
   the stop at about frame 645 when only a shape-2 rule is admitted.

Yields (a task calling the scheduler) leave a genuine `JSR` continuation on the frame, so the existing set already covers them.
Where the frame region itself comes from (the allocation behind the record base) was not traced; the proposed rules do not rely
on it.

## 3. Counts (aggregate)

- Long-immediate pre-decrement stores of code addresses through any register: 5 sites, all through one non-A7 register, none
  through A7. Four of them form the two creation blocks of shape 1: two immediates each, then a frame publication and an entry
  store in the same block. The fifth pushes an address that is already a `JSR` continuation, with no publication in its block.
- Context-switch resume sites whose A7 load uses the publication displacement: 1 (shape 2). USP resume sites in the scheduler: 1
  (shape 3, no new authority).
- Computed resume construction sites: 1.
- Calls into the creation routine variants: 10 direct calls. In 8 of them the entry register is set by a block-local
  `LEA d16(PC),An` immediately before the call; in 2 it comes from earlier code.
- Raw-word scans of the image find many coincidental `MOVEA.L d16(An),A7` / `MOVE.L A7,d16(An)` words in data. The rules below
  pair *decoded* code sites by displacement (R3), which is weaker than real stack provenance; section 5 states that bound honestly.

## 4. Rejected rules

- **Any `MOVE.L #imm,-(An)` immediate joins the return set** (an earlier candidate, implemented locally and withdrawn). A
  pre-decrement store through a non-A7 register is not inherently a stack push; ordinary data structures are built that way, so
  ordinary data stores would create return authority. Rejected.
- **An RTS within 8 instructions after any A7 load gets compiled-entry authority** (an earlier candidate, withdrawn). Block
  proximity is not stack provenance: an A7 load from an alias of the current stack, or from an unrelated pointer, would gain
  authority to reach any compiled routine. Rejected.
- **Displacement-only pairing of save and load sites, without a frame construction.** Too weak (section 3). Rejected.
- **A shadow call stack, a task-scheduler model, runtime provenance tags, interpreting the scheduler.** Out of scope by policy.

## 5. Proposed rules

All facts come from decoded code in the immutable image and from existing proofs. Every admitted value must also be a final
emitted code address. The `RTS` still reads the real stack slot, and its target is checked at run time against the stated finite
set. Anything outside that set keeps the `return_target_mismatch` stop, with the `RTS` uncommitted. No discovery round, root or
ceiling is added; no runtime decoding or per-title code.

**R1 - Task-frame construction (static recognition, block-local).** A *frame block* is one block in which, with a record base
register Am and a frame register An (An ≠ A7, An ≠ Am), neither rewritten in between:
(a) at least two consecutive `MOVE.L #imm,-(An)` pushes whose immediates are all emitted code addresses, optionally followed by
register pushes `MOVE.L Rx,-(An)`;
(b) a publication `MOVE.L An,d_sp(Am)` with **d_sp ≠ 0**.
An optional `MOVE.L Ar,d_e(Am)` in the same block records the entry field. The block defines a layout (d_sp, d_e) and two finite
sets: EXIT = the first immediate pushed (deepest slot), and RESUME = the other immediates. R1 alone grants **nothing**.

**R3 - Context-switch RTS (static recognition, block-local; displacement pairing).** An `RTS` is a context-switch RTS when its own
block contains, in order:
(a) a store of Ak to memory (absolute or register-relative), with Ak not rewritten between that store and (b); the scheduler
shape 2 does this;
(b) `MOVEA.L d_sp(Ak),A7`, where d_sp equals the publication displacement of some R1 layout; Ak ≠ A7;
(c) only long pops into **data or address registers** (`MOVEA.L (A7)+,An`, `MOVE.L (A7)+,Dn`), up to the RTS. Nothing else is
allowed: no other A7 write, no push, no call, no branch, no store through A7. `MOVEM (A7)+` is not covered and stays fail-closed.
The link from the load to the layout is **decoded-code displacement pairing, gated by the existence of an R1 frame block and by the
base-register store**. It is not proof that Ak addresses the same record type.
No dominance relation between the R1 pushes and the R3 load, and no same-stack-region proof, is established. R3 therefore departs
from T038 scope item 4's same-region dominance requirement; approving R3 means approving that departure. The bound on a wrong pairing is the authority
granted, which is a finite set (below), never the compiled-entry set. Authority at a context-switch RTS:
**return set ∪ RESUME(d_sp) ∪ EXIT(d_sp)**.

**R2' - Task exit (bounded global class; a departure from the T038 contract).** EXIT values of a layout join the whole-program
return set **only if at least one R3 site exists for that layout's d_sp**. Then an ordinary `RTS` may return to them, as to a `JSR`
continuation. This is a global admission of specific immediates, which the T038 contract forbids; approving R2' means approving
that departure. The bound: two code-address immediates, a non-zero-displacement publication *and* a matching context-switch RTS
must all exist. RESUME values never join the global set, so an ordinary `RTS` that pops a start trampoline still stops.
A narrower option was considered and not chosen: EXIT authority only at an `RTS` inside a routine that a RESUME or ENTRY value
starts. It needs routine-ownership facts per RTS, and for task bodies reached only through the computed entry (R4) those facts are
not available under current limits.

**R4 - Computed resume (not proposed for approval now).** A *resume construction* is one block that, with one record base Am,
computes `Dn := k + (d_e)(Am)`, pushes `MOVE.L Dn,-(Aj)` and publishes `MOVE.L Aj,d_sp(Am)`, for an R1 layout (d_sp, d_e) with
*both* displacements equal. COMPUTED(d_sp) = { e + k : e ∈ ENTRY(layout) }, where ENTRY = the finite values proven for Ar at the
layout's entry stores. **Under the current analysis ENTRY is empty on this image.** The call-context-sensitive proof (ADR 0030)
selects tracked contexts only for unresolved `JMP`/`JSR (An)` sites, and entry stores are not query sites. The
context-insensitive walk merges callers whose entry is not block-local, which makes the value unknown. And the tracked-context
budget (4) is below the 8 provable callers. Making ENTRY non-empty would need an ADR 0030 amendment: either a new query-site class
with its own budget, or a larger budget. A larger budget is excluded (section 5: no ceiling is added; the M153 "no raised ceilings" constraint), and sharing the existing budget could regress
existing `JMP (An)` proofs. A partial ENTRY would be sound (unproven entries still stop, typed), but which entries are covered
would depend on address order, not on program need. R4 is therefore a **no-go under current limits**. It is recorded for a later,
separate decision. R4's ENTRY proof is whole-program, not block-local.

## 6. Negative cases the rules must keep failing closed (T040 regression plan)

These must stop with `return_target_mismatch` (or the existing typed stop), with no committed return, no PC advance and the slot
not consumed:

- an odd value, or an even value that is not emitted;
- an unrelated but compiled routine popped at a context-switch RTS (not in return set ∪ RESUME ∪ EXIT);
- a corrupted task-frame slot naming an unrelated compiled routine;
- `MOVE.L #imm,-(An)` into an ordinary data structure: a single immediate; no publication; a publication with displacement 0;
- **an R1-shaped data structure with no R3 site** (two code-address immediates pushed through -(An) and the pointer published,
  as a callback stack would): its values gain no authority anywhere;
- an A7 load from an alias of A7 (`MOVEA.L (A7),A7`, `MOVEA.L An,A7` with An = A7), from a displacement not defined by any R1
  layout, without the base-register store, or in a different block;
- an unrelated decoded `MOVEA.L d_sp(Ak),A7` in another routine *without* the R3 shape, popping a RESUME value;
- a pop into a stack-relative destination, a push, or an unclassified stack or control effect between the A7 load and the `RTS`;
- an ordinary `RTS` popping a RESUME value (the start trampoline);
- any computed resume address (R4 is not implemented);
- an alternate entry into the resume block past its A7 load: the authority is a property of the RTS identity, so it must be shown
  never to exceed return set ∪ RESUME ∪ EXIT.

Positive cases: creation then first resume; resume after a saved-register pop; USP resume (existing authority); task exit through
an ordinary `RTS` (R2'); an ordinary `JSR`/`RTS` unchanged. Compatibility and Optimized emission paths, strict C11, deterministic
output, fail-before/pass-after.

## 7. First decision (SEG-153-T038; superseded by section 8)

The operator did not approve the R2' and R3 departures below (2026-12-07). The text is kept as the record of the first proposal.

- **R1 + R2' + R3: conditional go.** It requires operator approval of the ADR 0011 / ADR 0121 section 5 amendments and of the
  T038-contract departures in R2' (bounded global class) and R3 (displacement pairing instead of same-region dominance). Until approved, SEG-153-T040 stays a draft and Comix Zone stays at its frame-7 frontier.
- **R4: no-go under current limits.** It would need an ADR 0030 amendment that is not proposed here.
- **Predicted, not measured, reach if R1 + R2' + R3 are approved:** the frame-7 and frame-645 stops clear (each matches a shape
  those rules admit). The game would then reach the opening panels and stop at the first event delivery (about frame 2,025 on the
  START route, around the start of player movement). No R1-R4 rule has been executed; all measured runs used the withdrawn broader
  rules, which is why this reach is a prediction.
- **Risks for the approval decision.** R2' creates a new global return-authority class that future titles with a matching shape
  also receive. R3's pairing is by displacement, so a wrong pairing adds RESUME/EXIT values (never all compiled code) at an
  unrelated RTS. Everything rests on one image. Amending ADR 0121 section 5 sets a precedent for block-route RTS authority.
- **Alternatives** if the operator declines: approve nothing (Comix Zone stays at frame 7); approve only R1 + R3 without R2'
  (needs only the ADR 0121 section 5 amendment and the R3 departure; no ADR 0011 amendment; predicted stop at frame 645). A bounded data-only BPS experiment could test the remaining route on a modified image, but it
  would be a separate modified-image result and never vanilla compatibility.

## 8. Bounded refinement and decision (SEG-153-T061)

The refinement asked for one mechanism that justifies the initial resume, the computed event resume and task exit together, built
only from existing analyses. It must not pair records by equal field offsets, and must not grant authority merely because an
instruction shape matches. A partial rule that only moves the stop from frame 7 to the event frontier is not acceptable. The probes
below were local and read-only, limited to the creation routines, their incoming calls, frame publication, the scheduler resume
and task-exit paths. They used a temporary dump of the existing whole-program finite-register analysis (the same base walk ADR 0030
starts from), never committed. Results are aggregate.

### 8.1 Entry-argument provability (the input to R4)

- Raw direct calls into the creation variants: 10 (from section 3). In 8 the entry register is set by a block-local
  `LEA d16(PC),An` immediately before the call. In the other 2 it is set by an absolute `LEA` earlier in the same routine, with only
  a call to a lookup helper in between (the helper compares the record's entry field with that register and does not write it).
  Locally, then, each of the 10 entry arguments is a constant.
- **Existing analyses see almost none of it.** Only 1 of the 10 calls is a direct-call edge of the canonical static graph, and its
  entry argument is proven finite there. The other 9 are in code that the static walk does not reach (immutable-ROM AOT identities
  only); the finite-register analysis runs on the canonical graph, so it has no state for them.
- **The record-field store has no proven state.** Neither of the two `MOVE.L Ar,d_e(Am)` entry stores, nor the event-construction
  site, has a state in the canonical finite-register analysis. This holds even though one creation call is a canonical edge with a
  proven entry argument. The cause is **unattributed** (not re-measured within this bounded refinement). The allocator's `RTE`
  return is not the cause: the static walk queues a call continuation independently of the callee's return instruction, the
  finite-register continuation uses the callee footprint (which stops at `RTE` as at `RTS`), and only return-edge synthesis
  (`return_to_continuation`, return-set membership) is limited to `RTS`.
- Therefore ENTRY is not derivable from existing facts, even partially, in a way that links a call-site constant to the record field
  that the computed resume later reads. A dedicated query over "already-proven incoming edges" has 1 edge to work with, and no
  proven path from that edge to the store.

### 8.2 Record association (the link R3 lacked)

- **Origin of the record base and frame pointer (traced):** the creation routine obtains the record from a dynamic heap allocator
  and derives the frame pointer from it in the same block (the frame sits at the top of the same allocation). It then links the
  record into a list whose head is a static RAM address chosen by the creation variant.
- **The scheduler** is a routine called with a static list head (6 callers, each with a block-local absolute `LEA`; 3 distinct
  heads). It walks the list by following each node's link field, and the resume loads A7 from the current node. At the resume load
  the existing analysis has no finite record base (unknown).
- The only static relation between a resumed node and a created record is therefore heap and list shape: allocation, insertion into
  a list with a given head, traversal of the same head. No existing fact covers this, and adding it would be a heap/list shape
  analysis, excluded by policy (no universal pointer analysis).
- **Collision measured in this image:** of the scheduler's 3 list heads, 2 are heads the creation variants insert into. The third
  list is also walked by a separate dispatcher that calls a function pointer stored in each node directly, at the same field offset at which the
  creation records keep the task entry. Records of different roles therefore share field offsets and reach the same scheduler code, so
  displacement pairing would conflate them. Equal offsets are not record identity; this was confirmed rather than assumed.

### 8.3 Task-exit scope

Task routines are entered only through the start trampoline's computed `JMP (An)` from the record's entry field. Restricting EXIT
authority to the top-level `RTS` of those routines needs the routine entries (8.1) and their ownership; neither is established. A
narrow per-site exit rule is therefore not available. The remaining options are the rejected global admission (R2') or nothing.

### 8.4 Synthetic experiment and original image

No authority rule could be justified by static proof, so no prototype rule was implemented and no synthetic positive case could be
honest. The negative catalogue of section 6 stands for any future proposal and should be extended with: a scheduler list shared by
different record roles at equal field offsets; a creation routine whose continuation follows an `RTE`-returning callee (a return-edge-synthesis and return-set case, not a
walk-coverage case); a creation
call outside the canonical static graph. The original-image frontier on `main` is unchanged: the frame-7 stop (measured).

### 8.5 Missing capabilities (each would need architecture approval)

1. **Parameter flow into a record field for creation calls that exist only as AOT identities.** This needs a finite-register
   analysis whose scope includes AOT-only identities, seeded at block-local call-site constants. It is a new analysis scope, not a
   budget change. An `RTE`-returning callee is already handled by the existing continuation walk and footprint proof; only the
   `RTS`-based return-edge synthesis would need extending if return-set membership were required. Why the one canonical creation
   edge does not yield a store state is unattributed and would have to be resolved first.
2. **Heap/list shape association** between an allocation and insertion site and a list-traversal load, so that a resumed record
   can be shown to be a created task record. This is excluded by current policy.
3. **Routine ownership from computed task entries** (depends on 1), so that task-exit authority can be scoped per site.

### 8.6 Decision

**No-go** for SEG-153-T040 under the current architecture. Without 8.5 (1) and (2), no compliant rule clears the frame-7 stop
without either displacement pairing or global authority, both rejected. A rule that clears frames 7 and 645 but not the event
frontier is not proposed. SEG-153-T040 stays a draft pending the operator's decision: cancel it (`no_go`), or approve work on the
missing capabilities as separate architecture tasks. Comix Zone stays at its frame-7 frontier on `main`. A data-only BPS
experiment remains possible as a separately labelled modified-image result, but it is not proposed here and could not substitute
for vanilla compatibility.
