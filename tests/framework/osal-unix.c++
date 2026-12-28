/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "handshake-journal.h++"
#include "test.h++"

#if !IS_WINDOWS

#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/sem.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* The pthread_barrier is missing on the platforms below - the stub provides
 * it (the barrier is used at runtime by the POSIX-2001/2008 flavor). */
#if defined(__APPLE__) || (defined(__ANDROID_API__) && __ANDROID_API__ < 24)
#include "stub/pthread_barrier.c"
#endif /* Apple || old Android */

MDBX_MAYBE_UNUSED static inline int atomic_decrement(std::atomic_int *p) { return std::atomic_fetch_sub(p, 1) - 1; }

#ifndef __ANDROID_API__
static int ipc;
static pid_t ipc_overlord_pid;
static void ipc_remove(void) {
  if (ipc_overlord_pid == getpid())
    semctl(ipc, 0, IPC_RMID, nullptr);
}
#endif /* !__ANDROID_API__ */

/* The actor barrier/events plumbing in shared memory. One layout carries all
 * the flavors: the SysV one uses no shared struct at all (a SysV semaphore
 * set instead), the POSIX-2001/2008 one uses the barrier/mutex/cond-events,
 * the POSIX-1988 one - the countdown/sema barrier and the sem-events. Which
 * member is live is decided at runtime from the flavor of the linked
 * library (read through the testing API), identically in the overlord and
 * every actor process. */
union shared_event_t {
  pthread_cond_t cond;
  sem_t sem;
};
struct shared_t {
  pthread_barrier_t barrier;
  pthread_mutex_t mutex;
  std::atomic_int countdown;
  sem_t sema;
  size_t count;
  std::atomic<size_t> ready;
  shared_event_t events[1];
};
static shared_t *shared;

void osal_wait4barrier(void) {
  const int flavor = mdbx_tst_config_locking_scheme();
  handshake_journal::emitf("barrier:enter", "flavor=%d", flavor);
  if (flavor == MDBX_TST_LOCKING_SYSV) {
#ifndef __ANDROID_API__
    struct sembuf op;
    op.sem_num = 0;
    op.sem_op = -1;
    op.sem_flg = IPC_NOWAIT;
    const int rc_dec = semop(ipc, &op, 1);
    const int err_dec = rc_dec ? errno : 0;
    handshake_journal::emit("barrier:semop-dec", rc_dec ? "rc=error" : "rc=ok");
    if (rc_dec)
      failure_perror("semop(dec)", err_dec);
    op.sem_op = 0;
    op.sem_flg = 0;
    const int rc_wait = semop(ipc, &op, 1);
    const int err_wait = rc_wait ? errno : 0;
    handshake_journal::emit("barrier:semop-wait", rc_wait ? "rc=error" : "rc=ok");
    if (rc_wait)
      failure_perror("semop(wait)", err_wait);
#else
    failure("osal_wait4barrier: the SysV flavor is unavailable on Android");
#endif /* !__ANDROID_API__ */
  } else if (flavor == MDBX_TST_LOCKING_POSIX2001 || flavor == MDBX_TST_LOCKING_POSIX2008 ||
             flavor == MDBX_TST_LOCKING_FUTEX) {
    assert(shared != nullptr && shared != MAP_FAILED);
    int err = pthread_barrier_wait(&shared->barrier);
    handshake_journal::emitf("barrier:pthread-wait", "rc=%s",
                             err == PTHREAD_BARRIER_SERIAL_THREAD ? "serial"
                             : (err == 0)                         ? "ok"
                                                                  : "error");
    if (err != 0 && err != PTHREAD_BARRIER_SERIAL_THREAD)
      failure_perror("pthread_barrier_wait(shared)", err);
  } else if (flavor == MDBX_TST_LOCKING_POSIX1988) {
    assert(shared != nullptr && shared != MAP_FAILED);
    const int left = atomic_decrement(&shared->countdown);
    int err = (left > 0 && sem_wait(&shared->sema)) ? errno : 0;
    handshake_journal::emitf("barrier:decrement", "left=%d wait=%s", left,
                             (left > 0) ? (err ? "error" : "ok") : "skip");
    if (err != 0)
      failure_perror("sem_wait(shared)", err);
    const int posted = sem_post(&shared->sema);
    const int err_post = posted ? errno : 0;
    handshake_journal::emit("barrier:sem-post", posted ? "rc=error" : "rc=ok");
    if (posted)
      failure_perror("sem_post(shared)", err_post);
  } else {
    failure("osal_wait4barrier: unsupported locking flavor %d", flavor);
  }

  if (flavor != MDBX_TST_LOCKING_SYSV) {
    /* Report readiness to the overlord (which does NOT participate in the
     * barrier anymore): exactly `need` actors bump this counter, one per actor,
     * so `shared->ready == need` is the "everyone is at the start line" point. */
    assert(shared != nullptr && shared != MAP_FAILED);
    const size_t arrived = shared->ready.fetch_add(1, std::memory_order_release) + 1;
    handshake_journal::emitf("ready:post", "arrived=%zu", arrived);
  }
}

