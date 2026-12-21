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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/688:
 * a put with MDBX_ALLDUPS (without MDBX_CURRENT) on an MDBX_DUPSORT table must replace ALL values of the key
 * with the new one ("For upsertion: replace all values, single or multi, for given key with a new one"). It did so when
 * the key held several values, but when the key held exactly ONE value (a plain node instead of a sub-page or
 * a sub-tree) the old value was kept and the new one added next to it, with no error: the ALLDUPS handling in
 * cursor_put() ran only under inner_pointed(), i.e. only when the inner cursor had a position.
 *
 * The key's node is deleted and the key is sought again before the insert: an insert right after that deletion
 * put a key that was the last of the table before its predecessor, and a key that was the last of its leaf with
 * a leaf to its right into that leaf, where a seek no longer found it, so the cases place the key at every edge
 * a page has for that deletion: the first, the middle and the last key of a leaf, the only key of a table, and
 * every key of a table of several leaves. The same deletion precedes the insert when the key holds several
 * values, whether they share a node or fill a sub-tree, so the edges are met with two values under the key as well.
 * A key holds one value in three shapes: in a plain node, where a put of that same value writes nothing; in a
 * sub-page, and in a sub-tree, left by deletes, where the put goes by the deletion; all are met. The same-value
 * shortcut, and a refusal given before a page is touched, leave the transaction without a dirty page - checked.
 *
 * The resources are owned through the C++ API of the library: an environment, a transaction and a cursor are
 * the managed classes, and the puts go by the methods that answer the error code. */

