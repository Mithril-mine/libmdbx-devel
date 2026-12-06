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
#include "../../support/timeout-skip.h++"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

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
//
// The same suite also carries the regression scenarios of
// https://github.com/Mithril-mine/libmdbx/issues/695: mdbx_cursor_scan()/
// mdbx_cursor_scan_from() with the dup turn ops (MDBX_NEXT_DUP/MDBX_PREV_DUP)
// returned MDBX_CORRUPTED and poisoned the transaction when the start seek
// landed on a key with a single value (the inner cursor stayed fresh and the
// turn walked the non-existing nested tree from page zero), and the dup turn
// ops skipped the predicate on non-DUPSORT tables. The scenarios live in the
// gh0695_* tests below.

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

/* ------------------------------------------------------------------------ */
/* The gh0695 scenarios: mdbx_cursor_scan()/mdbx_cursor_scan_from() with the
 * dup turn ops. A never-stopping predicate counts the visited records; the
 * expected call count is one per visited record/value. */

constexpr const char *const kScanDupDbPath = "scan_dup_gh0695.mdbx";
constexpr const char *const kScanPlainDbPath = "scan_plain_gh0695.mdbx";

int counting_predicate(void *calls, MDBX_val *key, MDBX_val *value, void *arg) noexcept {
  (void)key;
  (void)value;
  (void)arg;
  ++*static_cast<int *>(calls);
  return MDBX_RESULT_FALSE;
}

/* One scenario leg: positions the cursor (via scan()'s start op or
 * scan_from()'s from op), runs the scan with the given turn op and checks
 * the result, the predicate call count and that the cursor survived
 * (the poisoned-transaction symptom of the issue was MDBX_BAD_TXN from
 * the next cursor_get()). */
void run_leg(const char *name, MDBX_env *env, MDBX_dbi dbi, bool from_seek, MDBX_cursor_op pos_op,
             MDBX_cursor_op turn_op, int want_calls) {
  MDBX_txn *txn = nullptr;
  MDBX_cursor *cursor = nullptr;
  char keybuf = 'a';
  char value[kValueLength];
  memset(value, '1', sizeof(value));
  MDBX_val key = {&keybuf, 1};
  MDBX_val data = {value, sizeof(value)};
  int calls = 0;
  int rc;

  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, pos_op));
  /* mdbx_cursor_scan() takes only the positioning-free start ops: a seek is
   * performed by the mdbx_cursor_get() above and the scan resumes from the
   * current position. */
  const MDBX_cursor_op scan_start = (pos_op == MDBX_FIRST) ? MDBX_FIRST : MDBX_GET_CURRENT;
  if (from_seek) {
    rc = mdbx_cursor_scan_from(cursor, counting_predicate, &calls, pos_op, &key, &data, turn_op, nullptr);
  } else {
    rc = mdbx_cursor_scan(cursor, counting_predicate, &calls, scan_start, turn_op, nullptr);
  }
  EXPECT_EQ(MDBX_RESULT_FALSE, rc) << name << ": result " << rc;
  EXPECT_EQ(want_calls, calls) << name << ": predicate calls " << calls << ", expected " << want_calls;

  /* the transaction must not be poisoned by the failed scan */
  MDBX_val ck, cv;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &ck, &cv, MDBX_FIRST)) << name << ": cursor poisoned";
  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
}

/* Fills a named table with the single key "a" carrying a single value - the
 * minimal broken case of the issue (no nested tree, the inner cursor stays
 * fresh after a seek). */
void make_single_value_table(const char *path, const char *name, MDBX_db_flags_t extra) {
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE | extra, &dbi));
  MDBX_val key = {const_cast<char *>("a"), 1};
  MDBX_val data = {const_cast<char *>("1111"), 4};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

/* Fills a named table with the key "a" carrying the three values "1", "2",
 * "3" - to verify that the dup iteration keeps visiting every value of the
 * current key on multi-value keys. */
void make_multi_value_table(const char *path, const char *name) {
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE | MDBX_DUPSORT, &dbi));
  for (char v : {'1', '2', '3'}) {
    MDBX_val key = {const_cast<char *>("a"), 1};
    char value[kValueLength];
    memset(value, v, sizeof(value));
    MDBX_val data = {value, sizeof(value)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT));
  }
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

} /* namespace */

TEST(dupsort_seek_value_gh0378, dupsort) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  check_legs(MDBX_DUPSORT);
}

TEST(dupsort_seek_value_gh0378, dupfixed) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  check_legs(MDBX_DUPSORT | MDBX_DUPFIXED);
}

