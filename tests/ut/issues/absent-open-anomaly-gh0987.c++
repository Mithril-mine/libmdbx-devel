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

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/987 "A table absent from the snapshot:
// mdbx_dbi_stat() answers MDBX_SUCCESS and mdbx_get() answers MDBX_BAD_VALSIZE after another reader's absent open":
// several long-lived readers share one environment, their snapshots predate a named table, and one reader's
// mdbx_dbi_open() of that table (absent from its snapshot) answers MDBX_NOTFOUND through the gone path of
// dbi_open_locked(). The gone path released the environment-side dbi slot of the table that is still open in the
// environment, so the subsequent readers lost the handle: a reader whose snapshot has the table's record got
// MDBX_BAD_DBI from mdbx_dbi_stat()/mdbx_get() where the contract requires MDBX_SUCCESS, and a reader whose
// snapshot predates the record got MDBX_BAD_DBI from mdbx_dbi_stat() where the absent-table contract requires the
// raw MDBX_NOTFOUND (the lemma table-absent-in-snapshot-codes of
// docs/engineering/libmdbx-invariants/verification-catalog.md).
//
// The probe of the issue reused the writer's cached handle number as the output parameter of the absent
// mdbx_dbi_open() leg; the implementation zeroes the output at entry, so the probe's subsequent legs served the
// FREE_DBI (the GC table, MDBX_INTEGERKEY) instead of the created table, and the SUCCESS/BAD_VALSIZE codes of the
// issue are the correct answers for that table. This unit keeps the cached number in dedicated variables, so the
// legs address the created table as the choreography intends.
//
// A single thread holds the readers across the writer's transaction: the environment is opened with
// MDBX_NOSTICKYTHREADS, with which the read/write overlap and reader-slot checks are skipped
// (src/txn-basal.c, src/txn-ro.c; the MDBX_NOSTICKYTHREADS option in mdbx.h), so the sequential interleave
// of the open readers with the write transaction needs no second thread.

