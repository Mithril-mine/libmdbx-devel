/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

pgop_stat_t *txn_latency_gcprof(const MDBX_env *env, MDBX_commit_latency *latency) {
  pgop_stat_t *const pgops = &env->lck->pgops;
  latency->gc_prof.work_counter = pgops->gc_prof.work.spe_counter;
  latency->gc_prof.work_rtime_monotonic = osal_monotime_to_16dot16(pgops->gc_prof.work.rtime_monotonic);
  latency->gc_prof.work_xtime_cpu = osal_monotime_to_16dot16(pgops->gc_prof.work.xtime_cpu);
  latency->gc_prof.work_rsteps = pgops->gc_prof.work.rsteps;
  latency->gc_prof.work_xpages = pgops->gc_prof.work.xpages;
  latency->gc_prof.work_majflt = pgops->gc_prof.work.majflt;

  latency->gc_prof.self_counter = pgops->gc_prof.self.spe_counter;
  latency->gc_prof.self_rtime_monotonic = osal_monotime_to_16dot16(pgops->gc_prof.self.rtime_monotonic);
  latency->gc_prof.self_xtime_cpu = osal_monotime_to_16dot16(pgops->gc_prof.self.xtime_cpu);
  latency->gc_prof.self_rsteps = pgops->gc_prof.self.rsteps;
  latency->gc_prof.self_xpages = pgops->gc_prof.self.xpages;
  latency->gc_prof.self_majflt = pgops->gc_prof.self.majflt;

  latency->gc_prof.wloops = pgops->gc_prof.wloops;
  latency->gc_prof.coalescences = pgops->gc_prof.coalescences;
  latency->gc_prof.wipes = pgops->gc_prof.wipes;
  latency->gc_prof.flushes = pgops->gc_prof.flushes;
  latency->gc_prof.kicks = pgops->gc_prof.kicks;

  latency->gc_prof.pnl_merge_work.time = osal_monotime_to_16dot16(pgops->gc_prof.work.pnl_merge.time);
  latency->gc_prof.pnl_merge_work.calls = pgops->gc_prof.work.pnl_merge.calls;
  latency->gc_prof.pnl_merge_work.volume = pgops->gc_prof.work.pnl_merge.volume;
  latency->gc_prof.pnl_merge_self.time = osal_monotime_to_16dot16(pgops->gc_prof.self.pnl_merge.time);
  latency->gc_prof.pnl_merge_self.calls = pgops->gc_prof.self.pnl_merge.calls;
  latency->gc_prof.pnl_merge_self.volume = pgops->gc_prof.self.pnl_merge.volume;

  latency->gc_prof.max_reader_lag = atomic_load32(&pgops->gc_prof.max_reader_lag, mo_Relaxed);
  latency->gc_prof.max_retained_pages = atomic_load32(&pgops->gc_prof.max_retained_pages, mo_Relaxed);
  return pgops;
}

__hot bool txn_gc_detent(const MDBX_txn *const txn) {
  const txnid_t detent = mvcc_snapshot_oldest_rw(txn, true).oldest_txnid;
  if (likely(detent == txn->env->gc.detent))
    return false;

  txn->env->gc.detent = detent;
  return true;
}

void txn_done_cursors(MDBX_txn *txn) {
  tASSERT0(txn, txn->flags & txn_may_have_cursors);

  TXN_FOREACH_DBI_ALL(txn, i) {
    MDBX_cursor *cursor = txn->cursors[i];
    if (cursor) {
      txn->cursors[i] = nullptr;
      do
        cursor = cursor_eot(cursor, txn);
      while (cursor);
    }
  }
  txn->flags &= ~txn_may_have_cursors;
}

int txn_shadow_cursors(const MDBX_txn *parent, const size_t dbi) {
  tASSERT0(parent, dbi < parent->n_dbi);
  MDBX_cursor *cursor = parent->cursors[dbi];
  if (!cursor)
    return MDBX_SUCCESS;

  MDBX_txn *const txn = parent->nested;
  tASSERT0(parent, parent->flags & txn_may_have_cursors);
  MDBX_cursor *next = nullptr;
  do {
    next = cursor->next;
    if (cursor->signature != cur_signature_live) {
      ENSURE_OBJ(parent, cursor->signature == cur_signature_wait4eot);
      continue;
    }
    tASSERT0(parent, cursor->txn == parent && dbi == cursor_dbi(cursor));

    int err = cursor_shadow(cursor, txn, dbi);
    if (unlikely(err != MDBX_SUCCESS)) {
      /* не получилось забекапить курсоры */
      txn->dbi_state[dbi] = DBI_OLDEN | DBI_LINDO;
      txn->flags |= MDBX_TXN_ERROR;
      return err;
    }
    cursor->next = txn->cursors[dbi];
    txn->cursors[dbi] = cursor;
    txn->flags |= txn_may_have_cursors;
  } while ((cursor = next) != nullptr);
  return MDBX_SUCCESS;
}

