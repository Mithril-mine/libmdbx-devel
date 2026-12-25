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
/// Regression tests for https://github.com/Mithril-mine/libmdbx-devel/issues/311
/// (items 1 and 2 of 3).
///
/// Item 1: a mdbx_cursor_delete_range() that fails half-way (a named table's
/// record inside the range, reached because the tree has large pages) used to
/// leave the transaction committable with a half-cut tree, so the caller who
/// saw the error reasonably assumed nothing changed, but the commit damaged
/// the database. Now the transaction is marked as failed and the commit
/// refuses it.
///
/// Item 2: a range delete that covers every item of a table ended in
/// tbl_purge(), which reset the table's sequence - so identifiers would be
/// reused, contrary to the mdbx_dbi_sequence() contract. Now a whole-tree
/// range delete keeps the sequence.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

namespace {

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const void *value, size_t len) {
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), strlen(key)};
  MDBX_val v = {const_cast<void *>(value), len};
  ASSERT_EQ(mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
}

/* the MAIN_DBI, i.e. the table of the named tables */
constexpr MDBX_dbi main_table = 1;

/* deletes [from..to] with two positioned cursors, as the issue's repro does.
 * The cursors are closed on every exit path: the refused transaction of pp1
 * ends without freeing the cursors its helper left open, which the ASan cell
 * reports as leaks (the cursor_ptr owner of the pre-refactor code closed
 * them exactly for that). The signature stays on the raw handle, since the
 * refused transaction must reach mdbx_txn_commit() raw for the exact
 * MDBX_RESULT_TRUE that txn_managed::commit() does not return. */
int delete_range(MDBX_txn *txn, MDBX_dbi dbi, MDBX_val *from, MDBX_cursor_op from_op, MDBX_val *to,
                 MDBX_cursor_op to_op, uint64_t *deleted) {
  MDBX_cursor *b = nullptr, *n = nullptr;
  MDBX_val v;
  int rc = mdbx_cursor_open(txn, dbi, &b);
  if (rc != MDBX_SUCCESS)
    return rc;
  rc = mdbx_cursor_open(txn, dbi, &n);
  if (rc != MDBX_SUCCESS) {
    mdbx_cursor_close(b);
    return rc;
  }
  rc = mdbx_cursor_get(b, from, &v, from_op);
  if (rc != MDBX_SUCCESS)
    goto done;
  rc = mdbx_cursor_get(n, to, &v, to_op);
  if (rc != MDBX_SUCCESS)
    goto done;
  rc = mdbx_cursor_delete_range(b, n, true, deleted);
done:
  mdbx_cursor_close(b);
  mdbx_cursor_close(n);
  return rc;
}

/* Item 1 of 3: a failed range delete must make the transaction
 * uncommittable, since a partial cut cannot be undone. */
TEST(range_delete_semantics_gh0311, pp1_failed_range_delete_makes_txn_uncommittable) {
  const std::string db = "issue0311f.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(
      db,
      mdbx::env_managed::create_parameters()
          .set_geometry(mdbx::geometry(-1, INT64_C(1) << 20, INT64_C(1) << 28, INT64_C(1) << 20, -1, 4096))
          .set_file_mode_bits(0644),
      mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  static char large[20000];
  memset(large, 'L', sizeof(large));
  const char smallbuf[] = "valuevaluevaluevaluevaluevaluevaluevaluevaluevalue";
  char key[32];
  mdbx::txn_managed txn = env.start_write();
  for (int i = 0; i < 2000; ++i) {
    snprintf(key, sizeof(key), "a%05d", i);
    must_put(txn.handle(), main_table, key, smallbuf, sizeof(smallbuf) - 1);
    snprintf(key, sizeof(key), "z%05d", i);
    must_put(txn.handle(), main_table, key, smallbuf, sizeof(smallbuf) - 1);
  }
  /* a large page makes the cutoff take the guarded path */
  must_put(txn.handle(), main_table, "k1-large", large, sizeof(large));
  /* a named table's record inside the coming range */
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "k2-table", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "x", "y", 1);
  ASSERT_NO_THROW(txn.commit());

  /* the range delete must fail on the named table's record. This transaction
   * is refused (and thereby ended) by mdbx_txn_commit() itself, whose exact
   * MDBX_RESULT_TRUE code the C++ txn_managed::commit() does not return, so
   * it stays a raw handle here. */
  MDBX_txn *refused = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &refused), MDBX_SUCCESS);
  MDBX_val from = {const_cast<void *>(static_cast<const void *>("a00010")), 6};
  MDBX_val to = {const_cast<void *>(static_cast<const void *>("z01990")), 6};
  uint64_t deleted = 0;
  EXPECT_EQ(delete_range(refused, main_table, &from, MDBX_SET_KEY, &to, MDBX_SET_KEY, &deleted), MDBX_INCOMPATIBLE);

  /* the commit must refuse the transaction with the partially cut tree */
  EXPECT_EQ(mdbx_txn_commit(refused), MDBX_RESULT_TRUE);

  /* the database must be intact: nothing was deleted */
  txn = env.start_read();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("a00010")), 6}, v;
  ASSERT_EQ(mdbx_get(txn.handle(), main_dbi, &k, &v), MDBX_SUCCESS);
  k.iov_base = const_cast<void *>(static_cast<const void *>("z01990"));
  ASSERT_EQ(mdbx_get(txn.handle(), main_dbi, &k, &v), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "k2-table", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
}

