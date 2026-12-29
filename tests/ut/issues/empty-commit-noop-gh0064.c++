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

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdio>
#include <cstring>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/64
// A pure (empty) write transaction was committed through the full path even
// when there was nothing to persist: the fast-completion guard in
// txn_basal_commit() requires !head.is_steady, but in the default
// MDBX_SYNC_DURABLE mode the recent meta is steady, so the clause is false and
// an empty commit wrote a new meta page, advanced the txnid and (with the data
// file held open O_WRONLY|O_DSYNC) flushed the device — several milliseconds
// per no-op commit. The guard must skip the write when the head is already
// steady (nothing to persist) or the mode is lazy (MDBX_SAFE_NOSYNC /
// MDBX_NOMETASYNC, which carry no durability promise), and fall through to the
// full commit path only for the legitimate weak->steady upgrade in the durable
// mode.
// The tests measure the mi_recent_txnid before/after a batch of empty commits:
// a durable meta write advances it, the fast path does not.

static uint64_t recent_txnid(MDBX_env *env) {
  MDBX_envinfo ei;
  std::memset(&ei, 0, sizeof(ei));
  if (mdbx_env_info_ex(env, nullptr, &ei, sizeof(ei)) != MDBX_SUCCESS)
    return 0;
  return ei.mi_recent_txnid;
}

static void remove_db(const char *path) {
  try {
    mdbx::env::remove(path);
  } catch (const mdbx::error &) {
    /* the test database is not required to exist beforehand */
  }
}

/* A nonzero txn_flags (MDBX_TXN_NOSYNC) has no counterpart in the C++
 * start_write(), so that leg keeps the raw C calls on the environment
 * handle - the reason at the site (tests/AGENTS.md, "Hygiene and
 * handles"); the zero-flag leg owns the transaction through the managed
 * class. */
static bool put_key(mdbx::env_managed &env, const char *key, const char *value, unsigned txn_flags) {
  MDBX_dbi dbi = 0;
  MDBX_val k = {const_cast<char *>(key), std::strlen(key)};
  MDBX_val v = {const_cast<char *>(value), std::strlen(value)};
  if (txn_flags != 0) {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env.handle(), nullptr, MDBX_txn_flags_t(txn_flags), &txn) != MDBX_SUCCESS)
      return false;
    if (mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi) != MDBX_SUCCESS) {
      mdbx_txn_abort(txn);
      return false;
    }
    int rc = mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT);
    if (rc != MDBX_SUCCESS) {
      mdbx_txn_abort(txn);
      return false;
    }
    rc = mdbx_txn_commit(txn);
    return rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE;
  }
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  if (mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi) != MDBX_SUCCESS) {
    txn.abort();
    return false;
  }
  int rc = mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT);
  if (rc != MDBX_SUCCESS) {
    txn.abort();
    return false;
  }
  rc = mdbx_tst_rc_of([&] { txn.commit(); });
  return rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE;
}

static bool commit_empty(mdbx::env_managed &env, unsigned txn_flags) {
  if (txn_flags != 0) {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env.handle(), nullptr, MDBX_txn_flags_t(txn_flags), &txn) != MDBX_SUCCESS)
      return false;
    const int rc = mdbx_txn_commit(txn);
    return rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE;
  }
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  const int rc = mdbx_tst_rc_of([&] { txn.commit(); });
  return rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE;
}

