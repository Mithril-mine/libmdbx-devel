/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#if defined(_WIN32) || defined(_WIN64) || defined(_WINDOWS)

/* PREAMBLE FOR WINDOWS:
 *
 * We are not concerned for performance here.
 * If you are running Windows a performance could NOT be the goal.
 * Otherwise please use Linux. */

#include "internals.h"

#define LCK_SHARED 0
#define LCK_EXCLUSIVE LOCKFILE_EXCLUSIVE_LOCK
#define LCK_WAITFOR 0
#define LCK_DONTWAIT LOCKFILE_FAIL_IMMEDIATELY

static int flock_ex(HANDLE fd, HANDLE event, unsigned flags, size_t offset, size_t bytes, unsigned timeout_ms) {
  TRACE("lock>>: fd %p, timeout %u ms, event %p, flags 0x%x offset %zu, bytes %zu >>", fd, timeout_ms, event, flags,
        offset, bytes);
  ASSERT(timeout_ms == 0 || (event && event != INVALID_HANDLE_VALUE));
  ASSERT(timeout_ms == 0 || (flags & LCK_DONTWAIT) == 0);
  OVERLAPPED ov;
  ov.Internal = 0;
  ov.InternalHigh = 0;
  ov.hEvent = event;
  ov.Offset = (DWORD)offset;
  ov.OffsetHigh = HIGH_DWORD(offset);

  int injected = 0;
  /* testing: a failing lock request, e.g. an I/O error on the lock file
   * (not ERROR_IO_PENDING nor MDBX_RESULT_TRUE: no request is made, so neither means a failure here) */
  MPROBE_FAULT(flock_ex_error, injected);
  if (likely(!injected) && LockFileEx(fd, flags, 0, (DWORD)bytes, HIGH_DWORD(bytes), &ov)) {
    TRACE("lock<<: fd %p, timeout %u ms, event %p, flags 0x%x offset %zu, bytes %zu << %s", fd, timeout_ms, event,
          flags, offset, bytes, "done");
    return MDBX_SUCCESS;
  }

  DWORD rc = injected ? (DWORD)injected : GetLastError(), unused;
  if (rc == ERROR_IO_PENDING) {
    if (timeout_ms) {
      rc = osal_waitstatus2errcode(WaitForSingleObject(event, timeout_ms));
      if (rc != MDBX_SUCCESS) {
        if (rc == ERROR_TIMEOUT)
          rc = ERROR_LOCK_VIOLATION;
        goto bailout;
      }
    }
    if (GetOverlappedResult(fd, &ov, &unused, true)) {
      TRACE("lock<<: fd %p, timeout %u ms, event %p, flags 0x%x offset %zu, bytes %zu << %s", fd, timeout_ms, event,
            flags, offset, bytes, "overlapped-done");
      return MDBX_SUCCESS;
    }
    rc = GetLastError();
  bailout:
    CancelIo(fd);
    /* `ov` is on the stack: wait until the cancelled request is completed,
     * and release the lock if it was granted before the cancellation took effect */
    if (GetOverlappedResult(fd, &ov, &unused, true))
      UnlockFile(fd, (DWORD)offset, HIGH_DWORD(offset), (DWORD)bytes, HIGH_DWORD(bytes));
  }

  TRACE("lock<<: fd %p, timeout %u ms, event %p, flags 0x%x offset %zu, bytes %zu << err %d", fd, timeout_ms, event,
        flags, offset, bytes, (int)rc);
  return (int)rc;
}

static int flock_lck(const MDBX_env *env, unsigned flags, size_t offset, size_t bytes, unsigned timeout_ms) {
  return flock_ex(env->lck_mmap.fd, env->lck_lock_event, flags, offset, bytes, timeout_ms);
}

static int flock_dxb(const MDBX_env *env, unsigned flags, size_t offset, size_t bytes) {
  const HANDLE fd4data = env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd;
  return flock_ex(fd4data, env->dxb_lock_event, flags, offset, bytes, 0);
}

static int funlock(mdbx_filehandle_t fd, size_t offset, size_t bytes) {
  TRACE("unlock: fd %p, offset %zu, bytes %zu", fd, offset, bytes);
  return UnlockFile(fd, (DWORD)offset, HIGH_DWORD(offset), (DWORD)bytes, HIGH_DWORD(bytes)) ? MDBX_SUCCESS
                                                                                            : (int)GetLastError();
}

/*----------------------------------------------------------------------------*/
/* global `write` lock for write-txt processing,
 * exclusive locking both meta-pages) */

#ifdef _WIN64
#define DXB_MAXLEN UINT64_C(0x7fffFFFFfff00000)
#else
#define DXB_MAXLEN UINT32_C(0x7ff00000)
#endif
#define DXB_BODY (env->ps * (size_t)NUM_METAS), DXB_MAXLEN
#define DXB_WHOLE 0, DXB_MAXLEN