/* Item 2 of 3: a range delete that covers every item must keep the
 * table's sequence. */
TEST(range_delete_semantics_gh0311, pp2_range_delete_all_keeps_sequence) {
  const std::string db = "issue0311s.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_sequence(txn.handle(), dbi, nullptr, 100), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "a", "1", 1);
  must_put(txn.handle(), dbi, "b", "2", 1);
  must_put(txn.handle(), dbi, "c", "3", 1);
  ASSERT_NO_THROW(txn.commit());

  /* delete every item of the table by a range */
  txn = env.start_write();
  MDBX_val from, to;
  uint64_t deleted = 0;
  ASSERT_EQ(delete_range(txn.handle(), dbi, &from, MDBX_FIRST, &to, MDBX_LAST, &deleted), MDBX_SUCCESS);
  EXPECT_EQ(deleted, 3u);
  ASSERT_NO_THROW(txn.commit());

  /* the sequence must survive the purge */
  txn = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  uint64_t sequence = 0;
  ASSERT_EQ(mdbx_dbi_sequence(txn.handle(), dbi, &sequence, 0), MDBX_SUCCESS);
  EXPECT_EQ(sequence, 100u);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("a")), 1}, v;
  EXPECT_EQ(mdbx_get(txn.handle(), dbi, &k, &v), MDBX_NOTFOUND);
}

/* pp10: mdbx_drop() для MAIN_DBI отказывает, пока в MAIN есть именованные
 * таблицы: их записи — N_TREE-узлы, их удаление оставляет страницы таблиц
 * потерянными. Явный дроп каждой таблицы работает и не оставляет утечки. */
TEST(range_delete_semantics_gh0311, pp10_drop_main_with_named_tables_refused) {
  const std::string db = "issue0311m.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi u = 0, main_dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_CREATE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  char key[32], val[64];
  for (int i = 0; i < 500; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    snprintf(val, sizeof(val), "value-%08d", i);
    MDBX_val k = {key, strlen(key)}, v = {val, strlen(val)};
    ASSERT_EQ(mdbx_put(txn.handle(), u, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_put(txn.handle(), main_dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_drop(txn.handle(), main_dbi, false), MDBX_INCOMPATIBLE);
  EXPECT_EQ(mdbx_drop(txn.handle(), main_dbi, true), MDBX_INCOMPATIBLE);
  /* транзакция остаётся работоспособной после отказа */
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("k00000000")), 9}, v;
  ASSERT_EQ(mdbx_get(txn.handle(), u, &k, &v), MDBX_SUCCESS);

  /* явный путь: дроп каждой именованной таблицы, затем очистка MAIN */
  ASSERT_EQ(mdbx_drop(txn.handle(), u, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(txn.handle(), main_dbi, false), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_read();
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "u", MDBX_DB_ACCEDE, &u), MDBX_NOTFOUND);
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(main_dbi));
  MDBX_val rk, rv;
  EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &rk, &rv, MDBX_FIRST), MDBX_NOTFOUND) << "MAIN must be empty";
  cursor.close();
}

} /* namespace */
