/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#if !(defined(_WIN32) || defined(_WIN64) || defined(_WINDOWS))

/*----------------------------------------------------------------------------*
 * The MDBX_LOCKING_FUTEX flavor: a hand-made robust interprocess mutex on the
 * OS-agnostic wait-on-address mechanics.
 *
 * The mutex is the 64-bit `owner` word of osal_ipclock_t in the shared
 * lck-file mapping (layout-lck.h). The word 0 means unlocked, any other value
 * is the holder's generation {stamp32 << 32 | pid32}. The sleep and the wake
 * are bound by the osal (src/osal/posix/osal-futex.c), currently the macOS
 * 14.4+ public os_sync_wait_on_address(): in the SHARED mode for the words of
 * the mapping, which matches the waiters by the shared memory rather than by
 * the process, and in the process-local mode for the stub of a lck-less
 * environment. The same mechanics is portable to the other futex-like kernels
 * (OpenBSD futex(2), Haiku, ...) by an osal binding, with no change here.
 *
 * The stamp is one random nonce per process. It is minted at the creation of
 * the first environment of the process (lck_ipclock_stubinit), i.e. before any
 * word - shared or process-local - can exist. A forked child drops the
 * inherited nonce at once (lck_futex_afterfork) and mints its own at its next
 * environment creation, or at its next open of a lock file: so every word a
 * process writes carries one generation, and a generation names one run of
 * one process. Without the re-mint, a word left by a parent that died holding
 * it would read as the own generation of a descendant for which the kernel
 * re-uses the parent's pid - never probed, never reclaimed. A nonce equal to
 * a dead predecessor's (a 2^-32 chance) has that effect for that one
 * process: the stall is the safe failure, a wrong reclamation never is.
 *
 * An lck-less environment inherited across a fork reaches neither mint: the
 * child did not create it, and its resurrect either opens a lock file, which
 * mints, or leaves it lck-less. Such an environment is read-only and has no
 * basal transaction; every path to the write-lock word refuses MDBX_RDONLY or
 * needs that transaction, and every path to the reader-table word needs the
 * lock-file mapping - but one: with MDBX_TXN_TRY, mdbx_txn_amend() takes the
 * word and then dereferences the absent transaction (without the flag the
 * park before the lock refuses first), a defect of the API that is the same
 * for every flavor and reaches every read-only environment (one with a lock
 * file needs no flag). The exclusive kind is refused MDBX_BUSY at the
 * resurrect and stays drowned (a limit below).
 *
 * A held word is classified at the acquisition, in one place:
 *  - own generation (our pid, our stamp): a thread of this process holds it.
 *    It is neither probed nor reclaimed: the blocking acquisition waits for
 *    the release, the try-lock answers MDBX_BUSY.
 *  - a leftover (our pid, another stamp): an earlier process that had our pid
 *    died holding the word. The live processes have unique pids (a system
 *    requirement, see README.md) and one stamp each, and an environment holds
 *    its liveness byte from its open to its close; so while this process is
 *    alive no other process can have the pid, and no environment of this
 *    process can have written that stamp: the holder is dead, proven. It is
 *    reclaimed at once by CAS, with no liveness probe.
 *  - a foreign holder (another pid): the kernel is asked whether the process
 *    is alive (see the liveness byte below), and the word is stolen by CAS
 *    only after TWO probes of the same word value, at least the base interval
 *    apart, both answered "free". A holder that is already dead at the first
 *    observation is thus reclaimed within two base intervals; one that dies
 *    later is noticed at its next scheduled probe, within 640 ms and the base
 *    interval.
 *
 * Every steal CASes the exact value that was observed before its evidence
 * was gathered: a failed CAS means another party has changed the word, which
 * is then re-read and classified again. The acquisition of a stolen word ends
 * with the EOWNERDEAD outcome and runs the dead-owner recovery shared with the
 * SYSV flavor (lck_ipclock_ownerdead_recover): the stale reader slots are
 * reclaimed, and the env is flagged hosed when the dead thread was one of
 * ours. Every release, steal and heal wakes all the waiters of the word: a
 * wake-one could pick a waiter that is about to answer MDBX_BUSY (a try-lock)
 * and leave a blocked one asleep until its next timeout.
 *
 * The robust behavior rests on the process-liveness byte of the lck-file,
 * not on any process-status syscall:
 *  - a process with an opened environment holds the one-byte F_WRLCK of the
 *    lck-file at its own pid's offset (lck_livepid_set): the byte is taken
 *    by lck_init() at the open for every opener of every flavor, released at
 *    the close (rthc_drown) and dropped by the kernel at the process's death.
 *  - the liveness probe is one F_GETLK at that byte (lck_livepid_check): a
 *    conflict means the owner is alive and working with the DB right now, no
 *    conflict confirms the death. The byte's meaning is "this pid has the DB
 *    open" (INV-S9-3): a live process that re-used the dead owner's pid reads
 *    alive, and this false liveness is the safe answer - the contenders wait.
 *  - the acquisition never probes its own pid: the probe of a process's own
 *    byte carries no information - on darwin it always answers "free" through
 *    the environment's own descriptor, whatever the process holds: a lock of
 *    the per-descriptor kind (the default of every darwin target whose SDK
 *    has them, macOS 11 and later) does not conflict with its own descriptor,
 *    and a classic record lock does not conflict with its own process
 *    (measured for the former). No platform is relied upon to answer
 *    otherwise. The only word naming our pid is classified by the stamp,
 *    above.
 *  - an error of the probe is "unknown" and never a death: it is logged and
 *    counted, and three consecutive errors end the acquisition with the
 *    recoverable MDBX_BUSY - which a blocking acquisition hands to a read
 *    transaction as well, through the reader-table lock.
 *  - the death of a single thread inside a live process is not detected (the
 *    word knows processes, not threads) - the same limitation as the SYSV
 *    flavor. The wait primitive brings no priority inheritance either.
 *
 * The leftovers of a crash are also healed at the open of the process that
 * re-used the dead owner's pid (lck_init_flavor): from that open on the
 * pid's byte is held, and without the heal every foreign contender would
 * read the leftover as a live holder for as long as that process keeps the
 * DB open. The evidence of the death is the stamp of the leftover, not the
 * heal's single probe of the own pid: that probe only refuses the heal when
 * another process holds the pid's byte (a PID namespace).
 *
 * The probes are scheduled by the time the word has been holding its current
 * value: the first probe runs at the first observation of the value, the
 * following ones at the doubling intervals from 10 ms up to 640 ms. The
 * schedule does not depend on how the waits end (a signal interrupts a wait
 * with EINTR, which re-enters without resetting it).
 *
 * The try-lock (MDBX_TXN_TRY and the rest of the dont_wait callers) never
 * waits behind a live holder: it answers MDBX_BUSY right after its probe. It
 * spends at most two probes, and it sleeps only between them - at most the
 * base interval, and only after the first probe answered "free" - so a
 * crashed writer is reclaimed through a MDBX_TXN_TRY loop as well (the
 * recoverable-flavor criterion of
 * https://github.com/Mithril-mine/libmdbx-devel/issues/328). A try-lock
 * against a crashed holder pauses for that one interval, up to 10 ms.
 *
 * The errors of the wait itself are of two kinds. A signal, a timeout and a
 * spurious return of the wait are no error: the word is re-read and the wait
 * retried, and the count of the failures starts anew. A failing wait is
 * logged and counted - across the changes of the word's value - and three
 * failing waits in a row, of either kind, end the acquisition, the kind of
 * the third one deciding: the recoverable MDBX_BUSY when that one is a
 * low-memory early return of the primitive (ENOMEM, EFAULT), otherwise the
 * error itself through the common failure funnel - for anything else, EINVAL
 * first of all, is a broken primitive, and the funnel hoses the env as for
 * the other flavors. The try-lock answers MDBX_BUSY at its first failing
 * wait. No failure spins.
 *
 * The waiter count next to the owner word is a pure optimization that saves
 * the wake syscall on an uncontended release. It never affects correctness:
 * the kernel re-checks the word's value when a waiter enters its wait, so a
 * waiter counted after the release's check does not sleep. A waiter that dies
 * while counted leaks its count - one unused wake syscall per release of
 * that word, harmless.
 *
 * Cost on the hot path (AGENTS.md, section 8.4): the uncontended acquisition
 * is one load and one CAS, the release is one CAS, neither is a syscall, and
 * both also read the stamp of the process - a line that is only read; a
 * contended acquisition is one wait syscall per interval plus one probe
 * syscall per expiry of the schedule, the first observation of every value
 * included, on top of the wake that reaches it; a try-lock against a live
 * foreign holder is one probe. The nonce costs one read of the random device
 * per process, and per forked child that opens an environment, plus one
 * relaxed load at every environment creation.
 *
 * Documented limits:
 *  - the same pid in two PID namespaces, and two copies of the library in one
 *    process, are out of contract: there a live holder's word has the shape
 *    of a leftover and is taken over at once.
 *  - an environment that fork() drowned is out of contract until the child
 *    resurrects it (mdbx_env_resurrect_after_fork(), the documented way) or
 *    closes it: the drowning clears its pid and points the environment at its
 *    process-local stub (rthc_afterfork), so its generation names no live
 *    process, and a word taken on the stub is no lock of the database. The
 *    close reaches the stub with an unlock only, and until the child's mint
 *    the generation is 0, the free value: that unlock changes nothing and
 *    succeeds (an acquisition there, out of contract, would likewise succeed
 *    without locking anything); after the mint it is refused and swallowed
 *    (lck_ipclock_unlock_finish).
 *  - under MDBX_DBG_LEGACY_MULTIOPEN (the classic per-process locks) the
 *    close of a sibling environment's descriptor drops this process's
 *    liveness byte; lck_destroy() takes it back at once,
 *    before the operational byte whose restore may wait, so only a preemption
 *    of the restoring thread between those two syscalls longer than the base
 *    interval lets two probes of a contender read the process as dead. The
 *    window belongs to the common lck code and serves the stale-reader
 *    cleanup of every POSIX flavor as well.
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

/* The base interval, in 16.16 seconds for osal_16dot16_to_monotime(): the
 * liveness-probe schedule starts from it and doubles up to the cap below,
 * and the try-lock's confirmation sleep is bounded by it. */
