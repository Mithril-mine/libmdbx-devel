cmake_minimum_required(VERSION 3.14)

# Special-build test configuration for the POSIX-1988 semaphore locking
# (MDBX_LOCKING=1988), the default on FreeBSD, NetBSD, Solaris and others.
# See tests/special-builds/README.md.
project(libmdbx-locking-posix1988 C CXX)
enable_testing()

set(LIBMDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
    CACHE PATH "Path to the libmdbx repository root")

# The library must be built from this repository with the POSIX-1988
# semaphore locking enabled and nothing else pulled in (no tests/tools/C++-API).
# The gtest units are C++ (tests/AGENTS.md, "Converting a legacy unit to the
# gtest family"): the language is enabled for them, while the library's
# C++ API stays off.
set(MDBX_LOCKING 1988 CACHE STRING "Locking method" FORCE)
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

# Regression test for issue 323: a signal delivered to a thread that waits for
# the write lock must not interrupt sem_wait() into a fatal environment. The
# source is shared with tests/special-builds/locking-sysv, which covers semop().
add_special_gtest(eintr-restart-gh0323 TIMEOUT 30 SOURCE ../locking-sysv/eintr-restart-gh0323.c++)
