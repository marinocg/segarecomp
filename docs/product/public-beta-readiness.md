# Public-beta readiness

Status at SEG-144-T007 (2026-12-01): **NOT READY. No public beta has been declared.** This page is the checklist, the test matrix and the list of open gaps. It declares nothing and commits to no support. Declaring a beta is the maintainer's decision.

## Open gaps (any of these can block a declaration)

| # | Gap | What closes it |
| --- | --- | --- |
| G1 | **No external onboarding run.** Nobody who did not write the documents has followed the path from install to a released mod, so there is no onboarding friction list. The author-side findings below are not a substitute. | a person outside the work follows [the tutorial](mod-projects.md) on a clean machine and records every point of friction; each is fixed or ticketed |
| G2 | **The three synthetic examples (Genesis, Master System, Sega CD) are not in the hosted catalog.** The patches repository has no published `v0.4.0` release, and the official catalog's 8 packages (SHA-256 below) do not include them. Install from the hosted catalog with hashes, source revisions and capability declarations is **not verified** on any platform. | publish the release, record the publication so the catalog deploys, then run that repository's `docs/examples-validation.md` runbook, hosted and launcher steps included |
| G3 | **No release contains this modding work.** The latest published product release is v0.7.0. The release package smoke test was not run for these changes. | [release readiness](release-readiness.md) |
| G4 | **No unconditional independent Luau validation pass** on any revision, and no independent security audit of the engine ([trust policy](../architecture/luau-trust-policy.md) section 9.2). | a maintainer decision to accept it for a beta as stated, or further review |
| G5 | **The intermittent macOS launcher GUI failure has no established cause.** The launcher now records why its build tool did not start; no failure has been observed since. | a failing hosted run with that text, then a fix |
| G6 | **Platform coverage gaps** listed below ([mod CI platforms](mod-ci-platforms.md)). | per row |
| G7 | **The publisher side of catalog evolution is not enforced** ([stability policy](sdk-stability.md#catalog-evolution)): the patches validator may accept a catalog that released launchers refuse. | the patches repository adopts the gate through its own delivery route |
| G8 | **The stability policy is not linked from the public site.** The site copies product documents at a pinned revision, which cannot include a document before it is merged. | a patches change after this one merges |

## What the modding claims must say (Luau, from the F26 hardening)

A beta announcement or page must not say or imply more than this:

* Luau mods are **restricted scripts for trusted mods**, installed with consent. The engine is **not a security boundary**; it has had no independent security audit.
* One long library call is **not interrupted**: a script can stall or block the game.
* The pinned upstream engine has **open undefined behaviour** for extreme numbers; one sanitizer check (`float-cast-overflow`) is off for six vendored files ([input security](../testing/input-security.md)). No memory access was found to depend on it; that is not a proof.
* Near the memory quota **identical runs can differ** (the upstream collector is paced by host time). Weak tables and some iteration orders are not replay-safe and are **not detected**. The product certifies no replay.
* Instruction-budget accounting is as in earlier builds. The behaviour changes a script can notice, and the performance note for mods with several scripts, are in the [changelog](../../CHANGELOG.md) and must reach migration notes of the release that ships them.

## Release smoke tests

| Test | How to run | Result at this revision |
| --- | --- | --- |
| Official catalog and every published package, through the launcher's own parser and downloader | `launcher_catalog_smoke --product-revision "$(git rev-parse HEAD)"` (opt-in, uses the network and the system `curl`; keeps nothing) | **passed** on Linux, 2026-12-01: 8 of 8 packages downloaded, SHA-256 and claims verified, each `compatible` with its exact declared image identity. Catalog SHA-256 `0735f6ac361bc24c0b4b012ccfc143517f1f67157476524fd1a12e5dc095b097` |
| The same command against a local HTTPS server (good, tampered, empty and missing catalogs) | `launcher_catalog_test` (CI) | passes |
| Building and playing a published package against its game | needs a legally held image; harness or local only | **not run** for every package. One package (Sonic 1 REV00 widescreen) was built and run for [the 32:9 validation](../architecture/widescreen-aspect-matrix.md) |
| Hosted-catalog install of the synthetic examples | patches repository runbook | **not run** (G2) |
| Launcher GUI against the real hosted catalog | by hand | **not run** |
| Release archives | [release workflow](release-readiness.md) | **not run** (G3) |

The catalog smoke test shows that published artifacts match the catalog and can be accepted by this build. It does not show that any package builds, runs or looks right.

## End-to-end examples per platform (synthetic)

All steps on project-authored fixtures, Linux, headless built programs. "Passed" means the named suites passed at this revision locally; CI runs the same suites ([hosts](mod-ci-platforms.md)).

| Platform | init, check, build, test, pack, install, variant build | Suites | Install from the hosted catalog | Support level |
| --- | --- | --- | --- | --- |
| Genesis | passed | `mod_workflow_test` (init), `mod_gameplay_example_test` | **not verified** (G2) | see the matrix; mostly `supported-with-limitations` |
| Master System | passed | `mod_sms_lifecycle_test` | **not verified** (G2) | see the matrix; mostly `supported-with-limitations` |
| Sega CD | passed | `mod_scd_gameplay_test` (the project test BIOS and a synthetic disc) | **not verified** (G2) | **experimental**; limits in [Sega CD mods](sega-cd-mods.md) |

## Capability matrix

The per-platform, per-capability support level is the [support matrix](mod-support-matrix.md) (repeated in the [stability policy](sdk-stability.md#support-level-per-platform-and-capability)), with the tests behind each row. This page does not raise any level.

**Audio.** Guest-native audio is required; each platform is reported as working **only** where a mapped-command test exists for it, on synthetic fixtures: Genesis `supported-with-limitations` (`mod_audio_api_test`), Master System `supported-with-limitations` and Sega CD `experimental` (`mod_audio_platforms_test`). No game has a verified mapping claim here. **Enhanced host audio is optional and gated: unsupported on all platforms, not required for a beta.**

## Host gaps

From [mod CI platforms](mod-ci-platforms.md): played SDL3 programs with mods are not run on macOS or Windows; audio mods are not run in the played Master System or Sega CD programs; the patch, mods and data-location launcher suites run on Linux only; a CD-DA replacement combined with a disc code patch has no integration test; `cl.exe` is not tested as the mod compiler; physical windows, audio devices and controllers are tested nowhere. `genesis_states_test` now runs on Linux only. GCC 15 is checked in CI only for the C++ sound core link; whole Sega CD programs were built with GCC 15.3 locally.

## Checklist: every task marked "required before public release" or "before public beta"

Results are the state of each task when this page was written. "done" means its own acceptance was recorded; it does not remove a gap above. "patches" tasks were delivered in the public patches repository.

| Task | Subject | Result |
| --- | --- | --- |
| SEG-134-T001 to T006 | patches repository policy, layout, site, SDK documentation, catalog format, release pipeline | done (patches) |
| SEG-134-T007 | first validated public releases | done (patches); v0.1.0 and v0.3.0 are published |
| SEG-137-T005 | Luau declarations and editor integration | done |
| SEG-138-T009 | Genesis gameplay example and workflow test | done |
| SEG-141-T007 | Master System mod sets | done |
| SEG-143-T001, T002 | catalog pages; immutable artifacts | done (patches) |
| SEG-143-T005 | publisher provenance, update and rollback | done |
| SEG-143-T006 | end-to-end public release and installation validation | recorded done on the maintainer's attestation; the hosted steps were **not observed** (G2) |
| SEG-143-T007 | synthetic examples with hosted-catalog install validation | recorded done on the maintainer's attestation; the examples are **not in the hosted catalog** (G2) |
| SEG-144-T001 to T004 | cross-OS integration, fuzzing, Luau adversarial testing, determinism | done, with the limits stated above (G4, G5, G6) |
| SEG-144-T005 | geometry and renderer performance, memory, 32:9 quality | delivered with this page: [aspect matrix](../architecture/widescreen-aspect-matrix.md) |
| SEG-144-T006 | stability policy, documentation versioning, migrations | delivered with this page, except the public-site link (G8) |
| SEG-144-T007 | onboarding, smoke tests, this checklist | **open**: onboarding not run (G1) and publication not verified (G2) |
| SEG-145-T012 | cross-platform audio tests and examples | done |
| SEG-145-T014 | audio guide on the public site | done (patches) |
| SEG-147-T011 | Master System gameplay example and workflow test | done |
| SEG-148-T012 | Sega CD synthetic example and workflow test | done |

## Author-side findings while preparing this page

Found by the people doing the work, **not** an onboarding result (G1):

| Finding | Disposition |
| --- | --- |
| `tools/segapatch.py create` accepted `--author`/`--license` for a data-only package and wrote a package the product refuses | fixed; regression in `mod_migration_guide_test` |
| `mod apply` handles typed edits only; for a `bps-image` package the way to see the effective image is `mod install` | documented in the [migration guide](migration-schema-2-to-3.md) |
| With GCC 15, Sega CD `mod test` failed to link | fixed; regression in `genesis_ym2612_device_test` and a GCC 15 CI step |
| A refused restore and `mod test` did not say when a failure depended on host timing | fixed |