namespace {

const char *const kDb = "issue987.mdbx";
const char *const kTable = "t";
/* The "late" table of the public report's scenarios, https://github.com/Mithril-mine/libmdbx/issues/381:
 * the legs below touch it only after a predating reader has taken its snapshot. */
const char *const kLateTable = "late";
const char kKey[] = "k";
const char kValue[] = "v";
/* The second pair of the writer's leg: the record it puts only after the predating reader's failed open. */
const char kLateKey2[] = "k2";
const char kValueLate2[] = "v2";

mdbx::env_managed open_env() {
  return mdbx::env_managed(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
      mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
}

/* Creates the named table in a write transaction, puts one pair and commits; the dbi handle number is what the
 * readers take "from another transaction", the libfpta way, without opening the table in their own snapshots. */
void create_table(mdbx::env_managed &env, const char *name, MDBX_dbi *dbi) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), name, MDBX_CREATE, dbi), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(txn.handle(), *dbi, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

/* The bytes a successful mdbx_get() must return: the unit's pair by default, or the pair the caller names. */
void expect_pair(const MDBX_val &value, const char *expect = kValue, size_t expect_len = sizeof(kValue) - 1) {
  ASSERT_EQ(value.iov_len, expect_len);
  ASSERT_EQ(memcmp(value.iov_base, expect, expect_len), 0);
}

/* The issue's choreography: one operation per long-lived reader, in the issue's order, with the absent
 * mdbx_dbi_open() leg (its gone path) preceding the stat leg and the readers that only then touch the handle.
 * The readers whose snapshots predate the table must keep the absent-table answers of the contract, and the
 * readers whose snapshots have the table's record must be served by it. */
TEST(absent_open_anomaly_gh0987, first_touch_order) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  /* The nine long-lived readers of the issue, their snapshots predate the table. */
  mdbx::txn_managed r_flags = env.start_read();
  mdbx::txn_managed r_seq = env.start_read();
  mdbx::txn_managed r_get = env.start_read();
  mdbx::txn_managed r_getex = env.start_read();
  mdbx::txn_managed r_copen = env.start_read();
  mdbx::txn_managed r_cbind = env.start_read();
  mdbx::txn_managed r_open = env.start_read();
  mdbx::txn_managed r_stat = env.start_read();
  mdbx::txn_managed r_all = env.start_read();

  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);

  /* The readers whose snapshots have the table's record; they begin only touching the handle after the
   * absent-open leg below, as the issue's step 6 describes. */
  mdbx::txn_managed fresh_stat = env.start_read();
  mdbx::txn_managed fresh_get = env.start_read();

  /* First touch, one long-lived reader per operation, the issue's order: the legs before the absent open
   * answer the canonical absent-table codes (pinned by the gh0630 unit), the absent open itself answers
   * MDBX_NOTFOUND through the gone path - and must leave the still-open table's slot alone. */
  {
    unsigned flags = 0xABAD, state = 0xABAD;
    EXPECT_EQ(mdbx_dbi_flags_ex(r_flags.handle(), dbi, &flags, &state), MDBX_NOTFOUND);
    EXPECT_EQ(flags, 0u);
    EXPECT_EQ(state, 0u);
  }
  {
    uint64_t sequence = 0;
    EXPECT_EQ(mdbx_dbi_sequence(r_seq.handle(), dbi, &sequence, 0), MDBX_BAD_DBI);
  }
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(r_get.handle(), dbi, &key, &value), MDBX_BAD_DBI);
    EXPECT_EQ(mdbx_get_ex(r_getex.handle(), dbi, &key, &value, nullptr), MDBX_BAD_DBI);
  }
  {
    MDBX_cursor *cursor = nullptr;
    EXPECT_EQ(mdbx_cursor_open(r_copen.handle(), dbi, &cursor), MDBX_BAD_DBI);
    if (cursor)
      mdbx_cursor_close(cursor);
    cursor = mdbx_cursor_create(nullptr);
    ASSERT_NE(cursor, nullptr);
    EXPECT_EQ(mdbx_cursor_bind(r_cbind.handle(), cursor, dbi), MDBX_BAD_DBI);
    mdbx_cursor_close(cursor);
  }
  {
    /* The dedicated output: the cached number must survive this leg for the subsequent readers. */
    MDBX_dbi absent = 0;
    EXPECT_EQ(mdbx_dbi_open(r_open.handle(), kTable, MDBX_DB_DEFAULTS, &absent), MDBX_NOTFOUND);
  }

  /* The issue's step 5: the stat leg runs last, its first touch after the absent open. The table's record is
   * absent from this reader's snapshot - the contract's answer is the raw MDBX_NOTFOUND; the released slot
   * answered MDBX_BAD_DBI instead. */
  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(r_stat.handle(), dbi, &stat, sizeof(stat)), MDBX_NOTFOUND);
  }

  /* The issue's step 6, the readers whose snapshots have the table's record: with the slot released by the
   * absent open they lost the handle (MDBX_BAD_DBI), where the contract serves them the snapshot's data. */
  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(fresh_stat.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
    EXPECT_EQ(mdbx_get(fresh_get.handle(), dbi, &key, &value), MDBX_SUCCESS);
    if (value.iov_base)
      expect_pair(value);
  }

  /* The follow-up reader of the issue's step 6, its snapshot predates the table: the same split answers. */
  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(r_all.handle(), dbi, &stat, sizeof(stat)), MDBX_NOTFOUND);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(r_all.handle(), dbi, &key, &value), MDBX_BAD_DBI);
    MDBX_dbi absent = 0;
    EXPECT_EQ(mdbx_dbi_open(r_all.handle(), kTable, MDBX_DB_DEFAULTS, &absent), MDBX_NOTFOUND);
  }
}

/* The control: without a reader's absent open, the handle of a table that the snapshot has serves the data,
 * and a reader whose snapshot predates the table keeps the absent-table answers. */