int txn_commit(MDBX_txn *txn, MDBX_commit_latency *latency, struct commit_timestamp *ts) {
  tASSERT0(txn, !txn->nested && !(txn->flags & MDBX_TXN_FINISHED));
  if (unlikely(txn->flags & MDBX_TXN_ERROR)) {
    int err = txn_abort(txn, latency);
    return (err == MDBX_SUCCESS) ? MDBX_RESULT_TRUE : err;
  }

  if (MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS && unlikely(txn->flags & txn_ro_nested))
    return txn_nested_fakero_end(txn);

  MDBX_env *const env = txn->env;
  if (txn != env->txn) {
    if (unlikely(txn->flags & txn_ro_flat) == 0) {
      ERROR("attempt to commit %s txn %p", "unknown", __Wpedantic_format_voidptr(txn));
      return MDBX_EINVAL;
    }
    if (unlikely(txn->parent || (txn->flags & MDBX_TXN_HAS_CHILD) || txn == env->basal_txn)) {
      ERROR("attempt to commit %s txn %p", "strange read-only", __Wpedantic_format_voidptr(txn));
      return MDBX_PROBLEM;
    }
    txn_ro_free(txn);
    return MDBX_SUCCESS;
  }

  if (txn == env->basal_txn) {
    int rc = txn_basal_commit(txn, ts);
    if (unlikely(rc != MDBX_SUCCESS)) {
      txn->flags |= MDBX_TXN_ERROR;
      if (rc == MDBX_RESULT_TRUE)
        rc = MDBX_NOSUCCESS_PURE_COMMIT ? MDBX_RESULT_TRUE : MDBX_SUCCESS;
    }
    if (latency) {
      pgop_stat_t *const pgops = txn_latency_gcprof(env, latency);
      /* the bytewise memset stops before the atomic maxima: writing over _Atomic
       * objects would be a non-atomic access (torn on the 32-bit legs), they are
       * cleared by their own atomic stores; the length is relative to gc_prof,
       * hence the difference of the two offsets */
      memset(&pgops->gc_prof, 0, offsetof(pgop_stat_t, gc_prof.max_reader_lag) - offsetof(pgop_stat_t, gc_prof));
      atomic_store32(&pgops->gc_prof.max_reader_lag, 0, mo_Relaxed);
      atomic_store32(&pgops->gc_prof.max_retained_pages, 0, mo_Relaxed);
    }
    int err = txn_basal_end(txn, true);
    return (err == MDBX_SUCCESS) ? rc : err;
  }

  if (unlikely(!txn->parent || txn->parent->nested != txn || txn->parent->env != env)) {
    ERROR("attempt to commit %s txn %p", "strange nested", __Wpedantic_format_voidptr(txn));
    return MDBX_PROBLEM;
  }
  int rc = txn_nested_commit(txn, ts);
  if (latency)
    txn_latency_gcprof(env, latency);
  return rc;
}

#if !IS_WINDOWS
void txn_abort_after_resurrect(MDBX_txn *txn) {
  if (likely(txn->signature == txn_signature)) {
    if (txn->nested) {
      txn_abort_after_resurrect(txn->nested);
      tASSERT0(txn, !txn->nested);
    }
    txn_abort(txn, nullptr);
  }
}
#endif /* Windows */

