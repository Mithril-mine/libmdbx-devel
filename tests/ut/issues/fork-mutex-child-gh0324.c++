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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
/// \author Andrea Lanfranchi (https://github.com/AndreaLanfranchi)

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "mdbx.h"
#include <gtest/gtest.h>
/* The watchdogs below scale their budgets under Valgrind through the shared
 * mdbx_tst_scaled_wait_seconds() and mdbx_tst_running_on_valgrind() (test-env.h++). */
#include "../test-env.h++"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <pthread.h>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/324
// libmdbx registered only a child handler for fork(). When another thread held
// rthc_mutex (inside mdbx_env_open()/mdbx_env_close()) or globals.debug_lock
// (any log message) at the moment of fork(), the child inherited the mutex
// locked by a thread that does not exist there, and blocked forever in its next
// mdbx_env_open(), mdbx_env_close() or exit(). The fix holds both mutexes over
// fork() and reinitializes them in the child.
//
// One thread opens and closes an environment in a loop while the main thread
// forks; each child opens and closes its own environment and exits normally
// (exit() runs the library destructor). A child that has not finished within
// 15 seconds counts as hung and is killed; a child must also exit with status
// 0. The defect is timing-dependent, but without the fix most children hang.

namespace {

const char *const kParentDb = "issue324-parent.mdbx";

std::string child_db(pid_t pid) { return "issue324-child-" + std::to_string(pid) + ".mdbx"; }

enum step { before_open, in_open, in_close, in_delete, in_exit };
const char *const step_name[] = {"before mdbx_env_open()", "in mdbx_env_open()", "in mdbx_env_close()",
                                 "in mdbx_env_delete()", "in exit()"};

/* The raw C calls stay at every site of this unit: the churn runs in a
 * thread function, and every environment open/close/delete lives in a forked
 * child whose interplay with the fork handlers IS the scenario - the shapes
 * the managed classes cannot own (tests/AGENTS.md, "Hygiene and handles";
 * the issue #818 procedure). */
int open_close(const char *path, volatile int *where) {
  MDBX_env *env = nullptr;
  int rc = mdbx_env_create(&env);
  if (where)
    *where = in_open;
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, path, MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, 0644);
  if (where)
    *where = in_close;
  if (env) {
    const int err = mdbx_env_close(env);
    if (rc == MDBX_SUCCESS)
      rc = err;
  }
  return rc;
}

/* Stops the churn thread on every exit path. The database files are the
 * env_files_guard's job: the guard is declared before this owner, so the
 * thread is joined before the files are deleted. */
struct churn_guard {
  std::atomic<bool> stop{false};
  std::atomic<int> rc{MDBX_SUCCESS};
  std::thread thread;
  volatile int *where = nullptr;

  churn_guard() {
    void *const shared = mmap(nullptr, sizeof(int), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    where = (shared == MAP_FAILED) ? nullptr : static_cast<volatile int *>(shared);
    thread = std::thread([this] {
      while (!stop.load()) {
        const int err = open_close(kParentDb, nullptr);
        if (err != MDBX_SUCCESS) {
          rc.store(err);
          break;
        }
      }
    });
  }
  /* Stops the thread and returns its result, so that an open/close that is
   * still in flight cannot fail after the result is checked. */
  int finish() {
    stop.store(true);
    if (thread.joinable())
      thread.join();
    return rc.load();
  }
  ~churn_guard() {
    finish();
    if (where)
      munmap(const_cast<int *>(where), sizeof(int));
  }
};

/* Waits up to 15 seconds for the child, scaled to 15*42 under Valgrind (in
 * line with the ctest timeouts' scaling), since even a plain env_open()
 * takes tens of seconds there under a loaded machine. Returns true and its
 * wait status when it exits, or kills it and returns false when it hangs. */
bool child_exits(pid_t pid, int &status) {
  if (mdbx_tst::waited_status_within(pid, &status, mdbx_tst_running_on_valgrind() ? 15 * 42 : 15))
    return true;
  kill(pid, SIGKILL);
  mdbx_tst::waited_status(pid, &status);
  return false;
}

} // namespace

