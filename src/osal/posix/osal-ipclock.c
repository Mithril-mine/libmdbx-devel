/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// https://en.wikipedia.org/wiki/Operating_system_abstraction_layer
/// \file osal-ipclock.c (POSIX part) — the owner of a process-shared mutex: all
/// that the MDBX_LOCKING_POSIX2001 flavor has to know about the insides of the
/// C libraries, which are glibc, musl and bionic for now. Neither the layout of
/// a mutex nor the type of a thread id leaves this file: its two functions are
/// declared in src/lck.h.
///
/// These mutexes are not robust: a mutex stays held after the death of its
/// owner. But the C library writes the id of the owner's thread into the mutex,
/// and that is enough for the one who waits to take it from a dead owner. The
/// proof is the lemma `@anchor:nonrobust-mutex-takeover`
/// (docs/engineering/libmdbx-invariants/lemma-nonrobust-mutex-takeover.md):
///
///  1. The wait is cut into portions, 2.5 ms at first and 640 ms at most. A
///     release wakes the waiter as usual; when a portion ends by itself, the
///     waiter looks at the owner. A lock without a contention, and a wait
///     shorter than the first portion, cost nothing of that.
///  2. The owner is alive while it is a thread of a process which works with the
///     DB: of this one, or of another one that holds its liveness byte of the
///     lck-file (lck_livepid_set()). Everything unclear - a refused call, a
///     process that is not visible from here - means alive. With musl there is
///     nothing to find out: the kernel itself marks the mutex of a dead owner.
///  3. A live process may be without its liveness byte, for a moment or for
///     longer, when it closes another descriptor of the lck-file and the file
///     locks are the classic ones. But it holds the byte of its pid in the
///     data-file as well, and never loses both at once (lck_destroy()). So both
///     files are asked, the second one only while there still is a thread with
///     such an id: a zombie, or a stranger that was given the same id, or the
///     live owner.
///  4. The owner is looked at once more, and the lock is taken over, by one
///     rescuer at a time, among all the threads of all the processes
///     (lck_rescue_begin()), and no process joins the others meanwhile
///     (lck_await_rescuer()). So the same id does not come into the mutex anew
///     between the look and the takeover. A mutex left by a dead owner stays as
///     it is: nobody can lock it, and nobody but a rescuer can free it. And an
///     owner that has just released the mutex and closed the DB is not able to
///     come back and lock it again.
///  5. The takeover is a CAS which replaces the id of the dead by the own one,
///     and the usual unlock works after it. In musl the id is the lock itself,
///     and a held mutex is linked to a list of its owner: there the mutex is
///     freed by the CAS and locked in the usual way.
///
/// What is left:
///  - The owner has died inside of the lock or the unlock, when the mutex is
///    already or still held, but carries no id (glibc and bionic, a few
///    instructions): there is nobody to ask about, and the lock is waited for
///    until all the processes close the DB.
///  - The id of the dead owner was given to a new thread of a process that
///    works with the DB, before anybody came for the lock: it is waited for
///    until that thread ends.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "../posix/private.h"

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001

/* The first portion of a wait and the longest one; each next is twice as long. */
#define IPCLOCK_WAIT_FIRST_US 2500u
#define IPCLOCK_WAIT_LONGEST_US 640000u

/* How many looks in a row find a held mutex without an owner, before that is
 * reported: from 3 up to 8 seconds. */
#define IPCLOCK_NAMELESS_LOOKS 12

/* Where the C library keeps the kind of a mutex and the thread id of its owner,
 * in 32-bit words. The kind is the one of our mutexes: error-checking,
 * process-shared, neither robust nor with the priority inheritance. A mutex of
 * another kind - the stub of an environment without a lck-file, or a region
 * made by a build with other mutexes - is left to the C library alone.
 * All of it is private to the libraries, hence it is proven at every open on a
 * mutex made for that, see ipclock_selfcheck() in src/lck-posix.c. */
static const struct {
  uint32_t kind_word, kind_mask, kind;
  uint32_t owner_word, owner_shift, owner_mask;
  bool owner_is_lock /* the id is the lock itself */;
} mutex_layout =
#if defined(__BIONIC__)
    /* libc/bionic/pthread_mutex.cpp: the 16-bit state with the kind in it, then the owner,
     * which has 32 bits in a 64-bit process and 16 bits in a 32-bit one. */
    {0,
     0xFFFC,
     PTHREAD_MUTEX_ERRORCHECK << 14 | 1 << 13,
     sizeof(pthread_mutex_t) > 4,
     sizeof(pthread_mutex_t) > 4 ? 0 : 16,
     sizeof(pthread_mutex_t) > 4 ? UINT32_MAX : 0xFFFF,
     false};
