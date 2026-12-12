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

#include "mdbx.h++"
/* The child-wait budgets below scale through the shared mdbx_tst_scaled_wait_seconds()
 * (tests/ut/test-env.h++), whose Valgrind detection is a runtime function -
 * no valgrind.h macros leak into this translation unit.
 */
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../test-env.h++"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/328
// The locking auto-selection picked POSIX shared semaphores (MDBX_LOCKING_POSIX1988)
// on FreeBSD and the other platforms without usable process-shared mutexes instead
// of System V IPC. POSIX1988 cannot detect a dead lock owner: when a process was
// killed while it held the write lock, the writers of every other process that kept
// the database open waited forever (MDBX_TXN_TRY returned MDBX_BUSY forever). The fix
// restores System V IPC there, which recovers at once.
//
// A child process opens the database, takes the write lock and is killed with
// SIGKILL, while this process keeps the database open. This process must then get
// the write lock within 5 seconds and commit. The test runs where the locking can
// recover a dead owner (POSIX2008 robust mutexes, System V IPC), and where the
// auto-selection picked POSIX1988 outside Solaris/SVR4 and Haiku, i.e. the defect
// itself. It skips for POSIX2001 and for POSIX1988 chosen on purpose (an explicit
// build option, or the Solaris/SVR4 and Haiku defaults): neither can recover a dead
// owner by design.

namespace {

const char *const kDb = "issue328.mdbx";

/* The MDBX_LOCKING value from the build options: "AUTO=2008", "5", ... */
std::string locking_config() {
  const std::string options = mdbx_build.options ? mdbx_build.options : "";
  const auto at = options.find("LOCKING=");
  if (at == std::string::npos)
    return std::string();
  return options.substr(at + 8, options.find(' ', at) - at - 8);
}

bool posix1988_by_design() {
  struct utsname name;
  return uname(&name) == 0 && (strcmp(name.sysname, "SunOS") == 0 || strcmp(name.sysname, "Haiku") == 0);
}

/* Deletes the database files before the test and on every exit path. */
struct db_guard {
  db_guard() { mdbx_env_delete(kDb, MDBX_ENV_JUST_DELETE); }
  ~db_guard() { mdbx_env_delete(kDb, MDBX_ENV_JUST_DELETE); }
};

int open_env(mdbx::env_managed &env) {
  const auto open = [&] {
    /* MDBX_ACCEDE lets the library pick MDBX_WRITEMAP where it requires it (OpenBSD) */
    env = mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().write_file_io().lazy_weak_tail(), true);
  };
  return mdbx_tst_rc_of(open);
}

/* The child: opens the database, takes the write lock, reports and waits to be killed. */
[[noreturn]] void holder(int report_fd) {
  mdbx::env_managed env;
  int rc = open_env(env);
  /* a forked child before _exit(): the begin stays a C call over the handle,
   * an exception here would not exit with the code */
  MDBX_txn *txn = nullptr;
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn);
  (void)!write(report_fd, &rc, sizeof(rc));
  if (rc != MDBX_SUCCESS)
    _exit(1);
  for (;;)
    pause();
}

} // namespace

TEST(killed_writer_recovery_gh0328, killed_writer_does_not_block_other_processes) {
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const std::string locking = locking_config();
  const bool recovers = locking == "AUTO=2008" || locking == "2008" || locking == "AUTO=5" || locking == "5" ||
                        /* The FUTEX flavor reclaims a dead writer's word through the budgeted
                         * two-probe evidence of a MDBX_TXN_TRY loop (src/lck-futex.c). */
                        locking == "AUTO=6" || locking == "6";
  const bool auto_posix1988 = locking == "AUTO=1988" && !posix1988_by_design();
  if (!recovers && !auto_posix1988) {
    GTEST_SKIP() << "LOCKING=" << locking << " cannot recover a dead lock owner by design";
  }

  db_guard files;
  mdbx::env_managed env; /* closed before the files are deleted */
  /* The lock holder in a forked child: it reports over the pipe when the
   * write lock is taken, and dies by our SIGKILL for the recovery part. The
   * reaper is declared after the pipe's owner, so the child is killed and
   * reaped before the pipe ends are closed, on every exit path. */
  mdbx_tst::pipes_guard<1> report_pipe;
  ASSERT_TRUE(report_pipe.make()) << "pipe() failed";
  const pid_t child = fork();
  mdbx_tst::child_guard child_reaper(child);
  /* The child's branch stands before the parent's check: the forked child
   * runs this code too, and the check would fail there and let the child
   * return from the test instead of holding the lock (holder() never
   * returns). The reaper is inert for the child's own zero and for a failed
   * fork. */
  if (child == 0) {
    mdbx_tst::drop_fd(report_pipe.ends[0][0]);
    holder(report_pipe.ends[0][1]);
  }
  ASSERT_GT(child, 0) << "fork() failed";
  mdbx_tst::drop_fd(report_pipe.ends[0][1]);

  /* this process keeps the database open while the child holds and loses the write lock */
  ASSERT_EQ(open_env(env), MDBX_SUCCESS);
  struct pollfd report = {report_pipe.ends[0][0], POLLIN, 0};
  ASSERT_EQ(poll(&report, 1, int(mdbx_tst_scaled_wait_seconds(10) * 1000)), 1)
      << "the child did not report within its budget";
  int child_rc = -1;
  ASSERT_EQ(read(report_pipe.ends[0][0], &child_rc, sizeof(child_rc)), static_cast<ssize_t>(sizeof(child_rc)));
  ASSERT_EQ(child_rc, MDBX_SUCCESS) << "the child could not take the write lock";
  /* the verified kill: the child must die by SIGKILL, then the reaper is disarmed */
  kill(child, SIGKILL);
  int child_status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(child, &child_status) && WIFSIGNALED(child_status) &&
              WTERMSIG(child_status) == SIGKILL)
      << "the child did not die by SIGKILL";
  child_reaper.release();

  int rc = MDBX_BUSY;
  mdbx::txn_managed txn;
  const auto recovery_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(5));
  while (rc == MDBX_BUSY && std::chrono::steady_clock::now() < recovery_deadline) {
    rc = mdbx_tst_rc_of([&] { txn = env.start_write(true); });
    if (rc == MDBX_BUSY)
      usleep(100000);
  }
  ASSERT_EQ(rc, MDBX_SUCCESS) << "the write lock of the killed process was not recovered within its budget, locking "
                              << locking << ": " << mdbx_strerror(rc);

  MDBX_dbi dbi = 0;
  rc = mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi);
  if (rc == MDBX_SUCCESS) {
    MDBX_val key = {const_cast<char *>("key"), 3}, data = {const_cast<char *>("value"), 5};
    rc = mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT);
  }
  if (rc == MDBX_SUCCESS)
    rc = mdbx_tst_rc_of([&] { txn.commit(); });
  else
    ASSERT_NO_THROW(txn.abort());
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
}
