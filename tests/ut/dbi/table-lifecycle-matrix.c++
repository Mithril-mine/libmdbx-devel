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

#include <cstring>
#include <stdio.h>

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

// The systematic contract matrix of the table-handle lifecycle, the cells of the behavior probe that the issue
// regressions do not pin (the oracle is the contract itself: mdbx.h's retval docs and the
// table-absent-in-snapshot-codes, failed-open-keeps-env-handle-state, dropped-table-recreate-honest-binding,
// dropped-table-handle-close-timing and slain-table-not-resurrected-at-basal-commit lemmas of
// docs/engineering/libmdbx-invariants/verification-catalog.md; the probe ran the 153-cell matrix against both the
// default and the MDBX_ENABLE_DBI_LOCKFREE=OFF builds, with identical answers). The class' origin is the public report
// https://github.com/Mithril-mine/libmdbx/issues/381 (the devel class
// https://github.com/Mithril-mine/libmdbx-devel/issues/987).
//
// The coverage map: this unit pins the foreign-reader serviceability against the writer's actions (A1/A2/A6),
// the same-flags re-create answers (A7, the single-commit shape), the ACCEDE combinations (B), the dead/stale
// handle answers incl. mdbx_dbi_close() (C), the slot's reuse by another name (D), the depth-2 nested phases
// (E1/E2), the parked-transaction answers (F), the maxdbs exhaustion (G) and the family-created ENOMEM commit
// (J). Already pinned by the neighbors and not duplicated here: the absent-table codes - gh0630, the failed
// open keeping the foreign handles (the absent/incompatible opens and the same-txn drop re-open) - gh0987, the
// honest re-create failures and the family-slot lifetimes - gh1003, the slain slot's basal-commit skip - gh1023.
// Block H (a second env instance of the same file in one process) is out of scope here: such an instance
// answers MDBX_BUSY, so the "another process" comparison needs a second process, not a second handle.
//
// A single thread holds the readers across the writer's transactions: the environment is opened with
// MDBX_NOSTICKYTHREADS, with which the read/write overlap and reader-slot checks are skipped
// (src/txn-basal.c, src/txn-ro.c; the MDBX_NOSTICKYTHREADS option in mdbx.h), so the sequential
// interleave of the open readers with the write transactions needs no second thread.

namespace {

const char *const kDb = "table-lifecycle-matrix.mdbx";
const char kKey[] = "k";
const char kValue[] = "v";
/* The carrier-put leg's pairs: the pre-switch record, the fresh incarnation's record and the carrier's
 * own record written after the switch. */
const char kKey1[] = "k1";
const char kValue1[] = "v1";
const char kKey2[] = "k2";
const char kValue2[] = "v2";
const char kKeyNew[] = "kNew";
const char kValueNew[] = "vNew";

mdbx::env_managed open_env(unsigned max_maps = 40) {
  return mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                           mdbx::operate_parameters().set_max_maps(max_maps).no_sticky_threads().write_file_io(),
                           false);
}

void make_t(mdbx::env_managed &env, MDBX_db_flags_t flags = MDBX_DB_DEFAULTS) {
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE | flags, &dbi), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(txn.handle(), dbi, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

int get_rc(MDBX_txn *txn, MDBX_dbi dbi) {
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
  return mdbx_get(txn, dbi, &key, &value);
}

/* The value's bytes a successful mdbx_get() must return. */
void expect_value(const MDBX_val &value) {
  ASSERT_EQ(value.iov_len, sizeof(kValue) - 1);
  ASSERT_EQ(memcmp(value.iov_base, kValue, sizeof(kValue) - 1), 0);
}

/* A1 (probe): the foreign reader R keeps being served while W's drop is uncommitted
 * (the mdbx_drop() doc: "the deletion becomes visible to other transactions only at the commit, so the handle stays
 * served until then"), and A2: after W's abort the SAME handle of R keeps working without a re-open
 * (the mdbx_drop() doc: "if the transaction is aborted, the deletion is discarded and no handle is touched"). */
TEST(table_lifecycle_matrix, uncommitted_drop_serves_reader) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  MDBX_stat stat;
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(r.handle(), dr, &stat, sizeof(stat)), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  EXPECT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_SUCCESS);
  uint64_t sequence = 0;
  EXPECT_EQ(mdbx_dbi_sequence(r.handle(), dr, &sequence, 0), MDBX_SUCCESS);
  MDBX_dbi reopened = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS);

  ASSERT_NO_THROW(w.abort());
  /* A2: the same handle, no re-open. */
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(r.handle(), dr, &stat, sizeof(stat)), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_dbi_sequence(r.handle(), dr, &sequence, 0), MDBX_SUCCESS);
  ASSERT_NO_THROW(r.abort());
}

