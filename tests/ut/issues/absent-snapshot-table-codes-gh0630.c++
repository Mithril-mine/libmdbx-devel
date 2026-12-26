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

#include <cstring>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/630 "table absent in this snapshot":
// the response codes when a named table's record is absent from the transaction's snapshot (the table was
// created after the snapshot began, or is gone from it), and the neighbouring cases of a table dropped or
// dropped-and-recreated under an open older snapshot.
//
// The owner's resolution: the data/table operations over a dbi handle that is unusable in the transaction
// (mdbx_get()/mdbx_put()/mdbx_del(), the cursor operations, mdbx_dbi_rename(), mdbx_dbi_sequence()) answer
// MDBX_BAD_DBI; mdbx_dbi_stat() answers the raw MDBX_NOTFOUND, so the reason (the table is absent from the
// snapshot) is distinguishable from the other errors; and mdbx_dbi_flags_ex() must answer MDBX_NOTFOUND too -
// before the fix it answered MDBX_SUCCESS with the MDBX_DBI_STALE state and the registry's flags of a table
// that the transaction's snapshot does not have. The drop-and-recreate case (the record is present in the
// snapshot, the handle is stale) keeps the MDBX_SUCCESS + MDBX_DBI_STALE answer exactly as it was before
// the fix: the state bit is the sanctioned way to learn that the handle is stale, the reported flags are
// the handle-bind cache's, and the presence lookup writes no cached record and no handle state
// into the transaction (like any page read it bumps the page-get counter and, on a corrupt page,
// marks the transaction failed) - the other-flags re-creation legs pin that mdbx_get() and
// mdbx_dbi_open() keep refusing the other-flags incarnation after the lookup. A drop without a
// re-creation releases the handle, so the operations over its number answer MDBX_BAD_DBI.
//
// A single thread holds the reader across the writer's transactions: the environment is opened with
// MDBX_NOSTICKYTHREADS, with which the read/write overlap and reader-slot checks are skipped
// (src/txn-basal.c, src/txn-ro.c; the MDBX_NOSTICKYTHREADS option in mdbx.h), so the sequential interleave
// of the open reader with the write transactions needs no second thread.

