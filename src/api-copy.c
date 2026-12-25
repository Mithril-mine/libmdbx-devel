/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

typedef struct compacting_context {
  MDBX_env *env;
  MDBX_txn *txn;
  MDBX_copy_flags_t flags;
  pgno_t first_unallocated;
  osal_condpair_t condpair;
  volatile unsigned head;
  volatile unsigned tail;
  uint8_t *write_buf[2];
  size_t write_len[2];
  /* Error code.  Never cleared once set.  Either thread can set it nonzero
   * to fail the copy.  The writer and every decision run under the condpair
   * mutex; the main thread may also read this volatile field without it (the
   * return of compacting_toggle_write_buffers()) - the field is a volatile
   * int, not an atomic, so the unlocked read is a formal race, benign: the
   * under-mutex re-checks catch the error (an atomic upgrade is a separate
   * decision). */
  volatile int error;
  mdbx_filehandle_t fd;
} ctx_t;

static int compacting_walk_tree(ctx_t *ctx, tree_t *tree);

#if defined(EPIPE) && !IS_WINDOWS
/* Blocks SIGPIPE on the current thread. A thread spawned while SIGPIPE is
 * blocked inherits the mask, so this single block at mdbx_env_copy2fd()'s
 * dispatch - the entry of both the compacting and the as-is copy, for both
 * the file and the pipe destinations - covers the calling thread's writes
 * and every helper thread spawned within. */
static int copy_block_sigpipe(sigset_t *saved_mask) {
  sigset_t block_set;
  sigemptyset(&block_set);
  sigaddset(&block_set, SIGPIPE);
  const int err = pthread_sigmask(SIG_BLOCK, &block_set, saved_mask);
  return err ? err : MDBX_SUCCESS;
}

/* Collects the pending SIGPIPE, if any. Restoring the mask, as well as a
 * thread's exit, with the signal pending would deliver it and kill the
 * process (at least OS X gives it to the process at a thread's exit, while
 * Linux simply discards a thread-directed pending signal). */
static void copy_sigpipe_collect(void) {
  sigset_t block_set;
  sigemptyset(&block_set);
  sigaddset(&block_set, SIGPIPE);
  int pending_signal = 0;
  if (sigpending(&block_set) == 0 && sigismember(&block_set, SIGPIPE))
    sigwait(&block_set, &pending_signal);
}

/* Collects a pending SIGPIPE, if any, and restores the saved mask. */
static void copy_sigpipe_done(const sigset_t *saved_mask) {
  copy_sigpipe_collect();
  pthread_sigmask(SIG_SETMASK, saved_mask, nullptr);
}
#endif /* EPIPE && !IS_WINDOWS */

/* Dedicated writer thread for compacting copy. */
__cold static THREAD_RESULT THREAD_CALL compacting_write_thread(void *arg) {
  ctx_t *const ctx = arg;
  /* SIGPIPE is already blocked here, inherited from copy2fd(). */

  osal_condpair_lock(&ctx->condpair);
  while (!ctx->error) {
    while (ctx->tail == ctx->head && !ctx->error) {
      int err = osal_condpair_wait(&ctx->condpair, true);
      if (err != MDBX_SUCCESS) {
        ctx->error = err;
        goto bailout;
      }
    }
    const unsigned toggle = ctx->tail & 1;
    size_t wsize = ctx->write_len[toggle];
    if (wsize == 0) {
      ctx->tail += 1;
      break /* EOF */;
    }
    ctx->write_len[toggle] = 0;
    uint8_t *ptr = ctx->write_buf[toggle];
    if (!ctx->error) {
      int err = osal_write(ctx->fd, ptr, wsize);
      if (err != MDBX_SUCCESS) {
        ctx->error = err;
        goto bailout;
      }
    }
    ctx->tail += 1;
    osal_condpair_signal(&ctx->condpair, false);
  }
bailout:
  /* Wake up a producer sleeping on the part=false cond: it waits with an
   * infinite timeout and re-checks ctx->error, so without this signal a failed
   * osal_write() would leave mdbx_env_copy() hanging forever. The signal is
   * issued while holding the lock, exactly as the normal loop does. */
  osal_condpair_signal(&ctx->condpair, false);
  osal_condpair_unlock(&ctx->condpair);
#if defined(EPIPE) && !IS_WINDOWS
  /* Collect the pending SIGPIPE, if its write was the one broken: at least
   * OS X gives a thread's pending signal to the process at the exit. */
  copy_sigpipe_collect();
#endif /* EPIPE */
  return (THREAD_RESULT)0;
}

/* Give buffer and/or MDBX_EOF to writer thread, await unused buffer. */
__cold static int compacting_toggle_write_buffers(ctx_t *ctx) {
  osal_condpair_lock(&ctx->condpair);
  eASSERT0(ctx->env, ctx->head - ctx->tail < 2 || ctx->error);
  ctx->head += 1;
  osal_condpair_signal(&ctx->condpair, true);
  while (!ctx->error && ctx->head - ctx->tail == 2 /* both buffers in use */) {
    /* In without-lck mode a read transaction has no reader slot and the
     * parking is impossible: the throttling silently skipped. */
    if (ctx->flags & MDBX_CP_THROTTLE_MVCC)
      mdbx_txn_park(ctx->txn, false);
    int err = osal_condpair_wait(&ctx->condpair, false);
    if (err == MDBX_SUCCESS && (ctx->flags & MDBX_CP_THROTTLE_MVCC) != 0)
      err = mdbx_txn_unpark(ctx->txn, false);
    if (err != MDBX_SUCCESS)
      ctx->error = err;
  }
  osal_condpair_unlock(&ctx->condpair);
  return ctx->error;
}