int lck_txn_lock(MDBX_env *env, bool dontwait) {
  if (dontwait) {
    if (!TryEnterCriticalSection(&env->dxb_event_cs))
      return MDBX_BUSY;
  } else {
    int err = osal_fastmutex_acquire(&env->dxb_event_cs);
    if (unlikely(err != MDBX_SUCCESS))
      return err;
  }

  eASSERT0(env, !env->basal_txn || !env->basal_txn->owner);
  if (env->flags & MDBX_EXCLUSIVE)
    goto done;

  int rc = flock_dxb(env, dontwait ? (LCK_EXCLUSIVE | LCK_DONTWAIT) : (LCK_EXCLUSIVE | LCK_WAITFOR), DXB_BODY);

  if (rc == MDBX_SUCCESS) {
  done:
    if (env->basal_txn)
      env->basal_txn->owner = osal_thread_self();
    /* Zap: Failing to release lock 'env->dxb_event_cs'
     *      in function 'mdbx_txn_lock' */
    MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(26115);
    return MDBX_SUCCESS;
  }

  LeaveCriticalSection(&env->dxb_event_cs);
  return (!dontwait || rc != ERROR_LOCK_VIOLATION) ? rc : MDBX_BUSY;
}

void lck_txn_unlock(MDBX_env *env) {
  eASSERT1(env, !env->basal_txn || env->basal_txn->owner == osal_thread_self());
  if ((env->flags & MDBX_EXCLUSIVE) == 0) {
    int err = funlock(env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd, DXB_BODY);
    if (err != MDBX_SUCCESS)
      panic_fmt(env, "lck/%s-unlock error %d", "txn", err);
  }
  if (env->basal_txn)
    env->basal_txn->owner = 0;
  LeaveCriticalSection(&env->dxb_event_cs);
}

/*----------------------------------------------------------------------------*/
/* global `read` lock for readers registration,
 * exclusive locking `rdt_length` (second) cacheline */

#define LCK_LO_OFFSET 0
#define LCK_LO_LEN offsetof(lck_t, rdt_length)
#define LCK_UP_OFFSET LCK_LO_LEN
#define LCK_UP_LEN (sizeof(lck_t) - LCK_UP_OFFSET)
#define LCK_LOWER LCK_LO_OFFSET, LCK_LO_LEN
#define LCK_UPPER LCK_UP_OFFSET, LCK_UP_LEN

int lck_rdt_lock(MDBX_env *env) {
  imports.srwl_AcquireShared(&env->remap_lock);

  int rc = osal_fastmutex_acquire(&env->lck_event_cs);
  if (unlikely(rc != MDBX_SUCCESS))
    goto bailout;

  if (env->lck_mmap.fd == INVALID_HANDLE_VALUE)
    goto done; /* readonly database in readonly filesystem */

  /* transition from S-? (used) to S-E (locked),
   * e.g. exclusive lock upper-part */
  if (env->flags & MDBX_EXCLUSIVE)
    goto done;

  rc = flock_lck(env, LCK_EXCLUSIVE | LCK_WAITFOR, LCK_UPPER, 0);
  if (rc == MDBX_SUCCESS) {
  done:
    MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(26115);
    return MDBX_SUCCESS;
  }
  osal_fastmutex_release(&env->lck_event_cs);

bailout:
  imports.srwl_ReleaseShared(&env->remap_lock);
  return rc;
}

void lck_rdt_unlock(MDBX_env *env) {
  if (env->lck_mmap.fd != INVALID_HANDLE_VALUE && (env->flags & MDBX_EXCLUSIVE) == 0) {
    /* transition from S-E (locked) to S-? (used), e.g. unlock upper-part */
    int err = funlock(env->lck_mmap.fd, LCK_UPPER);
    if (err != MDBX_SUCCESS)
      panic_fmt(env, "lck/%s-unlock error %d", "rdt", err);
  }
  LeaveCriticalSection(&env->lck_event_cs);
  imports.srwl_ReleaseShared(&env->remap_lock);
}

int osal_lockfile(mdbx_filehandle_t fd, bool wait) {
  return flock_ex(fd, 0, wait ? LCK_EXCLUSIVE | LCK_WAITFOR : LCK_EXCLUSIVE | LCK_DONTWAIT, 0, DXB_MAXLEN, 0);
}

/* Acquire the constant byte-range locks that enforce exclusivity when the
 * data file is opened shareable (see env_exclusive_fastpath()).
 *
 * The whole file is covered by two locks, each taken through the very handle
 * that writes the corresponding region, since Windows byte-range locks are
 * per-handle: a locked region may be written only through the lock owner.
 *  - meta region [0, ps*NUM_METAS) via fd4meta;
 *  - body region [ps*NUM_METAS, DXB_MAXLEN) via fd4data (overlapped ?: lazy).
 * The locks are held until lck_unlock()/env close and do not interfere with
 * SetEndOfFile (resize), FlushFileBuffers or CPU access via the memory map.
 *
 * TODO: This function should be moved and renamed; ask the owner for details.
 */
