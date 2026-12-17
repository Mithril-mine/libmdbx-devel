/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-file.c (Windows part) — files: open/close, read/write, size/sync
/// and filesystem checks.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "osal/windows/private.h"

/*----------------------------------------------------------------------------*/

int osal_mb2w(const char *const src, wchar_t **const pdst) {
  const size_t dst_wlen = MultiByteToWideChar(CP_THREAD_ACP, MB_ERR_INVALID_CHARS, src, -1, nullptr, 0);
  wchar_t *dst = *pdst;
  int rc = ERROR_INVALID_NAME;
  if (unlikely(dst_wlen < 2 || dst_wlen > /* MAX_PATH */ INT16_MAX))
    goto bailout;

  dst = osal_realloc(dst, dst_wlen * sizeof(wchar_t));
  rc = MDBX_ENOMEM;
  if (unlikely(!dst))
    goto bailout;

  *pdst = dst;
  if (likely(dst_wlen == (size_t)MultiByteToWideChar(CP_THREAD_ACP, MB_ERR_INVALID_CHARS, src, -1, dst, (int)dst_wlen)))
    return MDBX_SUCCESS;

  rc = ERROR_INVALID_NAME;
bailout:
  if (*pdst) {
    osal_free(*pdst);
    *pdst = nullptr;
  }
  return rc;
}

/*----------------------------------------------------------------------------*/

int osal_removefile(const pathchar_t *pathname) { return DeleteFileW(pathname) ? MDBX_SUCCESS : (int)GetLastError(); }

int osal_removedirectory(const pathchar_t *pathname) {
  return RemoveDirectoryW(pathname) ? MDBX_SUCCESS : (int)GetLastError();
}

int osal_fileexists(const pathchar_t *pathname) {
  if (GetFileAttributesW(pathname) != INVALID_FILE_ATTRIBUTES)
    return MDBX_RESULT_TRUE;
  int err = GetLastError();
  return osal_is_pathname_absent_error(err) ? MDBX_RESULT_FALSE : err;
}

pathchar_t *osal_fileext(const pathchar_t *pathname, size_t len) {
  const pathchar_t *ext = nullptr;
  for (size_t i = 0; i < len && pathname[i]; i++)
    if (pathname[i] == '.')
      ext = pathname + i;
    else if (osal_isdirsep(pathname[i]))
      ext = nullptr;
  return (pathchar_t *)ext;
}

bool osal_pathequal(const pathchar_t *l, const pathchar_t *r, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    pathchar_t a = l[i];
    pathchar_t b = r[i];
    a = (a == '\\') ? '/' : a;
    b = (b == '\\') ? '/' : b;
    if (a != b)
      return false;
  }
  return true;
}

/* The latch of the last full flush: the handle, the identity of that file and
 * the EOF it covered. This is the airtight growth rule of the granularity - a
 * data-only flush does not guarantee that a grown EOF reaches the medium, so
 * the permission to skip the metadata flush is earned by the unchanged size
 * alone, not by any engine-side proxy - the lemma
 * windows-data-only-flush-unchanged-eof of
 * docs/engineering/libmdbx-invariants.md. The identity is the volume serial
 * number with the file index (osal_fileid_t, the same pair as
 * osal_fileid_by_fd()/osal_fileid_by_path() deliver): Windows reuses handle
 * numbers aggressively, so the number alone cannot key the latch - a reused
 * number of another file must not inherit a stale permission. The latch is
 * keyed by the exact handle number, so a second descriptor of the same file
 * (the lazy/dsync/overlapped handles carry their own numbers) does not
 * inherit the permission - its data-only-grade flush downgrades to the full
 * one, and the full flush re-latches with that number. The latch holds ONE
 * handle: two environments of one process, or an environment beside a copy,
 * evict each other's permission, so their interleaved bare data flushes are
 * all full flushes - correct, only slower. Otherwise the state is advisory:
 * any mismatch, unmeasurable size or racing value merely downgrades the
 * flush to the full one, which is always durability-safe - and the size is
 * measured both before and after the full flush, with the permission latched
 * only when the two measurements are equal, so a size change inside the
 * flush's window is never latched as covered.
 *
 * The accesses are serialized by the process-wide SRWLock, not by the fences
 * alone: the payload is wider than the atomic word on the 32-bit legs, where
 * a torn or mixed-with-the-previous-store read could otherwise coincide with
 * the measured EOF of the same handle under parallel flushes. The lock is
 * zero-initialized, which is the initialized state of both the native SRWLOCK
 * (SRWLOCK_INIT) and the stub fallback of osal-init.c. */