int txn_abort(MDBX_txn *txn, MDBX_commit_latency *latency) {
  DEBUG("txn %" PRIaTXN "%c-0x%X %p  on env %p, root page %" PRIaPGNO "/%" PRIaPGNO, txn->txnid,
        (txn->flags & txn_ro_flat) ? 'r' : 'w', txn->flags, __Wpedantic_format_voidptr(txn),
        __Wpedantic_format_voidptr(txn->env), txn->dbs[MAIN_DBI].root, txn->dbs[FREE_DBI].root);

  tASSERT0(txn, txn->signature == txn_signature && !txn->nested && !(txn->flags & MDBX_TXN_HAS_CHILD));
  tASSERT1(txn, (txn->flags & (MDBX_TXN_ERROR | txn_ro_flat)) || txn_dpl_check(txn));

  if (latency) {
    txn_latency_gcprof(txn->env, latency);
    if (txn != txn->env->txn) {
      MDBX_commit_latency snap;
      do {
        snap = *latency;
        txn_latency_gcprof(txn->env, latency);
      } while (unlikely(memcmp(latency, &snap, sizeof(snap))));
    }
  }

  if (MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS && unlikely(txn->flags & txn_ro_nested))
    return txn_nested_fakero_end(txn);

  txn->flags |= /* avoid merge cursors' state */ MDBX_TXN_ERROR;

  if (txn->flags & txn_may_have_cursors)
    txn_done_cursors(txn);

  MDBX_env *const env = txn->env;
  MDBX_txn *const parent = txn->parent;
  if (txn == env->basal_txn) {
    tASSERT0(txn, !parent);
    if (unlikely(!txn->owner))
      return MDBX_BAD_TXN;
    return txn_basal_end(txn, true);
  }

  if (txn->parent)
    return txn_nested_abort(txn);

  tASSERT0(txn, (txn->flags & (txn_ro_flat | MDBX_TXN_DIRTY | MDBX_TXN_SPILLS | MDBX_TXN_HAS_CHILD)) == txn_ro_flat);
  txn_ro_free(txn);
  return MDBX_SUCCESS;
}

typedef struct seq_latch_result {
  int err;
  uint32_t seq;
} slr_t;

__cold static slr_t latch_maindb_locked(MDBX_txn *txn, MDBX_env *const env) {
  slr_t slr = {.err = MDBX_SUCCESS, .seq = atomic_load32(&env->dbi_seqs[MAIN_DBI], mo_AcquireRelease)};
  if (env->dbs_flags[MAIN_DBI] & DB_VALID /* Флаги MainDB уже были загружены? */) {
    /* Читаем и проверяем повторно после захвата dbi-блокировки */
    if (env->dbs_flags[MAIN_DBI] == (DB_VALID | txn->dbs[MAIN_DBI].flags))
      return slr;
    if (env->basal_txn && env->txn != txn) {
      /* Параллельно выполняется пишущая транзакция, которая вероятно и произвела изменение MainDB.
       * Как-либо отказаться от использования новых атрибутов в рамках текущего процесса невозможно. */
      ERROR("MainDB db-flags changes 0x%x -> 0x%x ahead of read-txn %" PRIaTXN, txn->dbs[MAIN_DBI].flags,
            env->dbs_flags[MAIN_DBI] & ~DB_VALID, txn->txnid);
      slr.err = MDBX_INCOMPATIBLE;
      return slr;
    }

    NOTICE("renew MainDB for %s-txn %" PRIaTXN " since db-flags changes 0x%x -> 0x%x",
           (txn->flags & txn_ro_flat) ? "ro" : "rw", txn->txnid, env->dbs_flags[MAIN_DBI] & ~DB_VALID,
           txn->dbs[MAIN_DBI].flags);
    slr.seq = dbi_seq_next(env, MAIN_DBI);
    env->dbs_flags[MAIN_DBI] = DB_POISON;
    atomic_store32(&env->dbi_seqs[MAIN_DBI], slr.seq, mo_AcquireRelease);
  }

  slr.err = tbl_setup(env, &env->kvs[MAIN_DBI], &txn->dbs[MAIN_DBI]);
  if (likely(slr.err == MDBX_SUCCESS)) {
    slr.seq = dbi_seq_next(env, MAIN_DBI);
    env->dbs_flags[MAIN_DBI] = DB_VALID | (uint8_t)txn->dbs[MAIN_DBI].flags;
    atomic_store32(&env->dbi_seqs[MAIN_DBI], slr.seq, mo_AcquireRelease);
  }
  return slr;
}

