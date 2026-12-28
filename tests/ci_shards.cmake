# CI sharding: every hermetic test (label `full`, which contains `fast`) gets exactly one `shard-N` label so that CI can build once per
# matrix job and run `ctest -L ^shard-N$`; the union of the shards is the `full` tier, with no test dropped or duplicated.
#
# The assignment is a deterministic longest-processing-time greedy balance: tests are taken in descending estimated cost (ties by name)
# and each goes to the currently least loaded shard (ties to the lowest number). A test missing from the cost table gets
# SEGARECOMP_CI_DEFAULT_COST and is still assigned, so a new test can never be skipped by CI. The estimate is also the CTest COST
# property, which makes `ctest -j` start the longest tests first within a shard.
#
# The costs (ci_test_costs.cmake) are the measured durations on the slowest host, Linux with GCC. They only steer the balance: the guard test
# (ci_shard_guard_test.py) fails if a shard's estimate exceeds SEGARECOMP_CI_SHARD_BUDGET_SECONDS or a single test exceeds
# SEGARECOMP_CI_MAX_TEST_SECONDS (split such a test: no job can finish before its longest test does).
#
# Shard count: the shards are the unit of balance, not of scheduling. Every host runs shards j, j+J, ... in job j of its J jobs, so the number of
# jobs per host is a workflow decision. 60 is divisible by the job counts in use (6 on Linux, 5 on Windows, 4 on macOS), which gives every
# job of a host the same number of shards.
set(SEGARECOMP_CI_SHARD_COUNT 60)
if(SEGARECOMP_ENABLE_SDL3_VIEWER)
  # This configuration also registers the viewer and launcher suites, which CI selects by name and never by shard.
  set(SEGARECOMP_CI_SHARD_BUDGET_SECONDS 900)
  set(SEGARECOMP_CI_MAX_TEST_SECONDS 900)
else()
  set(SEGARECOMP_CI_SHARD_BUDGET_SECONDS 600)   # ~430 s expected
  set(SEGARECOMP_CI_MAX_TEST_SECONDS 600)
endif()
set(SEGARECOMP_CI_DEFAULT_COST 3)
# Every shorter `full` test is also labelled `quick`: what a pull request runs on Windows and macOS (most of the tests, a small part of the time).
set(SEGARECOMP_CI_QUICK_SECONDS 30)
# A test that takes longer than this is not `fast`, whatever label its registration asks for: it runs in `full` only.
set(SEGARECOMP_CI_FAST_SECONDS 60)
include(${CMAKE_CURRENT_SOURCE_DIR}/ci_test_costs.cmake)

# The guard runs inside the shard it is assigned to (it only lists tests, so it is cheap) and must exist before the partition below.
add_test(NAME ci_shard_guard_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ci_shard_guard_test.py
  ${CMAKE_CTEST_COMMAND} ${CMAKE_BINARY_DIR} ${PROJECT_SOURCE_DIR} ${SEGARECOMP_CI_SHARD_COUNT}
  ${SEGARECOMP_CI_SHARD_BUDGET_SECONDS} ${SEGARECOMP_CI_MAX_TEST_SECONDS})