static osal_srwlock_t osal_full_flush_latch_lock;
static mdbx_filehandle_t osal_full_flush_fd = INVALID_HANDLE_VALUE;
static osal_fileid_t osal_full_flush_fileid;
static uint64_t osal_full_flush_eof;

/* Invalidates the latch: every handle creation and destruction point of the
 * OSAL calls it, so a fresh or a Windows-reused handle number always starts
 * with the unknown state - its first flush is a full one. The enumeration is
 * closed: every file handle that may reach osal_fsync() is created by
 * osal_openfile() and destroyed by osal_closefile() - including the ioring's
 * overlapped_fd, whose direct CloseHandle() is routed through
 * osal_closefile() - while the event/thread/section handles and the transient
 * probe handle of osal_fileid_by_path() never reach osal_fsync(). */
static void osal_full_flush_latch_reset(void) {
  imports.srwl_AcquireExclusive(&osal_full_flush_latch_lock);
  osal_full_flush_fd = INVALID_HANDLE_VALUE;
  imports.srwl_ReleaseExclusive(&osal_full_flush_latch_lock);
}

int osal_openfile(const enum osal_openfile_purpose purpose, const MDBX_env *env, const pathchar_t *pathname,
                  mdbx_filehandle_t *fd, mdbx_mode_t unix_mode_bits) {
  /* A fresh handle starts with the unknown full-flush latch - its first flush
   * is a full one (`@anchor: windows-full-flush-eof-latch`); Windows reuses
   * the handle numbers, so the reset must precede any CreateFileW(). */
  osal_full_flush_latch_reset();
  *fd = INVALID_HANDLE_VALUE;

  DWORD CreationDisposition = unix_mode_bits ? OPEN_ALWAYS : OPEN_EXISTING;
  DWORD FlagsAndAttributes = FILE_FLAG_POSIX_SEMANTICS | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
  DWORD DesiredAccess = FILE_READ_ATTRIBUTES;
  DWORD ShareMode = (env->flags & MDBX_EXCLUSIVE) ? 0 : (FILE_SHARE_READ | FILE_SHARE_WRITE);

  switch (purpose) {
  default:
    return ERROR_INVALID_PARAMETER;
  case MDBX_OPEN_LCK:
    CreationDisposition = OPEN_ALWAYS;
    DesiredAccess |= GENERIC_READ | GENERIC_WRITE;
    FlagsAndAttributes |= FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_OVERLAPPED;
    break;
  case MDBX_OPEN_DXB_READ:
    CreationDisposition = OPEN_EXISTING;
    DesiredAccess |= GENERIC_READ;
    ShareMode |= FILE_SHARE_READ;
    break;
  case MDBX_OPEN_DXB_LAZY:
    DesiredAccess |= GENERIC_READ | GENERIC_WRITE;
    /* With the exclusive fast i/o path the data file is opened
     * shareable even in MDBX_EXCLUSIVE, so that the overlapped write-through
     * and dsync handles below can be created from this same process; the
     * exclusivity is then enforced by the constant byte-range locks taken in
     * windows_seize_exclusive(). Only the real data-file opens are relaxed: the
     * lock file above stays unshareable in exclusive mode for a fast rejection
     * of other openers, and DELETE/COPY below keep the original semantics. */
    if (env_exclusive_fastpath(env))
      ShareMode = FILE_SHARE_READ | FILE_SHARE_WRITE;
    break;
  case MDBX_OPEN_DXB_OVERLAPPED_DIRECT:
    FlagsAndAttributes |= FILE_FLAG_NO_BUFFERING;
    __fallthrough /* fall through */;
  case MDBX_OPEN_DXB_OVERLAPPED:
    FlagsAndAttributes |= FILE_FLAG_OVERLAPPED;
    __fallthrough /* fall through */;
  case MDBX_OPEN_DXB_DSYNC:
    CreationDisposition = OPEN_EXISTING;
    DesiredAccess |= GENERIC_WRITE | GENERIC_READ;
    FlagsAndAttributes |= FILE_FLAG_WRITE_THROUGH;
    if (env_exclusive_fastpath(env))
      ShareMode = FILE_SHARE_READ | FILE_SHARE_WRITE; /* see MDBX_OPEN_DXB_LAZY */
    break;
  case MDBX_OPEN_DELETE:
    CreationDisposition = OPEN_EXISTING;
    ShareMode |= FILE_SHARE_DELETE;
    /* LockFileEx() needs data access; DELETE is not needed (the file is removed by name) and would conflict
     * with the handles of processes that still use the database, so WAIT_FOR_UNUSED could never wait */
    DesiredAccess = FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE;
    break;
  case MDBX_OPEN_COPY_EXCL:
    CreationDisposition = CREATE_NEW;
    __fallthrough /* fall through */;
  case MDBX_OPEN_COPY_OVERWRITE:
    ShareMode = 0;
    DesiredAccess |= GENERIC_WRITE;
    if (env->ps >= globals.sys_pagesize)
      FlagsAndAttributes |= FILE_FLAG_NO_BUFFERING;
    break;
  }

  *fd = CreateFileW(pathname, DesiredAccess, ShareMode, nullptr, CreationDisposition, FlagsAndAttributes, nullptr);
  if (*fd == INVALID_HANDLE_VALUE) {
    int err = (int)GetLastError();
    if (err == ERROR_ACCESS_DENIED && purpose == MDBX_OPEN_LCK) {
      if (GetFileAttributesW(pathname) == INVALID_FILE_ATTRIBUTES && osal_is_pathname_absent_error(GetLastError()))
        err = ERROR_FILE_NOT_FOUND;
    }
    /* In exclusive mode a sharing/lock violation means exactly what
     * mdbx_env_open() documents: the environment is in use by another process
     * (or another exclusive opener of this process). Report MDBX_BUSY instead
     * of the raw winerror. */
    if ((env->flags & MDBX_EXCLUSIVE) && osal_is_sharing_violation_error(err))
      err = MDBX_BUSY;
    return err;
  }

  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(*fd, &info)) {
    int err = (int)GetLastError();
    CloseHandle(*fd);
    *fd = INVALID_HANDLE_VALUE;
    if (purpose == MDBX_OPEN_COPY_EXCL)
      DeleteFileW(pathname) /* created here by CREATE_NEW, unknown to the caller */;
    return err;
  }
  const DWORD AttributesDiff =
      (info.dwFileAttributes ^ FlagsAndAttributes) & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
                                                      FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_COMPRESSED);
  if (AttributesDiff)
    (void)SetFileAttributesW(pathname, info.dwFileAttributes ^ AttributesDiff);

  return MDBX_SUCCESS;
}