int txn_setup_primal(MDBX_txn *txn) {
  MDBX_env *const env = txn->env;

  if (unlikely(txn->txnid < MIN_TXNID || txn->txnid > MAX_TXNID)) {
    ERROR("%s", "environment corrupted by died writer, must shutdown!");
    return MDBX_CORRUPTED;
  }
  txn->front_txnid = txn->txnid + ((txn->flags & (MDBX_WRITEMAP | MDBX_RDONLY)) == 0);

  /* Setup db info */
  tASSERT0(txn, txn->dbs[FREE_DBI].flags == MDBX_INTEGERKEY);
  tASSERT0(txn, check_table_flags(txn->dbs[MAIN_DBI].flags));
  VALGRIND_MAKE_MEM_UNDEFINED(txn->dbi_state, env->max_dbi);
#if MDBX_ENABLE_DBI_SPARSE
  txn->n_dbi = CORE_DBS;
  VALGRIND_MAKE_MEM_UNDEFINED(txn->dbi_sparse,
                              ceil_powerof2(env->max_dbi, CHAR_BIT * sizeof(txn->dbi_sparse[0])) / CHAR_BIT);
  txn->dbi_sparse[0] = (1u << CORE_DBS) - 1;
#else
  txn->n_dbi = (env->n_dbi < 8) ? env->n_dbi : 8;
  if (txn->n_dbi > CORE_DBS)
    memset(txn->dbi_state + CORE_DBS, 0, txn->n_dbi - CORE_DBS);
#endif /* MDBX_ENABLE_DBI_SPARSE */
  txn->dbi_state[FREE_DBI] = DBI_LINDO | DBI_VALID;
  txn->dbi_state[MAIN_DBI] = DBI_LINDO | DBI_VALID;
  txn->cursors[FREE_DBI] = nullptr;
  txn->cursors[MAIN_DBI] = nullptr;
  txn->dbi_seqs[FREE_DBI] = 0;
  txn->dbi_seqs[MAIN_DBI] = atomic_load32(&env->dbi_seqs[MAIN_DBI], mo_AcquireRelease);

  if (unlikely(env->dbs_flags[MAIN_DBI] != (DB_VALID | txn->dbs[MAIN_DBI].flags) || !txn->dbi_seqs[MAIN_DBI])) {
    int err = osal_fastmutex_acquire(&env->dbi_lock);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("dbi_lock failed, err %d", err);
      return err;
    }

    slr_t slr = latch_maindb_locked(txn, env);
    ENSURE_OBJ(env, osal_fastmutex_release(&env->dbi_lock) == MDBX_SUCCESS);
    if (unlikely((err = slr.err) != MDBX_SUCCESS))
      return err;
    txn->dbi_seqs[MAIN_DBI] = slr.seq;
  }
  tASSERT0(txn, check_table_flags(txn->dbs[MAIN_DBI].flags) && txn->dbi_seqs[MAIN_DBI]);

  if (unlikely(txn->dbs[FREE_DBI].flags != MDBX_INTEGERKEY)) {
    ERROR("unexpected/invalid db-flags 0x%x for %s", txn->dbs[FREE_DBI].flags, "GC/FreeDB");
    return MDBX_INCOMPATIBLE;
  }

  if (unlikely(env->flags & ENV_FATAL_ERROR)) {
    WARNING("%s", "environment had fatal error, must shutdown!");
    return MDBX_PANIC;
  }

  const size_t size_bytes = pgno2bytes(env, txn->geo.end_pgno);
  const size_t used_bytes = pgno2bytes(env, txn->geo.first_unallocated);
  const size_t required_bytes = (txn->flags & txn_ro_flat) ? used_bytes : size_bytes;
  eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);
  int err = MDBX_SUCCESS;
  if (unlikely(required_bytes > env->dxb_mmap.current)) {
    /* Размер БД (для пишущих транзакций) или используемых данных (для
     * читающих транзакций) больше предыдущего/текущего размера внутри
     * процесса, увеличиваем. Сюда также попадает случай увеличения верхней
     * границы размера БД и отображения.
     *
     * The check is made without the remap-lock, so by the time dxb_resize()
     * acquires it another thread may have grown the mapping beyond this size
     * (a write txn allocating at the end of the datafile); dxb_resize() never
     * reduces the mapping for such a plain grow request. */
    if (txn->geo.upper > MAX_PAGENO + 1 || bytes2pgno(env, pgno2bytes(env, txn->geo.upper)) != txn->geo.upper)
      return MDBX_UNABLE_EXTEND_MAPSIZE;
    /* A begin-time pickup of a growth beyond this process's mapped limit
     * requests the remap capability: txn_unmap_or_move_allowed, the same
     * bit the explicit resize of mdbx_env_set_geometry() requests. A
     * Windows RDONLY mapping's extent collapses to the open-time size
     * (both the section MaximumSize and the view are of the open-time
     * size, i.e. map->limit == map->current), and without the un-map/remap
     * such a begin cannot pick the growth up - the shape the mresize-flags
     * refactor d672660341ed309ce812886f865918baaa7f2a6d left this request
     * with. Within the mapped limit the plain in-place request is kept:
     * the shared remap-lock and NtExtendSection serve a need that fits it,
     * no escalation to the exclusive-lock suspension. The un-map/remap
     * runs with the local
     * threads suspended and the move-strip veto derives the
     * same-address-or-relocate choice from this process's own live readers
     * (dxb_resize()); NOSTICKYTHREADS envs cannot suspend the local
     * threads and do not request the capability at all - the raise defers
     * exactly as the pre-refactor implicit_grow did. On POSIX the request
     * is inert for the reachable cases: the mapping spans the geometry
     * upper from the start, so a within-upper growth takes the in-place
     * leg (a beyond-upper raise would consult the bits through mremap's
     * MAY_MOVE, and no writer can commit a size above the upper this
     * environment shares). The same request serves the writer's begin-time
     * grow beyond the mapped limit, which otherwise refuses instead of the
     * pre-refactor un-map/remap pickup. */
    const bool pickup_remap_requested =
        required_bytes > env->dxb_mmap.limit && (txn->flags & MDBX_NOSTICKYTHREADS) == 0;
    err = dxb_resize(env, txn->geo.first_unallocated, txn->geo.end_pgno, txn->geo.upper,
                     pickup_remap_requested ? txn_unmap_or_move_allowed : 0);
    eASSERT0(env, err != MDBX_SUCCESS || env->dxb_mmap.limit >= env->dxb_mmap.current);
    return err;
  }

  /* LY: Проверка условия size_bytes < env->dxb_mmap.current проверяется до захвата блокировки, так как при существующей
   * текущей транзакции допустимое конкурирующее изменение env->dxb_mmap.current в другом потоке не повлияет на
   * дальнейшую логику. Иначе говоря, такая проверка до захвата блокировки полностью безопасна и не может создавать
   * проблем, но при этом избавляет от затрат на захват и освобождение блокировки. */
  /* coverity[LOCK_EVASION] */
  if (unlikely(size_bytes < env->dxb_mmap.current)) {
    /* Размер БД меньше предыдущего/текущего размера внутри процесса, можно
     * уменьшить, но всё сложнее:
     *  - размер файла ДОЛЖЕН бать согласован со всеми читаемыми снимками
     *    на момент коммита последней транзакции;
     *  - в читающей транзакции размер файла может быть больше и него нельзя
     *    изменять, в том числе менять madvise (меньша размера файла нельзя,
     *    а за размером нет смысла).
     *  - в пишущей транзакции уменьшать размер файла можно только после
     *    проверки размера читаемых снимков, но в этом нет смысла, так как
     *    это будет сделано при фиксации транзакции.
     *
     *  В сухом остатке, можно только установить dxb_mmap.current равным
     *  размеру файла, а это проще сделать без вызова dxb_resize() и усложения
     *  внутренней логики.
     *
     *  В этой тактике есть недостаток: если пишущите транзакции не регулярны,
     *  и при завершении такой транзакции файл БД остаётся не-уменьшеным из-за
     *  читающих транзакций использующих предыдущие снимки. */
#if IS_WINDOWS
    /* This block writes env->dxb_mmap.filesize/current, so it must be
     * serialized against dxb_resize() the same way resizers are serialized
     * among themselves: both this path and a plain grow hold remap_lock only
     * SHARED, and shared holders are mutually compatible.
     * resize_mutex is the leaf lock that provides the missing mutual exclusion
     * (see dxb_resize()); readers never take it. */
    err = osal_fastmutex_acquire(&env->resize_mutex);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("resize_mutex failed, err %d", err);
      return err;
    }
    imports.srwl_AcquireShared(&env->remap_lock);
