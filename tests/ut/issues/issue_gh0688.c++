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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/scoped-env.h++"
#include "../../support/timeout-skip.h++"

#include <initializer_list>
#include <string>
#include <vector>

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/688:
 * mdbx_cursor_put() and mdbx_put() with MDBX_ALLDUPS (without MDBX_CURRENT) on an MDBX_DUPSORT
 * table must replace ALL values of the key with the new one ("For upsertion: replace all
 * multi-values for given key with a new one"). They did so when the key held several values,
 * but when the key held exactly ONE value (a plain node instead of a sub-page or a sub-tree)
 * the old value was kept and the new one added next to it, with no error: the ALLDUPS handling
 * in cursor_put() ran only under inner_pointed(), i.e. only when the inner cursor had a position.
 *
 * The key's node is deleted and the key is sought again before the insert. cursor_del()
 * leaves the cursor on the next record or past the end of the page, which is no insertion
 * slot, so the cases place the key at every edge a page has for that deletion: the first, the
 * middle and the last key of a leaf, the only key of a table, and every key of a table of
 * several leaves. The same deletion precedes the insert when the key holds several values, and
 * there an insert at the cursor's position put a key that was the last of its leaf before its
 * predecessor - so the edges are met with two values under the key as well. */

namespace {

constexpr size_t kShapeCount = 3;

/* The three call shapes the issue lists for a put with MDBX_ALLDUPS. */
enum class put_shape_t { fresh_cursor, positioned_cursor, txn_put };
constexpr put_shape_t kPutShapes[kShapeCount] = {put_shape_t::fresh_cursor, put_shape_t::positioned_cursor,
                                                 put_shape_t::txn_put};

/* Every scenario runs on a database of its own and so starts from the state it seeds: one per call shape, and a
 * second set for the TESTs that meet two targets. A TEST uses each database once. */
constexpr const char *const kDbPaths[kShapeCount] = {
    "alldups_single_value_gh0688_a.mdbx", "alldups_single_value_gh0688_b.mdbx", "alldups_single_value_gh0688_c.mdbx"};
constexpr const char *const kDbPathsNext[kShapeCount] = {
    "alldups_single_value_gh0688_d.mdbx", "alldups_single_value_gh0688_e.mdbx", "alldups_single_value_gh0688_f.mdbx"};

/* The guard of every TEST(): a scenario takes its path as an argument, so a TEST guards all the paths. */
struct all_paths_guard : env_files_guard {
  all_paths_guard()
      : env_files_guard({kDbPaths[0], kDbPaths[1], kDbPaths[2], kDbPathsNext[0], kDbPathsNext[1], kDbPathsNext[2]}) {}
};

struct text_row {
  std::string key;
  std::string value;
  text_row(const char *k, const char *v) : key(k), value(v) {}
  text_row(const std::string &k, const std::string &v) : key(k), value(v) {}
};

/* An MDBX_val referring to the string: the string must outlive every call the value is passed to
 * (tests/AGENTS.md §11, "Needle and fixture buffers are caller-owned storage"). */
MDBX_val as_val(const std::string &s) { return MDBX_val{const_cast<char *>(s.data()), s.size()}; }

std::string text_of(const MDBX_val &v) { return std::string(static_cast<const char *>(v.iov_base), v.iov_len); }

int seed_row(MDBX_txn *txn, MDBX_dbi dbi, const std::string &key, const std::string &value) {
  MDBX_val k = as_val(key), data = as_val(value);
  return mdbx_put(txn, dbi, &k, &data, MDBX_UPSERT);
}

const char *shape_name(put_shape_t shape) {
  return shape == put_shape_t::fresh_cursor        ? "a fresh cursor"
         : shape == put_shape_t::positioned_cursor ? "a cursor positioned by MDBX_SET"
                                                   : "mdbx_put()";
}

/* put(key, data, flags) by the given shape; `data` goes as is, so MDBX_MULTIPLE sees its array. */
int put_by_shape(put_shape_t shape, MDBX_txn *txn, MDBX_dbi dbi, const std::string &key, MDBX_val *data,
                 MDBX_put_flags_t flags) {
  MDBX_val k = as_val(key);
  if (shape == put_shape_t::txn_put)
    return mdbx_put(txn, dbi, &k, data, flags);
  const mdbx_tst::scoped_cursor cursor(txn, dbi);
  if (!cursor.is_open())
    return cursor.open_rc();
  if (shape == put_shape_t::positioned_cursor) {
    MDBX_val found;
    const int rc = mdbx_cursor_get(cursor, &k, &found, MDBX_SET);
    if (rc != MDBX_SUCCESS)
      return rc;
    k = as_val(key); /* the seek may have written into k */
  }
  return mdbx_cursor_put(cursor, &k, data, flags);
}

/* Asserts the key holds exactly the expected values, in order: the number mdbx_cursor_count() reports, then
 * a MDBX_NEXT_DUP walk up to its end. */
void expect_key_values(MDBX_txn *txn, MDBX_dbi dbi, const std::string &key, const std::vector<std::string> &expected) {
  const mdbx_tst::scoped_cursor cursor(txn, dbi);
  ASSERT_EQ(MDBX_SUCCESS, cursor.open_rc()) << mdbx_strerror(cursor.open_rc());
  MDBX_val k = as_val(key), data;
  int rc = mdbx_cursor_get(cursor, &k, &data, MDBX_SET);
  ASSERT_EQ(MDBX_SUCCESS, rc) << "the key must be found: " << mdbx_strerror(rc);
  EXPECT_EQ(key, text_of(k)) << "MDBX_SET must land on the requested key";
  size_t count = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor, &count));
  EXPECT_EQ(expected.size(), count) << "the number of the values of the key";
  size_t i = 0;
  for (; rc == MDBX_SUCCESS && i < expected.size(); ++i, rc = mdbx_cursor_get(cursor, &k, &data, MDBX_NEXT_DUP)) {
    EXPECT_EQ(expected[i], text_of(data)) << "value #" << i;
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "no values beyond the expected ones";
  EXPECT_EQ(expected.size(), i) << "the number of the values met";
}

/* The table as text, the first rows only: what a failing walk met. */
std::string table_text(MDBX_txn *txn, MDBX_dbi dbi) {
  const mdbx_tst::scoped_cursor cursor(txn, dbi);
  if (!cursor.is_open())
    return std::string("a cursor was not opened: ") + mdbx_strerror(cursor.open_rc());
  std::string text;
  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  for (size_t n = 0; rc == MDBX_SUCCESS && n < 12; ++n, rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT)) {
    if (n)
      text += ", ";
    text += text_of(key) + "=" + text_of(data);
  }
  return text + (rc == MDBX_SUCCESS ? ", ..." : rc == MDBX_NOTFOUND ? "" : std::string(" (") + mdbx_strerror(rc) + ")");
}

