/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#if !(defined(_WIN32) || defined(_WIN64) || defined(_WINDOWS))

/*----------------------------------------------------------------------------*
 * The MDBX_LOCKING_FUTEX flavor: a hand-made robust interprocess mutex on the
 * OS-agnostic wait-on-address mechanics.
 *
 * The mutex is the 64-bit `owner` word of osal_ipclock_t in the shared
 * lck-file mapping (layout-lck.h). The word 0 means unlocked; any other value
 * is the holder's generation {stamp31 << 32 | pid32}, and in its top bit the
 * flag that somebody may be waiting for the release. The sleep and the wake
 * are bound by the osal (src/osal/posix/osal-futex.c), currently the macOS
 * 14.4+ public os_sync_wait_on_address(): in the SHARED mode for the words of
 * the mapping, which matches the waiters by the shared memory rather than by
 * the process, and in the process-local mode for the stub of a lck-less
 * environment. The same mechanics is portable to the other futex-like kernels
 * (OpenBSD futex(2), Haiku, ...) by an osal binding, with no change here.
 *
 * The stamp is one random nonce per process, in the 31 bits under the waiters
 * flag. It is minted at the creation of the first environment of the process
 * (lck_ipclock_stubinit), i.e. before any word - shared or process-local -
 * can exist. A forked child drops the inherited nonce at once
 * (lck_futex_afterfork) and mints its own at its next environment creation,
 * or at its next open of a lock file: so every word a process writes carries
 * one generation, and a generation names one run of one process. Without the
 * re-mint, a word left by a parent that died holding it would read as the own
 * generation of a descendant for which the kernel re-uses the parent's pid -
 * never probed, never reclaimed. A nonce equal to a dead predecessor's (a
 * 2^-31 chance) has that effect for that one process: the stall is the safe
 * failure, a wrong reclamation never is.
 *
 * An lck-less environment inherited across a fork reaches neither mint: the
 * child did not create it, and its resurrect either opens a lock file, which
 * mints, or leaves it lck-less. Such an environment is read-only and has no
 * basal transaction; every path to the write-lock word refuses MDBX_RDONLY or
 * needs that transaction, and every path to the reader-table word needs the
 * lock-file mapping. The exclusive kind is refused MDBX_BUSY at the
 * resurrect and stays drowned (a limit below).
 *
 * A held word is classified at the acquisition, in one place, by its
 * generation {stamp, pid} - the waiters flag takes no part in it:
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
 *    only after TWO probes of the same generation, at least the base interval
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
 * ours. Every release that finds the waiters flag, and every steal and heal,
 * wakes all the waiters of the word: a wake-one could pick a waiter that is
 * about to answer MDBX_BUSY (a try-lock) and leave a blocked one asleep until
 * its next timeout.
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
 * another process holds the pid's byte (a PID namespace). A leftover is
 * freed by a CAS of the value read before the probe; when a waiter of
 * another process, the first one on that leftover, raised its flag on it in
 * between, the failed CAS is followed by a round with the word as it is read
 * then. The flag changes no stamp, and a heal that gave up there would
 * leave that waiter asleep behind a dead holder for as long as the opener
 * keeps the DB open.
 *
 * The probes are scheduled by the time the word has been holding its current
 * generation: the first probe runs at the first observation of the
 * generation, the following ones at the doubling intervals from 10 ms up to
 * 640 ms. The schedule does not depend on how the waits end (a signal
 * interrupts a wait with EINTR, which re-enters without resetting it), nor on
 * the waiters flag: a waiter that raises it does not restart the evidence.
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
 * logged and counted - across the changes of the word's generation - and three
 * failing waits in a row, of either kind, end the acquisition, the kind of
 * the third one deciding: the recoverable MDBX_BUSY when that one is a
 * low-memory early return of the primitive (ENOMEM, EFAULT), otherwise the
 * error itself through the common failure funnel - for anything else, EINVAL
 * first of all, is a broken primitive, and the funnel hoses the env as for
 * the other flavors. The try-lock answers MDBX_BUSY at its first failing
 * wait. No failure spins.
 *
 * The waiters flag saves the wake syscall on an uncontended release, and it
 * is the flag of ONE location: what decides a wake is read by the operation
 * that releases the lock. Two atomic objects give no such reading: C11
 * orders a store of one atomic object and a load of another only when both
 * are sequentially consistent (a release and an acquire order only through
 * a load of the value that the store wrote), and the atomics layer has no
 * sequentially consistent load to offer - so a counter next to the word
 * would leave the handshake to chance. The handshake on the word itself:
 *  - a waiter raises the flag by a CAS of the word, from the value it has
 *    just read and classified, before its first wait on that generation. The
 *    CAS succeeds only on the word of the generation it observed: when it
 *    fails, the word has changed - released, or taken over - or another
 *    waiter has raised the flag first, and the loop re-reads the word before
 *    any sleep. A flag found raised is read with a word of the generation
 *    observed, and it was raised in that word before that read in the order
 *    of the word's modifications: the same evidence as the own CAS.
 *  - the release is a CAS of the whole word to the free value. In the common
 *    case the expected value is the own generation with no flag in it; when
 *    that CAS fails - the word carries a waiter's flag, or is no longer the
 *    own one - a cold helper takes the word as it has just read it, the
 *    exact value as the expected one. Either way a read-modify-write reads
 *    the last value written before its own write in the modification order
 *    of the word, and a generation's word takes the flag once and keeps it
 *    until the generation changes: so the release sees every flag raised or
 *    found before it in that order, and wakes the waiters; a waiter that
 *    comes after it finds another value and does not sleep on the released
 *    word.
 *  - the kernel re-checks the word's value when a waiter enters its wait: a
 *    waiter whose word changed after its CAS and before that entry does not
 *    sleep either.
 * The flag is not counted down. A waiter that leaves without a wake (a
 * try-lock that slept to confirm an apparent death and then answered
 * MDBX_BUSY, a waiter that died) leaves it raised, which costs the next
 * release of that word one wake syscall with nobody asleep - and no more,
 * for the release clears the flag with the word.
 *
 * Cost on the hot path (AGENTS.md, `@anchor:agents-md-code-style`): the
 * uncontended acquisition
 * is one load and one CAS, the release is one CAS, neither is a syscall, and
 * both also read the stamp of the process - a line that is only read; the
 * first waiter of a generation adds one CAS, the following ones none, and a
 * word with a waiter's flag in it, or no longer the own one, takes the
 * release to a cold helper (one load and one CAS more there). The waiters
 * state is a flag of the word, not a counter beside it: a counter would cost
 * every release a load and every wait two read-modify-writes, besides
 * leaving the handshake to two objects. The size of the lock enters the
 * format signature of the lock file, so a lock file made by another layout
 * of the flavor is refused with MDBX_VERSION_MISMATCH for as long as a
 * process of that build keeps the database open, and is re-initialized by
 * the first exclusive open (the flavor is unreleased: no format in use
 * moves). A contended acquisition is one wait syscall per interval plus one
 * probe syscall per expiry of the schedule, the first observation of every
 * generation included, on top of the wake that reaches it; a try-lock
 * against a live foreign holder is one probe.
 * The nonce costs one read of the random device per process, and per forked
 * child that opens an environment, plus one relaxed load at every
 * environment creation.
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
 *    the generation is 0, the free value: the unlock of a free stub word
 *    changes nothing and succeeds (an acquisition there, out of contract,
 *    would likewise succeed without locking anything). A word that is not
 *    the own generation - the stub's after the mint, or one that a thread of
 *    the parent left taken - is refused, and swallowed as the unlock of a
 *    forked child (lck_ipclock_unlock_finish).
 *  - the robust behavior rests on the per-descriptor record locks: a
 *    descriptor's close drops the locks of that descriptor alone, so the
 *    byte of a live environment lives as long as the environment. The classic
 *    per-process locks do not carry it: there a close of any descriptor of
 *    the lock file drops every lock the process holds on it, and a live
 *    process without its byte reads as dead - its reader slots are reclaimed
 *    and its lock words are taken over after two "free" probes. Every close
 *    of that kind needs two environments of one process for the same
 *    database. They coexist under MDBX_DBG_LEGACY_MULTIOPEN (the flag, set
 *    before the first lock call, selects the classic locks too), and without
 *    the flag they coexist for a moment when two threads open the same
 *    database for the first time concurrently: the neighbors-check that
 *    precedes the open of the lock file passes an environment whose
 *    descriptor is not published yet (rthc_neighbor_check), and the refusal
 *    comes only after the lock file was opened: from lck_seize() where the
 *    locks of two descriptors of one process conflict (the per-descriptor
 *    ones do), otherwise from lck_setup_locked() once the file is seized -
 *    to the thread that meets the other one there, one of the two or both.
 *    With the classic locks the close of a refused open runs the restore of
 *    the first path below:
 *     - the close of a sibling's descriptor in lck_destroy() takes the byte
 *       back at once, before the operational byte whose restore may wait; so
 *       only a preemption of the restoring thread between those two syscalls
 *       longer than the base interval lets the two probes through. When a
 *       close fails, or the liveness restore itself does, the byte is not
 *       taken back: the sibling is only flagged as failed;
 *     - the same restore takes the sibling as it stands. One that has seized
 *       the database exclusively and is still inside its open - the usual
 *       way of a first open, which ends with a downgrade - gets the
 *       cooperative locks back: the lock byte shared, the data file's lock
 *       reduced to its process byte. It then initializes the lock region as
 *       the only process while holding less than the exclusive locks, and
 *       another process can open the database in that time;
 *     - the failure branch of osal_fileid_by_fd() in lck_setup() closes the
 *       fresh descriptor and takes the sibling's bytes back by the same
 *       lck_sibling_restore() - as does the close of the lck descriptor that
 *       mdbx_env_delete() opens (both through the shared
 *       lck_closefile_restoring_sibling() helper), since the fix of
 *       https://github.com/Mithril-mine/libmdbx-devel/issues/692.
 *    The classic locks are in effect without the flag as well - in a build
 *    that turns the per-descriptor ones off (MDBX_USE_OFDLOCKS=0,
 *    MDBX_SAFE4QEMU), and by the run-time fallback of lck_op() where a file
 *    system has none - so the concurrent first open reaches these paths
 *    there. A duplicate open that starts later is refused before
 *    the lock file is opened, and an environment is closed while it is still
 *    registered. The evidence of a takeover is tied to the generation of the
 *    word, the same at every acquisition of one process, so the two probes
 *    may be answered in two such windows of one held word.
 *    https://github.com/Mithril-mine/libmdbx-devel/issues/692 carries the
 *    family, which belongs to the common lck code and to the stale-reader
 *    cleanup of every POSIX flavor as well, and the structural cure.
 */

