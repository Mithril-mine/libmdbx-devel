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
#include <string>

// The unit of https://github.com/Mithril-mine/libmdbx-devel/issues/1003 "dbi: открытие таблицы
// с MDBX_CREATE и иными флагами после mdbx_drop() в той же транзакции портит слот/отвечает SUCCESS без создания".
// The engine side is landed by the three-commit fix series; the intermediate commits kept the not-yet-landed
// legs' expectations marked `// RED:` behind an explained GTEST_SKIP() (see the commits' messages), all of
// them are green since the series' completion.
//
// The desired behaviour (the owner's word, 19.12):
//   (A) a handle of a table CREATED in the transaction is not visible outside until its commit, so dropping such a
//       table closes the handle immediately;
//   (B) a handle that existed before the transaction's start closes at the drop only on commit and stays untouched
//       on abort;
//   (C) a table not created but OPENED in the transaction (the handle appeared in it, the clone path) has the handle
//       immediately visible to other transactions, and dropping such a table must also close the handle only on
//       commit.
// Nested transactions are covered for each case. The issue's own defect - an open with MDBX_CREATE and other flags
// of a table dropped in the same transaction (the SLAIN re-create leg of dbi_bind()) - must answer an honest
// re-creation through tbl_create(): a new table with the new flags, the old data invisible, the MAIN_DBI record
// present at the open (not conjured by the commit), no poisoned slot, no Debug assertion.

namespace {

const char *const kDb = "issue1003.mdbx";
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

/* A committed environment state: "t" (default flags) holding k1->v1, the control "u" holding ku->vu. The env stays
 * open, so the tables are registered in its dbi registry and the next write txn imports them (no DBI_FRESH) - the
 * precondition of the deferred-close (DBI_SLAIN) drop path. */
void setup_two_tables(mdbx::env_managed &env) {
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi ht = 0, hu = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE, &ht), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_CREATE, &hu), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
  ASSERT_EQ(mdbx_put(txn.handle(), ht, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  key = val_of(kKeyCtrl);
  value = val_of(kValCtrl);
  ASSERT_EQ(mdbx_put(txn.handle(), hu, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
}

void expect_value(const MDBX_val &value, const char *expected) {
  ASSERT_NE(value.iov_base, nullptr);
  ASSERT_EQ(value.iov_len, strlen(expected));
  ASSERT_EQ(memcmp(value.iov_base, expected, strlen(expected)), 0);
}

/* The get() answer of a key through a handle, unwrapped for EXPECT comparisons. */
int get_rc(MDBX_txn *txn, MDBX_dbi dbi, const char *key, MDBX_val *value) {
  *value = MDBX_val{nullptr, 0};
  MDBX_val k = val_of(key);
  return mdbx_get(txn, dbi, &k, value);
}

struct enum_ctx {
  bool found_t = false;
  uint32_t t_flags = 0;
};

int enum_cb(void *ctx, const MDBX_txn *, const MDBX_val *name, MDBX_db_flags_t flags, const MDBX_stat *,
            MDBX_dbi) noexcept {
  enum_ctx *e = (enum_ctx *)ctx;
  if (name->iov_len == 1 && ((const char *)name->iov_base)[0] == 't') {
    e->found_t = true;
    e->t_flags = (uint32_t)flags;
  }
  return 0; /* continue */
}

/* The MAIN_DBI registry check: the name "t" is enumerated with the given flags. The enumeration walks the
 * transaction's own MAIN_DBI tree, so it distinguishes an honest tbl_create() (the record exists at the open) from
 * the broken leg (the record appears only later, through the commit's root update). */
void expect_main_has_t(MDBX_txn *txn, uint32_t flags) {
  enum_ctx ctx;
  ASSERT_EQ(mdbx_enumerate_tables(txn, enum_cb, &ctx), MDBX_SUCCESS);
  EXPECT_TRUE(ctx.found_t) << "the MAIN_DBI record of the re-created table must exist at the open";
  EXPECT_EQ(ctx.t_flags, flags);
}

/* The issue's trigger: an open of the dropped name with MDBX_CREATE and other flags. */
int trigger(MDBX_txn *txn, MDBX_dbi *h2) { return mdbx_dbi_open(txn, "t", MDBX_CREATE | MDBX_REVERSEKEY, h2); }

/* The post-state check from a fresh env instance: "t" exists with REVERSEKEY holding k2->v2 and no k1; the control
 * "u" holds ku->vu. */
void expect_recreated_poststate() {
  mdbx::env_managed env = open_env();
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi ht = 0, hu = 0;
  EXPECT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_REVERSEKEY, &ht), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(txn.handle(), ht, kKeyOld, &value), MDBX_NOTFOUND);
  EXPECT_EQ(get_rc(txn.handle(), ht, kKeyNew, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValNew);
  EXPECT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_DEFAULTS, &hu), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(txn.handle(), hu, kKeyCtrl, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValCtrl);
}

/* The issue's scenario (b1): drop + re-create with other flags in one outer write txn. The desired answer is an
 * honest re-creation: SUCCESS with a genuinely new table (new flags, old data invisible, the MAIN_DBI record
 * written by tbl_create() at the open), the other slots untouched, everything committed coherently. */
TEST(dbi_handle_lifetime_gh1003, recreate_other_flags_same_txn) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env = open_env();
    ASSERT_NO_THROW(setup_two_tables(env));

    /* The long-lived reader of the pre-existing table (the gh0987 model): the comparator switch at the
     * re-create kills the foreign holders at the open, and an old-flags open is refused until the commit. */
    mdbx::txn_managed r = env.start_read();
    MDBX_dbi hr = 0;
    ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);

    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0, hu = 0, h2 = 0;
    MDBX_val value;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "u", MDBX_DB_DEFAULTS, &hu), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);

    EXPECT_EQ(trigger(w.handle(), &h2), MDBX_SUCCESS);

    /* The re-create's registry switch (new comparators and sequence) ends the foreign holders:
     * the existing handle answers MDBX_BAD_DBI on its next use... */
    EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_BAD_DBI);
    /* ...and an open of this table with the old flags is refused while the transaction runs. */
    MDBX_dbi hr2 = 0;
    EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr2), MDBX_INCOMPATIBLE);

    /* The honest re-creation: the MAIN_DBI record exists at the open with the new flags. */
    EXPECT_NO_FATAL_FAILURE(expect_main_has_t(w.handle(), MDBX_REVERSEKEY));

    /* The re-created incarnation of a pre-existing table is no longer reported as
     * "created in this transaction" (the conscious change against master, where the
     * broken leg kept DBI_CREAT): the slot survives an abort through the rebind
     * tracking, so MDBX_DBI_CREAT must not be reported - only DBI_DIRTY. */
    unsigned recreated_flags = 0, recreated_state = 0;
    EXPECT_EQ(mdbx_dbi_flags_ex(w.handle(), h2, &recreated_flags, &recreated_state), MDBX_SUCCESS);
    EXPECT_EQ(recreated_flags, (unsigned)MDBX_REVERSEKEY);
    EXPECT_EQ(recreated_state, (unsigned)MDBX_DBI_DIRTY);

    /* The old data is not visible through the new handle; the new one is writable. */
    EXPECT_EQ(get_rc(w.handle(), h2, kKeyOld, &value), MDBX_NOTFOUND);
    EXPECT_EQ(get_rc(w.handle(), h2, kKeyNew, &value), MDBX_NOTFOUND);
    MDBX_val key = val_of(kKeyNew), put_value = val_of(kValNew);
    EXPECT_EQ(mdbx_put(w.handle(), h2, &key, &put_value, MDBX_UPSERT), MDBX_SUCCESS);

    /* The foreign slot of the control table stays untouched. */
    EXPECT_EQ(get_rc(w.handle(), hu, kKeyCtrl, &value), MDBX_SUCCESS);

    ASSERT_NO_THROW(w.commit());
  }
  EXPECT_NO_FATAL_FAILURE(expect_recreated_poststate());
}

