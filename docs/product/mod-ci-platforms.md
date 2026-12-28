# Which mod paths CI runs on Linux, macOS and Windows (SEG-144-T001)

This page states what the public CI **runs** for the modding paths on each host. It is a statement about tests with synthetic inputs, not about any game. A cell is "runs" only when a CI job executes the named suites on that host and fails if they fail. A suite that cannot run on a host exits 77, which CTest reports as **Skipped**, never as passed.

When: Linux cells run on every pull request, except the three-times determinism suite and the coverage-guided fuzzing. Those two, and the macOS and Windows cells, run nightly and for releases; a pull request runs the short tests of those hosts and the Windows launcher suites ([CI](../testing/ci.md)).

| Path | Linux | macOS | Windows | Suites |
|---|---|---|---|---|
| `mod init/check/build/pack/inspect/install`, schema readers, input limits, fuzz smoke | runs | runs | runs | `mod_package_test`, `mod_project_test`, `mod_workflow_test`, `mod_set_test`, `input_limits_test`, `fuzz_smoke_test`, `segapatch_package_test` |
| Luau compile, restricted VM, adversarial suite, schedulers, platform conformance | runs | runs | runs | `luau_host_test`, `luau_api_test`, `luau_adversarial_test`, `luau_phase_scheduler_test`, `mod_luau_test`, `mod_luau_api_test`, `mod_platform_conformance_tests`, `genesis_mod_*`, `sms_mod_scheduler_tests`, `sega_cd_mod_scheduler_tests` |
| built (generated-native) headless programs with Luau and C11 mods: Genesis gameplay and sound, Genesis and Master System mod sets, Master System lifecycle, Sega CD gameplay, audio API | runs | runs | runs | `mod_gameplay_example_test`, `mod_diff_run_test` ¹, `mod_set_build_test`, `mod_set_sms_test`, `mod_sms_lifecycle_test`, `mod_scd_gameplay_test`, `mod_audio_api_test`, `mod_audio_optional_test`, `mod_audio_platforms_test`, `mod_sound_workflow_test`, `mod_disc_cdda_test` |
| determinism suite three times; coverage-guided fuzzing; Luau tests under ASan/UBSan | runs | not run | not run | label `mod-determinism`; job `fuzz`; job `luau-sanitizers` |
| played SDL3 programs with mods (viewer) | runs | not run | not run | `mod_viewer_gameplay_test`, `mod_native_viewer_test`, the virtual-sprite, widescreen and exact-frame suites, `mod_hooks_build_test`, `mod_set_*` viewer sections, `mod_audio_optional_test` viewer section (Genesis), `mod_luau_executable_test`, `sms_viewer_mod_test`, `sms_viewer_states_test`, `sega_cd_viewer_states_test`, `mod_scd_viewer_sdl_test` |
| the catalog GUI (SDL dummy video) and the catalog's real HTTPS transport | runs | runs | runs | `launcher_catalog_gui_test` and its `_offers` and `_install` parts, `launcher_catalog_test` |
| launcher patch, mods and data-location suites | runs | not run | not run | `launcher_patch_gui_test`, `launcher_mods_gui_test`, `launcher_data_location_gui_test`, `launcher_data_location_test` |

¹ The section that feeds a fake compiler's report to `mod diff-run` uses POSIX shell scripts and does not run on Windows. The real report path of the same command does.

A Linux CI step additionally builds the vendored C++ sound core at `-O0` with the official GCC 15 image and links it with the C driver (`genesis_ym2612_device_test`; the other suites use the hosted image's GCC 13). Only that link is checked on GCC 15 in CI; whole Sega CD programs were built with GCC 15.3 locally (SEG-144-T007), not in CI.

Tool chains: Linux GCC, macOS AppleClang, Windows LLVM/Clang 22.1 with the MSVC runtime. MSVC `cl.exe` as the mod compiler is not tested. SDL3 comes from vcpkg and is never vendored. Physical windows, audio devices and controllers are not tested on any host.

## Recorded gaps

* **`genesis_states_test`** (the played Genesis save-state suite; not a mod suite) needs SDL3. Since SEG-144-T007 it runs in the Linux SDL3 job (and must pass there, not skip). Like the other played-program state suites it is **Linux only** and reports itself Skipped elsewhere: its viewer link passes only `-lSDL3`, which fails against the static SDL3 of the hosted macOS runner (missing Apple framework symbols, observed once when it was first run there). Genesis save states in the played program are therefore **not tested on macOS or Windows**.
* **Played viewer programs with mods on macOS and Windows** are not run: the viewer suites are written and exercised on Linux. Playing a modded program on those hosts is untested.
* **The launcher patch, mods and data-location suites run on Linux only.** The data-location suites set up their profile through `XDG_DATA_HOME`, which moves the default data folder only on Linux (they fail on macOS for that reason). On a hosted macOS runner the patch GUI suite did not finish within its 900 s limit when run with the rest of the viewer selection; the cause there is not established. None of them has been established to run on Windows.
* **The launcher parity GUI suites are intermittent on the hosted macOS runner** (`launcher_parity_gui_journey_narrow_test`, and once `..._persist_...`): a build in the window ends with no playable program. It was seen before this delivery too. In one run the launcher reported that it could not start the build tool. It did not then record why. Since SEG-144-T007 that message and the launcher's log carry SDL's error text, but no failing run has been observed since, so **the cause is still not established** and nothing about the failure is fixed. These are not modding suites, and they pass on Linux. A failing run is not a pass.
* **Audio mods in the played Master System and Sega CD programs** are not run on any host. The same mods run in the headless programs; the Genesis played program runs one audio-optional section on Linux.
* **A package that combines a CD-DA track replacement with a main-M68K disc code patch** has no integration fixture: no synthetic disc has both a patchable disc-resident main module and audio tracks. Each is tested alone; their combination is untested.
* **The on-screen text that explains why a modded program offers no save states, and numbered state slots of a modded Sega CD program,** are not checked in a window on any host.
* **Moving the data folder while a catalog download is open** (a step of `launcher_catalog_gui_install_test`) runs on Linux only: it needs a profile at its default data folder, which only `XDG_DATA_HOME` redirects safely.
* A package with runtime code (Luau, native or `guest-asm`) stays within the 32 MiB archive cap, so it cannot carry a large CD-DA replacement beside a runtime part. This is a format limit, not a platform gap; it is left unchanged.