/* Wait until all `need` actors have passed the start barrier, bounded by the
 * --timeout deadline (chrono::infinite() = wait forever). Returns false if the
 * deadline passed first, true when everyone is ready. */
bool osal_wait4ready(size_t need, uint64_t deadline_fixedpoint) {
  const int flavor = mdbx_tst_config_locking_scheme();
  handshake_journal::emitf("ready:enter", "need=%zu flavor=%d deadline=%s", need, flavor,
                           (deadline_fixedpoint != chrono::infinite().fixedpoint) ? "bounded" : "infinite");
  if (flavor == MDBX_TST_LOCKING_SYSV) {
#ifndef __ANDROID_API__
    /* SysV IPC has no shared struct: the barrier semaphore (#0) is initialized
     * to `need` and every actor decrements it (with IPC_NOWAIT) before waiting,
     * so its value reaches exactly 0 once ALL actors have arrived. */
    (void)need;
    while (true) {
      int value = semctl(ipc, 0, GETVAL);
      const int err = value < 0 ? errno : 0;
      if (value < 0) {
        handshake_journal::emitf("ready:semctl-fail", "err=%d", err);
        failure_perror("semctl(GETVAL)", err);
      }
      if (value == 0) {
        handshake_journal::emit("ready:done", "value=0");
        return true;
      }
      if (chrono::now_monotonic().fixedpoint >= deadline_fixedpoint) {
        handshake_journal::emitf("ready:deadline-out", "value=%d", value);
        return false;
      }
      osal_udelay(10000);
    }
#else
    failure("osal_wait4ready: the SysV flavor is unavailable on Android");
#endif /* !__ANDROID_API__ */
  }
  assert(shared != nullptr && shared != MAP_FAILED);
  while (shared->ready.load(std::memory_order_acquire) < need) {
    if (chrono::now_monotonic().fixedpoint >= deadline_fixedpoint) {
      handshake_journal::emitf("ready:deadline-out", "ready=%zu need=%zu",
                               shared->ready.load(std::memory_order_acquire), need);
      return false;
    }
    osal_udelay(10000);
  }
  handshake_journal::emitf("ready:done", "ready=%zu need=%zu", shared->ready.load(std::memory_order_acquire), need);
  return true;
}

