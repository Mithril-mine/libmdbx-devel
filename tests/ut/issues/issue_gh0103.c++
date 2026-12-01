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

#include "../../support/env-guard.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include <cstdint>
#include <cstring>

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/103
// mdbx_txn_rollback() on a nested read-write transaction returned MDBX_SUCCESS
// but left the nested transaction finished: every later call on it and on its
// parent (which still had MDBX_TXN_HAS_CHILD) failed with MDBX_BAD_TXN, so the
// parent could no longer commit and its changes were lost; page lists leaked;
// debug builds aborted on the ro-nested assertion.

TEST(nested_rollback_gh0103, nested_write_rollback_keeps_running) {
  const env_files_guard guard({"issue103.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *const testdb = "issue103.mdbx";
  remove(testdb);

  MDBX_env *env = nullptr;
  env_handle_guard env_owner(&env);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 4));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, testdb, MDBX_NOSUBDIR, 0644));

  MDBX_txn *w = nullptr;
  txn_handle_guard w_owner(&w);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &w));
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(w, nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  MDBX_val pk = {(void *)"parent-key", 9};
  MDBX_val pv = {(void *)"p", 1};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(w, main_dbi, &pk, &pv, MDBX_UPSERT));

  /* Nested write transaction: rollback must undo its changes and keep it
   * running (documented behavior), not finish it and poison the parent. */
  MDBX_txn *n = nullptr;
  txn_handle_guard n_owner(&n);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, w, MDBX_TXN_READWRITE, &n));
  MDBX_val k1 = {(void *)"k1", 2}, v1 = {(void *)"v1", 2};
  MDBX_val k2 = {(void *)"k2", 2}, v2 = {(void *)"v2", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(n, main_dbi, &k1, &v1, MDBX_UPSERT));

  n_owner.release();
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_rollback(n)) << "rollback of a nested write txn must succeed";

  /* The nested transaction must be usable again: the rolled-back key is gone,
   * the parent's data is visible, and writes work. */
  MDBX_val value;
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_get(n, main_dbi, &k1, &value)) << "the rolled-back key must be gone";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(n, main_dbi, &pk, &value)) << "the parent's data must be visible";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(n, main_dbi, &k2, &v2, MDBX_UPSERT)) << "the nested txn must accept writes";
  n_owner.release();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(n)) << "the nested txn must commit";

  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(w, main_dbi, &k2, &value)) << "the parent must see the nested commit";
  w_owner.release();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(w)) << "the parent must commit";
}