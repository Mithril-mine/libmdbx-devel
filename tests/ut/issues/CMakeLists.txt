# The primary corpus: unconditional tests in the strict issue-number order.
add_ut(nested-spill-abort-gh0010 SOURCE "issue_gh0010.c++" LABELS "ut;ut.issues")
add_ut(txn-lifecycle-stress-gh0011 SOURCE "issue_gh0011.c++" LABELS "ut;ut.issues")
add_ut(subtree-root-corrupt-gh0017 SOURCE "issue_gh0017.c++" LABELS "ut;ut.issues")
add_ut(try-insert-bool-gh0023 SOURCE "issue_gh0023.c++" LABELS "ut;ut.issues")
add_ut(buffer-move-assign-gh0024 SOURCE "issue_gh0024.c++" LABELS "ut;ut.issues")
add_ut(buffer-empty-append-gh0025 SOURCE "issue_gh0025.c++" LABELS "ut;ut.issues")
add_ut(u16string-length-gh0026 SOURCE "issue_gh0026.c++" LABELS "ut;ut.issues")
add_ut(safe-middle-overflow-gh0028 SOURCE "issue_gh0028.c++" LABELS "ut;ut.issues")
add_ut(validation-flag-roundtrip-gh0030 SOURCE "issue_gh0030.c++" LABELS "ut;ut.issues")
add_ut(distribute-invalid-args-gh0033 SOURCE "issue_gh0033.c++" LABELS "ut;ut.issues")
add_ut(replace-alias-cursor-gh0056 SOURCE "issue_gh0056.c++" LABELS "ut;ut.issues")
add_ut(node-offset-upper-gh0057 SOURCE "issue_gh0057.c++" LABELS "ut;ut.issues")
add_ut(managed-dtor-lifetime-gh0060 SOURCE "issue_gh0060.c++" LABELS "ut;ut.issues")
add_ut(tree-height-bounds-gh0063 SOURCE "issue_gh0063.c++" LABELS "ut;ut.issues")
add_ut(empty-commit-noop-gh0064 SOURCE "issue_gh0064.c++" LABELS "ut;ut.issues")
add_ut(writemap-nosync-flush-gh0065 SOURCE "issue_gh0065.c++" LABELS "ut;ut.issues")
add_ut(append-positioning-gh0066 SOURCE "issue_gh0066.c++" LABELS "ut;ut.issues")
add_ut(count-legacy-size-gh0068 SOURCE "issue_gh0068.c++" LABELS "ut;ut.issues")
add_ut(gc-handle-guard-gh0069 SOURCE "issue_gh0069.c++" LABELS "ut;ut.issues")
add_ut(zero-element-size-gh0073 SOURCE "issue_gh0073.c++" LABELS "ut;ut.issues")
add_ut(cyclic-branch-drop-gh0074 SOURCE "issue_gh0074.c++" LABELS "ut;ut.issues")
add_ut(estimate-zero-pages-gh0075 SOURCE "issue_gh0075.c++" LABELS "ut;ut.issues")
add_ut(txn-slicing-gh0077 SOURCE "issue_gh0077.c++" LABELS "ut;ut.issues")
add_ut(buffer-assign-noexcept-gh0078 SOURCE "issue_gh0078.c++" LABELS "ut;ut.issues")
add_ut(rdt-length-clamp-gh0079 SOURCE "issue_gh0079.c++" LABELS "ut;ut.issues")
add_ut(defrag-shared-page-gh0082 SOURCE "issue_gh0082.c++" LABELS "ut;ut.issues")
add_ut(gc-duplicate-page-gh0083 SOURCE "issue_gh0083.c++" LABELS "ut;ut.issues")
add_ut(dup-cursor-fulldepth-gh0084 SOURCE "issue_gh0084.c++" LABELS "ut;ut.issues")
add_ut(deepness-clamp-gh0085 SOURCE "issue_gh0085.c++" LABELS "ut;ut.issues")
add_ut(estimate-distance-sign-gh0086 SOURCE "issue_gh0086.c++" LABELS "ut;ut.issues")
add_ut(json-int-zero-gh0087 SOURCE "issue_gh0087.c++" LABELS "ut;ut.issues")
add_ut(gc-info-visitor-gh0088 SOURCE "issue_gh0088.c++" LABELS "ut;ut.issues")
add_ut(checkpoint-keeps-handle-gh0089 SOURCE "issue_gh0089.c++" LABELS "ut;ut.issues")
add_ut(erase-literal-overload-gh0090 SOURCE "issue_gh0090.c++" LABELS "ut;ut.issues")
add_ut(nested-child-refusal-gh0092 SOURCE "issue_gh0092.c++" LABELS "ut;ut.issues")
add_ut(chk-tables-reset-gh0093 SOURCE "issue_gh0093.c++" LABELS "ut;ut.issues")
add_ut(buffer-self-storage-gh0094 SOURCE "issue_gh0094.c++" LABELS "ut;ut.issues")
add_ut(backlog-error-message-gh0096 SOURCE "issue_gh0096.c++" LABELS "ut;ut.issues")
add_ut(txn-read-contract-gh0097 SOURCE "issue_gh0097.c++" LABELS "ut;ut.issues")
add_ut(lookup-scan-results-gh0098 SOURCE "issue_gh0098.c++" LABELS "ut;ut.issues")
add_ut(buffer-alloc-contract-gh0099 SOURCE "issue_gh0099.c++" LABELS "ut;ut.issues")
add_ut(templates-compile-gh0100 SOURCE "issue_gh0100.c++" LABELS "ut;ut.issues")
add_ut(overload-resolution-gh0101 SOURCE "issue_gh0101.c++" LABELS "ut;ut.issues")
add_ut(non-error-results-gh0102 SOURCE "issue_gh0102.c++" LABELS "ut;ut.issues")
add_ut(nested-rollback-gh0103 SOURCE "issue_gh0103.c++" LABELS "ut;ut.issues")
add_ut(txn-park-gh0104 SOURCE "issue_gh0104.c++" LABELS "ut;ut.issues")
add_ut(txn-park-clone2-gh0104 SOURCE "issue_gh0104_clone2.c++" LABELS "ut;ut.issues")
add_ut(dbi-rename-stale-gh0106 SOURCE "issue_gh0106.c++" LABELS "ut;ut.issues")
add_ut(stat-summary-scan-gh0108 SOURCE "issue_gh0108.c++" LABELS "ut;ut.issues")
add_ut(copy-dest-safety-gh0112 SOURCE "issue_gh0112.c++" LABELS "ut;ut.issues")
add_ut(warmup-gc-limit-gh0114 SOURCE "issue_gh0114.c++" LABELS "ut;ut.issues")
add_ut(nofmt-log-truncation-gh0116 SOURCE "issue_gh0116.c++" LABELS "ut;ut.issues")
add_ut(writemap-dirty-counters-gh0117 SOURCE "issue_gh0117.c++" LABELS "ut;ut.issues")
add_ut(resize-with-reader-gh0154 SOURCE "issue_gh0154.c++" LABELS "ut;ut.issues")
add_ut(shrink-retry-option-gh0170 SOURCE "issue_gh0170.c++" LABELS "ut;ut.issues")
add_ut(deferred-shrink-converge-gh0173 SOURCE "issue_gh0173.c++" LABELS "ut;ut.issues")
add_ut(subpage-offset-upper-gh0176 SOURCE "issue_gh0176.c++" LABELS "ut;ut.issues")
add_ut(exclusive-durable-iopath-gh0179 SOURCE "issue_gh0179.c++" LABELS "ut;ut.issues")
add_ut(weak-checkpoint-open-gh0182 SOURCE "issue_gh0182.c++" LABELS "ut;ut.issues")
add_ut(repeated-delete-tail-gh0301 SOURCE "issue_gh0301.c++" LABELS "ut;ut.issues")
add_ut(stale-subtree-record-gh0304 SOURCE "issue_gh0304.c++" LABELS "ut;ut.issues")
add_ut(pair-equal-miss-gh0305 SOURCE "issue_gh0305.c++" LABELS "ut;ut.issues")
add_ut(defrag-dirty-txn-gh0306 SOURCE "issue_gh0306.c++" LABELS "ut;ut.issues")
add_ut(rename-abort-restore-gh0307 SOURCE "issue_gh0307.c++" LABELS "ut;ut.issues")
add_ut(range-delete-semantics-gh0311 SOURCE "issue_gh0311.c++" LABELS "ut;ut.issues")
add_ut(chk-callback-error-gh0314 SOURCE "issue_gh0314.c++" LABELS "ut;ut.issues")
add_ut(geometry-mapping-gh0315 SOURCE "issue_gh0315.c++" LABELS "ut;ut.issues")
if(TARGET t_geometry-mapping-gh0315)
  # the test re-runs its own executable as a child process; no target without GoogleTest
  set_property(TEST geometry-mapping-gh0315 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_GH315_SELF=$<TARGET_FILE:t_geometry-mapping-gh0315>")
endif()
add_ut(options-flags-roundtrip-gh0318 SOURCE "issue_gh0318.c++" LABELS "ut;ut.issues")
add_ut(api-contract-gh0319 SOURCE "issue_gh0319.c++" LABELS "ut;ut.issues")
add_ut(dupsort-seek-value-gh0378 SOURCE "issue_gh0378.c++" LABELS "ut;ut.issues")
if(NOT WIN32 AND NOT APPLE)
  # the pwrite-family wrapping requires the GNU ld --wrap feature
  add_ut(commit-write-error-gh0321 SOURCE "issue_gh0321.c++" LIBRARY mdbx-static LABELS "ut;ut.issues")
  if(TARGET t_commit-write-error-gh0321)
    # no target without GoogleTest (the requested C++ standard below its
    # minimum)
    target_compile_definitions(t_commit-write-error-gh0321 PRIVATE MDBX_TEST_PWRITE_WRAP=1)
    target_link_options(t_commit-write-error-gh0321 PRIVATE "-Wl,--wrap=pwrite" "-Wl,--wrap=pwrite64" "-Wl,--wrap=pwritev"
                        "-Wl,--wrap=pwritev64")
  endif()
endif()
add_ut(mapsize-fail-ro-gh0334 SOURCE "issue_gh0334.c++" LABELS "ut;ut.issues")
if(TARGET t_mapsize-fail-ro-gh0334)
  # the test re-runs its own executable as a child process; no target without GoogleTest
  set_property(TEST mapsize-fail-ro-gh0334 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_GH334_SELF=$<TARGET_FILE:t_mapsize-fail-ro-gh0334>")
endif()
add_ut(envinfo-mode-gh0338 SOURCE "issue_gh0338.c++" LABELS "ut;ut.issues")
add_ut(enumerate-tables-race-gh0341 SOURCE "issue_gh0341.c++" LABELS "ut;ut.issues")
add_ut(nested-spill-lookup-gh0342 SOURCE "issue_gh0342.c++" LABELS "ut;ut.issues")
add_ut(env-delete-orphan-gh0345 SOURCE "issue_gh0345.c++" LABELS "ut;ut.issues")
add_ut(dupset-reduce-set-gh0388 SOURCE "issue_gh0388.c++" LABELS "ut;ut.issues")
add_ut(zero-length-replace-gh0444 SOURCE "issue_gh0444.c++" LABELS "ut;ut.issues")
add_ut(copy-onto-self-gh0450 SOURCE "issue_gh0450.c++" LABELS "ut;ut.issues")
add_ut(distance-fulldepth-dupset-gh0453 SOURCE "issue_gh0453.c++" LABELS "ut;ut.issues")
add_ut(dupset-height-seek-gh0454 SOURCE "issue_gh0454.c++" LABELS "ut;ut.issues")
add_ut(put-current-dangling-gh0485 SOURCE "issue_gh0485_put_dangling_cursor.c++" LABELS "ut;ut.issues")
add_ut(sync-bytes-threshold-gh0485 SOURCE "issue_gh0485_sync_bytes_range.c++" LABELS "ut;ut.issues")
add_ut(pagesize-probe-meta0-gh0485 SOURCE "issue_gh0485_open_damaged_meta0.c++" LABELS "ut;ut.issues")
add_ut(depthmask-height-gh0485 SOURCE "issue_gh0485_depthmask_height.c++" LABELS "ut;ut.issues")
add_ut(open-stderr-quiet-gh0535 SOURCE "issue_gh0535.c++" LABELS "ut;ut.issues")
if(TARGET t_open-stderr-quiet-gh0535)
  # the test distinguishes debug builds (they dump meta-page diagnostics at
  # the NOTICE level on every open, beyond the issue's scope) from release
  # ones, where a routine open must keep stderr completely quiet
  target_compile_definitions(t_open-stderr-quiet-gh0535 PRIVATE "MDBX_DEBUG_FOR_TEST=${MDBX_DEBUG}")
endif()
add_ut(stale-grow-request-gh0592 SOURCE "issue_gh0592.c++" LABELS "ut;ut.issues")
add_ut(defrag-goal-edge-gh0600 SOURCE "issue_gh0600.c++" LABELS "ut;ut.issues")
add_ut(retired-pages-reserve-gh0605 SOURCE "issue_gh0605.c++" LABELS "ut;ut.issues")
add_ut(defrag-no-progress-gh0614 SOURCE "issue_gh0614.c++" LABELS "ut;ut.issues")
add_ut(gc-list-walk-gh0619 SOURCE "issue_gh0619.c++" LABELS "ut;ut.issues")

# load-nul-byte-silent-truncation/load-purge-multitable-trailing-main of #485 need the dump/load tool binaries (the gh0070 pattern).
if(MDBX_BUILD_TOOLS)
  add_ut(load-nul-line-gh0485 SOURCE "issue_gh0485_load_nul_line.c++" LABELS "ut;ut.issues")
  set_tests_properties(load-nul-line-gh0485 PROPERTIES ENVIRONMENT "MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
  add_ut(load-purge-multitable-gh0485 SOURCE "issue_gh0485_load_purge_multitable.c++" LABELS "ut;ut.issues")
  set_tests_properties(
    load-purge-multitable-gh0485
    PROPERTIES ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
endif()

# Platform-gated tests: Windows-only cases in the if-branch,
# POSIX-only ones in the else-branch (numeric order within each).
if(WIN32)
  if(MDBX_PROBES)
    # issue #170: Windows-only throttling of the datafile-shrink attempts,
    # observed through the probe-bus (dxb_shrink_throttled / dxb_shrink_attempt).
    # The test includes only the public mdbx.h++ (the probe-bus is reached via
    # the exported mdbx_probe_ctl()), so it reuses the shared test PCH; the
    # MDBX_PROBES=1 environment enables the probe-bus at runtime, not via a
    # per-target compile definition, so the PCH flags still match.
    add_ut(shrink-retry-throttle-gh0170 SOURCE "issue_gh0170_throttle.c++" LABELS "ut;ut.issues")
    set_tests_properties(shrink-retry-throttle-gh0170 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  endif()
  # issue #217: the shrink throttle must not rate-limit non-doomed shrinks
  # (single-process / MDBX_EXCLUSIVE), and a shrink must be deferred while a
  # FOREIGN process (spawned child) holds a read transaction. Plain Windows
  # test: no probe-bus dependency, so the regular Windows CI cells run it.
  add_ut(shrink-throttle-scope-gh0217 SOURCE "issue_gh0217.c++" LABELS "ut;ut.issues")
  add_ut(env-delete-unused-gh0336 SOURCE "issue_gh0336.c++" LABELS "ut;ut.issues")
else()
  add_ut(rthc-lckless-dtor-gh0016 SOURCE "issue_gh0016.c++" LABELS "ut;ut.issues")
  add_ut(overwrite-live-dest-gh0058 SOURCE "issue_gh0058.c++" LABELS "ut;ut.issues")
  add_ut(second-open-locks-gh0059 SOURCE "issue_gh0059.c++" LABELS "ut;ut.issues")
  # On Windows the environment keeps the lower region of the lock file (up to rdt_length) byte-range locked while open,
  # so no second handle in the process can write there and cached_oldest_txnid is not externally tamper-able.
  add_ut(cached-oldest-clamp-gh0081 SOURCE "issue_gh0081.c++" LABELS "ut;ut.issues")
  add_ut(open-names-flags-gh0107 SOURCE "issue_gh0107.c++" LABELS "ut;ut.issues")
  add_ut(compacting-copy-hang-gh0171 SOURCE "issue_gh0171.c++" LABELS "ut;ut.issues")
  add_ut(locking2001-recovery-gh0201 SOURCE "issue_gh0201_locking2001.c++" LABELS "ut;ut.issues")
  add_ut(compact-copy-pipe-gh0309 SOURCE "issue_gh0309.c++" LABELS "ut;ut.issues")
  add_ut(copy-fd-limit-gh0310 SOURCE "issue_gh0310.c++" LABELS "ut;ut.issues")
  add_ut(lckless-ro-txn-gh0316 SOURCE "issue_gh0316.c++" LABELS "ut;ut.issues")
  add_ut(env-open-contention-gh0317 SOURCE "issue_gh0317.c++" LABELS "ut;ut.issues")
  add_ut(fork-mutex-child-gh0324 SOURCE "issue_gh0324.c++" LABELS "ut;ut.issues")
  add_ut(killed-writer-recovery-gh0328 SOURCE "issue_gh0328.c++" LABELS "ut;ut.issues")
  add_ut(fork-env-locks-gh0329 SOURCE "issue_gh0329.c++" LABELS "ut;ut.issues")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MDBX_DISABLE_GNU_SOURCE)
    # mounts a ramfs in an unprivileged user namespace; without _GNU_SOURCE glibc
    # hides FALLOC_FL_KEEP_SIZE, so libmdbx keeps the posix_fallocate() path there
    add_ut(copy-no-fallocate-gh0330 SOURCE "issue_gh0330.c++" LABELS "ut;ut.issues")
  endif()
  add_ut(copy-create-mode-gh0331 SOURCE "issue_gh0331.c++" LABELS "ut;ut.issues")
  add_ut(sysraminfo-memunit-gh0339 SOURCE "issue_gh0339.c++" LABELS "ut;ut.issues")
  if(MDBX_BUILD_SHARED_LIBRARY)
    # txn-release-all-cursors-export-gap of #485: the legacy inline API must keep its exported
    # non-inline fallback in the shared library (dlsym-visible).
    add_ut(release-cursors-export-gh0485 SOURCE "issue_gh0485_release_cursors_export.c++" LABELS "ut;ut.issues")
    set_tests_properties(release-cursors-export-gh0485
                         PROPERTIES ENVIRONMENT "MDBX_LIB_PATH=$<TARGET_FILE:mdbx>")
  endif()
endif()

# Tests requiring the probe-bus (built with MDBX_PROBES=ON).
if(MDBX_PROBES)
  if(MDBX_BUILD_TOOLS AND NOT WIN32)
    # stat-readers-lckless-exit-codes of #485: the real mdbx_stat under the dual probe-bus fault
    # (lck_setup_eacces + fs_rdonly_flag) opens without-lck, so the reader
    # table is reported absent; the informational outcome must not fail.
    # POSIX-only: both fault sites live in the POSIX osal.
    add_ut(stat-readers-lckless-gh0485 SOURCE "issue_gh0485_stat_readers_lckless.c++" LABELS "ut;ut.issues")
    set_tests_properties(stat-readers-lckless-gh0485 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  endif()
  add_ut(nested-loose-count-gh0067 SOURCE "issue_gh0067.c++" LABELS "ut;ut.issues")
  set_tests_properties(nested-loose-count-gh0067 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(nested-rollback-restart-gh0103 SOURCE "issue_gh0103_restart.c++" LABELS "ut;ut.issues")
  set_tests_properties(nested-rollback-restart-gh0103 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(txn-park-clone-gh0104 SOURCE "issue_gh0104_clone.c++" LABELS "ut;ut.issues")
  set_tests_properties(txn-park-clone-gh0104 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(stub-write-errors-gh0203 SOURCE "issue_gh0203.c++" LABELS "ut;ut.issues")
  set_tests_properties(stub-write-errors-gh0203 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  # gh0182 also carries the lckless tests of issue #215 (the issue #485
  # tails): they drive the probe-bus through the testing API and self-skip
  # at runtime when the build has no probes (tests/AGENTS.md §8); the
  # environment still activates the registry for the probe-bus builds.
  set_tests_properties(weak-checkpoint-open-gh0182 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(flush-error-fatal-gh0322 SOURCE "issue_gh0322.c++" LABELS "ut;ut.issues")
  if(TARGET t_flush-error-fatal-gh0322)
    # no target without GoogleTest (the requested C++ standard below
    # its minimum)
    target_compile_definitions(t_flush-error-fatal-gh0322 PRIVATE MDBX_PROBES)
  endif()
  set_tests_properties(flush-error-fatal-gh0322 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(oldest-reader-scan-gh0325 SOURCE "issue_gh0325.c++" LABELS "ut;ut.issues")
  if(TARGET t_oldest-reader-scan-gh0325)
    # no target without GoogleTest (the requested C++ standard below
    # its minimum)
    target_compile_definitions(t_oldest-reader-scan-gh0325 PRIVATE MDBX_PROBES)
  endif()
  set_tests_properties(oldest-reader-scan-gh0325 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(nested-fail-cursors-gh0326 SOURCE "issue_gh0326.c++" LABELS "ut;ut.issues")
  if(TARGET t_nested-fail-cursors-gh0326)
    # no target without GoogleTest (the requested C++ standard below
    # its minimum)
    target_compile_definitions(t_nested-fail-cursors-gh0326 PRIVATE MDBX_PROBES)
  endif()
  set_tests_properties(nested-fail-cursors-gh0326 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(copy-range-fallback-gh0327 SOURCE "issue_gh0327.c++" LABELS "ut;ut.issues")
  set_tests_properties(copy-range-fallback-gh0327 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(copy-create-direct-gh0331 SOURCE "issue_gh0331_direct.c++" LABELS "ut;ut.issues")
  set_tests_properties(copy-create-direct-gh0331 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(reader-lock-failure-gh0332 SOURCE "issue_gh0332.c++" LABELS "ut;ut.issues")
  set_tests_properties(reader-lock-failure-gh0332 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(remap-suspend-failure-gh0333 SOURCE "issue_gh0333.c++" LABELS "ut;ut.issues")
  set_tests_properties(remap-suspend-failure-gh0333 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(mapsize-fail-remap-gh0334 SOURCE "issue_gh0334_remap.c++" LABELS "ut;ut.issues")
  if(TARGET t_mapsize-fail-remap-gh0334)
    # no target without GoogleTest (the requested C++ standard below
    # its minimum)
    target_compile_definitions(t_mapsize-fail-remap-gh0334 PRIVATE MDBX_PROBES)
  endif()
  set_tests_properties(mapsize-fail-remap-gh0334 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(copy-renew-ousted-gh0337 SOURCE "issue_gh0337.c++" LABELS "ut;ut.issues")
  set_tests_properties(copy-renew-ousted-gh0337 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
  add_ut(nested-begin-geo-undo-gh0448 SOURCE "issue_gh0448.c++" LABELS "ut;ut.issues")
  if(TARGET t_nested-begin-geo-undo-gh0448)
    # no target without GoogleTest (the requested C++ standard below
    # its minimum)
    target_compile_definitions(t_nested-begin-geo-undo-gh0448 PRIVATE MDBX_PROBES)
  endif()
  set_tests_properties(nested-begin-geo-undo-gh0448 PROPERTIES ENVIRONMENT "MDBX_PROBES=1")
endif()

# Tests requiring the tools (MDBX_BUILD_TOOLS, the mdbx_dump/load/stat binaries).
if(MDBX_BUILD_TOOLS)
  add_ut(dump-truncation-gh0070 SOURCE "issue_gh0070.c++" LABELS "ut;ut.issues")
  set_tests_properties(
    dump-truncation-gh0070
    PROPERTIES
      ENVIRONMENT
        "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
  add_ut(dump-arg-order-gh0071 SOURCE "issue_gh0071.c++" LABELS "ut;ut.issues")
  set_tests_properties(dump-arg-order-gh0071 PROPERTIES
                       ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>")
  add_ut(control-char-names-gh0072 SOURCE "issue_gh0072.c++" LABELS "ut;ut.issues")
  set_tests_properties(
    control-char-names-gh0072
    PROPERTIES
      ENVIRONMENT
        "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>;MDBX_TOOL_STAT=$<TARGET_FILE:mdbx_stat>")
  add_ut(gc-count-clamp-gh0076 SOURCE "issue_gh0076.c++" LABELS "ut;ut.issues")
  add_ut(load-flags-restore-gh0312 SOURCE "issue_gh0312.c++" LABELS "ut;ut.issues")
endif()

# Scale the registered tests' TIMEOUTs by the platform/configuration factor
# (see cmake/utils.cmake): the per-directory call keeps the issues' tests in
# their own directory scope covered.
mdbx_scale_dir_test_timeouts()
