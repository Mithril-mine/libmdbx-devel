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

/* issue https://github.com/Mithril-mine/libmdbx-devel/issues/891 - choice_fcntl() (src/lck-posix.c, the
 * OFD-locks builds) made the process's one-shot choice of the fcntl op-codes with an assert-then-write
 * body and no interlock: two threads' concurrent first opens of a database both passed the "not chosen
 * yet" check and entered the choice in parallel - the loser's assert fired (a MDBX_PANIC in a checked
 * build), and with the process's MDBX_DBG_LEGACY_MULTIOPEN changed between the entries the interleaved
 * writes could leave the op-codes mixed, breaking every later lock operation of the process.
 *
 * The fix packs the op-codes into one atomic word (0 = not chosen yet, the chosen triple in the byte
 * slots of the rest): an entrant computes its triple locally and publishes it by a single CAS of the
 * whole word - the first publisher wins, nobody waits, and a loser leaves the word as the winner
 * published it, while a chooser removed by a fork leaves it zero, for the next entrant to choose again.
 * No transient state exists, so no reader can take the two kinds' codes mixed and no child can inherit
 * a half-done choice.
 *
 * The unit pins the fix's both legs, each made deterministic by the testing API's one-shot delay of the
 * choice (mdbx_tst_lck_choice_delay()), which holds an entrant between the word's zero-load and the
 * publishing CAS:
 *   - concurrent_first_opens_survive_the_one_shot_choice: each attempt forks a child that arms the delay
 *     and races two threads' first opens of the same database, both under MDBX_DBG_LEGACY_MULTIOPEN,
 *     which lets the duplicate in-process opens cooperate and makes the choice take its classic leg, as
 *     in the issue's mixing scenario. On the unfixed assert-then-write code (with the consult added to
 *     it) the stalled thread's assert hits the racer's codes and the MDBX_PANIC kills the child (the
 *     parent reads the signal death as the failure); the fixed choice publishes one word and lets both
 *     opens succeed.
 *   - fork_inside_the_choice_window_the_childs_first_open_survives: the stage child arms the delay and
 *     starts its chooser thread, which is held inside the choice window; the stage child then forks a
 *     grandchild. The grandchild inherits the word equal to zero and no armed delay (the consult
 *     consumes it before the fork), so its own first open - its process's first one - must succeed
 *     within a budget that is a fraction of the armed delay: a child that waited for the chooser held
 *     in the window cannot fit into it, and on the transient-state code it would hang forever, for the
 *     chooser thread does not exist in it.
 * A keeper child holds the database open throughout: the racing opens take the cooperative leg against
 * its full-size lck-file, for two concurrent opens of a yet-uninitialized one can fail on the lck-file's
 * initialization race - a contention artifact of its own (the progress under such contention is the
 * gh0317 unit's subject), not the choice race of this issue.
 */
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <unistd.h>

#include <cerrno>
#include <chrono>

#include <atomic>
#include <thread>

#include <sys/wait.h>

