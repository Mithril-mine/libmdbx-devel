/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#if !(defined(_WIN32) || defined(_WIN64) || defined(_WINDOWS))

/*----------------------------------------------------------------------------*
 * The MDBX_LOCKING_FUTEX flavor: a hand-made robust interprocess mutex on
 * the OS-agnostic wait-on-address mechanics.
 *
 * Description of the implementation:
 *
 * The mutex is a 32-bit word in the shared lck-file mapping (the `owner`
 * field of osal_ipclock_t, see layout-lck.h): 0 means unlocked, otherwise
 * it carries the holder's pid. The wait/wake syscalls are bound by the osal
 * (src/osal/posix/osal-futex.c), currently the macOS 14.4+ public
 * os_sync_wait_on_address() in the SHARED mode, which matches the waiters
 * by the shared memory rather than by the process. The same mechanics is
 * portable to the other futex-like kernels (OpenBSD futex(2), Haiku, ...)
 * by adding an osal binding, with no change here. (The Windows
 * WaitOnAddress() would be a binding of its own OSAL file, for this flavor
 * and this file are POSIX-only.)
 *
 * The robust behavior (there is no PTHREAD_MUTEX_ROBUST on Darwin) rests on
 * the process-liveness byte of the lck-file, not on any process-status
 * syscall:
 *  - A process with an opened environment keeps the one-byte F_WRLCK of
 *    the lck-file at its own pid's offset - the process-liveness byte
 *    (lck_livepid_set), taken at the environment's open (lck_init) for
 *    every opener of every flavor, released at the env close
 *    (rthc_drown), and dropped by the kernel at the process's death
 *    before (and regardless of) the reaping, i.e. earlier than any
 *    wait-based scheme could observe it. The flavor adds no byte of its
 *    own: the same signal serves the stale-reader reclamation
 *    (mvcc_cleanup_dead), the sibling-close restore in lck_destroy, and
 *    the dead-owner detection here, so the invariant "the word names X,
 *    and X's byte is held" holds from the moment X opened the environment
 *    until X's close or death. A byte without the word behind it is
 *    invisible to the probes, for they only run when some word names the
 *    byte's owner.
 *  - The liveness probe is one F_GETLK at the owner's byte
 *    (lck_livepid_check - the classic file locks are visible across the
 *    users, unlike the process-status syscalls): a conflict means the
 *    owner is alive and holding right now; no conflict confirms the
 *    death. The byte's meaning is "this pid has the DB open" (INV-S9-3):
 *    a live process with a re-used pid reads alive, so a dead owner's
 *    word is not stolen until every same-numbered opener has closed - the
 *    price is a bounded stall of the contenders (the lock waits), not a
 *    wrong reclamation (the false liveness is safe, the false death is
 *    not). Any error of the probe is "unknown" and is treated
 *    conservatively as alive - an error is never a confirmation of death
 *    - but it is neither silent nor endless: the consecutive failures are
 *    logged and give up with the recoverable MDBX_BUSY.
 *  - A confirmed-dead owner's word is stolen by CAS: the acquisition then
 *    reports EOWNERDEAD and runs the same dead-owner recovery as the SYSV
 *    and POSIX-2008 flavors do (lck_ipclock_ownerdead_recover, i.e. the
 *    stale reader slots are reclaimed and the env is flagged as hosed when
 *    the dead thread was ours). The try-lock path (MDBX_TXN_TRY and the
 *    rest of the dont_wait callers) probes and steals too, so a crashed
 *    writer does not strand the try-locked acquisitions.
 *  - A word owned by our own pid is always treated as alive (a sibling
 *    thread holds it): it is neither probed nor stolen within the live
 *    process. Note the engine never re-acquires these mutexes recursively
 *    (the ERRORCHECK-grade discipline, all the internal repeated
 *    acquisitions are gated by env_owned_wrtxn()), so there is no
 *    recursion count in the word. The death of a single thread within a
 *    live process is not detected (the word knows pids only) - the same
 *    limitation the previous macOS default (SYSV) had.
 *
 * The probing is scheduled by the time the word has been holding its
 * current value, independently of how the particular waits end (a signal
 * interrupts a wait with EINTR, which re-enters without resetting the
 * schedule), and the schedule doubles its interval while the owner stays
 * unchanged, from 10 ms up to 640 ms - so a long-held lock costs a waiter
 * a couple of syscalls per half-second, while the freshly-changed word is
 * probed promptly.
 *
 * The waiter count next to the owner word is a pure optimization: it saves
 * the wake syscall on an uncontended release. It never affects correctness,
 * since the kernel re-checks the word's value when a waiter enters its
 * wait: a waiter that has been counted after the release's check sees the
 * changed value and does not sleep. A waiter that dies while counted leaks
 * its count forever - one unused wake syscall per release of that word,
 * harmless.
 *
 * Cost on the hot path (§8.4): the flavor adds one fcntl() per environment
 * open (the byte); the uncontended acquisition/release is a pure
 * CAS/store, without any syscall (the SYSV flavor pays two semop() for the
 * same pair); the contended acquisition is one wait-syscall per interval
 * plus one probe-syscall per schedule expiry; a failed try-lock adds the
 * probe and, when the owner is alive, nothing more.
 *
 * The outcome funnels (the MPROBE sites, the fork-swallow, the recovery)
 * are shared with the other POSIX flavors in src/lck.c, so their observable
 * behavior cannot drift between the flavors.
 */

