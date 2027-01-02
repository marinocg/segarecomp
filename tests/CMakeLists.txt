find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
# SEG-018-T006: several bridge tests write generated output under the git-ignored
# <source>/build scratch directory (the bridge refuses non-ignored output paths).
# An out-of-tree build directory (CI, Linux, Windows) does not create it, so
# guarantee it exists rather than depending on the in-tree preset layout.
file(MAKE_DIRECTORY "${PROJECT_SOURCE_DIR}/build")
add_executable(recompiler_fake_cpu_tests recompiler_fake_cpu_test.cpp)
target_link_libraries(recompiler_fake_cpu_tests PRIVATE segarecomp::recompiler)
segarecomp_enable_warnings(recompiler_fake_cpu_tests)
add_test(NAME recompiler_fake_cpu_tests COMMAND recompiler_fake_cpu_tests)
add_executable(segarecomp_tests rom_test.cpp)
target_link_libraries(segarecomp_tests PRIVATE segarecomp::media segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(segarecomp_tests)
add_test(NAME segarecomp_tests COMMAND segarecomp_tests)
add_executable(moveq_tests moveq_test.cpp)
 target_link_libraries(moveq_tests PRIVATE segarecomp::legacy_compat)
segarecomp_enable_warnings(moveq_tests)
add_test(NAME moveq_tests COMMAND moveq_tests)
add_executable(direct_flow_tests direct_flow_test.cpp)
 target_link_libraries(direct_flow_tests PRIVATE segarecomp::legacy_compat)
segarecomp_enable_warnings(direct_flow_tests)
add_test(NAME direct_flow_tests COMMAND direct_flow_tests)
add_executable(m68k_pipeline_tests m68k_pipeline_test.cpp)
  target_link_libraries(m68k_pipeline_tests PRIVATE segarecomp::machine_genesis segarecomp::codegen_c11_genesis segarecomp::legacy_compat)
segarecomp_enable_warnings(m68k_pipeline_tests)
add_test(NAME m68k_pipeline_tests COMMAND m68k_pipeline_tests)
add_executable(compiled_entry_table_tests compiled_entry_table_test.cpp)
target_link_libraries(compiled_entry_table_tests PRIVATE segarecomp::codegen_c11)
segarecomp_enable_warnings(compiled_entry_table_tests)
add_test(NAME compiled_entry_table_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/compiled_entry_table_driver.py
  $<TARGET_FILE:compiled_entry_table_tests> ${CMAKE_C_COMPILER} ${CMAKE_CURRENT_BINARY_DIR}/compiled_entry_table_work)
add_executable(m68k_timing_tests m68k_timing_test.cpp)
target_link_libraries(m68k_timing_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(m68k_timing_tests)
add_test(NAME m68k_timing_tests COMMAND m68k_timing_tests)
# SEG-021-T021: outcome-dependent Bcc/DBcc/Scc/register shift-rotate timing rules (published tables).
add_executable(m68k_dynamic_timing_tests m68k_dynamic_timing_test.cpp)
target_link_libraries(m68k_dynamic_timing_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(m68k_dynamic_timing_tests)
add_test(NAME m68k_dynamic_timing_tests COMMAND m68k_dynamic_timing_tests)
# SEG-007-T252 / ADR-0040: the former SEG-007-T107 loop-progress-note
# wrap-guard test has been removed along with the generated-runtime
# progress watchdog and its note-emission mechanism.
add_executable(controller_io_policy_parity_tests
  controller_io_policy_parity_test.cpp
)
target_link_libraries(controller_io_policy_parity_tests PRIVATE segarecomp::device_genesis segarecomp::runtime_genesis)
segarecomp_enable_warnings(controller_io_policy_parity_tests)
add_test(NAME controller_io_policy_parity_tests COMMAND controller_io_policy_parity_tests)
add_executable(work_ram_policy_parity_tests
  work_ram_policy_parity_test.cpp
)
target_link_libraries(work_ram_policy_parity_tests PRIVATE segarecomp::machine_genesis segarecomp::runtime_genesis)
segarecomp_enable_warnings(work_ram_policy_parity_tests)
add_test(NAME work_ram_policy_parity_tests COMMAND work_ram_policy_parity_tests)
# SEG-007-T252 / ADR-0040: focused unit coverage of the runner/guest
# ownership split (genesis_runtime_step / genesis_runtime_run) and the new
# disjoint GENESIS_RUNNER_RESOURCE_LIMIT outcome, replacing the former
# SEG-007-T155/ADR-0017 and SEG-007-T211/ADR-0035 watchdog-note tests.
add_executable(genesis_runtime_run_tests
  genesis_runtime_run_test.cpp
)
target_link_libraries(genesis_runtime_run_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_runtime_run_tests)
add_test(NAME genesis_runtime_run_tests COMMAND genesis_runtime_run_tests)
# SEG-007-T252 / ADR-0040 correction: the bounded 64-entry diagnostic-only
# GenesisRuntime.recent_pc_history circular buffer, surfaced only in the
# EPHEMERAL_FRONTIER diagnostic line for a runner-resource-limit frontier.
add_executable(genesis_recent_pc_history_tests
  genesis_recent_pc_history_test.cpp
)
target_link_libraries(genesis_recent_pc_history_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_recent_pc_history_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_recent_pc_history_tests)
add_test(NAME genesis_recent_pc_history_tests COMMAND genesis_recent_pc_history_tests)
add_executable(genesis_execution_history_tests genesis_execution_history_test.cpp)
target_link_libraries(genesis_execution_history_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_execution_history_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_execution_history_tests)
add_test(NAME genesis_execution_history_tests COMMAND genesis_execution_history_tests)
add_executable(genesis_m68k_checkpoint_tests genesis_m68k_checkpoint_test.cpp)
target_link_libraries(genesis_m68k_checkpoint_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_m68k_checkpoint_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_m68k_checkpoint_tests)
add_test(NAME genesis_m68k_checkpoint_tests COMMAND genesis_m68k_checkpoint_tests)

add_executable(genesis_device_checkpoint_tests genesis_device_checkpoint_test.cpp)
target_link_libraries(genesis_device_checkpoint_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_device_checkpoint_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_device_checkpoint_tests)
add_test(NAME genesis_device_checkpoint_tests COMMAND genesis_device_checkpoint_tests)
# SEG-007-T252 / ADR-0040: asserts this runtime translation unit references
# no wall-clock/sleep symbol -- headless/automated execution is full-speed
# by construction.
# ADR 0291: the native GEMS sound-driver replacement core against synthetic cartridge data (no commercial data, no original driver code).
add_executable(gems_native_tests gems_native_test.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/gems_native.c)
target_include_directories(gems_native_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime
  ${PROJECT_SOURCE_DIR}/libs/device/sega/ym2612/include ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
segarecomp_enable_warnings(gems_native_tests)
add_test(NAME gems_native_tests COMMAND gems_native_tests)
set_property(TEST gems_native_tests APPEND PROPERTY LABELS full fast)
# ADR 0318: the native Krisalis sound-driver replacement core against synthetic data (no commercial data, no original driver code).
add_executable(krisalis_native_tests krisalis_native_test.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/krisalis_native.c)
target_include_directories(krisalis_native_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime)
segarecomp_enable_warnings(krisalis_native_tests)
add_test(NAME krisalis_native_tests COMMAND krisalis_native_tests)
set_property(TEST krisalis_native_tests APPEND PROPERTY LABELS full fast)
# ADR 0291: the detection power of the reference-validation tooling (a missed command, a premature stop and an extra operation must fail), on synthetic logs.
add_test(NAME gems_reference_check_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gems_reference_check_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST gems_reference_check_test APPEND PROPERTY LABELS full fast)
# ADR 0318: the same for the Krisalis reference check (comparison logic only; the oracle needs a third-party emulator and a commercial image and is local).
add_test(NAME krisalis_reference_check_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/krisalis_reference_check_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST krisalis_reference_check_test APPEND PROPERTY LABELS full fast)
add_executable(genesis_runtime_run_no_wallclock_tests
  genesis_runtime_run_no_wallclock_test.cpp
)
segarecomp_enable_warnings(genesis_runtime_run_no_wallclock_tests)
add_test(NAME genesis_runtime_run_no_wallclock_tests COMMAND genesis_runtime_run_no_wallclock_tests
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/runtime.c)
# SEG-007-T175: focused unit coverage of the 68000 bus-stall/suspension
# modeled for a memory-to-VDP DMA transfer in genesis_runtime_step.
add_executable(genesis_vdp_dma_cpu_suspension_tests
  genesis_vdp_dma_cpu_suspension_test.cpp
)
target_link_libraries(genesis_vdp_dma_cpu_suspension_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_dma_cpu_suspension_tests)
add_test(NAME genesis_vdp_dma_cpu_suspension_tests COMMAND genesis_vdp_dma_cpu_suspension_tests)
# SEG-007-T049 checkpoint C1: focused unit coverage of the standalone
# tile-pattern / CRAM-palette decode module (runtime/genesis/vdp_render.c),
# using only project-authored synthetic fixtures with hand-computed
# expected values.
add_executable(genesis_vdp_render_tile_palette_tests
  genesis_vdp_render_tile_palette_test.cpp
)
target_link_libraries(genesis_vdp_render_tile_palette_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_tile_palette_tests)
add_test(NAME genesis_vdp_render_tile_palette_tests COMMAND genesis_vdp_render_tile_palette_tests)
# SEG-007-T049 checkpoint C2: focused unit coverage for the plane/nametable
# addressing and bound scrolling behavior added to
# runtime/genesis/vdp_render.c, using only project-authored synthetic
# fixtures with hand-computed expected values.
add_executable(genesis_vdp_render_plane_scroll_tests
  genesis_vdp_render_plane_scroll_test.cpp
)
target_link_libraries(genesis_vdp_render_plane_scroll_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_plane_scroll_tests)
add_test(NAME genesis_vdp_render_plane_scroll_tests COMMAND genesis_vdp_render_plane_scroll_tests)
# SEG-007-T049 checkpoint C3: focused unit coverage for the
# sprite-attribute-table decoding/placement helpers added to
# runtime/genesis/vdp_render.c, using only project-authored synthetic
# fixtures with hand-computed expected values.
add_executable(genesis_vdp_render_sprite_tests
  genesis_vdp_render_sprite_test.cpp
)
target_link_libraries(genesis_vdp_render_sprite_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_sprite_tests)
add_test(NAME genesis_vdp_render_sprite_tests COMMAND genesis_vdp_render_sprite_tests)
# SEG-007-T049 checkpoint C4: focused unit coverage for the
# priority/transparency/composition helpers added to
# runtime/genesis/vdp_render.c, using only project-authored synthetic
# fixtures with independently hand-derived expected values.
add_executable(genesis_vdp_render_composition_tests
  genesis_vdp_render_composition_test.cpp
)
target_link_libraries(genesis_vdp_render_composition_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_composition_tests)
add_test(NAME genesis_vdp_render_composition_tests COMMAND genesis_vdp_render_composition_tests)
# SEG-126 (ADR 0274): randomized per-pixel oracle for the per-cell plane evaluation of the native row composer (project-authored synthetic data only).
add_executable(genesis_vdp_render_plane_run_differential_tests
  genesis_vdp_render_plane_run_differential_test.cpp
)
target_link_libraries(genesis_vdp_render_plane_run_differential_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_plane_run_differential_tests)
add_test(NAME genesis_vdp_render_plane_run_differential_tests COMMAND genesis_vdp_render_plane_run_differential_tests)
# SEG-007-T049 checkpoint C5: focused unit coverage for the deterministic
# frame-output producer added to runtime/genesis/vdp_render.c, using only
# project-authored synthetic fixtures with independently hand-derived
# expected values, applying (not redefining) SEG-007-T042's committed
# GenesisFrameArtifact schema.
add_executable(genesis_vdp_render_frame_tests
  genesis_vdp_render_frame_test.cpp
)
target_link_libraries(genesis_vdp_render_frame_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_frame_tests)
add_test(NAME genesis_vdp_render_frame_tests COMMAND genesis_vdp_render_frame_tests)
# SEG-055: scanline-aware rendering, H32, interlace mode 2, scroll modes, Window plane, region and controllers
# (hermetic synthetic fixtures with hand-derived expectations).
add_executable(genesis_raster_display_modes_tests genesis_raster_display_modes_test.cpp)
target_link_libraries(genesis_raster_display_modes_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_raster_display_modes_tests)
add_test(NAME genesis_raster_display_modes_tests COMMAND genesis_raster_display_modes_tests)

# SEG-153-T057 (ADR 0347): shadow/highlight composition, intensity representation and RGB levels (hand-derived synthetic cases).
add_executable(genesis_vdp_shadow_highlight_tests genesis_vdp_shadow_highlight_test.cpp)
target_link_libraries(genesis_vdp_shadow_highlight_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_shadow_highlight_tests)
add_test(NAME genesis_vdp_shadow_highlight_tests COMMAND genesis_vdp_shadow_highlight_tests)
add_executable(genesis_hint_region_controller_tests genesis_hint_region_controller_test.cpp)
target_link_libraries(genesis_hint_region_controller_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_hint_region_controller_tests)
add_test(NAME genesis_hint_region_controller_tests COMMAND genesis_hint_region_controller_tests)
# SEG-007-T049 checkpoint C6: independent synthetic validation of the
# already-complete C1-C5 renderer/frame path, using a single project-
# authored combined fixture and an independently (re-)derived expected-
# result oracle (see the test file header for the derivation).
add_executable(genesis_vdp_render_c6_independent_validation_tests
  genesis_vdp_render_c6_independent_validation_test.cpp
)
target_link_libraries(genesis_vdp_render_c6_independent_validation_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vdp_render_c6_independent_validation_tests)
add_test(NAME genesis_vdp_render_c6_independent_validation_tests
         COMMAND genesis_vdp_render_c6_independent_validation_tests)
# SEG-007-T050 add-on: focused unit coverage for the operator-facing local
# frame-export module (runtime/genesis/frame_export.c), using only
# project-authored synthetic pixel/palette fixtures with independently
# hand-derived expected RGB values -- no commercial ROM content.
add_executable(genesis_frame_export_tests
  genesis_frame_export_test.cpp
)
target_link_libraries(genesis_frame_export_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_frame_export_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_frame_export_tests)
add_test(NAME genesis_frame_export_tests COMMAND genesis_frame_export_tests)
# SEG-007-T047 / ADR-0020: focused unit coverage of the deterministic VBlank /
# MC68000 IRQ6 interrupt mechanism and RTE restoration.
add_executable(genesis_vblank_irq6_interrupt_tests
  genesis_vblank_irq6_interrupt_test.cpp
)
target_link_libraries(genesis_vblank_irq6_interrupt_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_vblank_irq6_interrupt_tests)
add_test(NAME genesis_vblank_irq6_interrupt_tests COMMAND genesis_vblank_irq6_interrupt_tests)
add_executable(genesis_virtual_timing_tests genesis_virtual_timing_test.cpp)
target_link_libraries(genesis_virtual_timing_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_virtual_timing_tests)
add_test(NAME genesis_virtual_timing_tests COMMAND genesis_virtual_timing_tests)
add_executable(genesis_live_frame_tests genesis_live_frame_test.cpp)
target_link_libraries(genesis_live_frame_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_live_frame_tests)
add_test(NAME genesis_live_frame_tests COMMAND genesis_live_frame_tests)
# SEG-138-T001/T002 (ADR 0297): the Genesis mod phase scheduler (phases, input interception, bounded work-RAM access) with a native ABI 2 trace provider on a synthetic program.
add_executable(genesis_mod_scheduler_tests genesis_mod_scheduler_test.cpp)
target_link_libraries(genesis_mod_scheduler_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_scheduler_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_scheduler_tests)
add_test(NAME genesis_mod_scheduler_tests COMMAND genesis_mod_scheduler_tests)
set_tests_properties(genesis_mod_scheduler_tests PROPERTIES TIMEOUT 300)
# SEG-141-T003 (ADR 0327): several mods on one runtime: composite dispatch order, failure isolation, combined state, exclusive replace-hook ownership and the recorded dispatch overhead.
add_executable(genesis_mod_set_tests genesis_mod_set_test.cpp
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_persistence.c)
target_link_libraries(genesis_mod_set_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_set_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_set_tests)
add_test(NAME genesis_mod_set_tests COMMAND genesis_mod_set_tests)
set_tests_properties(genesis_mod_set_tests PROPERTIES TIMEOUT 300)
# SEG-152-T003/T004 (ADR 0320): the exact-frame presentation seam and the VDP helper table, driven by a synthetic strict-C11 ABI 2 provider; the provider object is compiled with warnings as errors.
add_library(genesis_mod_exact_frame_provider OBJECT fixtures/mod_sdk/exact_frame_provider.c)
set_target_properties(genesis_mod_exact_frame_provider PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(genesis_mod_exact_frame_provider PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk)
target_compile_definitions(genesis_mod_exact_frame_provider PRIVATE SEGA_MOD_TARGET_PLATFORM=1 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=2U)
if(NOT MSVC)
  target_compile_options(genesis_mod_exact_frame_provider PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(genesis_mod_exact_frame_tests genesis_mod_exact_frame_test.cpp $<TARGET_OBJECTS:genesis_mod_exact_frame_provider>)
target_include_directories(genesis_mod_exact_frame_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mod_sdk)
target_link_libraries(genesis_mod_exact_frame_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_exact_frame_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_exact_frame_tests)
add_test(NAME genesis_mod_exact_frame_tests COMMAND genesis_mod_exact_frame_tests)
set_tests_properties(genesis_mod_exact_frame_tests PROPERTIES TIMEOUT 300)
add_test(NAME genesis_mod_vdp_helper_tests COMMAND genesis_mod_exact_frame_tests helpers)   # SEG-152-T004: the helper table against the ABI 1 GenesisCompatHost
set_tests_properties(genesis_mod_vdp_helper_tests PROPERTIES TIMEOUT 300)
add_test(NAME genesis_mod_exact_frame_cost COMMAND genesis_mod_exact_frame_tests cost)   # SEG-152-T003: the measured cost of the frame view (EXACT_FRAME_COST evidence line)
set_tests_properties(genesis_mod_exact_frame_cost PROPERTIES TIMEOUT 300)
# SEG-152-T003 (ADR 0320): the viewer's scheduled-mod adapter (mod_capture.cpp, compiled as a built native viewer program compiles it) drives a synthetic exact-frame provider from the producer seam:
# frame exactness of overlay, scenery, placement and scene, Original/aspect/skip/fault cases.
add_library(genesis_mod_exact_artist OBJECT fixtures/mod_sdk/exact_frame_artist.c)
set_target_properties(genesis_mod_exact_artist PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(genesis_mod_exact_artist PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk)
target_compile_definitions(genesis_mod_exact_artist PRIVATE SEGA_MOD_TARGET_PLATFORM=1 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=1U)
if(NOT MSVC)
  target_compile_options(genesis_mod_exact_artist PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(genesis_mod_exact_adapter_tests genesis_mod_exact_adapter_test.cpp fixtures/mod_sdk/exact_frame_artist_artifact.c
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/mod_capture.cpp $<TARGET_OBJECTS:genesis_mod_exact_artist>
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
set_source_files_properties(${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/mod_capture.cpp PROPERTIES COMPILE_DEFINITIONS "SEGARECOMP_MOD_NATIVE=1;SEGARECOMP_MOD_VIEWER=1")
target_include_directories(genesis_mod_exact_adapter_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_mod_exact_adapter_tests PRIVATE segarecomp::luau_host segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_exact_adapter_tests PRIVATE cxx_std_20)
add_test(NAME genesis_mod_exact_adapter_tests COMMAND genesis_mod_exact_adapter_tests)
set_tests_properties(genesis_mod_exact_adapter_tests PROPERTIES TIMEOUT 300)
# SEG-152-T005 / SEG-152-T006 (ADR 0320 decisions 6 and 7): the same viewer adapter driven by a scripted exact-frame provider: bounded RGBA bitmaps (pixel equality with the ABI 1 transport, limits, faults,
# rasterization order, regression of old providers) and the non-fault per-frame refusal (vs genuine faults, reason parity with ABI 1).
add_library(genesis_mod_overlay_script OBJECT fixtures/mod_sdk/overlay_script_provider.c)
set_target_properties(genesis_mod_overlay_script PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(genesis_mod_overlay_script PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk)
target_compile_definitions(genesis_mod_overlay_script PRIVATE SEGA_MOD_TARGET_PLATFORM=1 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=3U)
if(NOT MSVC)
  target_compile_options(genesis_mod_overlay_script PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(genesis_mod_overlay_script_tests genesis_mod_overlay_script_test.cpp fixtures/mod_sdk/overlay_script_artifact.c
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/mod_capture.cpp $<TARGET_OBJECTS:genesis_mod_overlay_script>
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_include_directories(genesis_mod_overlay_script_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_mod_overlay_script_tests PRIVATE segarecomp::luau_host segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_overlay_script_tests PRIVATE cxx_std_20)
add_test(NAME genesis_mod_bitmap_tests COMMAND genesis_mod_overlay_script_tests bitmap)
add_test(NAME genesis_mod_refusal_tests COMMAND genesis_mod_overlay_script_tests refusal)
set_tests_properties(genesis_mod_bitmap_tests genesis_mod_refusal_tests PROPERTIES TIMEOUT 300)
# The same scripted provider on the ORDINARY after-snapshot route (overlay.rgba + scenery.words: refusal epoch) and with ONLY scenery.words (the render table without an overlay grant: capability isolation).
foreach(_variant ordinary scenery noscenery)
  add_executable(genesis_mod_overlay_script_${_variant}_tests genesis_mod_overlay_script_test.cpp fixtures/mod_sdk/overlay_script_${_variant}_artifact.c
    ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/mod_capture.cpp $<TARGET_OBJECTS:genesis_mod_overlay_script>
    ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
  target_include_directories(genesis_mod_overlay_script_${_variant}_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
  target_link_libraries(genesis_mod_overlay_script_${_variant}_tests PRIVATE segarecomp::luau_host segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
  target_compile_features(genesis_mod_overlay_script_${_variant}_tests PRIVATE cxx_std_20)
endforeach()
add_test(NAME genesis_mod_refusal_epoch_tests COMMAND genesis_mod_overlay_script_ordinary_tests ordinary)
add_test(NAME genesis_mod_capability_isolation_tests COMMAND genesis_mod_overlay_script_scenery_tests capability)
set_tests_properties(genesis_mod_refusal_epoch_tests genesis_mod_capability_isolation_tests PROPERTIES TIMEOUT 300)
# SEG-152-T007 (ADR 0320 decision 8 addendum): the per-row generic scenery mask through the real adapter: exact-frame route, ordinary route (frame epoch) and without the scenery.words grant.
add_test(NAME genesis_mod_scenery_rows_tests COMMAND genesis_mod_overlay_script_tests rows_exact)
add_test(NAME genesis_mod_scenery_rows_epoch_tests COMMAND genesis_mod_overlay_script_ordinary_tests rows_ordinary)
add_test(NAME genesis_mod_scenery_rows_capability_tests COMMAND genesis_mod_overlay_script_noscenery_tests rows_capability)
add_test(NAME genesis_mod_scenery_rows_phase_tests COMMAND genesis_mod_overlay_script_tests rows_phase)
add_test(NAME genesis_mod_scenery_rows_phase_ungranted_tests COMMAND genesis_mod_overlay_script_noscenery_tests rows_phase)
add_test(NAME genesis_mod_scenery_origin_tests COMMAND genesis_mod_overlay_script_tests origin_exact)
add_test(NAME genesis_mod_scenery_origin_epoch_tests COMMAND genesis_mod_overlay_script_ordinary_tests origin_ordinary)
add_test(NAME genesis_mod_scenery_origin_capability_tests COMMAND genesis_mod_overlay_script_noscenery_tests origin_capability)
add_test(NAME genesis_mod_scenery_origin_phase_tests COMMAND genesis_mod_overlay_script_tests origin_phase)
add_test(NAME genesis_mod_scenery_origin_phase_ungranted_tests COMMAND genesis_mod_overlay_script_noscenery_tests origin_phase)
set_tests_properties(genesis_mod_scenery_origin_tests genesis_mod_scenery_origin_epoch_tests genesis_mod_scenery_origin_capability_tests genesis_mod_scenery_origin_phase_tests genesis_mod_scenery_origin_phase_ungranted_tests PROPERTIES TIMEOUT 300)
set_tests_properties(genesis_mod_scenery_rows_tests genesis_mod_scenery_rows_epoch_tests genesis_mod_scenery_rows_capability_tests genesis_mod_scenery_rows_phase_tests genesis_mod_scenery_rows_phase_ungranted_tests PROPERTIES TIMEOUT 300)
# SEG-138-T006 (ADR 0299): mod-owned state (MODSTATE) in the Genesis save-state / rewind container, with the shared snapshot codec and the rewind engine compiled in (as programs do).
add_executable(genesis_mod_state_tests genesis_mod_state_test.cpp
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_persistence.c
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/genesis_viewer_state.c
  ${PROJECT_SOURCE_DIR}/libs/viewer/src/sv_state_service.c ${PROJECT_SOURCE_DIR}/libs/viewer/src/sv_state_store.c)
target_include_directories(genesis_mod_state_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_mod_state_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_state_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_state_tests)
add_test(NAME genesis_mod_state_tests COMMAND genesis_mod_state_tests)
set_tests_properties(genesis_mod_state_tests PROPERTIES TIMEOUT 300)
# SEG-021-T031: headless bounded live-frame capture core (host tool; not linked by runtime_genesis).
add_executable(genesis_frame_capture_tests genesis_frame_capture_test.cpp
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/frame_capture.c)
target_include_directories(genesis_frame_capture_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_frame_capture_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_frame_capture_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_frame_capture_tests)
add_test(NAME genesis_frame_capture_tests COMMAND genesis_frame_capture_tests)
# SEG-146-T006: the Genesis adapter of the shared session recorder (header-only; synthetic machine).
add_executable(genesis_session_tests genesis_session_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/frame_capture.c)
target_include_directories(genesis_session_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_session_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_session_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_session_tests)
add_test(NAME genesis_session_tests COMMAND genesis_session_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# SEG-146-T006: the whole-machine checkpoint digest (snapshot container) and the adapter around a real input-intercepting mod scheduler.
add_executable(genesis_session_machine_tests genesis_session_machine_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_include_directories(genesis_session_machine_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_session_machine_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_session_machine_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_session_machine_tests)
add_test(NAME genesis_session_machine_tests COMMAND genesis_session_machine_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# ADR 0427: online play: two whole machines in one process, with and without a mod that has a state of its own.
add_executable(genesis_netplay_tests genesis_netplay_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/viewer.c)
target_include_directories(genesis_netplay_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_netplay_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis segarecomp::viewer_net)
target_compile_features(genesis_netplay_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_netplay_tests)
add_test(NAME genesis_netplay_tests COMMAND genesis_netplay_tests)
# ADR 0426: the six-button pad (protocol, time-out, save states, mods, recordings).
add_executable(genesis_six_button_pad_test genesis_six_button_pad_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_include_directories(genesis_six_button_pad_test PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include)
target_link_libraries(genesis_six_button_pad_test PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_six_button_pad_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_six_button_pad_test)
add_test(NAME genesis_six_button_pad_test COMMAND genesis_six_button_pad_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_property(TEST genesis_six_button_pad_test APPEND PROPERTY LABELS full fast)
# SEG-026-T001: execution-PC coverage observer + frame-bounded coverage run; reachability challenger fixtures.
add_executable(genesis_execution_coverage_tests genesis_execution_coverage_test.cpp
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/execution_coverage.c)
target_include_directories(genesis_execution_coverage_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer)
target_link_libraries(genesis_execution_coverage_tests PRIVATE segarecomp::runtime_genesis)
target_compile_features(genesis_execution_coverage_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_execution_coverage_tests)
add_test(NAME genesis_execution_coverage_tests COMMAND genesis_execution_coverage_tests)
add_executable(reachability_challenger_tests reachability_challenger_test.cpp)
target_link_libraries(reachability_challenger_tests PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(reachability_challenger_tests)
add_test(NAME reachability_challenger_tests COMMAND reachability_challenger_tests)
# SEG-026-T002: exact PC-indexed immutable jump-table recovery fixtures.
add_executable(reachability_pc_index_recovery_tests reachability_pc_index_recovery_test.cpp)
target_link_libraries(reachability_pc_index_recovery_tests PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(reachability_pc_index_recovery_tests)
add_test(NAME reachability_pc_index_recovery_tests COMMAND reachability_pc_index_recovery_tests)
add_test(NAME reachability_coverage_compare_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/reachability_coverage_compare_test.py ${PROJECT_SOURCE_DIR} $<TARGET_FILE:segarecomp>)
add_test(NAME genesis_frame_capture_bridge_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_frame_capture_bridge_test.py ${PROJECT_SOURCE_DIR})
# SEG-007-T254: optional viewer core; deliberately not linked by runtime_genesis.
# SEG-118: Level 2 extended backgrounds (independent reference sampler, native invariance, runtime stamping).
add_executable(genesis_extension_tests genesis_extension_test.cpp)
target_link_libraries(genesis_extension_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_extension_tests)
add_test(NAME genesis_extension_tests COMMAND genesis_extension_tests)
set_property(TEST genesis_extension_tests APPEND PROPERTY LABELS full fast)

# ADR 0377: the viewer's presentation effects (in-between pictures, stereo views, dither blending) against frames the VDP renders at the very same positions.
add_executable(genesis_viewer_effects_test genesis_viewer_effects_test.c)
target_link_libraries(genesis_viewer_effects_test PRIVATE segarecomp::runtime_genesis)
target_include_directories(genesis_viewer_effects_test PRIVATE ${PROJECT_SOURCE_DIR}/libs/viewer/include ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer)
set_target_properties(genesis_viewer_effects_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
segarecomp_enable_warnings(genesis_viewer_effects_test)
add_test(NAME genesis_viewer_effects_test COMMAND genesis_viewer_effects_test)
set_property(TEST genesis_viewer_effects_test APPEND PROPERTY LABELS full fast)

# ADR 0378: the optional faster M68K clock.
add_executable(genesis_m68k_clock_test genesis_m68k_clock_test.c)
target_link_libraries(genesis_m68k_clock_test PRIVATE segarecomp::runtime_genesis)
set_target_properties(genesis_m68k_clock_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
segarecomp_enable_warnings(genesis_m68k_clock_test)
add_test(NAME genesis_m68k_clock_test COMMAND genesis_m68k_clock_test)
set_property(TEST genesis_m68k_clock_test APPEND PROPERTY LABELS full fast)

# ADR 0417: the runtime's short cuts against the full paths they stand for.
add_executable(genesis_fast_path_test genesis_fast_path_test.c)
target_link_libraries(genesis_fast_path_test PRIVATE segarecomp::runtime_genesis segarecomp::runtime_genesis_audio segarecomp::device_psg segarecomp::device_ym2612 segarecomp::runtime_genesis)
set_target_properties(genesis_fast_path_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO LINKER_LANGUAGE CXX)
segarecomp_enable_warnings(genesis_fast_path_test)
add_test(NAME genesis_fast_path_test COMMAND genesis_fast_path_test)
set_property(TEST genesis_fast_path_test APPEND PROPERTY LABELS full fast)

# SEG-124 (ADR 0267): the generic native-compatibility hook (mock provider), the work-RAM snapshot timing, and the Sonic 1 provider on a synthetic RAM image.
add_executable(genesis_native_compat_tests genesis_native_compat_test.cpp)
target_link_libraries(genesis_native_compat_tests PRIVATE segarecomp::runtime_genesis segarecomp::media)
segarecomp_enable_warnings(genesis_native_compat_tests)
add_test(NAME genesis_native_compat_tests COMMAND genesis_native_compat_tests)
set_property(TEST genesis_native_compat_tests APPEND PROPERTY LABELS full fast)

# SEG-152-T001 (ADR 0309/0313/0314): scenery window sufficiency over the shared ABI 1 / ABI 2 parity harness (abi_parity_harness.hpp, extended by SEG-152-T008); the production window limits and lookup come from
# platforms/genesis/viewer/mod_scenery_window.hpp, the pixels from the real extension producer.
add_executable(abi_parity_scenery_tests abi_parity_scenery_test.cpp)
target_link_libraries(abi_parity_scenery_tests PRIVATE segarecomp::runtime_genesis)
target_include_directories(abi_parity_scenery_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer)
segarecomp_enable_warnings(abi_parity_scenery_tests)
add_test(NAME abi_parity_scenery_tests COMMAND abi_parity_scenery_tests)
set_property(TEST abi_parity_scenery_tests APPEND PROPERTY LABELS full)

# SEG-152-T008 (Exit C): the presentation parity gate over the same harness. It includes the T001/T007 suite as its first section, then compares the ABI 1 provider and the ABI 2 twin (production bitmap/overlay rules,
# window and mask lookup, decline semantics) on the whole presentation of a frame at 4:3/16:9/21:9/32:9, against committed golden digests, with falsification mutants. Public CI: no ROM, no SDL, no clock.
add_executable(abi_parity_gate_tests abi_parity_gate_test.cpp)
target_link_libraries(abi_parity_gate_tests PRIVATE segarecomp::runtime_genesis segarecomp::luau_host)
target_include_directories(abi_parity_gate_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk ${CMAKE_CURRENT_SOURCE_DIR})
segarecomp_enable_warnings(abi_parity_gate_tests)
add_test(NAME abi_parity_gate_tests COMMAND abi_parity_gate_tests)
set_property(TEST abi_parity_gate_tests APPEND PROPERTY LABELS full)

# SEG-140 (ADR 0303): authored virtual sprites. T002 differential decode against the VDP's own output; T003 layers, clipping and the original per-line budget.
add_test(NAME genesis_vsprite_ownership_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_vsprite_ownership_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_vsprite_ownership_test APPEND PROPERTY LABELS full fast)
foreach(_vs genesis_vsprite_decode genesis_vsprite_layers genesis_vsprite_wide genesis_vsprite_priority)
  add_executable(${_vs}_tests ${_vs}_test.cpp)
  target_link_libraries(${_vs}_tests PRIVATE segarecomp::runtime_genesis_vsprite segarecomp::runtime_genesis)
  segarecomp_enable_warnings(${_vs}_tests)
  add_test(NAME ${_vs}_tests COMMAND ${_vs}_tests)
  set_property(TEST ${_vs}_tests APPEND PROPERTY LABELS full fast)
endforeach()

add_executable(genesis_viewer_tests genesis_viewer_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/viewer.c)
target_include_directories(genesis_viewer_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer)
target_link_libraries(genesis_viewer_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_viewer_tests)
add_test(NAME genesis_viewer_tests COMMAND genesis_viewer_tests)
# SEG-125 (ADR 0273): the header-only runtime performance collector with a fake clock (percentiles, bounded history, idle = no clock reads, report shape).
add_executable(sv_perf_test sv_perf_test.c)
target_include_directories(sv_perf_test PRIVATE ${PROJECT_SOURCE_DIR}/libs/viewer/include)
set_target_properties(sv_perf_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
segarecomp_enable_warnings(sv_perf_test)
add_test(NAME sv_perf_test COMMAND sv_perf_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME genesis_viewer_generated_integration_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_viewer_generated_integration_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})

# SEG-020-T006: CPU vs Genesis device first-divergence classification.
add_test(NAME genesis_device_divergence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_device_divergence_test.py ${CMAKE_C_COMPILER})
# SEG-020-T007: unified failure-diagnosis assembly and durable-safe projection.
add_test(NAME genesis_failure_diagnosis_workflow_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_failure_diagnosis_workflow_test.py)
add_test(NAME genesis_virtual_timing_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_virtual_timing_generated_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/runtime.c)
add_test(NAME genesis_virtual_timing_frontend_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_virtual_timing_frontend_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T222 / ADR-0037: focused unit coverage of the synchronous
# divide-by-zero (vector 5) CPU exception seam, reusing ADR-0020's shared
# frame-construction helper/RTE without perturbing IRQ6.
add_executable(genesis_divide_by_zero_exception_tests
  genesis_divide_by_zero_exception_test.cpp
)
target_link_libraries(genesis_divide_by_zero_exception_tests PRIVATE segarecomp::runtime_genesis)
segarecomp_enable_warnings(genesis_divide_by_zero_exception_tests)
add_test(NAME genesis_divide_by_zero_exception_tests COMMAND genesis_divide_by_zero_exception_tests)
# SEG-007-T047 / ADR-0020: generated-C coverage for the RTE (C4) lowering and
# the IRQ6 autovector generated-main wiring -- emit, strict-C11 compile, run.
add_test(NAME genesis_vblank_irq6_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_vblank_irq6_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-055: bridge console-region selection (header hints, explicit/auto/default, PAL refusal).
add_test(NAME genesis_bridge_region_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_bridge_region_test.py)
# SEG-055: generated-native H-interrupt (vector 28) -- emit, strict-C11 compile, run (ROM handler, disabled, RAM/absent vector).
add_test(NAME genesis_hint_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_hint_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_divide_by_zero_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_divide_by_zero_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T010 correction: generated-native execution regressions for the routed auto-updating
# MULS/MULU/DIVS/DIVU source (timing-source capture, DIV auto-update exception ordering) and the
# widened DIVS/DIVU (d8,PC,Xn) source.
add_test(NAME m68k_muldiv_auto_update_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_muldiv_auto_update_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_c4_dimension_declaration_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_c4_dimension_declaration_test.py ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER})
set_property(TEST genesis_c4_dimension_declaration_test APPEND PROPERTY LABELS full fast)
add_test(NAME genesis_startup_bridge_sdl3_discovery_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_sdl3_discovery_test.py)
set_tests_properties(genesis_startup_bridge_sdl3_discovery_test PROPERTIES SKIP_RETURN_CODE 77)
set_property(TEST genesis_startup_bridge_sdl3_discovery_test APPEND PROPERTY LABELS full fast)
# SEG-153: the CLI's SDL3 link arguments for a static libSDL3 (private dependencies from its own pkg-config file).
add_executable(cli_sdl3_link_tests cli_sdl3_link_test.cpp ${PROJECT_SOURCE_DIR}/apps/segarecomp/sdl3_link.cpp ${PROJECT_SOURCE_DIR}/apps/segarecomp/process_run.cpp)
target_include_directories(cli_sdl3_link_tests PRIVATE ${PROJECT_SOURCE_DIR}/apps/segarecomp)
find_package(Threads REQUIRED)
target_compile_features(cli_sdl3_link_tests PRIVATE cxx_std_20)   # std::filesystem (AppleClang defaults to an older standard)
target_link_libraries(cli_sdl3_link_tests PRIVATE Threads::Threads)
add_test(NAME cli_sdl3_link_test COMMAND cli_sdl3_link_tests)
set_tests_properties(cli_sdl3_link_test PROPERTIES SKIP_RETURN_CODE 77)
set_property(TEST cli_sdl3_link_test APPEND PROPERTY LABELS full fast)
add_executable(cpu_m68k_static_discovery_tests cpu_m68k_static_discovery_test.cpp)
target_link_libraries(cpu_m68k_static_discovery_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(cpu_m68k_static_discovery_tests)
add_test(NAME cpu_m68k_static_discovery_tests COMMAND cpu_m68k_static_discovery_tests)
add_executable(cpu_m68k_static_discovery_continuation_tests cpu_m68k_static_discovery_continuation_test.cpp)
target_link_libraries(cpu_m68k_static_discovery_continuation_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(cpu_m68k_static_discovery_continuation_tests)
add_test(NAME cpu_m68k_static_discovery_continuation_tests COMMAND cpu_m68k_static_discovery_continuation_tests)
add_executable(cpu_m68k_static_discovery_resolved_control_target_tests cpu_m68k_static_discovery_resolved_control_target_test.cpp)
target_link_libraries(cpu_m68k_static_discovery_resolved_control_target_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(cpu_m68k_static_discovery_resolved_control_target_tests)
add_test(NAME cpu_m68k_static_discovery_resolved_control_target_tests COMMAND cpu_m68k_static_discovery_resolved_control_target_tests)
add_executable(cpu_m68k_static_discovery_edge_constraint_tests cpu_m68k_static_discovery_edge_constraint_test.cpp)
target_link_libraries(cpu_m68k_static_discovery_edge_constraint_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(cpu_m68k_static_discovery_edge_constraint_tests)
add_test(NAME cpu_m68k_static_discovery_edge_constraint_tests COMMAND cpu_m68k_static_discovery_edge_constraint_tests)
add_executable(cpu_m68k_slot_run_discovery_tests cpu_m68k_slot_run_discovery_test.cpp)
target_link_libraries(cpu_m68k_slot_run_discovery_tests PRIVATE segarecomp::cpu_m68k)
segarecomp_enable_warnings(cpu_m68k_slot_run_discovery_tests)
add_test(NAME cpu_m68k_slot_run_discovery_tests COMMAND cpu_m68k_slot_run_discovery_tests)
set_property(TEST cpu_m68k_slot_run_discovery_tests APPEND PROPERTY LABELS full fast)
add_test(NAME cpu_m68k_static_discovery_boundary_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/cpu_m68k_static_discovery_boundary_test.py)
add_test(NAME genesis_machine_frontend_ownership_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_machine_frontend_ownership_test.py)
add_test(NAME architecture_dependency_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/architecture_dependency_test.py)
add_executable(m68k_frontend_rejection_tests m68k_frontend_rejection_test.cpp)
 target_link_libraries(m68k_frontend_rejection_tests PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(m68k_frontend_rejection_tests)
add_test(NAME m68k_frontend_rejection_tests COMMAND m68k_frontend_rejection_tests)
add_test(NAME m68k_frontend_static_slice_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_frontend_static_slice_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
add_test(NAME m68k_frontend_adversarial_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_frontend_adversarial_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
add_test(NAME genesis_rom_startup_static_slice_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_rom_startup_static_slice_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
add_test(NAME genesis_general_startup_cli_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_general_startup_cli_test.py $<TARGET_FILE:segarecomp>)
# Consumer build route: `segarecomp build` (ROM -> generated C -> C compiler -> executable) without Python tooling.
add_test(NAME segarecomp_build_command_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segarecomp_build_command_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-125 (ADR 0273): performance profiling. The build profiler with a fake clock and synthetic compiler jobs; tools/perf_report.py on synthetic reports; and the real
# `segarecomp build --performance-report` / headless runtime report with profiler-on/off equivalence on project-authored images.
add_executable(build_profile_test build_profile_test.cpp)
target_include_directories(build_profile_test PRIVATE ${PROJECT_SOURCE_DIR}/apps/segarecomp)
target_compile_features(build_profile_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(build_profile_test)
add_test(NAME build_profile_test COMMAND build_profile_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME perf_report_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/perf_report_test.py)
add_test(NAME perf_integration_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/perf_integration_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
if(SEGARECOMP_ENABLE_SDL3_VIEWER AND NOT WIN32)
  find_package(SDL3 REQUIRED CONFIG)   # imported targets are directory-scoped: the viewer libraries' find_package is not visible here
  add_test(NAME perf_viewer_integration_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/perf_viewer_integration_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
    ${PROJECT_SOURCE_DIR} $<TARGET_PROPERTY:SDL3::SDL3,INTERFACE_INCLUDE_DIRECTORIES> $<TARGET_FILE_DIR:SDL3::SDL3>)
  set_property(TEST perf_viewer_integration_test PROPERTY TIMEOUT 300)
endif()
add_test(NAME genesis_startup_runtime_c2_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c2_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_c3_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c3_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_c4_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c4_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_code_pointer_descriptor_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_code_pointer_descriptor_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T238 / ADR-0039 deferred workstream #4: strict-C11 compile/execute
# proof for the build-time-only, explicitly opt-in broad aligned-M68k-ROM
# AOT representation experiment.
add_test(NAME genesis_experiment_aligned_aot_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_experiment_aligned_aot_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_experiment_aligned_aot_report_failure_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_experiment_aligned_aot_report_failure_test.py
  ${PROJECT_SOURCE_DIR}/tools/genesis_experiment_aligned_aot_report.py
  $<TARGET_FILE:segarecomp>)
# SEG-007-T245: strict-C11 compile/execute proof that the narrow register-
# indirect-source `write_move` family now admitted into the immutable-ROM
# AOT fact-free contract actually routes through the runtime memory gate
# and defers its address-register commit correctly on both success and a
# forced routing failure.
add_test(NAME genesis_immutable_rom_aot_write_move_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_write_move_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T246: strict-C11 compile/execute proof that an isolated,
# ownerless RTS immutable-ROM AOT candidate validates against ADR-0011's
# real whole-program return-target authority (existing-owner integration,
# not a new architecture), and that the new BCHG/BCLR/BSET plain-`(An)`
# carve-out routes its read-modify-write through the runtime memory gate.
# SEG-021-T041 / ADR 0048: push-then-RTS computed jump (strict-C11 compile/execute proof).
add_test(NAME genesis_push_then_rts_computed_jump_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_push_then_rts_computed_jump_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-068-T005 / ADR 0048 + ADR 0121 section 5: push-then-RTS computed jump whose push and conditional branch are owned by
# the H-interrupt root's block route while the RTS is an AOT-only identity (strict-C11 compile/execute proof).
add_test(NAME genesis_hint_root_push_then_rts_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_hint_root_push_then_rts_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-138-T003/T004 (ADR 0298, delivery F09): statically resolved function hooks - no-op equivalence over 600 frames, callback order, replacement, call forms, unhooked-text identity, the
# dispatch-boundary step (generated-native, strict C11) and one negative build test per rejected site class.
add_test(NAME genesis_function_hook_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_function_hook_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_function_hook_reject_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_function_hook_reject_test.py $<TARGET_FILE:m68k_pipeline_tests>)
# SEG-138-T005: callback ordering, cycle visibility and transactional failure of one mod's hooks through the real scheduler driving a generated hooked program.
add_test(NAME genesis_mod_hook_scheduler_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_mod_hook_scheduler_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_function_hook_generated_test genesis_function_hook_reject_test genesis_mod_hook_scheduler_test APPEND PROPERTY LABELS full fast)
# SEG-021-T041 / ADR 0049: immutable-copy alias (verbatim ROM-to-work-RAM copy executed at RAM-relative
# semantics, guarded by a runtime byte-identity comparison; strict-C11 compile/execute proof).
add_test(NAME genesis_pea_static_return_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_pea_static_return_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_copy_alias_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_copy_alias_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-153-T044: the strict codegen validation of admitted variant records.
add_test(NAME genesis_alias_instruction_variant_records_test COMMAND m68k_pipeline_tests --check-immutable-copy-alias-variant-records)
add_test(NAME genesis_immutable_rom_aot_return_from_subroutine_and_bit_clear_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_return_from_subroutine_and_bit_clear_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T247: strict-C11 compile/execute proof that the tenth-iteration
# absolute_word/absolute_long MOVE-destination family now admitted into
# the immutable-ROM AOT fact-free contract routes through the runtime
# memory gate correctly on both a storage-free source and a mutating
# register-indirect source, and fails closed with no partial mutation.
add_test(NAME genesis_immutable_rom_aot_move_absolute_destination_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_move_absolute_destination_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T248: strict-C11 compile/execute proof that the newly admitted
# brief-format indexed `test_operand` source (`address_index8`) routes
# through the runtime memory gate correctly, mutates no register, and
# fails closed with no partial mutation; the excluded PC-relative sibling
# never even reaches the IR/AOT layer.
add_test(NAME genesis_immutable_rom_aot_test_operand_index8_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_test_operand_index8_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T249: strict-C11 compile/execute proof that the general
# (non-quick) ADD/SUB/AND/OR/EOR read-modify-write memory-destination
# admission and compare's own broader memory-operand admission route
# through the runtime memory gate correctly, mutate no unrelated register,
# and fail closed with no partial mutation.
add_test(NAME genesis_immutable_rom_aot_general_arithmetic_memory_operand_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_general_arithmetic_memory_operand_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_owner_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_owner_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_body_factoring_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_body_factoring_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-074-T002 / ADR 0158: opt-in operand-parameterized AOT helpers and the shared return-target membership function
# are observably identical to the reference (differential harness, mutants, -O2, single-file and sharded forms).
add_test(NAME genesis_generated_c_compaction_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_generated_c_compaction_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_negate_disp16_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_negate_disp16_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_extended_arithmetic_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_extended_arithmetic_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_bcd_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_bcd_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_exg_movep_scc_tas_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_exg_movep_scc_tas_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T029: memory CLR reads its destination before writing zero (AOT and C4 routes, failure ordering).
add_test(NAME genesis_clr_read_before_write_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_clr_read_before_write_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T018 / ADR 0043: supervisor/user model, privilege violation and the SR/CCR/USP family on the AOT, C4 and
# whole-program bridge routes.
add_test(NAME genesis_status_register_privilege_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_status_register_privilege_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T019 / ADR 0043: TRAP/TRAPV/CHK/ILLEGAL/line-A/line-F/illegal-word exceptions and RTR on the AOT, C4 and
# whole-program bridge routes.
# SEG-021-T019 correction: unadmittable software-exception vector slots are not installed, not build errors.
add_test(NAME genesis_software_exception_vector_rooting_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_software_exception_vector_rooting_test.py $<TARGET_FILE:segarecomp>)
add_test(NAME genesis_software_exception_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_software_exception_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T020 / ADR 0043 §7: STOP and the interrupt acceptance contract. The acceptance test compares with the
# pinned Musashi core when SEGARECOMP_M68K_MULS_WORD_MUSASHI_CHECKOUT (or the conformance checkout variable) is set.
add_test(NAME genesis_stop_interrupt_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_stop_interrupt_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME m68k_interrupt_acceptance_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_interrupt_acceptance_test.py ${CMAKE_C_COMPILER})
add_test(NAME genesis_immutable_rom_aot_movem_link_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_movem_link_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_pea_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_pea_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_immutable_rom_aot_jmp_pc_indexed_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_jmp_pc_indexed_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T035: no-hints immutable-ROM AOT DIVS.W/DIVU.W generated-native execution.
add_test(NAME genesis_immutable_rom_aot_div_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_div_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T034: no-hints immutable-ROM AOT register-relative JMP/JSR (d16(An), (d8,An,Xn), long (d8,PC,Xn)).
add_test(NAME genesis_immutable_rom_aot_jmp_an_relative_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_jmp_an_relative_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T033: no-hints immutable-ROM AOT JMP (An)/JSR (An) generated-native execution.
add_test(NAME genesis_immutable_rom_aot_jmp_an_indirect_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_aot_jmp_an_indirect_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-059: absolute-long LEA/PEA/data ownership, in-place return rewrite and IRQ6 AOT trampoline, generated-native; compared with the
# pinned Musashi core when SEGARECOMP_M68K_COMPAT_REPAIRS_MUSASHI_CHECKOUT (or the conformance checkout variable) is set.
add_test(NAME genesis_compat_repairs_generated_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_compat_repairs_generated_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME m68k_indirect_control_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_indirect_control_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_indexed_lea_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_indexed_lea_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_pc_indexed_move_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_pc_indexed_move_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_pc_indexed_lea_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_pc_indexed_lea_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_index8_pea_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_index8_pea_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_pc_index8_pea_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_pc_index8_pea_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_t028_case_c_pc_indexed_tier2_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_t028_case_c_pc_indexed_tier2_generated_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_index8_indirect_jsr_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_index8_indirect_jsr_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_immutable_offset_table_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_immutable_offset_table_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_cmp_absolute_source_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_cmp_absolute_source_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_muldiv_static_source_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_muldiv_static_source_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_indexed_arithmetic_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_indexed_arithmetic_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_pc_indexed_logical_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_pc_indexed_logical_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_muls_word_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_muls_word_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_mulu_word_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_mulu_word_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_divs_word_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_divs_word_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME m68k_divu_word_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_divu_word_musashi_differential_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER})
add_test(NAME genesis_startup_runtime_c4_multi_exit_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c4_multi_exit_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_c4_frontier_above_cap_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c4_frontier_above_cap_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_c4_discovery_boundary_multi_frame_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c4_discovery_boundary_multi_frame_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_c4_movem_adjacent_lea_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_c4_movem_adjacent_lea_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_controller_io_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_controller_io_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_vdp_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_vdp_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_z80_bus_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_z80_bus_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_z80_ram_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_z80_ram_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_psg_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_psg_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_runtime_ym2612_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_runtime_ym2612_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_checkpoint_evidence_runtime_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_checkpoint_evidence_runtime_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T050: end-to-end runner -> checkpoint entry -> two VBlank
# transitions -> T049 composition -> deterministic frame -> T131 bundle
# wiring, plus its required negatives (no checkpoint, one VBlank,
# unsupported render state / renderer failure).
add_test(NAME genesis_checkpoint_evidence_frame_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_checkpoint_evidence_frame_test.py
  ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T252 / ADR-0040: instruction_budget_value() boundary coverage
# (malformed/negative/fractional/zero/out-of-range/UINT32_MAX). No fixture
# arguments needed; the test imports tools/genesis_startup_bridge.py directly.
add_test(NAME genesis_instruction_budget_option_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_instruction_budget_option_test.py)
# SEG-007-T132: the independent checkpoint-evidence oracle (oracle/genesis)
# and its mechanical independence audit. Both link no production code and
# gracefully skip (exit 0) unless SEGARECOMP_T132_ORACLE_MUSASHI_CHECKOUT is
# set to a pinned local Musashi checkout, mirroring
# m68k_batch_b_musashi_differential_test's own env-var-gated pattern.
add_test(NAME genesis_checkpoint_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_checkpoint_oracle_test.py
  ${CMAKE_C_COMPILER})
add_test(NAME genesis_checkpoint_oracle_independence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_checkpoint_oracle_independence_test.py
  ${CMAKE_C_COMPILER})
add_test(NAME genesis_report_transport_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_report_transport_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c4_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c4_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T169: this SEG-007-T084 fixture existed but was never wired into
# CTest; registering it now closes that latent CI gap discovered while
# extending the same bounded VDP DMA capability family.
add_test(NAME genesis_startup_bridge_vdp_dma_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_vdp_dma_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_full_validation_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_full_validation_test.py
  ${PROJECT_SOURCE_DIR})
# ADR 0013 Decision §7 Phase A: the discovery-prefix-boundary end-to-end
# generate/strict-C11-compile/link/execute proof on a project-authored
# synthetic fixture (no commercial input).
add_test(NAME genesis_startup_bridge_discovery_prefix_boundary_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_discovery_prefix_boundary_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_ctrl3_byte_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_ctrl3_byte_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c5_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c5_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c5_full_chain_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c5_full_chain_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c6_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c6_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c6_compare_runs_privacy_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c6_compare_runs_privacy_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c6_accepted_loop_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c6_accepted_loop_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T252 / ADR-0040 correction: the dedicated, FD-only ephemeral
# recent-PC-history transport, exercised end-to-end against a real
# compiled synthetic fixture.
add_test(NAME genesis_ephemeral_pc_history_transport_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_ephemeral_pc_history_transport_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_execution_history_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_execution_history_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_c6_persistence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_c6_persistence_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# Bounded Genesis compatibility repairs (BSET on routed devices, work-RAM IRQ6 vector): synthetic images through the
# production emit route, strict-C11 compile and run.
# ADR 0097 amendment: the runtime contains no M68K opcode decoder (RAM thunks are a build-time producer plus a byte guard).
add_test(NAME genesis_runtime_no_m68k_opcode_decoder_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_runtime_no_m68k_opcode_decoder_test.py ${PROJECT_SOURCE_DIR})
# ADR 0098: header-declared cartridge SRAM -- descriptor parsing/classification (unit) and the generated-native route (emit, strict C11,
# run) on project-authored ROMs.
add_executable(genesis_cartridge_sram_test genesis_cartridge_sram_test.cpp)
target_link_libraries(genesis_cartridge_sram_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_cartridge_sram_test)
add_test(NAME genesis_cartridge_sram_test COMMAND genesis_cartridge_sram_test)
add_test(NAME genesis_cartridge_sram_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_cartridge_sram_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# ADR 0354: cartridge-window write policy (discard / strict), cartridge-device boundaries, RUNTIME_NOTES, configuration and restore.
add_test(NAME genesis_rom_write_policy_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_rom_write_policy_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_rom_write_policy_test APPEND PROPERTY LABELS full fast)
# ADR 0433: a cartridge in two pieces, with static stores into ROM, the licence register and a serial control read on its way.
add_test(NAME genesis_two_piece_cartridge_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_two_piece_cartridge_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_two_piece_cartridge_generated_test APPEND PROPERTY LABELS full fast)
# SEG-153-T048 / ADR 0345: `MOVE.L #imm,-(A7)` manual-call return authority (production emit route, project-authored images, strict C11).
add_test(NAME genesis_pushed_immediate_return_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_pushed_immediate_return_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-153-T010 / ADR 0344: cartridge bank registers $A130F3-$A130FF accept only the identity page (generated-native, project-authored ROMs).
add_test(NAME genesis_cartridge_bank_register_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_cartridge_bank_register_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-068-T006 / ADR 0136: header-declared serial EEPROM (X24C01 profile), generated-native protocol coverage.
add_test(NAME genesis_cartridge_eeprom_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_cartridge_eeprom_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_compat_repairs_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_compat_repairs_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T252 / ADR-0040: the former SEG-007-T107 generated-runtime
# loop-progress watchdog test has been replaced by
# genesis_runtime_run_test.cpp and by the end-to-end
# runner_resource_limit coverage in
# genesis_vblank_irq6_generated_test.py,
# genesis_startup_bridge_c6_accepted_loop_test.py, and
# genesis_startup_bridge_c6_persistence_test.py.
add_test(NAME genesis_startup_bridge_report_metadata_representability_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_report_metadata_representability_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T077: generic immutable/generated cartridge-data region ownership
# -- a runtime-computed (non-constant-foldable) effective address resolved
# against a statically owned, generated backing region through
# genesis_route_access, proven end to end through the real compile-and-run
# driver (never a private test-only reimplementation).
add_test(NAME genesis_startup_bridge_owned_cartridge_region_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_owned_cartridge_region_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-021-T041 / ADR 0049: cartridge ROM mirroring across the 4 MiB window for a power-of-two chip.
add_test(NAME genesis_cartridge_mirror_region_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_cartridge_mirror_region_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# ADR 0268: the declared lock-on pass-through cartridge (no mirror into the slot; empty-slot reads; attached composite).
add_test(NAME genesis_lock_on_cartridge_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_lock_on_cartridge_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_startup_bridge_mapping_preparation_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_mapping_preparation_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# ADR 0013 Decision §7 Phase B: the driver-owned build/execute/expand loop's
# own round-management/seed-promotion/terminal-result logic, isolated from
# CPU discovery correctness via a scripted proxy (same pattern as the C6/C7
# driver tests immediately above).
add_test(NAME genesis_startup_bridge_phase_b_expansion_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_phase_b_expansion_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# ADR-0013 Decision §7c: the driver's generic checkpoint/resume mechanism
# (persistent confirmed-root set across invocations, fail-closed binding).
add_test(NAME genesis_startup_bridge_checkpoint_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_checkpoint_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T180 / ADR-0026: the offline-inventory stitch metrics line is parsed
# in-process from the emitter stderr string; no artifact is written into the
# compare-runs out-dir surface, and the normalized counts still reach
# ONE_SHOT_SUMMARY / EPHEMERAL_FRONTIER.
add_test(NAME genesis_startup_bridge_offline_inventory_stitch_metrics_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_offline_inventory_stitch_metrics_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T180: ONE_SHOT_SUMMARY normalized metrics (generation_attempts /
# compile_attempts) count actual invocations -- an emitter rejection before
# any C is emitted reports compile_attempts=0, not compile_attempts=1.
add_test(NAME genesis_startup_bridge_one_shot_attempt_metrics_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_one_shot_attempt_metrics_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T252 / ADR-0040 correction: a one-shot runner-resource-limit
# frontier must normalize driver_result to "runner_resource_limit", never
# "offline_inventory_incomplete" (a guest/static inventory deficiency label).
add_test(NAME genesis_startup_bridge_one_shot_runner_resource_limit_normalization_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_startup_bridge_one_shot_runner_resource_limit_normalization_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-007-T252 / ADR-0040 correction: the generated bridge's own
# genesis_parse_bridge_argv must itself reject --instruction-budget 0
# before genesis_runtime_run is ever called, not just the Python CLI.
add_test(NAME genesis_general_startup_bridge_argv_zero_budget_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_general_startup_bridge_argv_zero_budget_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-022-T003: sharded generated-C translation units (strict C11, same behaviour as the single file).
add_test(NAME genesis_generated_c_translation_units_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_generated_c_translation_units_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-022-T004: bounded parallel generated-TU compilation (fake compiler, no ROM).
add_test(NAME genesis_bridge_parallel_compile_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_bridge_parallel_compile_test.py ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_bridge_object_cache_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_bridge_object_cache_test.py ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER})
add_test(NAME move_an_usp_bridge_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/move_an_usp_bridge_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME direct_flow_static_slice_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/direct_flow_static_slice_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
add_test(
  NAME moveq_static_slice_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/moveq_static_slice_test.py
    $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
)
# Test-only harness (SEG-007-T008): exercises the shared TST.L (xxx).L
# decode -> lift -> operand-resolution -> effect -> emit pipeline directly
# for tst_l_static_slice_test.py, without exposing a second
# instruction-specific production API/header. Not part of the segarecomp
# production CLI.
add_executable(tst_l_test_harness tools/tst_l_test_harness.cpp)
 target_link_libraries(tst_l_test_harness PRIVATE segarecomp::media segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(tst_l_test_harness)
add_test(
  NAME tst_l_static_slice_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tst_l_static_slice_test.py
    $<TARGET_FILE:tst_l_test_harness> ${CMAKE_C_COMPILER}
)
# SEG-007-T009: independent adversarial validation of the same TST.L (xxx).L
# capability -- boundaries, step-8 precedence ties, determinism, and an
# optional pinned Musashi differential (SEGARECOMP_TST_L_MUSASHI_ORACLE).
add_test(
  NAME tst_l_adversarial_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tst_l_adversarial_test.py
    $<TARGET_FILE:tst_l_test_harness> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
)
# Test-only harness (SEG-007-T023): exercises the shared common MC68000
# startup/data-movement batch (TST/MOVE/MOVEA/CLR/LEA/JMP/JSR) decode ->
# lift -> operand-resolution -> effect -> emit pipeline directly, modeled on
# tst_l_test_harness.cpp above. Not part of the segarecomp production CLI.
add_executable(m68k_batch_a_test_harness tools/m68k_batch_a_test_harness.cpp)
 target_link_libraries(m68k_batch_a_test_harness PRIVATE segarecomp::media segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(m68k_batch_a_test_harness)
add_test(
  NAME m68k_batch_a_static_slice_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_a_static_slice_test.py
    $<TARGET_FILE:m68k_batch_a_test_harness> ${CMAKE_C_COMPILER}
)
# SEG-007-T023: independent adversarial validation of the same batch --
# legality/size/truncation/alignment/mapping boundaries, CCR proofs, and an
# optional pinned Musashi differential (SEGARECOMP_M68K_BATCH_A_MUSASHI_CHECKOUT).
add_test(
  NAME m68k_batch_a_adversarial_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_a_adversarial_test.py
    $<TARGET_FILE:m68k_batch_a_test_harness> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
)
add_test(
  NAME m68k_batch_a_review_corrections_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_a_review_corrections_test.py
    $<TARGET_FILE:m68k_batch_a_test_harness> ${CMAKE_C_COMPILER}
)
add_executable(m68k_batch_b_test_harness tools/m68k_batch_b_test_harness.cpp)
 target_link_libraries(m68k_batch_b_test_harness PRIVATE segarecomp::media segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(m68k_batch_b_test_harness)
add_test(NAME m68k_batch_b_static_slice_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_b_static_slice_test.py
  $<TARGET_FILE:m68k_batch_b_test_harness> ${CMAKE_C_COMPILER})
add_test(NAME m68k_batch_b_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_b_musashi_differential_test.py
  $<TARGET_FILE:m68k_batch_b_test_harness> ${CMAKE_C_COMPILER})
# SEG-007-T025 (Batch C): the one Batch-C differential harness, reused
# unmodified by every C1-C7 checkpoint (see tools/m68k_batch_c_test_harness.cpp).
add_executable(m68k_batch_c_test_harness tools/m68k_batch_c_test_harness.cpp)
 target_link_libraries(m68k_batch_c_test_harness PRIVATE segarecomp::media segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(m68k_batch_c_test_harness)
add_test(NAME m68k_batch_c_static_slice_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_c_static_slice_test.py
  $<TARGET_FILE:m68k_batch_c_test_harness> ${CMAKE_C_COMPILER})
add_test(NAME m68k_neg_word_generated_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_neg_word_generated_test.py
  $<TARGET_FILE:m68k_batch_c_test_harness> ${CMAKE_C_COMPILER})
add_test(NAME m68k_batch_c_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_batch_c_musashi_differential_test.py
  $<TARGET_FILE:m68k_batch_c_test_harness> ${CMAKE_C_COMPILER})
add_test(
  NAME ingestion_cli_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ingestion_cli_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME genesis_reset_image_cli_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_reset_image_cli_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME genesis_reset_image_adversarial_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_reset_image_adversarial_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME ingestion_adversarial_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ingestion_adversarial_test.py
    $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
)
add_test(
  NAME generated_c_test
  COMMAND ${CMAKE_COMMAND}
    -DSEGARECOMP=$<TARGET_FILE:segarecomp>
    -DC_COMPILER=${CMAKE_C_COMPILER}
    -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/generated-c-test
    -P ${CMAKE_CURRENT_SOURCE_DIR}/generated_c_test.cmake
)
add_test(
  NAME ghidra_tool_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ghidra_tool_test.py
)
# SEG-007-T165 correction: the canonical, worktree-independent private
# external-analysis-hints path resolver (mirrors ghidra_tool_test's own
# worktree-independence proof for tools/ghidra.py).
add_test(
  NAME analysis_hints_path_tool_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/analysis_hints_path_tool_test.py
)
# SEG-007-T162: real bridge->Ghidra MCP smoke path. Skips (exit 0 with a
# reported reason) when Docker/Compose or the pinned stack is unavailable, so
# it never makes CTest depend on Docker or a running Ghidra stack.
add_test(
  NAME ghidra_mcp_smoke_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ghidra_mcp_smoke_test.py
)
add_test(
  NAME restricted_files_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/restricted_files_test.py
)
# ADR 0398, 0432: the committed shaders are the ones the sources make.
add_test(
  NAME gpu_shaders_test
  COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/gpu_shaders.py --check
)
add_test(   # ADR 0418
  NAME viewer_shaders_test
  COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/viewer_shaders.py --check
)
# SEG-129: public documentation gate. Validates docs/product/compatibility-ledger.json (structure, enumerations, contradictory outcomes,
# broken references), local links of the status pages and a few facts those pages and the ledger must agree on. Public files only.
add_test(
  NAME product_truth_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/product_truth_test.py
)
# SEG-144-T006 (ADR 0333): the API drift gate of the SDK stability policy: this tree passes, and every defect the gate exists to catch is refused (on a temporary copy). Public files only.
add_test(
  NAME api_stability_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/api_stability_test.py ${PROJECT_SOURCE_DIR}
)
# SEG-007-T206 / ADR-0034: structural schema guard for the narrow
# compat/genesis/<rom-sha256>.json committed-compatibility-metadata
# surface -- fails the build if a future change widens it beyond the
# documented scalar assertion schema.
add_test(
  NAME compat_genesis_schema_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/compat_genesis_schema_test.py
)
# SEG-140-T006/T007: the aggregate-only 32:9 classification is complete (every studied scene class has a result for each of the four aspects), consistent and non-reconstructable.
add_test(
  NAME widescreen_classification_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/widescreen_classification_test.py
)
set_property(TEST widescreen_classification_test APPEND PROPERTY LABELS full fast)
# SEG-021-T017 / ADR-0043: MC68000 Group 1/2 exception-frame contract guard (six-byte
# SR-at-SP, PC-at-SP+2 frame; no 68010 format word) in the ADR and the runtime primitive.
add_test(
  NAME m68k_exception_contract_doc_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_exception_contract_doc_test.py
)
add_test(
  NAME probe_genesis_startup_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/probe_genesis_startup_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME stage1_classifier_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/stage1_classifier_test.py
)
add_test(
  NAME stage1_classifier_tooling_only_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/stage1_classifier_tooling_only_test.py
)
# SEG-014-T002: fails closed if any cpu/m68k/ file textually #includes the
# remaining Genesis-shaped m68k_pipeline.hpp god-header or references a
# Genesis/machine/recompiler/codegen-owned symbol, complementing the
# link-level separation segarecomp_cpu_m68k's own target_link_libraries
# (linking only segarecomp_base, never segarecomp_core) already provides.
# SEG-021-T018 / ADR 0043 §7: the M68K-owned exception-entry/RTE core is machine-independent strict C11.
add_test(
  NAME m68k_exception_core_ownership_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/m68k_exception_core_ownership_test.py ${CMAKE_C_COMPILER}
)
add_test(
  NAME cpu_m68k_no_genesis_dependency_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cpu_m68k_no_genesis_dependency_test.py
)
add_test(
  NAME recompiler_no_genesis_policy_dependency_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/recompiler_no_genesis_policy_dependency_test.py
)
add_test(
  NAME sonic_startup_inventory_privacy_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_startup_inventory_privacy_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME sonic_startup_inventory_gates_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_startup_inventory_gates_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME sonic_startup_inventory_semantic_gap_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_startup_inventory_semantic_gap_test.py
)
add_test(
  NAME sonic_startup_inventory_adapter_failure_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_startup_inventory_adapter_failure_test.py
    $<TARGET_FILE:segarecomp>
)
add_test(
  NAME sonic_first_unsupported_local_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_first_unsupported_local_test.py
    $<TARGET_FILE:segarecomp>
)
set_tests_properties(
  sonic_first_unsupported_local_test
  PROPERTIES SKIP_RETURN_CODE 77
)
add_test(
  NAME sonic_general_startup_controller_frontier_local_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sonic_general_startup_controller_frontier_local_test.py
    $<TARGET_FILE:segarecomp>
)
set_tests_properties(
  sonic_general_startup_controller_frontier_local_test
  PROPERTIES SKIP_RETURN_CODE 77
)
# SEG-014-T001: the deterministic project-owned architecture baseline
# verifier -- the regression anchor later SEG-014 structural-move tasks
# must run instead of relying only on "tests are still green".
add_test(
  NAME architecture_baseline_verifier_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/architecture_baseline_verifier_test.py
    $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER}
)
# SEG-022-T001: generated-code scalability attribution tool must partition bytes exactly.
add_test(
  NAME generated_code_scalability_report_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/generated_code_scalability_report_test.py
    ${PROJECT_SOURCE_DIR}/tools/generated_code_scalability_report.py
)
add_test(
  NAME genesis_runtime_ownership_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_runtime_ownership_test.py
)
# SEG-014-T005 correction: prove the real C11 rendering bodies the T001
# migration map assigns to codegen/c11 physically live there, not in the
# legacy m68k_pipeline.cpp/m68k_pipeline_direct_flow.cpp/
# machine/genesis/frontend.cpp/c_emitter.cpp files.
add_test(
  NAME codegen_c11_emitter_ownership_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/codegen_c11_emitter_ownership_test.py
)
# SEG-018-T004: common/M68k-lowering/Genesis-wrapper C11 codegen dependency direction.
add_test(
  NAME codegen_c11_layering_test
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/codegen_c11_layering_test.py
)

add_test(NAME genesis_bridge_defaults_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_bridge_defaults_test.py)
# SEG-021-T041 / ADR 0049: pure derivation of immutable-copy alias proposals (tool side).
add_test(NAME genesis_copy_alias_discovery_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_copy_alias_discovery_test.py)
# SEG-021-T041 / ADR 0049: preparation-phase lifecycle, accounting and termination vocabulary (hermetic).
add_test(NAME genesis_copy_alias_lifecycle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_copy_alias_lifecycle_test.py)
# Hermetic and fully mocked (measured ~0.2 s). A cap far below CTest's 1500 s default keeps a future runaway (the test's own
# `--segarecomp` is this script) from pinning a CI shard.
set_tests_properties(genesis_copy_alias_lifecycle_test PROPERTIES TIMEOUT 120)

add_executable(codegen_c11_provenance_diagnostics_tests codegen_c11_provenance_diagnostics_test.cpp)
target_link_libraries(codegen_c11_provenance_diagnostics_tests PRIVATE segarecomp::codegen_c11_m68k)
segarecomp_enable_warnings(codegen_c11_provenance_diagnostics_tests)
add_test(NAME codegen_c11_provenance_diagnostics_tests COMMAND codegen_c11_provenance_diagnostics_tests)
# SEG-022-T003: deterministic generated-C translation-unit sharder.
add_executable(codegen_c11_translation_units_tests codegen_c11_translation_units_test.cpp)
target_link_libraries(codegen_c11_translation_units_tests PRIVATE segarecomp::codegen_c11)
segarecomp_enable_warnings(codegen_c11_translation_units_tests)
add_test(NAME codegen_c11_translation_units_tests COMMAND codegen_c11_translation_units_tests)
# Safety net only (a portability regression must fail CI, not occupy a runner); the test takes well under a second.
set_tests_properties(codegen_c11_translation_units_tests PROPERTIES TIMEOUT 30)
add_executable(codegen_c11_shard_selection_tests codegen_c11_shard_selection_test.cpp)
target_link_libraries(codegen_c11_shard_selection_tests PRIVATE segarecomp::codegen_c11_genesis)
segarecomp_enable_warnings(codegen_c11_shard_selection_tests)
add_test(NAME codegen_c11_shard_selection_tests COMMAND codegen_c11_shard_selection_tests)
# SEG-018-T001: tier labels. `full` = every normal hermetic test (parallel-safe),
# `fast` = representative hermetic subset of `full`, `extended` = external or
# environment-heavy checks kept out of the ordinary gate. Selection is explicit
# (labels), never inferred from changed files. `focused` runs use `ctest -R <name>`.
# genesis_experiment_aligned_aot_report_failure_test drives the ADR-0039 developer
# measurement utility, which is built on POSIX resource.getrusage(RUSAGE_CHILDREN); it is
# not a product/generated-execution gate, so it lives in `extended` on every host.
set(SEGARECOMP_EXTENDED_TESTS ghidra_mcp_smoke_test
    genesis_experiment_aligned_aot_report_failure_test)
set(SEGARECOMP_FAST_TESTS segarecomp_tests segarecomp_build_command_test moveq_tests direct_flow_tests m68k_timing_tests m68k_dynamic_timing_tests
    genesis_runtime_run_tests genesis_vdp_render_frame_tests genesis_vdp_render_plane_run_differential_tests genesis_raster_display_modes_tests genesis_vdp_shadow_highlight_tests genesis_hint_region_controller_tests genesis_frame_export_tests
    m68k_frontend_rejection_tests genesis_general_startup_cli_test architecture_dependency_test
    codegen_c11_emitter_ownership_test codegen_c11_translation_units_tests codegen_c11_shard_selection_tests restricted_files_test gpu_shaders_test viewer_shaders_test product_truth_test api_stability_test genesis_viewer_tests sv_perf_test build_profile_test perf_report_test
    cpu_m68k_static_discovery_tests genesis_startup_runtime_c2_test recompiler_fake_cpu_tests recompiler_no_genesis_policy_dependency_test
    genesis_bridge_defaults_test m68k_exception_contract_doc_test
    genesis_execution_coverage_tests reachability_challenger_tests reachability_pc_index_recovery_tests)
# Evidence (SEG-018-T001): its genuine 1 s adapter/probe timeout cases race process start-up
# under parallel load (observed failing at -j 8 and -j 12), so it runs alone.
set_tests_properties(sonic_startup_inventory_adapter_failure_test sonic_startup_inventory_privacy_test PROPERTIES RUN_SERIAL TRUE)
get_property(_segarecomp_all_tests DIRECTORY PROPERTY TESTS)
foreach(_t IN LISTS _segarecomp_all_tests)
  if(_t IN_LIST SEGARECOMP_EXTENDED_TESTS)
    set_property(TEST ${_t} APPEND PROPERTY LABELS extended)
  else()
    set_property(TEST ${_t} APPEND PROPERTY LABELS full)
    if(_t IN_LIST SEGARECOMP_FAST_TESTS)
      set_property(TEST ${_t} APPEND PROPERTY LABELS fast)
    endif()
  endif()
endforeach()

# SEG-018-T006: several tests write UTF-8 fixtures through Python's locale
# encoding (cp1252 on Windows); force UTF-8 mode for every test so behaviour
# matches the POSIX hosts.
get_property(_segarecomp_all_tests DIRECTORY PROPERTY TESTS)
foreach(_t IN LISTS _segarecomp_all_tests)
  set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()

# SEG-021-T001: independent legal base-MC68000 form dataset (test-side expectation only) and its
# pinned-Musashi primary-word cross-check. The crosscheck skips cleanly (exit 0) unless
# SEGARECOMP_M68K_MULS_WORD_MUSASHI_CHECKOUT points at the pinned checkout.
add_test(NAME m68k_legal_forms_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_legal_forms_test.py ${PROJECT_SOURCE_DIR})
add_test(NAME m68k_legal_forms_musashi_crosscheck_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_legal_forms_musashi_crosscheck_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST m68k_legal_forms_test m68k_legal_forms_musashi_crosscheck_test APPEND PROPERTY LABELS full fast)
set_property(TEST m68k_legal_forms_test m68k_legal_forms_musashi_crosscheck_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-008-T001: independent NMOS Z80 legal-form dataset (hermetic; reproducibility, ownership, independence).
add_test(NAME z80_legal_forms_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_legal_forms_test.py ${PROJECT_SOURCE_DIR})
# Pinned redcode/Z80 oracle checks (ADR 0057): skip cleanly (exit 0) unless SEGARECOMP_Z80_ORACLE_CHECKOUT points at
# the directory holding the pinned redcode_Z80 and redcode_Zeta clones; a wrong or dirty pin fails.
add_test(NAME z80_oracle_adapter_smoke_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_oracle_adapter_smoke_test.py ${CMAKE_C_COMPILER})
add_test(NAME z80_legal_forms_oracle_crosscheck_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_legal_forms_oracle_crosscheck_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_legal_forms_test z80_oracle_adapter_smoke_test z80_legal_forms_oracle_crosscheck_test
  APPEND PROPERTY LABELS full fast)
set_property(TEST z80_legal_forms_test z80_oracle_adapter_smoke_test z80_legal_forms_oracle_crosscheck_test
  APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-008-T002: Z80 CPU library decode tests, per-byte capability probe and coverage ratchet.
add_executable(cpu_z80_decode_tests cpu_z80_decode_test.cpp)
target_link_libraries(cpu_z80_decode_tests PRIVATE segarecomp::cpu_z80 segarecomp::base)
segarecomp_enable_warnings(cpu_z80_decode_tests)
add_test(NAME cpu_z80_decode_tests COMMAND cpu_z80_decode_tests)
add_executable(z80_capability_probe tools/z80_capability_probe.cpp)
target_link_libraries(z80_capability_probe PRIVATE segarecomp::cpu_z80)
segarecomp_enable_warnings(z80_capability_probe)
# SEG-068-T008 (ADR 0135): static-first Z80 mutation-proof feasibility spike (research; no product target links it).
add_executable(z80_static_mutation_tests z80_static_mutation_test.cpp)
target_include_directories(z80_static_mutation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(z80_static_mutation_tests PRIVATE segarecomp::cpu_z80)
segarecomp_enable_warnings(z80_static_mutation_tests)
add_test(NAME z80_static_mutation_tests COMMAND z80_static_mutation_tests)
set_property(TEST z80_static_mutation_tests APPEND PROPERTY LABELS full fast)
add_executable(z80_static_mutation_cli tools/z80_static_mutation_cli.cpp)
target_link_libraries(z80_static_mutation_cli PRIVATE segarecomp::cpu_z80)
segarecomp_enable_warnings(z80_static_mutation_cli)
# (the T003 stages also need the lowering probe, the image emitter and a C compiler; targets defined further below)
add_test(NAME cpu_z80_dependency_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/cpu_z80_dependency_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST cpu_z80_dependency_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-020-T005: first-divergence diagnosis (generated M68k boundaries vs pinned Musashi).
add_test(NAME m68k_first_divergence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_first_divergence_test.py
  $<TARGET_FILE:m68k_pipeline_tests> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})

# SEG-020-T008: registered after the label loop, so label it explicitly (full gate coverage of the
# CPU-domain first-divergence demonstration; it skips the Musashi comparison when the pin is unset).
set_property(TEST m68k_first_divergence_test APPEND PROPERTY LABELS full)
set_property(TEST m68k_first_divergence_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-021-T002: per-word pipeline capability probe (public entry points only); driven by
# tools/m68k_capability_coverage.py and tests/m68k_capability_ratchet_test.py.
add_executable(m68k_capability_probe tools/m68k_capability_probe.cpp)
target_link_libraries(m68k_capability_probe PRIVATE segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
target_compile_features(m68k_capability_probe PRIVATE cxx_std_20)
segarecomp_enable_warnings(m68k_capability_probe)
# SEG-021-T003: emitter driver of the table-driven generated-native differential conformance harness
# (driven by tools/m68k_conformance.py and tests/m68k_conformance_harness_test.py).
add_executable(m68k_conformance_emitter tools/m68k_conformance_emitter.cpp)
target_link_libraries(m68k_conformance_emitter PRIVATE segarecomp::machine_genesis segarecomp::codegen_c11_genesis)
target_compile_features(m68k_conformance_emitter PRIVATE cxx_std_20)
segarecomp_enable_warnings(m68k_conformance_emitter)
add_test(NAME m68k_capability_ratchet_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_capability_ratchet_test.py
  $<TARGET_FILE:m68k_capability_probe> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME m68k_capability_coverage_unit_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_capability_coverage_unit_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME m68k_conformance_harness_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_conformance_harness_test.py
  $<TARGET_FILE:m68k_conformance_emitter> ${CMAKE_C_COMPILER})
# SEG-021-T005: routed-versus-direct lowering differential (deferred address-register commit paths).
add_test(NAME m68k_routed_lowering_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_routed_lowering_test.py
  $<TARGET_FILE:m68k_conformance_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST m68k_routed_lowering_test APPEND PROPERTY LABELS full fast)
# SEG-021-T023: M68K reuse boundary (no machine identifiers/globals in the CPU library; independent live instances).
add_test(NAME m68k_reuse_boundary_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_reuse_boundary_test.py
  $<TARGET_FILE:m68k_conformance_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST m68k_reuse_boundary_test APPEND PROPERTY LABELS full fast)
set_property(TEST m68k_reuse_boundary_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST m68k_routed_lowering_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-021-T015: exhaustive BCD byte sweeps versus the pinned Musashi core (skips with exit 0 without the checkout).
add_test(NAME m68k_bcd_exhaustive_musashi_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_bcd_exhaustive_musashi_test.py
  $<TARGET_FILE:m68k_conformance_emitter> ${CMAKE_C_COMPILER})
set_property(TEST m68k_bcd_exhaustive_musashi_test PROPERTY TIMEOUT 1500)
set_property(TEST m68k_conformance_harness_test APPEND PROPERTY LABELS full fast)
set_property(TEST m68k_conformance_harness_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST m68k_capability_ratchet_test m68k_capability_coverage_unit_test APPEND PROPERTY LABELS full fast)
set_property(TEST m68k_capability_coverage_unit_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST m68k_capability_ratchet_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-008-T003: Z80 generated-native pipeline (codegen_c11_z80), runtime ABI and differential harness.
add_executable(z80_image_emitter tools/z80_image_emitter.cpp)
target_link_libraries(z80_image_emitter PRIVATE segarecomp::codegen_c11_z80)
segarecomp_enable_warnings(z80_image_emitter)
# SEG-032-T003 (ADR 0073): test-side CLI over the Genesis materialized-image registry and its RAM-backed emission.
add_executable(genesis_z80_registry_emitter tools/genesis_z80_registry_emitter.cpp)
target_link_libraries(genesis_z80_registry_emitter PRIVATE segarecomp::machine_genesis_z80)
segarecomp_enable_warnings(genesis_z80_registry_emitter)
# SEG-032-T008 (ADR 0073): the build-time materialization fixed point against scripted pass runners.
add_executable(genesis_z80_materialization_test genesis_z80_materialization_test.cpp)
target_link_libraries(genesis_z80_materialization_test PRIVATE segarecomp::machine_genesis_z80)
segarecomp_enable_warnings(genesis_z80_materialization_test)
add_test(NAME genesis_z80_materialization_test COMMAND genesis_z80_materialization_test)
set_property(TEST genesis_z80_materialization_test APPEND PROPERTY LABELS full fast)
# ADR 0277: the shared Kosinski decoder, the static-first producer's registry-level properties, its typed outcomes on project-authored
# fixtures (no compiler), and the build differential against the unchanged materializer.
add_executable(core_kosinski_test core_kosinski_test.cpp)
target_link_libraries(core_kosinski_test PRIVATE segarecomp::base)
segarecomp_enable_warnings(core_kosinski_test)
add_test(NAME core_kosinski_test COMMAND core_kosinski_test)
set_property(TEST core_kosinski_test APPEND PROPERTY LABELS full fast)
add_executable(genesis_z80_static_registry_test genesis_z80_static_registry_test.cpp)
target_link_libraries(genesis_z80_static_registry_test PRIVATE segarecomp::machine_genesis_z80_static)
segarecomp_enable_warnings(genesis_z80_static_registry_test)
add_test(NAME genesis_z80_static_registry_test COMMAND genesis_z80_static_registry_test)
set_property(TEST genesis_z80_static_registry_test APPEND PROPERTY LABELS full fast)
add_test(NAME genesis_z80_static_producer_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_static_producer_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_z80_static_producer_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_z80_static_producer_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME genesis_z80_forbidden_identifiers_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_forbidden_identifiers_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_z80_forbidden_identifiers_test APPEND PROPERTY LABELS full fast)
# SEG-028 (ADR 0077): the CPU-neutral executable-image artifact, its Z80 projection/equivalence, the Genesis M68K producer, and the
# mutation/replacement harness. Synthetic fixtures only.
add_executable(executable_image_test executable_image_test.cpp)
target_link_libraries(executable_image_test PRIVATE segarecomp::recompiler)
segarecomp_enable_warnings(executable_image_test)
add_test(NAME executable_image_test COMMAND executable_image_test)
add_test(NAME executable_image_forbidden_identifiers_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/executable_image_forbidden_identifiers_test.py ${PROJECT_SOURCE_DIR})
# SEG-062-T001 (ADR 0126): Sega CD executable cases on the unchanged generic set, and a mutated-validator control.
add_executable(sega_cd_executable_image_test sega_cd_executable_image_test.cpp)
target_link_libraries(sega_cd_executable_image_test PRIVATE segarecomp::recompiler)
segarecomp_enable_warnings(sega_cd_executable_image_test)
add_test(NAME sega_cd_executable_image_test COMMAND sega_cd_executable_image_test)
add_test(NAME sega_cd_executable_image_mutation_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_executable_image_mutation_test.py ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_executable_image_test sega_cd_executable_image_mutation_test APPEND PROPERTY LABELS full fast)
# SEG-063-T001 Checkpoint A (ADR 0132): several images per processor instance, overlapping PCs, per-candidate compiled entries.
add_executable(sega_cd_overlay_emission_test sega_cd_overlay_emission_test.cpp)
target_link_libraries(sega_cd_overlay_emission_test PRIVATE segarecomp::machine_sega_cd)
segarecomp_enable_warnings(sega_cd_overlay_emission_test)
add_test(NAME sega_cd_overlay_emission_test COMMAND sega_cd_overlay_emission_test)
set_property(TEST sega_cd_overlay_emission_test APPEND PROPERTY LABELS full fast)
# SEG-100-T002 (ADR 0222): the processor-neutral source-offset instruction body for a guest base unknown at compile time.
add_executable(sega_cd_producer_scan_test sega_cd_producer_scan_test.cpp)
target_link_libraries(sega_cd_producer_scan_test PRIVATE segarecomp::machine_sega_cd)
segarecomp_enable_warnings(sega_cd_producer_scan_test)
add_test(NAME sega_cd_producer_scan_test COMMAND sega_cd_producer_scan_test)
set_property(TEST sega_cd_producer_scan_test APPEND PROPERTY LABELS full fast)

add_executable(sega_cd_dynamic_body_test sega_cd_dynamic_body_test.cpp)
target_link_libraries(sega_cd_dynamic_body_test PRIVATE segarecomp::machine_sega_cd)
segarecomp_enable_warnings(sega_cd_dynamic_body_test)
add_test(NAME sega_cd_dynamic_body_test COMMAND sega_cd_dynamic_body_test)
set_property(TEST sega_cd_dynamic_body_test APPEND PROPERTY LABELS full fast)
# SEG-100-T001/T004 (ADR 0221, 0224): the structural candidate policy and the broad census.
# SEG-154 (ADR 0366 section 2.13): the native firmware's regional eligibility rule and the judgement of a program's firmware statement.
add_executable(sega_cd_firmware_profiles_test sega_cd_firmware_profiles_test.cpp)
target_link_libraries(sega_cd_firmware_profiles_test PRIVATE segarecomp::machine_sega_cd)
target_include_directories(sega_cd_firmware_profiles_test PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime)
segarecomp_enable_warnings(sega_cd_firmware_profiles_test)
add_test(NAME sega_cd_firmware_profiles_test COMMAND sega_cd_firmware_profiles_test)
set_property(TEST sega_cd_firmware_profiles_test APPEND PROPERTY LABELS full fast)
add_executable(sega_cd_file_candidates_test sega_cd_file_candidates_test.cpp)
target_link_libraries(sega_cd_file_candidates_test PRIVATE segarecomp::machine_sega_cd)
segarecomp_enable_warnings(sega_cd_file_candidates_test)
add_test(NAME sega_cd_file_candidates_test COMMAND sega_cd_file_candidates_test)
set_property(TEST sega_cd_file_candidates_test APPEND PROPERTY LABELS full fast)
# SEG-100-T003 (ADR 0223): runtime binding of a file-first dynamic image to the guest memory the original game loaded it into.
add_executable(sega_cd_pcm_test sega_cd_pcm_test.c)
set_target_properties(sega_cd_pcm_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_pcm_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_pcm_test)
add_test(NAME sega_cd_pcm_test COMMAND sega_cd_pcm_test)
set_property(TEST sega_cd_pcm_test APPEND PROPERTY LABELS full fast)

# SEG-104 (ADR 0244): CD-DA sector reader, canonical samples and drive-timed playback
add_executable(sega_cd_cdda_test sega_cd_cdda_test.c)
set_target_properties(sega_cd_cdda_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_cdda_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_cdda_test)
add_test(NAME sega_cd_cdda_test COMMAND sega_cd_cdda_test)
set_property(TEST sega_cd_cdda_test APPEND PROPERTY LABELS full fast)
add_executable(sega_cd_pcm_audio_test sega_cd_pcm_audio_test.c)
set_target_properties(sega_cd_pcm_audio_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_pcm_audio_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_pcm_audio_test)
add_test(NAME sega_cd_pcm_audio_test COMMAND sega_cd_pcm_audio_test)
set_property(TEST sega_cd_pcm_audio_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_cdda_compare_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_cdda_compare_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_cdda_compare_test APPEND PROPERTY LABELS full fast)

# Local diagnostic (not a test; built on request): replays recorded PCM operation sequences through the chip model (ADR 0236).
add_executable(sega_cd_pcm_replay EXCLUDE_FROM_ALL sega_cd_pcm_replay.c)
set_target_properties(sega_cd_pcm_replay PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_pcm_replay PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_pcm_replay)

add_executable(sega_cd_reloc_observer_test sega_cd_reloc_observer_test.c)
set_target_properties(sega_cd_reloc_observer_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_reloc_observer_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_reloc_observer_test)
add_test(NAME sega_cd_reloc_observer_test COMMAND sega_cd_reloc_observer_test)
set_property(TEST sega_cd_reloc_observer_test APPEND PROPERTY LABELS full fast)

add_executable(sega_cd_dynamic_binding_test sega_cd_dynamic_binding_test.c)
set_target_properties(sega_cd_dynamic_binding_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_dynamic_binding_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_dynamic_binding_test)
add_test(NAME sega_cd_dynamic_binding_test COMMAND sega_cd_dynamic_binding_test)
set_property(TEST sega_cd_dynamic_binding_test APPEND PROPERTY LABELS full fast)
# SEG-062-T002 (ADR 0129, Checkpoint A): CUE/BIN ingestion and IP/SP images against an independent reader; fixture reproducibility.
add_test(NAME sega_cd_disc_ingestion_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_disc_ingestion_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
add_test(NAME sega_cd_fixture_disc_manifest_test COMMAND ${Python3_EXECUTABLE}
  ${PROJECT_SOURCE_DIR}/tools/sega_cd_fixture_disc.py --check)
set_property(TEST sega_cd_disc_ingestion_test sega_cd_fixture_disc_manifest_test APPEND PROPERTY LABELS full fast)
# SEG-062-T003 (ADR 0128, Checkpoint B): two generated-native MC68000 processors; compared with the pinned Musashi two-processor
# reference when SEGARECOMP_SEGA_CD_MUSASHI_CHECKOUT (or the conformance checkout variable) is set.
add_test(NAME sega_cd_dual_cpu_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_dual_cpu_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_dual_cpu_test APPEND PROPERTY LABELS full fast)
# SEG-062-T004: Word RAM 2M/1M ownership, interrupt enables and the sub timer (table + generated-native fixtures).
add_test(NAME sega_cd_word_ram_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_word_ram_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_word_ram_test APPEND PROPERTY LABELS full fast)

# SEG-064-T004: sub-side boot hardware (stopwatch, PCM write state, graphics ASIC, CDD commands, CDC host reads, level 1).
add_test(NAME sega_cd_subside_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_subside_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_subside_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_pcm_compare_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_pcm_compare_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_pcm_compare_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_dma_compare_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_dma_compare_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_dma_compare_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_pcm_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_pcm_native_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_pcm_native_test APPEND PROPERTY LABELS full fast)
# CI wall-clock (SEG-144-T007): one CTest entry per independent case group of the script (see its docstring); the union is the whole matrix. As one entry it took 540-600 s on hosted Linux and a slow runner
# passed the 1500 s limit.
add_test(NAME sega_cd_bios_bootarea_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_bootarea_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} handoff)
add_test(NAME sega_cd_bios_bootarea_guard_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_bootarea_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} guard)
add_test(NAME sega_cd_bios_bootarea_order_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_bootarea_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} order)
set_property(TEST sega_cd_bios_bootarea_test sega_cd_bios_bootarea_guard_test sega_cd_bios_bootarea_order_test APPEND PROPERTY LABELS full fast)
# SEG-064-T005: the BIOS-image profile past the application handoff (a RAM-resident routine, a BIOS service through a mutable thunk,
# --until-tick, control-flow edges).
add_test(NAME sega_cd_bios_posthandoff_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_posthandoff_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_posthandoff_test APPEND PROPERTY LABELS full fast)
# SEG-071-T001: a disc extent mapped into the main processor's 2M Word RAM view (owner rule, live-byte guard, authority, refusals).
add_test(NAME sega_cd_bios_wordram_extent_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_wordram_extent_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_wordram_extent_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_bios_sub_wordram_extent_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_sub_wordram_extent_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_sub_wordram_extent_test APPEND PROPERTY LABELS full fast)
# SEG-065-T002 (ADR 0147): the internal backup RAM machine input (bus table, authored formatted image, program option).
add_test(NAME sega_cd_backup_ram_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_backup_ram_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_backup_ram_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_vdp_dma_timing_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_vdp_dma_timing_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_vdp_dma_timing_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_input_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_input_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_input_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_frame_capture_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_frame_capture_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_frame_capture_test APPEND PROPERTY LABELS full fast)
# SEG-078-T003 (ADR 0205): reference-independent disc-extent discovery - the pre-registered synthetic matrix, determinism and evidence refusals.
# Three parts of one matrix (every case is a whole program build); `-R sega_cd_extent_discovery_test` runs them all.
add_test(NAME sega_cd_extent_discovery_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_extent_discovery_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} delivered)
foreach(_part overlay refused)
  add_test(NAME sega_cd_extent_discovery_test_${_part} COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_extent_discovery_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_part})
endforeach()
set_property(TEST sega_cd_extent_discovery_test sega_cd_extent_discovery_test_overlay sega_cd_extent_discovery_test_refused APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_derived_image_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_derived_image_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_derived_image_test APPEND PROPERTY LABELS full fast)
# SEG-112 (ADR 0256): generation-time producer recognition in the product build (rounds, fallback, emitter recomputation).
add_test(NAME sega_cd_static_producer_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_static_producer_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_static_producer_test APPEND PROPERTY LABELS full fast)
# SEG-113 (ADR 0257): static BIOS boot-image admission in the product build (rounds, differential against the observed build, emitter recomputation, disagreement).
add_test(NAME sega_cd_static_boot_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_static_boot_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} admission)
add_test(NAME sega_cd_static_boot_headers_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_static_boot_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} headers)
set_property(TEST sega_cd_static_boot_test sega_cd_static_boot_headers_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_main_z80_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_main_z80_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_main_z80_test APPEND PROPERTY LABELS full fast)
# SEG-111 (ADR 0255): automatic relocated-fragment and produced-code admission in the product build, derivation matrix, determinism, fail-closed cases.
add_test(NAME sega_cd_reconstruction_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_reconstruction_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_reconstruction_test APPEND PROPERTY LABELS full fast)
# SEG-078-T003 (ADR 0205): the product `segarecomp sega-cd build` equals the Python driver; progress, object cache, viewer variant, typed failures.
add_test(NAME sega_cd_native_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_build_test APPEND PROPERTY LABELS full fast)
# SEG-154 stabilization: what a produced Sega CD executable is (status.json outcome), each class on project-authored discs, original and native firmware.
add_test(NAME sega_cd_build_outcome_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_build_outcome_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_build_outcome_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_build_outcome_test APPEND PROPERTY LABELS full fast)
# SEG-078-T002 (ADR 0204): the release package contains no BIOS, disc, generated Sega CD program or Sega CD runtime source.
add_test(NAME packaging_no_game_content_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/packaging_no_game_content_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_no_game_content_test APPEND PROPERTY LABELS full fast)
# SEG-078-T001 (ADR 0204): the live (interactive) driver - recorder, pacer period, continuous presentation, record -> replay equality - over a
# project-authored fixture linked with a scripted test host (no window).
add_test(NAME sega_cd_live_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_live_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_live_test APPEND PROPERTY LABELS full fast)
# SEG-078-T001: the same program in the real shared SDL3 viewer (dummy video/audio drivers; keys pushed by the viewer's automation seam). Only with
# the SDL3 viewer enabled; the test itself skips on a host without SDL3 or off Linux.
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  # The installation prefix of SDL3 for the build driver: SDL3_DIR is <prefix>/lib/cmake/SDL3 (CMake config) or <prefix>/share/sdl3 (vcpkg).
  get_filename_component(_scd_sdl_dir "${SDL3_DIR}" ABSOLUTE)
  if(_scd_sdl_dir MATCHES "/share/sdl3$")
    get_filename_component(_scd_sdl_prefix "${_scd_sdl_dir}/../.." ABSOLUTE)
  else()
    get_filename_component(_scd_sdl_prefix "${_scd_sdl_dir}/../../.." ABSOLUTE)
  endif()
  add_test(NAME sega_cd_viewer_sdl_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_viewer_sdl_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST sega_cd_viewer_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST sega_cd_viewer_sdl_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
  set_property(TEST sega_cd_viewer_sdl_test PROPERTY TIMEOUT 600)
endif()
# SEG-118 (ADR 0262): the real SDL3 Genesis viewer adapter + shared host showing Level 2 extended backgrounds (dummy video driver, software renderer).
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  add_executable(genesis_viewer_extension_sdl_test genesis_viewer_extension_sdl_test.c)
  target_link_libraries(genesis_viewer_extension_sdl_test PRIVATE segarecomp_viewer_genesis_sdl3)
  set_target_properties(genesis_viewer_extension_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(genesis_viewer_extension_sdl_test)
  # ADR 0426: the six-button pad on the real SDL3 adapter (keys, gamepad, pad type, automation script).
  add_executable(genesis_viewer_pad_sdl_test genesis_viewer_pad_sdl_test.c)
  target_link_libraries(genesis_viewer_pad_sdl_test PRIVATE segarecomp_viewer_genesis_sdl3)
  set_target_properties(genesis_viewer_pad_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(genesis_viewer_pad_sdl_test)
  add_test(NAME genesis_viewer_pad_sdl_test COMMAND genesis_viewer_pad_sdl_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  set_property(TEST genesis_viewer_pad_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST genesis_viewer_pad_sdl_test PROPERTY TIMEOUT 120)
  # SEG-124: a verified native compatibility provider on the real SDL3 adapter (provenance, scenery cells, HUD overlay, counters).
  add_executable(genesis_native_compat_viewer_sdl_test genesis_native_compat_viewer_sdl_test.c)
  target_link_libraries(genesis_native_compat_viewer_sdl_test PRIVATE segarecomp_viewer_genesis_sdl3)
  set_target_properties(genesis_native_compat_viewer_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(genesis_native_compat_viewer_sdl_test)
  add_test(NAME genesis_native_compat_viewer_sdl_test COMMAND genesis_native_compat_viewer_sdl_test)
  set_property(TEST genesis_native_compat_viewer_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST genesis_native_compat_viewer_sdl_test PROPERTY TIMEOUT 240)
  # SEG-124 (ADR 0267): an unmodified product compiles the provider source carried by a .segapatch (synthetic sample provider) into a generated-native viewer program, and refuses every unsafe variant.
  add_test(NAME genesis_patch_provider_build_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/genesis_patch_provider_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST genesis_patch_provider_build_test APPEND PROPERTY LABELS full fast)
  set_property(TEST genesis_patch_provider_build_test PROPERTY TIMEOUT 900)
  # SEG-137-T007 (ADR 0296): a verified Luau-only package linked into a real generated-native Genesis program (fabricated runnable ROM), run under the SDL3 viewer; the overlay is in a rendered frame.
  add_test(NAME mod_luau_executable_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_luau_executable_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_luau_executable_test APPEND PROPERTY LABELS full fast)
  set_property(TEST mod_luau_executable_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_luau_executable_test PROPERTY TIMEOUT 1200)
  # SEG-138-T010 (ADR 0305, delivery F28): the scheduled Luau gameplay mod in the played SDL3 program (guest RAM effect, HUD, save/restore/rewind, fail-closed refusals).
  add_test(NAME mod_viewer_gameplay_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_viewer_gameplay_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_viewer_gameplay_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_viewer_gameplay_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_viewer_gameplay_test PROPERTY TIMEOUT 1200)
  # SEG-138-T011 (ADR 0305): a native ABI 2 provider in built headless and SDL3 programs: the native-versus-Luau twin, mod test / diff-run, state, typed overlay layers, containment and build refusals.
  add_test(NAME mod_native_viewer_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_native_viewer_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_native_viewer_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_native_viewer_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_native_viewer_test PROPERTY TIMEOUT 1500)
  # ADR 0419: render.canvas in built programs, headless and played: the SDK's canvas example on the synthetic fixture; the drawn part runs where there is a graphics device (a software Vulkan counts).
  add_test(NAME mod_canvas_viewer_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_canvas_viewer_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_canvas_viewer_test APPEND PROPERTY LABELS full)   # generated-native builds: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_canvas_viewer_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_canvas_viewer_test PROPERTY TIMEOUT 1500)
  set_property(TEST mod_canvas_viewer_test PROPERTY SKIP_RETURN_CODE 77)
  # ADR 0427: two built programs play together over loopback; the SDK's players example shows each player their own picture.
  add_test(NAME netplay_viewer_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/netplay_viewer_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST netplay_viewer_test APPEND PROPERTY LABELS full)   # generated-native builds: CI full tier and --focus, not the local fast preset
  set_property(TEST netplay_viewer_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST netplay_viewer_test PROPERTY TIMEOUT 1500)
  set_property(TEST netplay_viewer_test PROPERTY SKIP_RETURN_CODE 77)
  # SEG-152-T018 (ADR 0321): a native provider reads declared m68k.rom ranges of the effective image in render (synthetic fixture image): values, generated bytes, violations, build/declaration refusals.
  add_test(NAME mod_native_rom_read_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_native_rom_read_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_native_rom_read_test APPEND PROPERTY LABELS full)   # generated-native build test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_native_rom_read_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_native_rom_read_test PROPERTY TIMEOUT 1200)
  # SEG-140-T008 (ADR 0306): live virtual sprites in the played SDL3 program through the ABI 1 provider seam and both Luau routes, against an independent golden model.
  add_test(NAME mod_vsprite_viewer_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_vsprite_viewer_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_vsprite_viewer_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_vsprite_viewer_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_vsprite_viewer_test PROPERTY TIMEOUT 1500)
  # SEG-140-T009 (ADR 0307): virtual sprites in the widescreen side columns (4:3 / 16:9 / 21:9 / 32:9), per-region coverage, side treatments, the declaration; ABI 1 and Luau demonstrations at 32:9.
  add_test(NAME mod_vsprite_wide_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_vsprite_wide_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_vsprite_wide_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_vsprite_wide_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_vsprite_wide_test PROPERTY TIMEOUT 1500)
  # SEG-140-T010 (ADR 0306): the typed ABI 2 virtual_sprites feature and the ABI 1 / Luau / ABI 2 three-route conformance (pixels, F15 accounting, rejections), in the picture and the 32:9 side columns.
  add_test(NAME mod_vsprite_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_vsprite_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_vsprite_abi2_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_vsprite_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_vsprite_abi2_test PROPERTY TIMEOUT 1800)
  # W04 gap B: game-art virtual sprites follow the frame's own animated pattern and palette and are never served stale (live, replay, restore by a new process, rewind)
  add_test(NAME mod_vsprite_state_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_vsprite_state_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_vsprite_state_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_vsprite_state_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_vsprite_state_test PROPERTY TIMEOUT 1500)
  # F28 (SEG-138-T010/T011, SEG-140-T008/T009/T010): the integrated acceptance: scheduled gameplay + HUD + 32:9 side-column sprites through the Luau and the native ABI 2 route, state/replay/rewind, negatives.
  add_test(NAME mod_f28_integration_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_f28_integration_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_f28_integration_test APPEND PROPERTY LABELS full)   # multi-minute generated-native viewer test: CI full tier and --focus, not the local fast preset
  set_property(TEST mod_f28_integration_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_f28_integration_test PROPERTY TIMEOUT 1500)
  # SEG-140-T011 (ADR 0309, delivery F29): authored offscreen scenery from a native ABI 2 provider (typed scenery_window) at 16:9, 21:9 and 32:9, against an independently constructed golden; containment and stale-window negatives.
  # A native ABI 2 package that also carries a typed ROM edit, EXECUTED: the edited palette colour and the provider's contribution in one frame, the effective digest against independently constructed bytes.
  add_test(NAME mod_native_edit_program_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_native_edit_program_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_native_edit_program_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_native_edit_program_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_native_edit_program_test PROPERTY TIMEOUT 1500)
  add_test(NAME mod_scenery_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_scenery_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_scenery_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_scenery_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_scenery_abi2_test PROPERTY TIMEOUT 1500)
  # ADR 0315: the asymmetric widescreen viewport from a native ABI 2 provider (view_margin / view_left): placement follows the provider at 16:9, 21:9 and 32:9 against an independent golden; containment and the frame contract.
  add_test(NAME mod_view_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_view_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_view_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_view_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_view_abi2_test PROPERTY TIMEOUT 1500)
  # SEG-152-T003/T004 (ADR 0320): the exact-frame callback through the real producer and the SDL3 viewer: one callback per produced frame, ABI 1 twin equality, mid-frame changes, aspect/Original/4:3,
  # skipped presentation, save/load, rewind, fault; HUD, scenery, placement and sprite belong to the produced frame.
  add_test(NAME mod_exact_frame_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_exact_frame_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_exact_frame_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_exact_frame_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_exact_frame_abi2_test PROPERTY TIMEOUT 1500)
  # SEG-152-T005/T006: the final presented image of ABI 2 bitmaps and a refused HUD through the real compositor (F33 acceptance; ABI 1 twin and independent golden).
  add_test(NAME mod_bitmap_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_bitmap_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_bitmap_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_bitmap_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_bitmap_abi2_test PROPERTY TIMEOUT 1500)

  # SEG-152-T008 (Exit C): the viewer-level half of the ABI 1 / ABI 2 parity gate (schema 3 bps-image + native-c11 package against the schema 2 ABI 1 twin, frame equality and golden digests, falsification mutants).
  add_test(NAME mod_parity_gate_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_parity_gate_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_parity_gate_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_parity_gate_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_parity_gate_abi2_test PROPERTY TIMEOUT 1500)
  add_test(NAME mod_view_transitions_abi2_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/mod_view_transitions_abi2_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
  set_property(TEST mod_view_transitions_abi2_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_view_transitions_abi2_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_view_transitions_abi2_test PROPERTY TIMEOUT 1500)
  add_test(NAME genesis_viewer_extension_sdl_test COMMAND genesis_viewer_extension_sdl_test)
  set_property(TEST genesis_viewer_extension_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST genesis_viewer_extension_sdl_test PROPERTY TIMEOUT 240)
endif()
# SEG-120 (ADR 0263): the real SDL3 Master System viewer adapter + shared host showing the wrapped Level 2 background extension (dummy video driver, software renderer).
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  add_executable(sms_viewer_extension_sdl_test sms_viewer_extension_sdl_test.c)
  target_link_libraries(sms_viewer_extension_sdl_test PRIVATE segarecomp_viewer_master_system_sdl3)
  set_target_properties(sms_viewer_extension_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(sms_viewer_extension_sdl_test)
  add_test(NAME sms_viewer_extension_sdl_test COMMAND sms_viewer_extension_sdl_test)
  set_property(TEST sms_viewer_extension_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST sms_viewer_extension_sdl_test PROPERTY TIMEOUT 240)
endif()
# SEG-147-T013 (ADR 0356): the fallback contract of an authored widescreen composer in the real SDL3 Master System viewer.
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  add_executable(sms_viewer_authored_sdl_test sms_viewer_authored_sdl_test.c)
  target_link_libraries(sms_viewer_authored_sdl_test PRIVATE segarecomp_viewer_master_system_sdl3)
  set_target_properties(sms_viewer_authored_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(sms_viewer_authored_sdl_test)
  add_test(NAME sms_viewer_authored_sdl_test COMMAND sms_viewer_authored_sdl_test)
  set_property(TEST sms_viewer_authored_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST sms_viewer_authored_sdl_test PROPERTY TIMEOUT 240)
endif()
# SEG-119 (ADR 0262): Sega CD Level 2 in the real Sega CD viewer callbacks over the real SDL3 adapter (device-level machine, independent of the Genesis test).
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  add_executable(sega_cd_viewer_extension_sdl_test sega_cd_viewer_extension_sdl_test.c)
  target_link_libraries(sega_cd_viewer_extension_sdl_test PRIVATE segarecomp_viewer_sega_cd_sdl3)
  target_include_directories(sega_cd_viewer_extension_sdl_test PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer)
  set_target_properties(sega_cd_viewer_extension_sdl_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  segarecomp_enable_warnings(sega_cd_viewer_extension_sdl_test)
  add_test(NAME sega_cd_viewer_extension_sdl_test COMMAND sega_cd_viewer_extension_sdl_test)
  set_property(TEST sega_cd_viewer_extension_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST sega_cd_viewer_extension_sdl_test PROPERTY TIMEOUT 240)
endif()
add_test(NAME sega_cd_pcm_audio_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_pcm_audio_native_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_pcm_audio_native_test APPEND PROPERTY LABELS full fast)
set_property(TEST sega_cd_pcm_audio_native_test PROPERTY TIMEOUT 900)
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  set_property(TEST sega_cd_pcm_audio_native_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
endif()
# SEG-104 (ADR 0246): CD-DA end to end on a generated-native fixture program - the headless canonical artifact against an independent oracle, then (with
# the SDL3 viewer) the real viewer with SDL's disk audio driver. The viewer part skips itself without SDL3.
add_test(NAME sega_cd_cdda_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_cdda_native_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_cdda_native_test APPEND PROPERTY LABELS full fast)
set_property(TEST sega_cd_cdda_native_test PROPERTY TIMEOUT 900)
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  set_property(TEST sega_cd_cdda_native_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
endif()
# SEG-071-T002 (ADR 0177): the sub clock, drive grid, main bus, VDP port and video-phase conventions of the BIOS-image profile.
add_test(NAME sega_cd_timing_convention_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_timing_convention_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_timing_convention_test APPEND PROPERTY LABELS full fast)
# SEG-071-T002 (ADR 0177): the long-instruction refresh-skip record is a build-time, per-verified-variant fact (no runtime opcode decoding).
add_test(NAME sega_cd_refresh_skip_variant_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_refresh_skip_variant_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_refresh_skip_variant_test APPEND PROPERTY LABELS full fast)
# SEG-079 (ADR 0178/0179): the epoch-image recipe (independent Kosinski decoder, fail-closed schema) and the provenance classifier on synthetic inputs.
add_test(NAME sega_cd_epoch_recipe_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_epoch_recipe_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_epoch_recipe_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_epoch_recipe_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_epoch_recipe_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_epoch_recipe_build_test APPEND PROPERTY LABELS full)
# SEG-079-T002 (ADR 0180): batched JMP (xxx).L slot-run operand-template admission (synthetic slot-table image; run bound, hole, mixed opcode, odd operand).
add_test(NAME sega_cd_template_run_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_template_run_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_template_run_test APPEND PROPERTY LABELS full)
# SEG-062-T005 (Checkpoint C): CDD/CDC sector delivery, CDC DMA into Word RAM, the main CPU and the Genesis VDP frame; liveness,
# start-up disc identity and typed CD failures.
add_test(NAME sega_cd_disc_to_frame_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_disc_to_frame_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_disc_to_frame_test APPEND PROPERTY LABELS full fast)
# SEG-063-T001 Checkpoint B: bounded ISO9660 extent lookup against an independent oracle, digest-checked module admission.
add_test(NAME sega_cd_modules_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_modules_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_modules_build_test APPEND PROPERTY LABELS full fast)
# SEG-097-T001 (ADR 0206): static discovery of modules no run has loaded (loader scan -> module list -> same-binary routes); refusals and bounds.
add_test(NAME sega_cd_unvisited_discovery_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_unvisited_discovery_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_unvisited_discovery_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_loader_survey_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_loader_survey_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_loader_survey_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_bios_unvisited_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_unvisited_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_unvisited_test APPEND PROPERTY LABELS full fast)
# SEG-100 (ADR 0221-0224): file-first broad AOT and dynamic verified module mapping, end to end through the supported build.
add_test(NAME sega_cd_file_first_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_file_first_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_file_first_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_m5_routes_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_m5_routes_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_m5_routes_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_loader_dispatch_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_loader_dispatch_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_loader_dispatch_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_services_loader_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_services_loader_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_services_loader_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_state_convergence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_state_convergence_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_state_convergence_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_recursive_discovery_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_recursive_discovery_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_recursive_discovery_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_bios_scale_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_scale_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_scale_test APPEND PROPERTY LABELS full)   # about 2.5 minutes locally: not in the fast tier
# SEG-097-T002 (ADR 0207): the source-relative text derivation, and the source-relative emitter against the per-mapping reference (reports equal).
add_executable(source_relative_test source_relative_test.cpp)
target_link_libraries(source_relative_test PRIVATE segarecomp::codegen_c11)
segarecomp_enable_warnings(source_relative_test)
add_test(NAME source_relative_test COMMAND source_relative_test)
add_test(NAME sega_cd_source_relative_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_source_relative_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST source_relative_test sega_cd_source_relative_test APPEND PROPERTY LABELS full fast)
# SEG-097-T003 (ADR 0208): the Sega CD selective-admission seam with a fake producer; the frozen M3 end to end is sega_cd_experimental_m3_test.
add_executable(sega_cd_selective_admission_test sega_cd_selective_admission_test.cpp)
target_link_libraries(sega_cd_selective_admission_test PRIVATE segarecomp::machine_sega_cd)
segarecomp_enable_warnings(sega_cd_selective_admission_test)
add_test(NAME sega_cd_selective_admission_test COMMAND sega_cd_selective_admission_test)
set_property(TEST sega_cd_selective_admission_test APPEND PROPERTY LABELS full fast)
# SEG-097-T004 (ADR 0209): the Genesis ROM-to-work-RAM copy alias (ADR 0049) against the source-relative derivation shared with Sega CD.
add_executable(genesis_source_relative_reuse_tool genesis_source_relative_reuse_tool.cpp)
target_link_libraries(genesis_source_relative_reuse_tool PRIVATE segarecomp::machine_genesis segarecomp::codegen_c11_genesis segarecomp::codegen_c11)
segarecomp_enable_warnings(genesis_source_relative_reuse_tool)
add_test(NAME genesis_source_relative_reuse_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_source_relative_reuse_test.py $<TARGET_FILE:genesis_source_relative_reuse_tool> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_source_relative_reuse_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_experimental_m3_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_experimental_m3_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_experimental_m3_test APPEND PROPERTY LABELS full fast)
# SEG-063-T001 Checkpoints C/D: overlay runtime harness; module A then module B at one address by CDC DMA and CPU copy; typed stops.
# SEG-064-T002 (ADR 0142): the BIOS-image profile mechanism proof (synthetic image; bounded materialization fixed point; strict C11).
add_test(NAME sega_cd_bios_profile_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_profile_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_profile_test APPEND PROPERTY LABELS full fast)
# SEG-064-T003: BIOS-image profile translation-unit partitioning and incremental object reuse (synthetic image).
add_test(NAME sega_cd_bios_partition_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_partition_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_partition_test APPEND PROPERTY LABELS full)
# SEG-064-T003: BIOS-image profile main-side hardware (I/O, Z80 bus, PSG, VDP status/DMA/V-INT, H-INT vector, open bus; synthetic image).
add_test(NAME sega_cd_bios_hardware_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_bios_hardware_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_bios_hardware_test APPEND PROPERTY LABELS full fast)

add_test(NAME sega_cd_overlay_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_overlay_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_overlay_test APPEND PROPERTY LABELS full fast)
add_executable(z80_executable_image_equivalence_test z80_executable_image_equivalence_test.cpp)
target_link_libraries(z80_executable_image_equivalence_test PRIVATE segarecomp::machine_master_system segarecomp::machine_genesis_z80)
segarecomp_enable_warnings(z80_executable_image_equivalence_test)
add_test(NAME z80_executable_image_equivalence_test COMMAND z80_executable_image_equivalence_test)
# SEG-031 (ADR 0080): the production hybrid admission plan parser and fail-closed validate-and-filter seam.
add_executable(genesis_hybrid_admission_test genesis_hybrid_admission_test.cpp)
target_link_libraries(genesis_hybrid_admission_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_hybrid_admission_test)
add_test(NAME genesis_hybrid_admission_test COMMAND genesis_hybrid_admission_test)
set_property(TEST genesis_hybrid_admission_test APPEND PROPERTY LABELS full fast)
# ADR 0383: the cartridge recompilation map reader and its Genesis admission.
add_executable(cartridge_map_test cartridge_map_test.cpp)
target_link_libraries(cartridge_map_test PRIVATE segarecomp::media segarecomp::machine_genesis)
segarecomp_enable_warnings(cartridge_map_test)
add_test(NAME cartridge_map_test COMMAND cartridge_map_test)
set_property(TEST cartridge_map_test APPEND PROPERTY LABELS full fast)
add_executable(genesis_region_prune_test genesis_region_prune_test.cpp)
target_link_libraries(genesis_region_prune_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_region_prune_test)
add_test(NAME genesis_region_prune_test COMMAND genesis_region_prune_test)
set_property(TEST genesis_region_prune_test APPEND PROPERTY LABELS full fast)

add_executable(genesis_window_features_test genesis_window_features_test.cpp)
target_link_libraries(genesis_window_features_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_window_features_test)
add_test(NAME genesis_window_features_test COMMAND genesis_window_features_test)
set_property(TEST genesis_window_features_test APPEND PROPERTY LABELS full fast)
# SEG-049 (ADR 0100): generic CPU-owned decode-token export for the offline second-generation ML region experiment (report-only).
add_executable(genesis_decode_tokens_test genesis_decode_tokens_test.cpp)
target_link_libraries(genesis_decode_tokens_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_decode_tokens_test)
add_test(NAME genesis_decode_tokens_test COMMAND genesis_decode_tokens_test)
set_property(TEST genesis_decode_tokens_test APPEND PROPERTY LABELS full fast)
add_executable(genesis_ml_features_test genesis_ml_features_test.cpp)
target_link_libraries(genesis_ml_features_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_ml_features_test)
add_test(NAME genesis_ml_features_test COMMAND genesis_ml_features_test)
set_property(TEST genesis_ml_features_test APPEND PROPERTY LABELS full fast)
add_executable(genesis_ml_scorer_test genesis_ml_scorer_test.cpp)
target_link_libraries(genesis_ml_scorer_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_ml_scorer_test)
add_test(NAME genesis_ml_scorer_test COMMAND genesis_ml_scorer_test)
set_property(TEST genesis_ml_scorer_test APPEND PROPERTY LABELS full fast)
# SEG-049-T003 (ADR 0102): native frozen gen2 M3 evaluator + B35 rank-budget selection (hermetic, synthetic bytes only).
add_executable(genesis_ml_gen2_test genesis_ml_gen2_test.cpp)
target_link_libraries(genesis_ml_gen2_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_ml_gen2_test)
add_test(NAME genesis_ml_gen2_test COMMAND genesis_ml_gen2_test)
set_property(TEST genesis_ml_gen2_test APPEND PROPERTY LABELS full fast)
# SEG-049-T004 (ADR 0103): the shared ML admission owner and the model/policy lifecycle (authority, fallback classes, identities).
add_executable(genesis_ml_admission_lifecycle_test genesis_ml_admission_lifecycle_test.cpp)
target_link_libraries(genesis_ml_admission_lifecycle_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_ml_admission_lifecycle_test)
add_test(NAME genesis_ml_admission_lifecycle_test COMMAND genesis_ml_admission_lifecycle_test)
set_property(TEST genesis_ml_admission_lifecycle_test APPEND PROPERTY LABELS full fast)
# SEG-047-T004 (ADR 0096): exact native-vs-committed-parity digests on whichever of the five parity images are held locally (skip: 77).
add_test(NAME genesis_ml_region_native_parity_local_test
  COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/segarecomp_ml_region_native_parity.py
    --binary $<TARGET_FILE:segarecomp> --games ${PROJECT_SOURCE_DIR}/games)
set_tests_properties(genesis_ml_region_native_parity_local_test PROPERTIES SKIP_RETURN_CODE 77 LABELS full)
# SEG-047-T005 (ADR 0096): the opt-in native ML admission on a synthetic image (report line, determinism, fallback = broad, exclusion,
# bridge build+run equal-or-fail-closed).
add_test(NAME genesis_ml_admission_cli_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_ml_admission_cli_test.py
  $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_ml_admission_cli_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_ml_admission_cli_test PROPERTY TIMEOUT 300)
add_test(NAME genesis_ram_thunk_closure_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_ram_thunk_closure_generated_test.py
  $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER})
set_property(TEST genesis_ram_thunk_closure_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_ram_thunk_closure_generated_test PROPERTY TIMEOUT 300)
# SEG-122-T011 (ADR 0271): static work-RAM JMP thunks with a live operand.
add_test(NAME genesis_static_ram_jmp_thunk_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_static_ram_jmp_thunk_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_static_ram_jmp_thunk_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_static_ram_jmp_thunk_generated_test PROPERTY TIMEOUT 600)
# SEG-153-T043 (ADR 0338): counted-constructor recognition extending the ADR 0271 static producer.
add_test(NAME genesis_static_ram_jmp_thunk_constructor_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_static_ram_jmp_thunk_constructor_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_static_ram_jmp_thunk_constructor_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_static_ram_jmp_thunk_constructor_generated_test PROPERTY TIMEOUT 600)
# ADR 0435: a routine constructed in work RAM from constants, with live displacement operands.
add_test(NAME genesis_constructed_ram_routine_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_constructed_ram_routine_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_constructed_ram_routine_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_constructed_ram_routine_generated_test PROPERTY TIMEOUT 600)
# SEG-153-T044 (ADR 0340): finite instruction-word variants of an immutable-copy alias through the product decoder, lifter and emitter.
add_test(NAME genesis_alias_instruction_variant_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_alias_instruction_variant_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_alias_instruction_variant_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_alias_instruction_variant_generated_test PROPERTY TIMEOUT 600)
# SEG-153-T036 (ADR 0341/0342): JSR/JMP (d16,An) static control targets through the finite-An proof and the runtime membership guard.
add_test(NAME genesis_d16_an_control_target_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_d16_an_control_target_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_d16_an_control_target_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_d16_an_control_target_generated_test PROPERTY TIMEOUT 600)
# SEG-153-T046 (ADR 0343): `MOVEA.L (abs).W,An ; JSR/JMP (An)` through an immutable cartridge longword pointer (finite-An proof + runtime membership guard).
add_test(NAME genesis_immutable_rom_pointer_control_target_generated_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_immutable_rom_pointer_control_target_generated_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_immutable_rom_pointer_control_target_generated_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_immutable_rom_pointer_control_target_generated_test PROPERTY TIMEOUT 600)
add_test(NAME m68k_ram_jmp_live_operand_musashi_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/m68k_ram_jmp_live_operand_musashi_differential_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
set_property(TEST m68k_ram_jmp_live_operand_musashi_differential_test APPEND PROPERTY LABELS full)
set_property(TEST m68k_ram_jmp_live_operand_musashi_differential_test PROPERTY TIMEOUT 600)
# SEG-122-T011 (ADR 0272): independent whole-machine H-interrupt differential (generated-native always; pinned Genesis Plus GX when SEGARECOMP_GENESIS_ORACLE_CHECKOUT is set).
add_test(NAME genesis_hint_ram_jmp_reference_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_hint_ram_jmp_reference_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_hint_ram_jmp_reference_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_hint_ram_jmp_reference_test PROPERTY TIMEOUT 900)
add_test(NAME genesis_hint_raster_reference_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/genesis_hint_raster_reference_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_hint_raster_reference_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_hint_raster_reference_test PROPERTY TIMEOUT 900)
add_executable(genesis_m68k_executable_image_test genesis_m68k_executable_image_test.cpp)
target_link_libraries(genesis_m68k_executable_image_test PRIVATE segarecomp::machine_genesis)
segarecomp_enable_warnings(genesis_m68k_executable_image_test)
add_test(NAME genesis_m68k_executable_image_test COMMAND genesis_m68k_executable_image_test)
add_executable(executable_image_mutation_test executable_image_mutation_test.cpp)
target_link_libraries(executable_image_mutation_test PRIVATE
  segarecomp::machine_master_system segarecomp::machine_genesis_z80 segarecomp::machine_genesis)
segarecomp_enable_warnings(executable_image_mutation_test)
add_test(NAME executable_image_mutation_test COMMAND executable_image_mutation_test)
set_property(TEST executable_image_test executable_image_forbidden_identifiers_test z80_executable_image_equivalence_test
  genesis_m68k_executable_image_test executable_image_mutation_test APPEND PROPERTY LABELS full fast)
set_property(TEST executable_image_forbidden_identifiers_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
include(${CMAKE_CURRENT_SOURCE_DIR}/ml_region_tests.cmake)
# The real consumer route end to end (fixed point, link, run, falsification): the slowest Genesis Z80 test, `full` only.
# CI wall-clock: one CTest entry per independent case group of the script (see its docstring); the union is the whole matrix.
add_test(NAME genesis_z80_build_pipeline_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} epochs)
add_test(NAME genesis_z80_build_pipeline_bound_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} bound)
add_test(NAME genesis_z80_build_pipeline_smc_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} smc)
add_test(NAME genesis_z80_build_pipeline_falsify_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} falsify)
add_test(NAME genesis_z80_build_pipeline_prepare_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} prepare)
add_test(NAME genesis_z80_build_pipeline_region_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_build_pipeline_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} region)
set(_z80_pipeline_tests genesis_z80_build_pipeline_test genesis_z80_build_pipeline_bound_test genesis_z80_build_pipeline_smc_test
  genesis_z80_build_pipeline_falsify_test genesis_z80_build_pipeline_prepare_test genesis_z80_build_pipeline_region_test)
set_property(TEST ${_z80_pipeline_tests} APPEND PROPERTY LABELS full)
set_property(TEST ${_z80_pipeline_tests} PROPERTY TIMEOUT 3000)
# ADR 0291: the sound-implementation record and the refusal of an unverified driver identity, on synthetic fixtures.
add_test(NAME genesis_native_gems_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_native_gems_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} record)
foreach(_part alternatives gems krisalis)
  add_test(NAME genesis_native_gems_build_test_${_part} COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/genesis_native_gems_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} ${_part})
endforeach()
set(_native_gems_tests genesis_native_gems_build_test genesis_native_gems_build_test_alternatives genesis_native_gems_build_test_gems genesis_native_gems_build_test_krisalis)
set_property(TEST ${_native_gems_tests} APPEND PROPERTY LABELS full)
set_property(TEST ${_native_gems_tests} PROPERTY TIMEOUT 3000)
# ADR 0277: the static-first build against the unchanged fixed point (one CTest entry per group, like the pipeline groups above).
foreach(_group equivalence fallback_sound fallback_static determinism)
  add_test(NAME genesis_z80_static_first_build_${_group}_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_static_first_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR} ${_group})
  list(APPEND _z80_static_first_tests genesis_z80_static_first_build_${_group}_test)
endforeach()
set_property(TEST ${_z80_static_first_tests} APPEND PROPERTY LABELS full)
set_property(TEST ${_z80_static_first_tests} PROPERTY TIMEOUT 3000)
set_property(TEST ${_z80_static_first_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST genesis_z80_forbidden_identifiers_test ${_z80_pipeline_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_executable(z80_lowering_probe tools/z80_lowering_probe.cpp)
target_link_libraries(z80_lowering_probe PRIVATE segarecomp::codegen_c11_z80)
segarecomp_enable_warnings(z80_lowering_probe)
add_test(NAME z80_capability_ratchet_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_capability_ratchet_test.py $<TARGET_FILE:z80_capability_probe> ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:z80_lowering_probe> $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER})
set_property(TEST z80_capability_ratchet_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME codegen_c11_z80_dependency_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/codegen_c11_z80_dependency_test.py ${PROJECT_SOURCE_DIR})
# Generated-native pipeline (strict-C11 builds of 64 KiB images: the slowest Z80 test, `full` only) and harness self-tests.
add_test(NAME z80_generated_pipeline_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_generated_pipeline_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME z80_conformance_harness_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_conformance_harness_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# Oracle side (ADR 0057): skips cleanly unless SEGARECOMP_Z80_ORACLE_CHECKOUT names the pinned clones.
add_test(NAME z80_conformance_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_conformance_oracle_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-032-T003 (ADR 0073): the RAM-backed Z80 guard and the Genesis materialized-image registry.
add_test(NAME z80_live_guard_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_live_guard_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-115 (ADR 0259): alternative compiled forms of RAM-backed entries, selected by the live structural bytes.
add_test(NAME z80_live_alternatives_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_live_alternatives_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-032-T012 (ADR 0073): shape-stable live operands of RAM-backed images (payload matrix, structural matrix, self-patching).
add_test(NAME z80_live_operand_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_live_operand_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_z80_images_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_images_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-032-T004 (ADR 0072): the Genesis Z80 address space, bank window and 68K Z80-area view.
add_test(NAME genesis_z80_view_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_view_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
# SEG-032-T005 (ADR 0072): BUSREQ/RESET and the deterministic M68K/Z80 scheduling of the attached Z80 machine.
add_test(NAME genesis_z80_machine_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_machine_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
# SEG-131 (ADR 0278): SRAM / X24C01 EEPROM persistence across real viewer processes (skips cleanly without SDL3, like the other generated-viewer tests).
add_test(NAME genesis_persistence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_persistence_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_persistence_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_persistence_test PROPERTY TIMEOUT 900)
# SEG-131 (ADR 0278): manual save states (quick save / quick load) across separate real viewer processes, corrupt / foreign / unwritable slots.
add_test(NAME genesis_states_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_states_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_states_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_states_test PROPERTY TIMEOUT 900)
# SEG-131 (ADR 0278): the bounded in-memory rewind engine (cadence, age/byte eviction, branching, cancel, replay equivalence) on the real runtime and sound devices.
add_test(NAME genesis_rewind_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_rewind_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_property(TEST genesis_rewind_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_rewind_test PROPERTY TIMEOUT 900)
set_property(TEST genesis_rewind_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST genesis_rewind_test APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# SEG-131 (ADR 0278): the rewind surface in a real viewer process (keyboard path end to end: confirm restores an earlier moment, cancel changes nothing).
add_test(NAME genesis_rewind_session_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_rewind_session_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_rewind_session_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_rewind_session_test PROPERTY TIMEOUT 900)
# SEG-132 (ADR 0279): Master System save states and visual rewind in a REAL generated-native viewer process (separate-process save/load, rewind confirm/cancel, refusals, recording sessions).
add_test(NAME sms_viewer_states_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_viewer_states_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_viewer_states_test APPEND PROPERTY LABELS full)
set_property(TEST sms_viewer_states_test PROPERTY TIMEOUT 900)
set_property(TEST sms_viewer_states_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-147-T004/T005 (ADR 0325): a scheduled mod in the real played program: save/load, rewind, replay of the recording. Skips without SDL3.
add_test(NAME sms_viewer_mod_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_viewer_mod_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_viewer_mod_test APPEND PROPERTY LABELS full)
set_property(TEST sms_viewer_mod_test PROPERTY TIMEOUT 1500)
set_property(TEST sms_viewer_mod_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-132 (ADR 0279): reversible Sega CD machine snapshots on generated-native programs (the cdda fixture; the production Z80 + YM2612 + PSG + mixer configuration) linked with a test host instead of the SDL3 viewer.
add_test(NAME sega_cd_snapshot_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_snapshot_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_snapshot_test APPEND PROPERTY LABELS full)
set_property(TEST sega_cd_snapshot_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_snapshot_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-132 (ADR 0279): Sega CD save states, rewind and the relocated frame-step key (F6 hold, F9 step; F7 is rewind on every console) in the REAL SDL3 viewer process, keyboard path end to end (skips cleanly without SDL3).
add_test(NAME sega_cd_viewer_states_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_viewer_states_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_viewer_states_test APPEND PROPERTY LABELS full)
set_property(TEST sega_cd_viewer_states_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_viewer_states_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-154: a button held across a quick load in another viewer process reaches the guest as in an uninterrupted run (both firmware paths, several scheduler partitions; skips cleanly without SDL3).
add_test(NAME sega_cd_held_input_restore_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_held_input_restore_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_held_input_restore_test APPEND PROPERTY LABELS full)
set_property(TEST sega_cd_held_input_restore_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_held_input_restore_test PROPERTY SKIP_RETURN_CODE 77)
set_property(TEST sega_cd_held_input_restore_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-144-T001: with the SDL3 viewer configured, hand the played-program suites that SDL3 (they look it up through SDL3_PREFIX; without it they report themselves Skipped).
if(SEGARECOMP_ENABLE_SDL3_VIEWER AND _scd_sdl_prefix)
  set_property(TEST genesis_states_test sms_viewer_states_test sms_viewer_mod_test sega_cd_viewer_states_test sega_cd_held_input_restore_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
endif()
# SEG-131 (ADR 0278): the save-state and rewind screens at the review window sizes (720x520 .. 2560x1440), synthetic art and a fake provider.
if(TARGET sv_state_gallery)
  add_test(NAME sv_state_gallery_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sv_state_gallery_test.py $<TARGET_FILE:sv_state_gallery>)
  set_property(TEST sv_state_gallery_test APPEND PROPERTY LABELS full)
  set_property(TEST sv_state_gallery_test PROPERTY TIMEOUT 600)
endif()
# SEG-131 (ADR 0278): the production chain (build -> sound viewer with Z80/YM2612/PSG -> real processes): save state during audio resumes the identical sample stream, rewind, SRAM persistence across processes and rebuilds.
add_test(NAME genesis_production_states_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_production_states_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_production_states_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_production_states_test PROPERTY TIMEOUT 1500)
# SEG-131 (ADR 0278): reversible Genesis machine snapshots (save states / rewind): restore reproduces the future (CPU, VDP, Z80, YM2612, PSG, mixer, SRAM/EEPROM), corruption and mismatches are refused without mutation.
add_test(NAME genesis_snapshot_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_snapshot_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_property(TEST genesis_snapshot_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_snapshot_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST genesis_snapshot_test APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# ADR 0291: the same save states / rewind with the native GEMS sound-driver replacement bound (production adapter, project-authored resources and one test-only trusted signature).
add_test(NAME genesis_native_snapshot_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_native_snapshot_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
set_property(TEST genesis_native_snapshot_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_native_snapshot_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST genesis_native_snapshot_test APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# SEG-032-T006 (ADR 0072): the shared Sega PSG written by both CPUs.
add_test(NAME genesis_audio_psg_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_psg_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
# SEG-032-T007 (ADR 0074): the YM2612 device (vendored ymfm) against the independent oracle, and on the real runtime from both CPUs.
add_test(NAME genesis_ym2612_device_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_ym2612_device_test.py ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_audio_ym_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_ym_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
# SEG-032-T009 (ADR 0075): the deterministic audio mixer, the whole-machine PCM stream, headless-vs-viewer-core equivalence and the
# headless PCM artifact of a built program.
add_test(NAME genesis_audio_mixer_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_mixer_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_audio_pcm_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_pcm_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
add_test(NAME genesis_audio_equivalence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_equivalence_test.py $<TARGET_FILE:genesis_z80_registry_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${CMAKE_CXX_COMPILER})
add_test(NAME genesis_audio_artifact_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_audio_artifact_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-068-T007: headless compatibility driver (frame-keyed pad script + capture + sound summary from one guest execution).
add_test(NAME genesis_compat_driver_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_compat_driver_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_compat_driver_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_compat_driver_test PROPERTY TIMEOUT 1500)
set_property(TEST genesis_audio_mixer_test genesis_audio_pcm_test genesis_audio_equivalence_test genesis_audio_artifact_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_audio_mixer_test APPEND PROPERTY LABELS fast)
set_property(TEST genesis_audio_artifact_test PROPERTY TIMEOUT 1500)
set_property(TEST genesis_audio_mixer_test genesis_audio_pcm_test genesis_audio_equivalence_test genesis_audio_artifact_test
  APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME packaging_trim_zig_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_trim_zig_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_trim_zig_test APPEND PROPERTY LABELS full)
add_test(NAME packaging_smoke_hermeticity_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_smoke_hermeticity_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_smoke_hermeticity_test APPEND PROPERTY LABELS full fast)
# SEG-150-T010: the launcher asset manifest, the shipped asset tree, the font licences and the install rules agree.
add_test(NAME packaging_launcher_assets_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_launcher_assets_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_launcher_assets_test APPEND PROPERTY LABELS full fast)
add_test(NAME packaging_sdl_check_test COMMAND ${Python3_EXECUTABLE} -I
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_sdl_check_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_sdl_check_test APPEND PROPERTY LABELS full fast)
add_test(NAME packaging_windows_sdl_recipe_test COMMAND ${Python3_EXECUTABLE} -I
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_windows_sdl_recipe_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST packaging_windows_sdl_recipe_test APPEND PROPERTY LABELS full fast)
# A game built from the PACKAGE compiles runtime/ sources; every header they include (a mod build's segarecomp_mod.h, luau_hud_pack.hpp, ...) must be installed by packaging/install.cmake.
add_test(NAME packaging_runtime_closure_test COMMAND ${Python3_EXECUTABLE} -I
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging_runtime_closure_test.py ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER})
set_property(TEST packaging_runtime_closure_test APPEND PROPERTY LABELS full fast)
set_property(TEST z80_live_guard_test z80_live_alternatives_test z80_live_operand_test genesis_z80_images_test genesis_z80_view_test genesis_z80_machine_test genesis_audio_psg_test
  genesis_ym2612_device_test genesis_audio_ym_test APPEND PROPERTY LABELS full)
set_property(TEST codegen_c11_z80_dependency_test z80_generated_pipeline_test z80_conformance_harness_test
  z80_conformance_oracle_test z80_capability_ratchet_test z80_live_guard_test z80_live_alternatives_test z80_live_operand_test genesis_z80_images_test genesis_z80_view_test genesis_z80_machine_test genesis_audio_psg_test
  genesis_ym2612_device_test genesis_audio_ym_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# The vendored YM2612 core objects (tools/genesis_ym2612_build.py) are content-addressed in the shared test cache: the first test of a build tree
# that needs them compiles them, the others link the same objects.
set_property(TEST genesis_z80_view_test genesis_z80_machine_test genesis_audio_psg_test genesis_audio_ym_test genesis_audio_pcm_test
  genesis_audio_equivalence_test APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# SEG-008-T002 tests were registered after the label loop above and so carried no tier label: add them here.
set_property(TEST cpu_z80_decode_tests z80_generated_pipeline_test z80_conformance_oracle_test APPEND PROPERTY LABELS full)
set_property(TEST cpu_z80_dependency_test z80_capability_ratchet_test codegen_c11_z80_dependency_test
  APPEND PROPERTY LABELS full fast)
# The harness self-test compiles several generated images and expands ~90k row vectors: `full` only (CI runs it there).
set_property(TEST z80_conformance_harness_test APPEND PROPERTY LABELS full)
# SEG-008-T008: per-form/per-outcome T-state validation and the deadline/resume property (oracle comparison skips cleanly).
# SEG-033-T003: grouped Z80 owners are observably identical to the one-function-per-start reference (group size 1).
# CI wall-clock: four disjoint, cost-balanced slices of the quick batches (the script fails on a name that matches no batch; the
# slices below together name every scenario and random batch).
add_test(NAME z80_owner_group_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_differential_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} quick
  wrap64,group_cross,t007_small)
add_test(NAME z80_owner_group_differential_test_slice2 COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_differential_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} quick
  dd64,rnd_sms)
add_test(NAME z80_owner_group_differential_test_slice3 COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_differential_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} quick
  two_image,sms_map,t007_prog)
add_test(NAME z80_owner_group_differential_test_slice4 COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_differential_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} quick
  reloc,rnd_invariant)
set(_z80_group_slices z80_owner_group_differential_test z80_owner_group_differential_test_slice2 z80_owner_group_differential_test_slice3
  z80_owner_group_differential_test_slice4)
set_property(TEST ${_z80_group_slices} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST ${_z80_group_slices} APPEND PROPERTY LABELS full)
set_property(TEST ${_z80_group_slices} APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
add_test(NAME z80_owner_group_differential_test_forms COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_differential_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} full)
set_property(TEST z80_owner_group_differential_test_forms APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_owner_group_differential_test_forms APPEND PROPERTY LABELS extended)
set_property(TEST z80_owner_group_differential_test_forms APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# SEG-057 (ADR 0118): Z80 selective-admission contract: structural correctness against the broad AOT over the grouped-owner
# differential corpus (hermetic; no ROM, model or oracle checkout). Two disjoint slices; `static` carries the image-independent checks.
add_test(NAME z80_selective_admission_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_selective_admission_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  wrap64,dd64,two_image,reloc,t007_small,group_cross,static)
add_test(NAME z80_selective_admission_test_slice2 COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_selective_admission_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  t007_prog,sms_map,rnd_invariant,rnd_sms)
set(_z80_selective_slices z80_selective_admission_test z80_selective_admission_test_slice2)
set_property(TEST ${_z80_selective_slices} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST ${_z80_selective_slices} APPEND PROPERTY LABELS full)
set_property(TEST ${_z80_selective_slices} APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
add_test(NAME z80_timing_closure_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_timing_closure_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_timing_closure_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_timing_closure_test APPEND PROPERTY LABELS full)
# SEG-008-T005: control-flow/stack/dispatch scenarios (oracle comparison skips cleanly without the pinned checkout).
add_test(NAME z80_control_stack_dispatch_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_control_stack_dispatch_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_control_stack_dispatch_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_control_stack_dispatch_test APPEND PROPERTY LABELS full)
# SEG-008-T004: independent-model flag/result check of the data_alu lowering (hermetic, no oracle).
add_test(NAME z80_data_alu_flags_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_data_alu_flags_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_data_alu_flags_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_data_alu_flags_test APPEND PROPERTY LABELS full)
# SEG-008-T009: SingleStepTests/z80 corpus driver (hermetic synthetic cache; oracle part skips without the checkout) and
# the secondary independent oracle (skips without SEGARECOMP_Z80_ORACLE_CHECKOUT holding the pinned kosarev/z80 clone).
add_test(NAME z80_sst_corpus_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_sst_corpus_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME z80_secondary_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_secondary_oracle_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_sst_corpus_test z80_secondary_oracle_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_sst_corpus_test z80_secondary_oracle_test APPEND PROPERTY LABELS full)
# Full-scale (64 KiB adversarial images) variants of the heaviest generated-native tests. The hermetic tiers compile a
# reduced but path-equivalent image set (tools/z80_conformance.py, `"scale": "full"` images); these run the rest.
foreach(_z80_full z80_generated_pipeline_test z80_conformance_oracle_test)
  add_test(NAME ${_z80_full}_fullscale COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/${_z80_full}.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST ${_z80_full}_fullscale APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST ${_z80_full}_fullscale APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_FULL_SCALE=1")
  set_property(TEST ${_z80_full}_fullscale APPEND PROPERTY LABELS extended)
endforeach()
# Share linked generated programs between the Z80 test processes of this build tree (content-addressed; see
# tools/z80_conformance.py `Toolchain`): the same 64 KiB image is compiled once instead of once per test.
set_property(TEST z80_generated_pipeline_test z80_conformance_harness_test z80_conformance_oracle_test
  z80_timing_closure_test z80_control_stack_dispatch_test z80_data_alu_flags_test z80_sst_corpus_test
  z80_secondary_oracle_test z80_capability_ratchet_test z80_generated_pipeline_test_fullscale
  z80_conformance_oracle_test_fullscale
  APPEND PROPERTY ENVIRONMENT "SEGARECOMP_Z80_BUILD_CACHE=${CMAKE_CURRENT_BINARY_DIR}/z80_build_cache")
# SEG-008-T009: the static-budget SMS-shaped scale model must be the ADR 0058 logical map (hermetic; emits a small image).
add_test(NAME z80_static_budget_shape_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_static_budget_shape_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_static_budget_shape_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST z80_static_budget_shape_test APPEND PROPERTY LABELS full)

# SEG-009-T001: Master System capability list and fixture builder (hermetic), and the pinned-reference smoke checks
# (ADR 0062): the smoke tests skip cleanly (exit 0) unless SEGARECOMP_SMS_ORACLE_CHECKOUT points at the directory
# holding the pinned checkouts; a wrong or dirty pin fails. References are built in temporary copies, never linked.
add_test(NAME sms_capabilities_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sms_capabilities_test.py)
add_test(NAME sms_fixture_rom_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_fixture_rom_test.py $<TARGET_FILE:segarecomp>)
add_test(NAME sms_oracle_smoke_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_oracle_smoke_test.py ${CMAKE_C_COMPILER})
add_test(NAME sms_psg_oracle_smoke_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_psg_oracle_smoke_test.py ${CMAKE_CXX_COMPILER})
set_property(TEST sms_capabilities_test sms_fixture_rom_test sms_oracle_smoke_test sms_psg_oracle_smoke_test
  APPEND PROPERTY LABELS full fast)
set_property(TEST sms_capabilities_test sms_fixture_rom_test sms_oracle_smoke_test sms_psg_oracle_smoke_test
  APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-032-T001 (ADR 0072/0074): Genesis Z80/audio fixture ROM builder and the whole-machine reference smoke. The smoke skips
# cleanly (exit 0) unless SEGARECOMP_GENESIS_ORACLE_CHECKOUT points at the directory holding the pinned checkouts.
add_test(NAME genesis_z80_fixture_rom_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_fixture_rom_test.py)
add_test(NAME genesis_z80_oracle_smoke_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_oracle_smoke_test.py ${CMAKE_C_COMPILER})
add_test(NAME genesis_z80_epoch_signature_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_z80_epoch_signature_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME genesis_ym2612_oracle_smoke_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_ym2612_oracle_smoke_test.py ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER})
set_property(TEST genesis_z80_fixture_rom_test genesis_z80_oracle_smoke_test genesis_ym2612_oracle_smoke_test
  genesis_z80_epoch_signature_test APPEND PROPERTY LABELS full fast)
set_property(TEST genesis_z80_fixture_rom_test genesis_z80_oracle_smoke_test genesis_ym2612_oracle_smoke_test
  genesis_z80_epoch_signature_test
  APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T002: SMS cartridge ingestion, memory map/mapper, ImageSet declaration and the declaration-vs-run-time mapper
# contract (hermetic, synthetic ROMs), plus the test-side SMS generation CLI and generated-native bank-crossing host.
# SEG-057: the SMS generation route with an explicit Z80 admission plan (economics benchmark; ADR 0118). Test-side, not shipped.
add_executable(sms_admission_emit tools/sms_admission_emit.cpp)
target_link_libraries(sms_admission_emit PRIVATE segarecomp::machine_master_system)
segarecomp_enable_warnings(sms_admission_emit)

# SEG-057-T002 (ADR 0119): the native SMS Z80 D512HP proposal producer (hermetic: synthetic inputs and a committed synthetic PyTorch reference).
if(UNIX)
  # Measurement CLI for the native producer (inference time / peak memory); not a test, not shipped.
  add_executable(sms_ml_infer_bench tools/sms_ml_infer_bench.cpp)
  target_link_libraries(sms_ml_infer_bench PRIVATE segarecomp::machine_master_system)
  segarecomp_enable_warnings(sms_ml_infer_bench)
endif()
add_executable(sms_ml_region_z80_test sms_ml_region_z80_test.cpp)
target_link_libraries(sms_ml_region_z80_test PRIVATE segarecomp::machine_master_system)
segarecomp_enable_warnings(sms_ml_region_z80_test)
add_test(NAME sms_ml_region_z80_test COMMAND sms_ml_region_z80_test
  ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/sms-ml-z80/parity.smsmlp ${PROJECT_SOURCE_DIR}/tools/segarecomp_ml_region_z80_gen2.weights.sgz80w)
set_property(TEST sms_ml_region_z80_test APPEND PROPERTY LABELS full fast)

# SEG-057-T002 (ADR 0119): the experimental Optimized policy through the real CLI and real generated programs (two disjoint groups).
add_test(NAME sms_optimized_policy_test_cli COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_optimized_policy_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_admission_emit> cli)
add_test(NAME sms_optimized_policy_test_runtime COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_optimized_policy_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_admission_emit> runtime)
add_test(NAME sms_optimized_policy_test_viewer COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_optimized_policy_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_admission_emit> viewer)
set(_sms_optimized_tests sms_optimized_policy_test_cli sms_optimized_policy_test_runtime sms_optimized_policy_test_viewer)
set_property(TEST ${_sms_optimized_tests} APPEND PROPERTY LABELS full)
set_property(TEST ${_sms_optimized_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST ${_sms_optimized_tests} PROPERTY TIMEOUT 3600)

add_executable(sms_machine_tests sms_machine_test.cpp)
target_link_libraries(sms_machine_tests PRIVATE segarecomp::machine_master_system segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_machine_tests)
add_test(NAME sms_machine_tests COMMAND sms_machine_tests)
add_executable(sms_image_emitter tools/sms_image_emitter.cpp)
target_link_libraries(sms_image_emitter PRIVATE segarecomp::machine_master_system)
segarecomp_enable_warnings(sms_image_emitter)
add_test(NAME sms_bank_crossing_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_bank_crossing_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-132 (ADR 0279): reversible Master System snapshots on the real viewer rig and a generated-native fixture: replay equivalence from every frame boundary (CPU, mapper, VDP, interrupts,
# pad/pause, PSG sampling), identity / mapper / PSG-variant / input-mode refusals, crafted values, and no mutation on any refusal.
add_test(NAME sms_snapshot_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_snapshot_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_snapshot_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_snapshot_test PROPERTY TIMEOUT 900)
set_property(TEST sms_snapshot_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME sms_emission_budget_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_emission_budget_test.py $<TARGET_FILE:sms_image_emitter> $<TARGET_FILE:z80_image_emitter> ${PROJECT_SOURCE_DIR})
# The 512 KiB tier emits about 190 MiB of generated C in seconds since SEG-033 (grouped owners, shared bodies), so it is in the
# `full` gate with its structural shape budgets; the `extended` tier below adds the real compile.
add_test(NAME sms_emission_budget_512k_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_emission_budget_test.py $<TARGET_FILE:sms_image_emitter> $<TARGET_FILE:z80_image_emitter> ${PROJECT_SOURCE_DIR} 512k)
add_test(NAME sms_machine_dependency_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_machine_dependency_test.py ${PROJECT_SOURCE_DIR})
# SEG-031 (ADR 0080): the Z80 execution-PC observer (measurement builds only) on the hermetic SMS fixture.
add_test(NAME z80_execution_coverage_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_execution_coverage_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST z80_execution_coverage_test APPEND PROPERTY LABELS full)
set_property(TEST z80_execution_coverage_test PROPERTY TIMEOUT 900)
set_property(TEST z80_execution_coverage_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-009-T010: `segarecomp build` for Master System images (platform routing, mapper declaration, T008 digest reproduction).
# CI wall-clock: one entry per independent case group of the script (see its docstring); the union is the whole matrix.
add_test(NAME sms_native_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_native_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_image_emitter> build)
add_test(NAME sms_native_build_policy_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_native_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_image_emitter> policy)
add_test(NAME sms_native_build_failclosed_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_native_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:sms_image_emitter> failclosed)
set_property(TEST sms_native_build_test sms_native_build_policy_test sms_native_build_failclosed_test APPEND PROPERTY LABELS full)
set_property(TEST sms_native_build_test sms_native_build_policy_test sms_native_build_failclosed_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-033-T003: the SMS machine fixtures (video, audio, input, mapper, interrupts) are artifact-identical between the reference
# emission and grouped owners with shared bodies; the same on an authorized local image when one exists (extended).
# CI wall-clock: three disjoint fixture slices (the script rejects an unknown fixture name; together they name every fixture).
add_test(NAME sms_owner_group_equivalence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_owner_group_equivalence_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  machine_e2e)
add_test(NAME sms_owner_group_equivalence_vdp_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_owner_group_equivalence_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  vdp_seq_a vdp_irq vdp_straddle_write)
add_test(NAME sms_owner_group_equivalence_render_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_owner_group_equivalence_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  render_scene_a render_raster vdp_reset_probe)
add_test(NAME sms_owner_group_local_images_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_owner_group_local_images_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_owner_group_equivalence_test sms_owner_group_equivalence_vdp_test sms_owner_group_equivalence_render_test APPEND PROPERTY LABELS full)
set_property(TEST sms_owner_group_local_images_test APPEND PROPERTY LABELS extended)
set_property(TEST sms_owner_group_equivalence_test sms_owner_group_equivalence_vdp_test sms_owner_group_equivalence_render_test
  sms_owner_group_local_images_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-033-T009: injected emitter defects are killed by the gates; shape controls, -O0/-O1/-O2 equality, determinism and a hidden-worker-failure control.
add_test(NAME z80_owner_group_mutation_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/z80_owner_group_mutation_test.py $<TARGET_FILE:z80_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}
  $<TARGET_FILE:segarecomp> $<TARGET_FILE:sms_image_emitter>)
set_property(TEST z80_owner_group_mutation_test APPEND PROPERTY LABELS extended)
set_property(TEST z80_owner_group_mutation_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-033-T006: the production build route's structural and resource budgets on a seeded 128 KiB image (real compile; extended).
add_test(NAME sms_build_benchmark_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_build_benchmark_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER})
set_property(TEST sms_build_benchmark_test APPEND PROPERTY LABELS extended)
set_property(TEST sms_build_benchmark_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-009-T011: authorized local images (skips cleanly without games/sms; not in the hermetic tiers).
add_test(NAME sms_local_images_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_local_images_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_local_images_test APPEND PROPERTY LABELS full)
set_property(TEST sms_local_images_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-009-T013: durable dependency gate (reference scan, CMake link closure allowlist, negative controls, profile witness).
add_test(NAME sms_dependency_gate_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_dependency_gate_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sms_machine_tests sms_machine_dependency_test sms_dependency_gate_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_dependency_gate_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST sms_bank_crossing_test sms_emission_budget_test APPEND PROPERTY LABELS full)
set_property(TEST sms_emission_budget_512k_test APPEND PROPERTY LABELS full)
set_property(TEST sms_bank_crossing_test sms_emission_budget_test sms_emission_budget_512k_test sms_machine_dependency_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T003: machine composition, deterministic scheduler, interrupt wiring and headless driver. The unit test supplies
# a scripted fake `z80_run` (over the real z80_runtime.h boundary logic) so scheduler ordering is checked without a
# generated image; the Python test builds generated-native fixtures with the real driver and stub devices.
add_executable(sms_runtime_tests sms_runtime_test.cpp)
target_link_libraries(sms_runtime_tests PRIVATE segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_runtime_tests)
add_test(NAME sms_runtime_tests COMMAND sms_runtime_tests)
add_test(NAME sms_machine_scheduler_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_machine_scheduler_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_u11_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_u11_oracle_test.py ${CMAKE_C_COMPILER})
set_property(TEST sms_runtime_tests APPEND PROPERTY LABELS full fast)
set_property(TEST sms_u11_oracle_test APPEND PROPERTY LABELS full)
set_property(TEST sms_u11_oracle_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST sms_machine_scheduler_test APPEND PROPERTY LABELS full)
set_property(TEST sms_machine_scheduler_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T007: Sega PSG device library (platform-neutral: links only segarecomp::device_psg) and its hermetic tests.
add_executable(sn76489_tests sn76489_test.cpp)
target_link_libraries(sn76489_tests PRIVATE segarecomp::device_psg)
segarecomp_enable_warnings(sn76489_tests)
add_test(NAME sn76489_tests COMMAND sn76489_tests)
set_property(TEST sn76489_tests APPEND PROPERTY LABELS full fast)
add_test(NAME sms_psg_differential_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_psg_differential_test.py ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_psg_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_psg_native_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_psg_dependency_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_psg_dependency_test.py ${PROJECT_SOURCE_DIR} ${CMAKE_C_COMPILER})
set_property(TEST sms_psg_differential_test sms_psg_dependency_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_psg_native_test APPEND PROPERTY LABELS full)
set_property(TEST sms_psg_differential_test sms_psg_native_test sms_psg_dependency_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME sms_cc_cache_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_cc_cache_test.py ${CMAKE_C_COMPILER})
set_property(TEST sms_cc_cache_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_cc_cache_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T004: SMS VDP (direct API test), generated-native port/state/interrupt/mode differential against the independent
# Python model (mutation-checked) and, when the pinned references are available, against both machine references.
add_executable(sms_vdp_tests sms_vdp_test.cpp)
target_link_libraries(sms_vdp_tests PRIVATE segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_vdp_tests)
add_test(NAME sms_vdp_tests COMMAND sms_vdp_tests)
add_test(NAME sms_vdp_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_vdp_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_vdp_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_vdp_oracle_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_vdp_tests APPEND PROPERTY LABELS full fast)
set_property(TEST sms_vdp_native_test sms_vdp_oracle_test APPEND PROPERTY LABELS full)
set_property(TEST sms_vdp_native_test sms_vdp_oracle_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T005: SMS deterministic renderer: state-injection differential against the independent model with mutation
# controls (hermetic, no fixtures or ROMs), and the generated-native rendering fixtures (tests/sms_render_native_test.py).
add_executable(sms_render_dump tools/sms_render_dump.c)
set_target_properties(sms_render_dump PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sms_render_dump PRIVATE segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_render_dump)
add_test(NAME sms_render_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_render_test.py $<TARGET_FILE:sms_render_dump> ${PROJECT_SOURCE_DIR})
add_test(NAME sms_render_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_render_native_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_render_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_render_native_test APPEND PROPERTY LABELS full)
set_property(TEST sms_render_test sms_render_native_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T006: SMS controllers, I/O control, TH-latched H counter and pause NMI: exhaustive pin-by-pin reference sweep with a
# polarity mutation control (hermetic), the generated-native scripted-input fixtures, and the H counter table differential
# against the pinned references (skips without SEGARECOMP_SMS_ORACLE_CHECKOUT).
add_executable(sms_pad_tests sms_pad_test.cpp)
target_link_libraries(sms_pad_tests PRIVATE segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_pad_tests)
add_test(NAME sms_pad_tests COMMAND sms_pad_tests)
add_test(NAME sms_pad_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_pad_native_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_hcounter_reference_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_hcounter_reference_test.py ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_pad_tests APPEND PROPERTY LABELS full fast)
set_property(TEST sms_pad_native_test APPEND PROPERTY LABELS full)
set_property(TEST sms_hcounter_reference_test APPEND PROPERTY LABELS full)
set_property(TEST sms_pad_native_test sms_hcounter_reference_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T008: the end-to-end generated-native machine fixture (all baseline areas on the full SMS runtime) against the
# independent models and the committed validation manifest (hermetic), with determinism, generated-native-only inspection and
# six fault injections; the oracle comparison runs the same fixture on the pinned references (skips without
# SEGARECOMP_SMS_ORACLE_CHECKOUT) and asserts the recorded `reference` section of tests/fixtures/sms-e2e-validation.json.
add_test(NAME sms_machine_e2e_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_machine_e2e_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME sms_machine_e2e_oracle_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_machine_e2e_oracle_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_machine_e2e_test sms_machine_e2e_oracle_test APPEND PROPERTY LABELS full)
set_property(TEST sms_machine_e2e_test sms_machine_e2e_oracle_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T009: SMS viewer core (fake host, fake CPU) and the generated-native viewer/headless equivalence.
add_executable(sms_viewer_tests sms_viewer_test.cpp)
target_link_libraries(sms_viewer_tests PRIVATE segarecomp::viewer_master_system)
segarecomp_enable_warnings(sms_viewer_tests)
add_test(NAME sms_viewer_tests COMMAND sms_viewer_tests)
add_executable(sms_extension_tests sms_extension_test.cpp)
target_link_libraries(sms_extension_tests PRIVATE segarecomp::runtime_master_system)
segarecomp_enable_warnings(sms_extension_tests)
add_test(NAME sms_extension_tests COMMAND sms_extension_tests)
set_property(TEST sms_extension_tests APPEND PROPERTY LABELS full fast)
add_test(NAME sms_viewer_equivalence_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_viewer_equivalence_test.py $<TARGET_FILE:sms_image_emitter> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sms_viewer_tests APPEND PROPERTY LABELS full fast)
set_property(TEST sms_viewer_equivalence_test APPEND PROPERTY LABELS full)
set_property(TEST sms_viewer_equivalence_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-009-T012: capability coverage ratchet (hermetic, pure Python) and the typed fail-closed inventory.
add_test(NAME sms_capability_ratchet_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_capability_ratchet_test.py ${PROJECT_SOURCE_DIR})
add_test(NAME sms_fail_closed_inventory_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sms_fail_closed_inventory_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sms_capability_ratchet_test sms_fail_closed_inventory_test APPEND PROPERTY LABELS full fast)
set_property(TEST sms_capability_ratchet_test sms_fail_closed_inventory_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-148-T002/T003 (ADR 0328, delivery F21): Sega CD verified disc edits (layout rules, the patched fixture disc through the existing build) and main-M68K guest patching proven by the product's
# own Sega CD build of the original disc, with one negative vector per rejected code class and the Vanilla-versus-Patched differential. Synthetic BIOS and discs only.
add_test(NAME mod_disc_edit_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_disc_edit_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME mod_disc_code_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_disc_code_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_disc_code_test PROPERTY TIMEOUT 1200)
set_property(TEST mod_disc_edit_test PROPERTY TIMEOUT 600)
add_test(NAME mod_disc_cdda_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_disc_cdda_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME mod_disc_sound_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_disc_sound_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_disc_cdda_test PROPERTY TIMEOUT 1200)
set_property(TEST mod_disc_sound_test PROPERTY TIMEOUT 1200)
foreach(_mod_disc_test mod_disc_edit_test mod_disc_code_test mod_disc_cdda_test mod_disc_sound_test)
  set_property(TEST ${_mod_disc_test} APPEND PROPERTY LABELS full fast)
  set_property(TEST ${_mod_disc_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()

# Windows/clang: test-authored C harnesses call ISO C stdio directly before any project header; the clang
# driver reads CCC_OVERRIDE_OPTIONS to prepend the CRT selection to every compile the tests launch. This
# must run after the LAST add_test of the directory so every test (including later ones) is covered.
if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "Clang")
  get_property(_segarecomp_all_tests DIRECTORY PROPERTY TESTS)
  foreach(_t IN LISTS _segarecomp_all_tests)
    set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "CCC_OVERRIDE_OPTIONS=set:#^-D_CRT_SECURE_NO_WARNINGS ^-D_CRT_NONSTDC_NO_WARNINGS")
  endforeach()
endif()

# CTest's default per-test timeout is 1500 s. These tests measured 580-1480 s on a 4-core CI runner running 8 tests wide (GCC):
# z80_owner_group_differential_test finished 21 s before the default limit, so give the long compile-bound tests real headroom.
set_property(TEST ${_z80_group_slices} sms_native_build_test sms_native_build_policy_test sms_owner_group_equivalence_test
  sms_owner_group_equivalence_vdp_test sms_owner_group_equivalence_render_test PROPERTY TIMEOUT 3600)

# SEG-028-T005 (ADR 0077, ADR 0049, ADR 0076): the consumer-route ADR 0049 alias preparation of `segarecomp build`. The library
# (stop record, derivation, merge, bounded loop with every termination), its parity with tools/genesis_startup_bridge.py on synthetic
# inputs, and the real build route on project-authored ROMs (one alias; a computed, non-verbatim RAM routine stays fail-closed).
add_executable(genesis_m68k_copy_alias_test genesis_m68k_copy_alias_test.cpp)
target_link_libraries(genesis_m68k_copy_alias_test PRIVATE segarecomp::machine_genesis_copy_alias)
segarecomp_enable_warnings(genesis_m68k_copy_alias_test)
add_test(NAME genesis_m68k_copy_alias_test COMMAND genesis_m68k_copy_alias_test)
add_test(NAME genesis_m68k_copy_alias_parity_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_m68k_copy_alias_parity_test.py $<TARGET_FILE:genesis_m68k_copy_alias_test> ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_m68k_copy_alias_test genesis_m68k_copy_alias_parity_test APPEND PROPERTY LABELS full fast)
add_test(NAME genesis_m68k_alias_build_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/genesis_m68k_alias_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST genesis_m68k_alias_build_test APPEND PROPERTY LABELS full)
set_property(TEST genesis_m68k_alias_build_test PROPERTY TIMEOUT 1800)
set_property(TEST genesis_m68k_alias_build_test genesis_m68k_copy_alias_parity_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-058: SDL-free logic of the shared viewer foundation (settings, bindings, layout/CRT math, menu model).
add_executable(sv_viewer_core_test sv_viewer_core_test.cpp)
target_link_libraries(sv_viewer_core_test PRIVATE segarecomp::viewer_core)
segarecomp_enable_warnings(sv_viewer_core_test)
add_test(NAME sv_viewer_core_test COMMAND sv_viewer_core_test)
set_property(TEST sv_viewer_core_test APPEND PROPERTY LABELS full fast)

add_test(NAME viewer_foundation_layout_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/viewer_foundation_layout_test.py)
set_property(TEST viewer_foundation_layout_test APPEND PROPERTY LABELS full fast)
set_property(TEST viewer_foundation_layout_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-122-T001 (ADR 0266): the portable patch package (manifest, ZIP bounds, strict BPS, atomic failure) through the product CLI seam, cross-checked against the
# independent Python reference in tools/segapatch.py.
add_test(NAME segapatch_package_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segapatch_package_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/tools/segapatch.py)
set_property(TEST segapatch_package_test APPEND PROPERTY LABELS full fast)
set_property(TEST segapatch_package_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-124 (ADR 0267): schema 2 (native-only / combined) through the same CLI seam, synthetic fixture image and capability.
add_test(NAME segapatch_native_package_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segapatch_native_package_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/tools/segapatch.py ${PROJECT_SOURCE_DIR}/docs/product/sdk-sample/provider.c)
set_property(TEST segapatch_native_package_test APPEND PROPERTY LABELS full fast)
set_property(TEST segapatch_native_package_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-144-T006: the schema 1/2 -> 3 migration guide runs as written on synthetic images (its own manifest blocks).
add_test(NAME mod_migration_guide_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_migration_guide_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_migration_guide_test APPEND PROPERTY LABELS full fast)
set_property(TEST mod_migration_guide_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-152-T012 (ADR 0322): the ABI 2 SDK sample (the migration guide's worked example, docs/product/sdk-sample/abi2) compiles as strict C11 on every host (`mod build`: compile check and entry-symbol link probe).
add_test(NAME sdk_sample_abi2_build_test COMMAND $<TARGET_FILE:segarecomp> mod build ${PROJECT_SOURCE_DIR}/docs/product/sdk-sample/abi2 --out ${CMAKE_CURRENT_BINARY_DIR}/sdk_sample_abi2.segapatch
  --cc ${CMAKE_C_COMPILER} --sdk-dir ${PROJECT_SOURCE_DIR}/platforms)
set_property(TEST sdk_sample_abi2_build_test APPEND PROPERTY LABELS full fast)
set_property(TEST sdk_sample_abi2_build_test PROPERTY TIMEOUT 300)
# SEG-135 (ADR 0288, delivery F02): the modding platform host side through the product CLI (`segarecomp mod ...`), cross-checked by independent Python builders. Synthetic data only.
add_test(NAME mod_package_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_package_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/tools/segapatch.py)
add_test(NAME mod_project_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_project_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER})
add_test(NAME mod_sources_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sources_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER}
  ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mod_sdk ${PROJECT_SOURCE_DIR}/docs/product/sdk-sample/provider.c)
# SEG-152-T003 (ADR 0320 decision 10): abi.minor, the header minor guard and the required-only frame.vdp rule (name of the decision table: segapatch_abi_minor_tests).
add_test(NAME segapatch_abi_minor_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segapatch_abi_minor_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST segapatch_abi_minor_tests APPEND PROPERTY LABELS full fast)
set_property(TEST segapatch_abi_minor_tests APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
add_test(NAME mod_audio_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_audio_test.py $<TARGET_FILE:segarecomp>)
add_test(NAME mod_workflow_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_workflow_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER})
add_test(NAME mod_hooks_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_hooks_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER})
# SEG-138-T012 (ADR 0308): statically resolved function hooks in BUILT headless (and, with the SDL3 viewer, played) Genesis programs: no-op equivalence, replace/decline, in-flight save/restore, every E_HOOK_* class from the CLI build.
add_test(NAME mod_hooks_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_hooks_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
set_property(TEST mod_hooks_build_test APPEND PROPERTY LABELS full)   # several generated-native builds: CI full tier and --focus, not the local fast preset
set_property(TEST mod_hooks_build_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST mod_hooks_build_test PROPERTY TIMEOUT 1500)
add_test(NAME mod_edits_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_edits_test.py $<TARGET_FILE:segarecomp>)
# SEG-136-T003..T006 (ADR 0292/0293, delivery F05): bounded guest assembly/injection, collisions, header repair, deterministic BPS; the injected routine is then run through the generated-native path.
add_test(NAME mod_guest_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_guest_test.py $<TARGET_FILE:segarecomp>)
add_test(NAME mod_guest_exec_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_guest_exec_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-147-T001/T002/T007 (ADR 0324, delivery F17): Master System target identity, typed edits/BPS/header repair, bank-aware Z80 injection with the CPU owner's static admission, the injected routine
# and the asset-replacement example through the unchanged generated-native producer. Synthetic images only.
add_test(NAME mod_sms_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_test.py $<TARGET_FILE:segarecomp>)
set_property(TEST mod_sms_test APPEND PROPERTY LABELS full fast)
add_test(NAME mod_sms_native_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_native_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME mod_sms_assets_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_assets_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_sms_native_test mod_sms_assets_test APPEND PROPERTY LABELS full)   # generated-native builds: CI full tier and --focus
set_property(TEST mod_sms_native_test mod_sms_assets_test PROPERTY TIMEOUT 900)
set_property(TEST mod_sms_test mod_sms_native_test mod_sms_assets_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-147-T004/T005/T006/T011 (ADR 0325): the synthetic Master System gameplay mod end to end: developer workflow, built Vanilla/Luau/C11 programs, parity, presentation-only, state, faults and refusals.
add_test(NAME mod_sms_lifecycle_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_lifecycle_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_sms_lifecycle_test APPEND PROPERTY LABELS full)
set_property(TEST mod_sms_lifecycle_test PROPERTY TIMEOUT 1500)
set_property(TEST mod_sms_lifecycle_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-147-T013 (ADR 0357): z80.rom reads of declared effective-image ranges by a native provider, on the fabricated cartridge.
add_test(NAME mod_sms_rom_read_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_rom_read_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_sms_rom_read_test APPEND PROPERTY LABELS full)
set_property(TEST mod_sms_rom_read_test PROPERTY TIMEOUT 1500)
set_property(TEST mod_sms_rom_read_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-145-T004: original-hardware PSG sound mods of the synthetic cartridge: typed data edits and an admitted driver patch, compared by the PCM artifact.
add_test(NAME mod_sms_sound_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sms_sound_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_sms_sound_test APPEND PROPERTY LABELS full)
set_property(TEST mod_sms_sound_test PROPERTY TIMEOUT 1500)
set_property(TEST mod_sms_sound_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-141 (ADR 0326, delivery F19): ordered mod sets: relations, verified guest-edit composition, persisted definitions and composite identities, through the CLI and directly on the engine. Synthetic only.
add_test(NAME mod_set_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_set_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR}/tools/segapatch.py)
set_property(TEST mod_set_test APPEND PROPERTY LABELS full fast)
set_property(TEST mod_set_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST mod_set_test PROPERTY TIMEOUT 600)
add_executable(mod_set_engine_test mod_set_engine_test.cpp)
target_link_libraries(mod_set_engine_test PRIVATE segarecomp::media)
segarecomp_enable_warnings(mod_set_engine_test)
add_test(NAME mod_set_engine_test COMMAND mod_set_engine_test)
set_property(TEST mod_set_engine_test APPEND PROPERTY LABELS full fast)
# SEG-148-T003 (ADR 0328): the Sega CD code-eligibility rules over hand-written build evidence.
# SEG-148-T005..T007 (ADR 0329): the Sega CD mod scheduler and the MODSTATE section on a synthetic machine (the real scheduler loop, onsets and save-state codec).
add_executable(sega_cd_mod_scheduler_tests sega_cd_mod_scheduler_test.cpp ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer/scd_snapshot.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_include_directories(sega_cd_mod_scheduler_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer)
target_link_libraries(sega_cd_mod_scheduler_tests PRIVATE segarecomp::runtime_sega_cd_mod segarecomp::viewer_core)
target_compile_features(sega_cd_mod_scheduler_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(sega_cd_mod_scheduler_tests)
add_test(NAME sega_cd_mod_scheduler_tests COMMAND sega_cd_mod_scheduler_tests)
set_tests_properties(sega_cd_mod_scheduler_tests PROPERTIES TIMEOUT 300)
set_property(TEST sega_cd_mod_scheduler_tests APPEND PROPERTY LABELS full fast)
# SEG-148-T015: the ONE Genesis VDP presentation adapter (platforms/genesis/viewer/mod_render_adapter.hpp) through the Sega CD mod host and the real Sega CD presentation seam, and the same frame through the
# Genesis scheduled-mod host (mod_capture.cpp as a played native program compiles it): independently computed side-column, sprite and HUD pixels, Genesis/Sega CD parity, the ordinary route, capability
# refusals, a minor-6 provider and the unchanged native frame. The synthetic provider is compiled once per platform from one source.
foreach(_ws_platform gen scd)
  add_library(widescreen_artist_${_ws_platform} OBJECT fixtures/mod_sdk/widescreen_artist_${_ws_platform}.c)
  set_target_properties(widescreen_artist_${_ws_platform} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
  target_include_directories(widescreen_artist_${_ws_platform} PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk ${PROJECT_SOURCE_DIR}/platforms/sega-cd/sdk)
  if(NOT MSVC)
    target_compile_options(widescreen_artist_${_ws_platform} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endforeach()
target_compile_definitions(widescreen_artist_gen PRIVATE SEGA_MOD_TARGET_PLATFORM=1 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=7U)
target_compile_definitions(widescreen_artist_scd PRIVATE SEGA_MOD_TARGET_PLATFORM=3 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=7U WS_ENTRY=widescreen_scd_provider)
add_library(scd_minor6_provider OBJECT fixtures/mod_sdk/scd_minor6_provider.c)
set_target_properties(scd_minor6_provider PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(scd_minor6_provider PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk ${PROJECT_SOURCE_DIR}/platforms/sega-cd/sdk)
target_compile_definitions(scd_minor6_provider PRIVATE SEGA_MOD_TARGET_PLATFORM=3 SEGA_MOD_TARGET_ABI_MAJOR=2U SEGA_MOD_TARGET_ABI_MINOR=6U)
if(NOT MSVC)
  target_compile_options(scd_minor6_provider PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(mod_render_parity_tests mod_render_parity_test.cpp fixtures/mod_sdk/widescreen_artist_artifact.c
  ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer/mod_capture.cpp ${PROJECT_SOURCE_DIR}/platforms/sega-cd/mod/scd_mod_render.cpp
  $<TARGET_OBJECTS:widescreen_artist_gen> $<TARGET_OBJECTS:widescreen_artist_scd> $<TARGET_OBJECTS:scd_minor6_provider>
  ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer/scd_snapshot.c)
target_include_directories(mod_render_parity_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/genesis/viewer ${PROJECT_SOURCE_DIR}/libs/viewer/include ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer
  ${PROJECT_SOURCE_DIR}/platforms/sega-cd/mod)
target_link_libraries(mod_render_parity_tests PRIVATE segarecomp::luau_host segarecomp::runtime_genesis_mod segarecomp::runtime_sega_cd_mod segarecomp::runtime_genesis_vsprite segarecomp::viewer_core
  segarecomp::runtime_genesis)
target_compile_features(mod_render_parity_tests PRIVATE cxx_std_20)
foreach(_ws_case sega_cd ordinary capability minor6 vanilla journal bound word_ram sub_ram sub_write suppress approximate columns)
  add_test(NAME mod_render_parity_${_ws_case}_tests COMMAND mod_render_parity_tests ${_ws_case})
  set_tests_properties(mod_render_parity_${_ws_case}_tests PROPERTIES TIMEOUT 300)
  set_property(TEST mod_render_parity_${_ws_case}_tests APPEND PROPERTY LABELS full fast)
endforeach()
# SEG-148-T015: the same presentation end to end: a native package built by `mod disc-build` against the `mod_widescreen` fixture disc, run headlessly with --mod-margin / --mod-present-dir; the wide
# surface's side columns, sprite and HUD against values computed from the fixture's VDP state, the per-frame extension result, the guest unchanged, the options fail closed.
add_test(NAME mod_scd_widescreen_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_scd_widescreen_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_tests_properties(mod_scd_widescreen_test PROPERTIES TIMEOUT 1500 PROCESSORS 2)
set_property(TEST mod_scd_widescreen_test APPEND PROPERTY LABELS full fast)
set_property(TEST mod_scd_widescreen_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-148-T012 (ADR 0329): independent slices of the synthetic Sega CD mod
# acceptance test. Each slice creates its own disc, builds real programs and
# participates in both the normal matrix and the three-repeat determinism gate.
add_test(NAME mod_scd_gameplay_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_scd_gameplay_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} gameplay)
foreach(_part workflow faults)
  add_test(NAME mod_scd_gameplay_${_part}_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_scd_gameplay_test.py
    $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_part})
endforeach()
# SEG-154 (ADR 0373): the same mods on the native firmware - the declaration, a disc edit with Luau and with C11, checkpoints, `disc-diff-run` and `mod test`; no BIOS file exists in it.
add_test(NAME mod_scd_native_firmware_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_scd_native_firmware_test.py
  $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set(_scd_mod_tests mod_scd_gameplay_test mod_scd_gameplay_workflow_test mod_scd_gameplay_faults_test mod_scd_native_firmware_test)
set_tests_properties(${_scd_mod_tests} PROPERTIES TIMEOUT 1500 PROCESSORS 2)
set_property(TEST ${_scd_mod_tests} APPEND PROPERTY LABELS full fast)
set_property(TEST ${_scd_mod_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# ADR 0329: `sega-cd build` never creates, truncates or removes anything when an input is one of its outputs (paths, equivalent spellings and links).
add_test(NAME sega_cd_build_inputs_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_build_inputs_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_build_inputs_test PROPERTY TIMEOUT 900)
set_property(TEST sega_cd_build_inputs_test APPEND PROPERTY LABELS full fast)
set_property(TEST sega_cd_build_inputs_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
# SEG-148-T007/T012 (ADR 0329): the same modded program in the real SDL3 viewer (save slots, load in a fresh process, the rewind ring, a mod without state.mod). The SDL3 CI job on Linux runs it and
# fails when it skips.
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  add_test(NAME mod_scd_viewer_sdl_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_scd_viewer_sdl_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST mod_scd_viewer_sdl_test PROPERTY TIMEOUT 1500)
  set_property(TEST mod_scd_viewer_sdl_test APPEND PROPERTY LABELS full fast)
  set_property(TEST mod_scd_viewer_sdl_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
endif()
add_executable(mod_disc_eligibility_test mod_disc_eligibility_test.cpp)
target_link_libraries(mod_disc_eligibility_test PRIVATE segarecomp::media)
segarecomp_enable_warnings(mod_disc_eligibility_test)
add_test(NAME mod_disc_eligibility_test COMMAND mod_disc_eligibility_test)
set_property(TEST mod_disc_eligibility_test APPEND PROPERTY LABELS full fast)
add_executable(mod_hooks_resolve_test mod_hooks_resolve_test.cpp)
target_link_libraries(mod_hooks_resolve_test PRIVATE segarecomp::media)
segarecomp_enable_warnings(mod_hooks_resolve_test)
add_test(NAME mod_hooks_resolve_test COMMAND mod_hooks_resolve_test)
set_property(TEST mod_hooks_resolve_test APPEND PROPERTY LABELS full fast)
add_executable(patch_bps_writer_test patch_bps_writer_test.cpp)
target_link_libraries(patch_bps_writer_test PRIVATE segarecomp::media)
segarecomp_enable_warnings(patch_bps_writer_test)
add_test(NAME patch_bps_writer_test COMMAND patch_bps_writer_test)
set_property(TEST patch_bps_writer_test APPEND PROPERTY LABELS full fast)
# SEG-136-T007 / SEG-138-T009 (ADR 0300, delivery F11): bounded `mod diff-run` / `mod test` and the synthetic gameplay example end to end (scheduled Luau mod in a built, headless generated-native program). Fabricated ROM only.
add_test(NAME mod_diff_run_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_diff_run_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# SEG-141-T003/T006 (ADR 0327): built mod sets (Luau + native + typed edit, input chain, shared hooks, combined state, fault isolation, refusal classes); the played section needs the SDL3 prefix.
add_test(NAME mod_set_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_set_build_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
set_property(TEST mod_set_build_test APPEND PROPERTY LABELS full)   # many generated-native builds: CI full tier and --focus, not the local fast preset
set_property(TEST mod_set_build_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST mod_set_build_test PROPERTY TIMEOUT 1500)
# SEG-153-T085 (ADR 0355): data assets and rumble requests of a native provider, in built single-mod and set programs
add_test(NAME mod_native_asset_rumble_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_native_asset_rumble_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_native_asset_rumble_test APPEND PROPERTY LABELS full)   # generated-native builds: CI full tier and --focus, not the local fast preset
set_property(TEST mod_native_asset_rumble_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST mod_native_asset_rumble_test PROPERTY TIMEOUT 1500)
set_property(TEST mod_native_asset_rumble_test PROPERTY SKIP_RETURN_CODE 77)
# SEG-141-T007 (ADR 0327): built Master System mod sets on the shared engine and set dispatcher; the played section needs SDL3.
add_test(NAME mod_set_sms_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_set_sms_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
set_property(TEST mod_set_sms_test APPEND PROPERTY LABELS full)
set_property(TEST mod_set_sms_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
set_property(TEST mod_set_sms_test PROPERTY TIMEOUT 1500)
add_test(NAME mod_gameplay_example_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_gameplay_example_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST mod_diff_run_test mod_gameplay_example_test PROPERTY TIMEOUT 900)
foreach(_mod_test mod_package_test mod_project_test mod_sources_test mod_audio_test mod_workflow_test mod_edits_test mod_hooks_test mod_guest_test mod_guest_exec_test mod_diff_run_test mod_gameplay_example_test)
  set_property(TEST ${_mod_test} APPEND PROPERTY LABELS full fast)
  set_property(TEST ${_mod_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()
# SEG-145-T008 (ADR 0323): the scheduler's audio services (declared mappings only) and, through built programs, the Luau / C11 audio API; SEG-145-T003: the original-hardware sound-mod workflow and its gate.
add_executable(genesis_mod_audio_tests genesis_mod_audio_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_link_libraries(genesis_mod_audio_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_audio_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_audio_tests)
add_test(NAME genesis_mod_audio_tests COMMAND genesis_mod_audio_tests)
set_tests_properties(genesis_mod_audio_tests PROPERTIES TIMEOUT 300)
# SEG-153-T085 (ADR 0355): the ABI minor 7 data-asset and rumble services of the Genesis scheduler
add_executable(genesis_mod_asset_rumble_tests genesis_mod_asset_rumble_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_link_libraries(genesis_mod_asset_rumble_tests PRIVATE segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_asset_rumble_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_asset_rumble_tests)
add_test(NAME genesis_mod_asset_rumble_tests COMMAND genesis_mod_asset_rumble_tests)
set_tests_properties(genesis_mod_asset_rumble_tests PROPERTIES TIMEOUT 300)
add_executable(sound_gate_test sound_gate_test.cpp ${PROJECT_SOURCE_DIR}/apps/segarecomp/sound_gate.cpp)
target_include_directories(sound_gate_test PRIVATE ${PROJECT_SOURCE_DIR}/apps/segarecomp ${PROJECT_SOURCE_DIR}/libs/media/src)
target_link_libraries(sound_gate_test PRIVATE segarecomp::media)
target_compile_features(sound_gate_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(sound_gate_test)
add_test(NAME sound_gate_test COMMAND sound_gate_test)
set_property(TEST sound_gate_test APPEND PROPERTY LABELS full fast)
add_test(NAME mod_audio_api_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_audio_api_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
add_test(NAME mod_sound_workflow_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_sound_workflow_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
# Optional audio capability negotiation (Luau and C11): headless always, the played programs too when SDL3 is configured.
add_test(NAME mod_audio_optional_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_audio_optional_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_scd_sdl_prefix})
set_property(TEST mod_audio_api_test mod_sound_workflow_test mod_audio_optional_test PROPERTY TIMEOUT 1500)
foreach(_mod_test mod_audio_api_test mod_sound_workflow_test mod_audio_optional_test)
  set_property(TEST ${_mod_test} APPEND PROPERTY LABELS full)   # several generated-native builds: CI full tier and --focus, not the local fast preset
  set_property(TEST ${_mod_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()
# SEG-137-T001..T003 (ADR 0294, delivery F06): the pinned Luau build (codegen absent), the restricted per-mod VM and the trusted bytecode compile step. Synthetic scripts only.
add_executable(luau_host_test luau_host_test.cpp)
target_link_libraries(luau_host_test PRIVATE segarecomp::luau_host segarecomp::luau)
segarecomp_enable_warnings(luau_host_test)
add_test(NAME luau_host_test COMMAND luau_host_test)
# SEG-138-T001/T002 (ADR 0297): the Luau binding of the mod phase scheduler, checked against a native ABI 2 provider under the same scheduler.
add_executable(luau_phase_scheduler_test luau_phase_scheduler_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_link_libraries(luau_phase_scheduler_test PRIVATE segarecomp::luau_host segarecomp::luau segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
segarecomp_enable_warnings(luau_phase_scheduler_test)
add_test(NAME luau_phase_scheduler_test COMMAND luau_phase_scheduler_test)
# SEG-138-T007 (ADR 0299): replay, input determinism, sandbox failure and incompatible-state regression suite (native and Luau twins of one mod). Bounded: <= 48 frames per run, no ROM.
add_executable(genesis_mod_replay_tests genesis_mod_replay_test.cpp ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_link_libraries(genesis_mod_replay_tests PRIVATE segarecomp::luau_host segarecomp::luau segarecomp::runtime_genesis_mod segarecomp::runtime_genesis)
target_compile_features(genesis_mod_replay_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(genesis_mod_replay_tests)
add_test(NAME genesis_mod_replay_tests COMMAND genesis_mod_replay_tests)
set_tests_properties(genesis_mod_replay_tests PROPERTIES TIMEOUT 300)
# SEG-146-T004 (ADR 0299): the portable Luau and native conformance suite, one table-driven suite over every registered platform adapter (a new platform adds a row, not a suite).
# SEG-147-T004..T006 (ADR 0325): the Master System mod scheduler, its state/rewind seam and render transactionality over the real machine with a scripted CPU; and the built-program end-to-end workflow.
add_executable(sms_mod_scheduler_tests sms_mod_scheduler_test.cpp mod_platform_conformance_sms_cpu.c)
target_link_libraries(sms_mod_scheduler_tests PRIVATE segarecomp::runtime_master_system_mod segarecomp::viewer_master_system segarecomp::media)
target_compile_features(sms_mod_scheduler_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(sms_mod_scheduler_tests)
add_test(NAME sms_mod_scheduler_tests COMMAND sms_mod_scheduler_tests)
set_tests_properties(sms_mod_scheduler_tests PROPERTIES TIMEOUT 300)
set_property(TEST sms_mod_scheduler_tests APPEND PROPERTY LABELS full fast)
# SEG-147-T013 (ADR 0356): synthetic acceptance of Master System authored widescreen (journal, scheduler, the shipped example provider and the one composer against an independent reference model).
add_executable(sms_widescreen_tests sms_widescreen_test.cpp mod_platform_conformance_sms_cpu.c ${PROJECT_SOURCE_DIR}/platforms/master-system/sdk/examples/widescreen-native/src/main.c)
target_include_directories(sms_widescreen_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/master-system/sdk/examples/widescreen-native)
# the example compiled unchanged, its entry renamed as the build renames set members
set_source_files_properties(${PROJECT_SOURCE_DIR}/platforms/master-system/sdk/examples/widescreen-native/src/main.c PROPERTIES COMPILE_DEFINITIONS "segarecomp_mod_provider=widescreen_example_provider;SEGA_MOD_TARGET_ABI_MINOR=7U")
target_link_libraries(sms_widescreen_tests PRIVATE segarecomp::runtime_master_system_mod segarecomp::viewer_master_system segarecomp::media)
target_compile_features(sms_widescreen_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(sms_widescreen_tests)
add_test(NAME sms_widescreen_tests COMMAND sms_widescreen_tests)
set_tests_properties(sms_widescreen_tests PROPERTIES TIMEOUT 300)
set_property(TEST sms_widescreen_tests APPEND PROPERTY LABELS full fast)

# SEG-145-T013 / T012 (ADR 0331): the audio API on the Master System and Sega CD in real generated-native programs of synthetic fixtures (deterministic PCM, Luau == C11, replay and states, fail-closed
# refusals). Generated-native builds: CI full tier and --focus.
foreach(_platform genesis master-system sega-cd)
  string(REPLACE "-" "_" _suffix ${_platform})
  add_test(NAME mod_audio_platforms_${_suffix}_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_audio_platforms_test.py $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR}/platforms
    ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_platform})
  set_property(TEST mod_audio_platforms_${_suffix}_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_audio_platforms_${_suffix}_test PROPERTY TIMEOUT 1500)
  set_property(TEST mod_audio_platforms_${_suffix}_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()

add_executable(mod_platform_conformance_tests mod_platform_conformance_test.cpp mod_platform_conformance_sms_cpu.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c
  ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer/scd_snapshot.c)
target_include_directories(mod_platform_conformance_tests PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/viewer)
target_link_libraries(mod_platform_conformance_tests PRIVATE segarecomp::runtime_sega_cd_mod segarecomp::viewer_core)
target_link_libraries(mod_platform_conformance_tests PRIVATE segarecomp::luau_host segarecomp::luau segarecomp::media segarecomp::runtime_genesis_mod segarecomp::runtime_genesis
  segarecomp::runtime_master_system_mod segarecomp::viewer_master_system)
target_compile_features(mod_platform_conformance_tests PRIVATE cxx_std_20)
segarecomp_enable_warnings(mod_platform_conformance_tests)
add_test(NAME mod_platform_conformance_tests COMMAND mod_platform_conformance_tests)
set_tests_properties(mod_platform_conformance_tests PROPERTIES TIMEOUT 300)
# SEG-137-T004..T006 (ADR 0295, delivery F07): the capability-gated host API, its static check, the overlay raster, the state seam, the fixture session and the adversarial corpus.
add_executable(luau_api_test luau_api_test.cpp)
target_link_libraries(luau_api_test PRIVATE segarecomp::luau_host segarecomp::luau)
segarecomp_enable_warnings(luau_api_test)
add_test(NAME luau_api_test COMMAND luau_api_test)
# SEG-144-T003: the independent adversarial suite, one rule table over docs/architecture/luau-trust-policy.md.
add_executable(luau_adversarial_test luau_adversarial_test.cpp)
target_link_libraries(luau_adversarial_test PRIVATE segarecomp::luau_host segarecomp::luau)
segarecomp_enable_warnings(luau_adversarial_test)
add_test(NAME luau_adversarial_test COMMAND luau_adversarial_test ${PROJECT_SOURCE_DIR})
add_test(NAME luau_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/luau_build_test.py ${PROJECT_SOURCE_DIR} $<TARGET_FILE:segarecomp_luau> $<TARGET_FILE:luau_host_test> $<TARGET_FILE:segarecomp> $<TARGET_FILE:segarecomp-luau-compile>)
add_test(NAME luau_host_golden_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/luau_host_golden_test.py)
add_test(NAME mod_luau_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_luau_test.py $<TARGET_FILE:segarecomp>)
add_test(NAME mod_luau_api_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mod_luau_api_test.py $<TARGET_FILE:segarecomp>)
foreach(_luau_test luau_phase_scheduler_test genesis_mod_scheduler_tests genesis_mod_set_tests genesis_mod_exact_frame_tests genesis_mod_vdp_helper_tests genesis_mod_exact_frame_cost genesis_mod_exact_adapter_tests genesis_mod_bitmap_tests genesis_mod_refusal_tests genesis_mod_refusal_epoch_tests genesis_mod_capability_isolation_tests genesis_mod_scenery_rows_tests genesis_mod_scenery_rows_epoch_tests genesis_mod_scenery_rows_capability_tests genesis_mod_scenery_rows_phase_tests genesis_mod_scenery_rows_phase_ungranted_tests genesis_mod_scenery_origin_tests genesis_mod_scenery_origin_epoch_tests genesis_mod_scenery_origin_capability_tests genesis_mod_scenery_origin_phase_tests genesis_mod_scenery_origin_phase_ungranted_tests genesis_mod_state_tests genesis_mod_replay_tests genesis_mod_audio_tests genesis_mod_asset_rumble_tests mod_platform_conformance_tests luau_host_test luau_api_test luau_adversarial_test luau_build_test luau_host_golden_test mod_luau_test mod_luau_api_test)
  set_property(TEST ${_luau_test} APPEND PROPERTY LABELS full fast)
  set_property(TEST ${_luau_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endforeach()
add_test(NAME segarecomp_native_build_args_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segarecomp_native_build_args_test.py $<TARGET_FILE:segarecomp>)
set_property(TEST segarecomp_native_build_args_test APPEND PROPERTY LABELS full fast)
set_property(TEST segarecomp_native_build_args_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

# SEG-152-T012 (ADR 0322): CI runs and lists the ABI 2 parity suites ahead of the ABI 1 compatibility suites (docs/architecture/native-sdk-abi-2.md section 6). Both label sets stay mandatory: these labels
# select order only; the tier and shard labels still decide what runs. `if(TEST)` skips suites that this configuration does not register (SDL3, host).
foreach(_t sdk_sample_abi2_build_test abi_parity_scenery_tests abi_parity_gate_tests mod_parity_gate_abi2_test mod_exact_frame_abi2_test mod_bitmap_abi2_test mod_view_abi2_test mod_view_transitions_abi2_test
    genesis_mod_exact_frame_tests genesis_mod_vdp_helper_tests genesis_mod_bitmap_tests genesis_mod_refusal_tests genesis_mod_refusal_epoch_tests genesis_mod_capability_isolation_tests
    genesis_mod_scenery_rows_tests genesis_mod_scenery_rows_epoch_tests genesis_mod_scenery_rows_capability_tests genesis_mod_scenery_rows_phase_tests genesis_mod_scenery_rows_phase_ungranted_tests
    genesis_mod_scenery_origin_tests genesis_mod_scenery_origin_epoch_tests genesis_mod_scenery_origin_capability_tests genesis_mod_scenery_origin_phase_tests genesis_mod_scenery_origin_phase_ungranted_tests)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY LABELS abi2-parity)
  endif()
endforeach()
foreach(_t segapatch_native_package_test genesis_patch_provider_build_test genesis_native_compat_tests genesis_native_compat_viewer_sdl_test)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY LABELS abi1-compat)
  endif()
endforeach()

# SEG-144-T002: the bounded deterministic run of every untrusted-input fuzz target over its synthetic seeds (tests/fuzz).
add_subdirectory(fuzz)
add_test(NAME fuzz_smoke_test COMMAND segarecomp_fuzz ${PROJECT_SOURCE_DIR} smoke --iterations 300 --seed 1)
set_property(TEST fuzz_smoke_test PROPERTY TIMEOUT 600)
set_property(TEST fuzz_smoke_test APPEND PROPERTY LABELS full fast)
add_test(NAME input_limits_test COMMAND input_limits_test)
set_property(TEST input_limits_test APPEND PROPERTY LABELS full fast)

# SEG-144-T004 (docs/testing/mod-determinism.md): the permanent guest determinism / replay / save-state / rewind regression suite is the CTest label `mod-determinism`. It is a selection of suites that
# run anyway in the tiers; CI also runs the label three times in a row. A name listed here that is not a test is a configure error.
set_property(TEST genesis_mod_state_tests genesis_mod_replay_tests genesis_mod_set_tests luau_phase_scheduler_test sms_mod_scheduler_tests sms_widescreen_tests sega_cd_mod_scheduler_tests mod_set_engine_test
  mod_gameplay_example_test mod_set_build_test mod_set_sms_test mod_sms_lifecycle_test ${_scd_mod_tests} genesis_rewind_test sega_cd_snapshot_test
  APPEND PROPERTY LABELS mod-determinism)
if(TEST mod_vsprite_state_test)   # registered only in the SDL3 configuration
  set_property(TEST mod_vsprite_state_test APPEND PROPERTY LABELS mod-determinism)
endif()

# SEG-154-T001 (ADR 0365): the Sega CD firmware ABI inventory and the capability-report generator.
add_test(NAME sega_cd_firmware_report_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_firmware_report_test.py ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_firmware_report_test APPEND PROPERTY LABELS full fast)

# SEG-154 (ADR 0366): the native Sega CD firmware (host C in the runtime) - BIOS-free synthetic boot of both processors.
add_test(NAME sega_cd_native_firmware_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_firmware_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_firmware_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_firmware_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_cdbios_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_cdbios_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_cdbios_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_cdbios_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_bram_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_bram_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_bram_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_bram_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_snapshot_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_snapshot_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_snapshot_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_snapshot_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_services_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_services_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_services_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_services_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_cdda_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_cdda_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_cdda_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_cdda_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_file_first_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_file_first_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_file_first_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_file_first_test APPEND PROPERTY LABELS full fast)
# SEG-154-T009 (ADR 0371): the regional profiles and the 50 Hz machine, measured by a disc that runs on them.
add_test(NAME sega_cd_native_region_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_region_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_region_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_region_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_native_mainlib_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_native_mainlib_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_native_mainlib_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_native_mainlib_test APPEND PROPERTY LABELS full fast)

# SEG-154 slice 4 (ADR 0366 section 2.10): the backup RAM on-media format codec (public-format test vectors, ECC correction, image operations).
add_executable(sega_cd_bram_codec_test sega_cd_bram_codec_test.c)
set_target_properties(sega_cd_bram_codec_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(sega_cd_bram_codec_test PRIVATE segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(sega_cd_bram_codec_test)
add_test(NAME sega_cd_bram_codec_test COMMAND sega_cd_bram_codec_test)
set_property(TEST sega_cd_bram_codec_test APPEND PROPERTY LABELS full fast)

# ADR 0372: the external backup RAM cartridge.
add_test(NAME sega_cd_ram_cartridge_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_ram_cartridge_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_ram_cartridge_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_ram_cartridge_test APPEND PROPERTY LABELS full fast)
add_test(NAME sega_cd_ram_cartridge_snapshot_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sega_cd_ram_cartridge_snapshot_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST sega_cd_ram_cartridge_snapshot_test PROPERTY TIMEOUT 1800)
set_property(TEST sega_cd_ram_cartridge_snapshot_test APPEND PROPERTY LABELS full fast)

add_executable(sh2_fixture sh2_fixture.cpp)
target_link_libraries(sh2_fixture PRIVATE segarecomp::codegen_c11_sh2 segarecomp::media)
segarecomp_enable_warnings(sh2_fixture)
add_test(NAME sh2_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/sh2_native_test.py $<TARGET_FILE:sh2_fixture> ${CMAKE_C_COMPILER})
set_property(TEST sh2_native_test APPEND PROPERTY LABELS full fast)

add_executable(chd_fixture chd_fixture.cpp)
target_link_libraries(chd_fixture PRIVATE segarecomp::media)
segarecomp_enable_warnings(chd_fixture)
add_test(NAME chd_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/chd_test.py $<TARGET_FILE:chd_fixture>)
set_property(TEST chd_test APPEND PROPERTY LABELS full fast)
add_test(NAME saturn_native_test COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/saturn_native_test.py $<TARGET_FILE:sh2_fixture> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} $<TARGET_FILE:saturn-aot> $<TARGET_FILE:saturn-sound-aot> $<TARGET_FILE:segarecomp>)
set_property(TEST saturn_native_test APPEND PROPERTY LABELS full fast)

add_test(NAME s32x_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/s32x_build_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER})
set_property(TEST s32x_build_test APPEND PROPERTY LABELS full fast)
set_property(TEST s32x_build_test PROPERTY TIMEOUT 900)
# ADR 0425: save states and rewind in the window program (skips without SDL3; the SDL3 job on Linux runs it).
add_test(NAME s32x_viewer_states_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/s32x_viewer_states_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
set_property(TEST s32x_viewer_states_test APPEND PROPERTY LABELS full)
set_tests_properties(s32x_viewer_states_test PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
if(_scd_sdl_prefix)
  set_property(TEST s32x_viewer_states_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_sdl_prefix}")
endif()

# The SH-4 translation against QEMU's answers (tools/sh4_oracle.py makes both).
add_executable(sh4_fixture sh4_fixture.cpp)
target_link_libraries(sh4_fixture PRIVATE segarecomp::codegen_c11_sh4)
segarecomp_enable_warnings(sh4_fixture)
add_custom_command(OUTPUT sh4_oracle_generated.c COMMAND sh4_fixture sh4_oracle_generated.c DEPENDS sh4_fixture)
add_executable(sh4_differential_test sh4_differential_test.c ${CMAKE_CURRENT_BINARY_DIR}/sh4_oracle_generated.c ${PROJECT_SOURCE_DIR}/platforms/dreamcast/cpu.c)
set_target_properties(sh4_differential_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(sh4_differential_test PRIVATE ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
if(NOT MSVC)
  target_compile_options(sh4_differential_test PRIVATE -ffp-contract=off)
endif()
if(NOT WIN32)
  target_link_libraries(sh4_differential_test PRIVATE m)
endif()
segarecomp_enable_warnings(sh4_differential_test)
add_test(NAME sh4_differential_test COMMAND sh4_differential_test)
set_property(TEST sh4_differential_test APPEND PROPERTY LABELS full fast)
# The same for the sound processor (tools/arm7_oracle.py).
add_executable(arm7_fixture arm7_fixture.cpp)
target_link_libraries(arm7_fixture PRIVATE segarecomp::codegen_c11_arm7)
segarecomp_enable_warnings(arm7_fixture)
add_custom_command(OUTPUT arm7_oracle_generated.c COMMAND arm7_fixture arm7_oracle_generated.c DEPENDS arm7_fixture)
add_executable(arm7_differential_test arm7_differential_test.c ${CMAKE_CURRENT_BINARY_DIR}/arm7_oracle_generated.c ${PROJECT_SOURCE_DIR}/platforms/dreamcast/arm7.c)
set_target_properties(arm7_differential_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(arm7_differential_test PRIVATE ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
segarecomp_enable_warnings(arm7_differential_test)
add_test(NAME arm7_differential_test COMMAND arm7_differential_test)
set_property(TEST arm7_differential_test APPEND PROPERTY LABELS full fast)
# An authored GD-ROM image and its map through `segarecomp dreamcast`, compiled and run on the machine.
add_test(NAME dreamcast_native_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dreamcast_native_test.py $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER})
set_property(TEST dreamcast_native_test APPEND PROPERTY LABELS full fast)

# CI sharding (see ci_shards.cmake, which also registers its guard test): must come after the LAST add_test and label assignment so
# every tier test is partitioned.
include(${CMAKE_CURRENT_SOURCE_DIR}/ci_shards.cmake)
