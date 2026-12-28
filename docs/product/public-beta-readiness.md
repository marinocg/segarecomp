# Public-beta readiness

Status at SEG-144-T007 (2026-12-01): **NOT READY. No public beta has been declared.** This page is the checklist, the test matrix and the list of open gaps. It declares nothing and commits to no support. Declaring a beta is the maintainer's decision.

## Open gaps (any of these can block a declaration)

| # | Gap | What closes it |
| --- | --- | --- |
| G1 | **No human outside the work has onboarded.** An **AI agent** that did not write the documents followed them from a clean workspace (below). It is **not** external user testing: it reads source when stuck, does not use a window, and cannot say what confuses a person | the maintainer decides whether the agent run is enough for a beta, or a person follows [the tutorial](https://marinocg.github.io/segarecomp-patches/modding/first-mod/) and records friction |
| G2 | **Closing the published Genesis example reports a failure.** In the launcher journey (below) the mod ran correctly, but when the game window closed the program exited 1 and the launcher reported that the game **stopped unexpectedly**. The generated program writes no end-of-run report on a closed window when its build records an unsupported instruction (this fixture ends with `reset`). It happens with and without a mod and at product `3daa429`, so these changes did not introduce it; other images whose build records such a form are affected too | a product fix with a regression (ticketed; **recommended before any beta**) |
| G3 | **Resolved by v0.10.0 for the Linux archive only.** v0.14.0 (2026-12-28, tag `a4c1d5a`): its five files matched `SHA256SUMS.txt`, and by hand its **Linux** archive and AppImage passed the tag's package smoke test, and the archive's CLI passed the public first-mod tutorial (the Windows and macOS files passed only the release workflow's packaging smoke test). v0.13.0 (2026-12-23, tag `9a85494`): its three archives matched `SHA256SUMS.txt`, and by hand its **Linux** archive passed the tag's package smoke test and the public first-mod tutorial, and its **Windows** archive built one Saturn title from the command line (the macOS archive passed only the release workflow's packaging smoke test). v0.12.0 (2026-12-09, tag `de311e8`): its three archives matched `SHA256SUMS.txt`, and by hand its **Linux** archive passed the tag's package smoke test and the public first-mod tutorial (the Windows and macOS archives passed only the release workflow's packaging smoke test). v0.11.0 (2026-12-07, tag `5403e4e`): its three archives matched `SHA256SUMS.txt`, and by hand its **Linux** archive passed the tag's package smoke test and the public first-mod tutorial (the Windows and macOS archives passed only the release workflow's packaging smoke test). v0.10.0 (2026-12-02, tag `cd2211d`) contains this modding work. Its **Linux** archive matched `SHA256SUMS.txt`, passed the tag's package smoke test and the public first-mod tutorial on 2026-12-02; the Windows and macOS archives passed the release workflow's packaging smoke test but were **not** run by hand. The synthetic examples published in patches v0.4.0 were validated at `3daa429`, which predates the GCC 15 fix | [release readiness](release-readiness.md) |
| G4 | **No unconditional independent Luau validation pass** on any revision, and no independent security audit of the engine ([trust policy](../architecture/luau-trust-policy.md) section 9.2). | a maintainer decision to accept it for a beta as stated, or further review |
| G5 | **The intermittent macOS launcher GUI failure has no established cause.** The launcher now records why its build tool did not start. It did not recur in the final macOS runs of this work, which is not evidence that it is gone | a failing hosted run with that text, then a fix |
| G6 | **Platform coverage gaps** listed below ([mod CI platforms](mod-ci-platforms.md)). | per row |
| G7 | **The publisher side of catalog evolution is outside this repository** ([stability policy](sdk-stability.md#catalog-evolution)). A gate that applies the supported launcher's rules to the published catalog is proposed in [patches PR 24](https://github.com/marinocg/segarecomp-patches/pull/24); it is a mirror of the parser and must be updated when the patches repository's product pin moves | that change merged, and kept current |
| G8 | **The stability policy and migration documents are not linked from the public site.** The site copies product documents at a pinned revision, which cannot include a document before it is merged | a patches change after this one merges |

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
| Official catalog and every published package, through the launcher's own parser and downloader | `launcher_catalog_smoke --product-revision "$(git rev-parse HEAD)"` (opt-in, uses the network and the system `curl`; keeps nothing) | **passed** on Linux, 2026-12-01, product revision `9b53ed9` (later changes are documentation only): 11 of 11 packages downloaded, SHA-256 and claims verified. For its exact declared image each Genesis package is `compatible`; the Master System and Sega CD examples are `unsupported_platform` (the launcher installs Genesis mods only: use the command line). Catalog SHA-256 `b67bb37d9e0043365ed25dd14684a264440c207495391b7ddd2dc79609be1202` |
| The same command against a local HTTPS server (good, tampered, empty and missing catalogs) | `launcher_catalog_test` (CI) | passes |
| Building and playing a published package against its game | needs a legally held image; harness or local only | **not run** for every package. One package (Sonic 1 REV00 widescreen) was built and run for [the 32:9 validation](../architecture/widescreen-aspect-matrix.md) |
| Hosted-catalog install of the synthetic examples (command line) | patches repository `hosted-examples` workflow ([run 46665338110](https://github.com/marinocg/segarecomp-patches/actions/runs/46665338110), patches `3c353d3`, product CLI at `3daa429`, hosted Linux) | **passed** for Genesis, Master System and Sega CD: download through the hosted catalog, size and SHA-256, an altered copy refused at the digest check, wrong image refused, install without and with approval, `mod test` (2 scenarios each), build from the installed package, bounded run with the mod unfaulted |
| Site download in a browser | scripted headless Chromium on the live site: front page, catalog, package page, Download | **passed** for the three synthetic examples (page, catalog and file digests equal). No person used a visible browser |
| Launcher window against the real hosted catalog (Genesis) | the launcher of a CI **release-candidate** Linux archive (built from `814b948`; product code unchanged through `9b53ed9`), automation script, dummy display | turn on, refresh, download, approval sheet (read from a screenshot), approve, build with the bundled compiler, play with the mod unfaulted: **passed**. Closing the game: **failed** (G2). No physical window, device or person |
| Release-candidate archives (not published) | the release workflow on the pull request | package smoke test, the packaged SDK sample included, **passed** on linux-x86_64, windows-x86_64 and macos-arm64 at `9b53ed9` |
| Published v0.9.1 Linux archive | its tag's package smoke test, and the Genesis example with its CLI | **passed** (2026-12-01); published Windows and macOS archives **not run** (G3) |
| Published v0.14.0 Linux archive and AppImage | the tag's package smoke test on both, and the public first-mod tutorial with the archive's CLI | **passed** (2026-12-28); the Windows and macOS files matched `SHA256SUMS.txt` and passed the release workflow's packaging smoke test, **not run by hand** |
| Published v0.13.0 Linux archive | its tag's package smoke test, and the public first-mod tutorial with the archive's CLI | **passed** (2026-12-23); the Windows and macOS archives matched `SHA256SUMS.txt` and passed the release workflow's packaging smoke test; by hand, the Windows archive only built one Saturn title |
| Published v0.12.0 Linux archive | its tag's package smoke test, and the public first-mod tutorial with the archive's CLI | **passed** (2026-12-09); Windows and macOS archives matched `SHA256SUMS.txt` and passed the release workflow's packaging smoke test, **not run by hand** |
| Published v0.11.0 Linux archive | its tag's package smoke test, and the public first-mod tutorial with the archive's CLI | **passed** (2026-12-07); Windows and macOS archives matched `SHA256SUMS.txt` and passed the release workflow's packaging smoke test, **not run by hand** |
| Published v0.10.0 Linux archive | its tag's package smoke test, and the public first-mod tutorial with the archive's CLI | **passed** (2026-12-02); Windows and macOS archives matched `SHA256SUMS.txt` and passed the release workflow's packaging smoke test, **not run by hand** |

The catalog smoke test shows that published artifacts match the catalog and can be accepted by this build. It does not show that any package builds, runs or looks right.

## End-to-end examples per platform (synthetic)

All steps on project-authored fixtures, Linux, headless built programs. "Passed" means the named suites passed at this revision locally; CI runs the same suites ([hosts](mod-ci-platforms.md)).

| Platform | init, check, build, test, pack, install, variant build | Suites | Install from the hosted catalog (command line) | Support level |
| --- | --- | --- | --- | --- |
| Genesis | passed | `mod_workflow_test` (init), `mod_gameplay_example_test` | passed (`hosted-examples`, 2026-12-01) | see the matrix; mostly `supported-with-limitations` |
| Master System | passed | `mod_sms_lifecycle_test` | passed (`hosted-examples`, 2026-12-01) | see the matrix; mostly `supported-with-limitations` |
| Sega CD | passed | `mod_scd_gameplay_test` (the project test BIOS and a synthetic disc) | passed (`hosted-examples`, 2026-12-01) | **experimental**; limits in [Sega CD mods](sega-cd-mods.md) |

## Capability matrix

The per-platform, per-capability support level is the [support matrix](mod-support-matrix.md) (repeated in the [stability policy](sdk-stability.md#support-level-per-platform-and-capability)), with the tests behind each row. This page does not raise any level. The *Public docs and patch distribution* rows now read `supported-with-limitations` for Master System and `experimental` for Sega CD, on the patches repository's hosted command-line validation ([limits](mod-support-matrix.md#limits-of-the-published-synthetic-examples)); the launcher installs Genesis mods only.

**Audio.** Guest-native audio is required; each platform is reported as working **only** where a mapped-command test exists for it, on synthetic fixtures: Genesis `supported-with-limitations` (`mod_audio_api_test`), Master System `supported-with-limitations` and Sega CD `experimental` (`mod_audio_platforms_test`). No game has a verified mapping claim here. **Enhanced host audio is optional and gated: unsupported on all platforms, not required for a beta.**

## Host gaps

From [mod CI platforms](mod-ci-platforms.md): played SDL3 programs with mods are not run on macOS or Windows; audio mods are not run in the played Master System or Sega CD programs; the patch, mods and data-location launcher suites run on Linux only; a CD-DA replacement combined with a disc code patch has no integration test; `cl.exe` is not tested as the mod compiler; physical windows, audio devices and controllers are tested nowhere. `genesis_states_test` runs in CI on Linux only (it skips elsewhere). GCC 15 is checked in CI only for the C++ sound core link; whole Sega CD programs were built with GCC 15.3 locally.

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
| SEG-143-T006 | end-to-end public release and installation validation | recorded done on the maintainer's attestation; hosted command-line, browser-download and Genesis launcher-window checks were observed afterwards (2026-12-01), with the defect G2 |
| SEG-143-T007 | synthetic examples with hosted-catalog install validation | recorded done on the maintainer's attestation; published and the hosted command-line install observed passing afterwards (2026-12-01) |
| SEG-144-T001 to T004 | cross-OS integration, fuzzing, Luau adversarial testing, determinism | done, with the limits stated above (G4, G5, G6) |
| SEG-144-T005 | geometry and renderer performance, memory, 32:9 quality | delivered with this page: [aspect matrix](../architecture/widescreen-aspect-matrix.md) |
| SEG-144-T006 | stability policy, documentation versioning, migrations | delivered with this page, except the public-site link (G8) |
| SEG-144-T007 | onboarding, smoke tests, this checklist | onboarding run by an AI agent with its friction list (below; not human testing, G1) |
| SEG-145-T012 | cross-platform audio tests and examples | done |
| SEG-145-T014 | audio guide on the public site | done (patches) |
| SEG-147-T011 | Master System gameplay example and workflow test | done |
| SEG-148-T012 | Sega CD synthetic example and workflow test | done |

## Onboarding run by an AI agent (2026-12-01)

**What it was.** A separate AI agent, with no part in writing the documents and no access to the authors' working copies, followed only public sources (this repository's branch at `88c94b5`, the patches repository at `3c353d3`, the public site, the published v0.9.1 Linux archive) on one Linux host. **It is not a human external-user test.**

**Journey.** Obtain the CLI (pinned-source build; v0.9.1 with workarounds), generate the synthetic fixture, `mod init`, make a change, `check`, `build`, `test`, `pack`: **completed** for the Genesis Luau tutorial. Install and run: completed **with a workaround** (the documented run did not run the mod: finding B1). Release and distribution: a **local rehearsal only** (record, eligibility, source review, release record, guard, repository checks, rebuild, catalog build, and the record-publication command on local files). **Nothing was pushed, drafted or published**, so the GitHub workflow, draft, publication, `verify-release` and Pages steps were not exercised. The rehearsal needed workarounds (B2 to B4), and the corrected package was not rehearsed again. The Master System and Sega CD **published examples** completed check, test, pack, install, build and a bounded run on the pinned CLI.

| # | Severity | Friction | Disposition |
| --- | --- | --- | --- |
| B1 | blocker | a plain headless Genesis run does not start the mod, silently; the tutorial and example pages show that run | **partly fixed**: the program now prints `MOD_NOT_STARTED`, and the docs give the working command; the site pages are corrected in the patches follow-up. Driving the mod without a capture is a runtime change: **ticketed** |
| B2 | blocker | the unmodified `c11-provider` template packed and installed but could not be built into a program (it also declared a Luau source) | **fixed**; regression builds and runs the unmodified template |
| B3, B4 | blocker, major | the patches `pin` command crashed on that template, then recorded packages the repository rejects | patches follow-up |
| B5 | major | templates fill in a licence and author without saying so | documented in [mod projects](mod-projects.md) |
| B6 | major | the contributor publication route is unclear and excludes the tutorial's Luau mod | patches follow-up (documentation) |
| B7 | major | this repository did not lead a mod author to the tutorial; this page called a reference "the tutorial" | fixed |
| B8 | major | modding with the published release is undocumented; the archive has no examples or fixture scripts, and `mod test` cannot use its bundled compiler | documented; the packaging and compiler gaps are **ticketed** |
| B9 | major | two product pages contradicted themselves about built programs | fixed |
| B10, B17 | minor | tutorial prerequisites incomplete; stale patches README text | patches follow-up |
| B11 to B16, B18 | minor | shared `/tmp` paths, SDL3 setup and bounded window run, headless HUD explanation, unexplained placeholders, no `tests.toml` in the C11 template, unexplained Master System output, source reading needed | `tests.toml` note added; the rest **ticketed** |

**Not covered by that run:** the launcher or any window, a browser, GitHub workflows and publication, other hosts and compilers, audio, hooks, mod sets, data mods and schema migration, and this repository's test tiers.

## Author-side findings while preparing this page

Found by the people doing the work, **not** an onboarding result (G1):

| Finding | Disposition |
| --- | --- |
| `tools/segapatch.py create` accepted `--author`/`--license` for a data-only package and wrote a package the product refuses | fixed; regression in `mod_migration_guide_test` |
| `mod apply` handles typed edits only; for a `bps-image` package the way to see the effective image is `mod install` | documented in the [migration guide](migration-schema-2-to-3.md) |
| With GCC 15, Sega CD `mod test` failed to link | fixed; regression in `genesis_ym2612_device_test` and a GCC 15 CI step |
| A refused restore and `mod test` did not say when a failure depended on host timing | fixed |