#define LCK_FUTEX_PROBE_BASE_16DOT16 UINT32_C(655) /* ~10 ms */

/* The schedule's interval doubles per "held" probe of an unchanged word, up
 * to this many doublings (10 ms * 2^6 = 640 ms): a long-held lock costs a
 * waiter a couple of syscalls per interval, while a freshly-changed word is
 * probed promptly. The interval also bounds every single wait, so a lost
 * wake delays a waiter by no more than it. */
#define LCK_FUTEX_BACKOFF_MAX_LN2 6

/* The limits of the consecutive probe/wait failures: an error is never taken
 * for the owner's death (INV-S9-3), but it is neither silent nor endless -
 * the waiter gives up instead of spinning forever beside a broken lock
 * infrastructure. */
#define LCK_FUTEX_PROBE_ERRORS_MAX 3u
#define LCK_FUTEX_WAIT_ERRORS_MAX 3u

/* The stamp half of the generation: the process' random nonce. It is 0 until
 * the first environment of the process is created, and again in a forked
 * child, which mints a nonce of its own at its next environment creation, or
 * at its next open of a lock file; it never changes otherwise. */
static mdbx_atomic_uint32_t lck_futex_stamp;

__cold static void lck_futex_stamp_mint(const MDBX_env *env) {
  /* Minted already - the common case at every later environment of the
   * process: one relaxed load, and the random source is not asked again. */
  if (likely(atomic_load32(&lck_futex_stamp, mo_Relaxed) != 0))
    return;
  uint32_t mine = (uint32_t)osal_guid(env).x;
  if (unlikely(!mine))
    mine = 1 /* 0 is the "not minted" mark: the mint never yields it */;
  /* The CAS makes the mint race-free: when several threads create the first
   * environments concurrently, one nonce wins and the others adopt it, so
   * every thread agrees on the stamp before any word exists. */
  (void)atomic_cas32(&lck_futex_stamp, 0, mine);
}

