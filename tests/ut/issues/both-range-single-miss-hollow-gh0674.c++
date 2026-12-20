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

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/674, the owner-approved point 1:
 * a MDBX_GET_BOTH_RANGE miss "the key exists, no such value" on a key holding exactly ONE value must park
 * the cursor in the same hollow state every other exact-miss already does - the multi-value key leg, the
 * absent-key leg and MDBX_GET_BOTH. It did not: the cursor kept whatever state it had before the call, so
 * from a positioned cursor the previous record stayed readable and mutable after the NOTFOUND answer - three
 * different outcomes (hollow, readable-here, readable-eof) for one operation, chosen by the cursor's history.
 *
 * The miss is taken from starting states of the cursor-states measurement (docs/engineering/
 * cursor-mechanics.md, "Состояния, видимые через API"): the fresh cursor, positioned on the first, the middle
 * and the last key, the hollow after a seek miss, the both eof states, the past-end Xa and Xv, and the
 * after-delete D. The hollow answer itself is pinned through its probe signature: mdbx_cursor_eof() is true,
 * GET_CURRENT and both steps answer MDBX_ENODATA, the count is zero and the deletion refuses - no record is
 * readable, none is mutable. The read-write leg checks the refusal of the deletion; the read-only leg takes
 * the same signature for the recipes that do not mutate (the deletion-based ones are write-transaction
 * recipes by construction).
 * The D recipe deletes the FIRST value of the last key, which still holds two more: the cursor moves onto
 * the next value of the same key (the z_after_delete mark, the document's after-delete state D), so the
 * scenario pins the miss from a readable edge state, not from a past-end one.
 * The controls pin the already-uniform twins: the multi-value key miss, the MDBX_GET_BOTH single-value miss
 * (both hollow from a positioned cursor) and the exact-hit GET_BOTH_RANGE (the record, still readable).
 * The complementary leg of the same comparison - a sought value BELOW the key's single one - is pinned to
 * return that value by its own TEST: the engine answers MDBX_SUCCESS, hands the single value back and keeps
 * the position readable, for the value is the first one at or after the sought one.
 *
 * The DBI flavors are twins of one shared code leg, so the matrix runs on MDBX_DUPSORT, on
 * MDBX_DUPSORT | MDBX_DUPFIXED (the values of a fixed length) and on
 * MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_INTEGERDUP (`value_mode::multi_ordinal`, the values compared
 * numerically); the seek path is one for read-write and read-only transactions, and both are taken. The
 * write scenarios run inside one write transaction that is aborted afterwards, so the mutation probes of a
 * red run leave nothing behind; the read ones run inside a read transaction and carry no mutation probes
 * (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`).
 *
 * The resources are owned through the C++ API of the library: an environment and a transaction are the
 * managed classes, the cursors are the managed wrappers of the transaction, driven by the C entry points the
 * states are defined on. */

namespace {

constexpr const char *kDbRw = "both_range_single_miss_hollow_gh0674_rw.mdbx";
constexpr const char *kDbRo = "both_range_single_miss_hollow_gh0674_ro.mdbx";
constexpr const char *kDbTwins = "both_range_single_miss_hollow_gh0674_twins.mdbx";
constexpr const char *kDbBelow = "both_range_single_miss_hollow_gh0674_below.mdbx";
constexpr const char *kDbEstimate = "both_range_single_miss_hollow_gh0674_estimate.mdbx";

/* The keys of the seeded table: the first, the middle and the last one of the five. k1 and k3 hold exactly
 * one value, k2, k4 and k5 hold three - the last-but-one key holds several, which the Xv choreography needs. */
constexpr const char *const kKeys[5] = {"k1", "k2", "k3", "k4", "k5"};
constexpr size_t kSingleKey = 0, kMidKey = 2, kLastKey = 4;
constexpr size_t kKeyCount = 5, kMultiCount = 3;

/* The key absent between k3 and k4: the seek miss of the hollow start. */
constexpr const char *const kAbsentKey = "k35";
/* The key absent behind k5: the seek miss past the end of the Xa start. */
constexpr const char *const kBehindKey = "k99";

/* A slice referring to the string: the string must outlive every call the slice is passed to
 * (tests/AGENTS.md, `@anchor:tests-agents-md-word-width`, "Needle and fixture buffers are caller-owned
 * storage"). */
mdbx::slice as_slice(const std::string &s) { return mdbx::slice(s); }

std::string text_of(const mdbx::slice &v) { return std::string(v.char_ptr(), v.length()); }

/* The integer value of an MDBX_INTEGERDUP table: a 32-bit integer in the native byte order. */
std::string int32_value(uint32_t v) { return std::string(reinterpret_cast<const char *>(&v), sizeof(v)); }

struct flavor_t {
  const char *name;
  mdbx::value_mode mode;
  size_t value_size;
  bool ordinal;
};

constexpr flavor_t kFlavors[] = {
    {"dupsort", mdbx::value_mode::multi, 1, false},
    {"dupfixed", mdbx::value_mode::multi_samelength, 2, false},
    {"integerdup", mdbx::value_mode::multi_ordinal, sizeof(uint32_t), true},
};

/* The value #n (0, 1, 2) of any key in the given flavor: 'ap'-shaped letters, or 1, 2, 3 for the ordinal one.
 * The shape keeps every value within the flavor's length: one byte on MDBX_DUPSORT, two on the DUPFIXED one. */
std::string seeded_value(const flavor_t &f, size_t n) {
  if (f.ordinal)
    return int32_value(uint32_t(n + 1));
  return std::string(1, char('a' + n)) + std::string(f.value_size - 1, 'p');
}

/* The value above every seeded value of the flavor: 'zp', or 9 for the ordinal one. */
std::string above_value(const flavor_t &f) {
  if (f.ordinal)
    return int32_value(uint32_t(kMultiCount + 6));
  return std::string(1, 'z') + std::string(f.value_size - 1, 'p');
}

/* The value below every seeded value of the flavor: '0p', or 0 for the ordinal one. */
std::string below_value(const flavor_t &f) {
  if (f.ordinal)
    return int32_value(uint32_t(0));
  return std::string(1, '0') + std::string(f.value_size - 1, 'p');
}

/* The table layout: the keys of kKeys, the keys at kSingleKey and kMidKey with one value, the rest with
 * kMultiCount values. */
std::vector<std::pair<std::string, std::string>> seeded_rows(const flavor_t &f) {
  std::vector<std::pair<std::string, std::string>> rows;
  for (size_t k = 0; k < kKeyCount; ++k) {
    const size_t values = (k == kSingleKey || k == kMidKey) ? 1 : kMultiCount;
    for (size_t v = 0; v < values; ++v)
      rows.push_back({kKeys[k], seeded_value(f, v)});
  }
  return rows;
}

mdbx::env_managed open_env(const char *path) {
  return mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().set_max_maps(16).write_file_io().lazy_weak_tail(), false);
}

/* Seeds the table once per environment: the rows in order, one committed write transaction; the map handle
 * stays valid after the commit. The map carries the flavor's name: the flavors share one environment file,
 * and the flags differ, so each needs its own named map. The bool-returning form of the checks
 * (tests/AGENTS.md): every failed step is reported and returns false, the caller asserts on the result. */
bool seed_table(mdbx::env_managed &env, const flavor_t &f, mdbx::map_handle &map) {
  auto txn = env.start_write();
  bool ok = true;
  EXPECT_NO_THROW(map = txn.create_map(f.name, mdbx::key_mode::usual, f.mode))
      << "the create of the " << f.name << " map";
  for (const auto &row : seeded_rows(f)) {
    mdbx::slice value = as_slice(row.second);
    const MDBX_error_t rc = txn.put(map, as_slice(row.first), &value, MDBX_UPSERT);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the seed row " << row.first << " = " << row.second.size() << " bytes";
    ok &= (rc == MDBX_SUCCESS);
  }
  if (mdbx_tst_rc_of([&] { txn.commit(); }) != MDBX_SUCCESS) {
    ADD_FAILURE() << "the seeding commit";
    ok = false;
  }
  return ok;
}

/* The starting states of the matrix, the ones the cursor-states measurement names. */
enum start_id {
  start_fresh,        /* N: the freshly created cursor */
  start_first,        /* Rfirst: positioned on the first key */
  start_mid,          /* Rmid: positioned on the middle (single-value) key */
  start_last,         /* Rlast: positioned on the last key */
  start_hollow,       /* H: after a seek miss (SET of an absent key) */
  start_eof_last,     /* E_afterLAST: moved to the last by MDBX_LAST */
  start_eof_next,     /* E_afterNEXT: the failed MDBX_NEXT from the last */
  start_past_end,     /* Xa: the seek miss past the end (SET_RANGE) */
  start_after_delete, /* D: the first value of the last key deleted, the cursor on its next value */
  start_dead_inner,   /* Xv: parked on the last record, a foreign cursor deleted it */
};

constexpr const char *const kStartNames[] = {"N",           "Rfirst",      "Rmid", "Rlast", "H",
                                             "E_afterLAST", "E_afterNEXT", "Xa",   "D",     "Xv"};

/* A seek or a move by the C entry points the states are defined on. The key and the sought value are the
 * caller's named objects and live until the caller has read the answer pair through ret_key/ret_data: the
 * found value is handed back from the engine's page, but for the ops that do not write the key out (the
 * both-family among them: the engine writes the key back only from MDBX_SET_KEY on) the out key keeps
 * pointing at the caller's buffer - a temporary string would dangle behind the call expression, so the
 * deleted rvalue overload below refuses it. */
int c_get(MDBX_cursor *c, MDBX_cursor_op op, const std::string &key, const std::string *data = nullptr,
          MDBX_val *ret_key = nullptr, MDBX_val *ret_data = nullptr) {
  MDBX_val k = {const_cast<char *>(key.data()), key.size()};
  MDBX_val d = {nullptr, 0};
  if (data)
    d = {const_cast<char *>(data->data()), data->size()};
  const int rc = mdbx_cursor_get(c, &k, &d, op);
  if (rc == MDBX_SUCCESS) {
    if (ret_key)
      *ret_key = k;
    if (ret_data)
      *ret_data = d;
  }
  return rc;
}

/* Deleted: a temporary key cannot own the buffer the out key points at (see the contract above). */
int c_get(MDBX_cursor *c, MDBX_cursor_op op, std::string &&key, const std::string *data = nullptr,
          MDBX_val *ret_key = nullptr, MDBX_val *ret_data = nullptr) = delete;

int c_move(MDBX_cursor *c, MDBX_cursor_op op) {
  MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
  return mdbx_cursor_get(c, &k, &d, op);
}

/* Brings the cursor into the given starting state, the recipes mirrored from the `kStarts` table of
 * `tests/ut/cursor/mechanics-measure.c++`. Returns false when a recipe step fails, reporting the step;
 * the callers assert on the result, so a broken recipe fails the scenario instead of mislabeling it
 * (tests/AGENTS.md, the bool-returning helper form of the checks). The deletion-based states are
 * reachable in a write transaction only. */
bool reach_start(start_id s, mdbx::txn &txn, mdbx::cursor &c, mdbx::map_handle map) {
  int rc;
  switch (s) {
  case start_fresh:
    break;
  case start_first:
  case start_mid:
  case start_last: {
    const std::string key = kKeys[s == start_first ? 0 : s == start_mid ? kMidKey : kLastKey];
    rc = c_get(c, MDBX_SET, key);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the seek that positions the cursor";
    return rc == MDBX_SUCCESS;
  }
  case start_hollow: {
    const std::string key = kAbsentKey;
    rc = c_get(c, MDBX_SET, key);
    EXPECT_EQ(MDBX_NOTFOUND, rc) << "the seek miss that hollows the cursor";
    return rc == MDBX_NOTFOUND;
  }
  case start_eof_last:
    rc = c_move(c, MDBX_LAST);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the move to the last record";
    return rc == MDBX_SUCCESS;
  case start_eof_next:
    rc = c_move(c, MDBX_LAST);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the move to the last record";
    if (rc != MDBX_SUCCESS)
      return false;
    rc = c_move(c, MDBX_NEXT);
    EXPECT_EQ(MDBX_NOTFOUND, rc) << "the failed step behind the last";
    return rc == MDBX_NOTFOUND;
  case start_past_end: {
    rc = c_move(c, MDBX_LAST);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the move to the last record";
    if (rc != MDBX_SUCCESS)
      return false;
    const std::string key = kBehindKey;
    rc = c_get(c, MDBX_SET_RANGE, key);
    EXPECT_EQ(MDBX_NOTFOUND, rc) << "the seek past the end";
    return rc == MDBX_NOTFOUND;
  }
  case start_after_delete: {
    /* The last key holds several values: MDBX_SET lands on its first one, and the deletion of the current
     * value moves the cursor onto the next value of the same key - the readable after-delete state D
     * of the document's state table, not a past-end one. */
    const std::string key = kKeys[kLastKey];
    rc = c_get(c, MDBX_SET, key);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the seek of the last key";
    if (rc != MDBX_SUCCESS)
      return false;
    rc = mdbx_cursor_del(c, MDBX_CURRENT);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the deletion of the current value";
    return rc == MDBX_SUCCESS;
  }
  case start_dead_inner: {
    const std::string key = kKeys[kLastKey];
    rc = c_get(c, MDBX_SET, key);
    EXPECT_EQ(MDBX_SUCCESS, rc) << "the seek of the last key";
    if (rc != MDBX_SUCCESS)
      return false;
    {
      auto foreign = txn.open_cursor(map);
      rc = c_get(foreign, MDBX_SET, key);
      EXPECT_EQ(MDBX_SUCCESS, rc) << "the foreign seek of the last key";
      if (rc != MDBX_SUCCESS)
        return false;
      rc = mdbx_cursor_del(foreign, MDBX_ALLDUPS);
      EXPECT_EQ(MDBX_SUCCESS, rc) << "the foreign deletion of the last key";
      return rc == MDBX_SUCCESS;
    }
  }
  }
  return true;
}

/* The hollow signature after the miss: nothing is readable, nothing is mutable. With writable the refusal of
 * the deletion is checked as well (a read-only transaction cannot delete at all). The parked_on_last argument
 * pins the warm-stack slot the miss parks on: the hollow keeps top and ki for the fastpath, and the
 * on_first/on_last probes answer over that stack - the k1 slot answers first=T/last=F, the last node's slot
 * answers first=F/last=T - while the poor state P, with no stack at all, would answer TRUE on both. */
void expect_hollow(MDBX_cursor *c, bool writable, bool parked_on_last) {
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(c)) << "the cursor must be hollow, i.e. logically past the data";
  EXPECT_EQ(parked_on_last ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE, mdbx_cursor_on_last(c))
      << "the hollow stack stays parked on the miss slot";
  MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(c, &k, &d, MDBX_GET_CURRENT)) << "GET_CURRENT after the miss";
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(c, &k, &d, MDBX_NEXT)) << "the step after the miss";
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(c, &k, &d, MDBX_PREV)) << "the step back after the miss";
  size_t count = 999;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(c, &count));
  EXPECT_EQ(size_t(0), count) << "the multi-value count of the hollow cursor";
  if (writable) {
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_del(c, MDBX_CURRENT)) << "the deletion must refuse on the hollow cursor";
  }
}

/* One scenario of the matrix: from the given start, the GET_BOTH_RANGE miss on the single-value key with the
 * value above its only one, in a write or a read transaction. With writable the refusal of the deletion is
 * checked as well. A red run leaves nothing behind: the transaction is aborted afterwards. */
void miss_from(start_id s, mdbx::env_managed &env, mdbx::map_handle map, const flavor_t &f, bool writable) {
  SCOPED_TRACE(std::string("the ") + f.name + " table, the start " + kStartNames[s] +
               (writable ? ", a write transaction" : ", a read transaction"));
  auto txn = writable ? env.start_write() : env.start_read();
  auto cursor = txn.open_cursor(map);
  ASSERT_TRUE(reach_start(s, txn, cursor, map));
  const std::string above = above_value(f);
  const std::string key = kKeys[kSingleKey];
  EXPECT_EQ(MDBX_NOTFOUND, c_get(cursor, MDBX_GET_BOTH_RANGE, key, &above))
      << "the miss on the single-value key " << kKeys[kSingleKey] << " with the value above its only one";
  expect_hollow(cursor.handle(), writable, false);
  ASSERT_NO_THROW(txn.abort());
}

/* The matrix of the write transactions: every start of the measurement, every DBI flavor. */
void run_rw_matrix(const char *path) {
  for (const flavor_t &f : kFlavors) {
    SCOPED_TRACE(std::string("the ") + f.name + " table");
    mdbx::env_managed env = open_env(path);
    mdbx::map_handle map;
    ASSERT_TRUE(seed_table(env, f, map));
    for (int s = start_fresh; s <= start_dead_inner; ++s)
      miss_from(start_id(s), env, map, f, true);
  }
}

/* The same matrix from read-only transactions, the recipes that do not mutate: the seek path is one, the
 * hollow signature must not depend on the transaction mode. */
void run_ro_matrix(const char *path) {
  const start_id ro_starts[] = {start_fresh,  start_first,    start_mid,      start_last,
                                start_hollow, start_eof_last, start_eof_next, start_past_end};
  for (const flavor_t &f : kFlavors) {
    SCOPED_TRACE(std::string("the ") + f.name + " table, a read transaction");
    mdbx::env_managed env = open_env(path);
    mdbx::map_handle map;
    ASSERT_TRUE(seed_table(env, f, map));
    for (const start_id s : ro_starts)
      miss_from(s, env, map, f, false);
  }
}

} /* namespace */

/* The miss from every starting state, in write transactions: the answer is NOTFOUND and the cursor is hollow,
 * whatever its history was. */
TEST(both_range_single_miss_hollow_gh0674, miss_from_every_start_state) {
  const env_files_guard guard({kDbRw});
  MDBX_TST_TIMEOUT_SKIP();
  run_rw_matrix(kDbRw);
}

/* The same from read-only transactions: the seek path is one, the hollow signature must not depend on the
 * transaction mode. */
TEST(both_range_single_miss_hollow_gh0674, the_same_from_a_read_transaction) {
  const env_files_guard guard({kDbRo});
  MDBX_TST_TIMEOUT_SKIP();
  run_ro_matrix(kDbRo);
}

/* The already-uniform twins stay hollow (green before and after the fix), and the exact hit still returns
 * the single value: the normalization of the miss must not touch the hit and the other legs. */
TEST(both_range_single_miss_hollow_gh0674, the_twins_stay_hollow_and_the_hit_returns) {
  const env_files_guard guard({kDbTwins});
  MDBX_TST_TIMEOUT_SKIP();
  for (const flavor_t &f : kFlavors) {
    SCOPED_TRACE(std::string("the ") + f.name + " table");
    mdbx::env_managed env = open_env(kDbTwins);
    mdbx::map_handle map;
    ASSERT_TRUE(seed_table(env, f, map));
    {
      SCOPED_TRACE("the multi-value key miss from a positioned cursor");
      auto txn = env.start_write();
      auto cursor = txn.open_cursor(map);
      const std::string key = kKeys[kLastKey];
      ASSERT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_SET, key)) << "the positioning on the last key";
      const std::string above = above_value(f);
      EXPECT_EQ(MDBX_NOTFOUND, c_get(cursor, MDBX_GET_BOTH_RANGE, key, &above))
          << "the miss on the multi-value key " << kKeys[kLastKey];
      expect_hollow(cursor.handle(), true, true);
      ASSERT_NO_THROW(txn.abort());
    }
    {
      SCOPED_TRACE("the GET_BOTH single-value miss from a positioned cursor");
      auto txn = env.start_write();
      auto cursor = txn.open_cursor(map);
      const std::string key = kKeys[kSingleKey];
      ASSERT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_SET, key)) << "the positioning on the first key";
      const std::string above = above_value(f);
      EXPECT_EQ(MDBX_NOTFOUND, c_get(cursor, MDBX_GET_BOTH, key, &above))
          << "the GET_BOTH miss on the single-value key " << kKeys[kSingleKey];
      expect_hollow(cursor.handle(), true, false);
      ASSERT_NO_THROW(txn.abort());
    }
    {
      SCOPED_TRACE("the exact hit of GET_BOTH_RANGE on the single-value key");
      auto txn = env.start_write();
      auto cursor = txn.open_cursor(map);
      const std::string only = seeded_value(f, 0);
      const std::string key = kKeys[kSingleKey];
      MDBX_val rk = {nullptr, 0}, rd = {nullptr, 0};
      EXPECT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_GET_BOTH_RANGE, key, &only, &rk, &rd))
          << "the hit on the single-value key " << kKeys[kSingleKey];
      EXPECT_EQ(key, text_of(rk))
          << "the op writes the value back only: the caller's key buffer is an input, the bytes still read the key";
      EXPECT_EQ(only, text_of(rd)) << "the only value the hit wrote back";
      ASSERT_NO_THROW(txn.abort());
    }
    {
      /* The same hit on the other single-value key, from a cursor positioned on k1: the fast path finds
       * k3 between the first and the last node of the leaf and answers through the search_node branch,
       * the one the k1-only matrix does not reach. */
      SCOPED_TRACE("the exact hit of GET_BOTH_RANGE on the middle single-value key, from a positioned cursor");
      auto txn = env.start_write();
      auto cursor = txn.open_cursor(map);
      const std::string key_first = kKeys[kSingleKey];
      ASSERT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_SET, key_first)) << "the positioning on the first key";
      const std::string only_mid = seeded_value(f, 0);
      const std::string key_mid = kKeys[kMidKey];
      MDBX_val rk = {nullptr, 0}, rd = {nullptr, 0};
      EXPECT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_GET_BOTH_RANGE, key_mid, &only_mid, &rk, &rd))
          << "the hit on the middle single-value key " << kKeys[kMidKey];
      EXPECT_EQ(key_mid, text_of(rk))
          << "the op writes the value back only: the caller's key buffer is an input, the bytes still read the key";
      EXPECT_EQ(only_mid, text_of(rd)) << "the only value the hit wrote back";
      size_t count = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor.handle(), &count));
      EXPECT_EQ(size_t(1), count) << "the key holds its single value";
      ASSERT_NO_THROW(txn.abort());
    }
  }
}

/* The complementary leg of the same comparison: a sought value BELOW the single value of the key is the
 * "first value at or after the sought one" case - the engine answers MDBX_SUCCESS, hands the single value
 * back and keeps the position readable on it. Pinned from a fresh cursor (the tree search path) and from a
 * positioned one (the fast path), for the leg sits behind both; in write and in read transactions, for the
 * seek path is one. The answer pair comes back through the c_get() out-parameters and is compared as is. */
TEST(both_range_single_miss_hollow_gh0674, the_below_value_leg_returns_the_single_value) {
  const env_files_guard guard({kDbBelow});
  MDBX_TST_TIMEOUT_SKIP();
  for (const flavor_t &f : kFlavors) {
    SCOPED_TRACE(std::string("the ") + f.name + " table");
    mdbx::env_managed env = open_env(kDbBelow);
    mdbx::map_handle map;
    ASSERT_TRUE(seed_table(env, f, map));
    for (const bool writable : {true, false}) {
      for (const bool positioned : {false, true}) {
        SCOPED_TRACE(std::string(writable ? "a write transaction, " : "a read transaction, ") +
                     (positioned ? "from a positioned cursor" : "from a fresh cursor"));
        auto txn = writable ? env.start_write() : env.start_read();
        auto cursor = txn.open_cursor(map);
        if (positioned) {
          const std::string key_mid = kKeys[kMidKey];
          ASSERT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_SET, key_mid)) << "the positioning on the middle key";
        }
        const std::string single = seeded_value(f, 0);
        const std::string sought_below = below_value(f);
        const std::string key = kKeys[kSingleKey];
        MDBX_val rk = {nullptr, 0}, rd = {nullptr, 0};
        EXPECT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_GET_BOTH_RANGE, key, &sought_below, &rk, &rd))
            << "the seek of the single-value key " << kKeys[kSingleKey] << " with the value below its only one";
        EXPECT_EQ(key, text_of(rk))
            << "the op writes the value back only: the caller's key buffer is an input, the bytes still read the key";
        EXPECT_EQ(single, text_of(rd)) << "the single value handed back";
        EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_on_first_dup(cursor.handle())) << "the position on the only value";
        EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_on_last_dup(cursor.handle())) << "the position on the only value";
        size_t count = 0;
        ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor.handle(), &count));
        EXPECT_EQ(size_t(1), count) << "the key holds its single value";
        EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor.handle()))
            << "the answer is a readable position, not a hollow one";
        ASSERT_NO_THROW(txn.abort());
      }
    }
  }
}

/* The public entry that rides the same leg: mdbx_estimate_move() with a MDBX_GET_BOTH_RANGE move seeks
 * through cursor_ops() and measures the distance from the current position to the seek's answer. The seek
 * takes the exact single-value key, so the single-value comparison leg
 * (`@anchor:cursor-seek-single-value-compare-leg`) decides: the above-value miss hollows the seek's couple
 * at the key's own slot, the below-value seek lands on that same slot (the single value answers it) - both
 * answer MDBX_SUCCESS with the distance from the cursor positioned on k3 to the k1 slot. On the one-leaf
 * tree of five keys cursor_diff() yields the bare slot difference and estimate() leaves it unscaled (it
 * scales only from a branch level on), so the pin is -2 items for both iterations; a key between the
 * table's keys, or past the last one, would park the couple on another slot (the insertion slot or the
 * past-end one), and the pin would fail. Pinned so the public estimate keeps its behavior over the
 * changed leg. */
TEST(both_range_single_miss_hollow_gh0674, estimate_move_over_the_single_key_leg) {
  const env_files_guard guard({kDbEstimate});
  MDBX_TST_TIMEOUT_SKIP();
  for (const flavor_t &f : kFlavors) {
    SCOPED_TRACE(std::string("the ") + f.name + " table");
    mdbx::env_managed env = open_env(kDbEstimate);
    mdbx::map_handle map;
    ASSERT_TRUE(seed_table(env, f, map));
    {
      auto txn = env.start_write();
      auto cursor = txn.open_cursor(map);
      const std::string key_mid = kKeys[kMidKey];
      ASSERT_EQ(MDBX_SUCCESS, c_get(cursor, MDBX_SET, key_mid)) << "the positioning on the middle key";
      for (const bool above : {true, false}) {
        const std::string sought = above ? above_value(f) : below_value(f);
        const std::string key = kKeys[kSingleKey];
        MDBX_val k = {const_cast<char *>(key.data()), key.size()};
        MDBX_val d = {const_cast<char *>(sought.data()), sought.size()};
        ptrdiff_t distance = 0;
        /* The NOTFOUND of the miss is tolerated by the estimate: the hollow couple stays pointed at the
         * missed key's slot (the warm stack), so the distance is measured to it instead of answering
         * ENODATA. */
        EXPECT_EQ(MDBX_SUCCESS, mdbx_estimate_move(cursor.handle(), &k, &d, MDBX_GET_BOTH_RANGE, &distance))
            << "the estimate over the " << (above ? "above-value miss" : "below-value hit")
            << " of the single-value key " << kKeys[kSingleKey];
        EXPECT_EQ(ptrdiff_t(-2), distance) << "the couple parks on the k1 slot, two items behind the k3 origin";
      }
      size_t count = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor.handle(), &count));
      EXPECT_EQ(size_t(1), count) << "the origin cursor stays positioned on the middle key, unmoved";
      ASSERT_NO_THROW(txn.abort());
    }
  }
}