/* A6 (probe): a nested committed drop closes the reader's handles only at the commit of the outermost
 * transaction carrying it (the mdbx_drop() doc); until then the reader is served (the dropped-table-handle-close-timing
 * lemma, a nested commit discharges nothing). */
TEST(table_lifecycle_matrix, nested_drop_outermost_commit) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  mdbx::txn_managed n = w.start_nested();
  MDBX_dbi dn = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_DB_DEFAULTS, &dn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(n.handle(), dn, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "served before the outermost commit";

  ASSERT_NO_THROW(w.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_DBI)
      << "the mdbx_get() doc: BAD_DBI by the number after the outermost commit";
  MDBX_dbi reopened = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS)
      << "the snapshot predates the drop: served via the re-open by name (the table-absent-in-snapshot-codes lemma)";
  ASSERT_NO_THROW(r.abort());
}

/* A7 (probe): the same-flags drop+re-open of W does not disturb the foreign reader - the re-create contract of
 * the mdbx_dbi_open() doc's re-create contract is stated for OTHER flags; the same-flags re-create keeps the reader
 * served and sets no MDBX_DBI_STALE (the doc decision; the flags_ex state doc is refined in the same PR). */
TEST(table_lifecycle_matrix, same_flags_recreate_uncommitted_serves_reader) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0, dw2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &dw2), MDBX_SUCCESS);

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(state & MDBX_DBI_STALE, 0u) << "no stale mark for the same-flags re-create";

  ASSERT_NO_THROW(w.abort());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  ASSERT_NO_THROW(r.abort());
}

/* C4C (probe): the single-commit drop+re-create under the same name - the reader's flags_ex answers
 * MDBX_SUCCESS without the MDBX_DBI_STALE bit (the flags_ex state doc refined in this PR: the bit means the cache's
 * detachment by the slot's sequence drift, which the same-flags re-create does not cause), and the snapshot
 * keeps serving the reader's own data. */
TEST(table_lifecycle_matrix, same_flags_recreate_commit_no_stale) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0, dw2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &dw2), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "the snapshot serves the reader's own data";
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(state & MDBX_DBI_STALE, 0u) << "the cache shape is unchanged by the same-flags re-create";
  uint64_t sequence = 0;
  EXPECT_EQ(mdbx_dbi_sequence(r.handle(), dr, &sequence, 1), MDBX_EACCESS)
      << "the handle is valid, so the RO write-refusal is the first refusal on this path";
  ASSERT_NO_THROW(r.abort());
}

/* B (probe): the ACCEDE answers. A bare ACCEDE follows the open contract (the mdbx_dbi_open() NOTFOUND retval for a
 * name absent from the snapshot or the environment), the control opens with the created flags (the MDBX_DB_ACCEDE doc),
 * and the ACCEDE|CREATE combinations are refused with MDBX_EINVAL (the documented refusal, mdbx.h ACCEDE doc in
 * this PR). */
