# The Dreamcast machine (experimental). A generated program supplies `sh4_image` at link time.
add_library(segarecomp_runtime_dreamcast STATIC cpu.c machine.c firmware.c video.c)
add_library(segarecomp::runtime_dreamcast ALIAS segarecomp_runtime_dreamcast)
set_target_properties(segarecomp_runtime_dreamcast PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(segarecomp_runtime_dreamcast PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
if(NOT MSVC)
  target_link_libraries(segarecomp_runtime_dreamcast PUBLIC m)
endif()
segarecomp_enable_warnings(segarecomp_runtime_dreamcast)

add_executable(dreamcast-aot aot.cpp)
target_link_libraries(dreamcast-aot PRIVATE segarecomp::media segarecomp::codegen_c11_sh4)
segarecomp_enable_warnings(dreamcast-aot)

# The generated program's `main`, compile-checked on every host.
add_library(segarecomp_runner_dreamcast_check OBJECT runner.cpp)
target_link_libraries(segarecomp_runner_dreamcast_check PRIVATE segarecomp::runtime_dreamcast segarecomp::media)
segarecomp_enable_warnings(segarecomp_runner_dreamcast_check)

set(DREAMCAST_PROGRAM "" CACHE PATH "Folder of the C11 files dreamcast-aot wrote")
if(DREAMCAST_PROGRAM)
  file(GLOB DREAMCAST_UNITS CONFIGURE_DEPENDS "${DREAMCAST_PROGRAM}/program_*.c")
  add_executable(dreamcast-headless runner.cpp ${DREAMCAST_UNITS})
  target_link_libraries(dreamcast-headless PRIVATE segarecomp::runtime_dreamcast segarecomp::media)
  if(NOT MSVC)
    set_source_files_properties(${DREAMCAST_UNITS} PROPERTIES COMPILE_OPTIONS "-O1;-ffp-contract=off;-frounding-math")
  endif()
endif()
