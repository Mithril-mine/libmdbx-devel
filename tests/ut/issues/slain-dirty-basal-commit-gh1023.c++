/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

#include <cstring>

// The unit of https://github.com/Mithril-mine/libmdbx-devel/issues/1023 "The outer transaction aborts in Debug
// after a nested transaction dropped a table it had written to (DBI_SLAIN | DBI_DIRTY at the basal commit)".
//
// A write transaction opened a pre-existing table and wrote into it (the slot's DBI_DIRTY), then a nested
// transaction dropped that table and committed. The nested commit's state propagation (the merge loop of
// txn_nested_join(), src/txn-nested.c) ORs the propagated DBI_SLAIN with the parent's own volatile marks,
// so the parent's slot ends with DBI_SLAIN | DBI_DIRTY. The basal commit's table-root update
// (txn_basal_update_tbl_roots(), src/txn-basal.c) walked the DBI_DIRTY slots without regard for DBI_SLAIN:
// in a Debug build the assertion `!(txn->dbi_state[i] & DBI_SLAIN)` fired and the process aborted; in a
// Release build the same walk wrote the dropped table's record back into the named-tables tree, so the
// dropped table stayed listed with an empty body. The fix skips the slain slots entirely regardless of their
// other marks (the lemma slain-table-not-resurrected-at-basal-commit of
// docs/engineering/libmdbx-invariants/verification-catalog.md).
//
// Legs:
//  - the issue's own scenario (nested drop + commit, then the outer commit): before the fix a Debug build
//    dies by the assertion at the outer commit and a Release build resurrects the dropped table (the
//    NOTFOUND and enumeration checks fail);
//  - the outer abort after a committed nested drop: the table is restored, the outer's own write dies with
//    the outer transaction (no walk runs on an abort, so this leg was green before the fix);
//  - the nested abort: nothing changes for the parent, its pre-drop write survives (the control leg).

namespace {

const char *const kDb = "issue1023.mdbx";
const char kTable[] = "t";
const char kControl[] = "u";
const char kKeyOld[] = "k1";
const char kValOld[] = "v1";
const char kKeyNew[] = "k2";
const char kValNew[] = "v2";
const char kKeyCtrl[] = "ku";
const char kValCtrl[] = "vu";

MDBX_val val_of(const char *s) { return MDBX_val{const_cast<char *>(s), strlen(s)}; }

mdbx::env_managed open_env() {
  return mdbx::env_managed(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
      mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
}

/* A committed environment state: the table "t" (default flags) holding k1->v1 and the control "u" holding
 * ku->vu. The env stays open, so the writer's open imports the registered handles - the precondition of the
 * deferred-close (DBI_SLAIN) drop path. */
void setup_two_tables(mdbx::env_managed &env) {
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi ht = 0, hu = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), kTable, MDBX_CREATE, &ht), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), kControl, MDBX_CREATE, &hu), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
  ASSERT_EQ(mdbx_put(txn.handle(), ht, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  key = val_of(kKeyCtrl);
  value = val_of(kValCtrl);
  ASSERT_EQ(mdbx_put(txn.handle(), hu, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

/* The get() answer of a key through a handle, unwrapped for EXPECT comparisons. */
int get_rc(MDBX_txn *txn, MDBX_dbi dbi, const char *key, MDBX_val *value) {
  *value = MDBX_val{nullptr, 0};
  MDBX_val k = val_of(key);
  return mdbx_get(txn, dbi, &k, value);
}

void expect_value(const MDBX_val &value, const char *expected) {
  ASSERT_NE(value.iov_base, nullptr);
  ASSERT_EQ(value.iov_len, strlen(expected));
  ASSERT_EQ(memcmp(value.iov_base, expected, strlen(expected)), 0);
}

struct enum_ctx {
  const char *name;
  bool found;
};

int enum_cb(void *ctx, const MDBX_txn *, const MDBX_val *name, MDBX_db_flags_t, const MDBX_stat *, MDBX_dbi) noexcept {
  enum_ctx *e = (enum_ctx *)ctx;
  if (name->iov_len == strlen(e->name) && memcmp(name->iov_base, e->name, name->iov_len) == 0)
    e->found = true;
  return 0; /* continue */
}

/* Whether the named-tables enumeration lists the given name. The enumeration walks the transaction's own
 * MAIN_DBI tree, so a resurrected record of a dropped table is seen here. */
bool main_has(MDBX_txn *txn, const char *name) {
  enum_ctx ctx = {name, false};
  EXPECT_EQ(mdbx_enumerate_tables(txn, enum_cb, &ctx), MDBX_SUCCESS);
  return ctx.found;
}

/* The issue's scenario: the outer write txn made the table's slot dirty, the nested txn dropped the table
 * and committed, the outer commits without re-opening the name. The commit must succeed and the dropped
 * table must stay dropped. */
TEST(slain_dirty_basal_commit_gh1023, nested_drop_commit_outer_commit) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env = open_env();
    ASSERT_NO_THROW(setup_two_tables(env));

    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), kTable, MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    /* The parent's own write marks the slot DBI_DIRTY - the issue's premise. */
    MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
    ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

    mdbx::txn_managed n = w.start_nested();
    ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
    ASSERT_NO_THROW(n.commit());

    /* The committed nested drop slewed the parent's own view (the pinned gh1003 semantics). */
    MDBX_val probe;
    ASSERT_EQ(get_rc(w.handle(), h1, kKeyNew, &probe), MDBX_BAD_DBI);

    /* Before the fix a Debug build died here by the txn_basal_update_tbl_roots()'s
     * `!(txn->dbi_state[i] & DBI_SLAIN)` assertion, and a Release build wrote the dropped table's record
     * back into the named-tables tree. */
    ASSERT_NO_THROW(w.commit());

    /* The dropped table stays dropped: no record, no name to open. */
    mdbx::txn_managed r = env.start_write();
    EXPECT_FALSE(main_has(r.handle(), kTable)) << "the dropped table must not be resurrected by the commit";
    MDBX_dbi hr = 0;
    EXPECT_EQ(mdbx_dbi_open(r.handle(), kTable, MDBX_DB_DEFAULTS, &hr), MDBX_NOTFOUND);

    /* The control table is untouched and serves its data; its handle was closed correctly (the slot is
     * re-openable by the name). */
    EXPECT_TRUE(main_has(r.handle(), kControl));
    MDBX_dbi hc = 0;
    EXPECT_EQ(mdbx_dbi_open(r.handle(), kControl, MDBX_DB_DEFAULTS, &hc), MDBX_SUCCESS);
    EXPECT_EQ(get_rc(r.handle(), hc, kKeyCtrl, &probe), MDBX_SUCCESS);
    if (probe.iov_base) {
      EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValCtrl));
    }
    ASSERT_NO_THROW(r.abort());
  }
}

