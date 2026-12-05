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

#include "mdbx.h"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

namespace {

struct env_ptr {
  MDBX_env *env = nullptr;
  ~env_ptr() {
    if (env)
      mdbx_env_close(env);
  }
  MDBX_env **operator&() { return &env; }
  MDBX_env *get() const { return env; }
};

struct txn_ptr {
  MDBX_txn *txn = nullptr;
  ~txn_ptr() {
    if (txn)
      mdbx_txn_abort(txn);
  }
  MDBX_txn **operator&() { return &txn; }
  MDBX_txn *get() const { return txn; }
  MDBX_txn *release() {
    MDBX_txn *t = txn;
    txn = nullptr;
    return t;
  }
};

struct cursor_ptr {
  MDBX_cursor *cursor = nullptr;
  ~cursor_ptr() {
    if (cursor)
      mdbx_cursor_close(cursor);
  }
  MDBX_cursor **operator&() { return &cursor; }
  MDBX_cursor *get() const { return cursor; }
};

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const void *value, size_t len) {
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), strlen(key)};
  MDBX_val v = {const_cast<void *>(value), len};
  ASSERT_EQ(mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
}

/* the MAIN_DBI, i.e. the table of the named tables */
constexpr MDBX_dbi main_table = 1;

/* deletes [from..to] with two positioned cursors, as the issue's repro does */
int delete_range(MDBX_txn *txn, MDBX_dbi dbi, MDBX_val *from, MDBX_cursor_op from_op, MDBX_val *to,
                 MDBX_cursor_op to_op, uint64_t *deleted) {
  cursor_ptr b, n;
  MDBX_val v;
  int rc = mdbx_cursor_open(txn, dbi, &b);
  if (rc != MDBX_SUCCESS)
    return rc;
  rc = mdbx_cursor_open(txn, dbi, &n);
  if (rc != MDBX_SUCCESS)
    return rc;
  rc = mdbx_cursor_get(b.get(), from, &v, from_op);
  if (rc != MDBX_SUCCESS)
    return rc;
  rc = mdbx_cursor_get(n.get(), to, &v, to_op);
  if (rc != MDBX_SUCCESS)
    return rc;
  rc = mdbx_cursor_delete_range(b.get(), n.get(), true, deleted);
  return rc;
}

/* Item 1 of 3: a failed range delete must make the transaction
 * uncommittable, since a partial cut cannot be undone. */
TEST(range_delete_semantics_gh0311, pp1_failed_range_delete_makes_txn_uncommittable) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0311f.mdbx";
  const env_files_guard guard({db.c_str()});
  env_ptr env;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_maxdbs(env.get(), 4), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_geometry(env.get(), -1, INT64_C(1) << 20, INT64_C(1) << 28, INT64_C(1) << 20, -1, 4096),
            MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.get(), db.c_str(), MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  static char large[20000];
  memset(large, 'L', sizeof(large));
  const char smallbuf[] = "valuevaluevaluevaluevaluevaluevaluevaluevaluevalue";
  char key[32];
  txn_ptr txn;
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  for (int i = 0; i < 2000; ++i) {
    snprintf(key, sizeof(key), "a%05d", i);
    must_put(txn.get(), main_table, key, smallbuf, sizeof(smallbuf) - 1);
    snprintf(key, sizeof(key), "z%05d", i);
    must_put(txn.get(), main_table, key, smallbuf, sizeof(smallbuf) - 1);
  }
  /* a large page makes the cutoff take the guarded path */
  must_put(txn.get(), main_table, "k1-large", large, sizeof(large));
  /* a named table's record inside the coming range */
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "k2-table", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  must_put(txn.get(), dbi, "x", "y", 1);
  ASSERT_EQ(mdbx_txn_commit(txn.release()), MDBX_SUCCESS);

  /* the range delete must fail on the named table's record */
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  MDBX_val from = {const_cast<void *>(static_cast<const void *>("a00010")), 6};
  MDBX_val to = {const_cast<void *>(static_cast<const void *>("z01990")), 6};
  uint64_t deleted = 0;
  EXPECT_EQ(delete_range(txn.get(), main_table, &from, MDBX_SET_KEY, &to, MDBX_SET_KEY, &deleted), MDBX_INCOMPATIBLE);

  /* the commit must refuse the transaction with the partially cut tree */
  EXPECT_EQ(mdbx_txn_commit(txn.release()), MDBX_RESULT_TRUE);

  /* the database must be intact: nothing was deleted */
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.get(), nullptr, MDBX_DB_DEFAULTS, &main_dbi), MDBX_SUCCESS);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("a00010")), 6}, v;
  ASSERT_EQ(mdbx_get(txn.get(), main_dbi, &k, &v), MDBX_SUCCESS);
  k.iov_base = const_cast<void *>(static_cast<const void *>("z01990"));
  ASSERT_EQ(mdbx_get(txn.get(), main_dbi, &k, &v), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "k2-table", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  mdbx_txn_abort(txn.release());
}