namespace {

/* One attempt's child: arms the choice's one-shot delay and races two
 * threads' first opens of the same database. Exits 0 when both opens
 * succeeded, 1 otherwise; on the unfixed assert-then-write code a MDBX_PANIC
 * of choice_fcntl() aborts the child, and the parent reads its signal death
 * as the failure. The gtest asserts stay in the parent - the child talks
 * through its exit codes. */
[[noreturn]] void child_attempt(const char *const db, const unsigned delay_ms) {
  if (mdbx_tst_lck_choice_delay(delay_ms) != MDBX_SUCCESS)
    _exit(42) /* the parent's availability probe passed, so this cannot be */;
  MDBX_env *envs[2] = {nullptr, nullptr};
  for (auto &handle : envs) {
    if (mdbx_env_create(&handle) != MDBX_SUCCESS)
      _exit(3);
  }
  /* The handles are created before the gate, so the gate's release leaves
   * both threads only the open's way to the choice. */
  std::atomic<bool> go{false};
  std::atomic<int> rc0{0}, rc1{0};
  std::thread workers[2] = {std::thread([&]() {
                              while (!go.load(std::memory_order_relaxed))
                                std::this_thread::yield();
                              rc0.store(mdbx_env_open(envs[0], db, MDBX_NOSUBDIR, 0644), std::memory_order_relaxed);
                            }),
                            std::thread([&]() {
                              while (!go.load(std::memory_order_relaxed))
                                std::this_thread::yield();
                              rc1.store(mdbx_env_open(envs[1], db, MDBX_NOSUBDIR, 0644), std::memory_order_relaxed);
                            })};
  /* The releaser opens the gate and joins both workers on every exit path. */
  mdbx_tst::thread_releaser releaser(workers, go);
  releaser.release_and_join();
  int fail = 0;
  if (rc0.load(std::memory_order_relaxed) != MDBX_SUCCESS || rc1.load(std::memory_order_relaxed) != MDBX_SUCCESS)
    fail = 1;
  mdbx_env_close(envs[0]);
  mdbx_env_close(envs[1]);
  _exit(fail);
}

/* The keeper child: holds the database open until the parent's byte through
 * `go_fd`, so the racing opens of the attempts cooperate against its locks
 * and read a full-size lck-file instead of racing the creation. Reports 'k'
 * through `ack_fd` once open, 'f' on a failure. */
[[noreturn]] void child_keeper(const char *const db, const int ack_fd, const int go_fd) {
  MDBX_env *env = nullptr;
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
  const char report = (rc == MDBX_SUCCESS) ? 'k' : 'f';
  if (mdbx_tst::xwrite(ack_fd, &report, 1) != 1)
    _exit(6) /* the parent could not be told, nothing to keep then */;
  if (rc != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(7);
  }
  char byte = 0;
  (void)mdbx_tst::xread(go_fd, &byte, 1) /* blocks until the parent ends the attempts */;
  mdbx_env_close(env);
  _exit(0);
}

/* The keeper's fork-and-ack, shared by both legs: forks the keeper child
 * (child_keeper() above), drops the ends given away to it, and reads its 'k'
 * report. The pid belongs to this helper: the reaper is armed right after
 * the fork, so a keeper that died before reporting or failed its open is
 * killed and reaped here instead of staying a zombie with the pid lost to
 * the -1 return, and the reaper is released when the healthy keeper's pid
 * goes to the caller - the caller re-arms it where it waits the keeper's end
 * (release_and_reap_keeper() below). The caller owns the pipes. Returns the
 * keeper's pid, or -1 when anything went wrong - a failure is recorded for
 * every bad outcome, so the caller's own ASSERT sees it all the same. */
[[nodiscard]] pid_t fork_keeper_with_ack(const char *const db, int (&ack)[2], int (&release)[2]) {
  fflush(nullptr) /* no buffered records into the forked children */;
  const pid_t keeper = fork();
  if (keeper < 0) {
    ADD_FAILURE() << "keeper: fork";
    return -1;
  }
  if (keeper == 0) {
    /* A path that ends in _exit() drops its ends itself: no destructor runs
     * there, and the parent's two are not the keeper's
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(ack[0]);
    mdbx_tst::drop_fd(release[1]);
    child_keeper(db, ack[1], release[0]) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard reaper(keeper);
  mdbx_tst::drop_fd(ack[1]) /* given away to the keeper */;
  mdbx_tst::drop_fd(release[0]) /* given away to the keeper */;
  char report = '?';
  if (1 != mdbx_tst::xread(ack[0], &report, 1)) {
    ADD_FAILURE() << "the keeper died before reporting";
    return -1 /* the reaper kills and reaps the keeper */;
  }
  if (report != 'k') {
    ADD_FAILURE() << "the keeper's open failed";
    return -1 /* the reaper kills and reaps the keeper */;
  }
  reaper.release() /* the healthy keeper's pid goes to the caller */;
  return keeper;
}

/* The fork-in-window leg's stage child: the process whose chooser thread is
 * held inside the choice's window while the grandchild is forked and opens.
 * Returns the verdict for the parent (the gtest asserts stay there): 0 all
 * good, 4 the grandchild's fork failed, 5 the grandchild's first open did not
 * complete within its budget (it waited for the chooser held in the window,
 * or was forked before the chooser consumed the armed delay), 6 the
 * grandchild's first open failed, 7 the chooser thread's own open failed
 * (checked before the grandchild's outcome), 42 the armed delay was refused,
 * 3 an environment handle could not be created. */
int stage_body(const char *const db, const unsigned delay_ms, const unsigned settle_ms, const double child_budget) {
  if (mdbx_tst_lck_choice_delay(delay_ms) != MDBX_SUCCESS)
    return 42 /* the parent's availability probe passed, so this cannot be */;
  std::atomic<int> rc{0};
  /* The chooser thread owns its handle: the environment is created, opened
   * and closed inside the thread, so the forked grandchild inherits nothing
   * reachable to free - a fork copies the calling thread alone, and the
   * handle's pointer lives on this vanished thread's stack. */
  std::thread chooser([&]() {
    MDBX_env *env = nullptr;
    int own = mdbx_env_create(&env);
    if (own == MDBX_SUCCESS) {
      own = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
      mdbx_env_close(env);
    }
    rc.store(own, std::memory_order_relaxed);
  });
  /* The releaser joins the chooser on every exit path; its release flag is
   * not the chooser's loop condition - the thread ends by its own work. */
  std::atomic<bool> join_now{false};
  mdbx_tst::thread_releaser joiner(chooser, join_now);
  /* The settle (a quarter of the armed delay, see the caller) outlasts the
   * chooser's path into the choice by far, so the fork below lands while the
   * chooser is held inside the window: between the word's zero-load and the
   * publishing CAS, with the armed delay already consumed - the grandchild
   * inherits the unchosen zero and no delay of its own. */
  std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms));
  fflush(nullptr) /* no buffered records into the forked grandchild */;
  const pid_t grand = fork();
  if (grand < 0)
    return 4;
  if (grand == 0) {
    /* The grandchild: its own first open of the same database. It must
     * complete inside the window held by the armed delay - the choice of its
     * process waits for nobody, and the word it inherits is zero. */
    MDBX_env *env = nullptr;
    int own = mdbx_env_create(&env);
    if (own == MDBX_SUCCESS) {
      own = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
      mdbx_env_close(env);
    }
    _exit(own == MDBX_SUCCESS ? 0 : 1);
  }
  mdbx_tst::child_guard grand_reaper(grand);
  int status = 0;
  const bool budget_kept = mdbx_tst::waited_status_within(grand, &status, child_budget);
  /* The chooser joins before any return: it wakes when the armed delay
   * elapses, publishes its word and completes its own open - in this process,
   * without touching the grandchild's copy. */
  joiner.release_and_join();
  /* The chooser's own open is checked before the grandchild's outcome: a
   * chooser that failed before the window did not consume the armed delay,
   * and the grandchild inherits it armed - its budget miss would be the echo
   * of the chooser's failure, not the race's signal. */
  int verdict = 0;
  if (rc.load(std::memory_order_relaxed) != MDBX_SUCCESS)
    verdict = 7;
  else if (!budget_kept)
    verdict = 5 /* the guard kills and reaps the hung grandchild */;
  else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    verdict = 6;
  return verdict;
}