/* Asserts the table holds exactly the given rows, in order (a full MDBX_FIRST/MDBX_NEXT walk), and that
 * mdbx_dbi_stat() reports their number. The walk stops at the first row that differs. */
void expect_whole_table(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<text_row> &rows) {
  const mdbx_tst::scoped_cursor cursor(txn, dbi);
  ASSERT_EQ(MDBX_SUCCESS, cursor.open_rc()) << mdbx_strerror(cursor.open_rc());
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  for (; rc == MDBX_SUCCESS && i < rows.size(); ++i, rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT)) {
    SCOPED_TRACE("row #" + std::to_string(i));
    ASSERT_EQ(rows[i].key, text_of(key)) << "the key of the row; the table holds " << table_text(txn, dbi);
    ASSERT_EQ(rows[i].value, text_of(data)) << "the value of the row";
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "the walk must end right after the expected rows: " << mdbx_strerror(rc);
  EXPECT_EQ(rows.size(), i) << "the number of the rows met";
  MDBX_stat st;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn, dbi, &st, sizeof(st)));
  EXPECT_EQ(rows.size(), (size_t)st.ms_entries) << "the item count mdbx_dbi_stat() reports";
}

/* Asserts every row is reached by MDBX_SET: a stale key of a branch page passes the walk above. */
void expect_every_key_found(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<text_row> &rows) {
  const mdbx_tst::scoped_cursor cursor(txn, dbi);
  ASSERT_EQ(MDBX_SUCCESS, cursor.open_rc()) << mdbx_strerror(cursor.open_rc());
  MDBX_val key, data;
  for (size_t i = 0; i < rows.size(); ++i) {
    key = as_val(rows[i].key);
    const int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_SET);
    ASSERT_EQ(MDBX_SUCCESS, rc) << "the key " << rows[i].key << " must be found: " << mdbx_strerror(rc);
    ASSERT_EQ(rows[i].value, text_of(data)) << "the value under the key " << rows[i].key;
  }
}

