cmake_minimum_required(VERSION 3.25)

project(segarecomp VERSION 0.1.0 LANGUAGES C CXX)

option(SEGARECOMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
# SEG-137-T002: build the Luau host library and its tests with AddressSanitizer + UndefinedBehaviorSanitizer (GCC/Clang only; CI job `luau-sanitizers`).
option(SEGARECOMP_SANITIZE "Build the Luau VM host with ASan+UBSan" OFF)
# SEG-144-T002: coverage instrumentation of every translation unit plus the libFuzzer binaries of tests/fuzz (Clang only; use with SEGARECOMP_SANITIZE=ON; CI job `hardening`).
option(SEGARECOMP_FUZZ "Build the libFuzzer binaries of the untrusted-input parsers" OFF)

if(WIN32)
  # The MSVC CRT flags standard fopen/getenv/etc. as deprecated ("unsafe"); the
  # project uses the ISO C functions deliberately with explicit bounds checks.
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  # The Genesis runtime keeps whole-machine state (RAM/VRAM/framebuffer) in
  # automatic storage; POSIX hosts provide 8 MiB main-thread stacks but the
  # Windows default is 1 MiB. Match the POSIX reservation for every executable.
  if(MSVC)
    add_link_options(/STACK:8388608)
  else()
    add_link_options(-Wl,/STACK:8388608)
  endif()
endif()

if(SEGARECOMP_SANITIZE AND NOT MSVC)
  # Every check is NONRECOVERING: the first finding ends the process. float-cast-overflow is named because GCC does not include it in `undefined` (SEG-144-T002); the one bounded exception is
  # listed per file in third_party/luau/CMakeLists.txt. CI additionally runs through tests/sanitizer_gate.sh.
  add_compile_options(-fsanitize=address,undefined,float-cast-overflow -fno-omit-frame-pointer -fno-sanitize-recover=undefined,float-cast-overflow)
  add_link_options(-fsanitize=address,undefined,float-cast-overflow)
  # GCC's shared UBSan runtime ignores `log_path` beside ASan and writes to stderr only, so a finding in a child process whose output a test captures would reach no report file. The static runtime
  # honors it (measured with GCC 13; Clang's runtime is already static).
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    add_link_options(-static-libubsan)
  endif()
endif()

if(SEGARECOMP_FUZZ)
  add_compile_options(-fsanitize=fuzzer-no-link)
  add_link_options(-fsanitize=fuzzer-no-link)
endif()

function(segarecomp_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
    if(SEGARECOMP_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    if(SEGARECOMP_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()

# SEG-018-T002: the root is workspace orchestration only. Reusable libraries live
# under libs/, machine/platform products under platforms/, applications under
# apps/, and the test suite under tests/.
# CTest must be included before the subdirectories so that tests registered by apps/ (the launcher policy test) are not silently dropped.
include(CTest)
add_subdirectory(third_party/zlib)
add_subdirectory(third_party/luau)
add_subdirectory(libs)
add_subdirectory(platforms)
add_subdirectory(apps)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
