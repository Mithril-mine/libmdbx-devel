/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/757
//
// cursor_del() marks the transaction MDBX_TXN_ERROR at its fail: label and cursor_put() at its
// dupsort_error: label, but each of the two has one exit after the change that returned its error
// unmarked: the audit validation at the end (the CHECKS2_ENABLED tail, gated by the runtime
// MDBX_DBG_AUDIT flag). When that validation fails after the record is deleted or replaced, the
// error returned to the caller left the transaction committable, and a commit kept the change -
// unlike every other error exit of the two functions and unlike the cut APIs, which mark by the
// count of the table (INV-CUT-COUNT of docs/engineering/libmdbx-invariants/verification-catalog.md). The fix routes the
// failing result of the tail validation to the same fail:/dupsort_error: mark.
//
// A genuine failure of the validation is an engine defect or a corruption the earlier checks did
// not catch, and none is arrangeable from the outside. The fault sites on the validation result
// stand in for its failure on a build without the audit, the same way cut-txn-error-probes does
// for the cut APIs (docs/engineering/probe-bus.md): cursor_del_after_delete_err at the tail of
// cursor_del(), and cursor_put_after_put_err at the tail of cursor_put(). Each leg arms the site,
// runs the operation, and pins the contract: the injected error propagates, the transaction is
// marked, the commit refuses with MDBX_BAD_TXN, and a fresh reader sees the record as it was
// before the rolled back operation.
//
// Requires a probes-enabled build: the failures are injected via the probe-bus fault sites.

namespace {

const char *const kDb = "issue0757.mdbx";
const char *const kDelFault = "cursor_del_after_delete_err";
const char *const kPutFault = "cursor_put_after_put_err";

/* The plain tables the legs run on: no DUPSORT sub-cursor and no nested call, so each leg's fault
 * site is hit exactly once. The put leg writes a value of a different length: an equal-length
 * MDBX_CURRENT put rewrites the node in place and returns before the tail (the `current:` leg of
 * cursor_put(), src/cursor-mut.c), never reaching the site; the different length forces the node's
 * deletion and reinsertion, whose success path passes through the tail where the site sits. The
 * del leg runs on a two-record table: with a single record the delete empties the tree, the
 * empty-root branch of tree_rebalance() (src/tree-ops.c) marks the cursor poor, and cursor_del()
 * returns MDBX_SUCCESS at its `mc->top < 0` bail-out (src/cursor-mut.c) before the tail; with two
 * records the root leaf keeps one key, is not rebalanced, and the del flows through the tail where
 * the site sits. */
void load_one(mdbx::env_managed &env, const char *key, const char *value) {
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  MDBX_val k = {const_cast<char *>(key), strlen(key)};
  MDBX_val v = {const_cast<char *>(value), strlen(value)};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
}

/* After the failed operation: the transaction is marked, its commit refuses and the record is
 * on the disk as the previous commit left it. */
void expect_poisoned_txn_and_intact_record(mdbx::env_managed &env, mdbx::txn_managed &txn, const char *key,
                                           const char *value) {
  EXPECT_NE(0, mdbx_txn_flags(txn.handle()) & MDBX_TXN_ERROR)
      << "an error returned after the change must mark the transaction";
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); }))
      << "the failed operation must not leave the transaction committable";
  mdbx::txn_managed verify = env.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(verify.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  MDBX_val k = {const_cast<char *>(key), strlen(key)};
  MDBX_val v = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(verify.handle(), dbi, &k, &v)) << "the record must survive the rollback";
  EXPECT_EQ(strlen(value), v.iov_len);
  EXPECT_EQ(0, memcmp(v.iov_base, value, v.iov_len));
}

} // namespace

/* The delete leg: the audit validation of the del tail fails after the record is deleted; the
 * error must leave the transaction not committable. */
TEST(del_put_error_poisons_txn_gh0757, del_after_delete) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  /* Two records: with a single one the delete would empty the tree and the del tail's
   * `mc->top < 0` bail-out would return MDBX_SUCCESS before the fault site. The second record
   * leaves the checks' meaning unchanged: the first record is the one the del changes and the
   * one the rollback must restore, the commit refuses for the marked transaction either way. */
  ASSERT_NO_FATAL_FAILURE(load_one(env, "key-0757", "value-0757"));
  ASSERT_NO_FATAL_FAILURE(load_one(env, "key-0757-a", "value-0757-a"));

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  MDBX_val key;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_FIRST));

  int rc;
  {
    const mdbx_tst::faults_guard disarm{kDelFault};
    mdbx_tst::arm_fault(kDelFault, MDBX_EIO);
    rc = mdbx_cursor_del(mc.handle(), MDBX_CURRENT);
  }
  ASSERT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
  ASSERT_NO_FATAL_FAILURE(expect_poisoned_txn_and_intact_record(env, txn, "key-0757", "value-0757"));
}

/* The put leg: the audit validation of the put tail fails after the record is rewritten with the
 * new value; the error must leave the transaction not committable. */
TEST(del_put_error_poisons_txn_gh0757, put_after_change) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  ASSERT_NO_FATAL_FAILURE(load_one(env, "key-0757", "value-0757"));

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  MDBX_val key = {const_cast<char *>("key-0757"), 8};
  MDBX_val val = {const_cast<char *>("value-7777777"), 13};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));

  int rc;
  {
    const mdbx_tst::faults_guard disarm{kPutFault};
    mdbx_tst::arm_fault(kPutFault, MDBX_EIO);
    rc = mdbx_cursor_put(mc.handle(), &key, &val, MDBX_CURRENT);
  }
  ASSERT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
  ASSERT_NO_FATAL_FAILURE(expect_poisoned_txn_and_intact_record(env, txn, "key-0757", "value-0757"));
}
