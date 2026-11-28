macro(add_durability_test)
  add_gtest(${ARGV} PREFIX "durability_" LABELS "ut;ut.durability")
endmacro(add_durability_test)

# The crash-storm (the durability test program, issue #564): the multi-
# writer forked victims and the kill-rule; the fork-based victim requires
# fork(), so the corpus is POSIX-only, the same gating as the crash-window
# matrix and the dead-writer recovery matrix registered in tests/CMakeLists.txt.
if(NOT WIN32)
  # The runtime MDBX_PROBES=1 activation for the forked children stays here
  # (the command-line definition is fine now: the unit no longer pulls
  # config-cmake.h through src/essentials.h - issue #519 stage 7).
  add_durability_test(crash-storm SOURCE "crash-storm.c++")
  if(MDBX_PROBES)
    # APPEND: the exported MDBX_TEST_TIMEOUT_SCALE (and the PATH on Windows
    # setups) must survive, the same as the other (re)defining callers.
    set_property(TEST crash-storm APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
  endif()
endif()

# Scale the registered tests' TIMEOUTs by the platform/configuration factor
# (see cmake/test-timeout-scale.cmake).
mdbx_scale_dir_test_timeouts()