#include "internals.h"

#if MDBX_LOCKING == MDBX_LOCKING_FUTEX

#if !MDBX_64BIT_CAS
#error "The FUTEX locking flavor requires the 64-bit CAS of the target"
#endif /* !MDBX_64BIT_CAS */

/* Darwin has no EOWNERDEAD: the same mapping to a pseudo-error as the other
 * flavors use (src/lck-posix.c), so the recovery funnel is portable. */
#ifndef EOWNERDEAD
#define EOWNERDEAD MDBX_RESULT_TRUE
#endif /* EOWNERDEAD */

/* The base of the wait timeouts, in nanoseconds: a waiter sleeps until the
 * release-wake, the next probe deadline or this timeout, whichever comes
 * first, and the schedule of the liveness probes runs by its own clock
 * (see below). */
#define LCK_FUTEX_WAIT_BASE_NS UINT64_C(10000000) /* 10 ms */

/* The liveness-probe schedule, in 16.16-seconds for osal_16dot16_to_monotime():
 * the base interval and its doubling factor per a probe of an unchanged
 * owner. The freshly-changed word is probed promptly, while a long-held one
 * costs a waiter a couple of syscalls per the capped interval. */
#define LCK_FUTEX_PROBE_BASE_16DOT16 UINT32_C(655) /* ~10 ms */
#define LCK_FUTEX_PROBE_BACKOFF_MAX_LN2 6          /* 10 ms * 2^6 = 640 ms */

/* The limits of the consecutive probe/wait failures: an error is never
 * taken for the owner's death (INV-S9-3), but it is neither silent nor
 * endless - the waiter gives up with a recoverable error instead of
 * spinning forever beside a broken lock infrastructure. */
#define LCK_FUTEX_PROBE_ERRORS_MAX 3u
#define LCK_FUTEX_WAIT_ERRORS_MAX 3u