static int compacting_put_bytes(ctx_t *ctx, const void *src, size_t bytes, pgno_t pgno, pgno_t npages) {
  ASSERT(pgno == 0 || bytes > PAGEHDRSZ);
  while (bytes > 0) {
    const size_t side = ctx->head & 1;
    const size_t left = MDBX_ENVCOPY_WRITEBUF - ctx->write_len[side];
    if (left < (pgno ? PAGEHDRSZ : 1)) {
      int err = compacting_toggle_write_buffers(ctx);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      continue;
    }
    const size_t chunk = (bytes < left) ? bytes : left;
    void *const dst = ctx->write_buf[side] + ctx->write_len[side];
    if (src) {
      memcpy(dst, src, chunk);
      if (pgno) {
        ASSERT(chunk > PAGEHDRSZ);
        page_t *mp = dst;
        mp->pgno = pgno;
        if (mp->txnid == 0)
          mp->txnid = ctx->txn->txnid;
        if (mp->flags == P_LARGE) {
          ASSERT(bytes <= pgno2bytes(ctx->env, npages));
          mp->pages = npages;
        }
        pgno = 0;
      }
      src = ptr_disp(src, chunk);
    } else
      memset(dst, 0, chunk);
    bytes -= chunk;
    ctx->write_len[side] += chunk;
  }
  return MDBX_SUCCESS;
}

static int compacting_put_page(ctx_t *ctx, const page_t *mp, const size_t head_bytes, const size_t tail_bytes,
                               const pgno_t npages) {
  if (tail_bytes) {
    ASSERT(head_bytes + tail_bytes <= ctx->env->ps);
    ASSERT(npages == 1 && (page_type(mp) == P_BRANCH || page_type(mp) == P_LEAF));
  } else {
    ASSERT(head_bytes <= pgno2bytes(ctx->env, npages));
    ASSERT((npages == 1 && page_type(mp) == (P_LEAF | P_DUPFIX)) || page_type(mp) == P_LARGE);
  }

  const pgno_t pgno = ctx->first_unallocated;
  ctx->first_unallocated += npages;
  int err = compacting_put_bytes(ctx, mp, head_bytes, pgno, npages);
  if (unlikely(err != MDBX_SUCCESS))
    return err;
  err = compacting_put_bytes(ctx, nullptr, pgno2bytes(ctx->env, npages) - (head_bytes + tail_bytes), 0, 0);
  if (unlikely(err != MDBX_SUCCESS))
    return err;
  return compacting_put_bytes(ctx, ptr_disp(mp, ctx->env->ps - tail_bytes), tail_bytes, 0, 0);
}

__cold static int compacting_walk(ctx_t *ctx, MDBX_cursor *mc, pgno_t *const parent_pgno, txnid_t parent_txnid) {
  mc->top_and_stash = 0;
  mc->ki[0] = 0;
  int rc = page_get(mc, *parent_pgno, &mc->pg[0], parent_txnid);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  rc = tree_deepen_edge(mc, Z_FIRST);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  /* Make cursor pages writable */
  const intptr_t deep_limit = mc->top + 1;
  void *const buf = osal_malloc(pgno2bytes(ctx->env, deep_limit + 1));
  if (buf == nullptr)
    return MDBX_ENOMEM;

  void *ptr = buf;
  for (intptr_t i = 0; i <= mc->top; i++) {
    page_copy(ptr, mc->pg[i], ctx->env->ps);
    mc->pg[i] = ptr;
    ptr = ptr_disp(ptr, ctx->env->ps);
  }
  /* This is writable space for a leaf page. Usually not needed. */
  page_t *const leaf = ptr;

  while (mc->top >= 0) {
    page_t *mp = mc->pg[mc->top];
    const size_t nkeys = page_numkeys(mp);
    if (is_leaf(mp)) {
      if (!(mc->flags & z_inner) /* may have nested N_TREE or N_BIG nodes */) {
        for (size_t i = 0; i < nkeys; i++) {
          node_t *node = page_node(mp, i);
          if (node_flags(node) == N_BIG) {
            /* Need writable leaf */
            if (mp != leaf) {
              mc->pg[mc->top] = leaf;
              page_copy(leaf, mp, ctx->env->ps);
              mp = leaf;
              node = page_node(mp, i);
            }

            const pgr_t lp = page_get_large(mc, node_largedata_pgno(node), mp->txnid);
            if (unlikely((rc = lp.err) != MDBX_SUCCESS))
              goto bailout;
            const size_t datasize = node_ds(node);
            const pgno_t npages = largechunk_npages(ctx->env, datasize);
            poke_pgno(node_data(node), ctx->first_unallocated);
            rc = compacting_put_page(ctx, lp.page, PAGEHDRSZ + datasize, 0, npages);
            if (unlikely(rc != MDBX_SUCCESS))
              goto bailout;
          } else if (node_flags(node) & N_TREE) {
            /* @anchor: copy-walk-corrupt-node-size */
            if (!MDBX_DISABLE_VALIDATION && unlikely(node_ds(node) != sizeof(tree_t))) {
              ERROR("%s/%d: %s %u", "MDBX_CORRUPTED", MDBX_CORRUPTED, "invalid dupsort sub-tree node size",
                    (unsigned)node_ds(node));
              rc = MDBX_CORRUPTED;
              goto bailout;
            }

            /* Need writable leaf */
            if (mp != leaf) {
              mc->pg[mc->top] = leaf;
              page_copy(leaf, mp, ctx->env->ps);
              mp = leaf;
              node = page_node(mp, i);
            }

            tree_t *nested = nullptr;
            if (node_flags(node) & N_DUP) {
              rc = cursor_dupsort_setup(mc, node, mp);
              if (likely(rc == MDBX_SUCCESS)) {
                nested = &mc->subcur->nested_tree;
                rc = compacting_walk(ctx, &mc->subcur->cursor, &nested->root, mp->txnid);
              }
            } else {
              cASSERT0(mc, (mc->flags & z_inner) == 0 && mc->subcur == 0);
              cursor_couple_t *couple = container_of(mc, cursor_couple_t, outer);
              nested = &couple->inner.nested_tree;
              memcpy(nested, node_data(node), sizeof(tree_t));
              rc = compacting_walk_tree(ctx, nested);
            }
            if (unlikely(rc != MDBX_SUCCESS))
              goto bailout;
            memcpy(node_data(node), nested, sizeof(tree_t));
          }
        }
      }
    } else {
      mc->ki[mc->top]++;
      if (mc->ki[mc->top] < nkeys) {
        for (;;) {
          const node_t *node = page_node(mp, mc->ki[mc->top]);
          rc = page_get(mc, node_pgno(node), &mp, mp->txnid);
          if (unlikely(rc != MDBX_SUCCESS))
            goto bailout;
          mc->top_and_stash = mc->top + 1;
          /* @anchor: copy-walk-cursor-full */
          if (unlikely(mc->top >= deep_limit)) {
            rc = MDBX_CURSOR_FULL;
            goto bailout;
          }
          mc->ki[mc->top] = 0;
          if (!is_branch(mp)) {
            mc->pg[mc->top] = mp;
            break;
          }
          /* Whenever we advance to a sibling branch page,
           * we must proceed all the way down to its first leaf. */
          page_copy(mc->pg[mc->top], mp, ctx->env->ps);
        }
        continue;
      }
    }

    const pgno_t pgno = ctx->first_unallocated;
    if (likely(!is_dupfix_leaf(mp))) {
      rc = compacting_put_page(ctx, mp, PAGEHDRSZ + mp->lower, ctx->env->ps - (PAGEHDRSZ + mp->upper), 1);
    } else {
      rc = compacting_put_page(ctx, mp, PAGEHDRSZ + page_numkeys(mp) * mp->dupfix_ksize, 0, 1);
    }
    if (unlikely(rc != MDBX_SUCCESS))
      goto bailout;

    if (mc->top) {
      /* Update parent if there is one */
      node_set_pgno(page_node(mc->pg[mc->top - 1], mc->ki[mc->top - 1]), pgno);
      cursor_eject(mc);
    } else {
      /* Otherwise we're done */
      *parent_pgno = pgno;
      break;
    }
  }

bailout:
  osal_free(buf);
  return rc;
}