void osal_setup(const std::vector<actor_config> &actors) {
  const int flavor = mdbx_tst_config_locking_scheme();
  if (flavor == MDBX_TST_LOCKING_SYSV) {
#ifndef __ANDROID_API__
    if (ipc_overlord_pid)
      failure("ipc already created by %ld pid", (long)ipc_overlord_pid);
    ipc_overlord_pid = getpid();
#ifndef SEM_A
#define SEM_A S_IRUSR
#endif
#ifndef SEM_R
#define SEM_R S_IWUSR
#endif
    ipc = semget(IPC_PRIVATE, actors.size() + 2, IPC_CREAT | SEM_A | SEM_R);
    if (ipc < 0)
      failure_perror("semget(IPC_PRIVATE, shared_sems)", errno);
    if (atexit(ipc_remove))
      failure_perror("atexit(ipc_remove)", errno);
    if (semctl(ipc, 0, SETVAL, (int)actors.size()))
      failure_perror("semctl(SETVAL.0, shared_sems)", errno);
    for (size_t i = 1; i < actors.size() + 2; ++i)
      if (semctl(ipc, i, SETVAL, 1))
        failure_perror("semctl(SETVAL.N, shared_sems)", errno);
#else
    failure("osal_setup: the SysV flavor is unavailable on Android");
#endif /* !__ANDROID_API__ */
  } else {
    assert(shared == nullptr);
    shared =
        (shared_t *)mmap(nullptr, sizeof(shared_t) + actors.size() * sizeof(shared->events[0]), PROT_READ | PROT_WRITE,
                         MAP_SHARED | MAP_ANONYMOUS
#ifdef MAP_HASSEMAPHORE
                             | MAP_HASSEMAPHORE
#endif
                         ,
                         -1, 0);
    if (MAP_FAILED == (void *)shared)
      failure_perror("mmap(shared)", errno);

    shared->count = actors.size() + 1;
    shared->ready = 0;

    if (flavor == MDBX_TST_LOCKING_POSIX2001 || flavor == MDBX_TST_LOCKING_POSIX2008 ||
        flavor == MDBX_TST_LOCKING_FUTEX) {
      pthread_barrierattr_t barrierattr;
      int err = pthread_barrierattr_init(&barrierattr);
      if (err)
        failure_perror("pthread_barrierattr_init()", err);
      err = pthread_barrierattr_setpshared(&barrierattr, PTHREAD_PROCESS_SHARED);
      if (err)
        failure_perror("pthread_barrierattr_setpshared()", err);

      err = pthread_barrier_init(&shared->barrier, &barrierattr, unsigned(actors.size()));
      if (err)
        failure_perror("pthread_barrier_init(shared)", err);
      pthread_barrierattr_destroy(&barrierattr);

      pthread_mutexattr_t mutexattr;
      err = pthread_mutexattr_init(&mutexattr);
      if (err)
        failure_perror("pthread_mutexattr_init()", err);
      err = pthread_mutexattr_setpshared(&mutexattr, PTHREAD_PROCESS_SHARED);
      if (err)
        failure_perror("pthread_mutexattr_setpshared()", err);

      pthread_condattr_t condattr;
      err = pthread_condattr_init(&condattr);
      if (err)
        failure_perror("pthread_condattr_init()", err);
      err = pthread_condattr_setpshared(&condattr, PTHREAD_PROCESS_SHARED);
      if (err)
        failure_perror("pthread_condattr_setpshared()", err);

      err = pthread_mutex_init(&shared->mutex, &mutexattr);
      if (err)
        failure_perror("pthread_mutex_init(shared)", err);

      for (size_t i = 0; i < shared->count; ++i) {
        pthread_cond_t *event = &shared->events[i].cond;
        err = pthread_cond_init(event, &condattr);
        if (err)
          failure_perror("pthread_cond_init(shared)", err);
        log_trace("osal_setup: event(shared pthread_cond) %" PRIuPTR " -> %p", i, (void *)event);
      }
      pthread_condattr_destroy(&condattr);
      pthread_mutexattr_destroy(&mutexattr);
    } else if (flavor == MDBX_TST_LOCKING_POSIX1988) {
      /* Apple deprecates the unnamed POSIX semaphores (sem_init); the leg is
       * dead there in practice (the flavor resolves to the robust mutexes or
       * the SysV semaphores), so the deprecation is silenced locally. */
#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
      shared->countdown = unsigned(actors.size());
      if (sem_init(&shared->sema, true, 1))
        failure_perror("sem_init(shared.barrier)", errno);
      for (size_t i = 0; i < shared->count; ++i) {
        sem_t *event = &shared->events[i].sem;
        if (sem_init(event, true, 0))
          failure_perror("sem_init(shared.event)", errno);
        log_trace("osal_setup: event(shared sem_init) %" PRIuPTR " -> %p", i, (void *)event);
      }
#if defined(__APPLE__)
#pragma clang diagnostic pop
#endif
    } else {
      failure("osal_setup: unsupported locking flavor %d", flavor);
    }
  }
}

