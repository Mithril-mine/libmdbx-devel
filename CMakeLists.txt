# Copyright (c) 2020-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> ###############################################
# SPDX-License-Identifier: Apache-2.0
#
# libmdbx (aka MDBX) is an extremely fast, compact, powerful, embeddedable, transactional key-value storage engine with
# open-source code. MDBX has a specific set of properties and capabilities, focused on creating unique lightweight
# solutions.  Please visit https://libmdbx.dqdkfa.ru for more information, changelog, documentation, C++ API description
# and links to the original git repo with the source code.  Questions, feedback and suggestions are welcome to the
# Telegram' group https://t.me/libmdbx, MAX' chat https://max.ru/join/dKckvyuARxp1vRK-wnPur8zYCEkbR3OUOmpPWkWxp78.
#
# The libmdbx code will forever remain open and with high-quality free support, as far as the life circumstances of the
# project participants allow. Donations are welcome to ETH `0xD104d8f8B2dC312aaD74899F83EBf3EEBDC1EA3A`, BTC
# `bc1qzvl9uegf2ea6cwlytnanrscyv8snwsvrc0xfsu`, SOL `FTCTgbHajoLVZGr8aEFWMzx3NDMyS5wXJgfeMTmJznRi`. Всё будет хорошо!
#
# The next version is under active non-public development and will be released as MithrilDB and libmithrildb for
# libraries & packages. Admittedly mythical Mithril is resembling silver but being stronger and lighter than steel.
# Therefore MithrilDB is rightly relevant name. MithrilDB will be radically different from libmdbx by the new database
# format and API based on C++20. The goal of this revolution is to provide a clearer and robust API, add more features
# and new valuable properties.

if(CMAKE_VERSION VERSION_LESS 3.8.2)
  cmake_minimum_required(VERSION 3.0.2)
elseif(CMAKE_VERSION VERSION_LESS 3.12)
  cmake_minimum_required(VERSION 3.8.2)
else()
  cmake_minimum_required(VERSION 3.12)
endif()

cmake_policy(PUSH)
cmake_policy(VERSION ${CMAKE_MINIMUM_REQUIRED_VERSION})
if(NOT CMAKE_VERSION VERSION_LESS 3.21)
  cmake_policy(SET CMP0126 NEW)
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.17)
  cmake_policy(SET CMP0102 NEW)
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.15)
  cmake_policy(SET CMP0091 NEW)
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.13)
  cmake_policy(SET CMP0077 NEW)
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.12)
  cmake_policy(SET CMP0075 NEW)
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.9)
  cmake_policy(SET CMP0068 NEW)
  cmake_policy(SET CMP0069 NEW)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT CMAKE_INTERPROCEDURAL_OPTIMIZATION_AVAILABLE)
else()
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_AVAILABLE FALSE)
endif()

