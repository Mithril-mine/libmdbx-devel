# Repository Structure & Module Classification

> Part of the [Skynet project index](README.md).
> Precise, evidence-based map of the repository for refactoring work: for every `src/` module
> this document records its **role**, **key symbols** and **notes/invariants** (verified against
> headers and sources at scan time). Where an abbreviation expansion is unknown it is stated
> explicitly rather than guessed.

---

## 1. Root level

| Path | Kind | Description |
| --- | --- | --- |
| `CMakeLists.txt` | build | Main CMake build (1619 lines). Detects amalgamated layout (`MDBX_AMALGAMATED_SOURCE=TRUE`, expects `mdbx.c`/`mdbx.h`/`mdbx-internals.h` at root) vs development layout (`FALSE`, expects `.git` + `src/` tree). Includes `cmake/{utils,compiler,profile}.cmake`, runs `semver_provide()` for versioning, generates `src/config.h` from `src/config.h.in`, builds library (static/shared), tools, C++ API (`MDBX_BUILD_CXX`), examples, tests. |
| `GNUmakefile` | build | Legacy GNU Make build (1105 lines), GNU Make >= 3.81 + bash. Targets: `all`, `lib`, `tools`, `check`, `smoke`, `test`/`test-*` (assertion/ci/ci-extra/asan/leak/singleprocess/ubsan/memcheck/long), `dist` (currently prints "amalgamation no longer required"), `docsite` (unified docs site), `books`, `memcheck`, `cross-gcc`, `cross-qemu`, `gcc-analyzer`, `reformat`, `release-assets`, `options`, `help`. Variables: `MDBX_DEBUG`, `MDBX_CHECKING`, `MDBX_BUILD_OPTIONS`, `GNUMAKE_EXTRA_CMAKE` (the extra CMake args the make-driven scheduled jobs forward into every configure), `MDBX_BUILD_TIMESTAMP`, `MDBX_BUILD_CXX`, `MDBX_BUILD_METADATA`, `CC/CXX/CFLAGS/CXXSTD`. Compiler flags are auto-probed (C11, LTO/IPA, `-fno-semantic-interposition`...). |
| `Makefile` | build | Thunk: forwards every known target to `GNUmakefile` via `gmake`. |
| `conanfile.py` | build | Conan recipe (>= 2.7). Package `mdbx`, `package_type=library`, `revision_mode=scm`. ~40 `mdbx.*` options mirroring `options.h` (locking, cacheline_size, bigfoot, dbi_lockfree, dbi_sparse, pgop_stat, profgc, refund, env_checkpid, force_assertions, mmap_*, trust_rtc, txn_checkowner, avoid_msync, build_cxx, build_tools, disable_validation, without_msvc_crt...). |
| `mdbx.h` | public API | C API single header. Doxygen groups: `c_err` Error handling, `c_opening` Opening & Closing, `c_transactions`, `c_dbi` Tables, `c_crud` CRUD, `c_cursors`, `c_statinfo`, `c_settings`, `c_debug`, `c_rqest` Range query estimation, `c_extra`, `api_macros`, `sync_modes`, `value2key`/`key2value`, `chk` Checking and Recovery (internal for `mdbx_chk`). |
| `mdbx.h++` | public API | C++ API single header; includes `mdbx++/begin.h++`, `decl_{slice,buffer,core,env,txn,cursor,exceptions,transcoders}.h++`, `impl_*.h++`, `end.h++`. |
| `AGENTS.md` | rules | Agent instructions: build/test with CMake+CTest on at least Linux and Windows; LLVM code style. |
| `COPYRIGHT`, `LICENSE`, `NOTICE` | legal | Apache-2.0, license-change explanation. |
| `ChangeLog*.md` | docs | Changelogs per version (0.09, 0.10, 0.12, 0.13, Old). |
| `.clang-format`, `.cmake-format.yaml` | style | Formatting rules (LLVM). |
| `docs/` | docs | Doxygen: `Doxyfile.in`, CSS/HTML assets, logo. |
| `examples/` | docs/code | `example-mdbx.c`, `example-mdbx.c++`, `sample-bdb.txt`, `c/` (C examples + `c/pcrf/`), `c++/` (C++ examples), `common/` (shared helpers), `config-store/` (end-to-end tutorial project). |
| `.github/workflows/` | CI | GH Actions: linux, macos, windows-msvc, windows-mingw, windows-mscl, cxx-msvc, android. |
| `.sourcecraft/ci.yaml` | CI | SourceCraft CI: workflows `ci-linux-debug-gcc`, `ci-linux-debug-clang`, `ci-linux-release-spilling`; cubes image `dh-mirror.gitverse.ru/jakoch/cpp-devbox:forky-latest`; env `MDBX_BUILD_OPTIONS=-DMDBX_CHECKING=2 -DMDBX_DEBUG=0 -DMDBX_FORCE_ASSERTIONS=1 -DMDBX_DEBUG_SPILLING=1`; runs `tests/ci/ci.sh`; daily cron 03:42 UTC. |
| `.codeassistant/mcp.json` | tooling | MCP config for SourceCraft API (issues/PRs/runs/labels tools). |

---

## 2. `src/` — core engine

Compilation: each module is a separate translation unit; every `.c` includes `internals.h`.
`CMakeLists.txt` lists the sources explicitly; `GNUmakefile` has a parallel list.
`MDBX_INTERNAL` linkage (see `essentials.h`): in non-amalgamated build = plain external
linkage; in amalgamated build (`xMDBX_ALLOY`) = `static`.

