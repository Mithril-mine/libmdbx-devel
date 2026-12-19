/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

MDBX_INTERNAL int lck_setup(MDBX_env *env, mdbx_mode_t mode);
#if MDBX_LOCKING > MDBX_LOCKING_SYSV
MDBX_INTERNAL int lck_ipclock_stubinit(osal_ipclock_t *ipc);
MDBX_INTERNAL int lck_ipclock_destroy(osal_ipclock_t *ipc);
#endif /* MDBX_LOCKING > MDBX_LOCKING_SYSV */

/// \brief Initialization of synchronization primitives linked with MDBX_env
///   instance both in LCK-file and within the current process.
/// \param
///   global_uniqueness_flag = true - denotes that there are no other processes
///     working with DB and LCK-file. Thus the function MUST initialize
///     shared synchronization objects in memory-mapped LCK-file.
///   global_uniqueness_flag = false - denotes that at least one process is
///     already working with DB and LCK-file, including the case when DB
///     has already been opened in the current process. Thus the function
///     MUST NOT initialize shared synchronization objects in memory-mapped
///     LCK-file that are already in use.
/// \return Error code or zero on success.
MDBX_INTERNAL int lck_init(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag);

/// \brief Disconnects from shared interprocess objects and destructs
///   synchronization objects linked with MDBX_env instance
///   within the current process.
/// \param
///   inprocess_neighbor = nullptr - if the current process does not have other
///     instances of MDBX_env linked with the DB being closed.
///     Thus the function MUST check for other processes working with DB or
///     LCK-file, and keep or destroy shared synchronization objects in
///     memory-mapped LCK-file depending on the result.
///   inprocess_neighbor = not-nullptr - pointer to another instance of MDBX_env
///     (anyone of there is several) working with DB or LCK-file within the
///     current process. Thus the function MUST NOT try to acquire exclusive
///     lock and/or try to destruct shared synchronization objects linked with
///     DB or LCK-file. Moreover, the implementation MUST ensure correct work
///     of other instances of MDBX_env within the current process, e.g.
///     restore POSIX-fcntl locks after the closing of file descriptors.
/// \return Error code (MDBX_PANIC) or zero on success.
MDBX_INTERNAL int lck_destroy(MDBX_env *env, MDBX_env *inprocess_neighbor, const mdbx_pid_t current_pid);

/// \brief Takes the classic (non-OFD) fcntl-locks of an in-process sibling
///   environment back after a close of a descriptor of its lck-file: any such
///   close drops ALL the per-process locks of the process on that file, the
///   sibling's operational byte (offset 0) and reader-pid byte (offset pid)
///   included. The reader-pid (liveness) byte is taken back first, by the
///   non-blocking op_setlk; the operational byte follows. A failed restore
///   flags the sibling with ENV_FATAL_ERROR, for nothing then stays held for
///   an environment that can no longer run, and is logged here once for every
///   caller; the code is returned for the caller's own reporting.
/// \param sibling is the in-process sibling environment found by
///   rthc_sibling_find() under the held rthc_lock(), which also pins it
///   against a concurrent close for the duration of the restore.
/// \note Under the per-descriptor (OFD) locks a close drops nothing of the
///   sibling's locks, so the function returns MDBX_SUCCESS restoring nothing.
/// \note On Windows there are no classic per-process locks: a descriptor close
///   drops nothing of the sibling's locks, so the function is a no-op there.
/// \return Error code or zero (MDBX_SUCCESS) on success.
MDBX_INTERNAL int lck_sibling_restore(MDBX_env *sibling);

/// \brief Closes the given descriptor of a lck-file and takes the classic
///   locks of an in-process sibling back (lck_sibling_restore()): any such
///   close drops ALL the per-process locks of the process on that file, the
///   sibling's bytes included, and from that moment the live sibling reads as
///   dead for every other process - its reader slots are reclaimable by the
///   stale-reader cleanup, its lock words are taken over after two liveness
///   probes. The sibling is looked up by the key_holder's lck-fileid under
///   the rthc_lock(), which the helper takes and releases itself, and stays
///   pinned by it for the restore's duration, as rthc_drown() pins its
///   neighbor for lck_destroy(). The close stands between the lookup and the
///   restore, for the restore repairs exactly the drop the close makes.
///   A failed close is logged and the restore follows all the same; a failed
///   restore is logged and flags the sibling with ENV_FATAL_ERROR. The helper
///   answers nothing, on purpose: the result of the caller's own operation (an
///   open failing for its own reason, a removal done or refused) is not the
///   restore's to change.
/// \param key_holder is the environment whose lck-fileid identifies the
///   sibling: it is never matched by the lookup itself, so it may be an
///   unregistered (dummy) environment; an unset fileid means there is nobody
///   to look up and only the close is performed.
/// \note lck_destroy() does not use this helper: on the close path it runs
///   under the already-held rthc_lock() with the in-process neighbor already
///   found, and on the after-fork path (rthc_afterfork()) it runs in the
///   child's only thread, where no concurrent close can take the sibling.
/// \note On Windows there are no classic per-process locks: a descriptor
///   close drops nothing of the sibling's locks, so the restore is a no-op
///   there, as lck_sibling_restore() is.
MDBX_INTERNAL void lck_closefile_restoring_sibling(MDBX_env *key_holder, mdbx_filehandle_t fd);

