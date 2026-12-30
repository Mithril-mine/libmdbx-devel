# The issues corpus merged clusters (stage-4 of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656): the thematic
# t_issues-* binaries built by add_gtest_merged(), the per-unit ctest entries
# registered by add_gtest_unit() with --gtest_filter=<suite>.* keeping the
# names, labels, manifest timeouts and the Windows ut-dlls fixture. The SUITE
# argument states the gtest suite of the unit (the files that shared four
# suite names renamed their suites to their slugs). The twenty standalone
# units below keep their registration shapes: the compile-definition and
# linkage specials, the self-exec children, and the unique-gate units -
# merging them would break the flag-compatibility, linkage or platform rules
# of the consolidation.

# The primary corpus: unconditional tests in the strict issue-number order.
# t_issues-txn: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-txn SOURCES
        "nested-spill-abort-gh0010.c++"
        "txn-lifecycle-stress-gh0011.c++"
        "empty-commit-noop-gh0064.c++"
        "nested-child-refusal-gh0092.c++"
        "nested-rollback-gh0103.c++"
        "txn-park-gh0104.c++"
        "txn-park-clone2-gh0104.c++"
        "dbi-rename-stale-gh0106.c++"
        "rename-abort-restore-gh0307.c++"
        "range-delete-semantics-gh0311.c++"
        "enumerate-tables-race-gh0341.c++"
        "nested-spill-lookup-gh0342.c++"
        "zero-length-replace-gh0444.c++"
        "absent-snapshot-table-codes-gh0630.c++"
        "txn-amend-first-write-gh0696.c++"
        "absent-open-anomaly-gh0987.c++"
        "open-by-name-not-stale-gh0995.c++"
        "dbi-handle-lifetime-gh1003.c++"
        "slain-dirty-basal-commit-gh1023.c++"
        "reader-slot-producer-fence-gh1048.c++"
        "kick-laggards-retired-revalidate-gh1049.c++"
        "dbi-slot-clc-publication-gh1094.c++"
        "cmp-acquire-edge-gh1132.c++")
add_gtest_unit(t_issues-txn nested-spill-abort-gh0010 SUITE nested_spill_abort_gh0010 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn txn-lifecycle-stress-gh0011 SUITE txn_lifecycle_stress_gh0011 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn dbi-handle-lifetime-gh1003 SUITE dbi_handle_lifetime_gh1003 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn slain-dirty-basal-commit-gh1023 SUITE slain_dirty_basal_commit_gh1023 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn reader-slot-producer-fence-gh1048 SUITE reader_slot_producer_fence_gh1048 LABELS "ut;ut.issues")
# The zeroed-row pin of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1106 reads the probe-bus registry
# through the testing API (mdbx_tst_reader_list_zeroed_rows()): the environment
# below activates the registry in the probes builds, it is inert elsewhere;
# without it the fires are gated off and the pin's counter stays trivially
# still (tests/AGENTS.md, "Coverage honesty").
set_property(TEST reader-slot-producer-fence-gh1048 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
add_gtest_unit(t_issues-txn kick-laggards-retired-revalidate-gh1049 SUITE kick_laggards_retired_revalidate_gh1049 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn dbi-slot-clc-publication-gh1094 SUITE dbi_slot_clc_publication_gh1094 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn cmp-acquire-edge-gh1132 SUITE cmp_acquire_edge_gh1132 LABELS "ut;ut.issues")
# The alloc-fault leg of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1003
# (recreate_open_enomem_keeps_slot_doomed) drives the probe-bus alloc-fault injection
# through the testing API seam and self-skips at runtime where the bus is not built in
# or not activated (tests/AGENTS.md, "Coverage honesty"); the environment below activates
# the registry in the probes builds, it is inert elsewhere.
set_property(TEST dbi-handle-lifetime-gh1003 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
# t_issues-cursor-tree: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-cursor-tree SOURCES
        "subtree-root-corrupt-gh0017.c++"
        "replace-alias-cursor-gh0056.c++"
        "node-offset-upper-gh0057.c++"
        "tree-height-bounds-gh0063.c++"
        "append-positioning-gh0066.c++"
        "zero-element-size-gh0073.c++"
        "cyclic-branch-drop-gh0074.c++"
        "estimate-zero-pages-gh0075.c++"
        "dup-cursor-fulldepth-gh0084.c++"
        "deepness-clamp-gh0085.c++"
        "estimate-distance-sign-gh0086.c++"
        "subpage-offset-upper-gh0176.c++"
        "repeated-delete-tail-gh0301.c++"
        "stale-subtree-record-gh0304.c++"
        "pair-equal-miss-gh0305.c++"
        "dupsort-seek-value-gh0378.c++"
        "dupset-reduce-set-gh0388.c++"
        "distance-fulldepth-dupset-gh0453.c++"
        "dupset-height-seek-gh0454.c++"
        "put-current-dangling-gh0485.c++"
        "depthmask-height-gh0485.c++"
        "both-range-single-miss-hollow-gh0674.c++"
        "next-multiple-fresh-gh0687.c++"
        "alldups-single-value-gh0688.c++"
        "set-range-past-end-gh689.c++"
        "z2-crud-refuse-gh0691.c++"
        "cursor-full-txn-error-gh0870.c++"
        "dupset-miss-inner-cursor-gh0917.c++"
        "cursor-get-key-untouched-gh0940.c++"
        "cursor-put-current-at-eof-gh0958.c++"
        "prev-after-next-miss-gh0966.c++"
        "missed-backward-keeps-eof-gh0967.c++"
        "dropped-table-cursor-baddbi-gh0976.c++")
add_gtest_unit(t_issues-cursor-tree subtree-root-corrupt-gh0017 SUITE subtree_root_corrupt_gh0017 LABELS "ut;ut.issues")
# t_issues-cxx-api: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-cxx-api SOURCES
        "try-insert-bool-gh0023.c++"
        "buffer-move-assign-gh0024.c++"
        "buffer-empty-append-gh0025.c++"
        "u16string-length-gh0026.c++"
        "safe-middle-overflow-gh0028.c++"
        "validation-flag-roundtrip-gh0030.c++"
        "distribute-invalid-args-gh0033.c++"
        "managed-dtor-lifetime-gh0060.c++"
        "txn-slicing-gh0077.c++"
        "buffer-assign-noexcept-gh0078.c++"
        "checkpoint-keeps-handle-gh0089.c++"
        "erase-literal-overload-gh0090.c++"
        "chk-tables-reset-gh0093.c++"
        "buffer-self-storage-gh0094.c++"
        "txn-read-contract-gh0097.c++"
        "lookup-scan-results-gh0098.c++"
        "buffer-alloc-contract-gh0099.c++"
        "templates-compile-gh0100.c++"
        "overload-resolution-gh0101.c++"
        "non-error-results-gh0102.c++"
        "options-flags-roundtrip-gh0318.c++")