int osal_closefile(mdbx_filehandle_t fd) {
  /* The latch dies with its handle: a closed number may be reused by Windows
   * for another file, which must start with the unknown state
   * (`@anchor: windows-full-flush-eof-latch`). */
  osal_full_flush_latch_reset();
  return CloseHandle(fd) ? MDBX_SUCCESS : (int)GetLastError();
}

int osal_pread(mdbx_filehandle_t fd, void *buf, size_t bytes, uint64_t offset) {
  return osal_pread_ev(fd, 0, buf, bytes, offset);
}

int osal_pread_ev(mdbx_filehandle_t fd, HANDLE ev, void *buf, size_t bytes, uint64_t offset) {
  if (bytes > MAX_IO_BYTES)
    return MDBX_EINVAL;
  OVERLAPPED ov;
  ov.Internal = 0;
  ov.InternalHigh = 0;
  ov.Offset = (DWORD)offset;
  ov.OffsetHigh = HIGH_DWORD(offset);
  ov.hEvent = ev;

  DWORD read;
  if (unlikely(!ReadFile(fd, buf, (DWORD)bytes, &read, &ov))) {
    int err = (int)GetLastError();
    if (err != ERROR_IO_PENDING)
      return (err == MDBX_SUCCESS) ? /* paranoia */ ERROR_READ_FAULT : err;
    if (!GetOverlappedResult(fd, &ov, &read, true)) {
      err = (int)GetLastError();
      CancelIo(fd);
      return (err == MDBX_SUCCESS) ? /* paranoia */ ERROR_READ_FAULT : err;
    }
  }
  return (bytes == (size_t)read) ? MDBX_SUCCESS : MDBX_ENODATA;
}