namespace {

constexpr size_t kShapeCount = 3;

/* The three call shapes the issue lists for a put with MDBX_ALLDUPS. */
enum class put_shape_t { fresh_cursor, positioned_cursor, txn_put };
constexpr put_shape_t kPutShapes[kShapeCount] = {put_shape_t::fresh_cursor, put_shape_t::positioned_cursor,
                                                 put_shape_t::txn_put};

/* Every scenario runs on a database of its own and so starts from the state it seeds: one per call shape, three sets
 * of them. A TEST uses each database once; a TEST that meets three targets takes one set per target. */
constexpr const char *const kDbPaths[kShapeCount][kShapeCount] = {
    {"alldups_single_value_gh0688_a.mdbx", "alldups_single_value_gh0688_b.mdbx", "alldups_single_value_gh0688_c.mdbx"},
    {"alldups_single_value_gh0688_d.mdbx", "alldups_single_value_gh0688_e.mdbx", "alldups_single_value_gh0688_f.mdbx"},
    {"alldups_single_value_gh0688_g.mdbx", "alldups_single_value_gh0688_h.mdbx", "alldups_single_value_gh0688_i.mdbx"}};

/* The guard of every TEST(): a scenario takes its path as an argument, so a TEST guards all the paths. */
struct all_paths_guard : env_files_guard {
  all_paths_guard()
      : env_files_guard({kDbPaths[0][0], kDbPaths[0][1], kDbPaths[0][2], kDbPaths[1][0], kDbPaths[1][1], kDbPaths[1][2],
                         kDbPaths[2][0], kDbPaths[2][1], kDbPaths[2][2]}) {}
};

struct text_row {
  std::string key;
  std::string value;
  text_row(const std::string &k, const std::string &v) : key(k), value(v) {}
};

/* A slice referring to the string: the string must outlive every call the slice is passed to
 * (tests/AGENTS.md, `@anchor:tests-agents-md-word-width`, "Needle and fixture buffers are caller-owned storage"). */
mdbx::slice as_slice(const std::string &s) { return mdbx::slice(s); }

std::string text_of(const mdbx::slice &v) { return std::string(v.char_ptr(), v.length()); }

/* An ordinary upsert of the row. */
MDBX_error_t seed_row(mdbx::txn &txn, mdbx::map_handle map, const text_row &row) {
  mdbx::slice value = as_slice(row.value);
  return txn.put(map, as_slice(row.key), &value, MDBX_UPSERT);
}

const char *shape_name(put_shape_t shape) {
  return shape == put_shape_t::fresh_cursor        ? "a fresh cursor"
         : shape == put_shape_t::positioned_cursor ? "a cursor positioned by MDBX_SET"
                                                   : "mdbx_put()";
}

/* put(key, data, flags) by the given shape; `data` goes as is, so MDBX_MULTIPLE sees its array. */
MDBX_error_t put_by_shape(put_shape_t shape, mdbx::txn &txn, mdbx::map_handle map, const std::string &key,
                          mdbx::slice *data, MDBX_put_flags_t flags) {
  if (shape == put_shape_t::txn_put)
    return txn.put(map, as_slice(key), data, flags);
  auto cursor = txn.open_cursor(map);
  if (shape == put_shape_t::positioned_cursor) {
    mdbx::slice sought = as_slice(key), found;
    EXPECT_TRUE(cursor.move(mdbx::cursor::seek_key, sought, found, false))
        << "the seek that positions the cursor, by the shape " << shape_name(shape);
  }
  return cursor.put(as_slice(key), data, flags);
}

/* Asserts the cursor is on the given key: the key at the position a seek left it on is read back and compared.
 * MDBX_SET answers true for the key and does not write the key back, so a comparison of the slice given to it is
 * a comparison with itself; the read-back is what makes a walk that starts from a seek independent of the answer. */
void expect_landed_on(const mdbx::cursor &cursor, const std::string &key) {
  const mdbx::cursor::move_result at = cursor.current(false);
  ASSERT_TRUE(at.done) << "the record the seek left the cursor on, the key " << key;
  EXPECT_EQ(key, text_of(at.key)) << "the key the seek landed on";
}

/* Asserts the key holds exactly the expected values, in order: the number the cursor reports, then a
 * MDBX_NEXT_DUP walk up to its end. */
void expect_key_values(mdbx::txn &txn, mdbx::map_handle map, const std::string &key,
                       const std::vector<std::string> &expected) {
  auto cursor = txn.open_cursor(map);
  mdbx::slice k = as_slice(key), data;
  bool found = cursor.move(mdbx::cursor::seek_key, k, data, false);
  ASSERT_TRUE(found) << "the key " << key << " must be found";
  expect_landed_on(cursor, key);
  EXPECT_EQ(expected.size(), cursor.count_multivalue()) << "the number of the values of the key";
  size_t i = 0;
  for (; found && i < expected.size();
       ++i, found = cursor.move(mdbx::cursor::multi_currentkey_nextvalue, k, data, false)) {
    EXPECT_EQ(expected[i], text_of(data)) << "value #" << i;
  }
  EXPECT_FALSE(found) << "no values beyond the expected ones";
  EXPECT_EQ(expected.size(), i) << "the number of the values met";
}

/* The table as text, the first rows only: what a failing walk met. */
std::string table_text(mdbx::txn &txn, mdbx::map_handle map) {
  auto cursor = txn.open_cursor(map);
  std::string text;
  mdbx::slice key, data;
  bool found = cursor.move(mdbx::cursor::first, key, data, false);
  for (size_t n = 0; found && n < 12; ++n, found = cursor.move(mdbx::cursor::next, key, data, false)) {
    if (n)
      text += ", ";
    text += text_of(key) + "=" + text_of(data);
  }
  return text + (found ? ", ..." : "");
}

/* Asserts the table holds exactly the given rows, in order (a full walk from the first row), and that the
 * table statistics report their number. The walk stops at the first row that differs. */
void expect_whole_table(mdbx::txn &txn, mdbx::map_handle map, const std::vector<text_row> &rows) {
  auto cursor = txn.open_cursor(map);
  mdbx::slice key, data;
  size_t i = 0;
  bool found = cursor.move(mdbx::cursor::first, key, data, false);
  for (; found && i < rows.size(); ++i, found = cursor.move(mdbx::cursor::next, key, data, false)) {
    SCOPED_TRACE("row " + std::to_string(i));
    ASSERT_EQ(rows[i].key, text_of(key)) << "the key of the row; the table holds " << table_text(txn, map);
    ASSERT_EQ(rows[i].value, text_of(data)) << "the value of the row";
  }
  EXPECT_FALSE(found) << "the walk must end right after the expected rows";
  EXPECT_EQ(rows.size(), i) << "the number of the rows met";
  EXPECT_EQ(rows.size(), size_t(txn.get_map_stat(map).ms_entries)) << "the item count the table statistics report";
}

/* Asserts every row is reached by a seek, and that the seek lands on it: a stale key of a branch page passes the
 * walk above, and there every value is the same, so the value alone would not tell the rows apart. Under Valgrind
 * every fourth row is seeked, the last one always: the seeks stay spread over the table's leaves. The full
 * every-key matrix remains for the non-Valgrind scopes (tests/AGENTS.md, "Coverage honesty"); the walk of
 * expect_whole_table above stays complete in both modes. */
void expect_every_key_found(mdbx::txn &txn, mdbx::map_handle map, const std::vector<text_row> &rows) {
  const size_t stride = mdbx_tst_running_on_valgrind() ? 4 : 1;
  auto cursor = txn.open_cursor(map);
  for (size_t i = 0; i < rows.size(); i += stride) {
    const size_t n = i + stride >= rows.size() ? rows.size() - 1 : i;
    SCOPED_TRACE("row " + std::to_string(n));
    mdbx::slice key = as_slice(rows[n].key), data;
    const bool found = cursor.move(mdbx::cursor::seek_key, key, data, false);
    ASSERT_TRUE(found) << "the key " << rows[n].key << " must be found";
    expect_landed_on(cursor, rows[n].key);
    ASSERT_EQ(rows[n].value, text_of(data)) << "the value under the key " << rows[n].key;
  }
}

/* The keys of the seeded table: the first, the middle and the last one. */
constexpr const char *const kThreeKeys[3] = {"k1", "k2", "k3"};

/* k1 and k3 hold the filler value and stay, k2 holds the given values. */
std::vector<text_row> seeded_rows(const std::string &filler, std::initializer_list<std::string> k2_values) {
  std::vector<text_row> rows;
  rows.push_back(text_row("k1", filler));
  for (const std::string &v : k2_values)
    rows.push_back(text_row("k2", v));
  rows.push_back(text_row("k3", filler));
  return rows;
}

/* k1={x}, k3={x} stay, k2 holds the given values. */
std::vector<text_row> three_keys(std::initializer_list<std::string> k2_values) { return seeded_rows("x", k2_values); }

/* k1, k2 and k3 in order: the target key holds the two given values, the other keys the filler. */
std::vector<text_row> two_values_under(const std::string &filler, const std::string &target, const std::string &first,
                                       const std::string &second) {
  std::vector<text_row> rows;
  for (const char *key : kThreeKeys) {
    if (key == target) {
      rows.push_back(text_row(key, first));
      rows.push_back(text_row(key, second));
    } else
      rows.push_back(text_row(key, filler));
  }
  return rows;
}

/* The size of a value of an MDBX_DUPFIXED table of text: the library takes no value shorter than
 * sizeof(indx_t) (valsize_min() of src/cogs.h, which cursor_put_checklen() enforces). */
constexpr size_t kFixedValueSize = 2;

/* The same layout with the values of that size. */
std::vector<text_row> three_keys_fixed(std::initializer_list<std::string> k2_values) {
  return seeded_rows("xx", k2_values);
}

/* The value of an MDBX_INTEGERDUP table: a 32-bit integer in the native byte order. */
std::string int32_value(uint32_t v) { return std::string(reinterpret_cast<const char *>(&v), sizeof(v)); }

/* One scenario of a put with MDBX_ALLDUPS. */
struct scenario_t {
  put_shape_t shape;
  std::vector<text_row> seed;              /* the rows to seed: one or several values per key */
  std::string target;                      /* the key the put aims at */
  std::string value;                       /* the value put under the key */
  MDBX_put_flags_t flags;                  /* MDBX_ALLDUPS, with or without more flags */
  MDBX_error_t expect_rc;                  /* the answer of the put */
  std::optional<std::string> left_value{}; /* when set: the only value left under the target key after the seeding */
  bool writes = true;                      /* false: the put must leave the transaction without a dirty page */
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

/* The cap of the geometry's upper bound: 2x the largest default size_lower the engine derives, which is
 * pagesize x MDBX_WORDBITS (mdbx_env_set_geometry() of src/api-env.c, for a database that is created without
 * an explicit lower bound), MDBX_MAX_PAGESIZE = 65536 by the word width of 64 of the widest supported
 * platforms = 4 MB. MDBX_WORDBITS is not a part of the public header, so the bound is pinned by the
 * static_assert below instead of an expression of it. */
constexpr intptr_t kGeometryUpperCap = 8 << 20;
static_assert(kGeometryUpperCap >= MDBX_MAX_PAGESIZE * 64,
              "the cap must stay above the default size_lower of every supported platform");

/* The environment of a scenario: the given database file, opened for writing through the file, as the issue units
 * are. The commits are not flushed: the unit pins the cursor logic and is not about durability, so it takes the
 * light mode the testing strategy prescribes (docs/engineering/test-durability-strategy.md). accede is off, so the
 * environment opens with the parameters given and nothing of an earlier state.
 *
 * The geometry's upper bound is capped to kGeometryUpperCap: the scenarios' data tops at under 1 MB (the
 * 10000-row multileaf load at the default 4K pages, a green run at a 1 MB cap pins it), so the cap keeps a
 * headroom over the data while staying far under the default upper bound. Without it every fresh environment is
 * mapped with the default upper bound, about 19 GB on a RAM-rich host (reasonable_db_maxsize() of src/global.c)
 * while the file itself is 256 KB, and under Valgrind with --track-origins=yes the marking of that range's
 * permissions at every env open/close costs ~48x of the scenario work: a memcheck pass of this unit took 2106s
 * where the scenarios' own work is ~40s (https://github.com/Mithril-mine/libmdbx-devel/issues/1092). The cap is
 * unconditional, so every scope runs the same code path and the same load; the test's semantics are unchanged,
 * only the mapping becomes commensurate with the data. */
mdbx::env_managed open_env(const char *path) {
  return mdbx::env_managed(path,
                           mdbx::env_managed::create_parameters().set_file_mode_bits(0644).set_geometry(
                               mdbx::geometry(-1, -1, kGeometryUpperCap)),
                           mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
}

/* Runs one scenario on its own database: seeds, leaves the target key the one value the scenario names, commits,
 * puts by the shape of the scenario in a write transaction, asserts the answer, the absence of a dirty page where the
 * scenario expects no write, the whole table in order and the target key, commits, then asserts the same from a read
 * transaction. */
void run_scenario(const char *path, mdbx::value_mode value_mode, const scenario_t &s) {
  mdbx::env_managed env = open_env(path);
  mdbx::map_handle map;
  /* The rows the seeding erases: under the target key, every value but the left one, when there is a left one. */
  const auto erased_by_seeding = [&s](const text_row &row) {
    return s.left_value && row.key == s.target && row.value != *s.left_value;
  };
  {
    auto txn = env.start_write();
    ASSERT_NO_THROW(map = txn.create_map(nullptr, mdbx::key_mode::usual, value_mode));
    for (size_t n = 0; n < s.seed.size(); ++n) {
      SCOPED_TRACE("the seed row " + s.seed[n].key + " = " + std::to_string(s.seed[n].value.size()) + " bytes");
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn, map, s.seed[n]));
    }
    if (s.left_value) {
      for (const text_row &row : s.seed) {
        if (erased_by_seeding(row)) {
          bool erased = false;
          ASSERT_NO_THROW(erased = txn.erase(map, as_slice(s.target), as_slice(row.value)));
          ASSERT_TRUE(erased) << "the value erased from under the key " << s.target;
        }
      }
    }
    ASSERT_NO_THROW(txn.commit());
  }
  /* The table before the put: the seed, the target key holding the left value only. */
  std::vector<text_row> seed;
  for (const text_row &row : s.seed)
    if (!erased_by_seeding(row))
      seed.push_back(row);
  std::vector<text_row> rows = seed;
  std::vector<std::string> target_values;
  for (const text_row &row : seed)
    if (row.key == s.target)
      target_values.push_back(row.value);
  if (s.left_value) {
    ASSERT_EQ(size_t(1), target_values.size())
        << "the value left under the key " << s.target << " must be one it was seeded with";
  }
  if (s.expect_rc == MDBX_SUCCESS) {
    rows = rows_after_put(seed, s.target, s.value);
    target_values.assign(1, s.value);
  }
  {
    auto txn = env.start_write();
    mdbx::slice data = as_slice(s.value);
    EXPECT_EQ(s.expect_rc, put_by_shape(s.shape, txn, map, s.target, &data, s.flags))
        << "the put by " << shape_name(s.shape);
    if (!s.writes) {
      EXPECT_EQ(size_t(0), txn.size_current())
          << "the dirty data of the transaction, in bytes, after a put that writes nothing, by " << shape_name(s.shape);
    }
    expect_whole_table(txn, map, rows);
    expect_key_values(txn, map, s.target, target_values);
    ASSERT_NO_THROW(txn.commit());
  }
  {
    auto txn = env.start_read();
    expect_whole_table(txn, map, rows);
    expect_key_values(txn, map, s.target, target_values);
  }
}

/* Runs the scenario by each of the three call shapes, each on its own database of the given set. */
void run_by_all_shapes(mdbx::value_mode value_mode, const scenario_t &proto,
                       const char *const paths[kShapeCount] = kDbPaths[0]) {
  for (size_t i = 0; i < kShapeCount; ++i) {
    SCOPED_TRACE(std::string("the shape is ") + shape_name(kPutShapes[i]));
    scenario_t s = proto;
    s.shape = kPutShapes[i];
    run_scenario(paths[i], value_mode, s);
  }
}

/* More rows than the largest page holds as nodes of this size, so the table has several leaves whatever
 * page size the library chooses on the platform. The keys are the zero-padded numbers, in ascending order.
 * Under Valgrind the count is cut to kManyKeysUnderValgrind, which keeps the premise: such a row is a plain
 * node of 8 + even(8 + 1) = 18 bytes with its 2-byte indx_t slot, 20 bytes of a leaf page, so the largest,
 * 64K page holds (65536 - 20) / 20 = 3265 of them at most - 4000 rows leave several leaves whatever the page
 * size is. The two-value shape keeps the premise the same way, by a sub-page: a key then holds a sub-page of
 * its two values, 20 bytes of a header, two 2-byte slots and two nodes of 8 + even(1) = 10, so a key takes
 * 62 bytes of a leaf page and the 2000 keys of 4000 rows take ~124 KB - over the largest, 64K page again.
 * The full 10000-key load remains for the non-Valgrind scopes (tests/AGENTS.md, "Coverage honesty"). */
constexpr size_t kManyKeys = 10000;

/* The Valgrind relief of kManyKeys above: fewer seeds, fewer MDBX_ALLDUPS puts and fewer seeks, the same shapes. */
constexpr size_t kManyKeysUnderValgrind = 4000;

std::string many_key(size_t i) { return std::to_string(10000000u + i); }

/* Replaces every key of a table of several leaves by the given shape, all in one write transaction: the
 * first and the last key of every leaf, the last key of the rightmost leaf included. Every key holds the given
 * values and is put once; the key count keeps the row count of kManyKeys, which is more than the largest page
 * holds whatever the page size is. */
void run_many_keys(const char *path, put_shape_t shape, std::initializer_list<std::string> values) {
  mdbx::env_managed env = open_env(path);
  mdbx::map_handle map;
  std::vector<text_row> seeded, replaced;
  const size_t many_rows = mdbx_tst_running_on_valgrind() ? kManyKeysUnderValgrind : kManyKeys;
  const size_t keys = many_rows / values.size();
  seeded.reserve(many_rows);
  replaced.reserve(keys);
  for (size_t i = 0; i < keys; ++i) {
    for (const std::string &value : values)
      seeded.push_back(text_row(many_key(i), value));
    replaced.push_back(text_row(many_key(i), "z"));
  }
  {
    auto txn = env.start_write();
    ASSERT_NO_THROW(map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi));
    for (const text_row &row : seeded)
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn, map, row));
    ASSERT_NO_THROW(txn.commit());
  }
  {
    auto txn = env.start_write();
    mdbx::slice data = as_slice(replaced.front().value);
    for (const text_row &row : replaced) {
      const MDBX_error_t rc = put_by_shape(shape, txn, map, row.key, &data, MDBX_ALLDUPS);
      ASSERT_EQ(MDBX_SUCCESS, rc) << "the put under the key " << row.key << ": " << mdbx_strerror(rc);
    }
    expect_whole_table(txn, map, replaced);
    expect_every_key_found(txn, map, replaced);
    ASSERT_NO_THROW(txn.commit());
  }
  {
    auto txn = env.start_read();
    expect_whole_table(txn, map, replaced);
    expect_every_key_found(txn, map, replaced);
  }
}

