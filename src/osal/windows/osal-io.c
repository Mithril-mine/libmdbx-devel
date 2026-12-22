/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c (Windows part) — the dispatch table's sync-class points
/// for the Windows flavour. Each point serves its derived shape by the
/// platform's calls directly (NtFlushBuffersFileEx's granularity with the
/// FlushFileBuffers() fallback, FlushViewOfFile for the mapped ranges) - no
/// raw-layer primitive calls in between - with the classifier sites riding
/// the very calls (the io-budget contract). The stage-1 capability probes
/// live in the osal-sysinfo module (all __cold, called only from the
/// configure flow), the platform-neutral machinery in src/osal/osal-io.c.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "private.h"

/* The granular attempt's shape: the Flags for the grade, the classifier
 * sites riding the selection, and the NtFlushBuffersFileEx() call with its
 * fault site - the shared helper of the raw classifier and of the
 * dispatch's granular entry (one set of registry records). Returns the
 * NTSTATUS; a non-success means the attempt was refused. */
static NTSTATUS io_ntflush_attempt(mdbx_filehandle_t fd, const unsigned grade) {
  ULONG flush_flags = 0;
  if (grade & OSAL_IO_GRADE_IODQ) {
    flush_flags = FLUSH_FLAGS_FILE_DATA_SYNC_ONLY;
    MPROBE_COLLECT(msync_fsync_data_sync_only, flush_flags);
  } else if (grade & OSAL_IO_GRADE_SIZE) {
    flush_flags = FLUSH_FLAGS_NO_SYNC;
    MPROBE_COLLECT(msync_fsync_no_sync, flush_flags);
  } else {
    flush_flags = FLUSH_FLAGS_FILE_DATA_ONLY;
    MPROBE_COLLECT(msync_fsync_data_only, flush_flags);
  }

  IO_STATUS_BLOCK iosb;
  NTSTATUS status = imports.NtFlushBuffersFileEx(fd, flush_flags, nullptr, 0, &iosb);
  /* The fault site allows tests to fail the granular attempt deterministically. */
  MPROBE_FAULT(msync_fsync_ntflush_err, status);
  return status;
}

/*----------------------------------------------------------------------------*/
/* the shapes-to-calls mapping of the Windows raw layer: the call is issued
 * right here, the classifier sites ride it. The granularity levels
 * correspond to what NtFlushBuffersFileEx() can serve: the file's metadata
 * writeback rides the SIZE grade, the I/O-queues/storage-cache sync rides
 * the IODQ grade - therefore
 *   - DATA                => FLUSH_FLAGS_FILE_DATA_ONLY,
 *   - DATA | SIZE         => FLUSH_FLAGS_NO_SYNC,
 *   - DATA | IODQ         => FLUSH_FLAGS_FILE_DATA_SYNC_ONLY,
 *   - DATA | SIZE | IODQ  => FlushFileBuffers().
 * This raw classifier serves the foreign-fd consumers (the copies): a
 * copy's destination is not the environment's volume, so no capability
 * state is consulted nor changed - the granular attempt runs while
 * NtFlushBuffersFileEx() exists, and any failure of it falls back to the
 * full flush (which file systems reject which Flags values with which
 * NTSTATUS is undocumented, so the full flush's outcome is returned
 * through the existing conversion, nothing swallowed).
 */
