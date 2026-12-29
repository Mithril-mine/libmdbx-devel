/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

bsr_t mvcc_bind_slot(MDBX_env *env) {
  eASSERT0(env, env->lck_mmap.lck);
  eASSERT0(env, env->lck->magic_and_version == MDBX_LOCK_MAGIC);
  eASSERT0(env, env->lck->os_and_format == MDBX_LOCK_FORMAT);

  bsr_t result = {lck_rdt_lock(env), nullptr};
  if (unlikely(MDBX_IS_ERROR(result.err)))
    return result;
  if (unlikely(env->flags & ENV_FATAL_ERROR)) {
    lck_rdt_unlock(env);
    result.err = MDBX_PANIC;
    return result;
  }
  if (unlikely(!env->dxb_mmap.base)) {
    lck_rdt_unlock(env);
    result.err = MDBX_EPERM;
    return result;
  }

  result.err = MDBX_SUCCESS;
  size_t slot, nreaders;
  while (1) {
    nreaders = rdt_count(env, env->lck);
    for (slot = 0; slot < nreaders; slot++)
      if (!atomic_load_pid(&env->lck->rdt[slot].pid, mo_AcquireRelease))
        break;

    if (likely(slot < env->max_readers))
      break;

    int dead = 0;
    result.err = mvcc_cleanup_dead(env, true, &dead);
    if (result.err != MDBX_RESULT_TRUE && !(result.err == MDBX_SUCCESS && dead > 0)) {
      lck_rdt_unlock(env);
      result.err = (result.err == MDBX_SUCCESS) ? MDBX_READERS_FULL : result.err;
      return result;
    }
  }

  result.slot = &env->lck->rdt[slot];
  /* Claim the reader slot, carefully since other code
   * uses the reader table un-mutexed: First reset the
   * slot, next publish it in lck->rdt_length.  After
   * that, it is safe for mdbx_env_close() to touch it.
   * When it will be closed, we can finally claim it. */
  /* the slot journal's seize event: the txnid column carries the slot's
   * prior raw word - a seized slot holding anything but the free/void shape
   * is the hunted evidence (the wipe's published-pid-with-zero-txnid
   * included) */
  const uint64_t seize_begin = TST_RDT_JOURNAL_BEGIN();
  const uint64_t seize_prior = seize_begin ? safe64_read(&result.slot->txnid) : 0;
  atomic_store32(&result.slot->pid, 0, mo_AcquireRelease);
  safe64_reset(&result.slot->txnid, true);
  if (slot == nreaders)
    env->lck->rdt_length.weak = (uint32_t)++nreaders;
  const bool nosticky = (env->flags & MDBX_NOSTICKYTHREADS) != 0;
  atomic_store64(&result.slot->tid, nosticky ? 0 : osal_thread_self(), mo_AcquireRelease);
  jitter4testing(true);
  /* With MDBX_NOSTICKYTHREADS each transaction takes a slot, but zero is there already: the cache line stays shared. */
  const uint64_t handle = nosticky ? 0 : osal_thread_handle();
  mdbx_atomic_uint64_t *const thread = rdt_thread(env, result.slot);
  if (unlikely(thread->weak != handle))
    atomic_store64(thread, handle, mo_AcquireRelease);
  atomic_store32(&result.slot->pid, env->pid, mo_AcquireRelease);
  TST_RDT_JOURNAL("mvcc_bind_slot:seize", slot, seize_prior, seize_begin);
  lck_rdt_unlock(env);

  if (likely(env->flags & ENV_TXKEY)) {
    eASSERT0(env, env->registered_livepid == env->pid);
    thread_rthc_set(env->me_txkey, result.slot);
  }
  return result;
}