/* The stage child's wrapper: the verdict leaves through the exit code, for
 * the gtest asserts stay in the parent. */
[[noreturn]] void child_stage(const char *const db, const unsigned delay_ms, const unsigned settle_ms,
                              const double child_budget) {
  _exit(stage_body(db, delay_ms, settle_ms, child_budget));
}

/* The shared tail of both legs: releases the keeper and waits its exit. The
 * keeper's pid comes back from fork_keeper_with_ack() with its reaper
 * released, and the end of the healthy keeper is waited here - so this
 * helper arms the reaper again, owning the pid for the wait. */
void release_and_reap_keeper(int (&release)[2], const pid_t keeper) {
  mdbx_tst::child_guard reaper(keeper);
  mdbx_tst::drop_fd(release[1]) /* the keeper's read returns, it closes and exits */;
  int status = 0;
  if (!mdbx_tst::waited_status_within(keeper, &status, mdbx_tst_scaled_wait_seconds(10))) {
    ADD_FAILURE() << "the keeper hangs";
    return /* the reaper's destructor kills and reaps it */;
  }
  reaper.release();
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the keeper failed";
}

} // namespace

TEST(first_open_choice_race_gh0891, concurrent_first_opens_survive_the_one_shot_choice) {
  const env_files_guard guard({"issue_gh0891.db"});
  MDBX_TST_TIMEOUT_SKIP();
  /* The choice exists in the OFD-locks builds alone; the zero delay is the
   * availability probe and leaves the state disarmed. */
  if (mdbx_tst_lck_choice_delay(0) == MDBX_ENOSYS)
    GTEST_SKIP() << "no fcntl op-codes choice in this build (no OFD locks)";

  /* The duplicate in-process opens must cooperate to reach the choice
   * concurrently; the guard restores the process flags on every exit path. */
  const debug_flags_guard legacy_open(MDBX_DBG_LEGACY_MULTIOPEN);

  /* The armed delay outlasts the racer's whole path to the choice: usleep()
   * is wall-clock and is not inflated under Valgrind, but the racer's engine
   * path is, so the delay rides the same shared scale as the waits below -
   * a hundred native milliseconds per one scaled second's worth of factor. */
  const unsigned delay_ms = mdbx_tst_scaled_wait_seconds(1) * 100u;
  const char *db = "issue_gh0891.db";

  /* The keeper runs through all the attempts, see child_keeper(). */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&ack)[2] = pipes.ends[0], (&release)[2] = pipes.ends[1];
  const pid_t keeper = fork_keeper_with_ack(db, ack, release);
  ASSERT_GE(keeper, 0);

  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    /* The parent never opens an environment, so each child inherits the
     * unchosen state and races the choice of its own process. The guard's
     * constructor and destructor keep this true on every exit path: their
     * mdbx_env_delete(MDBX_ENV_JUST_DELETE) refuses the whole lck handling
     * (src/api-env.c, `@anchor:env-delete-classic-sibling-refusal`), so it
     * never reaches lck_classic_locks() and makes no choice of its own -
     * neither on the leftovers of a crashed earlier run, nor at the
     * teardown. */
    const pid_t child = fork();
    ASSERT_GE(child, 0) << "attempt " << attempt << ": fork";
    if (child == 0) {
      /* The parent's pipe ends are not this child's either, and its path ends
       * in _exit() as well: drop the inherited ones by the ready primitive
       * (tests/support/fd-guard.h++). */
      mdbx_tst::drop_fd(ack[0]);
      mdbx_tst::drop_fd(release[1]);
      child_attempt(db, delay_ms) /* never returns: _exit()s */;
    }
    mdbx_tst::child_guard reaper(child);
    int status = 0;
    ASSERT_TRUE(mdbx_tst::waited_status_within(child, &status, mdbx_tst_scaled_wait_seconds(5)))
        << "attempt " << attempt << ": the racing child hangs";
    reaper.release();
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      SUCCEED() << "attempt " << attempt << ": both racing opens succeeded";
    } else if (WIFSIGNALED(status)) {
      ADD_FAILURE() << "attempt " << attempt << ": the racing child was killed by the signal " << WTERMSIG(status)
                    << " (the unfixed assert-then-write choice aborts it - the engine's "
                    << "message is in the captured output above)";
    } else {
      ADD_FAILURE() << "attempt " << attempt << ": the racing child exited with the code "
                    << (WIFEXITED(status) ? WEXITSTATUS(status) : -1) << " (an open failed)";
    }
  }

  release_and_reap_keeper(release, keeper);
}

