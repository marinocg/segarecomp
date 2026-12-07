# Compatibility ledger

[`compatibility-ledger.json`](compatibility-ledger.json) is the project's one public, versioned record of **which platforms exist, which games were actually tried, how well, and on what evidence**.
It is a *reporting* document. It does not change the launcher's capability detection, the build admission rules or any runtime behavior, and it contains no ROM, BIOS, screenshot, trace or
other commercial-derived data.

`python3 tools/check_product_truth.py` validates it (the `product_truth_test` CTest case runs the same gate). The gate uses only public files of this repository and needs no network.

## Two separate dimensions

The ledger keeps **how far a game got** apart from **how good the evidence for that is**. They are different questions and one never implies the other.

| `execution_level` | Meaning |
| --- | --- |
| `unknown` | nothing is claimed |
| `boot` | the program starts and runs its start-up |
| `title` | a title screen is reached |
| `gameplay` | gameplay is reached |
| `playable` | the game can be played for a meaningful stretch |
| `completed` | the game was played from start to finish |

| Evidence `category` | Meaning | Highest level it supports alone |
| --- | --- | --- |
| `synthetic_implementation_tests` | project-authored tests with no commercial software | `unknown` for a game |
| `reference_comparison` | checkpoints compared with an independent reference | `gameplay` |
| `automated_gameplay_route` | a deterministic scripted route on a commercial game | `gameplay` |
| `maintainer_reported_playthrough` | a human playthrough reported by the maintainer; no independent replay | `completed` |
| `independently_reproduced_completion` | completed again by someone else, or by a recorded and replayed run | `completed` |
| `untested` | nothing known | `unknown` |

A human completion is therefore recorded as `maintainer_reported_playthrough`. It never silently becomes an automated or independently validated run: the gate rejects `playable` or `completed`
resting only on automated checkpoints, `completed` without a human report, and a human completion with an unknown build mode that does not say which conditions are unknown.

## Sections

* `platforms[]`: `id`, `name`, `status` (`implemented` | `experimental` | `planned`), `cpu_mode`, `capabilities`, `limitations`, `evidence`. A planned platform lists no capability and has `cpu_mode` `none`.
* `games[]`: `id`, `platform`, `title`, `edition` (or `null` when unknown), `execution_level`, `evidence[]` (`category`, `scope`, `refs`), `build_mode` (`compatibility` | `optimized` | `file_first_structural` | `unknown`),
  `input` (`original`; a patched run is a `patch_packages` entry), `blockers`, `untested`, and `unknown_conditions` for human reports whose conditions were not recorded.
* `patch_packages[]`: game-specific `.segapatch` packages. Their `distribution` is `maintained_outside_repository` unless a package is actually attached to a release; the gate refuses `release` until a release asset is recorded.
  Each entry states what it provides, whether it changes gameplay, the validated scope and what was not tested.
* `features[]`: optional product features with `status` (`implemented` | `partial` | `experimental`), `released_in` (the latest published release, or `null` when the feature exists only on `main`) and `available_on_main`.

`evidence.refs` are repository paths (checked to exist), `ADR NNNN` (the decision file must exist) or `PR #N`. A broken reference fails the gate.

## Updating it

1. Change the JSON together with the prose that makes the same claim (README, platform pages). `check_product_truth.py` checks that they agree on the facts listed in its header.
2. When a release is published, set `latest_release` and move the features it contains to `released_in`.
3. Do not raise an `execution_level` without evidence in the right category. Do not describe a human report as an automated run.

The ledger records what the evidence supports today; it is not a promise about any title that is not listed.

## Genesis games qualified by scripted routes