/* The edges of a leaf with several values under the key: the first key, then the last one. */
constexpr const char *const kEdgeKeys[2] = {kThreeKeys[0], kThreeKeys[2]};

void run_multi_values_first_and_last(mdbx::value_mode value_mode, const char *filler, const char *first,
                                     const char *second, const char *value) {
  for (size_t t = 0; t < 2; ++t) {
    SCOPED_TRACE(std::string("the target is ") + kEdgeKeys[t]);
    run_by_all_shapes(value_mode,
                      {put_shape_t::fresh_cursor, two_values_under(filler, kEdgeKeys[t], first, second), kEdgeKeys[t],
                       value, MDBX_ALLDUPS, MDBX_SUCCESS},
                      t ? kDbPaths[1] : kDbPaths[0]);
  }
}

/* More values than a sub-page can hold whatever the page size is: a sub-page never exceeds a leaf node, hence a
 * page, and 1000 values of 64 bytes are over 70 KB with their node headers. The length is within the value limit
 * of every page size. Such a key keeps its values in a sub-tree of its own. */
constexpr size_t kSubtreeValues = 1000, kSubtreeValueSize = 64;

/* The value #i of kSubtreeValueSize bytes: the zero-padded number, then padding. */
std::string subtree_value(size_t i) { return many_key(i) + std::string(kSubtreeValueSize - many_key(i).size(), 'x'); }