int windows_seize_exclusive(MDBX_env *env) {
  if (!env_exclusive_fastpath(env))
    return MDBX_SUCCESS;

  const HANDLE fd4data = env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd;
  const size_t meta_bytes = pgno2bytes(env, NUM_METAS);
  jitter4testing(false);

  int rc = flock_ex(env->fd4meta, env->dxb_lock_event, LCK_EXCLUSIVE | LCK_DONTWAIT, 0, meta_bytes, 0);
  if (rc != MDBX_SUCCESS) {
    ERROR("%s, err %u", "seize-exclusive(meta)", rc);
    return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
  }

  jitter4testing(false);
  rc = flock_ex(fd4data, env->dxb_lock_event, LCK_EXCLUSIVE | LCK_DONTWAIT, DXB_BODY, 0);
  if (rc != MDBX_SUCCESS) {
    ERROR("%s, err %u", "seize-exclusive(body)", rc);
    const int err = funlock(env->fd4meta, 0, meta_bytes);
    if (err != MDBX_SUCCESS)
      panic_fmt(env, "dxb/%s-unlock error %u", "seize-exclusive(meta) rollback", err);
    return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
  }

  DEBUG("%s", "seize-exclusive: constant meta+body locks acquired");
  return MDBX_SUCCESS;
}

static int suspend_and_append(mdbx_handle_array_t **array, const DWORD ThreadId, const int injected) {
  const unsigned limit = (*array)->limit;
  if ((*array)->count == limit) {
    mdbx_handle_array_t *const ptr = osal_realloc(
        (limit > ARRAY_LENGTH((*array)->handles)) ? *array : /* don't free initial array on the stack */ nullptr,
        sizeof(mdbx_handle_array_t) + sizeof(HANDLE) * (limit * (size_t)2 - ARRAY_LENGTH((*array)->handles)));
    if (!ptr)
      return MDBX_ENOMEM;
    if (limit == ARRAY_LENGTH((*array)->handles))
      *ptr = **array;
    *array = ptr;
    (*array)->limit = limit * 2;
  }

  HANDLE hThread = nullptr;
  if (likely(!injected) || (*array)->count == 0)
    hThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, ThreadId);
  else
    SetLastError((DWORD)injected);
  if (hThread == nullptr)
    return (int)GetLastError();

  if (SuspendThread(hThread) == (DWORD)-1) {
    int err = (int)GetLastError();
    DWORD ExitCode;
    if (err == /* workaround for Win10 UCRT bug */ ERROR_ACCESS_DENIED || !GetExitCodeThread(hThread, &ExitCode) ||
        ExitCode != STILL_ACTIVE)
      err = MDBX_SUCCESS;
    CloseHandle(hThread);
    return err;
  }

  (*array)->handles[(*array)->count++] = hThread;
  return MDBX_SUCCESS;
}

int osal_suspend_threads_before_remap(MDBX_env *env, mdbx_handle_array_t **array) {
  eASSERT0(env, (env->flags & MDBX_NOSTICKYTHREADS) == 0);
  const uintptr_t CurrentTid = GetCurrentThreadId();
  int injected = 0;
  /* testing: OpenThread() fails for a later thread, e.g. one that has ended while its reader slot remained; evaluated
   * before any thread is suspended, since the probe bus may take a lock that a suspended thread holds */
  MPROBE_FAULT(suspend_open_thread_error, injected);
  int rc;
  if (env->lck_mmap.lck) {
    /* Scan LCK for threads of the current process */
    const reader_slot_t *const begin = env->lck_mmap.lck->rdt;
    const reader_slot_t *const end = begin + rdt_count(env, env->lck_mmap.lck);
    const uintptr_t WriteTxnOwner = env->basal_txn ? env->basal_txn->owner : 0;
    for (const reader_slot_t *reader = begin; reader < end; ++reader) {
      if (reader->pid.weak != env->pid || !reader->tid.weak || reader->tid.weak >= MDBX_TID_TXN_OUSTED) {
      skip_lck:
        continue;
      }
      if (reader->tid.weak == CurrentTid || reader->tid.weak == WriteTxnOwner)
        goto skip_lck;

      rc = suspend_and_append(array, (mdbx_tid_t)reader->tid.weak, injected);
      if (rc != MDBX_SUCCESS) {
      bailout_lck:
        (void)osal_resume_threads_after_remap(*array);
        return rc;
      }
    }
    if (WriteTxnOwner && WriteTxnOwner != CurrentTid) {
      rc = suspend_and_append(array, (mdbx_tid_t)WriteTxnOwner, injected);
      if (rc != MDBX_SUCCESS)
        goto bailout_lck;
    }
  } else {
    /* Without LCK (i.e. read-only mode).
     * Walk through a snapshot of all running threads */
    eASSERT0(env, env->flags & (MDBX_EXCLUSIVE | MDBX_RDONLY));
    const HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE)
      return (int)GetLastError();

    THREADENTRY32 entry;
    entry.dwSize = sizeof(THREADENTRY32);

    if (!Thread32First(hSnapshot, &entry)) {
      rc = (int)GetLastError();
    bailout_toolhelp:
      CloseHandle(hSnapshot);
      (void)osal_resume_threads_after_remap(*array);
      return rc;
    }

    do {
      if (entry.th32OwnerProcessID != env->pid || entry.th32ThreadID == CurrentTid)
        continue;

      rc = suspend_and_append(array, entry.th32ThreadID, injected);
      if (rc != MDBX_SUCCESS)
        goto bailout_toolhelp;

    } while (Thread32Next(hSnapshot, &entry));

    rc = (int)GetLastError();
    if (rc != ERROR_NO_MORE_FILES)
      goto bailout_toolhelp;
    CloseHandle(hSnapshot);
  }

  return MDBX_SUCCESS;
}

