# Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
#
# THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.
# UNAUTHORIZED COPYING, TRANSFERRING OR REPRODUCTION OF THE CONTENTS OF THIS PROJECT,
# VIA ANY MEDIUM IS STRICTLY PROHIBITED.
#
# The receipt or possession of the source code and/or any parts thereof does not convey or imply any right to use them
# for any purpose other than the purpose for which they were provided to you.
#
# The software is provided "AS IS", without warranty of any kind, express or implied, including but not limited to
# the warranties of merchantability, fitness for a particular purpose and non infringement.
# In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
# whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
# or the use or other dealings in the software.
#
# The above copyright notice and this permission notice shall be included in all copies
# or substantial portions of the software.
#

if(NOT CMAKE_CXX_COMPILER_LOADED)
  enable_language(CXX)
  include(../cmake/compiler.cmake)
endif()

# The memcheck flavor's compile definition for every test target of this
# scope and its subdirectories (the framework's `mdbx_test` included - it
# does not branch on the macro, and the definition is harmless to it): the
# units' compile-time reliefs (the RELIEF_FACTOR/DEEP cuts of cursor_closing,
# dupfix_multiple, txn and the siblings) gate on
# `#if defined(ENABLE_MEMCHECK)`, while the library sees the option through
# its config.h and the test TUs define MDBX_CONFIG_H without including that
# header - without this definition the relief stays dead in the flavor and
# the unit runs its full load under the detector (issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/1074). The PCH anchor
# (`mdbx_test_pch`, created by cmake/testing.cmake included in the parent
# scope) needs no such definition: no header parsed into the PCH branches on
# the macro, so a compiler keeps the PCH of the consumers that carry it - the
# per-target MDBX_PROBES mechanics.
if(ENABLE_MEMCHECK)
  add_compile_definitions(ENABLE_MEMCHECK)
endif()

add_subdirectory(framework)

# The locking flavor a build must take, for the cells of tests/ci/config.json
# that pin their flavor through it (those whose id starts with
# `macos-lock-futex`; the linux-lock-* cells set MDBX_LOCKING itself): a
# test that would skip for another flavor fails instead (MDBX_TST_FLAVOR_SKIP in
# ut/test-env.h++). A green cell whose flavor units all skipped proves
# nothing (tests/AGENTS.md, `@anchor:tests-agents-md-coverage-honesty`).
set(MDBX_TEST_EXPECT_LOCKING
    ""
    CACHE STRING "The MDBX_LOCKING value the tests must see at runtime, or empty for no expectation")
if(NOT "${MDBX_TEST_EXPECT_LOCKING}" STREQUAL "")
  add_compile_definitions(MDBX_TEST_EXPECT_LOCKING=${MDBX_TEST_EXPECT_LOCKING})
endif()

# ######################################################################################################################

if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
  message(WARNING "No emulator to run cross-compiled tests")
  add_test(NAME fake_since_no_crosscompiling_emulator COMMAND ${CMAKE_COMMAND} -E echo
                                                              "No emulator to run cross-compiled tests")