/* The three keys in order: the target holds the given number of those values, in ascending order, the other two
 * hold x. */
std::vector<text_row> many_values_under(const std::string &target, size_t count) {
  std::vector<text_row> rows;
  rows.reserve(count + 2);
  for (const char *key : kThreeKeys) {
    if (key == target) {
      for (size_t i = 0; i < count; ++i)
        rows.push_back(text_row(key, subtree_value(i)));
    } else
      rows.push_back(text_row(key, "x"));
  }
  return rows;
}

} /* namespace */

/* Case 1 of the issue: a fresh cursor; the key between two neighbours. */
TEST(alldups_single_value_gh0688, middle_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the first of the leaf: the deletion leaves the cursor at the next record, which shifts into
 * its slot. */
TEST(alldups_single_value_gh0688, first_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k1", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the last of the only leaf: the deletion leaves the cursor past the end, which cursor_del()
 * turns into the previous record and the end-of-table state. */
TEST(alldups_single_value_gh0688, last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k3", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key is the only one of the table: its deletion empties the table, and the put starts a new root. */
TEST(alldups_single_value_gh0688, only_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, std::vector<text_row>{text_row("k2", "a")},
                                              "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* Case 4 of the issue, the control: when the key holds several values, all three call shapes replace them
 * all - this stays green through the fix. */
TEST(alldups_single_value_gh0688, multi_values_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a", "b", "c"}), "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The same when the values fill a sub-tree of their own, not a sub-page. */
TEST(alldups_single_value_gh0688, subtree_values_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, many_values_under("k2", kSubtreeValues), "k2",
                                              "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The key holds several values and is the first of the leaf, then the last one: the deletion of the key's node
 * moves the cursor - onto the next record, or past the end of the page - and an insert that follows it put a key
 * that was the last of the table before its predecessor. */
TEST(alldups_single_value_gh0688, multi_values_first_and_last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_multi_values_first_and_last(mdbx::value_mode::multi, "x", "a", "b", "z");
}

/* The same on MDBX_DUPSORT | MDBX_DUPFIXED. */
TEST(alldups_single_value_gh0688, dupfixed_multi_values_first_and_last_key_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_multi_values_first_and_last(mdbx::value_mode::multi_samelength, "xx", "aa", "bb", "zz");
}

/* A key that held two values and lost one keeps the other in its sub-page: a delete shrinks the sub-page and does not
 * fold a single value back into a plain node. Such a value takes the deletion as well - the same-value shortcut is for
 * a plain node only - so the key is met at the first, the middle and the last place of the leaf, with one set of
 * databases per place. */
TEST(alldups_single_value_gh0688, single_value_in_a_subpage_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  for (size_t t = 0; t < 3; ++t) {
    SCOPED_TRACE(std::string("the target is ") + kThreeKeys[t]);
    run_by_all_shapes(mdbx::value_mode::multi,
                      {put_shape_t::fresh_cursor, two_values_under("x", kThreeKeys[t], "a", "b"), kThreeKeys[t], "z",
                       MDBX_ALLDUPS, MDBX_SUCCESS, "a"},
                      kDbPaths[t]);
  }
}

/* The same with the one value left in a sub-tree of its own - a key with many values loses all of them but one, and
 * the sub-tree stays - on the last key of the table: there the misplaced insert shows, while in the middle of the leaf
 * it does not, as the case of several values above says by staying green through the fix. */
TEST(alldups_single_value_gh0688, last_key_with_single_value_in_a_subtree_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, many_values_under(kThreeKeys[2], kSubtreeValues), kThreeKeys[2], "z",
                     MDBX_ALLDUPS, MDBX_SUCCESS, subtree_value(0)});
}

/* The put value equals the single value of the key: nothing to update, one value stays. */
TEST(alldups_single_value_gh0688, same_value_leaves_single_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "a", MDBX_ALLDUPS, MDBX_SUCCESS, {}, false});
}

/* MDBX_APPEND on the last key of the table: the key is deleted and appended anew, in that order. The only key of
 * a table is the last one too: its deletion empties the table and the new root is written with the flag still on. */
TEST(alldups_single_value_gh0688, append_with_all_dups_replaces_last_key) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, three_keys({"x"}), "k3", "z",
                                              MDBX_ALLDUPS | MDBX_APPEND, MDBX_SUCCESS});
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, std::vector<text_row>{text_row("k2", "a")}, "k2", "z",
                     MDBX_ALLDUPS | MDBX_APPEND, MDBX_SUCCESS},
                    kDbPaths[1]);
}

