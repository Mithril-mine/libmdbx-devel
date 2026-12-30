# Per-test CTest TIMEOUT values, in seconds (the hard runaway cap).
#
# Reference calibration: the value is ~3x the test's runtime in its slowest
# REFERENCE configuration - the x86-64 Linux cells (the per-test metrics
# artifacts of the nightly/gate runs; the ASan builds are usually the
# slowest of them) - rounded up to a 30s boundary; tests never measured in
# CI get a generous default. The systematically slower setups (the
# ARM64/ARM runners, Darwin, the Debug builds) are NOT bumped here: at the
# configure step their TIMEOUTs are multiplied by the
# MDBX_TEST_TIMEOUT_SCALE platform/configuration factor
# (applied by mdbx_scale_dir_test_timeouts() from cmake/utils.cmake), so a
# platform-specific need is resolved
# by that scale (or its -DMDBX_TEST_TIMEOUT_SCALE override) and never by
# inflating the reference values - the two mechanisms are one scheme and
# must not double-count (see tests/AGENTS.md, "Test timeouts").
# add_gtest()/add_ut() look the timeout up here and FAIL
# the configure step when an entry is missing - every registered test must
# carry an explicit TIMEOUT (see tests/AGENTS.md, "Test timeouts").
#
# Keep the list sorted; update the value when a test or a configuration
# grows slower (the CI trend data lives in the cell-metrics artifacts).
# Some entries belong to units that only certain configurations register
# (the Windows-only, the tools/probes-gated, the special-builds ones): a
# given configuration carries entries it does not register - that is
# expected, the gate above only fails on a MISSING entry.
# An entry may also need a raise for a shape the scale does not cover: the
# Windows-x86-64 cells carry no scale factor. The calibration case:
# nested-loose-count-gh0067 passed in 26.47s on win-msvc-v143-win32-release
# at the 30s edge, five Windows release cells died on it with no timing
# data - ~3x of the one measured reference gives ~80s, the 120 of 4d7249299
# stood until the ceiling kills raised it (see the entry's comment).
# The same shape, flush-heavy: dropped-table-cursor-baddbi-gh0976 runs nine
# subtests, each its own environment with several flushed commits
# (write_file_io, the Windows FlushFileBuffers per commit) - ~8ms on the
# Linux reference, but a single slow flush on a noisy Windows runner is
# multi-second (the dbi-slot-clc-publication-gh1094 cell's evidence), and
# the 30s boundary died on win-msvc-v145-shared-off with the same no-timing
# signature; 120 repeated the gh0067 calibration.
# The disk of a shared Linux runner stalls as well: for about 40 seconds a
# synchronous write took from 0.2 to 1.5s there, and a unit that makes 2000 of
# them died at the 30s boundary
# (https://github.com/Mithril-mine/libmdbx-devel/issues/1297). The lightest
# environment makes three of them too: the lock file is synchronized twice at
# the first open, the data file once at the last close. So a unit that opens ten
# environments or more is above the floor, for it has to outlive such a stall:
# alldups-single-value-gh0688 makes 317 of these writes, and from 28 up to 92 are
# made by both-range-single-miss-hollow-gh0674, crafted-meta-v039,
# cursor-put-current-at-eof-gh0958, cut-txn-error, dump-a-nul-raw-keys-gh1235,
# fork-env-locks-gh0329, geometry-mapping-gh0315, lck-contention,
# meta-validate-corpus, missed-backward-keeps-eof-gh0967,
# nested-commit-dbfull-gh0875, pair-equal-miss-gh0305,
# prev-after-next-miss-gh0966, release-cache-on-close, table-lifecycle-matrix.
set(MDBX_TEST_TIMEOUTS
  "absent-open-anomaly-gh0987=30"
  "absent-snapshot-table-codes-gh0630=30"
  # actor-prng-seed-gh0658: the 150 covers two mdbx_test children bounded by
  # the in-test 60s lifetime budget each (the budget is sized for the
  # Windows cells' process-spawn latency, see the unit's kChildRunSeconds
  # comment), not the unit's own ~1s reference runtime.
  "actor-prng-seed-gh0658=150"
  "alias-orphan-reservations=30"
  "alldups-single-value-gh0688=120"
  # api-contract-gh0319: the 690 was the manifest's initial calibration
  # (ec6f05604, then named gh0319), ~3x of the ~230s its slowest reference
  # configuration read on the day. The geometry relief of
  # [PR 1156](https://github.com/Mithril-mine/libmdbx-devel/pull/1156)
  # collapsed the Linux/valgrind leg (1311s to 183.5s at -j48,
  # [issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)),
  # but this base keys on the Windows cell: the 90s trial timed out there
  # (win-mscl-x64, 90.02s) - the 512-fork pp7 is POSIX-only and does not run
  # there, the cell's cost is its own; 690 stays until that is re-measured.
  "api-contract-gh0319=690"
  "append-positioning-gh0066=30"
  "backlog-error-message-gh0096=30"
  "both-range-single-miss-hollow-gh0674=60"
  "buffer-aliasing=30"
  "buffer-alloc-contract-gh0099=30"
  "buffer-assign-noexcept-gh0078=30"
  "buffer-clone-silo=30"
  "buffer-empty-append-gh0025=30"
  "buffer-empty-copy=30"
  "buffer-extra=30"
  "buffer-move-assign-gh0024=30"
  "buffer-null-source=30"
  "buffer-self-storage-gh0094=30"
  "buffers=30"
  "bunches-removal=30"
  "cache-get=30"
  "cached-oldest-clamp-gh0081=30"
  "checkpoint-keeps-handle-gh0089=30"
  "chk-callback-error-gh0314=30"
  # chk-exit: the 150 is the 2026-12-23 re-calibration (7fafe0ded) - 3x of the
  # 44.6s ASan reference runtime of the nightlies, rounded up to the 30s
  # boundary. The valgrind relief of the unit's bulk
  # ([issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074))
  # collapses only the detector's wall (895s of the 2026-12-20 sweep, 360s of
  # the 2026-12-25 -j48 re-measure, 48.5s solo after the relief) - the ASan
  # leg this base keys on is untouched, so the value stays.
  "chk-exit=150"
  "chk-tables-reset-gh0093=30"
  "chk-verdicts=90"
  "cmp-acquire-edge-gh1132=60"
  "commit-latency=30"
  "commit-write-error-gh0321=30"
  "compact-copy-pipe-gh0309=30"
  "compacting-copy-hang-gh0171=30"
  "control-char-names-gh0072=30"
  "copy-create-direct-gh0331=30"
  "copy-create-mode-gh0331=30"
  "copy-dest-safety-gh0112=30"
  "copy-fd-limit-gh0310=30"
  "copy-no-fallocate-gh0330=30"
  "copy-onto-self-gh0450=30"
  "copy-ops=90"
  "copy-range-fallback-gh0327=30"
  "copy-renew-ousted-gh0337=120"
  "count-legacy-size-gh0068=90"
  "crafted-meta-v023=30"
  "crafted-meta-v039=60"
  "crafted-meta-v636=30"
  "crash-safety=30"
  # crash-storm: its two cases report a stranded lock by the 60s watchdog of
  # their children, each in its turn, so the limit is above both.
  "crash-storm=150"
  "crash-windows=60"
  "crunched-delete=120"
  "cursor-api=30"
  "cursor-batch=30"
  "cursor-closing=30"
  "cursor-contracts=30"
  "cursor-full-txn-error-gh0870=30"
  "cursor-get-key-untouched-gh0940=30"
  "cursor-multis=30"
  "cursor-put-current-at-eof-gh0958=60"
  "cut-txn-error=60"
  "cyclic-branch-drop-gh0074=30"
  "dbi=30"
  "dbi-defer=30"
  "dbi-handle-lifetime-gh1003=120"
  "dbi-nested-txn=30"
  "dbi-rename-stale-gh0106=30"
  "dbi-slot-clc-publication-gh1094=60"
  "dead-owner=90"
  "deepness-clamp-gh0085=30"
  "deferred-shrink-converge-gh0173=120"
  # defrag-contract: the 600 dated to the unit's own creation calibration
  # (bfe13b3f2), long before the geometry relief of
  # [PR 1156](https://github.com/Mithril-mine/libmdbx-devel/pull/1156); the
  # 2026-12-25 re-measure at -j48 with that relief reads 12.9s under valgrind
  # and 0.12s native
  # ([issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)) -
  # a Linux-only basis, while the Windows-x86-64 cells carry no scale factor
  # (see the head comment). There, on win-mingw-64-release-shared-on-mscrt-on
  # and win-mscl-x64-release-shared-on-mscrt-on the completed runs read
  # 0.90s-46.07s (the 46.07s of run 51853876683, the 34.49s of the same
  # day's full-scope night, run 51706744674), and the 30s boundary killed
  # the unit twice per cell that day
  # ([issue 1205](https://github.com/Mithril-mine/libmdbx-devel/issues/1205);
  # runs 51861155444, 51863843975: the 30.01s/30.04s timeouts mid-cycle in
  # the flush-heavy structure_limit_is_not_an_error subtest); the
  # v143-win32 shape (run 51835531906, the two slowest subtests 13.6s before
  # the kill) agrees. The 150 is ~3x of the 46.07s measured, rounded up to
  # the 30s boundary.
  "defrag-contract=150"
  "defrag-cursors=240"
  "defrag-cycle=330"
  "defrag-dirty-txn-gh0306=270"
  "defrag-gc-binding=510"
  "defrag-goal-edge-gh0600=30"
  "defrag-no-progress-gh0614=30"
  "defrag-shared-page-gh0082=360"
  "defrag-steady=90"
  "del-put-error-poisons-txn-gh0757=30"
  "delete-after-tail=30"
  "delete-range-contracts=300"
  "depthmask-height-gh0485=30"
  "distance-fulldepth-dupset-gh0453=30"
  "distance-scroll-distribute=120"
  "distribute-invalid-args-gh0033=30"
  "doubtless-positioning=240"
  "dropped-table-cursor-baddbi-gh0976=120"
  "dump-a-nul-raw-keys-gh1235=60"
  "dump-arg-order-gh0071=30"
  "dump-truncation-gh0070=30"
  "dup-cursor-fulldepth-gh0084=60"
  "dupfix-addodd=30"
  "dupfix-multiple=300"
  "dupset-height-seek-gh0454=30"
  "dupset-miss-inner-cursor-gh0917=30"
  "dupset-reduce-set-gh0388=30"
  "dupsort-seek-value-gh0378=60"
  "early-close-dbi=30"
  "empty-commit-noop-gh0064=30"
  "enumerate-tables-race-gh0341=30"
  "env-delete-absent-files-gh0981=30"
  "env-delete-orphan-gh0345=30"
  "env-delete-unused-gh0336=30"
  "env-maintenance=30"
  "env-open-contention-gh0317=150"
  "env-params=30"
  "envinfo-mode-gh0338=30"
  "erase-literal-overload-gh0090=30"
  "estimate=30"
  "estimate-distance-sign-gh0086=30"
  "estimate-zero-pages-gh0075=90"
  "exceptions=30"
  "exclusive-durable-iopath-gh0179=150"
  "first-open-choice-race-gh0891=30"
  "fluent-params=30"
  "flush-error-fatal-gh0322=30"
  "foliage-dupfix=30"
  "foliage-nav=30"
  "fork-env-locks-gh0329=60"
  "fork-in-write-gh1351=60"
  "fork-mutex-child-gh0324=30"
  "fork-registration-gh1350=30"
  "futex-busy-ladders-gh0733=30"
  "gc-count-clamp-gh0076=30"
  "gc-dense-packing=1320"
  "gc-dense-solve=60"
  "gc-duplicate-page-gh0083=30"
  "gc-handle-guard-gh0069=90"
  "gc-info-visitor-gh0088=90"
  "gc-list-walk-gh0619=30"
  "gc-retire=90"
  "gc-store-retired=30"
  "geometry-mapping-gh0315=60"
  "get-cached=30"
  "get-ex=30"
  "global-init=30"
  "hex-base64-base58=30"
  "io-budget=60"
  "json-int-zero-gh0087=30"
  "key-comparators=30"
  "key-from=30"
  # kick-laggards-retired-revalidate-gh1049: the four kick rounds land in
  # milliseconds (measured x86-64 Linux: Debug 0.02s, ASan 0.07s per single run,
  # 10 Debug runs green); the value is the manifest floor, the unit's own budget
  # (kBudgetSeconds=20 native, scaled) bounds a degraded run
  "kick-laggards-retired-revalidate-gh1049=30"
  "killed-writer-recovery-gh0328=30"
  "lck-contention=60"
  "lck-less=60"
  "lck-livepid=30"
  "lck-livepid-legacy=30"
  "lckless-ro-txn-gh0316=30"
  "load-flags-restore-gh0312=90"
  "load-nul-line-gh0485=30"
  "load-purge-longkey-gh1280=30"
  "load-purge-multitable-gh0485=30"
  "lock-events=60"
  "locking2001-recovery-gh0201=30"
  "log-file-selftest=30"
  "lookup-scan-results-gh0098=30"
  "maindb-ordinal=30"
  "managed-dtor-lifetime-gh0060=30"
  "managed-lifecycle=30"
  "mapsize-fail-remap-gh0334=30"
  "mapsize-fail-ro-gh0334=30"
  "mechanics-measure=30"
  # meta-alias-exclusive-commit-gh0380: the 30.01s kill at the 30s floor on
  # win-mscl-x64-release-shared-on-mscrt-on
  # ([PR 1214](https://github.com/Mithril-mine/libmdbx-devel/pull/1214),
  # [issue 1216](https://github.com/Mithril-mine/libmdbx-devel/issues/1216))
  # landed right after the meta-commit/alias transport refactor (3f2c23e37,
  # [issue 1086](https://github.com/Mithril-mine/libmdbx-devel/issues/1086)):
  # the refactored path's Windows runtime is the suspect, its investigation
  # rides the #1086 lane - here the base is only lifted to the temporary x2 of
  # the observed kill until the Windows wall is re-measured.
  "meta-alias-exclusive-commit-gh0380=60"
  "meta-undo-fault-injection-gh0882=90"
  "meta-validate-corpus=60"
  # missed-backward-keeps-eof-gh0967: the 120 was the 2026-12-20 memcheck
  # sweep's base (1d784e3dc of
  # [PR 1066](https://github.com/Mithril-mine/libmdbx-devel/pull/1066)), taken
  # before the geometry relief of
  # [PR 1156](https://github.com/Mithril-mine/libmdbx-devel/pull/1156); the
  # 2026-12-25 re-measure at -j48 with that relief reads 14.5s under valgrind
  # and 0.02s native
  # ([issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)):
  # the floor's 30x42 = 1260s ceiling is ~87x the measured. The 60 is for its
  # synchronous writes, see the header.
  "missed-backward-keeps-eof-gh0967=60"
  "multi-page-nav=30"
  "multiple-iovlen=30"
  "multivalue-nav=30"
  "nested-begin-geo-undo-gh0448=60"
  "nested-child-refusal-gh0092=30"
  "nested-commit-dbfull-gh0875=60"
  "nested-drop-abort=30"
  "nested-fail-cursors-gh0326=30"
  # nested-loose-count-gh0067: the 26.47s win-msvc-v143-win32-release calibration
  # does not cover the other Windows cells - both observations there are kills
  # at the 120s ceiling, the real duration unknown: 121.60s on
  # win-cxx-v142-win2022-win32-release-std20
  # (https://github.com/Mithril-mine/libmdbx-devel/pull/1093), 120.45s on
  # win-mingw-64-release-shared-on-mscrt-on
  # (https://github.com/Mithril-mine/libmdbx-devel/pull/1151) - the Linux
  # reference runs the unit in fractions of a second; 180 covers both
  # measured worst cases
  "nested-loose-count-gh0067=180"
  "nested-rollback-gh0103=30"
  "nested-rollback-restart-gh0103=30"
  "nested-spill-abort-gh0010=510"
  "nested-spill-lookup-gh0342=270"
  "next-multiple-fresh-gh0687=30"
  "node-offset-upper-gh0057=30"
  "nofmt-log-truncation-gh0116=30"
  "non-error-results-gh0102=30"
  "nonwritemap-meta-torn-read-gh0710=90"
  "ntflush-granularity-gh0847=30"
  "oldest-reader-scan-gh0325=30"
  "open=30"
  "open-by-name-not-stale-gh0995=30"
  "open-names-flags-gh0107=30"
  "open-stderr-quiet-gh0535=30"
  "options-flags-roundtrip-gh0318=30"
  "overload-resolution-gh0101=30"
  "overwrite-live-dest-gh0058=30"
  "pagesize-probe-meta0-gh0485=30"
  "pair-equal-miss-gh0305=60"
  "parameters=30"
  "parent-death-cascade=30"
  "pnl=30"
  # posix2001-owner: opens more than twenty environments, which is 60
  # synchronous writes, and the disk of a shared runner stalls for 40s
  # sometimes (https://github.com/Mithril-mine/libmdbx-devel/issues/1297).
  "posix2001-owner=60"
  "prev-after-next-miss-gh0966=60"
  "probe-ctl-self-deadlock-gh0960=30"
  "probes=30"
  "probes-ipc=120"
  "put-current-dangling-gh0485=30"
  "put-flags=90"
  "put-matrix=30"
  "pwritev-short-write=30"
  "raii-lifecycles=30"
  "range-delete-semantics-gh0311=120"
  "rdt-length-clamp-gh0079=30"
  "reader-lock-failure-gh0332=30"
  "reader-slot-producer-fence-gh1048=60"
  "release-cache-on-close=60"
  "release-cursors-export-gh0485=30"
  "remap-suspend-failure-gh0333=30"
  "rename-abort-restore-gh0307=150"
  "rename-dbi=30"
  "repeated-delete-tail-gh0301=60"
  "replace-alias-cursor-gh0056=30"
  "resize-with-reader-gh0154=120"
  "retired-pages-reserve-gh0605=30"
  "reverse-insertions=30"
  "rkl=30"
  # ro-txn-corrupted-under-commit-gh0380: the 90 was the same 2026-12-20 memcheck sweep's
  # base (1d784e3dc of
  # [PR 1066](https://github.com/Mithril-mine/libmdbx-devel/pull/1066)), sized for the unit's
  # by-design valgrind wall (the round-budget deadline at the detector's x42); the unit now pares
  # its budget to a quarter under valgrind
  # ([issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)) and the solo
  # memcheck re-measure on that shape reads 251.5s - the sweep formula (the wall x the 1.3
  # wide-cell margin, over the x42 factor, rounded up to the 30s boundary) gave the pared
  # shape's floor 30 on the Linux-only basis, the same as the defrag-contract lowering above;
  # the Windows cells (no scale factor) ran at its edge - 20.01s-20.14s in the four reads
  # of the pair, all passed (runs 51861155444, 51863843975), under the runner variance wave
  # that killed defrag-contract there
  # ([issue 1205](https://github.com/Mithril-mine/libmdbx-devel/issues/1205)). The 90 is
  # ~3x of the 20.14s measured, rounded up to the 30s boundary - the sweep's own base, the
  # valgrind ceiling at ~15x of the solo measure and ~7.5-9x of the corpus contention;
  # native stays deadline-bound at ~20s.
  "ro-txn-corrupted-under-commit-gh0380=90"
  # The reference release solo run is ~2.2s (732 fork+exec'd tool invocations
  # per whole unit, counted statically and by strace over execve — the
  # extension raised the count +118% from the baseline's 336; the
  # named-tables and byte-equal re-dump legs of the round-trip corpus
  # included); the entry was raised from 90 as the conservative
  # re-calibration for the added legs, the spawn-dominated sanitizer legs
  # assumed at ~3x.
  "roundtrip-fuzz=120"
  "rthc-lckless-dtor-gh0016=30"
  "safe-middle-overflow-gh0028=30"
  "scan4seq=30"
  "second-open-locks-gh0059=30"
  "set-range-past-end-gh689=30"
  "shrink-retry-option-gh0170=30"
  "shrink-retry-throttle-gh0170=60"
  "shrink-throttle-scope-gh0217=60"
  # sibling-dxb-locks-gh0869: the 90 was the same 2026-12-20 memcheck sweep's
  # base (1d784e3dc of
  # [PR 1066](https://github.com/Mithril-mine/libmdbx-devel/pull/1066)), taken
  # before the geometry relief of
  # [PR 1156](https://github.com/Mithril-mine/libmdbx-devel/pull/1156); the
  # 2026-12-25 re-measure at -j48 with that relief reads 14.1s under valgrind
  # and 0.02s native
  # ([issue 1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)):
  # the floor's 30x42 = 1260s ceiling is ~89x the measured.
  "sibling-dxb-locks-gh0869=30"
  "slain-dirty-basal-commit-gh1023=30"
  "slice-pod=30"
  "slice-view=30"
  "stale-grow-request-gh0592=30"
  "stale-subtree-record-gh0304=30"
  "stat-info=30"
  "stat-readers-lckless-gh0485=30"
  "stat-summary-scan-gh0108=30"
  "stub-write-errors-gh0203=30"
  "subpage-offset-upper-gh0176=30"
  "subtree-root-corrupt-gh0017=30"
  "support-eintr-selftest=30"
  "sync-bytes-threshold-gh0485=30"
  "sysraminfo-memunit-gh0339=30"
  "sysraminfo-process-limit-gh0054=30"
  "table-lifecycle-matrix=60"
  "tables-and-chk=30"
  "templates-compile-gh0100=30"
  "test-env-selftest=30"
  "thread-exit-gh1342=30"
  "tool-runner-win32-failures-gh0970=30"
  "transcoders-matrix=30"
  "transforms=30"
  "tree-height-bounds-gh0063=30"
  "troika-fsm=30"
  "try-insert-bool-gh0023=30"
  "txn=60"
  "txn-amend-first-write-gh0696=30"
  "txn-amend-ro-env-gh0694=30"
  "txn-dataops=30"
  "txn-lifecycle-stress-gh0011=900"
  "txn-metadata=30"
  "txn-park=30"
  "txn-park-clone-gh0104=30"
  "txn-park-clone2-gh0104=360"
  "txn-park-gh0104=30"
  "txn-read-contract-gh0097=30"
  "txn-slicing-gh0077=30"
  "u16string-length-gh0026=30"
  "upsert-alldups=30"
  "validation-flag-roundtrip-gh0030=30"
  "value2key=30"
  "walk-contracts=30"
  "warmup-gc-limit-gh0114=30"
  "weak-checkpoint-open-gh0182=60"
  "windows-lck-race=900"
  "windows-mmap-extent=60"
  "writemap-dirty-counters-gh0117=30"
  "writemap-nosync-flush-gh0065=30"
  "z2-crud-refuse-gh0691=30"
  "zero-element-size-gh0073=30"
  "zero-length-replace-gh0444=30")
