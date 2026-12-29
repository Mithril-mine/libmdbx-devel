/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

int mdbx_dbi_open2(MDBX_txn *txn, const MDBX_val *name, MDBX_db_flags_t flags, MDBX_dbi *dbi) {
  return LOG_IFERR(dbi_open(txn, name, flags, dbi, nullptr, nullptr));
}

int mdbx_dbi_open_ex2(MDBX_txn *txn, const MDBX_val *name, MDBX_db_flags_t flags, MDBX_dbi *dbi, MDBX_cmp_func keycmp,
                      MDBX_cmp_func datacmp) {
  return LOG_IFERR(dbi_open(txn, name, flags, dbi, keycmp, datacmp));
}

static int dbi_open_cstr(MDBX_txn *txn, const char *name_cstr, MDBX_db_flags_t flags, MDBX_dbi *dbi,
                         MDBX_cmp_func keycmp, MDBX_cmp_func datacmp) {
  MDBX_val thunk, *name = (void *)name_cstr;
  if (name_cstr != MDBX_CHK_MAIN && name_cstr != MDBX_CHK_GC && name_cstr != MDBX_CHK_META) {
    thunk.iov_len = strlen(name_cstr);
    thunk.iov_base = (void *)name_cstr;
    name = &thunk;
  }
  return dbi_open(txn, name, flags, dbi, keycmp, datacmp);
}

int mdbx_dbi_open(MDBX_txn *txn, const char *name, MDBX_db_flags_t flags, MDBX_dbi *dbi) {
  return LOG_IFERR(dbi_open_cstr(txn, name, flags, dbi, nullptr, nullptr));
}

int mdbx_dbi_open_ex(MDBX_txn *txn, const char *name, MDBX_db_flags_t flags, MDBX_dbi *dbi, MDBX_cmp_func keycmp,
                     MDBX_cmp_func datacmp) {
  return LOG_IFERR(dbi_open_cstr(txn, name, flags, dbi, keycmp, datacmp));
}

static int named_table_probe(void *context, const MDBX_txn *txn, const MDBX_val *name, MDBX_db_flags_t flags,
                             const MDBX_stat *stat, MDBX_dbi table) {
  (void)context;
  (void)txn;
  (void)name;
  (void)flags;
  (void)stat;
  (void)table;
  /* any named table in MAIN */
  return MDBX_INCOMPATIBLE;
}

