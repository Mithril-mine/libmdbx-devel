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

#include <cstdint>
#include <cstring>
#include <vector>

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/688:
 * mdbx_cursor_put() and mdbx_put() with MDBX_ALLDUPS (without MDBX_CURRENT) on an MDBX_DUPSORT
 * table must replace ALL values of the key with the new one ("For upsertion: replace all
 * multi-values for given key with a new one"). They did so when the key held several values,
 * but when the key held exactly ONE value (a plain node instead of a sub-page or a sub-tree)
 * the old value was kept and the new one added next to it, with no error: the ALLDUPS handling
 * in cursor_put() ran only under inner_pointed(), i.e. only when the inner cursor had a position. */

namespace {

constexpr const char *const kDbPath = "alldups_single_value_gh0688.mdbx";

/* A caller-owned value reference: the base must outlive every call the reference is passed to
 * (see tests/AGENTS.md, "Needle and fixture buffers are caller-owned storage"). */
struct raw_val {
  const void *base;
  size_t len;
};

struct raw_row {
  raw_val key;
  raw_val value;
};

raw_val str_val(const char *s) { return raw_val{s, std::strlen(s)}; }

std::vector<raw_val> str_vals(const std::vector<const char *> &strings) {
  std::vector<raw_val> values;
  values.reserve(strings.size());
  for (const char *s : strings) {
    values.push_back(str_val(s));
  }
  return values;
}

MDBX_val as_mdbx_val(const raw_val &v) { return MDBX_val{const_cast<void *>(v.base), v.len}; }

/* The three call shapes the issue lists for a put with MDBX_ALLDUPS. */
enum class put_op_t { fresh_cursor, positioned_cursor, txn_put };

int seed_row(MDBX_txn *txn, MDBX_dbi dbi, const char *key_str, const char *value_str) {
  MDBX_val key = {const_cast<char *>(key_str), std::strlen(key_str)};
  char buffer[32];
  const size_t len = std::strlen(value_str);
  std::memcpy(buffer, value_str, len);
  MDBX_val data = {buffer, len};
  return mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT);
}

int cursor_put_all_dups(MDBX_cursor *cursor, const char *key_str, const char *value_str) {
  MDBX_val key = {const_cast<char *>(key_str), std::strlen(key_str)};
  char buffer[32];
  const size_t len = std::strlen(value_str);
  std::memcpy(buffer, value_str, len);
  MDBX_val data = {buffer, len};
  return mdbx_cursor_put(cursor, &key, &data, MDBX_ALLDUPS);
}

int txn_put_all_dups(MDBX_txn *txn, MDBX_dbi dbi, const char *key_str, const char *value_str) {
  MDBX_val key = {const_cast<char *>(key_str), std::strlen(key_str)};
  char buffer[32];
  const size_t len = std::strlen(value_str);
  std::memcpy(buffer, value_str, len);
  MDBX_val data = {buffer, len};
  return mdbx_put(txn, dbi, &key, &data, MDBX_ALLDUPS);
}

/* The case-2 setup: positions the cursor on the key via MDBX_SET. */
void position_on_key(MDBX_cursor *cursor, const char *key_str) {
  MDBX_val key = {const_cast<char *>(key_str), std::strlen(key_str)};
  MDBX_val data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET)) << "the setup seek must succeed";
}

/* Asserts the key holds exactly the expected values, in order: positions by MDBX_SET, counts
 * through mdbx_cursor_count(), steps through MDBX_NEXT_DUP and asserts the end of the values. */
void expect_key_values(MDBX_txn *txn, MDBX_dbi dbi, const raw_val &key, const std::vector<raw_val> &expected) {
  MDBX_cursor *cursor = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  MDBX_val k = as_mdbx_val(key);
  MDBX_val data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &k, &data, MDBX_SET)) << "the key must exist";
  EXPECT_EQ(key.len, k.iov_len) << "MDBX_SET must land on the requested key";
  if (key.len == k.iov_len) {
    EXPECT_EQ(0, std::memcmp(k.iov_base, key.base, k.iov_len)) << "MDBX_SET must land on the requested key";
  }
  size_t count = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor, &count));
  EXPECT_EQ(expected.size(), count) << "the key must hold exactly the expected number of values";
  for (size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(expected[i].len, data.iov_len) << "value #" << i;
    if (expected[i].len == data.iov_len) {
      EXPECT_EQ(0, std::memcmp(data.iov_base, expected[i].base, data.iov_len)) << "value #" << i;
    }
    if (i + 1 < expected.size()) {
      EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &k, &data, MDBX_NEXT_DUP)) << "value #" << i + 1;
    }
  }
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &k, &data, MDBX_NEXT_DUP)) << "no values beyond the expected ones";
  mdbx_cursor_close(cursor);
}

