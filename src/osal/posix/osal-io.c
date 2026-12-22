/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c (POSIX part) — the dispatch table's sync-class points for
/// the POSIX flavours. Each point serves its derived shape by the platform's
/// syscalls directly (fdatasync/fsync/F_FULLFSYNC/msync) - no raw-layer
/// primitive calls in between - with the syscall budget's COLLECT sites
/// riding the very calls (the io-budget contract,
/// docs/engineering/io-durability.md). The stage-1 capability probes live
/// in the osal-sysinfo module (all __cold, called only from the configure
/// flow), the platform-neutral machinery in src/osal/osal-io.c.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"

/*----------------------------------------------------------------------------*/
/* the shapes-to-syscalls mapping of the POSIX raw layer: the syscall is
 * issued right here, the budget's COLLECT site rides the call. The fsync
 * and fdatasync legs live inside osal_flush_granularity() - the owner's
 * line comment: no separate leg helpers, the EINTR loops included. */

int osal_flush_granularity(mdbx_filehandle_t fd, const unsigned grade) {
  int rc;
#if defined(__APPLE__) && MDBX_APPLE_SPEED_INSTEADOF_DURABILITY == MDBX_OSX_WANNA_DURABILITY
  /* The Apple device-flush decision (the flush-policy's trust verdict, the
   * owner's line comment: the option is a policy input now - it influences
   * nothing but the device-flush decisions, and the builder defines it
   * explicitly, no compile-time default preset): the meta-class shape is
   * served by F_FULLFSYNC - the machine's wash of the disk caches
   * included, which the plain fsync does not guarantee there. Undefined
   * (the default) and WANNA_DURABILITY both count as the durability
   * position (the preprocessor's undefined identifiers are zero, and
   * MDBX_OSX_WANNA_DURABILITY is 0); defined as WANNA_SPEED - the plain
   * fsync. */
  if (grade & OSAL_IO_GRADE_IODQ) {
    MPROBE_COLLECT(osal_fsync_fullfsync, grade);
    while (1) {
      if (likely(fcntl(fd, F_FULLFSYNC) == 0))
        return MDBX_SUCCESS;
      rc = errno;
      if (rc != EINTR)
        return rc;
    }
  }
#endif /* MacOS */
#if !(defined(_POSIX_SYNCHRONIZED_IO) && _POSIX_SYNCHRONIZED_IO > 0)
  /* no fdatasync on this platform: every shape lands on the fsync tail
     below (the legacy default arm) */
#else
  /* fsync only when the shape carries the file's metadata writeback (the
     legacy mask was DATA|SIZE); the meta-class IODQ alone changes nothing
     on POSIX - the meta-class shape lands on fdatasync, whose barrier is
     inherent (that is why the Linux budget rows are unchanged) */
  if (!(grade & OSAL_IO_GRADE_SIZE)) {
    /* the fdatasync leg: the plain DATA shape - its barrier is inherent
       (the #1073 п.1 fix changes no POSIX primitive) */
    MPROBE_COLLECT(osal_fsync_fdatasync, grade);
    while (1) {
      if (likely(fdatasync(fd) == 0))
        return MDBX_SUCCESS;
      rc = errno;
      if (rc != EINTR)
        return rc;
    }
  }
#endif /* _POSIX_SYNCHRONIZED_IO > 0 */
  /* the fsync tail: the IODQ-carrying meta-class durability and the
   * SIZE-carrying data flush land here - fsync covers the file's size
   * metadata exactly as the legacy default arm did */
  MPROBE_COLLECT(osal_fsync_fsync, grade);
  while (1) {
    if (likely(fsync(fd) == 0))
      return MDBX_SUCCESS;
    rc = errno;
    if (rc != EINTR)
      return rc;
  }
}

/* The mapped range's flush: MS_SYNC, plus the file's size metadata writeback
 * when the shape carries it (the size leg's fsync is otherwise invisible to
 * any sync-class counter). The MS_ASYNC kick of the spill/resize writeback
 * is the io_kick point's own leg below, not a shape of this mapper. */
