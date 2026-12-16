/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/966 "cursor: after a NEXT miss,
// MDBX_PREV skips to the previous key instead of the current key's previous value".
//
// On a DUPSORT table a missed `mdbx_cursor_get(MDBX_NEXT)` parks the cursor in the readable end-of-data
// state: the forward step's eof-soft park kept readable on the record it was delivered to, with the
// z_eof_hard downgrade of `@anchor:cursor-seek-eof-hard-downgrade`. There the outer cursor stays on the
// last key, the inner cursor stays on the value the pair was delivered at, `mdbx_cursor_eof()` answers
// true and the parked position stays readable - the state `E` of
// docs/engineering/cursor-mechanics.md. From that state `MDBX_PREV` must step to the previous data item -
// the previous value of the same key, as the state-classes contract of src/cursor.h (the comment above the
// `cursor_state` enum) states for the z_eof_soft-only park ("prev() moves the cursor to the preceding row")
// and as the fast path of `src/cursor-nav.c:cursor_step()` already does from a clean position (its
// inner_prev turn). Before the fix the slow path (the state-classified branch) never tried the inner
// cursor and turned to the previous KEY, answering the last value of the previous key. The same wrong turn
// answers `MDBX_PREV_DUP` with MDBX_NOTFOUND and strikes the park left by a `MDBX_NEXT_NODUP` miss, where
// the inner may stand on any value of the dupset.
//
// The legs pin the issue's scenario and every twin the base answered wrong: PREV and PREV_DUP after a NEXT
// miss, PREV after a NEXT_NODUP miss, over the sub-page dupset, a nested-tree dupset and a DUPFIXED one
// (the differing inner read legs). The green-on-base legs pin the neighbours the fix must not disturb:
// PREV_NODUP skips the inner (a key-level turn), the single-valued last key, a plain table, and the
// left-edge symmetry - a PREV/PREV_DUP miss at the first value followed by NEXT/NEXT_DUP stepping within
// the same key. Two more green-on-base blocks of the nodup_miss_prev leg are controls: the PREV and
// PREV_DUP steps from the NEXT_NODUP park with the inner standing on the key's FIRST value (the
// inner's miss falls through to the previous-key turn). The reverse mdbx_cursor_scan() leg is red on
// the base: the GET_CURRENT -> PREV scan from the park walks the remaining values of the parked key
// with the fix and jumped to the previous key without it.

namespace {

const char *const kDbDup = "issue0966-dup.mdbx";
const char *const kDbDupFix = "issue0966-dupfixed.mdbx";
const char *const kDbTree = "issue0966-nested-tree.mdbx";
const char *const kDbPlain = "issue0966-plain.mdbx";
const char *const kDbSingle = "issue0966-single.mdbx";
const char *const kDbEdge = "issue0966-left-edge.mdbx";

MDBX_val val_of(const char *text) { return MDBX_val{const_cast<char *>(text), strlen(text)}; }
MDBX_val val_of(const std::string &s) { return MDBX_val{const_cast<char *>(s.data()), s.size()}; }
/* An MDBX_val borrows its buffer: an rvalue std::string would dangle by the following call. */
MDBX_val val_of(const std::string &&) = delete;

std::string text_of(const MDBX_val &v) { return std::string((const char *)v.iov_base, v.iov_len); }

/* The caller owns the key and value buffers for the whole call: named strings, not temporaries. */
void must_put(MDBX_txn *txn, MDBX_dbi dbi, const std::string &k, const std::string &v) {
  MDBX_val key = val_of(k), data = val_of(v);
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

/* Positions the cursor exactly on the pair, then makes the forward miss and checks the park's premises:
 * the miss answers MDBX_NOTFOUND with mdbx_cursor_eof() true and the parked position kept readable on the
 * same pair - the state the contract speaks about. */
void park_by_miss(MDBX_cursor *mc, const std::string &key, const std::string &value, MDBX_cursor_op miss_op) {
  MDBX_val k = val_of(key), d = val_of(value);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS);
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), value);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, miss_op), MDBX_NOTFOUND) << "the forward step misses past the end";
  EXPECT_TRUE(mdbx_cursor_eof(mc)) << "the cursor is logically at the end of data";
  k.iov_len = d.iov_len = 0;
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
      << "the eof-soft park keeps the position readable";
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), value);
}

/* From the park PREV answers the previous value of the same key, and the steps continue the round trip
 * through it - the contract of the issue. */
