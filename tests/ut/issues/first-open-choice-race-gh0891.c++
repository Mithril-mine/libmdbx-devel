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
 *     opens succeed. The choreography's premise is the process's UNCHOSEN word: the parent opens no
 *     environment, and the filtered per-unit entry's process is fresh - but in a whole-binary entry (the
 *     shuffled -full runs of the merged cluster) a sibling unit's open may have published the word
 *     already, so the body probes the state first (mdbx_tst_lck_fcntl_ops_unchosen(), read-only; the
 *     engine's hook family is enumerated in docs/engineering/module-interfaces.md, the lck rows of the
 *     known-calls table) and, once chosen, re-executes a fresh process for the whole choreography (fork
 *     inherits the word, exec resets it) instead of racing a chosen word.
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
 *
 * The third leg pins the second fix - the classification of an lck_op() call by the value it was passed
 * (a decision rests on the caller's one observation of the word, no re-read): a live reader of another
 * process holds a reader slot, a stage child fills its table's remaining slots and attempts a read
 * transaction of its own, so the registering clean-up runs with the reader-table lock held and probes
 * the live reader's pid by GETLK - the one call whose raced verdict stands. The testing API's hold
 * (mdbx_tst_lck_op_hold_arm(), a hold of the next lck_op() entry before its fcntl call) keeps that probe
 * inside lck_op() while the forced OFD-to-classic downgrade (mdbx_tst_lck_fcntl_ops_downgrade(), the same
 * CAS as the real one) lands between the probe's op-code capture and its decision. The double-reading
 * code takes the flipped kind for the probe's own and answers "dead": the live reader's slot is cleaned
 * and the attempt claims it. The by-value classification answers "live": the attempt is refused
 * MDBX_READERS_FULL and the slot stays listed.
 *
 * The fourth leg pins the bounded wait of the seize's lock-against-without-lck step (lck-posix.c,
 * `@anchor:lck-seize-lock-against-without-lck`, `@anchor:lck-seize-without-lck-deadline`, the
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1271 defect): a holder child takes the opener's
 * dxb pid byte through a raw descriptor of its own, on the classic F_SETLK op-code alone - the kinds
 * conflict cross-wise (fcntl_locking(2): an open file description lock and a traditional record lock
 * conflict even when taken by the same process), so the one holder collides with any kind of the
 * opener's codes - and keeps the byte for a test-core time, while the opener - routed to the step by
 * the keeper's shared lck-lock - opens the database. The unfixed step answers MDBX_BUSY after the
 * three immediate retries (microseconds against the held window) and the open fails; the bounded
 * deadline retries the step until the holder releases, and the open proceeds. The leg does not stage
 * the one-shot choice itself, so it runs where the choice does not exist as well.
 *
 * The fifth leg pins the same step's whole-dxb classification: a whole-dxb holder (MDBX_EXCLUSIVE,
 * without-lck) owns the byte 0, which is never a pid, so waiting cannot help and the refusal must
 * stay immediate. A holder child opens the database with MDBX_EXCLUSIVE - keeping the whole dxb (its
 * partial downgrade releases nothing of it) and the lck-file's byte [0,1) shared, and that shared
 * byte is what routes the opener's seize down the shared ladder to the pinned step - and holds until
 * the parent, opening the database in this process, is refused: the step must answer MDBX_BUSY well
 * before the deadline, where the code without the probe burns the whole deadline first.
 *
 * The sixth leg pins the outcome of the choice: on Linux newer than 3.15 the locks belong to the
 * descriptors. The kernel takes the F_OFD_* commands with the 64-bit offsets only, and
 * lck_op() silently goes over to the per-process locks when they are refused - 32-bit Android, whose
 * `struct flock` has the 32-bit ones, lived so
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/1321).
 */
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/env-var-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"
#include "tool_runner.h++"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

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

/* The probe leg's child: a live reader of another process - opens the
 * database and starts a read transaction (its reader slot registered, its
 * pid's liveness byte held), reports 'r' through `ack_fd` once reading,
 * 'f' on a failure, and holds until the parent's byte through `go_fd`. */
[[noreturn]] void child_reader(const char *const db, const int ack_fd, const int go_fd) {
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  /* The probe of the lock file is the subject, so its verdict must not be put right by the one of the data file, which
   * follows it (https://github.com/Mithril-mine/libmdbx-devel/issues/1318). This reader works with the classic locks
   * and gives its byte of the data file up: any close of the file does it. */
  mdbx_setup_debug(MDBX_LOG_DONTCHANGE, MDBX_DBG_LEGACY_MULTIOPEN, MDBX_LOGGER_DONTCHANGE);
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
  if (rc == MDBX_SUCCESS) {
    const int fd = open(db, O_RDWR);
    rc = (fd >= 0 && close(fd) == 0) ? MDBX_SUCCESS : errno;
  }
  if (rc == MDBX_SUCCESS)
    rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  const char report = (rc == MDBX_SUCCESS) ? 'r' : 'f';
  if (mdbx_tst::xwrite(ack_fd, &report, 1) != 1)
    _exit(6) /* the parent could not be told, nothing to keep then */;
  if (rc != MDBX_SUCCESS) {
    if (txn)
      mdbx_txn_abort(txn);
    mdbx_env_close(env);
    _exit(7);
  }
  char byte = 0;
  (void)mdbx_tst::xread(go_fd, &byte, 1) /* blocks until the parent ends the leg */;
  mdbx_txn_abort(txn);
  mdbx_env_close(env);
  _exit(0);
}

