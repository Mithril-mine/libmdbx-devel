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

/* Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/80:
 * the System V IPC semaphore key is derived via the system ftok(), whose
 * narrow key space lets two databases collide; on a collision the open path
 * used to remove the existing semaphore set (IPC_RMID) and recreate it,
 * silently breaking the locking of the other database. The fix refuses the
 * colliding open instead.
 *
 * The collision is generated deterministically via the probe-bus: the
 * ftok_key_collide FAULT site in lck_ftok() is armed so that both databases
 * derive the very same key. Database A is opened and exercised (a write txn
 * does a semop, making its owner pid visible), then database B is opened with
 * the same injected key; the liveness check must refuse B while A's set and
 * A itself survive.
 *
 * Requires the probe-bus build (MDBX_PROBES=ON) and MDBX_PROBES=1 at run
 * time, see tests/special-builds/locking-sysv/CMakeLists.txt. */
#include "mdbx.h"

#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../ut/probe-ctl.h++"

#include <unistd.h>

static const char db_a[] = "gh0080-collision-a.mdbx";
static const char db_b[] = "gh0080-collision-b.mdbx";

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

TEST(ftok_collision_gh0080, all) {
  const env_files_guard guard({db_a, db_b});

  /* Arm the FAULT site: lck_ftok() will return the same injected key for
   * every database, forcing a deterministic System V IPC key collision. The
   * key is derived from the pid, so concurrent test processes never share it.
   * The guard disarms it on every exit path, a failed assertion included. */
  mdbx_tst::faults_guard disarm({"ftok_key_collide"});
  mdbx_tst::arm_fault("ftok_key_collide", (int)(0x40000000 | getpid()));

  MDBX_env *env_a = NULL;
  ASSERT_EQ(0, open_db(db_a, &env_a)) << "cannot open database A";
  /* Make A an *active* database: a write transaction performs a semop() on
   * the set, so its owner pid (GETPID) becomes visible to a colliding open. */
  MDBX_txn *txn_a = NULL;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env_a, NULL, MDBX_TXN_READWRITE, &txn_a));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn_a));

  /* Opening B under the same injected key must be refused: A's set is live. */
  MDBX_env *env_b = NULL;
  const int open_b_rc = open_db(db_b, &env_b);
  if (open_b_rc == 0)
    mdbx_env_close(env_b);

  /* A must still begin and commit a write transaction (which uses the set). */
  MDBX_txn *txn = NULL;
  const int begin_rc = mdbx_txn_begin(env_a, NULL, MDBX_TXN_READWRITE, &txn);
  int commit_rc = -1;
  if (begin_rc == MDBX_SUCCESS)
    commit_rc = mdbx_txn_commit(txn);
  mdbx_env_close(env_a);

  EXPECT_NE(0, open_b_rc) << "BUG PRESENT: opening B succeeded despite the live colliding database A";
  ASSERT_EQ(MDBX_SUCCESS, begin_rc) << "BUG PRESENT: opening the colliding database B broke database A: " << begin_rc;
  ASSERT_EQ(MDBX_SUCCESS, commit_rc) << "BUG PRESENT: commit on database A failed after the collision: " << commit_rc;
  printf("OK: database A survived the colliding database B (B was refused)\n");
}