MDBX_MAYBE_UNUSED __hot orsi_ro_t mvcc_snapshot_oldest_ro(const MDBX_txn *const txn,
                                                          const bool need_thisprocess_oldest) {
  const uint32_t nothing_changed_signature = NOTHING_CHANGED_SIGNATURE;
  tASSERT0(txn, (txn->flags & txn_ro_flat) != 0);
  orsi_ro_t result;
  lck_t *const lck = txn->env->lck;
  result.nreaders = rdt_count(txn->env, lck);
  result.thisprocess_oldest_txnid = result.oldest_txnid = result.recent_txnid = recent_committed_txnid(txn->env);

  if (!need_thisprocess_oldest && nothing_changed_signature == atomic_load32(&lck->rdt_refresh_flag, mo_Relaxed)) {
    result.oldest_txnid = atomic_load64(&lck->cached_oldest_txnid, mo_AcquireRelease);
    if (nothing_changed_signature == atomic_load32(&lck->rdt_refresh_flag, mo_Relaxed))
      return result;
  }

  for (size_t i = 0; i < result.nreaders; ++i) {
    const mdbx_pid_t pid = atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease);
    if (!pid)
      continue;

    jitter4testing(true);
    const txnid_t reader_txnid = safe64_read(&lck->rdt[i].txnid);
    result.oldest_txnid = (result.oldest_txnid > reader_txnid) ? reader_txnid : result.oldest_txnid;
    if (pid == txn->env->registered_livepid && result.thisprocess_oldest_txnid > reader_txnid)
      result.thisprocess_oldest_txnid = reader_txnid;
  }

  return result;
}

