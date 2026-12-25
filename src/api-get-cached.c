/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2025-2026

#include "internals.h"

static MDBX_cache_result_t cache_get(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key, MDBX_val *data,
                                     MDBX_cache_entry_t *entry);

static inline bool is_outside_dxb(const MDBX_txn *txn, const void *ptr) {
  const MDBX_env *env = txn->env;
  const ptrdiff_t offset = ptr_dist(ptr, env->dxb_mmap.base);
  return offset < 0 || (size_t)offset >= pgno2bytes(env, txn->geo.first_unallocated);
}

static inline bool is_not_commited(const MDBX_txn *txn, const page_t *mp) {
  tASSERT0(txn, mp >= (const page_t *)txn->env->dxb_mmap.base &&
                    mp < (const page_t *)(ptr_disp(txn->env->dxb_mmap.base,
                                                   pgno2bytes(txn->env, txn->geo.first_unallocated))));
  return mp->txnid > txn_basis_snapshot(txn);
}

MDBX_MAYBE_UNUSED static inline bool is_inside_dxb_and_commited(const MDBX_txn *txn, const void *ptr) {
  return !is_outside_dxb(txn, ptr) && !is_not_commited(txn, ptr2page(txn->env, ptr));
}

static inline MDBX_cache_result_t cache_result(int err, MDBX_cache_status_t status) {
  MDBX_cache_result_t result = {.errcode = err, .status = status};
  return result;
}

static inline MDBX_cache_result_t cache_error(int err) {
  ASSERT(err != MDBX_SUCCESS && err != MDBX_RESULT_TRUE);
  return cache_result(err, MDBX_CACHE_ERROR);
}

static inline MDBX_cache_result_t cache_fallback(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key, MDBX_val *data,
                                                 MDBX_cache_status_t status) {
  MDBX_cache_entry_t stub = {.last_confirmed_txnid = 0, .trunk_txnid = {.weak = 0}};
  MDBX_cache_result_t result = cache_get(txn, dbi, key, data, &stub);
  if (result.status > MDBX_CACHE_DIRTY)
    result.status = status;
  return result;
}

static inline bool is_afterlast(MDBX_cursor *mc, const page_t *mp, const MDBX_val *key) {
  MDBX_val last = get_key(page_node(mp, page_numkeys(mp) - 1));
  return mc->clc->k.cmp(key, &last) > 0;
}

