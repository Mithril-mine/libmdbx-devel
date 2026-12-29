/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

/*------------------------------------------------------------------------------
 * Readers API */

/* The whole wipe-guard instrument - the verifier, the renderer and the
 * scan-side calls below - is compiled in at MDBX_CHECKING >= 1 alone (the
 * house `#if MDBX_CHECKING > 0` cut, as in src/dpl.c, src/cursor.h and the
 * other level-1 debug blocks): the owner's review demands no trace of such
 * debug checks in the executable below that level. The level follows the
 * CHECK0()/eASSERT0() family (CHECKS0_ENABLED(), src/logging_and_debug.h),
 * which compiles in exactly there - the scan-side cost, one relaxed load and
 * compare per row of the already __cold mdbx_reader_list(), is of the same
 * "lite-costs" class, so the runtime-controlled higher levels
 * (MDBX_CHECKING > 1) are not due; the heavy diagnostics - the resample, the
 * table rendering, the 2 KiB buffers - sit on the terminal panic path only.
 * At lower levels the calls cut out with no trace, the eASSERT0(txnid > 0)
 * of the same level included. The guard itself (lck_t::wipe_guard, its
 * mint/adopt in src/lck.c, the layout pin of src/layout-lck.h) is
 * unconditional at every level: the region's semantics do not depend on the
 * checking level, only the scan-side verification does. */
#if MDBX_CHECKING > 0

/* Renders the reader-table's slots for the wipe-guard panic report (relaxed
 * loads, the panic is terminal): "[i]{pid, tid, txnid, used, retired}" per
 * slot, at most wipe_guard_slots_dump_max entries. The reloaded values are
 * taken at the panic instant, AFTER the scan's validated pair - a slot whose
 * fields differ between the two instants changed under the scan, which alone
 * discriminates a racing writer from a persisted shape. */
#define wipe_guard_slots_dump_max 16
__cold static void wipe_guard_render_slots(const lck_t *lck, size_t n, char *const buf, const size_t size) {
  if (n > wipe_guard_slots_dump_max)
    n = wipe_guard_slots_dump_max;
  size_t pos = 0;
  for (size_t i = 0; i < n; ++i) {
    const reader_slot_t *const slot = lck->rdt + i;
    const int written = snprintf(
        buf + pos, size - pos,
        "%s[%zu]{pid %zu, tid 0x%016" PRIx64 ", txnid 0x%016" PRIx64 ", used %" PRIu64 ", retired %" PRIu64 "}",
        i ? ", " : "", i, (size_t)atomic_load_pid(&slot->pid, mo_Relaxed), atomic_load64(&slot->tid, mo_Relaxed),
        atomic_load64(&slot->txnid, mo_Relaxed), (uint64_t)atomic_load32(&slot->snapshot_pages_used, mo_Relaxed),
        atomic_load64(&slot->snapshot_pages_retired, mo_Relaxed));
    if (written < 0 || (size_t)written >= size - pos)
      break /* buffer exhausted, the head of the table is enough */;
    pos += (size_t)written;
  }
}

/* Verifies the lock region's wipe-guard against this environment's copy
 * (lck_t::wipe_guard and MDBX_env::lck_wipe_guard, the lemma
 * `@anchor:lck-region-wipe-guard` of docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md).
 * A reader-table scan holds no lock, so a second initialization of the region
 * while it is in flight - the manufactured state of the CI parallel-copies
 * storm, issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117 - was
 * undetectable before the guard: the mid-wipe slot shapes pass every existing
 * check (the liveness probes see a live pid, the double-read validation sees a
 * stable state). A mismatch here proves that second initialization under a
 * live scan and panics with both values.
 *
 * The panic is self-diagnosing (the diagnostic extension of issue #1117, whose
 * cause is not localized yet): beside both guard values the message carries
 * the environment's path, the scanning process's own pid, the lock file's
 * fileid (MDBX_env::lck_fileid, the system-level identity of the lck-file, the
 * same key the classic-sibling refusals match), the region's rdt_length, the
 * whole table's snapshot (see wipe_guard_render_slots()) and,
 * when the scan has a current row (slot_index >= 0), that slot's raw shape -
 * pid, tid, the pre-mapping txnid, the snapshot pages used/retired - the
 * scan's validated pair, to be compared with the table snapshot reloaded at
 * the panic instant. A negative slot_index renders the pre-loop and exit
 * re-checks, which have no current row. The `wipe-guard:` mark selects these
 * reports in the CI logs. */