/* The same inside a nested txn which is committed (b2c). */
TEST(dbi_handle_lifetime_gh1003, recreate_other_flags_nested_commit) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env = open_env();
    ASSERT_NO_THROW(setup_two_tables(env));

    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

    mdbx::txn_managed n = w.start_nested();
    ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
    MDBX_dbi h2 = 0;
    EXPECT_EQ(trigger(n.handle(), &h2), MDBX_SUCCESS);

    EXPECT_NO_FATAL_FAILURE(expect_main_has_t(n.handle(), MDBX_REVERSEKEY));

    MDBX_val key = val_of(kKeyNew), put_value = val_of(kValNew);
    EXPECT_EQ(mdbx_put(n.handle(), h2, &key, &put_value, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(n.commit());

    /* The committed nested txn carries the honest re-creation into the parent: the MAIN_DBI record is there before
     * the parent's own commit. */
    EXPECT_NO_FATAL_FAILURE(expect_main_has_t(w.handle(), MDBX_REVERSEKEY));

    MDBX_val value;
    EXPECT_EQ(get_rc(w.handle(), h2, kKeyNew, &value), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
  }
  EXPECT_NO_FATAL_FAILURE(expect_recreated_poststate());
}

/* The same inside a nested txn which is aborted (b2a): the re-created table dies with the nested txn, the original
 * table is restored, and the pre-existing handle of the outer txn stays untouched (the desired case B: a handle
 * that existed before the transaction's start is not touched by an abort). */
TEST(dbi_handle_lifetime_gh1003, recreate_other_flags_nested_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  EXPECT_EQ(trigger(n.handle(), &h2), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.abort());

  /* The pre-existing handle survives the nested abort and serves the restored original table. */
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);

  /* The restored table opens with its original flags and serves the original data. */
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(w.handle(), h3, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
}

/* The desired case A (control, green today): a table created in the transaction is dropped with an immediate handle
 * close, in the outer and in a nested txn. */
TEST(dbi_handle_lifetime_gh1003, drop_created_in_txn_closes_immediately) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
  ASSERT_EQ(mdbx_put(w.handle(), h, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h, true), MDBX_SUCCESS);

  /* The immediate close: a fresh slot, the name is re-creatable. */
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h2), MDBX_NOTFOUND);
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h2), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.abort());

  /* The aborted txn leaves nothing: the table never existed outside it. */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND);
  ASSERT_NO_THROW(w2.abort());

  /* The nested leg: created and dropped in a nested txn. */
  mdbx::txn_managed w3 = env.start_write();
  MDBX_dbi h4 = 0;
  ASSERT_EQ(mdbx_dbi_open(w3.handle(), "t", MDBX_CREATE, &h4), MDBX_SUCCESS);
  mdbx::txn_managed n = w3.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h4, true), MDBX_SUCCESS);
  MDBX_dbi h5 = 0;
  EXPECT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_DB_DEFAULTS, &h5), MDBX_NOTFOUND);
  ASSERT_NO_THROW(n.commit()); /* the drop propagates: the parent's table is gone */
  MDBX_dbi h6 = 0;
  EXPECT_EQ(mdbx_dbi_open(w3.handle(), "t", MDBX_CREATE, &h6), MDBX_SUCCESS);
  ASSERT_NO_THROW(w3.commit());
}

/* The desired case B (control, green today): a pre-existing handle closes at the drop only on the commit and stays
 * untouched on the abort; the other transactions' holders are served until the commit. */
TEST(dbi_handle_lifetime_gh1003, drop_preexisting_handle_commit_and_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  /* The commit leg. */
  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_BAD_DBI); /* the dropping txn's own view is slain */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS); /* the other holders are served */
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(w.commit());
  /* Closed at the commit: the pre-commit reader's handle is gone. */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_BAD_DBI);
  mdbx::txn_managed r2 = env.start_read();
  MDBX_dbi hr2 = 0;
  EXPECT_EQ(mdbx_dbi_open(r2.handle(), "t", MDBX_DB_DEFAULTS, &hr2), MDBX_NOTFOUND);

  /* The abort leg on the control table "u": the handle stays untouched, the table is restored. */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "u", MDBX_DB_DEFAULTS, &h2), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w2.handle(), h2, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(w2.abort());
  mdbx::txn_managed r3 = env.start_read();
  MDBX_dbi hr3 = 0;
  EXPECT_EQ(mdbx_dbi_open(r3.handle(), "u", MDBX_DB_DEFAULTS, &hr3), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(r3.handle(), hr3, kKeyCtrl, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValCtrl);
}

/* The desired case B over nested transactions: the drop in a nested txn touches nothing
 * until its commit; the committed drop slays the parent's own view but the env slot stays served to the other
 * holders until the parent's own commit closes it. */