void osal_broadcast(unsigned id) {
  log_trace("osal_broadcast: event %u", id);
  const int flavor = mdbx_tst_config_locking_scheme();
  if (flavor == MDBX_TST_LOCKING_SYSV) {
#ifndef __ANDROID_API__
    if (semctl(ipc, id + 1, SETVAL, 0))
      failure_perror("semctl(SETVAL)", errno);
#else
    failure("osal_broadcast: the SysV flavor is unavailable on Android");
#endif /* !__ANDROID_API__ */
  } else {
    assert(shared != nullptr && shared != MAP_FAILED);
    if (id >= shared->count)
      failure("osal_broadcast: id > limit");
    if (flavor == MDBX_TST_LOCKING_POSIX2001 || flavor == MDBX_TST_LOCKING_POSIX2008 ||
        flavor == MDBX_TST_LOCKING_FUTEX) {
      int err = pthread_cond_broadcast(&shared->events[id].cond);
      if (err)
        failure_perror("pthread_cond_broadcast(shared)", err);
    } else if (flavor == MDBX_TST_LOCKING_POSIX1988) {
      if (sem_post(&shared->events[id].sem))
        failure_perror("sem_post(shared)", errno);
    } else {
      failure("osal_broadcast: unsupported locking flavor %d", flavor);
    }
  }
}

int osal_waitfor(unsigned id) {
  log_trace("osal_waitfor: event %u", id);
  int rc;
  const int flavor = mdbx_tst_config_locking_scheme();
  if (flavor == MDBX_TST_LOCKING_SYSV) {
#ifndef __ANDROID_API__
    struct sembuf op;
    memset(&op, 0, sizeof(op));
    op.sem_num = (short)(id + 1);
    rc = semop(ipc, &op, 1) ? errno : MDBX_SUCCESS;
#else
    failure("osal_waitfor: the SysV flavor is unavailable on Android");
#endif /* !__ANDROID_API__ */
  } else {
    assert(shared != nullptr && shared != MAP_FAILED);
    if (id >= shared->count)
      failure("osal_waitfor: id > limit");

    if (flavor == MDBX_TST_LOCKING_POSIX2001 || flavor == MDBX_TST_LOCKING_POSIX2008 ||
        flavor == MDBX_TST_LOCKING_FUTEX) {
      rc = pthread_mutex_lock(&shared->mutex);
      if (rc != 0)
        failure_perror("pthread_mutex_lock(shared)", rc);

      rc = pthread_cond_wait(&shared->events[id].cond, &shared->mutex);
      if (rc && rc != EINTR)
        failure_perror("pthread_cond_wait(shared)", rc);

      rc = pthread_mutex_unlock(&shared->mutex);
      if (rc != 0)
        failure_perror("pthread_mutex_unlock(shared)", rc);
    } else if (flavor == MDBX_TST_LOCKING_POSIX1988) {
      rc = sem_wait(&shared->events[id].sem) ? errno : 0;
      if (rc == 0 && sem_post(&shared->events[id].sem))
        failure_perror("sem_post(shared)", errno);
    } else {
      failure("osal_waitfor: unsupported locking flavor %d", flavor);
      rc = 0;
    }
  }

  return (rc == 0) ? true : false;
}

//-----------------------------------------------------------------------------

const std::string actor_config::osal_serialize(simple_checksum &checksum) const {
  (void)checksum;
  /* not used in workload, but just for testing */
  return "unix.fork";
}

bool actor_config::osal_deserialize(const char *str, const char *end, simple_checksum &checksum) {
  (void)checksum;
  /* not used in workload, but just for testing */
  return strncmp(str, "unix.fork", 9) == 0 && str + 9 == end;
}

//-----------------------------------------------------------------------------

static pid_t overlord_pid;

static std::atomic_int sigusr1_head, sigusr2_head;
static void handler_SIGUSR(int signum) {
  switch (signum) {
  case SIGUSR1:
    ++sigusr1_head;
    return;
  case SIGUSR2:
    ++sigusr2_head;
    return;
  default:
    abort();
  }
}

bool osal_multiactor_mode(void) { return overlord_pid != 0; }

bool osal_progress_push(bool active) {
  if (overlord_pid) {
    if (kill(overlord_pid, active ? SIGUSR1 : SIGUSR2))
      failure_perror("osal_progress_push: kill(overload)", errno);
    return true;
  }

  return false;
}

//-----------------------------------------------------------------------------

static std::unordered_map<pid_t, actor_status> children;
static std::mutex children_mutex;

static bool children_empty(void) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return children.empty();
}

static void children_store(mdbx_pid_t pid, actor_status status) {
  std::lock_guard<std::mutex> lock(children_mutex);
  children[pid] = status;
}

static actor_status children_at(mdbx_pid_t pid) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return children.at(pid);
}

