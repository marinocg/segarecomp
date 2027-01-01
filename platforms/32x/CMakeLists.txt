# The 32X machine (ADR 0421). A generated program supplies `s32x_compiled`, the SH-2 dispatcher and the sound processor's registry at link time.
add_library(segarecomp_runtime_32x STATIC machine.c cpu.c chip.c adapter.c video.c pwm.c sound.c state.c ${PROJECT_SOURCE_DIR}/platforms/genesis/runtime/genesis_snapshot.c)
target_compile_definitions(segarecomp_runtime_32x PRIVATE SEGARECOMP_GENESIS_SOUND) # the snapshot with its sound part
add_library(segarecomp::runtime_32x ALIAS segarecomp_runtime_32x)
set_target_properties(segarecomp_runtime_32x PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(segarecomp_runtime_32x PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
target_link_libraries(segarecomp_runtime_32x PUBLIC segarecomp::runtime_genesis segarecomp::runtime_genesis_z80 segarecomp::runtime_genesis_audio
  segarecomp::device_psg segarecomp::device_ym2612)
segarecomp_enable_warnings(segarecomp_runtime_32x)

# The generated program's `main`, compile-checked on every host.
add_library(segarecomp_runner_32x_check OBJECT runner.cpp)
target_link_libraries(segarecomp_runner_32x_check PRIVATE segarecomp::runtime_32x segarecomp::media)
segarecomp_enable_warnings(segarecomp_runner_32x_check)
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  find_package(SDL3 REQUIRED CONFIG)
  add_library(segarecomp_viewer_32x_check OBJECT runner.cpp)
  target_compile_definitions(segarecomp_viewer_32x_check PRIVATE S32X_DISPLAY)
  target_link_libraries(segarecomp_viewer_32x_check PRIVATE segarecomp::runtime_32x segarecomp::media segarecomp::viewer_host SDL3::SDL3)
  segarecomp_enable_warnings(segarecomp_viewer_32x_check)
endif()