int osal_ipclock_lock(MDBX_env *env, osal_ipclock_t *ipc, const bool dont_wait) {
  /* Our own generation: {stamp32 << 32 | pid32}. */
  const uint64_t my = ((uint64_t)env->iplock_stamp << 32) | (uint32_t)env->pid;
  const bool with_file = env->lck_mmap.fd != INVALID_HANDLE_VALUE;
  uint64_t probe_owner = 0;
  uint64_t probe_at = 0;
  unsigned probe_backoff = 0;
  unsigned probe_errors = 0, wait_errors = 0, probe_free_streak = 0;
  int rc;
  for (;;) {
    const uint64_t owner = atomic_load64(&ipc->owner, mo_Relaxed);
    if (likely(owner == 0)) {
      /* The byte is held from the env's open (lck_init) until the process's
       * death, so the invariant "the word names a generation whose process'
       * byte is held" is already established - the acquisition itself is a
       * pure CAS (see the header comment). */
      if (likely(atomic_cas64(&ipc->owner, 0, my))) {
        rc = MDBX_SUCCESS;
        break;
      }
      continue /* the word has been changed concurrently: reload */;
    }
    /* A word naming our pid with another generation's stamp is provably a
     * leftover of a dead predecessor whose pid the kernel has re-used: the
     * stamp cannot repeat while the process is alive, so a sibling holder
     * always carries the current stamp (INV-S9-3's "false alive is safe"
     * does not hold for this flavor - the word has no kernel-side release,
     * so a leftover would hang the acquisitions forever). Reclaim it
     * through the same recovery the steals use, then retry the acquisition
     * from the cleared word. */
    const bool stale_same_pid = ((uint32_t)owner == (uint32_t)env->pid) && (uint32_t)(owner >> 32) != env->iplock_stamp;
    if (unlikely(dont_wait && !stale_same_pid)) {
      /* The try-lock path probes too: a crashed writer must not strand the
       * MDBX_TXN_TRY acquisitions with an endless MDBX_BUSY. */
      if (!with_file || owner == my) {
        /* Our own generation is never probed: its holder is a sibling
         * thread of ours. */
        rc = MDBX_BUSY;
        break;
      }
      /* The try-lock steals on ONE free observation: it cannot sit through
       * the confirmation interval (MDBX_TXN_TRY must answer promptly), and
       * the single observation is the honest answer for a call that cannot
       * wait - the blocking path, in contrast, requires TWO free probes
       * an interval apart, for the close/re-hold window of a sibling env
       * under MDBX_DBG_LEGACY_MULTIOPEN must not be read as a death. */
      const int probe = lck_livepid_check(env, (uint32_t)owner);
      if (probe != MDBX_RESULT_FALSE) {
        if (probe != MDBX_RESULT_TRUE)
          /* An error is "unknown" (INV-S9-3): never a death, and not
           * silent - the same rule the blocking path follows. */
          ERROR("ipclock try-lock probe of %u failed (%d)", (uint32_t)owner, probe);
        rc = MDBX_BUSY;
        break;
      }
      /* The owner's death is confirmed by the free byte: steal. */
      if (likely(atomic_cas64(&ipc->owner, owner, my))) {
        osal_futex_wake_all(&ipc->owner) /* the other waiters re-CAS */;
        rc = EOWNERDEAD /* acquired, but the previous owner died holding it */;
        break;
      }
      rc = MDBX_BUSY;
      break;
    }
    if (unlikely(stale_same_pid)) {
      /* The stamp is the proof of the previous owner's death (it cannot
       * repeat while the process lives): reclaim the word the same way
       * the steals do - CAS it to ours, wake the waiters, answer
       * EOWNERDEAD - and let lck_ipclock_lock_finish() run the recovery
       * for the word we own. The recovery alone never writes the word,
       * so a recover-then-retry here would just spin on it. */
      if (likely(atomic_cas64(&ipc->owner, owner, my))) {
        osal_futex_wake_all(&ipc->owner) /* the other waiters re-CAS */;
        rc = EOWNERDEAD /* acquired, and the stale word's recovery runs */;
        break;
      }
      continue /* somebody else has changed the word: reload */;
    }
    /* The probes are scheduled by the time the word has been holding its
     * current value: any wait outcome (a wake, an EINTR, a spurious return)
     * re-enters without resetting the schedule. The schedule doubles while
     * the owner stays unchanged. Our own generation is never probed: its
     * holder is a sibling thread of ours, and an F_GETLK at our own
     * liveness byte reports our own pid (XNU's lf_getblock() does not skip
     * the caller's locks), which would trip the ASSERT in lck_op(). A death
     * is confirmed by TWO consecutive free-byte probes separated by an
     * interval - a microsecond-wide close/re-hold window (any close of any
     * descriptor of the lck-file drops the process's locks) must not be
     * read as a death. */
    if (owner != probe_owner) {
      probe_owner = owner;
      probe_backoff = 0;
      probe_errors = 0;
      probe_free_streak = 0;
      probe_at = osal_monotime() + osal_16dot16_to_monotime(LCK_FUTEX_PROBE_BASE_16DOT16);
    } else if (osal_monotime() >= probe_at) {
      /* DIAGNOSTIC ONLY (never merge): pretend the probe found the byte
       * free on the first expiry - the round-1 defect of reading a live
       * holder as dead. The fork-resurrect-lock regression must go red:
       * the parent acquires inside the child's hold. */
      if (with_file && owner != my && likely(atomic_cas64(&ipc->owner, owner, my))) {
        osal_futex_wake_all(&ipc->owner);
        rc = EOWNERDEAD;
        break;
      }
      const int probe = (with_file && owner != my) ? lck_livepid_check(env, (uint32_t)owner)
                                                   : MDBX_RESULT_TRUE /* alive: our own generation */;
      if (probe == MDBX_RESULT_FALSE) {
        probe_errors = 0;
        if (++probe_free_streak >= 2) {
          /* The death is confirmed: steal. */
          if (likely(atomic_cas64(&ipc->owner, owner, my))) {
            osal_futex_wake_all(&ipc->owner) /* the other waiters re-CAS */;
            rc = EOWNERDEAD /* acquired, but the previous owner died holding it */;
            break;
          }
          continue /* somebody else has changed the word: reload */;
        }
        /* The first free observation: confirm it after a base interval
         * (no backoff - the confirmation should be prompt). */
        probe_backoff = 0;
        probe_at = osal_monotime() + osal_16dot16_to_monotime(LCK_FUTEX_PROBE_BASE_16DOT16);
      } else {
        if (probe != MDBX_RESULT_TRUE) {
          /* An error of the probe is "unknown" and is never a confirmation
           * of the death (INV-S9-3), but it is neither silent nor endless:
           * log it, count the consecutive failures and give up with the
           * recoverable MDBX_BUSY when the probe infrastructure stays
           * broken. */
          if (++probe_errors >= LCK_FUTEX_PROBE_ERRORS_MAX) {
            ERROR("ipclock probe of %u failed %u times: %d", (uint32_t)owner, probe_errors, probe);
            rc = MDBX_BUSY;
            break;
          }
          ERROR("ipclock probe of %u failed (%d), attempt %u of %u", (uint32_t)owner, probe, probe_errors,
                LCK_FUTEX_PROBE_ERRORS_MAX);
        } else {
          probe_free_streak = 0;
        }
        /* Alive: push the next probe away with the doubled interval. */
        if (probe_backoff < LCK_FUTEX_PROBE_BACKOFF_MAX_LN2)
          probe_backoff += 1;
        probe_at = osal_monotime() + osal_16dot16_to_monotime(LCK_FUTEX_PROBE_BASE_16DOT16 << probe_backoff);
      }
    }
    /* The owner is (believed) alive - our own generation held by a sibling
     * thread, or a foreign one: sleep until the release-wake, the next
     * probe deadline or the timeout. EINTR (a signal/spurious wakeup), a
     * transient EFAULT/ENOMEM and the value-already-changed outcome
     * re-enter the same way: the word is re-read at the loop's head, and a
     * signal must not make the environment fatal (issue #323's rule). Any
     * other persistent wait error is reported to the user instead of
     * spinning. */
    const uint64_t now = osal_monotime();
    uint64_t wait_ns = LCK_FUTEX_WAIT_BASE_NS << probe_backoff;
    if (now < probe_at) {
      /* Clip the sleep to the next probe deadline: after an early wake the
       * remaining time may be shorter than the full interval (one clock
       * read, a 64-bit remainder: neither wrap nor saturation). */
      const uint64_t remaining_ns = ((uint64_t)osal_monotime_to_16dot16(probe_at - now) * 1000000000u) >> 16;
      if (remaining_ns && remaining_ns < wait_ns)
        wait_ns = remaining_ns;
    }
    atomic_add32(&ipc->waiters, 1);
    const int wrc = osal_futex_wait(&ipc->owner.weak, owner, wait_ns);
    atomic_sub32(&ipc->waiters, 1);
    if (unlikely(wrc != MDBX_SUCCESS && wrc != ETIMEDOUT && wrc != EINTR && wrc != EAGAIN)) {
      if (++wait_errors >= LCK_FUTEX_WAIT_ERRORS_MAX) {
        ERROR("ipclock wait failed %u times: %d", wait_errors, wrc);
        rc = wrc;
        break;
      }
      ERROR("ipclock wait failed (%d), attempt %u of %u", wrc, wait_errors, LCK_FUTEX_WAIT_ERRORS_MAX);
    } else {
      wait_errors = 0;
    }
  }
  return lck_ipclock_lock_finish(env, ipc, rc);
}