/* Item 2 of 3: a range delete that covers every item must keep the
 * table's sequence. */
TEST(range_delete_semantics_gh0311, pp2_range_delete_all_keeps_sequence) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0311s.mdbx";
  const env_files_guard guard({db.c_str()});
  env_ptr env;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_maxdbs(env.get(), 4), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.get(), db.c_str(), MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  txn_ptr txn;
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "t", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_sequence(txn.get(), dbi, nullptr, 100), MDBX_SUCCESS);
  must_put(txn.get(), dbi, "a", "1", 1);
  must_put(txn.get(), dbi, "b", "2", 1);
  must_put(txn.get(), dbi, "c", "3", 1);
  ASSERT_EQ(mdbx_txn_commit(txn.release()), MDBX_SUCCESS);

  /* delete every item of the table by a range */
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  MDBX_val from, to;
  uint64_t deleted = 0;
  ASSERT_EQ(delete_range(txn.get(), dbi, &from, MDBX_FIRST, &to, MDBX_LAST, &deleted), MDBX_SUCCESS);
  EXPECT_EQ(deleted, 3u);
  ASSERT_EQ(mdbx_txn_commit(txn.release()), MDBX_SUCCESS);

  /* the sequence must survive the purge */
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "t", MDBX_DB_ACCEDE, &dbi), MDBX_SUCCESS);
  uint64_t sequence = 0;
  ASSERT_EQ(mdbx_dbi_sequence(txn.get(), dbi, &sequence, 0), MDBX_SUCCESS);
  EXPECT_EQ(sequence, 100u);
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("a")), 1}, v;
  EXPECT_EQ(mdbx_get(txn.get(), dbi, &k, &v), MDBX_NOTFOUND);
  mdbx_txn_abort(txn.release());
}

/* pp10: mdbx_drop() для MAIN_DBI отказывает, пока в MAIN есть именованные
 * таблицы: их записи — N_TREE-узлы, их удаление оставляет страницы таблиц
 * потерянными. Явный дроп каждой таблицы работает и не оставляет утечки. */
TEST(range_delete_semantics_gh0311, pp10_drop_main_with_named_tables_refused) {
  const std::string db = "issue0311m.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  env_ptr env;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_maxdbs(env.get(), 4), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.get(), db.c_str(), MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  txn_ptr txn;
  MDBX_dbi u = 0, main_dbi = 0;
  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "u", MDBX_CREATE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  char key[32], val[64];
  for (int i = 0; i < 500; ++i) {
    snprintf(key, sizeof(key), "k%08d", i);
    snprintf(val, sizeof(val), "value-%08d", i);
    MDBX_val k = {key, strlen(key)}, v = {val, strlen(val)};
    ASSERT_EQ(mdbx_put(txn.get(), u, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_put(txn.get(), main_dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_EQ(mdbx_txn_commit(txn.release()), MDBX_SUCCESS);

  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "u", MDBX_DB_ACCEDE, &u), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_drop(txn.get(), main_dbi, false), MDBX_INCOMPATIBLE);
  EXPECT_EQ(mdbx_drop(txn.get(), main_dbi, true), MDBX_INCOMPATIBLE);
  /* транзакция остаётся работоспособной после отказа */
  MDBX_val k = {const_cast<void *>(static_cast<const void *>("k00000000")), 9}, v;
  ASSERT_EQ(mdbx_get(txn.get(), u, &k, &v), MDBX_SUCCESS);

  /* явный путь: дроп каждой именованной таблицы, затем очистка MAIN */
  ASSERT_EQ(mdbx_drop(txn.get(), u, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_drop(txn.get(), main_dbi, false), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_txn_commit(txn.release()), MDBX_SUCCESS);

  ASSERT_EQ(mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), "u", MDBX_DB_ACCEDE, &u), MDBX_NOTFOUND);
  ASSERT_EQ(mdbx_dbi_open(txn.get(), nullptr, MDBX_DB_ACCEDE, &main_dbi), MDBX_SUCCESS);
  MDBX_cursor *cursor = nullptr;
  ASSERT_EQ(mdbx_cursor_open(txn.get(), main_dbi, &cursor), MDBX_SUCCESS);
  MDBX_val rk, rv;
  EXPECT_EQ(mdbx_cursor_get(cursor, &rk, &rv, MDBX_FIRST), MDBX_NOTFOUND) << "MAIN must be empty";
  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn.release());
}

} /* namespace */