void lck_futex_afterfork(void) {
  /* The child takes a stamp of its own: an inherited one would make a word
   * left by an ancestor read as the child's own generation, once the kernel
   * re-uses the dead holder's pid for a descendant of the same tree. No
   * shared word can be written before the new stamp exists - the inherited
   * environments are stubbed (rthc_afterfork), and a new environment mints
   * at its creation or at lck_init_flavor(). The child is single-threaded
   * here: a plain store. */
  atomic_store32(&lck_futex_stamp, 0, mo_Relaxed);
}

/* The generation of this process' environments: {stamp32 << 32 | pid32}. */
static inline uint64_t lck_futex_generation(const MDBX_env *env) {
  return ((uint64_t)atomic_load32(&lck_futex_stamp, mo_Relaxed) << 32) | (uint32_t)env->pid;
}

/* Whether the lock words of the env are shared between the processes (the
 * mapping of the lck-file) or are the process-local stub (a lck-less
 * environment, a drowned one of a forked child): the wait and the wake of
 * one address must use the same mode. */
static inline bool lck_futex_shared(const MDBX_env *env) { return env->lck == env->lck_mmap.lck; }

/* Whether the word is a leftover of a dead predecessor: it names our pid,
 * but with another stamp. */
static inline bool lck_futex_is_leftover(const uint64_t word, const uint64_t my) {
  return word != 0 && (uint32_t)word == (uint32_t)my && word != my;
}

