/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

static bool cursor_check_samedbi(const MDBX_cursor *left, const MDBX_cursor *right) {
  return left->txn->front_txnid == right->txn->front_txnid && cursor_dbi(left) == cursor_dbi(right);
}

MDBX_cursor *mdbx_cursor_create(void *context) {
  cursor_couple_t *couple = osal_calloc(1, sizeof(cursor_couple_t));
  if (unlikely(!couple))
    return nullptr;

  VALGRIND_MAKE_MEM_UNDEFINED(couple, sizeof(cursor_couple_t));
  couple->outer.signature = cur_signature_ready4dispose;
  couple->outer.next = &couple->outer;
  couple->userctx = context;
  cursor_reset(couple);
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.backup, sizeof(couple->outer.backup));
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.tree, sizeof(couple->outer.tree));
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.clc, sizeof(couple->outer.clc));
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.dbi_state, sizeof(couple->outer.dbi_state));
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.subcur, sizeof(couple->outer.subcur));
  VALGRIND_MAKE_MEM_DEFINED(&couple->outer.txn, sizeof(couple->outer.txn));
  return &couple->outer;
}

static int cursor_rebind(MDBX_txn *txn, MDBX_cursor *mc, MDBX_dbi dbi) {
  /* @anchor: cursor-rebind-free-dbi-eaccess */
  if (unlikely(dbi == FREE_DBI) && ((txn->flags & txn_ro_both) == 0 || txn->parent))
    return LOG_IFERR(MDBX_EACCESS);

  int rc = dbi_check(txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (mc->signature == cur_signature_live) {
    /* dbi_state вместо cursor_dbi(): сравнение эквивалентно, но не выполняет assert на номере
     * dbi-слота. Поэтому перепривязка «утонувшего» курсора (cursor_drowned(), распознаётся в
     * cursor_check(), @anchor: cursor-check-drowned-baddbi) к валидному хендлу отвечает SUCCESS -
     * как разрешает документированный контракт mdbx_cursor_bind(): для такого курсора сравнение
     * всегда ложно, дальше unbind/cursor_init() перепривязывают его, и курсор снова пригоден.
     * Валидность самого dbi проверена dbi_check() выше. */
    if (mc->txn == txn && likely(mc->dbi_state == txn->dbi_state + dbi))
      return MDBX_SUCCESS;
    /* @anchor: cursor-rebind-backup-einval */
    if (unlikely(mc->backup)) /* Cursor from parent transaction */
      return LOG_IFERR(MDBX_EINVAL);
    rc = mdbx_cursor_unbind(mc);
    if (unlikely(rc != MDBX_SUCCESS))
      return (rc == MDBX_BAD_TXN) ? MDBX_EINVAL : rc;
  }
  cASSERT0(mc, mc->next == mc);

  rc = cursor_init(mc, txn, dbi);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  mc->next = txn->cursors[dbi];
  txn->cursors[dbi] = mc;
  txn->flags |= txn_may_have_cursors;
  return MDBX_SUCCESS;
}

int mdbx_cursor_renew(MDBX_txn *txn, MDBX_cursor *mc) {
  if (unlikely(!mc))
    return LOG_IFERR(MDBX_EINVAL);

  if (unlikely(mc->signature != cur_signature_ready4dispose && mc->signature != cur_signature_live)) {
    int rc = (mc->signature == cur_signature_wait4eot) ? MDBX_EINVAL : MDBX_EBADSIGN;
    return LOG_IFERR(rc);
  }

  int rc = check_txn(txn, MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return cursor_rebind(txn, mc, (MDBX_dbi)cursor_dbi_from_clc(mc, txn));
}

int mdbx_cursor_reset(MDBX_cursor *mc) {
  int rc = cursor_check(mc, MDBX_TXN_FINISHED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  cursor_reset((cursor_couple_t *)mc);
  return MDBX_SUCCESS;
}

int mdbx_cursor_bind(MDBX_txn *txn, MDBX_cursor *mc, MDBX_dbi dbi) {
  if (unlikely(!mc))
    return LOG_IFERR(MDBX_EINVAL);

  if (unlikely(mc->signature != cur_signature_ready4dispose && mc->signature != cur_signature_live)) {
    int rc = (mc->signature == cur_signature_wait4eot) ? MDBX_EINVAL : MDBX_EBADSIGN;
    return LOG_IFERR(rc);
  }

  int rc = check_txn(txn, MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return cursor_rebind(txn, mc, dbi);
}

int mdbx_cursor_unbind(MDBX_cursor *mc) {
  if (unlikely(!mc))
    return LOG_IFERR(MDBX_EINVAL);

  if (unlikely(mc->signature != cur_signature_live))
    return (mc->signature == cur_signature_ready4dispose) ? MDBX_SUCCESS : LOG_IFERR(MDBX_EBADSIGN);

  /* @anchor: api-cursor-unbind-backup-todo-einval */
  if (unlikely(mc->backup)) /* Cursor from parent transaction */
    /* TODO: реализовать при переходе на двусвязный список курсоров */
    return LOG_IFERR(MDBX_EINVAL);

  int rc = check_txn(mc->txn, MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD);
  if (unlikely(rc != MDBX_SUCCESS)) {
    /* @anchor: api-cursor-unbind-drowned-baddbi */
    if (rc == MDBX_BAD_TXN && unlikely(cursor_drowned(mc)) && check_txn(mc->txn, MDBX_TXN_FINISHED) == MDBX_SUCCESS)
      /* Транзакция жива, но активна вложенная, а dbi-слот курсора освобождён: ниже цикл
       * «специального случая» зовёт cursor_dbi(), который для «утонувшего» курсора выполняет
       * assert на номере освободившегося слота (и без ассертов читает дикий номер). Отвечаем
       * MDBX_BAD_DBI, как остальные операции такого курсора (cursor_check(),
       * @anchor: cursor-check-drowned-baddbi). */
      return LOG_IFERR(MDBX_BAD_DBI);
    for (const MDBX_txn *txn = mc->txn; rc == MDBX_BAD_TXN && check_txn(txn, MDBX_TXN_FINISHED) == MDBX_SUCCESS;
         txn = txn->nested)
      if (dbi_state(txn, cursor_dbi(mc)) == 0)
        /* специальный случай: курсор прикреплён к родительской транзакции, но соответствующий dbi-дескриптор ещё
         * не использовался во вложенной транзакции, т.е. курсор ещё не импортирован в дочернюю транзакцию и не имеет
         * связанного сохранённого состояния (поэтому mc→backup равен nullptr). */
        rc = MDBX_EINVAL;
    return LOG_IFERR(rc);
  }

  if (unlikely(!mc->txn || mc->txn->signature != txn_signature)) {
    ERROR("Wrong cursor's transaction %p 0x%x", __Wpedantic_format_voidptr(mc->txn), mc->txn ? mc->txn->signature : 0);
    return LOG_IFERR(MDBX_PROBLEM);
  }

  if (mc->next != mc) {
    /* dbi-номер из clc: и для обычного курсора это его слот, а для «утонувшего» - единственный
     * способ, ибо cursor_dbi() выполняет assert (см. cursor_drowned(),
     * @anchor: cursor-check-drowned-baddbi), - как в mdbx_cursor_renew(). */
    const size_t dbi = cursor_dbi_from_clc(mc, mc->txn);
    cASSERT0(mc, dbi < mc->txn->n_dbi);
    cASSERT0(mc, &mc->txn->env->kvs[dbi].clc == mc->clc);
    if (dbi < mc->txn->n_dbi) {
      MDBX_cursor **prev = &mc->txn->cursors[dbi];
      while (/* *prev && */ *prev != mc) {
        ENSURE_OBJ(mc, (*prev)->signature == cur_signature_live || (*prev)->signature == cur_signature_wait4eot);
        prev = &(*prev)->next;
      }
      cASSERT0(mc, *prev == mc);
      *prev = mc->next;
    }
    mc->next = mc;
  }
  cursor_drown((cursor_couple_t *)mc);
  mc->signature = cur_signature_ready4dispose;
  return MDBX_SUCCESS;
}

int mdbx_cursor_open(MDBX_txn *txn, MDBX_dbi dbi, MDBX_cursor **ret) {
  if (unlikely(!ret))
    return LOG_IFERR(MDBX_EINVAL);
  *ret = nullptr;

  MDBX_cursor *const mc = mdbx_cursor_create(nullptr);
  if (unlikely(!mc))
    return LOG_IFERR(MDBX_ENOMEM);

  int rc = mdbx_cursor_bind(txn, mc, dbi);
  if (unlikely(rc != MDBX_SUCCESS)) {
    mdbx_cursor_close(mc);
    return LOG_IFERR(rc);
  }

  *ret = mc;
  return MDBX_SUCCESS;
}

void mdbx_cursor_close(MDBX_cursor *cursor) {
  if (likely(cursor)) {
    int err = mdbx_cursor_close2(cursor);
    if (unlikely(err != MDBX_SUCCESS))
      panic_fmt(cursor, "error %d (%s) while closing cursor", err, mdbx_liberr2str(err));
  }
}

int mdbx_cursor_close2(MDBX_cursor *mc) {
  if (unlikely(!mc))
    return LOG_IFERR(MDBX_EINVAL);

  if (mc->signature == cur_signature_ready4dispose) {
    if (unlikely(mc->txn || mc->backup))
      return LOG_IFERR(MDBX_PANIC);
    cursor_drown((cursor_couple_t *)mc);
    mc->signature = 0;
    osal_free(mc);
    return MDBX_SUCCESS;
  }

  if (unlikely(mc->signature != cur_signature_live))
    return LOG_IFERR(MDBX_EBADSIGN);

  MDBX_txn *const txn = mc->txn;
  int rc = check_txn(txn, MDBX_TXN_FINISHED);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (mc->backup) {
    /* Cursor closed before nested txn ends */
    cursor_reset((cursor_couple_t *)mc);
    mc->signature = cur_signature_wait4eot;
    return MDBX_SUCCESS;
  }

  if (mc->next != mc) {
    /* dbi-номер из clc: и для обычного курсора это его слот, а для «утонувшего» - единственный
     * способ, ибо cursor_dbi() выполняет assert (см. cursor_drowned(),
     * @anchor: cursor-check-drowned-baddbi), - как в mdbx_cursor_renew(). */
    const size_t dbi = cursor_dbi_from_clc(mc, mc->txn);
    cASSERT0(mc, dbi < mc->txn->n_dbi);
    cASSERT0(mc, &mc->txn->env->kvs[dbi].clc == mc->clc);
    if (likely(dbi < txn->n_dbi)) {
      MDBX_cursor **prev = &txn->cursors[dbi];
      while (/* *prev && */ *prev != mc) {
        ENSURE_OBJ(txn, (*prev)->signature == cur_signature_live || (*prev)->signature == cur_signature_wait4eot);
        prev = &(*prev)->next;
      }
      tASSERT0(txn, *prev == mc);
      *prev = mc->next;
    }
    mc->next = mc;
  }
  cursor_drown((cursor_couple_t *)mc);
  mc->signature = 0;
  osal_free(mc);
  return MDBX_SUCCESS;
}

int mdbx_cursor_copy(const MDBX_cursor *src, MDBX_cursor *dest) {
  if (unlikely(src == dest))
    return LOG_IFERR(MDBX_EINVAL);
  int rc = cursor_check(src, MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  rc = mdbx_cursor_bind(src->txn, dest, (MDBX_dbi)cursor_dbi(src));
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  cursor_cpstk(src, dest);
  if (src->subcur) {
    dest->subcur->nested_tree = src->subcur->nested_tree;
    dest->subcur->cursor.tree = &dest->subcur->nested_tree;
    cursor_cpstk(&src->subcur->cursor, &dest->subcur->cursor);
  }
  return MDBX_SUCCESS;
}

int mdbx_txn_release_all_cursors_ex(const MDBX_txn *txn, bool unbind, size_t *count) {
  int rc = check_txn(txn, MDBX_TXN_FINISHED | MDBX_TXN_HAS_CHILD);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  size_t n = 0;
  do {
    TXN_FOREACH_DBI_FROM(txn, i, MAIN_DBI) {
      MDBX_cursor *mc = txn->cursors[i], *next = nullptr;
      if (mc) {
        txn->cursors[i] = nullptr;
        do {
          next = mc->next;
          if (mc->signature == cur_signature_live) {
            mc->signature = cur_signature_wait4eot;
            cursor_drown((cursor_couple_t *)mc);
          } else
            ENSURE(mc->signature == cur_signature_wait4eot);
          if (mc->backup) {
            MDBX_cursor *bk = mc->backup;
            mc->next = bk->next;
            mc->backup = bk->backup;
            bk->backup = nullptr;
            bk->signature = 0;
            osal_free(bk);
          } else {
            mc->signature = cur_signature_ready4dispose;
            mc->next = mc;
            ++n;
            if (!unbind) {
              mc->signature = 0;
              osal_free(mc);
            }
          }
        } while ((mc = next) != nullptr);
      }
    }
    txn = txn->parent;
  } while (txn);

  if (count)
    *count = n;
  return MDBX_SUCCESS;
}

int mdbx_cursor_compare(const MDBX_cursor *l, const MDBX_cursor *r, bool ignore_multival) {
  const int incomparable = 1 << 15;
  ASSERT(incomparable == INT16_MAX + 1);
  if (unlikely(!l))
    return r ? -incomparable * 9 : 0;
  else if (unlikely(!r))
    return incomparable * 9;

  const int l_pure_rc = cursor_check_pure(l);
  const int r_pure_rc = cursor_check_pure(r);
  if (unlikely(l_pure_rc != MDBX_SUCCESS))
    return (r_pure_rc == MDBX_SUCCESS) ? -incomparable * 8 : 0;
  else if (unlikely(r_pure_rc != MDBX_SUCCESS))
    return incomparable * 8;

  if (unlikely(l->clc != r->clc)) {
    if (l->txn->env != r->txn->env)
      return (l->txn->env > r->txn->env) ? incomparable * 7 : -incomparable * 7;
    if (l->txn->front_txnid != r->txn->front_txnid)
      return (l->txn->front_txnid > r->txn->front_txnid) ? incomparable * 6 : -incomparable * 6;
    return (l->clc > r->clc) ? incomparable * 5 : -incomparable * 5;
  }
  ASSERT(cursor_dbi(l) == cursor_dbi(r));

  int diff = is_pointed(l) - is_pointed(r);
  if (unlikely(diff))
    return (diff > 0) ? incomparable * 4 : -incomparable * 4;
  if (unlikely(!is_pointed(l)))
    return 0;

  intptr_t detent = (l->top <= r->top) ? l->top : r->top;
  for (intptr_t i = 0; i <= detent; ++i) {
    diff = l->ki[i] - r->ki[i];
    if (diff)
      return diff;
  }
  if (unlikely(l->top != r->top))
    return (l->top > r->top) ? incomparable * 3 : -incomparable * 3;

  ASSERT((l->subcur != nullptr) == (r->subcur != nullptr));
  if (unlikely((l->subcur != nullptr) != (r->subcur != nullptr)))
    return l->subcur ? incomparable * 2 : -incomparable * 2;
  if (ignore_multival || !l->subcur)
    return 0;

  if (is_pointed(&l->subcur->cursor)) {
    const page_t *mp = l->pg[l->top];
    const node_t *node = page_node(mp, l->ki[l->top]);
    ASSERT(node_flags(node) & N_DUP);
  }
  if (is_pointed(&r->subcur->cursor)) {
    const page_t *mp = r->pg[r->top];
    const node_t *node = page_node(mp, r->ki[r->top]);
    ASSERT(node_flags(node) & N_DUP);
  }

  l = &l->subcur->cursor;
  r = &r->subcur->cursor;
  diff = is_pointed(l) - is_pointed(r);
  if (unlikely(diff))
    return (diff > 0) ? incomparable * 2 : -incomparable * 2;
  if (unlikely(!is_pointed(l)))
    return 0;

  detent = (l->top <= r->top) ? l->top : r->top;
  for (intptr_t i = 0; i <= detent; ++i) {
    diff = l->ki[i] - r->ki[i];
    if (diff)
      return diff;
  }
  if (unlikely(l->top != r->top))
    return (l->top > r->top) ? incomparable : -incomparable;

  return (l->flags & z_eof_hard) - (r->flags & z_eof_hard);
}

int mdbx_cursor_count_ex(const MDBX_cursor *mc, size_t *count, MDBX_stat *ns, size_t bytes) {
  int rc = cursor_check_ro(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (ns) {
    const size_t size_before_modtxnid = offsetof(MDBX_stat, ms_mod_txnid);
    if (unlikely(bytes != sizeof(MDBX_stat)) && bytes != size_before_modtxnid)
      return LOG_IFERR(MDBX_EINVAL);
    memset(ns, 0, bytes);
  }

  size_t nvals = 0;
  if (is_filled(mc)) {
    nvals = 1;
    if (!inner_hollow(mc)) {
      const page_t *mp = mc->pg[mc->top];
      const node_t *node = page_node(mp, mc->ki[mc->top]);
      cASSERT0(mc, node_flags(node) & N_DUP);
      const tree_t *nt = &mc->subcur->nested_tree;
      nvals = unlikely(nt->items > PTRDIFF_MAX) ? PTRDIFF_MAX : (size_t)nt->items;
      if (ns) {
        ns->ms_psize = (unsigned)node_ds(node);
        if (node_flags(node) & N_TREE) {
          ns->ms_psize = mc->txn->env->ps;
          ns->ms_depth = nt->height;
          ns->ms_branch_pages = nt->branch_pages;
        }
        cASSERT0(mc, nt->large_pages == 0);
        ns->ms_leaf_pages = nt->leaf_pages;
        ns->ms_entries = nt->items;
        if (likely(bytes >= offsetof(MDBX_stat, ms_mod_txnid) + sizeof(ns->ms_mod_txnid)))
          ns->ms_mod_txnid = nt->mod_txnid;
      }
    }
  }

  if (likely(count))
    *count = nvals;

  return MDBX_SUCCESS;
}

int mdbx_cursor_count(const MDBX_cursor *mc, size_t *count) {
  if (unlikely(count == nullptr))
    return LOG_IFERR(MDBX_EINVAL);

  return mdbx_cursor_count_ex(mc, count, nullptr, 0);
}

int mdbx_cursor_on_first(const MDBX_cursor *mc) {
  int rc = cursor_check_pure(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return cursor_on_first(mc);
}

int mdbx_cursor_on_first_dup(const MDBX_cursor *mc) {
  int rc = cursor_check_pure(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return (is_filled(mc) && mc->subcur) ? cursor_on_first(&mc->subcur->cursor) : MDBX_RESULT_TRUE;
}

int mdbx_cursor_on_last(const MDBX_cursor *mc) {
  int rc = cursor_check_pure(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return cursor_on_last(mc);
}

int mdbx_cursor_on_last_dup(const MDBX_cursor *mc) {
  int rc = cursor_check_pure(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return (is_filled(mc) && mc->subcur) ? cursor_on_last(&mc->subcur->cursor) : MDBX_RESULT_TRUE;
}

int mdbx_cursor_eof(const MDBX_cursor *mc) {
  int rc = cursor_check_pure(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return is_eof(mc) ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE;
}

int mdbx_cursor_get(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data, MDBX_cursor_op op) {
  int rc = cursor_check_ro(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return LOG_IFERR(cursor_ops(mc, key, data, op));
}

__hot static int scan_continue(MDBX_cursor *mc, MDBX_predicate_func predicate, void *context, void *arg, MDBX_val *key,
                               MDBX_val *value, MDBX_cursor_op turn_op) {
  int rc;
  switch (turn_op) {
  case MDBX_NEXT:
  case MDBX_NEXT_DUP:
  case MDBX_NEXT_NODUP:
    for (;;) {
      /* @anchor: api-cursor-scan-predicate-return */
      rc = predicate(context, key, value, arg);
      if (rc != MDBX_RESULT_FALSE)
        return rc;
      rc = outer_next(mc, key, value, turn_op);
      if (unlikely(rc != MDBX_SUCCESS)) {
        /* The z_eof_hard flag of a failed next-op is internal state and must not be exposed to outer code,
         * exactly as cursor_ops() and mdbx_cursor_bunch_delete() clear it: the cursor stays positioned on
         * the last element, but with the flag the subsequent mdbx_cursor_del() refused with MDBX_ENODATA
         * and MDBX_PREV returned the last record again (issue
         * https://github.com/Mithril-mine/libmdbx-devel/issues/707). */
        eof_hard_clear(mc);
        return (rc == MDBX_NOTFOUND || rc == MDBX_ENODATA) ? MDBX_RESULT_FALSE : rc;
      }
    }

  case MDBX_PREV:
  case MDBX_PREV_DUP:
  case MDBX_PREV_NODUP:
    for (;;) {
      rc = predicate(context, key, value, arg);
      if (rc != MDBX_RESULT_FALSE)
        return rc;
      rc = outer_prev(mc, key, value, turn_op);
      if (unlikely(rc != MDBX_SUCCESS))
        return (rc == MDBX_NOTFOUND || rc == MDBX_ENODATA) ? MDBX_RESULT_FALSE : rc;
    }

  default:
    for (;;) {
      rc = predicate(context, key, value, arg);
      if (rc != MDBX_RESULT_FALSE)
        return rc;
      rc = cursor_ops(mc, key, value, turn_op);
      if (unlikely(rc != MDBX_SUCCESS))
        return (rc == MDBX_NOTFOUND) ? MDBX_RESULT_FALSE : rc;
    }
  }
}

int mdbx_cursor_scan(MDBX_cursor *mc, MDBX_predicate_func predicate, void *context, MDBX_cursor_op start_op,
                     MDBX_cursor_op turn_op, void *arg) {
  if (unlikely(!predicate))
    return LOG_IFERR(MDBX_EINVAL);

  const unsigned valid_start_mask = 1 << MDBX_FIRST | 1 << MDBX_FIRST_DUP | 1 << MDBX_LAST | 1 << MDBX_LAST_DUP |
                                    1 << MDBX_GET_CURRENT | 1 << MDBX_GET_MULTIPLE;
  if (unlikely(start_op > 30 || ((1 << start_op) & valid_start_mask) == 0))
    return LOG_IFERR(MDBX_EINVAL);

  const unsigned valid_turn_mask = 1 << MDBX_NEXT | 1 << MDBX_NEXT_DUP | 1 << MDBX_NEXT_NODUP | 1 << MDBX_PREV |
                                   1 << MDBX_PREV_DUP | 1 << MDBX_PREV_NODUP | 1 << MDBX_NEXT_MULTIPLE |
                                   1 << MDBX_PREV_MULTIPLE;
  if (unlikely(turn_op > 30 || ((1 << turn_op) & valid_turn_mask) == 0))
    return LOG_IFERR(MDBX_EINVAL);

  MDBX_val key = {nullptr, 0}, value = {nullptr, 0};
  int rc = mdbx_cursor_get(mc, &key, &value, start_op);
  if (unlikely(rc != MDBX_SUCCESS))
    return (rc == MDBX_NOTFOUND) ? MDBX_RESULT_FALSE : LOG_IFERR(rc);
  return LOG_IFERR(scan_continue(mc, predicate, context, arg, &key, &value, turn_op));
}

int mdbx_cursor_scan_from(MDBX_cursor *mc, MDBX_predicate_func predicate, void *context, MDBX_cursor_op from_op,
                          MDBX_val *key, MDBX_val *value, MDBX_cursor_op turn_op, void *arg) {
  if (unlikely(!predicate || !key))
    return LOG_IFERR(MDBX_EINVAL);

  const unsigned valid_start_mask = 1 << MDBX_GET_BOTH | 1 << MDBX_GET_BOTH_RANGE | 1 << MDBX_SET_KEY |
                                    1 << MDBX_GET_MULTIPLE | 1 << MDBX_SET_LOWERBOUND | 1 << MDBX_SET_UPPERBOUND;
  if (unlikely(from_op < MDBX_TO_KEY_LESSER_THAN && ((1 << from_op) & valid_start_mask) == 0))
    return LOG_IFERR(MDBX_EINVAL);

  const unsigned valid_turn_mask = 1 << MDBX_NEXT | 1 << MDBX_NEXT_DUP | 1 << MDBX_NEXT_NODUP | 1 << MDBX_PREV |
                                   1 << MDBX_PREV_DUP | 1 << MDBX_PREV_NODUP | 1 << MDBX_NEXT_MULTIPLE |
                                   1 << MDBX_PREV_MULTIPLE;
  if (unlikely(turn_op > 30 || ((1 << turn_op) & valid_turn_mask) == 0))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = mdbx_cursor_get(mc, key, value, from_op);
  if (unlikely(rc == MDBX_NOTFOUND))
    return MDBX_RESULT_FALSE;
  if (unlikely(MDBX_IS_ERROR(rc)))
    return LOG_IFERR(rc);

  cASSERT0(mc, key != nullptr);
  MDBX_val stub;
  if (!value) {
    value = &stub;
    rc = cursor_ops(mc, key, value, MDBX_GET_CURRENT);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }
  return LOG_IFERR(scan_continue(mc, predicate, context, arg, key, value, turn_op));
}

int mdbx_cursor_get_batch(MDBX_cursor *mc, size_t *count, MDBX_val *pairs, size_t limit, MDBX_cursor_op op) {
  if (unlikely(!count))
    return LOG_IFERR(MDBX_EINVAL);

  *count = 0;
  /* `limit` counts MDBX_val slots and one key-value pair occupies two slots,
   * so a buffer smaller than two items cannot hold a pair. */
  if (unlikely(limit < 2 || limit > INTPTR_MAX - 2))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = cursor_check_ro(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(mc->subcur))
    return LOG_IFERR(MDBX_INCOMPATIBLE) /* must be a non-dupsort table */;

  switch (op) {
  case MDBX_NEXT:
    if (unlikely(is_eof(mc)))
      return LOG_IFERR(is_pointed(mc) ? MDBX_NOTFOUND : MDBX_ENODATA);
    break;

  case MDBX_FIRST:
    /* always rewind, also a cursor that is already positioned */
    rc = outer_first(mc, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    break;

  default:
    DEBUG("unhandled/unimplemented cursor operation %u", op);
    return LOG_IFERR(MDBX_EINVAL);
  }

  /* @anchor: api-cursor-get-batch-eof */
  const page_t *mp = mc->pg[mc->top];
  size_t nkeys = page_numkeys(mp);
  size_t ki = mc->ki[mc->top];
  size_t n = 0;
  while (n + 2 <= limit) {
    cASSERT0(mc, ki < nkeys);
    if (unlikely(ki >= nkeys))
      goto sibling;

    const node_t *leaf = page_node(mp, ki);
    pairs[n] = get_key(leaf);
    rc = node_read(mc, leaf, &pairs[n + 1], mp);
    if (unlikely(rc != MDBX_SUCCESS))
      goto bailout;

    n += 2;
    if (++ki == nkeys) {
    sibling:
      rc = cursor_sibling_right(mc);
      if (rc != MDBX_SUCCESS) {
        if (rc == MDBX_NOTFOUND)
          rc = MDBX_RESULT_TRUE;
        goto bailout;
      }

      mp = mc->pg[mc->top];
      DEBUG("next page is %" PRIaPGNO ", key index %u", mp->pgno, mc->ki[mc->top]);
      if (!MDBX_DISABLE_VALIDATION && unlikely(!check_leaf_type(mc, mp))) {
        ERROR("unexpected leaf-page #%" PRIaPGNO " type 0x%x seen by cursor", mp->pgno, mp->flags);
        rc = MDBX_CORRUPTED;
        goto bailout;
      }
      nkeys = page_numkeys(mp);
      ki = 0;
    }
  }
  mc->ki[mc->top] = (indx_t)ki;

bailout:
  *count = n;
  return LOG_IFERR(rc);
}

/*----------------------------------------------------------------------------*/

int mdbx_cursor_set_userctx(MDBX_cursor *mc, void *ctx) {
  int rc = cursor_check(mc, 0);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  cursor_couple_t *couple = container_of(mc, cursor_couple_t, outer);
  couple->userctx = ctx;
  return MDBX_SUCCESS;
}

void *mdbx_cursor_get_userctx(const MDBX_cursor *mc) {
  if (unlikely(!mc))
    return nullptr;

  if (unlikely(mc->signature != cur_signature_ready4dispose && mc->signature != cur_signature_live))
    return nullptr;

  cursor_couple_t *couple = container_of(mc, cursor_couple_t, outer);
  return couple->userctx;
}

MDBX_txn *mdbx_cursor_txn(const MDBX_cursor *mc) {
  if (unlikely(!mc || mc->signature != cur_signature_live))
    return nullptr;
  MDBX_txn *txn = mc->txn;
  if (unlikely(!txn || txn->signature != txn_signature || (txn->flags & MDBX_TXN_FINISHED)))
    return nullptr;
  return (txn->flags & MDBX_TXN_HAS_CHILD) ? txn->env->txn : txn;
}

MDBX_dbi mdbx_cursor_dbi(const MDBX_cursor *mc) {
  if (unlikely(!mc || mc->signature != cur_signature_live) || unlikely(cursor_drowned(mc)))
    /* Для «утонувшего» курсора cursor_dbi() выполняет assert на номере освобождённого
     * слота, поэтому отвечаем UINT_MAX - как для неживого курсора (cursor_drowned(),
     * @anchor: cursor-check-drowned-baddbi). */
    return UINT_MAX;
  return (MDBX_dbi)cursor_dbi(mc);
}

/*----------------------------------------------------------------------------*/

int mdbx_cursor_put(MDBX_cursor *mc, const MDBX_val *key, MDBX_val *data, MDBX_put_flags_t flags) {
  /* @anchor: api-cursor-put-args-validation */
  if (unlikely(key == nullptr || data == nullptr))
    return LOG_IFERR(MDBX_EINVAL);

  if (unlikely(flags & ~(MDBX_UPSERT | MDBX_NOOVERWRITE | MDBX_NODUPDATA | MDBX_CURRENT | MDBX_ALLDUPS | MDBX_RESERVE |
                         MDBX_APPEND | MDBX_APPENDDUP | MDBX_MULTIPLE)))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = cursor_check_rw(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely(flags & MDBX_MULTIPLE)) {
    rc = cursor_check_multiple(mc, key, data, flags);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  /* @anchor: api-cursor-reserve-incompatible */
  if (flags & MDBX_RESERVE) {
    if (unlikely(mc->tree->flags & (MDBX_DUPSORT | MDBX_REVERSEDUP | MDBX_INTEGERDUP | MDBX_DUPFIXED)))
      return LOG_IFERR(MDBX_INCOMPATIBLE);
    data->iov_base = nullptr;
  }

  return LOG_IFERR(cursor_put_checklen(mc, key, data, flags));
}

int mdbx_cursor_del(MDBX_cursor *mc, MDBX_put_flags_t flags) {
  if (unlikely(flags & ~(MDBX_CURRENT | MDBX_NODUPDATA | MDBX_ALLDUPS)))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = cursor_check_rw(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  return LOG_IFERR(cursor_del(mc, flags));
}

__cold int mdbx_cursor_ignord(MDBX_cursor *mc) {
  int rc = cursor_check(mc, 0);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  mc->checking |= z_ignord;
  if (mc->subcur)
    mc->subcur->cursor.checking |= z_ignord;

  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static MDBX_cursor *get_axe(MDBX_cursor *mc, cursor_couple_t *couple) {
  MDBX_cursor *axe = cursor_clone_complete(mc, couple);
  axe->next = axe->txn->cursors[cursor_dbi(axe)];
  axe->txn->cursors[cursor_dbi(axe)] = axe;
  return axe;
}

/* The admission of the cut APIs. Each action acts on the record of its own
 * scope and is refused with MDBX_ENODATA when the cursor has none:
 *
 *  - the two record deletes of mdbx_cursor_bunch_delete() reach cursor_del()
 *    unadmitted: it answers the edge states as mdbx_cursor_del() does, and
 *    DELETE_WHOLE needs no record;
 *  - the four *_CURRENT_MULTIVAL_BEFORE/AFTER_* need a value of the key
 *    under the cursor (cut_position_current(mc, true));
 *  - the four *_BEFORE/AFTER_* and both endpoints of
 *    mdbx_cursor_delete_range() need the record of the table that
 *    MDBX_GET_CURRENT answers (cut_position_current(mc, false)).
 *
 * The actions of the last two groups are cut by tree_cutoff_range(), which
 * requires filled plain cursors: a deferred or eof state reaching it trips
 * the invariant asserts of the assert-enabled builds and cuts wrong records
 * on the release ones (issues <https://github.com/Mithril-mine/libmdbx-devel/issues/503>
 * and <https://github.com/Mithril-mine/libmdbx-devel/issues/670>).
 *
 * The `of_a_key` argument tells the actions that act on a value of the key
 * under the cursor: from the tail of a key whose values a delete consumed,
 * MDBX_GET_CURRENT would answer a record of the next key, and those actions
 * are refused rather than reach it; the actions on a record of the table
 * take the record it answers. The cursor is positioned - the callers check
 * that.
 *
 * Positions the cursor on the record that MDBX_GET_CURRENT answers: consumes
 * the readable deferred states (z_after_delete, the tail-deleted mark of a
 * DUPSORT inner with a following record, the eof-soft park on the last
 * record) and answers MDBX_ENODATA for every state without such a record
 * (poor/fresh, hollow after a failed exact seek, the hard end-of-data parks -
 * past the end and on the record the deletions leave behind, the
 * issue https://github.com/Mithril-mine/libmdbx-devel/issues/691 refused them
 * like the rest of the eof zone - the DUPSORT tail without a following
 * record). */
static int cut_position_current(MDBX_cursor *mc, bool of_a_key) {
  if (has_inner(mc) && unlikely(inner_tail_deleted(&mc->subcur->cursor)) && (of_a_key || cursor_on_last(mc)))
    /* From the tail of the values of a key whose values a delete consumed,
     * MDBX_GET_CURRENT answers a record of the next key: the actions on a
     * value of the key are refused rather than reach that key; without a
     * following record there is nothing to answer for the actions on a
     * record of the table either. A refused cut changes no state. */
    return MDBX_ENODATA;
  /* `data` is not null on purpose: MDBX_GET_CURRENT returns early for a
   * null one, before the refusals of the inner cursor of a DUPSORT table,
   * and would admit its tail again. The cost is one read of the value: for
   * a record with a large one, the header of its large page, which refuses
   * the cut with the engine's code when it is bad. */
  MDBX_val key, data;
  const int rc = cursor_ops(mc, &key, &data, MDBX_GET_CURRENT);
  if (unlikely(rc != MDBX_SUCCESS))
    /* NOTFOUND (the past-the-end slot, the inner past the tail of its
     * dupset) and ENODATA (hollow) mean "no record to act on", the
     * documented bunch/delete_range refusal; the rest is propagated */
    return (rc == MDBX_NOTFOUND || rc == MDBX_ENODATA) ? MDBX_ENODATA : rc;
  /* GET_CURRENT succeeded, so the cursor stands on a real record and both
   * eof flags drop unconditionally: a cursor GET_CURRENT reads through has
   * no use for them, and one it refuses has returned above. The inner is
   * checked for a position, since a poor inner carries z_eof_hard inside
   * z_poor_mark. */
  mc->flags &= ~(z_eof_soft | z_eof_hard);
  if (has_inner(mc)) {
    MDBX_cursor *const inner = &mc->subcur->cursor;
    if (is_pointed(inner))
      inner->flags &= ~(z_eof_soft | z_eof_hard);
  }
  cASSERT0(mc, is_filled(mc));
  return MDBX_SUCCESS;
}

int mdbx_cursor_bunch_delete(MDBX_cursor *mc, MDBX_bunch_action_t action, uint64_t *number_of_affected) {
  if (number_of_affected)
    *number_of_affected = 0;

  int rc = cursor_check_rw(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  if (unlikely((unsigned)action > MDBX_DELETE_WHOLE))
    return LOG_IFERR(MDBX_EINVAL);

  /* Every action but DELETE_WHOLE acts on the record under the cursor; a
   * cursor without one is refused as mdbx_cursor_del() refuses it. */
  if (action != MDBX_DELETE_WHOLE && unlikely(!is_pointed(mc)))
    return LOG_IFERR(MDBX_ENODATA);

  cursor_couple_t couple;
  MDBX_cursor *axe = nullptr;

  const uint64_t save_items = mc->tree->items;
  switch (action) {
  default:
    rc = MDBX_EINVAL;
    break;
  case MDBX_DELETE_CURRENT_VALUE:
    rc = cursor_del(mc, 0);
    break;
  case MDBX_DELETE_CURRENT_MULTIVAL_ALL:
    rc = cursor_del(mc, MDBX_ALLDUPS);
    break;
  case MDBX_DELETE_WHOLE:
    rc = tbl_purge(mc);
    break;

  case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING:
  case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING:
    rc = cut_position_current(mc, true);
    if (unlikely(rc != MDBX_SUCCESS))
      break;
    axe = get_axe(mc, &couple);
    if (inner_pointed(axe)) {
      rc = inner_first(&axe->subcur->cursor, nullptr);
      if (rc != MDBX_SUCCESS) {
        rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
        break;
      }
    }
    rc = tree_cutoff_range(axe, mc, action == MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING);
    break;

  case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING:
  case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING:
    rc = cut_position_current(mc, true);
    if (unlikely(rc != MDBX_SUCCESS))
      break;
    if (action == MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING) {
      rc = outer_next(mc, nullptr, nullptr, MDBX_NEXT_DUP);
      if (rc != MDBX_SUCCESS) {
        /* Nothing follows the current value. The failed step leaves the
         * cursor on the last value of the dupset marked z_eof_hard, the
         * internal state that cursor_ops() clears after every failed
         * next-op. Left in place, the mark made the next mdbx_cursor_del()
         * refuse with MDBX_ENODATA and MDBX_PREV answer the current value
         * again, instead of the one before it (the class of
         * https://github.com/Mithril-mine/libmdbx-devel/issues/707, here
         * https://github.com/Mithril-mine/libmdbx-devel/issues/814). The
         * cursor stays on its record with z_eof_soft, as MDBX_LAST_DUP
         * leaves it. The same after the MDBX_NEXT step of
         * DELETE_AFTER_EXCLUDING below. */
        eof_hard_clear(mc);
        rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
        break;
      }
    }
    axe = get_axe(mc, &couple);
    if (inner_pointed(mc)) {
      rc = inner_last(&mc->subcur->cursor, nullptr);
      if (rc != MDBX_SUCCESS) {
        rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
        break;
      }
    }
    rc = tree_cutoff_range(axe, mc, true);
    break;

  case MDBX_DELETE_BEFORE_INCLUDING:
  case MDBX_DELETE_BEFORE_EXCLUDING:
    rc = cut_position_current(mc, false);
    if (unlikely(rc != MDBX_SUCCESS))
      break;
    axe = get_axe(mc, &couple);
    /* move mc to the begin of range for deletion */
    rc = outer_first(axe, nullptr, nullptr);
    if (rc != MDBX_SUCCESS) {
      rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
      break;
    }
    rc = tree_cutoff_range(axe, mc, action == MDBX_DELETE_BEFORE_INCLUDING);
    break;

  case MDBX_DELETE_AFTER_EXCLUDING:
  case MDBX_DELETE_AFTER_INCLUDING:
    rc = cut_position_current(mc, false);
    if (unlikely(rc != MDBX_SUCCESS))
      break;
    if (action == MDBX_DELETE_AFTER_EXCLUDING) {
      rc = outer_next(mc, nullptr, nullptr, MDBX_NEXT);
      if (rc != MDBX_SUCCESS) {
        eof_hard_clear(mc);
        rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
        break;
      }
    }
    axe = get_axe(mc, &couple);
    /* move mc to the end of range for deletion */
    rc = outer_last(mc, nullptr, nullptr);
    if (rc != MDBX_SUCCESS) {
      rc = (rc == MDBX_NOTFOUND) ? MDBX_SUCCESS : rc;
      break;
    }
    rc = tree_cutoff_range(axe, mc, true);
    break;
  }

  if (axe)
    /* No another cursors could be inserted after the axe, so we can just update the head. */
    axe->txn->cursors[cursor_dbi(axe)] = axe->next;
  if (unlikely(MDBX_IS_ERROR(rc) && save_items != mc->tree->items))
    /* A cut cannot be undone once a record is deleted, so the transaction
     * must not be committed. The count of the table follows every deletion
     * of the cut (INV-CUT-COUNT of docs/engineering/libmdbx-invariants/verification-catalog.md),
     * so an error that returns with the count changed has deleted a record.
     * The range actions are marked by tree_cutoff_range(), which compares
     * the same way; here it is for the two actions of cursor_del(). */
    mc->txn->flags |= MDBX_TXN_ERROR;
  if (number_of_affected)
    *number_of_affected = save_items - mc->tree->items;

  return LOG_IFERR(rc);
}

int mdbx_cursor_delete_range(MDBX_cursor *begin, MDBX_cursor *end, bool end_including, uint64_t *number_of_affected) {
  if (number_of_affected)
    *number_of_affected = 0;
  if (unlikely(!begin && !end))
    return LOG_IFERR(MDBX_EINVAL);

  int rc;
  if (begin) {
    rc = cursor_check_rw(begin);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(begin)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (end) {
    rc = cursor_check_rw(end);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(end)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (begin && end && unlikely(!cursor_check_samedbi(begin, end)))
    return LOG_IFERR(MDBX_EINVAL);

  /* Both endpoints are admitted before either one is consumed. The
   * admission (cut_position_current()) moves a cursor in a deferred state
   * onto the record MDBX_GET_CURRENT answers, and a refused cut must change
   * no position of the caller's cursors: so each one is tried on a clone,
   * and the caller's cursors are consumed only when both have a record. */
  if (begin && end) {
    cursor_couple_t probe;
    rc = cut_position_current(cursor_clone_complete(begin, &probe), false);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    rc = cut_position_current(cursor_clone_complete(end, &probe), false);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }
  if (begin) {
    rc = cut_position_current(begin, false);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }
  if (end) {
    rc = cut_position_current(end, false);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  cursor_couple_t couple;
  if (!begin) {
    begin = cursor_clone_complete(end, &couple);
    rc = outer_first(begin, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    couple.outer.next = begin->txn->cursors[cursor_dbi(begin)];
    begin->txn->cursors[cursor_dbi(begin)] = &couple.outer;
  }

  if (!end) {
    end = cursor_clone_complete(begin, &couple);
    rc = outer_last(end, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    couple.outer.next = end->txn->cursors[cursor_dbi(end)];
    end->txn->cursors[cursor_dbi(end)] = &couple.outer;
  }

  const uint64_t save_items = begin->tree->items;
  rc = tree_cutoff_range(begin, end, !!end_including);
  if (number_of_affected)
    *number_of_affected = save_items - begin->tree->items;

  /* No other cursors could have been inserted after couple.outer.
   * So we can just check the head to determine if couple.outer has been added, and then just update it.
   *
   * There is no UB associated with accessing uninitialized data, since only the couple.outer address is used for
   * comparison, and couple.outer.next is read only when there is equality, which can only happen when couple.outer has
   * been initialized and added to the head of the linked list. However, Coverity may issue a false-positive warning,
   * which coverity[UNINIT] has been added to suppress it. */
  if (begin->txn->cursors[cursor_dbi(begin)] == &couple.outer)
    /* coverity[UNINIT] */
    couple.outer.txn->cursors[cursor_dbi(begin)] = couple.outer.next;

  return LOG_IFERR(rc);
}

int mdbx_cursor_distribute(const MDBX_cursor *begin, const MDBX_cursor *end, MDBX_cursor **array, intptr_t array_size,
                           unsigned deepness) {
  if (unlikely(!begin && !end))
    return LOG_IFERR(MDBX_EINVAL);
  if (unlikely(!array || array_size < 1))
    return LOG_IFERR(MDBX_EINVAL);

  int rc;
  if (begin) {
    rc = cursor_check_ro(begin);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(begin)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (end) {
    rc = cursor_check_ro(end);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(end)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (begin && end && unlikely(!cursor_check_samedbi(begin, end)))
    return LOG_IFERR(MDBX_EINVAL);

  const MDBX_cursor *ref = begin ? begin : end;
  MDBX_cursor *iter = nullptr;
  bool end_in_array = false;
  for (intptr_t i = 0; i < array_size; ++i) {
    MDBX_cursor *const item = array[i];
    if (unlikely(item == nullptr))
      return MDBX_EINVAL;
    if (item == end)
      /* `end` is a caller's cursor and will be scribbled by the distribution
       * writes below, so it must be cloned and the caller's kept intact */
      end_in_array = true;
    if (item != begin && item != end) {
      rc = cursor_check_pure(item);
      if (unlikely(rc != MDBX_SUCCESS))
        return LOG_IFERR(rc);
      if (unlikely(!cursor_check_samedbi(item, ref)))
        return LOG_IFERR(MDBX_EINVAL);
      /* using the last cursor from array, excluding begin and end */
      iter = item;
    }
  }
  if (unlikely(!iter))
    /* the cursors array is empty or contains no cursors other than begin and end */
    return LOG_IFERR(MDBX_EINVAL);

  cursor_couple_t couple, end_couple;
  bool begin_borrowed_couple = false;
  if (!begin) {
    begin = cursor_clone_complete(end, &couple);
    begin_borrowed_couple = true;
    rc = outer_first((MDBX_cursor *)begin, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  if (!end) {
    ASSERT(!begin_borrowed_couple);
    end = cursor_clone_complete(begin, &couple);
    rc = outer_last((MDBX_cursor *)end, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  } else if (end_in_array) {
    /* the caller's `end` cursor is one of the array elements and must survive
     * the distribution; clone it so the original stays untouched */
    end = cursor_clone_complete(end, begin_borrowed_couple ? &end_couple : &couple);
  }

  rc = cursor_distribute(begin, end, array, array_size, (deepness < CURSOR_STACK_SIZE) ? deepness : CURSOR_STACK_SIZE);
  return LOG_IFERR(rc);
}

int mdbx_cursor_scroll(MDBX_cursor *mc, intptr_t amount, unsigned deepness) {
  int rc = cursor_check_ro(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);
  if (unlikely(!is_pointed(mc)))
    return LOG_IFERR(MDBX_ENODATA);

  if (amount > 0)
    rc = cursor_scroll_forward(mc, amount, (deepness < CURSOR_STACK_SIZE) ? deepness : CURSOR_STACK_SIZE);
  else if (amount < 0)
    /* negating INTPTR_MIN would overflow (UB); clamping the magnitude only
     * turns the request into "scroll as far back as possible" */
    rc = cursor_scroll_backward(mc, (amount == INTPTR_MIN) ? INTPTR_MAX : -amount,
                                (deepness < CURSOR_STACK_SIZE) ? deepness : CURSOR_STACK_SIZE);

  return LOG_IFERR(rc);
}

int mdbx_cursor_distance(const MDBX_cursor *begin, const MDBX_cursor *end, intptr_t *distance, unsigned deepness) {
  if (unlikely(!begin && !end))
    return LOG_IFERR(MDBX_EINVAL);
  if (unlikely(!distance))
    return LOG_IFERR(MDBX_EINVAL);

  int rc;
  if (begin) {
    rc = cursor_check_ro(begin);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(begin)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (end) {
    rc = cursor_check_ro(end);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
    if (unlikely(!is_pointed(end)))
      return LOG_IFERR(MDBX_ENODATA);
  }

  if (begin && end && unlikely(!cursor_check_samedbi(begin, end)))
    return LOG_IFERR(MDBX_EINVAL);

  cursor_couple_t couple_opposite;
  if (!begin) {
    begin = cursor_clone_complete(end, &couple_opposite);
    rc = outer_first((MDBX_cursor *)begin, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  if (!end) {
    end = cursor_clone_complete(begin, &couple_opposite);
    rc = outer_last((MDBX_cursor *)end, nullptr, nullptr);
    if (unlikely(rc != MDBX_SUCCESS))
      return LOG_IFERR(rc);
  }

  intptr_t cmp = cursor_cmp(begin, end);
  if (cmp == 0) {
    cmp = (end->flags & z_eof_hard) - (begin->flags & z_eof_hard);
    if (unlikely(cmp != 0)) {
      *distance = (cmp > 0) ? 1 : -1;
      return MDBX_SUCCESS;
    }
    if (inner_pointed(end)) {
      ASSERT(inner_pointed(begin));
      cmp = cursor_cmp(&begin->subcur->cursor, &end->subcur->cursor);
      if (cmp == 0) {
        *distance = 0;
        return MDBX_SUCCESS;
      }
    }
  }

  const bool negative = cmp > 0;
  if (negative) {
    const MDBX_cursor *swap = begin;
    begin = end;
    end = swap;
  }

  cursor_couple_t couple_iter;
  MDBX_cursor *iter = (MDBX_cursor *)begin;
  if (iter != &couple_opposite.outer)
    iter = cursor_clone_complete(iter, &couple_iter);

  cdr_t tdr = cursor_distance(iter, end, (deepness < CURSOR_STACK_SIZE) ? deepness : CURSOR_STACK_SIZE);
  rc = tdr.err;
  if (likely(rc == MDBX_SUCCESS))
    *distance = (!negative) ? (intptr_t)tdr.distance : -(intptr_t)tdr.distance;

  return LOG_IFERR(rc);
}