static __cold void wipe_guard_verify(const MDBX_env *env, const lck_t *lck, const intptr_t slot_index) {
  const uint64_t region = atomic_load64(&lck->wipe_guard, mo_Relaxed);
  if (likely(region == env->lck_wipe_guard))
    return;

  mdbx_pid_t slot_pid = 0;
  uint64_t slot_tid = 0, slot_txnid = 0, slot_used = 0, slot_retired = 0;
  if (slot_index >= 0) {
    const reader_slot_t *const slot = lck->rdt + slot_index;
    slot_pid = atomic_load_pid(&slot->pid, mo_Relaxed);
    slot_txnid = atomic_load64(&slot->txnid, mo_Relaxed);
    slot_tid = atomic_load64(&slot->tid, mo_Relaxed);
    slot_used = atomic_load32(&slot->snapshot_pages_used, mo_Relaxed);
    slot_retired = atomic_load64(&slot->snapshot_pages_retired, mo_Relaxed);
  }
  char table[2048];
  wipe_guard_render_slots(lck, atomic_load32(&lck->rdt_length, mo_Relaxed), table, sizeof(table));

  /* `MDBX_PRIsPATH` is the bare conversion ("s" on POSIX, "ls" on Windows) without
   * the leading `%` - the `%` is written by the caller, as at every logging-path
   * site; a missing one leaves the path's argument without a directive and shifts
   * every following one (the -Wformat-extra-args failure of the first dispatch). */
  panic_fmt(env,
            "wipe-guard: env `%" MDBX_PRIsPATH "', self-pid %zu, lck-fileid 0x%016" PRIx64 "/0x%016" PRIx64
            ", rdt_length %zu, guard region 0x%016" PRIx64 ", guard env-copy 0x%016" PRIx64
            ", slot [%li] {pid %zu, tid 0x%016" PRIx64 ", txnid_raw 0x%016" PRIx64 ", used %" PRIu64
            ", retired %" PRIu64 "}, table: %s - the lock region was initialized again under a live"
            " reader-table scan (docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md, lemma "
            "`lck-region-wipe-guard`; issue #1117)",
            env->pathname.specified, (size_t)osal_getpid(), env->lck_fileid.a, env->lck_fileid.b,
            (size_t)atomic_load32(&lck->rdt_length, mo_Relaxed), region, env->lck_wipe_guard, (long)slot_index,
            (size_t)slot_pid, slot_tid, slot_txnid, slot_used, slot_retired, table);
}

#endif /* MDBX_CHECKING > 0 */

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
#if MDBX_CHECKING > 0
    wipe_guard_verify(env, lck, -1);