__hot static MDBX_cache_result_t cache_get(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key, MDBX_val *data,
                                           MDBX_cache_entry_t *entry) {
  /* The entry here is always exclusive: either a private snapshot copy of
   * mdbx_cache_get(), or a user's entry under the documented single-threaded
   * contract of mdbx_cache_get_SingleThreaded(). Therefore the fields are
   * accessed by the plain `weak` view, without the atomic form - the
   * lockfree publication/acquisition of a concurrently used entry is the
   * mdbx_cache_get()'s business above. */
  DKBUF_DEBUG;
  DEBUG("===> cached-get dbi %u, key [%s], entry %p (trunk %" PRIaTXN ", last_confirmed %" PRIaTXN
        ", data offset %zu, len %u)",
        dbi, DKEY_DEBUG(key), __Wpedantic_format_voidptr(entry), entry->trunk_txnid.weak, entry->last_confirmed_txnid,
        entry->offset.weak, entry->length.weak);

  if (unlikely(entry->trunk_txnid.weak > entry->last_confirmed_txnid))
    return cache_error(LOG_IFERR(MDBX_INVALID));

  int err = check_txn(txn, MDBX_TXN_BLOCKED);
  MPROBE_FAULT(cache_check_txn_err, err);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  tASSERT0(txn, entry->offset.weak || entry->length.weak == 0);
  tASSERT0(txn, entry->last_confirmed_txnid <= MAX_TXNID);
  if (unlikely(txn->txnid < entry->trunk_txnid.weak))
    /* the used/read MVCC-snapshot is behind the accessible MVCC-range */
    return cache_fallback(txn, dbi, key, data, MDBX_CACHE_BEHIND);

  if (likely(txn->txnid <= entry->last_confirmed_txnid)) {
    if (entry->offset.weak) {
      /* cache hit fast-path */
      data->iov_base = ptr_disp(txn->env->dxb_mmap.base, entry->offset.weak);
      data->iov_len = entry->length.weak;
      tASSERT1(txn, (!entry->offset.weak && !entry->length.weak) || is_inside_dxb_and_commited(txn, data->iov_base));
      return cache_result(MDBX_SUCCESS, MDBX_CACHE_HIT);
    }

    if (txn->txnid == entry->last_confirmed_txnid || txn->txnid == entry->trunk_txnid.weak) {
      data->iov_base = nullptr;
      data->iov_len = 0;
      tASSERT1(txn, (!entry->offset.weak && !entry->length.weak) || is_inside_dxb_and_commited(txn, data->iov_base));
      return cache_result(MDBX_NOTFOUND, MDBX_CACHE_HIT);
    }

    /* Здесь ABA-подобная проблема:
     *
     * В случае когда txn->txnid > entry->trunk_txnid и txn->txnid < entry->last_confirmed_txnid
     * возможна ситуация, когда в истории транзакции целевой ключ (и значение) отсутствовали
     * в версии entry->trunk_txnid и entry->last_confirmed_txnid, но присутствовали в MVCC-снимке txn->txnid.
     *
     * Теоретически можно подумать о том, чтобы обработать такие случаи без полного поиска. Но сначала требуется
     * понять как часто будут возникать такие ситуации на практике и стоит-ли с этим заморачиваться. */
    return cache_fallback(txn, dbi, key, data, MDBX_CACHE_UNABLE);
  }

  err = dbi_check(txn, dbi);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  const uint64_t committed_snapshot_txnid = txn_basis_snapshot(txn);
  txnid_t trunk_txnid = txn->front_txnid;
  if (unlikely(txn->dbi_state[dbi] & DBI_STALE)) {
    err = tbl_refresh((MDBX_txn *)txn, dbi);
    MPROBE_FAULT(cache_tbl_refresh_err, err);
    if (unlikely(err != MDBX_SUCCESS)) {
      if (err == MDBX_NOTFOUND) {
        /* the corresponding table has been deleted */
        tASSERT0(txn, !entry->offset.weak || trunk_txnid > entry->trunk_txnid.weak);
      not_found:
        data->iov_base = nullptr;
        data->iov_len = 0;
        MDBX_cache_status_t status = MDBX_CACHE_DIRTY;
        if (trunk_txnid <= committed_snapshot_txnid) {
          status = MDBX_CACHE_CONFIRMED;
          if (entry->offset.weak || !entry->trunk_txnid.weak) {
            status = MDBX_CACHE_REFRESHED;
            tASSERT0(txn, (!entry->offset.weak && !entry->trunk_txnid.weak) || trunk_txnid > entry->trunk_txnid.weak);
            entry->offset.weak = 0;
            entry->length.weak = 0;
            entry->trunk_txnid.weak = trunk_txnid;
          }
          entry->last_confirmed_txnid = committed_snapshot_txnid;
        }
        return cache_result(MDBX_NOTFOUND, status);
      }
      return cache_error(LOG_IFERR(err));
    }
  }

  trunk_txnid = tbl_root_txnid(txn, dbi);
  if (trunk_txnid <= entry->last_confirmed_txnid) {
    /* the corresponding table has not been changed since the last check. */
    tASSERT0(txn, (txn->dbi_state[dbi] & DBI_DIRTY) == 0);
    tASSERT0(txn, trunk_txnid == entry->trunk_txnid.weak);
  confirmed:
    tASSERT0(txn, trunk_txnid <= committed_snapshot_txnid && trunk_txnid <= entry->last_confirmed_txnid);
    data->iov_base = entry->offset.weak ? ptr_disp(txn->env->dxb_mmap.base, entry->offset.weak) : nullptr;
    data->iov_len = entry->length.weak;
    tASSERT1(txn, (!entry->offset.weak && !entry->length.weak) || is_inside_dxb_and_commited(txn, data->iov_base));
    if (entry->last_confirmed_txnid == committed_snapshot_txnid)
      return cache_result(data->iov_base ? MDBX_SUCCESS : MDBX_NOTFOUND, MDBX_CACHE_HIT);
    entry->last_confirmed_txnid = committed_snapshot_txnid;
    return cache_result(data->iov_base ? MDBX_SUCCESS : MDBX_NOTFOUND, MDBX_CACHE_CONFIRMED);
  }

  if (unlikely(txn->dbs[dbi].root == P_INVALID)) {
    /* the corresponding table is empty now */
    tASSERT0(txn, !entry->offset.weak || trunk_txnid > entry->trunk_txnid.weak);
    goto not_found;
  }

  cursor_couple_t cx;
  err = cursor_init(&cx.outer, txn, dbi);
  MPROBE_FAULT(cache_cursor_init_err, err);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  alignkey_t aligned;
  err = check_key(&cx.outer, key, &aligned);
  MPROBE_FAULT(cache_check_key_err, err);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  page_t *mp = nullptr;
  err = page_get(&cx.outer, txn->dbs[dbi].root, &mp, trunk_txnid);
  MPROBE_FAULT(cache_page_get_err, err);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  cx.outer.pg[cx.outer.top_and_stash = 0] = mp;
  /* walking along the branches of the tree to the leaves */
  while (is_branch(mp)) {
    if (mp->txnid <= entry->last_confirmed_txnid) {
      /* Страница НЕ была обновлена после последней проверки,
       * проверяем остальные условия для раннего завершения поиска. */
      if (!entry->offset.weak) {
        /* Ключа не было и он не мог быть добавлен без изменения страницы. */
      notfound_elevate_trunk:
        if (trunk_txnid > entry->trunk_txnid.weak)
          goto not_found;
        for (intptr_t i = cx.outer.top - 1; i >= 0; --i) {
          trunk_txnid = cx.outer.pg[i]->txnid;
          if (trunk_txnid > entry->trunk_txnid.weak)
            goto not_found;
        }
        trunk_txnid = txn->dbs[dbi].mod_txnid ? txn->dbs[dbi].mod_txnid : txn->front_txnid;
        tASSERT0(txn, trunk_txnid > entry->trunk_txnid.weak);
        goto not_found;
      }
      if (mp->txnid < entry->trunk_txnid.weak) {
        /* Попали на более старую страницу, такое может быть только при "схлопывании" b-tree,
         * когда целевой ключ был удален вместе с ведущими к нему branch-страницами. */
        goto notfound_elevate_trunk;
      }

      /* Искомый ключ больше или равен первому на этой странице и меньше следующего с родительской,
       * но может быть больше последнего ключа на этой странице. */
      if (!is_afterlast(&cx.outer, mp, &aligned.key)) {
        /* Следовательно, если ключ не-больше последнего на этой страницы,
         * то он не мог быть изменен или удалён. */
        trunk_txnid = mp->txnid;
        goto confirmed;
      }

      /* Но если искомый ключ больше последнего на этой страницы, то он мог быть удалён вместе со всеми
       * страницами расположенными дальше/после текущей и до следующего узла родительской страницы.
       * Следует продолжить поиск. */
    }

    trunk_txnid = mp->txnid;
    const size_t ki = tree_search_branch(&cx.outer, key);
    cx.outer.ki[cx.outer.top] = (indx_t)ki;
    err = page_get(&cx.outer, node_pgno(page_node(mp, ki)), &mp, trunk_txnid);
    MPROBE_FAULT(cache_page_get_branch_err, err);
    if (unlikely(err != MDBX_SUCCESS))
      return cache_error(LOG_IFERR(err));

    err = cursor_push(&cx.outer, mp, 0);
    MPROBE_FAULT(cache_cursor_push_err, err);
    if (unlikely(err != MDBX_SUCCESS))
      return cache_error(LOG_IFERR(err));
  }

  int bad_leaf = (!MDBX_DISABLE_VALIDATION && !check_leaf_type(&cx.outer, mp));
  MPROBE_FAULT(cache_leaf_validation_fail, bad_leaf);
  if (unlikely(bad_leaf)) {
    ERROR("unexpected leaf-page #%" PRIaPGNO " type 0x%x seen by cursor", mp->pgno, mp->flags);
    err = MDBX_CORRUPTED;
    return cache_error(LOG_IFERR(err));
  }

  if (mp->txnid <= entry->last_confirmed_txnid) {
    if (!entry->offset.weak) {
      /* Ключа не было и он не мог быть добавлен без изменения страницы. */
      goto notfound_elevate_trunk;
    }
    if (mp->txnid < entry->trunk_txnid.weak) {
      /* Попали на более старую страницу, такое может быть только при "схлопывании" b-tree,
       * когда целевой ключ был удален вместе с ведущими к нему branch-страницами. */
      tASSERT1(txn, !tree_search_foliage(&cx.outer, &aligned.key).exact);
      goto notfound_elevate_trunk;
    }

    /* Искомый ключ больше или равен первому на этой странице и меньше следующего с родительской,
     * но может быть больше последнего ключа на этой странице. Страница не была обновлена после
     * последней проверки наличия ключа. */
    if (!is_afterlast(&cx.outer, mp, &aligned.key)) {
      /* Следовательно, если ключ не-больше последнего на этой страницы,
       * то он не мог быть изменен или удалён. */
      trunk_txnid = mp->txnid;
      goto confirmed;
    }

    /* Но если искомый ключ больше последнего на этой страницы, то он мог быть удалён вместе со всеми
     * страницами расположенными дальше/после текущей и до следующего узла родительской страницы.
     *
     * В зоне branch-страниц дерева следовало-бы продолжить поиск, но в случае листовой страницы можно
     * быть уверенным что ключ отсутствует, так он больше последнего ключа на этой странице и меньше
     * первого на следующей, а таких ключей нет физически. */
    tASSERT1(txn, !tree_search_foliage(&cx.outer, &aligned.key).exact);
    goto notfound_elevate_trunk;
  }

  sfr_t sfr = tree_search_foliage(&cx.outer, &aligned.key);
  if (!sfr.exact) {
    tASSERT0(txn, !entry->offset.weak || trunk_txnid > entry->trunk_txnid.weak);
    if (sfr.node)
      /* Обновлять метку trunk_txnid можно только если искомый ключ должен был находится на текущей листовой странице,
       * но не в случае когда он болмьше последнего. Тогда trunk_txnid будет связан с родительской страницей и при
       * добавлении искомого ключа этом изменение можно будет отследить. Иначе trunk_txnid будет связан с текущей
       * листовой страницей, которая может не измениться при добавлении искомого ключа, так как он больше последнего
       * на этой странице и может быть добавлен в следующую страницу справа. Такое несоответствие может стать причиной
       * пропуска изменений и/или выдачи неверного результата. */
      trunk_txnid = mp->txnid;
    goto not_found;
  }

  trunk_txnid = mp->txnid;
  if (unlikely(node_flags(sfr.node) & N_DUP)) {
    /* TODO: It is possible to implement support for multivalues, but need to think through the usage scenarios. */
    err = MDBX_EMULTIVAL;
    return cache_error(LOG_IFERR(err));
  }

  err = node_read(&cx.outer, sfr.node, data, mp);
  MPROBE_FAULT(cache_node_read_err, err);
  if (unlikely(err != MDBX_SUCCESS))
    return cache_error(LOG_IFERR(err));

  if (trunk_txnid > committed_snapshot_txnid) {
    tASSERT0(txn, trunk_txnid > entry->last_confirmed_txnid && trunk_txnid > entry->trunk_txnid.weak);
    return cache_result(MDBX_SUCCESS, MDBX_CACHE_DIRTY);
  }

  tASSERT0(txn, is_inside_dxb_and_commited(txn, data->iov_base));
  tASSERT0(txn, trunk_txnid <= committed_snapshot_txnid && trunk_txnid > entry->last_confirmed_txnid &&
                    trunk_txnid > entry->trunk_txnid.weak);
  entry->offset.weak = ptr_dist(data->iov_base, txn->env->dxb_mmap.base);
  entry->length.weak = (uint32_t)data->iov_len;
  entry->trunk_txnid.weak = trunk_txnid;
  entry->last_confirmed_txnid = committed_snapshot_txnid;
  return cache_result(MDBX_SUCCESS, MDBX_CACHE_REFRESHED);
}

