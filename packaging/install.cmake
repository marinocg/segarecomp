# Release staging: `cmake --install <build> --prefix <dir>` produces the self-contained consumer package.
# Included by apps/segarecomp-launcher/CMakeLists.txt. Inputs (all required for a consumer package):
#   SEGARECOMP_PACKAGE_ZIG_DIR      extracted pinned Zig release (zig[.exe], lib/, LICENSE)
#   SEGARECOMP_PACKAGE_SDL3_PREFIX  SDL3 prefix providing include/SDL3 and lib/ (libSDL3.so/.dylib or libSDL3.dll.a)
#   SEGARECOMP_PACKAGE_SDL3_LICENSE SDL3 license text
#   SEGARECOMP_PACKAGE_SDL3_DLL     Windows only: SDL3.dll shipped beside the launcher and in sdl3/lib
#   SEGARECOMP_PACKAGE_LIBUSB_DIR   Windows only: directory with libusb-1.0.dll, COPYING.txt and the libusb source archive (packaging/build-sdl3.sh).
#                                   SDL3.dll loads libusb-1.0.dll lazily by name (LoadLibrary: the executable's directory, then PATH). It is therefore
#                                   shipped next to the launcher AND in sdl3/lib, the directory the launcher puts on PATH for generated games.
# Without them only the project's own files are staged (developer use).

if(APPLE)
  set(_exe_dest Segarecomp.app/Contents/MacOS)
  set(_res Segarecomp.app/Contents/Resources)
else()
  set(_exe_dest .)
  set(_res .)
endif()

install(TARGETS segarecomp-launcher RUNTIME DESTINATION ${_exe_dest})
install(TARGETS segarecomp RUNTIME DESTINATION ${_res}/bin)
install(TARGETS segarecomp-luau-compile RUNTIME DESTINATION ${_res}/bin)   # SEG-137-T003: the bounded Luau compile child, found next to segarecomp

# Stable runtime sources compiled together with the generated program by the bundled compiler. The tree
# mirrors the repository because the runtime headers include their contract headers by relative path.
set(_src ${PROJECT_SOURCE_DIR})
set(_rt ${_res}/runtime)
install(DIRECTORY ${_src}/platforms/genesis/runtime/ DESTINATION ${_rt}/platforms/genesis/runtime FILES_MATCHING PATTERN "*.c" PATTERN "*.h" PATTERN "*.inc")   # *.inc: gems_driver_catalog.inc, #included by gems_native.c
install(DIRECTORY ${_src}/platforms/genesis/viewer/ DESTINATION ${_rt}/platforms/genesis/viewer FILES_MATCHING PATTERN "*.c" PATTERN "*.cpp" PATTERN "*.h" PATTERN "*.hpp")   # *.hpp: luau_hud_pack.hpp, #included by mod_capture.cpp (a mod build)
install(DIRECTORY ${_src}/platforms/sdk/ DESTINATION ${_rt}/platforms/sdk FILES_MATCHING PATTERN "*.h")   # segarecomp_mod.h: #included by the Genesis mod SDK header every mod build (native or Luau) compiles against
install(DIRECTORY ${_src}/platforms/genesis/sdk/ DESTINATION ${_rt}/platforms/genesis/sdk FILES_MATCHING PATTERN "*.h")   # the public native patch SDK (ADR 0267): the only headers a package provider is compiled against
# SEG-129: the SDK a native-patch author needs, installed beside the header: the two format documents, a complete synthetic sample provider and a short guide.
# Documentation and a synthetic sample only; no game-specific provider or package is ever staged.
install(FILES ${_src}/docs/product/native-patch-sdk.md ${_src}/docs/product/patch-packages.md ${_src}/docs/product/native-abi-migration.md DESTINATION ${_res}/sdk)
install(FILES ${_src}/docs/product/sdk-sample/provider.c DESTINATION ${_res}/sdk/sample)
install(DIRECTORY ${_src}/docs/product/sdk-sample/abi2/ DESTINATION ${_res}/sdk/sample/abi2)
install(FILES ${_src}/packaging/SDK-README.txt DESTINATION ${_res}/sdk RENAME README.txt)
install(DIRECTORY ${_src}/platforms/genesis/compat/ DESTINATION ${_rt}/platforms/genesis/compat FILES_MATCHING PATTERN "*.json")
install(DIRECTORY ${_src}/platforms/genesis/machine/include/ DESTINATION ${_rt}/platforms/genesis/machine/include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/libs/device/sega/genesis/include/ DESTINATION ${_rt}/libs/device/sega/genesis/include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/libs/cpu/m68k/include/ DESTINATION ${_rt}/libs/cpu/m68k/include FILES_MATCHING PATTERN "*.h")