int osal_resume_threads_after_remap(mdbx_handle_array_t *array) {
  int rc = MDBX_SUCCESS;
  for (unsigned i = 0; i < array->count; ++i) {
    const HANDLE hThread = array->handles[i];
    if (ResumeThread(hThread) == (DWORD)-1) {
      const int err = (int)GetLastError();
      DWORD ExitCode;
      if (err != /* workaround for Win10 UCRT bug */ ERROR_ACCESS_DENIED && GetExitCodeThread(hThread, &ExitCode) &&
          ExitCode == STILL_ACTIVE)
        rc = err;
    }
    CloseHandle(hThread);
  }
  /* forget the closed handles: after a failed suspension the caller calls this again */
  array->count = 0;
  return rc;
}

/*----------------------------------------------------------------------------*/
/* global `initial` lock for lockfile initialization,
 * exclusive/shared locking first cacheline */

/* Briefly description of locking schema/algorithm:
 *  - Windows does not support upgrading or downgrading for file locking.
 *  - Therefore upgrading/downgrading is emulated by shared and exclusive
 *    locking of upper and lower halves.
 *  - In other words, we have FSM with possible 9 states,
 *    i.e. free/shared/exclusive x free/shared/exclusive == 9.
 *    Only 6 states of FSM are used, which 2 of ones are transitive.
 *
 * States:
 *  LO HI
 *   ?-?  = free, i.e. unlocked
 *   S-?  = used, i.e. shared lock
 *   E-?  = exclusive-read, i.e. operational exclusive
 *   ?-S
 *   ?-E  = middle (transitive state)
 *   S-S
 *   S-E  = locked (transitive state)
 *   E-S
 *   E-E  = exclusive-write, i.e. exclusive due (re)initialization
 *
 *  The lck_seize() moves the locking-FSM from the initial free/unlocked
 *  state to the "exclusive write" (and returns MDBX_RESULT_TRUE) if possible,
 *  or to the "used" (and returns MDBX_RESULT_FALSE).
 *
 *  The lck_downgrade() moves the locking-FSM from "exclusive write"
 *  state to the "used" (i.e. shared) state.
 *
 *  The lck_upgrade() moves the locking-FSM from "used" (i.e. shared)
 *  state to the "exclusive write" state.
 */