/* Asserts the table holds exactly the given rows, in order, by a full walk
 * (MDBX_FIRST/MDBX_NEXT), and the totals reported by mdbx_dbi_stat(). */
void expect_whole_table(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<raw_row> &rows) {
  MDBX_cursor *cursor = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  for (size_t i = 0; i < rows.size(); ++i) {
    EXPECT_EQ(MDBX_SUCCESS, rc) << "row #" << i << " must exist";
    EXPECT_EQ(rows[i].key.len, key.iov_len) << "row #" << i;
    if (rows[i].key.len == key.iov_len) {
      EXPECT_EQ(0, std::memcmp(key.iov_base, rows[i].key.base, key.iov_len)) << "row #" << i;
    }
    EXPECT_EQ(rows[i].value.len, data.iov_len) << "row #" << i;
    if (rows[i].value.len == data.iov_len) {
      EXPECT_EQ(0, std::memcmp(data.iov_base, rows[i].value.base, data.iov_len)) << "row #" << i;
    }
    rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "no rows beyond the expected ones";
  mdbx_cursor_close(cursor);
  MDBX_stat st;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn, dbi, &st, sizeof(st)));
  EXPECT_EQ((uint64_t)rows.size(), st.ms_entries) << "the table's item count";
}

/* The layout invariant of every case: k1={x} and k3={x} intact, k2 holding exactly the given
 * values (a single one, so the value order is trivial), the table totals matching. */
void expect_three_keys(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<raw_val> &k2_values) {
  const raw_val x = str_val("x");
  expect_key_values(txn, dbi, str_val("k1"), {x});
  expect_key_values(txn, dbi, str_val("k3"), {x});
  expect_key_values(txn, dbi, str_val("k2"), k2_values);
  std::vector<raw_row> rows;
  rows.push_back(raw_row{str_val("k1"), x});
  for (const raw_val &v : k2_values) {
    rows.push_back(raw_row{str_val("k2"), v});
  }
  rows.push_back(raw_row{str_val("k3"), x});
  expect_whole_table(txn, dbi, rows);
}

/* Seeds k1={x}, k3={x} and k2=seed_values, commits; applies put("k2", put_value, MDBX_ALLDUPS)
 * by the given call shape in a write transaction; asserts MDBX_SUCCESS, k2 == expect_values,
 * k1/k3 intact and the table totals; commits; then re-asserts the same post-state from a fresh
 * read transaction. */
void run_three_keys_scenario(put_op_t op, const std::vector<const char *> &seed_values, const char *put_value,
                             const std::vector<const char *> &expect_values) {
  mdbx_tst::scoped_env env;
  env.create_and_open(kDbPath, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi = 0;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.get(), nullptr, MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, "k1", "x"));
    ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, "k3", "x"));
    for (const char *v : seed_values) {
      ASSERT_EQ(MDBX_SUCCESS, seed_row(txn.get(), dbi, "k2", v));
    }
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    int rc;
    if (op == put_op_t::txn_put) {
      rc = txn_put_all_dups(txn.get(), dbi, "k2", put_value);
    } else {
      MDBX_cursor *cursor = nullptr;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.get(), dbi, &cursor));
      if (op == put_op_t::positioned_cursor) {
        position_on_key(cursor, "k2");
      }
      rc = cursor_put_all_dups(cursor, "k2", put_value);
      mdbx_cursor_close(cursor);
    }
    ASSERT_EQ(MDBX_SUCCESS, rc) << "the MDBX_ALLDUPS put must succeed";
    expect_three_keys(txn.get(), dbi, str_vals(expect_values));
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get(), MDBX_TXN_RDONLY);
    expect_three_keys(txn.get(), dbi, str_vals(expect_values));
  }
}

/* The per-key assert of the dupfixed scenarios: fixed-size values, so the references
 * point into the caller's own uint32_t buffers. */
void expect_three_keys_dupfixed(MDBX_txn *txn, MDBX_dbi dbi, const raw_val &x, const raw_val &z) {
  expect_key_values(txn, dbi, str_val("k1"), {x});
  expect_key_values(txn, dbi, str_val("k3"), {x});
  expect_key_values(txn, dbi, str_val("k2"), {z});
  std::vector<raw_row> rows;
  rows.push_back(raw_row{str_val("k1"), x});
  rows.push_back(raw_row{str_val("k2"), z});
  rows.push_back(raw_row{str_val("k3"), x});
  expect_whole_table(txn, dbi, rows);
}

