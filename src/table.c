/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

__hot txnid_t tbl_root_txnid(const MDBX_txn *txn, const size_t dbi) {
  if ((txn->flags & txn_ro_flat) == 0) {
    const MDBX_txn *scan = txn;
    do
      if ((scan->flags & MDBX_TXN_DIRTY) && (dbi == MAIN_DBI || (scan->dbi_state[dbi] & DBI_DIRTY))) {
        /* После коммита вложенных тразакций может быть mod_txnid > front */
        return scan->front_txnid;
      }
    while (unlikely((scan = scan->parent) != nullptr));
  }
  return /* tree->mod_txnid maybe zero in a legacy DB */ txn->dbs[dbi].mod_txnid ? txn->dbs[dbi].mod_txnid : txn->txnid;
}

int tbl_setup(const MDBX_env *env, volatile kvx_t *const kvx, const tree_t *const db) {
  if (unlikely(!check_table_flags(db->flags))) {
    ERROR("incompatible or invalid db.flags (0x%x) ", db->flags);
    return MDBX_INCOMPATIBLE;
  }

  size_t v_lmin = valsize_min(db->flags);
  size_t v_lmax = env_valsize_max(env, db->flags);
  if ((db->flags & (MDBX_DUPFIXED | MDBX_INTEGERDUP)) != 0 && db->dupfix_size) {
    if (!MDBX_DISABLE_VALIDATION && unlikely(db->dupfix_size < v_lmin || db->dupfix_size > v_lmax)) {
      ERROR("db.dupfix_size (%u) <> min/max value-length (%zu/%zu)", db->dupfix_size, v_lmin, v_lmax);
      return MDBX_CORRUPTED;
    }
    v_lmin = v_lmax = db->dupfix_size;
  }

  atomic_store_size(&kvx->clc.k.lmin, keysize_min(db->flags), mo_Relaxed);
  atomic_store_size(&kvx->clc.k.lmax, env_keysize_max(env, db->flags), mo_Relaxed);
  clc_reset_methods(&kvx->clc.k);
  clc_reset_methods(&kvx->clc.v);
  if (unlikely(!kvx->clc.k.cmp)) {
    kvx->clc.v.cmp = builtin_datacmp(db->flags);
    kvx->clc.k.cmp = builtin_keycmp(db->flags);
  }
  atomic_store_size(&kvx->clc.v.lmin, v_lmin, mo_Relaxed);
  atomic_store_size(&kvx->clc.v.lmax, v_lmax, mo_Relaxed);
  /* The callers fall into three classes. The seq paths rebind a slot and
   * publish the stores above by the release-store of env->dbi_seqs[]
   * (mo_AcquireRelease) - latch_maindb_locked() in src/txn.c, dbi_rebind()
   * and the MAIN_DBI recreate of dbi_open_locked() in src/dbi.c - so readers
   * acquire that sequence before re-reading the slot. The ifneed paths
   * (tbl_setup_ifneed() from couple_init(), tbl_refresh() and
   * dbi_bind_recreate()) fill a not-yet-configured slot of the same
   * incarnation with idempotently-equal values; the shared-slot fills go
   * through tbl_setup_ifneed_shared(), which brackets the stores with the
   * acquire reads of the slot's sequence and repairs the slot under
   * env->dbi_lock when a concurrent rebind/close/rollback has interleaved
   * (the `@anchor:tbl-setup-ifneed-shared-fill-guard` comment below), and
   * a skip on lmax != 0 reads no seq and claims no edge; a concurrent repair
   * re-derives the slot to the live incarnation - idempotent with the skip's
   * own incarnation, or superseding it under the reader's own dbi_changed()
   * guard. dbi_rebind_rollback() restores the
   * previously published values under env->dbi_lock - which orders the
   * restore against the mutex holders only; the publication of the restored
   * values to the non-locking readers is carried by the restore's own
   * release-store of the bumped sequence (see dbi_rebind_rollback() in
   * src/dbi.c). The remaining callers (the compacting and the walk passes)
   * fill a stack-local kvx, nothing to publish. */

  eASSERT0(env, atomic_load_size(&kvx->clc.k.lmax, mo_Relaxed) >= atomic_load_size(&kvx->clc.k.lmin, mo_Relaxed));
  eASSERT0(env, atomic_load_size(&kvx->clc.v.lmax, mo_Relaxed) >= atomic_load_size(&kvx->clc.v.lmin, mo_Relaxed));
  return MDBX_SUCCESS;
}