/* The whole-dxb holder's child: opens the database with MDBX_EXCLUSIVE - the
 * without-lck holder keeps the whole dxb (its partial downgrade releases
 * nothing of it) and the lck-file's byte [0,1) shared, and that shared byte
 * is what routes the opener's seize down the shared ladder to the pinned
 * step - reports 'x' once open, 'f' on a failure, and holds until the
 * parent's byte through `go_fd`. */
[[noreturn]] void child_exclusive_holder(const char *const db, const int ack_fd, const int go_fd) {
  MDBX_env *env = nullptr;
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, db, MDBX_NOSUBDIR | MDBX_EXCLUSIVE, 0644);
  const char report = (rc == MDBX_SUCCESS) ? 'x' : 'f';
  if (mdbx_tst::xwrite(ack_fd, &report, 1) != 1)
    _exit(6) /* the parent could not be told, nothing to hold then */;
  if (rc != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(7);
  }
  char byte = 0;
  (void)mdbx_tst::xread(go_fd, &byte, 1) /* blocks until the parent ends the leg */;
  mdbx_env_close(env);
  _exit(0);
}

/* The leg child's fork-and-ack, shared by all the legs: forks the child
 * (child_keeper() above, child_reader(), child_exclusive_holder()), drops the
 * ends given away to it, and reads its report ('k' the keeper, 'r' the reader,
 * 'x' the exclusive holder, 'f' a failure). The
 * pid belongs to this helper: the reaper is armed right after the fork, so
 * a child that died before reporting or failed its open is killed and
 * reaped here instead of staying a zombie with the pid lost to the -1
 * return, and the reaper is released when the healthy child's pid goes to
 * the caller - the caller re-arms it where it waits the child's end
 * (release_and_reap_child() below). The caller owns the pipes. Returns the
 * child's pid, or -1 when anything went wrong - a failure is recorded for
 * every bad outcome, so the caller's own ASSERT sees it all the same. */
