# Genesis G02 regression evidence (SEG-153-T007)

Aggregate-only. Baseline: product `89b31d3` (SEG-153-T002, Compatibility mode). Final head: delivery G02 (`task/seg-153-t004`). Every game was rebuilt at the final head with the same
`segarecomp build --aot-policy compatibility` command and driven by the same routes (startup, play, deep) through `tools/genesis_compat_driver.py run --exe`, with the same pad scripts and
the same region setting as the baseline (Thunder Force IV Japan: japan; The Wily Wars Europe image: europe; others usa). The comparison covers the stop class, frames reached, the **digest of every captured frame** and the audio summary digest;
matching frame counts and non-silent audio are not used as evidence by themselves.

| Game | Routes compared | Result at baseline and final head | Captured-frame digests | Audio digest |
| --- | --- | --- | --- | --- |
| Shinobi III | startup, play, deep | bounded gameplay, about 5,700 frames, no stop (both) | identical | identical |
| Thunder Force IV (Japan) | startup, play, deep | same | identical | identical |
| Aladdin | startup, play, deep | same | identical | identical |
| The Lion King | startup, play, deep | same | identical | identical |
| Gunstar Heroes | startup, play, deep | startup stop at frame 405 and play/deep bounded gameplay (both); the build now finds the work-RAM copy (alias preparation 0 -> 1 alias) | identical | identical on play/deep; the stopped startup run's audio summary digest differs (cause not isolated; no gameplay route is affected) |
| Flicky | startup, play | title, typed stop after input at about frame 404 (both) | identical | identical |
| Rocket Knight Adventures | startup, play | title, typed stop after input at about frame 1251 (both) | identical | identical |
| The Wily Wars (Europe image) | startup, play | `unsupported_z80_execution` at about frame 534 / 307 (both) | identical | identical |
| Beyond Oasis | startup, play | `unsupported_memory_region` at frame 1 (both) | identical | identical |
| Dynamite Headdy | build | baseline: generated-C compile error; final head: builds; startup/play stop `known_but_unemitted_target` at about frame 191 (alias preparation finds a 1,008-byte copy, next frontier is not a verbatim copy) | n/a (no baseline frames) | n/a |
| Taz-Mania, Comix Zone | build | rejected at generate (both; unchanged) | n/a | n/a |

Result: the five previously successful gameplay routes (Shinobi III, Gunstar Heroes play, Thunder Force IV, Aladdin, The Lion King) are unchanged frame-for-frame; no game regressed; one build failure (Dynamite Headdy) is corrected; no new game reaches gameplay. Remaining stops and the decisions they need are in ADR 0335.