/* The slowpath repair of a shared slot whose lazy fill was interleaved by a
 * concurrent registry change (the detected-sequence-drift leg of
 * tbl_setup_ifneed_shared()): re-derives the limits and the search methods
 * from the slot's current registry incarnation, under env->dbi_lock.
 *
 * The race this closes (the fill thread T2, the recreating writer T3, the
 * reader T1 of the issue https://github.com/Mithril-mine/libmdbx-devel/issues/1094):
 * T2's tbl_setup() stores race T3's dbi_rebind() stores (poison, the sequence
 * bump, the comparators, its own tbl_setup(), the publication). When T2's
 * stores land after T3's per-field, the slot keeps the old incarnation's
 * limits/methods published under the new incarnation's sequence, and the
 * corruption is sticky: every later tbl_setup_ifneed() skips on
 * lmax != 0, so no other writer ever re-derives the values. T1, holding a
 * handle imported after T3's publication, then validates keys/values and
 * searches with the wrong limits/comparators - silently, for the slot's
 * remaining lifetime. The detection (the sequence drift across the fill)
 * routes here; the repair makes the slot match whichever incarnation the
 * registry carries now:
 *  - a completed rebind/close/rollback: the acquire read of the published
 *    sequence pairs with its release-store, so the config read below is the
 *    incarnation's own; the re-derivation is idempotent with what its
 *    publishing tbl_setup() stored;
 *  - a rebind still mid-window (dbs_flags == DB_POISON): spin until its
 *    publication lands, then re-derive - its remaining stores cover only its
 *    own values and never re-write the fill's interleaved ones;
 *  - a closed slot (no DB_VALID, not poisoned): nothing to repair, the
 *    next claim memsets the kvx.
 * The loop's shape is the owner's prescription (the review of this fix): the
 * caller's post-bracket observation arrives in the `seq` argument, dbi_lock
 * is acquired and released on EVERY iteration, the sequence is re-checked
 * after the acquisition under the mutex, osal_yield() paces the wait only
 * outside it. Each registry state maps to exactly one action:
 *  - the acquisition-time drift (the sequence moved while we waited for the
 *    mutex): a writer published a newer incarnation - the baseline is
 *    rebased and the pass re-derives THAT one. A bare exit here would strand
 *    the fill's interleaved stores above the new publication - the very mix
 *    this repair closes: the writer's publication orders only its own
 *    stores, the fill's plain stores are unconstrained against them, and no
 *    regular path re-derives later (the fills skip on lmax != 0);
 *  - dbs_flags == DB_POISON: a lockfree rebind is mid-window, its
 *    poison-bump carries exactly our `seq` (the release-store of the bump
 *    makes the poison store visible to this acquire read). Its publication
 *    completes without dbi_lock, so the mutex is released first and the
 *    yield paces the re-read outside it;
 *  - no DB_VALID and not poisoned: the slot was closed while the fill raced
 *    it - nothing to repair, the next claim memsets the kvx and no reader
 *    can observe the fill's values through a dead slot (the close bumped the
 *    sequence, foreign handles take the stale answer);
 *  - a live incarnation: re-derive and publish, then re-check the sequence
 *    before the unlock - the lockfree fastpath's dbi_rebind() does not take
 *    dbi_lock, so only that re-check detects its interleaving of the stores.
 *
 * Termination: every iteration either returns or is caused by a sequence
 * event - a completed publication (the drift and the post-check rebase: the
 * sequence strictly advances, each rebase consumes one finished writer) or a
 * mid-window poison (the writer's remaining stores are a bounded straight-line
 * sequence without allocations or locks, every yield surrenders the CPU to
 * it). Locked writers cannot run while the mutex is held and the lockfree
 * window does not depend on us, so after the last racing writer's publication
 * one stable pass completes and returns; endless iteration would take an
 * endless stream of publications, outside the repair's scope. The flags
 * checks are not shadowing: DB_POISON (0x7f) never carries DB_VALID (0x80),
 * so drift/poison/closed/live are disjoint values with one action each.
 * Residual: a rebind whose poison-bump becomes visible only after the
 * post-check may still interleave its stores with ours, the same
 * accepted-residual class as the dbi_open() fastpath's validation window
 * (`@anchor:dbi-open-fastpath-consumer-fence`, src/dbi.c). */