[[nodiscard]] pid_t fork_child_with_ack(const char *const db, int (&ack)[2], int (&release)[2],
                                        void (*const child_body)(const char *const, const int, const int)) {
  fflush(nullptr) /* no buffered records into the forked children */;
  const pid_t child = fork();
  if (child < 0) {
    ADD_FAILURE() << "the leg's child: fork";
    return -1;
  }
  if (child == 0) {
    /* A path that ends in _exit() drops its ends itself: no destructor runs
     * there, and the parent's two are not the child's
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(ack[0]);
    mdbx_tst::drop_fd(release[1]);
    child_body(db, ack[1], release[0]) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard reaper(child);
  mdbx_tst::drop_fd(ack[1]) /* given away to the child */;
  mdbx_tst::drop_fd(release[0]) /* given away to the child */;
  char report = '?';
  /* The report read is budgeted (the same generous margin as the end's wait
   * of release_and_reap_child() below): a child that wedges before its
   * report - its open stuck, the pipe never closed - must fail the leg here
   * instead of blocking this parent forever. A silent wedge held the
   * captured-output descriptors through a forked child, the shape that turns
   * a killed runaway into a cell that never concludes. */
  const ssize_t got = mdbx_tst::xread_within(ack[0], &report, 1, mdbx_tst_scaled_wait_seconds(10));
  if (got != 1) {
    ADD_FAILURE() << (got < 0 && errno == ETIMEDOUT ? "the leg's child hangs before its report"
                                                    : "the leg's child died before reporting");
    return -1 /* the reaper kills and reaps the child */;
  }
  if (report == 'f') {
    ADD_FAILURE() << "the leg's child's open failed";
    return -1 /* the reaper kills and reaps the child */;
  }
  reaper.release() /* the healthy child's pid goes to the caller */;
  return child;
}

/* The fork-in-window leg's stage child: the process whose chooser thread is
 * held inside the choice's window while the grandchild is forked and opens.
 * Returns the verdict for the parent (the gtest asserts stay there): 0 all
 * good, 4 the grandchild's fork failed, 5 the grandchild's first open did not
 * complete within its budget (the transient-state code this unit pins holds
 * it in the window forever; on the fixed code a miss is the scheduler's
 * false red: forked before the chooser consumed the armed delay, or simply
 * slow under the cell's load - see the attempt loop of the parent), 6 the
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

/* The reader slot enumeration's context of the probe leg: whether the
 * sought pid is still listed. */
struct slot_listed_ctx {
  mdbx_pid_t pid;
  bool listed;
};

/* The mdbx_reader_list() callback of the probe leg: marks the context when
 * the sought pid passes by. */
static int slot_listed_cb(void *const ctx, int, int, const mdbx_pid_t pid, mdbx_tid_t, uint64_t, uint64_t, size_t,
                          size_t) noexcept {
  slot_listed_ctx *const state = (slot_listed_ctx *)ctx;
  if (pid == state->pid)
    state->listed = true;
  return MDBX_SUCCESS /* enumerate on */;
}

/* The probe leg's stage child body: pins the second fix - the classification
 * of an lck_op() call by the value it was passed. The choreography: this
 * child opens the database (MDBX_NOSTICKYTHREADS, so every read transaction
 * holds its own reader slot) while the live reader child of another process
 * (given by `reader_pid`) holds a read transaction of its own; the fill
 * transactions then take every slot but the live reader's one, so this
 * child's next registering attempt (a read transaction of its own) runs the
 * clean-up whose verdict stands - it takes place with the reader-table lock
 * held, and the GETLK liveness probe of the live reader's pid is its only
 * file-lock operation. The testing API's hold keeps that probe inside
 * lck_op() while the forced OFD-to-classic downgrade (the same CAS as the
 * real one) lands in the window between the probe's op-code capture and its
 * decision. The double-reading code (the first commit's shape) takes the
 * flipped kind for the probe's own and answers "dead": the live reader's
 * slot is cleaned and the attempt claims it. The by-value classification
 * answers "live": the clean-up removes nobody and the attempt is refused
 * MDBX_READERS_FULL. Returns the verdict for the parent (the gtest asserts
 * stay there): 0 all good, 1 the attempt's transaction succeeded - the live
 * reader's slot was cleaned, 2 the live reader's pid left the reader table,
 * 3 the probe never reached the hold, 4 the forced downgrade found no OFD
 * choice to flip (MDBX_NOTFOUND: the word was not the OFD triple - the
 * process runs the classic leg already, or the choice has not been made
 * yet), 5 a setup step failed, 6 the downgrade contract's pin failed - the
 * second call after a successful flip answered other than MDBX_NOTFOUND. */
int probe_leg_body(const char *const db, const mdbx_pid_t reader_pid) {
  MDBX_env *env = nullptr;
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, db, MDBX_NOSUBDIR | MDBX_NOSTICKYTHREADS, 0644);
  MDBX_envinfo info = {};
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_info_ex(env, nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS || info.mi_maxreaders < 8) {
    if (env)
      mdbx_env_close(env);
    return 5;
  }
  /* The fill transactions take every slot but the live reader's one: their
   * pids are this process's, so the clean-up's probe loop skips them and
   * probes the live reader's pid alone. */
  std::vector<MDBX_txn *> fill;
  fill.reserve(info.mi_maxreaders - 1);
  for (uint32_t i = 0; i + 1 < info.mi_maxreaders && rc == MDBX_SUCCESS; ++i) {
    MDBX_txn *txn = nullptr;
    rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc == MDBX_SUCCESS)
      fill.push_back(txn);
  }
  if (rc != MDBX_SUCCESS) {
    for (auto txn : fill)
      mdbx_txn_abort(txn);
    mdbx_env_close(env);
    return 5;
  }
  /* The hold is armed before the victim thread starts, so its probe is the
   * entrant the hold catches. */
  int verdict = 0;
  if (mdbx_tst_lck_op_hold_arm() != MDBX_SUCCESS)
    verdict = 5;
  std::atomic<int> attempt_rc{MDBX_SUCCESS};
  if (verdict == 0) {
    std::thread attempt([&]() {
      /* A thread function: no gtest asserts here, the outcome goes to the
       * parent through the atomic. A successful begin means the registering
       * clean-up freed a slot - the live reader's one on the double-reading
       * code. */
      MDBX_txn *txn = nullptr;
      attempt_rc.store(mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn), std::memory_order_relaxed);
      if (attempt_rc.load(std::memory_order_relaxed) == MDBX_SUCCESS)
        mdbx_txn_abort(txn);
    });
    /* The window between the start and the join below carries no early exit
     * and no fatal assert: the hold strands this thread, so the release
     * precedes the only join. */
    const auto hit_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(5));
    bool hit = false;
    while (std::chrono::steady_clock::now() < hit_deadline) {
      if (mdbx_tst_lck_op_hold_hit() == MDBX_RESULT_TRUE) {
        hit = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    int forced = MDBX_SUCCESS, second = MDBX_SUCCESS;
    if (hit) {
      forced = mdbx_tst_lck_fcntl_ops_downgrade();
      if (forced == MDBX_SUCCESS)
        /* The contract's pin, right after the successful forced flip: the
         * word is classic now, so an immediate second call must find no OFD
         * choice to flip and answer MDBX_NOTFOUND. */
        second = mdbx_tst_lck_fcntl_ops_downgrade();
    }
    mdbx_tst_lck_op_hold_release();
    attempt.join();
    if (!hit)
      verdict = 3;
    else if (forced != MDBX_SUCCESS)
      /* MDBX_NOTFOUND: the word was not an OFD triple, nothing to flip - the
       * leg cannot race the kind-change and is skipped visibly by the
       * parent. */
      verdict = 4;
    else if (second != MDBX_NOTFOUND)
      verdict = 6 /* the contract's pin failed, see the call above */;
    else if (attempt_rc.load(std::memory_order_relaxed) != MDBX_READERS_FULL)
      verdict = 1;
    else {
      /* The live reader's slot must still be listed: the clean-up of the
       * refused attempt removed nobody. */
      slot_listed_ctx state = {reader_pid, false};
      if (mdbx_reader_list(env, slot_listed_cb, &state) != MDBX_SUCCESS)
        verdict = 5;
      else if (!state.listed)
        verdict = 2;
    }
  }
  for (auto txn : fill)
    mdbx_txn_abort(txn);
  mdbx_env_close(env);
  return verdict;
}

/* The probe leg's stage child wrapper: the verdict leaves through the exit
 * code, for the gtest asserts stay in the parent. */
[[noreturn]] void child_probe_stage(const char *const db, const mdbx_pid_t reader_pid) {
  _exit(probe_leg_body(db, reader_pid));
}

/* The shared tail of the legs: releases the fork-and-ack child and waits
 * its exit. The child's pid comes back from fork_child_with_ack() with its
 * reaper released, and the end of the healthy child is waited here - so
 * this helper arms the reaper again, owning the pid for the wait. */
void release_and_reap_child(int (&release)[2], const pid_t child) {
  mdbx_tst::child_guard reaper(child);
  mdbx_tst::drop_fd(release[1]) /* the child's read returns, it closes and exits */;
  int status = 0;
  if (!mdbx_tst::waited_status_within(child, &status, mdbx_tst_scaled_wait_seconds(10))) {
    ADD_FAILURE() << "the leg's child hangs";
    return /* the reaper's destructor kills and reaps it */;
  }
  reaper.release();
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the leg's child failed";
}