/* MDBX_APPEND on a key before the last one, with one value under the key and with several: refused like an append
 * without MDBX_ALLDUPS - the key is compared with the last one before anything is deleted, so the table keeps
 * every value it had. */
TEST(alldups_single_value_gh0688, append_with_all_dups_refuses_a_key_before_the_last) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor,
                                              three_keys({"a"}),
                                              "k2",
                                              "z",
                                              MDBX_ALLDUPS | MDBX_APPEND,
                                              MDBX_EKEYMISMATCH,
                                              {},
                                              false});
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor,
                     three_keys({"a", "b", "c"}),
                     "k2",
                     "z",
                     MDBX_ALLDUPS | MDBX_APPEND,
                     MDBX_EKEYMISMATCH,
                     {},
                     false},
                    kDbPaths[1]);
}

/* MDBX_APPENDDUP with MDBX_ALLDUPS: the value set is replaced, so the ordering check has nothing to compare with.
 * A value below the old one makes the key a new one; an equal one leaves the single value as it is. */
TEST(alldups_single_value_gh0688, appenddup_with_all_dups_replaces_single_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, three_keys({"z"}), "k2", "a",
                                              MDBX_ALLDUPS | MDBX_APPENDDUP, MDBX_SUCCESS});
  run_by_all_shapes(
      mdbx::value_mode::multi,
      {put_shape_t::fresh_cursor, three_keys({"z"}), "k2", "z", MDBX_ALLDUPS | MDBX_APPENDDUP, MDBX_SUCCESS, {}, false},
      kDbPaths[1]);
}