int osal_ipclock_unlock(MDBX_env *env, osal_ipclock_t *ipc) {
  const uint64_t my = ((uint64_t)env->iplock_stamp << 32) | (uint32_t)env->pid;
  int err;
  if (unlikely(atomic_load64(&ipc->owner, mo_Relaxed) != my))
    err = EPERM /* not the owner: a bug, or a forked child's env */;
  else {
    /* Release-store: the mutex-protected writes become visible to whoever
     * acquires next, the acquire-side CAS synchronizes with it. */
    atomic_store64(&ipc->owner, 0, mo_AcquireRelease);
    /* The waiter count only saves the wake syscall on the uncontended
     * release: a waiter that increments the counter after this check does
     * not sleep, for the kernel re-checks the value (0 here) at the wait
     * entry. The process-liveness byte is NOT released here (an unlock
     * releases the word only): it is held from the env's open to the close
     * or the process's death and serves the dead-owner probes of the
     * other processes (see the header comment). A byte without the word
     * behind it is invisible to the probes, for they only run when some
     * word names the byte's owner. */
    if (unlikely(atomic_load32(&ipc->waiters, mo_Relaxed) != 0))
      osal_futex_wake_all(&ipc->owner);
    err = MDBX_SUCCESS;
  }
  return lck_ipclock_unlock_finish(env, err);
}

