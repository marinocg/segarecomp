add_executable(segarecomp main.cpp build_command.cpp mod_set_build.cpp output_guard.cpp sega_cd_command.cpp sega_cd_build.cpp sega_cd_mod.cpp sega_cd_aot.cpp process_run.cpp sdl3_link.cpp patch_command.cpp mod_command.cpp mod_disc_command.cpp mod_run.cpp sound_gate.cpp luau_build.cpp saturn_command.cpp saturn_mod.cpp program_build.cpp s32x_command.cpp dreamcast_command.cpp)
find_package(Threads REQUIRED)
target_include_directories(segarecomp PRIVATE ${PROJECT_SOURCE_DIR}/libs/media/src)   # sound_gate.cpp reads the product's own status and run summaries with the strict closed-JSON reader
target_include_directories(segarecomp PRIVATE ${PROJECT_SOURCE_DIR}/platforms/sega-cd/runtime)   # SEG-154 (ADR 0366): scd_native_abi.h
target_include_directories(segarecomp PRIVATE ${PROJECT_SOURCE_DIR}/platforms)   # ADR 0431: dreamcast/disc.hpp
target_link_libraries(segarecomp PRIVATE segarecomp::media segarecomp::luau_host segarecomp::machine_genesis segarecomp::machine_genesis_z80 segarecomp::machine_genesis_z80_static segarecomp::machine_master_system segarecomp::machine_sega_cd
  segarecomp::codegen_c11_genesis segarecomp::codegen_c11_sh2 segarecomp::codegen_c11_sh4 segarecomp::codegen_c11_arm7 segarecomp::codegen_c11_m68k segarecomp::saturn_runtime segarecomp::runtime_32x segarecomp::legacy_compat Threads::Threads)
segarecomp_enable_warnings(segarecomp)

# SEG-137-T003 (ADR 0294): the bounded child of the trusted Luau compile step (metered allocator = the 256 MiB ceiling; the CLI's run_process kill = the 5 s limit). Must sit next to `segarecomp`.
add_executable(segarecomp-luau-compile luau_compile_main.cpp)
target_link_libraries(segarecomp-luau-compile PRIVATE segarecomp::luau_host)
segarecomp_enable_warnings(segarecomp-luau-compile)
add_dependencies(segarecomp segarecomp-luau-compile)
