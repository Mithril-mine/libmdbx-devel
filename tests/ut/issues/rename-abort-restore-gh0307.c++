/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but
/// not limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

// Regression tests for https://github.com/Mithril-mine/libmdbx-devel/issues/307
// mdbx_dbi_rename() published the new name process-wide immediately and nothing restored it when the
// transaction (or a nested child) aborted. An aborted rename followed by a parent commit left both
// names in the main table sharing the same pages (silent committed corruption), and a top-level
// aborted rename left the handle unusable (MDBX_BAD_DBI) with the rename name persisting.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

namespace {

constexpr int kRows = 2000;
constexpr char kFillValue[] = "valuevaluevaluevaluevaluevaluevaluevaluevaluevalue";
constexpr size_t kFillValueLen = sizeof(kFillValue) - 1;

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const char *value) {
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), strlen(key)};
  MDBX_val v = {const_cast<void *>(static_cast<const void *>(value)), strlen(value)};
  ASSERT_EQ(mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
}

void fill_and_commit(mdbx::env_managed &env, MDBX_dbi &dbi) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  char key[32];
  for (int i = 0; i < kRows; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    must_put(txn.handle(), dbi, key, kFillValue);
  }
  ASSERT_NO_THROW(txn.commit());
}

/* Opens the database and checks the naming after aborted renames: the
 * expected-present name must resolve to the table with its first row
 * readable (kFillValueLen bytes), the expected-absent one must not open. */
void verify_two_names(const std::string &db, const char *present, const char *absent, size_t expect_value_len,
                      const char *context) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi d = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), present, MDBX_DB_ACCEDE, &d), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("k00000001")), 9}, v;
  ASSERT_EQ(mdbx_get(txn.handle(), d, &k, &v), MDBX_SUCCESS);
  ASSERT_EQ(v.iov_len, expect_value_len);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), absent, MDBX_DB_ACCEDE, &d), MDBX_NOTFOUND)
      << context << ": the absent name must not resolve";
}

TEST(rename_abort_restore_gh0307, top_level_rename_abort) {
  const std::string db = "issue0307-a.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  fill_and_commit(env, dbi);

  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_rename(txn.handle(), dbi, "u"), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.abort());

  /* the handle of the renamed table must stay usable via the old name */
  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("k00000001")), 9}, v;
  ASSERT_EQ(mdbx_get(txn.handle(), dbi, &k, &v), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
  /* Closed for the verifying env: the second env cannot share the NOSUBDIR
   * lock. */
  ASSERT_NO_THROW(env.close());
  verify_two_names(db, "t", "u", kFillValueLen, "the aborted rename");
}

TEST(rename_abort_restore_gh0307, nested_rename_abort_parent_commit) {
  const std::string db = "issue0307-b.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  fill_and_commit(env, dbi);

  /* the table is made dirty in the parent, the child renames it and is
   * aborted, the parent commits: the committed state must keep "t" intact */
  mdbx::txn_managed parent = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(parent.handle(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  must_put(parent.handle(), dbi, "k00000000", "v2");
  mdbx::txn_managed child = parent.start_nested();
  ASSERT_EQ(mdbx_dbi_rename(child.handle(), dbi, "u"), MDBX_SUCCESS);
  ASSERT_NO_THROW(child.abort());
  ASSERT_NO_THROW(parent.commit());
  ASSERT_NO_THROW(env.close());
  verify_two_names(db, "t", "u", kFillValueLen, "the aborted rename");
}

TEST(rename_abort_restore_gh0307, rename_commit_is_unchanged) {
  const std::string db = "issue0307-c.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  fill_and_commit(env, dbi);

  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_rename(txn.handle(), dbi, "u"), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());

  mdbx::txn_managed rd = env.start_read();
  MDBX_dbi d2 = 0;
  ASSERT_EQ(mdbx_dbi_open(rd.handle(), "u", MDBX_DB_ACCEDE, &d2), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("k00000001")), 9}, v;
  ASSERT_EQ(mdbx_get(rd.handle(), d2, &k, &v), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(rd.handle(), "t", MDBX_DB_ACCEDE, &d2), MDBX_NOTFOUND);
}

TEST(rename_abort_restore_gh0307, top_level_double_rename_abort) {
  const std::string db = "issue0307-d.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  fill_and_commit(env, dbi);

  /* two renames of the same slot in one transaction, then abort: the undo
   * chain must unwind in reverse chronological order, leaving the original
   * name with its data and neither interim name behind */
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_rename(txn.handle(), dbi, "u"), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_rename(txn.handle(), dbi, "v"), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());
  verify_two_names(db, "t", "u", kFillValueLen, "the aborted renames");
  verify_two_names(db, "t", "v", kFillValueLen, "the aborted renames");
}