__cold static int compacting_walk_tree(ctx_t *ctx, tree_t *tree) {
  if (unlikely(tree->root == P_INVALID))
    return MDBX_SUCCESS; /* empty db */

  cursor_couple_t couple;
  memset(&couple, 0, sizeof(couple));
  couple.inner.cursor.signature = ~cur_signature_live;
  kvx_t kvx = {.clc = {.k = {.lmin = {INT_MAX}}, .v = {.lmin = {INT_MAX}}}};
  int rc = cursor_init4walk(&couple, ctx->txn, tree, &kvx);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  couple.outer.checking |= z_ignord | z_pagecheck;
  couple.inner.cursor.checking |= z_ignord | z_pagecheck;
  if (!tree->mod_txnid)
    tree->mod_txnid = ctx->txn->txnid;
  return compacting_walk(ctx, &couple.outer, &tree->root, tree->mod_txnid);
}

__cold static void compacting_fixup_meta(MDBX_env *env, meta_t *meta) {
  eASSERT0(env, meta->trees.gc.mod_txnid || meta->trees.gc.root == P_INVALID);
  eASSERT0(env, meta->trees.main.mod_txnid || meta->trees.main.root == P_INVALID);

  /* Calculate filesize taking in account shrink/growing thresholds */
  if (meta->geometry.first_unallocated != meta->geometry.now) {
    meta->geometry.now = meta->geometry.first_unallocated;
    const size_t aligner = pv2pages(meta->geometry.grow_pv ? meta->geometry.grow_pv : meta->geometry.shrink_pv);
    if (aligner) {
      const pgno_t aligned = pgno_ceil2os_pgno(env, meta->geometry.first_unallocated + aligner -
                                                        meta->geometry.first_unallocated % aligner);
      meta->geometry.now = aligned;
    }
  }

  if (meta->geometry.now < meta->geometry.lower)
    meta->geometry.now = meta->geometry.lower;
  if (meta->geometry.now > meta->geometry.upper)
    meta->geometry.now = meta->geometry.upper;

  /* Update signature */
  ASSERT(meta->geometry.now >= meta->geometry.first_unallocated);
  meta_sign_as_steady(meta);
}

/* Make resizable */
static void meta_make_sizeable(meta_t *meta) {
  meta->geometry.lower = MIN_PAGENO;
  if (meta->geometry.grow_pv == 0) {
    const pgno_t step = 1 + (meta->geometry.upper - meta->geometry.lower) / 42;
    meta->geometry.grow_pv = pages2pv(step);
  }
  if (meta->geometry.shrink_pv == 0) {
    const pgno_t step = pv2pages(meta->geometry.grow_pv) << 1;
    meta->geometry.shrink_pv = pages2pv(step);
  }
}