TEST(empty_commit_noop_gh0064, empty_durable_commits_do_not_advance_txnid) {
  const env_files_guard guard(
      {"issue64-durable.mdbx", "issue64-nometa.mdbx", "issue64-nosync.mdbx", "issue64-txn-nosync.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue64-durable.mdbx";
  remove_db(testdb);
  /* the durability modes are the unit's subject: every open mirrors the
   * original flags exactly (the robust open is the durable leg) */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);

  /* a real durable commit establishes a steady head */
  ASSERT_TRUE(put_key(env, "seed", "value", /* MDBX_SYNC_DURABLE = */ 0));
  const uint64_t before = recent_txnid(env.handle());
  ASSERT_GT(before, 0);

  for (int i = 0; i < 100; i++)
    ASSERT_TRUE(commit_empty(env, /* MDBX_SYNC_DURABLE = */ 0));
  /* empty durable commits must not write a meta page nor advance the txnid */
  EXPECT_EQ(before, recent_txnid(env.handle()));

  /* sanity: a non-empty durable commit still persists and advances the txnid */
  ASSERT_TRUE(put_key(env, "after", "value", /* MDBX_SYNC_DURABLE = */ 0));
  EXPECT_GT(recent_txnid(env.handle()), before);

  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

TEST(empty_commit_noop_gh0064, empty_durable_commit_after_nometasync_keeps_meta_sync) {
  const env_files_guard guard(
      {"issue64-durable.mdbx", "issue64-nometa.mdbx", "issue64-nosync.mdbx", "issue64-txn-nosync.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue64-nometa.mdbx";
  remove_db(testdb);
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
  /* open in MDBX_NOMETASYNC and write data: the meta page is written lazily,
   * so switching back to the durable mode leaves a pending meta flush */
  ASSERT_TRUE(put_key(env, "lazy-1", "value", /* MDBX_SYNC_DURABLE = */ 0));
  const uint64_t before = recent_txnid(env.handle());
  ASSERT_GT(before, 0);

  /* switch to the durable mode and commit an empty transaction: the pending
   * nometasync meta flush must still be performed (the empty commit falls
   * through to the full path), and the lazy-written data must become durable */
  /* the runtime flag change has no C++ counterpart - the C call on the handle */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, false));
  ASSERT_TRUE(commit_empty(env, /* MDBX_SYNC_DURABLE = */ 0));
  EXPECT_GT(recent_txnid(env.handle()), before);

  /* the data must survive a close + read-only reopen */
  ASSERT_NO_THROW(env.close());
  ASSERT_NO_THROW(env = mdbx::env_managed(testdb, mdbx::env_managed::create_parameters(),
                                          mdbx::operate_parameters().readonly(), false));
  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
  MDBX_val k1 = {const_cast<char *>("lazy-1"), 6};
  MDBX_val data = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k1, &data));
  EXPECT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

TEST(empty_commit_noop_gh0064, empty_commits_in_safe_nosync_env_do_not_advance_txnid) {
  const env_files_guard guard(
      {"issue64-durable.mdbx", "issue64-nometa.mdbx", "issue64-nosync.mdbx", "issue64-txn-nosync.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue64-nosync.mdbx";
  remove_db(testdb);
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  /* a non-empty commit in the lazy mode writes a weak meta, so the head is weak */
  ASSERT_TRUE(put_key(env, "seed", "value", /* MDBX_SYNC_DURABLE = */ 0));
  const uint64_t before = recent_txnid(env.handle());
  ASSERT_GT(before, 0);

  /* empty commits in the lazy mode must stay on the fast path: nothing to
   * persist and no durability promise, so no meta write and no txnid advance */
  for (int i = 0; i < 50; i++)
    ASSERT_TRUE(commit_empty(env, /* MDBX_SYNC_DURABLE = */ 0));
  EXPECT_EQ(before, recent_txnid(env.handle()));

  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

TEST(empty_commit_noop_gh0064, empty_nosync_commits_do_not_advance_txnid) {
  const env_files_guard guard(
      {"issue64-durable.mdbx", "issue64-nometa.mdbx", "issue64-nosync.mdbx", "issue64-txn-nosync.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue64-txn-nosync.mdbx";
  remove_db(testdb);
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);

  ASSERT_TRUE(put_key(env, "seed", "value", /* MDBX_SYNC_DURABLE = */ 0));
  const uint64_t before = recent_txnid(env.handle());
  ASSERT_GT(before, 0);

  /* empty transactions begun with MDBX_TXN_NOSYNC are pure too: no data to
   * write, no durability promised, so the meta write must be skipped (the
   * transaction-level flag has no C++ counterpart - the raw calls above) */
  for (int i = 0; i < 100; i++)
    ASSERT_TRUE(commit_empty(env, MDBX_TXN_NOSYNC));
  EXPECT_EQ(before, recent_txnid(env.handle()));

  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

} // namespace
