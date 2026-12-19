/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

__cold int cursor_validate(const MDBX_cursor *mc) {
  if (!mc->txn->wr.dirtylist) {
    cASSERT0(mc, (mc->txn->flags & MDBX_WRITEMAP) != 0 && !MDBX_AVOID_MSYNC);
  } else {
    cASSERT0(mc, (mc->txn->flags & MDBX_WRITEMAP) == 0 || MDBX_AVOID_MSYNC);
    cASSERT0(mc, mc->txn->wr.dirtyroom + mc->txn->wr.dirtylist->length ==
                     (mc->txn->parent ? mc->txn->parent->wr.dirtyroom : mc->txn->env->options.dp_limit));
  }

  cASSERT0(mc, (mc->checking & z_updating) ? mc->top + 1 <= mc->tree->height : mc->top + 1 == mc->tree->height);
  if (unlikely((mc->checking & z_updating) ? mc->top + 1 > mc->tree->height : mc->top + 1 != mc->tree->height))
    return MDBX_CURSOR_FULL;

  if (is_pointed(mc) && (mc->checking & z_updating) == 0) {
    const page_t *mp = mc->pg[mc->top];
    int err = page_check(mc, mp);
    if (unlikely(err != MDBX_SUCCESS))
      return err;

    const size_t nkeys = page_numkeys(mp);
    if (!is_hollow(mc)) {
      cASSERT0(mc, mc->ki[mc->top] < nkeys);
      if (mc->ki[mc->top] >= nkeys)
        return MDBX_CURSOR_FULL;
    }
    if (inner_pointed(mc)) {
      cASSERT0(mc, is_filled(mc));
      if (!is_filled(mc))
        return MDBX_CURSOR_FULL;
    }
  }

  for (intptr_t n = 0; n <= mc->top; ++n) {
    page_t *mp = mc->pg[n];
    int err = page_check(mc, mp);
    if (unlikely(err != MDBX_SUCCESS))
      return err;

    const size_t nkeys = page_numkeys(mp);
    const bool expect_branch = n < mc->tree->height - 1;
    const bool expect_nested_leaf = n + 1 == mc->tree->height - 1;
    const bool branch = is_branch(mp);
    cASSERT0(mc, branch == expect_branch);
    if (unlikely(branch != expect_branch))
      return MDBX_CURSOR_FULL;
    if ((mc->checking & z_updating) == 0) {
      cASSERT0(mc, nkeys > mc->ki[n] || (!branch && nkeys == mc->ki[n] && (mc->flags & z_hollow) != 0));
      if (unlikely(nkeys <= mc->ki[n] && !(!branch && nkeys == mc->ki[n] && (mc->flags & z_hollow) != 0)))
        return MDBX_CURSOR_FULL;
    } else {
      cASSERT0(mc, nkeys + 1 >= mc->ki[n]);
      if (unlikely(nkeys + 1 < mc->ki[n]))
        return MDBX_CURSOR_FULL;
    }

    for (size_t i = 0; i < nkeys; ++i) {
      if (branch) {
        node_t *node = page_node(mp, i);
        cASSERT0(mc, node_flags(node) == 0);
        if (unlikely(node_flags(node) != 0))
          return MDBX_CURSOR_FULL;
        pgno_t pgno = node_pgno(node);
        page_t *np;
        err = page_get(mc, pgno, &np, mp->txnid);
        cASSERT0(mc, err == MDBX_SUCCESS);
        if (unlikely(err != MDBX_SUCCESS))
          return err;
        const bool nested_leaf = is_leaf(np);
        cASSERT0(mc, nested_leaf == expect_nested_leaf);
        if (unlikely(nested_leaf != expect_nested_leaf))
          return MDBX_CURSOR_FULL;
        err = page_check(mc, np);
        if (unlikely(err != MDBX_SUCCESS))
          return err;
      }
    }
  }
  return MDBX_SUCCESS;
}

__cold int cursor_validate_updating(MDBX_cursor *mc) {
  const uint8_t checking = mc->checking;
  mc->checking |= z_updating;
  const int rc = cursor_validate(mc);
  mc->checking = checking;
  return rc;
}

bool cursor_is_tracked(const MDBX_cursor *mc) {
  for (MDBX_cursor *scan = mc->txn->cursors[cursor_dbi(mc)]; scan; scan = scan->next)
    if (mc == ((mc->flags & z_inner) ? &scan->subcur->cursor : scan))
      return true;
  return false;
}

/*----------------------------------------------------------------------------*/