/* The 16.16-seconds intervals of osal_monotime() in nanoseconds, for the
 * timeouts of the waits. */
static inline uint64_t lck_futex_16dot16_to_ns(const uint32_t seconds_16dot16) {
  return ((uint64_t)seconds_16dot16 * 1000000000u) >> 16;
}

/* The contended acquisition: everything but the uncontended CAS. */
__cold static int lck_futex_acquire(MDBX_env *env, osal_ipclock_t *ipc, const uint64_t my, const bool dont_wait) {
  /* The 64-bit owner word is the wait-on-address argument: offset 0 (the
   * word the testing API reads from a lock object), naturally aligned. */
  STATIC_ASSERT(sizeof(osal_ipclock_t) == 16);
  STATIC_ASSERT(offsetof(osal_ipclock_t, owner) == 0);
  const bool shared = lck_futex_shared(env);
  /* The probe schedule belongs to one word value: any change of the value
   * restarts it, and the own generation is never probed (see below). */
  uint64_t probe_owner = 0 /* the word value the schedule belongs to */;
  uint64_t probe_at = 0 /* the monotonic deadline of the next liveness probe; 0 = due now */;
  unsigned backoff = 0 /* the schedule's interval, as a power-of-two multiplier of the base */;
  unsigned free_probes = 0 /* the consecutive "free" answers for the current value */;
  unsigned probe_errors = 0, wait_errors = 0;
  /* The try-lock's evidence budget: two probes, and sleeps only between them,
   * for at most the base interval in total - so a dead writer is reclaimed
   * within the call, while a live holder costs it one probe (see the file
   * header). */
  unsigned probes_left = dont_wait ? 2u : 0u;

  for (;;) {
    const uint64_t owner = atomic_load64(&ipc->owner, mo_Relaxed);
    if (likely(owner == 0)) {
      /* The free word is taken by a pure CAS: whoever takes it holds its
       * liveness byte since the env's open (lck_init), so the invariant
       * "the word names a generation whose process' byte is held" is already
       * established (see the file header). */
      if (likely(atomic_cas64(&ipc->owner, 0, my)))
        return MDBX_SUCCESS;
      if (dont_wait)
        return MDBX_BUSY /* somebody has taken the free word first: contended */;
      continue /* the word has been changed concurrently: reload it */;
    }

    /* Any change of the word value restarts the probe schedule: the new
     * value is probed at its first observation, and the evidence gathered
     * for the old one is dropped. The failures of the wait primitive are not
     * evidence about a value: they are counted across the changes, or a
     * failing wait beside a churning word would spin unreported. */
    if (unlikely(owner != probe_owner)) {
      probe_owner = owner;
      probe_at = 0;
      backoff = 0;
      free_probes = 0;
      probe_errors = 0;
    }

    if (unlikely((uint32_t)owner == (uint32_t)my)) {
      if (owner != my) {
        /* A leftover of a dead predecessor: reclaimed at once, with no
         * liveness probe (see the file header), the way the steals are. The
         * dead owner's recovery runs via lck_ipclock_lock_finish(). */
        if (likely(atomic_cas64(&ipc->owner, owner, my))) {
          osal_futex_wake_all(&ipc->owner, shared) /* the waiters of the old value re-read the word */;
          return EOWNERDEAD;
        }
        if (dont_wait)
          return MDBX_BUSY /* contended: the word has been changed concurrently */;
        continue;
      }
      /* The own generation: a thread of this process holds the word, and it
       * will store it away itself. It is neither probed nor reclaimed; the
       * release-wake ends the wait, the interval only bounds a lost one. */
      if (dont_wait)
        return MDBX_BUSY;
      backoff = LCK_FUTEX_BACKOFF_MAX_LN2;
    } else if (osal_monotime() >= probe_at) {
      /* A foreign holder, and the liveness probe is due. The schedule runs by
       * the time the word has been holding its value: any wait outcome (a
       * wake, an EINTR, a spurious return) re-enters without moving the
       * deadline. */
      if (dont_wait) {
        if (probes_left == 0)
          return MDBX_BUSY /* the evidence budget is spent: the honest answer, not a steal */;
        probes_left -= 1;
      }
      /* The word names a foreign pid, which is never the caller's own one:
       * the probe is meaningful (see the file header). The process-local
       * stub is told by the word's location (lck_futex_shared): it is where
       * env->lck points in an environment without a lock file, and in one
       * that fork() drowned - rthc_afterfork() unmaps the lock file and
       * points the environment at its stub. The stub has no byte to probe: a
       * word of another pid there can only be inherited from the parent
       * process at fork(), held by a thread that does not exist in the child
       * - it is waited for as held, like an inherited mutex of the other
       * flavors. */
      const int alive = shared ? lck_livepid_check(env, (uint32_t)owner) : MDBX_RESULT_TRUE;
      /* A free answer restarts the schedule's interval from the base, so the
       * confirmation is prompt; a held one leaves it as it is, and the next
       * probe of the unchanged word goes away after it. */
      if (alive == MDBX_RESULT_FALSE)
        backoff = 0;
      probe_at = osal_monotime() + osal_16dot16_to_monotime(LCK_FUTEX_PROBE_BASE_16DOT16 << backoff);
      if (alive == MDBX_RESULT_FALSE) {
        probe_errors = 0;
        if (++free_probes >= 2) {
          /* The death is confirmed by two free probes of the same word
           * value, a base interval apart at least: steal. */
          if (likely(atomic_cas64(&ipc->owner, owner, my))) {
            osal_futex_wake_all(&ipc->owner, shared) /* the waiters of the old value re-read the word */;
            return EOWNERDEAD /* acquired, but the previous owner died holding it */;
          }
          if (dont_wait)
            return MDBX_BUSY /* contended: the word has been changed concurrently */;
          continue;
        }
      } else {
        free_probes = 0;
        if (alive == MDBX_RESULT_TRUE) {
          /* A held answer ends the streak of the probe errors below; an
           * error does not, or the bound of that streak were never reached. */
          probe_errors = 0;
          if (backoff < LCK_FUTEX_BACKOFF_MAX_LN2)
            backoff += 1 /* alive: the next probe of the unchanged word goes away with the doubled interval */;
        } else {
          /* An error of the probe is "unknown" and is never a confirmation
           * of the death (INV-S9-3), but it is neither silent nor endless:
           * log it, count the consecutive failures and give up with the
           * recoverable MDBX_BUSY when the probe infrastructure stays
           * broken. */
          if (++probe_errors >= LCK_FUTEX_PROBE_ERRORS_MAX) {
            ERROR("ipclock probe of pid %u failed %u times: %d", (uint32_t)owner, probe_errors, alive);
            return MDBX_BUSY /* recoverable: the env is not hosed */;
          }
          ERROR("ipclock probe of pid %u failed (%d), attempt %u of %u", (uint32_t)owner, alive, probe_errors,
                LCK_FUTEX_PROBE_ERRORS_MAX);
        }
      }
      /* The try-lock goes on only to confirm the first free answer, while a
       * probe is left for the confirmation; a held or unknown one is its
       * prompt MDBX_BUSY, with no sleep. */
      if (dont_wait && (free_probes != 1 || probes_left == 0))
        return MDBX_BUSY;
    }

    /* The word is (believed) held - by a thread of this process, or by a
     * foreign process - so sleep until the release-wake, the next probe
     * deadline or the end of the interval, whichever comes first. */
    uint64_t wait_ns = lck_futex_16dot16_to_ns(LCK_FUTEX_PROBE_BASE_16DOT16 << backoff);
    if (probe_at) {
      /* The sleep lasts until the schedule's deadline: after an early wake
       * the remaining time is shorter than the whole interval. One unit of
       * the 16.16 conversion is added, for both conversions below truncate:
       * without it the wait would end a hair before the deadline, and a
       * remainder below one unit would turn into a zero timeout, which the
       * primitive refuses with EINVAL (Apple's <os/os_sync_wait_on_address.h>)
       * - a failure of the wait, not a sleep. So the wait ends at the deadline
       * or a hair after it. */
      const uint64_t now = osal_monotime();
      if (now < probe_at)
        wait_ns = lck_futex_16dot16_to_ns(osal_monotime_to_16dot16(probe_at - now) + 1);
    }
    atomic_add32(&ipc->waiters, 1);
    const int wrc = osal_futex_wait(&ipc->owner.weak, owner, wait_ns, shared);
    atomic_sub32(&ipc->waiters, 1);
    if (likely(wrc == MDBX_SUCCESS || wrc == ETIMEDOUT || wrc == EINTR)) {
      /* The wait is over - woken, timed out, interrupted by a signal, or
       * spurious - and the loop re-reads the word: a signal must not make the
       * environment fatal, and it must not move the probe schedule. */
      wait_errors = 0;
      continue;
    }
    /* An early return of the primitive. ENOMEM and EFAULT are documented as
     * transient under low memory, to be retried once the word is re-read
     * (Apple's <os/os_sync_wait_on_address.h>); anything else, EINVAL first
     * of all, is a broken primitive. Both are counted in one streak, for
     * neither may spin: three failing waits in a row end the acquisition,
     * and the kind of the third one decides - with the recoverable MDBX_BUSY
     * for a transient one (the env is not hosed, the next attempt retries),
     * with the error itself through the common failure funnel for a broken
     * one. A yield between the attempts gives the other threads of the host
     * time to let go of memory. */
    if (++wait_errors >= LCK_FUTEX_WAIT_ERRORS_MAX) {
      const bool transient = (wrc == ENOMEM || wrc == EFAULT);
      ERROR("ipclock wait failed %u times: %d%s", wait_errors, wrc, transient ? " (recoverable)" : "");
      return transient ? MDBX_BUSY : wrc;
    }
    ERROR("ipclock wait failed (%d), attempt %u of %u", wrc, wait_errors, LCK_FUTEX_WAIT_ERRORS_MAX);
    /* The try-lock's confirmation sleep is broken: the honest answer, the
     * next attempt retries. */
    if (dont_wait)
      return MDBX_BUSY;
    osal_yield();
  }
}