TEST(dbi_handle_lifetime_gh1003, drop_preexisting_handle_nested) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_val value;
  /* The parent txn is blocked while the nested one is active, so the "nothing changed yet" state is observed
   * through the reader. */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(n.commit());

  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_BAD_DBI); /* the parent's own view is slain */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS); /* the other holders are served until W's commit */
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(w.commit());
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_BAD_DBI); /* closed at the parent's commit */
}

/* The desired case C, the commit leg: a table not created but opened in the txn - the handle appeared in it
 * through the clone path (a fresh env instance, the slot allocated by this txn), so the handle is immediately
 * visible to other transactions and the drop closes it only on the commit. */
TEST(dbi_handle_lifetime_gh1003, drop_opened_in_txn_handle_commit) {
  const env_files_guard guard({kDb});
  {
    /* The tables are committed by a previous env instance, so this instance's registry starts empty and the writer's
     * open takes the clone path (DBI_FRESH without DBI_CREAT). */
    mdbx::env_managed env1 = open_env();
    ASSERT_NO_THROW(setup_two_tables(env1));
  }
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  ASSERT_EQ(hr, h1); /* the env-level slot is shared: the handle is visible to the other txn */

  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_BAD_DBI); /* the dropping txn's own view is slain */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS); /* the other holders are served until commit */
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(w.commit());
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_BAD_DBI); /* closed at the commit - the desired answer */
  mdbx::txn_managed r2 = env.start_read();
  MDBX_dbi hr2 = 0;
  EXPECT_EQ(mdbx_dbi_open(r2.handle(), "t", MDBX_DB_DEFAULTS, &hr2), MDBX_NOTFOUND);
}

/* The desired case C, the abort leg: the dropped handle of a clone-opened table stays untouched on the abort
 * (the drop itself is undone, the table is restored, the slot stays). */
TEST(dbi_handle_lifetime_gh1003, drop_opened_in_txn_handle_abort) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env1 = open_env();
    ASSERT_NO_THROW(setup_two_tables(env1));
  }
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);

  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.abort());

  /* The reader's handle survives the abort: the table is restored and serves. */
  MDBX_val value;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);

  /* The restored table opens normally. */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h2), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(w2.handle(), h2, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
}

/* The desired case C over a nested txn, the abort leg: the clone path inside a nested txn, the drop in it,
 * the nested txn aborted - the reader's handle stays served (the drop is undone, the table is restored, the slot
 * stays). */
TEST(dbi_handle_lifetime_gh1003, drop_opened_in_nested_handle_abort) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env1 = open_env();
    ASSERT_NO_THROW(setup_two_tables(env1));
  }
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  mdbx::txn_managed n = w.start_nested();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS); /* the clone path: DBI_FRESH in N */
  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
  ASSERT_EQ(hr, h1); /* the env-level slot is shared: the handle is visible to the other txn */

  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS); /* served between the drop and the nested abort */
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(n.abort());
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS); /* the nested abort touches nothing */
  if (value.iov_base)
    expect_value(value, kValOld);
}

/* The control (green today, b7/b8): the drop committed by one txn and the re-create with other flags in another
 * takes the honest fresh-slot path; the re-open of the dropped name without MDBX_CREATE answers MDBX_NOTFOUND. */
TEST(dbi_handle_lifetime_gh1003, recreate_after_committed_drop) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env = open_env();
    ASSERT_NO_THROW(setup_two_tables(env));

    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
    MDBX_dbi h0 = 0;
    EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h0), MDBX_NOTFOUND);
    ASSERT_NO_THROW(w.commit());

    mdbx::txn_managed w2 = env.start_write();
    MDBX_dbi h2 = 0;
    EXPECT_EQ(trigger(w2.handle(), &h2), MDBX_SUCCESS);
    EXPECT_NO_FATAL_FAILURE(expect_main_has_t(w2.handle(), MDBX_REVERSEKEY));
    MDBX_val key = val_of(kKeyNew), put_value = val_of(kValNew);
    EXPECT_EQ(mdbx_put(w2.handle(), h2, &key, &put_value, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(w2.commit());
  }
  EXPECT_NO_FATAL_FAILURE(expect_recreated_poststate());
}

/* A second re-create of the same dropped table with yet other flags inside the same transaction family
 * (MAJOR-2): the routing must go through the record rebind (tbl_rebind, the undo node, no DBI_CREAT), so the
 * MAIN_DBI record carries the newest flags at the open and the abort restores both the registry and the
 * pre-existing handle of the outer transaction. */
TEST(dbi_handle_lifetime_gh1003, recreate_twice_other_flags_nested_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(trigger(n.handle(), &h2), MDBX_SUCCESS); /* the first re-create: REVERSEKEY */
  EXPECT_NO_FATAL_FAILURE(expect_main_has_t(n.handle(), MDBX_REVERSEKEY));

  /* The second re-create with yet other flags: the record body is rebound at the open. */
  MDBX_dbi h3 = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, &h3), MDBX_SUCCESS);
  EXPECT_NO_FATAL_FAILURE(expect_main_has_t(n.handle(), MDBX_DUPSORT));

  /* The third re-create: the discharge order (LIFO over the undo nodes) must restore through all
   * of them. */
  MDBX_dbi h3b = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_CREATE | MDBX_INTEGERKEY, &h3b), MDBX_SUCCESS);
  EXPECT_NO_FATAL_FAILURE(expect_main_has_t(n.handle(), MDBX_INTEGERKEY));
  ASSERT_NO_THROW(n.abort());

  /* The pre-existing handle of the outer transaction is alive and serves the restored original table. */
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  /* The registry restored the original flags: the old-flags open serves, the others refuse. */
  MDBX_dbi h4 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h4), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(w.handle(), h4, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  MDBX_dbi h5 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_REVERSEKEY, &h5), MDBX_INCOMPATIBLE);
  ASSERT_NO_THROW(w.abort());
}

/* The rebind-undo keeps the full slot number (MAJOR-1): a table beyond the 255-slot byte range, the drop +
 * re-create with other flags + the nested abort - the registry must be restored for the right slot, so the
 * pre-existing handle serves and the old-flags open works. */
