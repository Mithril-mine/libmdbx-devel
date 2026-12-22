/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

/*------------------------------------------------------------------------------
 * Readers API */

/* Verifies the lock region's wipe-guard against this environment's copy
 * (lck_t::wipe_guard and MDBX_env::lck_wipe_guard, the lemma
 * `@anchor:lck-region-wipe-guard` of docs/engineering/libmdbx-invariants.md).
 * A reader-table scan holds no lock, so a second initialization of the region
 * while it is in flight - the manufactured state of the CI parallel-copies
 * storm, issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117 - was
 * undetectable before the guard: the mid-wipe slot shapes pass every existing
 * check (the liveness probes see a live pid, the double-read validation sees a
 * stable state). A mismatch here proves that second initialization under a
 * live scan and panics with both values. */
static __cold void wipe_guard_verify(const MDBX_env *env, const lck_t *lck) {
  const uint64_t region = atomic_load64(&lck->wipe_guard, mo_Relaxed);
  if (unlikely(region != env->lck_wipe_guard))
    panic_fmt(env,
              "lck-region wipe-guard mismatch: region 0x%016" PRIx64 ", env-copy 0x%016" PRIx64
              " - the lock region was initialized again under a live reader-table scan"
              " (docs/engineering/libmdbx-invariants.md, lemma `lck-region-wipe-guard`; issue #1117)",
              region, env->lck_wipe_guard);
}

