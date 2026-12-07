/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
/// \author Andrea Lanfranchi (https://github.com/AndreaLanfranchi)

#include "../../support/env-guard.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include <cstring>
#include <string>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/687 "MDBX_NEXT_MULTIPLE from a
// fresh cursor crashes when the first key has one value"
//
// MDBX_NEXT_MULTIPLE from a fresh (bound, never positioned) cursor of an MDBX_DUPFIXED table crashed with
// an access violation (Windows) or SIGSEGV (Linux) in release builds, and stopped on the
// `is_filled(mc) && inner_filled(mc)` assertion in checking builds, when the first key had a single value:
// the fresh cursor's first forward step is turned into outer_first() by cursor_step(), which positions a
// plain single-value node without positioning the inner cursor, and the fetch_multiple block then read
// `mx->pg[mx->top]` with `mx->top == -1`. The fix skips the fetch when the inner cursor is unpositioned:
// per the operation's documented composition (cursor-mechanics.md §5.7: "NEXT_MULTIPLE = a NEXT_DUP step
// plus the batch; for a fresh cursor it degenerates to FIRST and returns the first batch"), that step -
// outer_first() through cursor_bring() - has already delivered the plain single-value node into `data`,
// so the fresh call returns it in place as a batch of one.

namespace {

const char *const kDb = "issue687.mdbx";

/* All the values are 4-byte long, as MDBX_DUPFIXED requires. */
MDBX_val val4(const char *text) { return MDBX_val{const_cast<char *>(text), 4}; }

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *k, const char *v) {
  MDBX_val key{const_cast<char *>(k), strlen(k)}, data = val4(v);
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

MDBX_dbi open_table(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(mdbx_dbi_open(txn, "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi), MDBX_SUCCESS);
  return dbi;
}

TEST(next_multiple_fresh_gh0687, single_value_first_key) {
  const env_files_guard guard({kDb});
  MDBX_env *env = nullptr;
  env_handle_guard env_owner(&env);
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_maxdbs(env, 4), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0640), MDBX_SUCCESS);

  MDBX_txn *txn = nullptr;
  txn_handle_guard txn_owner(&txn);
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, (MDBX_txn_flags_t)0, &txn), MDBX_SUCCESS);
  MDBX_dbi dbi = open_table(txn);
  must_put(txn, dbi, "k1", "A001");
  must_put(txn, dbi, "k2", "B001");
  must_put(txn, dbi, "k2", "B002");
  must_put(txn, dbi, "k2", "B003");
  must_put(txn, dbi, "k2", "B004");
  must_put(txn, dbi, "k2", "B005");
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  txn_owner.release();

  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  MDBX_cursor *cursor = nullptr;
  ASSERT_EQ(mdbx_cursor_open(txn, dbi, &cursor), MDBX_SUCCESS);

  /* the control from the issue: a fresh cursor has no position at all */
  MDBX_val key, data;
  EXPECT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_GET_MULTIPLE), MDBX_ENODATA);

  /* the crash: a fresh cursor, the first key has a single value - the
   * one-value batch is delivered, as GET_MULTIPLE does after FIRST.
   * ASSERT: the reads below dereference key/data, which the call fills. */
  ASSERT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS);
  EXPECT_EQ(key.iov_len, 2u);
  EXPECT_EQ(memcmp(key.iov_base, "k1", 2), 0);
  EXPECT_EQ(data.iov_len, 4u);
  EXPECT_EQ(memcmp(data.iov_base, "A001", 4), 0);

  /* the cursor stays usable: the plain NEXT crosses to the next key */
  EXPECT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT), MDBX_SUCCESS);
  EXPECT_EQ(data.iov_len, 4u);
  EXPECT_EQ(memcmp(data.iov_base, "B001", 4), 0);

  /* the positioned second call: FIRST positions at the single value, then
   * NEXT_MULTIPLE's MDBX_NEXT_DUP has no next duplicate within the key and
   * does not cross the key's end */
  EXPECT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT_MULTIPLE), MDBX_NOTFOUND);

  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  txn_owner.release();
  mdbx_env_close(env);
  env_owner.release();
}

TEST(next_multiple_fresh_gh0687, multi_value_first_key) {
  const env_files_guard guard({kDb});
  MDBX_env *env = nullptr;
  env_handle_guard env_owner(&env);
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_maxdbs(env, 4), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0640), MDBX_SUCCESS);

  MDBX_txn *txn = nullptr;
  txn_handle_guard txn_owner(&txn);
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, (MDBX_txn_flags_t)0, &txn), MDBX_SUCCESS);
  MDBX_dbi dbi = open_table(txn);
  must_put(txn, dbi, "k1", "A001");
  must_put(txn, dbi, "k1", "A002");
  must_put(txn, dbi, "k1", "A003");
  must_put(txn, dbi, "k1", "A004");
  must_put(txn, dbi, "k1", "A005");
  must_put(txn, dbi, "k2", "B001");
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  txn_owner.release();

  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  MDBX_cursor *cursor = nullptr;
  ASSERT_EQ(mdbx_cursor_open(txn, dbi, &cursor), MDBX_SUCCESS);

  /* the control from the issue: the multi-value first key is delivered */
  MDBX_val key, data;
  ASSERT_EQ(mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS);
  EXPECT_EQ(data.iov_len, 5u * 4u);
  EXPECT_EQ(memcmp(data.iov_base, "A001", 4), 0);
  EXPECT_EQ(key.iov_len, 2u);
  EXPECT_EQ(memcmp(key.iov_base, "k1", 2), 0);

  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  txn_owner.release();
  mdbx_env_close(env);
  env_owner.release();
}

} // namespace
