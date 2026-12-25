cmake_minimum_required(VERSION 3.14)

# Special-build test configuration for the non-C11 atomic fallbacks:
# the library is built with C11 atomics disabled (via __STDC_NO_ATOMICS__),
# so all atomic-like operations run the emulated paths with the fallback
# fences. See the comment in tests/special-builds/README.md and
# https://github.com/Mithril-mine/libmdbx-devel/issues/361 for the rationale.
project(libmdbx-c11-atomics-off C CXX)
enable_testing()

set(LIBMDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
    CACHE PATH "Path to the libmdbx repository root")

# The library must be built from this repository with C11 atomics disabled,
# and nothing else pulled in (no tests/tools/C++-API). The gtest units are
# C++ (tests/AGENTS.md, "Converting a legacy unit to the gtest family"): the
# language is enabled for them, while the library's C++ API stays off.
add_compile_options(-D__STDC_NO_ATOMICS__)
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

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# Regression test for issue https://github.com/Mithril-mine/libmdbx-devel/issues/361: with C11 atomics disabled, the emulated
# atomic loads must apply the acquire fence after the read (and the emulated
# stores the release fence before the write), otherwise a reader can observe
# a published sequence number with a stale payload on weakly-ordered CPUs.
# The unit's subject (publication-gh0361.c) exercises the library's own
# emulated atomic helpers (src/atomics-ops.h) directly - it stays C, since
# those helpers are C-only, and is compiled with the same options as the
# library; the gtest harness owns the verdict.
add_special_gtest(publication-gh0361 TIMEOUT 30 LIBS Threads::Threads
                  INCLUDES ${LIBMDBX_SOURCE_DIR}/src
                  SOURCE publication-gh0361.c++ publication-gh0361.c)