set_property(TEST ci_shard_guard_test APPEND PROPERTY LABELS full fast)
set_property(TEST ci_shard_guard_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")

foreach(_entry IN LISTS SEGARECOMP_CI_TEST_COSTS)
  string(REGEX MATCH "^([^=]+)=([0-9]+)$" _m "${_entry}")
  if(NOT _m)
    message(FATAL_ERROR "ci_shards.cmake: malformed cost entry '${_entry}'")
  endif()
  set(_segarecomp_cost_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
endforeach()

# Every directory's tests take part: the SDL3 viewer and launcher suites (libs/viewer, apps/segarecomp-launcher) register their tests in their
# own directories, and a directory-scoped scan would silently leave them unsharded (the guard test then fails the SDL3-enabled configuration).
# Assigning a label or cost to a test of another directory needs CMake 3.28's `set_property(TEST ... DIRECTORY ...)`.
function(_segarecomp_collect_tests dir out)
  get_property(_own DIRECTORY ${dir} PROPERTY TESTS)
  set(_acc)
  foreach(_t IN LISTS _own)
    list(APPEND _acc "${dir}|${_t}")
  endforeach()
  get_property(_subs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
  foreach(_s IN LISTS _subs)
    _segarecomp_collect_tests(${_s} _sub_acc)
    list(APPEND _acc ${_sub_acc})
  endforeach()
  set(${out} "${_acc}" PARENT_SCOPE)
endfunction()
_segarecomp_collect_tests("${PROJECT_SOURCE_DIR}" _segarecomp_ci_all_entries)
set(_segarecomp_ci_all_tests)
foreach(_e IN LISTS _segarecomp_ci_all_entries)
  string(REGEX MATCH "^(.*)\\|(.*)$" _m "${_e}")
  set(_dir_of_${CMAKE_MATCH_2} "${CMAKE_MATCH_1}")
  list(APPEND _segarecomp_ci_all_tests "${CMAKE_MATCH_2}")
  if(NOT "${CMAKE_MATCH_1}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}" AND CMAKE_VERSION VERSION_LESS 3.28)
    message(FATAL_ERROR "ci_shards.cmake: test ${CMAKE_MATCH_2} (${CMAKE_MATCH_1}) is registered outside tests/; labelling it for CI shards needs CMake >= 3.28")
  endif()
endforeach()

# SEG-144-T001: a test that cannot run on this host exits 77 and CTest reports it as "Skipped" (listed in the summary as not run), never as passed. One rule for every test of every directory.
foreach(_t IN LISTS _segarecomp_ci_all_tests)
  set(_dir_arg)
  if(NOT "${_dir_of_${_t}}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}")
    set(_dir_arg DIRECTORY "${_dir_of_${_t}}")
  endif()
  set_property(TEST ${_t} ${_dir_arg} PROPERTY SKIP_RETURN_CODE 77)
endforeach()

# Sort key: the cost zero-padded so that a string sort is a numeric sort; the name breaks ties deterministically.
set(_segarecomp_ci_keys)
foreach(_t IN LISTS _segarecomp_ci_all_tests)
  set(_dir_arg)
  if(NOT "${_dir_of_${_t}}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}")
    set(_dir_arg DIRECTORY "${_dir_of_${_t}}")
  endif()
  get_property(_labels TEST ${_t} ${_dir_arg} PROPERTY LABELS)
  if("full" IN_LIST _labels)
    if(DEFINED _segarecomp_cost_${_t})
      set(_cost ${_segarecomp_cost_${_t}})
    else()
      set(_cost ${SEGARECOMP_CI_DEFAULT_COST})
    endif()
    string(LENGTH "${_cost}" _len)
    math(EXPR _pad "6 - ${_len}")
    string(REPEAT "0" ${_pad} _zeros)
    list(APPEND _segarecomp_ci_keys "${_zeros}${_cost}:${_t}")
  endif()
endforeach()
list(SORT _segarecomp_ci_keys COMPARE STRING ORDER DESCENDING)

foreach(_n RANGE 1 ${SEGARECOMP_CI_SHARD_COUNT})
  set(_segarecomp_ci_load_${_n} 0)
endforeach()
foreach(_key IN LISTS _segarecomp_ci_keys)
  string(REGEX MATCH "^([0-9]+):(.+)$" _m "${_key}")
  math(EXPR _cost "${CMAKE_MATCH_1}")  # drops the zero padding
  set(_t "${CMAKE_MATCH_2}")
  set(_best 1)
  foreach(_n RANGE 2 ${SEGARECOMP_CI_SHARD_COUNT})
    if(_segarecomp_ci_load_${_n} LESS _segarecomp_ci_load_${_best})
      set(_best ${_n})
    endif()
  endforeach()
  math(EXPR _segarecomp_ci_load_${_best} "${_segarecomp_ci_load_${_best}} + ${_cost}")
  set(_dir_arg)
  if(NOT "${_dir_of_${_t}}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}")
    set(_dir_arg DIRECTORY "${_dir_of_${_t}}")
  endif()
  set_property(TEST ${_t} ${_dir_arg} APPEND PROPERTY LABELS shard-${_best})
  set_property(TEST ${_t} ${_dir_arg} PROPERTY COST ${_cost})
  if(_cost LESS SEGARECOMP_CI_QUICK_SECONDS)
    set_property(TEST ${_t} ${_dir_arg} APPEND PROPERTY LABELS quick)
  endif()
  if(_cost GREATER SEGARECOMP_CI_FAST_SECONDS)
    get_property(_labels TEST ${_t} ${_dir_arg} PROPERTY LABELS)
    list(REMOVE_ITEM _labels fast)
    set_property(TEST ${_t} ${_dir_arg} PROPERTY LABELS ${_labels})
  endif()
endforeach()