static void lck_unlock(MDBX_env *env) {
  int err;

  if (env->lck_mmap.fd != INVALID_HANDLE_VALUE) {
    /* double `unlock` for robustly remove overlapped shared/exclusive locks */
    do
      err = funlock(env->lck_mmap.fd, LCK_LOWER);
    while (err == MDBX_SUCCESS);
    ASSERT(err == ERROR_NOT_LOCKED || (globals.running_under_Wine && err == ERROR_LOCK_VIOLATION));
    SetLastError(ERROR_SUCCESS);

    do
      err = funlock(env->lck_mmap.fd, LCK_UPPER);
    while (err == MDBX_SUCCESS);
    ASSERT(err == ERROR_NOT_LOCKED || (globals.running_under_Wine && err == ERROR_LOCK_VIOLATION));
    SetLastError(ERROR_SUCCESS);
  }

  const HANDLE fd4data = env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd;
  if (fd4data != INVALID_HANDLE_VALUE) {
    /* explicitly unlock to avoid latency for other processes (windows kernel
     * releases such locks via deferred queues) */
    do
      err = funlock(fd4data, DXB_BODY);
    while (err == MDBX_SUCCESS);
    ASSERT(err == ERROR_NOT_LOCKED || (globals.running_under_Wine && err == ERROR_LOCK_VIOLATION));
    SetLastError(ERROR_SUCCESS);

    do
      err = funlock(fd4data, DXB_WHOLE);
    while (err == MDBX_SUCCESS);
    ASSERT(err == ERROR_NOT_LOCKED || (globals.running_under_Wine && err == ERROR_LOCK_VIOLATION));
    SetLastError(ERROR_SUCCESS);
  }

  /* Release the constant meta-region lock of the exclusive fast i/o path.
   * It is held via fd4meta, which may be a different handle (dsync_fd) than
   * fd4data, so the loops above do not cover it.
   * NOTE: lck_unlock() is also called from lck_destroy() during env close;
   * env->flags keeps MDBX_EXCLUSIVE there (only ENV_INTERNAL_FLAGS are cleared
   * beforehand) and env->ps/env->fd4meta are still valid at that point, so the
   * predicate and pgno2bytes() below evaluate exactly as when the lock was
   * taken. env_close() resets fd4meta after closing the fds, guarding the
   * failed-open/retry path against unlocking a stale handle. */
  if (env_exclusive_fastpath(env) && env->fd4meta != INVALID_HANDLE_VALUE) {
    do
      err = funlock(env->fd4meta, 0, pgno2bytes(env, NUM_METAS));
    while (err == MDBX_SUCCESS);
    ASSERT(err == ERROR_NOT_LOCKED || (globals.running_under_Wine && err == ERROR_LOCK_VIOLATION));
    SetLastError(ERROR_SUCCESS);
  }
}

#define TIMEOUT_SHORT_MS 121
#define TIMEOUT_LONG_MS 900000 /* 15 min */

/* Seize state as 'exclusive-write' (E-E and returns MDBX_RESULT_TRUE)
 * or as 'used' (S-? and returns MDBX_RESULT_FALSE).
 * Otherwise returns an error. */
static int internal_seize_lck(MDBX_env *env) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);

  /* 1) now on ?-? (free), get ?-E (middle) */
  jitter4testing(false);
  int rc = flock_lck(env, LCK_EXCLUSIVE | LCK_WAITFOR, LCK_UPPER, TIMEOUT_LONG_MS);
  if (rc != MDBX_SUCCESS) {
    /* 2) something went wrong, give up */;
    ERROR("%s, err %u", "?-?(free) >> ?-E(middle)", rc);
    return rc;
  }

  /* 3) now on ?-E (middle), try E-E (exclusive-write) */
  jitter4testing(false);
  rc = flock_lck(env, LCK_EXCLUSIVE, LCK_LOWER, TIMEOUT_SHORT_MS);
  if (rc == MDBX_SUCCESS)
    return MDBX_RESULT_TRUE /* 4) got E-E (exclusive-write), done */;

  /* 5) still on ?-E (middle) */
  jitter4testing(false);
  if (!osal_is_sharing_violation_error(rc)) {
    /* 6) something went wrong, give up */
    rc = funlock(env->lck_mmap.fd, LCK_UPPER);
    if (rc != MDBX_SUCCESS)
      panic_fmt(env, "lck/%s-unlock error %u", "?-E(middle) >> ?-?(free)", rc);
    return rc;
  }

  /* 7) still on ?-E (middle), try S-E (locked) */
  jitter4testing(false);
  rc = flock_lck(env, LCK_SHARED, LCK_LOWER, TIMEOUT_LONG_MS);

  jitter4testing(false);
  if (rc != MDBX_SUCCESS)
    ERROR("%s, err %u", "?-E(middle) >> S-E(locked)", rc);

  /* 8) now on S-E (locked) or still on ?-E (middle),
   *    transition to S-? (used) or ?-? (free) */
  int err = funlock(env->lck_mmap.fd, LCK_UPPER);
  if (err != MDBX_SUCCESS)
    panic_fmt(env, "lck/%s-unlock error %u", "X-E(locked/middle) >> X-?(used/free)", err);

  /* 9) now on S-? (used, DONE) or ?-? (free, FAILURE) */
  return rc;
}

