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
 * Requests that need both the metadata and the sync (SIZE with IODQ) are
 * the full flush, as well as every request when NtFlushBuffersFileEx() is
 * not available (Windows 7 and older, Wine) - the FlushFileBuffers() leg is
 * the single place with a direct FlushFileBuffers() call in the codebase.
 * For a granular request any failure of NtFlushBuffersFileEx() falls back
 * to that same leg: which file systems (ReFS and others non-NTFS) reject
 * which Flags values with which NTSTATUS is undocumented, so the full
 * flush's outcome is returned through the existing conversion, nothing
 * swallowed.
 *
 * TODO: the per-call retry of a rejected Flags value wastes one syscall on
 * the volumes/filesystems that reject it (ReFS, non-NTFS) for every
 * granular request. The move to the internal APIs with indirect calls
 * through dispatch tables will latch the per-volume capability - see
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1004
 */
/* @anchor: windows-msync-fsync-granularity */
int osal_flush_granularity(mdbx_filehandle_t fd, const unsigned grade) {
  if (!grade)
    return MDBX_SUCCESS;
  if (likely(imports.NtFlushBuffersFileEx && grade < (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_SIZE | OSAL_IO_GRADE_IODQ))) {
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
    if (NT_SUCCESS(status))
      return MDBX_SUCCESS;
    /* Anything but success falls back to the full flush: which systems reject
     * the Flags with which status is undocumented, so the outcome is the full
     * flush's own - returned below through the existing conversion. */
  }

  /* The FlushFileBuffers() leg: the full flush for the SIZE-with-IODQ requests,
   * the only serving primitive when NtFlushBuffersFileEx() is unavailable, and
   * the fallback for a rejected granular attempt. */
  MPROBE_COLLECT(msync_fsync_full, 0);
  if (!FlushFileBuffers(fd))
    return (int)GetLastError();
  return MDBX_SUCCESS;
}

/* The mapped range's flush: FlushViewOfFile, then the shape's granularity
 * (the same classifier the explicit-write path uses instead of a second
 * copy of the same logic). */
int osal_msync_granularity(osal_mmap_t *map, size_t length, const unsigned grade) {
  if (!MDBX_MMAP_NEEDS_JOLT && !grade)
    return MDBX_SUCCESS;
  if (!FlushViewOfFile(map->base, length))
    return (int)GetLastError();
  return osal_flush_granularity(map->fd, grade);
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
  return osal_flush_granularity(env->dxb_mmap.fd, grade);
}

/* The commit durability after the meta write: the meta-class shape (the
 * DATA_SYNC_ONLY granularity). The weak-tail commits never reach the
 * point - the engine's own mode gate carries the #1073 п.2 fix (the weak
 * tail's meta stays deferred, the unsynced accounting unchanged). */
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
  return osal_flush_granularity(env->dxb_mmap.fd, OSAL_IO_GRADE_FULL);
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
  return osal_flush_granularity(env->dxb_mmap.fd, OSAL_IO_GRADE_FULL);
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
  return osal_msync_granularity(&env->dxb_mmap, bytes, grade);
}

/* The flavour's contribution to the dispatch table: the sync-class points
 * above (the engine-agnostic ones are filled by osal_io_configure()
 * itself). */
void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  (void)env;
  io->flush_after_data = io_flush_after_data;
  io->flush_after_meta = io_flush_after_meta;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->msync_range = io_msync_range;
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
