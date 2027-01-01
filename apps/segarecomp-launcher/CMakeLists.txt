# Consumer launcher (SDL3 + Dear ImGui). Opt-in: never linked by headless/library/test targets.
find_package(SDL3 REQUIRED CONFIG)

include(FetchContent)
FetchContent_Declare(imgui
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9b.tar.gz
  URL_HASH SHA256=21d8a0a565e85dce943e375db00812c2f3f0ab21f3f0f7964e364a63422d7f99
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(imgui)

# stb_image.h (public domain / MIT dual-license, single header): the only decoder needed for the
# launcher's own PNG pixel-art assets. Vendored (third_party/stb/README.md) so that configuring needs no download of it; not a general image-library dependency.
set(_stb_dir "${PROJECT_SOURCE_DIR}/third_party/stb")
file(SHA256 "${_stb_dir}/stb_image.h" _stb_hash)
if(NOT _stb_hash STREQUAL "594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3")
  message(FATAL_ERROR "third_party/stb/stb_image.h differs from the pinned upstream file (see third_party/stb/README.md)")
endif()

add_library(segarecomp_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
# SYSTEM: third-party code is not held to the project warning policy.
target_include_directories(segarecomp_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(segarecomp_imgui PUBLIC SDL3::SDL3)

# The launcher's non-UI core (layout, cache identity, `segarecomp build` orchestration, status reading) is a separate target so its
# policy/cache-identity contract is unit-testable without a window.
add_library(segarecomp_launcher_core STATIC launcher_core.cpp launcher_extras.cpp cartridge_recognition.cpp older_build.cpp file_picker.cpp process_tree.cpp json_lite.cpp library_catalog.cpp patch_library.cpp luau_variant.cpp storage.cpp launcher_settings.cpp sega_cd.cpp ram_cartridge.cpp data_location.cpp catalog_client.cpp launcher_news.cpp private_file.cpp saturn.cpp save_carry.cpp
  ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime/scd_native_bram.c)   # the runtime's own backup RAM codec: the launcher judges a save with it and has no second one
target_include_directories(segarecomp_launcher_core PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime)
target_include_directories(segarecomp_launcher_core PRIVATE ${PROJECT_SOURCE_DIR}/platforms)   # ADR 0432: dreamcast/disc.hpp
target_sources(segarecomp_launcher_core PRIVATE recomp_maps.cpp)  # ADR 0383: the per-game recompilation maps
target_include_directories(segarecomp_launcher_core PUBLIC .)
target_link_libraries(segarecomp_launcher_core PUBLIC SDL3::SDL3 segarecomp::media segarecomp::luau_host)
# SEG-148-T016 (ADR 0359): the BIOS-requirement check of a Sega CD mod is the product's own (boot_contract), not a launcher copy.
target_link_libraries(segarecomp_launcher_core PRIVATE segarecomp::machine_sega_cd)
# ADR 0414: the viewer's own names for a version's options file and for the list beside carried save states.
target_link_libraries(segarecomp_launcher_core PRIVATE segarecomp::viewer_core)
# SEG-147-T016: a Master System mod's Z80 guest code is admitted by the product's own rule (the one `segarecomp build` applies), not a launcher copy.
target_link_libraries(segarecomp_launcher_core PRIVATE segarecomp::machine_master_system)
# Linux only: the glibc the generated programs link against (release default 2.35 = the bundled SDL3's baseline; a developer who built SDL3 on a
# newer distribution overrides it so a locally staged package links).
set(SEGARECOMP_ZIG_GLIBC "2.35" CACHE STRING "Linux glibc version the generated programs target")
target_compile_definitions(segarecomp_launcher_core PUBLIC
  SEGARECOMP_LAUNCHER_VERSION="${SEGARECOMP_RELEASE_VERSION}"
  SEGARECOMP_ZIG_VERSION="${SEGARECOMP_ZIG_VERSION}"
  SEGARECOMP_ZIG_GLIBC="${SEGARECOMP_ZIG_GLIBC}")
segarecomp_enable_warnings(segarecomp_launcher_core)

# Image loading (the launcher's pixel-art assets and user-chosen covers) and the cover/Libretro naming helpers; no window needed.
add_library(segarecomp_launcher_ui_support STATIC pixel_assets.cpp covers.cpp cover_download.cpp rom_zip.cpp)
target_include_directories(segarecomp_launcher_ui_support SYSTEM PRIVATE ${_stb_dir})
target_include_directories(segarecomp_launcher_ui_support PUBLIC .)
target_link_libraries(segarecomp_launcher_ui_support PUBLIC SDL3::SDL3 segarecomp_launcher_core)
target_compile_features(segarecomp_launcher_ui_support PUBLIC cxx_std_20)
target_compile_definitions(segarecomp_launcher_ui_support PUBLIC
  SEGARECOMP_LAUNCHER_SOURCE_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
segarecomp_enable_warnings(segarecomp_launcher_ui_support)

add_executable(segarecomp-launcher WIN32 main.cpp app.cpp app_saturn.cpp app_sega_cd.cpp app_variants.cpp app_picker.cpp app_screens.cpp app_pages.cpp app_data_location.cpp app_details.cpp app_input.cpp app_art.cpp app_catalog.cpp app_mods.cpp app_news.cpp app_extras.cpp app_recovery.cpp ui_kit.cpp)
if(WIN32)
  # The executable's own icon (Explorer, taskbar, shortcuts): a resource script embedding packaging/windows/Segarecomp.ico, when a resource compiler exists.
  include(CheckLanguage)
  check_language(RC)
  if(CMAKE_RC_COMPILER)
    enable_language(RC)
    target_sources(segarecomp-launcher PRIVATE ${PROJECT_SOURCE_DIR}/packaging/windows/segarecomp.rc)
  endif()
endif()
target_include_directories(segarecomp-launcher SYSTEM PRIVATE ${_stb_dir})
target_link_libraries(segarecomp-launcher PRIVATE segarecomp_imgui segarecomp_launcher_core segarecomp_launcher_ui_support segarecomp::viewer_core segarecomp::viewer_input segarecomp::media)
set_target_properties(segarecomp-launcher PROPERTIES OUTPUT_NAME Segarecomp)
segarecomp_enable_warnings(segarecomp-launcher)

# The launcher finds SDL3 in the package (sdl3/lib) at run time.
if(APPLE)
  set_target_properties(segarecomp-launcher PROPERTIES BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/../Resources/sdl3/lib")
elseif(UNIX)
  set_target_properties(segarecomp-launcher PROPERTIES BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "$ORIGIN/sdl3/lib")
endif()

# SEG-047-T009 (ADR 0096): the AOT-policy cache identity and status reading (no window). Registered with CTest; the CI SDL3 job (macOS/Linux/Windows) builds and runs it with `ctest -R launcher_policy_test`. Never a POST_BUILD step (it must not gate packaging on runtime SDL3 DLL lookup).
add_executable(launcher_policy_test launcher_policy_test.cpp)
target_link_libraries(launcher_policy_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(launcher_policy_test)
# SEG-057-T002 (ADR 0119): product-CLI and generated-program doubles for the launcher's end-to-end restart tests (test-only, not installed).
add_executable(fake_segarecomp fake_segarecomp.cpp)
add_executable(fake_game fake_game.cpp)
target_compile_features(fake_segarecomp PRIVATE cxx_std_20)
target_compile_features(fake_game PRIVATE cxx_std_20)
segarecomp_enable_warnings(fake_segarecomp)
segarecomp_enable_warnings(fake_game)
if(BUILD_TESTING)
  # SEG-049: the real CLI provides the policy identity the launcher keys on (no launcher-side model knowledge); built as a dependency.
  add_dependencies(launcher_policy_test segarecomp)
  add_test(NAME launcher_policy_test COMMAND launcher_policy_test $<TARGET_FILE:segarecomp>)
  set_property(TEST launcher_policy_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-141-T001 (ADR 0326): the launcher library's persisted mod sets over the shared engine (no build, no window).
add_executable(launcher_mod_set_test launcher_mod_set_test.cpp)
target_link_libraries(launcher_mod_set_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_mod_set_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_mod_set_test)
if(BUILD_TESTING)
  add_test(NAME launcher_mod_set_test COMMAND launcher_mod_set_test ${CMAKE_CURRENT_BINARY_DIR}/launcher_mod_set_work)
  set_property(TEST launcher_mod_set_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-144-T007: the opt-in published-catalog smoke command (docs/product/release-readiness.md). A developer/operator tool: never installed, never run against the network by CTest or CI.
add_executable(launcher_catalog_smoke launcher_catalog_smoke.cpp)
target_link_libraries(launcher_catalog_smoke PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_catalog_smoke PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_catalog_smoke)

# SEG-153-T071: files the launcher opens are never inherited by a child process (Windows: an inherited handle blocked the rename of a
# verified catalog download while the Add game flow's cover download ran). The test starts a child of its own through SDL's process API.
add_executable(launcher_private_file_test launcher_private_file_test.cpp)
target_link_libraries(launcher_private_file_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_private_file_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_private_file_test)
if(BUILD_TESTING)
  add_test(NAME launcher_private_file_test COMMAND launcher_private_file_test)
  set_property(TEST launcher_private_file_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_private_file_test PROPERTY TIMEOUT 120)
endif()

# SEG-143-T003 (ADR 0332): the official catalog library: strict validation, exact-identity matching, quarantined HTTPS downloads (a local fixture server) and the unchanged approval flow.
add_executable(launcher_catalog_test launcher_catalog_test.cpp)
target_link_libraries(launcher_catalog_test PRIVATE segarecomp_launcher_core segarecomp_launcher_ui_support)
target_compile_features(launcher_catalog_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_catalog_test)
if(BUILD_TESTING)
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  add_dependencies(launcher_catalog_test segarecomp)
  add_test(NAME launcher_catalog_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_catalog_test.py
    $<TARGET_FILE:launcher_catalog_test> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR} $<TARGET_FILE:launcher_catalog_smoke>)
  add_dependencies(launcher_catalog_test launcher_catalog_smoke)
  set_property(TEST launcher_catalog_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_catalog_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_catalog_test PROPERTY TIMEOUT 900)
endif()

# SEG-057-T002 (ADR 0119): the Master System Optimized contract of the launcher: product-stated availability, cache separation, the typed
# unadmitted_pc restart decision and the end-to-end headless flow (build, run, one-shot Compatibility restart) against product/program doubles.
add_executable(launcher_sms_policy_test launcher_sms_policy_test.cpp)
target_link_libraries(launcher_sms_policy_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(launcher_sms_policy_test)
if(BUILD_TESTING)
  add_dependencies(launcher_sms_policy_test segarecomp fake_segarecomp fake_game segarecomp-launcher)
  add_test(NAME launcher_sms_policy_test COMMAND launcher_sms_policy_test $<TARGET_FILE:segarecomp>
    ${PROJECT_SOURCE_DIR}/platforms/master-system/runtime/sms_machine.h $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_sms_policy_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-069-T001: BuildJob cancellation (process-tree shutdown, attempt-local cleanup, publish race) against the product double.
add_executable(launcher_build_cancel_test launcher_build_cancel_test.cpp)
target_link_libraries(launcher_build_cancel_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_build_cancel_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_build_cancel_test)
if(BUILD_TESTING)
  add_dependencies(launcher_build_cancel_test fake_segarecomp fake_game)
  add_test(NAME launcher_build_cancel_test COMMAND launcher_build_cancel_test $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_build_cancel_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_build_cancel_test PROPERTY TIMEOUT 300)
endif()

if(BUILD_TESTING)
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  add_test(NAME launcher_build_cancel_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_build_cancel_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  add_dependencies(launcher_build_cancel_test segarecomp-launcher)
  set_property(TEST launcher_build_cancel_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_build_cancel_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_build_cancel_gui_test PROPERTY TIMEOUT 300)
endif()

# SEG-069-T002: Optimized is the default for new Genesis (gen2) and Master System games, with the product-stated SMS capability gate.
if(BUILD_TESTING)
  add_test(NAME launcher_default_mode_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_default_mode_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_default_mode_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_default_mode_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_default_mode_test PROPERTY TIMEOUT 600)
endif()

# SEG-146-T006: the launcher exposes the shared session recorder (--record / --replay / --allow-variant) for Genesis games.
if(BUILD_TESTING)
  add_test(NAME launcher_session_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_session_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_session_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_session_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_session_test PROPERTY TIMEOUT 600)
endif()

# ADR 0291: the Audio implementation row of Build provenance (native GEMS replacement / original AOT Z80 / degraded / not recorded / unknown).
if(BUILD_TESTING)
  add_test(NAME launcher_audio_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_audio_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_audio_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_audio_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_audio_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-117: the Widescreen Mode selector of Settings -> Appearance & Controls (shared viewer settings, relaunch, game-return reload).
if(BUILD_TESTING)
  add_test(NAME launcher_widescreen_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_widescreen_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_widescreen_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_widescreen_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_widescreen_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150-T007: Settings groups (General, Appearance & Controls, Storage & Data, Advanced): old-profile upgrade, keyboard/gamepad reach, effective paths.
if(BUILD_TESTING)
  add_test(NAME launcher_settings_groups_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_settings_groups_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_settings_groups_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_settings_groups_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_settings_groups_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150-T009 (ADR 0317): Settings > Storage & Data > Change data location drives the T008 core: plan, migration with phases and cancel, restart, previous-location cleanup,
# recovery notice, environment override, busy guard and a controller-only run. Synthetic profiles only (private bootstrap file and data root).
if(BUILD_TESTING)
  add_test(NAME launcher_data_location_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_data_location_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_data_location_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_data_location_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_data_location_gui_test PROPERTY TIMEOUT 900)
endif()

# SEG-069-T003: the one-time first-run question about build intermediates (real window, virtual gamepad).
if(BUILD_TESTING)
  add_test(NAME launcher_first_run_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_first_run_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_first_run_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_first_run_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_first_run_test PROPERTY TIMEOUT 600)
endif()

# SEG-150 corrective round B: toasts never cover a control, an unsaved import is reported truthfully, standing notices for an unwritable library / incomplete installation.
if(BUILD_TESTING)
  add_test(NAME launcher_notifications_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_notifications_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_notifications_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_notifications_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_notifications_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150 corrective round B: a Game page opened by keyboard starts on its primary action, the welcome's Add game is the first Tab stop, focus after failure / cancel / sheet.
if(BUILD_TESTING)
  add_test(NAME launcher_keyboard_focus_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_keyboard_focus_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_keyboard_focus_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_keyboard_focus_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_keyboard_focus_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150 corrective round B: no state label of a library card / row is cut by an ellipsis at the compact (720x520) and the roomier sizes.
if(BUILD_TESTING)
  add_test(NAME launcher_compact_layout_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_compact_layout_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_compact_layout_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_compact_layout_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_compact_layout_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150-T003: the Add game review, explicit Add & prepare / Add only, queued and running cancel, Prepare & play (real window, product and game doubles).
if(BUILD_TESTING)
  add_test(NAME launcher_import_review_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_import_review_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_import_review_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_import_review_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_import_review_gui_test PROPERTY TIMEOUT 600)
endif()

# ADR 0390: a Saturn disc from any container, its recompilation map found by itself, the BIOS asked for once, build and play (real window, product and game doubles, synthetic disc).
if(BUILD_TESTING)
  foreach(_part "" "_mods")
    set(_name launcher_saturn_gui${_part}_test)
    string(REPLACE "_" "" _arg "${_part}")
    add_test(NAME ${_name} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_saturn_gui_test.py
      $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${PROJECT_SOURCE_DIR} $<TARGET_FILE:segarecomp> ${_arg})
    set_property(TEST ${_name} APPEND PROPERTY LABELS full fast)
    set_property(TEST ${_name} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
    set_property(TEST ${_name} PROPERTY TIMEOUT 900)
  endforeach()
endif()

# ADR 0421: a 32X cartridge from the file chooser to Play, with its map, on the real window with the product and game doubles.
if(BUILD_TESTING)
  add_test(NAME launcher_32x_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_32x_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_32x_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_32x_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_32x_gui_test PROPERTY TIMEOUT 600)
endif()

# ADR 0432: a Dreamcast disc from the file chooser to Play, with its map, likewise.
if(BUILD_TESTING)
  add_test(NAME launcher_dreamcast_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_dreamcast_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${PROJECT_SOURCE_DIR} $<TARGET_FILE:segarecomp>)
  set_property(TEST launcher_dreamcast_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_dreamcast_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_dreamcast_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-150-T005: a Sega CD disc in the Add game review (tracks, typed layout refusals, the user's BIOS, remembered profiles revalidated at use, cancel). Synthetic fixture disc and BIOS doubles; no product build needed.
if(BUILD_TESTING)
  add_test(NAME launcher_sega_cd_review_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_review_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> ${PROJECT_SOURCE_DIR} $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_scd_program>)
  set_property(TEST launcher_sega_cd_review_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_sega_cd_review_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_sega_cd_review_gui_test PROPERTY TIMEOUT 900)
endif()

# SEG-069-T005: the playability predicate for builds of an earlier release (fail-closed, separate from the exact reuse identity).
# SEG-137-T007 (ADR 0296): the launcher's executable cache and BuildJob with a Luau-only mod, against the real build driver (Linux; the driver script skips elsewhere).
# ADR 0383: per-game recompilation maps: the store, the lookup order, the refusals and the cache identity (no window, no network).
add_executable(launcher_maps_test launcher_maps_test.cpp)
target_link_libraries(launcher_maps_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_maps_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_maps_test)
if(BUILD_TESTING)
  add_test(NAME launcher_maps_test COMMAND launcher_maps_test)
  set_property(TEST launcher_maps_test APPEND PROPERTY LABELS full fast)
endif()
# Play time, folder intake, the game report link, the list of games that work and the resume marker (no window).
add_executable(launcher_extras_test launcher_extras_test.cpp)
target_link_libraries(launcher_extras_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_extras_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_extras_test)
if(BUILD_TESTING)
  add_test(NAME launcher_extras_test COMMAND launcher_extras_test "${CMAKE_SOURCE_DIR}/README.md")
  set_property(TEST launcher_extras_test APPEND PROPERTY LABELS full fast)
endif()
add_executable(launcher_mod_variant_test launcher_mod_variant_test.cpp)
target_link_libraries(launcher_mod_variant_test PRIVATE segarecomp_launcher_core segarecomp::viewer_core)
target_compile_features(launcher_mod_variant_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_mod_variant_test)
if(BUILD_TESTING)
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  get_filename_component(_lmv_sdl_dir "${SDL3_DIR}" ABSOLUTE)
  if(_lmv_sdl_dir MATCHES "/share/sdl3$")
    get_filename_component(_lmv_sdl_prefix "${_lmv_sdl_dir}/../.." ABSOLUTE)
  else()
    get_filename_component(_lmv_sdl_prefix "${_lmv_sdl_dir}/../../.." ABSOLUTE)
  endif()
  add_dependencies(launcher_mod_variant_test segarecomp)
  add_test(NAME launcher_mod_variant_test COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/launcher_mod_variant_test.py $<TARGET_FILE:launcher_mod_variant_test> $<TARGET_FILE:segarecomp>
           ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_lmv_sdl_prefix})
  set_property(TEST launcher_mod_variant_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_mod_variant_test PROPERTY TIMEOUT 1500)
endif()

# SEG-143-T008 (delivery F29): the local schema 3 flow of the launcher for a NATIVE ABI 2 mod (install, exact-ROM check, approval, select, build, reverification, Vanilla untouched), against the real build driver.
add_executable(launcher_schema3_flow_test launcher_schema3_flow_test.cpp)
target_link_libraries(launcher_schema3_flow_test PRIVATE segarecomp_launcher_core)
target_compile_features(launcher_schema3_flow_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_schema3_flow_test)
if(BUILD_TESTING)
  add_dependencies(launcher_schema3_flow_test segarecomp)
  add_test(NAME launcher_schema3_flow_test COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/launcher_schema3_flow_test.py $<TARGET_FILE:launcher_schema3_flow_test> $<TARGET_FILE:segarecomp>
           ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_lmv_sdl_prefix})
  set_property(TEST launcher_schema3_flow_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_schema3_flow_test PROPERTY TIMEOUT 1500)
  # SEG-149-T001 (delivery F29): the integrated synthetic acceptance: mod check/pack, the launcher flow above, and the SAME package played at 4:3, 16:9, 21:9 and 32:9 against independent goldens.
  add_test(NAME mod_widescreen_example_test COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/mod_widescreen_example_test.py $<TARGET_FILE:segarecomp> $<TARGET_FILE:launcher_schema3_flow_test>
           ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR} ${_lmv_sdl_prefix})
  set_property(TEST mod_widescreen_example_test APPEND PROPERTY LABELS full)
  set_property(TEST mod_widescreen_example_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST mod_widescreen_example_test PROPERTY TIMEOUT 1800)
endif()

add_executable(older_build_test older_build_test.cpp)
target_link_libraries(older_build_test PRIVATE segarecomp_launcher_core)
target_compile_features(older_build_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(older_build_test)
if(BUILD_TESTING)
  add_test(NAME older_build_test COMMAND older_build_test)
  set_property(TEST older_build_test APPEND PROPERTY LABELS full fast)
endif()

if(BUILD_TESTING)
  add_test(NAME launcher_older_build_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_older_build_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_older_build_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_older_build_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_older_build_test PROPERTY TIMEOUT 900)
endif()

# SEG-078-T002 (ADR 0204): the Sega CD core of the launcher (identity, the program's statement, verification, typed refusals, import, run arguments,
# outcomes, the library record and its schema). A program double stands in for the generated viewer program; no window, no compiler.
add_executable(fake_scd_program fake_scd_program.cpp)
target_compile_features(fake_scd_program PRIVATE cxx_std_20)
segarecomp_enable_warnings(fake_scd_program)
add_executable(launcher_sega_cd_test launcher_sega_cd_test.cpp)
target_link_libraries(launcher_sega_cd_test PRIVATE segarecomp_launcher_core segarecomp::machine_sega_cd)
target_include_directories(launcher_sega_cd_test PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime)   # scd_native_bram.h: the media of the save import tests
target_compile_features(launcher_sega_cd_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(launcher_sega_cd_test)
if(BUILD_TESTING)
  add_dependencies(launcher_sega_cd_test fake_scd_program fake_segarecomp)
  add_test(NAME launcher_sega_cd_test COMMAND launcher_sega_cd_test $<TARGET_FILE:fake_scd_program> $<TARGET_FILE:fake_segarecomp>)
  set_property(TEST launcher_sega_cd_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_sega_cd_test PROPERTY TIMEOUT 300)
endif()

# SEG-108 (ADR 0252): the save functions over a command line, so the generated-native persistence test drives the launcher's own code.
add_executable(scd_save_tool scd_save_tool.cpp)
target_link_libraries(scd_save_tool PRIVATE segarecomp_launcher_core)
target_compile_features(scd_save_tool PRIVATE cxx_std_20)
segarecomp_enable_warnings(scd_save_tool)
if(BUILD_TESTING)
  add_test(NAME launcher_sega_cd_save_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_save_test.py
    $<TARGET_FILE:scd_save_tool> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_sega_cd_save_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_sega_cd_save_test PROPERTY TIMEOUT 900)
endif()

if(BUILD_TESTING AND SEGARECOMP_ENABLE_SDL3_VIEWER)
  # The whole flow without a window: launcher -> verified program (the real viewer variant of a project-authored fixture) -> SDL3 viewer under the dummy
  # drivers -> scripted keys -> close / typed stop, plus the typed refusals. Skips itself without SDL3 or off Linux.
  get_filename_component(_scd_flow_sdl_dir "${SDL3_DIR}" ABSOLUTE)
  if(_scd_flow_sdl_dir MATCHES "/share/sdl3$")
    get_filename_component(_scd_flow_sdl_prefix "${_scd_flow_sdl_dir}/../.." ABSOLUTE)
  else()
    get_filename_component(_scd_flow_sdl_prefix "${_scd_flow_sdl_dir}/../../.." ABSOLUTE)
  endif()
  add_test(NAME launcher_sega_cd_flow_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_flow_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_scd_program> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  add_test(NAME launcher_sega_cd_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_sega_cd_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_sega_cd_gui_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_flow_sdl_prefix}")
  set_property(TEST launcher_sega_cd_gui_test PROPERTY TIMEOUT 900)
  # SEG-148-T016 (ADR 0359): mods of a Sega CD game in the real window: refusals, approval, failed and cancelled builds, play, isolation, update, rollback, removal, catalog.
  add_test(NAME launcher_sega_cd_mods_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_mods_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_sega_cd_mods_gui_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_sega_cd_mods_gui_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_flow_sdl_prefix}")
  set_property(TEST launcher_sega_cd_mods_gui_test PROPERTY TIMEOUT 2400)
  # SEG-148-T016 (ADR 0359): the composed window pixels of a widescreen mod played from the launcher: package defaults, declared geometry, suppression, fallback, profiles, removal.
  add_test(NAME launcher_sega_cd_picture_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_sega_cd_picture_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:segarecomp> ${CMAKE_C_COMPILER} ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_sega_cd_picture_gui_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_sega_cd_picture_gui_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_flow_sdl_prefix}")
  set_property(TEST launcher_sega_cd_picture_gui_test PROPERTY TIMEOUT 1500)
  add_dependencies(launcher_sega_cd_test segarecomp-launcher)
  set_property(TEST launcher_sega_cd_flow_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_sega_cd_flow_test APPEND PROPERTY ENVIRONMENT "SDL3_PREFIX=${_scd_flow_sdl_prefix}")
  set_property(TEST launcher_sega_cd_flow_test PROPERTY TIMEOUT 900)
endif()

# SEG-069-T004: the controller-operable file picker's model (root confinement, filtering, symlink refusal).
add_executable(file_picker_test file_picker_test.cpp)
target_link_libraries(file_picker_test PRIVATE segarecomp_launcher_core)
target_compile_features(file_picker_test PRIVATE cxx_std_20)
segarecomp_enable_warnings(file_picker_test)
if(BUILD_TESTING)
  add_test(NAME file_picker_test COMMAND file_picker_test)
  set_property(TEST file_picker_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-069-T004: the launcher's ordinary journeys with a virtual gamepad only (no mouse event), at 1080x740 and 720x520, on the real window.
if(BUILD_TESTING)
  # One test per journey and window size: they are independent, slow on some hosts, and `ctest -j` runs them side by side.
  foreach(journey first_run import library build older_build settings settings_groups storage hotplug)
    foreach(size wide:1080x740 narrow:720x520)
      string(REPLACE ":" ";" size_parts ${size})
      list(GET size_parts 0 size_name)
      list(GET size_parts 1 size_px)
      set(t launcher_gamepad_journey_${journey}_${size_name}_test)
      add_test(NAME ${t} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_gamepad_journey_test.py
        $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${size_px} ${journey})
      set_property(TEST ${t} APPEND PROPERTY LABELS full fast)
      set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
      set_property(TEST ${t} PROPERTY TIMEOUT 900)
    endforeach()
  endforeach()
endif()

# SEG-109-T005 (ADR 0253): Genesis, Master System and Sega CD through the same launcher journeys, structure and storage rules, on the real window with the
# product and game doubles. One test per stage and window size (independent, run side by side by `ctest -j`); CI runs the narrow (720x520, the minimum width) variants, which render fastest on the hosted runners; the wide (1080x740) variants run in the local fast tier.
if(BUILD_TESTING)
  # The `input` stage (mouse and controller only) is not registered: on the macOS and Windows SDL3 CI hosts it failed intermittently in several different ways (focus lost after a
  # long build, a fake build reported failed, seeks landing on other controls) across several PRs, and main itself failed it. Its script is kept (`launcher_parity_gui_test.py ... input`)
  # for manual runs; keyboard, gamepad and mouse paths stay covered by the journey, persist and launcher_gamepad_journey_* tests.
  foreach(stage journey persist)
    foreach(size wide:1080x740 narrow:720x520)
      string(REPLACE ":" ";" size_parts ${size})
      list(GET size_parts 0 size_name)
      list(GET size_parts 1 size_px)
      set(t launcher_parity_gui_${stage}_${size_name}_test)
      add_test(NAME ${t} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_parity_gui_test.py
        $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:fake_scd_program> ${size_px} ${stage})
      set_property(TEST ${t} APPEND PROPERTY LABELS full fast)
      set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
      set_property(TEST ${t} PROPERTY TIMEOUT 2400)
    endforeach()
  endforeach()
endif()

# ADR 0414: a newer version of a mod takes the saves of the version it replaces.
add_executable(launcher_save_carry_test save_carry_test.cpp)
target_link_libraries(launcher_save_carry_test PRIVATE segarecomp_launcher_core segarecomp::viewer_core)
target_include_directories(launcher_save_carry_test PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime)
segarecomp_enable_warnings(launcher_save_carry_test)
if(BUILD_TESTING)
  add_test(NAME launcher_save_carry_test COMMAND launcher_save_carry_test)
  set_property(TEST launcher_save_carry_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_save_carry_test PROPERTY TIMEOUT 120)
endif()

# ADR 0372: the backup RAM cartridge files and their setting.
add_executable(launcher_ram_cartridge_test ram_cartridge_test.cpp)
target_link_libraries(launcher_ram_cartridge_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(launcher_ram_cartridge_test)
if(BUILD_TESTING)
  add_test(NAME launcher_ram_cartridge_test COMMAND launcher_ram_cartridge_test)
  set_property(TEST launcher_ram_cartridge_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_ram_cartridge_test PROPERTY TIMEOUT 120)
  add_test(NAME launcher_ram_cartridge_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_ram_cartridge_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:fake_scd_program>)
  set_property(TEST launcher_ram_cartridge_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_ram_cartridge_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_ram_cartridge_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-058: covers, Libretro candidate naming and launcher settings.
add_executable(launcher_ui_support_test launcher_ui_support_test.cpp)
target_link_libraries(launcher_ui_support_test PRIVATE segarecomp_launcher_core segarecomp_launcher_ui_support segarecomp_zlib)
segarecomp_enable_warnings(launcher_ui_support_test)
if(BUILD_TESTING)
  add_test(NAME launcher_ui_support_test COMMAND launcher_ui_support_test)
  set_property(TEST launcher_ui_support_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_ui_support_test PROPERTY TIMEOUT 300)  # seconds of work at most; never the 25-minute default
endif()

# SEG-058: keyboard and gamepad navigation of the real window (dummy video driver, virtual gamepad).
if(BUILD_TESTING)
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  add_test(NAME launcher_gui_navigation_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_gui_navigation_test.py $<TARGET_FILE:segarecomp-launcher>)
  set_property(TEST launcher_gui_navigation_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_gui_navigation_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endif()

# SEG-150-T004: the Game page's tabs, focus and scroll restoration, the failed-state recovery (Retry) and the missing game file (Find game file).
if(BUILD_TESTING)
  add_test(NAME launcher_details_tabs_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_details_tabs_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_details_tabs_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_details_tabs_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_details_tabs_gui_test PROPERTY TIMEOUT 600)
endif()

# SEG-058 corrective delivery: the Input diagnostics classes A-F against real SDL events from virtual joysticks (never a physical-device claim).
if(BUILD_TESTING)
  add_test(NAME launcher_input_diagnostics_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_input_diagnostics_test.py $<TARGET_FILE:segarecomp-launcher>)
  set_property(TEST launcher_input_diagnostics_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_input_diagnostics_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
endif()

# SEG-058: the persistent library catalog (no window, no product CLI).
add_executable(library_catalog_test library_catalog_test.cpp)
target_link_libraries(library_catalog_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(library_catalog_test)
if(BUILD_TESTING)
  add_test(NAME library_catalog_test COMMAND library_catalog_test)
  set_property(TEST library_catalog_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-122-T009: the launcher's lock-on recognition and its persistence (synthetic images, no window).
add_executable(cartridge_recognition_test cartridge_recognition_test.cpp)
target_link_libraries(cartridge_recognition_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(cartridge_recognition_test)
if(BUILD_TESTING)
  add_test(NAME cartridge_recognition_test COMMAND cartridge_recognition_test)
  set_property(TEST cartridge_recognition_test APPEND PROPERTY LABELS full fast)
  # Split like the parity suite: CI's hosts run a GUI step several times slower than a developer machine, and one test is held to a time limit.
  foreach(part headless window library patch gamepad)
    add_test(NAME launcher_lock_on_${part}_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_lock_on_test.py
      $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${PROJECT_SOURCE_DIR}/tools/segapatch.py ${PROJECT_SOURCE_DIR}/docs/product/sdk-sample/provider.c ${part})
    set_property(TEST launcher_lock_on_${part}_test APPEND PROPERTY LABELS full fast)
    set_property(TEST launcher_lock_on_${part}_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
    set_property(TEST launcher_lock_on_${part}_test PROPERTY TIMEOUT 600)
  endforeach()
endif()

# SEG-058: cache maintenance on fake trees (symlink escapes, forged plans, busy entries).
add_executable(storage_test storage_test.cpp)
target_link_libraries(storage_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(storage_test)
if(BUILD_TESTING)
  add_test(NAME storage_test COMMAND storage_test)
  set_property(TEST storage_test APPEND PROPERTY LABELS full fast)
endif()

# SEG-150-T008 (ADR 0317): data location bootstrap, journaled copy-verify-commit migration and old-root cleanup, on synthetic trees (no window).
add_executable(data_location_test data_location_test.cpp)
target_link_libraries(data_location_test PRIVATE segarecomp_launcher_core)
segarecomp_enable_warnings(data_location_test)
if(BUILD_TESTING)
  add_test(NAME data_location_test COMMAND data_location_test)
  set_property(TEST data_location_test APPEND PROPERTY LABELS full fast)
  # Startup resolution through the real headless launcher (bootstrap, environment precedence, fallbacks).
  find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
  add_test(NAME launcher_data_location_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_data_location_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp>)
  add_dependencies(data_location_test segarecomp-launcher fake_segarecomp)
  set_property(TEST launcher_data_location_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_data_location_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_data_location_test PROPERTY TIMEOUT 300)
endif()

include(${PROJECT_SOURCE_DIR}/packaging/install.cmake)

# SEG-122-T001 (ADR 0266): Vanilla / Patched variants of one game through the real window and the product doubles.
if(BUILD_TESTING)
  add_test(NAME launcher_patch_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_patch_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> ${PROJECT_SOURCE_DIR}/tools/segapatch.py ${PROJECT_SOURCE_DIR}/docs/product/sdk-sample/provider.c)
  set_property(TEST launcher_patch_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_patch_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_patch_gui_test PROPERTY TIMEOUT 1500)  # about 8 minutes on a usual CI machine; a slow one takes twice that
  # SEG-143-T008 (delivery F29): the local schema 3 native ABI 2 flow through the real window (install, approval, select, build, play, Vanilla untouched, negatives).
  add_dependencies(segarecomp-launcher segarecomp)
  add_test(NAME launcher_schema3_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_schema3_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_schema3_gui_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_schema3_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_schema3_gui_test PROPERTY TIMEOUT 900)
  # SEG-143-T004 (ADR 0332): the opt-in official catalog through the window: off makes no request, matching/mismatch/no-match states, every install through the approval sheet.
  foreach(part default offers install)   # independent parts of one script, so that they run side by side
    set(t launcher_catalog_gui_${part}_test)
    if(part STREQUAL "default")
      set(t launcher_catalog_gui_test)
    endif()
    add_test(NAME ${t} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_catalog_gui_test.py
      $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR} ${part})
    set_property(TEST ${t} APPEND PROPERTY LABELS full fast)
    set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
    set_property(TEST ${t} PROPERTY TIMEOUT 900)
  endforeach()
  # ADR 0404: the daily version and mod notices, their switches, and the Mods page (cards, pictures, tabs, format 3 fallback).
  add_test(NAME launcher_news_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_news_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_news_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_news_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_news_gui_test PROPERTY TIMEOUT 600)
  # ADR 0383: recompilation maps through the real window (found beside the game or in the catalog, switched off and on, offline, restart in Compatibility).
  add_test(NAME launcher_maps_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_maps_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game>)
  set_property(TEST launcher_maps_gui_test APPEND PROPERTY LABELS full fast)
  set_property(TEST launcher_maps_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_maps_gui_test PROPERTY TIMEOUT 300)
  # SEG-150-T006 (delivery F30): the per-game Mods tab (status vocabulary, declined consent, refusal next step, single selection, blocked switching, platform availability).
  add_test(NAME launcher_mods_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_mods_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_mods_gui_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_mods_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_mods_gui_test PROPERTY TIMEOUT 900)
  # ADR 0414: a newer version of a mod takes the player's saves along.
  add_test(NAME launcher_mod_update_gui_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_mod_update_gui_test.py
    $<TARGET_FILE:segarecomp-launcher> $<TARGET_FILE:fake_segarecomp> $<TARGET_FILE:fake_game> $<TARGET_FILE:segarecomp> ${PROJECT_SOURCE_DIR})
  set_property(TEST launcher_mod_update_gui_test APPEND PROPERTY LABELS full)
  set_property(TEST launcher_mod_update_gui_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  set_property(TEST launcher_mod_update_gui_test PROPERTY TIMEOUT 300)
endif()
