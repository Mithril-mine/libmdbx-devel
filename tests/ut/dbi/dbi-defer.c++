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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

namespace {
mdbx::env_managed make_env(const char *name) {
  const mdbx::path testdb = name;
  mdbx::env::remove(testdb);
  return mdbx::env_managed(testdb, mdbx::create_parameters(),
                           mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
}
} // namespace

TEST(ut_dbi_defer, drop_and_reuse_handle_in_same_txn) {
  const env_files_guard guard({"test-dbi-defer"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  auto env = make_env("test-dbi-defer");
  auto txn = env.start_write();
  auto dropped = txn.create_map("dropped");
  auto neighbor = txn.create_map("neighbor");

  txn.upsert(dropped, "k", "v");
  txn.upsert(neighbor, "k", "keep");
  txn.drop_map("dropped");

  EXPECT_THROW((void)txn.get(dropped, "k"), mdbx::bad_map_id)
      << "using the dropped handle must fail, not silently access data";
  EXPECT_EQ(txn.get(neighbor, "k"), mdbx::slice("keep")) << "neighboring handles stay valid";

  txn.commit();
  env.close();
  mdbx::env::remove("test-dbi-defer");
}

TEST(ut_dbi_defer, drop_commit_then_reopen) {
  const env_files_guard guard({"test-dbi-defer"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  auto env = make_env("test-dbi-defer");
  {
    auto txn = env.start_write();
    auto table = txn.create_map("victim");
    txn.upsert(table, "k", "v");
    txn.commit();
  }
  {
    auto txn = env.start_write();
    txn.drop_map("victim");
    txn.commit();
  }
  {
    auto txn = env.start_read();
    EXPECT_THROW((void)txn.open_map("victim"), mdbx::not_found)
        << "opening by the old name after commit returns NOTFOUND";
  }
  env.close();
  mdbx::env::remove("test-dbi-defer");
}

TEST(ut_dbi_defer, drop_in_read_only_txn) {
  const env_files_guard guard({"test-dbi-defer"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  auto env = make_env("test-dbi-defer");
  {
    auto txn = env.start_write();
    auto table = txn.create_map("victim");
    txn.upsert(table, "k", "v");
    txn.commit();
  }
  {
    auto txn = env.start_read();
    EXPECT_THROW((void)txn.drop_map("victim"), mdbx::permission_denied_or_not_writeable)
        << "schema changes are impossible in a read-only transaction";
  }
  env.close();
  mdbx::env::remove("test-dbi-defer");
}