/* k1 and k3 hold the filler value and stay, k2 holds the given values. */
std::vector<text_row> seeded_rows(const char *filler, std::initializer_list<const char *> k2_values) {
  std::vector<text_row> rows;
  rows.push_back(text_row("k1", filler));
  for (const char *v : k2_values)
    rows.push_back(text_row("k2", v));
  rows.push_back(text_row("k3", filler));
  return rows;
}

/* k1={x}, k3={x} stay, k2 holds the given values. */
std::vector<text_row> three_keys(std::initializer_list<const char *> k2_values) { return seeded_rows("x", k2_values); }

/* k1, k2 and k3 in order: the target key holds the two given values, the other keys the filler. */
std::vector<text_row> two_values_under(const char *filler, const std::string &target, const char *first,
                                       const char *second) {
  std::vector<text_row> rows;
  for (const char *key : {"k1", "k2", "k3"}) {
    if (key == target) {
      rows.push_back(text_row(key, first));
      rows.push_back(text_row(key, second));
    } else
      rows.push_back(text_row(key, filler));
  }
  return rows;
}

/* The size of a value of an MDBX_DUPFIXED table: the library takes no value shorter than sizeof(indx_t). */
constexpr size_t kFixedValueSize = 2;

/* The same layout with the values of that size. */
std::vector<text_row> three_keys_fixed(std::initializer_list<const char *> k2_values) {
  return seeded_rows("xx", k2_values);
}

/* One scenario of a put with MDBX_ALLDUPS. */
struct scenario_t {
  put_shape_t shape;
  std::vector<text_row> seed; /* the rows to seed: one or several values per key */
  std::string target;         /* the key the put aims at */
  std::string value;          /* the value put under the key */
  MDBX_put_flags_t flags;     /* MDBX_ALLDUPS, with or without more flags */
  int expect_rc;              /* the answer of the put */
};

/* The table after a put that answered MDBX_SUCCESS: the target key holds the put value alone, the other rows
 * stay as seeded. */
std::vector<text_row> rows_after_put(const std::vector<text_row> &seed, const std::string &target,
                                     const std::string &value) {
  std::vector<text_row> rows;
  for (const text_row &row : seed) {
    if (row.key != target)
      rows.push_back(row);
    else if (rows.empty() || rows.back().key != target)
      rows.push_back(text_row(row.key, value));
  }
  return rows;
}

/* Runs one scenario on its own database: seeds and commits, puts by the shape of the scenario in a write
 * transaction, asserts the answer, the whole table in order and the target key, commits, then asserts the same
 * from a read transaction. */
void run_scenario(const char *path, MDBX_db_flags_t dbi_flags, const scenario_t &s) {
  mdbx_tst::scoped_env env;
  env.create_and_open(path, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi = 0;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.get(), nullptr, MDBX_db_flags_t(dbi_flags | MDBX_CREATE), &dbi));
    for (const text_row &row : s.seed)
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, row.key, row.value));
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  std::vector<text_row> rows = s.seed;
  std::vector<std::string> target_values;
  for (const text_row &row : s.seed)
    if (row.key == s.target)
      target_values.push_back(row.value);
  if (s.expect_rc == MDBX_SUCCESS) {
    rows = rows_after_put(s.seed, s.target, s.value);
    target_values.assign(1, s.value);
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    MDBX_val data = as_val(s.value);
    EXPECT_EQ(s.expect_rc, put_by_shape(s.shape, txn.get(), dbi, s.target, &data, s.flags))
        << "the put by " << shape_name(s.shape);
    expect_whole_table(txn.get(), dbi, rows);
    expect_key_values(txn.get(), dbi, s.target, target_values);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get(), MDBX_TXN_RDONLY);
    expect_whole_table(txn.get(), dbi, rows);
    expect_key_values(txn.get(), dbi, s.target, target_values);
  }
}

/* Runs the scenario by each of the three call shapes, each on its own database of the given set. */
void run_by_all_shapes(MDBX_db_flags_t dbi_flags, const scenario_t &proto,
                       const char *const paths[kShapeCount] = kDbPaths) {
  for (size_t i = 0; i < kShapeCount; ++i) {
    SCOPED_TRACE(std::string("the shape is ") + shape_name(kPutShapes[i]));
    scenario_t s = proto;
    s.shape = kPutShapes[i];
    run_scenario(paths[i], dbi_flags, s);
  }
}

/* More rows than the largest page holds as nodes of this size, so the table has several leaves whatever
 * page size the library chooses on the platform. The keys are the zero-padded numbers, in ascending order. */
