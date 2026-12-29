/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

/* Internal prototypes */

MDBX_INTERNAL int MDBX_PRINTF_ARGS(2, 3) bad_page(const page_t *mp, const char *fmt, ...);
MDBX_INTERNAL void MDBX_PRINTF_ARGS(2, 3) poor_page(const page_t *mp, const char *fmt, ...);

/* audit.c */
MDBX_INTERNAL int audit_ex(MDBX_txn *txn, size_t retired_stored, bool dont_filter_gc);

/* mvcc-readers.c */
MDBX_INTERNAL bsr_t mvcc_bind_slot(MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL pgno_t mvcc_largest_this(MDBX_env *env, pgno_t largest);
MDBX_INTERNAL pgno_t mvcc_snapshot_largest(const MDBX_env *env, pgno_t last_used_page);
MDBX_INTERNAL int mvcc_cleanup_dead(MDBX_env *env, int rlocked, int *dead);

struct gc_reclaiming_obstacle;
MDBX_INTERNAL bool mvcc_kick_laggards(MDBX_txn *txn, const txnid_t laggard,
                                      struct gc_reclaiming_obstacle *optional_obstacle);

typedef struct rw_oldest_read_snapshot_into {
  txnid_t oldest_txnid, steady_txnid;
} orsi_rw_t;
MDBX_INTERNAL orsi_rw_t mvcc_snapshot_oldest_rw(const MDBX_txn *const txn, const bool may_lag);

typedef struct ro_oldest_read_snapshot_into {
  txnid_t oldest_txnid, thisprocess_oldest_txnid;
  txnid_t recent_txnid;
  size_t nreaders;
} orsi_ro_t;
MDBX_INTERNAL orsi_ro_t mvcc_snapshot_oldest_ro(const MDBX_txn *const txn, const bool need_thisprocess_oldest);

/* dxb.c */
MDBX_INTERNAL int dxb_setup(MDBX_env *env, const int lck_rc, const mdbx_mode_t mode_bits);
MDBX_INTERNAL int dxb_pwrite(MDBX_env *env, const void *buf, uint64_t offset);
MDBX_INTERNAL int dxb_pread(MDBX_env *env, void *buf, uint64_t offset);
MDBX_INTERNAL int __must_check_result dxb_read_header(MDBX_env *env, meta_t *meta, const int lck_exclusive,
                                                      const mdbx_mode_t mode_bits, const int preopen_mode);
#define MDBX_PREOPEN_NONE (-1) /* regular open path, not a preopen inspection */
/* The mresize request flags are the txn-compatible bits (txn_shrink_allowed / txn_unmap_allowed /
 * txn_mapmove_allowed, see also the MDBX_MRESIZE_MAY_* aliases in osal.h), i.e. exactly what osal_mresize()
 * understands, so no conversions are needed along the call path. Their absence carries the meaning as well:
 * no bits request a plain in-place grow, and the exact-size/limit-keeping expectations follow from the passed
 * parameters rather than from extra entities. */
MDBX_INTERNAL int __must_check_result dxb_resize(MDBX_env *const env, const pgno_t used_pgno, const pgno_t size_pgno,
                                                 pgno_t limit_pgno, unsigned mresize_flags);
MDBX_INTERNAL int dxb_set_readahead(const MDBX_env *env, const pgno_t edge, const bool enable, const bool force_whole);
MDBX_INTERNAL int dxb_msync(const MDBX_env *env, size_t length_pages, enum osal_syncmode_bits mode_bits);
MDBX_INTERNAL int dxb_fsync(const MDBX_env *env, enum osal_syncmode_bits mode_bits);
/* Unmaps the data file's main mapping and resets the memcheck bookkeeping: the
 * one teardown of env_close(), rthc_afterfork() and the release-cache-on-close
 * act (lck_release_cache_on_close(), for the kernel never drops mapped pages,
 * so the file must lose its mapping before the advise). No-op when unmapped. */
MDBX_INTERNAL void dxb_munmap(MDBX_env *env);
/* Whether the datafile is worth shrinking: the same predicate the commit uses before it truncates the tail, but taken
 * from the geometry of a transaction that has not committed yet. It is a "maybe": the truncation may still be deferred
 * by the platform (Windows unmaps the file, so a reader or another process can postpone it). */
MDBX_INTERNAL bool dxb_shrink_wanted(const geo_t *geo, pgno_t gc_height, size_t filesize_pgno);

MDBX_INTERNAL int __must_check_result dxb_sync_locked(MDBX_env *env, unsigned flags, meta_t *const pending,
                                                      troika_t *const troika);
/* The read-write alias of the meta-pages region (the meta-rw-alias lemma of
 * docs/engineering/libmdbx-invariants/verification-catalog.md): the lifecycle for env_close()/rthc_afterfork(), and the
 * coherence check of the alias view against the main mapping for the open and the Windows reattach,
 * and after the POSIX relocation. */
MDBX_INTERNAL void meta_rw_alias_destroy(MDBX_env *env);
MDBX_INTERNAL int meta_rw_alias_coherence(const MDBX_env *env, const void *alias_base);
/* The alias view's length for the requested span, clamped to the file/section sizes as they
 * are now (a view may not exceed a section on Windows): decided at the open and re-clamped by
 * every re-place through this one helper, see dxb.c. */
MDBX_INTERNAL size_t meta_rw_view_bytes(const MDBX_env *env, uint64_t requested);
/* Re-places the alias relative to the moved base of the main mapping, see dxb.c. */
MDBX_INTERNAL int meta_rw_alias_relocate_after_move(MDBX_env *env);
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
MDBX_INTERNAL void dxb_sanitize_head(MDBX_env *env, pgno_t used);
MDBX_INTERNAL void dxb_sanitize_tail(MDBX_env *env, MDBX_txn *txn);
#else
MDBX_MAYBE_UNUSED static inline void dxb_sanitize_head(MDBX_env *env, pgno_t used) {
  (void)env;
  (void)used;
}
MDBX_MAYBE_UNUSED static inline void dxb_sanitize_tail(MDBX_env *env, MDBX_txn *txn) {
  (void)env;
  (void)txn;
}
#endif /* ENABLE_MEMCHECK || __SANITIZE_ADDRESS__ */

struct commit_timestamp {
  uint64_t start, prep, gc, audit, write, sync, gc_cpu;
};
MDBX_INTERNAL pgop_stat_t *txn_latency_gcprof(const MDBX_env *env, MDBX_commit_latency *latency);

#if MDBX_DEBUG_SPILLING > 0
MDBX_INTERNAL void txn_probe_dbi_cursors_stacks(const MDBX_txn *txn, size_t dbi, const char *func, unsigned line);
#define PROBE_AGAINST_DANGLING_DBI(cursor)                                                                             \
  txn_probe_dbi_cursors_stacks((cursor)->txn, cursor_dbi(cursor), __func__, __LINE__)
MDBX_INTERNAL void txn_probe_all_cursors_against_dangling(MDBX_txn *txn, const char *func, unsigned line);
#define PROBE_AGAINST_DANGLING_TXN(txn) txn_probe_all_cursors_against_dangling((txn), __func__, __LINE__)
#else
#define PROBE_AGAINST_DANGLING_DBI(cursor) ((void)(cursor))
#define PROBE_AGAINST_DANGLING_TXN(txn) ((void)(txn))
#endif /* MDBX_DEBUG_SPILLING */

MDBX_INTERNAL bool txn_refund(MDBX_txn *txn);
MDBX_INTERNAL bool txn_gc_detent(const MDBX_txn *const txn);
MDBX_INTERNAL int txn_check_badbits_parked(const MDBX_txn *txn, int bad_bits);
MDBX_INTERNAL void txn_done_cursors(MDBX_txn *txn);
MDBX_INTERNAL int txn_shadow_cursors(const MDBX_txn *parent, const size_t dbi);

MDBX_INTERNAL MDBX_txn *txn_alloc(const unsigned flags, MDBX_env *env);
MDBX_INTERNAL int txn_abort(MDBX_txn *txn, MDBX_commit_latency *latency);
MDBX_INTERNAL int txn_commit(MDBX_txn *txn, MDBX_commit_latency *latency, struct commit_timestamp *ts);
#if !IS_WINDOWS
MDBX_INTERNAL void txn_abort_after_resurrect(MDBX_txn *txn);
#endif /* Windows */
MDBX_INTERNAL int txn_setup_primal(MDBX_txn *txn);

MDBX_INTERNAL int txn_nested_create(MDBX_txn *parent, bool readonly);
MDBX_INTERNAL int txn_nested_abort(MDBX_txn *txn);
MDBX_INTERNAL int txn_nested_commit(MDBX_txn *txn, struct commit_timestamp *ts);
MDBX_INTERNAL int txn_nested_checkpoint(MDBX_txn *txn, struct commit_timestamp *ts);
MDBX_INTERNAL int txn_nested_rollback(MDBX_txn *txn);
MDBX_INTERNAL MDBX_txn *txn_nested_fakero_begin(MDBX_txn *parent);
MDBX_INTERNAL int txn_nested_fakero_end(MDBX_txn *txn);

MDBX_INTERNAL MDBX_txn *txn_basal_create(const size_t max_dbi);
MDBX_INTERNAL void txn_basal_destroy(MDBX_txn *txn);
MDBX_INTERNAL int txn_basal_start(MDBX_txn *txn, unsigned flags);
MDBX_INTERNAL int txn_basal_commit(MDBX_txn *txn, struct commit_timestamp *ts);
MDBX_INTERNAL int txn_basal_end(MDBX_txn *txn, bool unlock);
MDBX_INTERNAL int txn_basal_checkpoint(MDBX_txn *txn, MDBX_txn_flags_t weakening_durability,
                                       struct commit_timestamp *ts);
MDBX_INTERNAL int txn_basal_rollback(MDBX_txn *txn);
MDBX_INTERNAL int txn_basal_update_tbl_roots(MDBX_txn *txn);

MDBX_INTERNAL int txn_ro_park(MDBX_txn *txn, bool autounpark);
MDBX_INTERNAL int txn_ro_unpark(MDBX_txn *txn);
MDBX_INTERNAL int txn_ro_start(MDBX_txn *txn, bool prepare_only);
MDBX_INTERNAL int txn_ro_clone(const MDBX_txn *const source, MDBX_txn *const clone);
MDBX_INTERNAL int txn_ro_reset(MDBX_txn *txn);
MDBX_INTERNAL void txn_ro_free(MDBX_txn *txn);

MDBX_INTERNAL int env_open(MDBX_env *env, mdbx_mode_t mode);
MDBX_INTERNAL MDBX_env_flags_t env_rigorous_envmode_diff(const MDBX_env_flags_t snap_flags,
                                                         const MDBX_env_flags_t flags);
MDBX_INTERNAL int env_info(const MDBX_env *env, const MDBX_txn *txn, MDBX_envinfo *out, troika_t *troika);
MDBX_INTERNAL int env_sync(MDBX_env *env, bool force, bool nonblock);
MDBX_INTERNAL int env_close(MDBX_env *env, bool resurrect_after_fork);
/// \brief Whether the calling thread holds the write lock.
MDBX_INTERNAL bool env_wrlocked_by_me(const MDBX_env *env);
/// \brief Records the calling thread as the holder of the write lock, just taken.
MDBX_INTERNAL void env_wrlock_taken(MDBX_env *env);
/// \brief Whether the calling thread may take the write lock, for lck_txn_lock().
/// \return MDBX_SUCCESS, or MDBX_PANIC when the holder is dead, for its id is
///   given to the calling thread: then the state of its transaction is lost, and
///   the environment is unusable.
MDBX_INTERNAL int env_wrlock_precheck(MDBX_env *env);
MDBX_INTERNAL MDBX_txn *env_owned_wrtxn(const MDBX_env *env);
MDBX_INTERNAL int __must_check_result env_page_auxbuffer(MDBX_env *env);
MDBX_INTERNAL unsigned env_setup_pagesize(MDBX_env *env, const size_t pagesize);
MDBX_INTERNAL bool env_is_page_incore(MDBX_env *const env, pgno_t pgno);
MDBX_INTERNAL void env_clear_incore_cache(const MDBX_env *const env);

MDBX_INTERNAL void env_options_init(MDBX_env *env);
MDBX_INTERNAL void lck_options_init_defaults(MDBX_env *env, lck_t *lck);
MDBX_INTERNAL void env_options_adjust_defaults(MDBX_env *env);
MDBX_INTERNAL void env_options_adjust_dp_limit(MDBX_env *env);
MDBX_INTERNAL pgno_t default_dp_limit(const MDBX_env *env);

MDBX_INTERNAL int __must_check_result tree_deepen_edge(MDBX_cursor *mc, int flags);
MDBX_INTERNAL int tree_deepen_lowest(MDBX_cursor *mc);
MDBX_INTERNAL intptr_t tree_diff_level(const MDBX_cursor *left, const MDBX_cursor *right);

enum page_search_flags {
  Z_MODIFY = 1,
  Z_ROOTONLY = 2,
  Z_FIRST = 4,
  Z_LAST = 8,
};
MDBX_INTERNAL int __must_check_result tree_search(MDBX_cursor *mc, const MDBX_val *key, int flags);

static inline size_t tree_search_branch(const MDBX_cursor *mc, const MDBX_val *key) {
  return clc_get_search_branch(&mc->clc->k)(mc, key);
}

static inline sfr_t tree_search_foliage(MDBX_cursor *mc, const MDBX_val *key) {
  return clc_get_search_foliage(&mc->clc->k)(mc, key);
}

MDBX_INTERNAL int tree_cutoff_twig(MDBX_cursor *mc, const pgno_t pgno, size_t deep, txnid_t parent_txnid,
                                   const bool whole_tree);
MDBX_INTERNAL int tree_cutoff_range(MDBX_cursor *begin, MDBX_cursor *end, bool end_including);
MDBX_INTERNAL int tree_drop(MDBX_cursor *mc);
MDBX_INTERNAL int __must_check_result tree_rebalance(MDBX_cursor *mc);
MDBX_INTERNAL int __must_check_result tree_propagate_key(MDBX_cursor *mc, const MDBX_val *key);
static inline int __must_check_result tree_propagate_nullkey(MDBX_cursor *mc) {
  MDBX_val nullkey;
  nullkey.iov_base = &nullkey;
  nullkey.iov_len = 0;
  return tree_propagate_key(mc, &nullkey);
}
MDBX_INTERNAL void recalculate_merge_thresholds(MDBX_env *env);
MDBX_INTERNAL void recalculate_subpage_thresholds(MDBX_env *env);

MDBX_INTERNAL int __must_check_result tbl_fetch(MDBX_txn *txn, MDBX_cursor *mc, size_t dbi, const MDBX_val *name,
                                                unsigned wanna_flags);
MDBX_INTERNAL int __must_check_result tbl_create(MDBX_txn *txn, MDBX_cursor *mc, size_t slot, const MDBX_val *name,
                                                 unsigned db_flags);
MDBX_INTERNAL int __must_check_result tbl_rebind(MDBX_txn *txn, size_t slot, unsigned db_flags);
MDBX_INTERNAL int __must_check_result tbl_setup(const MDBX_env *env, volatile kvx_t *const kvx, const tree_t *const db);
MDBX_INTERNAL int __must_check_result tbl_setup_ifneed_shared(const MDBX_env *env, volatile kvx_t *const kvx,
                                                              const tree_t *const db, size_t dbi);
MDBX_INTERNAL int __must_check_result tbl_refresh(MDBX_txn *txn, size_t dbi);
MDBX_INTERNAL int __must_check_result tbl_purge(MDBX_cursor *mc);
MDBX_INTERNAL int __must_check_result tbl_stat_summary(const MDBX_txn *txn, MDBX_stat *st);
MDBX_NOTHROW_PURE_FUNCTION MDBX_INTERNAL txnid_t tbl_root_txnid(const MDBX_txn *txn, const size_t dbi);

/*> dist-cutoff-begin */
/* The tests' hold injectors of the dbi registry's fill-vs-rebind window
 * (issues https://github.com/Mithril-mine/libmdbx-devel/issues/1094 and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1133): the arm/hit/
 * release triple of each of the two windows - the shared-slot fill
 * (tbl_setup_ifneed_shared(), src/table.c, between its baseline sequence read
 * and its stores) and the rebind (dbi_rebind(), src/dbi.c, between its
 * poison-window bump and its config stores). The entrant that finds the arm
 * consumes it, reports itself by the hit word and spins until the release,
 * so a regression unit lands the other actor's complete run inside the held
 * window. Dev-only: the only caller is tests/api.c, cut from the amalgamated
 * sources; the armed state lives in MDBX_env::tst_dbi_hold
 * (src/internals.h), zero = unarmed, inert unless called.
 *
 * The tier discipline (the owner's directive, the TST_RDT_JOURNAL pattern of
 * src/logging_and_debug.h, `@anchor:tests-agents-md-dbi-holds` of
 * tests/AGENTS.md): a debug instrument gated by MDBX_DEBUG at the build
 * level, the gates live in the macros themselves - no #if at the call sites.
 * At MDBX_DEBUG < 1 the consult macros resolve to the void-cast no-ops and
 * neither these declarations, nor the state, nor the definitions (src/dbi.c)
 * compile: the compiler deletes the sites, no traces of the injectors in the
 * engine's executable code. The CHECKING tiers carry none of it: the
 * injectors add no assert checks of their own. */
#if MDBX_DEBUG > 0
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_fill_hold_arm(MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_fill_hold_hit(const MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_fill_hold_release(MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_rebind_hold_arm(MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_rebind_hold_hit(const MDBX_env *env);
MDBX_MAYBE_UNUSED MDBX_INTERNAL int dbi_tst_rebind_hold_release(MDBX_env *env);

/* The call sites' gate macros: at MDBX_DEBUG > 0 the consult costs one
 * relaxed load and an untaken branch on these cold paths, the CAS runs only
 * when that load finds the arm. The consults are the file-statics of their
 * home modules (tst_dbi_fill_hold_consult() of src/table.c,
 * tst_dbi_rebind_hold_consult() of src/dbi.c) - the macro's only users. */
#define TST_DBI_FILL_HOLD_CONSULT(env) tst_dbi_fill_hold_consult(env)
#define TST_DBI_REBIND_HOLD_CONSULT(env) tst_dbi_rebind_hold_consult(env)
#else
/* At MDBX_DEBUG < 1 the sites resolve to these void-cast no-ops: no state to
 * read, no branch to take, the compiler deletes them whole. */
#define TST_DBI_FILL_HOLD_CONSULT(env) ((void)(env))
#define TST_DBI_REBIND_HOLD_CONSULT(env) ((void)(env))
#endif /* MDBX_DEBUG > 0 */
/*< dist-cutoff-end */

/* coherency.c */
MDBX_INTERNAL bool coherency_check_meta(const MDBX_env *env, const volatile meta_t *meta, bool report);
MDBX_INTERNAL int coherency_fetch_head(MDBX_txn *txn, const meta_ptr_t head, uint64_t *timestamp);
MDBX_INTERNAL int coherency_check_written(const MDBX_env *env, const txnid_t txnid, const volatile meta_t *meta,
                                          const intptr_t pgno, uint64_t *timestamp);
MDBX_INTERNAL int coherency_timeout(uint64_t *timestamp, intptr_t pgno, const MDBX_env *env);

/* histogram.c */
#define HISTOGRAM_LE0 1
MDBX_INTERNAL void histogram_acc_ex(const size_t value, struct MDBX_chk_histogram *histogram, unsigned options);
MDBX_MAYBE_UNUSED static inline void histogram_acc(const size_t value, struct MDBX_chk_histogram *histogram) {
  histogram_acc_ex(value, histogram, 0);
}
MDBX_INTERNAL MDBX_chk_line_t *histogram_dist(MDBX_chk_line_t *line, const struct MDBX_chk_histogram *histogram,
                                              const char *prefix, const char *first, bool amount);
MDBX_INTERNAL MDBX_chk_line_t *histogram_print(MDBX_chk_scope_t *scope, MDBX_chk_line_t *line,
                                               const struct MDBX_chk_histogram *histogram, const char *prefix,
                                               const char *first, bool amount);

/* print.c */
MDBX_INTERNAL void chk_line_end(MDBX_chk_line_t *line);
MDBX_INTERNAL __must_check_result MDBX_chk_line_t *chk_line_begin(MDBX_chk_scope_t *const scope,
                                                                  enum MDBX_chk_severity severity);
MDBX_INTERNAL MDBX_chk_line_t *chk_line_feed(MDBX_chk_line_t *line);
MDBX_INTERNAL MDBX_chk_line_t *chk_flush(MDBX_chk_line_t *line);
MDBX_INTERNAL size_t chk_print_wanna(MDBX_chk_line_t *line, size_t need);
MDBX_INTERNAL MDBX_chk_line_t *chk_puts(MDBX_chk_line_t *line, const char *str);
MDBX_INTERNAL MDBX_chk_line_t *chk_print_va(MDBX_chk_line_t *line, const char *fmt, va_list args);
MDBX_INTERNAL MDBX_chk_line_t *MDBX_PRINTF_ARGS(2, 3) chk_print(MDBX_chk_line_t *line, const char *fmt, ...);
MDBX_INTERNAL void chk_println_va(MDBX_chk_scope_t *const scope, enum MDBX_chk_severity severity, const char *fmt,
                                  va_list args);
MDBX_INTERNAL void chk_println(MDBX_chk_scope_t *const scope, enum MDBX_chk_severity severity, const char *fmt, ...);

/* global.c */
/* The RAM-derived estimate (pages) behind the default database geometry:
 * the host-wide figures, never the ones clamped by the process's memory
 * limit - a database file need not fit in RAM, so the limit must not
 * shrink the default geo.upper (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1258). Un-hidden
 * from global.c for the test suite: the figure under an installed fake
 * limit is the pinned contract itself, for the library computes it once at
 * the init, before any override could be installed. */
MDBX_INTERNAL size_t assume_ram_pages(void);