/* The issue's four broken rows: a seek onto a key with a single value
 * followed by a dup-op scan returned MDBX_CORRUPTED and poisoned the
 * transaction. Exactly one predicate call (the start record) and a usable
 * cursor are expected. */
TEST(dupsort_seek_value_gh0378, gh0695_seek_rows_single_value) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kScanDupDbPath});
  make_single_value_table(kScanDupDbPath, "d", MDBX_DUPSORT);

  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kScanDupDbPath, MDBX_NOSUBDIR, 0644));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "d", MDBX_DUPSORT, &dbi));
    mdbx_txn_abort(txn);
  }

  run_leg("dupsort: SET_KEY, scan(GET_CURRENT, NEXT_DUP)", env, dbi, false, MDBX_SET_KEY, MDBX_NEXT_DUP, 1);
  run_leg("dupsort: SET_KEY, scan(GET_CURRENT, PREV_DUP)", env, dbi, false, MDBX_SET_KEY, MDBX_PREV_DUP, 1);
  run_leg("dupsort: SET_RANGE, scan(GET_CURRENT, NEXT_DUP)", env, dbi, false, MDBX_SET_RANGE, MDBX_NEXT_DUP, 1);
  run_leg("dupsort: scan_from(SET_KEY, NEXT_DUP)", env, dbi, true, MDBX_SET_KEY, MDBX_NEXT_DUP, 1);
  /* the control row that already worked before the fix */
  run_leg("dupsort: scan(FIRST, NEXT_DUP)", env, dbi, false, MDBX_FIRST, MDBX_NEXT_DUP, 1);

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

/* The second problem of the issue: on a table without MDBX_DUPSORT the dup
 * turn ops skipped the predicate entirely, leaving the start record
 * unchecked. */
TEST(dupsort_seek_value_gh0378, gh0695_plain_table) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kScanPlainDbPath});
  make_single_value_table(kScanPlainDbPath, "p", MDBX_db_flags_t());

  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kScanPlainDbPath, MDBX_NOSUBDIR, 0644));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "p", MDBX_db_flags_t(), &dbi));
    mdbx_txn_abort(txn);
  }

  run_leg("plain: scan(FIRST, NEXT_DUP)", env, dbi, false, MDBX_FIRST, MDBX_NEXT_DUP, 1);
  /* the control row: the non-dup turn op checked the start record before
   * and must keep doing so */
  run_leg("plain: scan(FIRST, NEXT)", env, dbi, false, MDBX_FIRST, MDBX_NEXT, 1);

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

/* The semantics control: on multi-value keys the dup iteration must still
 * visit every value of the current key - both from FIRST and from a seek
 * that points the inner cursor. */
TEST(dupsort_seek_value_gh0378, gh0695_multi_value_iteration) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kScanDupDbPath});
  make_multi_value_table(kScanDupDbPath, "d");

  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kScanDupDbPath, MDBX_NOSUBDIR, 0644));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "d", MDBX_DUPSORT, &dbi));
    mdbx_txn_abort(txn);
  }

  run_leg("dupsort multi: scan(FIRST, NEXT_DUP)", env, dbi, false, MDBX_FIRST, MDBX_NEXT_DUP, 3);
  run_leg("dupsort multi: SET_KEY, scan(GET_CURRENT, NEXT_DUP)", env, dbi, false, MDBX_SET_KEY, MDBX_NEXT_DUP, 3);

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

/* ------------------------------------------------------------------------ */
/* The gh0707 scenario: mdbx_cursor_scan() with the MDBX_NEXT turn op leaves
 * the cursor past the tail with the internal z_eof_hard flag still set,
 * while a mdbx_cursor_get() loop with the same op ends on the same position
 * without the flag. A subsequent mdbx_cursor_del() then failed with
 * MDBX_ENODATA (the get loop deletes the last record) and MDBX_PREV
 * returned the last record again instead of the one before it, so code that
 * replaces a get loop with a scan saw different results from the next cursor
 * op. The PREV turn ops carry no such past-the-head state and were never
 * affected. */