### 2.0 Foundation headers (layering)

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `preface.h` | Platform preamble: defines `_GNU_SOURCE`, `_FILE_OFFSET_BITS 64`, `_POSIX_C_SOURCE 200809L`, Windows predefines (`_WIN32_WINNT 0x0A00`, `UNICODE`, `NOMINMAX`), MSVC minimum version check (19.00.24234), compiler guards. | `IS_WINDOWS`, `__restrict`, MSVC pragma shims. |
| `essentials.h` | Internal umbrella #1: pulls `preface.h`, `options.h`, `osal.h`, `atomics-types.h`, `layout-dxb.h`, `layout-lck.h`; defines `LIBMDBX_INTERNALS`, `MDBX_DEPRECATED`, `MDBX_INTERNAL`, `MIN/MAX_MAPSIZE`, `bin128_t`, logger union. | `MDBX_INTERNAL`, `bin128_t`, `MAX_PAGENO`/`PAGELIST_LIMIT` interplay. |
| `options.h` | All `MDBX_*` build options (defaults + comments): `MDBX_BUILD_CXX`, `MDBX_CHECKING`, `MDBX_DEBUG`, `MDBX_LOCKING`, `MDBX_USE_OFDLOCKS`, `MDBX_ENABLE_*` (BIGFOOT, DBI_SPARSE, DBI_LOCKFREE, REFUND, PGOP_STAT, PROFGC, BUNCHES_REMOVAL), `MDBX_WITHOUT_MSVC_CRT`, `MDBX_AVOID_MSYNC`, `MDBX_MMAP_*`, `MDBX_DISABLE_VALIDATION`, `MDBX_WORDBITS`, `MDBX_CACHELINE_SIZE`, `MDBX_DPL_CACHE_NPAGES`, `MDBX_DEBUG_SPILLING`, `MDBX_DEBUG_GCU` etc. | Primary reference: `make options`. |
| `config.h.in` | CMake-configured platform config template → generated `src/config.h` (in build dir). | Included via `MDBX_CONFIG_H`. |
| `layout-dxb.h` | On-disk datafile format. | `MDBX_MAGIC` (56-bit prime `0x59659DBDEF4C11`), `MDBX_DATA_VERSION 3`, `MDBX_DATA_MAGIC`/`_LEGACY_COMPAT`/`_LEGACY_DEVEL`; `FREE_DBI 0`, `MAIN_DBI 1`, `CORE_DBS 2`; `NUM_METAS 3`; `pgno_t` (uint32, DB up to 2^44 bytes at 4K), `txnid_t` (uint64, `MAX_TXNID = SAFE64_INVALID_THRESHOLD-1`), `indx_t` (uint16); `tree_t` (flags, height, dupfix_size, root, branch/leaf/large_pages, sequence, items, mod_txnid); `geo_t` (grow_pv/shrink_pv packed 16-bit, lower/upper/now/end_pgno, first_unallocated); `meta_t` (magic_and_version, two-phase `txnid_a`/`txnid_b`, validator_id, extra_pagehdr, geometry, gc/main trees, canary). |
| `layout-lck.h` | Lock-file format. | `MDBX_LOCK_VERSION 8`; per-locking-flavor `osal_ipclock_t` (`win32files`→void, `SYSV`→pid, `POSIX2001/2008`→pthread_mutex_t, `POSIX1988`→sem_t, `FUTEX`→the owner word with the waiters flag in its top bit, `src/lck-futex.c`) and `MDBX_LCK_SIGN`; `gc_prof_stat_t` (GC read/search times, pnl_merge stats); `pgop_stat_t` (newly, cow, clone, split, merge, spill, unspill, wops, msync, fsync, prefault, mincore, incoherence counter, `gc_prof` sub-stats: wloops, coalescences, wipes, flushes, kicks, max_reader_lag, max_retained_pages); Reader Lock Table (readers record txnid in shared table). |
| `internals.h` | Internal umbrella #2 (681 lines): single include point for all modules. Pulls `essentials.h`, `atomics-ops.h`, `rkl.h`, `txl.h`, `unaligned.h`, Windows import; defines core types: `troika_t` (fsm/recent/prefer_steady/tail over `NUM_METAS` metas, `TROIKA_*` macros), `pgr_t` (page+err), `bsr_t` (slot+err), `dp_t`/`dpl_t` (dirty-page list), `clc_t`/`clc_couple_t`/`kvx_t` (comparator+length constraints per key/value, shared per-env table), `enum dbi_state` (DIRTY/STALE/FRESH/CREAT/VALID/SLAIN/OLDEN/LINDO), `enum txn_flags` (ro/nested/nipped/parked/gc_drained...), `struct MDBX_txn` (full layout incl. `wr.{troika, repnl, gc.{reclaimed,ready4reuse,callback,spent}, dirtylist, retired_pages, loose_pages, spilled, refund...}`), env/cur signatures, cursor tracking heads. | `MDBX_txn` is the central struct; refactoring must respect its packed/branching layout and `__restrict` annotations. |
| `proto.h` | Cross-module internal prototypes (211 lines): maps functions to owning modules (audit.c, mvcc-readers.c, dxb.c, txn/basal/nested/ro, env.c, env_options, tree-*, table (`tbl_*`), coherency.c, histogram.c, chk print helpers `chk_line_*`). | Use as the authoritative "who exports what" index. |

### 2.1 Public API implementation (`api-*.c`) — families per `mdbx.h` groups

| File | Implements | Notes |
| --- | --- | --- |
| `api-env.c` | `c_opening`, `c_settings`, `c_statinfo` (env part): `mdbx_env_create/open/close`, set/get options, geometry, `mdbx_env_sync`, `mdbx_env_info`, backup glue | Delegates to `env.c` internals (`env_open`, `env_close`, `env_sync`, `env_info`). |
| `api-txn.c` | `c_transactions`: `mdbx_txn_begin/commit/abort`, reset/renew, nested entry, txn flags handling | Bridges to `txn.c`/`txn-nested.c`/`txn-ro.c`. |
| `api-txn-data.c` | `c_crud` cursor-free: `mdbx_get/put/del`, prefetch, `mdbx_del` variants, txn-level data ops | Contains also bulk/append paths. |
| `api-dbi.c` | `c_dbi`: `mdbx_dbi_open/close/rename/drop`, flags | Bridges to `dbi.c`. |
| `api-cursor.c` | `c_cursors`: `mdbx_cursor_open/get/put/del/seek/count/renew/close`, `mdbx_cursor_eof` | Bridges to `cursor.c` + `tree-search.c`. |
| `api-copy.c` | `c_extra` (copy part): `mdbx_env_copy*` online hot backup | Uses `walk.c` + `iov` machinery. |
| `api-gc.c` | GC introspection: `mdbx_env_get_info` GC fields, `mdbx_txn_break_gc`?, reader enumeration | Bridges to `gc.c` internals and `mvcc-readers.c`. |
| `api-get-cached.c` | "get-cached" lock-free read cache (`c_crud` extension) | Own bookkeeping structures. |
| `api-key-transform.c` | Key transformation / multi-value addressing machinery (`c_crud` dup support) | Used by put/get/del on multimaps. |
| `api-range-estimate.c` | `c_rqest`: `mdbx_estimate_range` | Heuristic on common B-tree paths. |
| `api-opts.c` | Option validation/application (`c_settings`) | Calls `env_options_*`. |
| `api-misc.c` | Version/build-info strings, error names, `mdbx_strerror`, compare-function glue (`mdbx_cmp_*`) | Small but frequently touched. |
| `api-extra.c` | `c_extra`: clone read txn, txn parking (`mdbx_txn_park/unpark`), env info extras | Bridges to `txn-ro.c` park/unpark. |
| `api-cold.c` | Cold-path API helpers (rarely used / error paths) | Marked `__cold`. |

### 2.2 Transactions, MVCC, readers

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `txn.c` | Core transaction machinery: allocation, commit, abort, cursors tracking, GC interaction at commit. | `txn_alloc`, `txn_commit`, `txn_abort`, `txn_setup_primal`, `txn_done_cursors`, `txn_shadow_cursors`, `txn_refund`, `txn_gc_detent`, `txn_check_badbits_parked`. Commit pipeline stages recorded in `commit_timestamp {start, prep, gc, audit, write, sync, gc_cpu}`. |
| `txn-basal.c` | Basal txn layer: create/destroy/start/commit/end/checkpoint/rollback, table-root update. | `txn_basal_create/destroy/start/commit/end/checkpoint/rollback`, `txn_basal_update_tbl_roots`. The basal txn is the environment-owned write txn (`env->basal_txn`). |
| `txn-nested.c` | Nested (sub)transactions: create/abort/commit/checkpoint/rollback, fake read-only nested txns. | `txn_nested_create/abort/commit/checkpoint/rollback`, `txn_nested_fakero_begin/end`. |
| `txn-ro.c` | Read-only transactions: start (with `prepare_only`), park/unpark, clone, reset/free. | `txn_ro_start`, `txn_ro_park`, `txn_ro_unpark`, `txn_ro_clone`, `txn_ro_reset`, `txn_ro_free`. Parking uses `mvcc_kick_laggards`. |
| `txl.c` / `txl.h` | **Txn-id list**: growable sorted array of `txnid_t`. | `txl_alloc/free/append/sort/contain`, `txl_alloclen/size`; granularity 32, max ~2^26. Header comment: "List of txnid". |
| `mvcc-readers.c` | Readers table (MVCC): slot bind/release, oldest-snapshot queries, dead-reader cleanup, laggard kicking. | `mvcc_bind_slot`, `mvcc_snapshot_largest`, `mvcc_snapshot_oldest_rw/ro`, `mvcc_cleanup_dead`, `mvcc_kick_laggards` (see `proto.h`). |
| `rthc.c` / `rthc.h` | **Reader-thread registration bound to TLS.** Registers/deregisters reader-thread entries per env using thread-local storage keys (`pthread_getspecific`/`TlsGetValue`). TLS destructor `rthc_thread_dtor()` runs at thread exit and removes that thread's reader entries from all env objects — this is how readers of terminated threads are cleaned from the readers table. Where the C library clears the values of the keys before that (musl with a C++ runtime), the destructor of the key itself, `rthc_slot_dtor()`, does it. Also handles fork (`rthc_afterfork`) and the glibc TLS-destructor bug (`workaround_glibc_bug21031`, glibc issues #21031/#21032). Exact abbreviation expansion lost. | `rthc_ctor/dtor`, `rthc_register/env`, `rthc_remove`, `rthc_lock/unlock`, `rthc_uniq_check`, `rthc_thread_dtor`, `thread_rthc_get/set`, `thread_key_delete`. |
| `spill.c` / `spill.h` | Dirty-page spilling: when dirty list is full, write pages out temporarily (PNL of spilled pages, pgno<<1 with deleted-slot LSB). | `spill_remove`, `spill_purge`, `spill_slowpath`, inline `txn_spill`, `spill_search`, `spill_intersect`; `MDBX_DEBUG_SPILLING==1` forces spilling in debug. |
| `refund.c` | Refund of reclaimed/loose pages back to the file tail at commit: shrink `first_unallocated` when trailing pages are free (both PNL and loose-pages paths). | `refund_reclaimed`, `refund_loose` (static), driven by `txn_refund` (proto.h). |
| `coherency.c` | Workarounds for incoherent unified page/buffer cache: validates meta/trees consistency across mmap view; checks written ranges; timeouts. | `coherency_check_meta`, `coherency_fetch_head`, `coherency_check_written`, `coherency_timeout`; feeds `pgop_stat.incoherence`. |

