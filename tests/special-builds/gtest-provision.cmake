# Provision GoogleTest for the special-builds subprojects, the same way the
# main tree's cmake/testing.cmake does it for the tests tree: an installed
# GTest package when one is present, otherwise the googletest sources looked
# up at the conventional locations (${gtest_paths}, ${CMAKE_BINARY_DIR}/
# googletest-src), otherwise downloaded by the repository's own
# cmake/googletest-download.cmake.in and added as the googletest subproject.
#
# The subprojects cannot include cmake/testing.cmake itself: it is written for
# the library build (the tests tree, TOOL_MDBX_LIB, the timeout manifest and
# the shared test-env/PCH machinery of the main suite), while a special build
# pulls the SDK with BUILD_TESTING=OFF and registers a handful of its own
# units. This file carries the provisioning part alone.
#
# Inputs:  LIBMDBX_SOURCE_DIR - the libmdbx repository root (the SDK source);
#          CMAKE_CXX_STANDARD should be set by the caller before the
#          add_subdirectory() below (the googletest build picks it up).
# Outputs: SPECIAL_GTEST_LIBRARIES     - the libraries to target_link_libraries();
#          SPECIAL_GTEST_INCLUDE_DIRS  - the include directories (empty when
#                                        the targets carry their own).
#
# The units get the plain googletest main (gtest_main): the shared main of the
# main suite (tests/ut/test-env.c++ with the ci_runtime_limiter) is out of
# scope here, so the GTEST_RUNTIME_LIMIT soft deadline does not reach the
# special-builds units - their CTest TIMEOUT is the only cap.

if(GTest_FOUND OR GTEST_FOUND)
  # The installed package: link its targets (they carry the include dirs).
  set(SPECIAL_GTEST_LIBRARIES GTest::gtest_main GTest::gtest)
  set(SPECIAL_GTEST_INCLUDE_DIRS "")
else()
  if(NOT DEFINED BUILD_GTEST)
    set(BUILD_GTEST
        ON
        CACHE BOOL "Builds the googletest subproject")
  endif()
  if(NOT DEFINED BUILD_GMOCK)
    set(BUILD_GMOCK
        OFF
        CACHE BOOL "Builds the googlemock subproject")
  endif()
  if(NOT DEFINED INSTALL_GTEST)
    set(INSTALL_GTEST
        OFF
        CACHE BOOL "Enable installation of googletest")
  endif()
  if(NOT gtest_paths)
    set(gtest_paths /usr/src /usr/local /usr/local/src)
  endif()

  find_path(
    gtest_root
    NAMES CMakeLists.txt
    PATHS ${gtest_paths} "${CMAKE_BINARY_DIR}/googletest-src"
    PATH_SUFFIXES googletest/googletest gtest/googletest gtest
    NO_DEFAULT_PATH NO_CMAKE_PATH)

  if(NOT gtest_root)
    if(NOT DEFINED GTEST_CLONE_TAG)
      set(GTEST_CLONE_TAG "main")
    endif()
    if(NOT DEFINED GTEST_CLONE_URL)
      set(GTEST_CLONE_URL https://github.com/google/googletest.git)
    endif()
    message(STATUS "Not found GoogleTest sources, downloading it (GTEST_CLONE_URL: ${GTEST_CLONE_URL}, GTEST_CLONE_TAG: ${GTEST_CLONE_TAG})...")
    configure_file(${LIBMDBX_SOURCE_DIR}/cmake/googletest-download.cmake.in
                   ${CMAKE_BINARY_DIR}/googletest-download/CMakeLists.txt)
    execute_process(
      COMMAND ${CMAKE_COMMAND} -G "${CMAKE_GENERATOR}" .
      RESULT_VARIABLE result
      WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/googletest-download)
    if(result)
      message(FATAL_ERROR "Prepare step for GoogleTest failed: ${result}")
    endif()
    execute_process(
      COMMAND ${CMAKE_COMMAND} --build .
      RESULT_VARIABLE result
      WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/googletest-download)
    if(result)
      message(FATAL_ERROR "Download step for GoogleTest failed: ${result}")
    endif()
    set(gtest_root "${CMAKE_BINARY_DIR}/googletest-src")
  else()
    message(STATUS "Found GoogleTest sources at ${gtest_root}")
  endif()

  get_filename_component(gtest_root "${gtest_root}" REALPATH)
  if(EXISTS "${gtest_root}/../googlemock/CMakeLists.txt" AND EXISTS "${gtest_root}/../CMakeLists.txt")
    get_filename_component(gtest_root "${gtest_root}/.." ABSOLUTE)
  endif()

  # Prevent overriding the parent project's compiler/linker settings on Windows
  set(gtest_force_shared_crt
      ON
      CACHE BOOL "" FORCE)

  add_subdirectory(${gtest_root} ${CMAKE_BINARY_DIR}/googletest-build EXCLUDE_FROM_ALL)
  set(SPECIAL_GTEST_LIBRARIES gtest_main gtest)
  set(SPECIAL_GTEST_INCLUDE_DIRS "")
endif()

# Registers one gtest unit of the special build: the same shape the
# add_gtest() helper gives the main tree's units (tests/AGENTS.md, "The test
# machinery": add_ut()), trimmed to what a standalone subproject needs.
# The TIMEOUT is explicit per unit - the shared tests/test-timeouts.cmake
# manifest does not reach the subprojects, and the ~3x-reference-calibration
# rules of tests/AGENTS.md ("Test timeouts") still hold. PROBES defines
# MDBX_PROBES for the unit's TU, so tests/ut/probe-ctl.h++ compiles in
# (the probe-bus FAULT sites of the unit); the run-time MDBX_PROBES=1 export
# stays at the call site, APPENDed like every ENVIRONMENT entry.
function(add_special_gtest name)
  set(options PROBES)
  set(oneValueArgs TIMEOUT)
  set(multiValueArgs LIBS INCLUDES SOURCE)
  cmake_parse_arguments(params "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
  if(params_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "Unknown keywords given to add_special_gtest(): \"${params_UNPARSED_ARGUMENTS}\".")
  endif()
  if(NOT params_SOURCE)
    set(params_SOURCE ${name}.c++)
  endif()
  if(NOT params_TIMEOUT)
    message(FATAL_ERROR "add_special_gtest(${name}): no TIMEOUT - pass TIMEOUT <seconds>"
              " (~3x the runtime in the slowest configuration, see tests/AGENTS.md, \"Test timeouts\")")
  endif()

  add_executable(t_${name} ${params_SOURCE})
  target_include_directories(t_${name} PRIVATE ${LIBMDBX_SOURCE_DIR} ${LIBMDBX_SOURCE_DIR}/tests/support
                                               ${params_INCLUDES})
  target_link_libraries(t_${name} PRIVATE mdbx-static ${SPECIAL_GTEST_LIBRARIES} ${params_LIBS})
  if(params_PROBES)
    target_compile_definitions(t_${name} PRIVATE MDBX_PROBES)
  endif()
  add_test(NAME ${name} COMMAND t_${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
endfunction()