/* The pid-byte's holder: a foreign process taking the opener's dxb byte
 * through a raw descriptor of its own, on the classic F_SETLK op-code alone -
 * the kinds conflict cross-wise (fcntl_locking(2), an open file description
 * lock and a traditional record lock conflict even when taken by the same
 * process), so the one holder collides with any kind of the opener's codes -
 * the collision shape the seize's lock-against-without-lck step answers with
 * its bounded wait. Takes the byte, reports 'h', keeps it for the given
 * milliseconds and releases. Exits 0 on the done path, 2/3/4 on the setup's
 * failures; the gtest asserts stay in the parent. */
[[noreturn]] void child_pid_byte_holder(const char *const dxb, const mdbx_pid_t victim_pid, const unsigned hold_ms,
                                        const int ack_fd) {
  const int fd = open(dxb, O_RDWR);
  if (fd < 0)
    _exit(2);
  struct flock take = {};
  take.l_type = F_WRLCK;
  take.l_whence = SEEK_SET;
  take.l_start = (off_t)victim_pid;
  take.l_len = 1;
  if (fcntl(fd, F_SETLK, &take) != 0) {
    close(fd);
    _exit(3);
  }
  const char report = 'h';
  if (mdbx_tst::xwrite(ack_fd, &report, 1) != 1) {
    close(fd);
    _exit(4) /* the parent could not be told, nothing to hold then */;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
  struct flock release = {};
  release.l_type = F_UNLCK;
  release.l_whence = SEEK_SET;
  release.l_start = (off_t)victim_pid;
  release.l_len = 1;
  (void)fcntl(fd, F_SETLK, &release);
  close(fd);
  _exit(0);
}

/* The opener: waits for the parent's byte (the holder's lock is in place by
 * then), opens the database the keeper holds - its seize descends the
 * shared-lck ladder to the lock-against-without-lck step, whose byte the
 * holder keeps until its release - and reports the outcome through the exit
 * code, 0 the open succeeded, 1 it failed. A failed open's handle is closed
 * too: nothing leaks into the exit. */
[[noreturn]] void child_pid_byte_opener(const char *const db, const int go_fd) {
  char byte = 0;
  if (mdbx_tst::xread(go_fd, &byte, 1) != 1)
    _exit(4) /* the parent's go never came */;
  MDBX_env *env = nullptr;
  int rc = mdbx_env_create(&env);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
  if (env)
    mdbx_env_close(env);
  _exit(rc == MDBX_SUCCESS ? 0 : 1);
}

#if defined(__linux__) && defined(F_OFD_GETLK)
/* Opens the database and asks the kernel through another descriptor whose the lock of its pid byte in the lck-file
 * is. Exits 0 - of a descriptor (the pid in the answer is -1), 1 - of the process or nobody's, 2 - the kernel has no
 * locks of descriptors, 3 - a failure. */
[[noreturn]] void child_lock_owner_teller(const char *const db) {
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS || mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS)
    _exit(3);
#if defined(__BIONIC__)
  struct flock64 query = {};
#else
  struct flock query = {} /* a 32-bit glibc widens it for the kernel by itself */;
#endif /* __BIONIC__ */
  query.l_type = F_WRLCK;
  query.l_whence = SEEK_SET;
  query.l_start = getpid();
  query.l_len = 1;
  if (fcntl(open((std::string(db) + MDBX_LOCK_SUFFIX).c_str(), O_RDWR), F_OFD_GETLK, &query) != 0)
    _exit(errno == EINVAL ? 2 : 3);
  _exit(query.l_type != F_UNLCK && query.l_pid == -1 ? 0 : 1);
}

TEST(first_open_choice_race_gh0891, the_locks_belong_to_descriptors) {
  const env_files_guard guard({"issue_gh0891.db"});
  MDBX_TST_TIMEOUT_SKIP();
  /* The child inherits the word, so it must be unchosen here: another test of the process could have made the choice
   * or have downgraded it. */
  if (mdbx_tst_lck_fcntl_ops_unchosen() != MDBX_RESULT_TRUE)
    GTEST_SKIP() << "the build has no fcntl op-codes choice (no OFD locks), or this process has made it already";
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0)
    child_lock_owner_teller("issue_gh0891.db");
  const int told = waited_exit_code(child);
  if (told == 2)
    GTEST_SKIP() << "the kernel has no OFD locks";
  ASSERT_NE(3, told) << "the child has failed to open the database, or to ask about its lock";
  EXPECT_EQ(0, told)
      << "the library went over to the per-process locks although the kernel has the ones of descriptors";
}
#endif /* Linux with the OFD locks */

} // namespace

/* The spawned fresh-process racer's marker (the whole-binary path below):
 * its value is the spawning parent's pid. A non-empty value makes this TEST
 * the racer itself - the exec'd fresh image re-running the body - so the
 * marker distinguishes the racer's own output in the captured stream and
 * fails it loudly if a fresh image ever found the word chosen (the exec
 * resets the one-shot word with the image, a process-global state the exec
 * does not carry over). */
constexpr char kFreshRaceVar[] = "MDBX_TEST_GH0891_FRESH_RACE";

/* The racer's own executable path, passed by the registration (the
 * mapsize-fail-ro-gh0334 shape): the ctest entries export
 * MDBX_TEST_GH891_SELF=$<TARGET_FILE:t_issues-posix-fork>, a direct run
 * without it looks next to the running executable. */
constexpr char kSelfVar[] = "MDBX_TEST_GH891_SELF";