/// \brief Connects to shared interprocess locking objects and tries to acquire
///   the maximum lock level (shared if exclusive is not available)
///   Depending on implementation or/and platform (Windows) this function may
///   acquire the non-OS super-level lock (e.g. for shared synchronization
///   objects initialization), which will be downgraded to OS-exclusive or
///   shared via explicit calling of lck_downgrade().
/// \return
///   MDBX_RESULT_TRUE (-1) - if an exclusive lock was acquired and thus
///     the current process is the first and only after the last use of DB.
///   MDBX_RESULT_FALSE (0) - if a shared lock was acquired and thus
///     DB has already been opened and now is used by other processes.
///   Otherwise (not 0 and not -1) - error code.
MDBX_INTERNAL int lck_seize(MDBX_env *env);

/// \brief Downgrades the level of initially acquired lock to
///   operational level specified by argument. The reason for such downgrade:
///    - unblocking of other processes that are waiting for access, i.e.
///      if (env->flags & MDBX_EXCLUSIVE) != 0, then other processes
///      should be made aware that access is unavailable rather than
///      wait for it.
///    - freeing locks that interfere file operation (especially for Windows)
///   (env->flags & MDBX_EXCLUSIVE) == 0 - downgrade to shared lock.
///   (env->flags & MDBX_EXCLUSIVE) != 0 - downgrade to exclusive
///   operational lock.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_downgrade(MDBX_env *env);

MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_upgrade(MDBX_env *env, bool dont_wait);

/// \brief Locks LCK-file or/and table of readers for (de)registering.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_rdt_lock(MDBX_env *env);

/// \brief Unlocks LCK-file or/and table of readers after (de)registering.
MDBX_INTERNAL void lck_rdt_unlock(MDBX_env *env);

/// \brief Acquires write-transaction lock.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_txn_lock(MDBX_env *env, bool dont_wait);

/// \brief Releases write-transaction lock..
MDBX_INTERNAL void lck_txn_unlock(MDBX_env *env);

/// \brief Whether an `MDBX_EXCLUSIVE` environment keeps the normal (fast)
///   durable i/o path on Windows, enforcing exclusivity by constant byte-range
///   locks over the data file instead of an unshareable data file handle.
///
/// Always false on non-Windows platforms (POSIX exclusive never switched the
/// i/o path) and under Wine, where `LockFileEx()` emulation is incomplete, so
/// the historical ShareMode==0 behavior is preserved. Also false for read-only
/// exclusive opens (no writable handle to hold the locks with) and for the
/// recovery mode (`stuck_meta >= 0`), where mdbx_env_turn_for_recovery()
/// re-reads the meta pages through lazy_fd after the open, which would clash
/// with a constant meta lock held via fd4meta; recovery exclusivity is already
/// guaranteed by the unshareable lock file.
/// \see https://github.com/Mithril-mine/libmdbx-devel/issues/179
static inline bool env_exclusive_fastpath(const MDBX_env *env) {
  return IS_WINDOWS && MDBX_ENABLE_EXCLUSIVE_FASTPATH && env->stuck_meta < 0 &&
         (env->flags & (MDBX_EXCLUSIVE | MDBX_RDONLY)) == MDBX_EXCLUSIVE && !mdbx_running_under_Wine();
}

/// \brief Acquires the constant byte-range locks that enforce exclusivity of
///   an `MDBX_EXCLUSIVE` environment when env_exclusive_fastpath() is true.
///   The meta region is locked through `fd4meta` and the body region through
///   the handle that writes it, because Windows byte-range locks are
///   per-handle and a region may only be written through its lock owner.
///
/// Windows-only, therefore a no-op on other platforms where `MDBX_EXCLUSIVE`
/// never switched the i/o path and the fcntl locks taken by lck_seize()
/// already provide the exclusivity.
/// \return Error code or zero on success.
#if IS_WINDOWS
MDBX_INTERNAL int windows_seize_exclusive(MDBX_env *env);
#else
#define windows_seize_exclusive(env) MDBX_SUCCESS
MDBX_INTERNAL int lck_op(const mdbx_filehandle_t fd, int cmd, const int lck, const off_t offset, off_t len);
#endif /* Windows */

/// \brief Sets alive-flag of reader presence (indicative lock) for PID of
///   the current process. The function does no more than needed for
///   the correct working of lck_rpid_check() in other processes.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_rpid_set(MDBX_env *env);

/// \brief Resets alive-flag of reader presence (indicative lock)
///   for PID of the current process. The function does no more than needed
///   for the correct working of lck_rpid_check() in other processes.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_rpid_clear(MDBX_env *env);

/// \brief Checks for reading process status with the given pid with help of
///   alive-flag of presence (indicative lock) or using another way.
/// \return
///   MDBX_RESULT_TRUE (-1) - if the reader process with the given PID is alive
///     and working with DB (indicative lock is present).
///   MDBX_RESULT_FALSE (0) - if the reader process with the given PID is absent
///     or not working with DB (indicative lock is not present).
///   Otherwise (not 0 and not -1) - error code.
MDBX_INTERNAL int lck_rpid_check(MDBX_env *env, uint32_t pid);

/// \brief Decides whether an attempt to shrink the database file should be made right now (issue #170).
///   On Windows the shrinking requires un-mapping the file, which is doomed while another process keeps the file
///   mapped, so such an attempt is skipped entirely; repeated attempts are also rate-limited by the
///   \ref MDBX_opt_shrink_retry_period option to avoid the expensive path on every commit.
/// \return `true` to make the attempt, `false` to silently defer it to a later commit.
/// \note On non-Windows platforms shrinking is never deferred this way, so the function always returns `true`.
MDBX_INTERNAL bool dxb_shrink_attempt_allowed(MDBX_env *env);