__hot orsi_rw_t mvcc_snapshot_oldest_rw(const MDBX_txn *const txn, const bool may_lag) {
  const uint32_t nothing_changed_signature = NOTHING_CHANGED_SIGNATURE;
  tASSERT0(txn, (txn->flags & txn_ro_flat) == 0);
  lck_t *const lck = txn->env->lck;
  /* Always re-assigned before any use (the scan pass fills it from the steady
   * meta-page or an older reader's slot, and the scan-skipping paths never
   * reach the use); the zero initializer only satisfies the optimizer's
   * uninitialized analysis, which cannot prove the re-assignment through the
   * scan loop at optimization-enabled builds. */
  uint64_t oldest_retired_pages = 0;
  const txnid_t prev_oldest = atomic_load64(&lck->cached_oldest_txnid, mo_AcquireRelease);
  const meta_ptr_t steady = meta_prefer_steady(txn->env, &txn->wr.troika);
  orsi_rw_t result = {.steady_txnid = steady.txnid, .oldest_txnid = prev_oldest};
  tASSERT0(txn, steady.txnid <= txn->env->basal_txn->txnid);
  /* A cached oldest-reader txnid beyond the steady snapshot cannot be
   * legitimate: both live in the externally-writable lock mapping, and steady
   * is the newest snapshot that any live reader may reference. Never trust a
   * forged/corrupted value (previously only a debug-build assertion caught
   * it): force a full reader-table rescan below so the true oldest is
   * computed from the actual reader slots, and ignore the cached value when
   * deciding whether a reader lagged behind the previous-oldest (otherwise
   * every legitimately-old reader would look "stuck" and be demoted). */
  const bool distrust_cached_oldest = (prev_oldest > steady.txnid);
  const txnid_t trusted_oldest = distrust_cached_oldest ? MIN_TXNID : prev_oldest;
  if (unlikely(distrust_cached_oldest))
    NOTICE("cached oldest-reader %" PRIaTXN " beyond steady %" PRIaTXN ", forcing rescan", prev_oldest, steady.txnid);

  bool rescan_forced = distrust_cached_oldest;
  size_t passes = 0;
  while (rescan_forced || nothing_changed_signature != atomic_load32(&lck->rdt_refresh_flag, mo_Relaxed)) {
    if (may_lag && unlikely(++passes > 4) && !distrust_cached_oldest && prev_oldest >= MIN_TXNID) {
      /* Readers keep starting and ending, so no pass saw a stable table, and
       * each further pass costs the whole table again. A few passes absorb a
       * single change; after that, return the previous oldest. A full scan
       * never returns less (the pass below skips readers older than it), so
       * it is a safe lower bound, only not the newest one. The cache and the
       * refresh flag stay as they are, so the next call scans again. A fresh
       * lock file has no previous oldest yet (zero), then the scan goes on
       * without a bound, as before. */
      result.oldest_txnid = prev_oldest;
      return result;
    }
    MPROBE_WATCH(mvcc_oldest_scan_pass, passes);
    rescan_forced = false;
    atomic_store32(&lck->rdt_refresh_flag, nothing_changed_signature, mo_Relaxed);
    jitter4testing(false);
    const size_t snap_nreaders = rdt_count(txn->env, lck);
    result.oldest_txnid = result.steady_txnid;
    oldest_retired_pages = unaligned_peek_u64(4, steady.ptr_c->pages_retired);

    for (size_t i = 0; i < snap_nreaders; ++i) {
    retry:;
      const mdbx_pid_t pid = atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease);
      if (!pid)
        continue;
      jitter4testing(true);

      const uint64_t reader_retired = atomic_load64(&lck->rdt[i].snapshot_pages_retired, mo_Relaxed);
      /* the acquire txnid read anchors the pair: the writer publishes used/retired by the
       * release-stores of the fields themselves (mo_AcquireRelease, see ro_seize()) and
       * then txnid (release), so a publication this read observes is projected onto the
       * validation re-reads below (happens-before) and a torn "stale used/retired +
       * fresh txnid" pair is caught by the re-reads; the lemma
       * `@anchor:reader-slot-double-read-validation-fence`
       * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule */
      const txnid_t reader_txnid = atomic_load64(&lck->rdt[i].txnid, mo_AcquireRelease);
      if (unlikely(reader_retired != atomic_load64(&lck->rdt[i].snapshot_pages_retired, mo_AcquireRelease) ||
                   reader_txnid != atomic_load64(&lck->rdt[i].txnid, mo_AcquireRelease))) {
        atomic_yield();
        goto retry;
      }

      if (unlikely(reader_txnid < trusted_oldest)) {
        if (unlikely(nothing_changed_signature == atomic_load32(&lck->rdt_refresh_flag, mo_Relaxed))) {
          const uint64_t kick_begin = TST_RDT_JOURNAL_BEGIN();
          if (safe64_reset_compare(&lck->rdt[i].txnid, reader_txnid)) {
            TST_RDT_JOURNAL("mvcc_snapshot_oldest_rw:kick", i, reader_txnid, kick_begin);
            NOTICE("kick stuck reader[%zu of %zu].pid_%zu %" PRIaTXN " < prev-oldest %" PRIaTXN
                   ", steady-txn %" PRIaTXN,
                   i, snap_nreaders, (size_t)pid, reader_txnid, prev_oldest, steady.txnid);
          }
        }
        continue;
      }

      if (reader_txnid < result.oldest_txnid) {
        result.oldest_txnid = reader_txnid;
        oldest_retired_pages = reader_retired;
        if (MDBX_CHECKING < 1 && result.oldest_txnid == prev_oldest)
          break;
      }
    }
  }

  if (result.oldest_txnid != prev_oldest) {
    VERBOSE("update oldest %" PRIaTXN " -> %" PRIaTXN, prev_oldest, result.oldest_txnid);
    tASSERT0(txn, distrust_cached_oldest || result.oldest_txnid >= lck->cached_oldest_txnid.weak);
    tASSERT0(txn, distrust_cached_oldest || oldest_retired_pages >= lck->cached_oldest_retired.weak);
    atomic_store64(&lck->cached_oldest_txnid, result.oldest_txnid, mo_Relaxed);
    atomic_store64(&lck->cached_oldest_retired, oldest_retired_pages, mo_Relaxed);
    const meta_ptr_t recent = meta_recent(txn->env, &txn->wr.troika);
    const uint64_t reader_lag = recent.txnid - result.oldest_txnid;
    if (reader_lag > atomic_load32(&lck->pgops.gc_prof.max_reader_lag, mo_Relaxed))
      atomic_store32(&lck->pgops.gc_prof.max_reader_lag, (reader_lag < UINT32_MAX) ? (uint32_t)reader_lag : UINT32_MAX,
                     mo_Relaxed);
    const uint64_t recent_retired = unaligned_peek_u64(4, recent.ptr_c->pages_retired);
    if (recent_retired > oldest_retired_pages) {
      const uint64_t retained_pages = recent_retired - oldest_retired_pages;
      if (retained_pages > atomic_load32(&lck->pgops.gc_prof.max_retained_pages, mo_Relaxed))
        atomic_store32(&lck->pgops.gc_prof.max_retained_pages,
                       (retained_pages < UINT32_MAX) ? (uint32_t)retained_pages : UINT32_MAX, mo_Relaxed);
    }
  }
  return result;
}