/* @anchor: tbl-setup-ifneed-shared-fill-guard */
static void tbl_slot_repair(const MDBX_env *const env, const size_t dbi, uint32_t seq) {
  MDBX_env *const rw = (MDBX_env *)env; /* the mutex is mutated, the registry reads stay const */
  eASSERT0(env, dbi < env->n_dbi);
  for (;;) {
    ENSURE_OBJ(env, osal_fastmutex_acquire(&rw->dbi_lock) == MDBX_SUCCESS);
    /* the acquire read precedes the flags read: seeing a release-stored bump
     * makes the paired poison store visible below */
    const uint32_t now = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
    const unsigned flags = rw->dbs_flags[dbi];
    if (unlikely(now != seq)) {
      /* a writer published while we waited for the mutex: its incarnation is
       * the live one, re-derive it - the baseline is stale */
      ENSURE_OBJ(env, osal_fastmutex_release(&rw->dbi_lock) == MDBX_SUCCESS);
      seq = now;
      continue;
    }
    if (flags == DB_POISON) {
      /* a lockfree rebind is mid-window: its publication completes without
       * dbi_lock, yield outside the mutex and re-read */
      ENSURE_OBJ(env, osal_fastmutex_release(&rw->dbi_lock) == MDBX_SUCCESS);
      osal_yield();
      continue;
    }
    if ((flags & DB_VALID) == 0) {
      /* the slot was closed while the fill raced it: nothing to repair */
      ENSURE_OBJ(env, osal_fastmutex_release(&rw->dbi_lock) == MDBX_SUCCESS);
      return;
    }
    tree_t repair;
    memset(&repair, 0, sizeof(repair));
    /* the dupfix_size stays zero, as every registry-switching publisher's
     * own tbl_setup() sees it (dbi_rebind() resets the tree, the clone leg
     * starts fresh, dbi_rebind_rollback() passes a zeroed tree). The honest
     * exception, documented rather than widened into the fix class: for a
     * DUPFIXED table this re-derivation publishes dupfix_size == 0, while the
     * canonical fill of a completed clone incarnation would carry the
     * non-zero value read from the record body (the clone leg of
     * dbi_open_locked() does not call tbl_setup(), its limits arrive with the
     * deferred fill). The divergence is reachable only through the
     * already-accepted residual misuse class - closing the slot with a live
     * use, a re-open and the fill race - and is sticky until the incarnation
     * ends (the later fills skip on lmax != 0); for the dbi_rebind()/
     * dbi_rebind_rollback() legs zero is correct and the repair is idempotent
     * with them. */
    repair.flags = (uint16_t)(flags & DB_PERSISTENT_FLAGS);
    const int rc = tbl_setup(env, &env->kvs[dbi], &repair);
    eASSERT0(env, rc == MDBX_SUCCESS);
    /* the lockfree fastpath's dbi_rebind() holds no dbi_lock: only this
     * re-check detects its interleaving of the stores above */
    const uint32_t post = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
    ENSURE_OBJ(env, osal_fastmutex_release(&rw->dbi_lock) == MDBX_SUCCESS);
    if (likely(post == seq))
      /* the sequence held from the acquisition-time check through the stores:
       * ours are the latest writes and carry the config we read */
      return;
    seq = post; /* the interleaving rebind published: re-derive its incarnation */
  }
}