#elif defined(__linux__) && defined(__GLIBC__)
    /* struct __pthread_mutex_s; 128 is the bit of a process-shared mutex */
    {offsetof(pthread_mutex_t, __data.__kind) / 4,
     UINT32_MAX,
     PTHREAD_MUTEX_ERRORCHECK | 128,
     offsetof(pthread_mutex_t, __data.__owner) / 4,
     0,
     UINT32_MAX,
     false};
#elif defined(__linux__)
    /* musl: _m_type and _m_lock. When the owner dies, the kernel replaces its id
     * by the bit MUTEX_OWNER_DIED. */
    {0, UINT32_MAX, PTHREAD_MUTEX_ERRORCHECK | 128, 1, 0, 0x7FFFFFFF, true};
#else
    /* Not known: no mutex is of this kind, so neither the check nor the recovery is done. */
    {0, 0, 1, 0, 0, 0, false};
#endif

/* FUTEX_OWNER_DIED of the kernel: no thread has such an id. */
#define MUTEX_OWNER_DIED UINT32_C(0x40000000)

static inline mdbx_atomic_uint32_t *mutex_word(const osal_ipclock_t *ipc, const size_t n) {
  return (mdbx_atomic_uint32_t *)(uintptr_t)ipc + n;
}

static inline bool mutex_is_known(const osal_ipclock_t *ipc) {
  return (atomic_load32(mutex_word(ipc, mutex_layout.kind_word), mo_Relaxed) & mutex_layout.kind_mask) ==
         mutex_layout.kind;
}

static inline uint32_t mutex_owner_of(const uint32_t word) {
  return (word >> mutex_layout.owner_shift) & mutex_layout.owner_mask;
}

/* The thread id of the owner, zero when there is none, or MUTEX_OWNER_DIED. */
static inline uint32_t mutex_owner(const osal_ipclock_t *ipc) {
  return mutex_owner_of(atomic_load32(mutex_word(ipc, mutex_layout.owner_word), mo_AcquireRelease));
}

/* The id of the calling thread: the one which the C library writes into a mutex. */
static uint32_t mutex_self(void) {
#if defined(__BIONIC__)
  return (uint32_t)gettid();
#elif defined(PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP)
  /* glibc knows the id, but gettid() is a system call there. A mutex on the
   * stack shows it several times faster, and is right in a forked child too. */
  osal_ipclock_t probe = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP;
  pthread_mutex_trylock(&probe);
  const uint32_t self = mutex_owner(&probe);
  pthread_mutex_unlock(&probe);
  return self;
#elif defined(SYS_gettid)
  return (uint32_t)syscall(SYS_gettid);
#else
  return 0;
#endif
}

/* Asks the kernel about a thread of the process: MDBX_SUCCESS when there is such
 * a thread, ESRCH when there is none, otherwise there is no answer. */
static int thread_probe(const uint32_t pid, const uint32_t tid) {
#if defined(SYS_tgkill)
  return (syscall(SYS_tgkill, (pid_t)pid, (pid_t)tid, 0) == 0) ? MDBX_SUCCESS : errno;
#else
  (void)pid;
  (void)tid;
  return ENOSYS;
#endif /* SYS_tgkill */
}

bool osal_ipclock_owned(const osal_ipclock_t *ipc, const bool by_process) {
  int forced = 0;
  /* The tests force the answer: a positive code switches the check off, a
   * negative one plays a lock captured by another thread as well. */
  MPROBE_FAULT(ipclock_owned, forced);
  if (unlikely(forced))
    return forced > 0;
  if (unlikely(!mutex_is_known(ipc)))
    return true;
  const uint32_t owner = mutex_owner(ipc), self = mutex_self();
  if (likely(owner == self) || (by_process && owner && thread_probe((uint32_t)osal_getpid(), owner) != ESRCH))
    return true;
  if (owner)
    ERROR("the lock is held by the thread %u, while this one is %u", owner, self);
  return false;
}

/* Waits for the mutex no longer than the given time. A mutex of another kind is
 * waited for without a limit: its owner is not looked at, and with the priority
 * inheritance the timed lock works neither everywhere nor by every clock. */