pgno_t mvcc_snapshot_largest(const MDBX_env *env, pgno_t last_used_page) {
  lck_t *const lck = env->lck;
retry:;
  const size_t snap_nreaders = rdt_count(env, lck);
  for (size_t i = 0; i < snap_nreaders; ++i) {
    if (atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease)) {
      /* jitter4testing(true); */
      const pgno_t snap_pages = atomic_load32(&lck->rdt[i].snapshot_pages_used, mo_Relaxed);
      const txnid_t snap_txnid = safe64_read(&lck->rdt[i].txnid);
      if (unlikely(snap_pages != atomic_load32(&lck->rdt[i].snapshot_pages_used, mo_AcquireRelease) ||
                   snap_txnid != safe64_read(&lck->rdt[i].txnid)))
        goto retry;
      if (last_used_page < snap_pages && snap_txnid <= env->basal_txn->txnid)
        last_used_page = snap_pages;
    }
  }

  return last_used_page;
}

/* Find largest mvcc-snapshot still referenced by this process. */
pgno_t mvcc_largest_this(MDBX_env *env, pgno_t largest) {
  lck_t *const lck = env->lck;
  const size_t snap_nreaders = rdt_count(env, lck);
  for (size_t i = 0; i < snap_nreaders; ++i) {
  retry:
    if (atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease) == env->registered_livepid) {
      /* jitter4testing(true); */
      const pgno_t snap_pages = atomic_load32(&lck->rdt[i].snapshot_pages_used, mo_Relaxed);
      const txnid_t snap_txnid = safe64_read(&lck->rdt[i].txnid);
      if (unlikely(snap_pages != atomic_load32(&lck->rdt[i].snapshot_pages_used, mo_AcquireRelease) ||
                   snap_txnid != safe64_read(&lck->rdt[i].txnid)))
        goto retry;
      if (largest < snap_pages &&
          atomic_load64(&lck->cached_oldest_txnid, mo_AcquireRelease) <=
              /* ignore pending updates */ snap_txnid &&
          snap_txnid <= MAX_TXNID)
        largest = snap_pages;
    }
  }
  return largest;
}

static bool pid_insert(mdbx_pid_t *list, mdbx_pid_t pid) {
  /* binary search of pid in list */
  size_t base = 0;
  size_t cursor = 1;
  int32_t val = 0;
  size_t n = /* length */ list[0];

  while (n > 0) {
    size_t pivot = n >> 1;
    cursor = base + pivot + 1;
    val = pid - list[cursor];

    if (val < 0) {
      n = pivot;
    } else if (val > 0) {
      base = cursor;
      n -= pivot + 1;
    } else {
      /* found, so it's a duplicate */
      return false;
    }
  }

  if (val > 0)
    ++cursor;

  list[0]++;
  for (n = list[0]; n > cursor; n--)
    list[n] = list[n - 1];
  list[n] = pid;
  return true;
}