/*> dist-cutoff-begin */
/* The tests' hold of the next shared-slot fill, armed through the testing API
 * (mdbx_tst_dbi_fill_hold_arm(), tests/api.h): the entrant that finds the arm
 * consumes it, reports itself by the hit word and spins until the release
 * (mdbx_tst_dbi_fill_hold_release()), holding the window between the fill's
 * baseline sequence read and its stores - the regression unit lands a complete
 * dbi_rebind() inside it, forcing the fill-vs-rebind interleave of the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1094 deterministically:
 * the resumed fill's plain stores land after the rebind's per-field ones, the
 * post-bracket sequence read detects the drift and routes to tbl_slot_repair()
 * above. Dev-only: the consult costs one relaxed load on this cold path of the
 * dev tree - the CAS runs only when that load finds the arm - and in the
 * amalgamated sources neither the state (MDBX_env::tst_dbi_hold, src/internals.h)
 * nor the consult nor the call below remain. A debug instrument (the
 * TST_RDT_JOURNAL tier discipline): compiled only at MDBX_DEBUG > 0 - at
 * MDBX_DEBUG < 1 the call site goes through the void-cast no-op macro
 * (TST_DBI_FILL_HOLD_CONSULT of src/proto.h) and neither the state, nor the
 * consult, nor the call compile: no traces in the executable code. */
#if MDBX_DEBUG > 0
static __always_inline void tst_dbi_fill_hold_consult(const MDBX_env *const env) {
  /* The armed state is mutated, the fill's own reads stay const (as the
   * mutex in tbl_slot_repair() above). */
  MDBX_env *const rw = (MDBX_env *const)env;
  /* The relaxed load gates the CAS: one relaxed load on every call, the
   * locked RMW only when the arm is found. The relaxed order is enough: a
   * stale zero only skips the CAS - the same state as a failed one - and
   * the CAS carries the ordering of the armed path itself. */
  if (unlikely(atomic_load32(&rw->tst_dbi_hold.fill_armed, mo_Relaxed) != 0) &&
      atomic_cas32(&rw->tst_dbi_hold.fill_armed, 1, 0)) {
    atomic_store32(&rw->tst_dbi_hold.fill_hit, 1, mo_AcquireRelease);
    while (atomic_load32(&rw->tst_dbi_hold.fill_release, mo_AcquireRelease) == 0)
      atomic_yield();
  }
}
#endif /* MDBX_DEBUG > 0 */
/*< dist-cutoff-end */

int tbl_setup_ifneed_shared(const MDBX_env *env, volatile kvx_t *const kvx, const tree_t *const db, size_t dbi) {
  eASSERT0(env, dbi < env->n_dbi);
  if (kvx != &env->kvs[dbi])
    /* a stack-local kvx of the walk/copy passes: nothing shared, no guard */
    return tbl_setup(env, kvx, db);
  /* The optimistic fill of the shared slot: one acquire read before the
   * stores and one after, nothing more on the non-raced path. A drifted
   * sequence means a concurrent rebind/close/rollback interleaved the fill's
   * stores - the slot's own values may now be a per-field mix of two
   * incarnations, which no later fill will ever re-derive (the skip on
   * lmax != 0), so the slot is repaired under env->dbi_lock. The caller's
   * own answer is a separate matter: its dbi_changed() check (where the
   * caller has one) still declines its own handle, as before. */
  const uint32_t seq_before = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
  /*> dist-cutoff-begin */
  TST_DBI_FILL_HOLD_CONSULT(env);
  /*< dist-cutoff-end */
  int rc = tbl_setup(env, kvx, db);
  if (unlikely(rc != MDBX_SUCCESS))
    /* tbl_setup() stores nothing on its failure exits */
    return rc;
  const uint32_t seq_after = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
  if (unlikely(seq_before != seq_after))
    tbl_slot_repair(env, dbi, seq_after);
  return MDBX_SUCCESS;
}