int lck_seize(MDBX_env *env) {
  if (env->flags & MDBX_EXCLUSIVE)
    return MDBX_RESULT_TRUE /* nope since files were must be opened
                               non-shareable */
        ;

  if (env->lck_mmap.fd == INVALID_HANDLE_VALUE) {
    /* LY: without-lck mode (e.g. on read-only filesystem) */
    jitter4testing(false);
    int rc = flock_dxb(env, LCK_SHARED | LCK_DONTWAIT, DXB_WHOLE);
    if (rc != MDBX_SUCCESS)
      ERROR("%s, err %u", "without-lck", rc);
    return rc;
  }

  int rc = internal_seize_lck(env);
  jitter4testing(false);
  if (rc == MDBX_RESULT_TRUE && (env->flags & MDBX_RDONLY) == 0) {
    /* Check that another process don't operates in without-lck mode.
     * Doing such check by exclusive locking the body-part of db. Should be
     * noted:
     *  - we need an exclusive lock for do so;
     *  - we can't lock meta-pages, otherwise other process could get an error
     *    while opening db in valid (non-conflict) mode. */
    /* @anchor: lck-seize-win-dontwait-check */
    int err = flock_dxb(env, LCK_EXCLUSIVE | LCK_DONTWAIT, DXB_WHOLE);
    if (err != MDBX_SUCCESS) {
      ERROR("%s, err %u", "lock-against-without-lck", err);
      jitter4testing(false);
      lck_unlock(env);
      return err;
    }
    jitter4testing(false);
    err = funlock(env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd, DXB_WHOLE);
    if (err != MDBX_SUCCESS)
      panic_fmt(env, "dxb/%s-unlock error %u", "lock-against-without-lck", err);
  }

  return rc;
}

int lck_downgrade(MDBX_env *env) {
  /* Transite from exclusive-write state (E-E) to used (S-?) */
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);

  if (env->flags & MDBX_EXCLUSIVE)
    return MDBX_SUCCESS /* nope since files were must be opened non-shareable */
        ;
  /* 1) now at E-E (exclusive-write), transition to ?_E (middle) */
  int rc = funlock(env->lck_mmap.fd, LCK_LOWER);
  if (rc != MDBX_SUCCESS)
    panic_fmt(env, "lck/%s-unlock error %u", "E-E(exclusive-write) >> ?-E(middle)", rc);

  /* 2) now at ?-E (middle), transition to S-E (locked) */
  rc = flock_lck(env, LCK_SHARED, LCK_LOWER, TIMEOUT_LONG_MS);
  if (rc != MDBX_SUCCESS) {
    /* 3) something went wrong, give up */;
    ERROR("%s, err %u", "?-E(middle) >> S-E(locked)", rc);
    return rc;
  }

  /* 4) got S-E (locked), continue transition to S-? (used) */
  rc = funlock(env->lck_mmap.fd, LCK_UPPER);
  if (rc != MDBX_SUCCESS)
    panic_fmt(env, "lck/%s-unlock error %u", "S-E(locked) >> S-?(used)", rc);

  return MDBX_SUCCESS /* 5) now at S-? (used), done */;
}

int lck_upgrade(MDBX_env *env, bool dont_wait) {
  /* Transite from used state (S-?) to exclusive-write (E-E) */
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);

  if (env->flags & MDBX_EXCLUSIVE)
    return MDBX_SUCCESS /* nope since files were must be opened non-shareable */
        ;

  /* 1) now on S-? (used), try S-E (locked) */
  jitter4testing(false);
  int rc = flock_lck(env, dont_wait ? LCK_EXCLUSIVE | LCK_DONTWAIT : LCK_EXCLUSIVE, LCK_UPPER, 0);
  if (rc != MDBX_SUCCESS) {
    /* 2) something went wrong, give up;
     * map the contention to MDBX_BUSY so that callers can portably detect it */
    if (osal_is_sharing_violation_error(rc))
      rc = MDBX_BUSY;
    VERBOSE("%s, err %u", "S-?(used) >> S-E(locked)", rc);
    return rc;
  }

  /* 3) now on S-E (locked), transition to ?-E (middle) */
  rc = funlock(env->lck_mmap.fd, LCK_LOWER);
  if (rc != MDBX_SUCCESS)
    panic_fmt(env, "lck/%s-unlock error %u", "S-E(locked) >> ?-E(middle)", rc);

  /* 4) now on ?-E (middle), try E-E (exclusive-write) */
  jitter4testing(false);
  rc = flock_lck(env, dont_wait ? LCK_EXCLUSIVE | LCK_DONTWAIT : LCK_EXCLUSIVE, LCK_LOWER, 0);
  if (rc != MDBX_SUCCESS) {
    /* 5) something went wrong, give up;
     * map the contention to MDBX_BUSY so that callers can portably detect it */
    if (osal_is_sharing_violation_error(rc))
      rc = MDBX_BUSY;
    VERBOSE("%s, err %u", "?-E(middle) >> E-E(exclusive-write)", rc);
    return rc;
  }

  return MDBX_SUCCESS /* 6) now at E-E (exclusive-write), done */;
}