/* @anchor:windows-msync-fsync-granularity */
int osal_flush_granularity(mdbx_filehandle_t fd, const unsigned grade) {
  if (!grade)
    return MDBX_SUCCESS;
  if (likely(imports.NtFlushBuffersFileEx && grade < (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE | OSAL_IO_GRADE_IODQ))) {
    if (NT_SUCCESS(io_ntflush_attempt(fd, grade)))
      return MDBX_SUCCESS;
    /* Anything but success falls back to the full flush: which systems
     * reject the Flags with which status is undocumented, so the outcome
     * is the full flush's own - returned below through the existing
     * conversion. */
  }

  /* The FlushFileBuffers() leg: the full flush for the SIZE-with-IODQ
   * requests and the fallback for a rejected granular attempt. */
  MPROBE_COLLECT(msync_fsync_full, 0);
  if (!FlushFileBuffers(fd))
    return (int)GetLastError();
  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/
/* The dispatch's flush-leg entries (the pointer-swap fallback pattern, the
 * dispatch tables latch the per-volume capability by the entry's identity,
 * issue https://github.com/Mithril-mine/libmdbx-devel/issues/1004): the
 * granular entry serves the environment's own requests until the first
 * refusal - then the entry swaps to the full-flush implementation and no
 * granular request is attempted for this environment again (neither the
 * undocumented per-filesystem refusals are retried per call, nor the
 * absence of NtFlushBuffersFileEx() is re-tested - the flavour's fill
 * folds that absence in). No capability flags: the entry's identity is the
 * state, the re-selections carry the swapped entry over. */

MDBX_INTERNAL int io_flush_full(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade) {
  /* the full flush for every request: the FlushFileBuffers() leg, the
   * single place with a direct FlushFileBuffers() call in the codebase */
  (void)env;
  (void)grade;
  MPROBE_COLLECT(msync_fsync_full, 0);
  if (!FlushFileBuffers(fd))
    return (int)GetLastError();
  return MDBX_SUCCESS;
}

MDBX_INTERNAL int io_flush_granular(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade) {
  if (unlikely(grade >= (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE | OSAL_IO_GRADE_IODQ)))
    /* the SIZE-with-IODQ requests are the full flush by the classifier's
       mapping - and they must not latch: the refusal of the full-flush
       shape says nothing about the granular capability */
    return io_flush_full(env, fd, grade);
  if (NT_SUCCESS(io_ntflush_attempt(fd, grade)))
    return MDBX_SUCCESS;
  /* The refusal swaps the environment's entry (the fallback pattern): the
   * next request goes straight to the full flush. Which file systems
   * reject the Flags with which status is undocumented, so this request
   * itself is served by the full flush's outcome. */
  env->osal_io.flush_leg = io_flush_full;
  NOTICE("%s", "NtFlushBuffersFileEx: refused, falling back to the full flush");
  return io_flush_full(env, fd, grade);
}

/* The ioapi traits of this flavour's served shapes (the owner's concept of
 * 22.12): no flush-free push exists here (the NOMETASYNC one op is the
 * data-sync-only flush - a flush request, reaching the device and
 * ordering), the barrier and the fixate are the storage syncs. The
 * configure resolves the durability modes' needs against these bits. */
MDBX_INTERNAL uint8_t osal_ioapi_traits(unsigned shape) {
  static const uint8_t traits[OSAL_IOAPI_SHAPES] = {
      [OSAL_IOAPI_SHAPE_PUSH] = OSAL_IOAPI_REACHES_DEVICE | OSAL_IOAPI_ORDERS_WRITES /* the data-sync-only flush */,
      [OSAL_IOAPI_SHAPE_BARRIER] = OSAL_IOAPI_REACHES_DEVICE | OSAL_IOAPI_ORDERS_WRITES,
      [OSAL_IOAPI_SHAPE_FIXATE] = OSAL_IOAPI_REACHES_DEVICE /* FlushFileBuffers */,
  };
  return traits[shape];
}

/* The mapped range's flush: FlushViewOfFile, then the shape's granularity
 * (the same classifier the explicit-write path uses instead of a second
 * copy of the same logic). */
int osal_msync_granularity(MDBX_env *env, osal_mmap_t *map, size_t length, const unsigned grade) {
  if (!MDBX_MMAP_NEEDS_JOLT && !grade)
    return MDBX_SUCCESS;
  if (!FlushViewOfFile(map->base, length))
    return (int)GetLastError();
  return env->osal_io.flush_leg(env, map->fd, grade);
}

/*----------------------------------------------------------------------------*/
/* the sync-class points of the dispatch */

/* The order point: the previously written data must reach stable storage
 * before the meta write. The grade is derived from the commit context -
 * every steady-signing commit's request carries the storage sync (IODQ,
 * the #1073 п.1 fix), the metadata writeback (SIZE) when the file grew. */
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
 * point's internal leg): the meta-class shape (the DATA_SYNC_ONLY
 * granularity). The weak-tail commits never reach the leg - the engine's
 * own mode gate carries the #1073 п.2 fix (the weak tail's meta stays
 * deferred, the unsynced accounting unchanged). */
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