else()

  # mdbx_test is STOCHASTIC: a pseudorandom sequence is generated based on the --prng-seed parameter,
  # so fixed seed values SHOULD NEVER BE USED to increase coverage. To ensure the reproducibility of tests,
  # we generate seed values during CMake configuration and output them to the log. This allows us to reproduce
  # the tests if necessary (with the caveat that multi‑process scenarios are not reproducible due to the lack
  # of determinism in process switching by the OS kernel, which is influenced by external factors and hardware).
  if (NOT DEFINED MDBX_TESTS_SEED)
    string(
      RANDOM
      LENGTH 9
      ALPHABET "1234567890" MDBX_TESTS_SEED)
  endif()
  message(STATUS "The ${MDBX_TESTS_SEED} will be used for seeding tests. Re-run cmake to re-seed it.")



  if(WIN32 OR APPLE)
    set(MDBX_TEST_ITER 2)
  elseif(DEFINED ENV{CI} AND NOT "$ENV{CI}" STREQUAL "")
    set(MDBX_TEST_ITER 3)
  else()
    set(MDBX_TEST_ITER 7)
  endif()

  # ------------------------------------------------------------------
  # Tiered depth control.
  #
  # The GNUmakefile->CMake relocation merged make targets of different depth
  # (smoke / smoke-fault / smoke-singleprocess / long stochastic) into ONE
  # mandatory ctest corpus. Deep/special scenarios are now registered only
  # when the corresponding profile is enabled:
  #
  #   MDBX_ENABLE_LONG_TESTS          -> T3/nightly: smoke-long*/dupsort-writemap*/
  #                                     uniq-nested* + stochastic.sh scenarios.
  #   MDBX_ENABLE_SINGLEPROCESS_TESTS -> cross-qemu single-process chain
  #                                     smoke-sp-hill/copy/nested/chk (the fast
  #                                     T1 twins smoke_t1_* stay in the default).
  #
  # Default corpus (plain `ctest`): ut.* + smoke-basic/writemap/chk + smoke-fault
  # + smoke_t1_* — no duplicated runs at different depths.
  option(MDBX_ENABLE_LONG_TESTS
         "Register long-running test scenarios (T3/nightly: smoke-long, dupsort-writemap, uniq-nested, stochastic) as CTest entries"
         OFF)
  option(MDBX_ENABLE_SINGLEPROCESS_TESTS
         "Register the single-process scenario chain (smoke-sp-hill/copy/nested/chk); needed for cross-qemu/cross-toolchain runs only"
         OFF)

  if(MDBX_ENABLE_LONG_TESTS)
  add_test(NAME smoke-long COMMAND $<TARGET_FILE:mdbx_test> --duration=5m --loglevel=notice --prng-seed=${MDBX_TESTS_SEED}
                                   --progress --console=no --pathname=smoke-long.db --dont-cleanup-after basic)
  set_tests_properties(smoke-long PROPERTIES LABELS "smoke-long;smoke-t3" TIMEOUT 1800 RUN_SERIAL OFF
                                             FIXTURES_SETUP smoke-long)
  if(MDBX_BUILD_TOOLS)
    add_test(NAME smoke-long-chk COMMAND $<TARGET_FILE:mdbx_chk> -nvv smoke-long.db)
    set_tests_properties(smoke-long-chk PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS smoke-long
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES smoke-long.db
      FIXTURES_REQUIRED smoke-long)

    add_test(NAME smoke-long-chk-copy COMMAND $<TARGET_FILE:mdbx_chk> -nvv smoke-long.db-copy)
    set_tests_properties(smoke-long-chk-copy PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS smoke-long
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES smoke-long.db-copy
      FIXTURES_REQUIRED smoke-long)

    add_test(NAME smoke-long-copy-asis COMMAND $<TARGET_FILE:mdbx_copy> -f smoke-long.db copy_asis.db)
    set_tests_properties(smoke-long-copy-asis PROPERTIES
      LABELS "smoke-long;smoke-t3"
      DEPENDS smoke-long
      TIMEOUT 60
      REQUIRED_FILES smoke-long.db
      FIXTURES_REQUIRED smoke-long)

    add_test(NAME smoke-long-copy-compactify COMMAND $<TARGET_FILE:mdbx_copy> -f -c smoke-long.db copy_compactify.db)
    set_tests_properties(smoke-long-copy-compactify PROPERTIES
      LABELS "smoke-long;smoke-t3"
      DEPENDS smoke-long
      TIMEOUT 60
      REQUIRED_FILES smoke-long.db
      FIXTURES_REQUIRED smoke-long)
  endif()

  add_test(NAME smoke-long-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool>
                                 smoke-long.db smoke-long.db-copy copy_asis.db copy_compactify.db)
  set_tests_properties(smoke-long-cleanup PROPERTIES
    LABELS "smoke-long;smoke-t3"
    FIXTURES_CLEANUP smoke-long)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-long-cleanup PROPERTIES TIMEOUT 30)

  add_test(
    NAME dupsort-writemap
    COMMAND
      $<TARGET_FILE:mdbx_test> --duration=5m --loglevel=notice --prng-seed=${MDBX_TESTS_SEED} --mode=+writemap
      --table=+data.fixed --keygen.split=29 --datalen=rnd --progress --console=no --repeat=2
      --pathname=dupsort-writemap.db --dont-cleanup-after basic)
  set_tests_properties(dupsort-writemap PROPERTIES LABELS "smoke-long;smoke-t3" TIMEOUT 1800 RUN_SERIAL OFF
                                                   FIXTURES_SETUP dupsort-writemap)

  if(MDBX_BUILD_TOOLS)
    add_test(NAME dupsort-writemap-chk COMMAND $<TARGET_FILE:mdbx_chk> -nvvwc dupsort-writemap.db)
    set_tests_properties(dupsort-writemap-chk PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS dupsort-writemap
      TIMEOUT 60
      REQUIRED_FILES dupsort-writemap.db
      FIXTURES_REQUIRED dupsort-writemap)

    add_test(NAME dupsort-writemap-chk-copy COMMAND $<TARGET_FILE:mdbx_chk> -nvvc dupsort-writemap.db-copy)
    set_tests_properties(dupsort-writemap-chk-copy PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS dupsort-writemap
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "monopolistic mode"
      REQUIRED_FILES dupsort-writemap.db-copy
      FIXTURES_REQUIRED dupsort-writemap)
  endif()

  add_test(NAME dupsort-writemap-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool>
                                       dupsort-writemap.db dupsort-writemap.db-copy)
  set_tests_properties(dupsort-writemap-cleanup PROPERTIES
    LABELS "smoke-long;smoke-t3"
    FIXTURES_CLEANUP dupsort-writemap)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(dupsort-writemap-cleanup PROPERTIES TIMEOUT 30)

  add_test(NAME uniq-nested
           COMMAND $<TARGET_FILE:mdbx_test> --duration=5m --loglevel=notice --mode=-writemap,-nosync-safe,-lifo
                   --progress --console=no --repeat=2 --pathname=uniq-nested.db --dont-cleanup-after basic)
  set_tests_properties(uniq-nested PROPERTIES LABELS "smoke-long;smoke-t3" TIMEOUT 1800 RUN_SERIAL OFF
                                              FIXTURES_SETUP uniq-nested)
  if(MDBX_BUILD_TOOLS)
    add_test(NAME uniq-nested-chk COMMAND $<TARGET_FILE:mdbx_chk> -nvvw uniq-nested.db)
    set_tests_properties(uniq-nested-chk PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS uniq-nested
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES uniq-nested.db
      FIXTURES_REQUIRED uniq-nested)

    add_test(NAME uniq-nested-chk-copy COMMAND $<TARGET_FILE:mdbx_chk> -nvv uniq-nested.db-copy)
    set_tests_properties(uniq-nested-chk-copy PROPERTIES
      LABELS "smoke-long;smoke-t3;chk"
      DEPENDS uniq-nested
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES uniq-nested.db-copy
      FIXTURES_REQUIRED uniq-nested)
  endif()

  add_test(NAME uniq-nested-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> uniq-nested.db uniq-nested.db-copy)
  set_tests_properties(uniq-nested-cleanup PROPERTIES
    LABELS "smoke-long;smoke-t3"
    FIXTURES_CLEANUP uniq-nested)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(uniq-nested-cleanup PROPERTIES TIMEOUT 30)

  if(WIN32 AND MDBX_BUILD_TOOLS)
    set_tests_properties(smoke-long-chk PROPERTIES RESOURCE_LOCK smoke-long.db)
    set_tests_properties(smoke-long-copy-asis PROPERTIES RESOURCE_LOCK smoke-long.db)
    set_tests_properties(smoke-long-copy-compactify PROPERTIES RESOURCE_LOCK smoke-long.db)
  endif()
  endif() # MDBX_ENABLE_LONG_TESTS

  # Quick smoke scenarios (a-la `make smoke`).
  # MDBX_SMOKE_EXTRA is a per-cell overridable knob: a `-DMDBX_SMOKE_EXTRA=...`
  # in a registry cell's cmake args (tests/ci/config.json) wins over this
  # default, since set(CACHE) without FORCE does not overwrite an existing
  # cache entry (e.g. the strand-mode lock cells pass --loglevel=notice here).
  set(MDBX_SMOKE_EXTRA "" CACHE STRING "Extra command-line arguments for the quick smoke scenarios")

  # The chained smoke scenarios below keep their databases on purpose
  # (--dont-cleanup-after), because later tests of a chain consume them.
  # CTest fixtures wire each chain: the producer FIXTURES_SETUPs it, the
  # consumers FIXTURES_REQUIRE it, and the <chain>_cleanup test runs
  # FIXTURES_CLEANUP at the end — deleting the chain's files even when an
  # intermediate test failed (see issue https://github.com/Mithril-mine/libmdbx-devel/issues/343).
  add_executable(t_cleanup-tool ut/tools/cleanup-tool.c++)
  target_include_directories(t_cleanup-tool PRIVATE "${PROJECT_SOURCE_DIR}")
  target_link_libraries(t_cleanup-tool ${TOOL_MDBX_LIB})
  # the C++17 standard is pinned for this tool regardless of the cell's
  # MDBX_CXX_STANDARD: std::filesystem is used for the portable `--scan` mode
  set_target_properties(t_cleanup-tool PROPERTIES SKIP_BUILD_RPATH FALSE BUILD_WITH_INSTALL_RPATH FALSE
                                                    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
  if(MDBX_BUILD_CXX AND MDBX_CXX_STANDARD)
    set_target_properties(t_cleanup-tool PROPERTIES CXX_STANDARD ${MDBX_CXX_STANDARD} CXX_STANDARD_REQUIRED ON)
  endif()

  add_test(NAME smoke-basic COMMAND $<TARGET_FILE:mdbx_test> --duration 100 --table=+data.integer
                                   --keygen.split=29 --datalen.min=min --datalen.max=max --progress --console=no
                                   --mode=+nosync-safe --repeat=${MDBX_TEST_ITER} --pathname=smoke.db
                                   --dont-cleanup-after ${MDBX_SMOKE_EXTRA} basic)
  set_tests_properties(smoke-basic PROPERTIES LABELS "smoke;smoke-t2" TIMEOUT 600 RUN_SERIAL OFF
                                              FIXTURES_SETUP smoke-quick)

  set(SMOKE_WRITEMAP_SIZE_UPPER "2G")
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    # 32-bit builds cap the geometry upper bound at 896 MiB (MDBX_PNL_MAX? /
    # address-space limit); a 2G request aborts mdbx_test startup.
    set(SMOKE_WRITEMAP_SIZE_UPPER "768M")
  endif()

  add_test(NAME smoke-writemap COMMAND $<TARGET_FILE:mdbx_test> --duration 100 --mode=-writemap,-nosync-safe,-lifo
                                    --progress --console=no --repeat=${MDBX_TEST_ITER} --pathname=smoke.db
                                    --size-lower=64M --size=256M --size-upper=${SMOKE_WRITEMAP_SIZE_UPPER} --geometry-jitter=no
                                    --dont-cleanup-after ${MDBX_SMOKE_EXTRA} basic)
  # The win-msvc full cells observed the 600s ctest timeout exceeded under
  # runner load; ~3x of the ~200s worst-case runtime (see tests/AGENTS.md).
  set_tests_properties(smoke-writemap PROPERTIES LABELS "smoke;smoke-t2" TIMEOUT 900 DEPENDS smoke-basic
                                                 RUN_SERIAL OFF FIXTURES_REQUIRED smoke-quick)

  if(MDBX_BUILD_TOOLS)
    add_test(NAME smoke-chk COMMAND $<TARGET_FILE:mdbx_chk> -vvn smoke.db)
    set_tests_properties(smoke-chk PROPERTIES
      LABELS "smoke;smoke-t2;chk"
      DEPENDS smoke-writemap
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES smoke.db
      FIXTURES_REQUIRED smoke-quick)
    add_test(NAME smoke-chk-copy COMMAND $<TARGET_FILE:mdbx_chk> -vvn smoke.db-copy)
    set_tests_properties(smoke-chk-copy PROPERTIES
      LABELS "smoke;smoke-t2;chk"
      DEPENDS smoke-writemap
      TIMEOUT 60
      FAIL_REGULAR_EXPRESSION "cooperative mode"
      REQUIRED_FILES smoke.db-copy
      FIXTURES_REQUIRED smoke-quick)
  endif()

  add_test(NAME smoke-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> smoke.db smoke.db-copy)
  set_tests_properties(smoke-cleanup PROPERTIES
    LABELS "smoke;smoke-t2"
    FIXTURES_CLEANUP smoke-quick)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-cleanup PROPERTIES TIMEOUT 30)

  if(WIN32)
    set_tests_properties(smoke-basic smoke-writemap PROPERTIES RESOURCE_LOCK smoke.db)
  endif()

  add_test(NAME smoke-fault COMMAND $<TARGET_FILE:mdbx_test> --duration 300 --timeout=180 --progress --console=no
                                     --pathname=fault.db --inject-writefault=42 --dump-config --dont-cleanup-after
                                     --loglevel=debug ${MDBX_SMOKE_EXTRA} basic)
  set_tests_properties(smoke-fault PROPERTIES
    LABELS "smoke-fault;smoke-t2"
    TIMEOUT 240
    RUN_SERIAL OFF
    WILL_FAIL TRUE
    FIXTURES_SETUP smoke-fault)
  # The --timeout deadline is enforced by the OVERLORD main
  # thread (tests/framework/main.c++), with no worker threads, from the very
  # start including the setup/barrier phase. The writefault hits at op 42 and
  # normal runs fail in seconds, so the 180s internal bound is generous; the
  # CTest cap of 240s is a slim safety net above it.
  if(MDBX_BUILD_TOOLS)
    add_test(NAME smoke-fault-chk COMMAND $<TARGET_FILE:mdbx_chk> -vvnw fault.db)
    set_tests_properties(smoke-fault-chk PROPERTIES
      LABELS "smoke-fault;smoke-t2;chk"
      DEPENDS smoke-fault
      TIMEOUT 60
      REQUIRED_FILES fault.db
      FIXTURES_REQUIRED smoke-fault)
  endif()

  add_test(NAME smoke-fault-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> fault.db fault.db-copy)
  set_tests_properties(smoke-fault-cleanup PROPERTIES
    LABELS "smoke-fault;smoke-t2"
    FIXTURES_CLEANUP smoke-fault)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-fault-cleanup PROPERTIES TIMEOUT 30)

  # Enforcement of the test hygiene (issue https://github.com/Mithril-mine/libmdbx-devel/issues/343, item 4): fails when ANY
  # database file is left in the build tree. The claim markers of the
  # isolated_db_guard factory speak for the families a killed copy leaves
  # behind: a dead owner's family is swept, a live claim or an unprovable
  # verdict is flagged (tests/AGENTS.md, "Enforcement", the claim-marker
  # pivot). Runs only via `ctest -L hygiene` AFTER the whole corpus (never
  # in parallel with the tests), so it is not part of the default labels.
  add_test(NAME hygiene-scan COMMAND $<TARGET_FILE:t_cleanup-tool> --scan ${CMAKE_BINARY_DIR})
  # The testing-API regulation lint (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`, issue https://github.com/Mithril-mine/libmdbx-devel/issues/519): the
  # MDBX_TST_* mirror pins, the sanctioned src/-includes of the gtest units
  # and the unit-name export check of the per-operation record files (an
  # explicit record path is a compile error outside the failure-path
  # selftest, the compiler enforces it)
  # (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`). Pure python, no build artifacts - wired into the
  # same hygiene label as the leftovers scan.
  add_test(NAME testing-api-lint COMMAND python3
           ${CMAKE_CURRENT_SOURCE_DIR}/ci/check-testing-api.py ${CMAKE_SOURCE_DIR})
  # The license-header lint of the test-suite files (issue
  # https://github.com/Mithril-mine/libmdbx-devel/issues/755): no file of the
  # suite claims a license for itself other than tests/LICENCE (an SPDX line
  # or the Apache boilerplate); the reference-header rule of the issue's
  # item 3 awaits the owner's word - the lint lists such files as pending and
  # passes, `--require-header` turns them into failures
  # (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`). Pure python, no
  # build artifacts - wired into the same hygiene label as the leftovers scan
  # and the testing-API lint.
  add_test(NAME license-header-lint COMMAND python3
           ${CMAKE_CURRENT_SOURCE_DIR}/ci/check-license-headers.py ${CMAKE_SOURCE_DIR})
  # The internal-linkage lint (issue https://github.com/Mithril-mine/libmdbx-devel/issues/753, tests/AGENTS.md,
  # "Un-hiding a function removes its `static`"): no `static` definition in
  # a src/**/*.c file behind an MDBX_INTERNAL declaration - the amalgamated
  # build (MDBX_INTERNAL = static) cannot see the defect and the per-source
  # build breaks on it. Pure python, no build artifacts - wired into the
  # same hygiene label as the testing-API regulation lint.
  add_test(NAME internal-static-lint COMMAND python3
           ${CMAKE_CURRENT_SOURCE_DIR}/ci/check-internal-static.py ${CMAKE_SOURCE_DIR})
  # The scan must run after EVERY fixture-cleanup test (each chain deletes
  # its intentionally leftover files at the end, e.g. smoke-cleanup removes
  # the smoke.db* of the quick-smoke suite and smoke_t1_*_cleanup the t1
  # ones): otherwise the parallel check trips on the not-yet-cleaned
  # fixtures, e.g. when the slowest producer of another chain has just
  # finished but its cleanup has not started yet. */
  set_tests_properties(hygiene-scan
    PROPERTIES LABELS "hygiene" RUN_SERIAL ON TIMEOUT 30
    DEPENDS "smoke-cleanup;smoke-fault-cleanup;smoke-long-cleanup;dupsort-writemap-cleanup;uniq-nested-cleanup;smoke-sp-cleanup;smoke-t1-hill-cleanup;smoke-t1-nested-cleanup;smoke-t1-copy-cleanup")
  set_tests_properties(testing-api-lint
    PROPERTIES LABELS "hygiene" TIMEOUT 30)
  set_tests_properties(license-header-lint
    PROPERTIES LABELS "hygiene" TIMEOUT 30)
  set_tests_properties(internal-static-lint
    PROPERTIES LABELS "hygiene" TIMEOUT 30)

  if(MDBX_ENABLE_SINGLEPROCESS_TESTS)
  # Single-process scenario chain: only for cross-qemu/cross-toolchain runs
  add_test(NAME smoke-sp-hill COMMAND $<TARGET_FILE:mdbx_test> --duration 100 --table=+data.integer --keygen.split=29
                                  --datalen.min=min --datalen.max=max --progress --console=no --repeat=42
                                  --pathname=singleprocess.db --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --hill)
  set_tests_properties(smoke-sp-hill PROPERTIES
    LABELS "smoke-singleprocess;smoke-t2"
    TIMEOUT 600
    RUN_SERIAL OFF
    FIXTURES_SETUP smoke-singleprocess)
  add_test(NAME smoke-sp-copy COMMAND $<TARGET_FILE:mdbx_test> --duration 100 --progress --console=no --repeat=2
                                 --pathname=singleprocess.db --dont-cleanup-before --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --copy)
  set_tests_properties(smoke-sp-copy PROPERTIES
    LABELS "smoke-singleprocess;smoke-t2"
    DEPENDS smoke-sp-hill
    TIMEOUT 600
    RUN_SERIAL OFF
    FIXTURES_REQUIRED smoke-singleprocess)
  add_test(NAME smoke-sp-nested COMMAND $<TARGET_FILE:mdbx_test> --duration 100 --mode=-writemap,-nosync-safe,-lifo
                                   --progress --console=no --repeat=42 --pathname=singleprocess.db
                                   --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --nested)
  set_tests_properties(smoke-sp-nested PROPERTIES
    LABELS "smoke-singleprocess;smoke-t2"
    DEPENDS smoke-sp-copy
    TIMEOUT 600
    RUN_SERIAL OFF
    FIXTURES_REQUIRED smoke-singleprocess)
  if(MDBX_BUILD_TOOLS)
    add_test(NAME smoke-sp-chk COMMAND $<TARGET_FILE:mdbx_chk> -vvn singleprocess.db)
    set_tests_properties(smoke-sp-chk PROPERTIES
      LABELS "smoke-singleprocess;chk"
      DEPENDS smoke-sp-nested
      TIMEOUT 60
      REQUIRED_FILES singleprocess.db
      FIXTURES_REQUIRED smoke-singleprocess)
    add_test(NAME smoke-sp-chk-copy COMMAND $<TARGET_FILE:mdbx_chk> -vvn singleprocess.db-copy)
    set_tests_properties(smoke-sp-chk-copy PROPERTIES
      LABELS "smoke-singleprocess;chk"
      DEPENDS smoke-sp-nested
      TIMEOUT 60
      REQUIRED_FILES singleprocess.db-copy
      FIXTURES_REQUIRED smoke-singleprocess)
  endif()

  add_test(NAME smoke-sp-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> singleprocess.db singleprocess.db-copy)
  set_tests_properties(smoke-sp-cleanup PROPERTIES
    LABELS "smoke-singleprocess;smoke-t2"
    FIXTURES_CLEANUP smoke-singleprocess)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-sp-cleanup PROPERTIES TIMEOUT 30)

  if(WIN32)
    set_tests_properties(smoke-sp-hill smoke-sp-copy smoke-sp-nested PROPERTIES RESOURCE_LOCK singleprocess.db)
  endif()
  endif() # MDBX_ENABLE_SINGLEPROCESS_TESTS

  # ------------------------------------------------------------------
  # Tiered smoke profiles.
  #
  # It should be the same per-actor operation
  # sequence (single-process actors fully deterministic, multi-process
  # interleaving is not). Tiered runs are addressable via CTest labels:
  #
  #   ctest -L 'smoke-t1'   T1 fast deterministic smoke, seconds, fixed seeds
  #   ctest -L 'smoke-t2'   T2 medium smoke (quick-smoke family above)
  #   ctest -L 'smoke-t3'   T3 full/long stochastic runs (milestone/nightly)
  #
  # GNUmakefile convenience targets: make smoke-t1 / smoke-t2 / smoke-t3.
  #
  # T1 must complete in seconds and never run long iterations: bound with
  # --nops (bounded work) and --duration instead of --timeout, keep --repeat=1 and use the
  # fast +nosync-safe mode when durability is not the point.
  math(EXPR MDBX_T1_SEED_HILL "${MDBX_TESTS_SEED} + 1")
  math(EXPR MDBX_T1_SEED_NESTED "${MDBX_TESTS_SEED} + 2")
  math(EXPR MDBX_T1_SEED_COPY "${MDBX_TESTS_SEED} + 3")

  # NOTE: mdbx_test copies actor params when it parses the scenario selector
  # (--hill/--nested/--copy/...), so ALL tuning options must precede the
  # selector, mirroring the existing smoke_sp_* registrations above.
  add_test(NAME smoke-t1-hill
           COMMAND $<TARGET_FILE:mdbx_test> --nops=1K --duration 60 --prng-seed=${MDBX_T1_SEED_HILL}
                   --mode=+nosync-safe --progress --console=no --repeat=1 --pathname=t1-hill.db
                   --cleanup-before --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --hill)
  set_tests_properties(smoke-t1-hill PROPERTIES LABELS "smoke;smoke-t1" TIMEOUT 300 RUN_SERIAL OFF
                                                FIXTURES_SETUP smoke-t1-hill)

  add_test(NAME smoke-t1-nested
           COMMAND $<TARGET_FILE:mdbx_test> --nops=1K --duration 60 --prng-seed=${MDBX_T1_SEED_NESTED}
                   --mode=-writemap,-nosync-safe,-lifo --progress --console=no --repeat=1
                   --pathname=t1-nested.db --cleanup-before --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --nested)
  set_tests_properties(smoke-t1-nested PROPERTIES LABELS "smoke;smoke-t1" TIMEOUT 300 RUN_SERIAL OFF
                                                  FIXTURES_SETUP smoke-t1-nested)

  add_test(NAME smoke-t1-copy
           COMMAND $<TARGET_FILE:mdbx_test> --nops=256 --duration 60 --prng-seed=${MDBX_T1_SEED_COPY}
                   --mode=+nosync-safe --progress --console=no --repeat=1 --pathname=t1-copy.db
                   --cleanup-before --dont-cleanup-after ${MDBX_SMOKE_EXTRA} --copy)
  set_tests_properties(smoke-t1-copy PROPERTIES LABELS "smoke;smoke-t1" TIMEOUT 300 RUN_SERIAL OFF
                                                FIXTURES_SETUP smoke-t1-copy)

  add_test(NAME smoke-t1-hill-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> t1-hill.db)
  set_tests_properties(smoke-t1-hill-cleanup PROPERTIES
    LABELS "smoke;smoke-t1"
    FIXTURES_CLEANUP smoke-t1-hill)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-t1-hill-cleanup PROPERTIES TIMEOUT 30)

  add_test(NAME smoke-t1-nested-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> t1-nested.db)
  set_tests_properties(smoke-t1-nested-cleanup PROPERTIES
    LABELS "smoke;smoke-t1"
    FIXTURES_CLEANUP smoke-t1-nested)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-t1-nested-cleanup PROPERTIES TIMEOUT 30)

  add_test(NAME smoke-t1-copy-cleanup COMMAND $<TARGET_FILE:t_cleanup-tool> t1-copy.db t1-copy.db-copy)
  set_tests_properties(smoke-t1-copy-cleanup PROPERTIES
    LABELS "smoke;smoke-t1"
    FIXTURES_CLEANUP smoke-t1-copy)
  # the cleanup itself runs in well under a second (the ~3x rule floor)
  set_tests_properties(smoke-t1-copy-cleanup PROPERTIES TIMEOUT 30)

  if(UNIX AND MDBX_ENABLE_LONG_TESTS)
    add_test(NAME stochastic COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --whole-duration 600 --probe-duration 60
                                    --dont-check-ram-size --loops 2 --db-upto-mb 256 --skip-make --taillog)
    set_tests_properties(stochastic PROPERTIES
      LABELS "stochastic;smoke-t3"
      TIMEOUT 900
      RUN_SERIAL ON
      WORKING_DIRECTORY ${MDBX_OUTPUT_DIR}
      RESOURCE_LOCK stochastic)

    add_test(NAME stochastic_single COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --whole-duration 600
                                     --probe-duration 60 --dont-check-ram-size --single --loops 2 --db-upto-mb 256
                                     --skip-make --taillog)
    set_tests_properties(stochastic_single PROPERTIES
      LABELS "stochastic-single;smoke-t3"
      TIMEOUT 900
      RUN_SERIAL ON
      WORKING_DIRECTORY ${MDBX_OUTPUT_DIR}
      RESOURCE_LOCK stochastic)

    add_test(NAME stochastic_long COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --whole-duration 28800 --loops 42 --db-upto-mb 1024
                                    --extra --skip-make --taillog)
    set_tests_properties(stochastic_long PROPERTIES
      LABELS "stochastic-long;smoke-t3"
      TIMEOUT 33333
      RUN_SERIAL ON
      WORKING_DIRECTORY ${MDBX_OUTPUT_DIR}
      RESOURCE_LOCK stochastic)

    # Deterministic stochastic runs pinned to three page sizes (≈13 min each).
    # Registered only under MDBX_ENABLE_LONG_TESTS, so a plain `ctest` (the
    # default corpus) does not run them; the full profile / nightly (plain ctest
    # with MDBX_ENABLE_LONG_TESTS, or `ctest -L stochastic-13m`) does.
    add_test(NAME stochastic_pagesize_default
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --skip-make --dlc
                     --whole-duration 777 --repeat 7 --from 42 --pagesize default)
    add_test(NAME stochastic_pagesize_512
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --skip-make --dlc
                     --whole-duration 777 --repeat 7 --from 42 --pagesize 512)
    add_test(NAME stochastic_pagesize_32K
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/stochastic.sh --skip-make --dlc
                     --whole-duration 777 --repeat 7 --from 42 --pagesize 32K)
    foreach(t stochastic_pagesize_default stochastic_pagesize_512 stochastic_pagesize_32K)
      set_tests_properties(${t} PROPERTIES
        LABELS "stochastic-13m"
        TIMEOUT 900
        RUN_SERIAL ON
        WORKING_DIRECTORY ${MDBX_OUTPUT_DIR}
        RESOURCE_LOCK stochastic)
    endforeach()
  endif()

  if(NOT SUBPROJECT)
    # Hierarchical test segmentation.
    #
    # Every unit test carries the root label `ut` plus one or more area labels
    # from the tree below, so a domain can be run addressably:
    #
    #   ctest -L 'ut\.'             - all unit tests
    #   ctest -L 'ut\.' -LE 'ut\.heavy' - fast unit tests (default)
    #   ctest -L 'ut\.cxx'          - C++ API layer only
    #   ctest -L 'ut\.dbi'          - DBI area (also covers ut.dbi.* descendants)
    #   ctest -L 'ut\.heavy'        - slow/stress tests only
    #
    # Tree of areas (a test may belong to several branches). Sources are placed
    # into tests/ut/<area>/ subdirectories matching the primary area label:
    #   ut                  - root: all unit tests
    #   |- ut.api           - C API surface (buffers, parameters, stat-info, ...)
    #   |- ut.details       - the internal-component characterizations (the
    #                         details_* engines, the format corpus, the probes)
    #   |- ut.cxx           - C++ API layer (slice, buffer, txn-metadata, ...)
    #   |- ut.env           - environment lifecycle (open/close, global init)
    #   |- ut.dbi           - DBI lifecycle and operations
    #   |- ut.txn           - transactions (incl. nested, cache, ordering)
    #   |- ut.cursor        - cursors (positioning, iteration, closing)
    #   |- ut.gc            - garbage collection / reclaim
    #   |- ut.durability    - the durability program (crash-window, dead-writer matrices)
    #   |- ut.issues        - regression tests for reported issues
    #   |- ut.tools         - src/tools CLI utilities (golden characterization)
    #   Attribute labels (orthogonal): ut.heavy for slow/stress tests.
    if(UNIX)
      add_ut(dbi-nested-txn SOURCE ut/dbi/dbi_nested_txn.c++)
      set_tests_properties(dbi-nested-txn PROPERTIES LABELS "ut;ut.dbi;ut.txn")
    endif()
    # The details merged binaries (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656):
    # t_details-engines - the four pure white-box engines, t_details-meta-
    # corpus below - the env-backed format-corpus family. The per-unit ctest
    # entries keep their names/labels/timeouts. rkl stays standalone: the
    # whole-binary ut.heavy rkl-full entry and its own MDBX_RKL_* env
    # profile must not drag foreign suites into the full run; gc-store-
    # retired stays standalone under its MDBX_ENABLE_BIGFOOT gate.
    add_gtest_merged(t_details-engines SOURCES
        ut/details/details_pnl.c++ ut/details/details_troika_fsm.c++
        ut/details/details_gc_dense_solve.c++ ut/details/details_scan4seq.c++)
    # The whole-binary run of the cluster (the add_gtest_full() helper, issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/798); the TIMEOUT
    # is the sum of the cluster's per-unit manifest bases.
    add_gtest_full(t_details-engines details-engines-full TIMEOUT 150 LABELS "ut;ut.details;ut.heavy")
    add_gtest_unit(t_details-engines pnl SUITE pnl LABELS "ut;ut.details;ut.gc")
    add_ut(rkl SOURCE ut/details/details_rkl.c++)
    set_tests_properties(rkl PROPERTIES LABELS "ut;ut.details;ut.gc")
    add_gtest_unit(t_details-engines troika-fsm SUITE troika_fsm LABELS "ut;ut.details;ut.env")
    if(MDBX_ENABLE_BIGFOOT)
      # the store-slicing contract under test is BIGFOOT-specific
      add_ut(gc-store-retired SOURCE ut/details/details_gc_store_retired.c++)
      set_tests_properties(gc-store-retired PROPERTIES LABELS "ut;ut.details;ut.gc")
    endif()
    add_gtest_unit(t_details-engines gc-dense-solve SUITE gc_dense_solve LABELS "ut;ut.details;ut.gc")
    set_property(TEST rkl APPEND PROPERTY
      # Routine profile: bounded stochastic scale + deterministic edge-cases
      # covers the same rkl/txl branches as the full stress at ~1.4s vs ~30s
      # (measured 2026-09-30, Debug+gcov). Full stress lives in the
      # ut.heavy-labelled rkl-full target below. MDBX_PROBES=1
      # активирует probe-bus аттестацию покрытия (edge_cases_probes).
      ENVIRONMENT "MDBX_RKL_CASES=64;MDBX_RKL_LOOPS=8;MDBX_RKL_HOLE_PROBES=512;MDBX_RKL_EDGES=1;MDBX_PROBES=1")
    # The target exists only when GoogleTest is usable at the requested C++
    # standard (the add_gtest stub-path skips the target on the old-standard
    # cells - the same if(TARGET ...) guard as the other post-add_gtest
    # target commands).
    if(TARGET t_rkl)
      add_test(NAME rkl-full COMMAND $<TARGET_FILE:t_rkl>)
      if(MDBX_TESTS_ASAN_OPTIONS)
        set_property(TEST rkl-full APPEND PROPERTY
          ENVIRONMENT "${MDBX_TESTS_ASAN_OPTIONS}")
      endif()
      set_tests_properties(rkl-full PROPERTIES
        LABELS "ut;ut.details;ut.gc;ut.heavy"
        TIMEOUT 3600)
      set_property(TEST rkl-full APPEND PROPERTY
        ENVIRONMENT "MDBX_RKL_EDGES=1")
      if(ENABLE_MEMCHECK)
        # The valgrind profile: the stochastic loop's bound is the OR of the cases and
        # loops limits (`tst_cases < limit_cases || loop < limit_loops`); a loop is 720
        # cases (36 width/n pairs over the widths 2..9 by 20 fibonacci starts < 4242,
        # one tst_cases per call), so the default (74088, 42) is cases-bound at ~103
        # loops and the profile stops at 1764 cases ~ 3 loops / 2160 cases - a ~x34
        # cut, with the hole probes cut by the same 42 to 329. The detector's wall of
        # the full run (602.02s of the 2026-12-25 -j48 re-measure,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/1074) measured
        # 15.52s solo; the full stress remains for the non-Valgrind scopes
        # (tests/AGENTS.md, "Coverage honesty"), the routine rkl entry above keeps its
        # own bounded profile, and the TIMEOUT 3600 stays - it keys on the native
        # Windows legs (no scale factor there), not on this profile.
        set_property(TEST rkl-full APPEND PROPERTY
          ENVIRONMENT "MDBX_RKL_CASES=1764;MDBX_RKL_LOOPS=1;MDBX_RKL_HOLE_PROBES=329")
      endif()
    endif()

    # SIMD scan4seq differential (white-box: src/gc-scan4seq.h, extracted from
    # gc-get.c); exhaustive over all 2^16 descending lists over {1..16} plus
    # long-sequence spot checks; guards the whole SIMD family (issue https://github.com/Mithril-mine/libmdbx-devel/issues/485).
    add_gtest_unit(t_details-engines scan4seq SUITE scan4seq LABELS "ut;ut.details;ut.gc")

    if(MDBX_PROBES)
      # The probes merged binary (the t_details-engines scheme above):
      # both probe units live under this same if(MDBX_PROBES) gate and the
      # per-unit WIN32 DISABLED marks survive as the caller's properties.
      add_gtest_merged(t_details-probes SOURCES
          ut/details/probes.c++ ut/details/probes_ipc.c++)
      # The fault_once_arm_once leg's exit-path guard is probe-ctl.h++'s
      # faults_guard, whose declarations gate on the compile definition - the
      # t_cursor-probes scheme below: propagate the define for the C++ TUs,
      # the config one does not reach them.
      if(TARGET t_details-probes)
        target_compile_definitions(t_details-probes PRIVATE MDBX_PROBES)
      endif()
      add_gtest_unit(t_details-probes probes SUITE probes LABELS "ut;ut.details")
      if(WIN32)
        # The probe-page/IPC handshake hangs on Windows (the probe tests
        # never ran there before the probes-default change; needs a
        # Windows probes session).
        set_tests_properties(probes PROPERTIES DISABLED TRUE)
      endif()
      set_property(TEST probes APPEND PROPERTY
        ENVIRONMENT "MDBX_PROBES=1")

      # File-IPC round-trip: the driver writes requests to <dir>/cmd and
      # reads replies from <dir>/rep; the test creates and removes the
      # directory itself (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`).
      add_gtest_unit(t_details-probes probes-ipc SUITE probes_ipc LABELS "ut;ut.details" TIMEOUT 120)
      if(WIN32)
        set_tests_properties(probes-ipc PROPERTIES DISABLED TRUE)
      endif()
      set_property(TEST probes-ipc APPEND PROPERTY
        ENVIRONMENT "MDBX_PROBES=1")
      # The whole-binary run of the cluster (the add_gtest_full() helper, issue
      # https://github.com/Mithril-mine/libmdbx-devel/issues/798); the TIMEOUT
      # is the sum of the cluster's per-unit manifest bases.
      add_gtest_full(t_details-probes details-probes-full TIMEOUT 150 PROBES LABELS "ut;ut.details;ut.heavy")
      if(WIN32 AND TARGET t_details-probes)
        # the probe-page/IPC handshake hangs on Windows (the two units' DISABLED
        # marks above): the whole-binary run carries the same mark
        set_tests_properties(details-probes-full PROPERTIES DISABLED TRUE)
      endif()
    endif()

    add_ut(global-init SOURCE ut/api/global_init.c++ LIBRARY mdbx-static)
    set_tests_properties(global-init PROPERTIES LABELS "ut;ut.api;ut.env")

    # Regression probe for the MDBX_MULTIPLE batch-insert early-exit defect
    # (ported from poc1-failed): MDBX_NOOVERWRITE|MDBX_MULTIPLE on an existing key
    # must return MDBX_KEYEXIST with done==0. The public C API only, so it is
    # registered above the MDBX_BUILD_CXX gate and builds/links in the cxx-off
    # cells as its plain-C predecessor did (the old-standard cells register the
    # gtest stub instead of running it - tests/AGENTS.md, "Coverage honesty").
    add_ut(multiple-iovlen SOURCE ut/api/multiple-iovlen.c++ LIBRARY mdbx-static)
    set_tests_properties(multiple-iovlen PROPERTIES LABELS "ut;ut.api")

    # The C++ API gate: a unit that uses mdbx.h++ is registered below, never above. The cells built
    # with MDBX_BUILD_CXX=OFF (the Linux cxx-off and the Windows mscrt-off ones) build and link
    # everything registered above this line without the C++ API.
    if(MDBX_BUILD_CXX)
      # upsert-alldups owns its handles through the C++ API now (issue #818): inside the
      # MDBX_BUILD_CXX gate, keeping its if(UNIX) condition, before the standard gate - the
      # dupfix-addodd precedent below.
      if(UNIX)
        add_ut(upsert-alldups SOURCE ut/api/upsert_alldups.c++)
        set_tests_properties(upsert-alldups PROPERTIES LABELS "ut;ut.api;ut.dbi")
      endif()
      # The meta-corpus merged binary (the t_details-engines scheme above). Its four units own
      # their handles through the C++ API: inside the MDBX_BUILD_CXX gate and before the standard
      # gate, so the pre-std17 Windows cell keeps compiling them; the cxx-off cells build
      # t_details-engines alone.
      add_gtest_merged(t_details-meta-corpus SOURCES
          ut/details/meta_validate_corpus.c++ ut/details/crafted_meta_v039.c++
          ut/details/crafted_meta_v023.c++ ut/details/crafted_meta_v636.c++
          ut/details/alias_orphan_reservations.c++)
      # The whole-binary run of the cluster (the add_gtest_full() helper, issue
      # https://github.com/Mithril-mine/libmdbx-devel/issues/798); the TIMEOUT
      # is the sum of the cluster's per-unit manifest bases.
      add_gtest_full(t_details-meta-corpus details-meta-corpus-full TIMEOUT 150 LABELS "ut;ut.details;ut.heavy")
      add_gtest_unit(t_details-meta-corpus meta-validate-corpus SUITE meta_validate_corpus
          LABELS "ut;ut.details;ut.env")
      # the https://github.com/Mithril-mine/libmdbx-devel/issues/485 crafted-meta regression: crafted-meta-v039
      add_gtest_unit(t_details-meta-corpus crafted-meta-v039 SUITE crafted_meta_v039
          LABELS "ut;ut.details;ut.cursor")
      # the https://github.com/Mithril-mine/libmdbx-devel/issues/485 crafted-meta regression: crafted-meta-v023
      add_gtest_unit(t_details-meta-corpus crafted-meta-v023 SUITE crafted_meta_v023
          LABELS "ut;ut.details;ut.env")
      # the https://github.com/Mithril-mine/libmdbx-devel/issues/636 RW-leg crafted-meta regression: crafted-meta-v636
      add_gtest_unit(t_details-meta-corpus crafted-meta-v636 SUITE crafted_meta_v636
          LABELS "ut;ut.details;ut.env")
      # the alias-orphan check of the read-write meta alias for https://github.com/Mithril-mine/libmdbx/issues/380:
      # a small-file and a default-geometry open/commit/close cycle must leave no anonymous
      # reservation behind (the pre-held slot, the guard flanks); /proc/self/maps is Linux-only and
      # the AddressSanitizer runtime owns anonymous PROT_NONE regions of its own, so the other cells
      # self-skip at runtime
      add_gtest_unit(t_details-meta-corpus alias-orphan-reservations SUITE alias_orphan_reservations
          LABELS "ut;ut.details;ut.env")
      # dupfix-addodd and the dbi pair merged into one binary (the t_api-surface scheme of
      # https://github.com/Mithril-mine/libmdbx-devel/issues/656) sat before the gates while they were plain C,
      # for the cxx-off and pre-std17 Windows compile coverage. They own their handles through the C++ API
      # now: inside the MDBX_BUILD_CXX gate, before the standard gate, so the pre-std17 Windows compile
      # coverage stays.
      if(UNIX)
        add_ut(dupfix-addodd SOURCE ut/api/dupfix_addodd.c++)
        set_tests_properties(dupfix-addodd PROPERTIES LABELS "ut;ut.api;ut.dbi")
      endif()
      add_gtest_merged(t_dbi-capi SOURCES
          ut/dbi/rename_dbi.c++ ut/dbi/nested_drop_abort.c++)
      # The whole-binary run of the cluster (the add_gtest_full() helper, issue
      # https://github.com/Mithril-mine/libmdbx-devel/issues/798); the TIMEOUT
      # is the sum of the cluster's per-unit manifest bases.
      add_gtest_full(t_dbi-capi dbi-capi-full TIMEOUT 60 LABELS "ut;ut.dbi;ut.heavy")
      add_gtest_unit(t_dbi-capi rename-dbi SUITE rename_dbi LABELS "ut;ut.dbi")
      add_gtest_unit(t_dbi-capi nested-drop-abort SUITE nested_drop_abort LABELS "ut;ut.dbi;ut.txn")
      # walk-contracts owns its handles through the C++ API as well: placed as the blocks above.
      add_ut(walk-contracts SOURCE ut/api/walk_contracts.c++)
      set_tests_properties(walk-contracts PROPERTIES LABELS "ut;ut.api;ut.gc;ut.cursor")
      if(NOT WIN32 OR NOT MDBX_CXX_STANDARD LESS 17)
        # The cursor-section merged binaries (the t_api-surface scheme of
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/656): one executable per cluster, the per-unit ctest entries
        # run it with --gtest_filter=<suite>.* via add_gtest_unit(). In every
        # merged source all non-TEST file-scope definitions sit in an
        # anonymous namespace (four sources wrap their TEST bodies too); the
        # SUITE argument states the gtest suite of the unit.
        add_gtest_merged(t_cursor-ops SOURCES
            ut/cursor/cursor_closing.c++ ut/cursor/cursor-api.c++
            ut/cursor/cursor-multis.c++ ut/cursor/delete_after_tail.c++
            ut/cursor/delete_range_contracts.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_cursor-ops cursor-ops-full TIMEOUT 420 LABELS "ut;ut.cursor;ut.heavy")
        add_gtest_unit(t_cursor-ops cursor-closing SUITE cursor_closing LABELS "ut;ut.cursor;ut.heavy")
        # The dbi-core merged binary (the t_cursor-ops scheme): the four
        # C++-API dbi units share one executable, the per-unit ctest entries
        # keep their names/labels/timeouts. dupfix-multiple stays standalone
        # (it carries the MDBX_PROBES compile definition and TEST_P suites -
        # the flag-compatibility rule), dbi-nested-txn stays standalone under
        # its if(UNIX) gate.
        add_gtest_merged(t_dbi-core SOURCES
            ut/dbi/early_close_dbi.c++ ut/dbi/maindb_ordinal.c++
            ut/dbi/dbi.c++ ut/dbi/dbi-defer.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_dbi-core dbi-core-full TIMEOUT 120 LABELS "ut;ut.dbi;ut.heavy")
        add_gtest_unit(t_dbi-core early-close-dbi SUITE early_close_dbi LABELS "ut;ut.dbi;ut.env")
        add_gtest_unit(t_dbi-core maindb-ordinal SUITE maindb_ordinal LABELS "ut;ut.dbi")
        add_ut(dupfix-multiple SOURCE ut/dbi/dupfix_multiple.c++)
        set_tests_properties(dupfix-multiple PROPERTIES LABELS "ut;ut.dbi")
        add_ut(table-lifecycle-matrix SOURCE ut/dbi/table-lifecycle-matrix.c++)
        set_tests_properties(table-lifecycle-matrix PROPERTIES LABELS "ut;ut.dbi")
        if(MDBX_PROBES)
          # Same as t_get-cached: C++ test TUs do not see the internal
          # config-cmake.h define; propagate MDBX_PROBES for the probe-bus
          # guards (probe_watch self-attestation), and activate the registry
          # at runtime.
          if(TARGET t_dupfix-multiple)
            # no target without GoogleTest (the requested C++ standard below
            # its minimum)
            target_compile_definitions(t_dupfix-multiple PRIVATE MDBX_PROBES)
          endif()
          set_property(TEST dupfix-multiple APPEND PROPERTY
            ENVIRONMENT "MDBX_PROBES=1")
          # The probe-bus injection of the ENOMEM leg; MDBX_PROBES=1 activates the
          # registry in the probes builds, it is inert elsewhere.
          set_property(TEST table-lifecycle-matrix APPEND PROPERTY
            ENVIRONMENT "MDBX_PROBES=1")
        endif()
        # The nav-cluster merged binary (the t_cursor-ops scheme above).
        add_gtest_merged(t_cursor-nav SOURCES
            ut/cursor/doubtless_positioning.c++ ut/cursor/distance_scroll_distribute.c++
            ut/cursor/multi-page-nav.c++ ut/cursor/key-comparators.c++
            ut/cursor/foliage-nav.c++ ut/cursor/foliage-dupfix.c++
            ut/cursor/multivalue-nav.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_cursor-nav cursor-nav-full TIMEOUT 510 LABELS "ut;ut.cursor;ut.heavy")
        add_gtest_unit(t_cursor-nav doubtless-positioning SUITE doubtless_positioning LABELS "ut;ut.cursor;ut.heavy")
        # The txn-section merged binary (the t_api-surface scheme of issue
        # https://github.com/Mithril-mine/libmdbx-devel/issues/656): the per-unit ctest entries run it with
        # --gtest_filter=<suite>.* via add_gtest_unit(). In every merged
        # source all non-TEST file-scope definitions sit in an anonymous
        # namespace (three sources wrap their TEST bodies too); the SUITE
        # argument states the gtest suite of the unit. crash-safety stays
        # standalone: a unit that forks or self-execs kills its whole
        # binary, so it must not share one with the core.
        add_gtest_merged(t_txn-core SOURCES
            ut/txn/crunched_delete.c++ ut/txn/txn.c++ ut/txn/txn-dataops.c++
            ut/txn/txn-park.c++ ut/txn/reverse_insertions.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_txn-core txn-core-full TIMEOUT 270 LABELS "ut;ut.txn;ut.heavy")
        add_gtest_unit(t_txn-core crunched-delete SUITE crunched_delete LABELS "ut;ut.txn;ut.heavy")
        add_gtest_unit(t_cursor-nav distance-scroll-distribute SUITE distance_scroll_distribute LABELS "ut;ut.cursor;ut.heavy")
        add_gtest_unit(t_dbi-core dbi SUITE ut_dbi LABELS "ut;ut.dbi")
        add_ut(open SOURCE ut/env/open.c++)
        set_tests_properties(open PROPERTIES LABELS "ut;ut.env;ut.txn")
        add_ut(release-cache-on-close SOURCE ut/env/release-cache-on-close.c++)
        set_tests_properties(release-cache-on-close PROPERTIES LABELS "ut;ut.env")
        add_gtest_unit(t_txn-core txn SUITE ut_txn LABELS "ut;ut.txn")
        add_ut(crash-safety SOURCE ut/txn/crash_safety.c++)
        set_tests_properties(crash-safety PROPERTIES LABELS "ut;ut.txn")
        # The api-section merged binaries: one executable per cluster, and
        # the per-unit ctest entries run it with --gtest_filter=<suite>.*
        # via add_gtest_unit(). Every merged source keeps its file-scope
        # content in an anonymous namespace (the link-clash class of the
        # consolidation); a source added to a cluster must be wrapped the
        # same way. The SUITE argument states the gtest suite of the unit -
        # the ut_* prefixed and the bare slug families coexist, and a
        # mismatched filter would silently select no tests (the agreement
        # is enforced by the tests/ci/check-testing-api.py lint).
        # Three api units stay standalone to keep their availability
        # bit-for-bit: upsert-alldups and dupfix-addodd are registered
        # under the if(UNIX) gate, and merging them into the always-built
        # clusters would create them on Windows; walk-contracts is a
        # C-API-only unit registered in the pre-gate region below, and
        # merging it would drop its cxx-off and pre-std17 Windows
        # compile coverage.
        add_gtest_merged(t_api-surface SOURCES
            ut/api/buffers.c++ ut/api/hex_base64_base58.c++ ut/api/value2key.c++
            ut/api/parameters.c++ ut/api/env-params.c++ ut/api/env-maintenance.c++
            ut/api/tables-and-chk.c++ ut/api/stat-info.c++ ut/api/copy-ops.c++
            ut/api/log-file-selftest.c++ ut/api/managed-lifecycle.c++ ut/api/test-env-selftest.c++
            ut/api/cursor_contracts.c++ ut/api/fluent-params.c++
            ut/api/chk-verdicts.c++ ut/api/transforms.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_api-surface api-surface-full TIMEOUT 600 LABELS "ut;ut.api;ut.heavy")
        add_gtest_unit(t_api-surface buffers SUITE ut_buffers LABELS "ut;ut.api")
        add_ut(bunches-removal SOURCE ut/gc/bunches_removal.c++)
        # The gc merged binaries (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656):
        # t_gc-reclaim - the env-backed reclaim cycles, t_gc-defrag below -
        # the raw-C defrag runs. bunches-removal stays standalone: it
        # carries the MDBX_PROBES compile definition (the
        # flag-compatibility rule).
        add_gtest_merged(t_gc-reclaim SOURCES
            ut/gc/gc-retire.c++ ut/gc/gc-dense-packing.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_gc-reclaim gc-reclaim-full TIMEOUT 1410 LABELS "ut;ut.gc;ut.heavy")
        add_gtest_unit(t_gc-reclaim gc-retire SUITE ut_gc_retire LABELS "ut;ut.gc")
        add_gtest_unit(t_gc-reclaim gc-dense-packing SUITE ut_gc_dense_packing LABELS "ut;ut.gc")
        # The defrag merged binary (the t_gc-reclaim scheme above).
        add_gtest_merged(t_gc-defrag SOURCES
            ut/gc/defrag-gc-binding.c++ ut/gc/defrag-steady.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_gc-defrag gc-defrag-full TIMEOUT 600 LABELS "ut;ut.gc;ut.heavy")
        add_gtest_unit(t_gc-defrag defrag-gc-binding SUITE ut_defrag_gc_binding LABELS "ut;ut.gc")
        add_gtest_unit(t_gc-defrag defrag-steady SUITE ut_defrag_steady LABELS "ut;ut.gc")
        # POSIX-only: fork()/waitpid()/sys/wait.h (см. second-open-locks-gh0059 и пр.)
        if(NOT WIN32)
          add_ut(lck-contention SOURCE ut/env/lck-contention.c++)
          set_tests_properties(lck-contention PROPERTIES LABELS "ut;ut.env")
          # The lck-livepid units are two standalone binaries, not a merged
          # one: the legacy one enables MDBX_DBG_LEGACY_MULTIOPEN before its
          # process' first open, for the classic/OFD locking is chosen
          # one-shot by choice_fcntl() and cannot be switched later - a
          # merged binary would share the process and the choice with the
          # default-flags suite. The legacy unit also carries the FUTEX
          # flavor's case of a sibling's open (the heal of the dead-owner
          # leftovers leaves the live holder's word alone), for the same
          # reason: two environments of one process exist only under this
          # mode. That case skips on the other flavors.
          add_ut(lck-livepid SOURCE ut/env/lck-livepid.c++)
          set_tests_properties(lck-livepid PROPERTIES LABELS "ut;ut.env")
          add_ut(lck-livepid-legacy SOURCE ut/env/lck-livepid-legacy.c++)
          set_tests_properties(lck-livepid-legacy PROPERTIES LABELS "ut;ut.env")
          # The unit's probe-bus cases (the fileid-failure close and the two
          # delete refusals) arm fault sites through the testing API
          # (probe-ctl.h++, whose declarations
          # gate on the MDBX_PROBES compile definition - the t_get-cached
          # scheme) and the bus needs the runtime activation (MDBX_PROBES=1
          # below). The cases' bodies are guarded by the same definition in
          # the source, the error-paths scheme: without the compile-time
          # probes they compile and self-skip, the rest of the unit runs
          # everywhere.
          if(MDBX_PROBES)
            if(TARGET t_lck-livepid-legacy)
              target_compile_definitions(t_lck-livepid-legacy PRIVATE MDBX_PROBES)
            endif()
          endif()
          set_property(TEST lck-livepid-legacy APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
        endif()
        # The cxx-section merged binaries (the t_api-surface scheme of
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/656): one executable per cluster, the per-unit ctest entries
        # run it with --gtest_filter=<suite>.* via add_gtest_unit(). In every
        # merged source all non-TEST file-scope definitions sit in an
        # anonymous namespace; the SUITE argument states the gtest suite of
        # the unit. t_cxx-txn carries the env/txn-backed units (including
        # the transcoders matrix, whose error-mapping case opens an env),
        # t_cxx-slice below - the purely in-memory ones.
        add_gtest_merged(t_cxx-txn SOURCES
            ut/cxx/commit-latency.c++ ut/cxx/exceptions.c++
            ut/cxx/raii-lifecycles.c++ ut/cxx/txn-metadata.c++
            ut/cxx/transcoders-matrix.c++ ut/cxx/put-flags.c++
            ut/cxx/estimate.c++ ut/cxx/put-matrix.c++ ut/cxx/get-ex.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_cxx-txn cxx-txn-full TIMEOUT 330 LABELS "ut;ut.cxx;ut.heavy")
        add_gtest_unit(t_cxx-txn commit-latency SUITE ut_commit_latency LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-txn exceptions SUITE ut_exceptions LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-txn raii-lifecycles SUITE ut_raii_lifecycles LABELS "ut;ut.cxx")
        # The gc-cluster merged binary (the t_api-surface scheme).
        add_gtest_merged(t_api-gc SOURCES
            ut/api/defrag-cycle.c++ ut/api/defrag-contract.c++
            ut/api/defrag-cursors.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_api-gc api-gc-full TIMEOUT 720 LABELS "ut;ut.api;ut.heavy")
        add_gtest_unit(t_api-gc defrag-cycle SUITE ut_defrag_cycle LABELS "ut;ut.api")
        add_gtest_unit(t_api-gc defrag-contract SUITE defrag_contract LABELS "ut;ut.api;ut.gc")
        if(MDBX_PROBES)
          if(TARGET t_bunches-removal)
            # no target without GoogleTest (the requested C++ standard below
            # its minimum)
            target_compile_definitions(t_bunches-removal PRIVATE MDBX_PROBES)
          endif()
        endif()
        set_tests_properties(bunches-removal PROPERTIES LABELS "ut;ut.gc")
        set_property(TEST bunches-removal APPEND PROPERTY
          # DEEP=1 exercises all bunch-delete paths and covers the SAME
          # gc-get/gc-put + page-split/node/tree-ops/pnl/dpl branches as
          # DEEP=4..5 at ~0.4s vs ~24s+ (measured 2026-09-30 with fixed
          # MDBX_BUNCHES_SEED; probe_prepare always fills to >=42 entries and
          # deeper B-trees add no extra line coverage). No full variant needed.
          ENVIRONMENT "MDBX_BUNCHES_DEEP=1")
        add_ut(get-cached SOURCE ut/api/get-cached/get-cached.c++ ut/api/get-cached/trivia.c++
                        ut/api/get-cached/stairway.c++ ut/api/get-cached/multithread.c++
                        ut/api/get-cached/error-paths.c++)
        if(MDBX_PROBES)
          # C++ test TUs (public mdbx.h++) do not see the internal config-cmake.h
          # define; propagate MDBX_PROBES for the probe-bus guards (probe-ctl.h++,
          # case3_error_paths attestation). C test TUs already get it via config.
          if(TARGET t_get-cached)
            # no target without GoogleTest (the requested C++ standard below
            # its minimum)
            target_compile_definitions(t_get-cached PRIVATE MDBX_PROBES)
          endif()
        endif()
        set_tests_properties(get-cached PROPERTIES LABELS "ut;ut.api;ut.txn")
        set_property(TEST get-cached APPEND PROPERTY
          # Trimmed timeouts: case1 stairway + case2 multithread reach the same
          # cache branches at ~2.7s vs ~15.6s (measured 2026-09-30); the
          # extended profile is get-cached-full below. MDBX_PROBES=1 включает
          # fault-инъекцию и аттестацию (case3_error_paths, пилот B68-P3).
          ENVIRONMENT "MDBX_GET_CACHED_TIMEOUT_SEC=2;MDBX_GET_CACHED_CASE2_TIMEOUT_SEC=2;MDBX_PROBES=1")
        # Full-coverage get-cached profile (deep/wide): the routine run uses
        # trimmed env-knob defaults (~2.5s); this variant restores the
        # deep/wide workload for milestone/nightly runs (kept out of routine
        # runs via the orthogonal ut.heavy label, see README.md). Since the
        # coverage pass now reuses the per-from pool (O(rx) instead of O(rx^2)
        # fetches), DEEP=5 x TABLES=4 exercises the same cache branches at
        # ~25s vs the former ~600s profile (DEEP=6 x TABLES=8).
        # Guarded by the target: t_get-cached is not built when GoogleTest
        # requires a newer C++ standard than requested (see cmake/testing.cmake).
        if(TARGET t_get-cached)
          add_test(NAME get-cached-full COMMAND $<TARGET_FILE:t_get-cached>)
          if(MDBX_TESTS_ASAN_OPTIONS)
            set_property(TEST get-cached-full APPEND PROPERTY
              ENVIRONMENT "${MDBX_TESTS_ASAN_OPTIONS}")
          endif()
          set_tests_properties(get-cached-full PROPERTIES
              LABELS "ut;ut.api;ut.txn;ut.heavy"
              TIMEOUT 600)
          set_property(TEST get-cached-full APPEND PROPERTY
              ENVIRONMENT "MDBX_PROBES=1;MDBX_GET_CACHED_DBNAME=test-get-cached-full;MDBX_GET_CACHED_TABLES=4;MDBX_GET_CACHED_DEEP=5;MDBX_GET_CACHED_ORDERS=5;MDBX_GET_CACHED_TIMEOUT_SEC=3600;MDBX_GET_CACHED_CASE2_TIMEOUT_SEC=20;MDBX_GET_CACHED_THREADS=0")
        endif()
        add_gtest_unit(t_txn-core reverse-insertions SUITE reverse_insertions LABELS "ut;ut.txn")
        add_gtest_unit(t_api-surface parameters SUITE ut_parameters LABELS "ut;ut.api")
        add_gtest_unit(t_api-surface tables-and-chk SUITE ut_tables_and_chk LABELS "ut;ut.api")
        add_gtest_unit(t_api-surface chk-verdicts SUITE chk_verdicts LABELS "ut;ut.api;ut.gc")
        add_gtest_unit(t_api-surface stat-info SUITE ut_stat_info LABELS "ut;ut.api;ut.gc")
        # The cached-cluster merged binary (the t_api-surface scheme).
        add_gtest_merged(t_api-cached SOURCES
            ut/api/cache-get.c++ ut/api/cursor-batch.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_api-cached api-cached-full TIMEOUT 60 LABELS "ut;ut.api;ut.heavy")
        add_gtest_unit(t_api-cached cursor-batch SUITE ut_cursor_batch LABELS "ut;ut.api;ut.cursor")
        add_gtest_unit(t_api-cached cache-get SUITE ut_cache_get LABELS "ut;ut.api;ut.txn")
        add_gtest_unit(t_api-surface transforms SUITE ut_transforms LABELS "ut;ut.api;ut.cxx")
        add_gtest_unit(t_api-gc defrag-cursors SUITE ut_defrag_cursors LABELS "ut;ut.api;ut.cursor")
        # The slice-cluster merged binary (the t_cxx-txn scheme above):
        # the purely in-memory units, no env is opened by any of them.
        add_gtest_merged(t_cxx-slice SOURCES
            ut/cxx/slice-view.c++ ut/cxx/buffer-extra.c++ ut/cxx/slice-pod.c++
            ut/cxx/buffer-clone-silo.c++ ut/cxx/buffer-empty-copy.c++ ut/cxx/buffer-aliasing.c++
            ut/cxx/buffer-null-source.c++
            ut/cxx/key-from.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_cxx-slice cxx-slice-full TIMEOUT 240 LABELS "ut;ut.cxx;ut.heavy")
        add_gtest_unit(t_cxx-slice slice-view SUITE ut_slice_view LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice key-from SUITE ut_key_from LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice buffer-clone-silo SUITE ut_buffer_clone_silo LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice buffer-empty-copy SUITE ut_buffer_empty_copy LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice buffer-extra SUITE ut_buffer_extra LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice buffer-aliasing SUITE ut_buffer_aliasing LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-slice buffer-null-source SUITE ut_buffer_null_source LABELS "ut;ut.cxx")
        add_gtest_unit(t_cxx-txn txn-metadata SUITE ut_txn_metadata LABELS "ut;ut.cxx;ut.txn")
        add_gtest_unit(t_api-surface env-params SUITE ut_env_params LABELS "ut;ut.api")
        add_gtest_unit(t_cxx-slice slice-pod SUITE ut_slice_pod LABELS "ut;ut.cxx")
        add_gtest_unit(t_txn-core txn-dataops SUITE ut_txn_dataops LABELS "ut;ut.txn")
        add_gtest_unit(t_cxx-txn transcoders-matrix SUITE ut_transcoders_matrix LABELS "ut;ut.cxx")
        add_gtest_unit(t_cursor-ops cursor-api SUITE cursor_api LABELS "ut;ut.cursor")
        add_gtest_unit(t_cursor-nav multi-page-nav SUITE ut_multi_page_nav LABELS "ut;ut.cursor")
        # standalone, not merged into t_cursor-ops/t_cursor-nav: the measuring
        # harness must be runnable in isolation to reproduce the CM| record
        # (named mechanics-measure.log by this ctest entry, the executable's
        # own name in a direct run) and to re-pin the committed golden
        # phase digests (docs/engineering/cursor-mechanics.md §9)
        add_ut(mechanics-measure SOURCE ut/cursor/mechanics-measure.c++)
        set_tests_properties(mechanics-measure PROPERTIES LABELS "ut;ut.cursor")
        # The in-test soft budget (tests/AGENTS.md, "Runtime budget and
        # timeouts"): without it the guard is a dead letter - the run-cell
        # default (CI_CTEST_TIMEOUT - 60) is far beyond this unit's hard
        # TIMEOUT, and the ctest kill would leave the database files behind
        # for hygiene-scan instead of the graceful matrix truncation. The
        # GTEST_RUNTIME_LIMIT shares of the heavy units, this one included,
        # are derived from the scaled TIMEOUTs in one place, the shared
        # mdbx_set_gtest_runtime_limit() helper (cmake/utils.cmake) that the
        # heavy-units loop at the bottom of this file calls.
        add_gtest_unit(t_cursor-nav key-comparators SUITE ut_key_comparators LABELS "ut;ut.cursor")
        add_gtest_unit(t_cursor-nav foliage-nav SUITE ut_foliage_nav LABELS "ut;ut.cursor")
        add_gtest_unit(t_cursor-nav foliage-dupfix SUITE ut_foliage_dupfix LABELS "ut;ut.cursor")
        add_gtest_unit(t_txn-core txn-park SUITE ut_txn_park LABELS "ut;ut.txn")
        add_gtest_unit(t_cursor-nav multivalue-nav SUITE ut_multivalue_nav LABELS "ut;ut.cursor")
        add_gtest_unit(t_api-surface env-maintenance SUITE ut_env_maintenance LABELS "ut;ut.api;ut.env")
        add_gtest_unit(t_cxx-txn put-flags SUITE ut_put_flags LABELS "ut;ut.cxx;ut.txn;ut.dbi")
        add_gtest_unit(t_cxx-txn estimate SUITE ut_estimate LABELS "ut;ut.cxx;ut.cursor")
        add_gtest_unit(t_api-surface value2key SUITE ut_value2key LABELS "ut;ut.api;ut.cxx")
        add_gtest_unit(t_dbi-core dbi-defer SUITE ut_dbi_defer LABELS "ut;ut.dbi")
        add_gtest_unit(t_cursor-ops cursor-multis SUITE ut_cursor_multis LABELS "ut;ut.cursor")
        add_gtest_unit(t_cursor-ops delete-after-tail SUITE delete_after_tail LABELS "ut;ut.cursor;ut.dbi")
        add_gtest_unit(t_cursor-ops delete-range-contracts SUITE delete_range_contracts LABELS "ut;ut.cursor;ut.dbi")
        if(MDBX_PROBES)
          # The transaction poisoning of the cut APIs: the FAULT sites of
          # cutoff_storey(), of cursor_del() and of tree_cutoff_twig() make a
          # cut fail before or after a deletion
          # (issue https://github.com/Mithril-mine/libmdbx-devel/issues/670).
          add_gtest_merged(t_cursor-probes SOURCES ut/cursor/cut-txn-error-probes.c++)
          # The whole-binary run of the cluster (the add_gtest_full() helper,
          # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
          # TIMEOUT is the sum of the cluster's per-unit manifest bases.
          add_gtest_full(t_cursor-probes cursor-probes-full TIMEOUT 30 PROBES LABELS "ut;ut.cursor;ut.heavy")
          # The unit drives the probe-bus through probe-ctl.h++, whose
          # declaration gates on MDBX_PROBES (the t_issues-probes-defs scheme).
          if(TARGET t_cursor-probes)
            target_compile_definitions(t_cursor-probes PRIVATE MDBX_PROBES)
          endif()
          add_gtest_unit(t_cursor-probes cut-txn-error SUITE cut_txn_error LABELS "ut;ut.cursor")
          set_property(TEST cut-txn-error APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
        endif()
        add_gtest_unit(t_api-surface cursor-contracts SUITE cursor_contracts LABELS "ut;ut.api;ut.cursor")
        add_gtest_unit(t_api-surface fluent-params SUITE ut_fluent_params LABELS "ut;ut.api;ut.env")
        add_gtest_unit(t_api-surface copy-ops SUITE ut_copy_ops LABELS "ut;ut.api;ut.env")
        add_gtest_unit(t_api-surface managed-lifecycle SUITE ut_managed_lifecycle LABELS "ut;ut.api;ut.cxx")
        add_gtest_unit(t_api-surface test-env-selftest SUITE test_env_selftest LABELS "ut;ut.api")
        add_gtest_unit(t_api-surface log-file-selftest SUITE log_file_selftest LABELS "ut;ut.api")
        # The support-primitives EINTR selftest stays standalone (the t_crash-safety
        # shape): it owns the process-global signal disposition and the ITIMER_REAL
        # timer of its process, so it must not share a binary with the other units.
        # The POSIX pipe legs skip themselves on Windows (the bodies gate on _WIN32),
        # the scaler contract runs everywhere.
        add_ut(support-eintr-selftest SOURCE ut/api/support-eintr-selftest.c++)
        set_tests_properties(support-eintr-selftest PROPERTIES LABELS "ut;ut.api")
        # The parent-death cascade selftest stays standalone (the crash-safety
        # shape): it forks children and re-executes its own binary for the
        # Windows victim role, and a unit that forks or self-execs must not
        # share a binary with the core. The Linux cascade leg skips on the
        # other POSIX targets (the probe-only residual), the race-probe leg
        # runs on every POSIX target, the Windows job leg runs on Windows -
        # the invariant and the legs' split are stated at tests/AGENTS.md,
        # `@anchor:framework-parent-death-cascade`.
        add_ut(parent-death-cascade SOURCE ut/api/parent-death-cascade.c++)
        set_tests_properties(parent-death-cascade PROPERTIES LABELS "ut;ut.api")
        add_gtest_unit(t_cxx-txn put-matrix SUITE ut_put_matrix LABELS "ut;ut.cxx;ut.txn;ut.dbi")
        add_gtest_unit(t_cxx-txn get-ex SUITE ut_get_ex LABELS "ut;ut.cxx;ut.txn")
        add_subdirectory(ut/issues)
        # The Windows reproducer pair
        # (https://github.com/Mithril-mine/libmdbx-devel/issues/549) merged into its own platform cluster, built and
        # registered on the Windows cells as well - out of the NOT WIN32
        # gate of the durability clusters below, where the two
        # registrations originally sat. The bodies gate themselves with
        # #ifdef _WIN32 and skip elsewhere, so the POSIX cells carry the
        # same skip evidence as before. The parent tests run everywhere,
        # durability-windows-full included (the engine fix landed; before
        # it the parents themselves were DISABLED, red-by-design - the
        # first Windows run kept every cell that executed them red,
        # CI run 51903696161, both reader legs of the two win-cxx-v145
        # cells failed at the observed MDBX_UNABLE_EXTEND_MAPSIZE
        # signature). The DISABLED_ marks name the child roles alone
        # (DISABLED_reader_role, DISABLED_opener): the roles are spawned by
        # their parents - the merged binary invoked directly with
        # --gtest_also_run_disabled_tests and the role's marker variable -
        # and are never ctest entries of their own; a standalone run
        # without the marker skips by the guard in the role's body.
        add_gtest_merged(t_durability-windows SOURCES
            ut/durability/windows-mmap-extent.c++ ut/durability/windows-lck-race.c++)
        # The whole-binary run of the cluster (the add_gtest_full() helper,
        # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
        # TIMEOUT is the sum of the cluster's per-unit manifest bases.
        add_gtest_full(t_durability-windows durability-windows-full TIMEOUT 960 LABELS "ut;ut.durability;ut.heavy")
        add_gtest_unit(t_durability-windows windows-mmap-extent SUITE windows_mmap_extent LABELS "ut;ut.durability")
        add_gtest_unit(t_durability-windows windows-lck-race SUITE windows_lck_race LABELS "ut;ut.durability")
        if(NOT WIN32)
          # The crash-family merged binary (the t_api-surface scheme of
          # issue https://github.com/Mithril-mine/libmdbx-devel/issues/656): the fork-victim + probe-arming family shares one
          # binary; lock-events joins it (the same fork+probe set). The
          # dead-writer recovery pair below stays out of it: a crash/fault
          # family must not share a binary with the plain recovery matrices.
          add_gtest_merged(t_durability-crash SOURCES
              ut/durability/crash-storm.c++ ut/durability/crash-windows.c++
              ut/durability/lock-events.c++)
          # The whole-binary run of the cluster (the add_gtest_full() helper,
          # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
          # TIMEOUT is the sum of the cluster's per-unit manifest bases.
          add_gtest_full(t_durability-crash durability-crash-full TIMEOUT 240 PROBES LABELS "ut;ut.durability;ut.heavy")
          if(MDBX_PROBES)
            # Same as t_get-cached: C++ test TUs do not see the internal
            # config-cmake.h define, and the crash_storm/crash_windows
            # scenarios compile their bodies only under it (without it the
            # binary carries their disabled_without_probes skip stubs alone;
            # lock-events reads the probe availability at runtime).
            if(TARGET t_durability-crash)
              # no target without GoogleTest (the requested C++ standard below
              # its minimum)
              target_compile_definitions(t_durability-crash PRIVATE MDBX_PROBES)
            endif()
          endif()
          add_gtest_unit(t_durability-crash crash-storm SUITE crash_storm LABELS "ut;ut.durability")
          if(MDBX_PROBES)
            # APPEND: the exported MDBX_TEST_TIMEOUT_SCALE must survive (the
            # crash-storm block of the former ut/durability/CMakeLists.txt).
            set_property(TEST crash-storm APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
          endif()
          add_gtest_unit(t_durability-crash crash-windows SUITE crash_windows LABELS "ut;ut.durability")
          if(MDBX_PROBES)
            set_property(TEST crash-windows APPEND PROPERTY
              ENVIRONMENT "MDBX_PROBES=1")
          endif()
          # The dead-writer recovery matrix: the locking flavor is read at
          # runtime through mdbx_tst_config_locking_scheme(), without config
          # includes. The dead-owner unit also carries the dead-owner
          # handling of the FUTEX locking flavor
          # (https://github.com/Mithril-mine/libmdbx-devel/issues/565):
          # a resurrected child holding the write lock is never stolen from
          # while the parent waits, and the parent's try-lock answers
          # MDBX_BUSY at once; a leftover word naming the current pid is
          # reclaimed by the first acquisition; a dead foreign holder's word
          # only after two liveness probes; the leftover of a re-used pid is
          # healed at the successor's open; the try-lock behind a sibling
          # thread is prompt; a forked child writes with a stamp of its own;
          # the release-wake reaches a waiter of an unrelated process; a
          # blocking acquisition waits for a sibling thread's word. Those
          # cases skip on the other flavors. (The sibling's open that leaves
          # the live holder's word alone needs two environments in one
          # process, i.e. MDBX_DBG_LEGACY_MULTIOPEN chosen before the
          # process' first open: that case lives in the lck-livepid-legacy
          # unit below.)
          # The recovery merged binary (the t_durability-crash scheme
          # above): the fork-based dead-writer matrix, the corners of the
          # POSIX-2001 mutexes' owners and the lck
          # deprivation - no probe arming, kept out of the crash family.
          add_gtest_merged(t_durability-recovery SOURCES
              ut/durability/dead-owner.c++ ut/durability/lck-less.c++
              ut/durability/posix2001-owner.c++)
          # The whole-binary run of the cluster (the add_gtest_full() helper,
          # issue https://github.com/Mithril-mine/libmdbx-devel/issues/798); the
          # TIMEOUT is the sum of the cluster's per-unit manifest bases.
          add_gtest_full(t_durability-recovery durability-recovery-full TIMEOUT 180 LABELS "ut;ut.durability;ut.heavy")
          add_gtest_unit(t_durability-recovery dead-owner SUITE dead_owner LABELS "ut;ut.durability")
          # The path of the binary for the release-wake case, which starts a
          # second copy of it as the holder of the write lock (the way
          # geometry-mapping-gh0315 re-executes itself): executable_dir() has no
          # fallback where the own path is unknown.
          if(TARGET t_durability-recovery)
            set_property(TEST dead-owner APPEND PROPERTY
              ENVIRONMENT "MDBX_TEST_DEAD_OWNER_SELF=$<TARGET_FILE:t_durability-recovery>")
          endif()
          # The lck-less read-only guarantees matrix (https://github.com/Mithril-mine/libmdbx-devel/issues/564 cluster E1, the
          # https://github.com/Mithril-mine/libmdbx-devel/issues/401 documented state): POSIX-only (the chmod(2) technique on the
          # lck file), root-gated in the test body.
          add_gtest_unit(t_durability-recovery lck-less SUITE lck_less LABELS "ut;ut.durability")
          # The owners of the POSIX-2001 mutexes, for the builds with this
          # locking: the linux-lock-2001-* cells of tests/ci/config.json.
          # Its cases with a forced answer read the probe bus at runtime.
          add_gtest_unit(t_durability-recovery posix2001-owner SUITE posix2001_owner LABELS "ut;ut.durability")
          if(MDBX_PROBES)
            set_property(TEST posix2001-owner APPEND PROPERTY
              ENVIRONMENT "MDBX_PROBES=1")
          endif()
          # The lock-events smoke (the https://github.com/Mithril-mine/libmdbx-devel/issues/562 follow-up): the call-time ordering
          # capture of the write-lock lifecycle via the ipclock_* probe sites,
          # with the same fork-based multi-process choreography; the probe
          # availability is read at runtime (mdbx_tst_probes_active(), the
          # ENVIRONMENT below activates the registry).
          add_gtest_unit(t_durability-crash lock-events SUITE lock_events LABELS "ut;ut.durability")
          if(MDBX_PROBES)
            set_property(TEST lock-events APPEND PROPERTY
              ENVIRONMENT "MDBX_PROBES=1")
          endif()
        endif()
      endif()
      # The I/O-budget characterization (the issue 1015 methodology, the
      # budgets of docs/engineering/io-durability.md and its test recipe):
      # per durability mode, the sync-class syscall counts of the osal
      # probe sites and the pgop deltas against the reference workload R.
      # Platform coverage (stage 2): Linux/Android run the Linux table
      # (the Android cells are build-only except the
      # android-r30-x86-64-emu pilot - the compile is proven there, the
      # pins await a runnable cell); macOS runs the Apple table
      # (strict; judged by the macos cells of the fast scope); Windows
      # runs the Windows leg (registered on WIN32; judged by the win
      # cells; EXCLUSIVE-fastpath deferred to stage 3). The strict
      # table pins the DEFAULT build of each platform (AVOID_MSYNC=0,
      # jolt=0, PGOP_STAT=1 on Linux/Android; the Apple defaults; the
      # win defaults) - non-default builds skip or unregister per the
      # gates (below and in the unit). Option-gated (the
      # coverage-honesty shape): MDBX_ENABLE_PGOP_STAT=OFF builds carry
      # half of the strict rows against a structurally inert counter
      # channel (lck_setup_locked() (src/lck.c) presets wops from
      # MDBX_ENABLE_PGOP_STAT), so
      # the PGOP=OFF cells do not register the unit at all - its coverage
      # is the PGOP=ON cells, which the nightly option matrix names; the
      # probe channel
      # additionally needs the bus built in and activated, read at
      # runtime (mdbx_tst_probes_active(), like lock-events above),
      # skipping with a reason otherwise (coverage honesty).
      if((CMAKE_SYSTEM_NAME MATCHES "Linux|Android" OR APPLE OR WIN32) AND MDBX_ENABLE_PGOP_STAT)
        add_ut(io-budget SOURCE ut/durability/io-budget.c++ LABELS "ut;ut.durability")
        if(MDBX_PROBES)
          set_property(TEST io-budget APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
        endif()
      endif()
      add_gtest_unit(t_api-surface hex-base64-base58 SUITE hex_base64_base58 LABELS "ut;ut.api")
    endif()
  endif()

  # Golden characterization tests for the src/tools CLI utilities
  # Deterministic: fixtures come from the checked-in base.dump stream + fixed
  # geometry, no stochastic runs. Runner: tests/ut/tools/golden_runner.py;
  # goldens are committed next to it.
  if(UNIX AND MDBX_BUILD_TOOLS)
    set(UT_TOOLS_RUNNER "${CMAKE_CURRENT_SOURCE_DIR}/ut/tools/golden_runner.py")
    foreach(UT_TOOL chk copy defrag drop dump load stat)
      add_test(NAME golden-${UT_TOOL}
               COMMAND python3 ${UT_TOOLS_RUNNER} ${UT_TOOL} $<TARGET_FILE:mdbx_${UT_TOOL}>
                       "${MDBX_OUTPUT_DIR}/tools-golden/${UT_TOOL}")
      set_tests_properties(golden-${UT_TOOL} PROPERTIES LABELS "ut;ut.tools" TIMEOUT 300)
    endforeach()
    # The matcher behind the goldens' line markers ("..." block wildcard and
    # "~ " pattern lines, see the golden_runner.py header): guards both the
    # semantics and the diagnostics of the allowance mechanism itself.
    add_test(NAME golden-matcher
             COMMAND python3 ${UT_TOOLS_RUNNER} --selftest)
    set_tests_properties(golden-matcher PROPERTIES LABELS "ut;ut.tools" TIMEOUT 30)
    # The level-1 external observer of the io-budget unit (the strace totals
    # tier of the io-durability.md counting tools): runs the
    # io-budget unit's binary under strace -c and compares the process-total
    # sync-class syscall counts against the driver's own table (the
    # reconciled engine budget). Gated on strace's presence; the traced run
    # disables the unit's cost/perf scenes (strace distorts timing) through
    # the driver.
    find_program(STRACE_EXECUTABLE strace)
    if(CMAKE_SYSTEM_NAME MATCHES "Linux" AND MDBX_BUILD_CXX AND STRACE_EXECUTABLE AND TARGET t_io-budget)
      # the traced unit gets its own working directory: a parallel ctest
      # runs the plain io-budget next to it, and the two copies must not
      # share the database files of one directory (the env_files_guard
      # removes the files per exit path, but the scenarios run
      # concurrently, not one after another)
      file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/io-budget-strace-scratch")
      add_test(NAME io-budget-strace
               COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/ut/tools/io_budget_strace.py"
                       $<TARGET_FILE:t_io-budget>)
      # SKIP_RETURN_CODE 77: portable to the project's CMake minimum (the
      # SKIP_REGULAR_EXPRESSION shape needs CMake >= 3.16); the driver's
      # skip() exits 77, real failures exit 1
      set_tests_properties(io-budget-strace PROPERTIES LABELS "ut;ut.durability" TIMEOUT 120
                                                       WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/io-budget-strace-scratch"
                                                       SKIP_RETURN_CODE 77)
      set_property(TEST io-budget-strace APPEND PROPERTY ENVIRONMENT "MDBX_TST_UNIT_NAME=io-budget-strace")
      if(MDBX_PROBES)
        # the traced unit must verify its probe-class rows under strace too:
        # without the activation the summaries print "(probes-skip)" and the
        # driver fails on the coverage-honesty violation
        set_property(TEST io-budget-strace APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
      endif()
    endif()
    # The SIGINT-exit-code contract of mdbx_chk (the chk-interrupt-exit-code
    # suite test, see the URL in tests/ut/tools/chk-exit.c++): a SIGINT
    # delivered while mdbx_env_chk() traverses must exit 5 (EXIT_INTERRUPTED),
    # not the pre-fix 3 (EXIT_FAILURE_MDBX); the clean run of the same database
    # is the negative control (usage errors also exit 5). fork+exec of the
    # tool binary, so it requires both UNIX and the tools. Its own binary,
    # and only with the C++ API built: the unit owns its environment through
    # the C++ API, and the cells built without it do not carry it.
    if(MDBX_BUILD_CXX)
      add_ut(chk-exit SOURCE ut/tools/chk-exit.c++)
      set_tests_properties(chk-exit PROPERTIES LABELS "ut;ut.tools")
      set_property(TEST chk-exit APPEND PROPERTY ENVIRONMENT "MDBX_TOOL_CHK=$<TARGET_FILE:mdbx_chk>")
    endif()

    # The roundtrip-fuzz unit forks and execs external tool binaries
    # identified purely by environment variables.
    add_gtest_merged(t_tools-cli SOURCES
        ut/tools/roundtrip-fuzz.c++)
    # The whole-binary run of the cluster (the add_gtest_full() helper, issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/798); the TIMEOUT
    # is the sum of the cluster's per-unit manifest bases.
    add_gtest_full(t_tools-cli tools-cli-full TIMEOUT 120 LABELS "ut;ut.tools;ut.heavy")

    # The deterministic dump/load/copy round-trip family (https://github.com/Mithril-mine/libmdbx-devel/issues/552): a
    # shape x seed matrix feeding byte-exact scans of the reloaded and copied
    # databases, with the dump->load leg through real stdin/stdout pipes where
    # load-nul-byte-silent-truncation lived. POSIX-only (pipes and fork); the
    # tools are passed to the test via the environment, the gh0485 pattern.
    add_gtest_unit(t_tools-cli roundtrip-fuzz SUITE roundtrip_fuzz LABELS "ut;ut.tools")
    # APPEND (not the parent's ENVIRONMENT overwriting set): the tool paths
    # join the ASAN options and the timeout-scale factor add_gtest_unit
    # appended, instead of dropping them.
    set_property(TEST roundtrip-fuzz APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>;MDBX_TOOL_COPY=$<TARGET_FILE:mdbx_copy>")
  endif()

  # MDBX_ATTRIBUTE_NO_SANITIZE_ADDRESS must pick a compiler-specific spelling
  # under __SANITIZE_ADDRESS__ (__declspec for MSVC, __attribute__ for
  # GCC/Clang). Preprocessor-only regression; runs on any UNIX
  # host with a C compiler available.
  if(UNIX AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME check-asan-macro
             COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/check-asan-macro.sh)
    set_tests_properties(check-asan-macro PROPERTIES LABELS "ut;ut.api" TIMEOUT 60)
  endif()

endif()

# Scale the registered tests' TIMEOUTs by the platform/configuration factor
# and, when the memcheck runs are enabled, by the valgrind factor (the smoke
# chains, the tools' golden-runners, the hygiene/probes - the ones that bypass
# the add_gtest() resolution; see cmake/utils.cmake).
mdbx_scale_dir_test_timeouts()

# The in-test soft budgets of the heavy units (tests/AGENTS.md, "Test
# timeouts", "Runtime budget and timeouts"): derived here - after
# mdbx_scale_dir_test_timeouts() - by the shared helper (cmake/utils.cmake),
# the 3/4 share of the final TIMEOUT (at the reference scale the values are
# 450, 180, 90, 67, 450 and 22; issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/730). A guarded
# registration leaves its entry absent (get-cached-full - only with the target
# built; the merged-binary units - absent on win32 with a C++ standard below
# 17), and an absent entry has nothing to configure.
# `rkl-full` is deliberately absent: its source (`tests/ut/details/details_rkl.c++`)
# carries no runtime-limit guard. The stub path of add_gtest_unit() (GoogleTest
# unavailable, or the requested standard below its minimum) registers an echo
# entry with the unit's name and a TIMEOUT - the helper sets the limit on it
# too, inertly: the echo command ignores the environment.
# `chk-exit` joins for the dead-letter cure its guard needs: the unit opens
# with the RUNTIME_LIMIT skip (tests/ut/tools/chk-exit.c++), and a guard
# without a configured limit is a dead letter - ci_runtime_limiter.is_timeout()
# stays false forever and the hard timeout kills a runaway instead
# (tests/AGENTS.md, "Runtime budget and timeouts"). The same cure the
# ro-txn-corrupted-under-commit-gh0380 unit needed a manual registration-site
# export for ([PR 1200](https://github.com/Mithril-mine/libmdbx-devel/pull/1200),
# bfac28f43) - a subdirectory registration the helper cannot see; chk-exit is
# registered in this file, so the shared helper serves it. The share derives
# from the manifest base (chk-exit=150) through the x42 valgrind lift: 4725 on
# a valgrind-bearing configure against the 48.5s solo memcheck wall (the
# valgrind relief of
# [issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)),
# 112 where no valgrind lifts the TIMEOUT - the skip fires on a runaway only.
# The scheduled gate needs no repeat here: the helper exports nothing with
# MDBX_TEST_GTEST_RUNTIME_LIMITS off - a scheduled run never skips
# (tests/AGENTS.md, the coverage-honesty budget-bearing rule).
foreach(mdbx_runtime_limit_name IN ITEMS chk-exit cursor-closing doubtless-positioning
                                         crunched-delete distance-scroll-distribute
                                         get-cached-full mechanics-measure)
  mdbx_set_gtest_runtime_limit(${mdbx_runtime_limit_name})
endforeach()
