/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

MDBX_INTERNAL int lck_setup(MDBX_env *env, mdbx_mode_t mode);
#if MDBX_LOCKING > MDBX_LOCKING_SYSV
MDBX_INTERNAL int lck_ipclock_stubinit(MDBX_env *env, osal_ipclock_t *ipc);
MDBX_INTERNAL int lck_ipclock_destroy(osal_ipclock_t *ipc);
#endif /* MDBX_LOCKING > MDBX_LOCKING_SYSV */

#if !IS_WINDOWS
#ifndef EOWNERDEAD
#define EOWNERDEAD MDBX_RESULT_TRUE
#endif /* EOWNERDEAD */

/* The interprocess-mutex (ipclock) interface of the POSIX locking flavors:
 * the flavor-specific arms of osal_ipclock_lock()/osal_ipclock_unlock()/
 * osal_ipclock_failed() live either in src/lck-posix.c (SYSV,
 * POSIX-1988/2001/2008) or in src/lck-futex.c (MDBX_LOCKING_FUTEX), while
 * the outcome funnels below - the probe sites, the fork-swallow and the
 * dead-owner recovery - are the same for every flavor. */
MDBX_INTERNAL int osal_ipclock_lock(MDBX_env *env, osal_ipclock_t *ipc, bool dont_wait);
MDBX_INTERNAL int osal_ipclock_unlock(MDBX_env *env, osal_ipclock_t *ipc);
MDBX_INTERNAL int osal_ipclock_failed(MDBX_env *env, osal_ipclock_t *ipc, int err);

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
/// \brief Whether the calling thread is the owner of the lock, or any thread of
///   this process, if `by_process` is set. This function and the next one are
///   all that depends on the insides of the C libraries
///   (src/osal/posix/osal-ipclock.c). A mutex of another kind than ours - the
///   stub of an environment without a lck-file, or a region made by a build with
///   other mutexes - is not judged: the answer is true.
MDBX_INTERNAL bool osal_ipclock_owned(const osal_ipclock_t *ipc, bool by_process);

/// \brief Goes on after the lock was not taken at the first attempt: waits for it
///   (unless dont_wait), checks who the owner is and whether it is alive, and
///   takes the lock from a dead one.
/// \param rc is the outcome of the attempt, by pthread_mutex_trylock().
/// \return MDBX_SUCCESS - the lock is taken; EOWNERDEAD - it is taken, and the
///   cleanup after its dead owner is up to the caller; MDBX_BUSY - somebody
///   holds it, for dont_wait only; EDEADLK - the calling thread holds it
///   already; otherwise an error of the C library or of the file locks.
MDBX_INTERNAL int osal_ipclock_check(MDBX_env *env, osal_ipclock_t *ipc, int rc, bool dont_wait);

/// \brief The byte of the lck-file which is locked by the one who takes a lock
///   from a dead owner. It is beyond the pids, i.e. the liveness bytes, and
///   within the file offsets of the 32-bit systems.
#define LCK_RESCUE_BYTE UINT32_C(0x40000000)

/// \brief Lets one rescuer at a time, among all the processes, take a lock from
///   its dead owner. Does not wait. A process that opens the DB meanwhile waits
///   until the end.
/// \return MDBX_SUCCESS if the caller may go on, under the rthc_lock(), and then
///   has to call lck_rescue_end(); MDBX_BUSY when another rescuer is at work,
///   otherwise an error code.
MDBX_INTERNAL int lck_rescue_begin(MDBX_env *env);

/// \brief Lets the next rescuer, and those who open the DB, go on.
/// \return Error code or zero on success. After an error they have to wait until
///   this environment is closed.
MDBX_INTERNAL int lck_rescue_end(MDBX_env *env);

/// \brief Looks for another process working with the DB by the byte of its pid,
///   which it holds in the lck-file (lck_livepid_set()) and in the data-file
///   (lck_seize()): any one with the pid not less than `from` and less than `to`.
/// \param fd is the descriptor of one of these files.
/// \return MDBX_RESULT_TRUE and the pid, MDBX_RESULT_FALSE when there is none,
///   otherwise an error code, a lock of the whole file is MDBX_BUSY.
MDBX_INTERNAL int lck_livepid_lookup(mdbx_filehandle_t fd, uint32_t from, uint32_t to, uint32_t *pid);
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

