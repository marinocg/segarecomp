# Genesis G02 regression evidence (SEG-153-T007)

Aggregate-only (no ROM bytes, frames, audio, addresses or traces). Baseline: product `89b31d3` (SEG-153-T002, G01). Final: delivery G02 at the head named in the pull request (final code `e1a921e`; later commits are documentation only).
Every game was rebuilt at the final head with the same `segarecomp build` command and driven by the same routes (startup: no input; play: frame-keyed pad script to about frame 2,200; deep: the same pattern to about frame 5,700) through
`tools/genesis_compat_driver.py run --exe`, with the same region as the baseline (Thunder Force IV Japan: japan; The Wily Wars Europe image: europe; others usa). The comparison covers the stop class, frames reached, the **digest of every captured frame** and the audio summary digest.
Matching frame counts and non-silent audio are not used as evidence by themselves; the audio and frame digests are compared and every difference is explained.

## Compatibility mode (`--aot-policy compatibility`)

| Game | Routes | Baseline -> G02 head | Captured-frame digests | Audio digest |
| --- | --- | --- | --- | --- |
| Shinobi III | startup, play, deep | bounded gameplay (about 5,700 frames, no stop) -> same | identical | identical |
| Thunder Force IV (Japan) | startup, play, deep | same | identical | identical |
| Aladdin | startup, play, deep | same | identical | identical |
| The Lion King | startup, play, deep | same | identical | identical |
| Gunstar Heroes | startup | typed stop `known_but_unemitted_target` at frame 405 -> same stop, same frame | identical | **differs, explained below** (both silent) |
| Gunstar Heroes | play, deep | bounded gameplay (2,202 / 5,704 frames) -> same | identical | identical |
| Flicky | startup, play | title; typed stop after input at about frame 404 -> same | identical | identical |
| Rocket Knight Adventures | startup, play | title; typed stop after input at about frame 1,251 -> same | identical | identical |
| The Wily Wars (Europe image) | startup, play | `unsupported_z80_execution` at about frame 534 / 307 -> same | identical | identical |
| Beyond Oasis | startup, play | `unsupported_memory_region` at frame 1 -> same | identical | identical |
| Dynamite Headdy | build, startup | generated-C compile error -> builds; typed stop `known_but_unemitted_target` at about frame 191 | n/a (no baseline frames) | n/a |
| Comix Zone | build, startup | rejected at generation ("incomplete C4 static edge") -> builds and compiles; stops at frame 7 with `return_target_mismatch` | n/a | n/a |
| Taz-Mania | build | rejected at generation -> unchanged | n/a | n/a |

## Optimized mode (`--aot-policy optimized`), the five games compared in G01

| Game | Routes | Baseline -> G02 head | Captured-frame digests | Audio digest |
| --- | --- | --- | --- | --- |
| Shinobi III | startup, play, deep | about 5,700 frames, no stop -> same | identical | identical |
| Aladdin | startup, play, deep | same | identical | identical |
| The Lion King | startup, play, deep | same | identical | identical |
| Thunder Force IV (Japan) | startup, play, deep | same | identical | identical |
| Gunstar Heroes | startup | stop at frame 405 -> same | identical | differs, explained below (both silent) |
| Gunstar Heroes | play, deep | typed stop `unresolved_indirect_target` at about frame 1,793 / 1,561 -> same | identical | identical |

## Explained differences and attributions

- **Gunstar Heroes startup audio digest (both modes).** Both runs are silent (non-silent flag false, sound fault 0), have identical dispatch counts and identical captured frames; the only difference is the sound sample count (298,944 -> 298,975, +31 samples, about 0.01 %). Cause: ADR 0334 lets the build-time preparation admit the work-RAM copy (alias preparation 0 -> 1 alias), so the final program executes a few more instructions of the RAM routine before the identity guard stops it at the same frame; more guest time passes, so more silent samples are produced and the digest of the (silent) stream differs. It is an expected consequence of the intended correction, not a regression, and no gameplay route is affected.
- **Gunstar Heroes Optimized-only stop.** The Optimized play-route stop (`unresolved_indirect_target`) is a runtime-selected `JMP (An)` whose target is a ROM address outside the selective admission set (a dynamic jump-table target the broad Compatibility mode includes). It is an Optimized selective-admission coverage gap, a different mechanism from the work-RAM code frontiers; it is unchanged by G02 and belongs to the Compatibility-versus-Optimized comparison (SEG-153-T014).

## Result

All five previously successful gameplay routes are unchanged frame-for-frame in both modes; no game regressed; one build failure (Dynamite Headdy) and one generation rejection (Comix Zone) are corrected; no new game reaches gameplay. Remaining stops and the decisions they need are in ADR 0335.