add_gtest_unit(t_issues-cxx-api try-insert-bool-gh0023 SUITE try_insert_bool_gh0023 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api buffer-move-assign-gh0024 SUITE buffer_move_assign_gh0024 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api buffer-empty-append-gh0025 SUITE buffer_empty_append_gh0025 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api u16string-length-gh0026 SUITE u16string_length_gh0026 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api safe-middle-overflow-gh0028 SUITE safe_middle_overflow_gh0028 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api validation-flag-roundtrip-gh0030 SUITE validation_flag_roundtrip_gh0030 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api distribute-invalid-args-gh0033 SUITE distribute_invalid_args_gh0033 LABELS "ut;ut.issues")
# sysraminfo-process-limit-gh0054 (https://github.com/Mithril-mine/libmdbx-devel/issues/54): standalone
# on purpose, unlike the thematic clusters - the unit runs its own process, for its Windows leg puts
# that process into a memory-limited job object for the rest of the run, which must not reach the
# other units; the cgroup legs are Linux-only at runtime and skip elsewhere
# (tests/AGENTS.md, "Coverage honesty").
add_ut(sysraminfo-process-limit-gh0054 SOURCE "sysraminfo-process-limit-gh0054.c++" LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree replace-alias-cursor-gh0056 SUITE replace_alias_cursor_gh0056 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree node-offset-upper-gh0057 SUITE node_offset_upper_gh0057 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api managed-dtor-lifetime-gh0060 SUITE managed_dtor_lifetime_gh0060 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree tree-height-bounds-gh0063 SUITE tree_height_bounds_gh0063 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn empty-commit-noop-gh0064 SUITE empty_commit_noop_gh0064 LABELS "ut;ut.issues")
# t_issues-env-io: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-env-io SOURCES
        "writemap-nosync-flush-gh0065.c++"
        "rdt-length-clamp-gh0079.c++"
        "json-int-zero-gh0087.c++"
        "backlog-error-message-gh0096.c++"
        "copy-dest-safety-gh0112.c++"
        "nofmt-log-truncation-gh0116.c++"
        "writemap-dirty-counters-gh0117.c++"
        "resize-with-reader-gh0154.c++"
        "shrink-retry-option-gh0170.c++"
        "deferred-shrink-converge-gh0173.c++"
        "exclusive-durable-iopath-gh0179.c++"
        "weak-checkpoint-open-gh0182.c++"
        "ro-txn-corrupted-under-commit-gh0380.c++"
        "meta-alias-exclusive-commit-gh0380.c++"
        "copy-onto-self-gh0450.c++"
        "sync-bytes-threshold-gh0485.c++"
        "pagesize-probe-meta0-gh0485.c++"
        "stale-grow-request-gh0592.c++"
        "txn-amend-ro-env-gh0694.c++"
        "nonwritemap-meta-torn-read-gh0710.c++"
        "ntflush-granularity-gh0847.c++"
        "meta-undo-fault-injection-gh0882.c++")
add_gtest_unit(t_issues-env-io writemap-nosync-flush-gh0065 SUITE writemap_nosync_flush_gh0065 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree append-positioning-gh0066 SUITE append_positioning_gh0066 LABELS "ut;ut.issues")
# t_issues-gc-defrag: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-gc-defrag SOURCES
        "count-legacy-size-gh0068.c++"
        "gc-handle-guard-gh0069.c++"
        "defrag-shared-page-gh0082.c++"
        "gc-duplicate-page-gh0083.c++"
        "gc-info-visitor-gh0088.c++"
        "stat-summary-scan-gh0108.c++"
        "warmup-gc-limit-gh0114.c++"
        "defrag-dirty-txn-gh0306.c++"
        "chk-callback-error-gh0314.c++"
        "defrag-goal-edge-gh0600.c++"
        "retired-pages-reserve-gh0605.c++"
        "defrag-no-progress-gh0614.c++"
        "gc-list-walk-gh0619.c++")