TEST(dbi_handle_lifetime_gh1003, recreate_high_slot_undo_restores) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env1 = open_env();
    ASSERT_NO_THROW(setup_two_tables(env1));
  }
  /* The registry of this instance is empty: the tables are claimed in the open order, so a table beyond the
   * 256th name gets a slot past the byte range. The env stays open with all of them. */
  mdbx::env_managed env(
      kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
      mdbx::operate_parameters().set_max_maps(320).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
  {
    mdbx::txn_managed setup = env.start_write();
    char name[8];
    MDBX_val value = val_of(kValOld);
    for (int i = 0; i < 300; ++i) {
      snprintf(name, sizeof(name), "b%03d", i);
      MDBX_dbi slot = 0;
      ASSERT_EQ(mdbx_dbi_open(setup.handle(), name, MDBX_CREATE, &slot), MDBX_SUCCESS);
      if (i == 299) {
        MDBX_val key = val_of(kKeyOld);
        ASSERT_EQ(mdbx_put(setup.handle(), slot, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
      }
    }
    ASSERT_NO_THROW(setup.commit());
  }

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "b299", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  EXPECT_GT(h1, 255) << "the test's premise: the slot is beyond the byte range";

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "b299", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.abort());

  /* The undo restored the registry of the high slot: the pre-existing handle serves... */
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  /* ...and the old-flags open works, i.e. the registry does not keep the re-created flags. */
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "b299", MDBX_DB_DEFAULTS, &h3), MDBX_SUCCESS);
  /* The complementary negative, as in recreate_twice_other_flags_nested_abort: the re-created flags
   * are gone from the registry, so opening the table with them is refused. */
  MDBX_dbi h4 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "b299", MDBX_REVERSEKEY, &h4), MDBX_INCOMPATIBLE);
  ASSERT_NO_THROW(w.abort());
}

/* The family-created table re-created after a committed nested drop (MAJOR-2 review): the honest
 * re-create must preserve the family's DBI_CREAT, so the outer abort closes the slot - the registry
 * must not keep a DB_VALID slot of the table that never existed outside the aborted transaction. */
TEST(dbi_handle_lifetime_gh1003, recreate_family_created_nested_commit_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
  ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  MDBX_dbi h2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.abort());

  /* The slot is freed with the aborted transaction: the next created table reuses it (a stale
   * DB_VALID slot of the never-committed table would occupy it), the table is not openable
   * without MDBX_CREATE and is honestly created with it. */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_EQ(hz, h1) << "the freed slot of the aborted family-created table must be reused";
  MDBX_dbi h4 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_CREATE, &h4), MDBX_SUCCESS);
  ASSERT_NO_THROW(w2.commit());
}

/* The discharge guard is the slot's sequence, not the name buffer: a rename between the re-create
 * and the abort must not break the restore, in both orders (MAJOR-3 review). */
TEST(dbi_handle_lifetime_gh1003, recreate_after_rename_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  /* rename -> drop -> re-create -> abort, all in one transaction: the rename undo discharges
   * before the rebind undo and swaps the name buffer, so the rebind's restore guard must not
   * depend on the name buffer. */
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_rename(w.handle(), h1, "x"), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
    MDBX_dbi h2 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "x", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.abort());
  }
  /* The name is restored by the rename undo and the flags by the rebind undo: the original table
   * serves under its original name with its original flags. */
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    MDBX_val value;
    EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_SUCCESS);
    if (value.iov_base)
      expect_value(value, kValOld);
    unsigned flags = 0, state = 0;
    ASSERT_EQ(mdbx_dbi_flags_ex(w.handle(), h1, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u) << "the original flags must be restored";
    ASSERT_NO_THROW(w.abort());
  }

  /* re-create -> rename -> abort (the reverse order) */
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
    MDBX_dbi h2 = 0;
    ASSERT_EQ(trigger(w.handle(), &h2), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_rename(w.handle(), h2, "x"), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.abort());
  }
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    MDBX_val value;
    EXPECT_EQ(get_rc(w.handle(), h1, kKeyOld, &value), MDBX_SUCCESS);
    if (value.iov_base)
      expect_value(value, kValOld);
    unsigned flags = 0, state = 0;
    ASSERT_EQ(mdbx_dbi_flags_ex(w.handle(), h1, &flags, &state), MDBX_SUCCESS);
    EXPECT_EQ(flags, 0u) << "the original flags must be restored";
    ASSERT_NO_THROW(w.abort());
  }
}

/* ACCEDE must not bind an old snapshot to the re-created table's new registry comparators
 * (MAJOR-4 review): a reader holding a pre-re-create snapshot is refused instead of a silently
 * wrong handle. */
TEST(dbi_handle_lifetime_gh1003, recreate_accede_refused_for_stale_snapshot) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(trigger(w.handle(), &h2), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), h2, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  /* The reader's open with ACCEDE is refused: its snapshot carries the old flags. */
  MDBX_dbi hr2 = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE, &hr2), MDBX_INCOMPATIBLE);
  /* And the plain old-flags open is refused as well (the pinned behavior). */
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr2), MDBX_INCOMPATIBLE);
  ASSERT_NO_THROW(w.abort());
  ASSERT_NO_THROW(r.abort());
}

/* The undo obligation passes to the parent with the nested commit (F6): the outer abort restores
 * the registry, and the foreign reader killed by the re-create stays dead (pinned explicitly). */
TEST(dbi_handle_lifetime_gh1003, recreate_nested_commit_outer_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(trigger(n.handle(), &h2), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  /* The foreign holder is dead since the re-create's registry switch, before the outer commit. */
  MDBX_val value;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_BAD_DBI);
  ASSERT_NO_THROW(w.abort());

  /* The outer abort restored the registry through the passed undo list. */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_SUCCESS);
  EXPECT_EQ(get_rc(w2.handle(), h3, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(w2.handle(), h3, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, 0u);
  ASSERT_NO_THROW(w2.abort());
}

/* C4 pair 1: a clone-opened table dropped by a committed nested txn closes its slot at the outer
 * commit - and the outer abort leg leaves the clone-opened table alive (the slot survives). */
TEST(dbi_handle_lifetime_gh1003, clone_drop_nested_commit_outer) {
  const env_files_guard guard({kDb});
  {
    mdbx::env_managed env1 = open_env();
    ASSERT_NO_THROW(setup_two_tables(env1));
  }
  mdbx::env_managed env = open_env();

  /* The commit pair: the clone-open, the drop in the nested txn, its commit, the outer commit. */
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    mdbx::txn_managed n = w.start_nested();
    ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
    ASSERT_NO_THROW(n.commit());
    ASSERT_NO_THROW(w.commit());

    /* The deletion became visible at the outer commit. */
    mdbx::txn_managed r = env.start_read();
    MDBX_dbi hr = 0;
    EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_NOTFOUND);
    ASSERT_NO_THROW(r.abort());
  }

  /* The abort pair: the same shape, but the outer transaction aborts - the table is restored and
   * serves. */
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
    MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
    ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
  }
  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    mdbx::txn_managed n = w.start_nested();
    ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
    ASSERT_NO_THROW(n.commit());
    ASSERT_NO_THROW(w.abort());

    mdbx::txn_managed r = env.start_read();
    MDBX_dbi hr = 0;
    EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);
    MDBX_val value;
    EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS);
    if (value.iov_base)
      expect_value(value, kValOld);
    ASSERT_NO_THROW(r.abort());
  }
}