/* The same with several values under the key: the ordering check has nothing to compare with there either. */
TEST(alldups_single_value_gh0688, appenddup_with_all_dups_replaces_several_values) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(
      mdbx::value_mode::multi,
      {put_shape_t::fresh_cursor, three_keys({"a", "b", "c"}), "k2", "a", MDBX_ALLDUPS | MDBX_APPENDDUP, MDBX_SUCCESS},
      kDbPaths[1]);
}

/* MDBX_APPENDDUP alone: a value below the single one is out of order; an equal one writes nothing - the
 * equality is answered before the ordering check looks at the value. */
TEST(alldups_single_value_gh0688, appenddup_alone_orders_below_and_skips_equal) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"z"}), "k2", "a", MDBX_APPENDDUP, MDBX_EKEYMISMATCH});
  run_by_all_shapes(mdbx::value_mode::multi,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "a", MDBX_APPENDDUP, MDBX_SUCCESS, {}, false},
                    kDbPaths[1]);
}

/* MDBX_NODUPDATA with the put value equal to the single value of the key: the pair already is in the
 * table, nothing is written - the answer the API gave before the fix. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_same_value_answers_keyexist) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor,
                                              three_keys({"a"}),
                                              "k2",
                                              "a",
                                              MDBX_ALLDUPS | MDBX_NODUPDATA,
                                              MDBX_KEYEXIST,
                                              {},
                                              false});
}

/* MDBX_NODUPDATA with another value: the pair is not in the table, the single value is replaced. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_other_value_replaces) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "z",
                                              MDBX_ALLDUPS | MDBX_NODUPDATA, MDBX_SUCCESS});
}

/* MDBX_NODUPDATA with the put value equal to the single value of the key, the one left in a sub-page: the pair is in
 * the table all the same, but the put deletes the node and writes the value again, and answers MDBX_SUCCESS - a plain
 * node answers MDBX_KEYEXIST. The answer is pinned as the code gives it, by the three call shapes. Should the answers
 * of the two shapes ever be made one, either this case and the case of a value among several come to answer
 * MDBX_KEYEXIST, or the case of a plain node comes to answer MDBX_SUCCESS; which way is the owner's decision. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_same_value_in_a_subpage_answers_success) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi, {put_shape_t::fresh_cursor, three_keys({"a", "b"}), "k2", "a",
                                              MDBX_ALLDUPS | MDBX_NODUPDATA, MDBX_SUCCESS, "a"});
}

/* The same when the key holds several values and the put value is one of them: the pair is in the table, the put
 * answers MDBX_SUCCESS all the same and the other values go; this answer waits for the same decision. */