int osal_ipclock_lock(MDBX_env *env, osal_ipclock_t *ipc, const bool dont_wait) {
  const uint64_t my = lck_futex_generation(env);
  if (likely(atomic_load64(&ipc->owner, mo_Relaxed) == 0) && likely(atomic_cas64(&ipc->owner, 0, my)))
    return lck_ipclock_lock_finish(env, ipc, MDBX_SUCCESS);
  return lck_ipclock_lock_finish(env, ipc, lck_futex_acquire(env, ipc, my, dont_wait));
}

int osal_ipclock_unlock(MDBX_env *env, osal_ipclock_t *ipc) {
  int err;
  /* The release is a CAS, not a store: a word that is not ours is left as it
   * is, and the failure is reported (the callers panic) - a word stolen from
   * a live holder is a broken invariant, to be noticed rather than released
   * once more. */
  if (unlikely(!atomic_cas64(&ipc->owner, lck_futex_generation(env), 0)))
    err = EPERM /* not the owner: a bug, or a forked child's env */;
  else {
    /* The waiter count only saves the wake syscall on the uncontended
     * release: a waiter that increments the counter after this check does
     * not sleep, for the kernel re-checks the value (0 here) at the wait
     * entry. The process-liveness byte is NOT released here (an unlock
     * releases the word only): it is held from the env's open to the close
     * or the process's death and serves the liveness probes of the other
     * processes (see the file header). */
    if (unlikely(atomic_load32(&ipc->waiters, mo_Relaxed) != 0))
      osal_futex_wake_all(&ipc->owner, lck_futex_shared(env));
    err = MDBX_SUCCESS;
  }
  return lck_ipclock_unlock_finish(env, err);
}

