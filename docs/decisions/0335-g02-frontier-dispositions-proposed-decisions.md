# ADR 0335: G02 frontier dispositions and the decisions they leave open (proposed)

- Status: **Proposed** (evidence-gated; nothing below is implemented by this record)
- Date: 2026-12-02
- Task: SEG-153-T005, SEG-153-T006, SEG-153-T033 (delivery G02); evidence base: the SEG-153-T002 baseline at product revision `89b31d3`
- Related, unchanged: ADR 0009, 0011, 0025, 0028, 0049, 0097, 0121, 0270, ADR 0334 (accepted, this delivery)

Aggregate evidence only: no ROM bytes, addresses, traces or disassembly are recorded. Each frontier names a mechanism class, the images that expose it and the smallest next step.

## D1. RAM-resident executable code that the build-time preparation does not observe or that is not immutable

**Evidence.** Four qualified images stop fail-closed with `known_but_unemitted_target` at a work-RAM execution target:

| Image | Target class (private diagnosis, class only) | Why the existing mechanism does not cover it |
| --- | --- | --- |
| Flicky, Rocket Knight Adventures | a routine or `JMP abs.L` thunk table constructed in work RAM by the game after the START input | the alias/thunk preparation (ADR 0049, 0097, 0270) runs an input-free pass over 600 frames, so code created only on an input-dependent path is never observed |
| Gunstar Heroes, Dynamite Headdy | a 1,008-byte verbatim ROM copy executed from work RAM (found by the preparation once ADR 0334 resolves the target spelling), then a second frontier inside the copied span whose RAM bytes no longer match the immutable copy | the identity guard (ADR 0049) fails closed because the RAM region is reused or modified after the copy: the code is not immutable |

**Options (none selected).** (a) let the preparation consume a caller-supplied deterministic input route (build identity must then include the route digest; coverage is only the route); (b) statically prove inline constructors of thunks and small routines (bounded writers of known opcode words); (c) accept the fail-closed stop and document the limit. Each preserves "no interpreter, JIT or runtime decoding".

**Required evidence before a decision.** For (a): the replay format's determinism and the launcher's ability to supply a route; for (b): the writer shapes in the four images (counts of constructor forms) and a soundness argument; for the modified-copy case: whether a bounded set of mutable windows can be proven.

**G08 update (2026-12-03).** The two experiments this decision required are recorded in ADR 0336 (input-aware preparation: sufficient to feed the existing machinery for a `JMP abs.L` thunk table, not for a constructed routine; **no production input-aware preparation is accepted**, the direction is static-first with observation only as an optional fallback) and ADR 0337 (the modified copy is a single two-state self-modified opcode word shared by both images: bounded, statically enumerable; a finite instruction-variant mechanism is drafted, not implemented). Option (a) above is therefore not selected.

## D2. Static `JSR/JMP (d16,An)` control family

**Evidence.** Taz-Mania is rejected at generation with `reached_unresolved_direct_edge` on `JSR (d16,A5)`; static discovery deliberately keeps `(d16,An)` fail-closed (ADR 0009: only `(An)`, `(d8,PC,Xn)` and `(d8,An,Xn)` are represented). The base register is loaded by a nearby constant `LEA`, and the ROM holds about a thousand such call sites: an An-relative call table whose targets are work-RAM thunks (the D1 mechanism).

**Option.** Extend the existing finite-An proof (ADR 0009 producer extension, SEG-007-T178) with the displacement and route the resulting work-RAM targets to the D1 mechanism. It needs a new control family in discovery, the Tier-2 emission and the dynamic-control reports, and is only useful together with D1.

## D3. Build-time Z80 observation region for an ambiguous header

**Evidence.** The Wily Wars image carries the bare region letter `E`, which the region policy (`genesis_region_hint`, SEG-055) treats as ambiguous, so the build observes the Z80 images under the default USA console (the status records `observed_region: usa`; 2 images). Under the Europe region the game uploads a different Z80 image that was never observed and the run stops with `z80_unknown_image` at about frame 534.

**Bounded experiments (same qualified image, same Europe run-time region, temporary local configuration, nothing committed).**

| Experiment | Build observation | Z80 images | Startup route at Europe |
| --- | --- | --- | --- |
| Baseline (G01) | usa (header ambiguous) | 2 | `z80_unknown_image` stop at frame 534, silent |
| A: observation forced to Europe (existing materialization mechanism) | europe | **3** | the frame-534 stop is **passed**; non-silent audio; a **new** `z80_unknown_image` stop at frame 1172 (play route: 622) |
| B: existing `--z80-static 1` mode | usa | 2 | unchanged stop at frame 534: the static mode does **not** establish the missing image |

Conclusion: the region hypothesis is **confirmed in part**: observing under the run-time region establishes one missing image and moves the frontier, so single-region observation is a real cause. It is not the whole cause: a further image appears later than the 600-frame observation window (`kObservationFrames`) and/or on an input-dependent path, so the Wily Wars Z80 coverage is not complete with the region fix alone. `--z80-static 1` is disproven as a remedy for this image.

**Option.** An explicit, recorded observation-region selection (one region, named in the status and part of the Z80 cache identity; the launcher passes the run-time region), evaluated together with the observation-window length for this class. Observing every region is not proposed.

## D4. Comix Zone `incomplete C4 static edge` (attributed and corrected in this delivery)

**Cause.** The block's terminal is a `JSR (abs.W)` to a work-RAM address. Discovery records no call edge (the callee is not admitted), and the emitter completeness gate required one, so the whole program was rejected. The product already repaired the same shape for a direct `JMP` (retain the block, typed pre-effect stop); the `JSR` case had no equivalent.

**Correction.** The same repair for a statically foldable direct `JSR` with no admitted edge (the gate stays strict for everything else; the continuation is never pushed because the stop is pre-effect). Synthetic generated-native test: before the change the program is rejected with the Comix Zone message; after it builds and stops with `known_but_unemitted_target`. On the qualified image the build now passes generation and compilation; the run stops at frame 7 with `unsupported_memory_region` / `return_target_mismatch` (an RTS whose popped target is not in the return set), a new frontier behind the removed rejection that is **not** addressed here.

**Next frontier (attributed with a debug build, class only).** The stopping `RTS` pops a ROM code address that no `JSR` pushed: the program builds a new task's stack with `MOVE.L #<code address>,-(An)` (an `An` other than A7), later switches A7 (`MOVEA.L d(An),A7`) and returns through it (a cooperative task-switch / task-entry idiom). The block-route `RTS` keeps its static continuation authority (ADR 0121 section 5; the ADR 0048 computed-jump relaxation applies only to an AOT-only `RTS` within a push-then-`RTS` window on A7), so the popped value is not a member of the return-target set. A correction needs the immediates stored through another stack pointer to become return-target and discovery roots (or a stack-switch window for ADR 0048) and is an amendment of ADR 0048/0121, not a bounded repair; it is recorded as an evidence-gated successor (D5).

## D5. Return authority across a stack switch (task-entry addresses)

**Evidence.** Comix Zone stops at frame 7 (`return_target_mismatch`) on the idiom above (the same idiom class is plausible in other cooperative-multitasking titles; no other corpus image reproduces it). **Options.** (a) include code-address immediates stored with `MOVE.L #imm,<memory>` as discovery roots and return-target members (same soundness argument as the existing pushed-code-address set: the guard only admits known compiled identities); (b) extend the ADR 0048 window with an A7 stack switch. **Required evidence.** The count and shape of such stores in the image and a soundness argument that a corrupted stack still stops fail-closed.
