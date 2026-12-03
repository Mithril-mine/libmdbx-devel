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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../test-env.h++"

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

// Two regressions of the FUTEX flavor's dead-owner detection (the
// process-liveness byte of the lck-file, taken at the environment's
// open, see src/lck-futex.c and lck_livepid_check()). Both are FUTEX-only: on the
// other flavors the underlying defects do not exist (the kernel releases
// the SYSV semaphores, the POSIX-2008 robust mutexes are kernel-marked),
// and a green run here would not be evidence for the flavor these tests
// were written for.
//
// `resurrected_child_writes_while_parent_waits`: the liveness state
//    must survive fork()+mdbx_env_resurrect_after_fork(). The parent
//    opens the environment and commits a write transaction (establishing
//    the process' liveness state) before the fork; the child
//    resurrects the environment in place and holds the write lock for a
//    while; the parent starts its own write transaction during that hold.
//    The child's commit must pass, and the parent must acquire the lock
//    strictly after the child's commit - a steal from the live child
//    would let the parent in early and end with the two-writers
//    corruption (the
//    [#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562)
//    assert). The first revision of the flavor failed exactly here: its
//    cached "the byte is held" flag was inherited by the child, the
//    child's actual file lock was not, and the parent's probe read the
//    free byte as a confirmed death ~12 ms into the child's hold.
//
// `stale_word_of_reused_pid_is_reclaimed`: a word left by a dead
//    predecessor whose pid the kernel re-used (the current pid with a
//    foreign generation stamp, planted by mdbx_tst_lck_poke_wrt_owner())
//    must be reclaimed by the acquisition through the EOWNERDEAD
//    recovery - the first revision recovered without writing the word
//    and spun forever.
//

namespace {

constexpr const char *kDb = "fork-resurrect-lock.db";

/* The child's hold, long enough for any 10ms-based probing scheme to run
 * many times over (and for the parent's begin to pile up behind the lock),
 * but well within the watchdog budgets. */
constexpr unsigned hold_millis = 200;

long now_millis() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

/// The EINTR-restarting waitpid (tests/AGENTS.md section 10): a signal-interrupted wait must
/// not surface as a false test failure.
pid_t xwaitpid(const pid_t pid, int *const status, const int flags) {
  pid_t got;
  do
    got = waitpid(pid, status, flags);
  while (got < 0 && errno == EINTR);
  return got;
}

} // namespace