static int mutex_lock_portion(osal_ipclock_t *ipc, const unsigned microseconds) {
  if (!mutex_is_known(ipc))
    return pthread_mutex_lock(ipc);
#if defined(_POSIX_TIMEOUTS) && _POSIX_TIMEOUTS > 0
#if (defined(__GLIBC__) && __GLIBC_PREREQ(2, 30) && defined(_GNU_SOURCE)) ||                                           \
    (defined(__ANDROID_API__) && __ANDROID_API__ >= 30)
#define mutex_lock_until(ipc, deadline) pthread_mutex_clocklock(ipc, CLOCK_MONOTONIC, deadline)
  const clockid_t clock = CLOCK_MONOTONIC;
#else
  /* Mostly the C library itself turns the deadline into an interval or into the
   * monotonic clock. But with glibc on x86 before 2.30, with a newer one when it is
   * used without _GNU_SOURCE, and with Android 7 and 8, a step of the wall clock
   * back stretches the portion by the size of the step. */
#define mutex_lock_until(ipc, deadline) pthread_mutex_timedlock(ipc, deadline)
  const clockid_t clock = CLOCK_REALTIME;
#endif
  struct timespec deadline;
  if (unlikely(clock_gettime(clock, &deadline) != 0))
    return errno;
  deadline.tv_nsec += microseconds * 1000l;
  if (deadline.tv_nsec >= 1000000000l) {
    deadline.tv_nsec -= 1000000000l;
    deadline.tv_sec += 1;
  }
  return mutex_lock_until(ipc, &deadline);
#else
  (void)microseconds;
  return ENOSYS /* not reached: no mutex is known on such a system */;
#endif /* _POSIX_TIMEOUTS */
}

/* Whether there is such a process or a thread at all; an unclear answer means there is. */
static bool pid_exists(const uint32_t id) { return kill((pid_t)id, 0) == 0 || errno != ESRCH; }

/* Whether the thread belongs to one of the other processes which work with the
 * DB, with a pid in the given range, by their bytes in the given file. */
static bool thread_attached(MDBX_env *env, const mdbx_filehandle_t fd, const uint32_t tid, uint32_t from, uint32_t to) {
  while (from < to) {
    uint32_t pid = 0;
    const int err = lck_livepid_lookup(fd, from, to, &pid);
    if (err == MDBX_RESULT_FALSE)
      return false;
    if (err != MDBX_RESULT_TRUE || !pid_exists(pid) /* the process of another pid-namespace */)
      return true /* unknown is not dead */;
    if (thread_probe(pid, tid) != ESRCH) {
      atomic_store32(&env->ipclock_owner_pid, pid, mo_Relaxed);
      return true;
    }
    /* The answer is any one of the processes, not the first one: both sides of it
     * are left. The recursion takes the shorter side, which bounds its depth. */
    if (pid - from < to - pid) {
      if (thread_attached(env, fd, tid, from, pid))
        return true;
      from = pid + 1;
    } else {
      if (thread_attached(env, fd, tid, pid + 1, to))
        return true;
      to = pid;
    }
  }
  return false;
}

/* One look at the owner, see the points 2 and 3 of the file header. */
static bool owner_is_dead(MDBX_env *env, const uint32_t owner) {
  if (mutex_layout.owner_is_lock)
    return owner == MUTEX_OWNER_DIED;
  /* Two ids of this process carry no lock, and were left by a dead one: the own
   * id, unless mutex_rescue() finds that the calling thread holds the lock, and
   * any id while the environment is being opened and has not got its liveness byte. */
  if (owner == mutex_self())
    return true;
  const int own = thread_probe(env->pid, owner);
  if (own != ESRCH)
    return own == MDBX_SUCCESS && !env->registered_livepid;
  /* The owner of a lock held for long is mostly where it was found before. */
  const uint32_t last = atomic_load32(&env->ipclock_owner_pid, mo_Relaxed);
  if (last && thread_probe(last, owner) != ESRCH && lck_livepid_check(env, last) != MDBX_RESULT_FALSE)
    return false;
  /* The order matters. A close takes the byte of the data-file back before it
   * drops the one of the lck-file, so who has missed the latter and asks about the
   * former after that, finds it. The other way round both could be missed. */
  return !thread_attached(env, env->lck_mmap.fd, owner, 1, LCK_RESCUE_BYTE) &&
         !(pid_exists(owner) && thread_attached(env, env->lazy_fd, owner, 1, LCK_RESCUE_BYTE));
}

/* Gives the mutex of the dead owner to the calling thread. Returns
 * MDBX_RESULT_TRUE when the mutex is freed, but somebody else has locked it. */
static int mutex_take(osal_ipclock_t *ipc, const uint32_t dead) {
  mdbx_atomic_uint32_t *const word = mutex_word(ipc, mutex_layout.owner_word);
  const uint32_t rename = (dead ^ mutex_self()) << mutex_layout.owner_shift;
  uint32_t seen;
  do {
    /* Beside the id the word may have the flags of the waiters, only they change. */
    seen = atomic_load32(word, mo_AcquireRelease);
    if (unlikely(mutex_owner_of(seen) != dead))
      return MDBX_BUSY;
  } while (!atomic_cas32(word, seen, mutex_layout.owner_is_lock ? 0 : seen ^ rename));
  return (mutex_layout.owner_is_lock && pthread_mutex_trylock(ipc) != 0) ? MDBX_RESULT_TRUE : MDBX_SUCCESS;
}

