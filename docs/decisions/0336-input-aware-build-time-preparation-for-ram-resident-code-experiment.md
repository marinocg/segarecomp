# ADR 0336: input-aware build-time preparation for input-dependent RAM-resident code (experiment result and go/no-go)

- Status: **Proposed** (evidence for a decision; nothing below is implemented by this record)
- Date: 2026-12-03
- Task: SEG-153-T034 (delivery G08); evidence base: product revision `0e0bad3` (G02 head)
- Related, unchanged: ADR 0049, 0097, 0270, 0271, ADR 0335 D1 option (a)

Aggregate evidence only: no ROM bytes, addresses, traces, disassembly or frames are recorded.

## Experiment

A **temporary local overlay** (not committed; removed before this record) drove the existing build-time ADR 0049 alias/thunk preparation pass with the existing frame-keyed pad script grammar (`<frame>:<player>:<mask>`, as in `SEGARECOMP_PAD_SCRIPT`) and a longer observation window. The pass hook applied entries between dispatches, exactly as the capture seam does between runner slices. No other mechanism changed (same alias/thunk recognizer, same Z80 fixed point, same compile).

- Route: the generic START-and-direction route used by the G01/G02 play runs (34 frame-keyed entries, START taps from frame 300 to 900, directions from frame 1,100 to 2,240); route digest (sha256 of the route text plus the window length, first 16 hex): `57a8dacf33971e40`.
- Window: 2,400 virtual frames (hard cap 6,000 frames, 20 rounds, 30 minutes wall; no cap was hit). Pass instruction budget raised to a finite 4 x 10^9 dispatches.
- Each build was done three ways where relevant: baseline (the shipped input-free 600-frame pass), experiment A, and an independent second experiment build B.

## Results

| | Flicky | Rocket Knight Adventures |
| --- | --- | --- |
| Input-dependent target observed by the pass | **yes** (4 additional RAM-thunk targets beyond the 14 the input-free pass finds) | **yes** (the pass reaches the later stop at about frame 1,248; the runtime stop is at about 1,251) |
| Handled by the existing mechanisms | **yes**: `JMP abs.L` thunk table materialized (ram_thunks 14 -> 18, 84 -> 108 bytes; rounds 15 -> 19; 1 alias unchanged), termination `route_advanced` | **no**: termination `frontier_not_verbatim_copy`, 0 rounds, 0 aliases; the target is a short constructed routine, not a verbatim cartridge copy and not a single `JMP abs` thunk, so neither recognizer applies |
| Build time (same host, same cache state) | pass materialization 61.9 s -> 75.8 s (+14 s, +22 %); whole build 586 s -> 642 s (+10 %, measured under concurrent builds) | pass materialization 22.5 s -> 25.0 s (+2.5 s); whole build 362 s -> 365 s |
| Reproducibility (two builds, same route) | identical alias/thunk counts, identical generated-C digest, identical generated Z80 sources | identical (termination, generated-C digest, Z80 sources) |
| Runtime on the same route with the built program | startup stop at about frame 404 **removed**: the play route reaches its window end (2,400 frames) and the deep route (about 5,500 frames) with no stop and non-silent audio | unchanged: the same typed `known_but_unemitted_target` stop at about frame 1,251 |
| Next stop class | none found through about 5,500 frames on this route | the same class (`known_but_unemitted_target`, work-RAM execution target), now **observed** at build time |

Conclusions of the experiment:

1. For a `JMP abs.L` thunk table constructed after input (Flicky) the existing alias/thunk machinery is **sufficient**; only the build-time observation was missing. This confirms ADR 0335 D1 option (a) for that class.
2. For a short constructed routine (Rocket Knight Adventures) observation alone does **not** help: it needs a different proof/materialization mechanism (D1 option (b), or a bounded constructed-routine recognizer), independent of the route.
3. The pass cost of a long route is small relative to the build (a few percent to a few tens of seconds); round count grows with the number of observed thunks (19 of 20 allowed here: the preparation limit, `kMaxRounds` = 64 in the product, is not the practical bound, the 30-minute build budget is).

## Route identity, boundedness, reproducibility

- **Identity.** The route is data: the ordered `(frame, player, mask)` entries plus the window length. Its digest must be part of the build identity (status record and any build cache key): a different route can observe different RAM code and so produce a different program. The generated program is a function of ROM identity, product revision, region, **route digest and window length**.
- **Boundedness.** The pass is bounded by window frames (cap proposed 6,000), preparation rounds (cap proposed 20; 19 were needed for Flicky, so the cap must be raised or rounds batched before any Flicky-like title is integrated), dispatch budget and wall time. A cap hit must be a typed build outcome, never a silent pass.
- **Reproducibility.** Two builds of the same route gave identical alias/thunk sets, generated-C digests and Z80 sources for both games. No wall-clock or host input reached the generated output.
- **Coverage.** Only the route's paths are covered. Code created on a path the route never takes is not observed and still stops fail-closed at run time with the existing typed stop; no execution of unverified bytes is ever introduced.

## Decision (go/no-go)

**Conditional GO** for a later, separate integration task limited to the **observation** side, with these minimum constraints:

1. A route is supplied explicitly by the caller (a recorded build input, for example a route file referenced by the build or the launcher/package), never inferred silently; the default (no route) is the current input-free 600-frame pass and is byte-identical in output.
2. The route digest and window length are recorded in the build status and are part of every cache identity that keys generated M68K units and the final program.
3. Hard caps (frames, rounds, wall time, dispatches) with a typed failure on a cap hit; the round cap and per-round cost must be re-evaluated for Flicky-like titles.
4. The existing alias identity guard, immutable-image verification and fail-closed execution are unchanged; no interpreter, JIT or runtime decoding.
5. The launcher or consumer states plainly that only the route's paths are covered; a title is "supported" only for what the route plus runtime evidence shows.
6. Rocket Knight Adventures is **not** unblocked by this decision; it needs a constructed-routine mechanism (below).

No production behavior changes in this task; the integration is not accepted by this record.

## Remaining options for the constructed-routine class (ranked)

1. **Bounded constructed-routine proof (D1 (b), narrowed).** Recognize a short routine written into work RAM by immediate stores of known opcode words and executed later, with an immutable-bytes proof of the writes (needs the writer shapes: counts of constructor forms in Rocket Knight Adventures; a soundness argument that the stored words cannot change before execution). Evidence needed: the writer form(s) and a per-instruction byte guard compatible with ADR 0049; combined with this ADR's observation (the build pass then sees the routine's live bytes to propose it).
2. **Observation plus a generalized thunk recognizer** (extend the recognizer from one `JMP abs` to a bounded straight-line routine proposal, still verified by the per-instruction byte guard at run time). Evidence: that the live bytes at the observed target are stable for the route and verified at every execution (the guard already provides this).
3. **Accept the fail-closed stop** and document the limit (the status quo).
