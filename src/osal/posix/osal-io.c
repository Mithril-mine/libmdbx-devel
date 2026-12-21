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
 * issued right here, the budget's COLLECT site rides the call */

/* The fsync leg: the IODQ-carrying meta-class durability and the
 * SIZE-carrying data flush land here - fsync covers the file's size
 * metadata exactly as the legacy default arm did. */
static int io_fsync_leg(mdbx_filehandle_t fd, const unsigned grade) {
  MPROBE_COLLECT(osal_fsync_fsync, grade);
  while (1) {
    if (likely(fsync(fd) == 0))
      return MDBX_SUCCESS;
    const int rc = errno;
    if (rc != EINTR)
      return rc;
  }
}

#if defined(_POSIX_SYNCHRONIZED_IO) && _POSIX_SYNCHRONIZED_IO > 0
/* The fdatasync leg: the plain DATA shape - its barrier is inherent (the
 * #1073 п.1 fix changes no POSIX primitive). */
static int io_fdatasync_leg(mdbx_filehandle_t fd, const unsigned grade) {
  MPROBE_COLLECT(osal_fsync_fdatasync, grade);
  while (1) {
    if (likely(fdatasync(fd) == 0))
      return MDBX_SUCCESS;
    const int rc = errno;
    if (rc != EINTR)
      return rc;
  }
}
#endif /* _POSIX_SYNCHRONIZED_IO > 0 */

int osal_flush_granularity(mdbx_filehandle_t fd, const unsigned grade, osal_io_caps_t *caps) {
  /* no granular primitive on this platform: the latch is consumed by
     nothing here and reports "no granular flush" through the flavour's
     setup below */
  (void)caps;
#if defined(__APPLE__) && MDBX_APPLE_SPEED_INSTEADOF_DURABILITY == MDBX_OSX_WANNA_DURABILITY
  /* the Apple durability option: the meta-class shape is served by
     F_FULLFSYNC - the machine's wash of the disk caches included, which
     the plain fsync does not guarantee there */
  if (grade & OSAL_IO_GRADE_IODQ) {
    MPROBE_COLLECT(osal_fsync_fullfsync, grade);
    while (1) {
      if (likely(fcntl(fd, F_FULLFSYNC) == 0))
        return MDBX_SUCCESS;
      const int rc = errno;
      if (rc != EINTR)
        return rc;
    }
  }
#endif /* MacOS */
#if !(defined(_POSIX_SYNCHRONIZED_IO) && _POSIX_SYNCHRONIZED_IO > 0)
  /* no fdatasync on this platform: every shape lands on fsync (the
     legacy default arm) */
  return io_fsync_leg(fd, grade);
#else
  /* fsync only when the shape carries the file's metadata writeback (the
     legacy mask was DATA|SIZE); the meta-class IODQ alone changes nothing
     on POSIX - the meta-class shape lands on fdatasync, whose barrier is
     inherent (that is why the Linux budget rows are unchanged) */
  if (grade & OSAL_IO_GRADE_SIZE)
    return io_fsync_leg(fd, grade);
  return io_fdatasync_leg(fd, grade);
#endif /* _POSIX_SYNCHRONIZED_IO > 0 */
}

/* The mapped range's flush: MS_SYNC, plus the file's size metadata writeback
 * when the shape carries it (the size leg's fsync is otherwise invisible to
 * any sync-class counter). The MS_ASYNC kick of the spill/resize writeback
 * is the io_kick point's own leg below, not a shape of this mapper. */
int osal_msync_granularity(osal_mmap_t *map, size_t length, const unsigned grade, osal_io_caps_t *caps) {
  (void)caps;
  if (!MDBX_MMAP_NEEDS_JOLT && !grade)
    return MDBX_SUCCESS;
  MPROBE_COLLECT(osal_msync_ms_sync, grade);
  if (msync(map->base, length, MS_SYNC))
    return errno;
  if (grade & OSAL_IO_GRADE_SIZE) {
    MPROBE_COLLECT(osal_msync_size_fsync, grade);
    if (fsync(map->fd))
      return errno;
  }
  return MDBX_SUCCESS;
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
  return osal_flush_granularity(env->dxb_mmap.fd, grade, &env->osal_io.caps);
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
  return osal_flush_granularity(env->dxb_mmap.fd, OSAL_IO_GRADE_FULL, &env->osal_io.caps);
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
  return osal_flush_granularity(env->dxb_mmap.fd, OSAL_IO_GRADE_FULL, &env->osal_io.caps);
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
  return osal_msync_granularity(&env->dxb_mmap, bytes, grade, &env->osal_io.caps);
}

