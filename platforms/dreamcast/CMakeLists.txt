# The Dreamcast machine (experimental). A generated program supplies `sh4_image` at link time.
add_library(segarecomp_runtime_dreamcast STATIC arm7.c cpu.c firmware.c machine.c sound.c synth.c video.c)
add_library(segarecomp::runtime_dreamcast ALIAS segarecomp_runtime_dreamcast)
set_target_properties(segarecomp_runtime_dreamcast PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(segarecomp_runtime_dreamcast PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
if(NOT MSVC)
  target_link_libraries(segarecomp_runtime_dreamcast PUBLIC m)
endif()
segarecomp_enable_warnings(segarecomp_runtime_dreamcast)

# The generated program's `main`, compile-checked on every host.
add_library(segarecomp_runner_dreamcast_check OBJECT runner.cpp)
target_link_libraries(segarecomp_runner_dreamcast_check PRIVATE segarecomp::runtime_dreamcast segarecomp::media)
segarecomp_enable_warnings(segarecomp_runner_dreamcast_check)