/* Takes the mutex from the owner if it is dead. Returns MDBX_SUCCESS or
 * MDBX_RESULT_TRUE as mutex_take() does, EDEADLK when the owner is the calling
 * thread itself, MDBX_BUSY when there is nothing to take or it is not the turn
 * of this rescuer, otherwise an error of the file locks. */
__cold static int mutex_rescue(MDBX_env *env, osal_ipclock_t *ipc) {
  const uint32_t owner = mutex_owner(ipc);
  if (owner == 0)
    return MDBX_BUSY;
  const bool own_id = owner == mutex_self();
  if (own_id && (mutex_layout.owner_is_lock ||
                 (env->basal_txn && env->basal_txn->owner == osal_thread_self() && ipc == &env->lck->wrt_lock)))
    return EDEADLK;
  if (!owner_is_dead(env, owner))
    return MDBX_BUSY;

  int rc = lck_rescue_begin(env);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  if (own_id && env->registered_livepid && osal_fileid_is_set(&env->lck_fileid) && rthc_sibling_find(env))
    /* The calling thread may hold the lock by another environment of the process
     * (MDBX_DBG_LEGACY_MULTIOPEN). But while this one is being opened, it has found
     * no other, and the one that has come since then is being opened as well. */
    rc = EDEADLK;
  else if (mutex_owner(ipc) == owner && owner_is_dead(env, owner)) {
    rc = mutex_take(ipc, owner);
    MPROBE_WATCH_IF(rc != MDBX_BUSY, ipclock_takeover, owner);
  } else
    rc = MDBX_BUSY;

  const int err = lck_rescue_end(env);
  if (likely(err == MDBX_SUCCESS))
    return rc;
  if (rc == MDBX_SUCCESS)
    pthread_mutex_unlock(ipc);
  return err;
}

__cold int osal_ipclock_check(MDBX_env *env, osal_ipclock_t *ipc, int rc, const bool dont_wait) {
  bool freed = false /* the lock of a dead owner is freed here, but was locked by somebody else */;
  unsigned nameless = 0;
  for (unsigned portion = IPCLOCK_WAIT_FIRST_US;;
       portion = (unsigned)min_unsigned(portion * 2, IPCLOCK_WAIT_LONGEST_US)) {
    switch (rc) {
    case MDBX_SUCCESS:
      if (likely(osal_ipclock_owned(ipc, false)))
        return freed ? EOWNERDEAD : MDBX_SUCCESS;
      /* The C library has let two threads in, and this one is not the owner. */
      MPROBE_WATCH(ipclock_false_capture, mutex_owner(ipc));
      break;
#if defined(__linux__) && !defined(__BIONIC__)
    case EOWNERDEAD:
      /* The region was made by a build with the robust mutexes, i.e. by
       * MDBX_LOCKING_POSIX2008: the kernel has seen the death. */
      rc = pthread_mutex_consistent(ipc);
      if (likely(rc == MDBX_SUCCESS))
        return EOWNERDEAD;
      pthread_mutex_unlock(ipc);
      return rc;
#endif /* the robust mutexes */
    case EBUSY:
    case ETIMEDOUT:
    case EDEADLK:
      break;
    default:
      return rc;
    }

    /* The first portion of a wait goes without a look at the owner: mostly it is
     * alive and releases the lock soon. */
    if (mutex_is_known(ipc) && (dont_wait || rc != EBUSY)) {
      const int err = mutex_rescue(env, ipc);
      switch (err) {
      case MDBX_SUCCESS:
        return EOWNERDEAD;
      case MDBX_RESULT_TRUE:
        freed = true;
        break;
      case MDBX_BUSY:
        break;
      case EDEADLK:
        return dont_wait ? MDBX_BUSY : EDEADLK;
      default:
        return err;
      }
      nameless = mutex_owner(ipc) ? 0 : nameless + 1;
      if (unlikely(nameless == IPCLOCK_NAMELESS_LOOKS)) {
        MPROBE_WATCH(ipclock_nameless, nameless);
        WARNING("%s", "a lock is held but has no owner: it has died inside of the C library, and the lock is "
                      "waited for until all processes close the DB");
      }
    } else if (rc == EDEADLK)
      return rc;

    if (dont_wait)
      return MDBX_BUSY;
    if (rc == EDEADLK)
      usleep(IPCLOCK_WAIT_FIRST_US) /* another rescuer is at work, and the wait below refuses the own id at once */;
    rc = mutex_lock_portion(ipc, portion);
  }
}

#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