TEST(fork_resurrect_lock, resurrected_child_writes_while_parent_waits) {
  const int locking = mdbx_tst_config_locking_scheme();
  if (locking != MDBX_TST_LOCKING_FUTEX)
    GTEST_SKIP() << "SKIPPED: the dead-owner regression is FUTEX-flavor specific";

  const env_files_guard files({kDb});

  MDBX_env *env = nullptr;
  env_handle_guard env_guard(&env);
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS)
      << "the parent must open (and thus take the liveness byte) before the fork";

  /* Establish the process' liveness state before the fork: on the
   * first revision of the flavor this set the cached "the byte is held"
   * flag whose inheritance was the defect. */
  MDBX_txn *warm = nullptr;
  txn_handle_guard warm_guard(&warm);
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &warm), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_txn_commit(warm), MDBX_SUCCESS);
  warm_guard.release();

  auto *choreo = static_cast<std::atomic<long> *>(
      mmap(nullptr, sizeof(long) * 3, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  ASSERT_NE(choreo, MAP_FAILED) << "mmap of the choreography page failed: " << errno;
  /* [0] = phase: 0 starting, 1 the child holds the lock, 2 committed;
   * [1] = the child's commit time; [2] = the parent's acquire time. */
  choreo[0].store(0, std::memory_order_release);
  choreo[1].store(0, std::memory_order_relaxed);
  choreo[2].store(0, std::memory_order_relaxed);

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";

  if (child == 0) {
    /* The child: resurrect (the pre-fix defect lived exactly here - the
     * cached liveness state survived the fork, the actual file lock
     * did not), take the write lock, hold it, commit. */
    if (mdbx_env_resurrect_after_fork(env) != MDBX_SUCCESS)
      _exit(2);
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
      _exit(3);
    choreo[0].store(1, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(hold_millis));
    const long committed_at = now_millis();
    if (mdbx_txn_commit(txn) != MDBX_SUCCESS) {
      mdbx_txn_abort(txn);
      _exit(4);
    }
    choreo[1].store(committed_at, std::memory_order_release);
    choreo[0].store(2, std::memory_order_release);
    mdbx_env_close(env);
    _exit(0);
  }

  /* The parent: wait for the child to be inside its write transaction
   * (bounded: a child dying between the fork and the lock-taking must
   * fail the test, not spin until the ctest timeout), then start the
   * competing write transaction - it must block until the child commits,
   * never acquire in the middle of the child's hold. */
  int status = 0;
  const auto phase_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_running_on_valgrind() ? 10 * 42 : 10);
  while (choreo[0].load(std::memory_order_acquire) == 0) {
    const pid_t got = xwaitpid(child, &status, WNOHANG);
    if (got == child) {
      ASSERT_FALSE(WIFEXITED(status) && WEXITSTATUS(status) == 2) << "the resurrect in the child failed";
      FAIL() << "the child died before taking the lock, status " << status;
    }
    if (std::chrono::steady_clock::now() >= phase_deadline) {
      kill(child, SIGKILL);
      waitpid(child, &status, 0);
      FAIL() << "the child never took the lock within the deadline";
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_EQ(choreo[0].load(std::memory_order_acquire), 1) << "the child must be holding the lock";

  MDBX_txn *txn = nullptr;
  txn_handle_guard txn_guard(&txn);
  const int begin_rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
  ASSERT_EQ(begin_rc, MDBX_SUCCESS) << "the parent's write transaction must succeed after the child's commit";
  const long acquired_at = now_millis();
  choreo[2].store(acquired_at, std::memory_order_release);
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  txn_guard.release();

  ASSERT_EQ(xwaitpid(child, &status, 0), child) << "waitpid failed";
  ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
      << "the child must survive its commit (a steal from the live child ends with the #562 assert), status " << status;

  /* The strict ordering: the parent could acquire only after the child's
   * commit. The defective revision let the parent in ~12 ms into the
   * child's 200 ms hold. */
  const long committed_at = choreo[1].load(std::memory_order_acquire);
  ASSERT_GT(committed_at, 0) << "the child's commit timestamp is missing";
  EXPECT_GE(acquired_at, committed_at)
      << "the parent acquired the write lock before the child's commit - the live child's word was stolen";

  mdbx_env_close(env);
  env_guard.release();
  munmap(choreo, sizeof(long) * 3);
}

TEST(fork_resurrect_lock, stale_word_of_reused_pid_is_reclaimed) {
  const int locking = mdbx_tst_config_locking_scheme();
  if (locking != MDBX_TST_LOCKING_FUTEX)
    GTEST_SKIP() << "SKIPPED: the dead-owner regression is FUTEX-flavor specific";

  const env_files_guard files({kDb});

  MDBX_env *env = nullptr;
  env_handle_guard env_guard(&env);
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  /* Plant the leftover of a dead predecessor whose pid the kernel has
   * re-used for this process: the current pid with a foreign generation
   * stamp - exactly what mdbx_tst_lck_poke_wrt_owner() plants. The stamp
   * is the proof of the predecessor's death (it cannot repeat while the
   * process lives), so the acquisition must reclaim the word through the
   * EOWNERDEAD recovery and proceed. The pre-fix code recovered without
   * writing the word and spun here forever: the same word was read,
   * "recovered" and re-read every turn. The ctest timeout is the watchdog
   * of this case (a spin fails it, not hangs the suite). */
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env), MDBX_SUCCESS);

  MDBX_txn *txn = nullptr;
  txn_handle_guard txn_guard(&txn);
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS)
      << "the acquisition must reclaim the stale word and proceed, not spin on it";
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  txn_guard.release();

  /* The reclaimed word must be a plain unlocked zero afterwards: the next
   * acquisition takes the uncontended path. */
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env), MDBX_SUCCESS);
  MDBX_txn *again = nullptr;
  txn_handle_guard again_guard(&again);
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &again), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_txn_commit(again), MDBX_SUCCESS);
  again_guard.release();
}
