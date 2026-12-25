cmake_minimum_required(VERSION 3.14)

# Special-build test configuration for the raw fallocate() branch of
# osal_fsetsize(), which the test reaches through a FAULT site of the probe-bus.
# The branch is compiled whenever the C headers define FALLOC_FL_KEEP_SIZE
# (issue 330), so the test also fails when it is not compiled. See
# tests/special-builds/README.md and the test source for the rationale.
project(libmdbx-fallocate-range C CXX)
enable_testing()

set(LIBMDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
    CACHE PATH "Path to the libmdbx repository root")

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "The fallocate-range special build is Linux-only")
endif()

# The library must be built from this repository with the probe-bus enabled
# (the test makes fallocate() fail via the fsetsize_fallocate_errno FAULT site)
# and nothing else pulled in (no tests/tools/C++-API). The gtest units are
# C++ (tests/AGENTS.md, "Converting a legacy unit to the gtest family"): the
# language is enabled for them, while the library's C++ API stays off.
set(MDBX_PROBES ON CACHE BOOL "Enable probe-bus instrumentation" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Build tests" FORCE)
set(MDBX_ENABLE_TESTS OFF CACHE BOOL "Build MDBX tests" FORCE)
set(MDBX_BUILD_TOOLS OFF CACHE BOOL "Build MDBX tools" FORCE)
set(MDBX_BUILD_CXX OFF CACHE BOOL "Build MDBX C++ API" FORCE)
set(MDBX_BUILD_SHARED_LIBRARY OFF CACHE BOOL "Build shared library" FORCE)
set(MDBX_INSTALL_MANPAGES OFF CACHE BOOL "Install man-pages" FORCE)
set(MDBX_BUILD_MCP_MEMORY OFF CACHE BOOL "Build MCP shared-graph-memory" FORCE)

# The gtest units: C++17 (GoogleTest 1.15+ requires it).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(${LIBMDBX_SOURCE_DIR} mdbx-sdk)

# GoogleTest for the units, provisioned the same way cmake/testing.cmake
# provisions it for the main tests tree (see gtest-provision.cmake).
include(${CMAKE_CURRENT_LIST_DIR}/../gtest-provision.cmake)

# Regression test for issue 320: a failed fallocate() must be reported by
# osal_fsetsize() (EIO, ENOSPC), while "not supported" is still ignored.
# The FAULT site is reached through the probe-bus, so MDBX_PROBES must be
# defined for the unit's TU and active at run time.
add_special_gtest(fallocate-copy-gh0320 TIMEOUT 30 PROBES)
# APPEND, never a replacement: the unit-name export check flags any
# non-APPEND ENVIRONMENT set in tests/**/CMakeLists.txt
set_property(TEST fallocate-copy-gh0320 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