#endif /* MDBX_CHECKING > 0 */
    const size_t snap_nreaders = rdt_count(env, lck);
    for (size_t i = 0; i < snap_nreaders; i++) {
      const reader_slot_t *slot = lck->rdt + i;
    retry_reader:;
      const mdbx_pid_t pid = atomic_load_pid(&slot->pid, mo_AcquireRelease);
      if (!pid)
        continue;
      jitter4testing(true);
      txnid_t txnid = safe64_read(&slot->txnid);
      const uint64_t tid = atomic_load64(&slot->tid, mo_AcquireRelease);
      const pgno_t pages_used = atomic_load32(&slot->snapshot_pages_used, mo_Relaxed);
      const uint64_t reader_pages_retired = atomic_load64(&slot->snapshot_pages_retired, mo_Relaxed);
      jitter4testing(true);
      /* The acquire re-reads of the data fields precede the final acquire re-read of the
       * txnid - the `mvcc_snapshot_oldest_rw()` shape: an acquire read of the fresh data
       * synchronizes with the publication's release-stores of the data fields (C11
       * 5.1.2.4p11), so the publication's marker happens-before the final txnid re-read
       * (5.1.2.4p22) and a stale-but-valid txnid cannot pair with fresh data - the equality
       * checks then force the re-read of the slot instead of passing a torn pair to the
       * user's callback; the lemma `@anchor:reader-slot-double-read-validation-fence`
       * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule. */
      if (unlikely(pid != atomic_load_pid(&slot->pid, mo_AcquireRelease)))
        goto retry_reader;
      jitter4testing(true);
      /* right here, between the pid and the tid: see rdt_thread_read() */
      const mdbx_thread_t thread = rdt_thread_read(env, slot);
      jitter4testing(true);
      if (unlikely(tid != atomic_load64(&slot->tid, mo_AcquireRelease) ||
                   pages_used != atomic_load32(&slot->snapshot_pages_used, mo_AcquireRelease) ||
                   reader_pages_retired != atomic_load64(&slot->snapshot_pages_retired, mo_AcquireRelease) ||
                   txnid != safe64_read(&slot->txnid)))
        goto retry_reader;

      /* The guard is re-checked on every listed row: a second initialization
       * under this scan changes the region's value while the row's bytes may
       * pass the stability validation above. */
#if MDBX_CHECKING > 0
      wipe_guard_verify(env, lck, (intptr_t)i);
#endif /* MDBX_CHECKING > 0 */
       /* A raw zero txnid of a slot with a published pid: the engine's own
        * write-set never stores a raw zero into txnid - the safe64 family
        * stores the UINT64_MAX marker or a real txnid, and MIN_TXNID > 0 -
        * while the region's wipe (a second initialization) zeroes the guard's
        * bytes before the rdt array, so a mid-wipe shape mismatches the canary
        * re-checked above. The CI fire of issue
        * https://github.com/Mithril-mine/libmdbx-devel/issues/1117 (the
        * avoid-msync cell) printed such a row with the matching canaries and a
        * NOSTICKYTHREADS shape (pid == self, tid == 0, used/retired non-zero),
        * so the mid-wipe explanation is refuted for that class and the cause is
        * not localized yet: the panic stays as the instrument and carries the
        * table snapshot for the next fire. Compiled in at MDBX_CHECKING >= 1
        * together with the whole wipe-guard instrument (see the gate comment
        * above wipe_guard_verify()) - the same level the eASSERT below stands
        * at, since CHECK0()/eASSERT0() compile in exactly there; below it the
        * branch cuts out with no trace and the eASSERT with it. The check does
        * not depend on the tid byte's fate and holds for the
        * MDBX_NOSTICKYTHREADS mode too, whose slots legitimately carry tid == 0
        * with a published pid. */
#if MDBX_CHECKING > 0
      if (unlikely(txnid == 0)) {
        /* The panic is self-diagnosing (the diagnostic extension of issue
         * #1117, whose cause is not localized yet): the guard's both values
         * are re-read at the panic instant - the per-row re-check above
         * validated the pre-fire instant and the region may have changed
         * since - while the row's raw shape is the scan's validated pair, to
         * be compared with the table snapshot reloaded at the panic instant
         * (a difference proves a writer under the scan). The `wipe-guard:`
         * mark selects these reports in the CI logs; the `%` of
         * `MDBX_PRIsPATH` is written by the caller (wipe_guard_verify() above
         * carries the why). */
        char table[2048];
        wipe_guard_render_slots(lck, atomic_load32(&lck->rdt_length, mo_Relaxed), table, sizeof(table));
        /* The fired word's resample: the scan's validated pair may sit inside a
         * jitter-widened bind-to-seize window, whose expected word is the
         * UINT64_MAX marker (bind's safe64_reset) until the owner's seize
         * publishes a real txnid - so a protocol writer closing the window
         * shows up as the word leaving zero (a marker or a real txnid), a
         * concurrent release as the pid dropping to zero; a zero persisted
         * across the yields is no protocol shape at all. */
        char resample[320];
        unsigned pos = 0;
        for (unsigned sample = 0; sample < 8; ++sample) {
          atomic_yield();
          const int written =
              snprintf(resample + pos, sizeof(resample) - pos, "%s0x%016" PRIx64 "/pid %u", sample ? "/" : "",
                       atomic_load64(&slot->txnid, mo_Relaxed), atomic_load_pid(&slot->pid, mo_Relaxed));
          if (written < 0 || (unsigned)written >= sizeof(resample) - pos)
            break;
          pos += (unsigned)written;
        }
        panic_fmt(env,
                  "wipe-guard: env `%" MDBX_PRIsPATH "', self-pid %zu, lck-fileid 0x%016" PRIx64 "/0x%016" PRIx64
                  ", rdt_length %zu, guard region 0x%016" PRIx64 ", guard env-copy 0x%016" PRIx64
                  ", slot [%zu] {pid %zu, tid 0x%016" PRIx64 ", txnid_raw 0x%016" PRIx64 ", used %" PRIu64
                  ", retired %" PRIu64 "}, resample: %s, table: %s"
                  " - raw zero txnid of a published-pid slot "
                  "(docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md, lemma"
                  " `lck-region-wipe-guard`; issue #1117)",
                  env->pathname.specified, (size_t)osal_getpid(), env->lck_fileid.a, env->lck_fileid.b,
                  (size_t)atomic_load32(&lck->rdt_length, mo_Relaxed), atomic_load64(&lck->wipe_guard, mo_Relaxed),
                  env->lck_wipe_guard, i, (size_t)pid, tid, txnid, (uint64_t)pages_used, reader_pages_retired, resample,
                  table);
      }
#endif /* MDBX_CHECKING > 0 */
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
         * `@anchor:zero-used-never-held-with-valid-txnid` in
         * docs/engineering/libmdbx-invariants/lemma-zero-used-never-held-with-valid-txnid.md): a coherent-reading row
         * with the zeroed used is the recycle composite - a cross-instant pairing of the fields of different instants,
         * which no slot ever held as its state. The listing must not carry such rows. */
        /*> dist-cutoff-begin */
        /* The probe registry counts them for the diagnostics
         * (see mdbx_tst_reader_list_zeroed_rows()). */
        /*< dist-cutoff-end */
        MPROBE_WATCH(reader_list_zeroed_row, (unsigned)txnid);
        continue;
      }
      rc = func(ctx, ++serial, (unsigned)i, pid, (mdbx_tid_t)tid, thread, txnid, lag, bytes_used, bytes_retained);
      if (unlikely(rc != MDBX_SUCCESS))
        break;
    }
    /* The exit re-check completes the per-call coverage: a wipe wholly nested
     * between the pre-loop check and this one is detected even when it left no
     * shape for the loop's rows (it ended before the scan saw its window), and
     * the paths that ran no rows - an empty table, a callback-stopped loop -
     * are covered too. */
#if MDBX_CHECKING > 0
    wipe_guard_verify(env, lck, -1);
#endif /* MDBX_CHECKING > 0 */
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
  if (dont_wait && unlikely(env_wrlocked_by_me(env)))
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
  if (unlikely(!env_wrlocked_by_me(env)))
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