#else
    err = osal_fastmutex_acquire(&env->remap_lock);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("remap_lock failed, err %d", err);
      return err;
    }
#endif
    eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);
    err = osal_filesize(env->dxb_mmap.fd, &env->dxb_mmap.filesize);
    if (likely(err == MDBX_SUCCESS)) {
      eASSERT0(env, env->dxb_mmap.filesize >= required_bytes);
      if (env->dxb_mmap.current > env->dxb_mmap.filesize)
        env->dxb_mmap.current =
            (env->dxb_mmap.limit < env->dxb_mmap.filesize) ? env->dxb_mmap.limit : (size_t)env->dxb_mmap.filesize;
    }
#if IS_WINDOWS
    imports.srwl_ReleaseShared(&env->remap_lock);
    osal_fastmutex_release(&env->resize_mutex);
#else
    ENSURE_OBJ(env, osal_fastmutex_release(&env->remap_lock) == MDBX_SUCCESS);
#endif
  }

  return err;
}

int txn_check_badbits_parked(const MDBX_txn *txn, int bad_bits) {
  tASSERT0(txn, (bad_bits & MDBX_TXN_PARKED) && (txn->flags & bad_bits));
  /* Здесь осознано заложено отличие в поведении припаркованных транзакций:
   *  - некоторые функции (например mdbx_env_info_ex()), допускают
   *    использование поломанных транзакций (с флагом MDBX_TXN_ERROR), но
   *    не могут работать с припаркованными транзакциями (требуют распарковки).
   *  - но при распарковке поломанные транзакции завершаются.
   *  - получается что транзакцию можно припарковать, потом поломать вызвав
   *    mdbx_txn_break(), но далее любое её использование приведет к завершению
   *    при распарковке.
   *
   * Поэтому для припаркованных транзакций возвращается ошибка если не-включена
   * авто-распарковка, либо есть другие плохие биты. */
  if ((txn->flags & (bad_bits | MDBX_TXN_AUTOUNPARK)) != (MDBX_TXN_PARKED | MDBX_TXN_AUTOUNPARK))
    return LOG_IFERR(MDBX_BAD_TXN);

  tASSERT0(txn, bad_bits == MDBX_TXN_BLOCKED || bad_bits == MDBX_TXN_BLOCKED - MDBX_TXN_ERROR);
  return mdbx_txn_unpark((MDBX_txn *)txn, false);
}

