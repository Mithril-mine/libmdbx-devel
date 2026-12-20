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

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/69
// mdbx_drop(txn, FREE_DBI, ...) was accepted and unconditionally ran
// tbl_purge() on the GC handle before the `dbi < CORE_DBS` check, destroying
// the garbage-collection tree — permanently leaking every page the GC tracked
// and corrupting page accounting — while returning MDBX_SUCCESS. The GC table
// must be refused up front.

#define FREE_DBI 0

static void remove_db(const char *path) {
  try {
    mdbx::env::remove(path);
  } catch (const mdbx::error &) {
    /* the test database is not required to exist beforehand */
  }
}

static bool populate_gc(mdbx::env_managed &env) {
  /* Insert in one write transaction, delete in a separate one, so that the
   * discarded pages are tracked by the GC tree (as in the issue's reproducer). */
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn.handle(), "main", MDBX_CREATE, &dbi) != MDBX_SUCCESS) {
    EXPECT_NO_THROW(txn.abort());
    return false;
  }
  for (int i = 0; i < 20000; ++i) {
    char kb[24], vb[24];
    const int kn = snprintf(kb, sizeof kb, "key%08d", i);
    const int vn = snprintf(vb, sizeof vb, "val%08d", i);
    MDBX_val key = {kb, (size_t)kn};
    MDBX_val val = {vb, (size_t)vn};
    if (mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT) != MDBX_SUCCESS) {
      EXPECT_NO_THROW(txn.abort());
      return false;
    }
  }
  if (mdbx_tst_rc_of([&] { txn.commit(); }) != MDBX_SUCCESS)
    return false; /* the failed commit has ended the transaction itself */

  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  mdbx::cursor_managed mc;
  if (mdbx_cursor_bind(txn.handle(), mc.handle(), dbi) != MDBX_SUCCESS) {
    EXPECT_NO_THROW(txn.abort());
    return false;
  }
  MDBX_val key = {}, data = {};
  int rc;
  while ((rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT)) == MDBX_SUCCESS) {
    if ((rc = mdbx_cursor_del(mc.handle(), MDBX_put_flags_t(0))) != MDBX_SUCCESS) {
      mc.close();
      EXPECT_NO_THROW(txn.abort());
      return false;
    }
  }
  mc.close();
  if (rc != MDBX_NOTFOUND) {
    EXPECT_NO_THROW(txn.abort());
    return false;
  }
  if (mdbx_tst_rc_of([&] { txn.commit(); }) != MDBX_SUCCESS)
    return false; /* the failed commit has ended the transaction itself */
  return true;
}

TEST(gc_handle_guard_gh0069, free_dbi_drop_is_rejected_and_gc_survives) {
  const env_files_guard guard({"issue69.mdbx", "issue308.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue69.mdbx";
  remove_db(testdb);

  mdbx::env_managed env(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io(), false);
  ASSERT_TRUE(populate_gc(env)) << "could not populate the GC tree";

  mdbx::txn_managed txn = env.start_write();
  MDBX_stat st;
  std::memset(&st, 0, sizeof(st));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), FREE_DBI, &st, sizeof(st)));
  const uint64_t entries_before = st.ms_entries;
  ASSERT_GT(entries_before, 0u) << "the GC tree should have tracked discarded pages";

  /* Clearing (or dropping) the GC table must be refused, not executed. */
  EXPECT_EQ(MDBX_EACCESS, mdbx_drop(txn.handle(), FREE_DBI, false)) << "mdbx_drop(FREE_DBI) must be rejected";

  std::memset(&st, 0, sizeof(st));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), FREE_DBI, &st, sizeof(st)));
  EXPECT_EQ(entries_before, st.ms_entries) << "the GC tree must survive a rejected drop";

  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

// Follow-up https://github.com/Mithril-mine/libmdbx-devel/issues/308
// mdbx_dbi_open(MDBX_CHK_GC, MDBX_CREATE) on an empty GC took the "re-create an
// empty table" branch of dbi_bind(): it reset the GC flags to 0 and the commit
// stored them in a steady meta, so every later write transaction failed with
// MDBX_INCOMPATIBLE and the next open with MDBX_CORRUPTED. Like the drop above,
// MDBX_CREATE must be refused for the GC.

namespace {

/* Deletes the database before the test and on every exit path of it. */
struct db_remover {
  const char *const path;
  explicit db_remover(const char *pathname) : path(pathname) { remove_db(path); }
  ~db_remover() { remove_db(path); }
};

} // namespace

TEST(gc_handle_guard_gh0069, gc_open_with_create_is_rejected) {
  const env_files_guard guard({"issue69.mdbx", "issue308.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const db_remover cleanup("issue308.mdbx");
  char kb[] = "key", vb[] = "value";
  {
    mdbx::env_managed env(cleanup.path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io(), false);

    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = MDBX_dbi(0xdeadbeef);
    EXPECT_EQ(MDBX_EACCESS, mdbx_dbi_open(txn.handle(), (const char *)MDBX_CHK_GC, MDBX_CREATE, &dbi))
        << "MDBX_CREATE must be refused for the GC";
    /* A real change, so the commit writes a steady meta (with the GC flags). */
    MDBX_dbi main_dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
    MDBX_val key = {kb, sizeof(kb)}, data = {vb, sizeof(vb)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &key, &data, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());

    ASSERT_NO_THROW(txn = env.start_write()) << "the next write transaction must start (the GC flags must be intact)";
    ASSERT_NO_THROW(txn.abort());
  }

  mdbx::env_managed env;
  const auto reopen = [&] {
    env = mdbx::env_managed(cleanup.path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().write_file_io(), false);
  };
  ASSERT_NO_THROW(reopen()) << "the database must reopen (the steady meta must not be corrupted)";
  mdbx::txn_managed reader = env.start_read();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(reader.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  MDBX_val key = {kb, sizeof(kb)}, data;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(reader.handle(), main_dbi, &key, &data)) << "the last commit must not be lost";
  EXPECT_EQ(sizeof(vb), data.iov_len);
}