### 2.3 B+tree engine

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `node.c` / `node.h` | Node layout & manipulation: accessors for pgno/ksize/dsize/flags, key/data pointers; add/delete/shrink nodes; big-data (overflow) read. | `node_pgno/ks/ds/flags`, `node_key/data`, `node_add_branch/leaf/dupfix`, `node_del`, `node_shrink`, `node_read_bigdata`; constants `NODESIZE`, `EVEN_CEIL`. |
| `cursor.c` / `cursor.h` | Cursor implementation and state machine. States documented in Russian comments: `poor` (unset, top=-1, flags<0), `hollow` (top>=0, z_hollow), `pointed` (top>=0, no z_hollow), `filled` (pointed without eof flags). Flags `z_inner`, `z_gcu_preparation`, `z_fresh`, `z_after_delete`, `z_disable_tree_search_fastpath`, `z_eof_soft`/`z_eof_hard` (distinguish "logically at end, data readable" vs "beyond end"), `z_hollow`. | `cursor_init`, `cursor_couple_t` (outer+inner subcursor for dupsort), cursor tracking lists per txn (`txn->cursors`), `cursor_is_tracked`, `cursor_dbi`, `outer_first/next/prev`. |
| `cursor-setup.c` | Cursor lifecycle (split of `cursor.c`): validation, tracking, spill/touch, nested-transaction shadowing, couple init, dupsort setup, cloning. | Same module as `cursor.c` (symbols are `@cursor`-scoped in the code map). |
| `cursor-seek.c` | The `cursor_ops` dispatcher and the estimate/distribution machinery (`cursor_distance`, `cursor_distribute`); part of the `cursor.c` module. | Splits of `cursor.c`: `cursor-setup/seek/nav/mut` were carved out in 2026-11; the header comment in each file names the sibling files. |
| `cursor-nav.c` | The bring/brim/step position templates (`outer_first/last/next/prev`, `inner_*`), `on_first/on_last` predicates and long-range jumps; part of the `cursor.c` module. | — |
| `cursor-mut.c` | Dupsort-hive insertion, `cursor_check_multiple()`/`cursor_put_checklen()` argument checks and `cursor_del()`; part of the `cursor.c` module. | — |
| `dml.c` / `dml.h` | **Defrag-map list** (NOT "data manipulation"): sorted map of page arcs used by defragmentation. | `da_t` (defrag arc: `key_or_pgno`, `parent`, `mapped:31`, `engaged:1`, `npages:31`, `gc:1`), `dml_t`, `dml_alloc/sort/search/append/free`. Consumed by `defrag.c` and `gc.h`'s `defract_context`. |
| `dpl.c` / `dpl.h` | Dirty-page list: lazy-sorted array of `dp_t{ptr,pgno[,npages]}`; reserve gap (32), mergesort insertion threshold 42; sentinel stub entry at `length+1`. | `txn_dpl_alloc/free/reserve`, `txn_dpl_sort`/`_slowpath`, `txn_dpl_search`, `txn_dpl_intersect`, `dpl_setlen`, `dp_npages`, `dpl_endpgno`, `debug_txn_dpl_find`. |
| `page-get.c` | Page acquisition from GC/repnl; touch/mark dirty; CoW clone of shared pages. | `page_get_*` (via `page-ops.h`), `page_dirty`, `page_new`, `page_touch_*`. |
| `page-ops.c` / `page-ops.h` | Page state predicates and split entry point. States: `is_frozen` (txnid < txn), `is_spilled` (==), `is_shadowed` (>), `is_modifiable` (== front), `is_tmp` (signature), `is_correct`. | `page_split`, `page_check`, `page_get_any/three/large/unchecked`, `page_dirty`, `page_new(_large)`, `page_touch_modifiable/unmodifiable`, `page_touch`; `MDBX_SPLIT_REPLACE`. |
| `page-iov.c` / `page-iov.h` | Scatter/gather bulk write of dirty pages via `iov_ctx` (uses `osal_ioring_t` for async/overlapped I/O); tracks written range for coherency. | `iov_init`, `iov_page`, `iov_write`, `iov_empty`; `MDBX_WRITETHROUGH_THRESHOLD_DEFAULT 2`. |
| `page-split.c` | Node splitting logic (branch/leaf, 1-into-2 and 1-into-3 fallback for oversized nodes). | Called from `page_split`/`node_add_*`. |
| `tree-search.c` | B+tree search: descent from root to foliage, fast path for first/last, `Z_MODIFY/Z_ROOTONLY/Z_FIRST/Z_LAST` flags. | `tree_search`, `tree_search_branch/foliage` via `clc_t` callbacks. |
| `tree-ops.c` | Structural ops: deepen tree (new root), rebalance, key propagation, drop tree. | `tree_deepen_edge`, `tree_deepen_lowest`, `tree_rebalance`, `tree_propagate_key`, `tree_drop`. |
| `tree-cutoff.c` | Massive deletion by bunches: cut whole branches/pages; range cutoff between two cursors. | `tree_cutoff_twig`, `tree_diff_level`, `tree_cutoff_range`. |
| `walk.c` / `walk.h` | Ordered visitor walk over all pages of a table/GC/main tree (used by `mdbx_chk`, backup, copy, count). | `walk_pages`, `walk_tbl`, `walk_func` callback signature (pgno, deep, page_type, txnid, err, sizes), `walk_options_t` (`dont_check_keys_ordering`, `dont_walk_GC`, `dont_walk_MAIN`). |
| `sort.h` | Sorting/binary-search macros: radix threshold 142, network sorts (3,5,...), quicksort with internal stack, cmov-based `SORT_CMP_SWAP`. | `SORT_*` macros, `pnl_sort`, `pnl_search` users. |
| `comparators.c` / `comparators.h` | Key comparators: byte-wise (mempcpy-style), integer 32/64 (aligned/unaligned/align2 variants), used by `INTEGERKEY`/`INTEGERDUP`. | `cmp_uint32/64`, `cmp_uint32/64_unchecked`, `cmp_uint`, `mdbx_cmp_*` glue in `api-misc.c`. |
| `dbi.c` / `dbi.h` | Sub-database management: per-txn DBI state bitmap (sparse optional), open/bind, lazy import (`dbi_check`→`dbi_import`), rename with deferred free, close with defer, snapshots, update of tree records at commit. | `dbi_open`, `dbi_bind`, `dbi_import`, `dbi_gone`, `dbi_snap`, `dbi_update`, `dbi_rename_locked`, `dbi_defer_release`, `dbi_close_release`, `dbi_dig`, `dbi_state`, `dbi_changed`, `TXN_FOREACH_DBI_*` macros; `defer_free_item_t` chain. |
| `table.c` | Table/tree-record operations for named DBs inside the main DB tree. | `tbl_fetch`, `tbl_create`, `tbl_setup`, `tbl_refresh`, `tbl_purge`, `tbl_stat_summary`, `tbl_root_txnid`. |

