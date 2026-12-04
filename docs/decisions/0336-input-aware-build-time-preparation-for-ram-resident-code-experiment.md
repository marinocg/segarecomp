# ADR 0336: input-aware build-time preparation for input-dependent RAM-resident code (experiment result; no production architecture accepted)

- Status: **Proposed** (the experimental findings are accepted as evidence; no production architecture is accepted or implemented by this record)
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

1. For a `JMP abs.L` thunk table constructed after input (Flicky) the existing alias/thunk machinery is **sufficient**; only the build-time observation was missing. This shows that observation can feed the existing machinery for that class; it does not make observation the accepted production strategy (see Decision).
2. For a short constructed routine (Rocket Knight Adventures) observation alone does **not** help: it needs a different proof/materialization mechanism (D1 option (b), or a bounded constructed-routine recognizer), independent of the route.
3. The pass cost of a long route is small relative to the build, **but the preparation strategy does not scale**: the existing preparation materializes one frontier per round (re-emit, recompile changed units, relink, rerun the generated program). The input-free baseline already needs 15 rounds for Flicky (1 alias, 14 one-`JMP` thunks); the route needs 19 (1 alias, 18 thunks). The round count grows linearly with the number of constructed entries, so a title that constructs a table of N entries costs N rounds. Raising the round limit or the observation window is **not** accepted as the general solution.
4. The effects of a longer window and of scripted input were **not separated** in this experiment (the baseline is the shipped 600-frame input-free pass; the experiment is 2,400 frames with input). The Flicky stop sits after the first START input at about frame 300, so input is necessary there; whether the window alone suffices for any title was not measured. The static-discovery successor measures them separately where practical.

## Procedure (reproduction by another authorized developer)

All inputs are legally held local images; every byte, address and trace stays local.

1. Build the product CLI at `0e0bad3` (`cmake` Release, target `segarecomp`).
2. Apply a local, uncommitted overlay with three small changes: (a) the build's pass-run step reads three environment variables (window frames, pad script text, wall seconds) instead of the fixed constants and raises the dispatch budget to a finite value; (b) the pass hook (`genesis_materialize_hook.c`) parses the pad script and applies each entry between dispatches once the virtual frame is reached (the same rule as the capture seam); (c) nothing else (recognizers, fixed point, compile and link are untouched).
3. `segarecomp build --rom <image> --cc cc --cxx c++ --jobs 4 --aot-policy compatibility --performance-report <file>` once without the variables (baseline) and twice with window 2,400 and the route above (experiments A and B). Read `status.json` (`m68k_alias_preparation`, `z80`) and the build log's `m68k alias preparation:` line.
4. Reproducibility: hash the sorted generated C tree contents and the generated Z80 sources of A and B (content, not paths).
5. Runtime: run the built program through `tools/genesis_compat_driver.py run --exe` with the same route (capture frame 2,400; deep route to about 5,500 frames) with a finite `--budget` and wall timeout.

For the build-time numbers: the baseline and experiment A of each game were built concurrently on one 16-core host, so wall times are indicative (about +/-10 %), while the pass materialization times are the cleaner comparison.

## Route identity, boundedness, reproducibility

- **Identity.** The route is data: the ordered `(frame, player, mask)` entries plus the window length. Its digest must be part of the build identity (status record and any build cache key): a different route can observe different RAM code and so produce a different program. The generated program is a function of ROM identity, product revision, region, **route digest and window length**.
- **Boundedness.** The pass is bounded by window frames (cap proposed 6,000), preparation rounds (the experiment cap was 20; 19 were needed for Flicky, which is evidence that one-frontier-per-round does not scale, not a reason to raise the cap), dispatch budget and wall time. A cap hit must be a typed build outcome, never a silent pass.
- **Reproducibility.** Two builds of the same route gave identical alias/thunk sets, generated-C digests and Z80 sources for both games. No wall-clock or host input reached the generated output.
- **Coverage.** Only the route's paths are covered. Code created on a path the route never takes is not observed and still stops fail-closed at run time with the existing typed stop; no execution of unverified bytes is ever introduced.

## Decision

**Experimental success is not acceptance of a production architecture.** This ADR records what was measured and accepts it as evidence. It decides:

1. **No production integration is accepted.** Input-aware preparation does not become the general discovery strategy for work-RAM executable code. In particular it must never become a mandatory, user-supplied gameplay route required to build an ordinary commercial game, and repeated gameplay exploration is not an acceptable general mechanism. Round limits and observation windows are not raised as a compatibility fix.
2. **The intended direction is static-first, observation-assisted where necessary.** The code that constructs executable RAM (the *producers*: the immediate stores that write opcode words and target addresses) is statically visible in the immutable cartridge; the existing preparation observes only the *consumers*, one frontier per round. The next step is a bounded investigation of the producers: whether a complete, verified thunk table can be recovered and materialized as one batch from static facts, with the existing observation evidence only as a bounded batch input, and with the existing single-frontier preparation kept as the fallback (successor task SEG-153-T041).
3. **Input-aware preparation remains an optional development or fallback mechanism**, to be integrated (SEG-153-T039, stays a conditional draft) only if the static alternatives are measured to be insufficient. If it is ever integrated, the constraints from this experiment apply: explicit caller-supplied route, route digest and window length in the build identity and every cache key, typed failure on any cap hit, the default (no route) byte-identical to today, only the route's paths covered and stated as such.
4. Rocket Knight Adventures is not unblocked by observation; its constructed routine needs a recognizer or proof mechanism (investigated in the same successor).
5. The alias identity guard, immutable-image verification and fail-closed execution are unchanged. No interpreter, JIT or runtime opcode decoding; no arbitrary RAM contents are admitted merely because they decode.

## Options for the constructed-routine class (to be ranked by the successor measurements)

1. **Bounded constructed-routine proof (D1 (b), narrowed).** Recognize a short routine written into work RAM by immediate stores of known opcode words and executed later, with an immutable-bytes proof of the writes (needs the writer shapes: counts of constructor forms in Rocket Knight Adventures; a soundness argument that the stored words cannot change before execution). Evidence needed: the writer form(s) and a per-instruction byte guard compatible with ADR 0049; combined with this ADR's observation (the build pass then sees the routine's live bytes to propose it).
2. **Observation plus a generalized thunk recognizer** (extend the recognizer from one `JMP abs` to a bounded straight-line routine proposal, still verified by the per-instruction byte guard at run time). Evidence: that the live bytes at the observed target are stable for the route and verified at every execution (the guard already provides this).
3. **Accept the fail-closed stop** and document the limit (the status quo).

The successor compares: (A) static producer recognition, (B) bounded batch discovery of a verified thunk table using existing observation evidence, (C) the existing single-frontier preparation as the fallback, and uses the simplest that succeeds. **Batching is not discovery independence:** option B may reduce preparation rounds yet still depend on input-aware observation to find the entries; a successful batch materialization is therefore never treated as proof of route-independent static discovery, and the two properties (rounds saved, route independence) are measured and reported separately.

## G09 update (2026-12-03)

The static-first investigation requested above is recorded in ADR 0338: static producer recognition recovers the whole Flicky thunk table route independently (15 -> 2 preparation rounds, identical production-route digests); Rocket Knight Adventures needs a different mechanism (not closed-producer). Input-aware preparation (SEG-153-T039) is not activated.