int osal_pwrite(mdbx_filehandle_t fd, const void *buf, size_t bytes, uint64_t offset) {
  return osal_pwrite_ev(fd, 0, buf, bytes, offset);
}

int osal_pwrite_ev(mdbx_filehandle_t fd, HANDLE ev, const void *buf, size_t bytes, uint64_t offset) {
  while (true) {
    OVERLAPPED ov;
    ov.Internal = 0;
    ov.InternalHigh = 0;
    ov.Offset = (DWORD)offset;
    ov.OffsetHigh = HIGH_DWORD(offset);
    ov.hEvent = ev;

    DWORD written;
    if (unlikely(!WriteFile(fd, buf, likely(bytes <= MAX_IO_BYTES) ? (DWORD)bytes : MAX_IO_BYTES, &written, &ov))) {
      int err = (int)GetLastError();
      if (err != ERROR_IO_PENDING)
        return (err == MDBX_SUCCESS) ? /* paranoia */ ERROR_WRITE_FAULT : err;
      if (!GetOverlappedResult(fd, &ov, &written, true)) {
        err = (int)GetLastError();
        CancelIo(fd);
        return (err == MDBX_SUCCESS) ? /* paranoia */ ERROR_WRITE_FAULT : err;
      }
    }
    if (likely(bytes == written))
      return MDBX_SUCCESS;
    bytes -= written;
    offset += written;
    buf = ptr_disp(buf, written);
  }
}

int osal_write(mdbx_filehandle_t fd, const void *buf, size_t bytes) {
  while (true) {
    DWORD written;
    if (unlikely(!WriteFile(fd, buf, likely(bytes <= MAX_IO_BYTES) ? (DWORD)bytes : MAX_IO_BYTES, &written, nullptr)))
      return (int)GetLastError();
    if (likely(bytes == written))
      return MDBX_SUCCESS;
    bytes -= written;
    buf = ptr_disp(buf, written);
  }
}

int osal_pwritev(mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt, uint64_t offset) {
  size_t expected = 0;
  for (size_t i = 0; i < sgvcnt; ++i)
    expected += iov[i].iov_len;
  size_t written = 0;
  for (size_t i = 0; i < sgvcnt; ++i) {
    int rc = osal_pwrite(fd, iov[i].iov_base, iov[i].iov_len, offset);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    written += iov[i].iov_len;
    offset += iov[i].iov_len;
  }
  return (expected == written) ? MDBX_SUCCESS : MDBX_EIO /* ERROR_WRITE_FAULT */;
}

/* Write an auxiliary (stub) buffer to the database body through the handle that
 * holds the per-txn body lock: overlapped_fd on Windows when present, otherwise
 * the memory-mapped (lazy) handle.  On Windows byte-range locks are per-handle,
 * so writing a locked region through a different handle fails with
 * ERROR_LOCK_VIOLATION; routing through the lock owner avoids that.
 *
 * Both helpers delegate to osal_pwrite()/osal_pwritev(), which on Windows
 * already implement a synchronous-over-overlapped write with hEvent == NULL
 * (GetOverlappedResult waits on the file handle, not on a manual-reset event).
 * Because the scatter-gather segments are written strictly one after another,
 * there is no risk of reusing a shared event across in-flight operations. */
int osal_dxb_write_stub(const MDBX_env *env, const void *buf, size_t bytes, uint64_t offset) {
  if (env->ioring.overlapped_fd)
    return osal_pwrite(env->ioring.overlapped_fd, buf, bytes, offset);
  return osal_pwrite(env->lazy_fd, buf, bytes, offset);
}

