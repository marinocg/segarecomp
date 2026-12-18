# Generation-time Sega CD composition (ADR 0126/0128): boot-image producer over libs/media disc ingestion, and the emission of the
# two-processor generated-native program over the generic M68K lowering. It depends on no other machine's code.
add_library(segarecomp_machine_sega_cd
  src/boot_images.cpp
  src/boot_contract.cpp
  src/modules.cpp
  src/loader_scan.cpp
  src/selective_admission.cpp
  src/program.cpp
  src/emit_shared.cpp
  src/bios_profile.cpp
  src/epoch_recipe.cpp
  src/source_resolve.cpp
  src/relocation.cpp
  src/producer_scan.cpp
  src/dynamic_body.cpp
  src/file_candidates.cpp
  src/dynamic_images.cpp
  src/file_first.cpp
  src/firmware_profiles.cpp
)
add_library(segarecomp::machine_sega_cd ALIAS segarecomp_machine_sega_cd)
target_link_libraries(segarecomp_machine_sega_cd PUBLIC segarecomp::media segarecomp::recompiler segarecomp::codegen_c11_m68k)
find_package(Threads REQUIRED)
target_link_libraries(segarecomp_machine_sega_cd PRIVATE Threads::Threads)   # SEG-100: the dynamic images' derivation and the candidate census use worker threads
target_include_directories(segarecomp_machine_sega_cd PUBLIC include)
target_include_directories(segarecomp_machine_sega_cd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../runtime)   # SEG-154 (ADR 0366): scd_native_abi.h (the native firmware's entry ABI, shared with the runtime)
segarecomp_enable_warnings(segarecomp_machine_sega_cd)
