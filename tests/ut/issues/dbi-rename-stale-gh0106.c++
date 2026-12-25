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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdio>
#include <string>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/106
// mdbx_dbi_rename()/mdbx_dbi_rename2() stores txn->dbs[dbi] (the transaction's
// cached table record) under the new name without refreshing the handle when it
// is DBI_STALE: a handle first used in the write transaction may hold the record
// left by an earlier aborted write transaction (or by another process), so the
// commit persists a tree whose root points to pages that were never committed —
// the database is silently corrupted. The test drives the documented sequence
// (create + commit, modify + abort, rename + commit) and then verifies the
// renamed table still matches what was really committed.

static void put_key(MDBX_txn *txn, MDBX_dbi dbi, const std::string &key) {
  MDBX_val key_val = {const_cast<char *>(key.data()), key.size()};
  const std::string value = "v" + key;
  MDBX_val val_val = {const_cast<char *>(value.data()), value.size()};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key_val, &val_val, MDBX_UPSERT));
}

TEST(dbi_rename_stale_gh0106, rename_after_aborted_write) {
  const env_files_guard guard({"issue106.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const std::string testdb = "issue106.mdbx";
  try {
    mdbx::env::remove(testdb);
  } catch (const mdbx::error &) {
  }

  mdbx::env_managed env(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  /* txn1: create "t" and commit a small committed baseline. */
  MDBX_dbi t = 0;
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE, &t));
    for (int i = 0; i < 10; ++i)
      put_key(txn.handle(), t, "key" + std::to_string(i));
    ASSERT_NO_THROW(txn.commit());
  }

  /* txn2: modify the table heavily, then abort: the transaction's cached tree
   * record keeps the aborted root and counters. */
  {
    mdbx::txn_managed txn = env.start_write();
    for (int i = 0; i < 5000; ++i)
      put_key(txn.handle(), t, "more" + std::to_string(i));
    ASSERT_NO_THROW(txn.abort());
  }

  /* txn3: rename "t" -> "u" (the first use of the handle in this transaction,
   * so it is DBI_STALE): the stored record must be the committed one. */
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_rename(txn.handle(), t, "u"));
    ASSERT_NO_THROW(txn.commit());
  }

  /* Read "u" back: it must contain exactly the committed baseline. */
  {
    mdbx::txn_managed rtxn = env.start_read();
    MDBX_dbi u = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(rtxn.handle(), "u", MDBX_DB_DEFAULTS, &u));
    MDBX_stat st = {};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(rtxn.handle(), u, &st, sizeof(st)));
    EXPECT_EQ((uint64_t)10, st.ms_entries) << "the renamed table must contain the committed records, not the stale "
                                              "record of the aborted transaction";

    mdbx::cursor_managed cur = rtxn.open_cursor(u);
    size_t walked = 0;
    MDBX_val key = {}, value = {};
    int rc = mdbx_cursor_get(cur.handle(), &key, &value, MDBX_FIRST);
    while (rc == MDBX_SUCCESS) {
      ++walked;
      rc = mdbx_cursor_get(cur.handle(), &key, &value, MDBX_NEXT);
    }
    ASSERT_NO_THROW(cur.close());
    if (rc != MDBX_NOTFOUND)
      FAIL() << "the cursor walk over the renamed table ended with the error code " << rc;
    EXPECT_EQ((size_t)10, walked);
    ASSERT_NO_THROW(rtxn.abort());
  }

  ASSERT_NO_THROW(env.close());
  mdbx::env::remove(testdb);
}

} // namespace