Eight Genesis games were evaluated on 2026-12-05 at product revision `40df754e7feca60542b897598791a3d272c5004b` with **bounded deterministic scripted routes** (frame-keyed pad scripts run through the existing headless driver and the SDL3 viewer's script seam; automated routes, not human playthroughs, which the earlier entries above record separately). Seven were gameplay-qualified then (recorded at `gameplay`); the eighth, The Lion King, had a title-level result only and was re-qualified at `gameplay` on 2026-12-07 (below). None is claimed `playable` or `completed`, and automated evidence never supports more than `gameplay`.

**How a route was judged.** A route counts only if (1) inspected frames show the intended state, a *started game* and not an attract demonstration, a cutscene or a paused screen; (2) the player responds to the route's input, checked against a **no-input control** run of the same route whose player must stand idle; and (3) the route replays with identical frame and audio digests. Routes that fail these checks are not evidence: for example, the title-screen attract demonstration of one game plays by itself and was therefore not used. Where the generated program looked wrong, an independent reference emulator (Mednafen 1.29.0) was consulted before anything was attributed to segarecomp.

| Game (exact image) | Level | Build mode | What the route shows | Limits |
| --- | --- | --- | --- | --- |
| Shinobi III (USA) | gameplay | Compatibility; Optimized identical on the route | boot, menu, first stage with movement, jumps and attacks; 2,473 frames | bounded route only |
| Gunstar Heroes (USA) | gameplay | Compatibility only | weapon and stage select, first stage with movement and combat; 3,555 frames | audio degraded (the Z80 sound driver is not running at build); the Optimized build stops before the game starts |
| Thunder Force IV (Japan, region set to Japan) | gameplay | Compatibility; Optimized identical on the route | stage-select map, first stage with flight and fire; 2,702 frames | Japan image only |
| Aladdin (USA) | gameplay | Compatibility; Optimized identical on the route | story screens skipped, first level with running, jumping, combat and apples; 5,953 frames | bounded route only |
| Flicky (USA, Europe) | gameplay | Compatibility; Optimized identical on the route | first round with movement and scrolling; 2,792 frames | bounded route only |
| Dynamite Headdy (USA, Europe) | gameplay | Compatibility only | the first scene, whose camera and boss sequence advance on their own (also in the reference); a small player sprite responds | the scene stops with a typed diagnostic at about frame 6,590; one opening-demo skip moment stops; audio degraded; the Optimized build stops before the game starts |
| Beyond Oasis (USA) | gameplay | Compatibility; Optimized identical on the route | title, save slot, name entry, cutscenes, first area, ring menu; the in-game SAVE wrote the battery SRAM, it was committed at a clean shutdown and the restarted game's slot screen showed it | functional persistence of one bounded new-game save, not byte-identical to the reference (32 differing SRAM byte positions, consistent with run-dependent fields but not individually attributed); five transient wrong-palette frames when the opening cutscene is skipped; other save locations untested |
| The Lion King (USA, Europe, Japan) | title | not qualified for gameplay | title and the attract demonstration (not gameplay evidence); a started game reaches level 1 and stops with a typed unresolved-indirect-target diagnostic about 120 frames in | blocked until the stop is resolved |
| The Lion King (USA, Europe, Japan), re-qualified 2026-12-07 at `7efce40` | gameplay | Compatibility; Optimized identical on the route | START at the title, the opening of the first level with walking and jumping; idle animations play; 9,850 frames; viewer quick load, rewind and clean shutdown pass | the route stalls at the first climb (the reference stops at the same place with comparable input), so the end of the level was not reached; the first row is the historical result at `40df754` |

In scripted viewer runs of the seven games gameplay-qualified on 2026-12-05 (and of The Lion King at its 2026-12-07 re-qualification), quick load and rewind each restored the expected control-frame digest and the window closed cleanly; this is an observable restoration check, not proof of exhaustive machine-state equivalence. Functional persistence (the game's own save written, kept across a restart and read back) is a different statement from complete gameplay qualification, and a modified-image experiment is never recorded here (every entry is the original image). Unverified images are not listed; the other primary corpus games (Comix Zone, Taz-Mania, Rocket Knight Adventures, Mega Man: The Wily Wars) are not listed because they do not yet reach a qualifying level.

**The Lion King re-qualification (2026-12-07).** The stop recorded in its first row was one mechanism: a register-indirect call through a callback whose high byte carries data. It is corrected by ADR 0349 (a computed jump or call targets the 24-bit program-bus address). The game was re-qualified with the same route protocol at revision `7efce40d5c0d0eb657f18251bd15d188e17e36f1`. Audio: native driver, status supported, non-silent, no sound fault on the route.