TEST(first_open_choice_race_gh0891, fork_inside_the_choice_window_the_childs_first_open_survives) {
  const env_files_guard guard({"issue_gh0891.db"});
  MDBX_TST_TIMEOUT_SKIP();
  /* The choice exists in the OFD-locks builds alone; the zero delay is the
   * availability probe and leaves the state disarmed. */
  if (mdbx_tst_lck_choice_delay(0) == MDBX_ENOSYS)
    GTEST_SKIP() << "no fcntl op-codes choice in this build (no OFD locks)";

  /* No MDBX_DBG_LEGACY_MULTIOPEN is set for this leg: in a forked child
   * rthc_afterfork() (src/rthc.c, the pthread_atfork() child handler) drowns
   * every registered environment (rthc_drown()) and empties the registration
   * table, so the grandchild's own first open registers as the first
   * environment of a fresh process - the chooser's registration inherited by
   * the fork is gone, rthc_neighbor_check() (src/lck.c) finds no in-process
   * sibling and nothing refuses the open, the legacy flag being unreachable
   * here. The duplicate in-process opening the flag unlocks takes place in
   * the two-threads' leg alone, where its guard stays. */
  const char *db = "issue_gh0891.db";

  /* The armed delay holds the stage child's chooser thread inside the choice
   * window through the fork and the grandchild's whole budgeted open; usleep()
   * is wall-clock and is not inflated under Valgrind, but the engine paths
   * are, so all three budgets ride the same shared scale as the waits above:
   * the settle is a quarter of the armed delay - hundreds of native
   * milliseconds against the chooser's few-microseconds path into the
   * consult, and that quarter is the whole margin: the fork lands after the
   * consult has consumed the delay unless the scheduler leaves the fresh
   * thread unscheduled for longer than the settle. That starvation is the
   * one way to a false red verdict 5: the grandchild forked before the
   * consumption inherits the delay armed, sleeps it itself and misses its
   * budget - reading as "it waited for the chooser" (the verdict's message
   * names both causes; the testing API exposes no "delay consumed" marker
   * to poll instead). The armed delay is two native seconds per one scaled
   * second's worth of factor, and the grandchild's budget is a third of it -
   * an open that waited for the chooser cannot fit into a budget so much
   * shorter than the delay. */
  const unsigned delay_ms = mdbx_tst_scaled_wait_seconds(2) * 1000u;
  const unsigned settle_ms = delay_ms / 4;
  const double child_budget = delay_ms / 3000.0;

  /* The keeper runs through the choreography, see child_keeper(). */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&ack)[2] = pipes.ends[0], (&release)[2] = pipes.ends[1];
  const pid_t keeper = fork_keeper_with_ack(db, ack, release);
  ASSERT_GE(keeper, 0);

  /* The whole fork-in-window choreography runs in a stage child of its own,
   * so this process stays unchosen and the racing leg's children inherit the
   * unchosen state regardless of the legs' order (the nightly shuffles). */
  const pid_t stage = fork();
  ASSERT_GE(stage, 0) << "stage: fork";
  if (stage == 0) {
    /* The parent's pipe ends are not this child's either, and its path ends
     * in _exit() as well: drop the inherited ones by the ready primitive
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(ack[0]);
    mdbx_tst::drop_fd(release[1]);
    child_stage(db, delay_ms, settle_ms, child_budget) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard stage_reaper(stage);
  int status = 0;
  /* The stage child ends no sooner than the armed delay elapses (it joins its
   * chooser thread), so the budget covers the settle and the grandchild's
   * whole wait on top of the delay. */
  ASSERT_TRUE(mdbx_tst::waited_status_within(stage, &status, mdbx_tst_scaled_wait_seconds(5)))
      << "the stage child hangs";
  stage_reaper.release();
  ASSERT_TRUE(WIFEXITED(status)) << "the stage child was killed by the signal "
                                 << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
  const int verdict = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  EXPECT_EQ(0, verdict) << "the fork-in-window leg failed: "
                        << (verdict == 5 ? "the grandchild's first open did not complete within its budget - it either "
                                           "waited for the chooser held in the choice window or was forked before the "
                                           "chooser consumed the armed delay (the chooser's open failed before the "
                                           "window, and the grandchild inherits the delay armed)"
                            : verdict == 6  ? "the grandchild's first open failed"
                            : verdict == 7  ? "the chooser thread's own open failed"
                            : verdict == 4  ? "the grandchild's fork failed"
                            : verdict == 42 ? "the armed delay was refused"
                            : verdict == 3  ? "an environment handle could not be created"
                                            : "an unexpected stage failure");

  release_and_reap_keeper(release, keeper);
}