int osal_dxb_write_stubv(const MDBX_env *env, struct iovec *iov, size_t sgvcnt, uint64_t offset) {
  if (env->ioring.overlapped_fd)
    return osal_pwritev(env->ioring.overlapped_fd, iov, sgvcnt, offset);
  return osal_pwritev(env->lazy_fd, iov, sgvcnt, offset);
}

/* The per-process latch of the data-only flush acceptance: flipped off by
 * the first rejected data-only attempt, whatever NTSTATUS it answered, so a
 * steady NOMETASYNC commit never pays a failing syscall per commit. The
 * latch is process-wide: one rejection - from any environment's volume -
 * disables the data-only flush for every environment of the process for its
 * life, the safe side of the bargain. The relaxed atomic of the suite keeps
 * the access race-free by construction. The absence of the import (Windows 7
 * and older, Wine) is the same "full flush only" state, just decided once at
 * startup by windows_import(). */
static mdbx_atomic_uint32_t osal_dsync_only_rejected;

/* Why the full-flush leg was taken, as the osal_sync_full probe's value. */
enum osal_sync_full_reason {
  osal_sync_full_requested,     /* the SIZE and/or IODQ bits request the full flush */
  osal_sync_full_import_absent, /* NtFlushBuffersFileEx() is not available */
  osal_sync_full_flag_latched,  /* the data-only flag was rejected, latched off */
  osal_sync_full_eof_unmatched, /* the unchanged-size proof failed */
  osal_sync_full_query_failed   /* the candidate identity/size query failed */
};

/* The single Windows flush primitive behind osal_fsync()/osal_msync(): the
 * granularity rides the existing `enum osal_syncmode_bits` - a bare
 * MDBX_SYNC_DATA request is the fdatasync-grade data-only flush served by
 * NtFlushBuffersFileEx()'s FLUSH_FLAGS_FILE_DATA_SYNC_ONLY, every other
 * flush-capable combination (SIZE and/or IODQ, in any pairing with DATA) is
 * the full flush, the FlushFileBuffers() equivalent of NtFlushBuffersFileEx()
 * with no flags - the conservative, pre-existing behaviour of this leg. The
 * POSIX leg differs in its own way (it switches on DATA|SIZE alone: DATA with
 * IODQ is fdatasync() there, IODQ alone a no-op), so the legs are aligned in
 * intent, not bit-for-bit. */