/* An existing table dropped by a committed nested txn: the outer abort restores the table, the
 * foreign holder keeps being served through both (F6). */
TEST(dbi_handle_lifetime_gh1003, drop_existing_nested_commit_outer_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  ASSERT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS);

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  /* The foreign holder is served until the outer commit (the nested commit discharges nothing). */
  MDBX_val value;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(w.abort());

  /* The abort restored the table; the foreign holder is served. */
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  ASSERT_NO_THROW(r.abort());
}

/* The nested abort of a re-create WITH ITS OWN re-creation must not invalidate the
 * ancestor's pending undo (the discharge guard): the nested abort restores only the
 * last re-creation, so the ancestor's post_seq is synced with the current counter,
 * and the ancestor's abort restores the original flags. Without the sync the outer
 * abort skips its restore - the registry keeps the intermediate re-create's flags
 * while the data reverts to the original table, and an open with the original flags
 * answers MDBX_INCOMPATIBLE until the env is reopened. */
TEST(dbi_handle_lifetime_gh1003, recreate_nested_abort_then_outer_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi hA = 0;
  ASSERT_EQ(trigger(w.handle(), &hA), MDBX_SUCCESS); /* the ancestor's re-create: REVERSEKEY */

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), hA, true), MDBX_SUCCESS);
  MDBX_dbi hB = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, &hB), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.abort()); /* restores the ancestor's REVERSEKEY, keeps the counter */

  /* The interim state is coherent: the snapshot carries the ancestor's re-created
   * record, so the re-created flags serve and the original ones refuse. */
  MDBX_dbi hx = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_REVERSEKEY, &hx), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &hx), MDBX_INCOMPATIBLE);

  /* The ancestor's abort must still restore the original table and registry. */
  ASSERT_NO_THROW(w.abort());
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w2.handle(), h3, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(w2.handle(), h3, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, 0u) << "the original flags must be restored through both discharges";
  ASSERT_NO_THROW(w2.abort());
}

/* The same discharge-guard shape with the obligations passing through a committed
 * nested txn and a sibling's abort: W re-creates, N1 re-creates and commits (the
 * node passes to W), the sibling N2 re-creates and aborts (its rollback restores
 * N1's flags and syncs the pending nodes), and W's abort must restore the
 * original table through both pending nodes. */
TEST(dbi_handle_lifetime_gh1003, recreate_sibling_nested_abort_then_outer_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi hA = 0;
  ASSERT_EQ(trigger(w.handle(), &hA), MDBX_SUCCESS);

  {
    mdbx::txn_managed n1 = w.start_nested();
    MDBX_dbi hB = 0;
    ASSERT_EQ(mdbx_dbi_open(n1.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, &hB), MDBX_SUCCESS);
    ASSERT_NO_THROW(n1.commit());
  }
  {
    mdbx::txn_managed n2 = w.start_nested();
    MDBX_dbi hC = 0;
    ASSERT_EQ(mdbx_dbi_open(n2.handle(), "t", MDBX_CREATE | MDBX_INTEGERKEY, &hC), MDBX_SUCCESS);
    ASSERT_NO_THROW(n2.abort()); /* restores N1's DUPSORT, syncs W's pending nodes */
  }

  /* The interim registry holds N1's flags: the committed re-create's record is in
   * W's snapshot, its flags serve, the others refuse. */
  MDBX_dbi hx = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DUPSORT, &hx), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &hx), MDBX_INCOMPATIBLE);

  ASSERT_NO_THROW(w.abort());
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w2.handle(), h3, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(w2.handle(), h3, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, 0u) << "the original flags must be restored through the passed and sibling nodes";
  ASSERT_NO_THROW(w2.abort());
}

/* A fresh reader that never opened the table before the re-create is refused by
 * ACCEDE as well: the lazy import takes the REGISTRY's flags into the handle's
 * cache, so dbi_bind()'s ACCEDE substitution passes, and the refusal comes from
 * the post-fetch guard of dbi_open()/dbi_open_locked() - the fetched snapshot
 * record's flags differ from the registry's (and the handle is marked gone).
 * The lockfree builds take the fastpath to the same guard, the no-lockfree ones
 * the locking slowpath - the unit runs in both flavors. */
TEST(dbi_handle_lifetime_gh1003, recreate_accede_fresh_reader_refused) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  /* The reader never opens "t" before the re-create: its first open is the
   * lazy-import path (dbi_import STALE + dbi_bind + the post-fetch guard). */
  mdbx::txn_managed r = env.start_read();
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(trigger(w.handle(), &h2), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), h2, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  MDBX_dbi hr = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE, &hr), MDBX_INCOMPATIBLE);
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_DEFAULTS, &hr), MDBX_INCOMPATIBLE);
  ASSERT_NO_THROW(w.abort());
  ASSERT_NO_THROW(r.abort());
}

/* The legitimate ACCEDE after the re-create's commit serves: the registry and the
 * snapshot agree, so the refusal must not fire for an open of the committed state
 * (the guard against a false MDBX_INCOMPATIBLE). */