constexpr size_t kManyKeys = 10000;
std::string many_key(size_t i) { return std::to_string(10000000u + i); }

/* Replaces every key of a table of several leaves by the given shape, all in one write transaction: the
 * first and the last key of every leaf, the last key of the rightmost leaf included. Every key holds the given
 * values; the key count keeps the row count of kManyKeys, which is more than the largest page holds whatever the
 * page size. */
void run_many_keys(const char *path, put_shape_t shape, std::initializer_list<const char *> values) {
  mdbx_tst::scoped_env env;
  env.create_and_open(path, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi = 0;
  std::vector<text_row> seeded, replaced;
  const size_t keys = kManyKeys / values.size();
  seeded.reserve(kManyKeys);
  replaced.reserve(keys);
  for (size_t i = 0; i < keys; ++i) {
    for (const char *value : values)
      seeded.push_back(text_row(many_key(i), value));
    replaced.push_back(text_row(many_key(i), "z"));
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.get(), nullptr, MDBX_db_flags_t(MDBX_DUPSORT | MDBX_CREATE), &dbi));
    for (const text_row &row : seeded)
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, row.key, row.value));
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    MDBX_val data = as_val(replaced.front().value);
    for (const text_row &row : seeded) {
      const int rc = put_by_shape(shape, txn.get(), dbi, row.key, &data, MDBX_ALLDUPS);
      ASSERT_EQ(MDBX_SUCCESS, rc) << "the put under the key " << row.key << ": " << mdbx_strerror(rc);
    }
    expect_whole_table(txn.get(), dbi, replaced);
    expect_every_key_found(txn.get(), dbi, replaced);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get(), MDBX_TXN_RDONLY);
    expect_whole_table(txn.get(), dbi, replaced);
    expect_every_key_found(txn.get(), dbi, replaced);
  }
}

} /* namespace */