int tbl_fetch(MDBX_txn *txn, MDBX_cursor *mc, size_t dbi, const MDBX_val *name, unsigned wanna_flags) {
  int err = cursor_init(mc, txn, MAIN_DBI);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  err = tree_search(mc, name, 0);
  if (unlikely(err != MDBX_SUCCESS)) {
    if (err == MDBX_NOTFOUND)
      goto notfound;
    return err;
  }

  sfr_t sr = tree_search_foliage(mc, name);
  if (unlikely(!sr.exact)) {
  notfound:
    if (dbi < txn->env->n_dbi && (txn->env->dbs_flags[dbi] & DB_VALID) && !(wanna_flags & MDBX_CREATE))
      NOTICE("dbi %zu refs to non-existing table `%.*s` for txn %" PRIaTXN " (err %d)", dbi, (int)name->iov_len,
             (const char *)name->iov_base, txn->txnid, err);
    return MDBX_NOTFOUND;
  }

  if (unlikely((node_flags(sr.node) & (N_DUP | N_TREE)) != N_TREE)) {
    NOTICE("dbi %zu refs to not a named table `%.*s` for txn %" PRIaTXN " (%s)", dbi, (int)name->iov_len,
           (const char *)name->iov_base, txn->txnid, "wrong node-flags");
    return MDBX_INCOMPATIBLE /* not a named DB */;
  }

  MDBX_val data;
  err = node_read(mc, sr.node, &data, mc->pg[mc->top]);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  if (unlikely(data.iov_len < sizeof(tree_t))) {
    NOTICE("dbi %zu refs to not a named table `%.*s` for txn %" PRIaTXN " (%s)", dbi, (int)name->iov_len,
           (const char *)name->iov_base, txn->txnid, "wrong record-size");
    return MDBX_INCOMPATIBLE /* not a named DB */;
  }

  const unsigned db_flags = UNALIGNED_PEEK_16(data.iov_base, tree_t, flags);
  const pgno_t db_root_pgno = peek_pgno(ptr_disp(data.iov_base, offsetof(tree_t, root)));
  /* The txn may not know this DBI, or another process may
   * have dropped and recreated the DB with other flags. */
  if (unlikely((wanna_flags ^ db_flags) & DB_PERSISTENT_FLAGS) && !(wanna_flags & MDBX_DB_ACCEDE) &&
      !((wanna_flags & MDBX_CREATE) && db_root_pgno == P_INVALID)) {
    NOTICE("dbi %zu refs to the re-created table `%.*s` for txn %" PRIaTXN
           " with different flags (present 0x%X != wanna 0x%X)",
           dbi, (int)name->iov_len, (const char *)name->iov_base, txn->txnid, db_flags & DB_PERSISTENT_FLAGS,
           wanna_flags & DB_PERSISTENT_FLAGS);
    return MDBX_INCOMPATIBLE /* not a named DB */;
  }

  tree_t *const db = &txn->dbs[dbi];
  memcpy(db, data.iov_base, sizeof(tree_t));
  /* The cursor page/index stacks are fixed-size (CURSOR_STACK_SIZE), so a
   * fetched sub-table whose height is beyond that bound would walk the stacks
   * out of bounds during tree_rebalance() root-collapse. */
  if (!MDBX_DISABLE_VALIDATION && unlikely(db->height >= CURSOR_STACK_SIZE)) {
    NOTICE("dbi %zu has invalid height %u for table `%.*s`", dbi, db->height, (int)name->iov_len,
           (const char *)name->iov_base);
    return MDBX_CORRUPTED;
  }
  if (!MDBX_DISABLE_VALIDATION) {
    const txnid_t maindb_leafpage_txnid = mc->pg[mc->top]->txnid;
    tASSERT0(txn, txn->front_txnid >= maindb_leafpage_txnid);
    if (unlikely(db->mod_txnid > maindb_leafpage_txnid)) {
      ERROR("db.mod_txnid (%" PRIaTXN ") > page-txnid (%" PRIaTXN ")", db->mod_txnid, maindb_leafpage_txnid);
      return MDBX_CORRUPTED;
    }
  }

  return MDBX_SUCCESS;
}