__cold static int copy_with_compacting(MDBX_env *env, MDBX_txn *txn, mdbx_filehandle_t fd, uint8_t *buffer,
                                       const bool dest_is_pipe, const MDBX_copy_flags_t flags) {
  const size_t meta_bytes = pgno2bytes(env, NUM_METAS);
  uint8_t *const data_buffer = buffer + ceil_powerof2(meta_bytes, globals.sys_pagesize);
  meta_t *const meta = meta_init_triplet(env, buffer);
  meta_set_txnid(env, meta, txn->txnid);

  if (flags & MDBX_CP_FORCE_DYNAMIC_SIZE)
    meta_make_sizeable(meta);

  /* copy canary sequences if present */
  if (txn->canary.v) {
    meta->canary = txn->canary;
    meta->canary.v = constmeta_txnid(meta);
  }

  if (txn->dbs[MAIN_DBI].root == P_INVALID) {
    /* When the DB is empty, handle it specially to
     * fix any breakage like page leaks from ITS#8174. */
    meta->trees.main.flags = txn->dbs[MAIN_DBI].flags;
    compacting_fixup_meta(env, meta);
    if (dest_is_pipe) {
      if (flags & MDBX_CP_THROTTLE_MVCC)
        mdbx_txn_park(txn, false);
      int rc = osal_write(fd, buffer, meta_bytes);
      if (likely(rc == MDBX_SUCCESS) && (flags & MDBX_CP_THROTTLE_MVCC) != 0)
        rc = mdbx_txn_unpark(txn, false);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
    }
  } else {
    /* Count free pages + GC pages. */
    cursor_couple_t couple;
    int rc = cursor_init(&couple.outer, txn, FREE_DBI);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    size_t gc_npages = txn->dbs[FREE_DBI].branch_pages + txn->dbs[FREE_DBI].leaf_pages + txn->dbs[FREE_DBI].large_pages;
    MDBX_val key, data;
    rc = outer_first(&couple.outer, &key, &data);
    while (rc == MDBX_SUCCESS) {
      const char *const reason = gc_check_rowdata(txn, data);
      /* @anchor: copy-gc-rowdata-corrupt */
      if (unlikely(reason)) {
        ERROR("%s/%d: %s", "MDBX_CORRUPTED", MDBX_CORRUPTED, reason);
        return MDBX_CORRUPTED;
      }
      const pnl_t pnl = data.iov_base;
      gc_npages += pnl_size(pnl);
      rc = outer_next(&couple.outer, &key, &data, MDBX_NEXT);
    }
    if (unlikely(rc != MDBX_NOTFOUND))
      return rc;

    meta->geometry.first_unallocated = txn->geo.first_unallocated - (pgno_t)gc_npages;
    meta->trees.main = txn->dbs[MAIN_DBI];

    ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    rc = osal_condpair_init(&ctx.condpair);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;

    memset(data_buffer, 0, 2 * (size_t)MDBX_ENVCOPY_WRITEBUF);
    ctx.write_buf[0] = data_buffer;
    ctx.write_buf[1] = data_buffer + (size_t)MDBX_ENVCOPY_WRITEBUF;
    ctx.first_unallocated = NUM_METAS;
    ctx.env = env;
    ctx.fd = fd;
    ctx.txn = txn;
    ctx.flags = flags;

    osal_thread_t thread;
    int thread_err = osal_thread_create(&thread, compacting_write_thread, &ctx);
    if (likely(thread_err == MDBX_SUCCESS)) {
      tree_t main_tree = meta->trees.main /* the walk reads the source root from here */;
      if (dest_is_pipe) {
        if (!meta->trees.main.mod_txnid)
          meta->trees.main.mod_txnid = txn->txnid;
        /* The meta goes out before the walk. The walk writes the root last, so its page number is known
         * in advance; a wrong guess means a used-pages mismatch, which fails the pipe copy below. */
        meta->trees.main.root = meta->geometry.first_unallocated - 1;
        compacting_fixup_meta(env, meta);
        if (flags & MDBX_CP_THROTTLE_MVCC)
          mdbx_txn_park(txn, false);
        rc = osal_write(fd, buffer, meta_bytes);
        if (likely(rc == MDBX_SUCCESS) && (flags & MDBX_CP_THROTTLE_MVCC) != 0)
          rc = mdbx_txn_unpark(txn, false);
      }
      if (likely(rc == MDBX_SUCCESS))
        rc = compacting_walk_tree(&ctx, &main_tree);
      if (!dest_is_pipe)
        meta->trees.main = main_tree;
      if (ctx.write_len[ctx.head & 1])
        /* toggle to flush non-empty buffers */
        compacting_toggle_write_buffers(&ctx);

      if (likely(rc == MDBX_SUCCESS) && unlikely(meta->geometry.first_unallocated != ctx.first_unallocated)) {
        /* @anchor: copy-post-walk-page-mismatch */
        if (ctx.first_unallocated > meta->geometry.first_unallocated) {
          ERROR("the source DB %s: post-compactification used pages %" PRIaPGNO " %c expected %" PRIaPGNO,
                "has double-used pages or other corruption", ctx.first_unallocated, '>',
                meta->geometry.first_unallocated);
          rc = MDBX_CORRUPTED; /* corrupted DB */
        }
        /* @anchor: copy-pipe-root-mismatch */
        if (ctx.first_unallocated < meta->geometry.first_unallocated) {
          WARNING("the source DB %s: post-compactification used pages %" PRIaPGNO " %c expected %" PRIaPGNO,
                  "has page leak(s)", ctx.first_unallocated, '<', meta->geometry.first_unallocated);
          if (dest_is_pipe)
            /* the root within already written meta-pages is wrong */
            rc = MDBX_CORRUPTED;
        }
        /* fixup meta */
        meta->geometry.first_unallocated = ctx.first_unallocated;
      }

      /* toggle with empty buffers to exit thread's loop */
      eASSERT0(env, (ctx.write_len[ctx.head & 1]) == 0);
      compacting_toggle_write_buffers(&ctx);
      thread_err = osal_thread_join(thread);
      eASSERT0(env, (ctx.tail == ctx.head && ctx.write_len[ctx.head & 1] == 0) || ctx.error);
    }
    osal_condpair_destroy(&ctx.condpair);
    if (unlikely(thread_err != MDBX_SUCCESS))
      return thread_err;
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    if (unlikely(ctx.error != MDBX_SUCCESS))
      return ctx.error;
    if (!dest_is_pipe)
      compacting_fixup_meta(env, meta);
  }

  if (flags & MDBX_CP_THROTTLE_MVCC)
    mdbx_txn_park(txn, false);

  /* Extend file if required */
  if (meta->geometry.now != meta->geometry.first_unallocated) {
    const size_t whole_size = pgno2bytes(env, meta->geometry.now);
    if (!dest_is_pipe)
      return osal_fsetsize(fd, whole_size);

    const size_t used_size = pgno2bytes(env, meta->geometry.first_unallocated);
    memset(data_buffer, 0, (size_t)MDBX_ENVCOPY_WRITEBUF);
    for (size_t offset = used_size; offset < whole_size;) {
      const size_t chunk =
          ((size_t)MDBX_ENVCOPY_WRITEBUF < whole_size - offset) ? (size_t)MDBX_ENVCOPY_WRITEBUF : whole_size - offset;
      int rc = osal_write(fd, data_buffer, chunk);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
      offset += chunk;
    }
  }
  return MDBX_SUCCESS;
}

//----------------------------------------------------------------------------