TEST(fork_mutex_child_gh0324, fork_while_another_thread_opens_and_closes) {
  const env_files_guard guard({kParentDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  churn_guard churn;
  ASSERT_NE(churn.where, nullptr) << "mmap() failed";

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  int forks = 0;
  int outside_kills = 0, trap_kills = 0;
  for (; forks < 50 && std::chrono::steady_clock::now() < deadline; ++forks) {
    *churn.where = before_open;
    fflush(nullptr);
    const pid_t pid = fork();
    ASSERT_GE(pid, 0) << "fork() failed";
    if (pid == 0) {
      const std::string db = child_db(getpid());
      const int rc = open_close(db.c_str(), churn.where);
      *churn.where = in_delete;
      mdbx_env_delete(db.c_str(), MDBX_ENV_JUST_DELETE);
      *churn.where = in_exit;
      /* _exit(), not exit(): the child inherits the parent's in-flight
       * allocations (the churn thread is inside open/close at the fork, that
       * overlap is the essence of the issue https://github.com/Mithril-mine/libmdbx-devel/issues/324 regression), and
       * LSan in the child reports those unreachable-inherited blocks as leaks, overriding the exit status. The
       * exit-path interplay with the rthc machinery is exercised by fork_while_a_logger_joins_a_thread via its reader
       * thread, not by the child's atexit here. */
      _exit(rc == MDBX_SUCCESS ? 0 : 1);
    }
    int status = 0;
    const bool exited = child_exits(pid, status);
    mdbx_env_delete(child_db(pid).c_str(), MDBX_ENV_JUST_DELETE);
    ASSERT_TRUE(exited) << "fork " << forks + 1 << ": the child hung " << step_name[*churn.where];
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) {
      /* Nothing in libmdbx or this test sends SIGKILL to a child, so it was
       * killed from outside, e.g. by the macOS memory-pressure (jetsam)
       * killer on a loaded CI runner. Such a kill tells nothing about the
       * defect being tested, since a hung child is caught by the watchdog
       * above, so retry this fork instead of failing the scenario. */
      ++outside_kills;
      ASSERT_LT(outside_kills, 4) << "fork " << forks + 1 << ": children killed from outside too many times";
      --forks;
      continue;
    }
    if (WIFSIGNALED(status) && (WTERMSIG(status) == SIGILL || WTERMSIG(status) == SIGTRAP)) {
      /* macOS 26 (Tahoe): a forked child of a multithreaded parent dies
       * sporadically by the libSystem's intentional lock-traps - the os
       * locks and malloc zones are not fork-safe in Tahoe and libmdbx
       * cannot reinitialize them (see gh0329 and the references there).
       * Such a death is outside the issue https://github.com/Mithril-mine/libmdbx-devel/issues/324 contract: the
       * watchdog and the exit statuses catch the hang and the MDBX_BUSY/abort. Retry the fork a few times, loudly. */
      ++trap_kills;
      ASSERT_LT(trap_kills, 4) << "fork " << forks + 1 << ": the child died by "
                               << (WTERMSIG(status) == SIGILL ? "SIGILL" : "SIGTRAP") << " too many times";
      --forks;
      continue;
    }
    ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
        << "fork " << forks + 1 << ": the child failed, wait status 0x" << std::hex << status
        << (WIFSIGNALED(status) ? (std::string(" (killed by ") +
                                   (WTERMSIG(status) == SIGILL    ? "SIGILL"
                                    : WTERMSIG(status) == SIGTRAP ? "SIGTRAP"
                                    : WTERMSIG(status) == SIGABRT ? "SIGABRT"
                                    : WTERMSIG(status) == SIGSEGV ? "SIGSEGV"
                                    : WTERMSIG(status) == SIGBUS  ? "SIGBUS"
                                                                  : "unknown signal") +
                                   ")")
                                : std::string());
    usleep(1000);
  }
  EXPECT_GT(forks, 0);
  EXPECT_EQ(churn.finish(), MDBX_SUCCESS) << "the open/close thread failed";
}

namespace {

const char *const kJoinDb = "issue324-join.mdbx";
const char *const kJoinNewDb = "issue324-join-new.mdbx";

/* State of the scenario in the child process, shared with the logger and the atfork handler. */
std::atomic<bool> logger_armed{false}, fork_now{false}, fork_started{false}, reader_may_exit{false};
std::thread *reader_to_join = nullptr;

/* Registered after libmdbx's handler, so it runs before it: libmdbx's prepare handler follows at once. */
void note_fork_started() { fork_started.store(true); }

bool wait_for(const std::atomic<bool> &flag) {
  for (int i = 0; i < 5000 && !flag.load(); ++i)
    usleep(1000);
  return flag.load();
}

/* Runs under debug_lock: lets another thread fork, then joins a thread whose exit (rthc_thread_dtor) needs
 * rthc_mutex. A fork handler that waits for debug_lock while holding rthc_mutex deadlocks with it. */
void joining_logger(MDBX_log_level_t, const char *, int, const char *, va_list) MDBX_CXX17_NOEXCEPT {
  if (!logger_armed.exchange(false))
    return;
  fork_now.store(true);
  /* no overlap with the fork: return without joining, the reader stays joinable and the scenario fails */
  if (!wait_for(fork_started))
    return;
  usleep(100 * 1000); /* the fork is now in libmdbx's prepare handler */
  reader_may_exit.store(true);
  reader_to_join->join();
}

/* The scenario, in a child process without other threads; returns its exit status. */
/* join_scenario() runs in the forked child: the raw calls stay, as the
 * unit-wide reason above states. */
int join_scenario() {
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS || mdbx_env_open(env, kJoinDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS)
    return 10;
  /* a thread that used libmdbx: its exit runs rthc_thread_dtor(), which takes rthc_mutex */
  std::atomic<bool> reader_done{false}, reader_ok{false};
  std::thread reader([&] {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) == MDBX_SUCCESS)
      reader_ok.store(mdbx_txn_abort(txn) == MDBX_SUCCESS);
    reader_done.store(true);
    while (!reader_may_exit.load())
      usleep(1000);
  });
  if (!wait_for(reader_done) || !reader_ok.load()) {
    reader_may_exit.store(true);
    reader.join();
    return 11;
  }
  reader_to_join = &reader;
  if (pthread_atfork(note_fork_started, nullptr, nullptr) != 0 ||
      mdbx_setup_debug(MDBX_LOG_NOTICE, MDBX_DBG_DONTCHANGE, joining_logger) < 0) {
    reader_may_exit.store(true);
    reader.join();
    return 12;
  }

  std::atomic<int> forked_status{-1};
  std::thread forker([&] {
    if (!wait_for(fork_now))
      return;
    const pid_t pid = fork();
    if (pid == 0)
      _exit(0);
    int status = -1;
    if (pid > 0)
      mdbx_tst::waited_status(pid, &status);
    forked_status.store(status);
  });
  logger_armed.store(true);
  /* The stub file is smaller than a page and is not a database, so opening
   * it logs a long "read meta[...]" ERROR through debug_log_va() from this
   * thread. The ERROR level is always compiled in, so the logger fires in
   * every build configuration, while the routine open-time messages of a
   * fresh database are compiled out of release builds entirely. */
  {
    static const char stub[] = "not a database stub";
    FILE *file = fopen(kJoinNewDb, "wb");
    if (!file || fwrite(stub, 1, sizeof(stub) - 1, file) != sizeof(stub) - 1 || fclose(file) != 0)
      return 15;
  }
  MDBX_env *fresh = nullptr;
  /* a created env must be closed regardless of the open outcome, or a
   * failed open leaks the whole env with its structures */
  if (mdbx_env_create(&fresh) == MDBX_SUCCESS) {
    mdbx_env_open(fresh, kJoinNewDb, MDBX_NOSUBDIR, 0644);
    mdbx_env_close(fresh);
  }
  forker.join();
  if (reader.joinable()) { /* the logger did not run, or the fork did not start in time */
    reader_may_exit.store(true);
    reader.join();
    return 13;
  }
  mdbx_env_close(env);
  return (forked_status.load() == 0) ? 0 : 14;
}

} // namespace

/* The fork handler must not wait for debug_lock while it holds rthc_mutex: a logger callback (which runs under
 * debug_lock) joins a thread that used libmdbx, whose exit needs rthc_mutex, while a third thread forks. Run in a
 * child process, which counts as deadlocked after 15 seconds. */
TEST(fork_mutex_child_gh0324, fork_while_a_logger_joins_a_thread) {
  const env_files_guard guard({kJoinDb, kJoinNewDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  fflush(nullptr);
  const pid_t pid = fork();
  ASSERT_GE(pid, 0) << "fork() failed";
  if (pid == 0)
    _exit(join_scenario());
  int status = 0;
  const bool exited = child_exits(pid, status);
  ASSERT_TRUE(exited) << "deadlock: a fork() waited for debug_lock while holding rthc_mutex, which the exit of a "
                         "thread joined by a logger needs";
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
      << "the scenario failed, wait status 0x" << std::hex << status;
}