__cold int mdbx_drop(MDBX_txn *txn, MDBX_dbi dbi, bool del) {
  int rc = check_txn_rw(txn, MDBX_TXN_BLOCKED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);
  if (unlikely(dbi == FREE_DBI))
    return LOG_IFERR(MDBX_EACCESS); /* the GC table must never be dropped or cleared */

  if (dbi == MAIN_DBI) {
    /* Refuse to drop/clear MAIN when it contains any named tables: such
     * records are N_TREE nodes and removing them leaves the named tables'
     * pages orphaned, i.e. leaked. The named tables must be
     * dropped explicitly, one by one, before dropping/clearing MAIN. */
    rc = dbi_enumerate(txn, named_table_probe, nullptr, false);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  cursor_couple_t cx;
  rc = cursor_init(&cx.outer, txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  rc = tbl_purge(&cx.outer);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);
  if (unlikely(txn->dbs[dbi].sequence)) {
    /* tbl_purge() resets the sequence only of a non-empty table */
    txn->dbs[dbi].sequence = 0;
    txn->dbi_state[dbi] |= DBI_DIRTY;
    txn->flags |= MDBX_TXN_DIRTY;
  }

  if (!del || dbi < CORE_DBS)
    return MDBX_SUCCESS;

  MDBX_env *const env = txn->env;
  MDBX_val name = env->kvs[dbi].name;
  rc = cursor_init(&cx.outer, txn, MAIN_DBI);
  if (likely(rc == MDBX_SUCCESS)) {
    rc = cursor_seek(&cx.outer, &name, nullptr, MDBX_SET).err;
    if (likely(rc == MDBX_SUCCESS)) {
      cx.outer.next = txn->cursors[MAIN_DBI];
      txn->cursors[MAIN_DBI] = &cx.outer;
      rc = cursor_del(&cx.outer, N_TREE);
      txn->cursors[MAIN_DBI] = cx.outer.next;
      if (likely(rc == MDBX_SUCCESS)) {
        tASSERT0(txn, txn->dbi_state[MAIN_DBI] & DBI_DIRTY);
        tASSERT0(txn, txn->flags & MDBX_TXN_DIRTY);
        if ((txn->dbi_state[dbi] & DBI_CREAT) == 0) {
          /* Откладываем закрытие слота до завершения транзакции: хэндл,
           * существовавший (или появившийся клоном) до начала транзакции,
           * виден другим транзакциям, и удаление таблицы становится для них
           * видимым лишь коммитом. DBI_FRESH здесь не препятствие: клон-открытие
           * выделяет слот, но таблица существовала и до транзакции
           * (https://github.com/Mithril-mine/libmdbx-devel/issues/1003). */
          txn->dbi_state[dbi] = DBI_SLAIN | DBI_LINDO;
          return rc;
        }
        /* close handle immediately */
        txn->dbi_state[dbi] = DBI_LINDO | DBI_OLDEN;
        rc = osal_fastmutex_acquire(&env->dbi_lock);
        if (likely(rc == MDBX_SUCCESS))
          return LOG_IFERR(dbi_close_release(env, dbi));
      }
    }
  }

  txn->flags |= MDBX_TXN_ERROR;
  return LOG_IFERR(rc);
}

__cold int mdbx_dbi_rename(MDBX_txn *txn, MDBX_dbi dbi, const char *name_cstr) {
  MDBX_val thunk, *name = (void *)name_cstr;
  if (name_cstr != MDBX_CHK_MAIN && name_cstr != MDBX_CHK_GC && name_cstr != MDBX_CHK_META) {
    thunk.iov_len = strlen(name_cstr);
    thunk.iov_base = (void *)name_cstr;
    name = &thunk;
  }
  return mdbx_dbi_rename2(txn, dbi, name);
}

__cold int mdbx_dbi_rename2(MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *new_name) {
  int rc = check_txn_rw(txn, MDBX_TXN_BLOCKED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  /* A pseudo-name is passed either as the pointer itself (by mdbx_dbi_rename())
   * or as iov_base, so compare the pointer without ever dereferencing one. */
  const void *const pseudo = (new_name == MDBX_CHK_MAIN || new_name == MDBX_CHK_GC || new_name == MDBX_CHK_META)
                                 ? (const void *)new_name
                                 : new_name->iov_base;
  if (unlikely(pseudo == MDBX_CHK_MAIN || pseudo == MDBX_CHK_GC || pseudo == MDBX_CHK_META))
    return LOG_IFERR(MDBX_EINVAL);

  /* Ранний отказ до всякой работы реестра: имя длиннее границы dbi_open() не
   * может именовать таблицу (узел N_TREE не умещается в лист-страницу, helper
   * env_namesize_max(), `@anchor:dbi-name-size-bound` из src/cogs.h). Без этой
   * проверки dbi_rename_locked() пропускает ключ по branch-лимиту MAIN_DBI, и
   * имя из интервала между двумя границами доходит до node_add_leaf(),
   * который отвечает внутренним MDBX_PROBLEM. Код отказа согласован
   * с классификацией длины ключа cursor_put_checklen(): MDBX_BAD_VALSIZE. */
  if (unlikely(new_name->iov_len > env_namesize_max(txn->env)))
    return LOG_IFERR(MDBX_BAD_VALSIZE);

  if (unlikely(dbi < CORE_DBS))
    return LOG_IFERR(MDBX_EINVAL);
  rc = dbi_check(txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(txn->dbi_state[dbi] & DBI_STALE)) {
    /* dbi_rename_locked() stores txn->dbs[dbi] under the new name, so it must
     * be the current record, not one left by an aborted transaction or an
     * older snapshot; otherwise the commit persists a tree whose root points
     * to pages that were never committed. */
    rc = tbl_refresh_absent2baddbi(txn, dbi);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  rc = osal_fastmutex_acquire(&txn->env->dbi_lock);
  if (likely(rc == MDBX_SUCCESS))
    rc = dbi_rename_locked_and_release(txn, dbi, *new_name);
  return LOG_IFERR(rc);
}

int mdbx_dbi_close(MDBX_env *env, MDBX_dbi dbi) {
  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(dbi < CORE_DBS))
    return (dbi == MAIN_DBI) ? MDBX_SUCCESS : LOG_IFERR(MDBX_BAD_DBI);

  if (unlikely(dbi >= env->n_dbi))
    return LOG_IFERR(MDBX_BAD_DBI);

  rc = osal_fastmutex_acquire(&env->dbi_lock);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(dbi >= env->n_dbi)) {
    rc = MDBX_BAD_DBI;
  bailout:
    ENSURE(osal_fastmutex_release(&env->dbi_lock) == MDBX_SUCCESS);
    return LOG_IFERR(rc);
  }

  while (env->basal_txn && (env->dbs_flags[dbi] & DB_VALID) && (env->basal_txn->flags & MDBX_TXN_FINISHED) == 0) {
    /* LY: Опасный код, так как env->txn может быть изменено в другом потоке.
     * К сожалению тут нет надежного решения и может быть падение при неверном
     * использовании API (вызове mdbx_dbi_close конкурентно с завершением
     * пишущей транзакции).
     *
     * Для минимизации вероятности падения сначала проверяем dbi-флаги
     * в basal_txn, а уже после в env->txn. Таким образом, падение может быть
     * только при коллизии с завершением вложенной транзакции.
     *
     * Альтернативно можно попробовать выполнять обновление/put строки в
     * MainDB соответствующей таблице закрываемого хендла. Семантически это
     * верный путь, но проблема в текущем API, в котором исторически dbi-хендл
     * живет и закрывается вне транзакции. Причем проблема не только в том,
     * что нет указателя на текущую пишущую транзакцию, а в том что
     * пользователь точно не ожидает что закрытие хендла приведет к
     * скрытой/непрозрачной активности внутри транзакции потенциально
     * выполняемой в другом потоке. Другими словами, проблема может быть
     * только при неверном использовании API и если пользователь это
     * допускает, то точно не будет ожидать скрытых действий внутри
     * транзакции, и поэтому этот путь потенциально более опасен. */
    const MDBX_txn *const hazard = env->txn;
    osal_fence_consumer();
    if ((dbi_state(env->basal_txn, dbi) & (DBI_LINDO | DBI_DIRTY | DBI_CREAT)) > DBI_LINDO) {
      rc = MDBX_DANGLING_DBI;
      goto bailout;
    }
    osal_fence_consumer();
    if (unlikely(hazard != env->txn))
      continue;
    if (hazard != env->basal_txn && hazard && (hazard->flags & MDBX_TXN_FINISHED) == 0 &&
        hazard->signature == txn_signature &&
        (dbi_state(hazard, dbi) & (DBI_LINDO | DBI_DIRTY | DBI_CREAT)) > DBI_LINDO) {
      rc = MDBX_DANGLING_DBI;
      goto bailout;
    }
    osal_fence_consumer();
    if (likely(hazard == env->txn))
      break;
  }
  rc = dbi_close_release(env, dbi);
  return LOG_IFERR(rc);
}

int mdbx_dbi_flags_ex(const MDBX_txn *txn, MDBX_dbi dbi, unsigned *flags, unsigned *state) {
  if (unlikely(!flags || !state))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = check_txn(txn, MDBX_TXN_BLOCKED - MDBX_TXN_ERROR - MDBX_TXN_PARKED);
  if (unlikely(rc != MDBX_SUCCESS)) {
    *flags = 0;
    *state = 0;
    return LOG_IFERR(rc);
  }

  rc = dbi_check(txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS)) {
    *flags = 0;
    *state = 0;
    return LOG_IFERR(rc);
  }

  if (unlikely(txn->dbi_state[dbi] & DBI_STALE)) {
    /* A stale handle's cached record is not from this transaction's snapshot, so the answer depends
     * on whether the snapshot has the table's record at all. When it has not (the table was created
     * after the snapshot began, or is gone from it), the flags of a table that this snapshot does
     * not have must not be reported - MDBX_NOTFOUND, the same answer as mdbx_dbi_stat() gives
     * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/630). When the record is present
     * (the table was dropped and re-created, the snapshot keeps the old incarnation), the
     * MDBX_SUCCESS + DBI_STALE answer is kept exactly as this function answered before the lookup
     * existed: the state bit is the sanctioned way to learn that the handle is stale, and the flags
     * reported are the handle-bind cache's. The lookup writes no cached record, no handle state and
     * no handle slot: txn->dbs[dbi] is saved before tbl_fetch() and restored after it on every
     * outcome (the fetch stores the fetched record into the cache before its own height validation,
     * hence the unconditional restore); like any page read it bumps the page-get counter
     * (txn->ops_pget) and, on a corrupt page, marks the transaction failed (MDBX_TXN_ERROR). Writing
     * the snapshot's incarnation into the cache would discharge the guards of the later operations:
     * get/put/del/cursor/stat/sequence/rename would serve the snapshot's incarnation under this
     * handle's comparators and limits where they must answer MDBX_INCOMPATIBLE for a table dropped
     * and re-created with other flags, and dbi_bind()'s invariant would fail on a subsequent
     * mdbx_dbi_open(). DBI_STALE stays set and the handle is not marked gone: this function keeps
     * reporting the snapshot's incarnation even under MDBX_DB_ACCEDE, but the reported flags are
     * the handle-bind cache's only - an open (mdbx_dbi_open()) of a snapshot whose flags differ
     * from the registry's is refused with MDBX_INCOMPATIBLE regardless of MDBX_DB_ACCEDE (the
     * dropped-table-recreate-honest-binding lemma of docs/engineering/libmdbx-invariants/verification-catalog.md).
     * Cost: one MAIN_DBI search on every call over a stale handle - DBI_STALE is not cleared
     * here, so repeated calls repeat the search; the first-touch cost class the neighbours
     * (mdbx_dbi_stat()) already pay on the stale path; zero when the handle is not stale. */
    /* @anchor: dbi-flags-ex-absent-notfound */
    const tree_t bind_cache = txn->dbs[dbi];
    cursor_couple_t couple;
    rc = tbl_fetch((MDBX_txn *)txn, &couple.outer, dbi, &txn->env->kvs[dbi].name, txn->dbs[dbi].flags | MDBX_DB_ACCEDE);
    txn->dbs[dbi] = bind_cache;
    if (unlikely(rc != MDBX_SUCCESS)) {
      *flags = 0;
      *state = 0;
      return LOG_IFERR(rc);
    }
  }

  *flags = txn->dbs[dbi].flags & DB_PERSISTENT_FLAGS;
  *state = txn->dbi_state[dbi] & (DBI_FRESH | DBI_CREAT | DBI_DIRTY | DBI_STALE);
  return MDBX_SUCCESS;
}