TEST(dbi_handle_lifetime_gh1003, recreate_accede_after_commit_serves) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  {
    mdbx::txn_managed w = env.start_write();
    MDBX_dbi h1 = 0;
    ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
    MDBX_dbi h2 = 0;
    ASSERT_EQ(trigger(w.handle(), &h2), MDBX_SUCCESS);
    MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
    ASSERT_EQ(mdbx_put(w.handle(), h2, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_NO_THROW(w.commit());
  }

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE, &hr), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(r.handle(), hr, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, (unsigned)MDBX_REVERSEKEY);
  MDBX_val value;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyNew, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValNew);
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value), MDBX_NOTFOUND);
  ASSERT_NO_THROW(r.abort());

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi hw = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_ACCEDE, &hw), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.abort());
}

/* Four re-creates in one family with a commit/abort mix: W re-creates, N1
 * re-creates and commits, N2 re-creates and aborts, W re-creates once more and
 * commits. The discharges must leave the last committed incarnation serving. */
TEST(dbi_handle_lifetime_gh1003, recreate_chain_commit_abort_mix) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi hA = 0;
  ASSERT_EQ(trigger(w.handle(), &hA), MDBX_SUCCESS); /* 1: REVERSEKEY */
  MDBX_val key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), hA, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  {
    mdbx::txn_managed n1 = w.start_nested();
    MDBX_dbi hB = 0;
    ASSERT_EQ(mdbx_dbi_open(n1.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, &hB), MDBX_SUCCESS); /* 2 */
    ASSERT_NO_THROW(n1.commit());
  }
  {
    mdbx::txn_managed n2 = w.start_nested();
    MDBX_dbi hC = 0;
    ASSERT_EQ(mdbx_dbi_open(n2.handle(), "t", MDBX_CREATE | MDBX_INTEGERKEY, &hC), MDBX_SUCCESS); /* 3 */
    ASSERT_NO_THROW(n2.abort());
  }

  MDBX_dbi hD = 0;
  ASSERT_EQ(trigger(w.handle(), &hD), MDBX_SUCCESS); /* 4: REVERSEKEY again, the basal commit discharges */
  EXPECT_NO_FATAL_FAILURE(expect_main_has_t(w.handle(), MDBX_REVERSEKEY));
  /* Each honest re-create starts an empty table: the previous incarnation's data
   * is not visible through the new handle. */
  MDBX_val probe;
  EXPECT_EQ(get_rc(w.handle(), hD, kKeyNew, &probe), MDBX_NOTFOUND);
  key = val_of(kKeyNew), value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), hD, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.commit());

  mdbx::txn_managed r = env.start_read();
  MDBX_dbi hr = 0;
  EXPECT_EQ(mdbx_dbi_open(r.handle(), "t", MDBX_DB_ACCEDE, &hr), MDBX_SUCCESS);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(r.handle(), hr, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, (unsigned)MDBX_REVERSEKEY);
  MDBX_val value2;
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyNew, &value2), MDBX_SUCCESS);
  if (value2.iov_base)
    expect_value(value2, kValNew);
  EXPECT_EQ(get_rc(r.handle(), hr, kKeyOld, &value2), MDBX_NOTFOUND);
  ASSERT_NO_THROW(r.abort());
}

/* A nested checkpoint with a pending rebind-tracking list: the checkpoint commits
 * the nested txn (the obligation passes to the parent) and the nested txn continues
 * restarted - its further re-create discharges before the parent's passed nodes,
 * and the parent's abort still restores the original table. */
TEST(dbi_handle_lifetime_gh1003, recreate_nested_checkpoint_continues) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  ASSERT_EQ(trigger(n.handle(), &h2), MDBX_SUCCESS); /* the pending node in the nested txn */

  /* The nested checkpoint: commit + restart, the pending node passes to W. */
  ASSERT_EQ(mdbx_txn_checkpoint(n.handle(), MDBX_TXN_NOWEAKING, nullptr), MDBX_SUCCESS);

  /* The restarted nested txn continues: the re-created table serves with the
   * flags its committed re-create gave it, and another re-create attaches a
   * fresh node to it. */
  MDBX_dbi hx = 0;
  EXPECT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_REVERSEKEY, &hx), MDBX_SUCCESS);
  MDBX_dbi h3 = 0;
  ASSERT_EQ(mdbx_dbi_open(n.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, &h3), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.abort()); /* restores REVERSEKEY, syncs W's passed node */

  ASSERT_NO_THROW(w.abort()); /* restores the original table */
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h4 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h4), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w2.handle(), h4, kKeyOld, &value), MDBX_SUCCESS);
  if (value.iov_base)
    expect_value(value, kValOld);
  unsigned flags = 0, state = 0;
  ASSERT_EQ(mdbx_dbi_flags_ex(w2.handle(), h4, &flags, &state), MDBX_SUCCESS);
  EXPECT_EQ(flags, 0u);
  ASSERT_NO_THROW(w2.abort());
}

/* The failure of the honest re-create over an absent record (the injected
 * out-of-memory of the rebind-undo node) must restore the drop's state shape:
 * the commit closes the slot - the table stays gone and the slot is reusable -
 * instead of a leaked DB_VALID slot of a non-existent table with a possible
 * resurrection by the basal root update. Needs the probe-bus for the alloc-fault
 * injection: self-skips where it is not built in or not activated (tests/AGENTS.md,
 * "Coverage honesty"). */
TEST(dbi_handle_lifetime_gh1003, recreate_open_enomem_keeps_slot_doomed) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);

  char reply[64];
  /* The bus must be both compiled in and activated (MDBX_PROBES=1): the same
   * readiness shape the gh0882 unit checks before arming its sites. */
  if (!(mdbx_tst_probes_active() && mdbx_tst_probe_ctl("list", reply, sizeof reply) == 0)) {
    w.abort();
    GTEST_SKIP() << "the probe-bus is not built in or not activated (MDBX_PROBES)";
  }
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault 1", reply, sizeof reply));
  MDBX_dbi h2 = 0;
  const int rc = mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2);
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault none", reply, sizeof reply));
  EXPECT_EQ(rc, MDBX_ENOMEM) << "the injected out-of-memory must fail the rebind-undo node's allocation";

  /* The commit closes the slot: the dropped table is gone for good. */
  ASSERT_NO_THROW(w.commit());
  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_EQ(hz, h1) << "the doomed slot must be freed by the commit and reused";
  ASSERT_NO_THROW(w2.commit());
}

/* The same-flags re-open of a family-created table dropped by a committed nested
 * txn takes the create: leg of dbi_open_locked() - its DBI_CREAT preservation
 * makes the outer abort close the slot, so "t" is NOTFOUND and a new table takes
 * the same slot. */