/* The twin of the issue's scenario with the outer transaction aborted after the committed nested drop:
 * the outer abort has no root-update walk, the dropped table is restored by the abort and the outer's own
 * write dies with it. */
TEST(slain_dirty_basal_commit_gh1023, nested_drop_commit_outer_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), kTable, MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());
  ASSERT_NO_THROW(w.abort());

  /* The table is restored with its committed content: the outer's own write is gone with it. */
  mdbx::txn_managed r = env.start_write();
  EXPECT_TRUE(main_has(r.handle(), kTable));
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), kTable, MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  MDBX_val probe;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &probe), MDBX_SUCCESS);
  if (probe.iov_base) {
    EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValOld));
  }
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyNew, &probe), MDBX_NOTFOUND);
  ASSERT_NO_THROW(r.abort());
}

/* The control leg: the nested abort undoes the drop, the parent's slot never carries DBI_SLAIN and its
 * pre-drop write survives the outer commit. */
TEST(slain_dirty_basal_commit_gh1023, nested_drop_abort_keeps_parent_write) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), kTable, MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.abort());

  /* The parent's own view is untouched by the nested abort: both the committed and its own data serve. */
  MDBX_val probe;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &probe), MDBX_SUCCESS);
  if (probe.iov_base) {
    EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValOld));
  }
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyNew, &probe), MDBX_SUCCESS);
  if (probe.iov_base) {
    EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValNew));
  }
  ASSERT_NO_THROW(w.commit());

  mdbx::txn_managed r = env.start_write();
  EXPECT_TRUE(main_has(r.handle(), kTable));
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), kTable, MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &probe), MDBX_SUCCESS);
  if (probe.iov_base) {
    EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValOld));
  }
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyNew, &probe), MDBX_SUCCESS);
  if (probe.iov_base) {
    EXPECT_NO_FATAL_FAILURE(expect_value(probe, kValNew));
  }
  ASSERT_NO_THROW(r.abort());
}

} // namespace