TEST(table_lifecycle_matrix, accede_combinations) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed r = env.start_read(); /* the snapshot predates "t" */
  MDBX_dbi d = 0;
  make_t(env);

  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE, &d), MDBX_NOTFOUND)
      << "live name, absent from R's snapshot, no CREATE: the mdbx_dbi_open() NOTFOUND retval";
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "nope", MDBX_DB_ACCEDE, &d), MDBX_NOTFOUND)
      << "absent from the environment: the mdbx_dbi_open() NOTFOUND retval";
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "nope", MDBX_DB_ACCEDE | MDBX_CREATE, &d), MDBX_EINVAL)
      << "the ACCEDE|CREATE combination refusal";
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE | MDBX_CREATE, &d), MDBX_EINVAL)
      << "the ACCEDE|CREATE combination refusal";

  {
    mdbx::txn_managed w = env.start_write();
    EXPECT_EQ(mdbx_dbi_open(w.handle(), "fresh", MDBX_DB_ACCEDE | MDBX_CREATE, &d), MDBX_EINVAL)
        << "the ACCEDE|CREATE combination refusal, writing txn too";
    EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_ACCEDE | MDBX_CREATE, &d), MDBX_EINVAL)
        << "the ACCEDE|CREATE combination refusal on a live name";
    ASSERT_NO_THROW(w.abort());
  }
  {
    mdbx::txn_managed r2 = env.start_read(); /* "t" is in the snapshot */
    EXPECT_EQ(mdbx_dbi_open(r2.handle(), "t", MDBX_DB_ACCEDE, &d), MDBX_SUCCESS)
        << "the control: opens with the flags it was created, the MDBX_DB_ACCEDE doc";
    ASSERT_NO_THROW(r2.abort());
  }
  ASSERT_NO_THROW(r.abort());
}

/* The completeness proof's gap: the CREATE flag in a read transaction is refused. The MDBX_CREATE
 * bullet of the mdbx_dbi_open() doc forbids it in a read-only transaction or a read-only environment, and
 * dbi_open() answers the refusal before the name scan. */
TEST(table_lifecycle_matrix, open_create_read_only_refused) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi d = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "no-such-name", MDBX_CREATE, &d), MDBX_EACCESS)
      << "the MDBX_CREATE bullet: not allowed in a read-only transaction or environment";
  ASSERT_NO_THROW(r.abort());
}

/* C1/C4A (probe): the writer's rename and sequence increment over a handle whose name a committed nested drop
 * deleted in-family answer MDBX_BAD_DBI (the mdbx_dbi_rename() and mdbx_dbi_sequence() docs). */
TEST(table_lifecycle_matrix, dead_handle_writer_answers) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  mdbx::txn_managed n = w.start_nested();
  MDBX_dbi dn = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_DB_DEFAULTS, &dn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(n.handle(), dn, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  EXPECT_EQ(mdbx_dbi_rename(w.handle(), dw, "t2"), MDBX_BAD_DBI) << "the mdbx_dbi_rename() doc";
  uint64_t sequence = 0;
  EXPECT_EQ(mdbx_dbi_sequence(w.handle(), dw, &sequence, 1), MDBX_BAD_DBI) << "the mdbx_dbi_sequence() doc";
  ASSERT_NO_THROW(w.abort());
}

/* C2/C3/C4B/C5 (probe): the reader's answers over the slot freed by a foreign committed drop. The
 * rename/drop write-ops of a read transaction refuse with MDBX_EACCESS earlier than the handle-state checks
 * (the table-absent-in-snapshot-codes lemma), the sequence increment answers MDBX_BAD_DBI (the mdbx_dbi_sequence()
 * doc), mdbx_dbi_close() of the already-freed handle answers MDBX_BAD_DBI (mdbx.h dbi_close doc, refined in this PR),
 * and the get by the number answers MDBX_BAD_DBI (the mdbx_get() doc family). */
TEST(table_lifecycle_matrix, dead_handle_freed_reader_answers) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());

  EXPECT_EQ(mdbx_dbi_rename(r.handle(), dr, "t9"), MDBX_EACCESS)
      << "the table-absent-in-snapshot-codes lemma: the RO write-refusal precedes the handle checks";
  EXPECT_EQ(mdbx_drop(r.handle(), dr, true), MDBX_EACCESS) << "the table-absent-in-snapshot-codes lemma";
  uint64_t sequence = 0;
  EXPECT_EQ(mdbx_dbi_sequence(r.handle(), dr, &sequence, 1), MDBX_BAD_DBI) << "the mdbx_dbi_sequence() doc";
  EXPECT_EQ(mdbx_dbi_close(env.handle(), dr), MDBX_BAD_DBI)
      << "close of the already-freed handle, mdbx.h dbi_close doc";
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_DBI) << "the mdbx_get() doc family";
  ASSERT_NO_THROW(r.abort());
}