### 2.4 Storage, metadata, file format

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `meta.c` / `meta.h` | Meta-page handling: troika selection (3 meta pages), sign/steady logic, two-phase txnid update protocol, retry detection. | `meta_tap`, `meta_eq_mask`, `meta_should_retry`, `meta_ptr`, `meta_recent/prefer_steady/tail`, `recent_committed_txnid`, `meta_sync`, `meta_update_begin/end` (atomic ordering: `txnid_b` zeroed then `txnid_a` set, mirrored on end), `meta_sign_*`, `durable_caption`, `troika_verify_fsm`, `troika_dump`. |
| `dxb.c` | Low-level I/O of the mapped data file (`env->dxb_mmap`): setup, pread/pwrite, header read, resize (implicit_grow/shrink, explicit), readahead control, sync (msync/fsync) incl. locked sync with pending meta, sanitize tail for sanitizers; the meta read-write alias lifecycle (setup, destroy, coherence, relocation after a base move — called from `dxb-resize.c`). | `dxb_setup`, `dxb_pread/pwrite`, `dxb_read_header`, `dxb_resize`, `dxb_set_readahead`, `dxb_msync/fsync`, `dxb_sync_locked`, `dxb_sanitize_tail`, `meta_rw_alias_relocate_after_move`. |
| `histogram.c` | Space-usage histogram helpers (used by `mdbx_chk` reports and geometry). | `histogram_acc_ex/acc`, `histogram_dist`, `histogram_print`. |
| `global.c` | Per-process global state: `globals` (sys_pagesize, bootid, runtime_flags, TLS keys), env registry, global init/cleanup. | `globals.bootid` used in `meta_bootid_match`; `rthc_ctor` wiring. |
| `pnl.c` / `pnl.h` | **Page Number List**: sorted array of `pgno_t`; first element = counter; descending, allows cheap tail-truncation; contiguous-span detection. | `pnl_*` family (`pnl_alloc/resize/setsize/push/merge/search/...`), `MDBX_PNL_*` macros. |

### 2.5 Garbage collection

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `gc.h` | GC interface + update context. `gcu_t` carries loop state, retired accounting, `rkl_t sequel`, bigfoot, dense histogram (31 slots), embedded cursor/couple. | `gc_put_init/destroy`, `gc_alloc_ex/single`, `gc_update`, `gc_cursor_init`, `gc_merge_loose`, `gc_check_keylen`, `gc_check_rowdata`, `gc_row_pnl` (`glr_t`), `gc_stockpile`, `gc_repnl_*`, `gc_is_reclaimed`, `gc_may_clean_reclaimed`, `defract_context` (defrag state with `dml_t *arcs`). |
| `gc-get.c` | Page allocation from GC: recycles retired pages by record order — FIFO (default) or LIFO via `ALLOC_LIFO` (`MDBX_LIFORECLAIM`); dense/contiguous sequences; obstacles from slow readers (`gc_reclaiming_obstacle`). Policy selects GC **records by txnid**, not pages directly. | `gc_alloc_*` paths, `ALLOC_*` flags (`DEFAULT`, `UNIMPORTANT`, `RESERVE`, `COALESCE`, `SHOULD_SCAN`, `LIFO`). |
| `gc-put.c` | Retiring freed pages into GC records: store per-txnid records in FREE_DBI tree, merge adjacent, cutoffs, "bigfoot" handling. | `gc_put_init`, `gc_update`, `gc_merge_loose`, `gcu_t` usage; `MDBX_DEBUG_GCU` tracing. |
| `rkl.c` / `rkl.h` | **Sorted set of `txnid_t`** = contiguous interval (`solid_begin..solid_end`) + sorted list, with cheap interval↔list exchange ("magic"). Keeps GC record ids during reclamation (`reclaimed`), ready-for-reuse ids (`ready4reuse`), and ids returned into GC at commit (`comeback`). Both LIFO and FIFO recycling supported. Exact abbreviation expansion unknown. | `rkl_init/reserve/clear/clear_and_shrink/destroy/contain/...`; `rkl_t` (solid_begin/end, list_length/limit, list, inplace[12]). |