__cold static int copy_asis(MDBX_env *env, MDBX_txn *txn, mdbx_filehandle_t fd, uint8_t *buffer,
                            const bool dest_is_pipe, const MDBX_copy_flags_t flags) {
  const size_t meta_bytes = pgno2bytes(env, NUM_METAS);
  uint8_t *const data_buffer = buffer + ceil_powerof2(meta_bytes, globals.sys_pagesize);
  meta_t *const meta = meta_init_triplet(env, buffer);

  /* copy last/fresh meta-data from the txn */
  meta->geometry = txn->geo;
  meta->trees.gc = txn->dbs[FREE_DBI];
  meta->trees.main = txn->dbs[MAIN_DBI];
  if (flags & MDBX_CP_FORCE_DYNAMIC_SIZE)
    meta_make_sizeable(meta);
  if (txn->canary.v) {
    /* copy canary sequences if present */
    meta->canary = txn->canary;
    meta->canary.v = constmeta_txnid(meta);
  }
  meta_set_txnid(env, meta, txn->txnid);

  int rc = MDBX_SUCCESS;
  if (flags & MDBX_CP_THROTTLE_MVCC) {
    rc = mdbx_txn_park(txn, false);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  jitter4testing(false);
  if (dest_is_pipe) {
    rc = osal_write(fd, buffer, meta_bytes);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

#if MDBX_USE_COPYFILERANGE
  static bool copyfilerange_unavailable;
#if (defined(__linux__) || defined(__gnu_linux__))
  if (globals.linux_kernel_version >= 0x05030000 && globals.linux_kernel_version < 0x05130000)
    copyfilerange_unavailable = true;
#endif /* linux */
  bool not_the_same_filesystem = false;
  if (!copyfilerange_unavailable) {
    struct statfs statfs_info;
    if (fstatfs(fd, &statfs_info) || statfs_info.f_type == /* ECRYPTFS_SUPER_MAGIC */ 0xf15f)
      /* avoid use copyfilerange_unavailable() to ecryptfs due bugs */
      not_the_same_filesystem = true;
  }
#endif /* MDBX_USE_COPYFILERANGE */

  /* Copy the data */
  const size_t whole_size = pgno_ceil2os_bytes(env, txn->geo.end_pgno);
  const size_t used_size = pgno2bytes(env, txn->geo.first_unallocated);
  size_t offset = meta_bytes;
  while (rc == MDBX_SUCCESS && offset < used_size) {
    if (flags & MDBX_CP_THROTTLE_MVCC) {
      rc = mdbx_txn_unpark(txn, false);
      if (unlikely(rc != MDBX_SUCCESS))
        break;
    }

#if MDBX_USE_SENDFILE
    static bool sendfile_unavailable;
    if (dest_is_pipe && likely(!sendfile_unavailable)) {
      off_t in_offset = offset;
      const ssize_t written = sendfile(fd, env->lazy_fd, &in_offset, used_size - offset);
      if (likely(written > 0)) {
        offset = in_offset;
        if (flags & MDBX_CP_THROTTLE_MVCC)
          rc = mdbx_txn_park(txn, false);
        continue;
      }
      rc = MDBX_ENODATA;
      if (written == 0 || ignore_enosys_and_eagain(rc = errno) != MDBX_RESULT_TRUE)
        break;
      sendfile_unavailable = true;
    }
#endif /* MDBX_USE_SENDFILE */

#if MDBX_USE_COPYFILERANGE
    if (!dest_is_pipe && !not_the_same_filesystem && likely(!copyfilerange_unavailable)) {
      off_t in_offset = offset, out_offset = offset;
      size_t bytes = used_size - offset;
      int injected = 0;
      /* testing: copy a short first piece, then fail with the injected errno */
      MPROBE_FAULT(copy_file_range_midway_errno, injected);
      if (unlikely(injected) && offset == meta_bytes && bytes > 65536)
        bytes = 65536;
      ssize_t bytes_copied = -1;
      if (likely(!injected) || offset == meta_bytes)
        bytes_copied = copy_file_range(env->lazy_fd, &in_offset, fd, &out_offset, bytes, 0);
      else
        errno = injected;
      if (likely(bytes_copied > 0)) {
        offset = in_offset;
        if (flags & MDBX_CP_THROTTLE_MVCC)
          rc = mdbx_txn_park(txn, false);
        continue;
      }
      rc = MDBX_ENODATA;
      if (bytes_copied == 0)
        break;
      rc = errno;
      if (rc == EXDEV || rc == /* workaround for ecryptfs bug(s),
                                  maybe useful for others FS */
                             EINVAL)
        not_the_same_filesystem = true;
      else if (ignore_enosys_and_eagain(rc) == MDBX_RESULT_TRUE)
        copyfilerange_unavailable = true;
      else
        break;
    }
#endif /* MDBX_USE_COPYFILERANGE */

    /* fallback to portable */
    const size_t chunk =
        ((size_t)MDBX_ENVCOPY_WRITEBUF < used_size - offset) ? (size_t)MDBX_ENVCOPY_WRITEBUF : used_size - offset;
    /* copy to avoid EFAULT in case swapped-out */
    memcpy(data_buffer, ptr_disp(env->dxb_mmap.base, offset), chunk);
    if (flags & MDBX_CP_THROTTLE_MVCC) {
      rc = mdbx_txn_park(txn, false);
      if (unlikely(rc != MDBX_SUCCESS))
        break;
    }
    /* copy_file_range() above does not move the file position, so a file is written at the offset explicitly */
    rc = dest_is_pipe ? osal_write(fd, data_buffer, chunk) : osal_pwrite(fd, data_buffer, chunk, offset);
    offset += chunk;
  }

  /* Extend file if required */
  if (likely(rc == MDBX_SUCCESS) && whole_size != used_size) {
    if (!dest_is_pipe)
      rc = osal_fsetsize(fd, whole_size);
    else {
      memset(data_buffer, 0, (size_t)MDBX_ENVCOPY_WRITEBUF);
      for (offset = used_size; rc == MDBX_SUCCESS && offset < whole_size;) {
        const size_t chunk =
            ((size_t)MDBX_ENVCOPY_WRITEBUF < whole_size - offset) ? (size_t)MDBX_ENVCOPY_WRITEBUF : whole_size - offset;
        rc = osal_write(fd, data_buffer, chunk);
        offset += chunk;
      }
    }
  }

  return rc;
}

//----------------------------------------------------------------------------

__cold static int copy2fd(MDBX_txn *txn, mdbx_filehandle_t fd, MDBX_copy_flags_t flags, bool *touched,
                          bool drop_old_content) {
  if (unlikely(txn->flags & MDBX_TXN_DIRTY))
    return MDBX_BAD_TXN;

  int rc = MDBX_SUCCESS;
  const bool throttling_possible = (txn->flags & txn_ro_flat) != 0 && txn->ro.slot != nullptr;
  if (txn->flags & txn_ro_flat) {
    if ((flags & MDBX_CP_THROTTLE_MVCC) && throttling_possible) {
      rc = mdbx_txn_park(txn, true);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
    }
  } else if (unlikely(flags & (MDBX_CP_THROTTLE_MVCC | MDBX_CP_RENEW_TXN)))
    return MDBX_EINVAL;

  const int dest_is_pipe = osal_is_pipe(fd);
  if (MDBX_IS_ERROR(dest_is_pipe))
    return dest_is_pipe;

  if (!dest_is_pipe) {
    rc = osal_fseek(fd, 0);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  MDBX_env *const env = txn->env;
  const size_t buffer_size =
      pgno_ceil2os_bytes(env, NUM_METAS) +
      ceil_powerof2(((flags & MDBX_CP_COMPACT) ? 2 * (size_t)MDBX_ENVCOPY_WRITEBUF : (size_t)MDBX_ENVCOPY_WRITEBUF),
                    globals.sys_pagesize);

  uint8_t *buffer = nullptr;
  rc = osal_memalign_alloc(globals.sys_pagesize, buffer_size, (void **)&buffer);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  if (!dest_is_pipe) {
    if (touched)
      *touched = true /* even a partial write damages the destination */;
    if (drop_old_content)
      /* Drop the old content, otherwise it survives beyond the end of the copied
       * data and in the not-yet-used tail of the destination. This is done only
       * here, after all checks, so a rejected call leaves the file untouched. */
      rc = osal_fsetsize(fd, 0);

    /* Firstly write a stub to meta-pages.
     * Now we sure to incomplete copy will not be used. */
    memset(buffer, -1, pgno2bytes(env, NUM_METAS));
    if (likely(rc == MDBX_SUCCESS))
      rc = osal_write(fd, buffer, pgno2bytes(env, NUM_METAS));
  }

  int stall_ms = 0;
  /* testing: the parked copy stalls here, as on a slow destination, so a writer can oust it; the stall lasts while
   * the site stays armed, at most the stall_ms it was armed with */
  MPROBE_FAULT(copy_parked_stall_ms, stall_ms);
  if (unlikely(stall_ms > 0) && rc == MDBX_SUCCESS) {
    const uint64_t limit_16dot16 = (uint64_t)stall_ms * 65536u / 1000u;
    const uint64_t deadline =
        osal_monotime() + osal_16dot16_to_monotime((limit_16dot16 < UINT32_MAX) ? (uint32_t)limit_16dot16 : UINT32_MAX);
    do {
      osal_yield();
      stall_ms = 0;
      MPROBE_FAULT(copy_parked_stall_ms, stall_ms);
    } while (stall_ms > 0 && osal_monotime() < deadline);
  }

  if (likely(rc == MDBX_SUCCESS)) {
    /* nothing of the snapshot is copied yet, so an ousted transaction may be restarted here */
    rc = mdbx_txn_unpark(txn, (flags & MDBX_CP_RENEW_TXN) != 0);
    rc = (rc == MDBX_RESULT_TRUE) ? MDBX_SUCCESS : rc;
  }
  if (likely(rc == MDBX_SUCCESS)) {
    memset(buffer, 0, pgno2bytes(env, NUM_METAS));
#if defined(EPIPE) && !IS_WINDOWS
    /* The reader could close the destination pipe at any moment - including
     * during the slow startup under a debugger/sanitizer - so the whole copy,
     * including the calling thread's own writes, runs with SIGPIPE blocked
     * (the helper threads spawned within inherit the mask), and a failure
     * takes the bailout path with EPIPE instead of killing the process. */
    sigset_t saved_mask;
    const int mask_err = copy_block_sigpipe(&saved_mask);
#endif /* EPIPE */
    rc = ((flags & MDBX_CP_COMPACT) ? copy_with_compacting : copy_asis)(env, txn, fd, buffer, dest_is_pipe, flags);
#if defined(EPIPE) && !IS_WINDOWS
    if (likely(mask_err == MDBX_SUCCESS))
      copy_sigpipe_done(&saved_mask);
#endif /* EPIPE */
    /* Every corruption-indicator exit of the compacting copy - its walk's
     * deep-descent stack limit (MDBX_CURSOR_FULL) and its own corruption
     * checks (MDBX_CORRUPTED) - funnels to this one store: the codes indicate
     * corruption (per mdbx.h, "branch-pages loop") and must leave the
     * transaction the copy runs on marked broken, for a caller that ignores
     * the error must not keep the operation working (the
     * "cursor-full-marks-transaction" lemma of
     * docs/engineering/libmdbx-invariants/verification-catalog.md). copy_asis() returns neither
     * code, so the check is inert on the non-compacting leg. The one
     * exception to the unchanged return: an osal_thread_join() failure after
     * an indicator was already detected returns its own code instead, and
     * this store does not run - practically unreachable (EINVAL/ESRCH/EDEADLK
     * from pthread_join; on Windows WAIT_FAILED maps to the GetLastError()
     * code); whether the indicator should win there is the
     * owner's open question.
     * https://github.com/Mithril-mine/libmdbx-devel/issues/870 */
    /* @anchor: copy2fd-indicator-exit-marks-txn */
    if (unlikely(rc == MDBX_CORRUPTED || rc == MDBX_CURSOR_FULL))
      txn->flags |= MDBX_TXN_ERROR;

    if (likely(rc == MDBX_SUCCESS))
      rc = mdbx_txn_unpark(txn, false);
  }

  if (txn->flags & txn_ro_flat) {
    if ((flags & MDBX_CP_THROTTLE_MVCC) && throttling_possible)
      mdbx_txn_park(txn, true);
    else if (flags & MDBX_CP_DISPOSE_TXN)
      /* coverity[CHECKED_RETURN] */
      mdbx_txn_reset(txn);
  }

  if (!dest_is_pipe) {
    if (likely(rc == MDBX_SUCCESS) && (flags & MDBX_CP_DONT_FLUSH) == 0)
      rc = osal_fsync(fd, MDBX_SYNC_DATA | MDBX_SYNC_SIZE);

    /* Write actual meta */
    if (likely(rc == MDBX_SUCCESS))
      rc = osal_pwrite(fd, buffer, pgno2bytes(env, NUM_METAS), 0);

    if (likely(rc == MDBX_SUCCESS) && (flags & MDBX_CP_DONT_FLUSH) == 0)
      rc = osal_fsync(fd, MDBX_SYNC_DATA | MDBX_SYNC_IODQ);
  }

  osal_memalign_free(buffer);
  return rc;
}

__cold static int copy2pathname(MDBX_txn *txn, const pathchar_t *dest_path, MDBX_copy_flags_t flags) {
  if (unlikely(!dest_path || *dest_path == '\0'))
    return MDBX_EINVAL;

  /* The destination must not be the source database's own file or its lock
   * file: copying onto a live database destroys it, and per-process locks
   * cannot detect this under the legacy F_SETLK locking (no conflicts within
   * one process, and no flock is held on a data file in the operational
   * mode), see <https://github.com/Mithril-mine/libmdbx-devel/issues/450>. */
  osal_fileid_t dst_fileid;
  if (likely(osal_fileid_by_path(dest_path, &dst_fileid) == MDBX_SUCCESS)) {
    if (unlikely(osal_fileid_is_set(&txn->env->dxb_fileid) && osal_fileid_eq(&dst_fileid, &txn->env->dxb_fileid)))
      return MDBX_EINVAL;
    if (unlikely(osal_fileid_is_set(&txn->env->lck_fileid) && osal_fileid_eq(&dst_fileid, &txn->env->lck_fileid)))
      return MDBX_EINVAL;
  }

  /* The destination path must exist, but the destination file must not.
   * We don't want the OS to cache the writes, since the source data is
   * already in the OS cache. */
#if IS_WINDOWS
  const mdbx_mode_t mode = (mdbx_mode_t)-1;
#else
  /* Read/write for the owner, as for the lock file; the group gets no more than it has on the source file, which
   * may be private (0600). */
  struct stat src_stat;
  const mdbx_mode_t mode =
      S_IRUSR | S_IWUSR |
      (fstat(txn->env->lazy_fd, &src_stat) ? S_IRGRP | S_IWGRP : (src_stat.st_mode & (S_IRGRP | S_IWGRP)));
#endif
  mdbx_filehandle_t newfd = INVALID_HANDLE_VALUE;
  bool created_by_us = false;
  uint64_t pre_size = 0;
  int rc;
  if (flags & MDBX_CP_OVERWRITE) {
    /* First try to create the destination file exclusively. If it already
     * exists, it is not ours and must survive any failure of this call. */
    rc = osal_openfile(MDBX_OPEN_COPY_EXCL, txn->env, dest_path, &newfd, mode);
    if (rc == MDBX_SUCCESS) {
      created_by_us = true;
    } else if (rc == MDBX_EEXIST
#if IS_WINDOWS
               || rc == ERROR_FILE_EXISTS || rc == ERROR_ALREADY_EXISTS
#endif
    ) {
      rc = osal_openfile(MDBX_OPEN_COPY_OVERWRITE, txn->env, dest_path, &newfd, mode);
      if (likely(rc == MDBX_SUCCESS)) {
        created_by_us = false;
        if (unlikely(osal_filesize(newfd, &pre_size) != MDBX_SUCCESS))
          pre_size = (uint64_t)-1;
      }
    }
  } else {
    rc = osal_openfile(MDBX_OPEN_COPY_EXCL, txn->env, dest_path, &newfd, mode);
    created_by_us = (rc == MDBX_SUCCESS);
  }
  if (unlikely(rc != MDBX_SUCCESS))
    /* A failed open says nothing about the path (EMFILE, ENFILE or ENOMEM come before the existence check), so
     * nothing is removed here; osal_openfile() removes a file it has just created exclusively and then rejected. */
    return rc;

#if IS_WINDOWS
  /* no locking required since the file opened with ShareMode == 0 */
  const bool locked_by_other = false;
#else
  const int err_fcntl = lck_op(newfd, MDBX_F_SETLK, F_WRLCK, 0, OFF_T_MAX);

  const int err_flock =
#ifdef LOCK_EX
      flock(newfd, LOCK_EX | LOCK_NB) ? errno : MDBX_SUCCESS;
#else
      MDBX_ENOSYS;
#endif /* LOCK_EX */

  const int err_check_fs_local =
      /* avoid call osal_check_fs_local() on success */
      (!err_fcntl && !err_flock && MDBX_CHECKING < 1) ? MDBX_SUCCESS :
#if !defined(__ANDROID_API__) || __ANDROID_API__ >= 24
                                                      osal_check_fs_local(newfd, 0);
#else
                                                      MDBX_ENOSYS;
#endif

  const bool flock_may_fail =
#if defined(__linux__) || defined(__gnu_linux__)
      err_check_fs_local != 0;
#else
      true;
#endif /* Linux */

  if (!err_fcntl &&
      (osal_is_sharing_violation_error(err_flock) || ignore_enosys_and_eremote(err_flock) == MDBX_RESULT_TRUE)) {
    rc = err_flock;
    if (flock_may_fail) {
      WARNING("ignore %s(%" MDBX_PRIsPATH ") error %d: since %s done, local/remote-fs check %d", "flock", dest_path,
              err_flock, "fcntl-lock", err_check_fs_local);
      rc = MDBX_SUCCESS;
    }
  } else if (!err_flock && err_check_fs_local == MDBX_RESULT_TRUE &&
             ignore_enosys_and_eremote(err_fcntl) == MDBX_RESULT_TRUE) {
    WARNING("ignore %s(%" MDBX_PRIsPATH ") error %d: since %s done, local/remote-fs check %d", "fcntl-lock", dest_path,
            err_fcntl, "flock", err_check_fs_local);
  } else if (err_fcntl || err_flock) {
    ERROR("file-lock(%" MDBX_PRIsPATH ") failed: fcntl-lock %d, flock %d, local/remote-fs check %d", dest_path,
          err_fcntl, err_flock, err_check_fs_local);
    if (err_fcntl == ENOLCK || err_flock == ENOLCK)
      rc = ENOLCK;
    else if (err_fcntl == EBUSY || err_flock == EBUSY)
      rc = EBUSY;
    else if (err_fcntl == EWOULDBLOCK || err_flock == EWOULDBLOCK)
      rc = EWOULDBLOCK;
    else if (EWOULDBLOCK != EAGAIN && (err_fcntl == EAGAIN || err_flock == EAGAIN))
      rc = EAGAIN;
    else
      rc = (err_fcntl && ignore_enosys_and_eremote(err_fcntl) != MDBX_RESULT_TRUE) ? err_fcntl : err_flock;
  }

  /* A lock conflict means that another process (e.g. a concurrent copy) owns
   * the file, even if this call has just created it. */
  /* @anchor: api-copy-locked-by-other-branch */
  const bool locked_by_other = osal_is_sharing_violation_error(rc);
#endif /* Windows / POSIX */

  bool touched = false;
  if (rc == MDBX_SUCCESS)
    rc = copy2fd(txn, newfd, flags, &touched, pre_size > 0);

  int err = osal_closefile(newfd);
  if (rc == MDBX_SUCCESS && err != rc)
    rc = err;
  if (rc != MDBX_SUCCESS) {
    /* Remove the destination only when this call damaged it: either we started
     * writing to the file, or we created it and no other process holds it. A
     * pre-existing file that we failed before writing to it (e.g. a live
     * database we could not lock), or a file locked by another
     * process (e.g. a concurrent copy that has just created it), must survive. */
    const bool remove_dest = touched || (created_by_us && !locked_by_other);
    if (remove_dest) {
      err = osal_removefile(dest_path);
      if (err != MDBX_SUCCESS && !osal_is_pathname_absent_error(err))
        ERROR("unable remove incomplete copy destination `%" MDBX_PRIsPATH "`, error %d", dest_path, err);
    }
  }
  return rc;
}

//----------------------------------------------------------------------------

__cold int mdbx_txn_copy2fd(MDBX_txn *txn, mdbx_filehandle_t fd, MDBX_copy_flags_t flags) {
  int rc = check_txn(txn, MDBX_TXN_BLOCKED);
  if (likely(rc == MDBX_SUCCESS)) {
    if (unlikely(!txn->ro.slot))
      /* In without-lck mode a read transaction has no reader slot and the
       * parking is impossible: the throttling silently
       * skipped. */
      flags &= ~MDBX_CP_THROTTLE_MVCC;
    rc = copy2fd(txn, fd, flags, nullptr, false);
  }
  if (flags & MDBX_CP_DISPOSE_TXN)
    mdbx_txn_abort(txn);
  return LOG_IFERR(rc);
}

__cold int mdbx_env_copy2fd(MDBX_env *env, mdbx_filehandle_t fd, MDBX_copy_flags_t flags) {
  if (unlikely(flags & (MDBX_CP_DISPOSE_TXN | MDBX_CP_RENEW_TXN)))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);
  if (unlikely(!env->lck_mmap.lck))
    /* In without-lck mode a read transaction has no reader slot and the
     * parking is impossible: the throttling silently
     * skipped. */
    flags &= ~MDBX_CP_THROTTLE_MVCC;

  MDBX_txn *txn = nullptr;
  rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  rc = copy2fd(txn, fd, flags | MDBX_CP_DISPOSE_TXN | MDBX_CP_RENEW_TXN, nullptr, false);
  mdbx_txn_abort(txn);
  return LOG_IFERR(rc);
}

__cold int mdbx_txn_copy2pathname(MDBX_txn *txn, const char *dest_path, MDBX_copy_flags_t flags) {
#if IS_WINDOWS
  wchar_t *dest_pathW = nullptr;
  int rc = osal_mb2w(dest_path, &dest_pathW);
  if (likely(rc == MDBX_SUCCESS)) {
    rc = mdbx_txn_copy2pathnameW(txn, dest_pathW, flags);
    osal_free(dest_pathW);
  }
  return LOG_IFERR(rc);
}

__cold int mdbx_txn_copy2pathnameW(MDBX_txn *txn, const wchar_t *dest_path, MDBX_copy_flags_t flags) {
#endif /* Windows */
  int rc = check_txn(txn, MDBX_TXN_BLOCKED);
  if (likely(rc == MDBX_SUCCESS)) {
    if (unlikely(!txn->ro.slot))
      /* In without-lck mode a read transaction has no reader slot and the
       * parking is impossible: the throttling silently
       * skipped. */
      flags &= ~MDBX_CP_THROTTLE_MVCC;
    rc = copy2pathname(txn, dest_path, flags);
  }
  if (flags & MDBX_CP_DISPOSE_TXN)
    mdbx_txn_abort(txn);
  return LOG_IFERR(rc);
}

__cold int mdbx_env_copy(MDBX_env *env, const char *dest_path, MDBX_copy_flags_t flags) {
#if IS_WINDOWS
  wchar_t *dest_pathW = nullptr;
  int rc = osal_mb2w(dest_path, &dest_pathW);
  if (likely(rc == MDBX_SUCCESS)) {
    rc = mdbx_env_copyW(env, dest_pathW, flags);
    osal_free(dest_pathW);
  }
  return LOG_IFERR(rc);
}

__cold int mdbx_env_copyW(MDBX_env *env, const wchar_t *dest_path, MDBX_copy_flags_t flags) {
#endif /* Windows */
  if (unlikely(flags & (MDBX_CP_DISPOSE_TXN | MDBX_CP_RENEW_TXN)))
    return LOG_IFERR(MDBX_EINVAL);

  int rc = check_env(env, true);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);
  if (unlikely(!env->lck_mmap.lck))
    /* In without-lck mode a read transaction has no reader slot and the
     * parking is impossible: the throttling silently
     * skipped. */
    flags &= ~MDBX_CP_THROTTLE_MVCC;

  MDBX_txn *txn = nullptr;
  rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (unlikely(rc != MDBX_SUCCESS))
    return LOG_IFERR(rc);

  rc = copy2pathname(txn, dest_path, flags | MDBX_CP_DISPOSE_TXN | MDBX_CP_RENEW_TXN);
  mdbx_txn_abort(txn);
  return LOG_IFERR(rc);
}