TEST(first_open_choice_race_gh0891, concurrent_first_opens_survive_the_one_shot_choice) {
  const env_files_guard guard({"issue_gh0891.db"});
  /* The Valgrind-instrumented run does not survive the cell's wide
   * parallelism: at the 2026-12-20 sweep's -j48 the forked racing child
   * never exits within its 210s watchdog ("the racing child hangs", the leg
   * failed at 291s), though memcheck itself stays clean, and even solo the
   * choreography consumes 184s of the same 210s budget. The same
   * valgrind-internal wedge family as the open/close churn of
   * env-open-contention-gh0317 and the WRITEMAP fork-kill scenarios of the
   * durability corpus (docs/engineering/debugging-methodology.md,
   * "Санитайзеры и valgrind"). */
  if (mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the forked racing children wedge the instrumented process";
  }
  MDBX_TST_TIMEOUT_SKIP();
  /* The choice exists in the OFD-locks builds alone; the zero delay is the
   * availability probe and leaves the state disarmed. */
  if (mdbx_tst_lck_choice_delay(0) == MDBX_ENOSYS)
    GTEST_SKIP() << "no fcntl op-codes choice in this build (no OFD locks)";

  /* The premise of the choreography: the word is UNCHOSEN here, so each
   * child inherits the unchosen state and races the choice of its own
   * process. The parent never opens an environment, and the guard's
   * constructor and destructor keep that true on every exit path: their
   * mdbx_env_delete(MDBX_ENV_JUST_DELETE) refuses the whole lck handling
   * (src/api-env.c, `@anchor:env-delete-classic-sibling-refusal`), so it
   * never reaches lck_classic_locks() and makes no choice of its own -
   * neither on the leftovers of a crashed earlier run, nor at the teardown.
   * But the parent is not the whole story: in the filtered per-unit entry
   * the process is fresh, while in a whole-binary entry (the shuffled -full
   * runs of the merged cluster) a sibling unit's open may have published
   * the word before this test runs - a forked child would inherit the
   * chosen word, its racing opens would take the published op-codes and
   * fail against the keeper's locks (lck_seize err EAGAIN), the red the
   * whole-binary entries went red with
   * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1264). The
   * read-only probe decides: unchosen - the choreography runs here; chosen
   * - the race runs in a fresh process instead (below), for the choice is
   * one-shot and cannot be un-made in this one. */
  const int unchosen = mdbx_tst_lck_fcntl_ops_unchosen();
  ASSERT_TRUE(unchosen == MDBX_RESULT_TRUE || unchosen == MDBX_RESULT_FALSE)
      << "the choice-state probe refused (" << unchosen << ") where the availability probe passed";
  const char *const spawned_racer = mdbx_tst_getenv(kFreshRaceVar);
  if (unchosen == MDBX_RESULT_FALSE) {
    /* The choice was made in this process already (a sibling unit's open of
     * the whole-binary entry). The race runs in a fresh process: fork
     * inherits the word, exec loads a fresh image with the word zero - the
     * spawned racer re-runs this body, the probe above answers unchosen
     * there, and the choreography runs in the filtered-entry's shape (the
     * spawned-holder shape of dead-owner: the same binary, this test's
     * filter, the marker naming the parent, the exit code as the verdict). */
    ASSERT_FALSE(spawned_racer && *spawned_racer)
        << "the spawned fresh-process racer (from pid " << (spawned_racer ? spawned_racer : "?")
        << ") found the choice already made in its fresh image - the exec-reset premise broke";
    /* CTest passes the path of this executable, since executable_dir() falls back to "." where /proc/self/exe is
     * missing (e.g. FreeBSD); a direct run without it looks next to the running executable. No .exe suffix leg
     * here, unlike the mapsize-fail-ro-gh0334 twin: this cluster is registered out of the NOT WIN32 gate. */
    const char *const self = std::getenv(kSelfVar);
    std::string exe = (self && *self) ? self : tool_runner::executable_dir() + "/t_issues-posix-fork";
    ASSERT_EQ(access(exe.c_str(), X_OK), 0)
        << "the fresh-process racer: the merged cluster's binary is not executable at " << exe;
    /* The marker names the parent (the racer's provenance in the captured
     * output); the guard restores the variable on every exit path. */
    env_var_guard fresh_race_marker(kFreshRaceVar);
    mdbx_tst_setenv(kFreshRaceVar, std::to_string(getpid()).c_str());
    std::string filter =
        "--gtest_filter=first_open_choice_race_gh0891.concurrent_first_opens_survive_the_one_shot_choice";
    fflush(nullptr) /* no buffered records into the exec'd image */;
    const pid_t racer = fork();
    ASSERT_GE(racer, 0) << "the fresh-process racer: fork";
    if (racer == 0) {
      char *argv[] = {&exe[0], &filter[0], nullptr};
      execv(exe.c_str(), argv) /* the fresh image: the word is zero there */;
      _exit(127) /* exec failed; the parent reads the code as the defect */;
    }
    mdbx_tst::child_guard racer_reaper(racer);
    int status = 0;
    /* The racer carries this leg's own choreography (the keeper's acks, the
     * three attempts' waits) on top of the exec'd gtest startup, so the
     * budget gives it the same generous margin the legs' waits use. */
    ASSERT_TRUE(mdbx_tst::waited_status_within(racer, &status, mdbx_tst_scaled_wait_seconds(30)))
        << "the fresh-process racer hangs";
    racer_reaper.release();
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
      SUCCEED() << "the fresh-process racer (pid " << racer
                << ") exercised the choice race in its fresh process: both racing opens succeeded";
    else if (WIFSIGNALED(status))
      ADD_FAILURE() << "the fresh-process racer (pid " << racer << ") was killed by the signal " << WTERMSIG(status)
                    << " (the racer's own report is in the captured output above)";
    else
      ADD_FAILURE() << "the fresh-process racer (pid " << racer << ") exited with the code "
                    << (WIFEXITED(status) ? WEXITSTATUS(status) : -1) << " (the race failed inside it)";
    return;
  }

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
  const pid_t keeper = fork_child_with_ack(db, ack, release, child_keeper);
  ASSERT_GE(keeper, 0);

  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    /* The unchosen state is proven by the probe above (the fresh-process
     * racer lands here with the word zero its exec'd image carries) and
     * kept on every exit path by the file guard's no-choice deletion (see
     * the premise above), so each child inherits the unchosen state and
     * races the choice of its own process. */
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

  release_and_reap_child(release, keeper);
}