int lck_init(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag) {
  (void)inprocess_neighbor;
  (void)global_uniqueness_flag;
  if (imports.SetFileIoOverlappedRange && !(env->flags & MDBX_RDONLY)) {
    HANDLE token = INVALID_HANDLE_VALUE;
    TOKEN_PRIVILEGES privileges;
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token) ||
        !LookupPrivilegeValue(nullptr, SE_LOCK_MEMORY_NAME, &privileges.Privileges[0].Luid) ||
        !AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(privileges), nullptr, nullptr) ||
        GetLastError() != ERROR_SUCCESS)
      imports.SetFileIoOverlappedRange = nullptr;

    if (token != INVALID_HANDLE_VALUE)
      CloseHandle(token);
  }
  /* The liveness indication is taken at DB open, decoupled from the reader
   * registration. On Windows there is no byte: lck_livepid_set() is a
   * no-op and the liveness check is OpenProcess()-based on demand. */
  int rc = lck_livepid_set(env);
  if (likely(rc == MDBX_SUCCESS))
    env->registered_livepid = env->pid;
  return rc;
}

/* There are no classic per-process locks on Windows: the file locks are bound
 * to the file handle, so a descriptor close drops nothing of the sibling's
 * locks and there is nothing to restore. */
int lck_sibling_restore(MDBX_env *sibling) {
  (void)sibling;
  return MDBX_SUCCESS;
}

bool lck_classic_locks(void) { return false; }

/* No classic per-process locks on Windows, and no choice of the kind: the
 * locks belong to the handle, so a close drops nothing of the siblings'. */
bool lck_classic_chosen(void) { return false; }

/*> dist-cutoff-begin */
/* No fcntl op-codes and no choice of them on Windows: the tests' hooks
 * refuse (the testing API's mdbx_tst_lck_choice_delay(),
 * mdbx_tst_lck_op_hold_arm()/mdbx_tst_lck_op_hold_hit()/
 * mdbx_tst_lck_op_hold_release() and mdbx_tst_lck_fcntl_ops_downgrade()
 * forward here unchanged). Dev-only: the caller is tests/api.c, cut from
 * the amalgamated sources. */
int lck_tst_choice_delay(unsigned ms) {
  (void)ms;
  return MDBX_ENOSYS;
}
int lck_tst_lck_op_hold_arm(void) { return MDBX_ENOSYS; }
int lck_tst_lck_op_hold_hit(void) { return MDBX_ENOSYS; }
int lck_tst_lck_op_hold_release(void) { return MDBX_ENOSYS; }
int lck_tst_fcntl_ops_downgrade(void) { return MDBX_ENOSYS; }
/*< dist-cutoff-end */

