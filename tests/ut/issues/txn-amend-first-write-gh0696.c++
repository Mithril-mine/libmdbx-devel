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
/// software or the use or dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdio>
#include <cstring>

/* mdbx_txn_amend() starts the environment's basal write transaction and returns it, but unlike
 * mdbx_txn_begin_ex() and mdbx_gc_defrag() it never set the transaction's signature. On an environment
 * handle that has not started a write transaction before - the normal case for a process that begins with
 * a read - the basal transaction is returned with the zeroed signature left by txn_basal_create(): every
 * later call on it, mdbx_put(), mdbx_txn_commit() and mdbx_txn_abort() included, answers MDBX_EBADSIGN,
 * the changes are lost, and the write lock stays held until mdbx_env_close() (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/696). The fix sets the signature after the
 * successful start, as mdbx_txn_begin_ex() does.
 *
 * The legs of the issue are pinned separately: the first-write amendment followed by a commit, the
 * first-write amendment followed by an abort, and the control amendment after a write transaction that
 * mdbx_txn_begin_ex() started - the control must keep working with and without the fix. The leaked lock
 * is pinned by a MDBX_TXN_TRY write transaction, which answers MDBX_BUSY while the lock is held and must
 * start once the amended transaction is terminated. An exact flags value of a live write transaction
 * depends on the environment's mode, so the signature's contract boundary is pinned instead:
 * mdbx_txn_flags() answers MDBX_TXN_INVALID only for a bad signature. */

namespace {

const char *const kDb = "issue_gh0696.db";
const char *const kAmendedValue = "amended";

/* seeds the database file with the single record; asserts nothing (an ASSERT in a helper would only
 * leave the helper) - reports through the bool, the destructors unwind the opened handles */
bool make_db(const char *path) {
  mdbx::env_managed env;
  const auto open = [&] {
    env = mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  };
  if (!mdbx_tst_expect_ok(mdbx_tst_rc_of(open), "mdbx_env_open(seed)"))
    return false;
  mdbx::txn_managed txn;
  if (!mdbx_tst_expect_ok(mdbx_tst_rc_of([&] { txn = env.start_write(); }), "mdbx_txn_begin(seed)"))
    return false;
  MDBX_dbi dbi;
  if (!mdbx_tst_expect_ok(mdbx_dbi_open(txn.handle(), nullptr, (MDBX_db_flags_t)0, &dbi), "mdbx_dbi_open(seed)"))
    return false;
  char kb[8], vb[8];
  snprintf(kb, sizeof kb, "k0");
  snprintf(vb, sizeof vb, "v0");
  MDBX_val key = {kb, strlen(kb)}, data = {vb, strlen(vb)};
  if (!mdbx_tst_expect_ok(mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT), "mdbx_put(seed)"))
    return false;
  if (!mdbx_tst_expect_ok(mdbx_tst_rc_of([&] { txn.commit(); }), "mdbx_txn_commit(seed)"))
    return false;
  return mdbx_tst_expect_ok(mdbx_tst_rc_of([&] { env.close(); }), "mdbx_env_close(seed)");
}

/* the amended handle must not be marked invalid: mdbx_txn_flags() answers MDBX_TXN_INVALID only
 * for a bad signature (the zeroed one included) */
void must_not_be_invalid(const MDBX_txn *txn) { EXPECT_NE((MDBX_txn_flags_t)MDBX_TXN_INVALID, mdbx_txn_flags(txn)); }

/* the write lock must be released once the amended transaction is terminated: a MDBX_TXN_TRY write
 * transaction must start (MDBX_BUSY means the lock leaked); the probe owns itself and is terminated here */
void must_unlock(MDBX_env *env) {
  MDBX_txn *probe = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin_ex(env, nullptr, MDBX_TXN_TRY, &probe, nullptr));
  if (probe) {
    EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_abort(probe));
  }
}

/* opens the seeded database read-write: a fresh environment handle whose first write transaction
 * is the amendment under test */
mdbx::env_managed open_rw(const char *path) {
  return mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
}

} // namespace

/* the documented use - read, then upgrade the same snapshot to a write and commit it: on a fresh
 * environment handle the amended transaction was unusable and the commit failed */
TEST(txn_amend_first_write_gh0696, amend_then_commit) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  ASSERT_TRUE(make_db(kDb));

  mdbx::env_managed env = open_rw(kDb);
  mdbx::txn_managed txn = env.start_read();

  /* the first write transaction of this environment handle: the amendment starts the basal
   * transaction and must return a usable handle */
  ASSERT_TRUE(txn.amend(false));
  must_not_be_invalid(txn.handle());

  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, (MDBX_db_flags_t)0, &dbi));
  char kb[8], vb[16];
  snprintf(kb, sizeof kb, "k0");
  snprintf(vb, sizeof vb, "%s", kAmendedValue);
  MDBX_val key = {kb, strlen(kb)}, data = {vb, strlen(vb)};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT));
  EXPECT_NO_THROW(txn.commit());

  /* the terminated amendment must not leak the write lock */
  must_unlock(env.handle());

  /* the committed amendment must be readable back */
  MDBX_txn *rtxn = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &rtxn, nullptr));
  if (rtxn) {
    MDBX_val fetched = {nullptr, 0};
    EXPECT_EQ(MDBX_SUCCESS, mdbx_get(rtxn, dbi, &key, &fetched));
    if (fetched.iov_base && fetched.iov_len == strlen(kAmendedValue)) {
      EXPECT_EQ(0, memcmp(fetched.iov_base, kAmendedValue, fetched.iov_len));
    } else {
      ADD_FAILURE() << "the amended value did not read back (iov_len=" << fetched.iov_len << ")";
    }
    EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_abort(rtxn));
  }
}

/* the same first-write amendment terminated by an abort: the abort must succeed and the write
 * lock must be released for the other writers */
TEST(txn_amend_first_write_gh0696, amend_then_abort) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  ASSERT_TRUE(make_db(kDb));

  mdbx::env_managed env = open_rw(kDb);
  mdbx::txn_managed txn = env.start_read();

  ASSERT_TRUE(txn.amend(false));
  must_not_be_invalid(txn.handle());
  EXPECT_NO_THROW(txn.abort());

  /* the aborted amendment must not leak the write lock */
  must_unlock(env.handle());
}

/* the control: the amendment after a write transaction that mdbx_txn_begin_ex() started - the
 * signature is already set, the amendment must keep working with and without the fix */
TEST(txn_amend_first_write_gh0696, amend_after_write_txn) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  ASSERT_TRUE(make_db(kDb));

  mdbx::env_managed env = open_rw(kDb);
  {
    mdbx::txn_managed wtxn = env.start_write();
    ASSERT_NO_THROW(wtxn.abort());
  }

  mdbx::txn_managed txn = env.start_read();
  ASSERT_TRUE(txn.amend(false));
  must_not_be_invalid(txn.handle());
  EXPECT_NO_THROW(txn.abort());
  must_unlock(env.handle());
}