namespace {

const char *const kDb = "issue630.mdbx";
const char *const kTable = "t";
const char *const kGetTable = "g";
const char *const kSequenceTable = "s";
const char *const kCursorTable = "c";
const char *const kFreshTable = "u";
const char kKey[] = "k";
const char kValue[] = "v";

mdbx::env_managed open_env() {
  return mdbx::env_managed(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
      mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
}

/* Creates the named table with the given flags in a fresh write transaction, puts one pair and commits;
 * the dbi handle number is what the reader takes "from another transaction", the libfpta way, without
 * opening the table in its own snapshot. */
void create_table(mdbx::env_managed &env, const char *name, MDBX_dbi *dbi, MDBX_db_flags_t flags) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), name, flags | MDBX_CREATE, dbi), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(txn.handle(), *dbi, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

/* Drops the table and its handle by mdbx_drop(del=true), releasing the dbi slot at the commit. */
void drop_table(mdbx::env_managed &env, MDBX_dbi dbi) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_drop(txn.handle(), dbi, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

/* The keys' bytes a successful mdbx_get() must return. */
void expect_pair(const MDBX_val &value) {
  ASSERT_EQ(value.iov_len, sizeof(kValue) - 1);
  ASSERT_EQ(memcmp(value.iov_base, kValue, sizeof(kValue) - 1), 0);
}

/* The canonical case: the reader's snapshot begins before the tables are created, the handle numbers
 * are cached from the writer's transactions. The legs are ordered so that every state-mutating leg
 * (the gone-marking of a refresh attempt) follows the legs that need the pre-mutation state: the
 * flags_ex lookup does not mutate the handle, the stat leg's refresh marks its handle gone, and each
 * of the item-1 read and data lookups runs over its own still-valid handle, so that each of them
 * passes through the tbl_refresh_absent2baddbi() normalization itself. */
TEST(absent_snapshot_table_codes_gh0630, created_after_snapshot_began) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed reader = env.start_read();
  MDBX_dbi dbi = 0, get_dbi = 0, sequence_dbi = 0, cursor_dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);
  create_table(env, kGetTable, &get_dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(get_dbi, 0);
  create_table(env, kSequenceTable, &sequence_dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(sequence_dbi, 0);
  create_table(env, kCursorTable, &cursor_dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(cursor_dbi, 0);

  /* mdbx_dbi_flags_ex(): MDBX_NOTFOUND for the table absent from the snapshot, with no flags and no
   * state bits - the query answers nothing about a table the snapshot does not have. The answer is
   * idempotent, the query does not invalidate the handle. */
  for (int attempt = 0; attempt < 2; ++attempt) {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_NOTFOUND);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u);
  }

  /* mdbx_dbi_stat(): the raw MDBX_NOTFOUND - the reason is distinguishable from the other errors.
   * This leg's refresh attempt marks its handle gone (the gone state answers MDBX_BAD_DBI for the
   * rest of the transaction), so it runs after the flags_ex legs, which answer from the still-valid
   * handle, and no later leg re-uses this handle number. */
  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(reader.handle(), dbi, &stat, sizeof(stat)), MDBX_NOTFOUND);
  }

  /* The data and table operations of the decision's item 1, each over its own still-valid handle of
   * a table absent from the snapshot: the tbl_refresh_absent2baddbi() normalization inside the
   * operation finds no record and answers MDBX_BAD_DBI. A gone-marked handle (e.g. the one the
   * preceding stat leg has marked) would answer MDBX_BAD_DBI from the handle check, without reaching
   * the normalization - so these legs must not share a handle with it. */
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(reader.handle(), get_dbi, &key, &value), MDBX_BAD_DBI);
    uint64_t sequence = 0;
    EXPECT_EQ(mdbx_dbi_sequence(reader.handle(), sequence_dbi, &sequence, 0), MDBX_BAD_DBI);
    MDBX_cursor *cursor = nullptr;
    EXPECT_EQ(mdbx_cursor_open(reader.handle(), cursor_dbi, &cursor), MDBX_BAD_DBI);
    if (cursor)
      mdbx_cursor_close(cursor);
  }

  /* The write operations in the reader are refused before the snapshot check. */
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1},
             value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
    EXPECT_EQ(mdbx_put(reader.handle(), dbi, &key, &value, MDBX_UPSERT), MDBX_EACCESS);
    EXPECT_EQ(mdbx_del(reader.handle(), dbi, &key, nullptr), MDBX_EACCESS);
  }

  ASSERT_NO_THROW(reader.abort());
}

/* The same scenario, the mdbx_dbi_open() leg: the table exists in the environment, its record is
 * absent from the reader's snapshot - the documented "open, if exists" idiom answers MDBX_NOTFOUND.
 * The leg takes its own reader, for the absent open marks the handle gone in the transaction
 * (the preceding TEST shows the codes that follow such a marking). */
TEST(absent_snapshot_table_codes_gh0630, dbi_open_created_after_snapshot_began) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed reader = env.start_read();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);

  MDBX_dbi reopened = 0;
  EXPECT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_DEFAULTS, &reopened), MDBX_NOTFOUND);

  ASSERT_NO_THROW(reader.abort());
}

/* The table is dropped by a committed write transaction while the reader holds the older snapshot:
 * the commit releases the dbi slot, so the operations over the cached handle number answer
 * MDBX_BAD_DBI, and the reader's own snapshot still serves the table through a fresh open by name. */