add_gtest_unit(t_issues-gc-defrag count-legacy-size-gh0068 SUITE count_legacy_size_gh0068 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag gc-handle-guard-gh0069 SUITE gc_handle_guard_gh0069 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree zero-element-size-gh0073 SUITE zero_element_size_gh0073 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree cyclic-branch-drop-gh0074 SUITE cyclic_branch_drop_gh0074 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree estimate-zero-pages-gh0075 SUITE estimate_zero_pages_gh0075 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api txn-slicing-gh0077 SUITE txn_slicing_gh0077 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api buffer-assign-noexcept-gh0078 SUITE buffer_assign_noexcept_gh0078 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io rdt-length-clamp-gh0079 SUITE rdt_length_clamp_gh0079 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag defrag-shared-page-gh0082 SUITE defrag_shared_page_gh0082 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag gc-duplicate-page-gh0083 SUITE gc_duplicate_page_gh0083 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dup-cursor-fulldepth-gh0084 SUITE dup_cursor_fulldepth_gh0084 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree deepness-clamp-gh0085 SUITE deepness_clamp_gh0085 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree estimate-distance-sign-gh0086 SUITE estimate_distance_sign_gh0086 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io json-int-zero-gh0087 SUITE json_int_zero_gh0087 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag gc-info-visitor-gh0088 SUITE gc_info_visitor_gh0088 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api checkpoint-keeps-handle-gh0089 SUITE checkpoint_keeps_handle_gh0089 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api erase-literal-overload-gh0090 SUITE erase_literal_overload_gh0090 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn nested-child-refusal-gh0092 SUITE nested_child_refusal_gh0092 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api chk-tables-reset-gh0093 SUITE chk_tables_reset_gh0093 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api buffer-self-storage-gh0094 SUITE buffer_self_storage_gh0094 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io backlog-error-message-gh0096 SUITE backlog_error_message_gh0096 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api txn-read-contract-gh0097 SUITE txn_read_contract_gh0097 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api lookup-scan-results-gh0098 SUITE lookup_scan_results_gh0098 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api buffer-alloc-contract-gh0099 SUITE buffer_alloc_contract_gh0099 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api templates-compile-gh0100 SUITE templates_compile_gh0100 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api overload-resolution-gh0101 SUITE overload_resolution_gh0101 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cxx-api non-error-results-gh0102 SUITE non_error_results_gh0102 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn nested-rollback-gh0103 SUITE nested_rollback_gh0103 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn txn-park-gh0104 SUITE txn_park_gh0104 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn txn-park-clone2-gh0104 SUITE txn_park_clone2_gh0104 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn dbi-rename-stale-gh0106 SUITE dbi_rename_stale_gh0106 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag stat-summary-scan-gh0108 SUITE stat_summary_scan_gh0108 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io copy-dest-safety-gh0112 SUITE copy_dest_safety_gh0112 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag warmup-gc-limit-gh0114 SUITE warmup_gc_limit_gh0114 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io nofmt-log-truncation-gh0116 SUITE nofmt_log_truncation_gh0116 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io writemap-dirty-counters-gh0117 SUITE writemap_dirty_counters_gh0117 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io resize-with-reader-gh0154 SUITE resize_with_reader_gh0154 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io shrink-retry-option-gh0170 SUITE shrink_retry_option_gh0170 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io deferred-shrink-converge-gh0173 SUITE deferred_shrink_converge_gh0173 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree subpage-offset-upper-gh0176 SUITE subpage_offset_upper_gh0176 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io exclusive-durable-iopath-gh0179 SUITE exclusive_durable_iopath_gh0179 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io weak-checkpoint-open-gh0182 SUITE weak_checkpoint_open_gh0182 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree repeated-delete-tail-gh0301 SUITE repeated_delete_tail_gh0301 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree stale-subtree-record-gh0304 SUITE stale_subtree_record_gh0304 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree pair-equal-miss-gh0305 SUITE pair_equal_miss_gh0305 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag defrag-dirty-txn-gh0306 SUITE defrag_dirty_txn_gh0306 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn rename-abort-restore-gh0307 SUITE rename_abort_restore_gh0307 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn range-delete-semantics-gh0311 SUITE range_delete_semantics_gh0311 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag chk-callback-error-gh0314 SUITE chk_callback_error_gh0314 LABELS "ut;ut.issues")
add_ut(geometry-mapping-gh0315 SOURCE "geometry-mapping-gh0315.c++" LABELS "ut;ut.issues")
if(TARGET t_geometry-mapping-gh0315)
  # the test re-runs its own executable as a child process; no target without GoogleTest
  set_property(TEST geometry-mapping-gh0315 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_GH315_SELF=$<TARGET_FILE:t_geometry-mapping-gh0315>")
endif()
add_gtest_unit(t_issues-cxx-api options-flags-roundtrip-gh0318 SUITE options_flags_roundtrip_gh0318 LABELS "ut;ut.issues")
# t_issues-fork: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
add_gtest_merged(t_issues-fork SOURCES
        "api-contract-gh0319.c++"
        "envinfo-mode-gh0338.c++"
        "env-delete-orphan-gh0345.c++")
add_gtest_unit(t_issues-fork api-contract-gh0319 SUITE api_contract_gh0319 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dupsort-seek-value-gh0378 SUITE dupsort_seek_value_gh0378 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io ro-txn-corrupted-under-commit-gh0380 SUITE ro_txn_corrupted_under_commit_gh0380 LABELS "ut;ut.issues")
# The in-test soft budget (tests/AGENTS.md, "Runtime budget and timeouts"):
# the unit's body opens with MDBX_TST_TIMEOUT_SKIP(), and a guard without a
# configured limit is a dead letter - ci_runtime_limiter.is_timeout() stays
# false forever. 945 = 3/4 of the scaled TIMEOUT (30x42 = 1260 under the
# detector; the wall it bounds is 251.5s memcheck / ~20s native, so the skip
# fires on a runaway only). Subdir registrations cannot go through the
# shared mdbx_set_gtest_runtime_limit() helper - it runs in the parent scope
# after the scaling and does not see them - so the budget is exported here,
# at the registration site, as AGENTS.md prescribes, under the same
# scheduled-scope gate the helper obeys (no export, an inert guard on a
# scheduled run).
if(MDBX_TEST_GTEST_RUNTIME_LIMITS)
  set_property(TEST ro-txn-corrupted-under-commit-gh0380 APPEND PROPERTY
    ENVIRONMENT "GTEST_RUNTIME_LIMIT=945")
endif()
add_gtest_unit(t_issues-cursor-tree next-multiple-fresh-gh0687 SUITE next_multiple_fresh_gh0687 LABELS "ut;ut.issues")
if(NOT WIN32 AND NOT APPLE)
  # the pwrite-family wrapping requires the GNU ld --wrap feature
  add_ut(commit-write-error-gh0321 SOURCE "commit-write-error-gh0321.c++" LIBRARY mdbx-static LABELS "ut;ut.issues")
  if(TARGET t_commit-write-error-gh0321)
    # no target without GoogleTest (the requested C++ standard below its
    # minimum)
    target_compile_definitions(t_commit-write-error-gh0321 PRIVATE MDBX_TEST_PWRITE_WRAP=1)
    target_link_options(t_commit-write-error-gh0321 PRIVATE "-Wl,--wrap=pwrite" "-Wl,--wrap=pwrite64" "-Wl,--wrap=pwritev"
                        "-Wl,--wrap=pwritev64")
  endif()
endif()
add_ut(mapsize-fail-ro-gh0334 SOURCE "mapsize-fail-ro-gh0334.c++" LABELS "ut;ut.issues")
if(TARGET t_mapsize-fail-ro-gh0334)
  # the test re-runs its own executable as a child process; no target without GoogleTest
  set_property(TEST mapsize-fail-ro-gh0334 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_GH334_SELF=$<TARGET_FILE:t_mapsize-fail-ro-gh0334>")
endif()
add_gtest_unit(t_issues-fork envinfo-mode-gh0338 SUITE envinfo_mode_gh0338 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn enumerate-tables-race-gh0341 SUITE enumerate_tables_race_gh0341 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn nested-spill-lookup-gh0342 SUITE nested_spill_lookup_gh0342 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-fork env-delete-orphan-gh0345 SUITE env_delete_orphan_gh0345 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dupset-reduce-set-gh0388 SUITE dupset_reduce_set_gh0388 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn zero-length-replace-gh0444 SUITE zero_length_replace_gh0444 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io copy-onto-self-gh0450 SUITE copy_onto_self_gh0450 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree distance-fulldepth-dupset-gh0453 SUITE distance_fulldepth_dupset_gh0453 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dupset-height-seek-gh0454 SUITE dupset_height_seek_gh0454 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree put-current-dangling-gh0485 SUITE put_current_dangling_gh0485 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io sync-bytes-threshold-gh0485 SUITE sync_bytes_threshold_gh0485 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io pagesize-probe-meta0-gh0485 SUITE pagesize_probe_meta0_gh0485 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree depthmask-height-gh0485 SUITE depthmask_height_gh0485 LABELS "ut;ut.issues")
add_ut(open-stderr-quiet-gh0535 SOURCE "open-stderr-quiet-gh0535.c++" LABELS "ut;ut.issues")
if(TARGET t_open-stderr-quiet-gh0535)
  # the test distinguishes debug builds (they dump meta-page diagnostics at
  # the NOTICE level on every open, beyond the issue's scope) from release
  # ones, where a routine open must keep stderr completely quiet
  target_compile_definitions(t_open-stderr-quiet-gh0535 PRIVATE "MDBX_DEBUG_FOR_TEST=${MDBX_DEBUG}")
endif()
add_gtest_unit(t_issues-env-io stale-grow-request-gh0592 SUITE stale_grow_request_gh0592 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io txn-amend-ro-env-gh0694 SUITE txn_amend_ro_env_gh0694 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag defrag-goal-edge-gh0600 SUITE defrag_goal_edge_gh0600 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag retired-pages-reserve-gh0605 SUITE retired_pages_reserve_gh0605 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag defrag-no-progress-gh0614 SUITE defrag_no_progress_gh0614 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-gc-defrag gc-list-walk-gh0619 SUITE gc_list_walk_gh0619 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree both-range-single-miss-hollow-gh0674 SUITE both_range_single_miss_hollow_gh0674 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree alldups-single-value-gh0688 SUITE alldups_single_value_gh0688 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree set-range-past-end-gh689 SUITE set_range_past_end_gh689 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree cursor-full-txn-error-gh0870 SUITE cursor_full_txn_error_gh0870 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn absent-snapshot-table-codes-gh0630 SUITE absent_snapshot_table_codes_gh0630 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn txn-amend-first-write-gh0696 SUITE txn_amend_first_write_gh0696 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-env-io nonwritemap-meta-torn-read-gh0710 SUITE nonwritemap_meta_torn_read_gh0710 LABELS "ut;ut.issues")
# issue https://github.com/Mithril-mine/libmdbx-devel/issues/847: the granular NtFlushBuffersFileEx()
# flush of osal_fsync(), the single flush primitive behind the Windows osal_fsync()/osal_msync().
# The Windows body is _WIN32-gated and the POSIX cells run it as skips, so the file compiles
# everywhere and the registration is flat. The functional TEST runs in every Windows cell; the
# flush-leg TEST observes the legs through the probe-bus sites (msync_fsync_* over
# mdbx_tst_probe_ctl, the testing API seam - no per-target compile definition, so the PCH flags
# stay intact) and skips with the reason where the bus is not built in or not activated. The
# MDBX_PROBES=1 environment activates the registry in the probes builds; it is inert elsewhere.
add_gtest_unit(t_issues-env-io ntflush-granularity-gh0847 SUITE ntflush_granularity_gh0847 LABELS "ut;ut.issues")
# APPEND, never a replacement: the ENVIRONMENT chain of the registration
# (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
set_property(TEST ntflush-granularity-gh0847 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
# The exclusive+durable commit through the read-write meta alias of https://github.com/Mithril-mine/libmdbx/issues/380:
# the body is _WIN32-gated (the byte-range-locks-vs-mapped-writes case) and compiles for POSIX, whose cells
# carry the registration as a self-skipping unit (tests/AGENTS.md, "Coverage honesty"); MDBX_META_RW_ALIAS
# is ON by default, so the alias units execute in every C++17+ cell and skip in the registry's explicit
# option-off ones (the linux-gcc-...-cxx-on-alt-options and win-cxx-v145-...-std23-nodbisp cells carry
# -DMDBX_META_RW_ALIAS=OFF to keep the master's two-write pwrite transport covered - the commit protocol
# itself, either transport, is pinned by the gh0710/gh0882 units everywhere).
add_gtest_unit(t_issues-env-io meta-alias-exclusive-commit-gh0380 SUITE meta_alias_exclusive_commit_gh0380 LABELS "ut;ut.issues")
# The fault-injection unit pins the no-undo resting states of the failed meta commit (the tail
# target keeps the page as written; the sign-only head target needs none) of issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/882: drives the probe-bus through the testing
# API and self-skips at runtime when the build has no probes (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`); the environment
# still activates the registry for the probe-bus builds (the property below). Runs on every cell:
# the shared fault sites carry the identical tags in both commit transports (the meta alias and
# the two-write pwrite protocol), while the image-phase site of the pwrite transport
# (meta_commit_draft_fault, the gh1086 leg) is reachable in the option-off cells alone and its
# leg self-skips under the alias.
add_gtest_unit(t_issues-env-io meta-undo-fault-injection-gh0882 SUITE meta_undo_fault_injection_gh0882 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dupset-miss-inner-cursor-gh0917 SUITE dupset_miss_inner_cursor_gh0917 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree cursor-get-key-untouched-gh0940 SUITE cursor_get_key_untouched_gh0940 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree cursor-put-current-at-eof-gh0958 SUITE cursor_put_current_at_eof_gh0958 LABELS "ut;ut.issues")
# The probe-bus self-deadlock at the process's first allocation with a non-empty
# MDBX_PROBE_CTL of issue https://github.com/Mithril-mine/libmdbx-devel/issues/960: on the
# Windows CRT-free leg the ctl-directory osal_strdup() re-entered the lazy activation under
# the held mprobe_reg_lock. Plain-C standalone on purpose: the CRT-free cells cannot build
# C++ at all, and they are exactly the legs where the deadlock lived - on the unfixed code
# the unit hangs there and the ctest TIMEOUT kills it (tests/AGENTS.md, "Coverage honesty";
# the red leg lives in the win-gate CRT-free cells). Registered unconditionally: the unit
# self-skips with the reason printed in the builds without the probe-bus, the probes cells
# carry the coverage.
add_executable(t_probe-ctl-self-deadlock-gh0960 issue_gh0960.c)
target_link_libraries(t_probe-ctl-self-deadlock-gh0960 PRIVATE mdbx-static)
add_test(NAME probe-ctl-self-deadlock-gh0960 COMMAND $<TARGET_FILE:t_probe-ctl-self-deadlock-gh0960>)
mdbx_test_timeout(probe-ctl-self-deadlock-gh0960 gh0960_timeout)
set_tests_properties(probe-ctl-self-deadlock-gh0960 PROPERTIES LABELS "ut;ut.issues" TIMEOUT ${gh0960_timeout})
# APPEND, never a replacement: any ENVIRONMENT setter must APPEND rather than
# replace (the source contract of cmake/testing.cmake, enforced by
# check_unit_name_export of tests/ci/check-testing-api.py)
set_property(TEST probe-ctl-self-deadlock-gh0960 APPEND PROPERTY ENVIRONMENT "MDBX_PROBES=1")
set_property(TEST probe-ctl-self-deadlock-gh0960 APPEND PROPERTY ENVIRONMENT
  "MDBX_PROBE_CTL=${CMAKE_CURRENT_BINARY_DIR}")
add_gtest_unit(t_issues-cursor-tree z2-crud-refuse-gh0691 SUITE z2_crud_refuse_gh0691 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree prev-after-next-miss-gh0966 SUITE prev_after_next_miss_gh0966 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree missed-backward-keeps-eof-gh0967 SUITE missed_backward_keeps_eof_gh0967 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-cursor-tree dropped-table-cursor-baddbi-gh0976 SUITE dropped_table_cursor_baddbi_gh0976 LABELS "ut;ut.issues")
# The file-presence matrix of mdbx_env_delete() over the dead dxb_absent/lck_absent
# state of https://github.com/Mithril-mine/libmdbx-devel/issues/981: the deletion
# goes through the public C++ wrapper mdbx::env::remove(), the absence legs fill
# the states env-delete-orphan-gh0345.c++/env-delete-unused-gh0336.c++ do not carry.
add_ut(env-delete-absent-files-gh0981 SOURCE "env-delete-absent-files-gh0981.c++" LABELS "ut;ut.issues")

add_gtest_unit(t_issues-txn absent-open-anomaly-gh0987 SUITE absent_open_anomaly_gh0987 LABELS "ut;ut.issues")
add_gtest_unit(t_issues-txn open-by-name-not-stale-gh0995 SUITE open_by_name_not_stale_gh0995 LABELS "ut;ut.issues")

# load-nul-byte-silent-truncation/load-purge-multitable-trailing-main of https://github.com/Mithril-mine/libmdbx-devel/issues/485 need the dump/load tool binaries (the gh0070 pattern).
if(MDBX_BUILD_TOOLS)
  # t_issues-tools: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
  add_gtest_merged(t_issues-tools SOURCES
      "dump-truncation-gh0070.c++"
      "dump-arg-order-gh0071.c++"
      "control-char-names-gh0072.c++"
      "gc-count-clamp-gh0076.c++"
      "load-flags-restore-gh0312.c++"
      "load-nul-line-gh0485.c++"
      "load-purge-multitable-gh0485.c++"
      "dump-a-nul-raw-keys-gh1235.c++"
      "dupsort-main-dump-gh1268.c++")
  add_gtest_unit(t_issues-tools load-nul-line-gh0485 SUITE load_nul_line_gh0485 LABELS "ut;ut.issues")
  set_property(TEST load-nul-line-gh0485 APPEND PROPERTY
    ENVIRONMENT "MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
  add_gtest_unit(t_issues-tools load-purge-multitable-gh0485 SUITE load_purge_multitable_gh0485 LABELS "ut;ut.issues")
  # APPEND, never a replacement: the ENVIRONMENT chain of the registration
  # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
  set_property(TEST load-purge-multitable-gh0485 APPEND PROPERTY
    ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
endif()

# Platform-gated tests: Windows-only cases in the if-branch,
# POSIX-only ones in the else-branch (numeric order within each).
if(WIN32)
  if(MDBX_PROBES)
    # issue https://github.com/Mithril-mine/libmdbx-devel/issues/170: Windows-only throttling of the datafile-shrink attempts,
    # observed through the probe-bus (dxb_shrink_throttled / dxb_shrink_attempt).
    # The test includes only the public mdbx.h++ (the probe-bus is reached via
    # the exported mdbx_probe_ctl()), so it reuses the shared test PCH; the
    # MDBX_PROBES=1 environment enables the probe-bus at runtime, not via a
    # per-target compile definition, so the PCH flags still match.
    add_ut(shrink-retry-throttle-gh0170 SOURCE "shrink-retry-throttle-gh0170.c++" LABELS "ut;ut.issues")
    set_property(TEST shrink-retry-throttle-gh0170 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  endif()
  # issue https://github.com/Mithril-mine/libmdbx-devel/issues/217: the shrink throttle must not rate-limit non-doomed shrinks
  # (single-process / MDBX_EXCLUSIVE), and a shrink must be deferred while a
  # FOREIGN process (spawned child) holds a read transaction. Plain Windows
  # test: no probe-bus dependency, so the regular Windows CI cells run it.
  add_ut(shrink-throttle-scope-gh0217 SOURCE "shrink-throttle-scope-gh0217.c++" LABELS "ut;ut.issues")
  add_ut(env-delete-unused-gh0336 SOURCE "env-delete-unused-gh0336.c++" LABELS "ut;ut.issues")
  # issue https://github.com/Mithril-mine/libmdbx-devel/issues/970: the Win32 leg of tool_runner::run() must answer
  # a refused capture open (CreateFileA's INVALID_HANDLE_VALUE) before the spawn and check GetExitCodeProcess();
  # the unit drives the refused stdout_file/stderr_file/stdin_file opens and the capture control. The child is the
  # scenario driver (mdbx_test), reached through MDBX_TEST_EXE like actor-prng-seed-gh0658.
  add_ut(tool-runner-win32-failures-gh0970 SOURCE "tool-runner-win32-failures-gh0970.c++" LABELS "ut;ut.issues")
  # APPEND, never a replacement: the ENVIRONMENT chain of the registration
  # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
  set_property(TEST tool-runner-win32-failures-gh0970 APPEND PROPERTY
      ENVIRONMENT "MDBX_TEST_EXE=$<TARGET_FILE:mdbx_test>")
else()
  # t_issues-posix-env: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
  add_gtest_merged(t_issues-posix-env SOURCES
      "rthc-lckless-dtor-gh0016.c++"
      "overwrite-live-dest-gh0058.c++"
      "cached-oldest-clamp-gh0081.c++"
      "compact-copy-pipe-gh0309.c++"
      "copy-fd-limit-gh0310.c++"
      "lckless-ro-txn-gh0316.c++"
      "copy-create-mode-gh0331.c++"
      "sysraminfo-memunit-gh0339.c++")
  add_gtest_unit(t_issues-posix-env rthc-lckless-dtor-gh0016 SUITE rthc_lckless_dtor_gh0016 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-env overwrite-live-dest-gh0058 SUITE overwrite_live_dest_gh0058 LABELS "ut;ut.issues")
  # t_issues-posix-fork: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
  add_gtest_merged(t_issues-posix-fork SOURCES
      "second-open-locks-gh0059.c++"
      "open-names-flags-gh0107.c++"
      "compacting-copy-hang-gh0171.c++"
      "locking2001-recovery-gh0201.c++"
      "env-open-contention-gh0317.c++"
      "fork-mutex-child-gh0324.c++"
      "killed-writer-recovery-gh0328.c++"
      "fork-env-locks-gh0329.c++"
      "first-open-choice-race-gh0891.c++"
      "fork-in-write-gh1351.c++")
  add_gtest_unit(t_issues-posix-fork second-open-locks-gh0059 SUITE second_open_locks_gh0059 LABELS "ut;ut.issues")
  # On Windows the environment keeps the lower region of the lock file (up to rdt_length) byte-range locked while open,
  # so no second handle in the process can write there and cached_oldest_txnid is not externally tamper-able.
  add_gtest_unit(t_issues-posix-env cached-oldest-clamp-gh0081 SUITE cached_oldest_clamp_gh0081 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork open-names-flags-gh0107 SUITE open_names_flags_gh0107 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork compacting-copy-hang-gh0171 SUITE compacting_copy_hang_gh0171 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork locking2001-recovery-gh0201 SUITE locking2001_recovery_gh0201 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-env compact-copy-pipe-gh0309 SUITE compact_copy_pipe_gh0309 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-env copy-fd-limit-gh0310 SUITE copy_fd_limit_gh0310 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-env lckless-ro-txn-gh0316 SUITE lckless_ro_txn_gh0316 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork env-open-contention-gh0317 SUITE env_open_contention_gh0317 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork fork-mutex-child-gh0324 SUITE fork_mutex_child_gh0324 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork killed-writer-recovery-gh0328 SUITE killed_writer_recovery_gh0328 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork fork-env-locks-gh0329 SUITE fork_env_locks_gh0329 LABELS "ut;ut.issues")
  # first-open-choice-race-gh0891: the OFD-locks builds alone; the unit skips
  # at runtime with a stated reason where the fcntl op-codes' choice (and so
  # the testing API's mdbx_tst_lck_choice_delay()) does not exist.
  add_gtest_unit(t_issues-posix-fork first-open-choice-race-gh0891 SUITE first_open_choice_race_gh0891 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-fork fork-in-write-gh1351 SUITE fork_in_write_gh1351 LABELS "ut;ut.issues")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MDBX_DISABLE_GNU_SOURCE)
    # mounts a ramfs in an unprivileged user namespace; without _GNU_SOURCE glibc
    # hides FALLOC_FL_KEEP_SIZE, so libmdbx keeps the posix_fallocate() path there
    add_ut(copy-no-fallocate-gh0330 SOURCE "copy-no-fallocate-gh0330.c++" LABELS "ut;ut.issues")
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # the RLIMIT_FSIZE/SIGXFSZ short-write mechanics of the upstream user-reported
    # defect https://github.com/Mithril-mine/libmdbx/issues/386 are Linux-glibc
    # behavior: the unit drives the real kernel path (no wrapping) and is registered
    # on the Linux cells alone (tests/AGENTS.md, "Coverage honesty")
    add_ut(pwritev-short-write SOURCE "pwritev-short-write.c++" LABELS "ut;ut.issues")
    # Standalone: it replaces a function of the C or the C++ library for the whole binary.
    add_ut(fork-registration-gh1350 SOURCE "fork-registration-gh1350.c++" LABELS "ut;ut.issues")
    if(TARGET t_fork-registration-gh1350)
      target_link_libraries(t_fork-registration-gh1350 ${CMAKE_DL_LIBS})
    endif()
  endif()
  add_gtest_unit(t_issues-posix-env copy-create-mode-gh0331 SUITE copy_create_mode_gh0331 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-posix-env sysraminfo-memunit-gh0339 SUITE sysraminfo_memunit_gh0339 LABELS "ut;ut.issues")
  if(MDBX_BUILD_SHARED_LIBRARY)
    # txn-release-all-cursors-export-gap of https://github.com/Mithril-mine/libmdbx-devel/issues/485: the legacy inline API must keep its exported
    # non-inline fallback in the shared library (dlsym-visible).
    add_ut(release-cursors-export-gh0485 SOURCE "release-cursors-export-gh0485.c++" LABELS "ut;ut.issues")
    # APPEND, never a replacement: the ENVIRONMENT chain of the registration
    # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
    set_property(TEST release-cursors-export-gh0485 APPEND PROPERTY
      ENVIRONMENT "MDBX_LIB_PATH=$<TARGET_FILE:mdbx>")
  endif()
endif()

# futex-busy-ladders of https://github.com/Mithril-mine/libmdbx-devel/issues/733: the three-strike
# MDBX_BUSY ladders of the FUTEX locking flavor's acquisition, on both legs -
# the write-lock one driven through the probe-bus FAULT sites
# (lck_futex_probe_err / lck_futex_wait_err) via probe-ctl.h++, whose
# declarations gate on the MDBX_PROBES compile definition, and the
# reader-table leg of a read-only transaction driven by the testing API's
# injection hooks alone, so the unit stays outside the probes gate and its
# RO legs run in the builds without the probe-bus (the write-lock legs skip
# there, in-test). POSIX-only: the flavor exists on macOS 14.4+ alone (the
# units skip on the other flavors at runtime, MDBX_TST_FLAVOR_SKIP), and the
# fixture plants the holder's liveness word - a dead pid or a live sibling -
# by fork().
if(NOT WIN32)
  add_ut(futex-busy-ladders-gh0733 SOURCE "futex-busy-ladders-gh0733.c++" LABELS "ut;ut.issues")
  if(TARGET t_futex-busy-ladders-gh0733)
    # no target without GoogleTest (the requested C++ standard below its
    # minimum); the hits oracle (probe-ctl.h++) comes with the probe-bus
    # compile definition alone
    if(MDBX_PROBES)
      target_compile_definitions(t_futex-busy-ladders-gh0733 PRIVATE MDBX_PROBES)
    endif()
  endif()
  if(MDBX_PROBES)
    set_property(TEST futex-busy-ladders-gh0733 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  endif()
endif()

# Tests requiring the probe-bus (built with MDBX_PROBES=ON).
if(MDBX_PROBES)
  if(MDBX_BUILD_TOOLS AND NOT WIN32)
    # stat-readers-lckless-exit-codes of https://github.com/Mithril-mine/libmdbx-devel/issues/485: the real mdbx_stat under the dual probe-bus fault
    # (lck_setup_eacces + fs_rdonly_flag) opens without-lck, so the reader
    # table is reported absent; the informational outcome must not fail.
    # POSIX-only: both fault sites live in the POSIX osal.
    add_ut(stat-readers-lckless-gh0485 SOURCE "stat-readers-lckless-gh0485.c++" LABELS "ut;ut.issues")
    set_property(TEST stat-readers-lckless-gh0485 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  endif()
  # t_issues-probes: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
  add_gtest_merged(t_issues-probes SOURCES
      "nested-loose-count-gh0067.c++"
      "nested-rollback-restart-gh0103.c++"
      "txn-park-clone-gh0104.c++"
      "stub-write-errors-gh0203.c++"
      "copy-range-fallback-gh0327.c++"
      "copy-create-direct-gh0331.c++"
      "copy-renew-ousted-gh0337.c++")
  # The members drive the probe-bus through probe-ctl.h++ (the t_issues-probes-defs
  # scheme): its declarations gate on the compile definition, so the definition
  # moves to the merged target.
  if(TARGET t_issues-probes)
    target_compile_definitions(t_issues-probes PRIVATE MDBX_PROBES)
  endif()
  add_gtest_unit(t_issues-probes nested-loose-count-gh0067 SUITE nested_loose_count_gh0067 LABELS "ut;ut.issues")
  set_property(TEST nested-loose-count-gh0067 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes nested-rollback-restart-gh0103 SUITE nested_rollback_restart_gh0103 LABELS "ut;ut.issues")
  set_property(TEST nested-rollback-restart-gh0103 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes txn-park-clone-gh0104 SUITE txn_park_clone_gh0104 LABELS "ut;ut.issues")
  set_property(TEST txn-park-clone-gh0104 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes stub-write-errors-gh0203 SUITE stub_write_errors_gh0203 LABELS "ut;ut.issues")
  set_property(TEST stub-write-errors-gh0203 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  # gh0182 also carries the lckless tests of issue https://github.com/Mithril-mine/libmdbx-devel/issues/215 (the issue https://github.com/Mithril-mine/libmdbx-devel/issues/485
  # tails): they drive the probe-bus through the testing API and self-skip
  # at runtime when the build has no probes (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`); the
  # environment still activates the registry for the probe-bus builds.
  set_property(TEST weak-checkpoint-open-gh0182 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  # meta-undo-fault-injection-gh0882 of issue https://github.com/Mithril-mine/libmdbx-devel/issues/882 (registered in t_issues-env-io
  # above) drives its fault sites through the testing API and self-skips at
  # runtime when the build has no probes; the environment activates the bus.
  set_property(TEST meta-undo-fault-injection-gh0882 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  # t_issues-probes-defs: the thematic merged cluster (the t_api-surface scheme of issue https://github.com/Mithril-mine/libmdbx-devel/issues/656).
  add_gtest_merged(t_issues-probes-defs SOURCES
      "flush-error-fatal-gh0322.c++"
      "oldest-reader-scan-gh0325.c++"
      "nested-fail-cursors-gh0326.c++"
      "mapsize-fail-remap-gh0334.c++"
      "nested-begin-geo-undo-gh0448.c++"
      "del-put-error-poisons-txn-gh0757.c++")

  # The six units drive the probe-bus through probe-ctl.h++, whose
  # declarations gate on MDBX_PROBES: the definition moves to the merged
  # target (the five standalone targets carried it individually).
  if(TARGET t_issues-probes-defs)
    target_compile_definitions(t_issues-probes-defs PRIVATE MDBX_PROBES)
  endif()
  add_gtest_unit(t_issues-probes-defs flush-error-fatal-gh0322 SUITE flush_error_fatal_gh0322 LABELS "ut;ut.issues")
  set_property(TEST flush-error-fatal-gh0322 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes-defs oldest-reader-scan-gh0325 SUITE oldest_reader_scan_gh0325 LABELS "ut;ut.issues")
  set_property(TEST oldest-reader-scan-gh0325 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes-defs nested-fail-cursors-gh0326 SUITE nested_fail_cursors_gh0326 LABELS "ut;ut.issues")
  set_property(TEST nested-fail-cursors-gh0326 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes copy-range-fallback-gh0327 SUITE copy_range_fallback_gh0327 LABELS "ut;ut.issues")
  set_property(TEST copy-range-fallback-gh0327 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes copy-create-direct-gh0331 SUITE copy_create_direct_gh0331 LABELS "ut;ut.issues")
  set_property(TEST copy-create-direct-gh0331 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_ut(reader-lock-failure-gh0332 SOURCE "reader-lock-failure-gh0332.c++" LABELS "ut;ut.issues")
  set_property(TEST reader-lock-failure-gh0332 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_ut(remap-suspend-failure-gh0333 SOURCE "remap-suspend-failure-gh0333.c++" LABELS "ut;ut.issues")
  set_property(TEST remap-suspend-failure-gh0333 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes-defs mapsize-fail-remap-gh0334 SUITE mapsize_fail_remap_gh0334 LABELS "ut;ut.issues")
  set_property(TEST mapsize-fail-remap-gh0334 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes copy-renew-ousted-gh0337 SUITE copy_renew_ousted_gh0337 LABELS "ut;ut.issues")
  set_property(TEST copy-renew-ousted-gh0337 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes-defs nested-begin-geo-undo-gh0448 SUITE nested_begin_geo_undo_gh0448 LABELS "ut;ut.issues")
  set_property(TEST nested-begin-geo-undo-gh0448 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  add_gtest_unit(t_issues-probes-defs del-put-error-poisons-txn-gh0757 SUITE del_put_error_poisons_txn_gh0757 LABELS "ut;ut.issues")
  set_property(TEST del-put-error-poisons-txn-gh0757 APPEND PROPERTY
    ENVIRONMENT "MDBX_PROBES=1")
  # The data-file classic locks of an in-process sibling
  # (https://github.com/Mithril-mine/libmdbx-devel/issues/869): the refused
  # delete's own dxb descriptor and the failed-open cleanup are closed with
  # no restore of the sibling's locks. The legs arm the lck_setup_eacces
  # fault site through probe-ctl.h++ (the per-target define) and fork the
  # probe/contender children: POSIX-only (the fork choreography and the
  # classic per-process close rule itself), and the classic locks are forced
  # by the unit's own debug-flags guard.
  if(NOT WIN32)
    add_ut(sibling-dxb-locks-gh0869 SOURCE "sibling-dxb-locks-gh0869.c++" LABELS "ut;ut.issues")
    if(TARGET t_sibling-dxb-locks-gh0869)
      target_compile_definitions(t_sibling-dxb-locks-gh0869 PRIVATE MDBX_PROBES)
    endif()
    set_property(TEST sibling-dxb-locks-gh0869 APPEND PROPERTY
      ENVIRONMENT "MDBX_PROBES=1")
    # Standalone: it forks a child which leaves by exit(), and arms its fault sites through probe-ctl.h++ (the
    # per-target define).
    add_ut(thread-exit-gh1342 SOURCE "thread-exit-gh1342.c++" LABELS "ut;ut.issues")
    if(TARGET t_thread-exit-gh1342)
      target_compile_definitions(t_thread-exit-gh1342 PRIVATE MDBX_PROBES)
    endif()
    set_property(TEST thread-exit-gh1342 APPEND PROPERTY
      ENVIRONMENT "MDBX_PROBES=1")
  endif()
  # The tolerated failed nested commit of the scenario harness
  # (https://github.com/Mithril-mine/libmdbx-devel/issues/875): the pin
  # fails every nested commit of the nested actor with MDBX_MAP_FULL
  # through the probe-bus file IPC, so it needs the sites compiled in.
  # No MDBX_PROBES=1 set_property, unlike the neighbours: the child is
  # activated by MDBX_PROBE_CTL alone, which the library's lazy init
  # treats as ACTIVE|IPC.
  add_ut(nested-commit-dbfull-gh0875 SOURCE "nested-commit-dbfull-gh0875.c++" LABELS "ut;ut.issues")
  set_property(TEST nested-commit-dbfull-gh0875 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_EXE=$<TARGET_FILE:mdbx_test>")
endif()

# Tests requiring the tools (MDBX_BUILD_TOOLS, the mdbx_dump/load/stat binaries).
if(MDBX_BUILD_TOOLS)
  add_gtest_unit(t_issues-tools dump-truncation-gh0070 SUITE dump_truncation_gh0070 LABELS "ut;ut.issues")
  set_property(TEST dump-truncation-gh0070 APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
  add_gtest_unit(t_issues-tools dump-arg-order-gh0071 SUITE dump_arg_order_gh0071 LABELS "ut;ut.issues")
  # APPEND, never a replacement: the ENVIRONMENT chain of the registration
  # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
  set_property(TEST dump-arg-order-gh0071 APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>")
  add_gtest_unit(t_issues-tools control-char-names-gh0072 SUITE control_char_names_gh0072 LABELS "ut;ut.issues")
  set_property(TEST control-char-names-gh0072 APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>;MDBX_TOOL_STAT=$<TARGET_FILE:mdbx_stat>")
  add_gtest_unit(t_issues-tools gc-count-clamp-gh0076 SUITE gc_count_clamp_gh0076 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-tools load-flags-restore-gh0312 SUITE load_flags_restore_gh0312 LABELS "ut;ut.issues")
  add_gtest_unit(t_issues-tools dump-a-nul-raw-keys-gh1235 SUITE dump_a_nul_raw_keys_gh1235 LABELS "ut;ut.issues")
  # APPEND, never a replacement: the ENVIRONMENT chain of the registration
  # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
  set_property(TEST dump-a-nul-raw-keys-gh1235 APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
  add_gtest_unit(t_issues-tools dupsort-main-dump-gh1268 SUITE dupsort_main_dump_gh1268 LABELS "ut;ut.issues")
  # APPEND, never a replacement: the ENVIRONMENT chain of the registration
  # (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
  set_property(TEST dupsort-main-dump-gh1268 APPEND PROPERTY
      ENVIRONMENT "MDBX_TOOL_DUMP=$<TARGET_FILE:mdbx_dump>;MDBX_TOOL_LOAD=$<TARGET_FILE:mdbx_load>")
endif()

# The scenario-harness (tests/framework, the mdbx_test tool) behavior pin of
# issue https://github.com/Mithril-mine/libmdbx-devel/issues/658: drives
# mdbx_test itself as a child process and asserts the properties its
# multi-actor scenarios must hold.
add_ut(actor-prng-seed-gh0658 SOURCE "actor-prng-seed-gh0658.c++" LABELS "ut;ut.issues")
# APPEND, never a replacement: the ENVIRONMENT chain of the registration
# (the ASAN options, the scale, MDBX_TST_UNIT_NAME) must survive
set_property(TEST actor-prng-seed-gh0658 APPEND PROPERTY ENVIRONMENT "MDBX_TEST_EXE=$<TARGET_FILE:mdbx_test>")

# The per-cluster whole-binary entries (the add_gtest_full() helper, issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/798): each runs its
# cluster's binary unfiltered, all its units in the one process under
# --gtest_shuffle, so the "unit restores process-global state" rule of
# tests/AGENTS.md is enforced by CI instead of a manual run (the gh0116
# dangling-logger class of leak). The TIMEOUT is the sum of the cluster's
# per-unit manifest bases (tests/test-timeouts.cmake) - the ~3x reference
# envelope of the whole-binary run, the calibration one level up; the value
# rides the same directory scale call below. PROBES mirrors the filtered
# entries: only the clusters carrying the probe-driven units' own
# MDBX_PROBES=1 exports pass it on (the activation engages the
# per-operation probe sites of every unit in the run - a cost the
# unactivated calibration does not cover, see add_gtest_full()). The gated
# clusters keep their entries tied to their targets (the tools/probes
# gates, the POSIX-only pairs): where the target is absent the entry is
# absent, like get-cached-full.
add_gtest_full(t_issues-txn issues-txn-full TIMEOUT 3000 PROBES LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-cursor-tree issues-cursor-tree-full TIMEOUT 1230 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-cxx-api issues-cxx-api-full TIMEOUT 630 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-env-io issues-env-io-full TIMEOUT 1200 PROBES LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-gc-defrag issues-gc-defrag-full TIMEOUT 1140 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-fork issues-fork-full TIMEOUT 750 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-tools issues-tools-full TIMEOUT 300 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-posix-env issues-posix-env-full TIMEOUT 240 LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-posix-fork issues-posix-fork-full TIMEOUT 390 LABELS "ut;ut.issues;ut.heavy")
if(TARGET t_issues-posix-fork)
  # the first-open-choice-race-gh0891 whole-binary path's fresh-process racer
  # re-execs this cluster's binary from this entry (the only one where the
  # chosen-word premise breaks): the path comes from the registration, since
  # executable_dir() falls back to "." where /proc/self/exe is missing (the
  # mapsize-fail-ro-gh0334 shape). The gate is the add_gtest_full() absence
  # guard's own condition: the cluster's target (and so this TEST) does not
  # exist on the Windows/macOS configure, where naming the TEST would fail
  # the configure.
  set_property(TEST issues-posix-fork-full APPEND PROPERTY
               ENVIRONMENT "MDBX_TEST_GH891_SELF=$<TARGET_FILE:t_issues-posix-fork>")
endif()
add_gtest_full(t_issues-probes issues-probes-full TIMEOUT 450 PROBES LABELS "ut;ut.issues;ut.heavy")
add_gtest_full(t_issues-probes-defs issues-probes-defs-full TIMEOUT 210 PROBES LABELS "ut;ut.issues;ut.heavy")

# Scale the registered tests' TIMEOUTs by the platform/configuration factor
# (see cmake/utils.cmake): the per-directory call keeps the issues' tests in
# their own directory scope covered.
mdbx_scale_dir_test_timeouts()

# The in-test soft budget (tests/AGENTS.md, "Test timeouts"): the
# nested-loose-count-gh0067 and cmp-acquire-edge-gh1132 units carry the
# MDBX_TST_TIMEOUT_SKIP() preamble, so the export must follow the call above -
# the shared helper derives it from the final (scaled) TIMEOUT, the same 3/4
# share as the heavy units' loop at the bottom of tests/CMakeLists.txt.
mdbx_set_gtest_runtime_limit(nested-loose-count-gh0067)
mdbx_set_gtest_runtime_limit(cmp-acquire-edge-gh1132)