static std::vector<std::pair<pid_t, actor_status>> children_snapshot(void) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return std::vector<std::pair<pid_t, actor_status>>(children.begin(), children.end());
}

static void children_mark_killed(mdbx_pid_t pid) {
  std::lock_guard<std::mutex> lock(children_mutex);
  auto it = children.find(pid);
  if (it != children.end())
    it->second = as_killed;
}

static std::atomic_int sigalarm_head;
static void handler_SIGCHLD(int signum) {
  if (signum == SIGALRM)
    ++sigalarm_head;
}

static std::atomic_int sigbreak;
static void handler_SIGBREAK(int signum) {
  (void)signum;
  ++sigbreak;
}

bool osal_termination_requested(void) { return sigbreak.load(std::memory_order_acquire) != 0; }

int osal_delay(unsigned seconds) {
  /* Use nanosleep() instead of sleep(): the latter is implemented via the
   * process-wide ITIMER_REAL/SIGALRM on macOS/BSD, which would clash with the
   * alarm()-based blocking timeout of osal_actor_poll() and could stall the
   * --timeout watchdog thread indefinitely. nanosleep() is per-thread and
   * only depends on a signal being delivered to actually return early. */
  struct timespec ts;
  ts.tv_sec = seconds;
  ts.tv_nsec = 0;
  return nanosleep(&ts, &ts) ? errno : 0;
}

int osal_actor_start(const actor_config &config, mdbx_pid_t &pid) {
  static sigset_t mask;
  if (children_empty()) {
    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler_SIGBREAK;
    sigaction(SIGTERM, &act, nullptr);
    sigaction(SIGHUP, &act, nullptr);
    sigaction(SIGINT, &act, nullptr);
    sigaction(SIGQUIT, &act, nullptr);
#ifdef SIGXCPU
    sigaction(SIGXCPU, &act, nullptr);
#endif
#ifdef SIGXFSZ
    sigaction(SIGXFSZ, &act, nullptr);
#endif
    act.sa_handler = handler_SIGCHLD;
    sigaction(SIGCHLD, &act, nullptr);
    sigaction(SIGALRM, &act, nullptr);
    act.sa_handler = handler_SIGUSR;
    sigaction(SIGUSR1, &act, nullptr);
    sigaction(SIGUSR2, &act, nullptr);

    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGUSR1);
    sigaddset(&mask, SIGUSR2);
    sigprocmask(SIG_UNBLOCK, &mask, nullptr);
  }

  /* The forker's own pid, for the child's parent-liveness probe of
   * arm_parent_death_signal(): after the parent's death getppid() never
   * returns it again (the orphan is reparented), so the comparison cannot
   * false-fire while the parent lives. */
  const mdbx_pid_t self_pid = getpid();
  pid = fork();

  if (pid == 0) {
    /* Die with the parent - the external-kill leg of
     * issue https://github.com/Mithril-mine/libmdbx-devel/issues/1249: the
     * mechanism, the signal pick and the platform residual live at the
     * helper (tests/support/parent-death.h++, arm_parent_death_signal), the
     * invariant at tests/AGENTS.md,
     * `@anchor:framework-parent-death-cascade`. */
    arm_parent_death_signal(self_pid);
    /* The forked child inherits the overlord's open journal file: forget it,
     * so the child's own rows land in its own journal named by its own pid. */
    handshake_journal::reset_for_child();
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    /* Put the actor into its OWN process group so that killing -pid also
     * SIGKILLs every descendant it forks (deep fork.read/fork.write children),
     * preventing orphaned grandchildren from outliving the run and holding the
     * DB lock after a hard deadline/failfast abort. The overlord uses
     * waitpid(-1), which is independent of process groups, so this is safe. */
    setpgid(0, 0);
    overlord_pid = getppid();
    handshake_journal::emitf("thunk:fork-child", "#%u.%u", config.actor_id, config.space_id);
    const bool result = test_execute(config);
    exit(result ? EXIT_SUCCESS : EXIT_FAILURE);
  }

  if (pid < 0)
    return errno;

  log_trace("osal_actor_start: fork pid %ld for %u", (long)pid, config.actor_id);
  children_store(pid, as_running);
  handshake_journal::emitf("spawn:actor", "#%u.%u pid=%ld", config.actor_id, config.space_id, (long)pid);
  return 0;
}