int osal_msync_granularity(MDBX_env *env, osal_mmap_t *map, size_t length, const unsigned grade) {
  /* the env parameter is the dispatch's flush server's argument - the
     Windows granular latch's business, nothing consults it here */
  (void)env;
  if (!MDBX_MMAP_NEEDS_JOLT && !grade)
    return MDBX_SUCCESS;
  MPROBE_COLLECT(osal_msync_ms_sync, grade);
  if (msync(map->base, length, MS_SYNC))
    return errno;
  if (grade & OSAL_IO_GRADE_SIZE) {
    /* the size leg: the same fsync the direct call was - the owner's line
     * comment, osal_flush_granularity() belongs here (no granular
     * primitive exists on the POSIX platforms, the shape needs no
     * capability state, the dispatch's flush-leg indirection is the
     * Windows granular latch's business) */
    MPROBE_COLLECT(osal_msync_size_fsync, grade);
    const int rc = osal_flush_granularity(map->fd, OSAL_IO_GRADE_SIZE);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
  return MDBX_SUCCESS;
}

/* The flush-leg entry of this flavour: no granular flush primitive exists
 * on the POSIX platforms, so the entry is the granularity itself and never
 * swaps (the granular entry of the pattern lives in the Windows flavour).
 * A one-line adapter for the dispatch table's signature - the owner's line
 * comment (fewer functions and abstractions): the exported symbol and the
 * raw-layer declaration are gone, the adapter is this TU's own. */
static int io_flush_classifier(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade) {
  (void)env;
  return osal_flush_granularity(fd, grade);
}

/* The ioapi traits of this flavour's served shapes (the owner's concept of
 * 22.12): the push is the flush-free writeback hint (neither bit - the
 * cheap serving the temporal separation builds on), the barrier and the
 * fixate are the blocking flush - the barrier-via-flush reality, the
 * expensive device operation. The configure resolves the durability modes'
 * needs against these bits. */
MDBX_INTERNAL uint8_t osal_ioapi_traits(unsigned shape) {
  static const uint8_t traits[OSAL_IOAPI_SHAPES] = {
#if MDBX_HAVE_SYNC_FILE_RANGE
      [OSAL_IOAPI_SHAPE_PUSH] = 0 /* the writeback hint: neither reaches the device nor orders */,
#else
      [OSAL_IOAPI_SHAPE_PUSH] = OSAL_IOAPI_REACHES_DEVICE | OSAL_IOAPI_ORDERS_WRITES /* the barrier serves the push */,
#endif
      [OSAL_IOAPI_SHAPE_BARRIER] = OSAL_IOAPI_REACHES_DEVICE | OSAL_IOAPI_ORDERS_WRITES /* fdatasync/fsync */,
      [OSAL_IOAPI_SHAPE_FIXATE] = OSAL_IOAPI_REACHES_DEVICE /* the same flush, the completion matters */,
  };
  return traits[shape];
}

/*----------------------------------------------------------------------------*/
/* the sync-class points of the dispatch */

/* The order point: the previously written data must reach stable storage
 * before the meta write. The grade is derived from the commit context (the
 * metadata writeback when the file grew; POSIX needs no storage-sync bit -
 * the fdatasync barrier is inherent). */
static int io_flush_after_data(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_after_data, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_data_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (osal_io_elided(env, "flush_after_data"))
    return MDBX_SUCCESS;
  const unsigned grade = osal_io_derive_data_grade(env);
  /* the differential legs (a)/(b) are this point's own: the context's
     pending-grew and the derived grade against the legacy recomputation */
  osal_io_dispatch_crosscheck(env, "flush_after_data", false);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += 1;
  return env->osal_io.flush_leg(env, env->dxb_mmap.fd, grade);
}

/* The commit durability after the meta write (the merged commit-tail
 * point's internal leg): the meta-class shape. The weak-tail commits never
 * reach the leg - the engine's own mode gate carries the #1073 п.2 fix
 * (the weak tail's meta stays deferred, the unsynced accounting
 * unchanged). */
static int io_flush_after_meta(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_after_meta, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_meta_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (osal_io_elided(env, "flush_after_meta"))
    return MDBX_SUCCESS;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += 1;
  return env->osal_io.flush_leg(env, env->dxb_mmap.fd, OSAL_IO_GRADE_FULL);
}
/* The checkpoint-class whole-file durability flush (the recovery meta
 * sync, the wipe, the override): the meta-class shape in every mode - the
 * checkpoint-class persistence stays. */
static int io_flush_whole(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_whole, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_whole_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (osal_io_elided(env, "flush_whole"))
    return MDBX_SUCCESS;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += 1;
  return env->osal_io.flush_leg(env, env->dxb_mmap.fd, OSAL_IO_GRADE_FULL);
}
/* The spill's and the resize's writeback begins: MS_SYNC-less kick, the
 * writeback itself stays the kernel's (MS_ASYNC is a no-op since Linux
 * 2.6.19, kept for the custom kernels where MDBX_MMAP_NEEDS_JOLT is set). */
static int io_kick(MDBX_env *env, size_t length_pages) {
  MPROBE_COLLECT(osal_io_kick, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_kick_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (env->flags & MDBX_WRITEMAP) {
    if (MDBX_ENABLE_PGOP_STAT)
      env->lck->pgops.msync.weak += 1;
    MPROBE_COLLECT(osal_msync_ms_async, OSAL_IO_GRADE_DATA);
    if (unlikely(msync(env->dxb_mmap.base, pgno_ceil2sp_bytes(env, length_pages), MS_ASYNC)))
      return errno;
    return MDBX_SUCCESS;
  }
  /* nothing to do, the callers are WRITEMAP-gated */
  return MDBX_SUCCESS;
}

/* The WRITEMAP leg's mapping flush: MS_SYNC, plus the file's size metadata
 * writeback when the range covers data beyond the meta region and the
 * pending extent grew (master's SIZE-bit shape of the mapped step 1); the
 * meta-region flush never carries it. */
static int io_msync_range(MDBX_env *env, size_t bytes) {
  MPROBE_COLLECT(osal_io_msync_range, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_msync_range_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  const unsigned grade = (bytes > pgno_ceil2sp_bytes(env, NUM_METAS) && env->io_pending_grew)
                             ? (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE)
                             : OSAL_IO_GRADE_DATA;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.msync.weak += 1;
  return osal_msync_granularity(env, &env->dxb_mmap, bytes, grade);
}

/* The NOMETASYNC commit's one operation (the owner's concept of 22.12):
 * the writeback push from offset zero covering the data pages AND the meta
 * pages written before it - data(N) is pushed by commit N's op, meta(N) by
 * commit N+1's one, the temporal separation is the order guarantee behind
 * the STEADY sign. The other modes must not include the meta pages in a
 * range push (the meta is rewritten again after the data push) - this
 * entry serves the NOMETASYNC shape alone. */

#if MDBX_HAVE_SYNC_FILE_RANGE
/* the kernel UAPI's values, stable since 2.6.17; the libc headers may
 * carry none of them (bionic lacks the whole declaration) */
#ifndef SYNC_FILE_RANGE_WRITE
#define SYNC_FILE_RANGE_WRITE 2
#endif

/* The blocking fallback of the push: the single blocking sync op, the
 * transport's own shape (the mapped range's MS_SYNC, the explicit write's
 * derived grade - exactly the standard order legs, master's shapes). */
static int io_commit_push_sync(MDBX_env *env, size_t bytes) {
  if ((env->flags & MDBX_WRITEMAP) && !MDBX_AVOID_MSYNC)
    return io_msync_range(env, bytes);
  return io_flush_after_data(env);
}

/* @anchor:posix-nometasync-push */
static int io_commit_push_sfr(MDBX_env *env, size_t bytes) {
  /* the survey's proof: on a RAM-backed target the writeback hint is pure
   * waste - and the order question is vacuous there, the steady sign stays
   * (the crash-unroll and the bootid recovery cover it) */
  if (env->osal_io.caps.ram_backed)
    return MDBX_SUCCESS;
  /* the sequence stamp rides the hint: the tests' order proofs read it
     against the meta write's one */
  MPROBE_COLLECT(osal_sfr_write, osal_io_stamp(env));
  int rc = sync_file_range(env->dxb_mmap.fd, 0, (off_t)bytes, SYNC_FILE_RANGE_WRITE) ? errno : MDBX_SUCCESS;
  /* the fault site lets the tests drive the fallback swap */
  MPROBE_FAULT(osal_sfr_err, rc);
  if (rc == ENOSYS || rc == EOPNOTSUPP) {
    /* the fallback pattern (the owner's directive): no capability flags -
     * the entry pointer swaps to the blocking implementation, and the
     * refusal is not re-tested */
    env->osal_io.commit_push = io_commit_push_sync;
    NOTICE("sync_file_range: %d, falling back to the blocking sync op", rc);
    return io_commit_push_sync(env, bytes);
  }
  return rc;
}
#endif /* MDBX_HAVE_SYNC_FILE_RANGE */

/* Whether the environment's NOMETASYNC commit-push entry serves the shape
 * flush-free: the asynchronous hint does, the blocking fallback and the
 * absent entry (the standard order legs) do not - they are flush requests,
 * the durability modes' flush positions' subjects. See the declaration in
 * osal.h. */
MDBX_INTERNAL bool osal_io_push_flush_free(const MDBX_env *env) {
#if MDBX_HAVE_SYNC_FILE_RANGE
  return env->osal_io.commit_push == io_commit_push_sfr;
#else
  (void)env;
  return false;
#endif /* MDBX_HAVE_SYNC_FILE_RANGE */
}

/* The commit finale's implementations (the io-dispatch.md design record,
 * the PR B.3 rework): one per transport leg - the mapped ranges' one, its
 * AVOID_MSYNC writeout variant, the explicit-write one - a set selected by
 * the configure (osal_io_flavor_setup() below), the per-commit shape (the
 * order step, the sign, the post-meta durability) riding the request. Each
 * serves the three finale actions in one call: the order of the data
 * before the meta, the meta write through the engine's callback, the
 * post-meta durability, then the engine's completion callback. The ordering
 * is structural (the invariant I1): the callback runs between the order and
 * the durability steps, so no caller shape can sign or write a meta over
 * unordered data. The fault sites of every internal step are preserved
 * (the legs' own osal_io_flush_data_err / osal_io_msync_range_err /
 * osal_io_flush_meta_err and the meta_sync_fsync_fault mutation before the
 * undo callback), the weak-tail commits' stream carries no durability
 * request at all (the #1073 п.2 fix's probe witness), the auto-sync
 * upgrade (the periodic full) is the preparation's own decision
 * (dxb_sync_locked(), src/dxb.c). */

/* The mapped transport's finale (the MS_SYNC legs): the order step flushes
 * the pending extent's range - the flush-free push for the NOMETASYNC
 * shape (the meta pages included, the temporal separation) unless the
 * commit grew the file (the hint does not carry the file's size writeback,
 * the blocking leg keeps the size discipline) or no push entry exists (the
 * standard order legs, master's shapes) - and the durable shape's meta
 * pages are flushed after the meta write. */
static int io_commit_writemap(MDBX_env *env, const osal_io_commit_t *req) {
  MPROBE_COLLECT(osal_io_commit, osal_io_stamp(env));
  int rc;
  if (req->order) {
    if ((req->flags & MDBX_NOMETASYNC) != 0 && !env->io_pending_grew && env->osal_io.commit_push)
      rc = env->osal_io.commit_push(env, req->order_bytes);
    else
      rc = io_msync_range(env, req->order_bytes);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  /* the meta write: the engine's mechanics (the sign application, the
   * WRITEMAP stores, the write-failure undo) */
  rc = req->meta_write(env, req);
  if (unlikely(rc != MDBX_SUCCESS) || req->skip_write)
    /* the already-steady skip: the callback signed the head's own image
     * and reset the accounting after the order step - nothing was written,
     * so there is no durability step and no completion either (the
     * master's order: its step-1 flush preceded the skip notice) */
    return rc;

  /* the commit durability after the meta write: sync meta-pages of the
   * durable shape only - the weak-tail commits carry no durability request
   * for the metas, their meta stays deferred and the unsynced accounting
   * unchanged (#1073 п.2 fix; master's SYNC_NONE request reached a
   * primitive only on the jolt platforms, where it issued msync(MS_ASYNC)
   * per commit - the request stream and pgops.weak there differ by that
   * no-op, the Linux stream is identical). */
  if (!env->incore && req->meta_durability) {
    MPROBE_COLLECT(commit_meta_sync_begin, 0);
    rc = io_msync_range(env, pgno_ceil2sp_bytes(env, NUM_METAS));
    if (likely(rc == MDBX_SUCCESS))
      MPROBE_COLLECT(commit_meta_sync_done, 0);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
  /* the engine's completion: the coherency check, the meta_sync_txnid
     store, the troika tap with the writing-txn chain's refresh, the
     shrink's resize, the oldest-refresh toggle */
  return req->done(env, req);
}

/* The mapped leg's writeout variant (MDBX_AVOID_MSYNC): the order step is
 * the derived data flush, the meta page goes through the write_meta point
 * (the callback's AVOID_MSYNC leg) and the durable shape's durability
 * flush follows over the lazy meta handle. */
static int io_commit_writemap_writeout(MDBX_env *env, const osal_io_commit_t *req) {
  MPROBE_COLLECT(osal_io_commit, osal_io_stamp(env));
  int rc;
  if (req->order) {
    if ((req->flags & MDBX_NOMETASYNC) != 0 && !env->io_pending_grew && env->osal_io.commit_push)
      rc = env->osal_io.commit_push(env, req->order_bytes);
    else
      rc = io_flush_after_data(env);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  rc = req->meta_write(env, req);
  if (unlikely(rc != MDBX_SUCCESS) || req->skip_write)
    return rc;

  if (!env->incore) {
    /* the write transport carried the meta (the callback's AVOID_MSYNC
     * leg, its commit_meta_sync_begin fired there): the durability
     * flush follows for the durable shape over the lazy meta handle */
    if (req->meta_durability && osal_io_meta_is_lazy(env))
      rc = io_flush_after_meta(env);
    if (likely(rc == MDBX_SUCCESS))
      MPROBE_COLLECT(commit_meta_sync_done, 0);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
  return req->done(env, req);
}

/* The explicit-write transports' finale: the meta of the durable shape is
 * written through the write-through handle/flag already (the meta handle
 * is the lazy one exactly for the deferred-metas modes), the NOMETASYNC
 * commit accounts its page instead, the weak-tail pays no durability
 * request (the #1073 п.2 fix). */
static int io_commit_fd(MDBX_env *env, const osal_io_commit_t *req) {
  MPROBE_COLLECT(osal_io_commit, osal_io_stamp(env));
  int rc;
  if (req->order) {
    if ((req->flags & MDBX_NOMETASYNC) != 0 && !env->io_pending_grew && env->osal_io.commit_push)
      rc = env->osal_io.commit_push(env, req->order_bytes);
    else
      rc = io_flush_after_data(env);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  rc = req->meta_write(env, req);
  if (unlikely(rc != MDBX_SUCCESS) || req->skip_write)
    return rc;

  if (osal_io_meta_is_lazy(env) && !env->incore) {
    if (req->flags & MDBX_NOMETASYNC)
      env->lck->unsynced_pages.weak += 1;
    else if (req->meta_durability) {
      MPROBE_COLLECT(commit_meta_sync_begin, 0);
      /* the fault site mutates the returned code after the flush, so the
       * undo sees the meta write complete - the same starting state as the
       * write-failure case inside the callback */
      rc = io_flush_after_meta(env);
      MPROBE_FAULT(meta_sync_fsync_fault, rc);
      if (likely(rc == MDBX_SUCCESS))
        MPROBE_COLLECT(commit_meta_sync_done, 0);
      if (rc != MDBX_SUCCESS) {
        req->meta_undo(env, req);
        return rc;
      }
    }
  }
  return req->done(env, req);
}

/* The flavour's contribution to the dispatch table: the sync-class points
 * above plus the commit finale's set (the engine-agnostic ones are filled
 * by the env-level configure, src/env-io.c). The finale's implementation is
 * selected by the durability-mode's transport (the mapped ranges' legs or
 * the explicit-write one) and the build's mapped/writeout capability
 * (MDBX_AVOID_MSYNC) - the environment's mode flags are settled before the
 * configure runs, the constant-folded choice leaves no branch behind. The
 * NOMETASYNC commit-push entry exists where the platform's flush-free
 * writeback hint does - without it the standard order legs serve the
 * shape. The flush-leg entry is the classifier (no granular primitive
 * here, no swap), the data-write entry the pwritev2() leg where the libc
 * provides it, the plain write otherwise. */
void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  io->flush_after_data = io_flush_after_data;
  io->commit = (env->flags & MDBX_WRITEMAP) ? (MDBX_AVOID_MSYNC ? io_commit_writemap_writeout : io_commit_writemap)
                                            : io_commit_fd;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->msync_range = io_msync_range;
  io->flush_leg = io_flush_classifier;
#if MDBX_HAVE_PWRITEV2
  io->dxb_write = io_dxb_write_pw2;
#else
  io->dxb_write = io_dxb_write_plain;
#endif /* MDBX_HAVE_PWRITEV2 */
#if MDBX_HAVE_SYNC_FILE_RANGE
  io->commit_push = io_commit_push_sfr;
#else
  io->commit_push = nullptr;
#endif /* MDBX_HAVE_SYNC_FILE_RANGE */
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