void expect_prev_and_roundtrip(MDBX_cursor *mc, const std::string &key, const std::string &prev_value,
                               const std::string &last_value) {
  MDBX_val k, d;
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_PREV), MDBX_SUCCESS)
      << "PREV steps to the previous data item - the previous value of the parked key";
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), prev_value);
  EXPECT_FALSE(mdbx_cursor_eof(mc)) << "the previous value is a plain readable position";
  EXPECT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_NEXT), MDBX_SUCCESS);
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), last_value);
  EXPECT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_PREV), MDBX_SUCCESS);
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), prev_value);
}

/* The issue's table: k1 = "a"; k2 = "b1", "b2", "zzz" - the last key keeps a sub-page dupset. */
void seed_issue_table(MDBX_txn *txn, MDBX_dbi dbi) {
  must_put(txn, dbi, "k1", "a");
  must_put(txn, dbi, "k2", "b1");
  must_put(txn, dbi, "k2", "b2");
  must_put(txn, dbi, "k2", "zzz");
}

/* The wide dupset values of the nested-tree leg: a fixed-width hexadecimal number at the
 * value's start, padded with a constant filler to the given length, so the byte order is the
 * numeric order at any value length. */
std::string wide_value_no(size_t i, size_t bytes) {
  char head[17];
  snprintf(head, sizeof(head), "%08zx", i);
  std::string value(head);
  value.append(bytes - value.size(), 'x');
  return value;
}

mdbx::env_managed open_env(const char *name) {
  return mdbx::env_managed(name, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                           mdbx::operate_parameters().set_max_maps(4).write_file_io(), false);
}

/* The issue's repro: GET_BOTH on (k2, "zzz"), the NEXT miss, then PREV must answer (k2, "b2"). */
TEST(prev_after_next_miss_gh0966, dupset_prev) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  seed_issue_table(txn.handle(), dbi);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "zzz", MDBX_NEXT);
    expect_prev_and_roundtrip(cursor.handle(), "k2", "b2", "zzz");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The PREV_DUP twin: from the park the current key still keeps a previous value, so it is answered. */
TEST(prev_after_next_miss_gh0966, dupset_prev_dup) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  seed_issue_table(txn.handle(), dbi);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "zzz", MDBX_NEXT);
    MDBX_val k, d;
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_SUCCESS)
        << "PREV_DUP from the park answers the previous value of the current key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The NEXT_NODUP twin: the miss parks the cursor past the last key while the inner stands on a middle
 * value. PREV steps within the dupset; PREV_NODUP skips the inner and turns to the previous key. */
TEST(prev_after_next_miss_gh0966, nodup_miss_prev) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  seed_issue_table(txn.handle(), dbi);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b2", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "PREV from the NEXT_NODUP park steps to the previous value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b1");
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b2", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_NODUP), MDBX_SUCCESS)
        << "PREV_NODUP is a key-level turn: the previous key";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "a");
  }
  {
    /* The controls: the park with the inner standing on the key's FIRST value. The inner's miss
     * falls through to the previous-key turn and PREV_DUP reports the miss - green on the base. */
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b1", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "PREV from the park with the inner on the first value turns to the previous key";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "a");
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b1", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND)
        << "PREV_DUP reports the inner's miss at the key's first value";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* A dupset too large for a sub-page: the nested-tree inner of the same park and step. */
TEST(prev_after_next_miss_gh0966, nested_tree_dupset) {
  const env_files_guard guard({kDbTree});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbTree);

  /* The page size is the library's own value, known since the environment is opened (the engine
   * writes the metatriplet and the file size already at open, before any commit): the dupset
   * shape must not depend on it - on the 16 KiB pages of the macOS cells the whole small dupset
   * once fit into one page and the subtree carried no branch page, while the same leg passed on
   * 4 KiB hosts. */
  const size_t value_bytes = env.get_info().mi_dxb_pagesize / 8;
  ASSERT_GE(value_bytes, 8u) << "the page size must leave room for a value of page_size / 8 bytes";
  /* 64 values of page_size / 8 bytes each: eight pages of data at any page size, so the nested
   * tree always grows its own branch page (a sub-page would keep the whole dupset inside one
   * page). The values stay local, no overflow pages. */
  constexpr size_t kValues = 64;
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "k1", "a");
  for (size_t i = 0; i < kValues; ++i)
    must_put(txn.handle(), dbi, "k2", wide_value_no(i, value_bytes));
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    /* The dupset's shape: a nested tree of height 2+, proven by the subtree's own branch page -
     * a dupset small enough for a sub-page would leave it at zero. */
    MDBX_stat st;
    ASSERT_EQ(mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)), MDBX_SUCCESS);
    ASSERT_GE(st.ms_branch_pages, 1)
        << "the dupset must span several pages of its own nested tree (a branch page), not a sub-page";
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", wide_value_no(kValues - 1, value_bytes), MDBX_NEXT);
    expect_prev_and_roundtrip(cursor.handle(), "k2", wide_value_no(kValues - 2, value_bytes),
                              wide_value_no(kValues - 1, value_bytes));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The DUPFIXED inner: the same park and step through the dupfix read leg. */