TEST(absent_open_anomaly_gh0987, no_absent_open_control) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed predating = env.start_read();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed fresh = env.start_read();

  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(fresh.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
    ASSERT_EQ(mdbx_get(fresh.handle(), dbi, &key, &value), MDBX_SUCCESS);
    expect_pair(value);
  }
  {
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(predating.handle(), dbi, &stat, sizeof(stat)), MDBX_NOTFOUND);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
    EXPECT_EQ(mdbx_get(predating.handle(), dbi, &key, &value), MDBX_BAD_DBI);
  }
}

/* The failed opens over a slot found by the name scan (a foreign, live slot) answer their codes without
 * closing the slot in the environment: the other holders keep the handle.
 *
 * The leg (a): the opening of an existing table with other persistent flags, without MDBX_DB_ACCEDE and
 * MDBX_CREATE, is refused with MDBX_INCOMPATIBLE (the flags-mismatch re-validation sends it to the
 * locking slowpath), and the readers whose snapshots have the table's record keep being served. */
TEST(absent_open_anomaly_gh0987, incompatible_open_keeps_handle) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed opener = env.start_read();
  mdbx::txn_managed reader = env.start_read();

  MDBX_dbi incompatible = 0;
  EXPECT_EQ(mdbx_dbi_open(opener.handle(), kTable, MDBX_REVERSEKEY, &incompatible), MDBX_INCOMPATIBLE);

  MDBX_stat stat;
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(reader.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
  ASSERT_EQ(mdbx_get(reader.handle(), dbi, &key, &value), MDBX_SUCCESS);
  expect_pair(value);
}

/* The leg (b): the table dropped by the same write transaction (the close of the handle is postponed to
 * the txn's commit, mdbx_drop()) is still open in the environment - the re-opening without MDBX_CREATE
 * answers MDBX_NOTFOUND (the handle is slain in this transaction), and the readers whose snapshots have
 * the table's record keep being served until the drop commits. In the default builds the lockfree
 * fastpath of mdbx_dbi_open() answers the same without touching the slot, so this leg goes through the
 * destructive gone path only in the MDBX_ENABLE_DBI_LOCKFREE=OFF builds (the gh0995 precedent). */
TEST(absent_open_anomaly_gh0987, drop_in_same_txn_keeps_handle) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  MDBX_dbi dbi = 0;
  create_table(env, kTable, &dbi);
  ASSERT_NE(dbi, 0);
  mdbx::txn_managed reader = env.start_read();

  mdbx::txn_managed writer = env.start_write();
  MDBX_dbi dropped = 0;
  ASSERT_EQ(mdbx_dbi_open(writer.handle(), kTable, MDBX_DB_DEFAULTS, &dropped), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(writer.handle(), dropped, true), MDBX_SUCCESS);
  MDBX_dbi reopened = 0;
  EXPECT_EQ(mdbx_dbi_open(writer.handle(), kTable, MDBX_DB_DEFAULTS, &reopened), MDBX_NOTFOUND);

  /* The uncommitted drop keeps the slot alive: the readers are served by it. */
  MDBX_stat stat;
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(reader.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
  ASSERT_EQ(mdbx_get(reader.handle(), dbi, &key, &value), MDBX_SUCCESS);
  expect_pair(value);
  ASSERT_NO_THROW(writer.abort());

  /* The aborted drop leaves the handle untouched: a fresh reader is served as before. */
  mdbx::txn_managed fresh = env.start_read();
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(fresh.handle(), dbi, &stat, sizeof(stat)), MDBX_SUCCESS);
}

/* The scenario A of the public report https://github.com/Mithril-mine/libmdbx/issues/381: the failed absent-table
 * open of a predating reader (the gone path, MDBX_NOTFOUND) happens while the writer's transaction that has just
 * created and filled the table is still uncommitted. The failed open belongs to another transaction and must not
 * close the writer's handle: the pre-fix gone path released the slot and the writer's next put answered
 * MDBX_BAD_DBI, losing the table's data of the committed transaction (the failed-open-keeps-env-handle-state lemma
 * of docs/engineering/libmdbx-invariants/verification-catalog.md). */
