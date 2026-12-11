# CMake integration for the shared-graph-memory Python module (dev-only).
#
# Included from the top-level CMakeLists.txt guarded by MDBX_BUILD_MCP_MEMORY
# inside a dist-cutoff region, so it never ships in the amalgamated dist/.
# Independent of MDBX_ENABLE_TESTS: the module builds its own host libmdbx
# (see tools/build_libmdbx.py) and runs a pytest suite via CTest fixtures.

find_package(Python3 COMPONENTS Interpreter)

if(Python3_FOUND AND MDBX_CAN_RUN_HOST_TESTS)
  # Fixture setup: build host libmdbx into mcp/_lib (idempotent).
  add_test(NAME mcp_prepare
           COMMAND ${CMAKE_COMMAND} -E env
                   PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}
                   ${Python3_EXECUTABLE}
                   ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_libmdbx.py
                   --src ${CMAKE_CURRENT_SOURCE_DIR}/../..
                   --build-dir ${CMAKE_CURRENT_BINARY_DIR}/_build-mcp-shared-graph-memory
                   --output ${CMAKE_CURRENT_SOURCE_DIR}/mcp/_lib)
  set_tests_properties(mcp_prepare PROPERTIES
                       FIXTURES_SETUP mcp_fixture
                       LABELS "mcp-shared-graph-memory"
                       TIMEOUT 600)

  # The actual module test-suite.
  # -rs: the short summary lists every skip with its reason - under the
  # ini's bare `-q` the skips (and the platform gates' causes) are
  # invisible in the CI log.
  # The in-test wall-clock budgets (the scanner's backtracking guard)
  # scale by the platform factor of the reference-calibration scheme
  # (tests/AGENTS.md, "Test timeouts" - the reference calibration +
  # platform scale scheme), exported to the pytest process via the
  # environment; the hard TIMEOUT is lifted by mdbx_scale_dir_test_timeouts()
  # below by the same factor - plus the scheme's memcheck x42, which lifts
  # the hard TIMEOUT only: the ci-mcp cells never run under valgrind, and a
  # local `make test-memcheck` (which does drive this suite under valgrind
  # when the module is enabled) cannot be seen from Python - valgrind's
  # RUNNING_ON_VALGRIND is a compiled client request, so the in-test budgets
  # do not take the x42 leg (the budget helper carries the same caveat).
  mdbx_test_timeout_scale_factor(MDBX_MCP_TEST_TIMEOUT_SCALE)
  add_test(NAME mcp_pytest
           COMMAND ${CMAKE_COMMAND} -E env
                   PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}
                   ${Python3_EXECUTABLE} -m pytest -rs
                   ${CMAKE_CURRENT_SOURCE_DIR}/tests/)
  set_tests_properties(mcp_pytest PROPERTIES
                       FIXTURES_REQUIRED mcp_fixture
                       ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR};MALLOC_CHECK_=7;MALLOC_PERTURB_=42;MDBX_TEST_TIMEOUT_SCALE=${MDBX_MCP_TEST_TIMEOUT_SCALE}"
                       LABELS "mcp-shared-graph-memory"
                       TIMEOUT 600)
  mdbx_scale_dir_test_timeouts()
else()
  if(NOT Python3_FOUND)
    message(WARNING "shared-graph-memory: Python3 not found, mcp-shared-graph-memory tests skipped")
  elseif(NOT MDBX_CAN_RUN_HOST_TESTS)
    message(WARNING "shared-graph-memory: cannot run tests in host environment (cross-compile without emulator), mcp-shared-graph-memory tests skipped")
  endif()
endif()

# Convenient build target (e.g. `cmake --build <dir> --target mcp_prepare`)
# even when ctest fixtures are not exercised.
if(Python3_FOUND)
  add_custom_target(mcp_prepare
                    COMMAND ${CMAKE_COMMAND} -E env
                            PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}
                            ${Python3_EXECUTABLE}
                            ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_libmdbx.py
                            --src ${CMAKE_CURRENT_SOURCE_DIR}/../..
                            --build-dir ${CMAKE_CURRENT_BINARY_DIR}/_build-mcp-shared-graph-memory
                            --output ${CMAKE_CURRENT_SOURCE_DIR}/mcp/_lib)
endif()