MDBX_txn *txn_alloc(const unsigned flags, MDBX_env *env) {
  MDBX_txn *txn = nullptr;
  const intptr_t bitmap_bytes =
#if MDBX_ENABLE_DBI_SPARSE
      ceil_powerof2(env->max_dbi, CHAR_BIT * sizeof(txn->dbi_sparse[0])) / CHAR_BIT;
#else
      0;
#endif /* MDBX_ENABLE_DBI_SPARSE */
  STATIC_ASSERT(sizeof(txn->wr) > sizeof(txn->ro));
  const size_t base = (flags & txn_ro_flat) ? sizeof(MDBX_txn) - sizeof(txn->wr) + sizeof(txn->ro) : sizeof(MDBX_txn);
  const size_t size = base +
                      ((flags & txn_ro_flat) ? (size_t)bitmap_bytes + env->max_dbi * sizeof(txn->dbi_seqs[0]) : 0) +
                      env->max_dbi * (sizeof(txn->dbs[0]) + sizeof(txn->cursors[0]) + sizeof(txn->dbi_state[0]));
  txn = osal_malloc(size);
  if (unlikely(!txn))
    return txn;
  MDBX_ANALYSIS_ASSUME(size > base);
  memset(txn, 0, (MDBX_GOOFY_MSVC_STATIC_ANALYZER && base > size) ? size : base);

  txn->dbs = ptr_disp(txn, base);
  txn->cursors = ptr_disp(txn->dbs, env->max_dbi * sizeof(txn->dbs[0]));
#if MDBX_CHECKING > 0
  txn->cursors[FREE_DBI] = nullptr; /* avoid SIGSEGV in an assertion later */
#endif
  txn->dbi_state = ptr_disp(txn, size - env->max_dbi * sizeof(txn->dbi_state[0]));
  txn->flags = flags;
  txn->env = env;

  if (flags & txn_ro_flat) {
    txn->dbi_seqs = ptr_disp(txn->cursors, env->max_dbi * sizeof(txn->cursors[0]));
#if MDBX_ENABLE_DBI_SPARSE
    txn->dbi_sparse = ptr_disp(txn->dbi_state, -bitmap_bytes);
#endif /* MDBX_ENABLE_DBI_SPARSE */
  }
  return txn;
}