__cold int osal_ipclock_failed(MDBX_env *env, osal_ipclock_t *ipc, const int err) {
  if (likely(err == EOWNERDEAD)) {
    /* We own the word (reclaimed from the dead owner): clean up after it. */
    const int rc = lck_ipclock_ownerdead_recover(env, ipc);
    if (unlikely(MDBX_IS_ERROR(rc)) &&
        /* The recovery failed: the word must not stay with us, or the next
         * acquirer waits for a holder that has none. It is released the way
         * the POSIX-2008 arm unlocks on a failed
         * pthread_mutex_consistent(). */
        atomic_cas64(&ipc->owner, lck_futex_generation(env), 0))
      osal_futex_wake_all(&ipc->owner, lck_futex_shared(env));
    return rc;
  }
  ERROR("mutex (un)lock failed, %s", mdbx_strerror(err));
  env->flags |= ENV_FATAL_ERROR;
  return err;
}

__cold static void lck_futex_heal_leftovers(MDBX_env *env) {
  lck_t *const lck = env->lck_mmap.lck;
  const uint64_t my = lck_futex_generation(env);
  /* Both words are read before anything is probed or written. */
  const uint64_t wrt = atomic_load64(&lck->wrt_lock.owner, mo_Relaxed);
  const uint64_t rdt = atomic_load64(&lck->rdt_lock.owner, mo_Relaxed);
  const bool wrt_leftover = lck_futex_is_leftover(wrt, my);
  const bool rdt_leftover = lck_futex_is_leftover(rdt, my);
  if (!(wrt_leftover || rdt_leftover))
    return;
  /* The words name our pid with a foreign stamp, which no live environment
   * of this process can hold (one stamp per process). The probe of this
   * pid's liveness byte guards the one out-of-contract case - another live
   * process with the same pid (a PID namespace): its byte reads "held", and
   * the words stay in place, as they do on a probe error - the safe
   * direction (INV-S9-3); this process reclaims the leftovers of its own
   * pid at its own acquisitions anyway. For this process' own byte the
   * answer carries no information: a process does not see its own record
   * locks in F_GETLK, and under the per-descriptor locks - where the byte a
   * sibling environment holds would be reported through another descriptor -
   * no sibling environment exists, for its seize refuses. Harmless here:
   * the evidence of the death is the stamp, not the probe. */
  const int alive = lck_livepid_check(env, (uint32_t)my);
  if (alive != MDBX_RESULT_FALSE) {
    ERROR("ipclock: a leftover word names pid %u, but its liveness probe answered %d - left in place", (uint32_t)my,
          alive);
    return;
  }
  if (wrt_leftover && atomic_cas64(&lck->wrt_lock.owner, wrt, 0)) {
    NOTICE("ipclock: healed the leftover wlock word %u.%u of a dead predecessor", (uint32_t)(wrt >> 32), (uint32_t)wrt);
    osal_futex_wake_all(&lck->wrt_lock.owner, true) /* the waiters of the old value re-read the word */;
  }
  if (rdt_leftover && atomic_cas64(&lck->rdt_lock.owner, rdt, 0)) {
    NOTICE("ipclock: healed the leftover rlock word %u.%u of a dead predecessor", (uint32_t)(rdt >> 32), (uint32_t)rdt);
    osal_futex_wake_all(&lck->rdt_lock.owner, true);
  }
}