TEST(first_open_choice_race_gh0891, fork_inside_the_choice_window_the_childs_first_open_survives) {
  const env_files_guard guard({"issue_gh0891.db"});
  /* The same Valgrind wedge as the racing leg above: at the sweep's -j48 the
   * stage child burned its 210s watchdog ("the stage child hangs", the leg
   * failed at 295s); solo it fits, 124s of the budget. */
  if (mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the fork-in-window stage child wedges the instrumented process";
  }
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
   * thread unscheduled for longer than the settle. The armed delay is two
   * native seconds per one scaled second's worth of factor, and the
   * grandchild's budget is half of it - an open that waited for the chooser
   * cannot fit into a budget so much shorter than the delay, while the
   * inheriting-the-delay open (below) cannot fit into it either: a budget
   * past the delay would read that false red as a green. Two kinds of
   * scheduler starvation miss the budget on the fixed code, both false reds
   * of a loaded cell (the verdict's message names them; the testing API
   * exposes no "delay consumed" marker to poll instead): the grandchild
   * forked before the consumption inherits the delay armed and sleeps it
   * itself, and the grandchild forked in the window may simply run slow - a
   * fresh process' first open under the parallel cell's load. So the
   * choreography is retried on the budget miss alone, the attempt-loop shape
   * of the racing leg above: every other verdict is a defect this unit pins
   * and fails at once, and the budget missed on every attempt - the
   * transient-state code hanging the grandchild forever on each of them - is
   * the leg's red. */
  const unsigned delay_ms = mdbx_tst_scaled_wait_seconds(2) * 1000u;
  const unsigned settle_ms = delay_ms / 4;
  const double child_budget = delay_ms / 2000.0;

  /* The keeper runs through the choreography, see child_keeper(). */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&ack)[2] = pipes.ends[0], (&release)[2] = pipes.ends[1];
  const pid_t keeper = fork_child_with_ack(db, ack, release, child_keeper);
  ASSERT_GE(keeper, 0);

  /* The whole fork-in-window choreography runs in a stage child of its own,
   * so this process stays unchosen and the racing leg's children inherit the
   * unchosen state regardless of the legs' order (the nightly shuffles). */
  bool survived = false, only_budget_misses = true;
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    const pid_t stage = fork();
    ASSERT_GE(stage, 0) << "attempt " << attempt << ": stage: fork";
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
    /* The stage child ends no sooner than the armed delay elapses (it joins
     * its chooser thread), so the budget covers the settle and the
     * grandchild's whole wait on top of the delay - of this attempt alone,
     * the next one waits with a budget of its own. */
    ASSERT_TRUE(mdbx_tst::waited_status_within(stage, &status, mdbx_tst_scaled_wait_seconds(5)))
        << "attempt " << attempt << ": the stage child hangs";
    stage_reaper.release();
    ASSERT_TRUE(WIFEXITED(status)) << "attempt " << attempt << ": the stage child was killed by the signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    const int verdict = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (verdict == 0) {
      survived = true;
      SUCCEED() << "attempt " << attempt << ": the grandchild's first open survived the window";
      break;
    }
    if (verdict != 5) {
      only_budget_misses = false;
      ADD_FAILURE() << "attempt " << attempt << ": the fork-in-window leg failed: "
                    << (verdict == 6    ? "the grandchild's first open failed"
                        : verdict == 7  ? "the chooser thread's own open failed"
                        : verdict == 4  ? "the grandchild's fork failed"
                        : verdict == 42 ? "the armed delay was refused"
                        : verdict == 3  ? "an environment handle could not be created"
                                        : "an unexpected stage failure");
      break;
    }
    /* The budget miss of the fixed code (see the budgets above): a fresh
     * stage child re-arms the delay and races its own scheduler - the next
     * attempt. */
  }
  if (!survived && only_budget_misses)
    ADD_FAILURE() << "the fork-in-window leg failed: the grandchild's first open kept missing its budget "
                     "on every attempt - it either waited for the chooser held in the choice window "
                     "(the transient-state code this unit pins against) or was forked before the "
                     "chooser consumed the armed delay every time";

  release_and_reap_child(release, keeper);
}