TEST(alldups_single_value_gh0688, nodupdata_with_all_dups_value_among_several_answers_success) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(
      mdbx::value_mode::multi,
      {put_shape_t::fresh_cursor, three_keys({"a", "b", "c"}), "k2", "b", MDBX_ALLDUPS | MDBX_NODUPDATA, MDBX_SUCCESS},
      kDbPaths[1]);
}

/* A table of several leaves, every key with a single value, every key replaced: the first and the last key of
 * every leaf are met whatever the page size is. One call shape: the three differ in the entry only, which the
 * scenarios above cover by each, and such a table costs a third of it. */
TEST(alldups_single_value_gh0688, every_key_of_a_multileaf_table_replaced) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_many_keys(kDbPaths[0][0], put_shape_t::fresh_cursor, {"a"});
}

/* The same table with two values under every key: the last key of every leaf that has a right neighbour is
 * deleted and sought again, and must be found where it belongs. */
TEST(alldups_single_value_gh0688, every_key_with_multiple_values_replaced) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_many_keys(kDbPaths[0][1], put_shape_t::fresh_cursor, {"a", "b"});
}

/* A table without MDBX_DUPSORT: the flag is kept out by the mc->subcur guard and the put is the ordinary upsert -
 * the single value is replaced, the other rows stay. */
