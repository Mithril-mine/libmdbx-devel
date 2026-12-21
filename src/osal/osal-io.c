/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c — the platform-neutral core of the I/O dispatch (the
/// io-dispatch.md design record): the dispatch's shared machinery (the probe
/// stamp, the stage-1 flush-skip scope), the engine-agnostic points
/// (write_pages, write_meta, set_size - MDBX_INTERNAL, the env-level
/// configure fills them into the table), the osal half of the provisioning
/// (the handle work over the env-level narrow request) and the
/// prefix-tolerant `osal_io_shutdown()`, plus the handle read-backs of the
/// open-mode boundary. The flavours' sync-class points live in
/// osal/posix/osal-io.c and osal/windows/osal-io.c (the syscalls issued
/// directly), the capability probes in the osal-sysinfo module, the env-level
/// orchestration (the configure, the policy resolution, the provisioning's
/// decisions) in src/env-io.c.

#include "../internals.h"

/*----------------------------------------------------------------------------*/
/* the grades' derivation from the environment state */

/* The data-flush grade of the order point: the DATA grade always, the
 * file's metadata writeback when the file grew past the steady
 * checkpoint's extent (master's SIZE-bit condition of step 1), and on
 * Windows the storage sync for every steady-signing commit - the
 * windows-nometasync deficiency fix (#1073 п.1): master served the
 * NOMETASYNC legs a DATA-only request, the meta could be ordered ahead of
 * the data's storage sync; POSIX needs no extra bit there, its
 * fdatasync is the barrier (the mapping of the raw layer). The engine
 * passes no grade - the commit context (io_pending_extent/io_pending_grew,
 * src/internals.h) is the derivation's input; no meta taps here. */
MDBX_INTERNAL unsigned osal_io_derive_data_grade(const MDBX_env *env) {
  unsigned bits = OSAL_IO_GRADE_DATA;
  if (env->io_pending_grew)
    bits |= OSAL_IO_GRADE_SIZE;
#if IS_WINDOWS
  bits |= OSAL_IO_GRADE_IODQ;
#endif /* Windows */
  return bits;
}

/*----------------------------------------------------------------------------*/
/* the dispatch's shared machinery: the per-request probe stamp and the
 * stage-1 flush-skip scope, consumed by the flavours' point implementations
 * (the platform-specific entries live in osal/posix/osal-io.c and
 * osal/windows/osal-io.c and serve their derived shapes by the platform's
 * syscalls directly) */

MDBX_INTERNAL uint32_t osal_io_stamp(MDBX_env *env) {
#if defined(MDBX_PROBES)
  /* every dispatch request bumps the sequence (relaxed atomic - the
   * presync runs without the write lock, so concurrent stamps may
   * interleave; the numbering stays unique, which is all the tests' order
   * proofs consume) and the point fires its COLLECT site with it, so the
   * tests read the per-site last values to prove the requests' order */
  return atomic_add32(&env->io_probe_seq, 1) + 1;
#else
  (void)env;
  return 0;
#endif /* defined(MDBX_PROBES) */
}

/* The stage-1 flush-skip scope (the owner's QUESTIONS-4 decision): the
 * RAM-backed rule alone (plus the user's explicit definitely-no) - the
 * rule-2 resolution (the trusted no-op-flush devices) is reported through
 * the caps and the option, but its flush suppression lands with the per-write
 * durability grades in stage 2: the buffered writes' data lives in the
 * page cache, and skipping the flush over it would sign a steady meta
 * without the data through the default auto on such devices. */
MDBX_INTERNAL bool osal_io_elided(const MDBX_env *env, const char *point) {
  const bool elided = env->osal_io.flush_policy == FLUSH_POLICY_DEFINITELY_NO || env->osal_io.caps.ram_backed;
  osal_io_dispatch_crosscheck(env, point, elided);
  return elided;
}

/*----------------------------------------------------------------------------*/
/* The engine-agnostic points (no sync shape decision inside): the data
 * batches' write, the meta region's write and the file size change. The
 * env-level configure (src/env-io.c) takes them into the dispatch table -
 * non-static definitions are the plan's own lint note (the table's fill
 * needs the addresses, check-internal-static passes without calls). */
MDBX_INTERNAL int io_write_pages(MDBX_env *env, iov_ctx_t *ctx) {
  MPROBE_COLLECT(osal_io_write_pages, osal_io_stamp(env));
  /* the batch's transport shape rides the context (the engine read it from
   * osal_io_write_through() alongside the handle) - on the pwritev2() leg
   * it is the RWF_DSYNC flag of the write itself, on the dsync-descriptor
   * platforms it was consumed by the descriptor choice already */
  const osal_ioring_write_result_t r = osal_ioring_write(ctx->ior, ctx->fd, ctx->writethrough);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += r.wops;
  int rc = r.err;
  MPROBE_FAULT(osal_io_write_pages_err, rc);
  return rc;
}

MDBX_INTERNAL int io_write_meta(MDBX_env *env, const void *buf, size_t bytes, uint64_t offset) {
  MPROBE_COLLECT(osal_io_write_meta, osal_io_stamp(env));
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += 1;
  /* the meta image goes through the data-path write as well (the same
   * pwritev2() leg, the write-through decision is the meta handle's own
   * shape): the kernel reads the buffer, so the const is cast away into
   * the iovec's mutable view */
  struct iovec iov = {(void *)(uintptr_t)buf, bytes};
  int rc = osal_dxb_write(env->osal_io.fd4meta, &iov, 1, offset, osal_io_meta_write_through(env));
  MPROBE_FAULT(osal_io_write_meta_err, rc);
  return rc;
}

MDBX_INTERNAL int io_set_size(MDBX_env *env, uint64_t bytes) {
  MPROBE_COLLECT(osal_io_set_size, osal_io_stamp(env));
  int rc = osal_fsetsize(env->dxb_mmap.fd, bytes);
  MPROBE_FAULT(osal_io_set_size_err, rc);
  return rc;
}

/* The flavour's sync points (the order point, the commit durability, the
 * checkpoint-class flush, the kicks and the mapped range) live in
 * osal/posix/osal-io.c and osal/windows/osal-io.c - each serves its
 * derived shapes by the platform's syscalls directly. */

/*----------------------------------------------------------------------------*/
/* The osal half of the provisioning: the handle work over the env-level
 * narrow request (the io-dispatch.md design record). The decisions - which
 * handles the open-mode boundary wants, and the direct gather-writes
 * flavour of the Windows overlapped descriptor - are the env level's
 * (src/env-io.c, the mode-flag math and the volatile-header read); this
 * entry does the opens, the position parking and the meta-handle wiring
 * itself, and calls no engine function. */

MDBX_INTERNAL int osal_io_provision_handles(MDBX_env *env, const osal_io_provision_t *req) {
  osal_io_t *const io = &env->osal_io;
  /* Set the position in files outside of the data to avoid corruption
   * due to erroneous use of file descriptors in the application code. */
  uint64_t safe_parking_lot_offset = UINT64_C(0x7fffFFFF80000000);
  int rc = osal_fseek_shut(env->dxb_mmap.fd, &safe_parking_lot_offset);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  io->parking_offset = safe_parking_lot_offset;
  io->fd4meta = env->dxb_mmap.fd;

#if IS_WINDOWS
  if (req->durable_iopath) {
    /* The overlapped write-through handle is required for the normal durable
     * i/o path. It is skipped for read-only and non-durable modes, as well as
     * for MDBX_EXCLUSIVE unless the fast i/o path is enabled — with
     * env_exclusive_fastpath() the data file was opened shareable (see
     * osal_openfile()), so the handle can be created and exclusivity is
     * enforced later by windows_seize_exclusive() with constant byte-range locks.
     * The direct gather-writes decision (req->overlapped_direct) was made at
     * the env level by the provisioning's own volatile-header read. */
    rc = osal_openfile(req->overlapped_direct ? MDBX_OPEN_DXB_OVERLAPPED_DIRECT : MDBX_OPEN_DXB_OVERLAPPED, env,
                       env->pathname.dxb, &env->ioring.overlapped_fd, 0);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    rc = osal_fseek(env->ioring.overlapped_fd, io->parking_offset);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
#endif /* Windows */

  /* Same reasoning as for the overlapped handle above: on Windows the dsync
   * handle used to be skipped in MDBX_EXCLUSIVE, unless the fast i/o path is
   * enabled. On other platforms MDBX_EXCLUSIVE never affected this handle.
   * The pwritev2() platforms provision no dsync descriptor at all - the
   * write-through shape is the RWF_DSYNC flag of the data-path write. */
  if (req->want_dsync && !MDBX_HAVE_PWRITEV2 && !(IS_WINDOWS && req->dsync_skip_exclusive)) {
    rc = osal_openfile(MDBX_OPEN_DXB_DSYNC, env, env->pathname.dxb, &io->dsync_fd, 0);
    if (unlikely(MDBX_IS_ERROR(rc)))
      return rc;
    if (io->dsync_fd != INVALID_HANDLE_VALUE) {
      if (req->dsync4meta)
        io->fd4meta = io->dsync_fd;
      rc = osal_fseek(io->dsync_fd, io->parking_offset);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
    }
  }
  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/
/* the handle read-backs of the open-mode boundary: the POSIX-consuming
 * ones (the data-lock handle and the durable-iopath read-back are
 * Windows-only, they live in src/osal/windows/osal-io.c) */

mdbx_filehandle_t osal_io_meta_handle(const MDBX_env *env) { return env->osal_io.fd4meta; }

/* Whether the meta-region writes do NOT carry their durability by
 * themselves: on the write-through-descriptor platforms (Windows, the
 * non-pwritev2 POSIX) that is the lazy handle's identity - the meta handle
 * aliases the buffered one; on the pwritev2() leg the descriptor is one
 * and the shape is the mode's (the deferred metas of the NOMETASYNC /
 * SAFE_NOSYNC modes and of the deprecated mapped-async one). */
MDBX_INTERNAL bool osal_io_meta_write_through(const MDBX_env *env) {
#if MDBX_HAVE_PWRITEV2
  return (env->flags & (MDBX_NOMETASYNC | MDBX_SAFE_NOSYNC | DEPRECATED_MAPASYNC)) == 0;
#else
  return env->osal_io.fd4meta != env->dxb_mmap.fd;
#endif /* MDBX_HAVE_PWRITEV2 */
}

bool osal_io_meta_is_lazy(const MDBX_env *env) { return !osal_io_meta_write_through(env); }

uint64_t osal_io_parking_offset(const MDBX_env *env) { return env->osal_io.parking_offset; }

/* The data batches' handle: the overlapped write-through descriptor when the
 * durable i/o path provisioned it (Windows), otherwise the memory-mapped
 * (lazy) one; on POSIX the write-through (dsync) descriptor serves the small
 * durable batches, and `force_lazy` selects the buffered one whenever the
 * legacy conditions say so (a pending nometasync flush, no dsync handle, a
 * batch above the write-through threshold, unsynced pages accumulated). */
mdbx_filehandle_t osal_io_write_handle(const MDBX_env *env, bool force_lazy, size_t entries) {
#if MDBX_HAVE_PWRITEV2
  /* one descriptor: the write-through shape is the RWF_DSYNC flag of the
   * data-path write itself, the dsync descriptor is gone on this leg */
  (void)force_lazy;
  (void)entries;
  return env->dxb_mmap.fd;
#else
#if IS_WINDOWS
  (void)force_lazy;
  (void)entries;
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->dxb_mmap.fd;
#else
  if (force_lazy || env->osal_io.dsync_fd == INVALID_HANDLE_VALUE || entries > env->options.writethrough_threshold ||
      atomic_load64(&env->lck->unsynced_pages, mo_Relaxed))
    return env->dxb_mmap.fd;
  return env->osal_io.dsync_fd;
#endif /* Windows */
#endif /* MDBX_HAVE_PWRITEV2 */
}

/* The data batches' transport shape, see the declaration in osal.h: the
 * same predicate the handle choice served by the descriptor identities on
 * the dsync-descriptor platforms, and the flag's decision on the
 * pwritev2() one. */
MDBX_INTERNAL bool osal_io_write_through(const MDBX_env *env, bool force_lazy, size_t entries) {
#if MDBX_HAVE_PWRITEV2
  /* the same conditions the dsync descriptor's open served by its absence
   * on the master tree: the weak-tail modes (and the deprecated mapped-async
   * one) keep their data in the page cache deliberately - no self-syncing
   * write for their batches */
  return !force_lazy && !(env->flags & (MDBX_SAFE_NOSYNC | DEPRECATED_MAPASYNC)) &&
         entries <= env->options.writethrough_threshold && atomic_load64(&env->lck->unsynced_pages, mo_Relaxed) == 0;
#else
  return osal_io_write_handle(env, force_lazy, entries) != env->dxb_mmap.fd;
#endif /* MDBX_HAVE_PWRITEV2 */
}

int osal_io_lck_init_flush(MDBX_env *env, size_t bytes) {
  return osal_msync_granularity(&env->lck_mmap, bytes, OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE, &env->osal_io.caps);
}

int osal_copy_sync_data_fd(mdbx_filehandle_t fd) {
  /* the copy's flush serves a foreign destination file: no capability
     latch is consulted nor set (the environment's own volume is another
     one, and a copy's refusal says nothing about it) */
  int rc = osal_flush_granularity(fd, OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE, nullptr);
  MPROBE_FAULT(osal_copy_sync_data_err, rc);
  return rc;
}

int osal_copy_sync_meta_fd(mdbx_filehandle_t fd) {
  int rc = osal_flush_granularity(fd, OSAL_IO_GRADE_FULL, nullptr);
  MPROBE_FAULT(osal_copy_sync_meta_err, rc);
  return rc;
}

int osal_copy_set_size_fd(mdbx_filehandle_t fd, uint64_t bytes) {
  int rc = osal_fsetsize(fd, bytes);
  MPROBE_FAULT(osal_copy_set_size_err, rc);
  return rc;
}

int osal_io_ioring_create(MDBX_env *env) {
  return osal_ioring_create(&env->ioring
#if IS_WINDOWS
                            ,
                            env->osal_io.overlapped_direct, env->ioring.overlapped_fd
#endif /* Windows */
  );
}

/* @anchor: osal-io-shutdown */
void osal_io_shutdown(MDBX_env *env) {
  osal_io_t *const io = &env->osal_io;
  /* the prefix tolerance: every provisioned handle is closed only when it
   * was opened, in the reverse order of the provisioning; the overlapped
   * descriptor is the io-ring's (osal_ioring_destroy() closes it), the
   * meta handle only ever aliases the lazy or the dsync one and owns
   * nothing. A failed open runs this path with any prefix of the sequence,
   * so nothing here may assert on what is missing. */
  int rc = MDBX_SUCCESS;
  if (io->dsync_fd != INVALID_HANDLE_VALUE) {
    rc = osal_closefile(io->dsync_fd);
    io->dsync_fd = INVALID_HANDLE_VALUE;
  }
  io->fd4meta = INVALID_HANDLE_VALUE;
  io->overlapped_direct = false;
  io->parking_offset = 0;
  io->creatable = false;
  LOG_IFERR(rc);
}

/*----------------------------------------------------------------------------*/
