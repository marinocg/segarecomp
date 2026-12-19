add_library(saturn_runtime STATIC machine.c cache.c chip.c cd.c scu.c video.c headless.c)
add_library(segarecomp::saturn_runtime ALIAS saturn_runtime)
target_compile_features(saturn_runtime PUBLIC c_std_11)
target_include_directories(saturn_runtime PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/libs/codegen/c11/include)
segarecomp_enable_warnings(saturn_runtime)

add_executable(saturn-aot aot.cpp)
target_link_libraries(saturn-aot PRIVATE segarecomp::media segarecomp::codegen_c11_sh2)
segarecomp_enable_warnings(saturn-aot)

# A generated image set supplies the one SH-2 dispatcher at link time.
set(SATURN_PROGRAM "" CACHE FILEPATH "C11 output from saturn-aot")
if(SATURN_PROGRAM)
  add_executable(saturn-headless runner.cpp "${SATURN_PROGRAM}")
  target_link_libraries(saturn-headless PRIVATE saturn_runtime segarecomp::media)
endif()