int tbl_create(MDBX_txn *txn, MDBX_cursor *mc, size_t slot, const MDBX_val *name, unsigned db_flags) {
  tASSERT0(txn, db_flags & MDBX_CREATE);
  MDBX_val body;
  body.iov_base = memset(&txn->dbs[slot], 0, body.iov_len = sizeof(tree_t));
  txn->dbs[slot].root = P_INVALID;
  txn->dbs[slot].mod_txnid = txn->txnid;
  txn->dbs[slot].flags = db_flags & DB_PERSISTENT_FLAGS;
  mc->next = txn->cursors[MAIN_DBI];
  txn->cursors[MAIN_DBI] = mc;
  int err = cursor_put_checklen(mc, name, &body, N_TREE | MDBX_NOOVERWRITE);
  txn->cursors[MAIN_DBI] = mc->next;
  if (likely(err == MDBX_SUCCESS)) {
    txn->flags |= MDBX_TXN_DIRTY;
    tASSERT0(txn, (txn->dbi_state[MAIN_DBI] & DBI_DIRTY) != 0);
  }
  return err;
}

/* Обновление N_TREE-записи уже пересозданной в этой транзакции таблицы: запись
 * существует в снимке транзакции с прежними (в рамках этого пересоздания)
 * флагами, таблица пуста — тело записи заменяется без изменения формы дерева
 * MAIN_DBI. Используется повторным пересозданием той же таблицы в одной
 * транзакции, когда слот уже привязан к новой таблице, а реестр окружения ещё
 * держит прежние флаги. */
__cold int tbl_rebind(MDBX_txn *txn, size_t slot, unsigned db_flags) {
  tASSERT0(txn, db_flags & MDBX_CREATE);
  MDBX_val body;
  body.iov_base = memset(&txn->dbs[slot], 0, body.iov_len = sizeof(tree_t));
  txn->dbs[slot].root = P_INVALID;
  txn->dbs[slot].mod_txnid = txn->txnid;
  txn->dbs[slot].flags = db_flags & DB_PERSISTENT_FLAGS;
  cursor_couple_t couple;
  int err = cursor_init(&couple.outer, txn, MAIN_DBI);
  if (likely(err == MDBX_SUCCESS)) {
    /* курсор ставится в список MAIN_DBI на время записи, как в tbl_create():
     * операции записи отслеживают курсор (cursor_touch()) */
    couple.outer.next = txn->cursors[MAIN_DBI];
    txn->cursors[MAIN_DBI] = &couple.outer;
    err = cursor_put_checklen(&couple.outer, &txn->env->kvs[slot].name, &body, N_TREE);
    txn->cursors[MAIN_DBI] = couple.outer.next;
    if (likely(err == MDBX_SUCCESS)) {
      txn->flags |= MDBX_TXN_DIRTY;
      tASSERT0(txn, (txn->dbi_state[MAIN_DBI] & DBI_DIRTY) != 0);
    }
  }
  return err;
}