### 2.6 OS abstraction & locking

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `osal.c` / `osal.h` | OS abstraction layer (661-line header): compiler/memory barriers, cachectl, threads/TLS keys, memory mapping (`osal_mmap_t`), file I/O incl. overlapped/ioring (`osal_ioring_t`), time, misc syscalls; Windows CRT-less alloc shims (`HeapAlloc`...). | `osal_compiler_barrier`, `osal_memory_barrier`, `osal_thread_self`, `osal_thread_key_*`, `osal_mmap`, `osal_msync/fsync`, `osal_pread/pwrite`, `osal_ioring_*`, `THREAD_CALL`, `THREAD_RESULT`, `OSAL_*` enums. |
| `lck.c` / `lck.h` | Locking framework: lifecycle (setup/init/destroy), seize (exclusive/shared), downgrade/upgrade, reader-table locking, write-txn mutex, process-liveness probes (a pid-byte lock per process working with DB). | `lck_setup`, `lck_init`, `lck_destroy`, `lck_seize`, `lck_downgrade`, `lck_upgrade`, `lck_rdt_lock/unlock`, `lck_txn_lock/unlock`, `lck_livepid_set/clear/check`, `lck_ipclock_*`. |
| `lck-posix.c` | POSIX backends: fcntl/OFD (`MDBX_USE_OFDLOCKS`), System V semaphores, POSIX-2001/2008 named mutexes/semaphores. | Selected by `MDBX_LOCKING` compile option; `workaround_glibc_bug21031` interplay. |
| `lck-futex.c` | The `MDBX_LOCKING_FUTEX` flavor: robust shared mutex on the wait-on-address word (the holder's generation, a per-process stamp + the pid, with a waiters flag in the top bit of the word), the classification of a held word at the acquisition, the heal of the crash leftovers at the open; a forked child re-mints the stamp (`lck_futex_afterfork`). | macOS 14.4+ via `os_sync_wait_on_address`; the dead-owner detection probes the process-liveness byte (`lck_livepid_check()`); the outcome funnels are the inline helpers of `lck.h`. |
| `lck-windows.c` | Windows backend: `LockFileEx` file locking, named mutexes for interprocess sync, process-liveness check via `OpenProcess`. | Works on network shares (README note). |
| `osal/posix/osal-ipclock.c` | The owner of a process-shared mutex, for `MDBX_LOCKING_POSIX2001`: where glibc, musl and bionic keep it, whether it is alive, the wait in portions and the takeover from a dead one (`osal_ipclock_owned/check`). | Used only by `lck-posix.c`; the proof is `@anchor:nonrobust-mutex-takeover` ([libmdbx-invariants/lemma-nonrobust-mutex-takeover.md](libmdbx-invariants/lemma-nonrobust-mutex-takeover.md)); on other systems the flavor has no recovery. |
| `osal/posix/osal-futex.c` | The osal binding of the wait-on-address primitives (`osal_futex_usable/wait/wake_all`): macOS 14.4+ `os_sync_wait_on_address`, weak-imported, in the SHARED mode for the words of the lck mapping and in the process-private mode for the lck-less stub. | Used only by `lck-futex.c`; the future arms: OpenBSD `futex(2)`, Haiku. |
| `atomics-ops.h` / `atomics-types.h` | Portable atomics: C11 `<stdatomic.h>` or compiler builtins fallback; atomic load/store/add with memory orders. | `atomic_load32/64`, `atomic_store32/64`, `mo_*` enum, `mdbx_atomic_uint32/64_t`. |
| `unaligned.h` | Unaligned peek/poke helpers (16/32/64-bit), volatile variants. | `unaligned_peek_u16/32/64`, `unaligned_poke_*`, `unaligned_peek_*_volatile`. |
| `windows-import.c` / `windows-import.h` | Windows API import (dynamic lookup of ntdll functions etc.), SAFESEH assets. | `ntdll.def`, `windows-safeseh-*.asm/obj`. |

### 2.7 Integrity, maintenance, utilities

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `chk.c` | Database integrity check engine (`mdbx_chk`), `MDBX_VALIDATION` page checks, reporting scopes/histograms. | `chk_*` printing helpers declared in `proto.h` (`chk_line_begin/feed/flush`, `chk_println`...); uses `walk.c` + `histogram.c`. |
| `defrag.c` | Online defragmentation (`mdbx_defrag`): remap pages to compact file tail using `dml_t` arcs map, cycle scheduling. | Uses `defract_context` (gc.h), `dml_*` (dml.h), `pnl_*`. |
| `audit.c` | Commit-time audit pass: walks GC + all DBs, sums used pages, verifies against bookkeeping (`retired_stored`), detects leaks/corruption. | `audit_ex(txn, retired_stored, dont_filter_gc)` (proto.h). |
| `logging_and_debug.c` / `logging_and_debug.h` | Panic/assert infrastructure and logging: `panic_at*`, `ENSURE*`, `CHECKS0/1/2_ENABLED()` (levels by `MDBX_CHECKING`), `TRACE/DEBUG/VERBOSE/WARNING/ERROR`, `MDBX_DEBUG` runtime log levels. | `MDBX_panic_point`, `globals.runtime_flags` gates (MDBX_DBG_ASSERT/AUDIT). |
| `utils.c` / `utils.h` | Generic helpers: `F_ISSET`, `EVEN_CEIL/FLOOR`, `CMP2INT`, `ptr_disp/dist`, ASAN poison wrappers, min/max/clamp, power-of-2, `ceil_log2n`, hash `nasan`/`pelican`/`stir`, hex/base58/base64, uuid/bootid helpers. | Used everywhere; stable names. |
| `cogs.c` / `cogs.h` | Size/cost accounting: `pv2pages`/`pages2pv` (packed exponential-quantized page-value), node/key/value length-limit math (`BRANCH_NODE_MAX`, `LEAF_NODE_MAX`, overflow rules), verification helper. Exact abbreviation expansion unknown. | `pv2pages`, `pages2pv`, `pv2pages_verify`, `LEAF_NODE_MAX`, `BRANCH_NODE_MAX`. |
| `alloy.c` | Amalgamation driver: source-fusing engine used by old `make dist` rules to produce single-file `mdbx.c`/`mdbx.c++`/`mdbx-internals.h` from `src/` (replaces `MDBX_INTERNAL`→`static`). | Historically invoked via `GNUmakefile` ALLOY rules; `src/amalgam.in` is the header template. |
| `version.c.in` | Version source template (filled by CMake/GNUmakefile with `MDBX_GIT_DESCRIBE`, timestamp). | Generated `src/version.c`. |
| `amalgam.in` | Amalgamated-file banner template (`@MDBX_GIT_DESCRIBE@`/`@MDBX_GIT_TIMESTAMP@`). | — |
| `debug-begin.h` / `debug-end.h` | Scoped instrumentation: enter/leave tracing, timing jitter injection (`jitter4testing`). | — |
| `bits.md` | Internal notes on bit/flag layouts. | — |

### 2.8 C++ API glue

| File | Role | Key symbols / notes |
| --- | --- | --- |
| `src/mdbx.c++` | Non-inline part of the C++ API (1935 lines): requires `MDBX_BUILD_CXX=1`, includes `../mdbx.h++` + `internals.h`; implements env/txn/cursor/buffer/slice non-inline methods, filesystem shims, transcoder machinery. | `mdbx::*` implementations; trouble_location diagnostics. |

### 2.9 Tools & man-pages

| File(s) | Resulting binary | Notes |
| --- | --- | --- |
| `src/tools/chk.c` | `mdbx_chk` | Integrity check CLI; uses `chk.c` engine. |
| `src/tools/copy.c` | `mdbx_copy` | Hot backup CLI. |
| `src/tools/drop.c` | `mdbx_drop` | Drop DB/tables CLI. |
| `src/tools/dump.c` | `mdbx_dump` | Dump CLI (custom + export formats). |
| `src/tools/load.c` | `mdbx_load` | Load CLI. |
| `src/tools/stat.c` | `mdbx_stat` | Stats CLI. |
| `src/tools/defrag.c` | `mdbx_defrag` | Defrag CLI (uses `defrag.c` engine). |
| `src/tools/wingetopt.c` / `.h` | — | `getopt` implementation for Windows. |
| `src/man1/mdbx_*.1` | — | Man pages for the seven utilities. |

---

## 3. `mdbx++/` — C++ API internals

| File | Role |
| --- | --- |
| `begin.h++` / `end.h++` | Preamble/epilogue of the C++ API header (`mdbx.h++`). |
| `decl-slice.h++` / `impl-slice.h++` | `slice` type: byte-view over keys/values, conversions, transcoders integration. |
| `decl-buffer.h++` / `impl-buffer.h++` | `buffer` type: owning storage with allocator hooks. |
| `decl-core.h++` / `impl-core.h++` | Core declarations: base classes, constants, feature macros. |
| `decl-env.h++` / `impl-env.h++` | `env` class: open/create/options/geometry/backup, RAII. |
| `decl-txn.h++` / `impl-txn.h++` | `txn` class: begin/commit/abort, nested txns, CRUD wrappers. |
| `decl-cursor.h++` / `impl-cursor.h++` | `cursor` class: typed cursor over slices, seek/iteration. |
| `decl-exceptions.h++` / `impl-exceptions.h++` | Exception hierarchy (`error` with `error_code`, derived `map_full`, `bad_dbi`, ...). |
| `decl-transcoders.h++` | Key/value transcoders for typed access (integers, strings, custom). |

---

## 4. `tests/`

| Path | Purpose |
| --- | --- |
| `tests/CMakeLists.txt` | Registers tests; helpers `add_gtest(name, SOURCE, TIMEOUT, PREFIX, LIBRARY, INCLUDE_DIRECTORY, DEPEND, DLLPATH, LABELS, DISABLED, NO_PCH)`/`add_ut()`; framework library target; per-test executables linked against libmdbx. |
| `tests/framework/` | Framework lib: `base.h++` (asserts/logging), `config.c++/h++`, `keygen.c++/h++` (key generators), `log.c++/h++`, `chrono.c++/h++`, `fork.c++`, `nested.c++`, `copy.c++`, `dead.c++`, `hill.c++`, `jitter.c++`, `ttl.c++`, `try.c++`, `main.c++` (scenario driver), `cases.c++`, `append.c++`, `test.c++/h++`, osal shims (`osal-unix.c++`, `osal-windows.c++`, `osal.h++`), `stub/` (pthread_barrier for Windows, BSD-licensed stub). |
| `tests/ut/` | Unit tests by area — `api/`, `cursor/`, `cxx/`, `dbi/`, `details/`, `durability/`, `env/`, `gc/`, `issues/`, `tools/`, `txn/` — registered through the `add_ut()`/`add_gtest()` helpers with a kebab-case ctest name, standalone or merged into a `t_<area>-*`/`t_issues-*` cluster; e.g. `api/` (`upsert_alldups.c++`, `buffers.c++`, `global_init.c++`, `hex_base64_base58.c++`, `dupfix_addodd.c++`, `probe.c++`), `dbi/` (`dbi.c++`, `dbi_nested_txn.c++`, `rename_dbi.c++`, `nested_drop_abort.c++`, `early_close_dbi.c++`, `maindb_ordinal.c++`, `dupfix_multiple.c++`), `cursor/` (`cursor_closing.c++`, `doubtless_positioning.c++`, `distance_scroll_distribute.c++`), `txn/` (`txn.c++`, `crunched_delete.c++`, `reverse_insertions.c++`), `gc/` (`bunches_removal.c++`), `env/` (`open.c++`), `details/` (`details_rkl.c++`); plus `pch.h++`/`pch-anchor.c++`, `test-env.*`, `probe-ctl.h++`. |
| `tests/ut/issues/` | Regression tests per GitHub issue — **119 scenarios, issues `gh0010` … `gh0454`** (2026-11); every fixed user-facing issue gets a failing-first regression here. Registration in `tests/ut/issues/CMakeLists.txt` (ordered/minimal-if convention, see `tests/AGENTS.md`). |
| `tests/special-builds/` | SysV-locking, `c11-atomics-off`, `fallocate-range`, `locking-posix1988` and similar special-build scenarios (each a mini-tree with its own CMake), run by dedicated CI cells. |
| `tests/stochastic.sh` | Long stochastic scenario runner (bash >= 4.3; RAM-disk recommended; `--prepare-only`, `--dlc` options, runtime deadline honored mid-run). |
| `tests/battery-tmux.sh` + `tests/tmux.conf` | Battery of scenarios in tmux panes. |
| `tests/dump-load.sh` | Dump/load round-trip testing script. |
| `tests/ci/` | **CI infrastructure v3**: `config.json` (cell registry + profiles), `run-cell.py`/`select-cells.py`/`resolve-cells.py` (three-tier change addressing: an inert docs-only diff selects no build cell, a common-prefix hit selects the gate, otherwise push-quick; orchestrator supersede/preservation), `ci.sh` (legacy make-based entry), `validate-config.py` (registry consistency, gate axes, the selection-default spellings, the `install` field shape) and the `test_*` self-tests of these modules (`test_orchestrate.py`, `test_resolve_cells.py`, `test_run_cell.py`, `test_validate_config.py`, `test_check_testing_api.py`, `test_lcov_to_cobertura.py`). See `testing-infra-v3.md`. |
| `tests/.gdbinit`, `tests/with.gdb` | Debugging helpers. |

<!-- @anchor: structure-tests-support-catalog -->
### The `tests/support/` primitives and the suite's own files (catalog)

The mandatory layout rules stay in [tests/AGENTS.md](../../tests/AGENTS.md)
(the `ut.<area>` areas, the `ut.api`/`ut.details` split, the selftests); this
catalog describes the ready-made machinery a unit reaches for instead of
hand-rolling its own setup, cleanup or handle management:

- `tests/support/log-file.h++` — the `unit_log_file` RAII owner of a unit's
  per-operation log file (the per-unit record file rule of tests/AGENTS.md,
  "Per-operation logging goes to a file, never to the captured stdout —
  MANDATORY");
- `tests/support/engine-log-file.h++` — the `unit_engine_logger` RAII owner
  of the unit's engine-record file (the spill and slowpath NOTICE lines
  route through it);
- `tests/support/env-guard.h++` — the `env_files_guard` RAII helper: the
  first statement of a `TEST()` body that opens an environment. Its cleanup
  is the bare unlink of `MDBX_ENV_JUST_DELETE` — the substrate of the
  parallel-copies storm (issue
  [#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117)): a
  scenario with several concurrently running copies of one test on this
  guard's shared fixed paths is inadmissible, such copies take the
  `isolated_db_guard` below instead.
- `tests/support/isolated-db-guard.h++` — the `isolated_db_guard` RAII
  helper of a test that owns its database exclusively: a per-process
  instance path ("<base>.<pid>.<stamp>", unique beyond pid reuse) claimed by
  a marker environment held for the guard's lifetime, the orphan sweep of
  the same base's claim-verified instances on construction, and the
  own-instance removal on every exit path. Every deletion goes through
  `mdbx_env_delete(MDBX_ENV_ENSURE_UNUSED)`: a live holder the claim verdict
  missed is refused (`MDBX_BUSY`) and its files are left in place — never
  unlinked under a live environment (the bare-unlink cleanup was the
  substrate of the parallel-copies storm, issue
  [#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117)) — so
  the concurrent copies (parallel ctest workers, multi-copy runs) neither
  collide nor interfere. A copy killed by its timeout leaves the
  claim-marked family behind; the hygiene-scan settles such families by the
  same claim verdicts (the `Enforcement` bullet of tests/AGENTS.md, "Test
  hygiene & cleanup") instead of stumbling over bare fixed-path files.
- `tests/support/tst-getenv.h++` — the shared CRT-deprecation-silencing
  `mdbx_tst_getenv()` lookup: the single copy of the pragma ladder;
  `tests/ut/test-env.h++` includes the leaf instead of carrying its own.
- `tests/support/env-var-guard.h++` — the `env_var_guard` RAII owner of a
  process-environment variable: the constructor saves the value, the
  destructor restores it on every exit path (a failed `ASSERT_*` included),
  so a TEST that sets a variable inside the window cannot leak it into the
  next unit of a merged binary.
- `tests/support/legacy-mode-guard.h++` — the `legacy_mode_guard` RAII owner
  of the process-wide `MDBX_SYSRAM_LEGACY` reporting-mode toggle
  (`mdbx_tst_sysram_report_legacy()` of the testing API): the constructor
  installs the mode, the destructor restores the previous one on every exit
  path (a failed `ASSERT_*` included).
- `tests/support/child-log.h++` — the captured-output bundle of a test that
  spawns a child through `tool_runner::run()`: `mdbx_tst::child_log_path()`
  derives the `<unit>-child.log` name, `mdbx_tst::slurp()` reads the whole
  file back, `mdbx_tst::child_log_excerpt()` bounds that read-back to the
  head and tail windows for a failure message, and the
  `mdbx_tst::child_log_guard` RAII removes the file on the completed paths.
- `tests/support/sigpipe-guard.h++` — the `sigpipe_guard` RAII helper of a
  test that commands a child through a pipe (POSIX only): a child gone
  before its command fails the write instead of killing the test binary.
- `tests/support/exit-code.h++` — the `waited_exit_code()` helper of a test
  that forks a child (POSIX only): the child's `_exit()` code, or -1 on a
  wait error or an abnormal termination; `mdbx_tst::waited_status()` for a
  test that asks how the child died; `mdbx_tst::waited_status_within()`, the
  budgeted form of the same wait for a watchdog that kills a hung child; and
  `mdbx_tst::child_guard`, which kills and reaps the child on an exit path
  that did not wait for it.
- `tests/support/reaped-pid.h++` — the `mdbx_tst::reaped_foreign_pid()`
  helper of a test that plants a dead holder's word (POSIX only): a reaped
  child that has never opened the database, whose pid no liveness byte
  holds; the inherited (atfork-drowned) environment handle is freed in the
  child when the fork follows an open.
- `tests/support/parent-death.h++` — the
  `arm_parent_death_signal(expected_parent)` arming primitive shared by the
  framework (fork.c++, osal-unix.c++) and the units (POSIX only; nothing on
  Windows, where the framework's cascade is the actors' job of
  osal-windows.c++): the invariant is the parent-death cascade of
  `@anchor:framework-parent-death-cascade` in tests/AGENTS.md.
- `tests/support/fd-guard.h++` — the `mdbx_tst::fd_guard` and
  `mdbx_tst::pipes_guard<N>` RAII owners of a test's own descriptor and
  pipes, and the `mdbx_tst::xwrite()`/`mdbx_tst::xread()` I/O through them
  and `mdbx_tst::xdup2()`, the child-side rewiring, all restarted on EINTR
  (POSIX only).
- `tests/support/fs-type.h++` — `mdbx_tst::filesystem_type_of()`: the
  filesystem type of a path, best effort (safe to include anywhere; a no-op
  on Windows) — the Linux statfs magic mapped to a name (the in-core family
  mirrors the engine's `osal_check_fs_incore()`, overlayfs included), the
  BSD/macOS `f_fstypename`, an empty string on the other POSIX targets and
  when the query fails. The disk-backed-cwd skips and the I/O-cost samplers
  use it.
- `tests/support/mapping-layout.h++` — `dump_mapping_layout()`: the regions
  of a mapping's neighborhood (the Windows-only body, with each `MEM_MAPPED`
  region's backing-file name; no-op elsewhere) for the units pinning the
  mapping placements and diagnosing a refused geometry raise.
- `tests/support/meta-alias-skip.h++` — the
  `MDBX_TST_META_ALIAS_OPTION_SKIP()` /
  `MDBX_TST_META_ALIAS_OPTION_PRESENT()` availability preamble of the units
  pinned to the read-write meta alias (the option's value read from
  `mdbx_build.options`): the SKIP form at the top of a `TEST()` body, the
  PRESENT form to gate only the alias-pinned assertions of a unit that
  must run in both transports.
- `tests/support/check.h++` — the check helpers: `MDBX_TST_CHECK()` in the
  `TEST()` body only — it expands into an `ASSERT_*`, which aborts the
  `TEST()` (in a helper it would only leave the helper, and in a
  bool-returning helper it does not compile); `mdbx_tst_expect_ok()` is
  its bool-returning form for the helper functions — it reports the
  failure and returns false, and the caller propagates the result to its
  own assertion; `mdbx_tst_rc_of()` takes the code of a throwing call
  only where it carries information.
- `tests/support/timeout-skip.h++` — the `MDBX_TST_TIMEOUT_SKIP()`
  preamble (the soft runtime limit, tests/AGENTS.md "Test timeouts").
- `tests/ut/probe-ctl.h++` — the armed-fault helpers:
  `mdbx_tst::arm_fault()` arms a FAULT site with a code (a zero code arms
  without injecting — the fires count as hits), `mdbx_tst::site_hits()`
  reads a site's hits counter, `mdbx_tst::reset_counters()` zeroes them,
  `mdbx_tst::faults_guard` disarms the sites when the scope ends, a
  failed assertion included — an armed site that outlives its `TEST()`
  fires in the next unit of the merged binary.
- `tests/ut/test-env.h++` — the shared test-environment utilities:
  `mdbx_tst_setenv()`/`mdbx_tst_unsetenv()` (process-environment state),
  `mdbx_tst_timeout_scale()` and `mdbx_tst_scaled_wait_seconds()` (the
  in-test budgets and waits, the scale factors of "Test timeouts"),
  `mdbx_tst_recovers_dead_owner()` (the list of the locking flavors
  without the dead-owner recovery), the `runtime_limiter::for_testing`
  pattern.
- `mdbx_tst::lck_unwritable` (lck-unwritable.h++) — the chmod-induction
  of the lck-less mode (saves and restores the lck file's mode; pair it
  with the behavioral engagement check
  `mdbx_env_info_ex().mi_numreaders == INT32_MAX`, for root bypasses the
  file permissions).
- **Data containers** (`mdbx::slice`, `mdbx::buffer<>`) — minimize
  `std::string` and raw `MDBX_val` juggling in test code; a dangling
  `MDBX_val` off a temporary `std::string` is the live shape of the
  caller-owned-storage trap (tests/AGENTS.md, "Word width, alignment and
  crafted fixtures"); every rework of a test refactors the sites it
  touches to these types.
- `tests/support/thread-guard.h++` — the two thread-owner RAII helpers:
  `mdbx_tst::thread_releaser` joins a test's own thread on every exit path
  and on request (`release_and_join()`) when the test reads the threads'
  final state before leaving the scope; `mdbx_tst::thread_joiner` joins a
  thread that ends by itself, unconditionally at scope end — for threads
  that need no stop flag.
- `tests/support/cursor-probe.h++` — the shared helpers of the issue units
  that drive a cursor through the readable end-of-data park (the state `E`
  of [cursor-mechanics.md](cursor-mechanics.md)): the `cursor_probe`
  namespace with the MDBX_val/string bridges, a checked put, the local-env
  opener and the park's premises helper.
- `tests/support/stats.h++` — the `mdbx_tst::samples` header-only
  accumulator (count/avg/rms/min/max over `uint64` samples) of the units
  that print per-scenario cost tables.
- `tests/test-timeouts.cmake` — the per-test CTest `TIMEOUT` registry (the
  calibration scheme in tests/AGENTS.md, "Test timeouts").
- **Build machinery** (the helpers of
  [cmake/testing.cmake](../../cmake/testing.cmake)):
  `add_gtest()`/`add_ut()`, `add_gtest_merged()`/`add_gtest_unit()` (the
  merged clusters and the per-suite CTest entries), `mdbx_add_pch_anchor()`
  (the precompiled-header anchors; the anchor carries no link libraries —
  its consumers link the library themselves). A new test never hand-writes
  its own CTest registration, timeout or PCH plumbing.
- **A new `tests/support/*.h++` leaf compiles standalone**: the shared
  test PCH masks an unlisted include, and the leaf included first by
  another TU breaks the build
  ([PR #912](https://github.com/Mithril-mine/libmdbx-devel/pull/912)).
  The test PCH anchored at the repository root does not inherit the `-D`
  of the tests directory: Clang repeats the command-line `-D` on top of
  the PCH — a definition that matters for the PCH's own headers is given
  to the PCH anchor as well (`cmake/testing.cmake`).
- `tests/ut/tools/cleanup-tool.c++` — the `t_cleanup-tool` binary:
  FIXTURES_CLEANUP driver for the chained smoke scenarios and the `--scan`
  enforcement mode.
- `tests/ut/tools/golden_runner.py` — the `golden-*` golden characterization
  runner. Golden files may carry line markers for environment-dependent log
  lines: a line `...` matches zero or more consecutive actual lines, a line
  `~ TEXT` matches exactly one actual line where each `...` in TEXT stands
  for any run of characters; everything else is byte-exact. Mark the
  variance at its observed position (e.g. the tmpfs-only `in-core database`
  NOTICE), never strip such lines globally — see the runner's header.

<!-- @anchor: structure-tests-registration-clusters -->
### Unit naming, registration and merged clusters — the details

The mandatory naming and registration rules stay in tests/AGENTS.md ("Naming
and structure"); the mechanics:

- **The naming scheme of the accounting units** (the ctest test name and the
  GoogleTest suite): the ctest name is the kebab-case slug of the scenario
  (`dead-owner`, `pnl`, `weak-checkpoint-open-gh0182`); the suite is the
  same slug in snake_case (a mechanical `-`→`_` mapping); issue regressions
  append the issue number at the end (`<slug>-ghNNNN`, legs
  `<base>-<leg>-ghNNNN`). No area prefixes in the names — the directory and
  the `ut.<area>` label carry the placement. The CMake target/executable is
  `t_` + the suite for a standalone unit (`t_rkl`,
  `t_open-stderr-quiet-gh0535`); a unit merged into a cluster (issue
  [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)) shares
  the cluster's `t_<area>-*` target while its CTest entry keeps the slug.
- **Keep the registration lists ordered and flat**: unconditional tests go
  into the primary section in strict numeric order; gated tests go into the
  few dedicated `if()` blocks (`if(WIN32)/else()`, `if(MDBX_PROBES)`,
  `if(MDBX_BUILD_TOOLS)`), preserving numeric order within each. A test
  needing a compound gate nests as an inner `if()` in the most suitable
  existing block instead of opening a new top-level one. Every test file
  must have exactly one registration — after merges, check for orphans in
  both directions (files without registration and vice versa).
- **Merged clusters** (issue
  [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)) run each
  unit in its own process through the per-suite `--gtest_filter`, so a unit
  may not rely on process-global state surviving from a previous unit, and
  must restore any process-global state it changes on all exit paths
  (ASSERT failures included — an RAII guard, not a trailing restore): a
  dangling logger buffer, an unset debug flag or an armed probe leaks into
  the next unit of the same binary (the gh0116 stack-smash class). Note
  what is actually enforced: the per-entry runs do not catch such leaks, and
  the whole-binary coverage exists where a whole-binary entry exists — and
  every merged cluster carries one now (the owner's decision of issue
  [#798](https://github.com/Mithril-mine/libmdbx-devel/issues/798)): each
  `t_<area>-*` binary has a `<slug>-full` ctest entry (the
  `add_gtest_full()` helper of
  [cmake/testing.cmake](../../cmake/testing.cmake) — the binary unfiltered
  under `--gtest_shuffle`, all its units in the one process; the entry is
  absent where the target is not built, with no skip stub standing in for it
  — unlike the per-unit entries' named skips of the old-standard cells),
  labelled `ut.heavy` so it runs in the full-scope nightly runs alone: the
  fast scope keeps its label tier plain
  (`-L "smoke-t1|ut\.|hygiene" -LE ut\.heavy`) and applies the cell's own
  `ctest.exclude` where the cell carries one as the name exclude `-E` beside
  it (tests/ci/run-cell.py), each filter in its own domain — on such cells
  the heavy entries stay out by the label exclusion and the excluded names
  by the name filter, never by an exclude-only flip. The Windows full-scope
  cells — win-gate and win-nightly — exclude the `-full$` names by their
  `ctest.exclude` besides, the wall-time protection their durable-commit
  cost dictates. The `TIMEOUT` is set to the sum of the cluster's per-unit
  manifest bases. The run's working directory is the per-name
  `ctest-scratch/<name>` of the build tree: two concurrent registrations of
  the one binary in the shared default working directory would wipe each
  other's fixed-name scratch files (issue
  [#1278](https://github.com/Mithril-mine/libmdbx-devel/issues/1278)). The
  standalone binaries keep their bespoke full runs (`rkl-full`,
  `get-cached-full`, with their own env profiles); a new standalone unit
  that leaks process-global state needs the same treatment. The process
  environment variables are such state too: their set/restore goes through
  `mdbx_tst_setenv()`/`mdbx_tst_unsetenv()` of
  [tests/ut/test-env.h++](../../tests/ut/test-env.h++).
- **A binary merge keeps an explicit isolation list** — the fork scenarios,
  the probe-fault families, the linkage specials (`--wrap`, static/dlsym),
  the compile-flag units (`MDBX_PROBES`) and the self-exec children stay out
  of the general clusters — in their own dedicated binaries (the fork/probes
  clusters or standalone units), and the list of what stays standalone is
  stated in the merge PR.
- The per-unit record file of a merged cluster's units is named by the unit
  registration (the ctest entry exports `MDBX_TST_UNIT_NAME`,
  cmake/testing.cmake); a whole-binary `<cluster>-full` entry exports the
  entry's own name — its units share that one record file. The manual
  (`rkl-full`, `get-cached-full`) entries bypass the chain and have no
  record owner today. The same APPEND-only `ENVIRONMENT` chain carries the
  soft runtime budget of a heavy unit:
  `set_property(TEST <name> APPEND PROPERTY ENVIRONMENT
  "GTEST_RUNTIME_LIMIT=<seconds>")` with the seconds being a fraction of
  the scaled ctest `TIMEOUT` (for example, 3/4); `add_ut()` does not
  export a runtime limit — the scheme and its dead-letter failure mode are
  stated in tests/AGENTS.md ("Test timeouts", "Runtime budget and
  timeouts").

---

## 5. `examples/`

| Path | Purpose |
| --- | --- |
| `example-mdbx.c` | Minimal C usage example. |
| `example-mdbx.c++` | C++ API usage example. |
| `sample-bdb.txt` | Sample data. |
| `c/NN-*.c` | Textbook C examples (scenarios S01–S38). |
| `c/pcrf/pcrf_simulator.c`, `c/pcrf/README.md` | PCRF charging-rule simulator stress test. |
| `c++/NN-*.c++` | Textbook C++ examples (scenarios S01–S47). |
| `common/common.c`, `common/common.h`, `common/common.h++` | Shared helpers for the examples. |
| `config-store/config-store-*.c++`, `config-store/README.md` | End-to-end tutorial project (slices 02–12). |

---

## 6. `docs/`

Documentation sources: `Doxyfile.in` (doxygen config for the mkdoxy-based
API reference), the locale trees `ru/`/`en/` (published docsite), the
textbook `textbook/` and the site build `docsite/`.
Published site: <https://libmdbx.dqdkfa.ru/docs/>.

---

## 7. Cross-cutting relationships

```mermaid
flowchart TD
    subgraph API["Public API"]
        mdbxh[mdbx.h]
        mdbxhp[mdbx.h++]
    end
    subgraph SRC["src/ engine"]
        api[api-*.c - API impl]
        txn[txn.c txn-basal txn-nested txn-ro txl mvcc-readers rthc spill refund coherency]
        btree[node cursor dpl dml page-* tree-* walk sort comparators]
        storage[meta dbi table dxb histogram pnl global]
        gc[gc-get gc-put rkl]
        os[osal lck-* atomics unaligned windows-import]
        utilsm[utils audit logging_and_debug cogs chk defrag]
    end
    mdbxh --> api
    mdbxhp --> cxxpp[src/mdbx.c++ + mdbx++ decl/impl]
    api --> txn
    api --> btree
    api --> storage
    txn --> btree
    txn --> gc
    btree --> storage
    all[api txn btree storage gc] --> os
    all --> utilsm
```

Include/dependency backbone (bottom-up): `preface.h` ← `essentials.h` ← `{options, osal, atomics,
layouts}` ← `internals.h` (adds `rkl`, `txl`, `unaligned`, core structs) ← all module `.c` files.
`proto.h` holds the cross-module function index (audit, mvcc-readers, dxb, txn family, env,
tree family, tbl family, coherency, histogram, chk printing).

---

## 8. Refactoring quick-reference (facts verified at scan time)

- `MDBX_INTERNAL` is the module-linkage marker; amalgamation swaps it to `static` — never add
  external linkage dependencies between modules without declaring them in `proto.h`.
- `internals.h` defines the single `MDBX_txn` struct consumed by all txn paths; the `wr` union
  (dirtylist/spilled/repnl/gc/refund/loose) is the highest-coupling area.
- DBI state is per-txn (`txn->dbi_state[]` + optional sparse bitmap `dbi_sparse[]`); sequences
  `env->dbi_seqs[]` detect out-of-txn changes (`dbi_changed`).
- Cursor positioning semantics rely on the `z_eof_soft`/`z_eof_hard` pair and the four-state
  machine (`poor/hollow/pointed/filled`) — tests in `tests/ut/cursor_closing.c++` and
  `distance_scroll_distribute.c++` pin this behavior.
- Page state machine (`frozen/spilled/shadowed/modifiable/tmp`) is implemented in `page-ops.h`
  via comparisons with `txn->txnid` and `txn->front_txnid`.
- GC allocation policy is FIFO by default; `ALLOC_LIFO` (set by `MDBX_LIFORECLAIM`) switches to
  LIFO record order. It must not hand out pages protected by active readers
  (`gc_reclaiming_obstacle`, `mvcc_kick_laggards`).
- TLS destructor correctness (incl. glibc bugs #21031/#21032) is handled in `rthc.c`; any
  refactoring of per-thread state must keep the `rthc_thread_dtor` cleanup contract.
- Options surface (`options.h` ↔ `conanfile.py` ↔ `GNUmakefile`/CMake `-DMDBX_*`) must stay in
  sync; `make options` is the user-facing reference.