/* C6 (probe): mdbx_dbi_close() of a handle killed by a foreign uncommitted re-create switch answers
 * MDBX_DANGLING_DBI (mdbx.h dbi_close doc, refined in this PR). */
TEST(table_lifecycle_matrix, close_after_recreate_kill) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0, dw2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &dw2), MDBX_SUCCESS);

  EXPECT_EQ(mdbx_dbi_close(env.handle(), dr), MDBX_DANGLING_DBI)
      << "the killed-by-the-re-create-switch handle, mdbx.h dbi_close doc";
  ASSERT_NO_THROW(w.abort());
  ASSERT_NO_THROW(r.abort());
}

/* C7/C8 (probe): the normal close succeeds (the mdbx_dbi_close() doc), a repeated close answers MDBX_BAD_DBI, and the
 * operations over a handle after the caller's own close answer MDBX_BAD_DBI (mdbx.h dbi_close doc, refined in
 * this PR). */
TEST(table_lifecycle_matrix, close_repeat_and_use_after) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi dw = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
    EXPECT_EQ(mdbx_dbi_close(env.handle(), dw), MDBX_SUCCESS) << "the mdbx_dbi_close() doc, the normal close";
    EXPECT_EQ(mdbx_dbi_close(env.handle(), dw), MDBX_BAD_DBI) << "the repeated close";
  }
  {
    mdbx::txn_managed r = env.start_read();
    MDBX_dbi dr = 0;
    ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
    mdbx_dbi_close(env.handle(), dr); /* violates the doc's MUST-NOT: r still runs */
    EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_DBI) << "the use after the caller's own close";
    MDBX_stat stat;
    memset(&stat, 0, sizeof(stat));
    EXPECT_EQ(mdbx_dbi_stat(r.handle(), dr, &stat, sizeof(stat)), MDBX_BAD_DBI);
    ASSERT_NO_THROW(r.abort());
  }
}

/* D (probe): a committed drop frees the slot and a new name may take it (here the same number); the reader's
 * old number is dead (the table-absent-in-snapshot-codes lemma), while the fresh open by the name serves the reader's
 * own snapshot. */
TEST(table_lifecycle_matrix, slot_reuse_by_new_name) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi dz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &dz), MDBX_SUCCESS);

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_DBI)
      << "the table-absent-in-snapshot-codes lemma: the old number is dead after the reuse";
  MDBX_stat stat;
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(r.handle(), dr, &stat, sizeof(stat)), MDBX_BAD_DBI);
  MDBX_dbi reopened = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &reopened), MDBX_SUCCESS)
      << "the snapshot serves via the re-open by name, the table-absent-in-snapshot-codes lemma";
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1}, value;
  ASSERT_EQ(mdbx_get(r.handle(), reopened, &key, &value), MDBX_SUCCESS);
  expect_value(value);

  ASSERT_NO_THROW(w2.abort());
  ASSERT_NO_THROW(r.abort());
}

/* E1 (probe): the depth-2 nested chain - the committed drop of the innermost nested txn closes the reader's
 * handle only at the outermost commit (the mdbx_drop() doc). */
