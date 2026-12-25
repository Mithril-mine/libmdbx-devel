/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> All Rights Reserved.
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

/* Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/159:
 * a database that is open in a process that has not called semop() since the
 * last one must not lose its semaphore set to a colliding open of another
 * database when the process that last called semop() has exited.
 *
 * The scenario from the issue:
 *   - P1 (child) opens A and commits a write transaction (the set owner);
 *   - P2 (parent) opens A while P1 is alive, and stays idle — no semop();
 *   - P1 exits (here: SIGTERM + wait), so the set keeps a dead owner pid
 *     while A is still open and usable;
 *   - P2 opens B with the same injected key: it must be refused, and A must
 *     keep working. The old owner-pid liveness check could not see the idle
 *     P2 and reclaimed (IPC_RMID) A's live set.
 *
 * Requires the probe-bus build (MDBX_PROBES=ON) and MDBX_PROBES=1 at run
 * time, see tests/special-builds/locking-sysv/CMakeLists.txt. */
#include "mdbx.h"

#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../ut/probe-ctl.h++"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char db_a[] = "gh0159-idle-holder-a.mdbx";
static const char db_b[] = "gh0159-idle-holder-b.mdbx";

namespace {

int open_db(const char *path, MDBX_env **env_out) {
  MDBX_env *env = NULL;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    return -1;
  if (mdbx_env_set_geometry(env, -1, -1, -1, -1, -1, 4096) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    return -1;
  }
  if (mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    return -1;
  }
  *env_out = env;
  return 0;
}

} // namespace

TEST(idle_holder_gh0159, all) {
  const env_files_guard guard({db_a, db_b});

  mdbx_tst::pipes_guard<1> ready_pipe;
  ASSERT_TRUE(ready_pipe.make()) << "pipe: " << strerror(errno);

  /* Arm the FAULT site before fork(): the probe-bus state is inherited by the
   * child, so both processes derive the very same key for any database. The
   * key is derived from the parent's pid, so concurrent test processes never
   * share it. The guard disarms it on every exit path, a failed assertion
   * included. */
  mdbx_tst::faults_guard disarm({"ftok_key_collide"});
  mdbx_tst::arm_fault("ftok_key_collide", (int)(0x40000000 | getpid()));

  const pid_t child = fork();
  ASSERT_NE(-1, child) << "fork: " << strerror(errno);
  if (child == 0) {
    /* P1: open A, do a write txn (sets the owner pid), keep A open and wait
     * for the parent to terminate us. The _exit() skips the inherited
     * guards' destructors by design. */
    mdbx_tst::drop_fd(ready_pipe.ends[0][0]);
    MDBX_env *env = NULL;
    if (open_db(db_a, &env) != 0)
      _exit(11);
    MDBX_txn *txn = NULL;
    if (mdbx_txn_begin(env, NULL, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS || mdbx_txn_commit(txn) != MDBX_SUCCESS)
      _exit(12);
    const char ready = 'R';
    if (mdbx_tst::xwrite(ready_pipe.ends[0][1], &ready, 1) != 1)
      _exit(13);
    for (;;)
      pause(); /* stay alive, owner pid stays ours */
  }
  mdbx_tst::child_guard child_reaper(child);

  mdbx_tst::drop_fd(ready_pipe.ends[0][1]);
  char ready = 0;
  ASSERT_EQ(1, mdbx_tst::xread(ready_pipe.ends[0][0], &ready, 1)) << "child never became ready";

  /* P2: open A while P1 is alive — this attaches to the existing set without
   * owning it (no semop yet); stay idle afterwards. */
  MDBX_env *env_a = NULL;
  ASSERT_EQ(0, open_db(db_a, &env_a)) << "cannot open database A while P1 is alive";

  /* P1 exits: the set's owner pid becomes dead while A is still open (idle). */
  ASSERT_EQ(0, kill(child, SIGTERM));
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(child, &status)) << "cannot reap P1: " << strerror(errno);
  child_reaper.release();

  /* Opening B under the same key must be refused: A's set carries the live
   * database, whose owner pid is dead. On the old code the colliding open of
   * B succeeded and removed A's set, breaking A. */
  MDBX_env *env_b = NULL;
  const int open_b_rc = open_db(db_b, &env_b);
  if (open_b_rc == 0) {
    mdbx_env_close(env_b);
    env_b = NULL;
  }

  /* A must still begin and commit a write transaction. */
  MDBX_txn *txn = NULL;
  const int begin_rc = mdbx_txn_begin(env_a, NULL, MDBX_TXN_READWRITE, &txn);
  int commit_rc = -1;
  if (begin_rc == MDBX_SUCCESS)
    commit_rc = mdbx_txn_commit(txn);
  mdbx_env_close(env_a);

  EXPECT_NE(0, open_b_rc) << "BUG PRESENT: opening B succeeded while database A is open but idle";
  ASSERT_EQ(MDBX_SUCCESS, begin_rc) << "BUG PRESENT: database A broke after the colliding open: " << begin_rc;
  ASSERT_EQ(MDBX_SUCCESS, commit_rc) << "BUG PRESENT: database A broke after the colliding open: " << commit_rc;
  EXPECT_NE(0, open_b_rc) << "BUG PRESENT: opening B was not refused even before A broke";
  printf("OK: an idle-open database A survived a colliding open of B (B was refused)\n");
}