__cold int mvcc_cleanup_dead(MDBX_env *env, int rdt_locked, int *dead) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  eASSERT0(env, rdt_locked >= 0);
  lck_t *const lck = env->lck_mmap.lck;
  if (unlikely(lck == nullptr)) {
    /* exclusive mode */
    if (dead)
      *dead = 0;
    return MDBX_SUCCESS;
  }

  const size_t snap_nreaders = rdt_count(env, lck);
  mdbx_pid_t pidsbuf_onstask[142];
  mdbx_pid_t *const pids = (snap_nreaders < ARRAY_LENGTH(pidsbuf_onstask))
                               ? pidsbuf_onstask
                               : osal_malloc((snap_nreaders + 1) * sizeof(mdbx_pid_t));
  if (unlikely(!pids))
    return MDBX_ENOMEM;

  pids[0] = 0;
  int count = 0;
  for (size_t i = 0; i < snap_nreaders; i++) {
    const mdbx_pid_t pid = atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease);
    if (pid == 0)
      continue /* skip empty */;
    if (pid == env->pid)
      continue /* skip self */;
    if (!pid_insert(pids, pid))
      continue /* such pid already processed */;

    /* The coarser liveness (see lck_livepid_check() in lck.h): a slot of a
     * dead process whose pid was re-used by a live opener stays until that
     * opener closes. */
    int err = lck_livepid_check(env, pid);
    if (err == MDBX_RESULT_TRUE)
      continue /* reader is live */;

    if (err != MDBX_SUCCESS) {
      rc = err;
      break /* lck_livepid_check() failed */;
    }

    /* stale reader found */
    if (!rdt_locked) {
      err = lck_rdt_lock(env);
      if (MDBX_IS_ERROR(err)) {
        rc = err;
        break;
      }

      rdt_locked = -1;
      if (err == MDBX_RESULT_TRUE) {
        /* mutex recovered, the osal_ipclock_failed() checked all readers */
        rc = MDBX_RESULT_TRUE;
        break;
      }

      /* a other process may have clean and reused slot, recheck */
      if (lck->rdt[i].pid.weak != (size_t)pid)
        continue;

      err = lck_livepid_check(env, pid);
      if (MDBX_IS_ERROR(err)) {
        rc = err;
        break;
      }

      if (err != MDBX_SUCCESS)
        continue /* the race with other process, slot reused */;
    }

    /* clean it */
    for (size_t ii = i; ii < snap_nreaders; ii++) {
      if (lck->rdt[ii].pid.weak == (size_t)pid) {
        DEBUG("clear stale reader pid %" PRIuPTR " txn %" PRIaTXN, (size_t)pid, lck->rdt[ii].txnid.weak);
        atomic_store32(&lck->rdt[ii].pid, 0, mo_Relaxed);
        atomic_store32(&lck->rdt_refresh_flag, true, mo_Relaxed);
        count++;
      }
    }
  }

  if (likely(!MDBX_IS_ERROR(rc)))
    atomic_store64(&lck->readers_check_timestamp, osal_monotime(), mo_Relaxed);

  if (rdt_locked < 0)
    lck_rdt_unlock(env);

  if (pids != pidsbuf_onstask)
    osal_free(pids);

  if (dead)
    *dead = count;
  return rc;
}