TEST(table_lifecycle_matrix, depth2_outermost_commit) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  mdbx::txn_managed n1 = w.start_nested();
  MDBX_dbi d1 = 0;
  ASSERT_EQ(mdbx_dbi_open(n1.handle(), "t", MDBX_DB_DEFAULTS, &d1), MDBX_SUCCESS);
  mdbx::txn_managed n2 = n1.start_nested();
  MDBX_dbi d2 = 0;
  ASSERT_EQ(mdbx_dbi_open(n2.handle(), "t", MDBX_DB_DEFAULTS, &d2), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(n2.handle(), d2, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n2.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "served after the nested commit";
  ASSERT_NO_THROW(n1.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "served after the middle commit";
  ASSERT_NO_THROW(w.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_DBI) << "the outermost commit closes the handle";
  ASSERT_NO_THROW(r.abort());
}

/* E2 (probe): an abort at any depth discards the deletion, no handle is touched (the mdbx_drop() doc). */
TEST(table_lifecycle_matrix, depth2_abort_discards) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  mdbx::txn_managed n1 = w.start_nested();
  MDBX_dbi d1 = 0;
  ASSERT_EQ(mdbx_dbi_open(n1.handle(), "t", MDBX_DB_DEFAULTS, &d1), MDBX_SUCCESS);
  mdbx::txn_managed n2 = n1.start_nested();
  MDBX_dbi d2 = 0;
  ASSERT_EQ(mdbx_dbi_open(n2.handle(), "t", MDBX_DB_DEFAULTS, &d2), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(n2.handle(), d2, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n2.abort());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  ASSERT_NO_THROW(n1.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "nothing was deleted for good";
  ASSERT_NO_THROW(r.abort());
}

/* F1 (probe): a parked reading transaction (autounpark=false) answers MDBX_BAD_TXN to the open of an absent
 * name and to the operations over its own fresh handle - the mdbx_txn_park() doc names the automatic
 * un-parking only for autounpark=true, the parked answer's placement is the flags_ex doc (refined in this
 * PR). */
TEST(table_lifecycle_matrix, parked_fresh_answers) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_txn_park(r.handle(), false), MDBX_SUCCESS);

  MDBX_dbi dnew = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "u", MDBX_DB_DEFAULTS, &dnew), MDBX_BAD_TXN);
  MDBX_stat stat;
  memset(&stat, 0, sizeof(stat));
  EXPECT_EQ(mdbx_dbi_stat(r.handle(), dr, &stat, sizeof(stat)), MDBX_BAD_TXN);
  ASSERT_NO_THROW(r.abort());
}

/* F2 (probe): flags_ex over a parked transaction with a handle whose slot was freed by a foreign committed
 * drop answers MDBX_BAD_DBI - the invalid handle answers before the parked answer (mdbx.h flags_ex retval
 * order, refined in this PR); the get answers MDBX_BAD_TXN (the flags_ex doc). */
TEST(table_lifecycle_matrix, parked_freed_slot_answers) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi dw2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_CREATE, &dw2), MDBX_SUCCESS);
  ASSERT_NO_THROW(w2.commit());

  ASSERT_EQ(mdbx_txn_park(r.handle(), false), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  EXPECT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_BAD_DBI) << "the invalid handle first";
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_TXN) << "the flags_ex doc's parked answer";
  ASSERT_NO_THROW(r.abort());
}

/* F3 (probe): flags_ex over a parked transaction with a valid same-flags-re-created handle answers
 * MDBX_SUCCESS (the valid handle does not meet the invalid-handle leg), the get answers MDBX_BAD_TXN
 * (the flags_ex doc). */
TEST(table_lifecycle_matrix, parked_stale_shape_answers) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi dw = 0, dw2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &dw), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), dw, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &dw2), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());

  ASSERT_EQ(mdbx_txn_park(r.handle(), false), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  EXPECT_EQ(mdbx_dbi_flags_ex(r.handle(), dr, &flags, &state), MDBX_SUCCESS) << "the valid handle, no refusal";
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_BAD_TXN) << "the flags_ex doc's parked answer";
  ASSERT_NO_THROW(r.abort());
}

/* G (probe): the maxdbs exhaustion - the CREATE of a new name answers MDBX_DBS_FULL (the mdbx_dbi_open() DBS_FULL
 * retval), and after a committed drop freed a slot the open succeeds again. */
TEST(table_lifecycle_matrix, maxdbs_exhaustion) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env(3);
  make_t(env);
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi d = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "u", MDBX_CREATE, &d), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "v", MDBX_CREATE, &d), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
  }
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi d = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "w", MDBX_CREATE, &d), MDBX_DBS_FULL) << "the mdbx_dbi_open() DBS_FULL retval";
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "w", MDBX_DB_DEFAULTS, &d), MDBX_DBS_FULL);
  ASSERT_NO_THROW(w.abort());
  {
    mdbx::txn_managed w3 = env.start_write();
    MDBX_dbi dt = 0;
    ASSERT_EQ(mdbx_dbi_open(w3.handle(), "t", MDBX_DB_DEFAULTS, &dt), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w3.handle(), dt, true), MDBX_SUCCESS);
    ASSERT_NO_THROW(w3.commit());
  }
  mdbx::txn_managed w2 = env.start_write();
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_CREATE, &d), MDBX_SUCCESS) << "the freed slot is reusable";
  ASSERT_NO_THROW(w2.abort());
}