int osal_ipclock_failed(MDBX_env *env, osal_ipclock_t *ipc, const int err) {
  if (likely(err == EOWNERDEAD)) {
    /* We own the mutex (stolen from the dead owner): clean up after it. */
    return lck_ipclock_ownerdead_recover(env, ipc);
  }
  ERROR("mutex (un)lock failed, %s", mdbx_strerror(err));
  env->flags |= ENV_FATAL_ERROR;
  return err;
}

__cold static void lck_futex_heal_stale(osal_ipclock_t *ipc, const uint32_t pid, const uint32_t stamp) {
  /* A word naming our pid with another generation's stamp is provably a
   * dead predecessor's leftover (the stamp cannot repeat while the process
   * lives), and healing it here ends the contenders' stall at the open:
   * otherwise such a word stalls every acquisition of that mutex until
   * some acquisition CAS-reclaims it. A live holder of our process always
   * carries the current stamp, so the CAS cannot hit a live hold; a
   * concurrent reclaimer just loses the CAS, for both write the same zero. */
  const uint64_t word = atomic_load64(&ipc->owner, mo_Relaxed);
  if ((uint32_t)word == pid && (uint32_t)(word >> 32) != stamp) {
    if (atomic_cas64(&ipc->owner, word, 0)) {
      NOTICE("ipclock: healed a stale same-pid word %u.%u", (uint32_t)(word >> 32), (uint32_t)word);
      osal_futex_wake_all(&ipc->owner);
    }
  }
}

__cold int lck_init_flavor(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag) {
  (void)global_uniqueness_flag;
  /* No shared initialization is needed: at the exclusive (re)init the whole
   * lck region is zeroed by lck_setup_locked(), and the zero word is the
   * unlocked state. The word-based mutexes, like the POSIX ones on Darwin
   * and Linux's futexes, need no in-process initialization either. The
   * process-liveness byte is taken by the common lck_init() (lck-posix.c)
   * for every flavor, so nothing of it here. */
  if (unlikely(!osal_futex_usable())) {
    ERROR("%s", "the futex (wait-on-address) locking is unavailable on this "
                "host: the macOS 14.4 os_sync_wait_on_address is required");
    return MDBX_ENOSYS;
  }
  if (!inprocess_neighbor) {
    /* Mint this process' generation stamp: monotonically increasing, so a
     * word left by a dead predecessor with the same (re-used) pid always
     * carries a different stamp and is provably stale to its next reader. */
    env->iplock_stamp = (uint32_t)osal_monotime();
    if (unlikely(env->iplock_stamp == 0))
      env->iplock_stamp = 1;
    if (env->lck_mmap.lck) {
      /* Heal the leftovers of a dead predecessor with the same (re-used)
       * pid in both mutexes: with the stamp minted, such words are
       * provably dead and would otherwise stall the acquisitions until
       * some acquisition reclaims them. */
      lck_futex_heal_stale(&env->lck_mmap.lck->wrt_lock, (uint32_t)env->pid, env->iplock_stamp);
      lck_futex_heal_stale(&env->lck_mmap.lck->rdt_lock, (uint32_t)env->pid, env->iplock_stamp);
    }
  } else {
    /* The neighbor's open already minted the process' stamp: the envs of
     * one process share the generation, for they share the words. */
    env->iplock_stamp = inprocess_neighbor->iplock_stamp;
  }
  return MDBX_SUCCESS;
}

int lck_ipclock_stubinit(osal_ipclock_t *ipc) {
  /* The lck-less stub's mutexes are driven by the same lock/unlock paths,
   * so an old host without the wait-on-address support is rejected here,
   * at the env creation, instead of failing later with ENOSYS from the
   * depths of the first contended acquisition. */
  if (unlikely(!osal_futex_usable())) {
    ERROR("%s", "the futex (wait-on-address) locking is unavailable on this "
                "host: the macOS 14.4 os_sync_wait_on_address is required");
    return MDBX_ENOSYS;
  }
  atomic_store64(&ipc->owner, 0, mo_Relaxed);
  atomic_store32(&ipc->waiters, 0, mo_Relaxed);
  return MDBX_SUCCESS;
}

int lck_ipclock_destroy(osal_ipclock_t *ipc) {
  /* There is nothing to destruct in a word-based mutex: the shared region is
   * drowned by lck_destroy() under the exclusive lock, and a leftover word
   * of the lck-less stub is meaningless. */
  atomic_store64(&ipc->owner, 0, mo_Relaxed);
  atomic_store32(&ipc->waiters, 0, mo_Relaxed);
  return MDBX_SUCCESS;
}

#endif /* MDBX_LOCKING == MDBX_LOCKING_FUTEX */

#endif /* !Windows LCK-implementation */
