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

## D2. Static `JSR/JMP (d16,An)` control family

**Evidence.** Taz-Mania is rejected at generation with `reached_unresolved_direct_edge` on `JSR (d16,A5)`; static discovery deliberately keeps `(d16,An)` fail-closed (ADR 0009: only `(An)`, `(d8,PC,Xn)` and `(d8,An,Xn)` are represented). The base register is loaded by a nearby constant `LEA`, and the ROM holds about a thousand such call sites: an An-relative call table whose targets are work-RAM thunks (the D1 mechanism).

**Option.** Extend the existing finite-An proof (ADR 0009 producer extension, SEG-007-T178) with the displacement and route the resulting work-RAM targets to the D1 mechanism. It needs a new control family in discovery, the Tier-2 emission and the dynamic-control reports, and is only useful together with D1.

## D3. Build-time Z80 observation region for an ambiguous header

**Evidence.** The Wily Wars image carries the bare region letter `E`, which the region policy (`genesis_region_hint`, SEG-055) treats as ambiguous, so the build observes the Z80 images under the default USA console (the status records `observed_region: usa`). Under the Europe region the game uploads a different Z80 image that was never observed and the run stops with `z80_unknown_image`. This is the documented single-region coverage limit, not a Z80 CPU or device defect.

**Option.** An explicit, recorded observation-region build option (and a launcher default for such images), or observation under every region the header admits. Cost: build time and a cache-identity decision.

## D4. Comix Zone `incomplete C4 static edge`

A generation-stage completeness gate in the C11 emitter rejects one block. Its observable counts (conditional branch, one direct edge, one fallthrough edge, two recorded edges) looked self-consistent in the diagnosis, so the cause is **not attributed**. No correction is proposed until the gate's failing clause is isolated with an instrumented debug build.