__cold int mdbx_reader_list(const MDBX_env *env, MDBX_reader_list_func func, void *ctx) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(!func))
    return LOG_IFERR(MDBX_EINVAL);

  rc = MDBX_RESULT_TRUE;
  int serial = 0;
  lck_t *const lck = env->lck_mmap.lck;
  if (likely(lck)) {
    /* @anchor: lck-region-wipe-guard-verify */
    wipe_guard_verify(env, lck);
    const size_t snap_nreaders = rdt_count(env, lck);
    for (size_t i = 0; i < snap_nreaders; i++) {
      const reader_slot_t *slot = lck->rdt + i;
    retry_reader:;
      const mdbx_pid_t pid = atomic_load_pid(&slot->pid, mo_AcquireRelease);
      if (!pid)
        continue;
      txnid_t txnid = safe64_read(&slot->txnid);
      const uint64_t tid = atomic_load64(&slot->tid, mo_Relaxed);
      const pgno_t pages_used = atomic_load32(&slot->snapshot_pages_used, mo_Relaxed);
      const uint64_t reader_pages_retired = atomic_load64(&slot->snapshot_pages_retired, mo_Relaxed);
      /* The acquire re-reads of the data fields precede the final acquire re-read of the
       * txnid - the `mvcc_snapshot_oldest_rw()` shape: an acquire read of the fresh data
       * synchronizes with the publication's release-stores of the data fields (C11
       * 5.1.2.4p11), so the publication's marker happens-before the final txnid re-read
       * (5.1.2.4p22) and a stale-but-valid txnid cannot pair with fresh data - the equality
       * checks then force the re-read of the slot instead of passing a torn pair to the
       * user's callback; the lemma `@anchor:reader-slot-double-read-validation-fence`
       * (docs/engineering/libmdbx-invariants.md) states the rule. */
      if (unlikely(pid != atomic_load_pid(&slot->pid, mo_AcquireRelease) ||
                   tid != atomic_load64(&slot->tid, mo_AcquireRelease) ||
                   pages_used != atomic_load32(&slot->snapshot_pages_used, mo_AcquireRelease) ||
                   reader_pages_retired != atomic_load64(&slot->snapshot_pages_retired, mo_AcquireRelease) ||
                   txnid != safe64_read(&slot->txnid)))
        goto retry_reader;

      /* The guard is re-checked on every listed row: a second initialization
       * under this scan changes the region's value while the row's bytes may
       * pass the stability validation above. */
      wipe_guard_verify(env, lck);
      /* A raw zero txnid of a slot with a published pid is the mid-wipe shape
       * of the region's memset (the wipe zeroes txnid's bytes at offset 0
       * before pid's at offset 16): the engine itself never writes a raw zero
       * into txnid - the safe64 family stores the UINT64_MAX marker or a real
       * txnid, and MIN_TXNID > 0 - which is the same premise the eASSERT below
       * stands on. Permanent and active in release builds, where the eASSERT
       * compiles out; both mid-wipe shapes (with either the old tid or the
       * zeroed one) carry txnid == 0, so the check does not depend on the tid
       * byte's fate and holds for the MDBX_NOSTICKYTHREADS mode too, whose
       * slots legitimately carry tid == 0 with a published pid. */
      if (unlikely(txnid == 0))
        panic_fmt(env,
                  "reader-slot [%zu] of pid %zu has raw zero txnid - the lock region wipe under a live"
                  " reader-table scan (docs/engineering/libmdbx-invariants.md, lemma"
                  " `lck-region-wipe-guard`; issue #1117)",
                  i, (size_t)pid);
      eASSERT0(env, txnid > 0);
      if (txnid >= SAFE64_INVALID_THRESHOLD)
        txnid = 0;

      size_t bytes_used = 0;
      size_t bytes_retained = 0;
      uint64_t lag = 0;
      if (txnid) {
        troika_t troika = meta_tap(env);
      retry_header:;
        const meta_ptr_t head = meta_recent(env, &troika);
        const uint64_t head_pages_retired = unaligned_peek_u64_volatile(4, head.ptr_v->pages_retired);
        if (unlikely(meta_should_retry(env, &troika) ||
                     head_pages_retired != unaligned_peek_u64_volatile(4, head.ptr_v->pages_retired)))
          goto retry_header;

        lag = (head.txnid - txnid) / xMDBX_TXNID_STEP;
        bytes_used = pgno2bytes(env, pages_used);
        bytes_retained = (head_pages_retired > reader_pages_retired)
                             ? pgno2bytes(env, (pgno_t)(head_pages_retired - reader_pages_retired))
                             : 0;
      }
      if (unlikely(txnid != 0 && bytes_used == 0)) {
        /* A held MVCC snapshot always holds pages (the lemma
         * `@anchor:zero-used-never-held-with-valid-txnid` in docs/engineering/libmdbx-invariants.md):
         * a coherent-reading row with the zeroed used is the recycle composite - a cross-instant
         * pairing of the fields of different instants, which no slot ever held as its state.
         * The listing must not carry such rows; the probe registry counts them for the
         * diagnostics (see mdbx_tst_reader_list_zeroed_rows()). */
        MPROBE_WATCH(reader_list_zeroed_row, (unsigned)txnid);
        continue;
      }
      rc = func(ctx, ++serial, (unsigned)i, pid, (mdbx_tid_t)((intptr_t)tid), txnid, lag, bytes_used, bytes_retained);
      if (unlikely(rc != MDBX_SUCCESS))
        break;
    }
    /* The exit re-check completes the per-call coverage: a wipe wholly nested
     * between the pre-loop check and this one is detected even when it left no
     * shape for the loop's rows (it ended before the scan saw its window), and
     * the paths that ran no rows - an empty table, a callback-stopped loop -
     * are covered too. */
    wipe_guard_verify(env, lck);
  }

  return LOG_IFERR(rc);
}

__cold int mdbx_reader_check(MDBX_env *env, int *dead) {
  if (dead)
    *dead = 0;
  return LOG_IFERR(mvcc_cleanup_dead(env, false, dead));
}

__cold int mdbx_thread_register(const MDBX_env *env) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(!env->lck_mmap.lck))
    return LOG_IFERR((env->flags & MDBX_EXCLUSIVE) ? MDBX_EINVAL : MDBX_EPERM);

  if (unlikely((env->flags & ENV_TXKEY) == 0)) {
    eASSERT0(env, env->flags & MDBX_NOSTICKYTHREADS);
    return LOG_IFERR(MDBX_EINVAL) /* MDBX_NOSTICKYTHREADS mode */;
  }

  eASSERT0(env, (env->flags & (MDBX_NOSTICKYTHREADS | ENV_TXKEY)) == ENV_TXKEY);
  reader_slot_t *slot = thread_rthc_get(env->me_txkey);
  if (unlikely(slot != nullptr)) {
    eASSERT0(env, atomic_load_pid(&slot->pid, mo_Relaxed) == env->registered_livepid);
    eASSERT1(env, env->registered_livepid == osal_getpid());
    eASSERT1(env, slot->tid.weak == osal_thread_self());
    if (unlikely(atomic_load_pid(&slot->pid, mo_Relaxed) != env->registered_livepid))
      return LOG_IFERR(MDBX_BAD_RSLOT);
    return MDBX_RESULT_TRUE /* already registered */;
  }

  return LOG_IFERR(mvcc_bind_slot((MDBX_env *)env).err);
}