TEST(absent_snapshot_table_codes_gh0630, deleted_after_snapshot_began) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed reader = env.start_read();
  drop_table(env, dbi);

  /* The released handle: MDBX_BAD_DBI for the data/table operations and for mdbx_dbi_flags_ex()
   * (the fix's MDBX_NOTFOUND is unreachable here - the answer comes from the handle check). */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_BAD_DBI);
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(reader.handle(), dbi, &stat, sizeof(stat)), MDBX_BAD_DBI);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(reader.handle(), dbi, &key, &value), MDBX_BAD_DBI);
    uint64_t sequence = 0;
    EXPECT_EQ(mdbx_dbi_sequence(reader.handle(), dbi, &sequence, 0), MDBX_BAD_DBI);
    MDBX_cursor *cursor = nullptr;
    EXPECT_EQ(mdbx_cursor_open(reader.handle(), dbi, &cursor), MDBX_BAD_DBI);
    if (cursor)
      mdbx_cursor_close(cursor);
  }

  /* The write operations in the reader are refused before the snapshot check. */
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1},
             value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
    EXPECT_EQ(mdbx_put(reader.handle(), dbi, &key, &value, MDBX_UPSERT), MDBX_EACCESS);
    EXPECT_EQ(mdbx_del(reader.handle(), dbi, &key, nullptr), MDBX_EACCESS);
  }

  /* The reader's snapshot still has the table: a fresh open by name succeeds and serves
   * the pre-drop pair (this leg runs last - it re-registers the handle). */
  {
    MDBX_dbi reopened = 0;
    ASSERT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    ASSERT_EQ(mdbx_get(reader.handle(), reopened, &key, &value), MDBX_SUCCESS);
    expect_pair(value);
  }

  ASSERT_NO_THROW(reader.abort());
}

/* The table is dropped and re-created with the same name and flags by committed write transactions
 * while the reader holds the older snapshot: the record is present in the snapshot (the old
 * incarnation), the handle is stale - mdbx_dbi_flags_ex() keeps the MDBX_SUCCESS + MDBX_DBI_STALE
 * answer, and the reader reads the snapshot's data. */
TEST(absent_snapshot_table_codes_gh0630, dropped_and_recreated_same_name) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed reader = env.start_read();
  drop_table(env, dbi);
  MDBX_dbi recreated = 0;
  create_table(env, kTable, &recreated, MDBX_DB_DEFAULTS);
  /* the re-created table re-uses the released slot, so the cached number is the fresh handle */
  ASSERT_EQ(recreated, dbi);

  /* mdbx_dbi_flags_ex(): the record is in the snapshot, the handle is stale - the preservation leg,
   * the answer stays MDBX_SUCCESS with the MDBX_DBI_STALE state bit. */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, MDBX_DBI_STALE);
  }

  /* The rest of the surface serves the snapshot's table. */
  {
    MDBX_dbi reopened = 0;
    EXPECT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS);
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(reader.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(reader.handle(), dbi, &key, &value), MDBX_SUCCESS);
    expect_pair(value);
    uint64_t sequence = 0;
    EXPECT_EQ(mdbx_dbi_sequence(reader.handle(), dbi, &sequence, 0), MDBX_SUCCESS);
  }

  ASSERT_NO_THROW(reader.abort());
}

/* The table is dropped and re-created with a different flags' set (+MDBX_DUPSORT) by committed
 * write transactions while the reader holds the older snapshot: the record is present in the
 * snapshot (the old incarnation, without MDBX_DUPSORT), the handle is stale. mdbx_dbi_flags_ex()
 * answers exactly as it did before the presence lookup appeared - MDBX_SUCCESS + MDBX_DBI_STALE
 * with the handle-bind cache's flags (the fresh incarnation's MDBX_DUPSORT, as the lazy bind
 * cached it) - and the lookup leaves the transaction's cache untouched, so the later answers
 * keep the guards of the other-flags re-creation: mdbx_get() refuses with MDBX_INCOMPATIBLE
 * (the stale handle's bound flags do not match the snapshot's incarnation) and mdbx_dbi_open()
 * by name refuses the requested other-flags set the same way, without any assertion. */
