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
/// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/326
///
/// When a nested write transaction's commit fails inside nested_join() (an
/// allocation failure), the parent's cursors must be restored from their
/// backups instead of being merged with the failed nested transaction's
/// state. Without the fix the merged cursors reference the pages released by
/// the nested transaction's rollback: garbage reads, MDBX_CORRUPTED or a
/// segfault. The parent transaction itself must remain usable and commitable
/// afterwards, committing exactly its own data.
///
/// Requires a probes-enabled build: the failure is injected via the probe-bus
/// fault site of nested_join(), which fires before any mutation and thus is
/// deterministic and platform-independent.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

namespace {

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const char *value) {
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), strlen(key)};
  MDBX_val v = {const_cast<void *>(static_cast<const void *>(value)), strlen(value)};
  ASSERT_EQ(mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
}

TEST(nested_fail_cursors_gh0326, failed_nested_commit_restores_parent_cursors) {
  const std::string db = "issue0326.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  /* the parent's uncommitted fill and its cursor */
  MDBX_dbi dbi = 0;
  mdbx::txn_managed parent = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(parent.handle(), "t", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  char key[32], val[64];
  for (int i = 0; i < 2000; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    snprintf(val, sizeof(val), "parent-%08d", i);
    must_put(parent.handle(), dbi, key, val);
  }
  mdbx::cursor_managed cursor = parent.open_cursor(mdbx::map_handle(dbi));
  MDBX_val ck = {const_cast<void *>(static_cast<const void *>("k00000000")), 9}, cv;
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &ck, &cv, MDBX_SET), MDBX_SUCCESS);

  /* the nested transaction: a lot of new keys before the parent's ones, so
   * the tree restructures and the nested txn allocates new pages. Its commit
   * is expected to fail and the engine releases the nested handle itself
   * while the test asserts the exact code, so it stays a raw handle. */
  MDBX_txn *child = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), parent.handle(), MDBX_TXN_READWRITE, &child), MDBX_SUCCESS);
  for (int i = 0; i < 80000; ++i) {
    snprintf(key, sizeof(key), "c%08d", i);
    snprintf(val, sizeof(val), "child-%08d-child-child-child-child-child-child-child", i);
    must_put(child, dbi, key, val);
  }
  /* make the parent's cursor take the nested transaction's page stack:
   * walk backward into the pages allocated by the nested transaction */
  for (int i = 0; i < 50; ++i) {
    MDBX_val k, v;
    if (mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_PREV) != MDBX_SUCCESS)
      break;
  }

  /* fail the nested commit at the nested_join() entry, where nothing has
   * been mutated yet */
  char reply[256];
  ASSERT_EQ(0, mdbx_probe_ctl("fault nested_join_entry_enomem 12", reply, sizeof reply));
  const int commit_rc = mdbx_txn_commit(child);
  ASSERT_EQ(0, mdbx_probe_ctl("fault nested_join_entry_enomem none", reply, sizeof reply));
  EXPECT_NE(MDBX_SUCCESS, commit_rc) << "the injected allocation failure must fail the nested commit";
  /* a failed nested commit releases the child txn handle itself, do not abort it */

  /* the parent's plain access must serve the parent's data */
  MDBX_val gk = {const_cast<void *>(static_cast<const void *>("k00000001")), 9}, gv;
  ASSERT_EQ(mdbx_get(parent.handle(), dbi, &gk, &gv), MDBX_SUCCESS);
  EXPECT_EQ(0, memcmp(gv.iov_base, "parent-00000001", 15));

  /* the cursor must be restored to the pre-child position, not merged with
   * the failed nested transaction's state (the core assertion of the issue) */
  MDBX_val rk, rv;
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &rk, &rv, MDBX_GET_CURRENT), MDBX_SUCCESS);
  EXPECT_EQ(rk.iov_len, 9u);
  EXPECT_EQ(0, memcmp(rk.iov_base, "k00000000", 9));
  EXPECT_EQ(0, memcmp(rv.iov_base, "parent-00000000", 15));

  /* the parent must remain commitable, with exactly its own data */
  cursor.close();
  ASSERT_NO_THROW(parent.commit());
  parent = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(parent.handle(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  MDBX_val bad = {const_cast<void *>(static_cast<const void *>("c00000000")), 9}, bv;
  EXPECT_EQ(mdbx_get(parent.handle(), dbi, &bad, &bv), MDBX_NOTFOUND);
  MDBX_val last = {const_cast<void *>(static_cast<const void *>("k00001999")), 9}, lv;
  ASSERT_EQ(mdbx_get(parent.handle(), dbi, &last, &lv), MDBX_SUCCESS);
  EXPECT_EQ(0, memcmp(lv.iov_base, "parent-00001999", 15));
}

} /* namespace */
