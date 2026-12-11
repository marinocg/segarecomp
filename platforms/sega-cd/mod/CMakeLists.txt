# SEG-148-T005 (ADR 0329): the Sega CD mod phase scheduler. A generated program links these sources (with the host, the verified artifact and the provider) only when it is built with a mod; this target
# compiles the scheduler under the project warning set for the unit and conformance tests.
add_library(segarecomp_runtime_sega_cd_mod STATIC scd_mod_scheduler.c)
add_library(segarecomp::runtime_sega_cd_mod ALIAS segarecomp_runtime_sega_cd_mod)
set_target_properties(segarecomp_runtime_sega_cd_mod PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_include_directories(segarecomp_runtime_sega_cd_mod PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/platforms/sega-cd/sdk ${PROJECT_SOURCE_DIR}/platforms/sdk ${PROJECT_SOURCE_DIR}/platforms/genesis/sdk)
target_link_libraries(segarecomp_runtime_sega_cd_mod PUBLIC segarecomp::runtime_sega_cd)
segarecomp_enable_warnings(segarecomp_runtime_sega_cd_mod)