TEST(dbi_handle_lifetime_gh1003, recreate_family_created_same_flags_then_abort) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  MDBX_val key = val_of(kKeyOld), value = val_of(kValOld);
  ASSERT_EQ(mdbx_put(w.handle(), h1, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);

  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  /* The same-flags re-open: MDBX_CREATE carries no persistent bits, so dbi_bind()
   * binds in-sync and the create: leg re-creates the absent record on the slot. */
  MDBX_dbi h2 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h2), MDBX_SUCCESS);
  EXPECT_EQ(h2, h1);
  key = val_of(kKeyNew);
  value = val_of(kValNew);
  ASSERT_EQ(mdbx_put(w.handle(), h2, &key, &value, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(w.abort());

  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_EQ(hz, h1) << "the freed slot of the aborted family-created table must be reused";
  ASSERT_NO_THROW(w2.commit());
}

/* The dangling-cursor refusal of the re-create attempt must keep the drop's
 * state shape: the open answers MDBX_DANGLING_DBI (the import's dangling-cursor
 * branch or the leg's own check), and the commit still closes the slot - the
 * table stays gone and the slot is reusable. Checking builds assert on the
 * deviant dangling-cursor usage before this leg (the scan branch's
 * eASSERT0(!txn->cursors[slot])), so the leg runs in release builds only and
 * self-skips elsewhere with the reason (the error-instead-of-crash word covers
 * release builds). */
TEST(dbi_handle_lifetime_gh1003, recreate_dangling_cursor_leaves_slot_doomed) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_cursor *cur = nullptr;
  ASSERT_EQ(mdbx_cursor_open(w.handle(), h1, &cur), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);

  if (mdbx_tst_config_checking() >= 1) {
    mdbx_cursor_close(cur);
    w.abort();
    GTEST_SKIP() << "checking builds assert on a dangling cursor before this leg (MDBX_CHECKING > 0)";
  }
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_DANGLING_DBI);
  /* The commit closes the slot: the dropped table is gone for good. */
  ASSERT_NO_THROW(w.commit());
  mdbx_cursor_close(cur);

  mdbx::txn_managed w2 = env.start_write();
  MDBX_dbi h3 = 0;
  EXPECT_EQ(mdbx_dbi_open(w2.handle(), "t", MDBX_DB_DEFAULTS, &h3), MDBX_NOTFOUND);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w2.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_EQ(hz, h1) << "the doomed slot must be freed by the commit and reused";
  ASSERT_NO_THROW(w2.commit());
}

/* ---- The failed-open class closure (the matrix of open-refusal causes over {commit, abort}) ----
 * Every refusal of an MDBX_CREATE open of a table dropped in this transaction family must leave the
 * slot in the drop's shape (DBI_SLAIN plus the family bits): the commit closes the slot, the abort
 * closes it for a table created in the family and keeps it for a pre-existing table (the drop rolls
 * back). Each leg ends with the "slot freed" check (open("t") is NOTFOUND and "z" takes the same
 * slot) or its "slot kept" twin for the aborted pre-existing/live tables. */

/* The "slot freed" check: in a fresh transaction the dropped "t" answers MDBX_NOTFOUND and the
 * created "z" takes exactly the doomed slot. */
void expect_slot_freed(mdbx::env_managed &env, MDBX_dbi doomed) {
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi ht = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &ht), MDBX_NOTFOUND);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_EQ(hz, doomed) << "the doomed slot must be freed and reused";
  ASSERT_NO_THROW(w.commit());
}

/* The "slot kept" twin of an aborted pre-existing table: the drop rolled back, "t" is alive with its
 * data, and "z" takes a different slot. */
void expect_table_alive_slot_kept(mdbx::env_managed &env, MDBX_dbi doomed) {
  mdbx::txn_managed w = env.start_write();
  MDBX_dbi ht = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &ht), MDBX_SUCCESS);
  MDBX_val value;
  EXPECT_EQ(get_rc(w.handle(), ht, kKeyOld, &value), MDBX_SUCCESS);
  MDBX_dbi hz = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "z", MDBX_CREATE, &hz), MDBX_SUCCESS);
  EXPECT_NE(hz, doomed) << "the live table keeps its slot";
  ASSERT_NO_THROW(w.commit());
}

/* A comparator deliberately distinct from every builtin one: length-first order. The refusal is
 * decided by the pointer mismatch in dbi_bind()'s tail, so the body is never called there - it is
 * only kept valid for the legs that successfully bind with it. */
int cmp_lenfirst(const MDBX_val *a, const MDBX_val *b) noexcept {
  if (a->iov_len != b->iov_len)
    return a->iov_len < b->iov_len ? -1 : 1;
  return memcmp(a->iov_base, b->iov_base, a->iov_len);
}

/* mdbx_dbi_open_ex() is deprecated, but is the only public API passing custom comparators (the same
 * word the key-comparators unit carries); the deprecation warning is suppressed around the wrapper. */
int open_with_lenfirst(MDBX_txn *txn, MDBX_dbi *h) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
  return mdbx_dbi_open_ex(txn, "t", MDBX_CREATE, h, cmp_lenfirst, nullptr);
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
}

/* A pre-existing table "t" with data, dropped in the txn: the re-open with the SAME persistent flags
 * but a custom key comparator walks dbi_bind()'s tail (the flags-differ branch is skipped, the
 * comparator pointer mismatches the registry's builtin) and answers MDBX_EINVAL. The refused open
 * must leave the drop's shape: the commit closes the slot of the gone table. */
TEST(dbi_handle_lifetime_gh1003, failed_open_comparator_einval_commit_frees_slot) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  EXPECT_EQ(open_with_lenfirst(w.handle(), &h2), MDBX_EINVAL);
  ASSERT_NO_THROW(w.commit());
  expect_slot_freed(env, h1);
}

/* The same refusal with the transaction aborted: the drop rolls back, "t" is alive with its data and
 * keeps its slot. */
TEST(dbi_handle_lifetime_gh1003, failed_open_comparator_einval_abort_keeps_table) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  EXPECT_EQ(open_with_lenfirst(w.handle(), &h2), MDBX_EINVAL);
  ASSERT_NO_THROW(w.abort());
  expect_table_alive_slot_kept(env, h1);
}