/* Case 1 of the issue: a fresh cursor; the key between two neighbours. */
TEST(alldups_single_value_gh0688, middle_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the first of the leaf: the deletion leaves the cursor at the next record, which shifts into
 * its slot. */
TEST(alldups_single_value_gh0688, first_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k1", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the last of the only leaf: the deletion leaves the cursor past the end, which cursor_del()
 * turns into the previous record and the end-of-table state. */
TEST(alldups_single_value_gh0688, last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k3", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the only one of the table: its deletion empties the table, and the put starts a new root. */
TEST(alldups_single_value_gh0688, only_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT, {put_shape_t::fresh_cursor, std::vector<text_row>{text_row("k2", "a")}, "k2", "z",
                                   MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* Case 4 of the issue, the control: when the key holds several values, all three call shapes replace them
 * all - this stays green through the fix. */
TEST(alldups_single_value_gh0688, multi_values_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT,
                    {put_shape_t::fresh_cursor, three_keys({"a", "b", "c"}), "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key holds several values and is the first of the leaf, then the last one: the deletion of the key's node
 * moves the cursor - onto the next record, or past the end of the page - and the insert must not follow it. */
constexpr const char *const kEdgeKeys[2] = {"k1", "k3"};

void run_multi_values_first_and_last(MDBX_db_flags_t dbi_flags, const char *filler, const char *first,
                                     const char *second, const char *value) {
  for (size_t t = 0; t < 2; ++t) {
    SCOPED_TRACE(std::string("the target is ") + kEdgeKeys[t]);
    run_by_all_shapes(dbi_flags,
                      {put_shape_t::fresh_cursor, two_values_under(filler, kEdgeKeys[t], first, second), kEdgeKeys[t],
                       value, MDBX_ALLDUPS, MDBX_SUCCESS},
                      t ? kDbPathsNext : kDbPaths);
  }
}

TEST(alldups_single_value_gh0688, multi_values_first_and_last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_multi_values_first_and_last(MDBX_DUPSORT, "x", "a", "b", "z");
}

/* The same on MDBX_DUPSORT | MDBX_DUPFIXED. */
TEST(alldups_single_value_gh0688, dupfixed_multi_values_first_and_last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_multi_values_first_and_last(MDBX_db_flags_t(MDBX_DUPSORT | MDBX_DUPFIXED), "xx", "aa", "bb", "zz");
}

/* Case 5 of the issue: the put value equals the single value of the key: nothing to update, one value stays. */
TEST(alldups_single_value_gh0688, same_value_leaves_single_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "a", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* MDBX_APPEND on the last key of the table: the key is deleted and appended anew, in that order. */
TEST(alldups_single_value_gh0688, append_with_all_dups_replaces_last_key) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT, {put_shape_t::fresh_cursor, three_keys({"x"}), "k3", "z",
                                   MDBX_put_flags_t(MDBX_ALLDUPS | MDBX_APPEND), MDBX_SUCCESS});
}

/* MDBX_APPENDDUP with a value below the old one: the key is a new one when the value is added. */
TEST(alldups_single_value_gh0688, appenddup_with_all_dups_replaces_single_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT, {put_shape_t::fresh_cursor, three_keys({"z"}), "k2", "a",
                                   MDBX_put_flags_t(MDBX_ALLDUPS | MDBX_APPENDDUP), MDBX_SUCCESS});
}

/* MDBX_NODUPDATA with the put value equal to the single value of the key: the pair already is in the
 * table, nothing is written - the answer the API gave before the fix. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_same_value_answers_keyexist) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT, {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "a",
                                   MDBX_put_flags_t(MDBX_ALLDUPS | MDBX_NODUPDATA), MDBX_KEYEXIST});
}

/* MDBX_NODUPDATA with another value: the pair is not in the table, the single value is replaced. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_other_value_replaces) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_DUPSORT, {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "z",
                                   MDBX_put_flags_t(MDBX_ALLDUPS | MDBX_NODUPDATA), MDBX_SUCCESS});
}

/* A table of several leaves, every key with a single value, every key replaced: the first and the last key of
 * every leaf are met whatever the page size is. */
TEST(alldups_single_value_gh0688, every_key_of_a_multileaf_table_replaced) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  for (size_t i = 0; i < kShapeCount; ++i) {
    SCOPED_TRACE(std::string("the shape is ") + shape_name(kPutShapes[i]));
    run_many_keys(kDbPaths[i], kPutShapes[i], {"a"});
  }
}

/* The same table with two values under every key: the last key of every leaf that has a right neighbour is
 * deleted and sought again, and must be found where it belongs. */
TEST(alldups_single_value_gh0688, every_key_with_multiple_values_replaced) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  for (size_t i = 0; i < kShapeCount; ++i) {
    SCOPED_TRACE(std::string("the shape is ") + shape_name(kPutShapes[i]));
    run_many_keys(kDbPaths[i], kPutShapes[i], {"a", "b"});
  }
}

/* Case 7 of the issue on MDBX_DUPSORT | MDBX_DUPFIXED: the outer page is an ordinary leaf, all three call
 * shapes replace the single value. */
TEST(alldups_single_value_gh0688, dupfixed_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(MDBX_db_flags_t(MDBX_DUPSORT | MDBX_DUPFIXED),
                    {put_shape_t::fresh_cursor, three_keys_fixed({"aa"}), "k2", "zz", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* MDBX_ALLDUPS | MDBX_MULTIPLE: the batch replaces the single value of the key, and a second batch replaces
 * the first; the other keys stay. */
TEST(alldups_single_value_gh0688, dupfixed_multiple_replaces_values) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  mdbx_tst::scoped_env env;
  env.create_and_open(kDbPaths[0], MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi = 0;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    ASSERT_EQ(MDBX_SUCCESS,
              mdbx_dbi_open(txn.get(), nullptr, MDBX_db_flags_t(MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_CREATE), &dbi));
    for (const text_row &row : three_keys_fixed({"aa"}))
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, row.key, row.value));
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  const std::string k2("k2");
  const std::string elements[] = {"bbcc", "dd"};
  const size_t element_count[] = {2, 1};
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    for (size_t i = 0; i < 2; ++i) {
      /* The batch of MDBX_MULTIPLE: the elements, then their number in the second MDBX_val. */
      MDBX_val batch[2] = {{const_cast<char *>(elements[i].data()), kFixedValueSize}, {nullptr, element_count[i]}};
      MDBX_val key = as_val(k2);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.get(), dbi, &key, batch, MDBX_put_flags_t(MDBX_ALLDUPS | MDBX_MULTIPLE)));
      EXPECT_EQ(element_count[i], batch[1].iov_len) << "the number of the elements written";
      expect_whole_table(txn.get(), dbi, i == 0 ? three_keys_fixed({"bb", "cc"}) : three_keys_fixed({"dd"}));
    }
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get(), MDBX_TXN_RDONLY);
    expect_whole_table(txn.get(), dbi, three_keys_fixed({"dd"}));
  }
}
