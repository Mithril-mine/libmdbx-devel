# Copyright (c) 2012-2024 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> ###############################################
# SPDX-License-Identifier: Apache-2.0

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
endif()

include(CTest)
if(BUILD_TESTING)

  if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    message(WARNING "No emulator to run cross-compiled tests")
    add_test(NAME fake_since_no_crosscompiling_emulator COMMAND ${CMAKE_COMMAND} -E echo
                                                                "No emulator to run cross-compiled tests")
  endif()

  # @anchor: testing-cmake-gtest-discovery
  if(NOT GTEST_FOUND AND NOT (DEFINED BUILD_GTEST AND BUILD_GTEST))
    # Expected GTest was already found and/or pointed via ${gtest_root}, otherwise will search at ${gtest_paths}
    # locations, if defined or default ones.
    if(DEFINED CONAN_RUNTIME_LIB_DIRS)
      message(STATUS "Peek GTest from \"${CONAN_RUNTIME_LIB_DIRS}\"")
      find_package(GTest REQUIRED)
      set(GTEST_FOUND TRUE)
    else()
      find_package(GTest)
    endif()
  endif()

  if(NOT GTEST_FOUND)
    message(STATUS "Lookup GoogleTest sources...")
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
      if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
        set(gtest_paths
            $ENV{SystemDrive}/
            $ENV{SystemDrive}/Source
            $ENV{USERPROFILE}/Source
            $ENV{PUBLIC}/Source
            $ENV{SystemDrive}/Source/Repos
            $ENV{USERPROFILE}/Source/Repos
            $ENV{PUBLIC}/Source/Repos)
      else()
        set(gtest_paths /usr/src /usr/local /usr/local/src)
      endif()
    endif()
    # message(STATUS "gtest_paths = ${gtest_paths}")

    find_path(
      gtest_root
      NAMES CMakeLists.txt
      PATHS ${gtest_paths} "${CMAKE_BINARY_DIR}/googletest-src"
      PATH_SUFFIXES googletest/googletest gtest/googletest gtest
      NO_DEFAULT_PATH NO_CMAKE_PATH)

    if(gtest_root)
      message(STATUS "Found GoogleTest sources at ${gtest_root}")
    elseif(CMAKE_VERSION VERSION_LESS 3.5)
      message(STATUS "GoogleTest not found, but to build it from source required CMake >= 3.5")
    else()
      if(NOT DEFINED GTEST_USE_VERSION
         OR GTEST_USE_VERSION STREQUAL "master"
         OR GTEST_USE_VERSION STREQUAL "main"
         OR GTEST_USE_VERSION STREQUAL "LAST_RELEASE")
        set(GTEST_CLONE_TAG "main")
      else()
        set(GTEST_CLONE_TAG "origin/${GTEST_USE_VERSION}")
      endif()
      if(NOT DEFINED GTEST_CLONE_URL)
        set(GTEST_CLONE_URL https://github.com/google/googletest.git)
      endif()

      message(
        STATUS
          "Not found GoogleTest sources, downloading it (GTEST_CLONE_URL: ${GTEST_CLONE_URL}, GTEST_CLONE_TAG: ${GTEST_CLONE_TAG})..."
      )
      configure_file(${CMAKE_CURRENT_LIST_DIR}/googletest-download.cmake.in
                     ${CMAKE_BINARY_DIR}/googletest-download/CMakeLists.txt)
      execute_process(
        COMMAND ${CMAKE_COMMAND} -G "${CMAKE_GENERATOR}" .
        RESULT_VARIABLE result
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/googletest-download)
      if(result)
        message(FATAL_ERROR "Prepare step for GoogleTest failed: ${result}")
      else()
        execute_process(
          COMMAND ${CMAKE_COMMAND} --build .
          RESULT_VARIABLE result
          WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/googletest-download)
        if(result)
          message(FATAL_ERROR "Download step for GoogleTest failed: ${result}")
        else()
          set(gtest_root "${CMAKE_BINARY_DIR}/googletest-src")
        endif()
      endif()
    endif()

    if(gtest_root)
      get_filename_component(gtest_root "${gtest_root}" REALPATH)
      if(EXISTS "${gtest_root}/../googlemock/CMakeLists.txt" AND EXISTS "${gtest_root}/../CMakeLists.txt")
        get_filename_component(gtest_root "${gtest_root}/.." ABSOLUTE)
      endif()

      if(DEFINED GTEST_USE_VERSION AND IS_DIRECTORY "${gtest_root}/.git")
        find_program(GIT git)
        if(GIT)
          if(GTEST_USE_VERSION STREQUAL "LAST_RELEASE")
            # get list of remote branches like 'v1.10.x'
            execute_process(
              COMMAND "${GIT}" branch --remote --sort=-version:refname --list "origin/v[0-9.]*.x" --no-color
              WORKING_DIRECTORY "${gtest_root}"
              RESULT_VARIABLE result
              OUTPUT_VARIABLE branch_list
              OUTPUT_STRIP_TRAILING_WHITESPACE)
            set(branch_last_release "")
            if(result EQUAL 0)
              string(REGEX REPLACE "\n" ";" branch_list "${branch_list}")
              list(LENGTH branch_list length)
              if(length GREATER 0)
                list(GET branch_list 0 branch_last_release)
                string(REGEX REPLACE "^  " "" branch_last_release "${branch_last_release}")
                message(STATUS "GoogleTest last like-release branch: ${branch_last_release}")
                execute_process(
                  COMMAND "${GIT}" checkout --detach "${branch_last_release}"
                  WORKING_DIRECTORY "${gtest_root}"
                  RESULT_VARIABLE result)
              endif()
            endif()
            if(branch_last_release STREQUAL "")
              # no suitable branch, get list of tags
              set(tag_last_release "")
              execute_process(
                COMMAND ${GIT} tag --sort=-version:refname
                WORKING_DIRECTORY "${gtest_root}"
                OUTPUT_VARIABLE tag_list
                OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE result)
              if(result EQUAL 0)
                string(REGEX REPLACE "\n" ";" tag_list "${tag_list}")
                list(LENGTH tag_list length)
                if(length GREATER 0)
                  list(GET tag_list 0 tag_last_release)
                  message(STATUS "GoogleTest last like-release tag: ${tag_last_release}")
                  execute_process(COMMAND "${GIT}" checkout --detach "${tag_last_release}"
                                  WORKING_DIRECTORY "${gtest_root}")
                endif()
              endif()
            endif()
          else()
            execute_process(COMMAND "${GIT}" checkout --detach "${GTEST_USE_VERSION}" WORKING_DIRECTORY "${gtest_root}")
          endif()
        endif(GIT)
      endif()

      unset(GTEST_INCLUDE_DIR CACHE)
      unset(GTEST_LIBRARY CACHE)
      unset(GTEST_LIBRARY_DEBUG CACHE)
      unset(GTEST_MAIN_LIBRARY CACHE)
      unset(GTEST_MAIN_LIBRARY_DEBUG CACHE)
      unset(GTEST_BOTH_LIBRARIES CACHE)
      unset(GTEST_FOUND CACHE)

      # Prevent overriding the parent project's compiler/linker settings on Windows
      set(gtest_force_shared_crt
          ON
          CACHE BOOL "" FORCE)

      # GoogleTest must NOT be gcov-instrumented: our global ENABLE_GCOV flags
      # (-fprofile-arcs -ftest-coverage, see cmake/compiler.cmake) would make the
      # gtest target pull its own __gcov_init/__gcov_exit (libgcov.a), which then
      # conflicts with the same symbols when the test executables link against
      # libmdbx + libgtest.dll ("multiple definition of '__gcov_init'").
      # Safely drop the flags for the duration of add_subdirectory(gtest).
      if(ENABLE_GCOV AND (MINGW OR MSYS OR CYGWIN))
        set(_saved_c_cxx_flags "${CMAKE_C_FLAGS}|${CMAKE_CXX_FLAGS}")
        string(REPLACE "-fprofile-arcs" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
        string(REPLACE "-ftest-coverage" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
        string(REPLACE "-fprofile-arcs" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        string(REPLACE "-ftest-coverage" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
      endif()

      # Add googletest directly to our build. This defines the gtest and gtest_main targets.
      add_subdirectory(${gtest_root} ${CMAKE_BINARY_DIR}/googletest-build EXCLUDE_FROM_ALL)

      if(ENABLE_GCOV AND (MINGW OR MSYS OR CYGWIN))
        string(REPLACE "|" ";" _saved_c_cxx "${_saved_c_cxx_flags}")
        list(GET _saved_c_cxx 0 CMAKE_C_FLAGS)
        list(GET _saved_c_cxx 1 CMAKE_CXX_FLAGS)
        unset(_saved_c_cxx)
        unset(_saved_c_cxx_flags)
      endif()
      if(CMAKE_INTERPROCEDURAL_OPTIMIZATION AND NOT CMAKE_VERSION VERSION_LESS 3.9)
        file(READ ${gtest_root}/CMakeLists.txt variable gtest_cmake_content)
        string(TOLOWER "${gtest_cmake_content}" gtest_cmake_content)
        string(FIND "${gtest_cmake_content}" "check_ipo_supported" gtest_ipo_supported)
        if(NOT gtest_ipo_supported OR gtest_ipo_supported LESS 1)
          message(
            STATUS
              "Disable INTERPROCEDURAL_OPTIMIZATION for GoogleTest (CMake-3.9's check_ipo_supported NOT FOUND inside)")
          if(TARGET gtest)
            set_property(TARGET gtest gtest_main PROPERTY INTERPROCEDURAL_OPTIMIZATION FALSE)
          endif()
          if(TARGET gmock)
            set_property(TARGET gmock gmock_main PROPERTY INTERPROCEDURAL_OPTIMIZATION FALSE)
          endif()
        endif()
      endif()
      if(TARGET gtest)
        set_target_properties(gtest gtest_main PROPERTIES SKIP_BUILD_RPATH FALSE MACOSX_RPATH TRUE)
      endif()
      if(TARGET gmock)
        set_target_properties(gmock gmock_main PROPERTIES SKIP_BUILD_RPATH FALSE MACOSX_RPATH TRUE)
      endif()

      list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_11 local_HAS_CXX11)
      list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_14 local_HAS_CXX14)
      list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_17 local_HAS_CXX17)
      list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_20 local_HAS_CXX20)
      list(FIND CMAKE_CXX_COMPILE_FEATURES cxx_std_23 local_HAS_CXX23)
      if(NOT DEFINED GTEST_CXX_STANDARD)
        if(DEFINED CMAKE_CXX_STANDARD)
          set(GTEST_CXX_STANDARD ${CMAKE_CXX_STANDARD})
        elseif(NOT local_HAS_CXX23 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS
                                                                               12))
          set(GTEST_CXX_STANDARD 23)
        elseif(NOT local_HAS_CXX20 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS
                                                                               10))
          set(GTEST_CXX_STANDARD 20)
        elseif(NOT local_HAS_CXX17 LESS 0 AND NOT (CMAKE_COMPILER_IS_CLANG AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 5
                                                  ))
          set(GTEST_CXX_STANDARD 17)
        elseif(NOT local_HAS_CXX14 LESS 0)
          set(GTEST_CXX_STANDARD 14)
        elseif(
          NOT local_HAS_CXX11 LESS 0
          OR CXX_FALLBACK_GNU11
          OR CXX_FALLBACK_11)
          set(GTEST_CXX_STANDARD 11)
        endif()
      endif()
      if(GTEST_CXX_STANDARD)
        message(STATUS "Use C++${GTEST_CXX_STANDARD} for GoogleTest")
        if(CMAKE_VERSION VERSION_LESS 3.1)
          if(CXX_FALLBACK_GNU11)
            target_compile_options(gtest PRIVATE "-std=gnu++${GTEST_CXX_STANDARD}")
            target_compile_options(gtest_main PRIVATE "-std=gnu++${GTEST_CXX_STANDARD}")
          else()
            target_compile_options(gtest PRIVATE "-std=c++${GTEST_CXX_STANDARD}")
            target_compile_options(gtest_main PRIVATE "-std=c++${GTEST_CXX_STANDARD}")
          endif()
        else()
          target_compile_features(gtest PRIVATE "cxx_std_${GTEST_CXX_STANDARD}")
          target_compile_features(gtest_main PRIVATE "cxx_std_${GTEST_CXX_STANDARD}")
        endif()
      endif()

      if(CC_HAS_WERROR)
        if(MSVC)
          set(local_warn_no_error "/WX-")
        else()
          set(local_warn_no_error "-Wno-error")
        endif()
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug"
           AND NOT CMAKE_INTERPROCEDURAL_OPTIMIZATION
           AND NOT LTO_ENABLED)
          if(CC_HAS_OMINIMAL)
            set(local_minimal_optimize "-Ominimal")
          elseif(CMAKE_COMPILER_IS_CLANG OR CMAKE_COMPILER_IS_GNUCC)
            set(local_minimal_optimize "-O1")
          else()
            set(local_minimal_optimize "")
          endif()
        endif()
        target_compile_options(gtest PRIVATE ${local_warn_no_error} ${local_minimal_optimize})
        target_compile_options(gtest_main PRIVATE ${local_warn_no_error} ${local_minimal_optimize})
        unset(local_warn_no_error)
        unset(local_minimal_optimize)
      endif()

      set(GTEST_BOTH_LIBRARIES gtest_main gtest)
      add_library(GTest::GTest ALIAS gtest)
      add_library(GTest::Main ALIAS gtest_main)
      set(GTEST_FOUND TRUE)
    endif()
  endif()

  if(GTEST_FOUND)
    if(CMAKE_VERSION VERSION_LESS 3.8)
      set(UT_LIBRARIES gtest_main gtest ${CMAKE_THREAD_LIBS_INIT})
    else()
      set(UT_LIBRARIES GTest::Main GTest::GTest ${CMAKE_THREAD_LIBS_INIT})
    endif()

    # ------------------------------------------------------------------------
    # GoogleTest advertises its own minimum standard as INTERFACE_COMPILE_FEATURES
    # `cxx_std_NN` (e.g. `cxx_std_17` for v1.15+). CMake raises a client target to
    # the maximum of its CXX_STANDARD and every linked INTERFACE feature, which
    # would silently build the tests at a newer standard than the library and,
    # worse, make the probe below measure that raised standard instead of the real
    # requirement.
    #
    # The imported GoogleTest targets are read-only and their feature demand cannot
    # be removed, so a private INTERFACE target is created instead: it carries the
    # include directories and links the real library files, but declares no
    # compile-feature requirement. Both the probe and the gtest test targets link
    # this wrapper, so the requested CXX_STANDARD pins the actual standard.
    # ------------------------------------------------------------------------
    if(GTEST_FOUND)
      # The system (imported) GoogleTest targets are read-only and publish
      # INTERFACE_COMPILE_FEATURES "cxx_std_NN" (17 for v1.15+, 14 for 1.14).
      # Leaving them linked as targets would silently raise every client that
      # requests C++11/14 to the GoogleTest minimum, desynchronizing the tests
      # from the library. They are already compiled, so only the feature demand
      # matters for clients: a wrapper INTERFACE target links the real library
      # files via "$<TARGET_FILE:...>", which carries the link but no feature
      # demand, and pins the requested standard.
      #
      # The bundled (add_subdirectory) GoogleTest is built with
      # GTEST_CXX_STANDARD = the requested standard (see below) and is only
      # enabled when the requested standard is at least GoogleTest's minimum
      # (the probe gates it). Its own PUBLIC cxx_std_NN then matches or is
      # below the requested standard, so the plain targets can be linked
      # directly without a wrapper or a double -l.
      foreach(_gt_candidate gtest_main gtest)
        if(TARGET ${_gt_candidate})
          set(_gtest_is_bundled TRUE)
          break()
        endif()
      endforeach()
      unset(_gt_candidate)

      if(_gtest_is_bundled)
        # Bundled mode: plain target link, no wrapper needed.
        # gtest_main нет: общий main — в tests/ut/test-env.c++ (см. UT_LIBRARIES).
        set(UT_LIBRARIES gtest ${CMAKE_THREAD_LIBS_INIT})
      else()
        # System mode: wrapper over the real library files.
        add_library(mdbx_gtest_link INTERFACE)
        set(gtest_link_files "")
        set(gtest_include_dirs "")
        foreach(_gt_candidate GTest::gtest_main GTest::gtest gtest_main gtest)
          if(TARGET ${_gt_candidate})
            list(APPEND gtest_link_files "$<TARGET_FILE:${_gt_candidate}>")
          endif()
        endforeach()
        foreach(_gt_candidate GTest::gtest GTest::GTest gtest)
          if(TARGET ${_gt_candidate})
            get_target_property(_gt_includes ${_gt_candidate} INTERFACE_INCLUDE_DIRECTORIES)
            if(_gt_includes)
              list(APPEND gtest_include_dirs ${_gt_includes})
            endif()
            unset(_gt_includes)
          endif()
        endforeach()
        if(gtest_include_dirs)
          target_include_directories(mdbx_gtest_link INTERFACE ${gtest_include_dirs})
        endif()
        if(gtest_link_files)
          list(REMOVE_DUPLICATES gtest_link_files)
          target_link_libraries(mdbx_gtest_link INTERFACE ${gtest_link_files} ${CMAKE_THREAD_LIBS_INIT})
        endif()
        unset(gtest_link_files)
        unset(gtest_include_dirs)
        set(UT_LIBRARIES mdbx_gtest_link ${CMAKE_THREAD_LIBS_INIT})
      endif()
      unset(_gtest_is_bundled)
    endif()

    # ------------------------------------------------------------------------
    # Discover the minimum C++ standard the *already built* GoogleTest accepts.
    #
    # GoogleTest 1.15+ hard-requires C++17 (`#error C++ versions less than
    # C++17 are not supported` in gtest-port.h) and publishes that as an
    # INTERFACE_COMPILE_FEATURES `cxx_std_17` requirement, which CMake silently
    # raises every client target to — even when the user asked for C++11/14.
    # That desynchronized the library (built at the requested standard) from
    # the tests (built at C++17), so `mdbx::default_allocator` and
    # `mdbx::path` differed between them and linking failed with undefined
    # `buffer<polymorphic_allocator>` / `env::remove(filesystem::path)` symbols.
    #
    # The version is therefore not assumed but probed from the real headers, so
    # an older GoogleTest (1.14 needs C++14, <=1.12 needs C++11) is used to its
    # full extent. Nothing is downloaded: only the GoogleTest that was found.
    # ------------------------------------------------------------------------
    set(gtest_probe_target "")
    foreach(_gt_candidate GTest::gtest GTest::GTest gtest)
      if(TARGET ${_gt_candidate})
        set(gtest_probe_target ${_gt_candidate})
        break()
      endif()
    endforeach()

    if(gtest_probe_target AND CMAKE_CXX_COMPILER_LOADED)
      get_target_property(gtest_probe_includes ${gtest_probe_target} INTERFACE_INCLUDE_DIRECTORIES)
      include(CMakePushCheckState)
      include(CheckCXXSourceCompiles)

      # The probe sources are tiny; compile them quietly to keep the configure
      # log readable.
      set(gtest_probe_code [[
#include <gtest/gtest.h>
/* Defines exactly the compile-time requirement of GoogleTest's headers; the
 * program intentionally never references any testing::* symbol, so this probe
 * does not need to link against the prebuilt GoogleTest libraries. */
int main() { return 0; }
]])

      set(GTEST_MIN_CXX_STANDARD "")
      # Probe the user-requested standard first (the common case), then walk up
      # to report an accurate minimum in the diagnostic message.
      set(gtest_probe_standards "")
      if(MDBX_CXX_STANDARD AND NOT MDBX_CXX_STANDARD LESS 11)
        list(APPEND gtest_probe_standards ${MDBX_CXX_STANDARD})
      endif()
      foreach(_std 11 14 17 20 23)
        list(FIND gtest_probe_standards ${_std} _already)
        if(_already LESS 0)
          list(APPEND gtest_probe_standards ${_std})
        endif()
      endforeach()

      foreach(_std IN LISTS gtest_probe_standards)
        if(NOT GTEST_MIN_CXX_STANDARD)
          # check_cxx_source_compiles() ignores CMAKE_CXX_STANDARD, so the
          # standard must be spelled out as an explicit flag — otherwise the
          # probe runs at the compiler default and reports a false success.
          # For GCC/Clang the explicit flag is mandatory: an empty (default)
          # flag would compile at gnu++17 and wrongly "pass" C++11. Only MSVC
          # may fall back to no flag, because it has no /std:c++11 and CMake
          # relies on its default level (C++14) for the older standards.
          set(gtest_probe_flags "")
          if(MSVC)
            if(_std EQUAL 23)
              set(gtest_probe_flags "/std:c++latest")
            elseif(NOT _std LESS 14)
              set(gtest_probe_flags "/std:c++${_std}")
            else()
              set(gtest_probe_flags "/std:c++14")
            endif()
            # MSVC default level is the last-resort candidate for C++11/14.
            list(APPEND gtest_probe_flags "")
          elseif(_std EQUAL 23)
            set(gtest_probe_flags "-std=gnu++23;-std=gnu++2b;-std=c++23;-std=c++2b")
          elseif(CXX_FALLBACK_GNU11)
            set(gtest_probe_flags "-std=gnu++${_std}")
          else()
            set(gtest_probe_flags "-std=c++${_std}")
          endif()

          cmake_push_check_state()
          set(CMAKE_CXX_STANDARD ${_std})
          set(CMAKE_CXX_STANDARD_REQUIRED ON)
          set(CMAKE_CXX_EXTENSIONS ON)
          if(gtest_probe_includes)
            set(CMAKE_REQUIRED_INCLUDES ${gtest_probe_includes})
          endif()
          # No linking needed: the probe only references GoogleTest's headers.

          set(gtest_probe_ok "")
          foreach(_flag IN LISTS gtest_probe_flags)
            if(NOT gtest_probe_ok)
              # Build a cache-safe variable name from the flag.
              string(REGEX REPLACE "[^A-Za-z0-9]" "" _flag_id "${_flag}")
              if(NOT _flag_id)
                set(_flag_id "compilerdefault")
              endif()
              set(CMAKE_REQUIRED_FLAGS ${_flag})
              check_cxx_source_compiles("${gtest_probe_code}" GTEST_WORKS_AT_CXX${_std}_${_flag_id})
              if(GTEST_WORKS_AT_CXX${_std}_${_flag_id})
                set(gtest_probe_ok TRUE)
              endif()
            endif()
          endforeach()
          cmake_pop_check_state()

          if(gtest_probe_ok)
            set(GTEST_MIN_CXX_STANDARD ${_std})
          endif()
        endif()
      endforeach()
      unset(gtest_probe_standards)
      unset(gtest_probe_flags)
      unset(gtest_probe_ok)
      unset(gtest_probe_code)
      unset(gtest_probe_includes)
      unset(gtest_probe_target)
      unset(_std)
      unset(_flag)
      unset(_flag_id)

      if(NOT GTEST_MIN_CXX_STANDARD)
        message(
          WARNING
            "GoogleTest is unusable with any C++ standard from 11 to 23; the gtest-based tests will not be built.")
      elseif(MDBX_CXX_STANDARD AND MDBX_CXX_STANDARD LESS GTEST_MIN_CXX_STANDARD)
        message(
          STATUS
            "GoogleTest requires C++${GTEST_MIN_CXX_STANDARD}, but C++${MDBX_CXX_STANDARD} was requested: "
            "the gtest-based tests are skipped, while the library, the C++ API, the examples and the "
            "`mdbx_test` framework are still built and tested at C++${MDBX_CXX_STANDARD}.")
        set(GTEST_FOUND FALSE)
      else()
        message(STATUS "GoogleTest is usable at C++${GTEST_MIN_CXX_STANDARD}")
      endif()
    endif()
  endif()

  if(GTEST_FOUND)
    if(MEMORYCHECK_COMMAND OR CMAKE_MEMORYCHECK_COMMAND)
      add_custom_target(
        test_memcheck
        COMMAND ${CMAKE_CTEST_COMMAND} --force-new-ctest-process --test-action memcheck
        COMMAND ${CAT} "${CMAKE_BINARY_DIR}/Testing/Temporary/MemoryChecker.*.log")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
      # Windows don't have RPATH feature, therefore we should prepare PATH or copy DLL(s)
      set(UT_NEED_DLLCRUTCH "Crutch for ${CMAKE_SYSTEM_NAME}")
    else()
      set(UT_NEED_DLLCRUTCH FALSE)
    endif()

    # The googletest DLLs are placed into ${CMAKE_BINARY_DIR}/bin while the test
    # executables live in ${MDBX_OUTPUT_DIR}. Register a pseudo-test that copies
    # the DLLs next to the executables and make every gtest-based test wait for it
    # first (via ctest fixtures), so the DLLs are always findable at process startup.
    # Multi-config generators (VS) append a per-config subdirectory to both the
    # source (bin/<Config>) and the destination (MDBX_OUTPUT_DIR/<Config>); the
    # old code copied at build time per ut_* target instead, and msbuild /m raced
    # those copies onto the same file ("Permission denied", and on early runs the
    # copy could fire before gtest DLLs were linked, leaving tests unable to load
    # them). The copy now happens exactly once at ctest time, after the full build,
    # through this config-aware fixture.
    set(UT_DLL_COPY_TEST "")
    if(UT_NEED_DLLCRUTCH AND NOT CMAKE_CROSSCOMPILING AND DEFINED MDBX_OUTPUT_DIR)
      get_target_property(gtest_rt_dir gtest RUNTIME_OUTPUT_DIRECTORY)
      if(NOT gtest_rt_dir)
        set(gtest_rt_dir "${CMAKE_BINARY_DIR}/bin")
      endif()
      set(ut_dll_src "${gtest_rt_dir}")
      set(ut_dll_dst "${MDBX_OUTPUT_DIR}")
      if(CMAKE_CONFIGURATION_TYPES)
        set(ut_dll_src "${gtest_rt_dir}/$<CONFIG>")
        set(ut_dll_dst "${MDBX_OUTPUT_DIR}/$<CONFIG>")
      endif()
      add_test(
        NAME ut_copy_dlls
        COMMAND ${CMAKE_COMMAND} -Ddest_dir=${ut_dll_dst} -Dsrc_dirs=${ut_dll_src}
                -P "${CMAKE_CURRENT_LIST_DIR}/copy-test-dlls.cmake")
      set_tests_properties(ut_copy_dlls PROPERTIES LABELS "ut;ut.api" TIMEOUT 60 FIXTURES_SETUP ut-dlls)
      set(UT_DLL_COPY_TEST ut_copy_dlls)
    endif()

    # Shared test-environment TU (tests/ut/test-env.c++): the single
    # ci_runtime_limiter instance (GTEST_RUNTIME_LIMIT / GTEST_RUNTIME_DEADLINE
    # guard) and the single CI-only CRT popup suppressor. It is compiled ONCE
    # into an OBJECT library and that object is linked into every gtest target
    # via $<TARGET_OBJECTS:...>. An object library (not a static one) is used
    # deliberately: its object goes straight onto the link line of every
    # consumer, so the linker cannot drop it from binaries that never reference
    # the limiter — which would otherwise silently disable the popup
    # suppression. Compiling it once instead of per target avoids rebuilding the
    # same translation unit for each of the ~120 gtest binaries.
    if(CMAKE_CXX_COMPILER_LOADED AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../tests/ut/test-env.c++")
      set(UT_TEST_ENV_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../tests/ut/test-env.c++")
      set(UT_TEST_ENV_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/../tests/ut")
      add_library(mdbx_test_env OBJECT "${UT_TEST_ENV_SOURCE}")
      target_include_directories(mdbx_test_env PUBLIC "${UT_TEST_ENV_INCLUDE_DIR}")
      # The repo root for the public mdbx.h (the testing API tail declares
      # mdbx_tst_running_on_valgrind, used by test-env.h++).
      target_include_directories(mdbx_test_env PUBLIC "${CMAKE_CURRENT_LIST_DIR}/..")
      target_link_libraries(mdbx_test_env PUBLIC ${UT_LIBRARIES})
      if(MDBX_BUILD_CXX AND MDBX_CXX_STANDARD)
        set_target_properties(mdbx_test_env PROPERTIES CXX_STANDARD ${MDBX_CXX_STANDARD}
                                                       CXX_STANDARD_REQUIRED ON)
      endif()
      set(UT_TEST_ENV_OBJECT "$<TARGET_OBJECTS:mdbx_test_env>")
    else()
      set(UT_TEST_ENV_SOURCE "")
      set(UT_TEST_ENV_INCLUDE_DIR "")
      set(UT_TEST_ENV_OBJECT "")
    endif()

    # ------------------------------------------------------------------------
    # Shared precompiled header for the gtest binaries.
    #
    # Parsing GoogleTest + the libmdbx APIs + the common standard headers costs
    # ~2 s per translation unit, and each gtest binary is a single TU, so a
    # clean build re-parses them ~120 times. Precompiling them once into an
    # anchor library and letting every test reuse that PCH via REUSE_FROM turns
    # those minutes into a single parse.
    #
    # The anchor mirrors the gtest targets' compile flags (standard, include
    # dirs, PIC/PIE); the mechanics live in cmake/pch.cmake and are shared with
    # the examples-PCH (see examples/CMakeLists.txt). REUSE_FROM compares no
    # compile definitions, and the compilers part ways there: Clang keeps the
    # PCH of a consumer that carries a definition the anchor lacks and replays
    # that -D after the macros of the headers inside it, while GCC refuses the
    # PCH when the definition affects it (an error under -Werror) and keeps it
    # otherwise - the per-target MDBX_PROBES ones are referred to by no header
    # of the PCH.
    if(UT_TEST_ENV_SOURCE)
      set(UT_PCH_ANCHOR_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../tests/ut/pch-anchor.c++")
      set(UT_PCH_HEADER "${CMAKE_CURRENT_LIST_DIR}/../tests/ut/pch.h++")
      mdbx_add_pch_anchor(mdbx_test_pch "${UT_PCH_HEADER}" "${UT_PCH_ANCHOR_SOURCE}"
                          CXX_STANDARD ${MDBX_CXX_STANDARD}
                          INCLUDE ${UT_TEST_ENV_INCLUDE_DIR}
                          LINK ${UT_LIBRARIES})
      # The anchor carries no code of its own and must never carry an
      # engine library: every consumer links the library itself, and a
      # PRIVATE dependency of a static anchor is re-appended by CMake to
      # every consumer's link line (via $<LINK_ONLY:...>), which the Apple
      # ld reports as the "ignoring duplicate libraries" warnings. The LINK
      # above stays: gtest's include dirs reach the anchor no other way
      # (PUBLIC, so it merges into the consumers' ordering and dedupes).
      # The repo root include below is what precompiling pch.h++
      # additionally needs (mdbx.h/mdbx.h++), the same one the test-env
      # object library gets above.
      if(TARGET mdbx_test_pch)
        target_include_directories(mdbx_test_pch PRIVATE "${CMAKE_CURRENT_LIST_DIR}/..")
      endif()
      # The anchor is created in this scope, while a dedicated locking flavor cell hands its
      # expected flavor to the tests directory alone (the compile definition of
      # MDBX_TEST_EXPECT_LOCKING, tests/CMakeLists.txt; the value comes from the command line of
      # those cells, so it is visible here already). The anchor carries it too: ut/test-env.h++
      # branches on the macro, and a PCH built without a definition that one of its headers
      # branches on serves no consumer that carries it (the ways of the compilers:
      # cmake/pch.cmake).
      if(TARGET mdbx_test_pch AND NOT "${MDBX_TEST_EXPECT_LOCKING}" STREQUAL "")
        target_compile_definitions(mdbx_test_pch PRIVATE MDBX_TEST_EXPECT_LOCKING=${MDBX_TEST_EXPECT_LOCKING})
      endif()
      # Local alias for the call sites in add_gtest()/add_gtest_merged().
      if(NOT COMMAND ut_apply_pch)
        macro(ut_apply_pch target)
          mdbx_test_pch_apply(${target})
        endmacro()
      endif()
    endif()
  else()
    set(UT_INCLUDE_DIRECTORIES "")
    set(UT_LIBRARIES "")
    message(STATUS "GoogleTest NOT available, so testing NOT be ENABLED")
  endif()

  # No-op fallback when the real helper was not defined above (MDBX_ENABLE_PCH=OFF,
  # CMake < 3.16, no GoogleTest, or no test-env TU): the gate is expressed purely
  # by whether mdbx_test_pch_apply is a no-op or not, so call sites never branch.
  if(NOT COMMAND ut_apply_pch)
    macro(ut_apply_pch target)
    endmacro()
  endif()

  # The per-test CTest TIMEOUT registry (see tests/AGENTS.md, "Test timeouts"):
  # every registered test must carry an explicit timeout, ~3x its runtime in
  # the slowest configuration across the CI cells. add_gtest() and
  # add_ut() look the value up here and FAIL the configure step when
  # an entry is missing, so a new test cannot sneak in without one.
  # NOTE: this file lives in cmake/ of the repository root (dev-only, cut off
  # from the dist), so the manifest path is resolved relative to it - and NOT
  # via MDBX_SOURCE_DIR, which points to src/ within the library build.
  if(NOT DEFINED MDBX_TEST_TIMEOUTS
     AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../tests/test-timeouts.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/../tests/test-timeouts.cmake")
  endif()

  # Looks up the test's timeout in the MDBX_TEST_TIMEOUTS manifest
  # ("name=seconds" entries); sets <out_var> to "" when there is no entry.
  function(mdbx_test_timeout name out_var)
    set(mdbx_test_timeout_value "")
    foreach(entry IN LISTS MDBX_TEST_TIMEOUTS)
      string(FIND "${entry}" "=" mdbx_test_timeout_sep)
      if(mdbx_test_timeout_sep EQUAL -1)
        continue()
      endif()
      string(SUBSTRING "${entry}" 0 ${mdbx_test_timeout_sep} mdbx_test_timeout_name)
      if(mdbx_test_timeout_name STREQUAL "${name}")
        math(EXPR mdbx_test_timeout_off "${mdbx_test_timeout_sep} + 1")
        string(SUBSTRING "${entry}" ${mdbx_test_timeout_off} "-1" mdbx_test_timeout_value)
        break()
      endif()
    endforeach()
    set(${out_var} "${mdbx_test_timeout_value}" PARENT_SCOPE)
  endfunction()

  # Resolves the effective TIMEOUT for a test: the explicit value given by the
  # caller wins, otherwise the manifest entry; FATAL_ERROR when neither exists.
  macro(mdbx_resolve_test_timeout test_name timeout_var)
    if(NOT ${timeout_var})
      mdbx_test_timeout(${test_name} ${timeout_var})
    endif()
    if(NOT ${timeout_var})
      message(FATAL_ERROR "add_gtest(${test_name}): no ctest TIMEOUT - add \"${test_name}=<seconds>\" to"
                " tests/test-timeouts.cmake (~3x the runtime in the slowest configuration,"
                " see tests/AGENTS.md, \"Test timeouts\")")
    endif()
  endmacro()

  # @anchor: testing-cmake-add-test-functions
  function(add_gtest name)
    set(options DISABLED NO_PCH)
    set(oneValueArgs TIMEOUT PREFIX)
    set(multiValueArgs SOURCE LIBRARY INCLUDE_DIRECTORY DEPEND DLLPATH LABELS)
    cmake_parse_arguments(params "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(params_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Unknown keywords given to add_gtest(): \"${params_UNPARSED_ARGUMENTS}\".")
    endif()

    if(GTEST_FOUND)
      macro(oops)
        message(FATAL_ERROR "add_gtest(): Opps, " ${ARGV})
      endmacro()

      if(NOT params_SOURCE)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${name}.c++")
          set(params_SOURCE ${name}.c++)
        else()
          set(params_SOURCE ${name}.cpp)
        endif()
      endif()

      set(target "${params_PREFIX}${name}")
      if(UT_TEST_ENV_OBJECT)
        add_executable(${target} ${params_SOURCE} ${UT_TEST_ENV_OBJECT})
        target_include_directories(${target} PRIVATE ${UT_TEST_ENV_INCLUDE_DIR})
      else()
        add_executable(${target} ${params_SOURCE})
      endif()
      set_target_properties(${target} PROPERTIES SKIP_BUILD_RPATH FALSE BUILD_WITH_INSTALL_RPATH FALSE)

      if(MSVC AND MSVC_C11_MAD_ATOMICS)
        # Test targets that #include library sources directly (the remaining
        # ones are the durability corpus units - the stage-7 of issue https://github.com/Mithril-mine/libmdbx-devel/issues/519)
        # need C11 atomics on MSVC for non-x86 targets. Apply
        # the plain flag (not via a COMPILE_LANGUAGE
        # generator expression: that form was observed to silently no-op for
        # subdirectory targets under the Visual Studio generator), exactly as the
        # library does in target_setup_options() of the root CMakeLists.txt.
        # C_STANDARD is required too: without /std:c11+ cl.exe keeps
        # __STDC_VERSION__ at 199901L, so atomics-types.h does not define
        # MDBX_HAVE_C11ATOMICS and the atomics-ops.h C11-atomics #error aborts with C1189 on
        # non-x86 targets even when /experimental:c11atomics is passed.
        set_target_properties(${target} PROPERTIES C_STANDARD ${MDBX_C_STANDARD} C_STANDARD_REQUIRED ON)
        target_compile_options(${target} PRIVATE /experimental:c11atomics)
      endif()

      if(params_DEPEND)
        add_dependencies(${target} ${params_DEPEND})
      endif()

      target_link_libraries(${target} ${UT_LIBRARIES})

      if(NOT params_LIBRARY AND DEFINED TOOL_MDBX_LIB)
        set(params_LIBRARY ${TOOL_MDBX_LIB})
      endif()

      if(params_LIBRARY)
        target_link_libraries(${target} ${params_LIBRARY})
      endif()

      if(MDBX_BUILD_CXX AND MDBX_CXX_STANDARD)
        set_target_properties(${target} PROPERTIES CXX_STANDARD ${MDBX_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
      endif()

      if(params_INCLUDE_DIRECTORY)
        set_target_properties(${target} PROPERTIES INCLUDE_DIRECTORIES ${params_INCLUDE_DIRECTORY})
      endif()

      # Reuse the shared precompiled header. Called after the standard and
      # include dirs are set so the flags match the anchor and the PCH is reused.
      # The ut_apply_pch macro is a no-op unless CMake >= 3.16 built the anchor.
      # NO_PCH opts a target out: an escape hatch for a TU whose includes clash
      # with the headers already parsed into the PCH (historically: the
      # white-box tests including src/internals.h, whose osal.h redefined
      # snprintf and other macros - gone with the issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 rework).
      if(NOT params_NO_PCH)
        ut_apply_pch(${target})
      endif()

      if(UT_NEED_DLLCRUTCH)
        if(CMAKE_BUILD_TYPE)
          string(TOUPPER "${CMAKE_BUILD_TYPE}" CMAKE_BUILD_TYPE_UPPERCASE)
        else()
          set(CMAKE_BUILD_TYPE_UPPERCASE "")
        endif()
        foreach(dep IN LISTS params_LIBRARY GTEST_BOTH_LIBRARIES)
          get_target_property(type ${dep} TYPE)
          if(type STREQUAL SHARED_LIBRARY)
            # Windows don't have RPATH feature, therefore we should prepare PATH or copy DLL(s)...
            if(CMAKE_CONFIGURATION_TYPES)
              # Could not provide static ENVIRONMENT property with configuration-depended path
              set(dir FALSE)
            else(CMAKE_CONFIGURATION_TYPES)
              get_target_property(filename ${dep} IMPORTED_LOCATION_${CMAKE_BUILD_TYPE_UPPERCASE})
              if(NOT filename)
                get_target_property(filename ${dep} IMPORTED_LOCATION)
              endif()
              if(filename)
                get_filename_component(dir ${filename} DIRECTORY)
              else(filename)
                # For a shared library on Windows the DLL itself is placed into
                # RUNTIME_OUTPUT_DIRECTORY, while LIBRARY_OUTPUT_DIRECTORY holds
                # only the import library (lib/), so query the runtime dir first.
                get_target_property(dir ${dep} RUNTIME_OUTPUT_DIRECTORY_${CMAKE_BUILD_TYPE_UPPERCASE})
                if(NOT dir)
                  get_target_property(dir ${dep} RUNTIME_OUTPUT_DIRECTORY)
                endif()
                if(NOT dir)
                  get_target_property(dir ${dep} LIBRARY_OUTPUT_DIRECTORY_${CMAKE_BUILD_TYPE_UPPERCASE})
                endif()
                if(NOT dir)
                  get_target_property(dir ${dep} LIBRARY_OUTPUT_DIRECTORY)
                endif()
              endif(filename)
            endif(CMAKE_CONFIGURATION_TYPES)
            if(dir)
              list(APPEND params_DLLPATH ${dir})
            else()
              # Path is configuration-dependent or not available: no build-time
              # copy is performed here. The ut_copy_dlls ctest fixture (above)
              # copies the shared libraries next to the executables after the
              # full build, which also removes the old per-target POST_BUILD
              # race under msbuild /m ("Permission denied").
            endif(dir)
          endif()
        endforeach(dep)
      endif(UT_NEED_DLLCRUTCH)

      if(NOT params_DISABLED AND NOT (CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR))
        add_test(NAME ${name} COMMAND $<TARGET_FILE:${target}>)
        if(MDBX_TESTS_ASAN_OPTIONS)
          # APPENDed here; the callers that (re)define ENVIRONMENT for their
          # knobs must APPEND too, or they would drop it (see
          # tests/CMakeLists.txt).
          set_property(TEST ${name} APPEND PROPERTY
            ENVIRONMENT "${MDBX_TESTS_ASAN_OPTIONS}")
        endif()
        if(params_LABELS)
          set_tests_properties(${name} PROPERTIES LABELS "${params_LABELS}")
        endif()
        if(UT_DLL_COPY_TEST)
          # The `ut_copy_dlls` pseudo-test copies the shared libraries required at
          # runtime (e.g. googletest DLLs) next to the executables; run it first
          # via a ctest fixture so it is honored even with -R/-L test selection.
          set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ut-dlls)
        endif()
        mdbx_resolve_test_timeout(${name} params_TIMEOUT)
        if(MEMORYCHECK_COMMAND OR CMAKE_MEMORYCHECK_COMMAND)
          # FIXME: unless there are any other ideas how to fix the timeouts problem when testing under Valgrind.
          math(EXPR params_TIMEOUT "${params_TIMEOUT} * 42")
          set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT} MDBX_TIMEOUT_SCALED4MEMCHECK TRUE)
        else()
          set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
        endif()
        if(params_DLLPATH)
          # Compose DLL's path in the ENVIRONMENT property. APPENDed to the
          # chain, never a whole-property set: for PATH the last entry wins,
          # and the earlier entries (the ASAN options) survive.
          if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
            set(params_DLLPATH_ENV "${params_DLLPATH};$ENV{PATH}")
          else()
            set(params_DLLPATH_ENV "${params_DLLPATH}:$ENV{PATH}")
            string(REPLACE ":" ";" params_DLLPATH_ENV "${params_DLLPATH_ENV}")
          endif()
          list(REMOVE_DUPLICATES params_DLLPATH_ENV)
          if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
            string(REPLACE ";" "\\;" params_DLLPATH_ENV "${params_DLLPATH_ENV}")
          else()
            string(REPLACE ";" ":" params_DLLPATH_ENV "${params_DLLPATH_ENV}")
          endif()
          set_property(TEST ${name} APPEND PROPERTY
            ENVIRONMENT "PATH=${params_DLLPATH_ENV}")
        endif()
        # Export the platform/configuration factor so the test processes can
        # scale their in-test wall-clock budgets (e.g. the fork-scenario
        # watchdogs) in the same way the CTest TIMEOUTs are scaled. APPENDed
        # like every entry of the chain; as with the ASAN options, the
        # callers that (re)define ENVIRONMENT for their own knobs must
        # APPEND too, or they would drop it.
        mdbx_test_timeout_scale_factor(mdbx_gtest_scale)
        set_property(TEST ${name} APPEND PROPERTY
          ENVIRONMENT "MDBX_TEST_TIMEOUT_SCALE=${mdbx_gtest_scale}")
        # Export the unit's own name: the per-operation record owners
        # (tests/support/log-file.h++, engine-log-file.h++) derive the record
        # file's name from it (tests/AGENTS.md, "a file per unit named
        # after the unit"). APPENDed last, like the scale above. The chain
        # contract: a caller that (re)defines ENVIRONMENT must APPEND to it,
        # never replace it - a replacement silently drops the ASAN options,
        # the DLL's PATH, the scale and this name.
        set_property(TEST ${name} APPEND PROPERTY
          ENVIRONMENT "MDBX_TST_UNIT_NAME=${name}")
      endif()
    else()
      # GoogleTest is unavailable, or requires a newer C++ standard than the one
      # requested: register a stub test that reports why it is skipped, so that
      # neither the build nor the surrounding set_tests_properties() calls of the
      # caller break. The library, the C++ API, the examples and the non-gtest
      # `mdbx_test` framework are still built and tested at the requested standard.
      if(GTEST_MIN_CXX_STANDARD)
        set(gtest_skip_reason
            "GoogleTest requires C++${GTEST_MIN_CXX_STANDARD}, but C++${MDBX_CXX_STANDARD} was requested")
      else()
        set(gtest_skip_reason "GoogleTest is not available")
      endif()
      add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} -E echo "SKIPPED: ${name}: ${gtest_skip_reason}")
      set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 0)
      mdbx_resolve_test_timeout(${name} params_TIMEOUT)
      set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
      if(params_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${params_LABELS}")
      endif()
      unset(gtest_skip_reason)
    endif()
  endfunction(add_gtest)

  function(add_ut name)
    add_gtest(${name} PREFIX "t_" LABELS "ut" ${ARGN})
  endfunction(add_ut)

  # Creates a MERGED multi-unit gtest binary: one executable linking several
  # unit sources, without registering any ctest entry itself - the per-unit
  # entries are registered by add_gtest_unit() with per-suite --gtest_filter
  # arguments. The standalone machinery that carries over: the test-env
  # object, the link libraries, the PCH, and the LIBRARY/DEPEND/
  # INCLUDE_DIRECTORY knobs. Not replicated (none of the merged sources
  # includes library sources): the MSVC C11-atomics flag branch and the
  # DLLCRUTCH DLL-path collection of add_gtest(); revisit if a merged source
  # ever does.
  function(add_gtest_merged binary)
    set(options NO_PCH)
    set(multiValueArgs SOURCES LIBRARY INCLUDE_DIRECTORY DEPEND)
    cmake_parse_arguments(params "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(params_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Unknown keywords given to add_gtest_merged(): \"${params_UNPARSED_ARGUMENTS}\".")
    endif()

    if(NOT GTEST_FOUND)
      # No GoogleTest: the merged binary is not built at all; the per-unit
      # entries are registered as skip stubs by add_gtest_unit().
      return()
    endif()

    set(target "${binary}")
    if(UT_TEST_ENV_OBJECT)
      add_executable(${target} ${params_SOURCES} ${UT_TEST_ENV_OBJECT})
      target_include_directories(${target} PRIVATE ${UT_TEST_ENV_INCLUDE_DIR})
    else()
      add_executable(${target} ${params_SOURCES})
    endif()
    set_target_properties(${target} PROPERTIES SKIP_BUILD_RPATH FALSE BUILD_WITH_INSTALL_RPATH FALSE)

    if(params_DEPEND)
      add_dependencies(${target} ${params_DEPEND})
    endif()

    target_link_libraries(${target} ${UT_LIBRARIES})

    if(NOT params_LIBRARY AND DEFINED TOOL_MDBX_LIB)
      set(params_LIBRARY ${TOOL_MDBX_LIB})
    endif()

    if(params_LIBRARY)
      target_link_libraries(${target} ${params_LIBRARY})
    endif()

    if(MDBX_BUILD_CXX AND MDBX_CXX_STANDARD)
      set_target_properties(${target} PROPERTIES CXX_STANDARD ${MDBX_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
    endif()

    if(params_INCLUDE_DIRECTORY)
      set_target_properties(${target} PROPERTIES INCLUDE_DIRECTORIES ${params_INCLUDE_DIRECTORY})
    endif()

    if(NOT params_NO_PCH)
      ut_apply_pch(${target})
    endif()
  endfunction(add_gtest_merged)

  # Registers one unit's ctest entry on a MERGED multi-unit gtest binary:
  # the entry runs the binary with --gtest_filter=<suite>.* where the suite
  # comes from the SUITE argument (the ut_* prefixed and the bare slug
  # families coexist across the section, and a mismatched filter would
  # silently select no tests - the SUITE-vs-TEST() agreement is enforced by
  # the tests/ci/check-testing-api.py lint). The manifest timeout (the
  # configure fails when the entry is missing), the ASAN/SCALE/UNIT_NAME
  # env appends, the labels and the Windows ut-dlls fixture are applied per
  # unit exactly as add_gtest() would for a standalone binary; without
  # GoogleTest (or when the merged binary is not built at the requested
  # standard) the entry becomes the same skip stub add_gtest() registers,
  # with the same skip reason.
  function(add_gtest_unit binary name)
    set(oneValueArgs TIMEOUT SUITE)
    set(multiValueArgs LABELS)
    cmake_parse_arguments(params "" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(params_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Unknown keywords given to add_gtest_unit(): \"${params_UNPARSED_ARGUMENTS}\".")
    endif()

    string(REPLACE "-" "_" suite "${name}")
    if(params_SUITE)
      set(suite "${params_SUITE}")
    endif()
    if(TARGET ${binary})
      add_test(NAME ${name} COMMAND $<TARGET_FILE:${binary}> --gtest_filter=${suite}.*)
      if(MDBX_TESTS_ASAN_OPTIONS)
        set_property(TEST ${name} APPEND PROPERTY
          ENVIRONMENT "${MDBX_TESTS_ASAN_OPTIONS}")
      endif()
      if(params_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${params_LABELS}")
      endif()
      if(UT_DLL_COPY_TEST)
        set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ut-dlls)
      endif()
      mdbx_resolve_test_timeout(${name} params_TIMEOUT)
      if(MEMORYCHECK_COMMAND OR CMAKE_MEMORYCHECK_COMMAND)
        math(EXPR params_TIMEOUT "${params_TIMEOUT} * 42")
        set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT} MDBX_TIMEOUT_SCALED4MEMCHECK TRUE)
      else()
        set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
      endif()
      mdbx_test_timeout_scale_factor(mdbx_gtest_scale)
      set_property(TEST ${name} APPEND PROPERTY
        ENVIRONMENT "MDBX_TEST_TIMEOUT_SCALE=${mdbx_gtest_scale}")
      # The unit's own name for the record owners (tests/AGENTS.md, "a
      # file per unit named after the unit"): a merged binary runs its
      # units as separate processes, so every entry exports its own.
      # APPENDed last, like the scale above. The chain contract: a caller
      # that (re)defines ENVIRONMENT must APPEND to it, never replace it -
      # a replacement silently drops the ASAN options, the scale and this
      # name.
      set_property(TEST ${name} APPEND PROPERTY
        ENVIRONMENT "MDBX_TST_UNIT_NAME=${name}")
    else()
      # The same skip reasons as add_gtest(): the target is absent either
      # because GoogleTest is unavailable, or because it requires a newer
      # C++ standard than the one requested - the stub reports which one.
      if(GTEST_MIN_CXX_STANDARD)
        set(gtest_skip_reason
            "GoogleTest requires C++${GTEST_MIN_CXX_STANDARD}, but C++${MDBX_CXX_STANDARD} was requested")
      else()
        set(gtest_skip_reason "GoogleTest is not available")
      endif()
      add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} -E echo "SKIPPED: ${name}: ${gtest_skip_reason}")
      set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 0)
      mdbx_resolve_test_timeout(${name} params_TIMEOUT)
      set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
      if(params_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${params_LABELS}")
      endif()
      unset(gtest_skip_reason)
    endif()
  endfunction(add_gtest_unit)

  # Registers the whole-binary (unfiltered) ctest entry of a MERGED multi-unit
  # gtest binary - the per-cluster `-full` entry (issue
  # https://github.com/Mithril-mine/libmdbx-devel/issues/798): the entry runs
  # the binary with no --gtest_filter, all its units in the one process under
  # --gtest_shuffle, so a leaked process-global state fails in CI instead of a
  # manual run (tests/AGENTS.md, "Merged clusters run each unit in its own
  # process"). The name convention follows the `rkl-full`/`get-cached-full`
  # predecessors: the cluster's CTest slug (the target minus the `t_` prefix)
  # plus `-full`; the record goes to the entry's own name (the
  # MDBX_TST_UNIT_NAME below), never colliding with a per-unit writer.
  # The chain is the add_gtest_unit() one: the ASAN options, the
  # FIXTURES_REQUIRED ut-dlls wait, the platform scale (the in-test budgets of
  # the cluster's units must scale exactly like they do on the filtered
  # entries - the scaled hard TIMEOUT backs them). The PROBES option mirrors
  # the filtered entries of the probe-driven units: where a cluster's units
  # carry the MDBX_PROBES=1 export on their own entries, the whole-binary
  # entry passes PROBES to activate the registry for the run too - and only
  # there. Unactivated, a site's fire is a relaxed-load early-return
  # (mdbx_probe_fire(), src/logging_and_debug.c) - the whole-binary run pays
  # near nothing for the sites; activated, every fire pays the IPC drain and
  # the record update, and the per-operation sites (the tree-search/cursor
  # watch family) fire on every unit of the run - a cost the units' own
  # unactivated reference runtimes (what the sum below keys on) does not
  # carry. The budgets key the CI reference shape: the DEEP matrix switches
  # (tests/ut/cursor/distance_scroll_distribute.c++) compile DEEP 5
  # "caution, very long" into a local non-CI, non-memcheck, NDEBUG Linux
  # build alone - every CI cell defines MDBX_CI (the `if(CI)` configure
  # guard, CMakeLists.txt) and gets DEEP 4 (observed 2026-12-27: a local
  # whole-binary t_cursor-nav run at DEEP 5 took 793.7s against the 510s
  # sum ceiling; the CI-shaped reference is the units' own ~130s); where the
  # bus is not built in the export is inert, like on the filtered entries.
  # No manifest lookup: the whole-binary TIMEOUT is the cluster's envelope -
  # the caller passes the sum of the cluster's per-unit manifest bases
  # (tests/test-timeouts.cmake; each base is ~3x its unit's runtime in the
  # slowest reference configuration, so the sum is ~3x the whole-binary run's
  # runtime there - the same calibration one level up), and the mandatory
  # argument keeps that derivation explicit. The caller passes the labels:
  # the cluster's area label plus `ut.heavy` (the fast scope excludes
  # ut.heavy, the full-scope nightlies run the entry, and the Windows
  # full-scope cells - win-gate and win-nightly - exclude the `-full$`
  # names - tests/ci/config.json). Where the
  # target is absent (no GoogleTest at the requested standard, the
  # tools/probes/platform gates) the entry is left absent - the guarded
  # get-cached-full registration is the precedent.
  function(add_gtest_full binary name)
    set(options PROBES)
    set(oneValueArgs TIMEOUT)
    set(multiValueArgs LABELS)
    cmake_parse_arguments(params "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(params_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "Unknown keywords given to add_gtest_full(): \"${params_UNPARSED_ARGUMENTS}\".")
    endif()

    if(NOT TARGET ${binary})
      # The cluster binary is not built: no entry, like the guarded
      # get-cached-full registration (see the comment at the bottom of
      # tests/CMakeLists.txt).
      return()
    endif()
    if(NOT params_TIMEOUT)
      message(FATAL_ERROR "add_gtest_full(${binary} ${name}): no TIMEOUT - pass the sum of"
                " the cluster's per-unit manifest bases (tests/test-timeouts.cmake)")
    endif()
    add_test(NAME ${name} COMMAND $<TARGET_FILE:${binary}> --gtest_shuffle)
    # The whole-binary run shares its binary, its units' fixed cwd-relative
    # database names and - without this property - the default working
    # directory with the cluster's per-unit entries: a full-scope cell runs
    # this entry CONCURRENTLY with them (parallel ctest workers), two live
    # processes on the same fixed paths - on Windows the lck carries no
    # FILE_SHARE_DELETE and the sibling churn ends in
    # ERROR_SHARING_VIOLATION(32) (issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/1284). Several
    # concurrently running copies of one test on the env-guard's shared
    # fixed paths are inadmissible (tests/support/env-guard.h++, issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/1117); the
    # per-entry working directory is the registration-side cut: the whole
    # run takes its own. The directory is made at configure time (ctest
    # creates none) beside the default cwd - the CMAKE_CURRENT_BINARY_DIR
    # of this call - so the run's record file and journals stay under
    # `<build>/tests/**` for the `cell-failure` artifact
    # (.github/workflows/ci-run.yml, `tests/**/*.log`), and the per-unit
    # entries keep the default cwd (their paths land in the build dir as
    # today). rkl-full and get-cached-full (the two add_test-registered
    # whole-binary entries) keep the default cwd - they open no
    # shared-named database files with their per-unit siblings (rkl-full
    # opens none; get-cached-full uses its own MDBX_GET_CACHED_DBNAME) -
    # the isolation targets the add_gtest_full family's shared-path
    # shape. The other cwd couplings are none: the entry launches the
    # binary via the absolute `$<TARGET_FILE:...>`, the Windows cells find
    # their DLLs beside the executable (the ut_copy_dlls fixture copies
    # them there), and the FIXTURES are ctest-level, not cwd-relative.
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/wd/${name}")
    set_tests_properties(${name} PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/wd/${name}")
    if(MDBX_TESTS_ASAN_OPTIONS)
      set_property(TEST ${name} APPEND PROPERTY
        ENVIRONMENT "${MDBX_TESTS_ASAN_OPTIONS}")
    endif()
    if(UT_DLL_COPY_TEST)
      # The `ut_copy_dlls` pseudo-test copies the shared libraries required at
      # runtime (e.g. googletest DLLs); wait for it via the ctest fixture, as
      # add_gtest_unit() does.
      set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ut-dlls)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT ${params_TIMEOUT})
    if(params_LABELS)
      set_tests_properties(${name} PROPERTIES LABELS "${params_LABELS}")
    endif()
    mdbx_test_timeout_scale_factor(mdbx_gtest_scale)
    set_property(TEST ${name} APPEND PROPERTY
      ENVIRONMENT "MDBX_TEST_TIMEOUT_SCALE=${mdbx_gtest_scale}")
    if(params_PROBES)
      set_property(TEST ${name} APPEND PROPERTY
        ENVIRONMENT "MDBX_PROBES=1")
    endif()
    set_property(TEST ${name} APPEND PROPERTY
      ENVIRONMENT "MDBX_TST_UNIT_NAME=${name}")
  endfunction(add_gtest_full)

endif(BUILD_TESTING)

cmake_policy(POP)