actor_status osal_actor_info(const mdbx_pid_t pid) { return children_at(pid); }

/* Waits for the running actors until the deadline, arming each poll with the
 * true remainder: a per-phase value would either sum across the children or,
 * once spent, leave the later children unwaited. The remainder is rounded up
 * (alarm() arms whole seconds), so a bound may overrun by less than a second
 * but never expires one poll early; an expired deadline returns at once
 * (the subtraction would wrap in the unsigned fixedpoint). */
static void wait_actors_until(const chrono::time &deadline) {
  for (auto &pair : children_snapshot()) {
    if (pair.second > as_running)
      continue;
    mdbx_tst_osal_yield();
    const chrono::time now = chrono::now_monotonic();
    if (now.fixedpoint >= deadline.fixedpoint)
      return;
    chrono::time left;
    left.fixedpoint = deadline.fixedpoint - now.fixedpoint;
    mdbx_pid_t pid = 0;
    osal_actor_poll(pid, left.seconds() + (left.fractional ? 1 : 0));
    if (!pid)
      return;
  }
}

void osal_killall_actors(void) {
  /* The INT/TERM phases are the graceful drain: an actor notices the signal
   * at its next op boundary (should_continue() checks
   * osal_termination_requested()) and unwinds through the normal path, so
   * its RAII env close runs and the last close drowns the SysV semaphore
   * set. The signal goes to the actor's whole process group: a fork.* actor
   * shares its open file descriptions with the forked child, so a lock taken
   * by the actor (say, the writer's exclusive byte) survives the actor's
   * death while the child lives - and until that lock is gone, every other
   * actor's close skips the drowning. The copy and fork.* workloads observe
   * the request at their own boundaries (a bounded copy pass, the fork's
   * waitpid loop); SIGKILL below remains for an actor that is stuck inside
   * an operation or gone
   * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/693).
   * One absolute bound covers the whole drain - wait_actors_until() arms
   * each poll with the true remainder.
   * The drain exists on the failfast path: when the overlord itself has been
   * signalled, its poll returns EINTR and the run is being torn down through
   * failure() anyway - with sigbreak set the polls return immediately and
   * the phases collapse into the hard kill. */
  chrono::time deadline;
  deadline.fixedpoint = chrono::now_monotonic().fixedpoint + chrono::from_seconds(3).fixedpoint;

  for (auto &pair : children_snapshot()) {
    if (pair.second > as_running)
      continue;
    kill(pair.first, SIGINT);
    kill(-pair.first, SIGINT);
  }

  wait_actors_until(deadline);
  for (auto &pair : children_snapshot()) {
    if (pair.second > as_running)
      continue;
    mdbx_tst_osal_yield();
    kill(pair.first, SIGTERM);
    kill(-pair.first, SIGTERM);
  }

  wait_actors_until(deadline);
  for (auto &pair : children_snapshot()) {
    if (pair.second > as_running)
      continue;
    kill(pair.first, SIGKILL);
    /* Each actor is the leader of its own process group (see
     * osal_actor_start), so killing -pid takes down every descendant it
     * forked, leaving no orphaned deep-fork grandchildren behind. */
    kill(-pair.first, SIGKILL);
    children_mark_killed(pair.first);
  }
}

/* Hard-kill without the graceful INT/TERM escalation and without reaping
 * (no children_store/rehash). Used by the --timeout watchdog: the run is
 * already past its deadline and the graceful phases would race the main
 * thread's own poll loop over the `children` map. */
void osal_killall_actors_immediate(void) {
  for (auto &pair : children_snapshot()) {
    kill(pair.first, SIGKILL);
    kill(-pair.first, SIGKILL);
  }
}

/* Plain pid list (no statuses). Used by the --timeout watchdog to keep a
 * PRIVATE copy of the actor pids refreshed BEFORE the deadline, so its
 * post-deadline kill touches no shared static state that main() may have
 * destroyed on exit. */
std::vector<mdbx_pid_t> osal_actor_pids(void) {
  std::vector<mdbx_pid_t> result;
  for (auto &pair : children_snapshot())
    result.push_back(pair.first);
  return result;
}