TEST(alldups_single_value_gh0688, plain_table_replaces_the_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::single,
                    {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The same on MDBX_DUPSORT | MDBX_DUPFIXED: all three call shapes replace the single value. */
TEST(alldups_single_value_gh0688, dupfixed_replaced_by_all_call_shapes) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  run_by_all_shapes(mdbx::value_mode::multi_samelength,
                    {put_shape_t::fresh_cursor, three_keys_fixed({"aa"}), "k2", "zz", MDBX_ALLDUPS, MDBX_SUCCESS});
}

/* The same on MDBX_INTEGERDUP: the values are 32-bit integers, and the equal-value shortcut is a byte
 * comparison. The key with two values is the last of the leaf. */
TEST(alldups_single_value_gh0688, integerdup_replaces_and_skips_the_equal_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  {
    SCOPED_TRACE("the key holds two values, the last of the leaf");
    run_by_all_shapes(mdbx::value_mode::multi_ordinal,
                      {put_shape_t::fresh_cursor,
                       two_values_under(int32_value(1u), "k3", int32_value(2u), int32_value(3u)), "k3", int32_value(4u),
                       MDBX_ALLDUPS, MDBX_SUCCESS});
  }
  {
    SCOPED_TRACE("the key holds one value, equal to the put value");
    run_by_all_shapes(mdbx::value_mode::multi_ordinal,
                      {put_shape_t::fresh_cursor,
                       seeded_rows(int32_value(1u), {int32_value(2u)}),
                       "k2",
                       int32_value(2u),
                       MDBX_ALLDUPS,
                       MDBX_SUCCESS,
                       {},
                       false},
                      kDbPaths[1]);
  }
}

/* The same on MDBX_REVERSEDUP: the values are compared from their end. */
TEST(alldups_single_value_gh0688, reversedup_replaces_and_skips_the_equal_value) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  {
    SCOPED_TRACE("the key holds two values, the last of the leaf");
    run_by_all_shapes(
        mdbx::value_mode::multi_reverse,
        {put_shape_t::fresh_cursor, two_values_under("x", "k3", "a", "b"), "k3", "z", MDBX_ALLDUPS, MDBX_SUCCESS});
  }
  {
    SCOPED_TRACE("the key holds one value, equal to the put value");
    run_by_all_shapes(mdbx::value_mode::multi_reverse,
                      {put_shape_t::fresh_cursor, three_keys({"a"}), "k2", "a", MDBX_ALLDUPS, MDBX_SUCCESS, {}, false},
                      kDbPaths[1]);
  }
}

/* MDBX_ALLDUPS | MDBX_MULTIPLE: each batch replaces the values of the key with its elements, the other keys stay.
 * A batch whose first element equals the single value of the key is written all the same - the same-value shortcut
 * is not taken with MDBX_MULTIPLE - and an empty batch writes nothing and answers MDBX_SUCCESS, as every put with
 * MDBX_MULTIPLE without MDBX_CURRENT does (with MDBX_CURRENT the current values are deleted first). */
TEST(alldups_single_value_gh0688, dupfixed_multiple_replaces_values) {
  const all_paths_guard guard;
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPaths[0][0]);
  mdbx::map_handle map;
  {
    auto txn = env.start_write();
    ASSERT_NO_THROW(map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength));
    for (const text_row &row : three_keys_fixed({"aa"}))
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn, map, row));
    ASSERT_NO_THROW(txn.commit());
  }
  const std::string k2("k2");
  {
    auto txn = env.start_write();
    /* The batch of MDBX_MULTIPLE: the elements, then their number as the length of an empty second value - a
     * slice constructor takes a null pointer with a zero length only, so the number goes to the member. */
    const auto put_batch = [&](const char *elements, size_t count, std::initializer_list<std::string> k2_after) {
      mdbx::slice batch[2] = {mdbx::slice(elements, kFixedValueSize), mdbx::slice()};
      batch[1].iov_len = count;
      EXPECT_EQ(MDBX_SUCCESS, txn.put(map, as_slice(k2), batch, MDBX_ALLDUPS | MDBX_MULTIPLE));
      EXPECT_EQ(count, batch[1].iov_len) << "the number of the elements written";
      expect_whole_table(txn, map, three_keys_fixed(k2_after));
    };
    put_batch("bbcc", 2, {"bb", "cc"});
    put_batch("dd", 1, {"dd"});
    put_batch("ddee", 2, {"dd", "ee"});
    put_batch("dd", 0, {"dd", "ee"});
    ASSERT_NO_THROW(txn.commit());
  }
  {
    auto txn = env.start_read();
    expect_whole_table(txn, map, three_keys_fixed({"dd", "ee"}));
  }
}
