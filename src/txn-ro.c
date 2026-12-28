/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

static inline mdbx_pid_t ro_slot_pid(const reader_slot_t *slot) { return slot->pid.weak; }

static inline uint64_t ro_slot_tid(const reader_slot_t *slot) { return slot->tid.weak; }

MDBX_MAYBE_UNUSED static inline bool is_ro_txn(MDBX_txn *txn) {
  return (txn->flags & (txn_ro_flat | MDBX_TXN_DIRTY | MDBX_TXN_SPILLS | MDBX_TXN_HAS_CHILD)) == txn_ro_flat &&
         !txn->parent;
}

static __noinline int ro_slot_mismatch_pid(MDBX_txn *txn, const mdbx_pid_t snap_slot_pid) {
  mdbx_pid_t current_pid = osal_getpid();
  if (current_pid == txn->env->registered_livepid)
    ERROR("readonly-transaction %p mvcc %" PRIu64 " was unexpectedly ousted (expectd pid %zu, seen %zu)",
          __Wpedantic_format_voidptr(txn), txn->txnid, (size_t)current_pid, (size_t)snap_slot_pid);
  else
    NOTICE("ignore pid mismatch of transaction %p mvcc %" PRIu64 "reader-slot after fork",
           __Wpedantic_format_voidptr(txn), txn->txnid);

  return (current_pid != snap_slot_pid) ? MDBX_BAD_RSLOT : MDBX_SUCCESS;
}