/*----------------------------------------------------------------------------*/

__hot MDBX_cache_result_t mdbx_cache_get(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key, MDBX_val *data,
                                         volatile MDBX_cache_entry_t *entry) {

  if (unlikely(!key || !data || !entry))
    return cache_error(LOG_IFERR(MDBX_EINVAL));

  /* The starting snapshot is taken field-by-field (relaxed for the fields,
   * acquire for the marker's safe64_read) instead of the former volatile
   * copy of the whole structure: the fields are atomic words, and only their
   * coherent snapshots pass the guard below. The consumer edge of the
   * publication (the acquire field-re-reads pairing with the writer's
   * release-stores) is closed by the re-reads inside the loop, the lemma
   * `@anchor:cache-entry-seqlock-publication`
   * (docs/engineering/libmdbx-invariants/lemma-cache-entry-seqlock-publication.md) states the composition. */
  MDBX_cache_entry_t local;
  local.last_confirmed_txnid = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
  local.trunk_txnid.weak = atomic_load64(&entry->trunk_txnid, mo_Relaxed);
  local.offset.weak = atomic_load_size(&entry->offset, mo_Relaxed);
  local.length.weak = atomic_load32(&entry->length, mo_Relaxed);
  while (true) {
    MDBX_cache_entry_t again;
    again.last_confirmed_txnid = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
    if (unlikely(again.last_confirmed_txnid > MAX_TXNID)) {
#if MDBX_DEBUG > 0
      return cache_fallback(txn, dbi, key, data, MDBX_CACHE_RACE);
#else
      atomic_yield();
      again.last_confirmed_txnid = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
      if (unlikely(again.last_confirmed_txnid > MAX_TXNID)) {
        atomic_yield();
        atomic_yield();
        again.last_confirmed_txnid = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
        if (unlikely(again.last_confirmed_txnid > MAX_TXNID)) {
          atomic_yield();
          atomic_yield();
          atomic_yield();
          again.last_confirmed_txnid = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
          if (unlikely(again.last_confirmed_txnid > MAX_TXNID))
            return cache_fallback(txn, dbi, key, data, MDBX_CACHE_RACE);
        }
      }
#endif /* MDBX_DEBUG */
    }

    /* The acquire field-re-reads pair with the writer's release-stores of
     * the same fields: a fresh value seen here orders the writer's preceding
     * marker stores (the poison and everything older) before the final
     * marker re-read below, so a coherent-but-stale marker cannot pass
     * together with fresh fields. */
    again.trunk_txnid.weak = atomic_load64(&entry->trunk_txnid, mo_AcquireRelease);
    again.offset.weak = atomic_load_size(&entry->offset, mo_AcquireRelease);
    again.length.weak = atomic_load32(&entry->length, mo_AcquireRelease);
    if (likely(local.last_confirmed_txnid == again.last_confirmed_txnid &&
               local.trunk_txnid.weak == again.trunk_txnid.weak && local.offset.weak == again.offset.weak &&
               local.length.weak == again.length.weak &&
               local.last_confirmed_txnid == safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid)))
      break;

    local = again;
    atomic_yield();
  }

  MDBX_cache_result_t result = cache_get(txn, dbi, key, data, &local);
  if (result.status > MDBX_CACHE_HIT) {
    tASSERT0(txn, local.last_confirmed_txnid < MAX_TXNID && local.trunk_txnid.weak <= local.last_confirmed_txnid &&
                      local.trunk_txnid.weak > 0);
    while (true) {
      const txnid_t snap = safe64_read((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid);
      if (snap >= local.last_confirmed_txnid) {
        result.status = MDBX_CACHE_RACE;
        break;
      }

      if (likely(safe64_reset_compare((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid, snap))) {
        /* The producer side of the publication: the fields go out by
         * release-stores (poisoned trunk_txnid first, then offset/length,
         * then the valid trunk_txnid), and the marker's safe64_write()
         * completes it. The publication fence is not needed here - the
         * release-stores of the fields themselves carry the order, and the
         * marker's store (release on the C11 leg, the internal
         * osal_fence_producer() on the fallback legs) pairs with the
         * consumers' safe64_read(). */
        atomic_store64(&entry->trunk_txnid, 0, mo_AcquireRelease);
        atomic_store_size(&entry->offset, local.offset.weak, mo_AcquireRelease);
        atomic_store32(&entry->length, local.length.weak, mo_AcquireRelease);
        atomic_store64(&entry->trunk_txnid, local.trunk_txnid.weak, mo_AcquireRelease);
        safe64_write((mdbx_atomic_uint64_t *)&entry->last_confirmed_txnid, local.last_confirmed_txnid);
        break;
      }

      atomic_yield();
    }
  }
  return result;
}

__hot MDBX_cache_result_t mdbx_cache_get_SingleThreaded(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key,
                                                        MDBX_val *data, MDBX_cache_entry_t *entry) {
  if (unlikely(!key || !data || !entry))
    return cache_error(LOG_IFERR(MDBX_EINVAL));

  return cache_get(txn, dbi, key, data, entry);
}

#ifndef LIBMDBX_NO_EXPORTS_LEGACY_API

LIBMDBX_API void mdbx_cache_init(MDBX_cache_entry_t *entry) { __inline_mdbx_cache_init(entry); }

#endif /* LIBMDBX_NO_EXPORTS_LEGACY_API */