__cold bool mvcc_kick_laggards(MDBX_txn *txn, const txnid_t straggler,
                               struct gc_reclaiming_obstacle *optional_obstacle) {
  DEBUG("DB size maxed out by reading #%" PRIaTXN, straggler);
  /* The legacy fence that stood here had no ordering duty: the kick's sampling anchors itself
   * by its own acquire reads (the lemma `@anchor:reader-slot-double-read-validation-fence`
   * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule). */
  if (optional_obstacle) {
    optional_obstacle->pid = 0;
    optional_obstacle->tid = 0;
    optional_obstacle->thread = (mdbx_thread_t)0;
    optional_obstacle->txnid = 0;
  }

  MDBX_env *const env = txn->env;
  MDBX_hsr_func const callback = env->hsr_callback;
  orsi_rw_t orsi;
  bool notify_eof_of_loop = false;
  int retry = 0;

  do {
    atomic_store32(&env->lck->rdt_refresh_flag, /* force refresh */ true, mo_Relaxed);
    orsi = mvcc_snapshot_oldest_rw(txn, false);
    eASSERT0(env, orsi.oldest_txnid < env->basal_txn->txnid);
    eASSERT0(env, orsi.oldest_txnid >= straggler);
    eASSERT0(env, orsi.oldest_txnid >= env->lck->cached_oldest_txnid.weak);

    lck_t *const lck = env->lck_mmap.lck;
    if (orsi.oldest_txnid == orsi.steady_txnid || orsi.oldest_txnid > straggler || /* without-LCK mode */ !lck)
      break;

    if (MDBX_IS_ERROR(mvcc_cleanup_dead(env, false, nullptr)))
      break;

    reader_slot_t *stucked = nullptr;
    uint64_t stucked_retired = 0;
    uint64_t stucked_tid = 0;
    for (size_t i = 0; i < rdt_count(env, lck); ++i) {
      mdbx_pid_t pid;
      reader_slot_t *const slot = &lck->rdt[i];
    retry:;
      const txnid_t slot_snap_mvcc = safe64_read(&slot->txnid);
      if (slot_snap_mvcc == orsi.oldest_txnid && (pid = atomic_load_pid(&slot->pid, mo_AcquireRelease)) != 0) {
        const uint64_t tid = safe64_read(&slot->tid);
        if (tid == MDBX_TID_TXN_PARKED) {
          /* Читающая транзакция была помечена владельцем как "припаркованная",
           * т.е. подлежащая асинхронному прерыванию, либо восстановлению
           * по активности читателя.
           *
           * Если первый CAS(slot->tid) будет успешным, то
           * safe64_reset_compare() безопасно очистит txnid, либо откажется
           * из-за того что читатель сбросил и/или перезапустил транзакцию.
           * При этом читатеть может не заметить вытестения, если приступит
           * к завершению транзакции. Все эти исходы нас устраивют.
           *
           * Если первый CAS(slot->tid) будет НЕ успешным, то значит читатеть
           * восстановил транзакцию, либо завершил её, либо даже освободил слот.
           */
          const uint64_t oust_begin = TST_RDT_JOURNAL_BEGIN();
          bool ousted =
#if MDBX_64BIT_CAS
              atomic_cas64(&slot->tid, MDBX_TID_TXN_PARKED, MDBX_TID_TXN_OUSTED);
#else
              atomic_cas32(&slot->tid.low, (uint32_t)MDBX_TID_TXN_PARKED, (uint32_t)MDBX_TID_TXN_OUSTED);
#endif
          if (likely(ousted)) {
            ousted = safe64_reset_compare(&slot->txnid, slot_snap_mvcc);
            if (ousted)
              TST_RDT_JOURNAL("mvcc_cleanup_dead:oust-parked", i, slot_snap_mvcc, oust_begin);
            NOTICE("ousted-%s parked read-txn %" PRIaTXN ", pid %zu, tid 0x%" PRIx64, ousted ? "complete" : "half",
                   slot_snap_mvcc, (size_t)pid, tid);
            eASSERT0(env, ousted || safe64_read(&slot->txnid) > orsi.oldest_txnid);
            continue;
          }
          goto retry;
        }
        stucked_tid = tid;
        stucked_retired = atomic_load64(&lck->rdt[i].snapshot_pages_retired, mo_Relaxed);
        stucked = slot;
      }
    }

    if (!stucked)
      break;

    mdbx_pid_t pid = atomic_load_pid(&stucked->pid, mo_AcquireRelease);
    /* right here, between the pid and the tid: see rdt_thread_read() */
    const mdbx_thread_t thread = rdt_thread_read(env, stucked);
    /* The pid comes from the externally-writable reader table; a non-positive
     * value is forged/corrupt and must never reach the (potentially
     * kill-capable) HSR callback, where POSIX kill() with pid<0 would target
     * a whole process group. */
    /* Revalidate the sampled (retired, txnid) pair before the callback in the
     * `mvcc_snapshot_oldest_rw()` shape: the acquire retired re-read first,
     * then the acquire txnid re-read, so a torn/interleaved or stale pair is
     * rejected here (the loop re-selects) instead of leaking an unvalidated
     * retained-pages estimate into the callback's `space`; the lemma
     * `@anchor:reader-slot-double-read-validation-fence`
     * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule. */
    if (atomic_load64(&stucked->snapshot_pages_retired, mo_AcquireRelease) != stucked_retired ||
        safe64_read(&stucked->txnid) != straggler || safe64_read(&stucked->tid) != stucked_tid || (intptr_t)pid <= 0)
      continue;

    if (optional_obstacle) {
      optional_obstacle->pid = pid;
      optional_obstacle->tid = (mdbx_tid_t)stucked_tid;
      optional_obstacle->thread = thread;
      optional_obstacle->txnid = straggler;
    }

    if (!callback)
      break;

    const meta_ptr_t recent = meta_recent(env, &env->txn->wr.troika);
    const txnid_t lag = (recent.txnid - straggler) / xMDBX_TXNID_STEP;
    const uint64_t recent_retired = unaligned_peek_u64(4, recent.ptr_c->pages_retired);
    const size_t space =
        (recent_retired > stucked_retired) ? pgno2bytes(env, (pgno_t)(recent_retired - stucked_retired)) : 0;
    int rc = callback(env, env->txn, pid, (mdbx_tid_t)stucked_tid, thread, straggler,
                      (lag < UINT_MAX) ? (unsigned)lag : UINT_MAX, space, retry);
    if (rc < 0) {
      /* hsr returned error and/or agree MDBX_MAP_FULL error */
      break;
    }

    if (rc > 0) {
      /* the slot's index in the reader table, for the journal's rows below */
      const unsigned stucked_slot = (unsigned)(stucked - lck->rdt);
      if (rc == 1) {
        /* hsr reported transaction (will be) aborted asynchronous */
        const uint64_t hsr_begin = TST_RDT_JOURNAL_BEGIN();
        if (safe64_reset_compare(&stucked->txnid, straggler))
          TST_RDT_JOURNAL("mvcc_cleanup_dead:hsr-abort", stucked_slot, straggler, hsr_begin);
      } else {
        /* hsr reported reader process was killed and slot should be cleared */
        const uint64_t hsr_begin = TST_RDT_JOURNAL_BEGIN();
        safe64_reset(&stucked->txnid, true);
        atomic_store64(&stucked->tid, MDBX_TID_TXN_OUSTED, mo_Relaxed);
        atomic_store32(&stucked->pid, 0, mo_AcquireRelease);
        TST_RDT_JOURNAL("mvcc_cleanup_dead:hsr-dead", stucked_slot, straggler, hsr_begin);
      }
    } else if (!notify_eof_of_loop) {
#if MDBX_ENABLE_PROFGC
      env->lck->pgops.gc_prof.kicks += 1;
#endif /* MDBX_ENABLE_PROFGC */
      notify_eof_of_loop = true;
    }

  } while (++retry < INT_MAX);

  if (notify_eof_of_loop) {
    /* notify end of hsr-loop */
    const txnid_t turn = orsi.oldest_txnid - straggler;
    if (turn)
      NOTICE("hsr-kick: done turn %" PRIaTXN " -> %" PRIaTXN " +%" PRIaTXN, straggler, orsi.oldest_txnid, turn);
    callback(env, env->txn, 0, 0, (mdbx_thread_t)0, straggler, (turn < UINT_MAX) ? (unsigned)turn : UINT_MAX, 0,
             -retry);
  }
  return orsi.oldest_txnid > straggler;
}
