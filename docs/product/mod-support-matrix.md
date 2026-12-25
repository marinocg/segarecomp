# Mod platform support matrix

[`mod-support-matrix.json`](mod-support-matrix.json) is the machine-readable record of **what modding support exists, per platform and capability, and on what test evidence**. It lives next to the
[compatibility ledger](compatibility-ledger.md) and is checked by the same gate (`python3 tools/check_product_truth.py`, run by the `product_truth_test` CTest case); there is no separate gate.
It is a *reporting* document: it never changes the launcher, the build admission rules or any runtime behavior, and contains no commercial-derived data.

The plan behind it is the Modding Platform contract set: [gap inventory](../architecture/modding-platform-gap-inventory.md), [adapters](../architecture/mod-platform-adapters.md),
[schema 3](../architecture/segapatch-schema-3.md), [phases](../architecture/mod-execution-phases.md), [ABI 2](../architecture/native-sdk-abi-2.md), [Luau policy](../architecture/luau-trust-policy.md) and
[audio](../architecture/modding-audio-architecture.md). **This page implements nothing**: a row's level and its cited tests state what exists.

## Levels

| Level | Meaning |
| --- | --- |
| `supported-and-tested` | works and is covered by named tests on this platform; no known limitation that users must be told about |
| `supported-with-limitations` | works and is covered by named tests; the limitations are documented |
| `experimental` | partly works or is only design-backed; no support promise |
| `unsupported` | not available; a package that needs it is rejected |

`beta_target` is the level the public beta intends to reach; `spike-gated` marks function hooks, whose level depends on the named feasibility spike (GO, PARTIAL or NO-GO).

## Rules enforced by the gate

* Every platform x capability pair has exactly one row; levels and targets come from the closed lists above.
* **A row may claim `supported-and-tested` or `supported-with-limitations` only with cited test evidence**: `existing_tests` must list at least one existing test file, and `evidence` must resolve (a repository path or an ADR). A level is raised in the same change that adds the test.
* One exception, for `public-docs-distribution` rows only: hosted-catalog validation can run only in the public patches repository, so such a row may cite its workflow runs in `external_evidence` instead of a test here. The gate checks the form of the link, not that the run exists or passed; review does.
* An `unsupported` row cites no passing test. Every row names its owning test: an existing test file, or the planned task id (`planned_owner`) that will create it.
* The table below is rendered from the JSON; the gate fails if it differs (`python3 tools/check_product_truth.py --render-matrix` prints the expected text).

## Limits of the published synthetic examples

The *Public docs and patch distribution* rows rest on the patches repository's hosted validation of 2026-12-01 ([run 46665338110](https://github.com/marinocg/segarecomp-patches/actions/runs/46665338110), product CLI at `3daa429`, hosted Linux): download through the hosted catalog, digest checks, install, `mod test`, build and a bounded run, from the **command line**, on synthetic fixtures. The launcher installs Genesis mods and, experimentally, Sega CD mods (synthetic evidence: `launcher_sega_cd_mods_gui_test`) and Master System schema 3 packages (ADR 0364; synthetic evidence: `launcher_mods_gui_test`). Sega CD stays experimental.

## Public-beta test matrix