TEST(prev_after_next_miss_gh0966, dupfixed_dupset) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "k1", "a001");
  must_put(txn.handle(), dbi, "k2", "b001");
  must_put(txn.handle(), dbi, "k2", "b002");
  must_put(txn.handle(), dbi, "k2", "z009");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "z009", MDBX_NEXT);
    expect_prev_and_roundtrip(cursor.handle(), "k2", "b002", "z009");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The control the issue compares with: on a plain table the step after a NEXT miss starts from the record
 * the cursor was left on. Green with and without the fix. */
TEST(prev_after_next_miss_gh0966, plain_table_reference) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i <= 5; ++i)
    must_put(txn.handle(), dbi, "k" + std::to_string(i), "v" + std::to_string(i));
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k5"), d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND);
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle()));
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "PREV re-enters the record before the parked one";
    EXPECT_EQ(text_of(k), "k4");
    EXPECT_EQ(text_of(d), "v4");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* A DUPSORT table whose last key keeps a single value: the park leaves no pointed inner, so PREV turns to
 * the previous key - the fast path's shape the fix must keep. Green with and without the fix. */
TEST(prev_after_next_miss_gh0966, single_value_last_key_reference) {
  const env_files_guard guard({kDbSingle});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbSingle);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "k1", "a");
  must_put(txn.handle(), dbi, "k1", "b");
  must_put(txn.handle(), dbi, "k2", "z");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "z", MDBX_NEXT);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "the previous data item is the previous key's last value";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "b");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The left-edge symmetry: a PREV miss at the first value of a multi-valued key leaves no eof mark, and the
 * following NEXT/NEXT_DUP step within the same key. Green with and without the fix. */
TEST(prev_after_next_miss_gh0966, left_edge_symmetry) {
  const env_files_guard guard({kDbEdge});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbEdge);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "k1", "m1");
  must_put(txn.handle(), dbi, "k1", "m2");
  must_put(txn.handle(), dbi, "k1", "m3");
  must_put(txn.handle(), dbi, "k2", "x");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d = val_of("m1");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND);
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "the left edge leaves no eof mark";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS)
        << "NEXT steps to the second value of the same key";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "m2");
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d = val_of("m1");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT_DUP), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "m2");
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d = val_of("m1");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_NODUP), MDBX_NOTFOUND);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "m2");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The records of a reverse mdbx_cursor_scan() pass, "key/value" per visit. */
using scan_log_t = std::vector<std::string>;

int scan_pred(void *context, MDBX_val *key, MDBX_val *value, void * /* arg */) noexcept {
  ((scan_log_t *)context)->push_back(text_of(*key) + "/" + text_of(*value));
  return MDBX_RESULT_FALSE; /* keep scanning */
}

/* The review's caller leg: the reverse mdbx_cursor_scan() from the park. With GET_CURRENT ->
 * PREV the scan walks the remaining values of the parked key and then the previous key; with
 * PREV_DUP it stops at the dupset's boundary. Red on the base (the scan jumped to the previous
 * key right away, the remaining values were skipped). */
TEST(prev_after_next_miss_gh0966, reverse_scan_walks_dupset) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  seed_issue_table(txn.handle(), dbi);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "zzz", MDBX_NEXT);
    scan_log_t log;
    const int rc = mdbx_cursor_scan(cursor.handle(), scan_pred, &log, MDBX_GET_CURRENT, MDBX_PREV, nullptr);
    EXPECT_EQ(rc, MDBX_RESULT_FALSE) << "the scan ends at the table's start";
    ASSERT_EQ(log.size(), 4u);
    EXPECT_EQ(log[0], "k2/zzz");
    EXPECT_EQ(log[1], "k2/b2");
    EXPECT_EQ(log[2], "k2/b1");
    EXPECT_EQ(log[3], "k1/a");
  }
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "zzz", MDBX_NEXT);
    scan_log_t log;
    const int rc = mdbx_cursor_scan(cursor.handle(), scan_pred, &log, MDBX_GET_CURRENT, MDBX_PREV_DUP, nullptr);
    EXPECT_EQ(rc, MDBX_RESULT_FALSE) << "the PREV_DUP scan stops at the dupset's boundary";
    ASSERT_EQ(log.size(), 3u);
    EXPECT_EQ(log[0], "k2/zzz");
    EXPECT_EQ(log[1], "k2/b2");
    EXPECT_EQ(log[2], "k2/b1");
  }
  ASSERT_NO_THROW(txn.abort());
}

} // namespace