TEST(first_open_choice_race_gh0891, liveness_probe_survives_the_concurrent_kind_downgrade) {
  const env_files_guard guard({"issue_gh0891.db"});
  MDBX_TST_TIMEOUT_SKIP();
  /* The choice exists in the OFD-locks builds alone; the zero delay is the
   * availability probe and leaves the state disarmed. */
  if (mdbx_tst_lck_choice_delay(0) == MDBX_ENOSYS)
    GTEST_SKIP() << "no fcntl op-codes choice in this build (no OFD locks)";
  if (mdbx_tst_lck_fcntl_ops_unchosen() != MDBX_RESULT_TRUE)
    GTEST_SKIP() << "this process has made its choice already, so the reader could not take the classic locks and give "
                    "its byte of the data file up";

  /* The leg runs in a stage child of its own (the choreography's
   * environment, fill transactions and victim thread are its), so this
   * process stays unchosen and the racing legs' children inherit the
   * unchosen state regardless of the legs' order (the nightly shuffles).
   * The live reader child is forked before the stage one, from this
   * never-opened process, so no open environment handle is inherited
   * anywhere. */
  const char *db = "issue_gh0891.db";

  /* The live reader runs through the whole choreography, see child_reader(). */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&ack)[2] = pipes.ends[0], (&release)[2] = pipes.ends[1];
  const pid_t reader = fork_child_with_ack(db, ack, release, child_reader);
  ASSERT_GE(reader, 0);

  const pid_t stage = fork();
  ASSERT_GE(stage, 0) << "stage: fork";
  if (stage == 0) {
    /* The parent's pipe ends are not this child's either, and its path ends
     * in _exit() as well: drop the inherited ones by the ready primitive
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(ack[0]);
    mdbx_tst::drop_fd(release[1]);
    child_probe_stage(db, reader) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard stage_reaper(stage);
  int status = 0;
  /* The stage child's choreography is bounded by its own poll deadline (the
   * scaled five seconds on top of the fill's transactions), so the budget
   * covers it twice over. */
  ASSERT_TRUE(mdbx_tst::waited_status_within(stage, &status, mdbx_tst_scaled_wait_seconds(10)))
      << "the stage child hangs";
  stage_reaper.release();
  ASSERT_TRUE(WIFEXITED(status)) << "the stage child was killed by the signal "
                                 << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
  const int verdict = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  /* The reader is released and reaped before the skip below: GTEST_SKIP()
   * leaves this test at once, and a reader left unreleased would wake by EOF
   * and exit unreaped - a zombie until the process ends. */
  release_and_reap_child(release, reader);
  if (verdict == 4)
    GTEST_SKIP() << "the forced downgrade found no OFD choice to flip: rc "
                    "MDBX_NOTFOUND - the word was not the OFD triple (the "
                    "process runs the classic leg already, or the choice was "
                    "not made yet), nothing to race";
  EXPECT_EQ(0, verdict) << "the liveness-probe leg failed: "
                        << (verdict == 1   ? "the registering attempt's transaction succeeded - the live reader's slot "
                                             "was cleaned by the raced probe (the double-reading code answers \"dead\" "
                                             "for a live reader)"
                            : verdict == 2 ? "the live reader's pid left the reader table"
                            : verdict == 3 ? "the victim never reached the hold inside lck_op()"
                            : verdict == 6 ? "the downgrade contract's pin failed - the second call after the "
                                             "successful flip answered other than MDBX_NOTFOUND"
                            : verdict == 5 ? "a setup step of the stage child failed"
                                           : "an unexpected stage failure");
}

TEST(first_open_choice_race_gh0891, a_transient_holder_of_the_pid_byte_is_waited_out) {
  const env_files_guard guard({"issue_gh0891.db"});
  /* The same Valgrind wedge as the other legs, and more: the instrument
   * inflates the opener's engine path (the ladder's descent to the pinned
   * step) far beyond the holder's wall-clock window, and the window rides
   * the same scale - both legs of the choreography lose their margins there. */
  if (mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the holder's wall-clock window and the opener's "
                    "instrumented path lose their margins";
  }
  MDBX_TST_TIMEOUT_SKIP();
  const char *db = "issue_gh0891.db";

  /* The holder's window: a quarter of the scaled second's worth of factor,
   * capped at the unscaled half of the seize's collision deadline. The hold
   * has two duties of a different scalability: it must overlap the opener's
   * few-milliseconds descent to the step (the unfixed step's three
   * immediate retries answer within microseconds of the arrival), and it
   * must fit into the seize's deadline
   * (`@anchor:lck-seize-without-lck-deadline`, the derivation at
   * LCK_SEIZE_COLLISION_DEADLINE of lck-posix.c) so the fixed code
   * succeeds inside it. That deadline is an engine constant, and
   * mdbx_tst_scaled_wait_seconds() lifts the test-side budgets alone: the
   * scaled window alone crosses the two seconds at the scale nine, and the
   * step answers MDBX_BUSY instead of waiting the release out - a budget
   * scaled past a fixed engine window. The cap therefore rides no scale:
   * its thousand milliseconds is the deadline's half, and the step's
   * millisecond-stepped retries cross the release with the whole second in
   * reserve. */
  const unsigned hold_ms = std::min(mdbx_tst_scaled_wait_seconds(1) * 250u, 1000u);

  /* The one pass: the holder's classic F_SETLK collides with the opener's
   * codes of any kind (fcntl_locking(2), the kinds conflict cross-wise), so
   * a single pass covers both, and no staging of the one-shot choice is
   * needed - the leg runs where the choice does not exist as well. The
   * keeper's shared lck-lock is what routes the opener's seize down the
   * shared ladder to the pinned step. */
  mdbx_tst::pipes_guard<2> keeper_pipes;
  ASSERT_TRUE(keeper_pipes.make()) << "pipe() failed, errno " << errno;
  int (&keeper_ack)[2] = keeper_pipes.ends[0], (&keeper_release)[2] = keeper_pipes.ends[1];
  const pid_t keeper = fork_child_with_ack(db, keeper_ack, keeper_release, child_keeper);
  ASSERT_GE(keeper, 0);

  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&holder_ack)[2] = pipes.ends[0], (&opener_go)[2] = pipes.ends[1];

  /* The opener is forked first, for its pid names the byte the holder
   * takes; it waits for the parent's go, so the byte is certainly taken
   * when the open descends to the step. */
  fflush(nullptr) /* no buffered records into the forked children */;
  const pid_t opener = fork();
  ASSERT_GE(opener, 0) << "the opener: fork";
  if (opener == 0) {
    /* The parent's pipe ends are not this child's either, and its path ends
     * in _exit() as well: drop the inherited ones by the ready primitive
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(keeper_ack[0]);
    mdbx_tst::drop_fd(keeper_release[1]);
    mdbx_tst::drop_fd(holder_ack[0]);
    mdbx_tst::drop_fd(holder_ack[1]);
    mdbx_tst::drop_fd(opener_go[1]);
    child_pid_byte_opener(db, opener_go[0]) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard opener_reaper(opener);
  mdbx_tst::drop_fd(opener_go[0]) /* given away to the opener */;

  const pid_t holder = fork();
  ASSERT_GE(holder, 0) << "the byte's holder: fork";
  if (holder == 0) {
    mdbx_tst::drop_fd(keeper_ack[0]);
    mdbx_tst::drop_fd(keeper_release[1]);
    mdbx_tst::drop_fd(holder_ack[0]);
    mdbx_tst::drop_fd(opener_go[0]);
    mdbx_tst::drop_fd(opener_go[1]);
    child_pid_byte_holder(db, opener, hold_ms, holder_ack[1]) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard holder_reaper(holder);
  mdbx_tst::drop_fd(holder_ack[1]) /* given away to the holder */;

  char report = '?';
  const ssize_t got = mdbx_tst::xread_within(holder_ack[0], &report, 1, mdbx_tst_scaled_wait_seconds(10));
  ASSERT_EQ(got, 1) << (got < 0 && errno == ETIMEDOUT ? "the byte's holder hangs before its report"
                                                      : "the byte's holder died before reporting");
  ASSERT_EQ(report, 'h') << "the byte's holder failed to take the byte";

  /* The byte is held; the opener's open must descend to the pinned step
   * and wait the window out. */
  const char go = 'g';
  ASSERT_EQ(mdbx_tst::xwrite(opener_go[1], &go, 1), 1);
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status_within(opener, &status, mdbx_tst_scaled_wait_seconds(15)))
      << "the opener hangs (an unbounded wait behind the byte?)";
  opener_reaper.release();
  ASSERT_TRUE(WIFEXITED(status)) << "the opener was killed by the signal "
                                 << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
  const int verdict = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  EXPECT_EQ(0, verdict) << "the open failed against the holder's window (the exit code " << verdict
                        << "): the ladder's lock-against-without-lck step answered MDBX_BUSY "
                           "on its three immediate retries instead of waiting the transient "
                           "hold out";

  /* The holder: it released the byte at the window's end and exited by
   * now. */
  mdbx_tst::drop_fd(holder_ack[0]);
  status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status_within(holder, &status, mdbx_tst_scaled_wait_seconds(10)))
      << "the byte's holder hangs after its window";
  holder_reaper.release();
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the byte's holder failed";

  release_and_reap_child(keeper_release, keeper);
}