TEST(absent_open_anomaly_gh0987, writer_handle_survives_absent_open) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  /* The predating reader takes its snapshot before the "late" table exists. */
  mdbx::txn_managed predating = env.start_read();
  mdbx::txn_managed writer = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(writer.handle(), kLateTable, MDBX_CREATE, &dbi), MDBX_SUCCESS);
  ASSERT_NE(dbi, 0);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(writer.handle(), dbi, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  /* The absent open of the writer's uncommitted name answers the absent-table MDBX_NOTFOUND - and must
   * leave the writer's handle alone. */
  MDBX_dbi absent = 0;
  EXPECT_EQ(mdbx_dbi_open(predating.handle(), kLateTable, MDBX_DB_DEFAULTS, &absent), MDBX_NOTFOUND);

  /* The leg's key point: the writer's handle survives the other transaction's failed open, the next put is
   * served (the pre-fix released slot answered MDBX_BAD_DBI) and the transaction commits. The put carries the
   * second, distinct pair - the record given after the failed open itself. */
  MDBX_val key2 = {const_cast<char *>(kLateKey2), sizeof(kLateKey2) - 1};
  MDBX_val value2 = {const_cast<char *>(kValueLate2), sizeof(kValueLate2) - 1};
  ASSERT_EQ(mdbx_put(writer.handle(), dbi, &key2, &value2, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(writer.commit());

  /* A fresh reader is served by the committed table: both the record given before the failed open and the
   * one given after it. */
  mdbx::txn_managed fresh = env.start_read();
  MDBX_dbi reopened = 0;
  ASSERT_EQ(mdbx_dbi_open(fresh.handle(), kLateTable, MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS);
  MDBX_val value_read = {nullptr, 0};
  ASSERT_EQ(mdbx_get(fresh.handle(), reopened, &key, &value_read), MDBX_SUCCESS);
  expect_pair(value_read);
  MDBX_val value2_read = {nullptr, 0};
  ASSERT_EQ(mdbx_get(fresh.handle(), reopened, &key2, &value2_read), MDBX_SUCCESS);
  expect_pair(value2_read, kValueLate2, sizeof(kValueLate2) - 1);
}

/* The scenario B of the public report https://github.com/Mithril-mine/libmdbx/issues/381: the incompatible-flags
 * open (MDBX_INTEGERKEY) of a name absent from the predating reader's snapshot answers MDBX_INCOMPATIBLE and, as
 * any failed open, must not touch the foreign live slot - the reader whose snapshot has the table's record keeps
 * being served by its own handle (the pre-fix gone path released the slot and the newer reader's get answered
 * MDBX_BAD_DBI; the failed-open-keeps-env-handle-state lemma of
 * docs/engineering/libmdbx-invariants/verification-catalog.md). */
TEST(absent_open_anomaly_gh0987, predating_incompatible_open_keeps_newer_handle) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  /* The predating reader takes its snapshot before the "late" table is created and committed. */
  mdbx::txn_managed predating = env.start_read();
  MDBX_dbi dbi = 0;
  create_table(env, kLateTable, &dbi);
  ASSERT_NE(dbi, 0);

  /* The newer reader's snapshot has the table's record: its own open by the name is served. */
  mdbx::txn_managed newer = env.start_read();
  MDBX_dbi newer_dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(newer.handle(), kLateTable, MDBX_DB_DEFAULTS, &newer_dbi), MDBX_SUCCESS);
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
    ASSERT_EQ(mdbx_get(newer.handle(), newer_dbi, &key, &value), MDBX_SUCCESS);
    expect_pair(value);
  }

  /* The flags mismatch of a name absent from this snapshot is the MDBX_INCOMPATIBLE answer - a code, not a
   * release of the slot found by the scan. */
  MDBX_dbi incompatible = 0;
  EXPECT_EQ(mdbx_dbi_open(predating.handle(), kLateTable, MDBX_INTEGERKEY, &incompatible), MDBX_INCOMPATIBLE);

  /* The leg's key point: the newer reader's handle survives the other transaction's failed open. */
  {
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value = {nullptr, 0};
    ASSERT_EQ(mdbx_get(newer.handle(), newer_dbi, &key, &value), MDBX_SUCCESS);
    expect_pair(value);
  }
}

} // namespace