static int touch_dbi(MDBX_cursor *mc) {
  cASSERT0(mc, (mc->flags & z_inner) == 0);
  cASSERT0(mc, (*cursor_dbi_state(mc) & DBI_DIRTY) == 0);
  *cursor_dbi_state(mc) |= DBI_DIRTY;
  mc->txn->flags |= MDBX_TXN_DIRTY;

  PROBE_AGAINST_DANGLING_TXN(mc->txn);
  if (!cursor_is_core(mc)) {
    /* Touch DB record of named DB */
    cursor_couple_t cx;
    int rc = dbi_check(mc->txn, MAIN_DBI);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    rc = cursor_init(&cx.outer, mc->txn, MAIN_DBI);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    mc->txn->dbi_state[MAIN_DBI] |= DBI_DIRTY;
    cx.outer.next = mc->txn->cursors[MAIN_DBI];
    mc->txn->cursors[MAIN_DBI] = &cx.outer;
    rc = tree_search(&cx.outer, &container_of(mc->clc, kvx_t, clc)->name, Z_MODIFY);
    mc->txn->cursors[MAIN_DBI] = cx.outer.next;
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
  return MDBX_SUCCESS;
}

__hot int cursor_touch(MDBX_cursor *const mc, const MDBX_val *key, const MDBX_val *data) {
  cASSERT0(mc, (mc->txn->flags & txn_ro_both) == 0);
  cASSERT0(mc, is_pointed(mc) || mc->tree->height == 0);
  cASSERT1(mc, cursor_is_tracked(mc));
  cASSERT0(mc, mc->stash < 1);

  cASSERT0(mc, F_ISSET(dbi_state(mc->txn, FREE_DBI), DBI_LINDO | DBI_VALID));
  cASSERT0(mc, F_ISSET(dbi_state(mc->txn, MAIN_DBI), DBI_LINDO | DBI_VALID));
  PROBE_AGAINST_DANGLING_TXN(mc->txn);
  if (!is_inner(mc)) {
    MDBX_txn *const txn = mc->txn;
    txn_dpl_lru_turn(txn);

    if (unlikely((*cursor_dbi_state(mc) & DBI_DIRTY) == 0)) {
      int err = touch_dbi(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }

    if ((mc->txn->flags & txn_nipped) == 0) {
      /* Estimate how much space this operation will take: */
      /* 1) Max b-tree height, reasonable enough with including dups' sub-tree */
      size_t need = CURSOR_STACK_SIZE + 3;
      /* 2) GC/FreeDB for any payload */
      if (!cursor_is_gc(mc)) {
        need += txn->dbs[FREE_DBI].height + (size_t)3;
        /* 3) Named DBs also dirty the main DB */
        if (!cursor_is_main(mc))
          need += txn->dbs[MAIN_DBI].height + (size_t)3;
      }
#if MDBX_DEBUG_SPILLING != 2
      /* production mode */
      /* 4) Double the page chain estimation
       * for extensively splitting, rebalance and merging */
      need += need;
      /* 5) Factor the key+data which to be put in */
      need += bytes2pgno(txn->env, node_size(key, data)) + (size_t)1;
#else
      /* debug mode */
      (void)key;
      (void)data;
      txn->env->debug_dirtied_est = ++need;
      txn->env->debug_dirtied_act = 0;
#endif /* MDBX_DEBUG_SPILLING == 2 */

      int err = txn_spill(txn, mc, need);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }
  }

  if (likely(is_pointed(mc)) && ((mc->txn->flags & MDBX_TXN_SPILLS) || !is_modifiable(mc->txn, mc->pg[mc->top]))) {
    int i = mc->top << CHAR_BIT; /* mc->stash = mc->top; mc->top = 0; */
    do {
      mc->top_and_stash = (uint16_t)i;
      int err = page_touch(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      i += 1 - (1 << CHAR_BIT); /* i.top += 1; i.stash -= 1; */
    } while (i > 0);
    ASSERT(mc->top >= 0 && mc->top < CURSOR_STACK_SIZE && mc->stash == 0);
  }
  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/

int cursor_shadow(MDBX_cursor *cursor, MDBX_txn *nested, const size_t dbi) {
  tASSERT0(nested, cursor->signature == cur_signature_live);
  tASSERT0(nested, cursor->txn != nested);
  cASSERT0(cursor, cursor->txn->flags & txn_may_have_cursors);
  cASSERT0(cursor, dbi == cursor_dbi(cursor));
  tASSERT0(nested, dbi > FREE_DBI && dbi < nested->n_dbi);

  const size_t size = cursor->subcur ? sizeof(MDBX_cursor) + sizeof(subcur_t) : sizeof(MDBX_cursor);
  MDBX_cursor *const shadow = osal_malloc(size);
  if (unlikely(!shadow))
    return MDBX_ENOMEM;

#if MDBX_DEBUG > 0
  memset(shadow, 0xCD, size);
  VALGRIND_MAKE_MEM_UNDEFINED(shadow, size);
#endif /* MDBX_DEBUG */
  *shadow = *cursor;
  cursor->backup = shadow;
  cursor->txn = nested;
  cursor->tree = &nested->dbs[dbi];
  cursor->dbi_state = &nested->dbi_state[dbi];
  subcur_t *subcur = cursor->subcur;
  if (subcur) {
    *(subcur_t *)(shadow + 1) = *subcur;
    subcur->cursor.txn = nested;
    subcur->cursor.dbi_state = &nested->dbi_state[dbi];
  }
  return MDBX_SUCCESS;
}

MDBX_cursor *cursor_eot(MDBX_cursor *cursor, MDBX_txn *txn) {
  MDBX_cursor *const next = cursor->next;
  const unsigned stage = cursor->signature;
  MDBX_cursor *const shadow = cursor->backup;
  ENSURE_OBJ(txn, stage == cur_signature_live || stage == cur_signature_wait4eot);
  tASSERT0(txn, cursor->txn == txn);
  if (shadow) {
    subcur_t *subcur = cursor->subcur;
    tASSERT0(txn, txn->parent != nullptr && shadow->txn == txn->parent);
    /* Zap: Using uninitialized memory '*subcur->backup'. */
    MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(6001);
    ENSURE_OBJ(txn, shadow->signature == cur_signature_live);
    tASSERT0(txn, subcur == shadow->subcur);
    if ((txn->flags & MDBX_TXN_ERROR) == 0) {
      /* Update pointers to parent txn */
      cursor->next = shadow->next;
      cursor->backup = shadow->backup;
      cursor->txn = shadow->txn;
      cursor->tree = shadow->tree;
      cursor->dbi_state = shadow->dbi_state;
      if (subcur) {
        subcur->cursor.txn = shadow->txn;
        subcur->cursor.dbi_state = shadow->dbi_state;
      }
    } else {
      /* Restore from backup, i.e. rollback/abort nested txn */
      *cursor = *shadow;
      cursor->signature = stage /* Promote (cur_signature_wait4eot) state to parent txn */;
      if (subcur)
        *subcur = *(subcur_t *)(shadow + 1);
    }
    shadow->signature = 0;
    osal_free(shadow);
  } else {
    cursor_drown((cursor_couple_t *)cursor);
    cursor->next = cursor;
    if (stage == cur_signature_wait4eot) {
      cursor->signature = 0;
      osal_free(cursor);
    } else
      cursor->signature = cur_signature_ready4dispose /* Cursor may be reused */;
  }
  return next;
}

/*----------------------------------------------------------------------------*/

static __always_inline int couple_init(cursor_couple_t *couple, const MDBX_txn *const txn, tree_t *const tree,
                                       kvx_t *const kvx, uint8_t *const dbi_state) {

  VALGRIND_MAKE_MEM_UNDEFINED(couple, sizeof(cursor_couple_t));
  tASSERT0(txn, F_ISSET(*dbi_state, DBI_VALID | DBI_LINDO));

  couple->outer.signature = cur_signature_live;
  couple->outer.next = &couple->outer;
  couple->outer.backup = nullptr;
  couple->outer.txn = (MDBX_txn *)txn;
  couple->outer.tree = tree;
  couple->outer.clc = &kvx->clc;
  couple->outer.dbi_state = dbi_state;
  couple->outer.combo_state = z_fresh_mark;
  STATIC_ASSERT((int)z_branch == P_BRANCH && (int)z_leaf == P_LEAF && (int)z_largepage == P_LARGE &&
                (int)z_dupfix == P_DUPFIX);
  couple->outer.checking = (CHECKS2_ENABLED() || (txn->env->flags & MDBX_VALIDATION)) ? z_pagecheck | z_leaf : z_leaf;
  couple->outer.subcur = nullptr;
#if MDBX_DEBUG_SEARCH_BRANCHLESS
  couple->outer.search_step_counter = 42;
#endif

#if MDBX_DEBUG_SPILLING > 0
  couple->outer.tmp_split_top = 0;
  couple->inner.cursor.tmp_split_top = 0;
#endif /* MDBX_DEBUG_SPILLING */

  subcur_t *const mx = &couple->inner;
  mx->cursor.combo_state = z_fresh_mark | z_inner;
  /* Инициализируется безусловно (не только для DUPSORT): state-машинерия
   * cursor_ops() читает subcur внутреннего курсора независимо от
   * наличия вложенного дерева, например eof_hard_clear(). */
  mx->cursor.subcur = nullptr;
  mx->nested_tree.root = 0;
  if (tree->flags & MDBX_DUPSORT) {
    mx->cursor.signature = cur_signature_live;
    couple->outer.subcur = mx;
    mx->cursor.next = &mx->cursor;
    mx->cursor.txn = (MDBX_txn *)txn;
    mx->cursor.tree = &mx->nested_tree;
    mx->cursor.clc = ptr_disp(couple->outer.clc, sizeof(clc_t));
    tASSERT0(txn, &mx->cursor.clc->k == &kvx->clc.v);
    mx->cursor.dbi_state = dbi_state;
    STATIC_ASSERT(MDBX_DUPFIXED * 2 == P_DUPFIX);
    mx->cursor.checking = couple->outer.checking + ((tree->flags & MDBX_DUPFIXED) << 1);
#if MDBX_DEBUG_SEARCH_BRANCHLESS
    mx->cursor.search_step_counter = 421;
#endif
  }

  if (unlikely(*dbi_state & DBI_STALE))
    return tbl_refresh_absent2baddbi(couple->outer.txn, cursor_dbi(&couple->outer));

  return tbl_setup_ifneed(txn->env, kvx, tree);
}

__cold int cursor_init4walk(cursor_couple_t *couple, const MDBX_txn *const txn, tree_t *const tree, kvx_t *const kvx) {
  return couple_init(couple, txn, tree, kvx, txn->dbi_state);
}

int cursor_init(MDBX_cursor *mc, const MDBX_txn *txn, size_t dbi) {
  STATIC_ASSERT(offsetof(cursor_couple_t, outer) == 0);
  int rc = dbi_check(txn, dbi);
  if (likely(rc == MDBX_SUCCESS))
    rc = couple_init(container_of(mc, cursor_couple_t, outer), txn, &txn->dbs[dbi], &txn->env->kvs[dbi],
                     &txn->dbi_state[dbi]);
  return rc;
}

__cold static int unexpected_dupsort(MDBX_cursor *mc) {
  ERROR("unexpected dupsort-page/node for non-dupsort db/cursor (dbi %zu)", cursor_dbi(mc));
  mc->txn->flags |= MDBX_TXN_ERROR;
  be_poor(mc);
  return MDBX_CORRUPTED;
}

int cursor_dupsort_setup(MDBX_cursor *mc, const node_t *node, const page_t *mp) {
  cASSERT0(mc, is_pointed(mc));
  subcur_t *mx = mc->subcur;
  if (!MDBX_DISABLE_VALIDATION && unlikely(mx == nullptr))
    return unexpected_dupsort(mc);

#if MDBX_DEBUG_SPILLING > 0
  mx->cursor.tmp_split_top = 0;
#endif /* MDBX_DEBUG_SPILLING */

  const uint8_t flags = node_flags(node);
  switch (flags) {
  default:
    bad_page(mp, "invalid node flags %u", flags);
    goto bailout;
  case N_DUP | N_TREE:
    if (!MDBX_DISABLE_VALIDATION && unlikely(node_ds(node) != sizeof(tree_t))) {
      ERROR("invalid nested-db record size (%zu, expect %zu)", node_ds(node), sizeof(tree_t));
      goto bailout;
    }
    memcpy(&mx->nested_tree, node_data(node), sizeof(tree_t));
    /* The cursor page/index stacks are fixed-size (CURSOR_STACK_SIZE), so a
     * nested tree whose height is beyond that bound would walk the stacks out
     * of bounds during tree_rebalance() root-collapse. */
    if (!MDBX_DISABLE_VALIDATION && unlikely(mx->nested_tree.height >= CURSOR_STACK_SIZE)) {
      ERROR("nested-db height %u is out of range", mx->nested_tree.height);
      goto bailout;
    }
    const txnid_t pp_txnid = mp->txnid;
    if (!MDBX_DISABLE_VALIDATION && unlikely(mx->nested_tree.mod_txnid > pp_txnid)) {
      ERROR("nested-db.mod_txnid (%" PRIaTXN ") > page-txnid (%" PRIaTXN ")", mx->nested_tree.mod_txnid, pp_txnid);
      goto bailout;
    }
    mx->cursor.combo_state = z_fresh_mark | z_inner;
    break;
  case N_DUP: {
    const size_t dsize = node_ds(node);
    page_t *const sp = node_data(node);
    if (!MDBX_DISABLE_VALIDATION && unlikely(!subpage_geometry_ok(sp, dsize))) {
      /* Crafted nested-page lower/upper make node_del()/cursor_put()
       * underflow their memmove()/memcpy() lengths even on the normal
       * (non-MDBX_VALIDATION) path. (issue #176) */
      return bad_page(sp, "invalid nested %s-page lower(%u)/upper(%u) for size %zu\n",
                      is_dupfix_leaf(sp) ? "leaf2" : "leaf", sp->lower, sp->upper, node_ds(node) - PAGEHDRSZ);
    }
    if (!MDBX_DISABLE_VALIDATION && unlikely(dsize <= PAGEHDRSZ)) {
      ERROR("invalid nested-page size %zu", dsize);
      goto bailout;
    }
    mx->nested_tree.flags = flags_db2sub(mc->tree->flags);
    mx->nested_tree.height = 1;
    mx->nested_tree.dupfix_size = mc->tree->dupfix_size;
    mx->nested_tree.root = 0;
    mx->nested_tree.branch_pages = 0;
    mx->nested_tree.leaf_pages = 1;
    mx->nested_tree.large_pages = 0;
    mx->nested_tree.sequence = 0;
    mx->nested_tree.items = page_numkeys(sp);
    mx->nested_tree.mod_txnid = mp->txnid;
    mx->cursor.combo_state = z_inner;
    mx->cursor.pg[0] = sp;
    mx->cursor.ki[0] = 0;
    mx->nested_tree.flags = flags_db2sub(mc->tree->flags);
    mx->nested_tree.dupfix_size = (mc->tree->flags & MDBX_DUPFIXED) ? sp->dupfix_ksize : 0;
  }
  } /* switch */

  if (unlikely(mx->nested_tree.dupfix_size != mc->tree->dupfix_size)) {
    if (!MDBX_DISABLE_VALIDATION && unlikely(mc->tree->dupfix_size != 0)) {
      ERROR("cursor mismatched nested-db dupfix_size %u", mc->tree->dupfix_size);
      goto bailout;
    }
    if (!MDBX_DISABLE_VALIDATION && unlikely((mc->tree->flags & MDBX_DUPFIXED) == 0)) {
      ERROR("mismatched nested-db flags %u", mc->tree->flags);
      goto bailout;
    }
    if (!MDBX_DISABLE_VALIDATION &&
        unlikely(mx->nested_tree.dupfix_size < mc->clc->v.lmin || mx->nested_tree.dupfix_size > mc->clc->v.lmax)) {
      ERROR("mismatched nested-db.dupfix_size (%u) <> min/max value-length "
            "(%zu/%zu)",
            mx->nested_tree.dupfix_size, mc->clc->v.lmin, mc->clc->v.lmax);
      goto bailout;
    }
    mc->tree->dupfix_size = mx->nested_tree.dupfix_size;
    mc->clc->v.lmin = mc->clc->v.lmax = mx->nested_tree.dupfix_size;
    cASSERT0(mc, mc->clc->v.lmax >= mc->clc->v.lmin);
  }

  DEBUG("Sub-db dbi %zu root page %" PRIaPGNO, cursor_dbi(&mx->cursor), mx->nested_tree.root);
  return MDBX_SUCCESS;

bailout:
  mx->cursor.combo_state = z_poor_mark | z_inner;
  return MDBX_CORRUPTED;
}

/*----------------------------------------------------------------------------*/

MDBX_cursor *cursor_cpstk(const MDBX_cursor *csrc, MDBX_cursor *cdst) {
  cASSERT0(cdst, cdst->txn == csrc->txn);
  cASSERT0(cdst, cdst->clc == csrc->clc);
  cASSERT0(cdst, cdst->dbi_state == csrc->dbi_state);
  cdst->combo_state = csrc->combo_state;
#if MDBX_DEBUG_SPILLING > 0
  cdst->tmp_split_top = 0;
#endif /* MDBX_DEBUG_SPILLING */

  for (intptr_t i = 0, last = csrc->top + csrc->stash; i <= last; i++) {
    cdst->pg[i] = csrc->pg[i];
    cdst->ki[i] = csrc->ki[i];
  }
  return cdst;
}

MDBX_cursor *cursor_copy_position(const MDBX_cursor *csrc, MDBX_cursor *cdst) {
  cursor_cpstk(csrc, cdst);
  if (cdst->subcur) {
    inner_gone_unconditional(cdst);
    ASSERT(csrc->subcur);
    if (is_pointed(&csrc->subcur->cursor)) {
      cursor_cpstk(&csrc->subcur->cursor, &cdst->subcur->cursor);
      *cdst->subcur->cursor.tree = *csrc->subcur->cursor.tree;
    }
  }
  return cdst;
}

static inline void cursor_copy_half(const MDBX_cursor *csrc, MDBX_cursor *cdst) {
  cdst->next = nullptr;
  cdst->backup = nullptr;
  cdst->subcur = nullptr;
  cdst->clc = csrc->clc;
  cdst->txn = csrc->txn;
  cdst->dbi_state = csrc->dbi_state;
  cdst->checking = csrc->checking;
  cdst->tree = csrc->tree;
  cursor_cpstk(csrc, cdst);
}

static inline MDBX_cursor *cursor_clone(bool clone_inner_tree, const MDBX_cursor *csrc, cursor_couple_t *couple) {
  MDBX_cursor *ret = &couple->outer;
  if (is_inner(csrc)) {
    ret = &couple->inner.cursor;
    csrc = cursor_outer((MDBX_cursor *)csrc);
  }

  cursor_copy_half(csrc, &couple->outer);
  if (has_inner(csrc)) {
    couple->outer.subcur = &couple->inner;
    cursor_copy_half(&csrc->subcur->cursor, &couple->inner.cursor);
    if (clone_inner_tree) {
      couple->inner.nested_tree = *container_of(csrc, cursor_couple_t, outer)->inner.cursor.tree;
      couple->inner.cursor.tree = &couple->inner.nested_tree;
    }
  }

  return ret;
}

MDBX_cursor *cursor_clone_share_inner_tree(const MDBX_cursor *csrc, cursor_couple_t *couple) {
  if (is_inner(csrc)) {
    /* Подход копирования только внутреннего курсора не состоятелен (untenable), так как привносит ряд проблем:
     *  - в outer-части курсора в любом случае требуется инициализировать большинство полей,
     *    а экономия получается только на копировании стека;
     *  - для обхода курсоров при подготовке к спиллингу (подсчёта и пометки страниц на которые ссылаются стеки),
     *    требуется обеспечивать не-пустую outer-часть;
     *  - при отслеживании и корректировке состояния курсоров, не-заполненная outer-часть не позволяет во всех случаях
     *    корректно отфильтровать курсоры и обновлять/инвалидировать inner-части.
     */
  }
  return cursor_clone(false, csrc, couple);
}

MDBX_cursor *cursor_clone_complete(const MDBX_cursor *csrc, cursor_couple_t *couple) {
  return cursor_clone(true, csrc, couple);
}

static int sibling(MDBX_cursor *mc, bool right) {
  if (mc->top < 1) {
    /* root has no siblings */
    return MDBX_NOTFOUND;
  }

  cursor_enroot(mc, 1);
  DEBUG("parent page is page %" PRIaPGNO ", index %u", mc->pg[mc->top]->pgno, mc->ki[mc->top]);

  int err;
  if (right ? (mc->ki[mc->top] + (size_t)1 >= page_numkeys(mc->pg[mc->top])) : (mc->ki[mc->top] == 0)) {
    DEBUG("no more keys aside, moving to next %s sibling", right ? "right" : "left");
    err = sibling(mc, right);
    if (unlikely(err != MDBX_SUCCESS)) {
      if (likely(err == MDBX_NOTFOUND)) {
        cursor_undo_enroot(mc, 1);
        return err;
      }
      goto bailout;
    }
  } else {
    mc->ki[mc->top] += right ? 1 : -1;
    DEBUG("just moving to %s index key %u", right ? "right" : "left", mc->ki[mc->top]);
  }
  cASSERT0(mc, is_branch(mc->pg[mc->top]));

  page_t *mp = mc->pg[mc->top];
  const node_t *node = page_node(mp, mc->ki[mc->top]);
  err = page_get(mc, node_pgno(node), &mp, mp->txnid);
  if (likely(err == MDBX_SUCCESS)) {
    err = cursor_push(mc, mp, right ? 0 : (indx_t)page_numkeys(mp) - 1);
    if (likely(err == MDBX_SUCCESS))
      return err;
  }

bailout:
  cASSERT0(mc, err != MDBX_NOTFOUND);
  be_poor(mc);
  return err;
}

__hot int cursor_sibling_left(MDBX_cursor *mc) {
  int err = sibling(mc, false);
  if (likely(err != MDBX_NOTFOUND))
    return err;

  cASSERT0(mc, mc->top >= 0);
  size_t nkeys = page_numkeys(mc->pg[mc->top]);
  cASSERT0(mc, nkeys > 0);
  mc->ki[mc->top] = 0;
  /* не очищаем состояние вложенного курсора, а остаёмся на предыдущей позиции */
  return MDBX_NOTFOUND;
}

__hot int cursor_sibling_right(MDBX_cursor *mc) {
  int err = sibling(mc, true);
  if (likely(err != MDBX_NOTFOUND))
    return err;

  cASSERT0(mc, mc->top >= 0);
  size_t nkeys = page_numkeys(mc->pg[mc->top]);
  cASSERT0(mc, nkeys > 0);
  mc->ki[mc->top] = (indx_t)nkeys - 1;
  /* Маркер хвоста удалённых мультизначений (только у внутреннего курсора)
   * обязан пережить пересчёт eof-состояния, иначе повторное удаление
   * перестанет быть no-op и удалит реальное значение (issue #301);
   * у внешнего курсора маркер не устанавливается — бит просто не попадёт
   * в маску. */
  mc->flags = z_eof_soft | z_eof_hard | (mc->flags & (z_clear_mask | z_inner_tail_deleted));
  /* не очищаем состояние вложенного курсора, а остаёмся на предыдущей позиции */
  return MDBX_NOTFOUND;
}

intptr_t cursor_cmp(const MDBX_cursor *left, const MDBX_cursor *right) {
  ASSERT(left->top == right->top);
  intptr_t cmp = 0;
  for (intptr_t i = 0; i <= left->top; ++i) {
    ASSERT(left->pg[i] == right->pg[i]);
    cmp = (intptr_t)left->ki[i] - (intptr_t)right->ki[i];
    if (cmp)
      break;
  }
  return cmp;
}

/*----------------------------------------------------------------------------*/

/* The poor-normalization of the couple-setup error exits of cursor_bring()
 * (the same cause as the seek's N_DUP-leg exits, see dup_err_pair_normalize()
 * below): an error exit after the couple's setup must not leave it
 * half-positioned - every error other than the NOTFOUND miss makes the whole
 * couple poor, while the miss (an empty, i.e. crafted, nested tree) keeps the
 * outer pointed for the callers' NOTFOUND postconditions.
 *
 * The helper returns nothing on purpose: a cold callee is not inlined by GCC,
 * and an error code returned across that boundary is opaque to the
 * interprocedural analysis - the compiler would then see a "success without
 * the key written" path, which the LTO link of the amalgamated build (`make
 * dist`) reports as an error. The caller returns its own err, keeping the
 * knowledge that the exit is not a success. */
__cold static __noinline void cursor_bring_normalize_poor(MDBX_cursor *mc, const int err) {
  if (err != MDBX_NOTFOUND)
    be_poor(mc);
}

/* Функция-шаблон: Приземляет курсор на данные в текущей позиции.
 * В том числе, загружает данные во вложенный курсор при его наличии. */
static __always_inline int cursor_bring(const bool inner, const bool tend2first, MDBX_cursor *__restrict mc,
                                        MDBX_val *__restrict key, MDBX_val *__restrict data, bool eof) {
  if (inner) {
    cASSERT0(mc, !data && !mc->subcur && (mc->flags & z_inner) != 0);
  } else {
    cASSERT0(mc, (mc->flags & z_inner) == 0);
  }

  const page_t *mp = mc->pg[mc->top];
  if (!MDBX_DISABLE_VALIDATION && unlikely(!check_leaf_type(mc, mp))) {
    ERROR("unexpected leaf-page #%" PRIaPGNO " type 0x%x seen by cursor", mp->pgno, mp->flags);
    return MDBX_CORRUPTED;
  }

  const size_t nkeys = page_numkeys(mp);
  cASSERT0(mc, nkeys > 0);
  const size_t ki = mc->ki[mc->top];
  cASSERT0(mc, nkeys > ki);
  cASSERT0(mc, !eof || ki == nkeys - 1);

  if (inner && is_dupfix_leaf(mp)) {
    be_filled(mc);
    if (eof)
      mc->flags |= z_eof_soft;
    if (likely(key))
      *key = page_dupfix_key(mp, ki, mc->tree->dupfix_size);
    return MDBX_SUCCESS;
  }

  const node_t *__restrict node = page_node(mp, ki);
  if (!inner && (node_flags(node) & N_DUP)) {
    int err = cursor_dupsort_setup(mc, node, mp);
    if (unlikely(err != MDBX_SUCCESS)) {
      /* The setup never returns a miss, so the normalization makes the
       * couple poor here unconditionally (see the helper above). */
      cursor_bring_normalize_poor(mc, err);
      return err;
    }
    MDBX_ANALYSIS_ASSUME(mc->subcur != nullptr);
    if (node_flags(node) & N_TREE) {
      err = tend2first ? inner_first(&mc->subcur->cursor, data) : inner_last(&mc->subcur->cursor, data);
      if (unlikely(err != MDBX_SUCCESS)) {
        /* The nested navigation's failure: the miss keeps the outer pointed,
         * every other error leaves the couple poor - the helper above. */
        cursor_bring_normalize_poor(mc, err);
        return err;
      }
    } else {
      if (!tend2first) {
        mc->subcur->cursor.ki[0] = (indx_t)mc->subcur->nested_tree.items - 1;
        mc->subcur->cursor.flags |= z_eof_soft;
      }
      if (data) {
        const page_t *inner_mp = mc->subcur->cursor.pg[0];
        cASSERT0(mc, is_subpage(inner_mp) && is_leaf(inner_mp));
        const size_t inner_ki = mc->subcur->cursor.ki[0];
        if (is_dupfix_leaf(inner_mp))
          *data = page_dupfix_key(inner_mp, inner_ki, mc->tree->dupfix_size);
        else
          *data = get_key(page_node(inner_mp, inner_ki));
      }
    }
    be_filled(mc);
  } else {
    if (!inner)
      inner_gone(mc);
    if (data) {
      int err = node_read(mc, node, data, mp);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }
    be_filled(mc);
    if (eof)
      mc->flags |= z_eof_soft;
  }

  get_key_optional(node, key);
  return MDBX_SUCCESS;
}

/* Функция-шаблон: Устанавливает курсор в начало или конец. */
static __always_inline int cursor_brim(const bool inner, const bool tend2first, MDBX_cursor *__restrict mc,
                                       MDBX_val *__restrict key, MDBX_val *__restrict data) {
  if (mc->top != 0) {
    int err = tree_search(mc, nullptr, tend2first ? Z_FIRST : Z_LAST);
    if (unlikely(err != MDBX_SUCCESS))
      return err;
  }
  const size_t nkeys = page_numkeys(mc->pg[mc->top]);
  cASSERT0(mc, nkeys > 0);
  mc->ki[mc->top] = tend2first ? 0 : (indx_t)nkeys - 1;
  return cursor_bring(inner, tend2first, mc, key, data, !tend2first);
}

__hot int inner_first(MDBX_cursor *mc, MDBX_val *data) { return cursor_brim(true, true, mc, data, nullptr); }

__hot int inner_last(MDBX_cursor *mc, MDBX_val *data) { return cursor_brim(true, false, mc, data, nullptr); }

__hot int outer_first(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data) {
  return cursor_brim(false, true, mc, key, data);
}

__hot int outer_last(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data) {
  return cursor_brim(false, false, mc, key, data);
}

/*----------------------------------------------------------------------------*/

/* Функция-шаблон: Передвигает курсор на одну позицию.
 * При необходимости управляет вложенным курсором. */
static __always_inline int cursor_step(const bool inner, const bool forward, MDBX_cursor *__restrict mc,
                                       MDBX_val *__restrict key, MDBX_val *__restrict data, MDBX_cursor_op op) {
  if (forward) {
    if (inner)
      cASSERT0(mc, op == MDBX_NEXT);
    else
      cASSERT0(mc, op == MDBX_NEXT || op == MDBX_NEXT_DUP || op == MDBX_NEXT_NODUP);
  } else {
    if (inner)
      cASSERT0(mc, op == MDBX_PREV);
    else
      cASSERT0(mc, op == MDBX_PREV || op == MDBX_PREV_DUP || op == MDBX_PREV_NODUP);
  }
  if (inner) {
    cASSERT0(mc, !data && !mc->subcur && (mc->flags & z_inner) != 0);
  } else {
    cASSERT0(mc, (mc->flags & z_inner) == 0);
  }

  if (unlikely(is_poor(mc))) {
    int state = mc->flags;
    if (state & z_fresh) {
      if (forward)
        return inner ? inner_first(mc, key) : outer_first(mc, key, data);
      else
        return inner ? inner_last(mc, key) : outer_last(mc, key, data);
    }
    mc->flags = inner ? z_inner | z_poor_mark : z_poor_mark;
    return (state & z_after_delete) ? MDBX_NOTFOUND : MDBX_ENODATA;
  }

  const page_t *mp = mc->pg[mc->top];
  const intptr_t nkeys = page_numkeys(mp);
  cASSERT0(mc, nkeys > 0);

  intptr_t ki = mc->ki[mc->top];
  const uint8_t state = mc->flags & (z_after_delete | z_hollow | z_eof_hard | z_eof_soft);
  if (likely(state == 0)) {
    cASSERT0(mc, ki < nkeys);
    if (!inner && op != (forward ? MDBX_NEXT_NODUP : MDBX_PREV_NODUP)) {
      int err = MDBX_NOTFOUND;
      if (inner_pointed(mc)) {
        err = forward ? inner_next(&mc->subcur->cursor, data) : inner_prev(&mc->subcur->cursor, data);
        if (likely(err == MDBX_SUCCESS)) {
          get_key_optional(page_node(mp, ki), key);
          return MDBX_SUCCESS;
        }
        if (unlikely(err != MDBX_NOTFOUND && err != MDBX_ENODATA)) {
          cASSERT0(mc, !inner_pointed(mc));
          return err;
        }
        cASSERT0(mc, !forward || (mc->subcur->cursor.flags & z_eof_soft));
      }
      if (op == (forward ? MDBX_NEXT_DUP : MDBX_PREV_DUP))
        return err;
    }
  } else {
    if (mc->flags & z_hollow) {
      cASSERT0(mc, !inner_pointed(mc) || inner_hollow(mc));
      return MDBX_ENODATA;
    }

    /* Any backward move from the readable eof-soft park cancels the park up
     * front, before the move is attempted - the rule is the same for
     * PREV/PREV_DUP/PREV_NODUP: on a success be_filled() would clear the same
     * bits on the bring anyway, on a miss (PREV_DUP answers it at once, with
     * or without a move attempt) the position is kept readable on the same
     * record. Otherwise the surviving z_eof_soft would send the next NEXT
     * into the end-of-data early-return below although the next data item
     * exists (issue https://github.com/Mithril-mine/libmdbx-devel/issues/967). */
    if (!inner && !forward && is_eof_soft_park(mc))
      eof_soft_park_cancel(mc);

    /* The readable park of a missed forward step: the outer stays on its key and the inner stays
     * on the value the couple was delivered at (eof_hard_clear() leaves z_eof_soft only on the
     * downgrade of the missed forward step's park), so the previous data item is the inner's
     * previous value - exactly what the fast path above tries from a clean position. The inner's
     * miss (its first value) falls through to the previous-key turn below; PREV_DUP reports that
     * miss as a miss. PREV_NODUP is a key-level turn and skips the inner, as every nodup op does.
     * The z_eof_hard and z_after_delete parks are not part of the class and keep their behavior:
     * the legs below handle them as before. */
    if (!inner && !forward && state == z_eof_soft && inner_pointed(mc) && op != MDBX_PREV_NODUP) {
      int err = inner_prev(&mc->subcur->cursor, data);
      if (likely(err == MDBX_SUCCESS)) {
        be_filled(mc);
        get_key_optional(page_node(mp, ki), key);
        return MDBX_SUCCESS;
      }
      if (unlikely(err != MDBX_NOTFOUND && err != MDBX_ENODATA)) {
        cASSERT0(mc, !inner_pointed(mc));
        return err;
      }
      if (op == MDBX_PREV_DUP) {
        /* The inner's turn was tried and missed at its first value: a plain
         * miss keeps the couple readable on the same record. The park has
         * been cancelled up front above, so the answer carries no mark. */
        return err;
      }
    }

    if (!inner && op == (forward ? MDBX_NEXT_DUP : MDBX_PREV_DUP))
      return MDBX_NOTFOUND;

    if (forward) {
      if (state & z_after_delete) {
        if (ki < nkeys)
          goto bring;
      } else {
        cASSERT0(mc, state & (z_eof_soft | z_eof_hard));
        return MDBX_NOTFOUND;
      }
    } else if (state & z_eof_hard) {
      mc->ki[mc->top] = (indx_t)nkeys - 1;
      goto bring;
    }
  }

  DEBUG("turn-%s: top page was %" PRIaPGNO " in cursor %p, ki %zi of %zi", forward ? "next" : "prev", mp->pgno,
        __Wpedantic_format_voidptr(mc), ki, nkeys);
  if (forward) {
    if (likely(++ki < nkeys))
      mc->ki[mc->top] = (indx_t)ki;
    else {
      DEBUG("%s", "=====> move to next sibling page");
      int err = cursor_sibling_right(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      mp = mc->pg[mc->top];
      DEBUG("next page is %" PRIaPGNO ", key index %u", mp->pgno, mc->ki[mc->top]);
    }
  } else {
    if (likely(--ki >= 0))
      mc->ki[mc->top] = (indx_t)ki;
    else {
      DEBUG("%s", "=====> move to prev sibling page");
      int err = cursor_sibling_left(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      mp = mc->pg[mc->top];
      DEBUG("prev page is %" PRIaPGNO ", key index %u", mp->pgno, mc->ki[mc->top]);
    }
  }
  DEBUG("==> cursor points to page %" PRIaPGNO " with %zu keys, key index %u", mp->pgno, page_numkeys(mp),
        mc->ki[mc->top]);

bring:
  return cursor_bring(inner, forward, mc, key, data, false);
}

__hot int inner_next(MDBX_cursor *mc, MDBX_val *data) { return cursor_step(true, true, mc, data, nullptr, MDBX_NEXT); }

__hot int inner_prev(MDBX_cursor *mc, MDBX_val *data) { return cursor_step(true, false, mc, data, nullptr, MDBX_PREV); }

__hot int outer_next(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data, MDBX_cursor_op op) {
  return cursor_step(false, true, mc, key, data, op);
}

__hot int outer_prev(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data, MDBX_cursor_op op) {
  return cursor_step(false, false, mc, key, data, op);
}

/*----------------------------------------------------------------------------*/

/* A failed audit validation of a mutating cursor operation marks the transaction as failed,
 * whether the operation's change was already applied or not: the internal inconsistency the
 * validation detected is itself the reason to refuse the transaction, and a caller that ignores
 * the returned error must not keep the change (or the partially done one) committable. The exits
 * that return without marking found nothing and changed nothing, or deliberately pass a failure
 * through from a call that marks its own; the fix_parent stack-limit exit below is the
 * non-validation exit that marks after its own change.
 * https://github.com/Mithril-mine/libmdbx-devel/issues/757 */
__cold static int cursor_validate_failed(MDBX_cursor *mc, int rc) {
  mc->txn->flags |= MDBX_TXN_ERROR;
  return rc;
}

__hot int cursor_put(MDBX_cursor *mc, const MDBX_val *key, MDBX_val *data, unsigned flags) {
  int err;
  DKBUF_DEBUG;
  MDBX_env *const env = mc->txn->env;
  if (LOG_ENABLED(MDBX_LOG_DEBUG) && (flags & MDBX_RESERVE))
    data->iov_base = nullptr;
  DEBUG("==> put db %d key [%s], size %" PRIuPTR ", data [%s] size %" PRIuPTR, cursor_dbi_dbg(mc), DKEY_DEBUG(key),
        key->iov_len, DVAL_DEBUG(data), data->iov_len);

  cASSERT0(mc, mc->stash < 1);
  if ((flags & MDBX_CURRENT) != 0 && (mc->flags & z_inner) == 0) {
    if (unlikely(flags & (MDBX_APPEND | MDBX_NOOVERWRITE)))
      return MDBX_EINVAL;
    /* Запрошено обновление текущей записи, на которой сейчас стоит курсор.
     * Проверяем что переданный ключ совпадает со значением в текущей позиции
     * курсора. Здесь проще вызвать cursor_ops(), так как для обслуживания
     * таблиц с MDBX_DUPSORT также требуется текущий размер данных. */
    MDBX_val current_key, current_data;
    err = cursor_ops(mc, &current_key, &current_data, MDBX_GET_CURRENT);
    if (unlikely(err != MDBX_SUCCESS))
      return err;
    if (mc->clc->k.cmp(key, &current_key) != 0)
      return MDBX_EKEYMISMATCH;

    if (unlikely((flags & MDBX_MULTIPLE))) {
      if (unlikely(!mc->subcur))
        return MDBX_EINVAL;
      err = cursor_del(mc, flags & MDBX_ALLDUPS);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      /* An empty batch is a deletion by effect: the current value has been
       * deleted above and there is no new item to position on, so this
       * exit keeps the state that cursor_del() left. be_filled() is not
       * applied - it would move the logical position onto the record
       * under ki[top] and change what the next relative step answers for
       * a put with nothing to write. */
      if (unlikely(data[1].iov_len == 0))
        return MDBX_SUCCESS;
      flags -= MDBX_CURRENT;
      goto skip_check_samedata;
    }

    if (mc->subcur) {
      node_t *node = page_node(mc->pg[mc->top], mc->ki[mc->top]);
      if (node_flags(node) & N_DUP) {
        cASSERT0(mc, inner_pointed(mc));
        /* Если за ключом более одного значения, либо если размер данных
         * отличается, то вместо обновления требуется удаление и
         * последующая вставка. */
        if (mc->subcur->nested_tree.items > 1 || current_data.iov_len != data->iov_len) {
          err = cursor_del(mc, flags & MDBX_ALLDUPS);
          if (unlikely(err != MDBX_SUCCESS))
            return err;
          flags -= MDBX_CURRENT;
          goto skip_check_samedata;
        }
      } else if (unlikely(node_size(key, data) > env->leaf_nodemax)) {
        /* Уже есть пара key-value хранящаяся в обычном узле. Новые данные
         * слишком большие для размещения в обычном узле вместе с ключом, но
         * могут быть размещены в вложенном дереве. Удаляем узел со старыми
         * данными, чтобы при помещении новых создать вложенное дерево. */
        err = cursor_del(mc, 0);
        if (unlikely(err != MDBX_SUCCESS))
          return err;
        flags -= MDBX_CURRENT;
        goto skip_check_samedata;
      }
    }
    /* Nothing is written here and the put has no new item to position on:
     * the cursor stays in the state the MDBX_GET_CURRENT above has left.
     * be_filled() is not applied - it would move the logical position
     * onto the record under ki[top] and change what the next relative
     * step answers, after a put that changed nothing. */
    if (!(flags & MDBX_RESERVE) && unlikely(eq_fast(&current_data, data)))
      return MDBX_SUCCESS /* the same data, nothing to update */;
  skip_check_samedata:;
  }

  int rc = MDBX_SUCCESS;
  if (mc->tree->height == 0) {
    /* new database, cursor has nothing to point to */
    cASSERT0(mc, is_poor(mc));
    rc = MDBX_NO_ROOT;
  } else if ((flags & MDBX_CURRENT) == 0) {
    bool exact = false;
    MDBX_val old_data;
    if ((flags & MDBX_APPEND) && mc->tree->items > 0) {
      MDBX_val last_key;
      old_data.iov_base = nullptr;
      old_data.iov_len = 0;
      /* Issue #66: a persistent cursor parked at the rightmost leaf after the
       * previous append already holds the whole right edge of the tree in its
       * stack, so the last key is read from that leaf directly instead of
       * re-descending from the root via outer_last()/inner_last(). The extra
       * descent was pure overhead: one full tree_search per appended key. */
      bool fast_end = false;
      if (unlikely(is_pointed(mc) && !(mc->flags & (z_inner | z_hollow)))) {
        intptr_t i;
        for (i = 0; i < mc->top; i++)
          if ((size_t)mc->ki[i] + 1 < page_numkeys(mc->pg[i]))
            break;
        if (i == mc->top) {
          const size_t nkeys = page_numkeys(mc->pg[mc->top]);
          cASSERT0(mc, nkeys > 0);
          const node_t *const last = page_node(mc->pg[mc->top], nkeys - 1);
          last_key = get_key(last);
          const int cmp = mc->clc->k.cmp(key, &last_key);
          if (likely(cmp > 0)) {
            mc->ki[mc->top] = (indx_t)page_numkeys(mc->pg[mc->top]); /* step forward for appending */
            rc = MDBX_NOTFOUND;
            inner_gone(mc);
            goto append_done;
          }
          /* exact or smaller: the generic path must see the true last value */
          fast_end = false;
          old_data.iov_base = nullptr;
          old_data.iov_len = 0;
        }
      }
      if (!fast_end) {
        rc = (mc->flags & z_inner) ? inner_last(mc, &last_key) : outer_last(mc, &last_key, &old_data);
      }
      if (likely(rc == MDBX_SUCCESS)) {
        const int cmp = mc->clc->k.cmp(key, &last_key);
        if (likely(cmp > 0)) {
          mc->ki[mc->top]++; /* step forward for appending */
          rc = MDBX_NOTFOUND;
          inner_gone(mc);
        } else if (unlikely(cmp != 0)) {
          /* new-key < last-key */
          return MDBX_EKEYMISMATCH;
        } else {
          rc = MDBX_SUCCESS;
          exact = true;
        }
      }
    append_done:;
    } else {
      /* The `const` qualifier is cast away when passing `key` to `cursor_seek`, which accepts a non-const `MDBX_val *`.
       * This is safe in practice for `MDBX_SET` since `cursor_seek` only writes `*key` back for ops `>= MDBX_SET_KEY`.
       * Of cause, casting away `const` is fragile solution, but we accept this risk and postpone the fix until a deep
       * refactoring of related functions. */
      csr_t csr = cursor_seek(mc, (MDBX_val *)key, &old_data, MDBX_SET);
      rc = csr.err;
      exact = csr.exact;
    }
    if (exact) {
      cASSERT0(mc, rc == MDBX_SUCCESS);
      if (unlikely(flags & MDBX_NOOVERWRITE)) {
        DEBUG("duplicate key [%s]", DKEY_DEBUG(key));
        *data = old_data;
        return MDBX_KEYEXIST;
      }
      if (unlikely(mc->flags & z_inner)) {
        /* nested subtree of DUPSORT-database with the same key, nothing to update */
        return (flags & MDBX_NODUPDATA) ? MDBX_KEYEXIST : MDBX_SUCCESS;
      }
      if (inner_pointed(mc)) {
        if (unlikely(flags & MDBX_ALLDUPS)) {
          rc = cursor_del(mc, MDBX_ALLDUPS);
          if (unlikely(rc != MDBX_SUCCESS))
            return rc;
          flags -= MDBX_ALLDUPS;
          cASSERT0(mc, mc->top + 1 == mc->tree->height);
          rc = (mc->top >= 0) ? MDBX_NOTFOUND : MDBX_NO_ROOT;
        } else if ((flags & (MDBX_RESERVE | MDBX_MULTIPLE)) == 0) {
          old_data = *data;
          csr_t csr = cursor_seek(&mc->subcur->cursor, &old_data, nullptr, MDBX_SET_RANGE);
          if (unlikely(csr.exact)) {
            cASSERT0(mc, csr.err == MDBX_SUCCESS);
            if (flags & MDBX_NODUPDATA)
              return MDBX_KEYEXIST;
            if (flags & MDBX_APPENDDUP)
              return MDBX_EKEYMISMATCH;
            /* the same data, nothing to update */
            return MDBX_SUCCESS;
          } else if (csr.err != MDBX_SUCCESS && unlikely(csr.err != MDBX_NOTFOUND)) {
            be_poor(mc);
            return csr.err;
          }
        }
      } else if (!(flags & (MDBX_RESERVE | MDBX_MULTIPLE))) {
        if (unlikely(eq_fast(data, &old_data))) {
          cASSERT1(mc, mc->clc->v.cmp(data, &old_data) == 0);
          /* the same data, nothing to update */
          return (mc->subcur && (flags & MDBX_NODUPDATA)) ? MDBX_KEYEXIST : MDBX_SUCCESS;
        }
        cASSERT1(mc, mc->clc->v.cmp(data, &old_data) != 0);
      }
    } else if (unlikely(rc != MDBX_NOTFOUND))
      return rc;
  }

  mc->flags &= ~z_after_delete;
  MDBX_val xdata, *ref_data = data;
  size_t *batch_dupfix_done = nullptr, batch_dupfix_given = 0;
  if (unlikely(flags & MDBX_MULTIPLE)) {
    batch_dupfix_given = data[1].iov_len;
    if (unlikely(data[1].iov_len == 0))
      return /* nothing todo */ MDBX_SUCCESS;
    batch_dupfix_done = &data[1].iov_len;
    *batch_dupfix_done = 0;
  }

  /* Cursor is positioned, check for room in the dirty list */
  err = cursor_touch(mc, key, ref_data);
  if (unlikely(err))
    return err;

  if (unlikely(rc == MDBX_NO_ROOT)) {
    /* new database, write a root leaf page */
    DEBUG("%s", "allocating new root leaf page");
    pgr_t npr = page_new(mc, P_LEAF);
    if (unlikely(npr.err != MDBX_SUCCESS))
      return npr.err;
    npr.err = cursor_push(mc, npr.page, 0);
    if (unlikely(npr.err != MDBX_SUCCESS))
      return npr.err;
    mc->tree->root = npr.page->pgno;
    mc->tree->height++;
    if (mc->tree->flags & MDBX_INTEGERKEY) {
      ASSERT(key->iov_len >= mc->clc->k.lmin && key->iov_len <= mc->clc->k.lmax);
      mc->clc->k.lmin = mc->clc->k.lmax = key->iov_len;
    }
    if (mc->tree->flags & (MDBX_INTEGERDUP | MDBX_DUPFIXED)) {
      ASSERT(data->iov_len >= mc->clc->v.lmin && data->iov_len <= mc->clc->v.lmax);
      ASSERT(mc->subcur != nullptr);
      mc->tree->dupfix_size = /* mc->subcur->nested_tree.dupfix_size = */
          (unsigned)(mc->clc->v.lmin = mc->clc->v.lmax = data->iov_len);
      cASSERT0(mc, mc->clc->v.lmin == mc->subcur->cursor.clc->k.lmin);
      cASSERT0(mc, mc->clc->v.lmax == mc->subcur->cursor.clc->k.lmax);
      if (mc->flags & z_inner)
        npr.page->flags |= P_DUPFIX;
    }
  }

  MDBX_val old_singledup, old_data;
  tree_t nested_dupdb;
  page_t *sub_root = nullptr;
  bool insert_key, insert_data;
  uint16_t fp_flags = P_LEAF;
  page_t *fp = env->page_auxbuf;
  fp->txnid = mc->txn->front_txnid;
  insert_key = insert_data = (rc != MDBX_SUCCESS);
  old_singledup.iov_base = nullptr;
  old_singledup.iov_len = 0;
  if (insert_key) {
    /* The key does not exist */
    DEBUG("inserting key at index %i", mc->ki[mc->top]);
    if (mc->tree->flags & MDBX_DUPSORT) {
      inner_gone(mc);
      if (node_size(key, data) > env->leaf_nodemax) {
        /* Too big for a node, insert in sub-DB.  Set up an empty
         * "old sub-page" for convert_to_subtree to expand to a full page. */
        fp->dupfix_ksize = (mc->tree->flags & MDBX_DUPFIXED) ? (uint16_t)data->iov_len : 0;
        fp->lower = fp->upper = 0;
        old_data.iov_len = PAGEHDRSZ;
        goto convert_to_subtree;
      }
    }
  } else {
    /* there's only a key anyway, so this is a no-op */
    if (is_dupfix_leaf(mc->pg[mc->top])) {
      size_t ksize = mc->tree->dupfix_size;
      if (unlikely(key->iov_len != ksize))
        return MDBX_BAD_VALSIZE;
      void *ptr = page_dupfix_ptr(mc->pg[mc->top], mc->ki[mc->top], ksize);
      memcpy(ptr, key->iov_base, ksize);
    fix_parent:
      /* if overwriting slot 0 of leaf, need to update branch key if there is a parent page */
      if (mc->top && !mc->ki[mc->top]) {
        int shift = 0;
        do {
          cursor_enroot(mc, 1);
          ++shift;
        } while (mc->top && !mc->ki[mc->top]);

        err = MDBX_SUCCESS;
        if (mc->ki[mc->top]) {
          err = tree_propagate_key(mc, key);
          if (unlikely(err != MDBX_SUCCESS))
            return err;
        }

        if (likely(mc->stash >= shift)) {
          if (unlikely(mc->top + mc->stash + shift >= CURSOR_STACK_SIZE)) {
            /* The in-place overwrite above has been applied and the leftmost-path
             * key propagation (if any) has been done already, so this exit returns
             * an error after the operation's own change: the transaction must be
             * marked broken, exactly as cursor_push() does for its stack-limit exit
             * ("branch-pages loop" per mdbx.h - a corruption indicator needing a
             * crafted or corrupted tall thin tree).
             * https://github.com/Mithril-mine/libmdbx-devel/issues/870 */
            be_poor(mc);
            mc->txn->flags |= MDBX_TXN_ERROR;
            return MDBX_CURSOR_FULL;
          }
          cursor_undo_enroot(mc, shift);
        }
      }

      /* The in-place key/slot overwrite above is a write at the cursor's
       * own position. */
      be_filled(mc);
      PROBE_AGAINST_DANGLING_DBI(mc);
      if (CHECKS2_ENABLED()) {
        err = cursor_validate(mc);
        if (unlikely(err != MDBX_SUCCESS))
          return cursor_validate_failed(mc, err);
      }
      return MDBX_SUCCESS;
    }

  more:
    cASSERT0(mc, mc->stash == 0);
    PROBE_AGAINST_DANGLING_DBI(mc);
    if (CHECKS2_ENABLED()) {
      err = cursor_validate(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return cursor_validate_failed(mc, err);
    }
    node_t *const node = page_node(mc->pg[mc->top], mc->ki[mc->top]);

    /* Large/Overflow page overwrites need special handling */
    if (unlikely(node_flags(node) & N_BIG)) {
      const size_t dpages = (node_size(key, data) > env->leaf_nodemax) ? largechunk_npages(env, data->iov_len) : 0;

      const pgno_t pgno = node_largedata_pgno(node);
      pgr_t lp = page_get_large(mc, pgno, mc->pg[mc->top]->txnid);
      if (unlikely(lp.err != MDBX_SUCCESS))
        return lp.err;
      cASSERT0(mc, page_type(lp.page) == P_LARGE);

      /* Is the ov page from this txn (or a parent) and big enough? */
      const size_t ovpages = lp.page->pages;
      const size_t extra_threshold =
          (mc->tree == &mc->txn->dbs[FREE_DBI]) ? 1 : /* LY: add configurable threshold to keep reserve space */ 0;
      if (!is_frozen(mc->txn, lp.page) && ovpages >= dpages && ovpages <= dpages + extra_threshold) {
        /* yes, overwrite it. */
        if (!is_modifiable(mc->txn, lp.page)) {
          if (is_spilled(mc->txn, lp.page)) {
            lp = /* TODO: avoid search and get txn & spill-index from page_result */
                page_unspill(mc->txn, lp.page);
            if (unlikely(lp.err))
              return lp.err;
          } else {
            if (unlikely(!mc->txn->parent)) {
              ERROR("Unexpected not frozen/modifiable/spilled but shadowed %s "
                    "page %" PRIaPGNO " mod-txnid %" PRIaTXN ","
                    " without parent transaction, current txn %" PRIaTXN " front %" PRIaTXN,
                    "large/overflow", pgno, lp.page->txnid, mc->txn->txnid, mc->txn->front_txnid);
              return MDBX_PROBLEM;
            }

            /* It is writable only in a parent txn */
            page_t *np = page_shadow_alloc(mc->txn, ovpages);
            if (unlikely(!np))
              return MDBX_ENOMEM;

            memcpy(np, lp.page, PAGEHDRSZ); /* Copy header of page */
            err = page_dirty(mc->txn, lp.page = np, ovpages);
            if (unlikely(err != MDBX_SUCCESS))
              return err;
            if (MDBX_ENABLE_PGOP_STAT)
              mc->txn->env->lck->pgops.clone.weak += ovpages;
            cASSERT1(mc, txn_dpl_check(mc->txn));
          }
        }
        node_set_ds(node, data->iov_len);
        if (flags & MDBX_RESERVE)
          data->iov_base = page2payload(lp.page);
        else
          memcpy(page2payload(lp.page), data->iov_base, data->iov_len);
        /* The large value is rewritten within the existing overflow
         * pages: a write at the cursor's own position. */
        be_filled(mc);
        PROBE_AGAINST_DANGLING_DBI(mc);
        if (CHECKS2_ENABLED()) {
          err = cursor_validate(mc);
          if (unlikely(err != MDBX_SUCCESS))
            return cursor_validate_failed(mc, err);
        }
        return MDBX_SUCCESS;
      }

      cASSERT0(mc, mc->stash == 0);
      PROBE_AGAINST_DANGLING_DBI(mc);
      if ((err = page_retire(mc, lp.page)) != MDBX_SUCCESS)
        return err;
    } else {
      old_data.iov_len = node_ds(node);
      old_data.iov_base = node_data(node);
      cASSERT0(mc, ptr_disp(old_data.iov_base, old_data.iov_len) <= ptr_disp(mc->pg[mc->top], env->ps));

      /* DB has dups? */
      if (mc->tree->flags & MDBX_DUPSORT) {
        /* Prepare (sub-)page/sub-DB to accept the new item, if needed.
         * fp: old sub-page or a header faking it.
         * mp: new (sub-)page.
         * xdata: node data with new sub-page or sub-DB. */
        size_t growth = 0; /* growth in page size.*/
        page_t *mp = fp = xdata.iov_base = env->page_auxbuf;
        mp->pgno = mc->pg[mc->top]->pgno;

        /* Was a single item before, must convert now */
        if (!(node_flags(node) & N_DUP)) {
          /* does data match? */
          if (flags & MDBX_APPENDDUP) {
            const int cmp = mc->clc->v.cmp(data, &old_data);
            cASSERT1(mc, cmp != 0 || eq_fast(data, &old_data));
            if (unlikely(cmp <= 0))
              return MDBX_EKEYMISMATCH;
          } else if (unlikely(eq_fast(data, &old_data))) {
            cASSERT1(mc, mc->clc->v.cmp(data, &old_data) == 0);
            cASSERT0(mc, !"Should not happen since equal data should have been handled by batch dupfix" ||
                             batch_dupfix_done);
            if (flags & MDBX_NODUPDATA)
              return MDBX_KEYEXIST;
            /* data is match exactly byte-to-byte, nothing to update */
            rc = MDBX_SUCCESS;
            if (unlikely(batch_dupfix_done))
              goto batch_dupfix_continue;
            cASSERT0(mc, mc->stash == 0);
            return rc;
          }

          /* Just overwrite the current item */
          if (flags & MDBX_CURRENT) {
            cASSERT0(mc, node_size(key, data) <= env->leaf_nodemax);
            goto current;
          }

          /* Back up original data item */
          memcpy(old_singledup.iov_base = fp + 1, old_data.iov_base, old_singledup.iov_len = old_data.iov_len);

          /* Make sub-page header for the dup items, with dummy body */
          fp->flags = P_LEAF | P_SUBP;
          fp->lower = 0;
          xdata.iov_len = PAGEHDRSZ + old_data.iov_len + data->iov_len;
          if (mc->tree->flags & MDBX_DUPFIXED) {
            fp->flags |= P_DUPFIX;
            fp->dupfix_ksize = (uint16_t)data->iov_len;
            /* Будем создавать DUPFIX-страницу, как минимум с двумя элементами.
             * При коротких значениях и наличии свободного места можно сделать
             * некоторое резервирование места, чтобы при последующих добавлениях
             * не сразу расширять созданную под-страницу.
             * Резервирование в целом сомнительно (см ниже), но может сработать
             * в плюс (а если в минус то несущественный) при коротких ключах. */
            xdata.iov_len +=
                page_subleaf2_reserve(env, page_room(mc->pg[mc->top]) + old_data.iov_len, xdata.iov_len, data->iov_len);
            cASSERT0(mc, (xdata.iov_len & 1) == 0);
          } else {
            xdata.iov_len += 2 * (sizeof(indx_t) + NODESIZE) + (old_data.iov_len & 1) + (data->iov_len & 1);
          }
          cASSERT0(mc, (xdata.iov_len & 1) == 0);
          fp->upper = (uint16_t)(xdata.iov_len - PAGEHDRSZ);
          old_data.iov_len = xdata.iov_len; /* pretend olddata is fp */
        } else if (node_flags(node) & N_TREE) {
          /* Data is on sub-DB, just store it */
          flags |= N_DUP | N_TREE;
          goto dupsort_put;
        } else {
          /* Data is on sub-page */
          fp = old_data.iov_base;
          if (!MDBX_DISABLE_VALIDATION && unlikely(!subpage_geometry_ok(fp, old_data.iov_len))) {
            /* The nested upper/lower are crafted: the copy at
             * "fp->upper + PAGEHDRSZ" below would underflow its memcpy/memmove
             * length. (issue #176) */
            return bad_page(fp, "invalid nested %s-page lower(%u)/upper(%u) for size %zu\n",
                            is_dupfix_leaf(fp) ? "leaf2" : "leaf", fp->lower, fp->upper, old_data.iov_len - PAGEHDRSZ);
          }
          switch (flags) {
          default:
            growth = is_dupfix_leaf(fp) ? fp->dupfix_ksize : (node_size(data, nullptr) + sizeof(indx_t));
            if (page_room(fp) >= growth) {
              /* На текущей под-странице есть место для добавления элемента.
               * Оптимальнее продолжить использовать эту страницу, ибо
               * добавление вложенного дерева увеличит WAF на одну страницу. */
              goto continue_subpage;
            }
            /* На текущей под-странице нет места для еще одного элемента.
             * Можно либо увеличить эту под-страницу, либо вынести куст
             * значений во вложенное дерево.
             *
             * Продолжать использовать текущую под-страницу возможно
             * только пока и если размер после добавления элемента будет
             * меньше leaf_nodemax. Соответственно, при превышении
             * просто сразу переходим на вложенное дерево. */
            xdata.iov_len = old_data.iov_len + (growth += growth & 1);
            if (xdata.iov_len > env->subpage_limit)
              goto convert_to_subtree;

            /* Можно либо увеличить под-страницу, в том числе с некоторым
             * запасом, либо перейти на вложенное поддерево.
             *
             * Резервирование места на под-странице представляется сомнительным:
             *  - Резервирование увеличит рыхлость страниц, в том числе
             *    вероятность разделения основной/гнездовой страницы;
             *  - Сложно предсказать полезный размер резервирования,
             *    особенно для не-MDBX_DUPFIXED;
             *  - Наличие резерва позволяет съекономить только на перемещении
             *    части элементов основной/гнездовой страницы при последующих
             *    добавлениях в нее элементов. Причем после первого изменения
             *    размера под-страницы, её тело будет примыкать
             *    к неиспользуемому месту на основной/гнездовой странице,
             *    поэтому последующие последовательные добавления потребуют
             *    только передвижения в entries[].
             *
             * Соответственно, более важным/определяющим представляется
             * своевременный переход к вложеному дереву, но тут достаточно
             * сложный конфликт интересов:
             *  - При склонности к переходу к вложенным деревьям, суммарно
             *    в БД будет большее кол-во более рыхлых страниц. Это увеличит
             *    WAF, а также RAF при последовательных чтениях большой БД.
             *    Однако, при коротких ключах и большом кол-ве
             *    дубликатов/мультизначений, плотность ключей в листовых
             *    страницах основного дерева будет выше. Соответственно, будет
             *    пропорционально меньше branch-страниц. Поэтому будет выше
             *    вероятность оседания/не-вымывания страниц основного дерева из
             *    LRU-кэша, а также попадания в write-back кэш при записи.
             *  - Наоборот, при склонности к использованию под-страниц, будут
             *    наблюдаться обратные эффекты. Плюс некоторые накладные расходы
             *    на лишнее копирование данных под-страниц в сценариях
             *    нескольких обновлений дубликатов одного куста в одной
             *    транзакции.
             *
             * Суммарно наиболее рациональным представляется такая тактика:
             *  - Вводим три порога subpage_limit, subpage_room_threshold
             *    и subpage_reserve_prereq, которые могут быть
             *    заданы/скорректированы пользователем в ‰ от leaf_nodemax;
             *  - Используем под-страницу пока её размер меньше subpage_limit
             *    и на основной/гнездовой странице не-менее
             *    subpage_room_threshold свободного места;
             *  - Резервируем место только для 1-3 коротких dupfix-элементов,
             *    расширяя размер под-страницы на размер кэш-линии ЦПУ, но
             *    только если на странице не менее subpage_reserve_prereq
             *    свободного места.
             *  - По-умолчанию устанавливаем:
             *     subpage_limit = leaf_nodemax (1000‰);
             *     subpage_room_threshold = 0;
             *     subpage_reserve_prereq = leaf_nodemax (1000‰).
             */
            if (is_dupfix_leaf(fp))
              growth += page_subleaf2_reserve(env, page_room(mc->pg[mc->top]) + old_data.iov_len, xdata.iov_len,
                                              data->iov_len);
            else {
              /* TODO: Если добавить возможность для пользователя задавать
               * min/max размеров ключей/данных, то здесь разумно реализовать
               * тактику резервирования подобную dupfixed. */
            }
            break;

          case MDBX_CURRENT | MDBX_NODUPDATA:
          case MDBX_CURRENT:
          continue_subpage:
            fp->txnid = mc->txn->front_txnid;
            fp->pgno = mp->pgno;
            mc->subcur->cursor.pg[0] = fp;
            flags |= N_DUP;
            goto dupsort_put;
          }
          xdata.iov_len = old_data.iov_len + growth;
          cASSERT0(mc, (xdata.iov_len & 1) == 0);
        }

        fp_flags = fp->flags;
        if (xdata.iov_len > env->subpage_limit || node_size_len(node_ks(node), xdata.iov_len) > env->leaf_nodemax ||
            (env->subpage_room_threshold &&
             page_room(mc->pg[mc->top]) + node_size_len(node_ks(node), old_data.iov_len) <
                 env->subpage_room_threshold + node_size_len(node_ks(node), xdata.iov_len))) {
          /* Too big for a sub-page, convert to sub-DB */
        convert_to_subtree:
          fp_flags &= ~P_SUBP;
          nested_dupdb.dupfix_size = 0;
          nested_dupdb.flags = flags_db2sub(mc->tree->flags);
          if (mc->tree->flags & MDBX_DUPFIXED) {
            fp_flags |= P_DUPFIX;
            nested_dupdb.dupfix_size = fp->dupfix_ksize;
          }
          nested_dupdb.height = 1;
          nested_dupdb.branch_pages = 0;
          nested_dupdb.leaf_pages = 1;
          nested_dupdb.large_pages = 0;
          nested_dupdb.items = page_numkeys(fp);
          xdata.iov_len = sizeof(nested_dupdb);
          xdata.iov_base = &nested_dupdb;
          const pgr_t par = gc_alloc_single(mc);
          mp = par.page;
          if (unlikely(par.err != MDBX_SUCCESS))
            return par.err;
          mc->tree->leaf_pages += 1;
          cASSERT0(mc, env->ps > old_data.iov_len);
          growth = env->ps - (unsigned)old_data.iov_len;
          cASSERT0(mc, (growth & 1) == 0);
          flags |= N_DUP | N_TREE;
          nested_dupdb.root = mp->pgno;
          nested_dupdb.sequence = 0;
          nested_dupdb.mod_txnid = mc->txn->txnid;
          sub_root = mp;
          DEBUG("convert_to_subtree: new-root %p.%u flags 0x%x", __Wpedantic_format_voidptr(mp), mp->pgno, fp_flags);
        }
        if (mp != fp) {
          mp->flags = fp_flags;
          mp->txnid = mc->txn->front_txnid;
          mp->dupfix_ksize = fp->dupfix_ksize;
          mp->lower = fp->lower;
          cASSERT0(mc, fp->upper + growth < UINT16_MAX);
          mp->upper = fp->upper + (indx_t)growth;
          if (unlikely(fp_flags & P_DUPFIX)) {
            memcpy(page2payload(mp), page2payload(fp), page_numkeys(fp) * fp->dupfix_ksize);
            cASSERT0(mc, (((mp->dupfix_ksize & page_numkeys(mp)) ^ mp->upper) & 1) == 0);
          } else {
            cASSERT0(mc, (mp->upper & 1) == 0);
            memcpy(ptr_disp(mp, mp->upper + PAGEHDRSZ), ptr_disp(fp, fp->upper + PAGEHDRSZ),
                   old_data.iov_len - fp->upper - PAGEHDRSZ);
            memcpy(mp->entries, fp->entries, page_numkeys(fp) * sizeof(mp->entries[0]));
            for (size_t i = 0; i < page_numkeys(fp); i++) {
              cASSERT0(mc, mp->entries[i] + growth <= UINT16_MAX);
              mp->entries[i] += (indx_t)growth;
            }
          }
        }

        if (!insert_key)
          node_del(mc, 0);
        ref_data = &xdata;
        flags |= N_DUP;
        goto insert_node;
      }

      /* MDBX passes N_TREE in 'flags' to write a DB record */
      if (unlikely((node_flags(node) ^ flags) & N_TREE))
        return MDBX_INCOMPATIBLE;

    current:
      if (data->iov_len == old_data.iov_len) {
        cASSERT0(mc, EVEN_CEIL(key->iov_len) == EVEN_CEIL(node_ks(node)));
        /* same size, just replace it. Note that we could
         * also reuse this node if the new data is smaller,
         * but instead we opt to shrink the node in that case. */
        if (flags & MDBX_RESERVE)
          data->iov_base = old_data.iov_base;
        else if (!(mc->flags & z_inner)) {
          /* same size as the old data, so a zero length with a null
           * `data->iov_base` is legitimate and memcpy(dst, nullptr, 0) is
           * undefined behavior per C11 7.24.1p2 (trapped by UBSan); guard it
           * as the z_inner branch below and the node.c sites (#63) already do
           * (see <https://github.com/Mithril-mine/libmdbx-devel/issues/444>). */
          if (likely(data->iov_len))
            memcpy(old_data.iov_base, data->iov_base, data->iov_len);
        } else {
          cASSERT0(mc, page_numkeys(mc->pg[mc->top]) == 1);
          cASSERT0(mc, page_type_compat(mc->pg[mc->top]) == P_LEAF);
          cASSERT0(mc, node_ds(node) == 0);
          cASSERT0(mc, node_flags(node) == 0);
          cASSERT0(mc, key->iov_len < UINT16_MAX);
          node_set_ks(node, key->iov_len);
          if (likely(key->iov_len))
            memcpy(node_key(node), key->iov_base, key->iov_len);
          cASSERT0(mc, ptr_disp(node_key(node), node_ds(node)) < ptr_disp(mc->pg[mc->top], env->ps));
          goto fix_parent;
        }

        /* The same-size value is overwritten in place - a write at the
         * cursor's own position; with MDBX_RESERVE nothing is copied and
         * the caller's MDBX_val receives the record's data pointer, the
         * record still counts as written. */
        be_filled(mc);
        if (CHECKS2_ENABLED()) {
          err = cursor_validate(mc);
          if (unlikely(err != MDBX_SUCCESS))
            return cursor_validate_failed(mc, err);
        }
        PROBE_AGAINST_DANGLING_DBI(mc);
        return MDBX_SUCCESS;
      }
    }
    node_del(mc, 0);
  }

  ref_data = data;

insert_node:;
  const unsigned naf = flags & NODE_ADD_FLAGS;
  size_t nsize = is_dupfix_leaf(mc->pg[mc->top]) ? key->iov_len : leaf_size(env, key, ref_data);
  if (page_room(mc->pg[mc->top]) < nsize) {
    rc = page_split(mc, key, ref_data, P_INVALID, insert_key ? naf : naf | MDBX_SPLIT_REPLACE);
    if (rc == MDBX_SUCCESS && CHECKS2_ENABLED()) {
      rc = insert_key ? cursor_validate(mc) : cursor_validate_updating(mc);
      if (unlikely(rc != MDBX_SUCCESS))
        return cursor_validate_failed(mc, rc);
    }
    cASSERT0(mc, rc || mc->stash == 0);
  } else {
    /* There is room already in this leaf page. */
    if (is_dupfix_leaf(mc->pg[mc->top])) {
      cASSERT0(mc, !(naf & (N_BIG | N_TREE | N_DUP)) && ref_data->iov_len == 0);
      rc = node_add_dupfix(mc, mc->ki[mc->top], key);
    } else
      rc = node_add_leaf(mc, mc->ki[mc->top], key, ref_data, naf);
    if (likely(rc == MDBX_SUCCESS)) {
      /* Adjust other cursors pointing to mp */
      page_t *const mp = mc->pg[mc->top];
      const size_t dbi = cursor_dbi(mc);
      for (MDBX_cursor *m2 = mc->txn->cursors[dbi]; m2; m2 = m2->next) {
        MDBX_cursor *m3 = (mc->flags & z_inner) ? &m2->subcur->cursor : m2;
        if (!is_related(mc, m3) || m3->pg[mc->top] != mp)
          continue;
        if (m3->ki[mc->top] >= mc->ki[mc->top])
          m3->ki[mc->top] += insert_key;
        if (inner_pointed(m3))
          cursor_inner_refresh(m3, mp, m3->ki[mc->top]);
      }
      cASSERT0(mc, mc->stash == 0);
    }
  }

  if (likely(rc == MDBX_SUCCESS)) {
    /* Now store the actual data in the child DB. Note that we're
     * storing the user data in the keys field, so there are strict
     * size limits on dupdata. The actual data fields of the child
     * DB are all zero size. */
    if (flags & N_DUP) {
      MDBX_val empty;
    dupsort_put:
      empty.iov_len = 0;
      empty.iov_base = nullptr;
      node_t *node = page_node(mc->pg[mc->top], mc->ki[mc->top]);
#define SHIFT_MDBX_NODUPDATA_TO_MDBX_NOOVERWRITE 1
      STATIC_ASSERT((MDBX_NODUPDATA >> SHIFT_MDBX_NODUPDATA_TO_MDBX_NOOVERWRITE) == MDBX_NOOVERWRITE);
      unsigned inner_flags = MDBX_CURRENT | ((flags & MDBX_NODUPDATA) >> SHIFT_MDBX_NODUPDATA_TO_MDBX_NOOVERWRITE);
      if ((flags & MDBX_CURRENT) == 0) {
        inner_flags -= MDBX_CURRENT;
        rc = cursor_dupsort_setup(mc, node, mc->pg[mc->top]);
        if (unlikely(rc != MDBX_SUCCESS))
          goto dupsort_error;
      }
      subcur_t *const mx = mc->subcur;
      if (sub_root) {
        cASSERT0(mc, mx->nested_tree.height == 1 && mx->nested_tree.root == sub_root->pgno);
        mx->cursor.combo_state = z_inner;
        mx->cursor.pg[0] = sub_root;
        mx->cursor.ki[0] = 0;
      }
      if (old_singledup.iov_base) {
        /* converted, write the original data first */
        if (is_dupfix_leaf(mx->cursor.pg[0]))
          rc = node_add_dupfix(&mx->cursor, 0, &old_singledup);
        else
          rc = node_add_leaf(&mx->cursor, 0, &old_singledup, &empty, 0);
        if (unlikely(rc != MDBX_SUCCESS))
          goto dupsort_error;
        mx->cursor.tree->items = 1;
      }
      if (!(node_flags(node) & N_TREE) || sub_root) {
        page_t *const mp = mc->pg[mc->top];
        const intptr_t nkeys = page_numkeys(mp);
        const size_t dbi = cursor_dbi(mc);

        for (MDBX_cursor *m2 = mc->txn->cursors[dbi]; m2; m2 = m2->next) {
          if (!is_related(mc, m2) || m2->pg[mc->top] != mp)
            continue;
          if (m2->ki[mc->top] == mc->ki[mc->top]) {
            cursor_couple_t *cx = container_of(m2, cursor_couple_t, outer);
            cASSERT0(m2, cx->inner.cursor.clc == mx->cursor.clc);
            cx->inner.nested_tree = mx->nested_tree;
            cx->inner.cursor.pg[0] = mx->cursor.pg[0];
            if (old_singledup.iov_base) {
              cx->inner.cursor.combo_state = z_inner;
              cx->inner.cursor.ki[0] = 0;
            }
            DEBUG("Sub-dbi -%zu root page %" PRIaPGNO, cursor_dbi(m2), cx->inner.nested_tree.root);
          } else if (!insert_key && m2->ki[mc->top] < nkeys)
            cursor_inner_refresh(m2, mp, m2->ki[mc->top]);
        }
      }
      cASSERT0(mc, mc->subcur->nested_tree.items < PTRDIFF_MAX);
      const size_t probe = (size_t)mc->subcur->nested_tree.items;
#define SHIFT_MDBX_APPENDDUP_TO_MDBX_APPEND 1
      PROBE_AGAINST_DANGLING_DBI(mc);
      STATIC_ASSERT((MDBX_APPENDDUP >> SHIFT_MDBX_APPENDDUP_TO_MDBX_APPEND) == MDBX_APPEND);
      inner_flags |= (flags & MDBX_APPENDDUP) >> SHIFT_MDBX_APPENDDUP_TO_MDBX_APPEND;
      rc = cursor_put(&mc->subcur->cursor, data, &empty, inner_flags);
      if (flags & N_TREE) {
        void *db = node_data(node);
        mc->subcur->nested_tree.mod_txnid = mc->txn->txnid;
        memcpy(db, &mc->subcur->nested_tree, sizeof(tree_t));
        /* LY: fix other cursors positioned at the same key: their cached
         * copies of the nested tree record are stale after the insert
         * (issue #304). */
        for (MDBX_cursor *m2 = mc->txn->cursors[cursor_dbi(mc)]; m2; m2 = m2->next)
          if (is_related(mc, m2) && m2->pg[mc->top] == mc->pg[mc->top] && m2->ki[mc->top] == mc->ki[mc->top])
            *m2->subcur->cursor.tree = mc->subcur->nested_tree;
      } else {
        /* LY: the sub-page may grow, so the node's payload may shift within
         * the page and the other cursors pointing to this page must be
         * re-anchored (issue #304). */
        page_t *const page = mc->pg[mc->top];
        node = page_node(page, mc->ki[mc->top]);
        for (MDBX_cursor *m2 = mc->txn->cursors[cursor_dbi(mc)]; m2; m2 = m2->next) {
          if (!is_related(mc, m2) || m2->pg[mc->top] != page)
            continue;
          const node_t *inner = node;
          if (unlikely(m2->ki[mc->top] >= page_numkeys(page))) {
            m2->flags |= z_eof_hard | z_eof_soft | z_after_delete;
            inner_gone_unconditional(m2);
            continue;
          }
          if (m2->ki[mc->top] != mc->ki[mc->top]) {
            inner = page_node(page, m2->ki[mc->top]);
            if (node_flags(inner) != N_DUP)
              continue;
          } else
            m2->subcur->nested_tree = mc->subcur->nested_tree;
          m2->subcur->cursor.pg[0] = node_data(inner);
        }
      }
      insert_data = (probe != (size_t)mc->subcur->nested_tree.items);
    }
    /* Increment count unless we just replaced an existing item. */
    if (insert_data)
      mc->tree->items++;
    if (insert_key && unlikely(rc != MDBX_SUCCESS))
      goto dupsort_error;
    if (likely(rc == MDBX_SUCCESS)) {
      /* Every put that writes leaves the cursor on the written record
       * without the eof marks, as mdbx_cursor_put() promises in mdbx.h;
       * the no-seek MDBX_CURRENT leg and the append-equal leg arrive here
       * with those flags set and only be_filled() clears them. The
       * writing in-place exits carry their own refills above, the
       * nothing-writing exits keep the cursor (the comments sit at their
       * sites). */
      be_filled(mc);
      PROBE_AGAINST_DANGLING_DBI(mc);
      if (unlikely(batch_dupfix_done)) {
      batch_dupfix_continue:
        /* let caller know how many succeeded, if any */
        if ((*batch_dupfix_done += 1) < batch_dupfix_given) {
          data[0].iov_base = ptr_disp(data[0].iov_base, data[0].iov_len);
          insert_key = insert_data = false;
          old_singledup.iov_base = nullptr;
          sub_root = nullptr;
          /* Re-check the dirty room between the batch elements (issue #319,
           * item 10): a long batch must spill on the fly, exactly like the
           * same values put one by one, instead of running out of pages
           * with MDBX_TXN_FULL somewhere in the middle. */
          err = cursor_touch(mc, key, data);
          if (unlikely(err))
            return err;
          goto more;
        }
      }
      if (CHECKS2_ENABLED())
        rc = cursor_validate(mc);
      /* The failing result, the validation's own, marks
       * the transaction like any other error exit of the operation. */
      if (unlikely(rc != MDBX_SUCCESS))
        return cursor_validate_failed(mc, rc);
    }
    return rc;

  dupsort_error:
    if (unlikely(rc == MDBX_KEYEXIST)) {
      /* should not happen, we deleted that item */
      ERROR("Unexpected %i error while put to nested dupsort's hive", rc);
      rc = MDBX_PROBLEM;
    }
  }
  mc->txn->flags |= MDBX_TXN_ERROR;
  return rc;
}

int cursor_check_multiple(MDBX_cursor *mc, const MDBX_val *key, MDBX_val *data, unsigned flags) {
  (void)key;
  if (unlikely(flags & MDBX_RESERVE))
    return MDBX_EINVAL;
  if (unlikely(!(mc->tree->flags & MDBX_DUPFIXED)))
    return MDBX_INCOMPATIBLE;
  if (unlikely(data->iov_len == 0))
    return MDBX_BAD_VALSIZE; /* MDBX_DUPFIXED element size must be non-zero */
  const size_t number = data[1].iov_len;
  if (unlikely(number > MAX_MAPSIZE / 2 / (BRANCH_NODE_MAX(MDBX_MAX_PAGESIZE) - NODESIZE))) {
    /* checking for multiplication overflow */
    if (unlikely(number > MAX_MAPSIZE / 2 / data->iov_len))
      return MDBX_TOO_LARGE;
  }
  return MDBX_SUCCESS;
}

__hot int cursor_put_checklen(MDBX_cursor *mc, const MDBX_val *key, MDBX_val *data, unsigned flags) {
  cASSERT0(mc, (mc->flags & z_inner) == 0);
  if (unlikely(key->iov_len > mc->clc->k.lmax || key->iov_len < mc->clc->k.lmin))
    return MDBX_BAD_VALSIZE;
  if (unlikely(data->iov_len > mc->clc->v.lmax || data->iov_len < mc->clc->v.lmin))
    return MDBX_BAD_VALSIZE;

  uint64_t aligned_keybytes, aligned_databytes;
  MDBX_val aligned_key, aligned_data;
  if (mc->tree->flags & MDBX_INTEGERKEY) {
    if (key->iov_len == 8) {
      if (unlikely(7 & (uintptr_t)key->iov_base)) {
        /* copy instead of return error to avoid break compatibility */
        aligned_key.iov_base = bcopy_8(&aligned_keybytes, key->iov_base);
        aligned_key.iov_len = key->iov_len;
        key = &aligned_key;
      }
    } else if (key->iov_len == 4) {
      if (unlikely(3 & (uintptr_t)key->iov_base)) {
        /* copy instead of return error to avoid break compatibility */
        aligned_key.iov_base = bcopy_4(&aligned_keybytes, key->iov_base);
        aligned_key.iov_len = key->iov_len;
        key = &aligned_key;
      }
    } else
      return MDBX_BAD_VALSIZE;

    if (unlikely(mc->clc->k.lmin != mc->clc->k.lmax))
      mc->clc->k.lmin = mc->clc->k.lmax = key->iov_len;
  }
  if (mc->tree->flags & MDBX_INTEGERDUP) {
    if (data->iov_len == 8) {
      if (unlikely(7 & (uintptr_t)data->iov_base)) {
        if (unlikely(flags & MDBX_MULTIPLE)) {
          /* LY: использование alignof(uint64_t) тут не подходил из-за ошибок
           * MSVC и некоторых других компиляторов, когда для элементов
           * массивов/векторов обеспечивает выравнивание только на 4-х байтовых
           * границу и одновременно alignof(uint64_t) == 8. */
          if (MDBX_WORDBITS > 32 || (3 & (uintptr_t)data->iov_base) != 0)
            return MDBX_BAD_VALSIZE;
        } else {
          /* copy instead of return error to avoid break compatibility */
          aligned_data.iov_base = bcopy_8(&aligned_databytes, data->iov_base);
          aligned_data.iov_len = data->iov_len;
          data = &aligned_data;
        }
      }
    } else if (data->iov_len == 4) {
      if (unlikely(3 & (uintptr_t)data->iov_base)) {
        if (unlikely(flags & MDBX_MULTIPLE))
          return MDBX_BAD_VALSIZE;
        /* copy instead of return error to avoid break compatibility */
        aligned_data.iov_base = bcopy_4(&aligned_databytes, data->iov_base);
        aligned_data.iov_len = data->iov_len;
        data = &aligned_data;
      }
    } else
      return MDBX_BAD_VALSIZE;
    if (unlikely(mc->clc->v.lmin != mc->clc->v.lmax))
      mc->clc->v.lmin = mc->clc->v.lmax = data->iov_len;
  }
  return cursor_put(mc, key, data, flags);
}

__hot int cursor_del(MDBX_cursor *mc, unsigned flags) {
  if (unlikely(!is_filled(mc))) {
    if (!F_ISSET(mc->flags, z_inner | z_eof_hard))
      return MDBX_ENODATA;
    if (outer_next(cursor_outer(mc), nullptr, nullptr, MDBX_NEXT) != MDBX_SUCCESS)
      return MDBX_ENODATA;
  }

  int rc = cursor_touch(mc, nullptr, nullptr);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  page_t *mp = mc->pg[mc->top];
  cASSERT0(mc, is_modifiable(mc->txn, mp));
  if (!MDBX_DISABLE_VALIDATION && unlikely(!check_leaf_type(mc, mp))) {
    ERROR("unexpected leaf-page #%" PRIaPGNO " type 0x%x seen by cursor", mp->pgno, mp->flags);
    return MDBX_CORRUPTED;
  }
  if (is_dupfix_leaf(mp))
    goto del_key;

  node_t *node = page_node(mp, mc->ki[mc->top]);
  if (node_flags(node) & N_DUP) {
    if (flags & (MDBX_ALLDUPS | /* for compatibility */ MDBX_NODUPDATA)) {
      /* will subtract the final entry later */
      mc->tree->items -= mc->subcur->nested_tree.items - 1;
      PROBE_AGAINST_DANGLING_DBI(mc);
    } else {
      if ((node_flags(node) & N_TREE) == 0) {
        page_t *sp = node_data(node);
        cASSERT0(mc, is_subpage(sp));
        sp->txnid = mp->txnid;
        mc->subcur->cursor.pg[0] = sp;
      }
      if (unlikely(!is_filled(&mc->subcur->cursor))) {
        /* The outer cursor is filled but the inner one is past the tail of
         * the multi-values. A repeated delete after the last multi-value of
         * the key was consumed is a legal no-op (issue #301), while a
         * position reached by a seek forbids any CRUD (issue #305). */
        PROBE_AGAINST_DANGLING_DBI(mc);
        return inner_tail_deleted(&mc->subcur->cursor) ? MDBX_SUCCESS : MDBX_ENODATA;
      }
      rc = cursor_del(&mc->subcur->cursor, 0);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
      PROBE_AGAINST_DANGLING_DBI(mc);
      /* If sub-DB still has entries, we're done */
      if (mc->subcur->nested_tree.items) {
        if (node_flags(node) & N_TREE) {
          /* update table info */
          mc->subcur->nested_tree.mod_txnid = mc->txn->txnid;
          memcpy(node_data(node), &mc->subcur->nested_tree, sizeof(tree_t));
          /* fix other sub-DB cursors pointed at the same sub-tree */
          for (MDBX_cursor *m2 = mc->txn->cursors[cursor_dbi(mc)]; m2; m2 = m2->next) {
            if (is_related(mc, m2) && m2->pg[mc->top] == mp && m2->ki[mc->top] == mc->ki[mc->top])
              *m2->subcur->cursor.tree = mc->subcur->nested_tree;
          }
        } else {
          /* shrink sub-page */
          node = node_shrink(mp, mc->ki[mc->top], node);
          mc->subcur->cursor.pg[0] = node_data(node);
          /* fix other sub-DB cursors pointed at sub-pages on this page */
          for (MDBX_cursor *m2 = mc->txn->cursors[cursor_dbi(mc)]; m2; m2 = m2->next) {
            if (!is_related(mc, m2) || m2->pg[mc->top] != mp)
              continue;
            const node_t *inner = node;
            if (unlikely(m2->ki[mc->top] >= page_numkeys(mp))) {
              m2->flags |= z_eof_hard | z_eof_soft | z_after_delete;
              inner_gone_unconditional(m2);
              continue;
            }
            if (m2->ki[mc->top] != mc->ki[mc->top]) {
              inner = page_node(mp, m2->ki[mc->top]);
              if (node_flags(inner) != N_DUP)
                continue;
            } else
              m2->subcur->nested_tree = mc->subcur->nested_tree;
            m2->subcur->cursor.pg[0] = node_data(inner);
            MDBX_cursor *const mi = &m2->subcur->cursor;
            if (is_pointed(mi) && mi->ki[mi->top] >= page_numkeys(mi->pg[mi->top]))
              mi->flags = z_inner | z_eof_soft | z_eof_hard | z_inner_tail_deleted;
          }
        }
        /* After the delete the inner cursor may stay past the tail of the
         * multi-values (ki == page_numkeys): mark the state explicitly, so a
         * repeated delete is a legal no-op and CRUD may not go out of the
         * data bounds (issues #301/#305). */
        MDBX_cursor *const mi = &mc->subcur->cursor;
        /* After the delete consumed the last multi-value of the key, the
         * inner cursor stays on the last remaining value or past the tail
         * of the multi-values with the eof state: mark it explicitly, so a
         * repeated delete is a legal no-op, while CRUD from a seeked-to
         * position may not go out of the data bounds (issues #301/#305).
         * Not-filled implies the z_eof_hard eof-state (a hollow inner never
         * reaches this point: the key survived, the nested tree is live) —
         * a legitimate delete always finds the inner filled, so the no-op
         * cannot mask one. */
        if (!is_filled(mi))
          mi->flags |= z_inner_tail_deleted;
        mc->tree->items -= 1;
        cASSERT0(mc, mc->tree->items > 0 && mc->tree->height > 0 && mc->tree->root != P_INVALID);
        cASSERT0(mc, mc->stash < 1);
        PROBE_AGAINST_DANGLING_DBI(mc);
        return rc;
      }
      /* otherwise fall thru and delete the sub-DB */
    }

    if ((node_flags(node) & N_TREE) && mc->subcur->cursor.tree->height) {
      /* add all the child DB's pages to the free list */
      rc = tree_drop(&mc->subcur->cursor);
      if (unlikely(rc != MDBX_SUCCESS))
        goto fail;
    }
    for (MDBX_cursor *m2 = mc->txn->cursors[cursor_dbi(mc)]; m2; m2 = m2->next) {
      if (is_related_include(mc, m2) && m2->pg[mc->top] == mp && m2->ki[mc->top] == mc->ki[mc->top])
        inner_gone_unconditional(m2);
    }
    cASSERT0(mc, mc->stash < 1);
    PROBE_AGAINST_DANGLING_DBI(mc);
  } else {
    cASSERT0(mc, !inner_pointed(mc));
    /* MDBX passes N_TREE in 'flags' to delete a DB record */
    if (unlikely((node_flags(node) ^ flags) & N_TREE))
      return MDBX_INCOMPATIBLE;
  }

  /* add large/overflow pages to free list */
  if (node_flags(node) & N_BIG) {
    pgr_t lp = page_get_large(mc, node_largedata_pgno(node), mp->txnid);
    if (unlikely((rc = lp.err) || (rc = page_retire(mc, lp.page))))
      goto fail;
  }

del_key:
  mc->tree->items -= 1;
  const MDBX_dbi dbi = (MDBX_dbi)cursor_dbi(mc);
  indx_t ki = mc->ki[mc->top];
  mp = mc->pg[mc->top];
  cASSERT0(mc, is_leaf(mp));
  node_del(mc, mc->tree->dupfix_size);

  /* Adjust other cursors pointing to mp */
  for (MDBX_cursor *m2 = mc->txn->cursors[dbi]; m2; m2 = m2->next) {
    MDBX_cursor *m3 = (mc->flags & z_inner) ? &m2->subcur->cursor : m2;
    if (!is_related(mc, m3) || m3->pg[mc->top] != mp)
      continue;
    if (m3->ki[mc->top] == ki) {
      m3->flags |= z_after_delete;
      inner_gone(m3);
    } else {
      m3->ki[mc->top] -= m3->ki[mc->top] > ki;
      if (inner_pointed(m3))
        cursor_inner_refresh(m3, mp, m3->ki[mc->top]);
    }
  }
  inner_gone(mc);
  cASSERT0(mc, mc->stash == 0);
  PROBE_AGAINST_DANGLING_DBI(mc);

  rc = tree_rebalance(mc);
  if (unlikely(rc != MDBX_SUCCESS))
    goto fail;

  cASSERT0(mc, mc->stash < 1);
  mc->flags |= z_after_delete;
  if (unlikely(mc->top < 0)) {
    /* DB is totally empty now, just bail out.
     * Other cursors adjustments were already done
     * by rebalance and aren't needed here. */
    cASSERT0(mc, mc->tree->items == 0 && (mc->tree->root == P_INVALID || (is_inner(mc) && !mc->tree->root)) &&
                     mc->flags < 0);
    return MDBX_SUCCESS;
  }

  ki = mc->ki[mc->top];
  mp = mc->pg[mc->top];
  cASSERT0(mc, is_leaf(mc->pg[mc->top]));
  size_t nkeys = page_numkeys(mp);
  cASSERT0(mc, (mc->tree->items > 0 && nkeys > 0) || ((mc->flags & z_inner) && mc->tree->items == 0 && nkeys == 0));

  /* Adjust this and other cursors pointing to mp */
  const intptr_t top = /* может быть сброшен в -1 */ mc->top;
  for (MDBX_cursor *m2 = mc->txn->cursors[dbi]; m2; m2 = m2->next) {
    MDBX_cursor *m3 = (mc->flags & z_inner) ? &m2->subcur->cursor : m2;
    if (top > m3->top || m3->pg[top] != mp)
      continue;
    /* if m3 points past last node in page, find next sibling */
    if (m3->ki[top] >= nkeys) {
      rc = cursor_sibling_right(m3);
      if (rc == MDBX_NOTFOUND) {
        inner_gone(m3);
        rc = MDBX_SUCCESS;
        continue;
      }
      if (unlikely(rc != MDBX_SUCCESS))
        goto fail;
    }
    if (!m3->subcur)
      continue;
    if (!is_filled(m3)) {
      inner_gone_unconditional(m3);
      continue;
    }
    if (m3->ki[top] >= ki || /* уже переместились вправо */ m3->pg[top] != mp) {
      node = page_node(m3->pg[m3->top], m3->ki[m3->top]);
      if ((node_flags(node) & N_DUP) == 0) {
        inner_gone_unconditional(m3);
        continue;
      }
      /* Тут три варианта событий:
       * 1) Вложенный курсор уже инициализирован, у узла есть флаг N_TREE,
       *    соответственно дубликаты вынесены в отдельное дерево с корнем
       *    в отдельной странице = ничего корректировать не требуется.
       * 2) Вложенный курсор уже инициализирован, у узла нет флага N_TREE,
       *    соответственно дубликаты размещены на вложенной sub-странице.
       * 3) Курсор стоял на удалённом элементе, который имел одно значение,
       *    а после удаления переместился на следующий элемент с дубликатами.
       *    В этом случае вложенный курсор не инициализирован и теперь его
       *    нужно установить на первый дубликат. */
      if (is_pointed(&m3->subcur->cursor)) {
        if ((node_flags(node) & N_TREE) == 0) {
          cASSERT0(m3, m3->subcur->cursor.top == 0 && m3->subcur->nested_tree.height == 1);
          m3->subcur->cursor.pg[0] = node_data(node);
        }
      } else {
        rc = cursor_dupsort_setup(m3, node, m3->pg[m3->top]);
        if (unlikely(rc != MDBX_SUCCESS))
          goto fail;
        if (node_flags(node) & N_TREE) {
          rc = inner_first(&m3->subcur->cursor, nullptr);
          if (unlikely(rc != MDBX_SUCCESS))
            goto fail;
        }
        m3->flags |= z_after_delete;
      }
    }
  }

  cASSERT0(mc, mc->stash < 1);
  PROBE_AGAINST_DANGLING_DBI(mc);
  cASSERT0(mc, rc == MDBX_SUCCESS);
  if (CHECKS2_ENABLED())
    rc = cursor_validate(mc);
  /* The failing result, the validation's own, marks
   * the transaction like any other error exit of the operation. */
  if (unlikely(rc != MDBX_SUCCESS))
    return cursor_validate_failed(mc, rc);
  return rc;

fail:
  mc->txn->flags |= MDBX_TXN_ERROR;
  return rc;
}

/*----------------------------------------------------------------------------*/

__cold static csr_t dup_err_pair_normalize(MDBX_cursor *mc, csr_t ret) {
  /* The error exits of the N_DUP leg: cursor_dupsort_setup() has already
   * materialized the couple's inner cursor (on a sub-page dupset the setup
   * itself positions it; on a nested-tree dupset, N_DUP|N_TREE, the setup
   * leaves it fresh and the position is taken by the inner navigation - the
   * inner seek / inner_first()). Of that navigation's failures other than
   * NOTFOUND, the tree_search() failures be_poor() the inner themselves (a
   * check_leaf_type() rejection inside tree_search() included); the inner
   * stays positioned on a raw return after the descent has positioned the
   * stack, such as the check_leaf_type() rejection on the leaf of the seek's
   * own descent (got_node) or of cursor_bring()). With a fresh pre-state the
   * outer still carries its untouched z_fresh_mark - which byte-classifies as
   * hollow (flags < 0) - so an un-normalized exit leaves a hollow outer with
   * a positioned inner, which violates the is_hollow() precondition of
   * src/cursor.h and makes the next MDBX_GET_CURRENT abort a checking build.
   * The exit postcondition, by the result:
   *  - MDBX_BAD_VALSIZE keeps the wrong-size refusal contract (issue
   *    https://github.com/Mithril-mine/libmdbx-devel/issues/690): the outer
   *    stays at the sought key - the value position is not preserved (the
   *    setup repositions a sub-page dupset's inner to the dupset's first
   *    value, a nested-tree one stays fresh) - and only a hollow outer drops
   *    its inner position - by the raw `mc->flags < 0` test, since is_hollow()
   *    asserts the very precondition being repaired before answering;
   *  - MDBX_NOTFOUND is the miss and keeps the target_not_found shape (the
   *    hollow-normalization) for a hollow pre-state - which leaves the outer
   *    pointed as cursor_ops() requires for a miss on a non-empty table; for
   *    a filled pre-state (reachable only by craft, the inner_first() miss on
   *    an empty nested subtree) the helper changes nothing and the cursor
   *    stays filled at the sought key's node with the fresh inner - the exact
   *    flag stays as the descent left it, since clearing it would send
   *    cursor_put() down the insert path over the positioned pair;
   *  - every other error (the corruption class and the rest) leaves the whole
   *    couple poor by be_poor() - an error exit after the couple's setup must
   *    not leave it half-positioned (the cursor_bring() contour is normalized
   *    the same way, see cursor_bring_normalize_poor() above). The exact flag
   *    is cleared with the poor reset, keeping the exact-implies-success
   *    invariant for the readers of `csr.exact` together with an error
   *    result - cursor_put() (a stale exact flag would walk its insert path
   *    on the poor couple, i.e. the pg[-1]/ki[-1] reads behind the top == -1
   *    stack) and the doubtless legs of cursor_ops() - as the
   *    cursor_dupsort_setup() failure exit of this leg already does.
   * The same two exits serve a nested-tree dupset (N_DUP|N_TREE) as well.
   * See <https://github.com/Mithril-mine/libmdbx-devel/issues/917>. */
  if (ret.err != MDBX_BAD_VALSIZE && ret.err != MDBX_NOTFOUND) {
    ret.exact = false;
    be_poor(mc);
  } else if (mc->flags < 0) {
    inner_gone(mc);
  }
  return ret;
}

__hot csr_t cursor_seek(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data, MDBX_cursor_op op) {
  DKBUF_DEBUG;

  alignkey_t aligned;
  csr_t ret = {.exact = false, .err = check_key(mc, key, &aligned)};
  if (unlikely(ret.err != MDBX_SUCCESS))
    return ret;

  page_t *mp;
  node_t *node = nullptr;
  /* See if we're already on the right page */
  if (is_pointed(mc)) {
    mp = mc->pg[mc->top];
    cASSERT0(mc, is_leaf(mp));
    const size_t nkeys = page_numkeys(mp);
    if (unlikely(nkeys == 0)) {
      /* при создании первой листовой страницы */
      cASSERT0(mc, mc->top == 0 && mc->tree->height == 1 && mc->tree->branch_pages == 0 && mc->tree->leaf_pages == 1 &&
                       mc->ki[0] == 0);
      /* Логически верно, но нет смысла менять флаги, ибо это мимолетная/временная
       * ситуация до добавления элемента выше по стеку вызовов:
         mc->flags |= z_eof_soft | z_hollow; */
      ret.err = MDBX_NOTFOUND;
      return ret;
    }

    MDBX_val nodekey;
    if (is_dupfix_leaf(mp))
      nodekey = page_dupfix_key(mp, 0, mc->tree->dupfix_size);
    else {
      node = page_node(mp, 0);
      nodekey = get_key(node);
      inner_gone(mc);
    }
    int cmp = mc->clc->k.cmp(&aligned.key, &nodekey);
    if (cmp >= 0) {
      if (unlikely(cmp == 0)) {
        /* Probably happens rarely, but first node on the page was the one we wanted. */
        mc->ki[mc->top] = 0;
        ret.exact = true;
        goto got_node;
      }
      /* Искомый ключ больше первого на этой странице,
       * целевая позиция на этой странице, либо на последующих (ближе к концу). */
      if (likely(nkeys > 1)) {
        if (is_dupfix_leaf(mp)) {
          nodekey.iov_base = page_dupfix_ptr(mp, nkeys - 1, nodekey.iov_len);
        } else {
          node = page_node(mp, nkeys - 1);
          nodekey = get_key(node);
        }
        cmp = mc->clc->k.cmp(&aligned.key, &nodekey);
        if (cmp <= 0) {
          if (unlikely(cmp == 0)) {
            /* last node was the one we wanted */
            mc->ki[mc->top] = (indx_t)(nkeys - 1);
            ret.exact = true;
            goto got_node;
          }
          /* Искомый ключ между первым и последним на этой страницы,
           * поэтому пропускаем поиск по дереву и продолжаем только на текущей
           * странице. */
          /* Сравниваем с текущей позицией, ибо частным сценарием является такое
           * совпадение, но не делаем проверку если текущая позиция является
           * первой/последней и соответственно такое сравнение было выше. */
          if (mc->ki[mc->top] > 0 && mc->ki[mc->top] < nkeys - 1) {
            if (is_dupfix_leaf(mp)) {
              nodekey.iov_base = page_dupfix_ptr(mp, mc->ki[mc->top], nodekey.iov_len);
            } else {
              node = page_node(mp, mc->ki[mc->top]);
              nodekey = get_key(node);
            }
            cmp = mc->clc->k.cmp(&aligned.key, &nodekey);
            if (unlikely(cmp == 0)) {
              /* current node was the one we wanted */
              ret.exact = true;
              goto got_node;
            }
          }
          goto search_node;
        }
      }

      /* Если в стеке курсора есть страницы справа, то продолжим искать там. */
      cASSERT0(mc, mc->tree->height > mc->top);
      for (intptr_t i = 0; i < mc->top; i++)
        if ((size_t)mc->ki[i] + 1 < page_numkeys(mc->pg[i]))
          goto continue_other_pages;

      /* Ключ больше последнего. */
      mc->ki[mc->top] = (indx_t)nkeys;
      if (op < MDBX_SET_RANGE) {
      target_not_found:
        cASSERT0(mc, op == MDBX_SET || op == MDBX_SET_KEY || op == MDBX_GET_BOTH || op == MDBX_GET_BOTH_RANGE);
        /* Операция предполагает поиск конкретного ключа, который не найден.
         * Поэтому переводим курсор в неустановленное состояние, но без сброса
         * top, что позволяет работать fastpath при последующем поиске по дереву
         * страниц. */
        mc->flags |= z_hollow;
        if (mc->subcur)
          mc->subcur->cursor.flags |= z_hollow;
        ret.err = MDBX_NOTFOUND;
        return ret;
      }
      cASSERT0(mc, op == MDBX_SET_RANGE);
      mc->flags = z_eof_soft | z_eof_hard | (mc->flags & z_clear_mask);
      ret.err = MDBX_NOTFOUND;
      return ret;
    }

    if (mc->top == 0) {
      /* There are no other pages */
      mc->ki[mc->top] = 0;
      if (op >= MDBX_SET_RANGE)
        goto got_node;
      else
        goto target_not_found;
    }
  }
  cASSERT0(mc, !inner_pointed(mc));

continue_other_pages:
  ret.err = tree_search(mc, &aligned.key, 0);
  if (unlikely(ret.err != MDBX_SUCCESS))
    return ret;

  cASSERT0(mc, is_pointed(mc) && !inner_pointed(mc));
  mp = mc->pg[mc->top];
  MDBX_ANALYSIS_ASSUME(mp != nullptr);
  cASSERT0(mc, is_leaf(mp));

search_node:
  cASSERT0(mc, is_pointed(mc) && !inner_pointed(mc));
  sfr_t sr = tree_search_foliage(mc, &aligned.key);
  node = sr.node;
  ret.exact = sr.exact;
  if (!ret.exact) {
    if (op < MDBX_SET_RANGE)
      goto target_not_found;

    if (node == nullptr) {
      DEBUG("%s", "===> inexact leaf not found, goto sibling");
      ret.err = cursor_sibling_right(mc);
      if (unlikely(ret.err != MDBX_SUCCESS)) {
        if (likely(ret.err == MDBX_NOTFOUND)) {
          /* The exhausted sibling tail parks ki == numkeys - 1 with the eof
           * flags set (cursor_sibling_right()); the seek miss must hand the
           * same past-the-tail slot the fast path does, for MDBX_GET_CURRENT
           * refuses the whole eof zone. The normalization stands at
           * this call site, not inside cursor_sibling_right(): its tail
           * serves MDBX_NEXT as well, whose failed step keeps parking in
           * the readable state. */
          cASSERT0(mc, mc->ki[mc->top] == (indx_t)page_numkeys(mc->pg[mc->top]) - 1);
          mc->ki[mc->top] += 1;
        }
        return ret; /* no entries matched */
      }
      mp = mc->pg[mc->top];
      cASSERT0(mc, is_leaf(mp));
      if (!is_dupfix_leaf(mp))
        node = page_node(mp, 0);
    }
  }

got_node:
  cASSERT0(mc, is_pointed(mc) && !inner_pointed(mc));
  cASSERT0(mc, mc->ki[mc->top] < page_numkeys(mc->pg[mc->top]));
  if (!MDBX_DISABLE_VALIDATION && unlikely(!check_leaf_type(mc, mp))) {
    ERROR("unexpected leaf-page #%" PRIaPGNO " type 0x%x seen by cursor", mp->pgno, mp->flags);
    ret.err = MDBX_CORRUPTED;
    return ret;
  }

  if (is_dupfix_leaf(mp)) {
    if (op >= MDBX_SET_KEY)
      *key = page_dupfix_key(mp, mc->ki[mc->top], mc->tree->dupfix_size);
    be_filled(mc);
    ret.err = MDBX_SUCCESS;
    return ret;
  }

  if (node_flags(node) & N_DUP) {
    ret.err = cursor_dupsort_setup(mc, node, mp);
    if (unlikely(ret.err != MDBX_SUCCESS)) {
      /* The sub-page could not be materialized (corruption): the positioned
       * match is not a usable exact match, keep the exact/exact-implies-success
       * invariant. (issue #176) The cursor must be left poor, as any other
       * error path leaves it: otherwise the callers' postconditions (e.g. the
       * one asserted by cursor_ops()) are violated and a crafted database
       * aborts the checked builds (see
       * <https://github.com/Mithril-mine/libmdbx-devel/issues/454>). */
      be_poor(mc);
      ret.exact = false;
      return ret;
    }
    if (op >= MDBX_SET) {
      MDBX_ANALYSIS_ASSUME(mc->subcur != nullptr);
      if (node_flags(node) & N_TREE) {
        ret.err = inner_first(&mc->subcur->cursor, data);
        if (unlikely(ret.err != MDBX_SUCCESS))
          return dup_err_pair_normalize(mc, ret);
      } else if (data) {
        const page_t *inner_mp = mc->subcur->cursor.pg[0];
        cASSERT0(mc, is_subpage(inner_mp) && is_leaf(inner_mp));
        const size_t inner_ki = mc->subcur->cursor.ki[0];
        if (is_dupfix_leaf(inner_mp))
          *data = page_dupfix_key(inner_mp, inner_ki, mc->tree->dupfix_size);
        else
          *data = get_key(page_node(inner_mp, inner_ki));
      }
    } else {
      MDBX_ANALYSIS_ASSUME(mc->subcur != nullptr);
      ret = cursor_seek(&mc->subcur->cursor, data, nullptr, MDBX_SET_RANGE);
      if (unlikely(ret.err != MDBX_SUCCESS)) {
        if (ret.err == MDBX_NOTFOUND && op < MDBX_SET_RANGE)
          goto target_not_found;
        return dup_err_pair_normalize(mc, ret);
      }
      if (op == MDBX_GET_BOTH && !ret.exact)
        goto target_not_found;
    }
  } else if (likely(data)) {
    if (op <= MDBX_GET_BOTH_RANGE) {
      if (unlikely(data->iov_len < mc->clc->v.lmin || data->iov_len > mc->clc->v.lmax)) {
        ret.err = MDBX_BAD_VALSIZE;
        return ret;
      }
      MDBX_val aligned_data = *data;
      uint64_t aligned_databytes;
      if (mc->tree->flags & MDBX_INTEGERDUP) {
        if (aligned_data.iov_len == 8) {
          if (unlikely(7 & (uintptr_t)aligned_data.iov_base))
            /* copy instead of return error to avoid break compatibility */
            aligned_data.iov_base = bcopy_8(&aligned_databytes, aligned_data.iov_base);
        } else if (aligned_data.iov_len == 4) {
          if (unlikely(3 & (uintptr_t)aligned_data.iov_base))
            /* copy instead of return error to avoid break compatibility */
            aligned_data.iov_base = bcopy_4(&aligned_databytes, aligned_data.iov_base);
        } else {
          ret.err = MDBX_BAD_VALSIZE;
          return ret;
        }
      }
      MDBX_val actual_data;
      ret.err = node_read(mc, node, &actual_data, mc->pg[mc->top]);
      if (unlikely(ret.err != MDBX_SUCCESS))
        return ret;
      const int cmp = mc->clc->v.cmp(&aligned_data, &actual_data);
      if (cmp) {
        /* The key stores a single value and the sought one does not match it. For GET_BOTH no such pair
         * exists: the miss takes the hollow normalization of the misses above (target_not_found). For
         * GET_BOTH_RANGE a greater sought value means no value of the key is at or after it, and takes
         * that normalization too; a lesser sought value is not a miss and goes on below, for the single
         * value is exactly the first one at or after it. NOTFOUND must not leave the previous position
         * readable (https://github.com/Mithril-mine/libmdbx-devel/issues/674). */
        cASSERT0(mc, op == MDBX_GET_BOTH || op == MDBX_GET_BOTH_RANGE);
        if (op != MDBX_GET_BOTH_RANGE || cmp > 0)
          goto target_not_found;
      }
      *data = actual_data;
    } else {
      ret.err = node_read(mc, node, data, mc->pg[mc->top]);
      if (unlikely(ret.err != MDBX_SUCCESS))
        return ret;
    }
  }

  /* The key already matches in all other cases */
  if (op >= MDBX_SET_KEY)
    get_key_optional(node, key);

  DEBUG("==> cursor placed on key [%s], data [%s]", DKEY_DEBUG(key), DVAL_DEBUG(data));
  ret.err = MDBX_SUCCESS;
  be_filled(mc);
  return ret;
}

__hot int cursor_ops(MDBX_cursor *mc, MDBX_val *key, MDBX_val *data, const MDBX_cursor_op op) {
  if (op != MDBX_GET_CURRENT)
    DEBUG(">> cursor %p(0x%x), ops %u, key %p, value %p", __Wpedantic_format_voidptr(mc), mc->flags, op,
          __Wpedantic_format_voidptr(key), __Wpedantic_format_voidptr(data));
  int rc;

  cASSERT0(mc, mc->stash < 1);
  switch (op) {
  case MDBX_GET_CURRENT:
    cASSERT0(mc, (mc->flags & z_inner) == 0);
    if (unlikely(!is_filled(mc))) {
      if (is_hollow(mc))
        return MDBX_ENODATA;
      /* Not filled and not hollow means z_eof_hard: the whole eof zone
       * refuses, including the park physically on the last record
       * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/691),
       * whose readable exception lived here as the ki-vs-numkeys check.
       * cursor_put(MDBX_CURRENT) follows this answer through its internal
       * GET_CURRENT. */
      return MDBX_NOTFOUND;
    }
    if (mc->flags & z_after_delete)
      return outer_next(mc, key, data, MDBX_NEXT_NODUP);
    else if (inner_pointed(mc) && (mc->subcur->cursor.flags & z_after_delete))
      return outer_next(mc, key, data, MDBX_NEXT_DUP);
    else if (inner_pointed(mc) && unlikely(inner_tail_deleted(&mc->subcur->cursor)))
      /* the previous delete consumed the last multi-value of the key:
       * GET_CURRENT returns the next record (issue #301); the tail-deleted
       * mark implies the eof state, i.e. the inner is not filled */
      return outer_next(mc, key, data, MDBX_NEXT);
    else {
      const page_t *mp = mc->pg[mc->top];
      const node_t *node = page_node(mp, mc->ki[mc->top]);
      get_key_optional(node, key);
      if (!data)
        return MDBX_SUCCESS;
      if (node_flags(node) & N_DUP) {
        if (!MDBX_DISABLE_VALIDATION && unlikely(!mc->subcur))
          return unexpected_dupsort(mc);
        mc = &mc->subcur->cursor;
        if (unlikely(!is_filled(mc))) {
          if (is_hollow(mc))
            return MDBX_ENODATA;
          /* the inner's eof zone refuses as the outer's does */
          return MDBX_NOTFOUND;
        }
        mp = mc->pg[mc->top];
        if (is_dupfix_leaf(mp))
          *data = page_dupfix_key(mp, mc->ki[mc->top], mc->tree->dupfix_size);
        else
          *data = get_key(page_node(mp, mc->ki[mc->top]));
        return MDBX_SUCCESS;
      } else {
        cASSERT0(mc, !inner_pointed(mc));
        return node_read(mc, node, data, mc->pg[mc->top]);
      }
    }

  case MDBX_GET_BOTH:
  case MDBX_GET_BOTH_RANGE:
    if (unlikely(data == nullptr))
      return MDBX_EINVAL;
    if (unlikely(mc->subcur == nullptr))
      return MDBX_INCOMPATIBLE;
    /* fall through */
    __fallthrough;
  case MDBX_SET:
  case MDBX_SET_KEY:
  case MDBX_SET_RANGE:
    if (unlikely(key == nullptr))
      return MDBX_EINVAL;
    rc = cursor_seek(mc, key, data, op).err;
    if (rc == MDBX_SUCCESS)
      cASSERT0(mc, is_filled(mc));
    else if (rc == MDBX_NOTFOUND && mc->tree->items) {
      cASSERT0(mc, is_pointed(mc));
      /* SET_RANGE parks the past-the-end slot (Xa); every exact-seek op,
       * GET_BOTH_RANGE included (the single-value miss joins the hollow
       * normalization of cursor_seek()), hollows the couple. */
      cASSERT0(mc, op == MDBX_SET_RANGE || is_hollow(mc));
      cASSERT0(mc, op == MDBX_SET_RANGE || inner_hollow(mc));
    } else if (rc != MDBX_BAD_VALSIZE)
      /* A wrong key/data size is rejected by check_key() without touching the cursor, which stays
       * positioned and possibly filled; every other error leaves it poor (issue
       * https://github.com/Mithril-mine/libmdbx-devel/issues/690). */
      cASSERT0(mc, is_poor(mc) && !is_filled(mc));
    return rc;

  case MDBX_SEEK_AND_GET_MULTIPLE:
    if (unlikely(!key))
      return MDBX_EINVAL;
    rc = cursor_seek(mc, key, data, MDBX_SET).err;
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    __fallthrough /* fall through */;
  case MDBX_GET_MULTIPLE:
    if (unlikely(!data))
      return MDBX_EINVAL;
    if (unlikely((mc->tree->flags & MDBX_DUPFIXED) == 0))
      return MDBX_INCOMPATIBLE;
    if (unlikely(!is_filled(mc)))
      return MDBX_ENODATA;
    if (key) {
      const page_t *mp = mc->pg[mc->top];
      const node_t *node = page_node(mp, mc->ki[mc->top]);
      *key = get_key(node);
    }
    cASSERT0(mc, is_filled(mc));
    if (unlikely(!inner_filled(mc))) {
      if (inner_pointed(mc))
        return MDBX_ENODATA;
      const page_t *mp = mc->pg[mc->top];
      const node_t *node = page_node(mp, mc->ki[mc->top]);
      return node_read(mc, node, data, mp);
    }
    goto fetch_multiple;

  case MDBX_NEXT_MULTIPLE:
    if (unlikely(!data))
      return MDBX_EINVAL;
    if (unlikely(mc->subcur == nullptr || (mc->tree->flags & MDBX_DUPFIXED) == 0))
      return MDBX_INCOMPATIBLE;
    rc = outer_next(mc, key, data, MDBX_NEXT_DUP);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    else {
    fetch_multiple:
      cASSERT0(mc, is_filled(mc) && inner_filled(mc));
      MDBX_cursor *mx = &mc->subcur->cursor;
      data->iov_len = page_numkeys(mx->pg[mx->top]) * mx->tree->dupfix_size;
      data->iov_base = page2payload(mx->pg[mx->top]);
      mx->ki[mx->top] = (indx_t)page_numkeys(mx->pg[mx->top]) - 1;
      return MDBX_SUCCESS;
    }

  case MDBX_PREV_MULTIPLE:
    if (unlikely(!data))
      return MDBX_EINVAL;
    if (unlikely(mc->subcur == nullptr || (mc->tree->flags & MDBX_DUPFIXED) == 0))
      return MDBX_INCOMPATIBLE;
    /* From the readable eof-soft park the same law holds as in cursor_step(): any backward move
     * cancels the park up front, whatever the answer - both exits of cursor_sibling_left()
     * (SUCCESS and MDBX_NOTFOUND) must leave the couple without the mark, otherwise the following
     * MDBX_NEXT_MULTIPLE falls into the end-of-data early-return of cursor_step() although values
     * remain (issue https://github.com/Mithril-mine/libmdbx-devel/issues/967). The gate therefore
     * stands before the ENODATA entry rejection below, so a backward move from the park answers the
     * rejection already without the mark (the unpointed-inner entry, e.g. after the degenerate
     * NEXT_MULTIPLE of issue https://github.com/Mithril-mine/libmdbx-devel/issues/687), while the
     * unfilled entries the gate does not match (hollow, the eof-hard parks) keep their state as any
     * refusal without a move attempt. */
    if (is_eof_soft_park(mc))
      eof_soft_park_cancel(mc);
    if (unlikely(!is_filled(mc) || !inner_filled(mc)))
      return MDBX_ENODATA;
    rc = cursor_sibling_left(&mc->subcur->cursor);
    if (likely(rc == MDBX_SUCCESS))
      goto fetch_multiple;
    return rc;

  case MDBX_NEXT_DUP:
  case MDBX_NEXT:
  case MDBX_NEXT_NODUP:
    rc = outer_next(mc, key, data, op);
    /* The z_eof_hard flag reflects internal intermediate state and must not be exposed to outer code after an next-ops.
     * Elsewise a tree rebalance after deletion may going wrong. So just clear it in both cursors, but only when
     * positioned on an element: a past-the-tail position (ki == page_numkeys) must keep z_eof_hard, otherwise it would
     * read as positioned/filled and CRUD would go out of the data bounds (issue #305). */
    eof_hard_clear(mc);
    eof_hard_clear(&((cursor_couple_t *)mc)->inner.cursor);
    return rc;

  case MDBX_PREV_DUP:
  case MDBX_PREV:
  case MDBX_PREV_NODUP:
    return outer_prev(mc, key, data, op);

  case MDBX_FIRST:
    return outer_first(mc, key, data);
  case MDBX_LAST:
    return outer_last(mc, key, data);

  case MDBX_LAST_DUP:
  case MDBX_FIRST_DUP:
    if (unlikely(data == nullptr))
      return MDBX_EINVAL;
    if (unlikely(!is_filled(mc)))
      return MDBX_ENODATA;
    else {
      node_t *node = page_node(mc->pg[mc->top], mc->ki[mc->top]);
      get_key_optional(node, key);
      if ((node_flags(node) & N_DUP) == 0)
        return node_read(mc, node, data, mc->pg[mc->top]);
      else if (MDBX_DISABLE_VALIDATION || likely(mc->subcur))
        return ((op == MDBX_FIRST_DUP) ? inner_first : inner_last)(&mc->subcur->cursor, data);
      else
        return unexpected_dupsort(mc);
    }
    __unreachable();

  case MDBX_SET_UPPERBOUND:
  case MDBX_SET_LOWERBOUND:
    if (unlikely(key == nullptr || data == nullptr))
      return MDBX_EINVAL;
    else {
      MDBX_val save_data = *data;
      csr_t csr = cursor_seek(mc, key, data, MDBX_SET_RANGE);
      rc = csr.err;
      if (rc == MDBX_SUCCESS && csr.exact && mc->subcur) {
        csr.exact = false;
        if (!save_data.iov_base) {
          /* Avoiding search nested dupfix hive if no data provided.
           * This is changes the semantic of MDBX_SET_LOWERBOUND but avoid
           * returning MDBX_BAD_VALSIZE. */
        } else if (is_pointed(&mc->subcur->cursor)) {
          *data = save_data;
          csr = cursor_seek(&mc->subcur->cursor, data, nullptr, MDBX_SET_RANGE);
          rc = csr.err;
          if (rc == MDBX_NOTFOUND) {
            cASSERT0(mc, !csr.exact);
            rc = outer_next(mc, key, data, MDBX_NEXT_NODUP);
          }
        } else {
          int cmp = mc->clc->v.cmp(&save_data, data);
          csr.exact = (cmp == 0);
          if (cmp > 0)
            rc = outer_next(mc, key, data, MDBX_NEXT_NODUP);
        }
      }
      if (rc == MDBX_SUCCESS && !csr.exact)
        rc = MDBX_RESULT_TRUE;
      if (unlikely(op == MDBX_SET_UPPERBOUND)) {
        /* minor fixups for MDBX_SET_UPPERBOUND */
        if (rc == MDBX_RESULT_TRUE)
          /* already at great-than by MDBX_SET_LOWERBOUND */
          rc = MDBX_SUCCESS;
        else if (rc == MDBX_SUCCESS)
          /* exactly match, going next */
          rc = outer_next(mc, key, data, MDBX_NEXT);
      }
    }
    return rc;

  /* Doubtless API to positioning of the cursor at a specified key. */
  case MDBX_TO_KEY_LESSER_THAN:
  case MDBX_TO_KEY_LESSER_OR_EQUAL:
  case MDBX_TO_KEY_EQUAL:
  case MDBX_TO_KEY_GREATER_OR_EQUAL:
  case MDBX_TO_KEY_GREATER_THAN:
    if (unlikely(key == nullptr))
      return MDBX_EINVAL;
    else {
      csr_t csr = cursor_seek(mc, key, data, MDBX_SET_RANGE);
      rc = csr.err;
      if (csr.exact) {
        cASSERT0(mc, csr.err == MDBX_SUCCESS);
        if (op == MDBX_TO_KEY_LESSER_THAN)
          rc = outer_prev(mc, key, data, MDBX_PREV_NODUP);
        else if (op == MDBX_TO_KEY_GREATER_THAN)
          rc = outer_next(mc, key, data, MDBX_NEXT_NODUP);
      } else if (op < MDBX_TO_KEY_EQUAL && (rc == MDBX_NOTFOUND || rc == MDBX_SUCCESS))
        rc = outer_prev(mc, key, data, MDBX_PREV_NODUP);
      else if (op == MDBX_TO_KEY_EQUAL && rc == MDBX_SUCCESS)
        rc = MDBX_NOTFOUND;
    }
    return rc;

  /* Doubtless API to positioning of the cursor at a specified key-value pair
   * for multi-value hives. */
  case MDBX_TO_EXACT_KEY_VALUE_LESSER_THAN:
  case MDBX_TO_EXACT_KEY_VALUE_LESSER_OR_EQUAL:
  case MDBX_TO_EXACT_KEY_VALUE_EQUAL:
  case MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL:
  case MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN:
    if (unlikely(key == nullptr || data == nullptr))
      return MDBX_EINVAL;
    else {
      MDBX_val save_data = *data;
      csr_t csr = cursor_seek(mc, key, data, MDBX_SET_KEY);
      rc = csr.err;
      if (rc == MDBX_SUCCESS) {
        cASSERT0(mc, csr.exact);
        if (inner_pointed(mc)) {
          MDBX_cursor *const mx = &mc->subcur->cursor;
          csr = cursor_seek(mx, &save_data, nullptr, MDBX_SET_RANGE);
          rc = csr.err;
          /* copy the found value back after any successful nested seek, not
           * only on the exact match: ops without further moves (the
           * ..._GREATER_OR_EQUAL ones) would otherwise return the stale
           * first multi-value of the key while positioned at the found one
           * (issue #378) */
          if (rc == MDBX_SUCCESS)
            *data = save_data;
          if (csr.exact) {
            cASSERT0(mc, csr.err == MDBX_SUCCESS);
            if (op == MDBX_TO_EXACT_KEY_VALUE_LESSER_THAN)
              rc = inner_prev(mx, data);
            else if (op == MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN)
              rc = inner_next(mx, data);
          } else if (op < MDBX_TO_EXACT_KEY_VALUE_EQUAL && (rc == MDBX_NOTFOUND || rc == MDBX_SUCCESS))
            rc = inner_prev(mx, data);
          else if (op == MDBX_TO_EXACT_KEY_VALUE_EQUAL && rc == MDBX_SUCCESS)
            rc = MDBX_NOTFOUND;
          if (op == MDBX_TO_EXACT_KEY_VALUE_EQUAL && rc == MDBX_NOTFOUND) {
            /* The same uniform past-the-tail state as for TO_PAIR_EQUAL:
             * the position yields no data and forbids CRUD (issue #305). */
            if (is_pointed(mx) && mx->top >= 0) {
              mx->ki[mx->top] = (indx_t)page_numkeys(mx->pg[mx->top]);
              mx->flags = (mx->flags & z_inner) | z_eof_soft | z_eof_hard;
            }
          }
        } else {
          int cmp = mc->clc->v.cmp(data, &save_data);
          switch (op) {
          default:
            __unreachable();
          case MDBX_TO_EXACT_KEY_VALUE_LESSER_THAN:
            rc = (cmp < 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          case MDBX_TO_EXACT_KEY_VALUE_LESSER_OR_EQUAL:
            rc = (cmp <= 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          case MDBX_TO_EXACT_KEY_VALUE_EQUAL:
            rc = (cmp == 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          case MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL:
            rc = (cmp >= 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          case MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN:
            rc = (cmp > 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          }
        }
      }
    }
    return rc;

  case MDBX_TO_PAIR_LESSER_THAN:
  case MDBX_TO_PAIR_LESSER_OR_EQUAL:
  case MDBX_TO_PAIR_EQUAL:
  case MDBX_TO_PAIR_GREATER_OR_EQUAL:
  case MDBX_TO_PAIR_GREATER_THAN:
    if (unlikely(key == nullptr || data == nullptr))
      return MDBX_EINVAL;
    else {
      MDBX_val save_data = *data;
      csr_t csr = cursor_seek(mc, key, data, MDBX_SET_RANGE);
      rc = csr.err;
      if (csr.exact) {
        cASSERT0(mc, csr.err == MDBX_SUCCESS);
        if (inner_pointed(mc)) {
          MDBX_cursor *const mx = &mc->subcur->cursor;
          csr = cursor_seek(mx, &save_data, nullptr, MDBX_SET_RANGE);
          rc = csr.err;
          /* the seek wrote the found value into save_data, but the user's
           * *data still holds the first multi-value from the outer seek:
           * copy it back after any successful nested seek, not only on the
           * exact match - ops without further moves (the
           * ..._GREATER_OR_EQUAL ones) would otherwise return the stale
           * first multi-value while positioned at the found one (issue
           * #378) */
          if (rc == MDBX_SUCCESS)
            *data = save_data;
          if (csr.exact) {
            cASSERT0(mc, csr.err == MDBX_SUCCESS);
            if (op == MDBX_TO_PAIR_LESSER_THAN)
              rc = outer_prev(mc, key, data, MDBX_PREV);
            else if (op == MDBX_TO_PAIR_GREATER_THAN)
              rc = outer_next(mc, key, data, MDBX_NEXT);
          } else if (op < MDBX_TO_PAIR_EQUAL && (rc == MDBX_NOTFOUND || rc == MDBX_SUCCESS))
            rc = outer_prev(mc, key, data, MDBX_PREV);
          else if (op == MDBX_TO_PAIR_EQUAL && rc == MDBX_SUCCESS)
            rc = MDBX_NOTFOUND;
          else if (op > MDBX_TO_PAIR_EQUAL && rc == MDBX_NOTFOUND)
            rc = outer_next(mc, key, data, MDBX_NEXT);
          if (op == MDBX_TO_PAIR_EQUAL && rc == MDBX_NOTFOUND) {
            /* A miss among the multi-values must leave the inner cursor in
             * the one uniform past-the-tail state, regardless of where the
             * seek landed and of whether the dupset is a sub-page or a
             * nested tree: the position yields no data and forbids CRUD
             * (issue #305). */
            if (is_pointed(mx) && mx->top >= 0) {
              mx->ki[mx->top] = (indx_t)page_numkeys(mx->pg[mx->top]);
              mx->flags = (mx->flags & z_inner) | z_eof_soft | z_eof_hard;
            }
          }
        } else {
          int cmp = mc->clc->v.cmp(data, &save_data);
          switch (op) {
          default:
            __unreachable();
          case MDBX_TO_PAIR_LESSER_THAN:
            if (cmp >= 0)
              rc = outer_prev(mc, key, data, MDBX_PREV);
            break;
          case MDBX_TO_PAIR_LESSER_OR_EQUAL:
            if (cmp > 0)
              rc = outer_prev(mc, key, data, MDBX_PREV);
            break;
          case MDBX_TO_PAIR_EQUAL:
            rc = (cmp == 0) ? MDBX_SUCCESS : MDBX_NOTFOUND;
            break;
          case MDBX_TO_PAIR_GREATER_OR_EQUAL:
            if (cmp < 0)
              rc = outer_next(mc, key, data, MDBX_NEXT);
            break;
          case MDBX_TO_PAIR_GREATER_THAN:
            if (cmp <= 0)
              rc = outer_next(mc, key, data, MDBX_NEXT);
            break;
          }
        }
      } else if (op < MDBX_TO_PAIR_EQUAL && (rc == MDBX_NOTFOUND || rc == MDBX_SUCCESS))
        rc = outer_prev(mc, key, data, MDBX_PREV_NODUP);
      else if (op == MDBX_TO_PAIR_EQUAL && rc == MDBX_SUCCESS)
        rc = MDBX_NOTFOUND;
    }
    return rc;

  default:
    DEBUG("unhandled/unimplemented cursor operation %u", op);
    return MDBX_EINVAL;
  }
}

int cursor_check(const MDBX_cursor *mc, int txn_bad_bits) {
  if (unlikely(mc == nullptr))
    return MDBX_EINVAL;

  if (unlikely(mc->signature != cur_signature_live)) {
    if (mc->signature != cur_signature_ready4dispose)
      return MDBX_EBADSIGN;
    return (txn_bad_bits > MDBX_TXN_FINISHED) ? MDBX_EINVAL : MDBX_SUCCESS;
  }

  /* The transaction gate stands ahead of the drowned-cursor recognition:
   * check_txn() depends only on the transaction (signature, flags, thread
   * owner), but not on the cursor's dbi number. Therefore a write over a
   * read-only transaction answers MDBX_EACCES from here regardless of
   * whether the cursor is drowned and of its slot position (the release of
   * the top named slot is what effectively shrinks env->n_dbi behind the
   * released slot - the trailing-holes walk - so for a middle/reused slot
   * the cursor_drowned() predicate is false). Everything below depends on
   * the dbi number and stays behind the drowned gate: the ENSURE of the
   * trackability through cursor_is_tracked() (the txn->cursors[] list is
   * walked by cursor_dbi()), the cursor_dbi_changed() fast path of the
   * txn_bad_bits branch and its MDBX_TXN_HAS_CHILD leg with dbi_check().
   * Hoisting check_txn() ahead puts the ENSURE behind the same gate: for a
   * live but untracked cursor in a bad transaction the check_txn() code
   * answers instead of the ENSURE. */
  if (txn_bad_bits) {
    int rc = check_txn(mc->txn, txn_bad_bits & ~MDBX_TXN_HAS_CHILD);
    if (unlikely(rc != MDBX_SUCCESS)) {
      cASSERT0(mc, rc != MDBX_RESULT_TRUE);
      return rc;
    }
  }

  /* A drowned cursor: the table has vanished from the snapshot after a
   * foreign mdbx_drop(dbi, del=true)+commit or a synchronous slot release -
   * the slot label is written by dbi_update() at the commit of a foreign
   * transaction and by dbi_close_locked() from mdbx_dbi_close(), from
   * mdbx_drop(del=true) for a fresh handle and from the bail-out branch of
   * dbi_open_locked(), which closes only the slot claimed by that call (the
   * gone label does not close a foreign slot) (src/dbi.c, see
   * cursor_drowned() in src/cursor.h).
   * Recognize it ahead of cursor_is_tracked()/cursor_dbi()/
   * cursor_dbi_changed(), which for such a cursor assert or index by the
   * number of the released slot, and answer MDBX_BAD_DBI - as the other
   * operations of the same reader do through dbi_check()->dbi_import().
   * The cost: one predictable branch and one env->n_dbi load per cursor
   * API call; no cheaper way - without this branch the checks below work
   * by the wild dbi number.
   * https://github.com/Mithril-mine/libmdbx-devel/issues/976 */
  if (unlikely(cursor_drowned(mc)))
    return MDBX_BAD_DBI;

#if !defined(__SANITIZE_ADDRESS__)
  /* Проверяем что курсор в связанном списке для отслеживания.
   * Исключение допускается только для read-only операций для служебных/временных курсоров на стеке.
   * Но при включении ASAN и LTO компилятор может выносить размещение курсоров со стека очень далеко,
   * из-за чего эта проверка может ложно срабатывать.
   * Например, при вызове mdbx_estimate_distance() из mdbx_estimate_range(). */
  MDBX_MAYBE_UNUSED char stack_top[sizeof(void *)];
  ENSURE_OBJ(mc, cursor_is_tracked(mc) || (!(txn_bad_bits & txn_ro_flat) && stack_top < (char *)mc &&
                                           (char *)mc - stack_top < (ptrdiff_t)globals.sys_pagesize * 4));
#endif /* __SANITIZE_ADDRESS__ */

  if (txn_bad_bits) {
    int rc;
    if (likely((mc->txn->flags & MDBX_TXN_HAS_CHILD) == 0))
      /* связанная с курсором транзакций не имеет дочерних, курсор не требует затенения (возможно уже затенён) */
      return likely(!cursor_dbi_changed(mc)) ? MDBX_SUCCESS : MDBX_BAD_DBI;

    /* связанная с курсором транзакция имеет дочернюю, курсор необходимо затенить, либо DBI-хендл не валиден */
    cASSERT0(mc, (mc->txn->flags & txn_ro_flat) == 0 && mc->txn != mc->txn->env->txn && mc->txn->env->txn);
    rc = dbi_check(mc->txn->env->txn, cursor_dbi(mc));
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;

    /* В результате dbi_check() курсор должен быть затенён */
    cASSERT0(mc, (mc->txn->flags & txn_ro_flat) == 0 && mc->txn == mc->txn->env->txn);
    if (unlikely(mc->txn != mc->txn->env->txn))
      return MDBX_BAD_TXN;
  }

  return MDBX_SUCCESS;
}

int cursor_on_first(const MDBX_cursor *mc) {
  for (intptr_t i = 0; i <= mc->top; ++i) {
    if (mc->ki[i])
      return MDBX_RESULT_FALSE;
  }
  return MDBX_RESULT_TRUE;
}

int cursor_on_last(const MDBX_cursor *mc) {
  for (intptr_t i = 0; i <= mc->top; ++i) {
    size_t nkeys = page_numkeys(mc->pg[i]);
    if (mc->ki[i] < nkeys - 1)
      return MDBX_RESULT_FALSE;
  }
  return MDBX_RESULT_TRUE;
}
//-------------------------------------------------------------------------------------------------

static cdr_t cursor_distance_at(MDBX_cursor *iter, const MDBX_cursor *end, int level) {
  cdr_t tdr = {.err = MDBX_SUCCESS, .distance = 0};
  if (level < iter->top)
    iter->top_and_stash = (uint16_t)level;
  ASSERT(end->top >= iter->top);
  ASSERT(end->tree == iter->tree || memcmp(end->tree, iter->tree, sizeof(tree_t)) == 0);
  const int iter_ki = iter->ki[iter->top] + ((iter->flags & z_eof_hard) != 0 && level + 1 == iter->tree->height);
  const int end_ki = end->ki[iter->top] + ((end->flags & z_eof_hard) != 0 && level + 1 == iter->tree->height);
  if (iter->pg[iter->top] == end->pg[iter->top])
    tdr.distance = end_ki - iter_ki;
  else {
    tdr.distance = page_numkeys(iter->pg[iter->top]) - iter_ki;
    while (true) {
      tdr.err = cursor_sibling_right(iter);
      if (unlikely(tdr.err != MDBX_SUCCESS))
        return tdr;
      if (iter->pg[iter->top] == end->pg[iter->top])
        break;
      tdr.distance += page_numkeys(iter->pg[iter->top]);
    }
    tdr.distance += end_ki;
  }
  return tdr;
}

static cdr_t cursor_leaf_amount(const page_t *mp, intptr_t begin, intptr_t end) {
  cdr_t tdr = {.err = MDBX_SUCCESS, .distance = end - begin};
  intptr_t ki = begin;
  do {
    const node_t *node = page_node(mp, ki);
    const size_t dsize = node_ds(node);
    if (node->flags & N_TREE) {
      if (!MDBX_DISABLE_VALIDATION && unlikely(dsize < sizeof(tree_t))) {
        tdr.err = bad_page(mp, "invalid %s-db record size (%zu, expect %zu)\n", "nested", dsize, sizeof(tree_t));
        return tdr;
      }
      tree_t subtree;
      memcpy(&subtree, node_data(node), sizeof(tree_t));
      tdr.distance += (size_t)subtree.items - 1;
    } else if (node->flags & N_DUP) {
      if (!MDBX_DISABLE_VALIDATION && unlikely(node_ds(node) <= PAGEHDRSZ)) {
        tdr.err = bad_page(mp, "invalid nested/sub-page record size (%zu, expect %u)\n", dsize, PAGEHDRSZ);
        return tdr;
      }
      tdr.distance += page_numkeys(node_data(node)) - 1;
    }
  } while (++ki < end);
  return tdr;
}

cdr_t cursor_distance(MDBX_cursor *iter, const MDBX_cursor *end, int level) {
  ASSERT(iter->tree == end->tree);
  cdr_t tdr = {.err = MDBX_SUCCESS, .distance = 0};
  const intptr_t outer_diff_level = tree_diff_level(iter, end);
  if (unlikely(outer_diff_level < MDBX_RESULT_TRUE)) {
  beyond_end:
    tdr.err = MDBX_ENODATA;
    return tdr;
  }

  if (level < outer_diff_level)
    return tdr;

  if (!iter->subcur || level < iter->tree->height)
    return cursor_distance_at(iter, end, level);

  if (outer_diff_level == MDBX_RESULT_TRUE) {
    const int cmp = (iter->flags & z_eof_hard) - (end->flags & z_eof_hard);
    if (unlikely(cmp > 0))
      goto beyond_end;
    if (cmp == 0 && inner_pointed(iter)) {
      const intptr_t inner_diff_level = tree_diff_level(&iter->subcur->cursor, &end->subcur->cursor);
      if (unlikely(inner_diff_level < MDBX_RESULT_TRUE))
        goto beyond_end;
    }
  }

  /* запрошенный уровень предполагает учет multivalues/дубликатов */
  if (inner_pointed(iter) && iter->subcur->nested_tree.height <= 1) {
    /* the leaf amounts below count all duplicates of iter's node, so discount the ones before iter's position */
    MDBX_cursor first = iter->subcur->cursor;
    tdr.err = inner_first(&first, nullptr);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
    const cdr_t rank = cursor_distance_at(&first, &iter->subcur->cursor, level - iter->tree->height);
    tdr.err = rank.err;
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
    tdr.distance = 0 - rank.distance;
  }

  while (iter->pg[iter->top] != end->pg[iter->top]) {
    cdr_t leaf_tdr = cursor_leaf_amount(iter->pg[iter->top], iter->ki[iter->top], page_numkeys(iter->pg[iter->top]));
    tdr.distance += leaf_tdr.distance;
    tdr.err = leaf_tdr.err;
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
    tdr.err = cursor_sibling_right(iter);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
  }

  if (iter->ki[iter->top] < end->ki[iter->top]) {
    cdr_t leaf_tdr = cursor_leaf_amount(iter->pg[iter->top], iter->ki[iter->top], end->ki[iter->top]);
    tdr.distance += leaf_tdr.distance;
    tdr.err = leaf_tdr.err;
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
  }

  ASSERT(end->subcur);
  if (is_pointed(&end->subcur->cursor)) {
    iter->pg[iter->top] = end->pg[iter->top];
    iter->ki[iter->top] = end->ki[iter->top];
    tdr.err = cursor_dupsort_setup(iter, page_node(iter->pg[iter->top], iter->ki[iter->top]), iter->pg[iter->top]);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
    tdr.err = inner_first(&iter->subcur->cursor, nullptr);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;

    cdr_t subtree_tdr = cursor_distance_at(&iter->subcur->cursor, &end->subcur->cursor, level - iter->tree->height);
    tdr.distance += subtree_tdr.distance;
    tdr.err = subtree_tdr.err;
  }

  return tdr;
}

static cdr_t cursor_forward_at(MDBX_cursor *iter, size_t amount, int level) {
  if (level < iter->top)
    iter->top_and_stash = (uint16_t)level;

  cdr_t tdr = {.err = MDBX_SUCCESS, .distance = amount};
  size_t step = page_numkeys(iter->pg[iter->top]) - iter->ki[iter->top];
  while (tdr.distance >= step) {
    tdr.distance -= step;
    tdr.err = cursor_sibling_right(iter);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
    step = page_numkeys(iter->pg[iter->top]);
  }

  ASSERT(tdr.distance < step);
  iter->ki[iter->top] += (indx_t)tdr.distance;
  tdr.distance = 0;
  if (iter->top + 1 < iter->tree->height) {
    tdr.err = tree_deepen_edge(iter, Z_FIRST);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
  }
  if (iter->subcur) {
    inner_gone_unconditional(iter);
    const node_t *node = page_node(iter->pg[iter->top], iter->ki[iter->top]);
    if ((node_flags(node) & N_DUP)) {
      tdr.err = cursor_dupsort_setup(iter, node, iter->pg[iter->top]);
      if (unlikely(tdr.err != MDBX_SUCCESS))
        return tdr;
      tdr.err = inner_first(&iter->subcur->cursor, nullptr);
      if (unlikely(tdr.err != MDBX_SUCCESS))
        return tdr;
    }
  }

  be_filled(iter);
  return tdr;
}

static cdr_t cursor_backward_at(MDBX_cursor *iter, size_t amount, int level) {
  if (level < iter->top)
    iter->top_and_stash = (uint16_t)level;

  cdr_t tdr = {.err = MDBX_SUCCESS, .distance = amount};
  while (tdr.distance > iter->ki[iter->top]) {
    tdr.distance -= iter->ki[iter->top] + 1;
    tdr.err = cursor_sibling_left(iter);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
  }

  ASSERT(tdr.distance <= iter->ki[iter->top]);
  iter->ki[iter->top] -= (indx_t)tdr.distance;
  tdr.distance = 0;
  if (iter->top + 1 < iter->tree->height) {
    tdr.err = tree_deepen_edge(iter, Z_LAST);
    if (unlikely(tdr.err != MDBX_SUCCESS))
      return tdr;
  }
  if (iter->subcur) {
    inner_gone_unconditional(iter);
    const node_t *node = page_node(iter->pg[iter->top], iter->ki[iter->top]);
    if ((node_flags(node) & N_DUP)) {
      tdr.err = cursor_dupsort_setup(iter, node, iter->pg[iter->top]);
      if (unlikely(tdr.err != MDBX_SUCCESS))
        return tdr;
      tdr.err = inner_last(&iter->subcur->cursor, nullptr);
      if (unlikely(tdr.err != MDBX_SUCCESS))
        return tdr;
    }
  }

  be_filled(iter);
  return tdr;
}

int cursor_scroll_forward(MDBX_cursor *mc, intptr_t amount, int level) {
  ASSERT(amount > 0);
  if (level < mc->tree->height || !mc->subcur)
    return cursor_forward_at(mc, amount, level).err;

  /* запрошенный уровень предполагает учет multivalues/дубликатов */
  int err = MDBX_SUCCESS;
  if (inner_pointed(mc)) {
    cdr_t tdr = cursor_forward_at(&mc->subcur->cursor, amount, level - mc->tree->height);
    err = tdr.err;
    amount = tdr.distance + 1;
    if (unlikely(err != MDBX_NOTFOUND))
      return err;
    inner_gone_unconditional(mc);
  }

  while (true) {
    if (++mc->ki[mc->top] >= page_numkeys(mc->pg[mc->top])) {
      err = cursor_sibling_right(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }

    const node_t *node = page_node(mc->pg[mc->top], mc->ki[mc->top]);
    if ((node->flags & N_DUP) == 0) {
      if (unlikely(--amount == 0))
        return tree_deepen_edge(mc, Z_FIRST);
      continue;
    }

    err = cursor_dupsort_setup(mc, node, mc->pg[mc->top]);
    if (unlikely(err != MDBX_SUCCESS))
      return err;
    if ((size_t)amount <= mc->subcur->nested_tree.items) {
      err = inner_first(&mc->subcur->cursor, nullptr);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      return cursor_forward_at(&mc->subcur->cursor, (size_t)amount - 1, level - mc->tree->height).err;
    }
    amount -= (size_t)mc->subcur->nested_tree.items;
    inner_gone_unconditional(mc);
  }
}

int cursor_scroll_backward(MDBX_cursor *mc, intptr_t amount, int level) {
  ASSERT(amount > 0);
  if (level < mc->tree->height || !mc->subcur)
    return cursor_backward_at(mc, amount, level).err;

  /* запрошенный уровень предполагает учет multivalues/дубликатов */
  int err = MDBX_SUCCESS;
  if (inner_pointed(mc)) {
    cdr_t tdr = cursor_backward_at(&mc->subcur->cursor, amount, level - mc->tree->height);
    err = tdr.err;
    amount = tdr.distance + 1;
    if (unlikely(err != MDBX_NOTFOUND))
      return err;
    inner_gone_unconditional(mc);
  }

  while (true) {
    intptr_t ki = mc->ki[mc->top] - 1;
    /* mc->ki[mc->top] will be overwritten by cursor_sibling_left() in case ki < 0 here */
    mc->ki[mc->top] = (indx_t)ki;
    if (unlikely(ki < 0)) {
      err = cursor_sibling_left(mc);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }

    const node_t *node = page_node(mc->pg[mc->top], mc->ki[mc->top]);
    if ((node->flags & N_DUP) == 0) {
      if (unlikely(--amount == 0))
        return tree_deepen_edge(mc, Z_LAST);
      continue;
    }

    err = cursor_dupsort_setup(mc, node, mc->pg[mc->top]);
    if (unlikely(err != MDBX_SUCCESS))
      return err;
    if ((size_t)amount <= mc->subcur->nested_tree.items) {
      err = inner_last(&mc->subcur->cursor, nullptr);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      return cursor_backward_at(&mc->subcur->cursor, (size_t)amount - 1, level - mc->tree->height).err;
    }
    amount -= (size_t)mc->subcur->nested_tree.items;
    inner_gone_unconditional(mc);
  }
}

MDBX_MAYBE_UNUSED static intptr_t debug_cursor_distance(const MDBX_cursor *begin, const MDBX_cursor *end,
                                                        unsigned deepness) {
  intptr_t distance = 0;
  return (mdbx_cursor_distance(begin, end, &distance, deepness) == MDBX_SUCCESS) ? distance : INTPTR_MIN;
}

int cursor_distribute(const MDBX_cursor *begin, const MDBX_cursor *end, MDBX_cursor **array, size_t array_size,
                      int level) {
  const intptr_t outer_diff_level = tree_diff_level(begin, end);
  if (unlikely(outer_diff_level < MDBX_RESULT_TRUE))
    return MDBX_ENODATA;

  const intptr_t inner_diff_level = (outer_diff_level > MDBX_RESULT_TRUE || !inner_pointed(begin))
                                        ? MDBX_RESULT_TRUE
                                        : tree_diff_level(&begin->subcur->cursor, &end->subcur->cursor);
  if (outer_diff_level == MDBX_RESULT_TRUE && unlikely(inner_diff_level < MDBX_RESULT_TRUE))
    return MDBX_ENODATA;

  if (unlikely(level < outer_diff_level))
    return MDBX_RESULT_TRUE;
  if (unlikely(outer_diff_level == MDBX_RESULT_TRUE && inner_diff_level == MDBX_RESULT_TRUE)) {
    /* Курсоры begin и end совпадают */
    return MDBX_RESULT_TRUE;
  }

  cursor_couple_t iter_couple, end_couple;
  MDBX_cursor *const iter = cursor_clone_complete(begin, &iter_couple);
  end = cursor_clone_complete(end, &end_couple);
  cursor_copy_position(begin, iter);

  const cdr_t tdr = cursor_distance(iter, end, level);
  const size_t amount = tdr.distance;
  int rc = tdr.err;
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  ASSERT(tdr.distance > 0);
  cursor_copy_position(begin, iter);
  size_t processed = 0;
  for (size_t i = 0; i < array_size; ++i) {
    MDBX_cursor *const mc = array[i];
    if (unlikely(processed >= amount)) {
      be_poor(mc);
      rc = MDBX_RESULT_TRUE;
    } else {
      const size_t left_cursors = array_size - i;
      const size_t left_amount = amount - processed;
      const size_t chunk = (left_amount + left_cursors - 1) / left_cursors;
      int err = cursor_scroll_forward(iter, chunk, level);
      processed += chunk;
      VERBOSE("cursor %zu of %zu, chunk %zu of %zu, left %zu, distance %zi, expected %zi, err %i", i, array_size, chunk,
              amount, amount - processed, processed, debug_cursor_distance(begin, iter, level), err);
      if (unlikely(err != MDBX_SUCCESS)) {
        if (err != MDBX_NOTFOUND)
          return rc = err;
        be_poor(iter);
        processed = tdr.distance;
        rc = MDBX_RESULT_TRUE;
      } else {
        intptr_t cmp = cursor_cmp(iter, end);
        if (cmp == 0 && inner_pointed(end))
          cmp = cursor_cmp(&iter->subcur->cursor, &end->subcur->cursor);
        if (cmp > 0) {
          be_poor(iter);
          processed = tdr.distance;
          rc = MDBX_RESULT_TRUE;
        }
      }
      cursor_copy_position(iter, mc);
    }
  }
  return rc;
}