TEST(absent_snapshot_table_codes_gh0630, dropped_and_recreated_other_flags) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed reader = env.start_read();
  drop_table(env, dbi);
  MDBX_dbi recreated = 0;
  create_table(env, kTable, &recreated, MDBX_DUPSORT);
  /* the re-created table re-uses the released slot, so the cached number is the fresh handle */
  ASSERT_EQ(recreated, dbi);

  /* The reader's first touch of the handle: the preservation leg - the answer is the pre-change
   * MDBX_SUCCESS + MDBX_DBI_STALE with the bind cache's flags, and the presence lookup changes
   * nothing in the transaction (a faultily-cached snapshot's incarnation would answer 0 here and
   * would discharge the guards of the legs below). */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, MDBX_DUPSORT);
    EXPECT_EQ(state, MDBX_DBI_STALE);
  }

  /* The guards downstream keep the base's answers: the get over the stale handle refuses - the
   * bound flags' set differs from the snapshot's incarnation - and the open by name with the
   * re-created table's flags refuses the same way ("dropped and recreated with different flags"). */
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(reader.handle(), dbi, &key, &value), MDBX_INCOMPATIBLE);
    MDBX_dbi reopened = 0;
    EXPECT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DUPSORT, &reopened), MDBX_INCOMPATIBLE);
  }

  /* The re-bind by name with the bare MDBX_DB_ACCEDE is refused (issue 1003): the acceded open
   * binds the environment's flags, and the reader's snapshot still holds the table with the
   * pre-re-creation flags - the old tree would be served with the new comparators. An error
   * instead of a silently wrong handle; no assertion fires on the checking builds. */
  {
    MDBX_dbi acceded = 0;
    EXPECT_EQ(mdbx_dbi_open(reader.handle(), kTable, MDBX_DB_ACCEDE, &acceded), MDBX_INCOMPATIBLE);
  }

  ASSERT_NO_THROW(reader.abort());
}

/* The stale-handle lookup of mdbx_dbi_flags_ex() cannot run in a parked read transaction
 * (mdbx_txn_park(), the public API, without the auto-unpark option): the lookup searches the
 * transaction's snapshot (the MAIN_DBI tree) and the search refuses a parked transaction with
 * MDBX_BAD_TXN, the outputs zeroed. A handle that is not stale is answered from the transaction's
 * cache in the same parked transaction - MDBX_SUCCESS, without the lookup and without any
 * transaction-state check. The transaction is parked with `autounpark=false`, so no call here
 * revives it implicitly; a parked transaction may be aborted at any time. */
TEST(absent_snapshot_table_codes_gh0630, parked_transaction_stale_handle) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  /* The reader's snapshot has this table: the reader binds it by name, the handle stays not stale
   * - the cache-served leg of the parked transaction. */
  MDBX_dbi fresh = 0;
  create_table(env, kFreshTable, &fresh, MDBX_DB_DEFAULTS);
  ASSERT_NE(fresh, 0);
  mdbx::txn_managed reader = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(reader.handle(), kFreshTable, MDBX_DB_DEFAULTS, &fresh), MDBX_SUCCESS);

  /* The stale handle: the table is created after the snapshot began, the handle number is cached
   * from the writer's transaction and was never touched by the reader. */
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi, MDBX_DB_DEFAULTS);
  ASSERT_NE(dbi, 0);
  ASSERT_NE(dbi, fresh);

  ASSERT_EQ(mdbx_txn_park(reader.handle(), false), MDBX_SUCCESS);

  /* The stale-handle leg: the lookup over the parked transaction's snapshot is refused. */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), dbi, &flags, &state), MDBX_BAD_TXN);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u);
  }

  /* The not-stale handle: answered from the transaction's cache in the same parked transaction. */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(reader.handle(), fresh, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u);
  }

  ASSERT_NO_THROW(reader.abort());
}

} // namespace