/// \brief The head of the dead-owner recovery, for the flavors whose lock a
///   dead owner leaves taken (the caller owns it at this point): logs the
///   event and flags the env as hosed when the dead thread was one of ours.
///   Called also for the lock which another process has recovered after a
///   thread of this one, see lck_txn_lock().
/// \return MDBX_PANIC for the hosed env, otherwise MDBX_SUCCESS.
MDBX_INTERNAL int lck_ipclock_ownerdead_hosed(MDBX_env *env, const osal_ipclock_t *ipc);

#if MDBX_LOCKING != MDBX_LOCKING_POSIX1988 && MDBX_LOCKING != MDBX_LOCKING_POSIX2008
/// \brief The dead-owner recovery of the flavors that reclaim a lock
///   after the dead owner (the SYSV owner-word, the FUTEX steal, the POSIX-2001
///   takeover): the head above, then the stale reader slots are reclaimed.
/// \return MDBX_RESULT_TRUE on success, otherwise an error code (including
///   MDBX_PANIC for the hosed case).
MDBX_INTERNAL int lck_ipclock_ownerdead_recover(MDBX_env *env, osal_ipclock_t *ipc);
#endif /* !POSIX1988 && !POSIX2008 */

#if MDBX_LOCKING == MDBX_LOCKING_FUTEX
/// \brief Runs in a forked child from rthc_afterfork(): the child drops the
///   process stamp inherited from the parent and takes one of its own at its
///   next environment creation or open, so that a word left by an ancestor
///   never reads as the child's own generation.
MDBX_INTERNAL void lck_futex_afterfork(void);
#else
#define lck_futex_afterfork() ((void)0)
#endif /* MDBX_LOCKING == MDBX_LOCKING_FUTEX */

/// \brief The call-time outcome funnel of a lock attempt: routes any failure
///   but MDBX_BUSY through osal_ipclock_failed() and fires the
///   `ipclock_lock_result` probe (0 = acquired, MDBX_RESULT_TRUE = acquired
///   with the dead-owner recovery, MDBX_BUSY = the try-lock found it busy or
///   the flavor gave up recoverably, otherwise the error code).
static inline int lck_ipclock_lock_finish(MDBX_env *env, osal_ipclock_t *ipc, int rc) {
  if (unlikely(rc != MDBX_SUCCESS && rc != MDBX_BUSY))
    rc = osal_ipclock_failed(env, ipc, rc);
  /* The call-time outcome of the lock attempt, for the ordering evidence:
   * 0 = acquired, MDBX_RESULT_TRUE = acquired with the dead-owner recovery,
   * MDBX_BUSY = the try-lock found it busy or the flavor gave up recoverably
   * (the FUTEX flavor after repeated failures of its probe or wait, a
   * blocking acquisition too), otherwise the error code. */
  MPROBE_WATCH(ipclock_lock_result, rc);
  return rc;
}

/// \brief The flavor-specific part of the environment's locking setup, the
///   per-flavor arm of \ref lck_init(): the POSIX arms (src/lck-posix.c)
///   initialize their semaphores/mutexes, the FUTEX arm (src/lck-futex.c)
///   heals the crash leftovers that name the opener's pid. The common
///   process-liveness byte is taken by \ref lck_init() afterwards, for every
///   flavor.
MDBX_INTERNAL int lck_init_flavor(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag);

/// \brief The caller-visible outcome funnel of an unlock: swallows the
///   failure of a forked child (the lock belongs to the parent), logs and
///   fires the `ipclock_unlock_result` and `ipclock_unlock_forkswallow`
///   probes.
static inline int lck_ipclock_unlock_finish(MDBX_env *env, const int err) {
  int rc = err;
  if (unlikely(rc != MDBX_SUCCESS)) {
    const mdbx_pid_t current_pid = osal_getpid();
    if (current_pid != env->pid) {
      rc = MDBX_SUCCESS /* a forked child: the lock belongs to the parent */;
      /* The swallowed failure of a forked child's unlock: the value is the
       * raw error code, most often the EPERM. */
      MPROBE_WATCH(ipclock_unlock_forkswallow, err);
    }
    if (current_pid == env->pid || LOG_ENABLED(MDBX_LOG_NOTICE))
      debug_log((current_pid == env->pid) ? MDBX_LOG_FATAL : MDBX_LOG_NOTICE, "ipc-unlock()", __LINE__,
                "failed: env %p, lck-%s %p, err %d\n", __Wpedantic_format_voidptr(env),
                (env->lck == env->lck_mmap.lck) ? "mmap" : "stub", __Wpedantic_format_voidptr(env->lck), err);
  }
  /* The caller-visible outcome, evaluated on every path and thus before any
   * failure-to-panic conversion at the call sites: 0 = unlocked, otherwise
   * the error code. */
  MPROBE_WATCH(ipclock_unlock_result, rc);
  return rc;
}
#endif /* !IS_WINDOWS */