TEST(rename_abort_restore_gh0307, nested_rename_commit_parent_abort) {
  const std::string db = "issue0307-e.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  fill_and_commit(env, dbi);

  /* the nested transaction renames and commits, transferring the undo to
   * the parent; the parent then aborts — the whole timeline rolls back,
   * so the old name must survive */
  mdbx::txn_managed parent = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(parent.handle(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  mdbx::txn_managed child = parent.start_nested();
  ASSERT_EQ(mdbx_dbi_rename(child.handle(), dbi, "u"), MDBX_SUCCESS);
  ASSERT_NO_THROW(child.commit());
  ASSERT_NO_THROW(parent.abort());
  ASSERT_NO_THROW(env.close());
  verify_two_names(db, "t", "u", kFillValueLen, "the aborted rename");
}

TEST(rename_abort_restore_gh0307, create_rename_abort_recreate) {
  const std::string db = "issue0307-f.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  /* a table created and renamed in one aborted transaction: the slot is
   * slain on abort, the rename undo must not break the later re-create of
   * the original name */
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "s", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "row", "1");
  ASSERT_EQ(mdbx_dbi_rename(txn.handle(), dbi, "s2"), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.abort());

  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "s", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "row", "2");
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());

  mdbx::env_managed env2(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                         mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  /* declared after env2, so it is released before the env on every exit path */
  mdbx::txn_managed txn2 = env2.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn2.handle(), "s", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("row")), 3}, v;
  ASSERT_EQ(mdbx_get(txn2.handle(), dbi, &k, &v), MDBX_SUCCESS);
  EXPECT_EQ(v.iov_len, strlen("2"));
  must_put(txn2.handle(), dbi, "row", "3");
  ASSERT_EQ(mdbx_dbi_open(txn2.handle(), "s2", MDBX_DB_ACCEDE, &dbi), MDBX_NOTFOUND);
  ASSERT_NO_THROW(txn2.commit());
}

/* Общий каркас: таблица "u" с данными; вложенная транзакция удаляет её
 * (SLAIN-слот), nested_join() хвостом вызывает dbi_update(nested, true) —
 * раннее env-закрытие слота; затем родитель коммитится (pp7) или
 * откатывается (pp8). Пинит, что раннее закрытие SLAIN-слота не теряет и
 * не портит ни данные, ни открываемость таблицы. */
static void drop_in_nested_scenario(const std::string &db, bool parent_commit) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  char key[32], val[64];
  for (int i = 0; i < 500; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    snprintf(val, sizeof(val), "value-%08d", i);
    MDBX_val k = {key, strlen(key)}, v = {val, strlen(val)};
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());

  /* родитель + вложенная, удаляющая таблицу */
  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  mdbx::txn_managed nested = txn.start_nested();
  ASSERT_EQ(mdbx_drop(nested.handle(), dbi, true), MDBX_SUCCESS);
  ASSERT_NO_THROW(nested.commit());

  if (parent_commit)
    ASSERT_NO_THROW(txn.commit());
  else
    ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());

  /* reopen: состояние таблицы соответствует исходу родителя */
  env = mdbx::env_managed(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  txn = env.start_read();
  const int rc = mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &dbi);
  if (parent_commit) {
    EXPECT_EQ(rc, MDBX_NOTFOUND) << "the dropped table must stay dropped";
  } else {
    ASSERT_EQ(rc, MDBX_SUCCESS) << "the parent's abort must restore the table";
    size_t count = 0;
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, v;
    while (mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_NEXT) == MDBX_SUCCESS)
      ++count;
    cursor.close();
    EXPECT_EQ(count, 500u) << "the rollback must keep every record";
  }
  ASSERT_NO_THROW(txn.abort());
}

TEST(rename_abort_restore_gh0307, pp7_nested_drop_commit_then_parent_commit) {
  const std::string db = "issue0307d.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  drop_in_nested_scenario(db, true);
}

TEST(rename_abort_restore_gh0307, pp8_nested_drop_commit_then_parent_abort) {
  const std::string db = "issue0307e.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  drop_in_nested_scenario(db, false);
}

/* pp9: rename и drop в одной вложенной транзакции — один вызов
 * dbi_update(nested, true) в nested_join() разряжает и SLAIN-слот, и
 * undo-цепочку (передачей родителю); затем abort родителя откатывает
 * и переименование (undo применяется), и удаление (tree rollback). */
TEST(rename_abort_restore_gh0307, pp9_nested_drop_and_rename_commit_parent_abort) {
  const std::string db = "issue0307f.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi u = 0, t2 = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_CREATE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t2", MDBX_CREATE, &t2), MDBX_SUCCESS);
  char key[32], val[64];
  for (int i = 0; i < 500; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    snprintf(val, sizeof(val), "value-%08d", i);
    MDBX_val k = {key, strlen(key)}, v = {val, strlen(val)};
    ASSERT_EQ(mdbx_put(txn.handle(), u, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_put(txn.handle(), t2, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());

  /* одна вложенная транзакция: drop "u" + rename "t2" -> "t3" */
  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t2", MDBX_DB_ACCEDE, &t2), MDBX_SUCCESS);
  mdbx::txn_managed nested = txn.start_nested();
  ASSERT_EQ(mdbx_drop(nested.handle(), u, true), MDBX_SUCCESS);
  const MDBX_val new_name = {const_cast<void *>(static_cast<const void *>("t3")), 2};
  ASSERT_EQ(mdbx_dbi_rename2(nested.handle(), t2, &new_name), MDBX_SUCCESS);
  ASSERT_NO_THROW(nested.commit());
  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());

  /* reopen: abort родителя откатил всё — "u" и "t2" на месте, "t3" нет */
  env = mdbx::env_managed(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  txn = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t2", MDBX_DB_ACCEDE, &t2), MDBX_SUCCESS);
  size_t count_u = 0, count_t2 = 0;
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(u));
    MDBX_val k, v;
    while (mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_NEXT) == MDBX_SUCCESS)
      ++count_u;
    cursor.close();
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(t2));
    MDBX_val k, v;
    while (mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_NEXT) == MDBX_SUCCESS)
      ++count_t2;
    cursor.close();
  }
  EXPECT_EQ(count_u, 500u);
  EXPECT_EQ(count_t2, 500u);
  EXPECT_EQ(mdbx_dbi_open(txn.handle(), "t3", MDBX_DB_ACCEDE, &u), MDBX_NOTFOUND);
  ASSERT_NO_THROW(txn.abort());
}

} // namespace