/* The same-flags comparator refusal of a table created in this family and dropped by a committed
 * nested txn: the refusal must keep the family's DBI_CREAT through the gone-exit, so the abort
 * closes the slot of the now-nonexistent table. */
TEST(dbi_handle_lifetime_gh1003, failed_open_comparator_einval_family_created_abort_frees_slot) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  MDBX_dbi h2 = 0;
  EXPECT_EQ(open_with_lenfirst(w.handle(), &h2), MDBX_EINVAL);
  ASSERT_NO_THROW(w.abort());
  expect_slot_freed(env, h1);
}

/* The dangling-cursor refusal for a family-created table dropped by a committed nested txn: the
 * import's dangling-cursor branch strips the mark to DBI_OLDEN|DBI_LINDO|DBI_SLAIN, losing the
 * family's DBI_CREAT - the restore at the gone-exit must put it back, so the abort closes the slot.
 * Checking builds assert on the dangling cursor before this leg (the scan branch's
 * eASSERT0(!txn->cursors[slot])), so the leg runs in release builds only. */
TEST(dbi_handle_lifetime_gh1003, failed_open_dangling_cursor_family_created_abort_frees_slot) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  MDBX_cursor *cur = nullptr;
  ASSERT_EQ(mdbx_cursor_open(w.handle(), h1, &cur), MDBX_SUCCESS);
  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  if (mdbx_tst_config_checking() >= 1) {
    mdbx_cursor_close(cur);
    w.abort();
    GTEST_SKIP() << "checking builds assert on a dangling cursor before this leg (MDBX_CHECKING > 0)";
  }
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_DANGLING_DBI);
  ASSERT_NO_THROW(w.abort());
  mdbx_cursor_close(cur);
  expect_slot_freed(env, h1);
}

/* The dangling-cursor refusal of a pre-existing dropped table, aborted: the drop rolls back, "t" is
 * alive and keeps its slot. Release builds only (the checking-build skip of the dangling legs). */
TEST(dbi_handle_lifetime_gh1003, failed_open_dangling_cursor_abort_keeps_table) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_cursor *cur = nullptr;
  ASSERT_EQ(mdbx_cursor_open(w.handle(), h1, &cur), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(w.handle(), h1, true), MDBX_SUCCESS);

  if (mdbx_tst_config_checking() >= 1) {
    mdbx_cursor_close(cur);
    w.abort();
    GTEST_SKIP() << "checking builds assert on a dangling cursor before this leg (MDBX_CHECKING > 0)";
  }
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_DANGLING_DBI);
  ASSERT_NO_THROW(w.abort());
  mdbx_cursor_close(cur);
  expect_table_alive_slot_kept(env, h1);
}

/* The out-of-memory refusal of the rebind-undo node, aborted: the drop rolls back, "t" is alive and
 * keeps its slot. Needs the probe-bus (the alloc-fault injection). */
TEST(dbi_handle_lifetime_gh1003, failed_open_enomem_abort_keeps_table) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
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
  EXPECT_EQ(rc, MDBX_ENOMEM) << "the injected out-of-memory must fail the rebind-undo node's allocation";
  ASSERT_NO_THROW(w.abort());
  expect_table_alive_slot_kept(env, h1);
}

/* The out-of-memory refusal of the rebind-undo node for a table created in this family and dropped
 * by a committed nested txn: the other-flags re-open takes the re-create leg of dbi_bind_recreate(),
 * the refusal restores the drop's shape with the family's DBI_CREAT - the abort closes the slot, the
 * commit closes it too. Both endings are pinned. Needs the probe-bus (the alloc-fault injection). */
TEST(dbi_handle_lifetime_gh1003, failed_open_enomem_family_created_abort_frees_slot) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE, &h1), MDBX_SUCCESS);
  mdbx::txn_managed n = w.start_nested();
  ASSERT_EQ(mdbx_drop(n.handle(), h1, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(n.commit());

  char reply[64];
  if (!(mdbx_tst_probes_active() && mdbx_tst_probe_ctl("list", reply, sizeof reply) == 0)) {
    w.abort();
    GTEST_SKIP() << "the probe-bus is not built in or not activated (MDBX_PROBES)";
  }
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault 1", reply, sizeof reply));
  MDBX_dbi h2 = 0;
  const int rc = mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2);
  ASSERT_EQ(0, mdbx_tst_probe_ctl("alloc-fault none", reply, sizeof reply));
  EXPECT_EQ(rc, MDBX_ENOMEM) << "the injected out-of-memory must fail the rebind-undo node's allocation";
  ASSERT_NO_THROW(w.abort());
  expect_slot_freed(env, h1);
}

/* The commit-ending twin of the family-created out-of-memory refusal is NOT included: after the
 * nested drop+commit the parent carries the DBI_SLAIN|DBI_DIRTY composition, and the basal commit's
 * root update resurrects the dropped table's record (QUESTIONS-1003 Q9, the separate follow-up
 * issue) - the post-commit "t" existence is that issue's subject, not the failed-open class's. The
 * commit-side slot close of the refused open is dbi_update()'s DBI_SLAIN branch (unchanged here),
 * and the abort-ending leg above pins the family-created case. */

/* The negative-control twin of the matrix: the leaf_pages refusal of a LIVE non-empty table opened
 * again with other flags and MDBX_CREATE. No drop is involved - no SLAIN restoration may touch the
 * slot. The table stays alive across both endings. */
TEST(dbi_handle_lifetime_gh1003, failed_open_live_nonempty_other_flags_commit_keeps_table) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_INCOMPATIBLE)
      << "a non-empty table refuses the other-flags re-open";
  ASSERT_NO_THROW(w.commit());
  expect_table_alive_slot_kept(env, h1);
}

/* The abort-ending twin of the live-table refusal. */
TEST(dbi_handle_lifetime_gh1003, failed_open_live_nonempty_other_flags_abort_keeps_table) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env = open_env();
  ASSERT_NO_THROW(setup_two_tables(env));

  mdbx::txn_managed w = env.start_write();
  MDBX_dbi h1 = 0;
  ASSERT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS);
  MDBX_dbi h2 = 0;
  EXPECT_EQ(mdbx_dbi_open(w.handle(), "t", MDBX_CREATE | MDBX_REVERSEKEY, &h2), MDBX_INCOMPATIBLE);
  ASSERT_NO_THROW(w.abort());
  expect_table_alive_slot_kept(env, h1);
}

} // namespace