#include "internals.h"

#if MDBX_LOCKING == MDBX_LOCKING_FUTEX

#if !MDBX_64BIT_CAS
#error "The FUTEX locking flavor requires the 64-bit CAS of the target"
#endif /* !MDBX_64BIT_CAS */

/* EOWNERDEAD is what the flavor's own successful steal returns, and what the
 * common recovery funnel (osal_ipclock_failed) keys on, as the robust mutexes
 * of the POSIX-2008 flavor do. Darwin's <sys/errno.h> defines the code as well
 * (105, at the Darwin C level of 200809L and later), and no other path yields
 * it here: the wait primitive reports the errors of its own contract, and the
 * errors of the liveness probe are counted by the acquisition. The fallback
 * serves a stricter mode without the code, as in src/lck-posix.c. */
#ifndef EOWNERDEAD
#define EOWNERDEAD MDBX_RESULT_TRUE
#endif /* EOWNERDEAD */

/* The layout of the lock word (LCK_FUTEX_WAITERS_FLAG, LCK_FUTEX_STAMP_MASK)
 * is that of its type, src/layout-lck.h. The flag is raised in the word of
 * the generation that is waited for, and cleared by every write of the word
 * that changes the generation: the release and the heal, which make the word
 * free, and a takeover, which writes the generation of the taker. */