cmake_policy(SET CMP0054 NEW)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION.json"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/COPYRIGHT"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/CONTRIBUTING.md"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/FUNDING.json"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/GNUmakefile"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.c++"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.h"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx-internals.h"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.h++"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_chk.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_copy.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_dump.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_load.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_stat.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_drop.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx_defrag.c"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ntdll.def"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/windows-safeseh-masm.asm"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/windows-safeseh-yasm.asm"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/windows-safeseh.obj"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/config.h.in")
  set(MDBX_AMALGAMATED_SOURCE TRUE)
  set(MDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
#> dist-cutoff-begin
elseif(
  EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/COPYRIGHT"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/GNUmakefile"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/CONTRIBUTING.md"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/FUNDING.json"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-slice.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-slice.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-transcoders.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-buffer.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-buffer.h++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/windows-safeseh-masm.asm"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/windows-safeseh-yasm.asm"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/windows-safeseh.obj"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/alloy.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-cold.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-copy.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-cursor.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-dbi.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-env.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-extra.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-gc.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-get-cached.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-key-transform.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-misc.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-opts.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-range-estimate.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-txn-data.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/api-txn.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/atomics-ops.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/atomics-types.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/audit.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/chk.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/chk-internal.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/chk-report.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/chk-walk.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cogs.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cogs.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/coherency.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/config.h.in"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor-mut.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor-nav.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor-seek.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cursor-setup.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dbi.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dbi.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/debug-begin.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/debug-end.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/defrag.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dml.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dml.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dpl.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dpl.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dxb.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/dxb-resize.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/env.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/env-io.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/essentials.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gc-get.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gc-put.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/gc.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/global.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/internals.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/histogram.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/layout-dxb.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/layout-lck.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/lck-futex.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/lck-posix.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/lck-windows.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/lck.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/lck.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/logging_and_debug.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/logging_and_debug.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_chk.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_copy.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_drop.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_dump.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_load.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_stat.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/man1/mdbx_defrag.1"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mdbx.c++"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/meta.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/meta.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/mvcc-readers.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/node.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/node.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/ntdll.def"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/options.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/osal.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/osal.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-file.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-ioring.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-misc.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-mmap.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-thread.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-fs.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-bootid.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-sysinfo.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-init.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/details.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/details.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/osal-io.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/windows/osal-io.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-io.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-fs.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-futex.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-bootid.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-sysinfo.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-init.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-file.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-ioring.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-misc.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-mmap.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/osal/posix/osal-thread.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-get.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-iov.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-iov.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-ops.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-ops.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/page-split.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/pnl.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/pnl.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/preface.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/proto.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/refund.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/rkl.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/rkl.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/sort.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/spill.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/spill.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/table.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/rthc.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/rthc.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/chk.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/copy.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/defrag.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/drop.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/dump.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/load.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/stat.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/wingetopt.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/wingetopt.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tree-cutoff.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tree-ops.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tree-search.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txl.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txl.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txn-basal.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txn-nested.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txn-ro.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/txn.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/unaligned.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/utils.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/utils.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/version.c.in"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/walk.c"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/walk.h"
  AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
  set(MDBX_AMALGAMATED_SOURCE FALSE)
  find_program(GIT git)
  if(NOT GIT)
    message(SEND_ERROR "Git command-line tool not found")
  endif()
  set(MDBX_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
#< dist-cutoff-end
else()
  message(
    FATAL_ERROR
      "\nThe set of libmdbx source code files is incomplete!"
      "  Instead just follow the https://libmdbx.dqdkfa.ru/docs/en/getting-started/install-build.html" "  PLEASE, AVOID USING ANY OTHER TECHNIQUES.")
endif()

# Provide version
include(cmake/utils.cmake)
set(MDBX_BUILD_METADATA
    "${MDBX_BUILD_METADATA}"
    CACHE STRING "An extra/custom information provided during libmdbx build")
semver_provide(MDBX "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "${MDBX_BUILD_METADATA}" FALSE)
message(STATUS "libmdbx version is ${MDBX_VERSION}")

if(DEFINED PROJECT_NAME)
  option(MDBX_FORCE_BUILD_AS_MAIN_PROJECT
         "Force libmdbx to full control build options even it added as a subdirectory to your project." OFF)
endif()

if(DEFINED PROJECT_NAME AND NOT MDBX_FORCE_BUILD_AS_MAIN_PROJECT)
  set(SUBPROJECT ON)
  set(NOT_SUBPROJECT OFF)
  enable_language(C)
else()
  set(SUBPROJECT OFF)
  set(NOT_SUBPROJECT ON)

  # Setup Apple stuff which should be set prior to the first project() or enable_language()
  if(APPLE)
    # Enable universal binaries for macOS (target arm64 and x86_64)
    if(NOT DEFINED CMAKE_OSX_ARCHITECTURES)
      set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
    endif()

    # Set the minimum macOS deployment target if not already defined
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
      set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0")
    endif()
  endif()

  project(libmdbx C)
endif()

if(NOT CMAKE_VERSION VERSION_LESS 3.8.2)
  source_group(
    "markdown"
    FILES
    REGULAR_EXPRESSION ".*[.]md")
endif()

# Memcheck-options should be defined before including CTest. Otherwise CTest just ignore it.
if(NOT WIN32)
  if(NOT MEMORYCHECK_COMMAND)
    find_program(MEMORYCHECK_COMMAND valgrind)
  endif()
  if(MEMORYCHECK_COMMAND)
    set(MEMORYCHECK_TYPE Valgrind)
    set(MEMORYCHECK_SUPPRESSIONS_FILE
        "${CMAKE_CURRENT_SOURCE_DIR}/valgrind.supp"
        CACHE FILEPATH "Suppressions file for Valgrind" FORCE)
    # Note: CTest appends `--suppressions=${MEMORYCHECK_SUPPRESSIONS_FILE}`
    # on its own (from the DartConfiguration's MemoryCheckSuppressionFile),
    # so the option must NOT be repeated here.
    set(MEMORYCHECK_COMMAND_OPTIONS
        "--trace-children=yes --leak-check=full --track-origins=yes --expensive-definedness-checks=yes --error-exitcode=42 --error-markers=@VALGRIND --errors-for-leak-kinds=definite --fair-sched=yes"
        CACHE STRING "Valgrind options" FORCE)
  endif()
endif()

if(NOT ((DEFINED BUILD_TESTING AND NOT BUILD_TESTING) OR (DEFINED MDBX_ENABLE_TESTS AND NOT MDBX_ENABLE_TESTS)))
  include(CTest)
  option(MDBX_ENABLE_TESTS "Build MDBX tests" ${BUILD_TESTING})
endif()
# With BUILD_TESTING=OFF the declaration above is skipped and the variable
# would stay undefined, while the default of the test-related MDBX_PROBES
# option below expands it (see `@anchor:cmake-mdbx-probes-option`): an
# empty expansion drops the `add_option()` argument and breaks the
# configure.
set_if_undefined(MDBX_ENABLE_TESTS OFF)

# The examples build with the tests: ON in the amalgamated sources (the
# dist gate compiles and runs them as the extra control level), OFF for
# the development builds by default to save the build time and the
# artifacts; opt-in via -DMDBX_BUILD_EXAMPLES=ON.
option(MDBX_BUILD_EXAMPLES "Build MDBX examples" ${MDBX_AMALGAMATED_SOURCE})

#> dist-cutoff-begin
# Opt-in acceleration for the test and example binaries: shared precompiled
# headers (see cmake/pch.cmake). Disabled via -DMDBX_ENABLE_PCH=OFF when a
# build mode (e.g. ccache on MSVC) is incompatible with PCH reuse.
option(MDBX_ENABLE_PCH "Use precompiled headers for the tests and examples" ON)
mark_as_advanced(MDBX_ENABLE_PCH)
include(cmake/pch.cmake)
#< dist-cutoff-end

# Try to find a C++ compiler unless sure that this is unnecessary.
if(NOT CMAKE_CXX_COMPILER_LOADED)
  include(CheckLanguage)
  if(NOT (DEFINED MDBX_BUILD_CXX AND NOT MDBX_BUILD_CXX) OR NOT (DEFINED MDBX_ENABLE_TESTS AND NOT MDBX_ENABLE_TESTS))
    check_language(CXX)
    if(CMAKE_CXX_COMPILER)
      enable_language(CXX)
    endif()
  endif()
else()
  enable_language(CXX)
endif()

# Set default build type to Release. This is to ease a User's life.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE
      Release
      CACHE STRING "Choose the type of build, options are: Debug Release RelWithDebInfo MinSizeRel." FORCE)
endif()
string(TOUPPER ${CMAKE_BUILD_TYPE} CMAKE_BUILD_TYPE_UPPERCASE)

if(NOT_SUBPROJECT AND (CMAKE_CROSSCOMPILING OR IOS))
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
endif()

if(NOT "$ENV{TEAMCITY_PROCESS_FLOW_ID}" STREQUAL "")
  set(CI TEAMCITY)
  message(STATUS "TeamCity CI")
elseif(NOT "$ENV{TRAVIS}" STREQUAL "")
  set(CI TRAVIS)
  message(STATUS "Travis CI")
elseif(NOT "$ENV{CIRCLECI}" STREQUAL "")
  set(CI CIRCLE)
  message(STATUS "Circle CI")
elseif(NOT "$ENV{APPVEYOR}" STREQUAL "")
  set(CI APPVEYOR)
  message(STATUS "AppVeyor CI")
elseif(NOT "$ENV{CI}" STREQUAL "")
  set(CI "$ENV{CI}")
  message(STATUS "Other CI (${CI})")
else()
  message(STATUS "Assume No any CI environment")
  unset(CI)
endif()

# output all mdbx-related targets in single directory
if(NOT DEFINED MDBX_OUTPUT_DIR)
  set(MDBX_OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
endif()
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${MDBX_OUTPUT_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${MDBX_OUTPUT_DIR})
set(CMAKE_PDB_OUTPUT_DIRECTORY ${MDBX_OUTPUT_DIR})
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${MDBX_OUTPUT_DIR})

include(CheckFunctionExists)
include(FindPackageMessage)
include(GNUInstallDirs)

if(CMAKE_C_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION LESS 1900)
  message(
    SEND_ERROR "MSVC compiler ${MSVC_VERSION} is too old for building MDBX."
               " At least \"Microsoft C/C++ Compiler\" version 19.0.24234.1 (Visual Studio 2015 Update 3) is required.")
endif()

if(NOT DEFINED THREADS_PREFER_PTHREAD_FLAG)
  set(THREADS_PREFER_PTHREAD_FLAG TRUE)
endif()
find_package(Threads REQUIRED)

include(cmake/compiler.cmake)
include(cmake/profile.cmake)

# Workaround for `-pthread` toolchain/cmake bug
if(NOT APPLE
   AND NOT MSVC
   AND CMAKE_USE_PTHREADS_INIT
   AND NOT CMAKE_THREAD_LIBS_INIT
   AND (CMAKE_COMPILER_IS_GNUCC OR CMAKE_COMPILER_IS_CLANG))
  check_compiler_flag("-pthread" CC_HAS_PTHREAD)
  if(CC_HAS_PTHREAD AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-pthread")
    message(STATUS "Force add -pthread for linker flags to avoid troubles")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -pthread")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -pthread")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -pthread")
  endif()
endif()

if(SUBPROJECT)
  if(NOT DEFINED BUILD_SHARED_LIBS)
    option(BUILD_SHARED_LIBS "Build shared libraries (DLLs)" OFF)
  endif()
  if(NOT DEFINED CMAKE_POSITION_INDEPENDENT_CODE)
    option(CMAKE_POSITION_INDEPENDENT_CODE "Generate position independent (PIC)" ON)
  endif()
  set(MDBX_MANAGE_BUILD_FLAGS_DEFAULT OFF)
else()
  option(BUILD_SHARED_LIBS "Build shared libraries (DLLs)" ON)
  option(CMAKE_POSITION_INDEPENDENT_CODE "Generate position independent (PIC)" ON)
  if(CC_HAS_ARCH_NATIVE)
    option(BUILD_FOR_NATIVE_CPU "Generate code for the compiling machine CPU" OFF)
  endif()

  if(CMAKE_INTERPROCEDURAL_OPTIMIZATION_AVAILABLE
     OR GCC_LTO_AVAILABLE
     OR MSVC_LTO_AVAILABLE
     OR CLANG_LTO_AVAILABLE)
    if((CMAKE_CONFIGURATION_TYPES OR NOT CMAKE_BUILD_TYPE_UPPERCASE STREQUAL "DEBUG")
       AND ((MSVC_LTO_AVAILABLE AND NOT CMAKE_C_COMPILER_VERSION VERSION_LESS 19)
            OR (GCC_LTO_AVAILABLE AND NOT CMAKE_C_COMPILER_VERSION VERSION_LESS 7)
            OR (CLANG_LTO_AVAILABLE AND NOT CMAKE_C_COMPILER_VERSION VERSION_LESS 5)))
      set(INTERPROCEDURAL_OPTIMIZATION_DEFAULT ON)
    else()
      set(INTERPROCEDURAL_OPTIMIZATION_DEFAULT OFF)
    endif()
    option(INTERPROCEDURAL_OPTIMIZATION "Enable interprocedural/LTO optimization."
           ${INTERPROCEDURAL_OPTIMIZATION_DEFAULT})
    option(MDBX_LTO_FAT_OBJECTS
           "Generate both LTO bitcode and native object code in every object file, so the library can be consumed regardless of whether the consumer's build engages LTO. Only meaningful with GCC/CLANG; on MSVC it degrades to plain LTO."
           OFF)
  endif()

  if(INTERPROCEDURAL_OPTIMIZATION)
    if(GCC_LTO_AVAILABLE)
      set(LTO_ENABLED TRUE)
      set(CMAKE_AR
          ${CMAKE_GCC_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_C_COMPILER_AR
          ${CMAKE_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_CXX_COMPILER_AR
          ${CMAKE_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_NM
          ${CMAKE_GCC_NM}
          CACHE PATH "Path to nm program with LTO-plugin" FORCE)
      set(CMAKE_RANLIB
          ${CMAKE_GCC_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      set(CMAKE_C_COMPILER_RANLIB
          ${CMAKE_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      set(CMAKE_CXX_COMPILER_RANLIB
          ${CMAKE_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      message(STATUS "MDBX indulge Link-Time Optimization by GCC")
    elseif(CLANG_LTO_AVAILABLE)
      set(LTO_ENABLED TRUE)
      if(CMAKE_CLANG_LD)
        set(CMAKE_LINKER
            ${CMAKE_CLANG_LD}
            CACHE PATH "Path to lld or ld program with LTO-plugin" FORCE)
      endif()
      set(CMAKE_AR
          ${CMAKE_CLANG_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_C_COMPILER_AR
          ${CMAKE_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_CXX_COMPILER_AR
          ${CMAKE_AR}
          CACHE PATH "Path to ar program with LTO-plugin" FORCE)
      set(CMAKE_NM
          ${CMAKE_CLANG_NM}
          CACHE PATH "Path to nm program with LTO-plugin" FORCE)
      set(CMAKE_RANLIB
          ${CMAKE_CLANG_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      set(CMAKE_C_COMPILER_RANLIB
          ${CMAKE_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      set(CMAKE_CXX_COMPILER_RANLIB
          ${CMAKE_RANLIB}
          CACHE PATH "Path to ranlib program with LTO-plugin" FORCE)
      message(STATUS "MDBX indulge Link-Time Optimization by CLANG")
    elseif(MSVC_LTO_AVAILABLE)
      set(LTO_ENABLED TRUE)
      message(STATUS "MDBX indulge Link-Time Optimization by MSVC")
    elseif(CMAKE_INTERPROCEDURAL_OPTIMIZATION_AVAILABLE)
      message(STATUS "MDBX indulge Interprocedural Optimization by CMake")
      set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
      set(LTO_ENABLED TRUE)
    else()
      message(WARNING "Unable to engage interprocedural/LTO optimization.")
    endif()
  else()
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION FALSE)
    set(LTO_ENABLED FALSE)
  endif()

  #> dist-cutoff-begin
  if(NOT MDBX_AMALGAMATED_SOURCE)

    # Enable 'make tags' target.
    find_program(CTAGS ctags)
    if(CTAGS)
      add_custom_target(
        tags
        COMMAND ${CTAGS} -R -f tags
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
      add_custom_target(ctags DEPENDS tags)
    endif(CTAGS)

    if(UNIX)
      find_program(CLANG_FORMAT NAMES clang-format-13 clang-format)
      if(CLANG_FORMAT)
        execute_process(COMMAND ${CLANG_FORMAT} "--version" OUTPUT_VARIABLE clang_format_version_info)
        string(REGEX MATCH "version ([0-9]+)\\.([0-9]+)\\.([0-9]+)(.*)?" clang_format_version_info CLANG_FORMAT_VERSION)
        if(clang_format_version_info AND NOT CLANG_FORMAT_VERSION VERSION_LESS 13.0)
          # Enable 'make reformat' target.
          add_custom_target(
            reformat
            VERBATIM
            COMMAND git ls-files | grep -E \\.\(c|cxx|cc|cpp|h|hxx|hpp\)\(\\.in\)?\$ | xargs ${CLANG_FORMAT} -i
                    --style=file
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
        endif()
      endif()
    endif()

    if(NOT "${PROJECT_BINARY_DIR}" STREQUAL "${PROJECT_SOURCE_DIR}")
      add_custom_target(distclean)
      add_custom_command(
        TARGET distclean
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${PROJECT_BINARY_DIR}"
        COMMENT "Removing the build directory and its content")
    elseif(IS_DIRECTORY .git AND GIT)
      add_custom_target(distclean)
      add_custom_command(
        TARGET distclean
        POST_BUILD
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        COMMAND ${GIT} submodule foreach --recursive git clean -f -X -d
        COMMAND ${GIT} clean -f -X -d
        COMMENT "Removing all build files from the source directory")
    endif()
  endif(NOT MDBX_AMALGAMATED_SOURCE)
  #< dist-cutoff-end
  set(MDBX_MANAGE_BUILD_FLAGS_DEFAULT ON)
endif(SUBPROJECT)

option(MDBX_MANAGE_BUILD_FLAGS "Allow libmdbx to configure/manage/override its own build flags"
       ${MDBX_MANAGE_BUILD_FLAGS_DEFAULT})
if(MDBX_MANAGE_BUILD_FLAGS)
  setup_compile_flags()
endif()

list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_11 HAS_CXX11)
list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_14 HAS_CXX14)
list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_17 HAS_CXX17)
list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_20 HAS_CXX20)
list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_23 HAS_CXX23)
if(NOT DEFINED MDBX_CXX_STANDARD)
  if(DEFINED ENV{CMAKE_CXX_STANDARD})
    set(CMAKE_CXX_STANDARD $ENV{CMAKE_CXX_STANDARD})
  endif()
  if(DEFINED CMAKE_CXX_STANDARD)
    set(MDBX_CXX_STANDARD ${CMAKE_CXX_STANDARD})
  elseif(NOT HAS_CXX23 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12))
    set(MDBX_CXX_STANDARD 23)
  elseif(NOT HAS_CXX20 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 10))
    set(MDBX_CXX_STANDARD 20)
  elseif(NOT HAS_CXX17 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 5))
    set(MDBX_CXX_STANDARD 17)
  elseif(NOT HAS_CXX14 LESS 0)
    set(MDBX_CXX_STANDARD 14)
  elseif(NOT HAS_CXX11 LESS 0)
    set(MDBX_CXX_STANDARD 11)
  elseif(CXX_FALLBACK_GNU11 OR CXX_FALLBACK_11)
    set(MDBX_CXX_STANDARD 11)
  else()
    message(NOTICE
            "The C++ example will be skipped, since C++20 standard is unavailable or C++ API of libmdbx was disabled.")
    set(MDBX_CXX_STANDARD 0)
  endif()
endif()

list(FIND CMAKE_C_COMPILE_FEATURES c_std_11 HAS_C11)
list(FIND CMAKE_C_COMPILE_FEATURES c_std_23 HAS_C23)
if(NOT DEFINED MDBX_C_STANDARD)
  if(DEFINED ENV{CMAKE_C_STANDARD})
    set(CMAKE_C_STANDARD $ENV{CMAKE_C_STANDARD})
  endif()
  if(DEFINED CMAKE_C_STANDARD)
    set(MDBX_C_STANDARD ${CMAKE_C_STANDARD})
  elseif(
    MSVC
    # MSVC >= 19.28 (Microsoft Visual Studio 16.8) is mad! It unable process Windows SDK headers in the C11 mode!
    AND MSVC_VERSION GREATER 1927
    AND NOT MSVC_VERSION GREATER 1929)
    set(MDBX_C_STANDARD 99)
    set(C_FALLBACK_11 OFF)
    set(C_FALLBACK_GNU11 OFF)
  elseif(NOT HAS_C23 LESS 0)
    set(MDBX_C_STANDARD 23)
  elseif(
    HAS_C11 LESS 0
    AND NOT C_FALLBACK_GNU11
    AND NOT C_FALLBACK_11)
    set(MDBX_C_STANDARD 99)
  else()
    set(MDBX_C_STANDARD 11)
  endif()
endif()

# @anchor: cmake-ntdll-extra-import-lib
if(WIN32 AND EXISTS "${MDBX_SOURCE_DIR}/ntdll.def")
  if(MSVC)
    if(NOT MSVC_LIB_EXE)
      # Find lib.exe
      get_filename_component(CC_DIR ${CMAKE_C_COMPILER} DIRECTORY)
      find_program(MSVC_LIB_EXE "lib.exe" HINTS ${CC_DIR})
    endif()
    if(MSVC_LIB_EXE)
      message(STATUS "Found MSVC's lib tool: ${MSVC_LIB_EXE}")
      set(MDBX_NTDLL_EXTRA_IMPLIB "${CMAKE_CURRENT_BINARY_DIR}/mdbx_ntdll_extra.lib")
      add_custom_command(
        OUTPUT "${MDBX_NTDLL_EXTRA_IMPLIB}"
        COMMENT "Create extra-import-library for ntdll.dll"
        MAIN_DEPENDENCY "${MDBX_SOURCE_DIR}/ntdll.def"
        COMMAND ${MSVC_LIB_EXE} /def:"${MDBX_SOURCE_DIR}/ntdll.def" /out:"${MDBX_NTDLL_EXTRA_IMPLIB}"
                ${INITIAL_CMAKE_STATIC_LINKER_FLAGS})
    else()
      message(WARNING "MSVC's lib.exe not found")
    endif()
  else()
    if(NOT DLLTOOL_EXE AND (MINGW OR MINGW64))
      # Find dlltool.exe
      get_filename_component(CC_DIR ${CMAKE_C_COMPILER} DIRECTORY)
      find_program(DLLTOOL_EXE "dlltool.exe" HINTS ${CC_DIR})
    endif()
    if(NOT DLLTOOL_EXE AND CMAKE_COMPILER_IS_CLANG)
      # Find dlltool.exe
      get_filename_component(CC_DIR ${CMAKE_C_COMPILER} DIRECTORY)
      find_program(DLLTOOL_EXE "llvm-dlltool.exe" HINTS ${CC_DIR})
    endif()
    if(DLLTOOL_EXE)
      message(STATUS "Found MINGW or LLVM dlltool: ${DLLTOOL_EXE}")
      set(MDBX_NTDLL_EXTRA_IMPLIB "${CMAKE_CURRENT_BINARY_DIR}/mdbx_ntdll_extra.a")
      add_custom_command(
        OUTPUT "${MDBX_NTDLL_EXTRA_IMPLIB}"
        COMMENT "Create extra-import-library for ntdll.dll"
        MAIN_DEPENDENCY "${MDBX_SOURCE_DIR}/ntdll.def"
        COMMAND ${DLLTOOL_EXE} -d "${MDBX_SOURCE_DIR}/ntdll.def" -l "${MDBX_NTDLL_EXTRA_IMPLIB}")
    else()
      message(WARNING "MINGW's dlltool.exe not found")
    endif()
  endif()

  if(MDBX_NTDLL_EXTRA_IMPLIB)
    # Sometimes CMake requires a nightmarish magic for simple things.
    #
    # (1) create a target out of the library compilation result
    add_custom_target(ntdll_extra_target DEPENDS "${MDBX_NTDLL_EXTRA_IMPLIB}")
    # (2) create an library target out of the library compilation result
    add_library(ntdll_extra STATIC IMPORTED GLOBAL)
    add_dependencies(ntdll_extra ntdll_extra_target)
    # (3) specify where the library is (and where to find the headers)
    set_target_properties(ntdll_extra PROPERTIES IMPORTED_LOCATION "${MDBX_NTDLL_EXTRA_IMPLIB}")
  endif()
endif()

# Checking needs of linking with `libatomic` for C11 atomics, with ability to override/predefine by CMake command line
# option.
if(NOT DEFINED MDBX_NEED_LIBATOMIC)
  if(MSVC)
    set(MDBX_NEED_LIBATOMIC OFF)
  else()
    include(CheckCSourceCompiles)
    include(CMakePushCheckState)
    function(check_working_c11_atomics varname)
      cmake_push_check_state()
      set(CMAKE_REQUIRED_FLAGS "-std=c11")
      check_c_source_compiles(
        "
        #include <stdint.h>
        #include <stdatomic.h>
        volatile _Atomic uint32_t a32;
        volatile _Atomic uint64_t a64;
        int main() {
        atomic_store_explicit(&a32, __LINE__, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        atomic_store_explicit(&a64, __LINE__, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        atomic_store_explicit(&a32, __LINE__, memory_order_release);
        atomic_thread_fence(memory_order_seq_cst);
        atomic_store_explicit(&a64, __LINE__, memory_order_release);
        atomic_thread_fence(memory_order_acq_rel);
        atomic_store_explicit(&a32, __LINE__, memory_order_seq_cst);
        atomic_thread_fence(memory_order_relaxed);
        atomic_store_explicit(&a64, __LINE__, memory_order_seq_cst);

        uint64_t load =
        atomic_load_explicit(&a32, memory_order_relaxed) + atomic_load_explicit(&a64, memory_order_relaxed) +
        atomic_load_explicit(&a32, memory_order_acquire) + atomic_load_explicit(&a64, memory_order_acquire) +
        atomic_load_explicit(&a32, memory_order_consume) + atomic_load_explicit(&a64, memory_order_consume) +
        atomic_load_explicit(&a32, memory_order_seq_cst) + atomic_load_explicit(&a64, memory_order_seq_cst);

        uint32_t u32 = __LINE__;
        uint64_t u64 = __LINE__;
        _Bool compare_exchange =
        atomic_compare_exchange_strong(&a32, &u32, __LINE__) ^ atomic_compare_exchange_strong(&a64, &u64, __LINE__);

        uint64_t fetch_add = atomic_fetch_add(&a32, __LINE__) + atomic_fetch_add(&a64, __LINE__);
        return (load + compare_exchange + fetch_add) % 37;
        }
        "
        ${varname})
      cmake_pop_check_state()
    endfunction(check_working_c11_atomics)

    check_working_c11_atomics(c11_atomics_without_libatomic)
    if(c11_atomics_without_libatomic)
      set(MDBX_NEED_LIBATOMIC OFF)
      message(STATUS "No linking with additional library needed for C11 atomics")
    else()
      cmake_push_check_state()
      list(APPEND CMAKE_REQUIRED_LIBRARIES "atomic")
      check_working_c11_atomics(c11_atomics_with_libatomic)
      cmake_pop_check_state()
      if(c11_atomics_with_libatomic)
        set(MDBX_NEED_LIBATOMIC ON)
        message(STATUS "Linking with libatomics is required for C11 atomics")
      else()
        message(STATUS "C11 atomics is unusable")
      endif()
    endif()
  endif()
endif()

# ######################################################################################################################
# ~~~
#
#           ####   #####    #####     #     ####   #    #   ####
#          #    #  #    #     #       #    #    #  ##   #  #
#          #    #  #    #     #       #    #    #  # #  #   ####
#          #    #  #####      #       #    #    #  #  # #       #
#          #    #  #          #       #    #    #  #   ##  #    #
#           ####   #          #       #     ####   #    #   ####
#
# ~~~
# ######################################################################################################################

set(MDBX_BUILD_OPTIONS
    ENABLE_UBSAN
    ENABLE_ASAN
    ENABLE_MEMCHECK
    ENABLE_GPROF
    ENABLE_GCOV
    MDBX_DEBUG
    MDBX_CHECKING)

if(IOS)
  set(MDBX_BUILD_TOOLS_DEFAULT OFF)
  if(NOT_SUBPROJECT)
    cmake_policy(SET CMP0006 OLD)
    set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
  endif()
else()
  set(MDBX_BUILD_TOOLS_DEFAULT ON)
endif()

add_option(MDBX INSTALL_STATIC "Build and install libmdbx for static linking" OFF)
add_option(MDBX BUILD_SHARED_LIBRARY "Build libmdbx as shared library (DLL)" ${BUILD_SHARED_LIBS})
add_option(MDBX BUILD_TOOLS "Build MDBX tools (mdbx_chk/stat/dump/load/copy/defrag/drop)" ${MDBX_BUILD_TOOLS_DEFAULT})
cmake_dependent_option(
  MDBX_INSTALL_MANPAGES "Install man-pages for MDBX tools (mdbx_chk/stat/dump/load/copy/defrag/drop)" ON
  MDBX_BUILD_TOOLS OFF)
add_option(MDBX TXN_CHECKOWNER "Checking transaction matches the calling thread inside libmdbx's API" ON)
add_option(MDBX ENV_CHECKPID "Checking PID inside libmdbx's API against reuse DB environment after the fork()" AUTO)
mark_as_advanced(MDBX_ENV_CHECKPID)
add_option(MDBX ARCH_TSO "The target architecture provides the TSO memory model (x86/SPARC); today informational only - the meta commit is stepped on every architecture" AUTO)
mark_as_advanced(MDBX_ARCH_TSO)
if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
  add_option(MDBX DISABLE_GNU_SOURCE "Don't use GNU/Linux libc extensions" OFF)
  mark_as_advanced(MDBX_DISABLE_GNU_SOURCE)
endif()
if(${CMAKE_SYSTEM_NAME} STREQUAL "Darwin" OR IOS)
  add_option(MDBX APPLE_SPEED_INSTEADOF_DURABILITY "Disable use fcntl(F_FULLFSYNC) in favor of speed" OFF)
  mark_as_advanced(MDBX_APPLE_SPEED_INSTEADOF_DURABILITY)
endif()
if(WIN32)
  set(MDBX_AVOID_MSYNC_DEFAULT ON)
  if(MDBX_NTDLL_EXTRA_IMPLIB)
    add_option(MDBX WITHOUT_MSVC_CRT "Avoid dependence from MSVC CRT and use ntdll.dll instead" OFF)
  endif()
  if(MDBX_WITHOUT_MSVC_CRT AND CMAKE_SYSTEM_ARCH STREQUAL "x86")
    set(MDBX_NATIVE_SEH OFF)
  elseif((MSVC OR CMAKE_COMPILER_IS_CLANG) AND NOT CMAKE_SYSTEM_ARCH STREQUAL "x86")
    set(MDBX_NATIVE_SEH ON)
  elseif(MINGW)
    set(MDBX_NATIVE_SEH OFF)
  else()
    set(MDBX_NATIVE_SEH_DEFAULT ON)
    if(MDBX_NTDLL_EXTRA_IMPLIB AND MDBX_WITHOUT_MSVC_CRT)
      set(MDBX_NATIVE_SEH_DEFAULT OFF)
    endif()
    add_option(MDBX NATIVE_SEH "Controls a method for using structural exception handling" ${MDBX_NATIVE_SEH_DEFAULT})
  endif()
else()
  add_option(MDBX USE_OFDLOCKS "Use Open file description locks (aka OFD locks, non-POSIX)" AUTO)
  mark_as_advanced(MDBX_USE_OFDLOCKS)
  add_option(MDBX USE_MINCORE "Use Unix' mincore() to determine whether DB-pages are resident in memory" ON)
  mark_as_advanced(MDBX_USE_MINCORE)
  set(MDBX_AVOID_MSYNC_DEFAULT OFF)
endif()
add_option(
  MDBX AVOID_MSYNC
  "Disable in-memory database updating with consequent flush-to-disk/msync syscall in `MDBX_WRITEMAP` mode"
  ${MDBX_AVOID_MSYNC_DEFAULT})
add_option(MDBX MMAP_NEEDS_JOLT "Assume system needs explicit syscall to sync/flush/write modified mapped memory" AUTO)
mark_as_advanced(MDBX_MMAP_NEEDS_JOLT)
add_option(MDBX LOCKING "Locking method (Windows=-1, SystemV=5, POSIX=1988, POSIX=2001, POSIX=2008, Futex=6)" AUTO)
mark_as_advanced(MDBX_LOCKING)
add_option(MDBX AVOID_FTOK "Use own collision-resistant key derivation for System V IPC instead of the system ftok()" OFF)
mark_as_advanced(MDBX_AVOID_FTOK)
add_option(MDBX TRUST_RTC "Does a system have battery-backed Real-Time Clock or just a fake" AUTO)
mark_as_advanced(MDBX_TRUST_RTC)
add_option(
  MDBX
  DISABLE_VALIDATION
  "Disable some checks to reduce an overhead and detection probability of database corruption to a values closer to the LMDB"
  OFF)
mark_as_advanced(MDBX_DISABLE_VALIDATION)
if(WIN32)
  set(MDBX_ENABLE_EXCLUSIVE_FASTPATH_DEFAULT ON)
else()
  set(MDBX_ENABLE_EXCLUSIVE_FASTPATH_DEFAULT OFF)
endif()
add_option(
  MDBX ENABLE_EXCLUSIVE_FASTPATH
  "On Windows keep the normal write-through/dsync i/o path in MDBX_EXCLUSIVE mode, enforcing exclusivity by constant byte-range locks instead of an unshareable data file"
  ${MDBX_ENABLE_EXCLUSIVE_FASTPATH_DEFAULT})
mark_as_advanced(MDBX_ENABLE_EXCLUSIVE_FASTPATH)
add_option(MDBX ENABLE_BIGFOOT
           "Chunking long list of retired pages during huge transactions commit to avoid use sequences of pages" ON)
add_option(
  MDBX META_RW_ALIAS
  "Commit the metas through a read-write alias of the meta pages instead of the two-write pwrite protocol (one buffered write of a meta page less per commit, at the cost of the wild-write protection; two failure-mode costs: a failed alias reattach or re-placement retires the alias - an ERROR is logged and the environment degrades to the two-write pwrite protocol, a system-placed alias can cap further raises)"
  ON)
mark_as_advanced(MDBX_META_RW_ALIAS)
cmake_dependent_option(
  MDBX_META_RW_GUARD
  "Place the read-write meta alias inside a guarded span of inaccessible pages (a debugging aid)" ON
  MDBX_META_RW_ALIAS OFF)
mark_as_advanced(MDBX_META_RW_GUARD)
add_option(MDBX ENABLE_PGOP_STAT "Gathering statistics on pages modification operations" ON)
add_option(MDBX ENABLE_PROFGC "Profiling of GC search and updates" OFF)
add_option(MDBX ENABLE_PGET_STAT "Gathering the number of page get operations for each transaction" ON)
add_option(MDBX ENABLE_DBI_SPARSE
           "Support for sparse sets of DBI handles to reduce overhead when starting and processing transactions" ON)
add_option(MDBX ENABLE_DBI_LOCKFREE "Support for deferred releasing and a lockfree path to quickly open DBI handles" ON)
add_option(MDBX USE_FALLOCATE "Using posix_fallocate() or fcntl(F_PREALLOCATE) on OSX" AUTO)
mark_as_advanced(MDBX_USE_FALLOCATE)
add_option(
  MDBX
  ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS
  "Enables fake nested read-only transactions, which are much cheaper but do not restore the state of cursors in case of transaction abortion."
  OFF)
mark_as_advanced(MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS)

# Internal debugging
add_option(MDBX DEBUG_SPILLING "Kind of internal debugging" OFF)
add_option(MDBX DEBUG_SEARCH_DISPATCHING "Kind of internal debugging" OFF)
add_option(MDBX DEBUG_SEARCH_BRANCHLESS "Kind of internal debugging" OFF)
add_option(MDBX DEBUG_IO_DISPATCH "Kind of internal debugging" OFF)
add_option(MDBX DEBUG_GCU "Kind of internal debugging" OFF)
mark_as_advanced(MDBX_DEBUG_SPILLING)
mark_as_advanced(MDBX_DEBUG_SEARCH_DISPATCHING)
mark_as_advanced(MDBX_DEBUG_SEARCH_BRANCHLESS)
mark_as_advanced(MDBX_DEBUG_IO_DISPATCH)
mark_as_advanced(MDBX_DEBUG_GCU)

#> dist-cutoff-begin
# Probe-bus (mdbx-probes): managed/controlled testing instrumentation.
# Dev-only: injectable probes (COLLECT/WATCH/FAULT) + deterministic error
# injection (alloc failures via osal_* redirect). OFF in dist builds; see
# docs/engineering/probe-bus.md.
# @anchor: cmake-mdbx-probes-option
add_option(MDBX PROBES "Enable probe-bus (mdbx-probes) testing instrumentation" ${MDBX_ENABLE_TESTS})
mark_as_advanced(MDBX_PROBES)
#< dist-cutoff-end

if(DEFINED MDBX_FORCE_ASSERTIONS)
  message(WARNING "The `MDBX_FORCE_ASSERTIONS` is obsolete, please use `MDBX_CHECKING=2` instead")
  if(DEFINED MDBX_CHECKING)
    message(
      WARNING
        "The `MDBX_FORCE_ASSERTIONS=${MDBX_FORCE_ASSERTIONS}` option was ignored in favour of `MDBX_CHECKING=${MDBX_CHECKING}`"
    )
  elseif(MDBX_FORCE_ASSERTIONS)
    set(MDBX_CHECKING 2)
  endif()
endif()

if(NOT DEFINED MDBX_CHECKING)
  if(CMAKE_BUILD_TYPE_UPPERCASE STREQUAL "DEBUG")
    set(MDBX_CHECKING 2)
  else()
    set(MDBX_CHECKING 0)
  endif()
elseif(MDBX_CHECKING STREQUAL "OFF")
  set(MDBX_CHECKING 0)
elseif(MDBX_CHECKING STREQUAL "ON")
  set(MDBX_CHECKING 2)
elseif(NOT MDBX_CHECKING MATCHES "^(-1|0|1|2|3)$")
  message(
    FATAL_ERROR
      "The `MDBX_CHECKING` should defined as an integer number in range -1..3, the given value `MDBX_CHECKING=${MDBX_CHECKING}` is invalid."
  )
endif()

if(NOT DEFINED MDBX_DEBUG OR MDBX_DEBUG STREQUAL "OFF")
  if(CMAKE_BUILD_TYPE_UPPERCASE STREQUAL "DEBUG")
    set(MDBX_DEBUG 1)
  else()
    set(MDBX_DEBUG 0)
  endif()
elseif(MDBX_DEBUG STREQUAL "ON")
  set(MDBX_DEBUG 2)
elseif(NOT MDBX_DEBUG MATCHES "^(-1|0|1|2|3)$")
  message(
    FATAL_ERROR
      "The `MDBX_DEBUG` should defined as an integer number in range -1..3, the given value `MDBX_DEBUG=${MDBX_DEBUG}` is invalid."
  )
endif()

#> dist-cutoff-begin
if(NOT MDBX_AMALGAMATED_SOURCE)
  if(CMAKE_CONFIGURATION_TYPES OR CMAKE_BUILD_TYPE_UPPERCASE STREQUAL "DEBUG")
    set(MDBX_ALLOY_BUILD_DEFAULT OFF)
  else()
    set(MDBX_ALLOY_BUILD_DEFAULT ON)
  endif()
  add_option(MDBX ALLOY_BUILD "Build MDBX library through single/alloyed object file" ${MDBX_ALLOY_BUILD_DEFAULT})
endif()
#< dist-cutoff-end

if((MDBX_BUILD_TOOLS OR MDBX_ENABLE_TESTS) AND MDBX_BUILD_SHARED_LIBRARY)
  add_option(MDBX LINK_TOOLS_NONSTATIC "Link MDBX tools with non-static libmdbx" OFF)
else()
  unset(MDBX_LINK_TOOLS_NONSTATIC CACHE)
endif()

set(MDBX_CXX_AVAILABLE FALSE)
if(CMAKE_CXX_COMPILER_LOADED AND NOT MDBX_CXX_STANDARD LESS 11)
  if(NOT MDBX_WITHOUT_MSVC_CRT
     AND NOT (CMAKE_COMPILER_IS_ELBRUSCXX AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 1.23)
     AND NOT (CMAKE_COMPILER_IS_GNUCXX AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 4.8)
     AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 3.9)
     AND NOT (MSVC AND MSVC_VERSION LESS 1900))
    set(MDBX_CXX_AVAILABLE TRUE)
    option(MDBX_BUILD_CXX "Build C++ portion" ON)
  else()
    if(DEFINED MDBX_BUILD_CXX AND MDBX_BUILD_CXX)
      if(MDBX_WITHOUT_MSVC_CRT)
        message(
          WARNING
            "MDBX_BUILD_CXX=${MDBX_BUILD_CXX}: But MDBX_WITHOUT_MSVC_CRT=${MDBX_WITHOUT_MSVC_CRT} which does not allow the use of C++."
        )
      else()
        message(WARNING "MDBX_BUILD_CXX=${MDBX_BUILD_CXX}: But there is no suitable C++ compiler available.")
      endif()
    endif()
    set(MDBX_BUILD_CXX FALSE)
  endif()
else()
  if(DEFINED MDBX_BUILD_CXX AND MDBX_BUILD_CXX)
    message(WARNING "MDBX_BUILD_CXX=${MDBX_BUILD_CXX}: But there is no suitable C++11 compiler available.")
  endif()
  set(MDBX_ENABLE_TESTS OFF)
  set(MDBX_BUILD_CXX OFF)
endif()

if(CI)
  add_definitions(-DMDBX_CI="${CI}")
endif()

# ######################################################################################################################

if(MDBX_BUILD_CXX AND NOT MDBX_CXX_AVAILABLE)
  message(FATAL_ERROR "MDBX_BUILD_CXX=${MDBX_BUILD_CXX}: The C++ 11 compiler is required to build the C++API.")
endif()

if(MDBX_BUILD_CXX)
  # determine library for C++ std::filesystem
  probe_libcxx_filesystem()
endif()

# sources list
set(LIBMDBX_PUBLIC_HEADERS mdbx.h)
# @anchor: cmake-libmdbx-sources-list
set(LIBMDBX_SOURCES mdbx.h "${CMAKE_CURRENT_BINARY_DIR}/config-cmake.h")
if(MDBX_AMALGAMATED_SOURCE)
  list(APPEND LIBMDBX_SOURCES mdbx.c)
#> dist-cutoff-begin
elseif(TRUE)
  # generate version file
  file(REMOVE "${MDBX_SOURCE_DIR}/version.c")
  # @anchor: cmake-configure-version-c
  configure_file("${MDBX_SOURCE_DIR}/version.c.in" "${CMAKE_CURRENT_BINARY_DIR}/version.c" ESCAPE_QUOTES)
  file(SHA256 "${CMAKE_CURRENT_BINARY_DIR}/version.c" MDBX_SOURCERY_DIGEST)
  string(MAKE_C_IDENTIFIER "${MDBX_GIT_DESCRIBE}" MDBX_SOURCERY_SUFFIX)
  set(MDBX_BUILD_SOURCERY "${MDBX_SOURCERY_DIGEST}_${MDBX_SOURCERY_SUFFIX}")

  if(MDBX_ALLOY_BUILD)
    list(APPEND LIBMDBX_SOURCES "${MDBX_SOURCE_DIR}/alloy.c")
    include_directories("${MDBX_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
  else()
    list(
      APPEND
      LIBMDBX_SOURCES
      "${MDBX_SOURCE_DIR}/api-cold.c"
      "${MDBX_SOURCE_DIR}/api-copy.c"
      "${MDBX_SOURCE_DIR}/api-cursor.c"
      "${MDBX_SOURCE_DIR}/api-dbi.c"
      "${MDBX_SOURCE_DIR}/api-env.c"
      "${MDBX_SOURCE_DIR}/api-extra.c"
      "${MDBX_SOURCE_DIR}/api-gc.c"
      "${MDBX_SOURCE_DIR}/api-get-cached.c"
      "${MDBX_SOURCE_DIR}/api-key-transform.c"
      "${MDBX_SOURCE_DIR}/api-misc.c"
      "${MDBX_SOURCE_DIR}/api-opts.c"
      "${MDBX_SOURCE_DIR}/api-range-estimate.c"
      "${MDBX_SOURCE_DIR}/api-txn-data.c"
      "${MDBX_SOURCE_DIR}/api-txn.c"
      "${MDBX_SOURCE_DIR}/atomics-ops.h"
      "${MDBX_SOURCE_DIR}/atomics-types.h"
      "${MDBX_SOURCE_DIR}/audit.c"
      "${MDBX_SOURCE_DIR}/chk.c"
      "${MDBX_SOURCE_DIR}/chk-internal.h"
      "${MDBX_SOURCE_DIR}/chk-report.c"
      "${MDBX_SOURCE_DIR}/chk-walk.c"
      "${MDBX_SOURCE_DIR}/cogs.c"
      "${MDBX_SOURCE_DIR}/cogs.h"
      "${MDBX_SOURCE_DIR}/comparators.c"
      "${MDBX_SOURCE_DIR}/comparators.h"
      "${MDBX_SOURCE_DIR}/coherency.c"
      "${MDBX_SOURCE_DIR}/cursor.h"
      "${MDBX_SOURCE_DIR}/cursor-mut.c"
      "${MDBX_SOURCE_DIR}/cursor-nav.c"
      "${MDBX_SOURCE_DIR}/cursor-seek.c"
      "${MDBX_SOURCE_DIR}/cursor-setup.c"
      "${MDBX_SOURCE_DIR}/dbi.c"
      "${MDBX_SOURCE_DIR}/dbi.h"
      "${MDBX_SOURCE_DIR}/defrag.c"
      "${MDBX_SOURCE_DIR}/dml.c"
      "${MDBX_SOURCE_DIR}/dml.h"
      "${MDBX_SOURCE_DIR}/dpl.c"
      "${MDBX_SOURCE_DIR}/dpl.h"
      "${MDBX_SOURCE_DIR}/dxb.c"
      "${MDBX_SOURCE_DIR}/dxb-resize.c"
      "${MDBX_SOURCE_DIR}/env.c"
      "${MDBX_SOURCE_DIR}/env-io.c"
      "${MDBX_SOURCE_DIR}/essentials.h"
      "${MDBX_SOURCE_DIR}/gc-get.c"
      "${MDBX_SOURCE_DIR}/gc-put.c"
      "${MDBX_SOURCE_DIR}/gc-scan4seq.h"
      "${MDBX_SOURCE_DIR}/gc-store-retired.h"
      "${MDBX_SOURCE_DIR}/gc.h"
      "${MDBX_SOURCE_DIR}/global.c"
      "${MDBX_SOURCE_DIR}/internals.h"
      "${MDBX_SOURCE_DIR}/histogram.c"
      "${MDBX_SOURCE_DIR}/layout-dxb.h"
      "${MDBX_SOURCE_DIR}/layout-lck.h"
      "${MDBX_SOURCE_DIR}/lck.c"
      "${MDBX_SOURCE_DIR}/lck.h"
      "${MDBX_SOURCE_DIR}/logging_and_debug.c"
      "${MDBX_SOURCE_DIR}/logging_and_debug.h"
      "${MDBX_SOURCE_DIR}/meta.c"
      "${MDBX_SOURCE_DIR}/meta.h"
      "${MDBX_SOURCE_DIR}/mvcc-readers.c"
      "${MDBX_SOURCE_DIR}/node.c"
      "${MDBX_SOURCE_DIR}/node.h"
      "${MDBX_SOURCE_DIR}/options.h"
      "${MDBX_SOURCE_DIR}/osal/osal-io.c"
      "${MDBX_SOURCE_DIR}/osal/osal.h"
      "${MDBX_SOURCE_DIR}/osal/platform-gate.h"
      "${MDBX_SOURCE_DIR}/osal/details.c"
      "${MDBX_SOURCE_DIR}/osal/details.h"
      "${MDBX_SOURCE_DIR}/page-get.c"
      "${MDBX_SOURCE_DIR}/page-iov.c"
      "${MDBX_SOURCE_DIR}/page-iov.h"
      "${MDBX_SOURCE_DIR}/page-ops.c"
      "${MDBX_SOURCE_DIR}/page-ops.h"
      "${MDBX_SOURCE_DIR}/page-split.c"
      "${MDBX_SOURCE_DIR}/pnl.c"
      "${MDBX_SOURCE_DIR}/pnl.h"
      "${MDBX_SOURCE_DIR}/preface.h"
      "${MDBX_SOURCE_DIR}/proto.h"
      "${MDBX_SOURCE_DIR}/refund.c"
      "${MDBX_SOURCE_DIR}/rkl.c"
      "${MDBX_SOURCE_DIR}/rkl.h"
      "${MDBX_SOURCE_DIR}/sort.h"
      "${MDBX_SOURCE_DIR}/spill.c"
      "${MDBX_SOURCE_DIR}/spill.h"
      "${MDBX_SOURCE_DIR}/table.c"
      "${MDBX_SOURCE_DIR}/rthc.c"
      "${MDBX_SOURCE_DIR}/rthc.h"
      "${MDBX_SOURCE_DIR}/tree-cutoff.c"
      "${MDBX_SOURCE_DIR}/tree-ops.c"
      "${MDBX_SOURCE_DIR}/tree-search.c"
      "${MDBX_SOURCE_DIR}/txl.c"
      "${MDBX_SOURCE_DIR}/txl.h"
      "${MDBX_SOURCE_DIR}/txn-basal.c"
      "${MDBX_SOURCE_DIR}/txn-nested.c"
      "${MDBX_SOURCE_DIR}/txn-ro.c"
      "${MDBX_SOURCE_DIR}/txn.c"
      "${MDBX_SOURCE_DIR}/unaligned.h"
      "${MDBX_SOURCE_DIR}/utils.c"
      "${MDBX_SOURCE_DIR}/utils.h"
      "${MDBX_SOURCE_DIR}/walk.c"
      "${MDBX_SOURCE_DIR}/walk.h"
      "${CMAKE_CURRENT_BINARY_DIR}/version.c")
    # The testing API (see tests/api.h and tests/AGENTS.md); in the alloy
    # build it is included by src/alloy.c instead (under #if MDBX_ENABLE_TESTS).
    if(MDBX_ENABLE_TESTS)
      list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/api.c")
    endif()
    if(WIN32 OR LINUX)
      list(APPEND LIBMDBX_SOURCES
        "${MDBX_SOURCE_DIR}/osal/windows/public.h"
        "${MDBX_SOURCE_DIR}/osal/windows/private.h"
        "${MDBX_SOURCE_DIR}/osal/windows/push-posix-macros.h"
        "${MDBX_SOURCE_DIR}/osal/windows/pop-posix-macros.h"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-init.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-fs.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-sysinfo.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-bootid.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-file.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-io.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-ioring.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-misc.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-mmap.c"
        "${MDBX_SOURCE_DIR}/osal/windows/osal-thread.c"
        "${MDBX_SOURCE_DIR}/lck-windows.c")
    endif()
    if(NOT WIN32)
      list(APPEND LIBMDBX_SOURCES
        "${MDBX_SOURCE_DIR}/osal/posix/public.h"
        "${MDBX_SOURCE_DIR}/osal/posix/private.h"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-init.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-bootid.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-sysinfo.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-fs.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-futex.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-file.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-io.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-ioring.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-misc.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-mmap.c"
        "${MDBX_SOURCE_DIR}/osal/posix/osal-thread.c"
        "${MDBX_SOURCE_DIR}/lck-futex.c"
        "${MDBX_SOURCE_DIR}/lck-posix.c")
    endif()
    include_directories("${MDBX_SOURCE_DIR}")
  endif()
  add_custom_target(
    non-code
    SOURCES README.md
            CONTRIBUTING.md
            TODO.md
            ChangeLog.md
            src/bits.md
            src/amalgam.in
            docs/Doxyfile.in
            LICENSE
            NOTICE
            COPYRIGHT
            GNUmakefile
            Makefile
            conanfile.py
            FUNDING.json
            examples/README.md)
#< dist-cutoff-end
else()
  if(NOT CMAKE_CURRENT_LIST_FILE)
    set(CMAKE_CURRENT_LIST_FILE "CMakeLists.txt")
  endif()
  message(
    FATAL_ERROR
      "This \"${CMAKE_CURRENT_LIST_FILE}\" has been trimmed and is therefore intended only for build from an amalgamated form of the source code."
  )
endif(MDBX_AMALGAMATED_SOURCE)

if(MDBX_BUILD_CXX)
  message(STATUS "Use C${MDBX_C_STANDARD} and C++${MDBX_CXX_STANDARD} for libmdbx")
  list(APPEND LIBMDBX_PUBLIC_HEADERS mdbx.h++)
  list(APPEND LIBMDBX_SOURCES "${MDBX_SOURCE_DIR}/mdbx.c++" mdbx.h++)
  #> dist-cutoff-begin
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/begin.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-exceptions.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-exceptions.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-transcoders.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-core.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-core.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-env.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-env.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-txn.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-txn.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-cursor.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-cursor.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-slice.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-slice.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/decl-buffer.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/impl-buffer.h++")
  list(APPEND LIBMDBX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++/end.h++")
  #< dist-cutoff-end
else()
  message(STATUS "Use C${MDBX_C_STANDARD} for libmdbx but C++ portion is disabled")
endif()

if(WIN32
    AND CMAKE_SYSTEM_ARCH STREQUAL "x86"
    AND NOT MDBX_NATIVE_SEH)
  if(MSVC)
    enable_language(ASM_MASM)
    # @anchor: cmake-windows-safeseh-objects
    add_library(mdbx_safeseh OBJECT "${MDBX_SOURCE_DIR}/windows-safeseh-masm.asm")
    set_target_properties(mdbx_safeseh PROPERTIES COMPILE_OPTIONS "/safeseh")
  else()
    find_program(YASM_EXE NAMES yasm)
    if(YASM_EXE)
      add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/windows-safeseh.obj"
        COMMAND ${YASM_EXE} -f win32 -o "${CMAKE_CURRENT_BINARY_DIR}/windows-safeseh.obj" "${MDBX_SOURCE_DIR}/windows-safeseh-yasm.asm"
        DEPENDS "${MDBX_SOURCE_DIR}/windows-safeseh-yasm.asm")
      add_library(mdbx_safeseh OBJECT "${CMAKE_CURRENT_BINARY_DIR}/windows-safeseh.obj")
    else()
      add_library(mdbx_safeseh OBJECT "${MDBX_SOURCE_DIR}/windows-safeseh.obj")
    endif()
  endif()
endif()

macro(target_setup_options TARGET)
  if(DEFINED INTERPROCEDURAL_OPTIMIZATION)
    set_target_properties(${TARGET} PROPERTIES INTERPROCEDURAL_OPTIMIZATION $<BOOL:${INTERPROCEDURAL_OPTIMIZATION}>)
  endif()
  if(NOT C_FALLBACK_GNU11 AND NOT C_FALLBACK_11)
    set_target_properties(${TARGET} PROPERTIES C_STANDARD ${MDBX_C_STANDARD} C_STANDARD_REQUIRED ON)
  endif()
  if(MDBX_BUILD_CXX)
    if(NOT CXX_FALLBACK_GNU11 AND NOT CXX_FALLBACK_11)
      set_target_properties(${TARGET} PROPERTIES CXX_STANDARD ${MDBX_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
    endif()
    if(MSVC AND NOT MSVC_VERSION LESS 1910)
      target_compile_options(${TARGET} INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>")
    endif()
  endif()
  if(CC_HAS_FASTMATH AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 10))
    target_compile_options(${TARGET} PRIVATE "-ffast-math")
  endif()
  if(CC_HAS_VISIBILITY)
    target_compile_options(${TARGET} PRIVATE "-fvisibility=hidden")
  endif()
  if(BUILD_FOR_NATIVE_CPU AND CC_HAS_ARCH_NATIVE)
    target_compile_options(${TARGET} PRIVATE "-march=native")
  endif()
  if(MSVC)
    if(MSVC_C11_MAD_ATOMICS)
      target_compile_options(${TARGET} PRIVATE "$<$<COMPILE_LANGUAGE:CXX,C>:/experimental:c11atomics>")
    endif()
    if(MDBX_WITHOUT_MSVC_CRT)
      target_compile_options(${TARGET} PRIVATE "$<$<COMPILE_LANGUAGE:CXX,C>:/fp:fast;/fp:except-;/GS-;/Gs->")
    endif()
    if(CC_HAS_FORCE_INTERLOCKED_CALL)
      target_compile_options(${TARGET}
                             PRIVATE "$<$<COMPILE_LANGUAGE:CXX,C>:$<$<CONFIG:Release>:/forceInterlockedFunctions->>")
    endif()
  endif()
endmacro()

macro(libmdbx_setup_libs TARGET MODE)
  if(CMAKE_VERSION VERSION_LESS 3.1)
    target_link_libraries(${TARGET} ${MODE} ${CMAKE_THREAD_LIBS_INIT})
  else()
    target_link_libraries(${TARGET} ${MODE} Threads::Threads)
  endif()
  if(MDBX_NEED_LIBATOMIC)
    target_link_libraries(${TARGET} PUBLIC "atomic")
  endif()
  if(WIN32)
    target_link_libraries(
      ${TARGET}
      ${MODE}
      ntdll
      user32
      kernel32
      advapi32
      ole32)
    if(MDBX_NTDLL_EXTRA_IMPLIB AND MDBX_WITHOUT_MSVC_CRT)
      target_link_libraries(${TARGET} ${MODE} ntdll_extra)
    endif()
    if(CMAKE_SYSTEM_ARCH STREQUAL "x86" AND NOT MDBX_NATIVE_SEH)
      target_link_libraries(${TARGET} ${MODE} mdbx_safeseh)
    endif()
  elseif(${CMAKE_SYSTEM_NAME} STREQUAL "SunOS" OR ${CMAKE_SYSTEM_NAME} STREQUAL "Solaris")
    target_link_libraries(${TARGET} ${MODE} kstat)
  elseif(${CMAKE_SYSTEM_NAME} STREQUAL "Android")
    target_link_libraries(${TARGET} ${MODE} log)
  endif()
  if(LIBCXX_FILESYSTEM AND MDBX_BUILD_CXX)
    if(CMAKE_COMPILER_IS_ELBRUSCXX
       AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 1.25.23
       AND NOT CMAKE_VERSION VERSION_LESS 3.13)
      target_link_options(${TARGET} PUBLIC "-Wl,--allow-multiple-definition")
    endif()
    target_link_libraries(${TARGET} PUBLIC ${LIBCXX_FILESYSTEM})
  endif()
endmacro()

# build static library
if(MDBX_INSTALL_STATIC)
  add_library(mdbx-static STATIC ${LIBMDBX_SOURCES})
else()
  add_library(mdbx-static STATIC EXCLUDE_FROM_ALL ${LIBMDBX_SOURCES})
endif()
set_target_properties(mdbx-static PROPERTIES PUBLIC_HEADER "${LIBMDBX_PUBLIC_HEADERS}")
target_compile_definitions(mdbx-static PRIVATE MDBX_BUILD_SHARED_LIBRARY=0)
target_setup_options(mdbx-static)

libmdbx_setup_libs(mdbx-static INTERFACE)
if(MDBX_BUILD_SHARED_LIBRARY)
  # @anchor: cmake-mdbx-static-output-name
  set_target_properties(mdbx-static PROPERTIES OUTPUT_NAME mdbx-static)
  set(MDBX_LIBRARY mdbx)
else()
  set_target_properties(mdbx-static PROPERTIES OUTPUT_NAME mdbx)
  set(MDBX_LIBRARY mdbx-static)
endif()
target_include_directories(
  mdbx-static
  INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if(MDBX_CLANG_BUILTINS_LIB)
  target_link_libraries(mdbx-static INTERFACE "${MDBX_CLANG_BUILTINS_LIB}")
endif()
if(MDBX_CLANG_CPU_RT_LIB)
  # Normalized in cmake/compiler.cmake (backslash Windows paths are invalid here).
  if(NOT MDBX_CLANG_CPU_RT_LINK)
    file(TO_CMAKE_PATH "${MDBX_CLANG_CPU_RT_LIB}" MDBX_CLANG_CPU_RT_LINK)
  endif()
  if(MDBX_CLANG_CPU_RT_LINK AND NOT MDBX_CLANG_CPU_BUILTINS_OK)
    target_link_libraries(mdbx-static INTERFACE "${MDBX_CLANG_CPU_RT_LINK}")
  endif()
endif()


# ######################################################################################################################

# build shared library
if(MDBX_BUILD_SHARED_LIBRARY)
  if((MINGW OR MINGW64) AND MDBX_BUILD_CXX)
    message(
      WARNING
        "Most MinGW versions have various problems with exporting and/or importing C++ template symbols instantiated in a DLL."
    )
  endif()
  add_library(mdbx SHARED ${LIBMDBX_SOURCES})
  set_target_properties(mdbx PROPERTIES PUBLIC_HEADER "${LIBMDBX_PUBLIC_HEADERS}")
  target_compile_definitions(
    mdbx
    PRIVATE LIBMDBX_EXPORTS MDBX_BUILD_SHARED_LIBRARY=1
    INTERFACE LIBMDBX_IMPORTS)
  target_setup_options(mdbx)
  libmdbx_setup_libs(mdbx PRIVATE)
  if(MSVC)
    if(MDBX_NTDLL_EXTRA_IMPLIB AND MDBX_WITHOUT_MSVC_CRT)
      set_property(TARGET mdbx PROPERTY LINK_OPTIONS "$<IF:$<CONFIG:Debug>,,/NODEFAULTLIB>")
    else()
      set_property(TARGET mdbx PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
  else()
    include(CheckLinkerFlag)
    check_linker_flag(C "LINKER:-z,combreloc" HAVE_LINKER_COMBRELOC)
    check_linker_flag(C "LINKER:--gc-sections" HAVE_LINKER_GC_SECTIONS)
    check_linker_flag(C "LINKER:-z,relro" HAVE_LINKER_Z_RELRO)
    check_linker_flag(C "LINKER:-O1" HAVE_LINKER_O1)
    if(HAVE_LINKER_COMBRELOC)
      target_link_options(mdbx PRIVATE "LINKER:-z,combreloc")
    endif()
    if(HAVE_LINKER_GC_SECTIONS)
      target_link_options(mdbx PRIVATE "LINKER:--gc-sections")
    endif()
    if(HAVE_LINKER_Z_RELRO)
      target_link_options(mdbx PRIVATE "LINKER:-z,relro")
    endif()
    if(HAVE_LINKER_O1)
      target_link_options(mdbx PRIVATE "LINKER:-O1")
    endif()
  endif()
  if(CC_HAS_VISIBILITY AND (LTO_ENABLED OR INTERPROCEDURAL_OPTIMIZATION))
    set_target_properties(mdbx PROPERTIES LINK_FLAGS "-fvisibility=hidden")
  endif()
  list(APPEND MDBX_BUILD_FLAGS ${CMAKE_SHARED_LINKER_FLAGS})
  target_include_directories(
    mdbx
    INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
  if(MDBX_CLANG_BUILTINS_LIB)
    target_link_libraries(mdbx PRIVATE "${MDBX_CLANG_BUILTINS_LIB}")
  endif()
  if(MDBX_CLANG_CPU_RT_LIB)
    if(NOT MDBX_CLANG_CPU_RT_LINK)
      file(TO_CMAKE_PATH "${MDBX_CLANG_CPU_RT_LIB}" MDBX_CLANG_CPU_RT_LINK)
    endif()
    if(MDBX_CLANG_CPU_RT_LINK AND NOT MDBX_CLANG_CPU_BUILTINS_OK)
      target_link_libraries(mdbx PRIVATE "${MDBX_CLANG_CPU_RT_LINK}")
    endif()
  endif()
endif()

if(MDBX_BUILD_SHARED_LIBRARY AND MDBX_LINK_TOOLS_NONSTATIC)
  set(TOOL_MDBX_LIB mdbx)

  # use, i.e. don't skip the full RPATH for the build tree
  set(CMAKE_SKIP_BUILD_RPATH FALSE)

  # when building, don't use the install RPATH already (but later on when installing)
  set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)

  # add the automatically determined parts of the RPATH which point to directories outside the build tree to the install
  # RPATH
  set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

  # the RPATH to be used when installing, but only if it's not a system directory
  list(FIND CMAKE_PLATFORM_IMPLICIT_LINK_DIRECTORIES "${CMAKE_INSTALL_PREFIX}/lib" isSystemDir)
  if(isSystemDir EQUAL -1)
    if(${CMAKE_SYSTEM_NAME} STREQUAL "Darwin")
      set(CMAKE_INSTALL_RPATH "@executable_path/../lib")
    else()
      set(CMAKE_INSTALL_RPATH "\$ORIGIN/../lib")
    endif()
  endif()

  if(WIN32)
    # Windows don't have RPATH feature, therefore we should prepare PATH or copy DLL(s)
    set(TOOL_MDBX_DLLCRUTCH "Crutch for ${CMAKE_SYSTEM_NAME}")
    if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_VERSION VERSION_LESS 3.0)
      # will use LOCATION property to compose DLLPATH
      cmake_policy(SET CMP0026 OLD)
    endif()
  else()
    set(TOOL_MDBX_DLLCRUTCH FALSE)
  endif()
else()
  set(TOOL_MDBX_LIB mdbx-static)
  set(TOOL_MDBX_DLLCRUTCH FALSE)
endif()

# build mdbx-tools
if(MDBX_BUILD_TOOLS)
  if(MDBX_AMALGAMATED_SOURCE)
    # @anchor: cmake-wingetopt-sources
    set(WINGETOPT_SRC ${MDBX_SOURCE_DIR}/mdbx-wingetopt.h)
  else()
    set(WINGETOPT_SRC ${MDBX_SOURCE_DIR}/tools/wingetopt.c ${MDBX_SOURCE_DIR}/tools/wingetopt.h)
  endif()
  if(NOT WIN32)
    set(WINGETOPT_SRC "")
  endif()

  foreach(
    TOOL
    chk
    copy
    stat
    dump
    load
    drop
    defrag)
    if(MDBX_AMALGAMATED_SOURCE)
      add_executable(mdbx_${TOOL} mdbx.h ${MDBX_SOURCE_DIR}/mdbx_${TOOL}.c ${WINGETOPT_SRC})
    else()
      add_executable(mdbx_${TOOL} mdbx.h ${MDBX_SOURCE_DIR}/tools/${TOOL}.c ${WINGETOPT_SRC})
    endif()
    if(NOT C_FALLBACK_GNU11 AND NOT C_FALLBACK_11)
      set_target_properties(mdbx_${TOOL} PROPERTIES C_STANDARD ${MDBX_C_STANDARD} C_STANDARD_REQUIRED ON)
    endif()
    target_setup_options(mdbx_${TOOL})
    target_link_libraries(mdbx_${TOOL} ${TOOL_MDBX_LIB})
  endforeach()
endif()

# ######################################################################################################################

# mdbx-shared-lib installation
if(NOT DEFINED MDBX_DLL_INSTALL_DESTINATION)
  if(WIN32)
    set(MDBX_DLL_INSTALL_DESTINATION ${CMAKE_INSTALL_BINDIR})
  else()
    set(MDBX_DLL_INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR})
  endif()
endif()
if(MDBX_BUILD_SHARED_LIBRARY)
  if(CMAKE_VERSION VERSION_LESS 3.12)
    install(
      TARGETS mdbx
      EXPORT libmdbx
      LIBRARY DESTINATION ${MDBX_DLL_INSTALL_DESTINATION} COMPONENT runtime
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT devel)
  else()
    install(
      TARGETS mdbx
      EXPORT libmdbx
      LIBRARY DESTINATION ${MDBX_DLL_INSTALL_DESTINATION}
              COMPONENT runtime
              NAMELINK_COMPONENT devel
      OBJECTS DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT devel)
  endif()
endif(MDBX_BUILD_SHARED_LIBRARY)

# mdbx-tools installation
if(MDBX_BUILD_TOOLS)
  if(NOT DEFINED MDBX_TOOLS_INSTALL_DESTINATION)
    set(MDBX_TOOLS_INSTALL_DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  install(
    TARGETS mdbx_chk
            mdbx_stat
            mdbx_copy
            mdbx_dump
            mdbx_load
            mdbx_drop
            mdbx_defrag
    RUNTIME DESTINATION ${MDBX_TOOLS_INSTALL_DESTINATION} COMPONENT runtime)
  if(MDBX_INSTALL_MANPAGES)
    if(NOT DEFINED MDBX_MAN_INSTALL_DESTINATION)
      set(MDBX_MAN_INSTALL_DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
    endif()
    install(
      FILES "${MDBX_SOURCE_DIR}/man1/mdbx_chk.1" "${MDBX_SOURCE_DIR}/man1/mdbx_stat.1"
            "${MDBX_SOURCE_DIR}/man1/mdbx_copy.1" "${MDBX_SOURCE_DIR}/man1/mdbx_dump.1"
            "${MDBX_SOURCE_DIR}/man1/mdbx_load.1" "${MDBX_SOURCE_DIR}/man1/mdbx_drop.1"
            "${MDBX_SOURCE_DIR}/man1/mdbx_defrag.1"
      DESTINATION ${MDBX_MAN_INSTALL_DESTINATION}
      COMPONENT doc)
  endif()
endif(MDBX_BUILD_TOOLS)

# mdbx-static-lib installation
if(MDBX_INSTALL_STATIC)
  if(CMAKE_VERSION VERSION_LESS 3.12)
    install(
      TARGETS mdbx-static
      EXPORT libmdbx
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      OBJECTS DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT devel)
  else()
    install(
      TARGETS mdbx-static
      EXPORT libmdbx
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
              COMPONENT devel
              NAMELINK_COMPONENT devel
      OBJECTS DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT devel
      PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT devel)
  endif()
endif(MDBX_INSTALL_STATIC)

# CMake package config: export the installed targets so that an installed tree
# (and, transitively, the Conan package) is usable via find_package(mdbx CONFIG).
if(MDBX_BUILD_SHARED_LIBRARY OR MDBX_INSTALL_STATIC)
  install(
    EXPORT libmdbx
    FILE libmdbx-targets.cmake
    NAMESPACE mdbx::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mdbx)
  include(CMakePackageConfigHelpers)
  configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/mdbx-config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/mdbx-config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mdbx)
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/mdbx-config-version.cmake"
    VERSION ${MDBX_VERSION}
    COMPATIBILITY SameMajorVersion)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/mdbx-config.cmake"
                "${CMAKE_CURRENT_BINARY_DIR}/mdbx-config-version.cmake"
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mdbx)
endif()

#> dist-cutoff-begin
# In the development tree the C++ header mdbx.h++ is not amalgamated and
# includes the mdbx++/ sub-directory; install it as well. The dist-package
# is always amalgamated, so this is skipped there.
if(MDBX_BUILD_CXX AND NOT MDBX_AMALGAMATED_SOURCE)
  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/mdbx++"
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
          FILES_MATCHING PATTERN "*.h++")
endif()
#< dist-cutoff-end

# ######################################################################################################################

# collect options & build info
if(NOT DEFINED MDBX_BUILD_TIMESTAMP)
  if(NOT "$ENV{SOURCE_DATE_EPOCH}" STREQUAL "")
    set(MDBX_BUILD_TIMESTAMP "$ENV{SOURCE_DATE_EPOCH}")
  else()
    string(TIMESTAMP MDBX_BUILD_TIMESTAMP UTC)
  endif()
endif()
set(MDBX_BUILD_FLAGS ${CMAKE_C_FLAGS})
if(MDBX_BUILD_CXX)
  list(APPEND MDBX_BUILD_FLAGS ${CMAKE_CXX_FLAGS})
endif()

# append cmake's build-type flags and defines
if(NOT CMAKE_CONFIGURATION_TYPES)
  list(APPEND MDBX_BUILD_FLAGS ${CMAKE_C_FLAGS_${CMAKE_BUILD_TYPE_UPPERCASE}})
  if(MDBX_BUILD_CXX)
    list(APPEND MDBX_BUILD_FLAGS ${CMAKE_CXX_FLAGS_${CMAKE_BUILD_TYPE_UPPERCASE}})
  endif()
endif()

# choice target to fetch definitions and options
if(MDBX_BUILD_SHARED_LIBRARY)
  set(target4fetch mdbx)
else()
  set(target4fetch mdbx-static)
endif()

# get definitions
get_target_property(defs_list ${target4fetch} COMPILE_DEFINITIONS)
if(defs_list)
  list(APPEND MDBX_BUILD_FLAGS ${defs_list})
endif()

# get target compile options & flags
get_target_property(options_list ${target4fetch} COMPILE_OPTIONS)
if(options_list)
  list(APPEND MDBX_BUILD_FLAGS ${options_list})
endif()
get_target_property(options_list ${target4fetch} COMPILE_FLAGS)
if(options_list)
  list(APPEND MDBX_BUILD_FLAGS ${options_list})
endif()

separate_arguments(MDBX_BUILD_FLAGS)
list(REMOVE_DUPLICATES MDBX_BUILD_FLAGS)
string(REPLACE ";" " " MDBX_BUILD_FLAGS "${MDBX_BUILD_FLAGS}")
if(CMAKE_CONFIGURATION_TYPES)
  # add dynamic part via per-configuration define
  message(STATUS "MDBX Compile Flags: ${MDBX_BUILD_FLAGS} <AND CONFIGURATION DEPENDENT>")
  add_definitions(
    -DMDBX_BUILD_FLAGS_CONFIG="$<$<CONFIG:Debug>:${CMAKE_C_FLAGS_DEBUG} ${CMAKE_C_DEFINES_DEBUG}>$<$<CONFIG:Release>:${CMAKE_C_FLAGS_RELEASE} ${CMAKE_C_DEFINES_RELEASE}>$<$<CONFIG:RelWithDebInfo>:${CMAKE_C_FLAGS_RELWITHDEBINFO} ${CMAKE_C_DEFINES_RELWITHDEBINFO}>$<$<CONFIG:MinSizeRel>:${CMAKE_C_FLAGS_MINSIZEREL} ${CMAKE_C_DEFINES_MINSIZEREL}>"
  )
else()
  message(STATUS "MDBX Compile Flags: ${MDBX_BUILD_FLAGS}")
endif()

# get compiler info
execute_process(
  COMMAND sh -c "${CMAKE_C_COMPILER} --version | head -1"
  OUTPUT_VARIABLE MDBX_BUILD_COMPILER
  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
  RESULT_VARIABLE rc)
if(rc OR NOT MDBX_BUILD_COMPILER)
  string(STRIP "${CMAKE_C_COMPILER_ID}-${CMAKE_C_COMPILER_VERSION}" MDBX_BUILD_COMPILER)
endif()

# make a build-target triplet
if(CMAKE_C_COMPILER_TARGET)
  set(MDBX_BUILD_TARGET "${CMAKE_C_COMPILER_TARGET}")
else()
  if(CMAKE_C_COMPILER_ARCHITECTURE_ID)
    string(STRIP "${CMAKE_C_COMPILER_ARCHITECTURE_ID}" MDBX_BUILD_TARGET)
  elseif(CMAKE_GENERATOR_PLATFORM AND NOT CMAKE_GENERATOR_PLATFORM STREQUAL CMAKE_SYSTEM_NAME)
    string(STRIP "${CMAKE_GENERATOR_PLATFORM}" MDBX_BUILD_TARGET)
  elseif(CMAKE_SYSTEM_ARCH)
    string(STRIP "${CMAKE_SYSTEM_ARCH}" MDBX_BUILD_TARGET)
  elseif(CMAKE_LIBRARY_ARCHITECTURE)
    string(STRIP "${CMAKE_LIBRARY_ARCHITECTURE}" MDBX_BUILD_TARGET)
  elseif(CMAKE_SYSTEM_PROCESSOR)
    string(STRIP "${CMAKE_SYSTEM_PROCESSOR}" MDBX_BUILD_TARGET)
  else()
    set(MDBX_BUILD_TARGET "unknown")
  endif()
  if(CMAKE_C_COMPILER_ABI AND NOT (CMAKE_C_COMPILER_ABI MATCHES ".*${MDBX_BUILD_TARGET}.*"
                                   OR MDBX_BUILD_TARGET MATCHES ".*${CMAKE_C_COMPILER_ABI}.*"))
    string(CONCAT MDBX_BUILD_TARGET "${MDBX_BUILD_TARGET}-${CMAKE_C_COMPILER_ABI}")
  endif()
  if(CMAKE_C_PLATFORM_ID
     AND NOT (CMAKE_SYSTEM_NAME AND (CMAKE_C_PLATFORM_ID MATCHES ".*${CMAKE_SYSTEM_NAME}.*"
                                     OR CMAKE_SYSTEM_NAME MATCHES ".*${CMAKE_C_PLATFORM_ID}.*"))
     AND NOT (CMAKE_C_PLATFORM_ID MATCHES ".*${CMAKE_C_PLATFORM_ID}.*" OR MDBX_BUILD_TARGET MATCHES
                                                                          ".*${CMAKE_C_PLATFORM_ID}.*"))
    string(CONCAT MDBX_BUILD_TARGET "${MDBX_BUILD_TARGET}-${CMAKE_C_COMPILER_ABI}")
  endif()
  if(CMAKE_SYSTEM_NAME)
    string(CONCAT MDBX_BUILD_TARGET "${MDBX_BUILD_TARGET}-${CMAKE_SYSTEM_NAME}")
  endif()
endif()

# provide build-type
if(CMAKE_CONFIGURATION_TYPES)
  # via per-configuration define
  add_definitions(-DMDBX_BUILD_TYPE="$<CONFIG>")
  set(MDBX_BUILD_TYPE "<CONFIGURATION DEPENDENT>")
else()
  set(MDBX_BUILD_TYPE ${CMAKE_BUILD_TYPE})
endif()

# options
set(options VERSION C_COMPILER CXX_COMPILER MDBX_BUILD_TARGET MDBX_BUILD_TYPE ${MDBX_BUILD_OPTIONS})
foreach(item IN LISTS options)
  if(DEFINED ${item})
    set(value "${${item}}")
  elseif(DEFINED MDBX_${item})
    set(item MDBX_${item})
    set(value "${${item}}")
  elseif(DEFINED CMAKE_${item})
    set(item CMAKE_${item})
    set(value "${${item}}")
  else()
    set(value "AUTO (not pre-defined explicitly)")
  endif()
  message(STATUS "${item}: ${value}")
endforeach(item)

# provide config-cmake.h for library build info
file(REMOVE "${MDBX_SOURCE_DIR}/config-cmake.h")
# @anchor: cmake-configure-config-cmake
configure_file("${MDBX_SOURCE_DIR}/config.h.in" "${CMAKE_CURRENT_BINARY_DIR}/config-cmake.h" ESCAPE_QUOTES)
add_definitions(-DMDBX_CONFIG_H="${CMAKE_CURRENT_BINARY_DIR}/config-cmake.h")

# ######################################################################################################################

if(MDBX_ENABLE_TESTS)
  if(MDBX_BUILD_EXAMPLES)
    add_subdirectory(examples)
  endif()
  #> dist-cutoff-begin
  include(cmake/testing.cmake)
  if(NOT MDBX_AMALGAMATED_SOURCE AND NOT_SUBPROJECT)
    add_subdirectory(tests)
  endif()
  #< dist-cutoff-end
endif()

# ######################################################################################################################
#> dist-cutoff-begin
option(MDBX_BUILD_MCP_MEMORY "Build shared-graph-memory Python module (dev-only)" OFF)

if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
  set(MDBX_CAN_RUN_HOST_TESTS FALSE CACHE INTERNAL "can run tests in the host environment" FORCE)
else()
  set(MDBX_CAN_RUN_HOST_TESTS TRUE CACHE INTERNAL "can run tests in the host environment" FORCE)
endif()

if(MDBX_BUILD_MCP_MEMORY AND NOT MDBX_AMALGAMATED_SOURCE AND NOT_SUBPROJECT)
  include(CTest)
  add_subdirectory(skynet/MCP-shared-graph-memory)
endif()
#< dist-cutoff-end
# ######################################################################################################################

if(NOT SUBPROJECT)
  set(PACKAGE "libmdbx")
  set(CPACK_PACKAGE_VERSION_MAJOR ${MDBX_VERSION_MAJOR})
  set(CPACK_PACKAGE_VERSION_MINOR ${MDBX_VERSION_MINOR})
  set(CPACK_PACKAGE_VERSION_PATCH ${MDBX_VERSION_PATCH})
  set(CPACK_PACKAGE_VERSION_TWEAK ${MDBX_VERSION_TWEAK})
  set(PACKAGE_VERSION ${MDBX_VERSION})
  message(STATUS "libmdbx package version is ${PACKAGE_VERSION}")
endif()

cmake_policy(POP)