__cold int lck_init_flavor(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag) {
  (void)inprocess_neighbor;
  (void)global_uniqueness_flag;
  /* The words need no shared initialization: at the exclusive (re)init the
   * whole lck region has just been zeroed by lck_setup_locked(), and the zero
   * word is the unlocked state. The stamp of a process is minted at the
   * creation of its first environment and is only absent again in a forked
   * child (lck_futex_afterfork), whose first environment creation, or first
   * open of a lock file, mints it before any word of the child can exist. */
  lck_futex_stamp_mint(env);
  /* The process-liveness byte is taken by the common lck_init() afterwards.
   * What remains is the heal of the crash leftovers that name this opener's
   * pid. It is skipped neither when the open was exclusive
   * (the words are zero then: nothing to heal) nor when the process already
   * has a sibling env for this DB: the sibling's threads hold the words of
   * the process' own generation, which the heal never touches, and two
   * concurrent first opens would otherwise both skip the heal, each one
   * seeing the other as its neighbor by the time of lck_setup_locked(). The
   * acquisitions of this process reclaim the leftovers of its own pid
   * regardless; the heal serves the foreign contenders, which from this open
   * on read this pid as alive. */
  lck_futex_heal_leftovers(env);
  return MDBX_SUCCESS;
}

int lck_ipclock_stubinit(MDBX_env *env, osal_ipclock_t *ipc) {
  /* The lck-less stub's mutexes are driven by the same lock/unlock paths, so
   * an old host without the wait-on-address support is rejected here, at the
   * env creation, instead of failing later with ENOSYS from the depths of
   * the first contended acquisition. */
  if (unlikely(!osal_futex_usable())) {
    ERROR("%s", "the futex (wait-on-address) locking is unavailable on this "
                "host: the macOS 14.4 os_sync_wait_on_address is required");
    return MDBX_ENOSYS;
  }
  /* The process stamp is minted at the creation of the first environment,
   * before any word can exist; only a forked child takes another one
   * (lck_futex_afterfork). */
  lck_futex_stamp_mint(env);
  atomic_store64(&ipc->owner, 0, mo_Relaxed);
  atomic_store32(&ipc->waiters, 0, mo_Relaxed);
  return MDBX_SUCCESS;
}

int lck_ipclock_destroy(osal_ipclock_t *ipc) {
  /* There is nothing to destruct in a word-based mutex: the shared region is
   * drowned by lck_destroy() under the exclusive lock, and a leftover word of
   * the lck-less stub is meaningless. */
  atomic_store64(&ipc->owner, 0, mo_Relaxed);
  atomic_store32(&ipc->waiters, 0, mo_Relaxed);
  return MDBX_SUCCESS;
}

#endif /* MDBX_LOCKING == MDBX_LOCKING_FUTEX */

#endif /* !Windows LCK-implementation */
