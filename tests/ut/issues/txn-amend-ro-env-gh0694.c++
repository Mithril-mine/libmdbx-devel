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
#include "../../support/lck-unwritable.h++"
#include "../../support/timeout-skip.h++"

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <cstdio>
#include <cstring>

/* mdbx_txn_amend() on a read-only environment used to take the write lock
 * and then dereference the absent basal transaction, crashing the process
 * instead of answering an error (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/694): every check of
 * the entry passes a read-only transaction of a read-only environment, the
 * lck-file is mapped writable whatever MDBX_RDONLY, and the neighboring
 * entries (mdbx_txn_begin, mdbx_txn_lock, mdbx_env_set_flags) refuse the
 * same state with MDBX_EACCESS before any lock is taken. The fix refuses
 * with MDBX_EACCESS before the park of the read transaction, so a refused
 * call leaves the transaction as it was and takes no lock. Both kinds of
 * the read-only environment are pinned: with a lock file, and lck-less
 * (the mdbx_tst::lck_unwritable induction of the lck_setup() fallback),
 * where only the MDBX_TXN_TRY form reaches the lock at all. The lck-less
 * induction is verified behaviorally (a lck-less environment has no reader
 * table, so mdbx_env_info_ex() answers INT32_MAX): root bypasses the file
 * permissions, and a bypassed induction must fail loudly, not duplicate
 * the locked leg silently (tests/AGENTS.md, "SourceCraft CI cubes run
 * their steps as root"). */

namespace {

const char *const kDb = "issue_gh0694.db";
const char *const kLck = "issue_gh0694.db-lck";

/* seeds the database file with the three records; asserts nothing (an
 * ASSERT in a helper would only leave the helper) - reports through the
 * bool, the destructors unwind the opened handles */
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
  for (unsigned k = 0; k < 3; ++k) {
    snprintf(kb, sizeof kb, "k%u", k);
    snprintf(vb, sizeof vb, "v%u", k);
    MDBX_val key = {kb, strlen(kb)}, data = {vb, strlen(vb)};
    if (!mdbx_tst_expect_ok(mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT), "mdbx_put(seed)"))
      return false;
  }
  if (!mdbx_tst_expect_ok(mdbx_tst_rc_of([&] { txn.commit(); }), "mdbx_txn_commit(seed)"))
    return false;
  return mdbx_tst_expect_ok(mdbx_tst_rc_of([&] { env.close(); }), "mdbx_env_close(seed)");
}

/* the behavioral engagement check of the lck-less induction: a lck-less
 * environment has no reader table, so mi_numreaders answers INT32_MAX */
bool must_be_lckless(MDBX_env *env) {
  MDBX_envinfo info = {};
  if (!mdbx_tst_expect_ok(mdbx_env_info_ex(env, nullptr, &info, sizeof(info)), "mdbx_env_info_ex(engagement)"))
    return false;
  if (info.mi_numreaders != INT32_MAX) {
    ADD_FAILURE() << "the lck-less mode was not reached (mi_numreaders=" << info.mi_numreaders
                  << ", the induction was bypassed)";
    return false;
  }
  return true;
}

/* the read-only transaction stays usable after the refused amendment: a
 * cursor walks exactly the three seeded records */
bool must_be_usable(MDBX_txn *txn) {
  MDBX_dbi dbi;
  if (!mdbx_tst_expect_ok(mdbx_dbi_open(txn, nullptr, (MDBX_db_flags_t)0, &dbi), "mdbx_dbi_open(check)"))
    return false;
  MDBX_cursor *mc = nullptr;
  if (!mdbx_tst_expect_ok(mdbx_cursor_open(txn, dbi, &mc), "mdbx_cursor_open(check)"))
    return false;
  MDBX_val key, data;
  unsigned visited = 0;
  int rc = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST);
  for (; rc == MDBX_SUCCESS; ++visited)
    rc = mdbx_cursor_get(mc, &key, &data, MDBX_NEXT);
  mdbx_cursor_close(mc);
  if (rc != MDBX_NOTFOUND)
    ADD_FAILURE() << "the cursor walk ended with " << rc << " instead of MDBX_NOTFOUND";
  if (visited != 3)
    ADD_FAILURE() << "expected the three seeded records, walked " << visited;
  return rc == MDBX_NOTFOUND && visited == 3;
}

/* the retry answers the same refusal: the refused call left the
 * transaction usable and the environment unchanged. The nullptr
 * expectation pins the *ptxn contract against a future regression, it is
 * not a lock-leak check (the refusal precedes the park and the lock). */
void must_refuse_again(MDBX_txn *txn, MDBX_txn_flags_t flags) {
  MDBX_txn *wtxn = nullptr;
  EXPECT_EQ(MDBX_EACCESS, mdbx_txn_amend(txn, &wtxn, flags, nullptr));
  EXPECT_EQ(nullptr, wtxn);
}

} // namespace

/* the read-only environment with a lock file: the plain form of the call
 * used to take the write lock and crash */
TEST(txn_amend_ro_env_gh0694, with_lockfile) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  ASSERT_TRUE(make_db(kDb));

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0),
                        mdbx::operate_parameters().readonly(), false);
  /* the locked environment has a reader table: the engagement of this leg */
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)));
  ASSERT_NE(INT32_MAX, info.mi_numreaders) << "the locked mode was not reached";

  mdbx::txn_managed txn = env.start_read();
  {
    /* the amendment is pinned to refuse (MDBX_EACCESS, before the park and
     * the lock): the read handle stays the transaction's own, so the raw
     * call on the managed handle is safe here */
    MDBX_txn *wtxn = nullptr;
    EXPECT_EQ(MDBX_EACCESS, mdbx_txn_amend(txn.handle(), &wtxn, (MDBX_txn_flags_t)0, nullptr));
    EXPECT_EQ(nullptr, wtxn);
  }
  ASSERT_TRUE(must_be_usable(txn.handle()));
  must_refuse_again(txn.handle(), (MDBX_txn_flags_t)0);
}

/* the lck-less read-only environment: without MDBX_TXN_TRY the park
 * refused MDBX_EPERM before any lock; the TRY form skipped the park, took
 * the lock and crashed */
TEST(txn_amend_ro_env_gh0694, lckless_try) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
#if !defined(_WIN32)
  if (::geteuid() == 0)
    GTEST_SKIP() << "the lck-less mode cannot be induced via file permissions under root";
#endif
  ASSERT_TRUE(make_db(kDb));

  /* declared before the environment: on the unwind the environment closes
   * first and the lck mode is restored after */
  const mdbx_tst::lck_unwritable induction(kLck);

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0),
                        mdbx::operate_parameters().readonly().exclusive(), false);
  ASSERT_TRUE(must_be_lckless(env.handle()));

  mdbx::txn_managed txn = env.start_read();
  {
    /* the amendment is pinned to refuse (MDBX_EACCESS, before the park and
     * the lock): the read handle stays the transaction's own, so the raw
     * call on the managed handle is safe here */
    MDBX_txn *wtxn = nullptr;
    EXPECT_EQ(MDBX_EACCESS, mdbx_txn_amend(txn.handle(), &wtxn, MDBX_TXN_TRY, nullptr));
    EXPECT_EQ(nullptr, wtxn);
  }
  ASSERT_TRUE(must_be_usable(txn.handle()));
  must_refuse_again(txn.handle(), MDBX_TXN_TRY);
}