int lck_destroy(MDBX_env *env, MDBX_env *inprocess_neighbor, const mdbx_pid_t current_pid) {
  (void)current_pid;
  /* LY: should unmap before releasing the locks to avoid race condition and
   * STATUS_USER_MAPPED_FILE/ERROR_USER_MAPPED_FILE. The USER_MAPPED_FILE error
   * is the truncation's one (SetEndOfFile over a mapped view), so the dxb is
   * unmapped here unconditionally and the lck before the truncation below,
   * while the lock rearrangement itself (the upgrade) works over a mapped
   * view - as the POSIX twin's exclusive takes in lck_destroy() do; the close
   * flush below needs the lck's counters alive (pgops через env->lck). */
  if (env->dxb_mmap.base)
    osal_munmap(&env->dxb_mmap);
  if (env->lck_mmap.lck) {
    const bool flush_needed =
        env->lck != nullptr && !(env->flags & MDBX_RDONLY) && !env->incore && env->lazy_fd != INVALID_HANDLE_VALUE;
    /* Эксклюзив берётся, пока lck ещё отображён (как в POSIX-близнеце), и
     * только когда он нужен — для close-flush'а или усечения (master брал
     * его только при synced); munmap выполняется после него, но до усечения
     * файла. */
    const bool got_exclusive = !inprocess_neighbor && env->lck_mmap.fd != INVALID_HANDLE_VALUE &&
                               (flush_needed || env->lck_mmap.lck->unsynced_pages.weak == 0) &&
                               lck_upgrade(env, true) == MDBX_SUCCESS;
    bool flushed_fully = false;
    /* Закрытие последним процессом: полный слив данных (flush_full) — после
     * нас ни одного коммита не будет, поэтому всё накопленное выталкивается
     * целиком, во всех режимах записи. Не для RDONLY (дескриптор открыт
     * только на чтение), не для in-core (файла нет вовсе) и не для
     * неоперационного окружения (env->lck == nullptr, ветка провала
     * открытого пути). Слив идёт до munmap'а lck, иначе счётчик pgops в
     * dxb_fsync() обращался бы к уже отвязанной области через env->lck;
     * вызов происходит под rthc_lock() (lck_destroy() вызывается из
     * rthc_remove()) и держит его на время полного слива — сознательно.
     * По правилу «ошибка flush_data/flush_full от носителя/I/O
     * приравнивается к ошибке записи» отказ логируется через ERROR — и
     * только: окружение закрывается, потребителя у него больше нет,
     * помечать ENV_FATAL_ERROR некому и незачем; состояние носителя то
     * же, что после сбоя, восстановление возможно при следующем
     * открытии. */
    if (got_exclusive && flush_needed) {
      const int full_rc = dxb_fsync(env, flush_full);
      flushed_fully = (full_rc == MDBX_SUCCESS);
      if (unlikely(!flushed_fully))
        ERROR("flush_full at the close of the last process failed, err %d", full_rc);
    }
    /* После успешного close-flush'а данные целиком на носителе, поэтому lck
     * усекается и при не-нулевом unsynced_pages (счётчик сам слива не
     * обнуляет, поэтому решает исход слива); чтение — до munmap'а. */
    const bool synced = flushed_fully || env->lck_mmap.lck->unsynced_pages.weak == 0;
    osal_munmap(&env->lck_mmap);
    if (got_exclusive && synced)
      /* this will fail if LCK is used/mmapped by other process(es) */
      osal_fsetsize(env->lck_mmap.fd, 0);
  }
  lck_unlock(env);
  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/
/* liveness checking of a process working with DB (by pid) */

int lck_livepid_set(MDBX_env *env) {
  (void)env;
  return MDBX_SUCCESS;
}

int lck_livepid_clear(MDBX_env *env) {
  (void)env;
  return MDBX_SUCCESS;
}

/* Checks whether the process working with DB is alive, by pid.
 *
 * Windows has no byte: the probe is the pid existence (OpenProcess() +
 * WaitForSingleObject()), so a live process with a re-used pid reads as
 * alive as well - the same coarseness as the POSIX byte, see
 * lck_livepid_check() in lck.h.
 *
 * Returns:
 *   MDBX_RESULT_TRUE, if the pid is running
 *   MDBX_RESULT_FALSE, if the process is dead (not working with DB)
 *   or otherwise the errcode. */
int lck_livepid_check(MDBX_env *env, uint32_t pid) {
  (void)env;
  HANDLE hProcess = OpenProcess(SYNCHRONIZE, FALSE, pid);
  int rc;
  if (likely(hProcess)) {
    rc = WaitForSingleObject(hProcess, 0);
    if (unlikely(rc == (int)WAIT_FAILED))
      rc = (int)GetLastError();
    CloseHandle(hProcess);
  } else {
    rc = (int)GetLastError();
  }

  switch (rc) {
  case ERROR_INVALID_PARAMETER:
    /* pid seems invalid */
    return MDBX_RESULT_FALSE;
  case WAIT_OBJECT_0:
    /* process just exited */
    return MDBX_RESULT_FALSE;
  case ERROR_ACCESS_DENIED:
    /* The ERROR_ACCESS_DENIED would be returned for CSRSS-processes, etc.
     * assume pid exists */
    return MDBX_RESULT_TRUE;
  case WAIT_TIMEOUT:
    /* pid running */
    return MDBX_RESULT_TRUE;
  default:
    /* failure */
    return rc;
  }
}

/*----------------------------------------------------------------------------*/
/* gating of datafile shrink attempts */

bool dxb_shrink_attempt_allowed(MDBX_env *env) {
  /* Rate-limit the attempts: shrinking through un-map is expensive (suspending
   * local threads, try-acquiring the exclusive remap-lock) and is doomed to be
   * deferred while readers exist, so don't retry more often than the
   * MDBX_opt_shrink_retry_period option prescribes. The timestamp is
   * per-process (a field of MDBX_env), so no lock-file format change and no
   * inter-process interference is involved. */
  const uint64_t now = osal_monotime();
  const uint64_t interval = env->options.shrink_retry_period;
  if (interval && env->shrink_last_attempt && now - env->shrink_last_attempt < interval) {
    MPROBE_WATCH(dxb_shrink_throttled, 1);
    return false;
  }
  env->shrink_last_attempt = now;

  /* Usage exclusivity: SetEndOfFile() fails while any OTHER process keeps the
   * datafile mapped, and such a process is present in the reader table while
   * its environment is in use. If at least one foreign live process is found,
   * the shrink cannot succeed right now — skip the attempt entirely instead of
   * walking the expensive dxb_resize() path just to defer.
   * Stale slots of dead processes are filtered out by lck_livepid_check(). */
  const lck_t *const lck = env->lck_mmap.lck;
  if (likely(lck)) {
    const size_t nreaders = rdt_count(env, lck);
    for (size_t i = 0; i < nreaders; ++i) {
      const mdbx_pid_t pid = atomic_load_pid(&lck->rdt[i].pid, mo_AcquireRelease);
      if (pid && pid != env->pid && lck_livepid_check(env, pid) == MDBX_RESULT_TRUE) {
        MPROBE_WATCH(dxb_shrink_foreign_process, 1);
        return false;
      }
    }
  }

  MPROBE_WATCH(dxb_shrink_attempt, 1);
  return true;
}

#endif /* Windows */