/// \brief Initialization of synchronization primitives linked with MDBX_env
///   instance both in LCK-file and within the current process.
/// \param
///   global_uniqueness_flag = true - denotes that the exclusive ownership
///     was acquired by the seize, i.e. no holder contends the coordination
///     byte-0 lock of the lck-file. Thus the function MUST initialize
///     shared synchronization objects in memory-mapped LCK-file.
///   global_uniqueness_flag = false - denotes that this process does not
///     hold the coordination byte-0 lock exclusively - either the
///     exclusive try was refused by another holder (a live process
///     working with DB and LCK-file (including the case when DB has
///     already been opened in the current process), an opener in flight,
///     or a lock whose release the kernel has not yet completed - not
///     necessarily any live user, the stale-lock candidate of the issue
///     https://github.com/Mithril-mine/libmdbx-devel/issues/1255, whose
///     holder the issue leaves unidentified), or an in-process sibling
///     was detected and the acquired exclusive lock downgraded. Thus
///     the function MUST NOT initialize shared synchronization objects in
///     memory-mapped LCK-file that are already in use.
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

/// \brief Whether the platform carries the per-file page-cache release mechanism
///   (POSIX_FADV_DONTNEED) that \ref MDBX_opt_release_cache_on_close relies on;
///   the option answers MDBX_ENOSYS where it is missing, and the close behaves
///   as with the option disabled.
MDBX_INTERNAL bool lck_release_cache_supported(void);

/// \brief The act of \ref MDBX_opt_release_cache_on_close at the close: unmaps
///   the data file (the kernel never drops mapped pages) and advises the OS to
///   drop its clean cached pages over the whole file. Called for the durable
///   last-user close only, advisory: an error is logged at NOTICE and never
///   changes the close's return code (the issue
///   https://github.com/Mithril-mine/libmdbx-devel/issues/53).
MDBX_INTERNAL void lck_release_cache_on_close(MDBX_env *env);

/// \brief Takes the classic (non-OFD) fcntl-locks of an in-process sibling
///   environment back after a close of a descriptor of its lck-file: any such
///   close drops ALL the per-process locks of the process on that file, the
///   sibling's operational byte (offset 0) and process-liveness byte (offset
///   pid) included. Until the latter is back, a live process is known by the
///   byte of its pid in the data-file only, see lck_livepid_check().
///   The process-liveness byte is taken back first, by the non-blocking
///   F_SETLK; the operational byte follows. A failed restore flags the sibling
///   with ENV_FATAL_ERROR, for nothing then stays held for an environment that
///   can no longer run, and is logged here once for every caller; the code is
///   returned for the caller's own reporting.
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
///   unregistered (dummy) environment; an unset fileid means the lookup
///   cannot run and only the close is performed.
/// \note lck_destroy() does not use this helper: on the close path it runs
///   under the already-held rthc_lock() with the in-process neighbor already
///   found, and on the after-fork path (rthc_afterfork()) it runs in the
///   child's only thread, where no concurrent close can take the sibling.
/// \note On Windows there are no classic per-process locks: a descriptor
///   close drops nothing of the sibling's locks, so the restore is a no-op
///   there, as lck_sibling_restore() is.
MDBX_INTERNAL void lck_closefile_restoring_sibling(MDBX_env *key_holder, mdbx_filehandle_t fd);

/// \brief Whether this process holds the file locks the classic way: per
///   process, so that a close of ANY descriptor of a file drops all the locks
///   the process holds on it, and a lock taken through a fresh descriptor of
///   the process never conflicts with the process's own.
/// \note The kind of the locks is the process's one-shot choice, made at its
///   first use of the lock operations: a call before that makes the choice
///   itself, with the debug flags of that moment, so a MDBX_DBG_LEGACY_MULTIOPEN
///   set afterwards no longer applies to this process.
/// \return False under the per-descriptor (OFD) locks and on Windows, where
///   the locks belong to the descriptor or the handle.
MDBX_INTERNAL bool lck_classic_locks(void);

