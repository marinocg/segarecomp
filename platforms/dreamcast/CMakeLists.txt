# The Dreamcast machine (experimental). A generated program supplies `sh4_image` at link time.
add_library(segarecomp_runtime_dreamcast STATIC arm7.c cpu.c firmware.c machine.c sound.c synth.c video.c raster.c)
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

if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  find_package(SDL3 REQUIRED CONFIG)
  # The same `main` with its window.
  add_library(segarecomp_viewer_dreamcast_check OBJECT runner.cpp)
  target_compile_definitions(segarecomp_viewer_dreamcast_check PRIVATE DREAMCAST_DISPLAY)
  target_link_libraries(segarecomp_viewer_dreamcast_check PRIVATE segarecomp::runtime_dreamcast segarecomp::media segarecomp::viewer_host)
  segarecomp_enable_warnings(segarecomp_viewer_dreamcast_check)
  if(BUILD_TESTING)
    # Both draw on the graphics processor only where there is one; the rest is checked everywhere (ADR 0429).
    foreach(name IN ITEMS dreamcast_display_test dreamcast_hardware_test)
      add_executable(${name} ${PROJECT_SOURCE_DIR}/tests/${name}.cpp)
      target_link_libraries(${name} PRIVATE segarecomp::runtime_dreamcast segarecomp::viewer_host)
      segarecomp_enable_warnings(${name})
      add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
      set_property(TEST ${name} APPEND PROPERTY LABELS full fast)
      set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT "SEGARECOMP_SCREENSHOT_DIR=${CMAKE_CURRENT_BINARY_DIR}")
    endforeach()
  endif()
endif()