/* The base interval, in 16.16 seconds for osal_16dot16_to_monotime(): the
 * liveness-probe schedule starts from it and doubles up to the cap below,
 * and the try-lock's confirmation sleep is bounded by it. */
#define LCK_FUTEX_PROBE_BASE_16DOT16 UINT32_C(655) /* ~10 ms */

/* The schedule's interval doubles per "held" probe of an unchanged
 * generation, up to this many doublings (about 10 ms * 2^6 = 639.65 ms: the
 * base is 655 units of 16.16 seconds): a long-held lock costs a waiter a
 * couple of syscalls per interval, while a freshly-changed word is probed
 * promptly. The interval also bounds every single wait, so a waiter
 * re-reads the word at least that often. */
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
  uint32_t mine = (uint32_t)osal_guid(env).x & LCK_FUTEX_STAMP_MASK;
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

/* The generation of this process' environments: {stamp31 << 32 | pid32}, the
 * waiters flag clear. */
static inline uint64_t lck_futex_generation(const MDBX_env *env) {
  return ((uint64_t)atomic_load32(&lck_futex_stamp, mo_Relaxed) << 32) | (uint32_t)env->pid;
}

/* The generation of a word of a lock: the word with the waiters flag cleared. */
static inline uint64_t lck_futex_word_generation(const uint64_t word) { return word & ~LCK_FUTEX_WAITERS_FLAG; }