/// \brief Whether the classic (per-process) locks are in force in this
///   process, read WITHOUT making the one-shot choice: the plain read of the
///   chosen kind - false under the per-descriptor (OFD) locks and on Windows,
///   and false while the choice is not made yet in the builds with them; in
///   the build without the per-descriptor locks the classic kind is the only
///   one and the answer is true from the start. For the gates that only skip
///   work the kind keys (the dxb neighbor search of rthc_drown(), the
///   preopen's identity formation): before the choice no lck_op() of the
///   process has run, so the process holds no classic locks on any file -
///   the siblings' classic locks are the process's own - and there is
///   nothing for a close to drop or for the gated work to do; the sites that
///   need the choice made use lck_classic_locks() instead.
/// \return False when the classic kind is not in force (nothing to restore).
MDBX_INTERNAL bool lck_classic_chosen(void);

/*> dist-cutoff-begin */
/// \brief Arms the tests' one-shot delay of the fcntl op-codes choice
///   (src/lck-posix.c, the OFD builds alone): the next entrant into the
///   choice sleeps the given milliseconds between the word's zero-load and
///   the publishing CAS, making the choice's window wide enough for the
///   regression unit (first-open-choice-race-gh0891) to hit deterministically.
///   Consumed by the entrant that consults it; a zero disarms and doubles as
///   the availability probe. Dev-only: the only caller is the testing API's
///   mdbx_tst_lck_choice_delay() (tests/api.{h,c}), itself cut from the
///   amalgamated sources.
/// \param ms The delay of the next choice, in milliseconds, capped inside.
/// \return MDBX_SUCCESS where the choice exists (the delay armed), or
///   MDBX_ENOSYS on the legs without the choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_choice_delay(unsigned ms);

/// \brief Arms the tests' hold of the next lck_op() entry (src/lck-posix.c,
///   the OFD builds alone): the entrant that finds the arm consumes it,
///   reports itself by the hit word and spins until the release, holding the
///   window between the caller's capture of the op-code and lck_op()'s
///   decisions - the regression unit (first-open-choice-race-gh0891) lands
///   its forced downgrade inside it. Precondition: the hold is honored by an
///   entry whose lck_op() call happens-after this arming - the consult's
///   relaxed load may miss an arm raised concurrently with an entry already
///   in flight, so the test starts its victim only after arming (the unit
///   does). Dev-only: the only caller is the
///   testing API (tests/api.{h,c}), itself cut from the amalgamated sources.
/// \return MDBX_SUCCESS where the choice exists (the hold armed), or
///   MDBX_ENOSYS on the legs without the choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_lck_op_hold_arm(void);

/// \brief Reports the hold of lck_op() above: whether the entrant armed by
///   lck_tst_lck_op_hold_arm() has reached it already. Dev-only: the only
///   caller is the testing API (tests/api.{h,c}).
/// \return MDBX_RESULT_TRUE once the held entrant reported itself,
///   MDBX_RESULT_FALSE until then, or MDBX_ENOSYS on the legs without the
///   choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_lck_op_hold_hit(void);

/// \brief Releases the hold of lck_op() armed by lck_tst_lck_op_hold_arm():
///   the held entrant resumes its call. Dev-only: the only caller is the
///   testing API (tests/api.{h,c}).
/// \return MDBX_SUCCESS where the choice exists, or MDBX_ENOSYS on the legs
///   without the choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_lck_op_hold_release(void);

/// \brief Performs the tests' forced OFD-to-classic downgrade of the one-shot
///   word (src/lck-posix.c, the OFD builds alone): the same CAS as the real
///   downgrade of lck_op(), so the regression unit lands a real-shaped
///   kind-flip inside the held probe's window. Dev-only: the only caller is
///   the testing API (tests/api.{h,c}), itself cut from the amalgamated
///   sources.
/// \return MDBX_SUCCESS if the classic triple was published,
///   MDBX_NOTFOUND if the word was not the OFD triple and nothing was done
///   (the process runs the classic leg already, or the choice has not been
///   made yet - the word is still zero), or MDBX_ENOSYS on the legs without
///   the choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_fcntl_ops_downgrade(void);

/// \brief Reports whether the one-shot choice of the fcntl op-codes
///   (src/lck-posix.c, the OFD builds alone) is still unchosen - the word is
///   zero and the next entrant makes the choice with the debug flags of its
///   moment. Read-only: unlike lck_tst_fcntl_ops_downgrade() the word is
///   never written, so the ask does not disturb the state it reports - the
///   whole-binary premise probe of first-open-choice-race-gh0891 asks for the
///   state the forked children inherit. Dev-only: the only caller is the
///   testing API (tests/api.{h,c}), itself cut from the amalgamated sources.
/// \return MDBX_RESULT_TRUE while the word is unchosen, MDBX_RESULT_FALSE
///   once a triple is published (this process made the choice already), or
///   MDBX_ENOSYS on the legs without the choice (no OFD locks, Windows).
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_tst_fcntl_ops_unchosen(void);