/* The spill's and the resize's writeback begins: the mapping's dirty range
 * goes to the system cache (FlushViewOfFile), the writeback itself stays
 * the system's - no durability request rides the kick. */
static int io_kick(MDBX_env *env, size_t length_pages) {
  MPROBE_COLLECT(osal_io_kick, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_kick_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (env->flags & MDBX_WRITEMAP) {
    if (MDBX_ENABLE_PGOP_STAT)
      env->lck->pgops.msync.weak += 1;
    if (!FlushViewOfFile(env->dxb_mmap.base, pgno_ceil2sp_bytes(env, length_pages)))
      return (int)GetLastError();
    return MDBX_SUCCESS;
  }
  /* nothing to do, the callers are WRITEMAP-gated */
  return MDBX_SUCCESS;
}

/* The WRITEMAP leg's mapping flush: FlushViewOfFile plus the shape's
 * granularity - the storage sync (IODQ) always, the metadata writeback
 * (SIZE) when the range covers data beyond the meta region and the pending
 * extent grew (master's SIZE-bit shape of the mapped step 1); the
 * meta-region flush never carries it. */
static int io_msync_range(MDBX_env *env, size_t bytes) {
  MPROBE_COLLECT(osal_io_msync_range, osal_io_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_msync_range_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  const unsigned grade = (bytes > pgno_ceil2sp_bytes(env, NUM_METAS) && env->io_pending_grew)
                             ? (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE | OSAL_IO_GRADE_IODQ)
                             : (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_IODQ);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.msync.weak += 1;
  return osal_msync_granularity(env, &env->dxb_mmap, bytes, grade);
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

/* The mapped transport's finale (the FlushViewOfFile legs): the order step
 * flushes the pending extent's range (the derived grade carries the
 * storage sync for every steady-signing commit, the #1073 п.1 fix), the
 * durable shape's meta pages are flushed after the meta write. No
 * flush-free push entry exists on this platform (the NOMETASYNC one op is
 * the data-sync-only flush - a flush request, the durability positions'
 * subject), so the standard legs serve. */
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
 * written through the write-through handle already (the meta handle is the
 * lazy one exactly for the deferred-metas modes), the NOMETASYNC commit
 * accounts its page instead, the weak-tail pays no durability request (the
 * #1073 п.2 fix). */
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
 * configure runs, the constant-folded choice leaves no branch behind. No
 * flush-free push entry here: the NOMETASYNC one op is the data-sync-only
 * flush (a flush request, the durability positions' subject). The
 * flush-leg entry is the granular implementation where
 * NtFlushBuffersFileEx() exists - its absence is known before the first
 * request and folds into the fill; the per-filesystem refusals swap the
 * entry on the evidence, at the first rejected granular call (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1004). */
void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  io->flush_after_data = io_flush_after_data;
  io->commit = (env->flags & MDBX_WRITEMAP) ? (MDBX_AVOID_MSYNC ? io_commit_writemap_writeout : io_commit_writemap)
                                            : io_commit_fd;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->msync_range = io_msync_range;
  io->commit_push = nullptr;
  io->flush_leg = imports.NtFlushBuffersFileEx != nullptr ? io_flush_granular : io_flush_full;
  io->dxb_write = io_dxb_write_win;
}

/* No flush-free push on this platform: the NOMETASYNC shape is served by
 * the data-sync-only flush - a flush request, the durability positions'
 * subject. See the declaration in osal.h. */
MDBX_INTERNAL bool osal_io_push_flush_free(const MDBX_env *env) {
  (void)env;
  return false;
}

/*----------------------------------------------------------------------------*/
/* the handle read-backs of the open-mode boundary: the Windows-only ones
 * (the byte-range lock protocol's descriptor and the durable-iopath
 * read-back; the POSIX legs have no consumers for them). */

mdbx_filehandle_t osal_io_data_lock_handle(const MDBX_env *env) {
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->dxb_mmap.fd;
}

bool osal_io_durable_iopath(const MDBX_env *env) { return env->ioring.overlapped_fd != 0; }

/* > dist-cutoff-begin */
#endif /* Windows */
/* < dist-cutoff-end */