<!-- matrix:begin -->
| Capability | Platform | Current level | Public-beta target | Owning test |
| --- | --- | --- | --- | --- |
| Package identity and build | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/segapatch_package_test.py`, `tests/segapatch_native_package_test.py` |
| Package identity and build | Master System | supported-with-limitations | supported-and-tested | `tests/mod_sms_test.py`, `tests/mod_sms_native_test.py` |
| Package identity and build | Sega CD | experimental | experimental | `tests/mod_disc_edit_test.py`, `tests/mod_disc_code_test.py` |
| Package identity and build | Saturn | experimental | experimental | `tests/saturn_native_test.py`, `tests/mod_project_test.py` |
| Guest data/code modifications | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/segapatch_package_test.py` |
| Guest data/code modifications | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_test.py`, `tests/mod_sms_native_test.py` |
| Guest data/code modifications | Sega CD | experimental | experimental | `tests/mod_disc_edit_test.py`, `tests/mod_disc_code_test.py` |
| Guest data/code modifications | Saturn | unsupported | unsupported | planned: SEG-173-T005 |
| Luau lifecycle and gameplay scripting | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/mod_luau_executable_test.py`, `tests/mod_viewer_gameplay_test.py`, `tests/mod_gameplay_example_test.py` |
| Luau lifecycle and gameplay scripting | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_lifecycle_test.py`, `tests/mod_platform_conformance_test.cpp` |
| Luau lifecycle and gameplay scripting | Sega CD | experimental | experimental | `tests/mod_scd_gameplay_test.py`, `tests/mod_platform_conformance_test.cpp` |
| Luau lifecycle and gameplay scripting | Saturn | experimental | experimental | `tests/saturn_native_test.py` |
| Native C11 extension support | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/genesis_patch_provider_build_test.py`, `tests/segapatch_native_package_test.py`, `tests/mod_native_viewer_test.py` |
| Native C11 extension support | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_lifecycle_test.py`, `tests/mod_sources_test.py` |
| Native C11 extension support | Sega CD | experimental | experimental | `tests/mod_scd_gameplay_test.py`, `tests/mod_sources_test.py` |
| Native C11 extension support | Saturn | experimental | experimental | `tests/saturn_native_test.py` |
| Input modifications | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/mod_viewer_gameplay_test.py`, `tests/mod_gameplay_example_test.py` |
| Input modifications | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_lifecycle_test.py`, `tests/sms_mod_scheduler_test.cpp` |
| Input modifications | Sega CD | experimental | experimental | `tests/mod_scd_gameplay_test.py`, `tests/sega_cd_mod_scheduler_test.cpp` |
| Input modifications | Saturn | experimental | experimental | `tests/saturn_native_test.py` |
| Memory access | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/genesis_native_compat_viewer_sdl_test.c`, `tests/mod_viewer_gameplay_test.py`, `tests/mod_native_viewer_test.py` |
| Memory access | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_lifecycle_test.py`, `tests/sms_mod_scheduler_test.cpp`, `tests/mod_platform_conformance_test.cpp` |
| Memory access | Sega CD | experimental | experimental | `tests/sega_cd_mod_scheduler_test.cpp`, `tests/mod_scd_gameplay_test.py`, `tests/mod_platform_conformance_test.cpp` |
| Memory access | Saturn | experimental | experimental | `tests/saturn_native_test.py` |
| Function hooks | Genesis / Mega Drive | supported-with-limitations | spike-gated (SEG-138-T003) | `tests/mod_hooks_build_test.py`, `tests/mod_hooks_test.py`, `tests/genesis_mod_hook_scheduler_test.py` |
| Function hooks | Master System | unsupported | spike-gated (SEG-147-T003) | planned: SEG-147-T008 |
| Function hooks | Sega CD | unsupported | spike-gated (SEG-148-T004) | planned: SEG-148-T008 |
| Function hooks | Saturn | unsupported | unsupported | planned: SEG-173-T005 |
| Asset authoring | Genesis / Mega Drive | experimental | supported-and-tested | `tests/mod_sources_test.py`, `tests/mod_audio_test.py` |
| Asset authoring | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_assets_test.py` |
| Asset authoring | Sega CD | experimental | supported-with-limitations | `tests/mod_disc_edit_test.py` |
| Asset authoring | Saturn | experimental | experimental | `tests/saturn_native_test.py`, `tests/saturn_hardware_test.cpp` |
| Graphics and HUD | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/genesis_native_compat_viewer_sdl_test.c`, `tests/mod_vsprite_viewer_test.py`, `tests/mod_vsprite_wide_test.py`, `tests/mod_vsprite_abi2_test.py` |
| Graphics and HUD | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_sms_lifecycle_test.py`, `tests/sms_mod_scheduler_test.cpp` |
| Graphics and HUD | Sega CD | experimental | experimental | `tests/mod_scd_widescreen_test.py`, `tests/mod_render_parity_test.cpp` |
| Graphics and HUD | Saturn | experimental | experimental | `tests/saturn_native_test.py`, `tests/saturn_hardware_test.cpp` |
| Widescreen presentation (4:3 to 32:9 geometry; coverage is per package and per scene) | Genesis / Mega Drive | supported-with-limitations | supported-with-limitations | `tests/genesis_extension_test.cpp`, `tests/mod_vsprite_wide_test.py` |
| Widescreen presentation (4:3 to 32:9 geometry; coverage is per package and per scene) | Master System | experimental | unsupported | `tests/sms_widescreen_test.cpp` |
| Widescreen presentation (4:3 to 32:9 geometry; coverage is per package and per scene) | Sega CD | experimental | unsupported | `tests/mod_scd_widescreen_test.py`, `tests/mod_render_parity_test.cpp` |
| Widescreen presentation (4:3 to 32:9 geometry; coverage is per package and per scene) | Saturn | experimental | experimental | `tests/saturn_hardware_test.cpp`, `apps/segarecomp-launcher/launcher_saturn_gui_test.py` |
| Guest-native audio | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/mod_sound_workflow_test.py`, `tests/mod_audio_api_test.py`, `tests/genesis_mod_audio_test.cpp` |
| Guest-native audio | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_audio_platforms_test.py`, `tests/sms_mod_scheduler_test.cpp`, `tests/mod_sms_sound_test.py` |
| Guest-native audio | Sega CD | experimental | experimental | `tests/mod_audio_platforms_test.py`, `tests/sega_cd_mod_scheduler_test.cpp`, `tests/mod_disc_cdda_test.py`, `tests/mod_disc_sound_test.py` |
| Guest-native audio | Saturn | unsupported | unsupported | planned: SEG-173-T005 |
| Enhanced audio | Genesis / Mega Drive | unsupported | unsupported | planned: SEG-145-T009 |
| Enhanced audio | Master System | unsupported | unsupported | planned: SEG-145-T009 |
| Enhanced audio | Sega CD | unsupported | unsupported | planned: SEG-145-T009 |
| Enhanced audio | Saturn | unsupported | unsupported | planned: SEG-173-T005 |
| Multiple-mod composition | Genesis / Mega Drive | supported-with-limitations | supported-with-limitations | `tests/mod_set_build_test.py`, `tests/genesis_mod_set_test.cpp`, `tests/mod_set_test.py` |
| Multiple-mod composition | Master System | supported-with-limitations | supported-with-limitations | `tests/mod_set_sms_test.py`, `tests/mod_set_test.py` |
| Multiple-mod composition | Sega CD | unsupported | unsupported | planned: SEG-141-T008 |
| Multiple-mod composition | Saturn | unsupported | unsupported | planned: SEG-173-T005 |
| Save states / rewind with mods | Genesis / Mega Drive | supported-with-limitations | supported-and-tested | `tests/mod_viewer_gameplay_test.py`, `tests/mod_native_viewer_test.py` |
| Save states / rewind with mods | Master System | supported-with-limitations | supported-with-limitations | `tests/sms_mod_scheduler_test.cpp`, `tests/mod_sms_lifecycle_test.py`, `tests/sms_viewer_mod_test.py`, `tests/mod_platform_conformance_test.cpp` |
| Save states / rewind with mods | Sega CD | experimental | experimental | `tests/sega_cd_mod_scheduler_test.cpp`, `tests/mod_scd_gameplay_test.py` |
| Save states / rewind with mods | Saturn | experimental | experimental | `tests/saturn_native_test.py` |
| Developer tooling | Genesis / Mega Drive | supported-with-limitations | supported-with-limitations | `tests/segapatch_package_test.py`, `tests/mod_diff_run_test.py`, `tests/mod_gameplay_example_test.py` |
| Developer tooling | Master System | unsupported | supported-with-limitations | planned: SEG-147-T010 |
| Developer tooling | Sega CD | unsupported | experimental | planned: SEG-148-T011 |
| Developer tooling | Saturn | experimental | experimental | `tests/mod_project_test.py`, `apps/segarecomp-launcher/launcher_saturn_gui_test.py` |
| Public docs and patch distribution | Genesis / Mega Drive | supported-with-limitations | supported-with-limitations | `tests/product_truth_test.py` |
| Public docs and patch distribution | Master System | supported-with-limitations | supported-with-limitations | [patches run 46665338110](https://github.com/marinocg/segarecomp-patches/actions/runs/46665338110) |
| Public docs and patch distribution | Sega CD | experimental | experimental | [patches run 46665338110](https://github.com/marinocg/segarecomp-patches/actions/runs/46665338110) |
| Public docs and patch distribution | Saturn | experimental | experimental | `apps/segarecomp-launcher/launcher_saturn_gui_test.py` |
<!-- matrix:end -->