/* The case-7 shape: an MDBX_DUPSORT | MDBX_DUPFIXED table with fixed-size (4-byte) values,
 * seeded with k1={vx}, k3={vx}, k2={va}; put("k2", vz, MDBX_ALLDUPS) by the given call shape
 * must leave k2={vz} alone, with k1/k3 intact. */
void run_dupfixed_scenario(put_op_t op) {
  mdbx_tst::scoped_env env;
  env.create_and_open(kDbPath, MDBX_NOSUBDIR, 0644);
  const uint32_t vx = 0x00000078, va = 0x00000061, vz = 0x0000007A;
  const raw_val kx = {&vx, sizeof(vx)}, ka = {&va, sizeof(va)}, kz = {&vz, sizeof(vz)};
  const raw_val k2 = str_val("k2");
  MDBX_dbi dbi = 0;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.get(), nullptr, MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_CREATE, &dbi));
    MDBX_val key = {const_cast<char *>("k1"), 2};
    MDBX_val data = as_mdbx_val(kx);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.get(), dbi, &key, &data, MDBX_UPSERT));
    key.iov_base = const_cast<char *>("k3");
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.get(), dbi, &key, &data, MDBX_UPSERT));
    key.iov_base = const_cast<char *>("k2");
    data = as_mdbx_val(ka);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.get(), dbi, &key, &data, MDBX_UPSERT));
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    int rc;
    if (op == put_op_t::txn_put) {
      MDBX_val key = as_mdbx_val(k2);
      MDBX_val data = as_mdbx_val(kz);
      rc = mdbx_put(txn.get(), dbi, &key, &data, MDBX_ALLDUPS);
    } else {
      MDBX_cursor *cursor = nullptr;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.get(), dbi, &cursor));
      MDBX_val key = as_mdbx_val(k2);
      MDBX_val data = as_mdbx_val(kz);
      rc = mdbx_cursor_put(cursor, &key, &data, MDBX_ALLDUPS);
      mdbx_cursor_close(cursor);
    }
    ASSERT_EQ(MDBX_SUCCESS, rc) << "the MDBX_ALLDUPS put must succeed";
    expect_three_keys_dupfixed(txn.get(), dbi, kx, kz);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get(), MDBX_TXN_RDONLY);
    expect_three_keys_dupfixed(txn.get(), dbi, kx, kz);
  }
}

} /* namespace */

/* Case 1 of the issue: a fresh cursor. */
TEST(alldups_single_value_gh0688, fresh_cursor_replaces_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_three_keys_scenario(put_op_t::fresh_cursor, {"a"}, "z", {"z"});
}

/* Case 2 of the issue: a cursor positioned on the key by MDBX_SET. */
TEST(alldups_single_value_gh0688, positioned_cursor_replaces_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_three_keys_scenario(put_op_t::positioned_cursor, {"a"}, "z", {"z"});
}

/* Case 3 of the issue: mdbx_put() without a caller's cursor. */
TEST(alldups_single_value_gh0688, txn_put_replaces_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_three_keys_scenario(put_op_t::txn_put, {"a"}, "z", {"z"});
}

/* Case 4 of the issue, the control: when the key holds several values, all three call
 * shapes already replace them all - this must stay green through the fix. */
TEST(alldups_single_value_gh0688, multi_values_replaced_by_all_call_shapes) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_three_keys_scenario(put_op_t::fresh_cursor, {"a", "b", "c"}, "z", {"z"});
  run_three_keys_scenario(put_op_t::positioned_cursor, {"a", "b", "c"}, "z", {"z"});
  run_three_keys_scenario(put_op_t::txn_put, {"a", "b", "c"}, "z", {"z"});
}

/* Case 5 of the issue: replacing the key's single value with the same data must keep
 * exactly one value under the key. */
TEST(alldups_single_value_gh0688, same_data_leaves_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_three_keys_scenario(put_op_t::fresh_cursor, {"a"}, "a", {"a"});
  run_three_keys_scenario(put_op_t::txn_put, {"a"}, "a", {"a"});
}

/* Case 7 of the issue on MDBX_DUPSORT | MDBX_DUPFIXED with fixed-size values:
 * the fresh-cursor shape. */
TEST(alldups_single_value_gh0688, dupfixed_fresh_cursor_replaces_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_dupfixed_scenario(put_op_t::fresh_cursor);
}

/* Case 7 of the issue on MDBX_DUPSORT | MDBX_DUPFIXED with fixed-size values:
 * the mdbx_put() shape. */
TEST(alldups_single_value_gh0688, dupfixed_txn_put_replaces_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  run_dupfixed_scenario(put_op_t::txn_put);
}