# SEG-078-T003 (ADR 0205): the project-authored Sega CD runtime and viewer sources, compiled with the user's generated program by `segarecomp sega-cd build`.
# Sources only: no BIOS, disc, program or table ships (packaging/dependency_check.py refuses anything else under a sega-cd folder).
install(DIRECTORY ${_src}/platforms/sega-cd/runtime/ DESTINATION ${_rt}/platforms/sega-cd/runtime FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
install(DIRECTORY ${_src}/platforms/sega-cd/viewer/ DESTINATION ${_rt}/platforms/sega-cd/viewer FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
# SEG-148 (ADR 0329): a Sega CD build with a mod also compiles the mod layer (with the Luau provider shim) against the platform's public SDK header.
install(DIRECTORY ${_src}/platforms/sega-cd/mod/ DESTINATION ${_rt}/platforms/sega-cd/mod FILES_MATCHING PATTERN "*.c" PATTERN "*.cpp" PATTERN "*.h")
install(DIRECTORY ${_src}/platforms/sega-cd/sdk/ DESTINATION ${_rt}/platforms/sega-cd/sdk FILES_MATCHING PATTERN "*.h")

# ADR 0389: the Saturn runtime, compiled with the user's generated program by `segarecomp saturn build`. Sources only.
install(DIRECTORY ${_src}/platforms/saturn/ DESTINATION ${_rt}/platforms/saturn FILES_MATCHING PATTERN "*.c" PATTERN "*.h" PATTERN "reset.cpp" PATTERN "backup.hpp" PATTERN "display.hpp" PATTERN "hardware.hpp" PATTERN "discs.hpp" PATTERN "drawing.hpp" PATTERN "found_file.hpp" PATTERN "keep.hpp" PATTERN "mods.hpp" PATTERN "sat_mod_luau.cpp" PATTERN "states.hpp" PATTERN "tracks.hpp" PATTERN "shaders" EXCLUDE)   # the headers reset.cpp includes (packaging_runtime_closure_test)
install(DIRECTORY ${_src}/platforms/saturn/firmware/ DESTINATION ${_rt}/platforms/saturn/firmware FILES_MATCHING PATTERN "*.map.json")   # ADR 0424: digests and offsets of two BIOS versions, no byte of either
install(FILES ${_src}/libs/media/src/sha256.cpp DESTINATION ${_rt}/libs/media/src)
install(FILES ${_src}/libs/media/include/segarecomp/sha256.hpp DESTINATION ${_rt}/libs/media/include/segarecomp)

# ADR 0421: the 32X runtime, compiled with the user's generated program by `segarecomp 32x build`. Sources only.
install(DIRECTORY ${_src}/platforms/32x/ DESTINATION ${_rt}/platforms/32x FILES_MATCHING PATTERN "*.c" PATTERN "*.h" PATTERN "runner.cpp" PATTERN "display.hpp" PATTERN "states.hpp")

# ADR 0431: the Dreamcast machine, compiled with the user's generated program by `segarecomp dreamcast build`, and the parts that read the user's disc. Sources only.
install(DIRECTORY ${_src}/platforms/dreamcast/ DESTINATION ${_rt}/platforms/dreamcast FILES_MATCHING PATTERN "*.c" PATTERN "*.h" PATTERN "runner.cpp" PATTERN "disc.hpp" PATTERN "display.hpp" PATTERN "hardware.hpp" PATTERN "motion.hpp" PATTERN "workers.hpp" PATTERN "shaders" EXCLUDE)
install(FILES ${_src}/libs/media/src/chd.cpp ${_src}/libs/media/src/disc.cpp ${_src}/libs/media/src/iso9660.cpp ${_src}/libs/media/src/patch_archive.cpp ${_src}/libs/media/src/patch_bps.cpp ${_src}/libs/media/src/patch_archive.hpp DESTINATION ${_rt}/libs/media/src)
install(FILES ${_src}/libs/media/include/segarecomp/chd.hpp ${_src}/libs/media/include/segarecomp/disc.hpp ${_src}/libs/media/include/segarecomp/iso9660.hpp ${_src}/libs/media/include/segarecomp/patch.hpp DESTINATION ${_rt}/libs/media/include/segarecomp)

# SEG-058 (ADR 0120): the shared SDL3 viewer foundation is compiled into every game by the bundled compiler, next to the console adapter.
install(DIRECTORY ${_src}/libs/viewer/src/ DESTINATION ${_rt}/libs/viewer/src FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
install(DIRECTORY ${_src}/libs/viewer/include/ DESTINATION ${_rt}/libs/viewer/include FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")   # sv_canvas_record.hpp: ADR 0418

# Master System (SEG-009-T010): the tree mirrors the repository, `segarecomp build --runtime-dir <...>/platforms/master-system`
# derives the shared library sources (PSG device, Z80 runtime ABI header) from the same root. No machine/codegen C++ ships here.
foreach(_sms_dir runtime headless viewer)
  install(DIRECTORY ${_src}/platforms/master-system/${_sms_dir}/ DESTINATION ${_rt}/platforms/master-system/${_sms_dir} FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
endforeach()
# SEG-147 (ADR 0325): a build with a Master System mod also compiles the mod layer (with the Luau provider shim) against the platform's public SDK header.
install(DIRECTORY ${_src}/platforms/master-system/mod/ DESTINATION ${_rt}/platforms/master-system/mod FILES_MATCHING PATTERN "*.c" PATTERN "*.cpp" PATTERN "*.h")
install(DIRECTORY ${_src}/platforms/master-system/sdk/ DESTINATION ${_rt}/platforms/master-system/sdk FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/libs/device/sega/psg/ DESTINATION ${_rt}/libs/device/sega/psg FILES_MATCHING PATTERN "*.c" PATTERN "*.h")
install(DIRECTORY ${_src}/libs/codegen/c11/include/ DESTINATION ${_rt}/libs/codegen/c11/include FILES_MATCHING PATTERN "*.h")

# SEG-137-T007 (ADR 0296): a game program with a Luau-only mod links the pinned Luau VM and the host API sources (never the compiler or analysis), compiled by the bundled compiler next to the generated
# program. Sources only: the VM sources of third_party/luau, the runtime-side files of libs/luau_host, the headers they include and the sha256 helper.
install(DIRECTORY ${_src}/third_party/luau/VM/ DESTINATION ${_rt}/third_party/luau/VM FILES_MATCHING PATTERN "*.cpp" PATTERN "*.h")
install(DIRECTORY ${_src}/third_party/luau/Common/include/ DESTINATION ${_rt}/third_party/luau/Common/include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/third_party/luau/Bytecode/ DESTINATION ${_rt}/third_party/luau/Bytecode FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/third_party/luau/Ast/include/ DESTINATION ${_rt}/third_party/luau/Ast/include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/third_party/luau/Compiler/include/ DESTINATION ${_rt}/third_party/luau/Compiler/include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY ${_src}/libs/luau_host/include/ DESTINATION ${_rt}/libs/luau_host/include FILES_MATCHING PATTERN "*.hpp")
install(FILES ${_src}/libs/luau_host/src/luau_vm.cpp ${_src}/libs/luau_host/src/luau_api.cpp ${_src}/libs/luau_host/src/luau_stored.cpp ${_src}/libs/luau_host/src/luau_phase_provider.cpp ${_src}/libs/luau_host/src/luau_internal.hpp DESTINATION ${_rt}/libs/luau_host/src)   # luau_phase_provider.cpp: the scheduled Luau mod of a played / headless program
install(FILES ${_src}/libs/media/src/sha256.cpp ${_src}/libs/media/src/mod_adapter.cpp DESTINATION ${_rt}/libs/media/src)   # mod_adapter.cpp: the capability catalogue the Luau phase adapter consults
install(DIRECTORY ${_src}/libs/media/include/ DESTINATION ${_rt}/libs/media/include FILES_MATCHING PATTERN "*.hpp")
install(DIRECTORY ${_src}/libs/core/include/ DESTINATION ${_rt}/libs/core/include FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h")

# Genesis sound (SEG-032-T008, ADR 0073/0074): `segarecomp build --runtime-dir <...>/platforms/genesis` compiles the vendored ymfm YM2612
# core (C++14, no exceptions/RTTI, header-only libc++ from the bundled Zig), its C ABI and the C++-runtime shim with the generated program.
install(DIRECTORY ${_src}/libs/device/sega/ym2612/ DESTINATION ${_rt}/libs/device/sega/ym2612 FILES_MATCHING PATTERN "*.c" PATTERN "*.cpp" PATTERN "*.h" PATTERN "*.ipp")
install(FILES ${_src}/libs/device/sega/ym2612/third_party/ymfm/LICENSE DESTINATION ${_res}/licenses RENAME ymfm-BSD-3-Clause.txt)

install(DIRECTORY ${PROJECT_SOURCE_DIR}/apps/segarecomp-launcher/assets/ DESTINATION ${_res}/assets
  PATTERN "README.md" EXCLUDE PATTERN "manifest.json" EXCLUDE PATTERN "Silkscreen-OFL.txt" EXCLUDE PATTERN "Inter-OFL.txt" EXCLUDE)

install(FILES ${PROJECT_SOURCE_DIR}/LICENSE DESTINATION ${_res}/licenses RENAME MPL-2.0.txt)
install(FILES ${PROJECT_SOURCE_DIR}/apps/segarecomp-launcher/assets/fonts/Silkscreen-OFL.txt DESTINATION ${_res}/licenses RENAME Silkscreen-OFL.txt)
install(FILES ${PROJECT_SOURCE_DIR}/apps/segarecomp-launcher/assets/fonts/Inter-OFL.txt DESTINATION ${_res}/licenses RENAME Inter-OFL.txt)
install(FILES ${PROJECT_SOURCE_DIR}/packaging/THIRD-PARTY-NOTICES.txt DESTINATION ${_res}/licenses)
install(FILES ${PROJECT_SOURCE_DIR}/third_party/zlib/LICENSE DESTINATION ${_res}/licenses RENAME zlib.txt)
install(FILES ${PROJECT_SOURCE_DIR}/third_party/luau/LICENSE.txt DESTINATION ${_res}/licenses RENAME Luau.txt)
install(FILES ${PROJECT_SOURCE_DIR}/third_party/luau/lua_LICENSE.txt DESTINATION ${_res}/licenses RENAME Lua.txt)
install(FILES ${imgui_SOURCE_DIR}/LICENSE.txt DESTINATION ${_res}/licenses RENAME DearImGui.txt)
if(APPLE)
  set(SEGARECOMP_BUNDLE_VERSION "${PROJECT_VERSION}")
  configure_file(${PROJECT_SOURCE_DIR}/packaging/Info.plist.in ${CMAKE_CURRENT_BINARY_DIR}/Info.plist @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/Info.plist DESTINATION Segarecomp.app/Contents)
  install(FILES ${PROJECT_SOURCE_DIR}/packaging/macos/Segarecomp.icns DESTINATION ${_res})
  install(FILES ${PROJECT_SOURCE_DIR}/packaging/README.txt DESTINATION .)
else()
  install(FILES ${PROJECT_SOURCE_DIR}/packaging/README.txt DESTINATION .)
endif()

if(SEGARECOMP_PACKAGE_ZIG_DIR)
  # Bundled pinned C toolchain (only used to compile generated C; the host needs no compiler).
  install(DIRECTORY ${SEGARECOMP_PACKAGE_ZIG_DIR}/ DESTINATION ${_res}/toolchain USE_SOURCE_PERMISSIONS
    PATTERN "doc" EXCLUDE PATTERN "README.md" EXCLUDE)
  install(FILES ${SEGARECOMP_PACKAGE_ZIG_DIR}/LICENSE DESTINATION ${_res}/licenses RENAME Zig.txt)
endif()
if(SEGARECOMP_PACKAGE_SDL3_PREFIX)
  install(DIRECTORY ${SEGARECOMP_PACKAGE_SDL3_PREFIX}/include/SDL3 DESTINATION ${_res}/sdl3/include)
  if(WIN32)
    # mingw's official devel package ships plain files (SDL3.dll, libSDL3.dll.a): no symlinks, no
    # duplication concern; a directory copy is simplest and already correct.
    install(DIRECTORY ${SEGARECOMP_PACKAGE_SDL3_PREFIX}/lib/ DESTINATION ${_res}/sdl3/lib
      FILES_MATCHING PATTERN "libSDL3.*" PATTERN "SDL3.dll")
  else()
    # Ship two real (non-symlink) COPIES of the one runtime library, under the two names actually needed --
    # never the symlink chain a naive `FILES_MATCHING PATTERN "libSDL3.*"` directory copy would stage
    # instead, which a later archiving/extraction step (observed: WSL's DrvFs) can turn into an empty or
    # truncated file where the real, larger target should be -- "file too short" at load time. Both names
    # are genuinely required at run time on an end user's machine (the launcher builds each game locally):
    # the bundled compiler's linker resolves a game's "-lSDL3" by searching for the unversioned
    # "libSDL3.<ext>", while the produced game binary's own embedded runtime dependency (its rpath-relative
    # install name/SONAME) names the versioned file. Resolving the real target ourselves at packaging time
    # and installing plain copies under both names means every shipped file is a genuine regular file,
    # immune to how any downstream archiver or filesystem handles symlinks -- at the cost of ~3 MB of
    # harmless duplication.
    if(APPLE)
      set(_sdl3_soname_name "libSDL3.0.dylib")   # SDL3's own install name (`@rpath/libSDL3.0.dylib`); real file, not a symlink
      set(_sdl3_linker_name "libSDL3.dylib")     # what "-lSDL3" searches for
    else()
      set(_sdl3_soname_name "libSDL3.so.0")      # SDL3's SONAME; a symlink to the real, patch-versioned file
      set(_sdl3_linker_name "libSDL3.so")        # what "-lSDL3" searches for
    endif()
    if(NOT EXISTS "${SEGARECOMP_PACKAGE_SDL3_PREFIX}/lib/${_sdl3_soname_name}")
      message(FATAL_ERROR "expected SDL3 runtime library not found: ${SEGARECOMP_PACKAGE_SDL3_PREFIX}/lib/${_sdl3_soname_name}")
    endif()
    file(REAL_PATH "${SEGARECOMP_PACKAGE_SDL3_PREFIX}/lib/${_sdl3_soname_name}" _sdl3_runtime_real)
    install(FILES ${_sdl3_runtime_real} DESTINATION ${_res}/sdl3/lib RENAME ${_sdl3_soname_name})
    install(FILES ${_sdl3_runtime_real} DESTINATION ${_res}/sdl3/lib RENAME ${_sdl3_linker_name})
  endif()
  if(SEGARECOMP_PACKAGE_SDL3_LICENSE)
    install(FILES ${SEGARECOMP_PACKAGE_SDL3_LICENSE} DESTINATION ${_res}/licenses RENAME SDL3.txt)
  endif()
  if(WIN32 AND SEGARECOMP_PACKAGE_SDL3_DLL)
    install(FILES ${SEGARECOMP_PACKAGE_SDL3_DLL} DESTINATION .)
    install(FILES ${SEGARECOMP_PACKAGE_SDL3_DLL} DESTINATION sdl3/lib)
  endif()
  if(WIN32 AND SEGARECOMP_PACKAGE_LIBUSB_DIR)
    # LGPL-2.1 libusb, unmodified and replaceable (a separate DLL, loaded at run time): license text and the corresponding source archive ship with it.
    foreach(_libusb_file libusb-1.0.dll COPYING.txt)
      if(NOT EXISTS "${SEGARECOMP_PACKAGE_LIBUSB_DIR}/${_libusb_file}")
        message(FATAL_ERROR "expected libusb file not found: ${SEGARECOMP_PACKAGE_LIBUSB_DIR}/${_libusb_file}")
      endif()
    endforeach()
    install(FILES ${SEGARECOMP_PACKAGE_LIBUSB_DIR}/libusb-1.0.dll DESTINATION .)
    install(FILES ${SEGARECOMP_PACKAGE_LIBUSB_DIR}/libusb-1.0.dll DESTINATION sdl3/lib)
    install(FILES ${SEGARECOMP_PACKAGE_LIBUSB_DIR}/COPYING.txt DESTINATION ${_res}/licenses RENAME libusb-LGPL-2.1.txt)
    file(GLOB _libusb_source "${SEGARECOMP_PACKAGE_LIBUSB_DIR}/libusb-*-source.tar.bz2")
    install(FILES ${_libusb_source} DESTINATION ${_res}/licenses)
  endif()
endif()
