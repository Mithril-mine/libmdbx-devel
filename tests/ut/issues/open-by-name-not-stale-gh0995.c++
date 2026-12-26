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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/995 "a handle opened by name
// stays stale in the builds without MDBX_ENABLE_DBI_LOCKFREE": with the option off, the locking slowpath
// of mdbx_dbi_open() (dbi_open_locked(), the already-open leg) fetched the named record from the
// transaction's snapshot and returned MDBX_SUCCESS with the lazy import's DBI_STALE mark still set,
// where the lockfree fastpath of dbi_open() discharges the mark on the same outcome - an option changes
// the cost, never the semantics (AGENTS.md, "Code style, correctness and performance" -
// the twins of a conditional structure).
//
// The user-visible face of the leftover mark: mdbx_dbi_flags_ex() of the just opened handle took its
// stale-handle leg - the presence lookup over the transaction's snapshot (the absent-in-snapshot check
// of https://github.com/Mithril-mine/libmdbx-devel/issues/630) - instead of the cache-served answer.
// In a parked read transaction (mdbx_txn_park(), autounpark off) the lookup is refused with MDBX_BAD_TXN;
// in a plain one it answers MDBX_SUCCESS with the MDBX_DBI_STALE state of a handle the open had just
// refreshed. Both scenarios pin the not-stale contract here: MDBX_SUCCESS with the zeroed state, and
// a succeeding mdbx_cursor_bind() over the handle - the data path served it from the transaction's
// cache all along (dbi_check() of a valid, unchanged handle).
//
// The unit is red in the alt-options build (MDBX_ENABLE_DBI_LOCKFREE=OFF) over the engine without the
// slowpath's discharge, green with it; in the default builds the fastpath served the same answers
// before the fix. A single thread holds the reader across the writer's transactions: the environment
// is opened with MDBX_NOSTICKYTHREADS, with which the read/write overlap and reader-slot checks are
// skipped (src/txn-basal.c, src/txn-ro.c; the MDBX_NOSTICKYTHREADS option in mdbx.h), so the sequential
// interleave of the open reader with the write transactions needs no second thread.

namespace {

const char *const kDb = "issue995.mdbx";
const char *const kTable = "t";
const char kKey[] = "k";
const char kValue[] = "v";

mdbx::env_managed open_env() {
  return mdbx::env_managed(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
      mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
}

/* Creates the named table with one pair and commits, so the table is present in the environment's
 * registry and a later mdbx_dbi_open() by name takes the already-open leg (the fetch of the named
 * record) of either the lockfree fastpath or the locking slowpath. */
void create_table(mdbx::env_managed &env, const char *name, MDBX_dbi *dbi) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), name, MDBX_DB_DEFAULTS | MDBX_CREATE, dbi), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(txn.handle(), *dbi, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

/* The canonical case in a plain (never parked) read transaction: the open by name answers MDBX_SUCCESS,
 * the handle is not stale - mdbx_dbi_flags_ex() answers MDBX_SUCCESS with the zeroed state (no
 * MDBX_DBI_STALE bit, no snapshot lookup) and mdbx_cursor_bind() binds the handle. */
TEST(open_by_name_not_stale_gh0995, plain_reader) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);

  mdbx::txn_managed reader = env.start_read();
  /* the same registry slot the writer's open took, re-filled by the reader's open by name */
  ASSERT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);

  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u); /* the MDBX_DBI_STALE bit is not set */
  }

  {
    MDBX_cursor *cursor = mdbx_cursor_create(nullptr);
    ASSERT_NE(cursor, nullptr);
    EXPECT_EQ(mdbx_cursor_bind(reader.handle(), cursor, dbi), MDBX_SUCCESS);
    mdbx_cursor_close(cursor);
  }

  ASSERT_NO_THROW(reader.abort());
}

/* The same in a parked read transaction (mdbx_txn_park(), `autounpark=false`, so no call here revives
 * it implicitly): a not-stale handle is answered from the transaction's cache, without the snapshot
 * lookup that refuses a parked transaction with MDBX_BAD_TXN - the answer the stale-marked handle got
 * before the fix. A parked transaction may be aborted at any time. */
TEST(open_by_name_not_stale_gh0995, parked_reader) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);

  mdbx::txn_managed reader = env.start_read();
  /* the same registry slot the writer's open took, re-filled by the reader's open by name */
  ASSERT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);

  ASSERT_EQ(mdbx_txn_park(reader.handle(), false), MDBX_SUCCESS);

  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u); /* the MDBX_DBI_STALE bit is not set */
  }

  {
    MDBX_cursor *cursor = mdbx_cursor_create(nullptr);
    ASSERT_NE(cursor, nullptr);
    EXPECT_EQ(mdbx_cursor_bind(reader.handle(), cursor, dbi), MDBX_SUCCESS);
    mdbx_cursor_close(cursor);
  }

  ASSERT_NO_THROW(reader.abort());
}

} // namespace
