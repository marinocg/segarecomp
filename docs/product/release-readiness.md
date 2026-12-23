# Release readiness (next release)

Status at SEG-144-T007 (2026-12-01). Publishing is an operator action; this page is the checklist and the record of what was and was not verified. **This work creates no product tag and publishes no product release.**

* Latest published release: **v0.13.0** (2026-12-23, tag at `9a85494`; 30 merged pull requests since v0.12.0). Earlier: v0.12.0 (2026-12-09, tag at `de311e8`), v0.11.0 (2026-12-07, tag at `5403e4e`), v0.10.0 (2026-12-02, tag at `cd2211d`), v0.9.1 and v0.9.0 (2026-11-22; the Genesis modding platform) and v0.8.0 (2026-11-08; widescreen, patch packages, save states and rewind). Archives per release: Windows x86_64 zip, Linux x86_64 tar.gz (glibc 2.35+), macOS arm64 zip, `SHA256SUMS.txt`.
* **New in v0.13.0 (not in v0.12.0):** a first Saturn title and Sega CD without a BIOS file (both experimental), recompilation maps, picture options for Genesis games, a full minute of rewind on every console, Master System and Sega CD mods in the launcher, and native ABI 2 minor 7 ([release notes](https://github.com/marinocg/segarecomp/releases/tag/v0.13.0), [changelog](../../CHANGELOG.md)).
* **Published v0.13.0 archives, checked on 2026-12-23:** all three match `SHA256SUMS.txt`, and the release workflow passed the full test matrix and the package smoke test (which now compiles the packaged Saturn runtime) on each host before publishing. `launcher_gamepad_journey_import_narrow_test` failed on the first attempt and passed on rerun; it also fails on an overloaded machine and passes on an idle one, and its cause is not established. By hand, the **Linux** archive passes the tag's `packaging/smoke_test.py`, and the public first-mod tutorial passes with its CLI; the **Windows** archive's CLI and bundled compiler built the Saturn title Cotton 2 from the maintainer's own disc and BIOS (the launcher window was not driven). `launcher_catalog_smoke` at the tag revision passes. The macOS archive was **not** run by hand.
* **New in v0.12.0 (not in v0.11.0):** official mods offered in the Add game review (ADR 0352), catalog format 3 with `minimum_product_version` and data-only entries (ADR 0351), the computed JMP/JSR target fix that brings The Lion King to gameplay (ADR 0349), and the Windows fix for storing a verified mod download (files are no longer inherited by child processes) ([release notes](https://github.com/marinocg/segarecomp/releases/tag/v0.12.0), [changelog](../../CHANGELOG.md)).
* **Published v0.12.0 archives, checked on 2026-12-09:** all three match `SHA256SUMS.txt`, and the release workflow passed the full test matrix and the package smoke test on each host before publishing (one `mod_diff_run_test` timeout at 900 s on the first attempt, a pre-existing margin issue, passed on rerun; a dry run at the same commit passed its tests and the Linux and Windows packages). By hand, only the **Linux** archive was re-run: the tag's own `packaging/smoke_test.py` passes on the extracted archive, the public first-mod tutorial passes end to end with the archive's own `segarecomp`, and `launcher_catalog_smoke` at the tag revision passes on both catalog formats. The Windows and macOS archives were **not** run by hand.
* **Published v0.9.1 Linux archive, checked on 2026-12-01:** it matches `SHA256SUMS.txt`; the tag's own `packaging/smoke_test.py` passes on the extracted archive (a synthetic image built and run with the bundled toolchain); with the archive's CLI, the tag's Genesis gameplay example passes `mod check`, `build`, `pack`, `test` and `install` (using the host's C compiler for `mod test`). The Windows and macOS archives were **not** re-tested here.
* **New in v0.11.0 (not in v0.10.0):** frame-aligned Genesis controller input (ADR 0346), Genesis VDP shadow/highlight (ADR 0347), the official mod catalog on by default (ADR 0348), mod availability marks, and expanded Genesis gameplay qualification ([release notes](https://github.com/marinocg/segarecomp/releases/tag/v0.11.0), [changelog](../../CHANGELOG.md)).
* **Published v0.11.0 archives, checked on 2026-12-07:** all three match `SHA256SUMS.txt`, and the release workflow passed the full test matrix and the package smoke test on each host before publishing (a dry run of the same workflow at the same commit also passed). By hand, only the **Linux** archive was re-run: the tag's own `packaging/smoke_test.py` passes on the extracted archive, and the public first-mod tutorial (pinned samples) passes end to end with the archive's own `segarecomp`. The Windows and macOS archives were **not** run by hand.
* **New in v0.10.0 (not in v0.9.1):** Master System and Sega CD mods, the mod audio API, mod sets, the launcher's online catalog, the SDK stability policy, and the later hardening and fixes ([release notes](https://github.com/marinocg/segarecomp/releases/tag/v0.10.0), [changelog](../../CHANGELOG.md)).
* **Published v0.10.0 archives, checked on 2026-12-02:** all three match `SHA256SUMS.txt`, and the release workflow's packaging job passed the tag's package smoke test on each host before publishing. By hand, only the **Linux** archive was re-run: the tag's own `packaging/smoke_test.py` passes on the extracted archive, and the public first-mod tutorial (pinned samples) passes end to end with the archive's own `segarecomp`. The Windows and macOS archives were **not** run by hand, no commercial game was built from any archive, and the release-test run needed one rerun of a macOS launcher window test that failed once (the unexplained macOS launcher flake, which passed on rerun).
* The release workflow derives the version from the tag (`vX.Y.Z`); no source version bump is needed.

## What the package contains and what was checked

| Item | Shipped | Verified by |
| --- | --- | --- |
| Launcher (`Segarecomp`) and CLI (`bin/segarecomp`) | yes | release workflow package smoke test on each host |
| Public native patch SDK header `runtime/platforms/genesis/sdk/segarecomp_genesis_patch.h` | yes (first shipped in v0.8.0) | smoke test requires it |
| SDK documents, synthetic sample provider and guide (`sdk/`) | yes (added by SEG-129) | smoke test requires them, checks the not-sandboxed statement, and **compiles the packaged sample with the bundled compiler against the packaged header** |
| Bundled C toolchain (pinned Zig 0.15.2), SDL3 3.4.16, Dear ImGui, libusb (Windows) | yes | existing SDL/dependency checks and smoke build with a scrubbed PATH |
| Third-party notices and licenses (`licenses/`) | yes | `dependency_check.py` and workflow license checks |
| Package user guide (`README.txt`) | yes, updated by SEG-129 for widescreen, patches, saves and the security warning | reviewed |
| Game-specific patch packages, ROMs, BIOS, discs, programs | **no** (never) | `dependency_check.py` refuses commercial and Python/ML content |

## Qualification gap (record for SEG-130)

* The package smoke test builds and runs a **synthetic** image on every host and, new in SEG-129, compiles the **synthetic SDK sample** with the bundled compiler on every host.
* A **complete patch-to-generated-native-executable build** (`genesis_patch_provider_build_test`) runs on **Linux only**. It has not been run on Windows x64 or macOS ARM64, so end-to-end patched builds are **not claimed** on those hosts.
* No physical-controller, real-display or HiDPI validation is claimed on any host. No commercial game was built from the release archives as part of SEG-129.
* The Linux package depends on glibc 2.35+; macOS and Windows packages are unsigned and not notarized.

## Operator publication checklist

1. Merge the SEG-129 pull request (operator decision) and let `main` CI finish green.
2. Run the release workflow by hand on `main` (**Actions > release > Run workflow**, a dry run that uploads artifacts only). Confirm all three package jobs, including the new SDK smoke step, pass.
   Download the artifacts, compare their names with the expected `segarecomp-<version>-<os>-<arch>` pattern and inspect one archive for `sdk/`, `licenses/` and `README.txt`.
3. Decide the version number. Move the "Unreleased" section of [CHANGELOG.md](../../CHANGELOG.md) under that version and date in a small follow-up commit, and update `latest_release` and `released_in` in the
   [ledger](compatibility-ledger.json) (features that shipped become `released_in: "<version>"`). Run `python3 tools/check_product_truth.py`.
4. Create and push the tag `vX.Y.Z` (this triggers build, smoke test and publication of archives plus `SHA256SUMS.txt`). The workflow's generic release text is short; replace it with the notes from the changelog
   (`gh release edit vX.Y.Z --notes-file <file>`), keeping the not-sandboxed warning and the "no ROMs included" line.
5. Verify the published archives against `SHA256SUMS.txt`, smoke-launch one build per host if possible, and record the result.
   Also run the published-patch smoke test from a build of the released revision (it uses the network and the system `curl`, keeps nothing, and is never run by CI): `build/<tree>/apps/segarecomp-launcher/launcher_catalog_smoke --product-revision "$(git rev-parse HEAD)"`. It must exit 0; record its catalog SHA-256 and per-package results ([public-beta readiness](public-beta-readiness.md) says what it does and does not show). It reads the format-3 document `catalog/index-3.json` by default ([ADR 0351](../decisions/0351-versioned-catalog-format-3-minimum-product-version-and-data-only-entries.md)), which must be published before a release that reads it; add `--catalog-url https://marinocg.github.io/segarecomp-patches/catalog/index.json` to check the legacy document older releases read. An entry whose `minimum_product_version` the build under test does not meet is reported with the match `requires_update`; its package is still downloaded and verified.
6. Do not describe the release as including game-specific widescreen packages; they are distributed separately if at all, and only after their own review.

## Not done in SEG-129

No tag, no release, no distribution of binaries, no signing or notarization, no new platform feature. See the qualification gap above.
