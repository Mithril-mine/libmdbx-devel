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

#include <cstdio>
#include <cstring>

// Regression test for https://github.com/Mithril-mine/libmdbx/issues/378
//
// For MDBX_DUPSORT tables mdbx_cursor_get() with MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL,
// MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, MDBX_TO_PAIR_GREATER_OR_EQUAL and
// MDBX_TO_PAIR_GREATER_THAN returns MDBX_SUCCESS and positions the cursor correctly,
// but the returned `data` holds the first multi-value of the key instead of the value
// at the position. It happens when the requested value is absent and falls between two
// values of an existing key: the nested MDBX_SET_RANGE seek writes the found value into
// a temporary, which is copied back to the user's data only when the seek matched
// exactly, and the ..._GREATER_* operations make no further move that would overwrite
// the user's data.
//
// The checked legs are the ones from the issue's example table (the needles a2, a4, e5
// falling between the values of the existing keys a and e) plus the exact-match control
// legs, for plain MDBX_DUPSORT and MDBX_DUPSORT|MDBX_DUPFIXED tables (the defect does
// not depend on the multi-value storage layout). The cursor is parked on the first
// record before every call, so the legs are independent of each other.

namespace {

constexpr int kValueLength = 4;
constexpr const char *const kDbPath = "dupsort_seek_value_gh0378.mdbx";
constexpr const char *const kPairs[] = {"a1", "a3", "a5", "c2", "e4", "e6"};

struct leg {
  MDBX_cursor_op op;
  const char *op_name;
  char needle_key;
  char needle_value;
  const char *want; /* the expected "kv" pair, per the issue's example table */
};

/* The issue's example legs: the needles falling between the values of the
 * existing keys a (values 1, 3, 5) and e (values 4, 6); plus the exact-match
 * control legs, where the operation must return the requested pair itself. */
constexpr leg kLegs[] = {
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", 'a', '2', "a3"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, "TO_EXACT_KEY_VALUE_GREATER_THAN", 'a', '2', "a3"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", 'a', '4', "a5"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, "TO_EXACT_KEY_VALUE_GREATER_THAN", 'a', '4', "a5"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", 'e', '5', "e6"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, "TO_EXACT_KEY_VALUE_GREATER_THAN", 'e', '5', "e6"},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", 'a', '2', "a3"},
    {MDBX_TO_PAIR_GREATER_THAN, "TO_PAIR_GREATER_THAN", 'a', '2', "a3"},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", 'a', '4', "a5"},
    {MDBX_TO_PAIR_GREATER_THAN, "TO_PAIR_GREATER_THAN", 'a', '4', "a5"},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", 'e', '5', "e6"},
    {MDBX_TO_PAIR_GREATER_THAN, "TO_PAIR_GREATER_THAN", 'e', '5', "e6"},
    /* the exact-match control legs */
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", 'a', '3', "a3"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, "TO_EXACT_KEY_VALUE_GREATER_THAN", 'a', '1', "a3"},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", 'a', '3', "a3"},
    {MDBX_TO_PAIR_GREATER_THAN, "TO_PAIR_GREATER_THAN", 'a', '1', "a3"},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", 'e', '4', "e4"},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", 'e', '4', "e4"},
};

/* Fills the key/data with the needle arguments; both buffers belong to the
 * caller and must outlive the mdbx_cursor_get() call. */
void make_needle(char v, char &keybuf, char *value, MDBX_val &key, MDBX_val &data) {
  key = {&keybuf, 1};
  memset(value, v, kValueLength);
  data = {value, kValueLength};
}

/* Reads the "kv" pair the cursor reports. */
struct pair_view {
  char key = 0;
  char value = 0;
  bool valid = false;
};

pair_view read_pair(const MDBX_val &key, const MDBX_val &data) {
  pair_view p;
  p.valid = (key.iov_len == 1 && data.iov_len >= 1);
  if (p.valid) {
    p.key = static_cast<const char *>(key.iov_base)[0];
    p.value = static_cast<const char *>(data.iov_base)[0];
  }
  return p;
}

/* Fills the table a1 a3 a5 c2 e4 e6 (a value is stored as its digit repeated
 * kValueLength times, since DUPFIXED rejects single-byte values) and checks
 * every leg, reporting each mismatch of the returned pair and of the
 * MDBX_GET_CURRENT position. */
void check_legs(MDBX_db_flags_t flags) {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kDbPath, MDBX_NOSUBDIR, 0644));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "dups", MDBX_CREATE | flags, &dbi));
    for (const char *pair : kPairs) {
      MDBX_val key = {const_cast<char *>(pair), 1};
      char value[kValueLength];
      memset(value, pair[1], sizeof(value));
      MDBX_val data = {value, sizeof(value)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT));
    }
    EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }

  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  MDBX_cursor *cursor = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));

  /* the legs run sequentially on the same cursor, exactly the way the
   * issue's reproducer walks the matrix: this is the usage pattern whose
   * result column the issue reports */
  for (const leg &l : kLegs) {
    char keybuf = l.needle_key;
    char value[kValueLength];
    MDBX_val key, data;
    make_needle(l.needle_value, keybuf, value, key, data);

    const int err = mdbx_cursor_get(cursor, &key, &data, l.op);
    EXPECT_EQ(MDBX_SUCCESS, err) << l.op_name << " " << l.needle_key << l.needle_value << ": result " << err;
    const pair_view got = read_pair(key, data);
    EXPECT_TRUE(got.valid && got.key == l.want[0] && got.value == l.want[1])
        << l.op_name << " " << l.needle_key << l.needle_value << ": returned " << got.key << got.value << ", expected "
        << l.want;

    MDBX_val ck, cv;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &ck, &cv, MDBX_GET_CURRENT));
    const pair_view current = read_pair(ck, cv);
    EXPECT_TRUE(current.valid && current.key == l.want[0] && current.value == l.want[1])
        << l.op_name << " " << l.needle_key << l.needle_value << ": wrong cursor position " << current.key
        << current.value << ", expected " << l.want;
  }

  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

} /* namespace */

TEST(dupsort_seek_value_gh0378, dupsort) {
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const env_files_guard guard({kDbPath});
  check_legs(MDBX_DUPSORT);
}

TEST(dupsort_seek_value_gh0378, dupfixed) {
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const env_files_guard guard({kDbPath});
  check_legs(MDBX_DUPSORT | MDBX_DUPFIXED);
}