/* J (probe): a family-created table (created and dropped inside the writer's transaction, invisible to the
 * others), whose re-open with other flags fails by the injected out-of-memory of the rebind-undo node - the
 * basal commit closes the family's slain slot (the failed-open-keeps-env-handle-state,
 * dropped-table-handle-close-timing and slain-table-not-resurrected-at-basal-commit lemmas: the basal commit skips the
 * slain slots and closes the family slots), so "t" stays gone and the slot is reusable. The injection needs the
 * probe-bus (self-skips where it is not built in or not activated, tests/AGENTS.md "Coverage honesty"); the mechanism
 * is the gh1003 unit's. */
TEST(table_lifecycle_matrix, family_created_enomem_commit_gone) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
  MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
  ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);

  char reply[64];
  if (!(mdbx_tst_probes_active() && mdbx_tst_probe_ctl("list", reply, sizeof reply) == 0)) {
    w.abort();
    GTEST_SKIP() << "the probe-bus is not built in or not activated (MDBX_PROBES)";
  }
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault 1", reply, sizeof reply));
  MDBX_dbi h2 = 0;
  const int rc = mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2);
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault none", reply, sizeof reply));
  EXPECT_EQ(rc, MDBX_ENOMEM) << "the injected out-of-memory must fail the re-create";

  ASSERT_NO_THROW(w.commit()) << "the failed-open-keeps-env-handle-state and dropped-table-handle-close-timing "
                              << "lemmas: the commit closes the family's slain slot";
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND)
      << "the slain-table-not-resurrected-at-basal-commit lemma: the family-created table is gone";
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS) << "the slot is reusable";
  ASSERT_NO_THROW(w2.commit());
}

/* The completeness proof's gap (the stale handle in a writing transaction): the only shape constructible in
 * one environment is the nested family - the writer binds "t", the nested txn drops it and re-creates with
 * other flags, and the carrying writer's cached handle follows the registry switch (the
 * dropped-table-recreate-honest-binding lemma), so its put serves the fresh incarnation: MDBX_SUCCESS, the
 * flags already switched (REVERSEKEY, no MDBX_DBI_STALE - the probe's flags_ex cell), the fresh
 * incarnation's record committed, and the pre-switch record is invisible to a fresh reader of the
 * REVERSEKEY table. */