const char *signal_name(const int sig) {
  if (sig == SIGHUP)
    return "HUP";
  if (sig == SIGINT)
    return "INT";
  if (sig == SIGQUIT)
    return "QUIT";
  if (sig == SIGILL)
    return "ILL";
  if (sig == SIGTRAP)
    return "TRAP";
  if (sig == SIGABRT)
    return "ABRT";
  if (sig == SIGBUS)
    return "BUS";
  if (sig == SIGKILL)
    return "KILL";
  if (sig == SIGUSR1)
    return "USR1";
  if (sig == SIGSEGV)
    return "SEGV";
  if (sig == SIGUSR2)
    return "USR2";
  if (sig == SIGPIPE)
    return "PIPE";
  if (sig == SIGALRM)
    return "ALRM";
  if (sig == SIGTERM)
    return "TERM";
  if (sig == SIGCHLD)
    return "CHLD";
  if (sig == SIGCONT)
    return "CONT";
  if (sig == SIGSTOP)
    return "STOP";
#ifdef SIGPOLL
  if (sig == SIGPOLL)
    return "POLL";
#endif
#ifdef SIGFPE
  if (sig == SIGFPE)
    return "FPE";
#endif
#ifdef SIGEMT
  if (sig == SIGEMT)
    return "EMT";
#endif
#ifdef SIGSTKFLT
  if (sig == SIGSTKFLT)
    return "STKFLT";
#endif
#ifdef SIGTSTP
  if (sig == SIGTSTP)
    return "TSTP";
#endif
#ifdef SIGTTIN
  if (sig == SIGTTIN)
    return "TTIN";
#endif
#ifdef SIGTTOU
  if (sig == SIGTTOU)
    return "TTOU";
#endif
#ifdef SIGURG
  if (sig == SIGURG)
    return "URG";
#endif
#ifdef SIGXCPU
  if (sig == SIGXCPU)
    return "XCPU";
#endif
#ifdef SIGXFSZ
  if (sig == SIGXFSZ)
    return "XFSZ";
#endif
#ifdef SIGVTALRM
  if (sig == SIGVTALRM)
    return "VTALRM";
#endif
#ifdef SIGPROF
  if (sig == SIGPROF)
    return "PROF";
#endif
#ifdef SIGWINCH
  if (sig == SIGWINCH)
    return "WINCH";
#endif
#ifdef SIGIO
  if (sig == SIGIO)
    return "IO";
#endif
#ifdef SIGPWR
  if (sig == SIGPWR)
    return "PWR";
#endif
#ifdef SIGSYS
  if (sig == SIGSYS)
    return "SYS";
#endif
  static char buf[32];
  snprintf(buf, sizeof(buf), "%u", sig);
  return buf;
}

int osal_actor_poll(mdbx_pid_t &pid, unsigned timeout) {
  static std::atomic_int sigalarm_tail;
  alarm(0) /* cancel prev timeout */;
  sigalarm_tail.store(sigalarm_head.load()) /* reset timeout flag */;

  int options = WNOHANG;
  if (timeout && !sigbreak) {
    alarm((timeout > INT_MAX) ? INT_MAX : timeout);
    options = 0;
  }

#ifdef WUNTRACED
  options |= WUNTRACED;
#endif
#ifdef WCONTINUED
  options |= WCONTINUED;
#endif

  pid = 0;
  while (sigalarm_tail == sigalarm_head) {
    int status;
    pid = waitpid(-1, &status, options);
    const int err = errno;

    if (pid > 0) {
      if (WIFEXITED(status))
        children_store(pid, (WEXITSTATUS(status) == EXIT_SUCCESS) ? as_successful : as_failed);
      else if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
#ifdef WCOREDUMP
        if (WCOREDUMP(status))
          children_store(pid, as_coredump);
        else
#endif /* WCOREDUMP */
          switch (sig) {
          case SIGABRT:
          case SIGBUS:
          case SIGFPE:
          case SIGILL:
          case SIGSEGV:
            log_notice("child pid %lu %s by SIG%s", (long)pid, "terminated", signal_name(sig));
            children_store(pid, as_coredump);
            break;
          default:
            log_notice("child pid %lu %s by SIG%s", (long)pid, "killed", signal_name(sig));
            children_store(pid, as_killed);
          }
      } else if (WIFSTOPPED(status))
        children_store(pid, as_debugging);
      else if (WIFCONTINUED(status))
        children_store(pid, as_running);
      else {
        assert(false);
      }
      handshake_journal::emitf("poll:child", "pid=%ld exited=%d signaled=%d stopped=%d continued=%d", (long)pid,
                               WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                               WIFSIGNALED(status) ? WTERMSIG(status) : -1, WIFSTOPPED(status) ? WSTOPSIG(status) : -1,
                               WIFCONTINUED(status) ? 1 : 0);
      return 0;
    }

    static std::atomic_int sigusr1_tail, sigusr2_tail;
    if (sigusr1_tail != sigusr1_head) {
      sigusr1_tail.store(sigusr1_head.load());
      logging::progress_canary(true);
      if (pid < 0 && err == EINTR)
        continue;
    }
    if (sigusr2_tail != sigusr2_head) {
      sigusr2_tail.store(sigusr2_head.load());
      logging::progress_canary(false);
      if (pid < 0 && err == EINTR)
        continue;
    }

    if (pid == 0 || sigbreak)
      break;

    handshake_journal::emitf("poll:error", "err=%d", err);
    if (err != EINTR)
      return err;
  }
  /* waitpid() may have left a stale -1 in `pid` on EINTR when the loop exits
   * via the alarm/sigbreak condition; never report it as a child. */
  pid = 0;
  const int rc = sigbreak ? EINTR : 0 /* timeout */;
  handshake_journal::emitf("poll:timeout", "timeout=%u rc=%d", timeout, rc);
  return rc;
}