__cold int mdbx_thread_unregister(const MDBX_env *env) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(!env->lck_mmap.lck))
    return MDBX_RESULT_TRUE;

  if (unlikely((env->flags & ENV_TXKEY) == 0)) {
    eASSERT0(env, env->flags & MDBX_NOSTICKYTHREADS);
    return MDBX_RESULT_TRUE /* MDBX_NOSTICKYTHREADS mode */;
  }

  eASSERT0(env, (env->flags & (MDBX_NOSTICKYTHREADS | ENV_TXKEY)) == ENV_TXKEY);
  reader_slot_t *slot = thread_rthc_get(env->me_txkey);
  if (unlikely(slot == nullptr))
    return MDBX_RESULT_TRUE /* not registered */;

  eASSERT0(env, atomic_load_pid(&slot->pid, mo_Relaxed) == env->registered_livepid);
  if (unlikely(atomic_load_pid(&slot->pid, mo_Relaxed) != env->registered_livepid ||
               slot->tid.weak != osal_thread_self()))
    return LOG_IFERR(MDBX_BAD_RSLOT);

  eASSERT0(env, !safe64_is_valid_ptr(&slot->txnid));
  if (unlikely(safe64_is_valid_ptr(&slot->txnid)))
    return LOG_IFERR(MDBX_BUSY) /* transaction is still active */;

  atomic_store32(&slot->pid, 0, mo_Relaxed);
  atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
  thread_rthc_set(env->me_txkey, nullptr);
  return MDBX_SUCCESS;
}

/*------------------------------------------------------------------------------
 * Locking API */

int mdbx_txn_lock(MDBX_env *env, bool dont_wait) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(env->flags & MDBX_RDONLY))
    return LOG_IFERR(MDBX_EACCESS);
  if (dont_wait && unlikely(env->basal_txn->owner || (env->basal_txn->flags & MDBX_TXN_FINISHED) == 0))
    return LOG_IFERR(MDBX_BUSY);

  return LOG_IFERR(lck_txn_lock(env, dont_wait));
}

int mdbx_txn_unlock(MDBX_env *env) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(env->flags & MDBX_RDONLY))
    return LOG_IFERR(MDBX_EACCESS);
#if MDBX_TXN_CHECKOWNER
  if (unlikely(env->basal_txn->owner != osal_thread_self()))
    return LOG_IFERR(MDBX_THREAD_MISMATCH);
#endif /* MDBX_TXN_CHECKOWNER */
  if (unlikely((env->basal_txn->flags & MDBX_TXN_FINISHED) == 0))
    return LOG_IFERR(MDBX_BUSY);

  lck_txn_unlock(env);
  return MDBX_SUCCESS;
}

/*------------------------------------------------------------------------------
 * Auxiliary */

__cold const char *mdbx_ratio2digits(uint64_t numerator, uint64_t denominator, int precision, char *buffer,
                                     size_t buffer_size) {
  if (!buffer)
    return "nullptr";
  else if (buffer_size < sizeof(ratio2digits_buffer_t))
    return "buffer-too-small";
  else if (!denominator)
    return numerator ? "infinity" : "undefined";
  else
    return ratio2digits(numerator, denominator, (ratio2digits_buffer_t *)buffer, precision);
}

__cold const char *mdbx_ratio2percents(uint64_t value, uint64_t whole, char *buffer, size_t buffer_size) {
  if (!buffer)
    return "nullptr";
  else if (buffer_size < sizeof(ratio2digits_buffer_t))
    return "buffer-too-small";
  else if (!whole)
    return value ? "infinity" : "undefined";
  else
    return ratio2percent(value, whole, (ratio2digits_buffer_t *)buffer);
}