/* Whether the lock words of the env are shared between the processes (the
 * mapping of the lck-file) or are the process-local stub (a lck-less
 * environment, a drowned one of a forked child): the wait and the wake of
 * one address must use the same mode. */
static inline bool lck_futex_shared(const MDBX_env *env) { return env->lck == env->lck_mmap.lck; }

/* Whether the word is a leftover of a dead predecessor: it names our pid,
 * but with another stamp (the waiters flag is no stamp). The free word names
 * no pid - the pid of a live environment is never 0. */
static inline bool lck_futex_is_leftover(const uint64_t word, const uint64_t my) {
  return lck_futex_word_generation(word) != my && (uint32_t)word == (uint32_t)my;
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
  STATIC_ASSERT(sizeof(osal_ipclock_t) == sizeof(mdbx_atomic_uint64_t));
  STATIC_ASSERT(offsetof(osal_ipclock_t, owner) == 0);
  const bool shared = lck_futex_shared(env);
  /* The probe schedule belongs to one generation: any change of it restarts
   * the schedule, the waiters flag does not, and the own generation is never
   * probed (see below). */
  uint64_t probe_generation = 0 /* the generation the schedule belongs to */;
  uint64_t probe_at = 0 /* the monotonic deadline of the next liveness probe; 0 = due now */;
  unsigned backoff = 0 /* the schedule's interval, as a power-of-two multiplier of the base */;
  unsigned free_probes = 0 /* the consecutive "free" answers for the current generation */;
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

    /* Any change of the generation restarts the probe schedule: the new one
     * is probed at its first observation, and the evidence gathered for the
     * old one is dropped. The failures of the wait primitive are not
     * evidence about a generation: they are counted across the changes, or a
     * failing wait beside a churning word would spin unreported. */
    const uint64_t generation = lck_futex_word_generation(owner);
    if (unlikely(generation != probe_generation)) {
      probe_generation = generation;
      probe_at = 0;
      backoff = 0;
      free_probes = 0;
      probe_errors = 0;
    }

    if (unlikely((uint32_t)owner == (uint32_t)my)) {
      if (generation != my) {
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
       * release-wake ends the wait, the interval only bounds it. */
      if (dont_wait)
        return MDBX_BUSY;
      backoff = LCK_FUTEX_BACKOFF_MAX_LN2;
    } else if (osal_monotime() >= probe_at) {
      /* A foreign holder, and the liveness probe is due. The schedule runs by
       * the time the word has been holding its generation: any wait outcome (a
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
      int alive = shared ? lck_livepid_check(env, (uint32_t)owner) : MDBX_RESULT_TRUE;
      /*> dist-cutoff-begin */
      /* The testing API's injection (tests/api.{h,c}, armed by
       * mdbx_tst_lck_inject_probe_err() alone): the next probes answer a
       * chosen error, for the three-strikes MDBX_BUSY ladder below to be
       * covered - no test can fail the F_GETLK of the liveness byte from the
       * outside (https://github.com/Mithril-mine/libmdbx-devel/issues/733).
       * A probe that did not run - the local stub's trusted answer - is not
       * a probe to inject. */
      if (unlikely(shared)) {
        const uint32_t tst_left = atomic_load32(&env->tst_lck_inject.probe_left, mo_AcquireRelease);
        if (unlikely(tst_left)) {
          alive = env->tst_lck_inject.probe_err;
          atomic_store32(&env->tst_lck_inject.probe_left, tst_left - 1, mo_Relaxed);
        }
      }
      /* The probe's fault-injection site (the probe-bus, dev builds only): a
       * test arms a chosen error here, for the three-strikes MDBX_BUSY ladder
       * below to be covered - no test can fail the F_GETLK of the liveness
       * byte from the outside
       * (https://github.com/Mithril-mine/libmdbx-devel/issues/733). */
      MPROBE_FAULT(lck_futex_probe_err, alive);
      /*< dist-cutoff-end */
      /* A free answer restarts the schedule's interval from the base, so the
       * confirmation is prompt; a held one leaves it as it is, and the next
       * probe of the unchanged generation goes away after it. */
      if (alive == MDBX_RESULT_FALSE)
        backoff = 0;
      probe_at = osal_monotime() + osal_16dot16_to_monotime(LCK_FUTEX_PROBE_BASE_16DOT16 << backoff);
      if (alive == MDBX_RESULT_FALSE) {
        probe_errors = 0;
        if (++free_probes >= 2) {
          /* The death is confirmed by two free probes of the same
           * generation, a base interval apart at least: steal. */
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
            backoff += 1 /* alive: the next probe of the unchanged generation goes away with the doubled interval */;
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
    /* The waiters flag is raised in the word before the sleep (see the file
     * header): a CAS of the value read above, which does not carry the flag
     * yet. The CAS fails when the word has changed meanwhile - released, or
     * taken over - or when another waiter raised the flag first: the loop
     * then goes round without a sleep and reads the word again, the schedule
     * unmoved. A flag found raised belongs to the word of the generation
     * observed - the release and every takeover write the word without it -
     * and is the same evidence as a CAS of our own. */
    uint64_t waited = owner;
    if (!(owner & LCK_FUTEX_WAITERS_FLAG)) {
      waited |= LCK_FUTEX_WAITERS_FLAG;
      if (!atomic_cas64(&ipc->owner, owner, waited))
        continue /* the word has changed: re-read it, no sleep */;
    }
    int wrc = osal_futex_wait(&ipc->owner.weak, waited, wait_ns, shared);
    /*> dist-cutoff-begin */
    /* The testing API's injection (tests/api.{h,c}, armed by
     * mdbx_tst_lck_inject_wait_err() alone): the next waits answer a chosen
     * error, for the three-strikes ladder below to be covered - no test can
     * fail the wait-on-address primitive from the outside
     * (https://github.com/Mithril-mine/libmdbx-devel/issues/733). */
    const uint32_t tst_left = atomic_load32(&env->tst_lck_inject.wait_left, mo_AcquireRelease);
    if (unlikely(tst_left)) {
      wrc = env->tst_lck_inject.wait_err;
      atomic_store32(&env->tst_lck_inject.wait_left, tst_left - 1, mo_Relaxed);
    }
    /* The wait primitive's fault-injection site (the probe-bus, dev builds
     * only): a test arms a chosen error here, for the three-strikes ladder
     * below to be covered - no test can fail the wait-on-address primitive
     * from the outside
     * (https://github.com/Mithril-mine/libmdbx-devel/issues/733). */
    MPROBE_FAULT(lck_futex_wait_err, wrc);
    /*< dist-cutoff-end */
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

/* The release of a word that is not the plain own generation: one with a
 * waiter's flag in it, or one that is no longer the own at all. The CAS is of
 * exactly the value just read - with or without the waiters flag - and never
 * a store: a word that is not ours is left as it is, and the failure is
 * reported (the callers panic) - a word stolen from a live holder is a
 * broken invariant, to be noticed rather than released once more. The flag
 * of the value the CAS replaces is all the release needs to know of the
 * waiters (see the file header). */
__cold static bool lck_futex_release_flagged(MDBX_env *env, osal_ipclock_t *ipc, const uint64_t my) {
  for (;;) {
    const uint64_t word = atomic_load64(&ipc->owner, mo_Relaxed);
    if (unlikely(lck_futex_word_generation(word) != my))
      return false /* not the owner: a bug, or a forked child's env, or the word was taken from us */;
    if (likely(atomic_cas64(&ipc->owner, word, 0))) {
      if (unlikely(word & LCK_FUTEX_WAITERS_FLAG))
        osal_futex_wake_all(&ipc->owner, lck_futex_shared(env));
      return true;
    }
    /* The word has changed under the read: a waiter raised the flag of this
     * generation (once - it is read with the flag now), or the word is no
     * longer ours (the next round answers). */
  }
}

/* Releases the word if it is the one this process holds, and wakes its
 * waiters when the flag says there are any.
 * Returns true when the word was ours and is free now. */
static bool lck_futex_release(MDBX_env *env, osal_ipclock_t *ipc) {
  const uint64_t my = lck_futex_generation(env);
  /* The common release: the word is the own generation with no waiter's flag
   * in it, and one CAS on the one location frees it (see the file header).
   * A waiter that raises the flag after this CAS finds the word free and
   * does not sleep; a waiter that raised it before makes the CAS fail, and
   * so does a word that is no longer ours - both go to the helper above.
   * The process-liveness byte is NOT released here (an unlock releases the
   * word only): it is held from the env's open to the close or the
   * process's death and serves the liveness probes of the other processes. */
  if (likely(atomic_cas64(&ipc->owner, my, 0)))
    return true;
  return lck_futex_release_flagged(env, ipc, my);
}

int osal_ipclock_unlock(MDBX_env *env, osal_ipclock_t *ipc) {
  return lck_ipclock_unlock_finish(env, lck_futex_release(env, ipc) ? MDBX_SUCCESS : EPERM);
}

__cold int osal_ipclock_failed(MDBX_env *env, osal_ipclock_t *ipc, const int err) {
  if (likely(err == EOWNERDEAD)) {
    /* We own the word (reclaimed from the dead owner): clean up after it. */
    const int rc = lck_ipclock_ownerdead_recover(env, ipc);
    /* The recovery failed: the word must not stay with us, or the next
     * acquirer waits for a holder that has none. It is released the way the
     * POSIX-2008 arm unlocks on a failed pthread_mutex_consistent(). */
    if (unlikely(MDBX_IS_ERROR(rc)))
      (void)lck_futex_release(env, ipc);
    return rc;
  }
  ERROR("mutex (un)lock failed, %s", mdbx_strerror(err));
  env_set_fatal_error(env);
  return err;
}

/* Frees the lock word while it is a leftover of this pid, and wakes its
 * waiters. The first round CASes `observed`, the value read before the
 * liveness probe, as every other site of the flavor CASes the exact value it
 * observed before its evidence (see the file header). A failed CAS means the
 * word has changed meanwhile - a waiter of another process raised its flag
 * on the leftover, between the read and the CAS - and the next round takes
 * the word as it is read then: the flag changes no stamp, and the stamp is
 * the evidence of the death, so no new probe is needed. At most two rounds
 * fail: the flag can be raised on a generation once, and no live process
 * writes the generation of a leftover, so a later failure is a takeover,
 * which the next round finds as another generation. `name` is the word's
 * name in the log. */
__cold static void lck_futex_heal_word(mdbx_atomic_uint64_t *word, uint64_t observed, const uint64_t my,
                                       const char *name) {
  for (;;) {
    if (unlikely(!lck_futex_is_leftover(observed, my)))
      return;
    if (likely(atomic_cas64(word, observed, 0))) {
      NOTICE("ipclock: healed the leftover %s word %u.%u of a dead predecessor", name,
             (uint32_t)(lck_futex_word_generation(observed) >> 32), (uint32_t)observed);
      osal_futex_wake_all(word, true) /* the waiters of the old value re-read the word */;
      return;
    }
    observed = atomic_load64(word, mo_Relaxed);
  }
}

/* The liveness probe of the heal: answers whether the process of the pid has
 * the database open, as lck_livepid_check() does. The heal takes it for an
 * argument, so that the testing API's entry point (lck_heal_raced_by_waiter()
 * below) can act between the heal's read of the lock words and their
 * release. */
typedef int (*lck_futex_liveness_probe)(MDBX_env *env, uint32_t pid);

/* Heals the leftovers of a crash that name this process' pid: frees the lock
 * words a dead predecessor left, as lck_init_flavor() does at the open. A
 * leftover is freed while it still names the pid with another stamp, whatever
 * a waiter raised on it meanwhile. File-local: its testing-API round after a
 * failed CAS is forced through lck_heal_raced_by_waiter() below, in no other
 * way - a waiter must raise its flag on the leftover between the heal's read
 * and its release. */
__cold static void lck_futex_heal_leftovers(MDBX_env *env, lck_futex_liveness_probe probe) {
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
  const int alive = probe(env, (uint32_t)my);
  if (alive != MDBX_RESULT_FALSE) {
    ERROR("ipclock: a leftover word names pid %u, but its liveness probe answered %d - left in place", (uint32_t)my,
          alive);
    return;
  }
  /* Each word is freed as it was read above or, when a waiter raised its
   * flag on it since, as it is read then (see the helper). */
  if (wrt_leftover)
    lck_futex_heal_word(&lck->wrt_lock.owner, wrt, my, "wlock");
  if (rdt_leftover)
    lck_futex_heal_word(&lck->rdt_lock.owner, rdt, my, "rlock");
}

/*> dist-cutoff-begin */
/* The FUTEX bodies of the testing API's flavor hooks' entry points
 * (lck_poke_wrt_owner(), lck_poke_rdt_owner() and lck_heal_raced_by_waiter(),
 * declared in src/lck.h). Dev-only: the only callers are the testing API
 * hooks, cut from the amalgamated sources. */

/* Plants a holder's liveness word into a lock object: the given pid with the
 * stamp zero, which no live process carries (the stamp is a non-zero nonce),
 * with the waiters flag optional - a waiter leaves it on the word when it
 * stops waiting without a wake, and a takeover must not depend on the flag's
 * absence. Shared by the write-txn and the reader-table pokes. The mirror of
 * the flag (MDBX_TST_LCK_WAITERS_FLAG of tests/api.h) is pinned to the
 * flavor's own by the STATIC_ASSERT of tests/api.c, which names it on every
 * flavor. */
static void lck_futex_tst_poke_word(mdbx_atomic_uint64_t *word, const uint32_t pid, const bool waiters) {
  atomic_store64(word, (uint64_t)pid | (waiters ? LCK_FUTEX_WAITERS_FLAG : 0), mo_Relaxed);
}

__cold int lck_poke_wrt_owner(MDBX_env *env, uint32_t pid, const bool waiters) {
  if (unlikely(!env) || unlikely(!env->lck_mmap.lck))
    return MDBX_EINVAL;
  lck_futex_tst_poke_word(&env->lck_mmap.lck->wrt_lock.owner, pid, waiters);
  return MDBX_SUCCESS;
}

__cold int lck_poke_rdt_owner(MDBX_env *env, uint32_t pid) {
  if (unlikely(!env) || unlikely(!env->lck_mmap.lck))
    return MDBX_EINVAL;
  /* The reader-table lock word, replaced with the same holder's word the
   * write-txn mutex gets: the acquisition it drives is the busy-ladders' one
   * of the same cold path. On this flavor the lock object IS the 64-bit owner
   * word - its size and the owner's offset at zero are pinned by the
   * STATIC_ASSERTs of this file - so the word is written through the object's
   * storage. */
  lck_futex_tst_poke_word((mdbx_atomic_uint64_t *)&env->lck_mmap.lck->rdt_lock, pid, false);
  return MDBX_SUCCESS;
}

/* The probe that plays the first waiter of another process on the leftover:
 * it arrives between the heal's read of the words and the release of them,
 * raises the waiters flag on the write-lock word by a CAS of the value just
 * read - the way an acquisition does before its first wait - and answers
 * "dead", as the real probe answers while the opener holds no liveness byte
 * of its own yet. */
__cold static int lck_futex_tst_racing_waiter_probe(MDBX_env *env, uint32_t pid) {
  (void)pid;
  mdbx_atomic_uint64_t *const word = &env->lck_mmap.lck->wrt_lock.owner;
  const uint64_t owner = atomic_load64(word, mo_Relaxed);
  (void)atomic_cas64(word, owner, owner | LCK_FUTEX_WAITERS_FLAG);
  return MDBX_RESULT_FALSE;
}

__cold int lck_heal_raced_by_waiter(MDBX_env *env) {
  if (unlikely(!env) || unlikely(!env->lck_mmap.lck))
    return MDBX_EINVAL;
  lck_futex_heal_leftovers(env, lck_futex_tst_racing_waiter_probe);
  return MDBX_SUCCESS;
}
/*< dist-cutoff-end */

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
  lck_futex_heal_leftovers(env, lck_livepid_check);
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
  return MDBX_SUCCESS;
}

int lck_ipclock_destroy(osal_ipclock_t *ipc) {
  /* There is nothing to destruct in a word-based mutex: the shared region is
   * drowned by lck_destroy() under the exclusive lock, and a leftover word of
   * the lck-less stub is meaningless. */
  atomic_store64(&ipc->owner, 0, mo_Relaxed);
  return MDBX_SUCCESS;
}

#endif /* MDBX_LOCKING == MDBX_LOCKING_FUTEX */

#endif /* !Windows LCK-implementation */