/* The whole-dxb holder's refusal threshold: a half of the seize's collision
 * deadline (LCK_SEIZE_COLLISION_DEADLINE, the two seconds whose derivation
 * stands beside the definition in src/lck-posix.c, the anchor
 * `@anchor:lck-seize-without-lck-deadline`), in wall-clock milliseconds. The
 * threshold rides no scale on purpose: mdbx_tst_scaled_wait_seconds() and the
 * Valgrind factor lift the test-side budgets alone, while the deadline is an
 * engine constant counted in the engine's monotime - the code without the
 * probe burns the whole two seconds of it at any scale, and a threshold
 * scaled past that deadline would read the burned wait as a pass (the same
 * engine-window-versus-scaled-budget reasoning as the hold_ms derivation of
 * the transient-holder leg above). The half keeps both verdicts far from it:
 * the probed code's refusal is the ladder's few fcntl calls (milliseconds),
 * the unprobed one is the whole deadline. */
constexpr unsigned kLckSeizeCollisionDeadlineMs = 2000;

TEST(first_open_choice_race_gh0891, a_whole_dxb_holder_open_is_refused_well_before_the_deadline) {
  const env_files_guard guard({"issue_gh0891.db"});
  /* The same Valgrind wedge as the other legs: the instrumented holder's
   * open and the parent's timed one lose their margins under the
   * instrument. */
  if (mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the forked holder and the timed refusal lose their margins";
  }
  MDBX_TST_TIMEOUT_SKIP();
  const char *db = "issue_gh0891.db";

  /* The holder runs through the leg, see child_exclusive_holder(): its
   * whole-dxb lock owns the byte 0 (which is never a pid), and its
   * lck-byte [0,1) shared is what routes this process's open down the
   * shared ladder to the pinned step. */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&ack)[2] = pipes.ends[0], (&release)[2] = pipes.ends[1];
  const pid_t holder = fork_child_with_ack(db, ack, release, child_exclusive_holder);
  ASSERT_GE(holder, 0);

  /* The open of this process: MDBX_BUSY well before the deadline - the
   * whole-dxb holder never goes away, so waiting cannot help. */
  MDBX_env *env = nullptr;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS) << "the opener's handle";
  const auto open_started = std::chrono::steady_clock::now();
  const int rc = mdbx_env_open(env, db, MDBX_NOSUBDIR, 0644);
  const auto open_elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - open_started).count();
  ASSERT_EQ(rc, MDBX_BUSY) << "the open against the whole-dxb holder must be refused MDBX_BUSY "
                              "at the seize's lock-against-without-lck step";
  EXPECT_LT(open_elapsed_ms, kLckSeizeCollisionDeadlineMs / 2)
      << "the refusal took " << open_elapsed_ms << " ms - the step burned the seize's collision "
      << "deadline instead of refusing the whole-dxb holder at once";
  /* A failed open's handle is closed too: nothing leaks into the release. */
  mdbx_env_close(env);

  release_and_reap_child(release, holder);
}