static void stat_get(const tree_t *db, MDBX_stat *st, size_t bytes) {
  st->ms_depth = db->height;
  st->ms_branch_pages = db->branch_pages;
  st->ms_leaf_pages = db->leaf_pages;
  st->ms_overflow_pages = db->large_pages;
  st->ms_entries = db->items;
  if (likely(bytes >= offsetof(MDBX_stat, ms_mod_txnid) + sizeof(st->ms_mod_txnid)))
    st->ms_mod_txnid = db->mod_txnid;
}

__cold int mdbx_dbi_stat(const MDBX_txn *txn, MDBX_dbi dbi, MDBX_stat *dest, size_t bytes) {
  int rc = check_txn(txn, MDBX_TXN_BLOCKED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  rc = dbi_check(txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(txn->flags & MDBX_TXN_BLOCKED))
    return LOG_IFERR(MDBX_BAD_TXN);

  if (unlikely(txn->dbi_state[dbi] & DBI_STALE)) {
    rc = tbl_refresh((MDBX_txn *)txn, dbi);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  if (unlikely(!dest))
    return LOG_IFERR(MDBX_EINVAL);

  const size_t size_before_modtxnid = offsetof(MDBX_stat, ms_mod_txnid);
  if (unlikely(bytes != sizeof(MDBX_stat)) && bytes != size_before_modtxnid)
    return LOG_IFERR(MDBX_EINVAL);

  stat_get(&txn->dbs[dbi], dest, bytes);
  dest->ms_psize = txn->env->ps;
  return MDBX_SUCCESS;
}

__cold int dbi_enumerate(const MDBX_txn *txn, MDBX_table_enum_func func, void *ctx, bool dbi_locked) {
  cursor_couple_t cx;
  int rc = cursor_init(&cx.outer, txn, MAIN_DBI);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  cx.outer.next = txn->cursors[MAIN_DBI];
  txn->cursors[MAIN_DBI] = &cx.outer;
  for (rc = outer_first(&cx.outer, nullptr, nullptr); rc == MDBX_SUCCESS;
       rc = outer_next(&cx.outer, nullptr, nullptr, MDBX_NEXT_NODUP)) {
    node_t *node = page_node(cx.outer.pg[cx.outer.top], cx.outer.ki[cx.outer.top]);
    if (node_flags(node) != N_TREE)
      continue;
    if (unlikely(node_ds(node) != sizeof(tree_t))) {
      ERROR("%s/%d: %s %u", "MDBX_CORRUPTED", MDBX_CORRUPTED, "invalid dupsort sub-tree node size",
            (unsigned)node_ds(node));
      rc = MDBX_CORRUPTED;
      break;
    }

    tree_t reside;
    const tree_t *tree = memcpy(&reside, node_data(node), sizeof(reside));
    const MDBX_val name = {node_key(node), node_ks(node)};
    MDBX_env *const env = txn->env;
    /* The table-handle registry of the process (names, flags, n_dbi) is changed under dbi_lock by other threads:
     * a table created and aborted, renamed or dropped, a handle opened for the first time or closed. */
    if (!dbi_locked) {
      rc = osal_fastmutex_acquire(&env->dbi_lock);
      if (unlikely(rc != MDBX_SUCCESS))
        break;
    }
    MDBX_dbi dbi = 0;
    for (size_t i = CORE_DBS; i < env->n_dbi; ++i) {
      if (i >= txn->n_dbi || !(env->dbs_flags[i] & DB_VALID))
        continue;
      if (env->kvs[MAIN_DBI].clc.k.cmp(&name, &env->kvs[i].name))
        continue;
      dbi = (MDBX_dbi)i;
      break;
    }
    if (!dbi_locked)
      ENSURE_OBJ(env, osal_fastmutex_release(&env->dbi_lock) == MDBX_SUCCESS);
    if (dbi)
      tree = dbi_dig(txn, dbi, &reside);

    MDBX_stat stat;
    stat_get(tree, &stat, sizeof(stat));
    stat.ms_psize = txn->env->ps;
    rc = func(ctx, txn, &name, tree->flags, &stat, dbi);
    if (rc != MDBX_SUCCESS)
      goto bailout;
  }
  rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;

bailout:
  txn->cursors[MAIN_DBI] = cx.outer.next;
  return rc;
}

__cold int mdbx_enumerate_tables(const MDBX_txn *txn, MDBX_table_enum_func func, void *ctx) {
  if (unlikely(!func))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = check_txn(txn, MDBX_TXN_BLOCKED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return LOG_IFERR(dbi_enumerate(txn, func, ctx, false));
}