/* The merged commit-tail point (the io-dispatch.md design record, the PR
 * B.1 rework): the commit's three tail actions in one call - the order of
 * the data before the meta, the meta write through the engine's callback,
 * the post-meta durability. The ordering is this point's structural
 * property (the invariant I1): the callback runs between the order and
 * the durability steps, so no caller shape can sign or write a meta over
 * unordered data. The fault sites of every internal step are preserved
 * (the legs' own osal_io_flush_data_err / osal_io_msync_range_err /
 * osal_io_flush_meta_err and the meta_sync_fsync_fault mutation before the
 * undo callback), the weak-tail commits' stream carries no durability
 * request at all (the #1073 п.2 fix's probe witness), and the periodic
 * full (the auto-sync upgrade) is the env level's own decision inside the
 * tail invocation (src/env-io.c). */
static int io_commit_tail(MDBX_env *env, const osal_io_commit_tail_t *req) {
  /* the merged point's own site: one fire per commit-tail invocation - the
     one-indirect-call witness of the legs (the internal steps' own sites
     ride their primitives inside) */
  MPROBE_COLLECT(osal_io_commit_tail, osal_io_stamp(env));
  int rc;
  if (req->order) {
    /* the order step: the previously written data reaches stable storage
     * before the meta write - the mapped transport flushes the pending
     * extent's range, the explicit-write one pays the derived data grade */
    if ((req->flags & MDBX_WRITEMAP) && !MDBX_AVOID_MSYNC)
      rc = io_msync_range(env, req->order_bytes);
    else
      rc = io_flush_after_data(env);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

  /* the meta write: the engine's mechanics (the sign application, the
   * WRITEMAP stores or the alias/pwrite pair, the write-failure undo) */
  rc = req->meta_write(env, req);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  if (req->skip_write)
    /* the already-steady skip: the callback signed the head's own image
     * and reset the accounting after the order step - nothing was written,
     * so there is no durability step either (the master's order: its
     * step-1 flush preceded the skip notice) */
    return MDBX_SUCCESS;

  /* the commit durability after the meta write, per the transport */
  if (req->flags & MDBX_WRITEMAP) {
    if (!env->incore) {
      if (!MDBX_AVOID_MSYNC) {
        /* sync meta-pages of the durable shape only: the weak-tail commits
         * carry no durability request for the metas - their meta stays
         * deferred and the unsynced accounting unchanged (#1073 п.2 fix;
         * master's SYNC_NONE request reached a primitive only on the jolt
         * platforms, where it issued msync(MS_ASYNC) per commit - the
         * request stream and pgops.weak there differ by that no-op, the
         * Linux stream is identical). */
        if ((req->flags & (MDBX_NOMETASYNC | ENV_UNSYNC)) == 0) {
          MPROBE_COLLECT(commit_meta_sync_begin, 0);
          rc = io_msync_range(env, pgno_ceil2sp_bytes(env, NUM_METAS));
          if (likely(rc == MDBX_SUCCESS))
            MPROBE_COLLECT(commit_meta_sync_done, 0);
        } else
          rc = MDBX_SUCCESS /* the weak-tail skip is the no-op success, not
                               the order step's carry */
              ;
        if (unlikely(rc != MDBX_SUCCESS))
          return rc;
      } else {
        /* the write transport carried the meta (the callback's AVOID_MSYNC
         * leg, its commit_meta_sync_begin fired there): the durability
         * flush follows for the durable shape over the lazy meta handle */
        if ((req->flags & (MDBX_NOMETASYNC | ENV_UNSYNC)) == 0 && osal_io_meta_is_lazy(env))
          rc = io_flush_after_meta(env);
        if (likely(rc == MDBX_SUCCESS))
          MPROBE_COLLECT(commit_meta_sync_done, 0);
        if (unlikely(rc != MDBX_SUCCESS))
          return rc;
      }
    }
  } else if (osal_io_meta_is_lazy(env) && !env->incore) {
    /* the explicit-write transports: the meta of the durable shape is
     * written through the write-through handle/flag already (the meta
     * handle is the lazy one exactly for the deferred-metas modes), the
     * NOMETASYNC commit accounts its page instead, the weak-tail pays no
     * durability request (the #1073 п.2 fix). */
    if (req->flags & MDBX_NOMETASYNC)
      env->lck->unsynced_pages.weak += 1;
    else if ((req->flags & ENV_UNSYNC) == 0) {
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
  return MDBX_SUCCESS;
}

/* The flavour's contribution to the dispatch table: the sync-class points
 * above plus the merged commit-tail point (the engine-agnostic ones are
 * filled by the env-level configure, src/env-io.c). */
void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  (void)env;
  io->flush_after_data = io_flush_after_data;
  io->commit_tail = io_commit_tail;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->msync_range = io_msync_range;
  /* no granular flush primitive on this platform: the latch reports
     "absent" (the osal_flush_granularity() here consumes no caps) */
  io->caps.granular_flush = false;
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