namespace gh0707 {

constexpr const char *const kScanEofDbPath = "scan_eof_gh0707.mdbx";

struct op_result {
  int rc = 0;
  char key = 0; /* the key byte the cursor reports, 0 when the op returned no record */
};

bool operator==(const op_result &a, const op_result &b) { return a.rc == b.rc && a.key == b.key; }

int never_stopping_predicate(void *context, MDBX_val *key, MDBX_val *value, void *arg) noexcept {
  (void)context;
  (void)key;
  (void)value;
  (void)arg;
  return MDBX_RESULT_FALSE;
}

/* One op of an "after" sequence, by the issue's single-letter code. */
op_result run_after_op(MDBX_cursor *cursor, char op) {
  MDBX_val key, value;
  op_result r;
  switch (op) {
  case 'P':
    r.rc = mdbx_cursor_get(cursor, &key, &value, MDBX_PREV);
    break;
  case 'N':
    r.rc = mdbx_cursor_get(cursor, &key, &value, MDBX_NEXT);
    break;
  case 'C':
    r.rc = mdbx_cursor_get(cursor, &key, &value, MDBX_GET_CURRENT);
    break;
  default:
    r.rc = mdbx_cursor_del(cursor, MDBX_CURRENT);
    return r; /* a deletion reports no record */
  }
  if (r.rc == MDBX_SUCCESS && key.iov_len == 1)
    r.key = static_cast<const char *>(key.iov_base)[0];
  return r;
}

/* Moves the cursor to the end of the table (a mdbx_cursor_get() loop or
 * mdbx_cursor_scan() with a never-stopping predicate, as in the issue's two
 * columns), runs the "after" sequence, returns the op results. */
std::vector<op_result> run_leg(MDBX_env *env, MDBX_dbi dbi, bool use_scan, const std::vector<char> &after) {
  MDBX_txn *txn = nullptr;
  MDBX_cursor *cursor = nullptr;
  MDBX_val key, value;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cursor));
  if (use_scan) {
    EXPECT_EQ(MDBX_RESULT_FALSE,
              mdbx_cursor_scan(cursor, never_stopping_predicate, nullptr, MDBX_FIRST, MDBX_NEXT, nullptr));
  } else {
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &value, MDBX_FIRST));
    int rc;
    while ((rc = mdbx_cursor_get(cursor, &key, &value, MDBX_NEXT)) == MDBX_SUCCESS) {
    }
    EXPECT_EQ(MDBX_NOTFOUND, rc);
  }
  std::vector<op_result> results;
  for (char op : after)
    results.push_back(run_after_op(cursor, op));
  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  return results;
}

/* The issue's matrix: the cursor moved to the end by the two means, then the
 * "after" sequences - the results must be identical, and must be the
 * get-loop semantics (a successful deletion of the last record, the position
 * on the penultimate one, MDBX_NOTFOUND past the tail). */
void check_matrix(const char *name, MDBX_db_flags_t extra) {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_max_db, 1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kScanEofDbPath, MDBX_NOSUBDIR, 0644));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE | extra, &dbi));
    for (char i = '1'; i <= '3'; ++i) {
      MDBX_val key = {&i, 1};
      MDBX_val value = {&i, 1};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &value, MDBX_UPSERT));
    }
    EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }

  struct after_seq {
    const char *name;
    std::vector<char> ops;
    std::vector<op_result> want; /* the get-loop semantics */
  };
  const std::initializer_list<after_seq> seqs = {
      {"PREV", {'P'}, {{MDBX_SUCCESS, '2'}}},
      {"NEXT", {'N'}, {{MDBX_NOTFOUND, 0}}},
      {"GET_CURRENT", {'C'}, {{MDBX_SUCCESS, '3'}}},
      {"DEL, GET_CURRENT", {'D', 'C'}, {{MDBX_SUCCESS, 0}, {MDBX_SUCCESS, '2'}}},
      {"DEL, PREV", {'D', 'P'}, {{MDBX_SUCCESS, 0}, {MDBX_SUCCESS, '2'}}},
      {"DEL, NEXT", {'D', 'N'}, {{MDBX_SUCCESS, 0}, {MDBX_NOTFOUND, 0}}},
  };
  for (const after_seq &s : seqs) {
    const std::vector<op_result> by_get = run_leg(env, dbi, false, s.ops);
    const std::vector<op_result> by_scan = run_leg(env, dbi, true, s.ops);
    EXPECT_EQ(by_get, by_scan) << name << " " << s.name << ": the scan column differs from the get loop";
    EXPECT_EQ(by_get, s.want) << name << " " << s.name << ": neither column holds the get-loop semantics";
  }
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

} /* namespace gh0707 */

TEST(dupsort_seek_value_gh0378, gh0707_scan_next_turn_eof) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({gh0707::kScanEofDbPath});
  gh0707::check_matrix("plain", MDBX_CREATE);
}

TEST(dupsort_seek_value_gh0378, gh0707_scan_next_turn_eof_dupsort) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({gh0707::kScanEofDbPath});
  gh0707::check_matrix("dups", MDBX_DUPSORT);
}
