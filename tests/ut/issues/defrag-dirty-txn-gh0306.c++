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
/// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/306
///
/// mdbx_env_defrag() adopts the write transaction that is open on the calling
/// thread. A moved page that stays in the transaction's dirty list got the
/// committed txnid instead of front_txnid, so at the commit the page no
/// longer read as modifiable and was not queued for writing: the commit
/// returned MDBX_SUCCESS and the new meta named a root whose content never
/// reached the file. After a reopen most keys were gone and the tree was
/// broken. Now a moved dirty page keeps the txnid of a modifiable page.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

namespace {

TEST(defrag_dirty_txn_gh0306, defrag_inside_dirty_write_txn_commits_moved_pages) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0306.mdbx";
  const env_files_guard guard({db.c_str()});
  mdbx::env_managed env(
      db,
      mdbx::env_managed::create_parameters()
          .set_geometry(mdbx::geometry(-1, INT64_C(1) << 20, INT64_C(1) << 28, INT64_C(1) << 20, -1, 4096))
          .set_file_mode_bits(0644),
      mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  char val[120];
  memset(val, 'v', sizeof(val));
  char key[32];
  MDBX_dbi dbi = 0;

  /* the base fill and the half-deletion: retired pages for the defrag */
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  for (int i = 0; i < 4000; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    MDBX_val k = {key, strlen(key)}, v = {val, 100};
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());
  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  for (int i = 0; i < 4000; i += 2) {
    snprintf(key, sizeof(key), "k%08d", i);
    MDBX_val k = {key, strlen(key)};
    ASSERT_EQ(mdbx_del(txn.handle(), dbi, &k, nullptr), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());
  for (int r = 0; r < 3; ++r) {
    txn = env.start_write();
    ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
    val[0] = static_cast<char>('a' + r);
    snprintf(key, sizeof(key), "k%08d", 3999);
    MDBX_val k = {key, strlen(key)}, v = {val, 100};
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(txn.commit());
  }

  /* the write transaction holding dirty pages, then the defrag adopts it */
  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  val[0] = 'z';
  snprintf(key, sizeof(key), "k%08d", 1);
  MDBX_val k = {key, strlen(key)}, v = {val, 100};
  ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);

  MDBX_defrag_result_t r;
  memset(&r, 0, sizeof(r));
  ASSERT_EQ(mdbx_env_defrag(env.handle(), 0, 0, 0, 0, -1, 0, nullptr, nullptr, &r), MDBX_SUCCESS);
  ASSERT_GT(r.pages_moved, 0u) << "the scenario must actually move pages";

  /* the commit must write the moved dirty pages */
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());

  /* reopen: all the remaining keys must be there */
  env = mdbx::env_managed(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().readonly(), false);
  txn = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  size_t found = 0;
  for (int i = 1; i < 4000; i += 2) {
    snprintf(key, sizeof(key), "k%08d", i);
    MDBX_val rk = {key, strlen(key)}, rv;
    found += (mdbx_get(txn.handle(), dbi, &rk, &rv) == MDBX_SUCCESS);
  }
  EXPECT_EQ(found, 2000u);
  snprintf(key, sizeof(key), "k%08d", 1);
  MDBX_val rk = {key, strlen(key)}, rv;
  ASSERT_EQ(mdbx_get(txn.handle(), dbi, &rk, &rv), MDBX_SUCCESS);
  EXPECT_EQ(static_cast<const char *>(rv.iov_base)[0], 'z');
}

} /* namespace */