/// \brief Plants a dead holder's liveness word into the FUTEX flavor's
///   write-txn lock: the given pid with the stamp zero, which no live process
///   carries - the leftover a crashed holder leaves behind - with the waiters
///   flag optional. Serves the testing API's mdbx_tst_lck_poke_wrt_owner()
///   (tests/api.{h,c}). The word exists on the FUTEX flavor alone: the FUTEX
///   arm (src/lck-futex.c) plants it, every other flavor answers MDBX_ENOSYS
///   from its stub (src/lck-posix.c, src/lck-windows.c).
/// \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL without an
///   environment or its lock region there, otherwise MDBX_ENOSYS.
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_poke_wrt_owner(MDBX_env *env, uint32_t pid, bool waiters);

/// \brief Plants a holder's liveness word into the FUTEX flavor's reader-table
///   lock, the 64-bit word a read-only transaction takes as well: the same
///   leftover-shaped word the write-txn lock gets. Serves the testing API's
///   mdbx_tst_lck_poke_rdt_owner() (tests/api.{h,c}). The word exists on the
///   FUTEX flavor alone: the FUTEX arm (src/lck-futex.c) plants it, every
///   other flavor answers MDBX_ENOSYS from its stub (src/lck-posix.c,
///   src/lck-windows.c).
/// \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL without an
///   environment or its lock region there, otherwise MDBX_ENOSYS.
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_poke_rdt_owner(MDBX_env *env, uint32_t pid);

/// \brief Runs the FUTEX flavor's heal of the crash leftovers that name this
///   process' pid (lck_futex_heal_leftovers()) with the racing-waiter
///   liveness probe of its own - the entry point lets the testing API play a
///   waiter between the heal's read of the lock words and their release.
///   Serves the testing
///   API's mdbx_tst_lck_heal_raced_by_waiter() (tests/api.{h,c}). The words
///   exist on the FUTEX flavor alone: the FUTEX arm (src/lck-futex.c) runs
///   the heal, every other flavor answers MDBX_ENOSYS from its stub
///   (src/lck-posix.c, src/lck-windows.c).
/// \return MDBX_SUCCESS on the FUTEX flavor, MDBX_EINVAL without an
///   environment or its lock region there, otherwise MDBX_ENOSYS.
MDBX_MAYBE_UNUSED MDBX_INTERNAL int lck_heal_raced_by_waiter(MDBX_env *env);
/*< dist-cutoff-end */

/// \brief Whether an environment of this process is open on the lck-file whose
///   identity the key_holder carries: the lookup of rthc_sibling_find() under
///   the rthc_lock(), which the function takes and releases itself. The answer
///   is a snapshot, not a barrier: the sibling may be closed right after it,
///   and a sibling may register right after it too - its open publishes the
///   lck descriptor before the seize, so a deletion between the publication
///   and the seize finds it and refuses, while a sibling registered before
///   its descriptor is published is not seen and the deletion goes on. An
///   unset identity of the key_holder means the lookup cannot run.
/// \return True when such an environment is registered.
MDBX_INTERNAL bool lck_inprocess_sibling(const MDBX_env *key_holder);