static inline int ro_slot_checkpid(MDBX_txn *txn) {
  const mdbx_pid_t snap_slot_pid = ro_slot_pid(txn->ro.slot);
  if (likely(snap_slot_pid == txn->env->registered_livepid)) {
    tASSERT0(txn, snap_slot_pid == osal_getpid());
    if ((txn->flags & MDBX_TXN_FINISHED) == 0)
      tASSERT0(txn, ro_slot_tid(txn->ro.slot) == ((txn->env->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self()) ||
                        (ro_slot_tid(txn->ro.slot) >= MDBX_TID_TXN_OUSTED &&
                         (txn->flags & (MDBX_TXN_PARKED | MDBX_TXN_OUSTED))));
    return MDBX_SUCCESS;
  }
  return ro_slot_mismatch_pid(txn, snap_slot_pid);
}

static int ro_slot_alloc(MDBX_txn *txn) {
  tASSERT0(txn, is_ro_txn(txn) && !txn->ro.slot);
  MDBX_env *const env = txn->env;
  if (unlikely(!env->lck_mmap.lck))
    return MDBX_SUCCESS;

  if (env->flags & ENV_TXKEY) {
    eASSERT0(env, !(env->flags & MDBX_NOSTICKYTHREADS));
    reader_slot_t *slot = thread_rthc_get(env->me_txkey);
    if (likely(slot)) {
      const mdbx_pid_t snap_slot_pid = ro_slot_pid(slot);
      tASSERT1(txn, env->registered_livepid == osal_getpid());
      if (likely(snap_slot_pid == env->registered_livepid && !safe64_is_valid_ptr(&slot->txnid))) {
        tASSERT1(txn, ro_slot_tid(slot) == ((env->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self()));
        txn->ro.slot = slot;
        return MDBX_SUCCESS;
      }
      if (unlikely(snap_slot_pid) || !(globals.runtime_flags & MDBX_DBG_LEGACY_MULTIOPEN))
        return MDBX_BAD_RSLOT;
      thread_rthc_set(env->me_txkey, nullptr);
    }
  } else {
    eASSERT0(env, (env->flags & MDBX_NOSTICKYTHREADS));
  }

  bsr_t brs = mvcc_bind_slot(env);
  if (likely(brs.err == MDBX_SUCCESS)) {
    tASSERT1(txn, ro_slot_pid(brs.slot) == osal_getpid());
    tASSERT1(txn, ro_slot_tid(brs.slot) == ((env->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self()));
  }

  txn->ro.slot = brs.slot;
  return brs.err;
}

static void ro_slot_release(MDBX_txn *txn) {
  tASSERT0(txn, is_ro_txn(txn) && txn->ro.slot);
  reader_slot_t *slot = txn->ro.slot;
  MDBX_env *const env = txn->env;
  eASSERT0(env, ro_slot_pid(slot) == osal_getpid());
  /* the slot's marker premise is our own ro_slot_clean()'s reset (txn_ro_reset
   * runs before this release, and the slot is not handed away while the pid is
   * held) - the opaque checking read, `@anchor:safe64-checking-read-opaque` */
  eASSERT0(env, safe64_checking_load(&slot->txnid) >= SAFE64_INVALID_THRESHOLD);
  /* the cached pid is enough unless a child process inherits the reader table after fork();
   * in a child env->pid is zero (see rthc_afterfork), which must not match a free slot */
  const mdbx_pid_t own_pid = MDBX_ENV_CHECKPID ? osal_getpid() : env->pid;
  if (likely(own_pid != 0) && ro_slot_pid(slot) == own_pid) {
    /* the journal's release event: the txnid column is the departing word the
     * reset erases (the departing reader's own txnid here) */
    const uint64_t release_begin = TST_RDT_JOURNAL_BEGIN();
    const uint64_t release_prior = release_begin ? safe64_read(&slot->txnid) : 0;
    safe64_reset(&slot->txnid, false);
    if ((env->flags & ENV_TXKEY) == 0)
      /* release-leg: the pid=0 must not become visible before the marker above, otherwise
       * the slot is taken for free and reused before the txnid reset completes */
      atomic_store32(&slot->pid, 0, mo_AcquireRelease);
    TST_RDT_JOURNAL("ro_slot_release:release", slot - env->lck->rdt, release_prior, release_begin);
  }
  txn->ro.slot = nullptr;
}

static inline int ro_slot_get(MDBX_txn *txn) {
  reader_slot_t *slot = txn->ro.slot;
  STATIC_ASSERT(sizeof(uintptr_t) <= sizeof(slot->tid));
  if (likely(slot))
    return ro_slot_checkpid(txn);
  return ro_slot_alloc(txn);
}

static int ro_slot_clean(MDBX_txn *txn) {
  reader_slot_t *const slot = txn->ro.slot;
  if (unlikely(!slot)) {
    txn->flags &= ~MDBX_TXN_PARKED /* without-lck mode, as below for a parked reader with a slot */;
    return MDBX_SUCCESS;
  }

  MDBX_env *const env = txn->env;
  if (unlikely(!env->lck)) {
    txn->ro.slot = nullptr;
    return MDBX_SUCCESS;
  }

  int rc = ro_slot_checkpid(txn);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  if (likely((txn->flags & MDBX_TXN_FINISHED) == 0)) {
    if (likely((txn->flags & MDBX_TXN_PARKED) == 0)) {
      ENSURE_OBJ(env, txn->txnid >= /* paranoia is appropriate here */ env->lck->cached_oldest_txnid.weak);
      /* a concurrent hsr-kick resets the slot asynchronously - the atomic read rules out a torn assert */
      const txnid_t snap_slot_txnid = atomic_load64(&slot->txnid, mo_Relaxed);
      eASSERT0(env, txn->txnid == snap_slot_txnid && snap_slot_txnid >= env->lck->cached_oldest_txnid.weak);
    } else {
      txn->flags -= MDBX_TXN_PARKED;
      if (safe64_read(&slot->tid) == MDBX_TID_TXN_OUSTED)
        txn->flags |= MDBX_TXN_OUSTED;
      do {
        const uint64_t parked_begin = TST_RDT_JOURNAL_BEGIN();
        const uint64_t parked_prior = parked_begin ? safe64_read(&slot->txnid) : 0;
        safe64_reset(&slot->txnid, false);
        atomic_store64(&slot->tid, txn->owner, mo_AcquireRelease);
        TST_RDT_JOURNAL("ro_slot_clean:parked-reset", slot - env->lck->rdt, parked_prior, parked_begin);
        atomic_yield();
      } while (unlikely(safe64_read(&slot->txnid) < SAFE64_INVALID_THRESHOLD || safe64_read(&slot->tid) != txn->owner));
    }
    dxb_sanitize_tail(env, nullptr);
    /* marker-first unpublish, as in the txn_ro_clone()'s rollback: the UINT64_MAX marker goes
     * first and the zeros are release-stores, so a reader that acquires the fresh zeros cannot
     * anchor the still-valid txnid; on TSO the zeros cannot become visible before the marker for
     * the engine's validating consumers. The lemma
     * `@anchor:reader-slot-double-read-validation-fence`
     * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule */
    /* the journal's unpublish event: the txnid column is the departing live
     * word - the ending reader's own txnid in the regular path */
    const uint64_t unpublish_begin = TST_RDT_JOURNAL_BEGIN();
    const uint64_t unpublish_prior = unpublish_begin ? safe64_read(&slot->txnid) : 0;
    safe64_reset(&slot->txnid, true);
    atomic_store32(&slot->snapshot_pages_used, 0, mo_AcquireRelease);
    atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
    TST_RDT_JOURNAL("ro_slot_clean:unpublish", slot - env->lck->rdt, unpublish_prior, unpublish_begin);
  } else {
    /* the slot's marker premise: our own unpublish reset above (this thread, sequenced)
     * or the bind's reset - the opaque checking read, `@anchor:safe64-checking-read-opaque`.
     * Assert-level (eASSERT0), not the pre-translation always-on ENSURE_OBJ: the instrument
     * is an out-of-line call and must not be evaluated at the quietest levels, where the
     * always-on form computed a cheap inline load */
    eASSERT0(env, safe64_checking_load(&slot->txnid) >= /* paranoia is appropriate here */ SAFE64_INVALID_THRESHOLD);
  }
  return MDBX_SUCCESS;
}

static int ro_seize(MDBX_txn *txn) {
  /* Seek & fetch the last meta */
  troika_t troika = meta_tap(txn->env);
  uint64_t timestamp = 0;
  size_t loop = 0;
  txn->flags &= ~MDBX_TXN_FINISHED;
  do {
    MDBX_env *const env = txn->env;
    const meta_ptr_t head = likely(env->stuck_meta < 0) ? /* regular */ meta_recent(env, &troika)
                                                        : /* recovery mode */ meta_ptr(env, env->stuck_meta);
    /* @anchor: ro-seize-torn-head-retap */
    if (unlikely(head.txnid < MIN_TXNID)) {
      /* meta_snap() represents a meta-page caught torn (txnid_a != txnid_b) mid-update by the
       * zero txnid, and either selection leg may deliver such a page as the head; the on-page
       * identity re-check below is blind to it (zero equals zero), whereas a published reader
       * slot must carry the txnid of a real snapshot (>= MIN_TXNID) - the lemma
       * `@anchor:reader-slot-txnid-minimum` (docs/engineering/libmdbx-invariants/lemma-reader-slot-txnid-minimum.md).
       * The slot is intentionally untouched here - it carries the marker or a stale-but-valid snapshot, and the next
       * iteration (or the bailout cleanup) resets it */
      troika = meta_tap(env);
      timestamp = 0;
      continue;
    }
    reader_slot_t *const slot = txn->ro.slot;
    if (likely(slot != nullptr)) {
      /* the journal's publish event spans the whole marker→data→publish
       * protocol: from the UINT64_MAX marker of the reset to the release
       * publish of the fresh txnid word */
      const uint64_t publish_begin = TST_RDT_JOURNAL_BEGIN();
      safe64_reset(&slot->txnid, true);
      /* The meta-page data fields are sampled by acquire-loads (meta.h), so each is an anchor
       * for the identity re-check below: it cannot be satisfied before both samples complete,
       * on weakly-ordered CPUs too - the acquire-load form of the former explicit fence, per
       * the lemma `@anchor:explicit-fence-last-resort`
       * (docs/engineering/libmdbx-invariants/lemma-explicit-fence-last-resort.md) */
      const pgno_t snap_pages_used = meta_first_unallocated(head.ptr_v);
      const uint64_t snap_pages_retired = meta_pages_retired(head.ptr_v);
      if (unlikely(meta_txnid(head.ptr_v) != head.txnid)) {
        /* the head meta-page changed (recycled or being rewritten) since the troika was taken,
         * so the values read above may not belong to head.txnid */
        troika = meta_tap(env);
        timestamp = 0;
        continue;
      }
      /* the release-stores of the data fields carry the marker→data edge themselves: an
       * acquire read of the fresh data synchronizes with the release-store (C11 5.1.2.4p11),
       * so the marker of safe64_reset() above precedes the reader's re-reads and the stale
       * txnid is ruled out (5.1.2.4p22) - an explicit fence here would be a pure loss; the
       * lemma `@anchor:reader-slot-double-read-validation-fence`
       * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) states the rule */
      atomic_store32(&slot->snapshot_pages_used, snap_pages_used, mo_AcquireRelease);
      atomic_store64(&slot->snapshot_pages_retired, snap_pages_retired, mo_AcquireRelease);
      safe64_write(&slot->txnid, head.txnid);
      TST_RDT_JOURNAL("ro_seize:publish", slot - env->lck->rdt, head.txnid, publish_begin);
      eASSERT1(env, ro_slot_pid(slot) == osal_getpid());
      eASSERT1(env, ro_slot_tid(slot) == ((env->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self()));
      /* The kick of the just-published head is admissible here: a concurrent resetter (the
       * oldest-scan kick of a slot's txnid below its own view of cached_oldest_txnid, the parked
       * ouster, an hsr leg) leaves the marker, and its justification - the comparison against the
       * kicker's own snapshot of cached_oldest_txnid - is observable only in the kicker's view of
       * that word. The reader ties to the kicker's decision at most through the acquire re-read
       * of the marker pairing with the kick CAS's release half: the relaxed load below that
       * observed the marker establishes no happens-before, and the read of cached_oldest_txnid
       * itself is a plain unordered one - so re-deriving the justification is sound only where
       * the toolchain provides that pairing, and on weakly-ordered CPUs the former
       * `head.txnid < cached_oldest_txnid.weak` conjunct misfired on legitimate kicks (issue
       * https://github.com/Mithril-mine/libmdbx-devel/issues/1175, the
       * win-cxx-v143-win2022-arm64-debug-std17 cell). The admission stays whole-word: the safe64
       * family leaves the word either a real txnid or the marker - the lemma
       * `@anchor:reader-slot-txnid-writer-set`
       * (docs/engineering/libmdbx-invariants/lemma-reader-slot-txnid-writer-set.md) - so a foreign
       * real txnid or a raw zero (the lock-region wipe's trace) is still detected. The stale head
       * this kick may target is handled by the loop itself: the snapshot-oldest re-check below
       * retries it, and the closing slot-txnid re-check rejects the kicked state. */
      /* @anchor: ro-seize-publish-kick-admission */
      eASSERT0(env, atomic_load64(&slot->txnid, mo_Relaxed) == head.txnid || !safe64_is_valid_ptr(&slot->txnid));
      atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
    } else {
      /* exclusive mode without lck */
      eASSERT0(env, !env->lck_mmap.lck && env->lck == lckless_stub(env));
    }
    jitter4testing(true);

    if (unlikely(meta_should_retry(env, &troika))) {
      timestamp = 0;
      continue;
    }

    /* Snap the state from current meta-head */
    int err = coherency_fetch_head(txn, head, &timestamp);
    jitter4testing(false);
    if (unlikely(err != MDBX_SUCCESS)) {
      if (err != MDBX_RESULT_TRUE)
        return err;
      continue;
    }

    const uint64_t snap_oldest = atomic_load64(&env->lck->cached_oldest_txnid, mo_AcquireRelease);
    if (unlikely(txn->txnid < snap_oldest)) {
      if (env->stuck_meta >= 0) {
        ERROR("target meta-page %i is referenced to an obsolete MVCC-snapshot "
              "%" PRIaTXN " < cached-oldest %" PRIaTXN,
              env->stuck_meta, txn->txnid, snap_oldest);
        return MDBX_MVCC_RETARDED;
      }
      continue;
    }

    if (!slot || likely(txn->txnid == atomic_load64(&slot->txnid, mo_Relaxed)))
      return MDBX_SUCCESS;

  } while (likely(++loop < 42));

  ERROR("bailout waiting for valid snapshot (%s)", "meta-pages are too volatile");
  return MDBX_PROBLEM;
}

static int ro_start_continue(MDBX_txn *txn) {
  MDBX_env *const env = txn->env;
  reader_slot_t *slot = txn->ro.slot;

  txn->owner =
      likely(slot) ? (uintptr_t)ro_slot_tid(slot) : ((env->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self());

  if ((env->flags & MDBX_NOSTICKYTHREADS) == 0 && env->txn && unlikely(env->basal_txn->owner == txn->owner) &&
      (globals.runtime_flags & MDBX_DBG_LEGACY_OVERLAP) == 0)
    return MDBX_TXN_OVERLAPPING;

  int err = ro_seize(txn);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  err = txn_setup_primal(txn);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  return MDBX_SUCCESS;
}

int txn_ro_start(MDBX_txn *txn, bool prepare_only) {
  MDBX_env *const env = txn->env;
  txn->flags = txn_ro_flat | MDBX_TXN_FINISHED | (env->flags & (MDBX_WRITEMAP | MDBX_NOSTICKYTHREADS));
  int err = ro_slot_get(txn);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  if (prepare_only) {
    eASSERT0(env, txn->txnid == 0);
    eASSERT0(env, txn->owner == 0);
    eASSERT0(env, txn->n_dbi == 0);
    reader_slot_t *slot = txn->ro.slot;
    if (likely(slot)) {
      /* the used field is NOT reset by mvcc_bind_slot(): a recycled slot of a killed process
       * carries the stale non-zero value here (mvcc_cleanup_dead() zeroes only the pid), so
       * asserting zero would be a false shot; the store below zeroes it for the prepared txn */
      /* only the owner writes a valid txnid, the marker repels a kick - no concurrent txnid writer is reachable;
       * the checking read is opaque (the volatile-view read form misfired on the weakly-ordered
       * Windows-ARM64 legs, see safe64_checking_load() and its `@anchor:safe64-checking-read-opaque`) */
      eASSERT0(env, safe64_checking_load(&slot->txnid) >= SAFE64_INVALID_THRESHOLD);
      atomic_store32(&slot->snapshot_pages_used, 0, mo_Relaxed);
    }
    txn->flags = txn_ro_flat | MDBX_TXN_FINISHED;
    return MDBX_SUCCESS;
  }

  err = ro_start_continue(txn);
  if (unlikely(err != MDBX_SUCCESS)) {
    txn->flags |= /* to avoid ENSURE-fail inside ro_slot_clean() */ MDBX_TXN_PARKED;
    txn_ro_reset(txn);
    return err;
  }

  eASSERT0(env, pgno2bytes(env, txn->geo.first_unallocated) <= env->dxb_mmap.current);
  eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);
  txn->ro.base = env->dxb_mmap.base;
#if IS_WINDOWS
  const size_t used_bytes = pgno2bytes(env, txn->geo.first_unallocated);
  if (((used_bytes > env->geo_in_bytes.lower && env->geo_in_bytes.shrink) ||
       (globals.running_under_Wine &&
        /* under Wine acquisition of remap_lock is always required,
         * since Wine don't support section extending,
         * i.e. in both cases unmap+map are required. */
        used_bytes < env->geo_in_bytes.upper && env->geo_in_bytes.grow)) &&
      /* avoid recursive use SRW */ (txn->flags & MDBX_NOSTICKYTHREADS) == 0) {
    imports.srwl_AcquireShared(&env->remap_lock);
    txn->flags |= txn_remap_locked | txn_shrink_allowed | txn_unmap_or_move_allowed;
  }
#endif /* Windows */

  dxb_sanitize_tail(env, txn);
  ENSURE_OBJ(env, txn->txnid >=
                      /* paranoia is appropriate here */ env->lck->cached_oldest_txnid.weak);
  tASSERT0(txn, txn->dbs[FREE_DBI].flags == MDBX_INTEGERKEY);
  tASSERT0(txn, check_table_flags(txn->dbs[MAIN_DBI].flags));
  return MDBX_SUCCESS;
}

int txn_ro_reset(MDBX_txn *txn) {
  DEBUG("%s txn %" PRIaTXN "%c-0x%X %p  on env %p, root page %" PRIaPGNO "/%" PRIaPGNO, "reset", txn->txnid, 'r',
        txn->flags, __Wpedantic_format_voidptr(txn), __Wpedantic_format_voidptr(txn->env), txn->dbs[MAIN_DBI].root,
        txn->dbs[FREE_DBI].root);

  tASSERT0(txn, is_ro_txn(txn));
  if (txn->flags & txn_may_have_cursors)
    txn_done_cursors(txn);

  tASSERT0(txn, (txn->flags & txn_may_have_cursors) == 0);
  txn->n_dbi = 0; /* prevent further DBI activity */

#if IS_WINDOWS
  if (txn->flags & txn_remap_locked) {
    imports.srwl_ReleaseShared(&txn->env->remap_lock);
    txn->flags &= ~(txn_remap_locked | txn_shrink_allowed | txn_unmap_or_move_allowed);
  }
#endif /* Windows */

  int rc = ro_slot_clean(txn);
  txn->flags |= MDBX_TXN_FINISHED;
  txn->owner = 0;
  txn->txnid = INVALID_TXNID;
  return rc;
}

void txn_ro_free(MDBX_txn *txn) {
  tASSERT0(txn, is_ro_txn(txn));
  if (txn->ro.slot) {
    txn_ro_reset(txn);
    ro_slot_release(txn);
  }

  tASSERT0(txn, (txn->flags & txn_may_have_cursors) == 0);
  txn->signature = 0;
  osal_free(txn);
}

int txn_ro_park(MDBX_txn *txn, bool autounpark) {
  reader_slot_t *const slot = txn->ro.slot;
  tASSERT0(txn, (txn->flags & (MDBX_TXN_FINISHED | txn_ro_flat | MDBX_TXN_PARKED)) == txn_ro_flat);
  tASSERT0(txn, !slot || ro_slot_tid(slot) < MDBX_TID_TXN_OUSTED);
  if (unlikely((txn->flags & (MDBX_TXN_FINISHED | txn_ro_flat | MDBX_TXN_PARKED)) != txn_ro_flat))
    return MDBX_BAD_TXN;

  if (unlikely(!slot)) {
    /* without-lck mode: there is no reader slot, and parking is impossible
     * in principle. There is nowhere to store and track the transaction's
     * MVCC snapshot in a way visible outside the transaction, and while a
     * write transaction is running (in exclusive mode) no read transaction
     * can hold a different snapshot, so no ousting can occur. */
    return MDBX_EPERM;
  }

  const mdbx_pid_t pid = atomic_load_pid(&slot->pid, mo_Relaxed);
  const uint64_t tid = atomic_load64(&slot->tid, mo_Relaxed);
  const txnid_t txnid = atomic_load64(&slot->txnid, mo_Relaxed);
  if (unlikely(pid != txn->env->pid)) {
    ERROR("unexpected pid %zu%s%zu", (size_t)pid, " != must ", (size_t)txn->env->pid);
    return MDBX_PROBLEM;
  }
  if (unlikely(tid != txn->owner || txnid != txn->txnid)) {
    ERROR("unexpected thread-id 0x%" PRIx64 "%s0x%0zx"
          " and/or txn-id %" PRIaTXN "%s%" PRIaTXN,
          tid, " != must ", txn->owner, txnid, " != must ", txn->txnid);
    return MDBX_BAD_RSLOT;
  }

  if (unlikely((txn->flags & MDBX_TXN_ERROR)))
    return txn_ro_reset(txn);

  atomic_store64(&slot->tid, MDBX_TID_TXN_PARKED, mo_AcquireRelease);
  atomic_store32(&txn->env->lck->rdt_refresh_flag, true, mo_Relaxed);
  txn->flags += autounpark ? MDBX_TXN_PARKED | MDBX_TXN_AUTOUNPARK : MDBX_TXN_PARKED;
  return MDBX_SUCCESS;
}

int txn_ro_unpark(MDBX_txn *txn) {
  if (unlikely((txn->flags & (MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD | txn_ro_flat | MDBX_TXN_PARKED)) !=
               (txn_ro_flat | MDBX_TXN_PARKED)))
    return ((txn->flags & (MDBX_TXN_FINISHED | MDBX_TXN_OUSTED | MDBX_TXN_ERROR | txn_ro_flat)) ==
            (txn_ro_flat | MDBX_TXN_OUSTED))
               ? MDBX_OUSTED
               : MDBX_BAD_TXN;

  if (unlikely(!txn->ro.slot))
    /* without-lck mode: see txn_ro_park() — parking is impossible in
     * principle, so there is nothing to unpark. */
    return MDBX_EPERM;

  for (reader_slot_t *const slot = txn->ro.slot; slot; atomic_yield()) {
    const mdbx_pid_t pid = atomic_load_pid(&slot->pid, mo_Relaxed);
    uint64_t tid = safe64_read(&slot->tid);
    uint64_t txnid = safe64_read(&slot->txnid);
    if (unlikely(pid != txn->env->pid)) {
      ERROR("unexpected pid %zu%s%zu", (size_t)pid, " != expected ", (size_t)txn->env->pid);
      return MDBX_PROBLEM;
    }
    if (unlikely(tid == MDBX_TID_TXN_OUSTED || txnid >= SAFE64_INVALID_THRESHOLD))
      break;
    if (unlikely(tid != MDBX_TID_TXN_PARKED || txnid != txn->txnid)) {
      ERROR("unexpected thread-id 0x%" PRIx64 "%s0x%" PRIx64 " and/or txn-id %" PRIaTXN "%s%" PRIaTXN, tid, " != must ",
            MDBX_TID_TXN_OUSTED, txnid, " != must ", txn->txnid);
      break;
    }
    if (unlikely((txn->flags & MDBX_TXN_ERROR)))
      break;
    if (unlikely(txn->ro.base != txn->env->dxb_mmap.base)) {
      /* the mapping was moved/recreated while parked: the held pointers are
       * stale, the transaction must be ousted */
      break;
    }

#if MDBX_64BIT_CAS
    if (unlikely(!atomic_cas64(&slot->tid, MDBX_TID_TXN_PARKED, txn->owner)))
      continue;
#else
    atomic_store32(&slot->tid.high, (uint32_t)((uint64_t)txn->owner >> 32), mo_Relaxed);
    if (unlikely(!atomic_cas32(&slot->tid.low, (uint32_t)MDBX_TID_TXN_PARKED, (uint32_t)txn->owner))) {
      atomic_store32(&slot->tid.high, (uint32_t)(MDBX_TID_TXN_PARKED >> 32), mo_AcquireRelease);
      continue;
    }
#endif
    txnid = safe64_read(&slot->txnid);
    tid = safe64_read(&slot->tid);
    if (unlikely(txnid != txn->txnid || tid != txn->owner)) {
      ERROR("unexpected thread-id 0x%" PRIx64 "%s0x%zx"
            " and/or txn-id %" PRIaTXN "%s%" PRIaTXN,
            tid, " != must ", txn->owner, txnid, " != must ", txn->txnid);
      break;
    }
    txn->flags &= ~(MDBX_TXN_PARKED | MDBX_TXN_AUTOUNPARK);
    return MDBX_SUCCESS;
  }

  /* @anchor: txn-ro-unpark-ousted-reset */
  const bool broken = (txn->flags & MDBX_TXN_ERROR) != 0;
  int err = txn_ro_reset(txn);
  return (err != MDBX_SUCCESS) ? err : broken ? MDBX_BAD_TXN : MDBX_OUSTED;
}

int txn_ro_clone(const MDBX_txn *const origin, MDBX_txn *const clone) {
  int err = ro_slot_get(clone);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  if (unlikely((origin->flags & MDBX_TXN_FINISHED) || origin->txnid < MIN_TXNID || origin->txnid > MAX_TXNID))
    return MDBX_BAD_TXN;

  clone->flags = (origin->flags & (MDBX_NOSTICKYTHREADS | MDBX_WRITEMAP | MDBX_TXN_AUTOUNPARK | MDBX_TXN_PARKED)) |
                 txn_ro_flat | MDBX_TXN_FINISHED;
  clone->owner = likely(clone->ro.slot) ? (uintptr_t)ro_slot_tid(clone->ro.slot)
                                        : ((clone->flags & MDBX_NOSTICKYTHREADS) ? 0 : osal_thread_self());
  clone->txnid = txn_basis_snapshot(origin);
  clone->front_txnid = clone->txnid;

  MDBX_env *const env = origin->env;
  if (origin->flags & txn_ro_flat) {
    if ((clone->flags & MDBX_NOSTICKYTHREADS) == 0 && env->txn && unlikely(env->basal_txn->owner == clone->owner) &&
        (globals.runtime_flags & MDBX_DBG_LEGACY_OVERLAP) == 0)
      return MDBX_TXN_OVERLAPPING;

    if (likely(clone->ro.slot)) {
      /* Revalidate the source pair by the lemma's shape before publishing anything into the
       * clone's slot: the acquire reads of the source's data fields, then the acquire read of
       * the source's txnid last. A weak-sampled source or a source whose used is zero would
       * publish (clone->txnid, used = 0) - the state the lemma
       * `@anchor:zero-used-never-held-with-valid-txnid`
       * (docs/engineering/libmdbx-invariants/lemma-zero-used-never-held-with-valid-txnid.md) forbids - and the rollback
       * below would only hide it after the fact; refusing here leaves no doomed publication to observe. The
       * parked-clone fence below keeps its duty for the plain non-atomic reads of the origin's geo, canary and the dbi
       * array. */
      eASSERT0(env, origin->ro.slot != nullptr /* a live ro-txn with lck holds a slot */);
      const uint32_t pages_used = atomic_load32(&origin->ro.slot->snapshot_pages_used, mo_AcquireRelease);
      const uint64_t pages_retired = atomic_load64(&origin->ro.slot->snapshot_pages_retired, mo_AcquireRelease);
      const txnid_t source_txnid = safe64_read(&origin->ro.slot->txnid);
      if (unlikely(source_txnid != clone->txnid || pages_used == 0))
        return MDBX_OUSTED /* the source snapshot is gone or doomed: no clone */;
      /* the release-stores of the data fields carry the marker→data edge themselves, see
       * ro_seize() and the lemma `@anchor:reader-slot-double-read-validation-fence`
       * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md); the clone's slot
       * carries the UINT64_MAX marker from its earlier bind/reset, sequenced-before on this thread */
      const uint64_t clone_publish_begin = TST_RDT_JOURNAL_BEGIN();
      atomic_store32(&clone->ro.slot->snapshot_pages_used, pages_used, mo_AcquireRelease);
      atomic_store64(&clone->ro.slot->snapshot_pages_retired, pages_retired, mo_AcquireRelease);
      safe64_write(&clone->ro.slot->txnid, clone->txnid);
      TST_RDT_JOURNAL("txn_ro_clone:publish", clone->ro.slot - env->lck->rdt, clone->txnid, clone_publish_begin);
      if (clone->flags & MDBX_TXN_PARKED) {
        atomic_store64(&clone->ro.slot->tid, MDBX_TID_TXN_PARKED, mo_AcquireRelease);
        atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
      }
    } else {
      /* exclusive mode without lck */
      eASSERT0(env, !env->lck_mmap.lck && env->lck == lckless_stub(env));
    }
    clone->ro.base = env->dxb_mmap.base;

    /* Setup db info */
    clone->geo = origin->geo;
    clone->canary = origin->canary;
    memcpy(clone->dbs, origin->dbs, sizeof(clone->dbs[0]) * CORE_DBS);
    tASSERT0(clone, clone->dbs[FREE_DBI].flags == MDBX_INTEGERKEY);
    tASSERT0(clone, check_table_flags(clone->dbs[MAIN_DBI].flags));
    VALGRIND_MAKE_MEM_UNDEFINED(clone->dbi_state, env->max_dbi);
#if MDBX_ENABLE_DBI_SPARSE
    clone->n_dbi = CORE_DBS;
    VALGRIND_MAKE_MEM_UNDEFINED(clone->dbi_sparse,
                                ceil_powerof2(env->max_dbi, CHAR_BIT * sizeof(clone->dbi_sparse[0])) / CHAR_BIT);
    clone->dbi_sparse[0] = (1u << CORE_DBS) - 1;
#else
    clone->n_dbi = (env->n_dbi < 8) ? env->n_dbi : 8;
    if (clone->n_dbi > CORE_DBS)
      memset(clone->dbi_state + CORE_DBS, 0, clone->n_dbi - CORE_DBS);
#endif /* MDBX_ENABLE_DBI_SPARSE */
    clone->dbi_state[FREE_DBI] = DBI_LINDO | DBI_VALID;
    clone->dbi_state[MAIN_DBI] = DBI_LINDO | DBI_VALID;
    clone->cursors[FREE_DBI] = nullptr;
    clone->cursors[MAIN_DBI] = nullptr;
    clone->dbi_seqs[FREE_DBI] = origin->dbi_seqs[FREE_DBI];
    clone->dbi_seqs[MAIN_DBI] = origin->dbi_seqs[MAIN_DBI];

    err = MDBX_SUCCESS;
    if (clone->flags & MDBX_TXN_PARKED) {
      /* a parked origin may have been ousted meanwhile, then its snapshot may be recycled already.
       * this fence is load-bearing: the reads of origin's geo, canary and the dbi array are plain
       * non-atomic accesses, no acquire anchor is expressible for them; the slot's
       * snapshot_pages_used/retired are fields of atomic types accessed here in the .weak form -
       * for them the anchored shape is expressible (as in mvcc_snapshot_largest()) - and the one
       * fence covers the whole group: all the data reads must complete before the origin's txnid
       * re-check below, on weakly-ordered CPUs too. Without the fence the txnid load could be
       * served before the data reads, so a kicked origin would pass the recheck with its
       * stale-but-valid txnid while the late data reads already took the recycled content.
       * Where the reads are C11 atomics, use the acquire anchor for such ordering instead - an
       * explicit fence is the last resort, see the lemma
       * `@anchor:explicit-fence-last-resort` (docs/engineering/libmdbx-invariants/lemma-explicit-fence-last-resort.md)
       */
      osal_fence_consumer();
      if (likely(origin->ro.slot) && unlikely(safe64_read(&origin->ro.slot->txnid) != clone->txnid))
        err = MDBX_OUSTED;
    } else if (likely(clone->ro.slot) && unlikely(clone->txnid != atomic_load64(&clone->ro.slot->txnid, mo_Relaxed)))
      err = MDBX_OUSTED;
    else if (unlikely(clone->txnid < atomic_load64(&env->lck->cached_oldest_txnid, mo_AcquireRelease)))
      err = MDBX_MVCC_RETARDED;
    if (unlikely(err != MDBX_SUCCESS) && likely(clone->ro.slot)) {
      /* take back what was published above, the clone stays finished;
       * deliberately duplicated by the bailout in mdbx_txn_clone() (defensive:
       * the clone's slot must be left clean regardless of the caller's path) */
      const uint64_t clone_rollback_begin = TST_RDT_JOURNAL_BEGIN();
      if (safe64_reset_compare(&clone->ro.slot->txnid, clone->txnid)) {
        /* the release-stores carry the marker→data edge for the zeroing, as above: a reader
         * that acquires the fresh zeros cannot anchor the stale-but-valid txnid, the lemma
         * `@anchor:reader-slot-double-read-validation-fence`
         * (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) */
        atomic_store32(&clone->ro.slot->snapshot_pages_used, 0, mo_AcquireRelease);
        atomic_store64(&clone->ro.slot->snapshot_pages_retired, 0, mo_AcquireRelease);
        TST_RDT_JOURNAL("txn_ro_clone:rollback", clone->ro.slot - env->lck->rdt, clone->txnid, clone_rollback_begin);
      }
      if (clone->flags & MDBX_TXN_PARKED)
        atomic_store64(&clone->ro.slot->tid, clone->owner, mo_AcquireRelease);
      clone->flags &= ~(MDBX_TXN_PARKED | MDBX_TXN_AUTOUNPARK);
    }
    return err;
  }

  return ro_seize(clone);
}