void osal_udelay(size_t us) {
  chrono::time until, now = chrono::now_monotonic();
  until.fixedpoint = now.fixedpoint + chrono::from_us(us).fixedpoint;
  struct timespec ts;

  static size_t threshold_us;
  if (threshold_us == 0) {
#if defined(_POSIX_CPUTIME) && _POSIX_CPUTIME > -1 && defined(CLOCK_PROCESS_CPUTIME_ID)
    if (clock_getres(CLOCK_PROCESS_CPUTIME_ID, &ts)) {
      int rc = errno;
      log_warning("clock_getres(CLOCK_PROCESS_CPUTIME_ID), failed errno %d", rc);
    }
#endif /* CLOCK_PROCESS_CPUTIME_ID */
    if (threshold_us == 0 && clock_getres(CLOCK_MONOTONIC, &ts)) {
      int rc = errno;
      failure_perror("clock_getres(CLOCK_MONOTONIC)", rc);
    }
    chrono::time threshold = chrono::from_timespec(ts);
    assert(threshold.seconds() == 0);

    threshold_us = chrono::fractional2us(threshold.fractional);
    if (threshold_us < 1000)
      threshold_us = 1000;
  }

  ts.tv_sec = ts.tv_nsec = 0;
  if (us > threshold_us) {
    ts.tv_sec = us / 1000000u;
    ts.tv_nsec = (us % 1000000u) * 1000u;
  }

  do {
    if (us > threshold_us) {
      if (nanosleep(&ts, &ts)) {
        const int rc = errno;
        /* EINTR is normal here: on macOS process-directed signals (SIGCHLD,
         * SIGALRM, SIGUSR1/2 progress canary) interrupt nanosleep frequently;
         * POSIX nanosleep() writes the REMAINING time back into ts, so just
         * continue the loop. Any other error is real. */
        if (rc != EINTR)
          failure_perror("nanosleep()", rc);
      }
      us = ts.tv_sec * 1000000u + ts.tv_nsec / 1000u;
    }
    cpu_relax();

    now = chrono::now_monotonic();
  } while (until.fixedpoint > now.fixedpoint);
}

bool osal_istty(int fd) { return isatty(fd) == 1; }

std::string osal_tempdir(void) {
  if (getenv("CI"))
    /* don't use tmpfs on CI to avoid lack of space and `/dev/shm` to avoid interference */
    return "./";

  const char *tempdir = getenv("TMPDIR");
  if (!tempdir)
    tempdir = getenv("TMP");
  if (!tempdir)
    tempdir = getenv("TEMPDIR");
  if (!tempdir)
    tempdir = getenv("TEMP");
  if (tempdir && *tempdir) {
    std::string dir(tempdir);
    if (dir.back() != '/')
      dir.append("/");
    return dir;
  }
  if (access("/dev/shm/", R_OK | W_OK | X_OK) == 0)
    return "/dev/shm/";
  return "";
}

#endif /* !Windows */