TEST(table_lifecycle_matrix, carrier_put_follows_recreate_switch) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  { /* the pre-switch incarnation: defaults, k1 = v1, committed. */
    mdbx::txn_managed w2 = env.start_write();
    MDBX_dbi dw2 = 0;
    ASSERT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_CREATE, &dw2), MDBX_SUCCESS);
    MDBX_val key1 = {const_cast<char *>(kKey1), sizeof(kKey1) - 1};
    MDBX_val value1 = {const_cast<char *>(kValue1), sizeof(kValue1) - 1};
    ASSERT_EQ(mdbx_put(w2.handle(), dw2, &key1, &value1, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(w2.commit());
  }

  mdbx::txn_managed w3 = env.start_write();
  MDBX_dbi dw3 = 0;
  ASSERT_EQ(mdbx_dbi_open(w3.handle(), "t", MDBX_DB_DEFAULTS, &dw3), MDBX_SUCCESS);
  {
    MDBX_val key1 = {const_cast<char *>(kKey1), sizeof(kKey1) - 1};
    MDBX_val value1 = {const_cast<char *>(kValue1), sizeof(kValue1) - 1};
    ASSERT_EQ(mdbx_put(w3.handle(), dw3, &key1, &value1, MDBX_UPSERT), MDBX_SUCCESS);
  }

  { /* the nested drop + re-create with other flags + the fresh incarnation's record, committed. */
    mdbx::txn_managed n = w3.start_nested();
    MDBX_dbi dn = 0;
    ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_DB_DEFAULTS, &dn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(n.handle(), dn, true), MDBX_SUCCESS);
    MDBX_dbi dn2 = 0;
    ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &dn2), MDBX_SUCCESS);
    MDBX_val keyNew = {const_cast<char *>(kKeyNew), sizeof(kKeyNew) - 1};
    MDBX_val valueNew = {const_cast<char *>(kValueNew), sizeof(kValueNew) - 1};
    ASSERT_EQ(mdbx_put(n.handle(), dn2, &keyNew, &valueNew, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(n.commit());
  }

  { /* the carrier's put by the cached handle follows the switch: MDBX_SUCCESS. */
    unsigned flags = 0, state = 0;
    ASSERT_EQ(mdbx_dbi_flags_ex(w3.handle(), dw3, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, MDBX_REVERSEKEY) << "the carrier's cache follows the re-create switch";
    EXPECT_EQ(state & MDBX_DBI_STALE, 0u) << "no stale mark for the carrier";
    MDBX_val key2 = {const_cast<char *>(kKey2), sizeof(kKey2) - 1};
    MDBX_val value2 = {const_cast<char *>(kValue2), sizeof(kValue2) - 1};
    EXPECT_EQ(mdbx_put(w3.handle(), dw3, &key2, &value2, MDBX_UPSERT), MDBX_SUCCESS)
        << "the carrier's put serves the fresh incarnation";
  }
  ASSERT_NO_THROW(w3.commit());

  { /* a fresh reader of the REVERSEKEY table: the fresh incarnation's record, the pre-switch one gone. */
    mdbx::txn_managed r = env.start_read();
    MDBX_dbi dr = 0;
    ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_REVERSEKEY, &dr), MDBX_SUCCESS);
    MDBX_val keyNew = {const_cast<char *>(kKeyNew), sizeof(kKeyNew) - 1}, valueNew;
    ASSERT_EQ(mdbx_get(r.handle(), dr, &keyNew, &valueNew), MDBX_SUCCESS);
    ASSERT_EQ(valueNew.iov_len, sizeof(kValueNew) - 1);
    ASSERT_EQ(memcmp(valueNew.iov_base, kValueNew, sizeof(kValueNew) - 1), 0);
    MDBX_val key1 = {const_cast<char *>(kKey1), sizeof(kKey1) - 1}, value1;
    EXPECT_EQ(mdbx_get(r.handle(), dr, &key1, &value1), MDBX_NOTFOUND) << "the pre-switch record is invisible";
    ASSERT_NO_THROW(r.abort());
  }
}

/* The completeness proof's gap (the unpark restore): a parked reader holding a bound handle keeps its
 * pre-park snapshot across mdbx_txn_unpark() when no ousting occurred (the fresh test environment carries
 * no recycler pressure, so the MDBX_OUSTED branch is unreachable here): the writer's table committed
 * during the park stays invisible (the absent-from-snapshot NOTFOUND, the mdbx_dbi_open() retval), and
 * the reader's own data is served. */
TEST(table_lifecycle_matrix, unpark_preserves_pre_park_snapshot) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  make_t(env);

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi dr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &dr), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS);

  ASSERT_EQ(mdbx_txn_park(r.handle(), false), MDBX_SUCCESS);

  { /* the writer commits a new table while the reader is parked. */
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi du = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "u", MDBX_CREATE, &du), MDBX_SUCCESS);
    MDBX_val key = {const_cast<char *>(kKey), sizeof(kKey) - 1};
    MDBX_val value = {const_cast<char *>(kValue), sizeof(kValue) - 1};
    ASSERT_EQ(mdbx_put(w.handle(), du, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
  }

  EXPECT_EQ(mdbx_txn_unpark(r.handle(), false), MDBX_SUCCESS)
      << "restored without the ousting: the mdbx_txn_unpark() doc";

  EXPECT_EQ(get_rc(r.handle(), dr), MDBX_SUCCESS) << "the reader's own data is served";
  MDBX_dbi dnew = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "u", MDBX_DB_DEFAULTS, &dnew), MDBX_NOTFOUND)
      << "the absent-from-snapshot answer: the pre-park snapshot is kept";
  ASSERT_NO_THROW(r.abort());
}

} // namespace
