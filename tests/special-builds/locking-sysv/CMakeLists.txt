cmake_minimum_required(VERSION 3.14)

# Special-build test configuration for the System V IPC locking
# (MDBX_LOCKING=5). See the comment in tests/special-builds/README.md and the
# canary test sources for the rationale.
project(libmdbx-locking-sysv C)
enable_testing()

set(LIBMDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
    CACHE PATH "Path to the libmdbx repository root")

# The library must be built from this repository with the System V IPC locking
# enabled, the probe-bus enabled (the collision test injects a colliding key
# via the ftok_key_collide FAULT site), and nothing else pulled in
# (no tests/tools/C++).
set(MDBX_LOCKING 5 CACHE STRING "Locking method" FORCE)
set(MDBX_PROBES ON CACHE BOOL "Enable probe-bus instrumentation" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Build tests" FORCE)
set(MDBX_ENABLE_TESTS OFF CACHE BOOL "Build MDBX tests" FORCE)
set(MDBX_BUILD_TOOLS OFF CACHE BOOL "Build MDBX tools" FORCE)
set(MDBX_BUILD_CXX OFF CACHE BOOL "Build MDBX C++ API" FORCE)
set(MDBX_BUILD_SHARED_LIBRARY OFF CACHE BOOL "Build shared library" FORCE)
set(MDBX_INSTALL_MANPAGES OFF CACHE BOOL "Install man-pages" FORCE)
set(MDBX_BUILD_MCP_MEMORY OFF CACHE BOOL "Build MCP shared-graph-memory" FORCE)

add_subdirectory(${LIBMDBX_SOURCE_DIR} mdbx-sdk)

add_executable(t_ftok-key-gh0080 issue_gh0080_ftok.c)
target_include_directories(t_ftok-key-gh0080 PRIVATE ${LIBMDBX_SOURCE_DIR})
target_link_libraries(t_ftok-key-gh0080 PRIVATE mdbx-static)
add_test(NAME ftok-key-gh0080 COMMAND t_ftok-key-gh0080)

# Regression test for the ftok() key collision defect: a colliding
# open of a live database must be refused instead of reclaiming (removing) the
# live semaphore set. The collision is injected via the ftok_key_collide FAULT
# site, so the probe-bus must be active at run time (MDBX_PROBES=1).
add_executable(t_ftok-collision-gh0080 issue_gh0080_collision.c)
target_include_directories(t_ftok-collision-gh0080 PRIVATE ${LIBMDBX_SOURCE_DIR})
target_link_libraries(t_ftok-collision-gh0080 PRIVATE mdbx-static)
add_test(NAME ftok-collision-gh0080 COMMAND t_ftok-collision-gh0080)
# APPEND, never a replacement: the unit-name export check flags any
# non-APPEND ENVIRONMENT set in tests/**/CMakeLists.txt
set_property(TEST ftok-collision-gh0080 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")

# Regression test for the reclaim path of the same defect: reopening a database
# whose semaphore set was left behind by a crashed owner must reclaim the stale
# set and succeed (otherwise a legitimate reopen would be a denial of service).
add_executable(t_lock-reclaim-gh0080 issue_gh0080_reclaim.c)
target_include_directories(t_lock-reclaim-gh0080 PRIVATE ${LIBMDBX_SOURCE_DIR})
target_link_libraries(t_lock-reclaim-gh0080 PRIVATE mdbx-static)
add_test(NAME lock-reclaim-gh0080 COMMAND t_lock-reclaim-gh0080)
# APPEND, never a replacement: the unit-name export check flags any
# non-APPEND ENVIRONMENT set in tests/**/CMakeLists.txt
set_property(TEST lock-reclaim-gh0080 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")

# Regression test for issue https://github.com/Mithril-mine/libmdbx-devel/issues/159: a database that is open but idle, whose last
# semop() owner process is dead, must not lose its semaphore set to a colliding
# open of another database. The signature-based ownership check (not the owner
# pid) is what protects it, so the probe-bus must be active at run time.
add_executable(t_idle-holder-gh0159 issue_gh0159_idle_holder.c)
target_include_directories(t_idle-holder-gh0159 PRIVATE ${LIBMDBX_SOURCE_DIR})
target_link_libraries(t_idle-holder-gh0159 PRIVATE mdbx-static)
add_test(NAME idle-holder-gh0159 COMMAND t_idle-holder-gh0159)
# APPEND, never a replacement: the unit-name export check flags any
# non-APPEND ENVIRONMENT set in tests/**/CMakeLists.txt
set_property(TEST idle-holder-gh0159 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")

# Regression test for issue 323: a signal delivered to a thread that waits for
# the write lock must not interrupt semop() into a fatal environment. The same
# source is built by tests/special-builds/locking-posix1988 for sem_wait().
add_executable(t_eintr-restart-gh0323 issue_gh0323_eintr.c)
target_include_directories(t_eintr-restart-gh0323 PRIVATE ${LIBMDBX_SOURCE_DIR})
target_link_libraries(t_eintr-restart-gh0323 PRIVATE mdbx-static)
add_test(NAME eintr-restart-gh0323 COMMAND t_eintr-restart-gh0323)
set_tests_properties(eintr-restart-gh0323 PROPERTIES TIMEOUT 60)