/// \brief Connects to shared interprocess locking objects and tries to acquire
///   the maximum lock level (shared if exclusive is not available)
///   Depending on implementation or/and platform (Windows) this function may
///   acquire the non-OS super-level lock (e.g. for shared synchronization
///   objects initialization), which will be downgraded to OS-exclusive or
///   shared via explicit calling of lck_downgrade().
/// \return
///   MDBX_RESULT_TRUE (-1) - if an exclusive ownership was acquired and
///     thus, in the with-lck mode, no holder contends the coordination
///     byte-0 lock of the lck-file at the seize instant - the current
///     process proceeds as the first and only after the last use of DB,
///     as far as the locks show.
///   MDBX_RESULT_FALSE (0) - if a shared lock was acquired and thus, in
///     the with-lck mode, the exclusive try met another holder of the
///     coordination byte-0 lock of the lck-file - a live process using
///     the DB, an opener in flight, or a lock whose release the kernel
///     has not yet completed, i.e. not necessarily any live user (the
///     stale-lock candidate of the issue
///     https://github.com/Mithril-mine/libmdbx-devel/issues/1255, whose
///     holder the issue leaves unidentified).
///   In the without-lck mode (no lck-file) no coordination byte-0 lock of
///     the lck-file is at play: the POSIX leg returns MDBX_RESULT_TRUE
///     with a whole-file lock of the data file (exclusive for a read-write
///     open, shared for a read-only one), the Windows leg returns
///     MDBX_SUCCESS (the FALSE value) with a shared lock of the data file.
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

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
/// \brief Verifies that the write lock is still held by the calling thread, or by
///   the thread of this process whose transaction it serves
///   (MDBX_NOSTICKYTHREADS): before the dirty pages are written to the data file,
///   unless they are changed right in the map (MDBX_WRITEMAP), and before a
///   meta-page is updated. This flavor takes the lock away from a dead owner; a
///   live one must never be taken for dead, but if it is, it has to stop here
///   instead of spoiling the database of its successor.
/// \return MDBX_SUCCESS, or MDBX_PANIC when the lock is lost, the environment
///   is unusable then.
MDBX_INTERNAL int lck_txn_verify(MDBX_env *env);
#else
#define lck_txn_verify(env) MDBX_SUCCESS
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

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

/// \brief Sets alive-flag of the process working with DB (indicative lock)
///   for PID of the current process. The function does no more than needed
///   for the correct working of lck_livepid_check() in other processes.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_livepid_set(MDBX_env *env);

/// \brief Resets alive-flag of the process working with DB (indicative lock)
///   for PID of the current process. The function does no more than needed
///   for the correct working of lck_livepid_check() in other processes.
/// \return Error code or zero on success
MDBX_INTERNAL int lck_livepid_clear(MDBX_env *env);

/// \brief Checks the status of the process with the given pid with help of
///   alive-flag of working with DB (indicative lock) or using another way.
/// \return
///   MDBX_RESULT_TRUE (-1) - if the process with the given PID should be
///     treated as alive and working with DB: the byte of its pid is locked in
///     the lck-file, or it is locked in the data-file and the pid is running
///     (POSIX), or just the pid is running (Windows, where there is no byte).
///   MDBX_RESULT_FALSE (0) - if the process with the given PID is absent
///     or not working with DB (the indication is not present).
///   Otherwise (not 0 and not -1) - error code.
/// \note The indication means "this pid has the DB open", which is coarser
///   than the old "has a registered reader slot": a slot left by a dead
///   process whose pid was re-used by a live opener is reported live and
///   will not be reclaimed until that opener closes. This is safe (a live
///   slot is never reclaimed) but delays the GC. The same is while a read-only
///   environment without a lck-file, which locks the whole data-file, is opened
///   somewhere and the pid is of a zombie or was re-used by any process.
/// \note A "free" answer for the caller's own pid carries no evidence: a
///   process's own lock never conflicts with its own request - the classic
///   per-process lock with its own process, and on darwin the per-descriptor
///   lock with its own descriptor (measured) - so a probe through the
///   environment's own descriptor answers "free" whatever the process holds,
///   and no caller may take it for the absence of the byte. A "held" answer
///   does carry evidence - another descriptor holds the byte - and the FUTEX
///   flavor's heal at the open (src/lck-futex.c) relies on that half alone.
MDBX_INTERNAL int lck_livepid_check(MDBX_env *env, uint32_t pid);

/// \brief Decides whether an attempt to shrink the database file should be made right now.
///   On Windows the shrinking requires un-mapping the file, which is doomed while another process keeps the file
///   mapped, so such an attempt is skipped entirely; repeated attempts are also rate-limited by the
///   \ref MDBX_opt_shrink_retry_period option to avoid the expensive path on every commit.
/// \return `true` to make the attempt, `false` to silently defer it to a later commit.
/// \note On non-Windows platforms shrinking is never deferred this way, so the function always returns `true`.
MDBX_INTERNAL bool dxb_shrink_attempt_allowed(MDBX_env *env);

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
#define MDBX_LOCKING_SYSV_NSEM 2 /* txn и rdt */
#define MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE (MDBX_LOCKING_SYSV_NSEM + MDBX_SYSVFTOK_SIGN_CHUNKS)
typedef struct mdbx_ftok mdbx_ftok_t;
MDBX_INTERNAL int lck_ftok(int fd, const char *pathname, mdbx_ftok_t *ft);
#endif /* MDBX_LOCKING_SYSV */