int tbl_refresh(MDBX_txn *txn, size_t dbi) {
  cursor_couple_t couple;
  kvx_t *const kvx = &txn->env->kvs[dbi];
  int rc = tbl_fetch(txn, &couple.outer, dbi, &kvx->name, txn->dbs[dbi].flags);
  if (likely(rc != MDBX_SUCCESS))
    return dbi_gone(txn, dbi, rc);

  rc = tbl_setup_ifneed(txn->env, kvx, &txn->dbs[dbi], dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return dbi_gone(txn, dbi, rc);

  if (unlikely(dbi_changed(txn, dbi)))
    return MDBX_BAD_DBI;

  txn->dbi_state[dbi] &= ~DBI_STALE;
  return MDBX_SUCCESS;
}

int tbl_purge(MDBX_cursor *mc) {
  if (mc->tree->height) {
    int err = tree_drop(mc);
    if (unlikely(err != MDBX_SUCCESS)) {
      mc->txn->flags |= MDBX_TXN_ERROR;
      return err;
    }

    /* reset the DB record, mark it dirty */
    *mc->dbi_state |= DBI_DIRTY;
    mc->tree->height = 0;
    mc->tree->branch_pages = 0;
    mc->tree->leaf_pages = 0;
    mc->tree->large_pages = 0;
    mc->tree->items = 0;
    mc->tree->root = P_INVALID;
    mc->tree->sequence = 0;
    /* mc->tree->mod_txnid = txn->txnid; */
    mc->txn->flags |= MDBX_TXN_DIRTY;

    /* Invalidate the dropped DB's cursors */
    /* @anchor: table-purge-dbi-cursors-poor */
    const size_t dbi = cursor_dbi(mc);
    for (mc = mc->txn->cursors[dbi]; mc; mc = mc->next)
      be_poor(mc);
  }

  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static void tbl_stat_add(const tree_t *db, MDBX_stat *const st) {
  st->ms_depth += db->height;
  st->ms_branch_pages += db->branch_pages;
  st->ms_leaf_pages += db->leaf_pages;
  st->ms_overflow_pages += db->large_pages;
  st->ms_entries += db->items;
  st->ms_mod_txnid = (st->ms_mod_txnid > db->mod_txnid) ? st->ms_mod_txnid : db->mod_txnid;
}

int tbl_stat_summary(const MDBX_txn *txn, MDBX_stat *st) {
  memset(st, 0, sizeof(*st));

  const MDBX_env *const env = txn->env;
  st->ms_psize = env->ps;
  size_t done = 0;
  TXN_FOREACH_DBI_FROM(txn, dbi,
                       /* assuming GC is internal and not subject for accounting */ MAIN_DBI) {
    if ((txn->dbi_state[dbi] & (DBI_VALID | DBI_STALE)) == DBI_VALID) {
      done += 1;
      tbl_stat_add(txn->dbs + dbi, st);
    }
  }

  if ((txn->dbs[MAIN_DBI].flags & MDBX_DUPSORT) == 0 &&
      done < txn->dbs[MAIN_DBI].items /* TODO: use `md_subs` field */ + /* MainDB */ 1) {
    cursor_couple_t cx;
    int err = cursor_init(&cx.outer, (MDBX_txn *)txn, MAIN_DBI);
    if (unlikely(err != MDBX_SUCCESS))
      return err;

    /* scan and account not opened named tables */
    err = tree_search(&cx.outer, nullptr, Z_FIRST);
    while (err == MDBX_SUCCESS) {
      const page_t *mp = cx.outer.pg[cx.outer.top];
      for (size_t i = 0; i < page_numkeys(mp); i++) {
        const node_t *const node = page_node(mp, i);
        if (node_flags(node) != N_TREE)
          continue;
        if (unlikely(node_ds(node) != sizeof(tree_t))) {
          ERROR("%s/%d: %s %zu", "MDBX_CORRUPTED", MDBX_CORRUPTED, "invalid table node size", node_ds(node));
          return MDBX_CORRUPTED;
        }

        /* skip opened and already accounted */
        const MDBX_val name = {node_key(node), node_ks(node)};
        TXN_FOREACH_DBI_USER(txn, dbi)
        if ((txn->dbi_state[dbi] & (DBI_VALID | DBI_STALE)) == DBI_VALID &&
            env->kvs[MAIN_DBI].clc.k.cmp(&name, &env->kvs[dbi].name) == 0)
          goto next_node;

        tree_t db;
        memcpy(&db, node_data(node), sizeof(db));
        tbl_stat_add(&db, st);
      next_node:;
      }
      err = cursor_sibling_right(&cx.outer);
    }
    if (unlikely(err != MDBX_NOTFOUND))
      return err;
  }

  return MDBX_SUCCESS;
}