/* @anchor: windows-osal-fsync-granularity */
int osal_fsync(mdbx_filehandle_t fd, enum osal_syncmode_bits mode_bits) {
  if ((mode_bits & (MDBX_SYNC_DATA | MDBX_SYNC_IODQ)) == 0)
    return MDBX_SUCCESS /* nothing to flush, as before */;

  /* The candidate check, before the fallback's per-process latch: once the
   * data-only flag is rejected there is nothing to serve, so the check - and
   * its single metadata query - must not be paid anymore. The query itself is
   * one osal_fileid_size_by_fd() call, which serves both the unchanged-size
   * proof and the identity. */
  osal_fileid_t fileid;
  uint64_t eof;
  bool unchanged_since_full_flush = false;
  bool candidate_query_failed = false;
  if (mode_bits == MDBX_SYNC_DATA && !atomic_load32(&osal_dsync_only_rejected, mo_Relaxed) &&
      imports.NtFlushBuffersFileEx != nullptr) {
    const int rc = osal_fileid_size_by_fd(fd, &fileid, &eof);
    if (likely(rc == MDBX_SUCCESS)) {
      imports.srwl_AcquireExclusive(&osal_full_flush_latch_lock);
      unchanged_since_full_flush =
          osal_full_flush_fd == fd && osal_fileid_eq(&fileid, &osal_full_flush_fileid) && osal_full_flush_eof == eof;
      imports.srwl_ReleaseExclusive(&osal_full_flush_latch_lock);
    } else {
      candidate_query_failed = true;
      WARNING("osal_fsync: the candidate identity/size query failed: fd %p, error %d", fd, rc);
    }
  }

  if (unchanged_since_full_flush) {
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = imports.NtFlushBuffersFileEx(fd, FLUSH_FLAGS_FILE_DATA_SYNC_ONLY, nullptr, 0, &iosb);
    /* The fault site allows tests to fail the data-only attempt deterministically. */
    MPROBE_FAULT(osal_sync_data_only_err, status);
    MPROBE_WATCH(osal_sync_data_only, status);
    if (NT_SUCCESS(status))
      return MDBX_SUCCESS;
    /* Anything but success latches the process onto the full flush and this
     * call falls back to it: which systems reject the flag with which status
     * is undocumented, so the outcome is the full flush's own - returned
     * below through the existing conversion, nothing swallowed. */
    /* @anchor: windows-dsync-only-latch */
    atomic_store32(&osal_dsync_only_rejected, true, mo_Relaxed);
  }

  const enum osal_sync_full_reason reason = (mode_bits != MDBX_SYNC_DATA)   ? osal_sync_full_requested
                                            : !imports.NtFlushBuffersFileEx ? osal_sync_full_import_absent
                                            : candidate_query_failed        ? osal_sync_full_query_failed
                                            : atomic_load32(&osal_dsync_only_rejected, mo_Relaxed)
                                                ? osal_sync_full_flag_latched
                                                : osal_sync_full_eof_unmatched;
  MPROBE_WATCH(osal_sync_full, reason);

  if (!FlushFileBuffers(fd))
    return (int)GetLastError();

  /* Latch what this full flush covered, with the file's identity. The size
   * is measured before and after the flush, and the latch is filled only
   * when the two measurements are equal: a size change inside the flush's
   * window is not covered by it, so the latch stays unset and the next bare
   * data request takes the full flush again. Invalidated first, so a failed
   * size query leaves no stale permission behind. The resets at the
   * open/close points pair with this latch. */
  /* @anchor: windows-full-flush-eof-latch */
  imports.srwl_AcquireExclusive(&osal_full_flush_latch_lock);
  osal_full_flush_fd = INVALID_HANDLE_VALUE;
  uint64_t eof_before_flush;
  if (osal_fileid_size_by_fd(fd, &fileid, &eof_before_flush) == MDBX_SUCCESS &&
      osal_fileid_size_by_fd(fd, &fileid, &eof) == MDBX_SUCCESS && eof_before_flush == eof) {
    osal_full_flush_fileid = fileid;
    osal_full_flush_eof = eof;
    osal_full_flush_fd = fd;
  }
  imports.srwl_ReleaseExclusive(&osal_full_flush_latch_lock);
  return MDBX_SUCCESS;
}

int osal_filesize(mdbx_filehandle_t fd, uint64_t *length) {
  osal_fileid_t unused;
  return osal_fileid_size_by_fd(fd, &unused, length);
}

int osal_is_pipe(mdbx_filehandle_t fd) {
  switch (GetFileType(fd)) {
  case FILE_TYPE_DISK:
    return MDBX_RESULT_FALSE;
  case FILE_TYPE_CHAR:
  case FILE_TYPE_PIPE:
    return MDBX_RESULT_TRUE;
  default:
    return (int)GetLastError();
  }
}

int osal_fsetsize(mdbx_filehandle_t fd, const uint64_t length) {
  if (imports.SetFileInformationByHandle) {
    FILE_END_OF_FILE_INFO EndOfFileInfo;
    EndOfFileInfo.EndOfFile.QuadPart = length;
    return imports.SetFileInformationByHandle(fd, FileEndOfFileInfo, &EndOfFileInfo, sizeof(FILE_END_OF_FILE_INFO))
               ? MDBX_SUCCESS
               : (int)GetLastError();
  } else {
    LARGE_INTEGER li;
    li.QuadPart = length;
    return (SetFilePointerEx(fd, li, nullptr, FILE_BEGIN) && SetEndOfFile(fd)) ? MDBX_SUCCESS : (int)GetLastError();
  }
}

int osal_fseek(mdbx_filehandle_t fd, uint64_t pos) {
  LARGE_INTEGER li;
  li.QuadPart = pos;
  return SetFilePointerEx(fd, li, nullptr, FILE_BEGIN) ? MDBX_SUCCESS : (int)GetLastError();
}

/*----------------------------------------------------------------------------*/

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
