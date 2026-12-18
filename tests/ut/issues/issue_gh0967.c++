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

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../support/cursor-probe.h++"

using namespace cursor_probe;

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/967 "cursor: a missed
// MDBX_PREV/MDBX_PREV_DUP at the first record or value keeps the eof mark, and the following
// MDBX_NEXT refuses".
//
// From the readable end-of-data park (the state `E` of docs/engineering/cursor-mechanics.md, the
// z_eof_soft mark over a position kept readable on the record the forward move was delivered to) a
// backward move that misses - MDBX_PREV at the left edge, or the inner cursor's miss at its key's
// first value - returned keeping the mark. The position stayed readable (GET_CURRENT answers it),
// but mdbx_cursor_eof() kept reporting the end and the next MDBX_NEXT refused with MDBX_NOTFOUND,
// although the next data item exists: the surviving z_eof_soft sends NEXT into the end-of-data
// early-return of src/cursor-nav.c:cursor_step(). The state only healed after an absolute
// positioning. Per mdbx.h a missed "Position at previous data item" keeps the cursor on the current
// record (which the GET_CURRENT probe confirms), and mdbx_cursor_eof() must then answer "a data is
// available" - MDBX_RESULT_FALSE, exactly as it does after the same miss from a clean position.
//
// The legs reproduce the issue's scenarios: PREV_DUP from the NEXT_NODUP park with the inner standing
// on the last key's first value, PREV on a table with one key, PREV_NODUP (the key-level turn missing
// at the left edge - the same cause), over the sub-page and the DUPFIXED inner reads, and the plain
// single-record table where the NEXT refusal is right by accident (no next record exists) but the
// surviving mark is not - mdbx_cursor_eof() keeps reporting the end. The green-on-base legs pin the
// neighbours the fix must not disturb: the same miss from a clean position (no mark to survive), the
// PREV_DUP step from the park when the inner is not on the first value (the inner's turn of
// `@anchor:cursor-step-eof-soft-inner-turn` answers the previous value), and a plain table's left-edge
// miss without a park.
//
// The MDBX_PREV_MULTIPLE branch of cursor_ops() carries its own cancel site before the inner's direct
// cursor_sibling_left() step, and its ENODATA entry rejection stands right after the gate: a backward
// move from the park answers the rejection already without the mark (the park with an unpointed inner
// - single-value keys are plain nodes - and the degenerate NEXT_MULTIPLE of
// https://github.com/Mithril-mine/libmdbx-devel/issues/687, which leaves the inner unpositioned),
// while from the states the exact gate does not match (hollow, the eof-hard
// Xb/Xv) the rejection answers MDBX_ENODATA without a move attempt and without a state mutation.

namespace {

const char *const kDbDup = "issue0967-dup.mdbx";
const char *const kDbDupFix = "issue0967-dupfixed.mdbx";
const char *const kDbSingle = "issue0967-single-key.mdbx";
const char *const kDbPlain = "issue0967-plain.mdbx";

MDBX_dbi must_open(MDBX_txn *txn, const char *name, MDBX_db_flags_t flags) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(mdbx_dbi_open(txn, name, MDBX_CREATE | flags, &dbi), MDBX_SUCCESS);
  return dbi;
}

/* The issue's first repro: from the NEXT_NODUP park with the inner standing on the last key's FIRST
 * value, the PREV_DUP miss (correct) must cancel the park - the position stays readable on the same
 * pair without the eof mark, and the next NEXT answers the second value of the same key. */
TEST(missed_backward_keeps_eof_gh0967, dupset_prev_dup_at_first_value) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k1", "a");
  must_put(txn.handle(), dbi, "k2", "b1");
  must_put(txn.handle(), dbi, "k2", "b2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b1", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND)
        << "PREV_DUP reports the inner's miss at the key's first value";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the missed backward step keeps the position readable on the same pair";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b1");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS)
        << "NEXT answers the next data item - the second value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The issue's second repro, the PREV twin on a table with one key: the backward move misses at the
 * left edge (the inner's miss falls through to the outer's turn) and must cancel the park the same
 * way. */
TEST(missed_backward_keeps_eof_gh0967, single_key_prev_at_first_value) {
  const env_files_guard guard({kDbSingle});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbSingle);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k2", "b1");
  must_put(txn.handle(), dbi, "k2", "b2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b1", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND)
        << "PREV misses at the table's first record";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the missed backward step keeps the position readable on the same pair";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b1");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS)
        << "NEXT answers the next data item - the second value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The key-level twin: PREV_NODUP from the park misses at the left edge by the same cause (the outer's
 * turn, the inner skipped) and must cancel the park the same way. */
TEST(missed_backward_keeps_eof_gh0967, nodup_prev_at_first_value) {
  const env_files_guard guard({kDbSingle});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbSingle);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k2", "b1");
  must_put(txn.handle(), dbi, "k2", "b2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b1", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_NODUP), MDBX_NOTFOUND)
        << "PREV_NODUP misses at the table's first key";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS)
        << "NEXT answers the next data item - the second value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The DUPFIXED inner reads by the same slow path: the same park, the same missed PREV, the same
 * cancellation. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_at_first_value) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k2", "b001");
  must_put(txn.handle(), dbi, "k2", "b002");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b001", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND)
        << "PREV misses at the table's first record";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS)
        << "NEXT answers the next data item - the second value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b002");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The issue's plain-table note: on a table with one record the NEXT refusal after the missed PREV is
 * right by accident (no next record exists), but the surviving mark is not - mdbx_cursor_eof() keeps
 * reporting the end although the cursor stays readable on the record. */
TEST(missed_backward_keeps_eof_gh0967, plain_single_record_mark) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
  must_put(txn.handle(), dbi, "k1", "v1");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND) << "the forward park";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle()));
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND)
        << "PREV misses at the table's first record";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the missed backward step keeps the position readable on the same record";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v1");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
        << "the refusal itself is right by accident: no next record exists";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The comparison of the issue: from a clean position the same sequence works - the PREV_DUP miss at
 * the first value leaves no mark and the next NEXT answers. Green with and without the fix. */
TEST(missed_backward_keeps_eof_gh0967, clean_position_reference) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k1", "a");
  must_put(txn.handle(), dbi, "k2", "b1");
  must_put(txn.handle(), dbi, "k2", "b2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k2"), d = val_of("b1");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND);
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "a clean position keeps no eof mark";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
  }
  {
    /* The park with the inner not on the first value: PREV_DUP steps to the previous value (the
     * inner's turn of `@anchor:cursor-step-eof-soft-inner-turn`), no miss at all. */
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b2", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_SUCCESS)
        << "PREV_DUP from the park answers the previous value of the same key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b1");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The plain left edge without a park: the same PREV miss from a clean position leaves no mark. Green
 * with and without the fix. */
TEST(missed_backward_keeps_eof_gh0967, plain_left_edge_reference) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
  must_put(txn.handle(), dbi, "k1", "v1");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND);
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "a clean position keeps no eof mark";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v1");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The multi-page DUPFIXED dupset of the MDBX_PREV_MULTIPLE legs: 64 values of page_size / 8 bytes
 * each (the issue-966 unit's shape), so the dupset always grows its own nested tree with several
 * pages (a sub-page would keep the whole dupset inside one page) and every MULTIPLE batch is a
 * whole dupfix page. */
constexpr size_t kMultValues = 64;
const char *const kDbDupFixMult = "issue0967-dupfixed-mult.mdbx";

/* The wide dupset values: a fixed-width hexadecimal number at the value's start, padded with a
 * constant filler to the given length, so the byte order is the numeric order at any value
 * length. */
std::string wide_value_no(size_t i, size_t bytes) {
  char head[17];
  snprintf(head, sizeof(head), "%08zx", i);
  std::string value(head);
  value.append(bytes - value.size(), 'x');
  return value;
}

void seed_mult_dupset(MDBX_txn *txn, MDBX_dbi dbi, size_t value_bytes) {
  for (size_t i = 0; i < kMultValues; ++i)
    must_put(txn, dbi, "k2", wide_value_no(i, value_bytes));
}

/* A MULTIPLE batch borrows the dupfix page: the values are the fixed-width cells of it. */
std::string batch_first(const MDBX_val &d, size_t value_bytes) {
  return std::string((const char *)d.iov_base, value_bytes);
}

std::string batch_last(const MDBX_val &d, size_t value_bytes) {
  return std::string((const char *)d.iov_base + d.iov_len - value_bytes, value_bytes);
}

/* From the park `E` on a multi-page DUPFIXED dupset the MDBX_PREV_MULTIPLE branch of cursor_ops()
 * steps the inner cursor directly (cursor_sibling_left), bypassing cursor_step() - both of its
 * exits, SUCCESS and MDBX_NOTFOUND, used to leave the outer's z_eof_soft in place, and the
 * following MDBX_NEXT_MULTIPLE fell into the end-of-data early-return of cursor_step() although
 * values remained. The park is made from the dupset's last value; PREV_MULTIPLE must deliver the
 * previous page's batch without the mark, and the following NEXT_MULTIPLE must answer. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_from_park) {
  const env_files_guard guard({kDbDupFixMult});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFixMult);

  const size_t value_bytes = env.get_info().mi_dxb_pagesize / 8;
  ASSERT_GE(value_bytes, 8u) << "the page size must leave room for a value of page_size / 8 bytes";

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  seed_mult_dupset(txn.handle(), dbi, value_bytes);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    /* The dupset's shape: a nested tree of height 2+, proven by the subtree's own branch page - a
     * dupset small enough for a sub-page would leave it at zero (the issue-966 unit's premise). */
    MDBX_stat st;
    ASSERT_EQ(mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)), MDBX_SUCCESS);
    ASSERT_GE(st.ms_branch_pages, 1) << "the dupset must span several pages of its own nested tree, not a sub-page";
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", wide_value_no(kMultValues - 1, value_bytes), MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_SUCCESS)
        << "PREV_MULTIPLE from the park delivers the previous batch";
    EXPECT_LT(batch_first(d, value_bytes), wide_value_no(kMultValues - 1, value_bytes))
        << "the delivered batch precedes the parked value";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "the backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS)
        << "the following NEXT_MULTIPLE answers the batch instead of refusing at once";
    EXPECT_EQ(batch_last(d, value_bytes), wide_value_no(kMultValues - 1, value_bytes))
        << "the forward move re-delivers the dupset's last page";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The twin miss: from the park at the dupset's first value PREV_MULTIPLE has no previous batch and
 * answers MDBX_NOTFOUND - the answer stays, but the park must be cancelled the same way: eof() false
 * and the following NEXT_MULTIPLE re-delivers the first batch. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_miss_from_park) {
  const env_files_guard guard({kDbDupFixMult});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFixMult);

  const size_t value_bytes = env.get_info().mi_dxb_pagesize / 8;
  ASSERT_GE(value_bytes, 8u) << "the page size must leave room for a value of page_size / 8 bytes";

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  seed_mult_dupset(txn.handle(), dbi, value_bytes);
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", wide_value_no(0, value_bytes), MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_NOTFOUND)
        << "PREV_MULTIPLE misses at the dupset's first batch";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS)
        << "NEXT_MULTIPLE re-delivers the dupset's first batch";
    EXPECT_EQ(batch_first(d, value_bytes), wide_value_no(0, value_bytes));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* PREV_DUP without a move attempt: the last key keeps a single value, so there is no pointed inner
 * and cursor_step() answers the at-once MDBX_NOTFOUND - which used to leave the park in place. The
 * answer stays, the park goes: eof() false and the position kept readable on the same pair. */
TEST(missed_backward_keeps_eof_gh0967, dupsort_prev_dup_unpointed_from_park) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k1", "a");
  must_put(txn.handle(), dbi, "k2", "b");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k2"), d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND) << "the forward park";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle()));
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the eof-soft park keeps the position readable";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND)
        << "PREV_DUP answers at once: the single-value key has no previous duplicate";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The plain-table twin: PREV_DUP on a table without DUPSORT answers the same at-once MDBX_NOTFOUND
 * from the park with the mark surviving. The park must be cancelled the same way - the cursor stays
 * readable on the record and remains steppable. */
TEST(missed_backward_keeps_eof_gh0967, plain_prev_dup_from_park) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
  must_put(txn.handle(), dbi, "k1", "v1");
  must_put(txn.handle(), dbi, "k2", "v2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k2"), d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "v2");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND) << "the forward park";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle()));
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND)
        << "PREV_DUP answers at once on a plain table";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the missed backward step keeps the position readable on the same record";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "v2");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS) << "PREV answers the previous record";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v1");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* PREV_MULTIPLE after the degenerate NEXT_MULTIPLE (the issue-687 path): over a single key/value the
 * forward step answers SUCCESS leaving the inner unpositioned (the batch of one is the plain node
 * itself), so the ENODATA entry rejection of the PREV_MULTIPLE branch - !inner_filled - is the only
 * thing between this state and the inner's direct cursor_sibling_left() step, which crashes on the
 * `top >= 0` assertion in Debug. The rejection answers without touching the state. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_after_degenerate_next) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v0000");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS)
        << "the forward step answers the degenerate batch of one (the degenerate NEXT_MULTIPLE of"
           " https://github.com/Mithril-mine/libmdbx-devel/issues/687)";
    ASSERT_EQ(d.iov_len, strlen("v0000")) << "the batch of one is the plain node itself";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection: the inner is unpositioned after the degenerate batch";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "the rejection keeps the state unchanged";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the rejection keeps the position readable on the same pair";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v0000");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The hollow twin: PREV_MULTIPLE from the hollow state (a missed exact search) is the same entry
 * rejection - the exact gate of the park-cancel does not match the hollow state byte, so the guard
 * answers MDBX_ENODATA without a move attempt and without a state mutation: the eof probe keeps
 * reporting the end and nothing becomes readable. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_from_hollow) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v0000");
  must_put(txn.handle(), dbi, "k2", "b0000");
  must_put(txn.handle(), dbi, "k2", "b0001");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("zzz"), d = val_of("zzz");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_BOTH), MDBX_NOTFOUND)
        << "the exact miss of an absent key hollows the couple";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the hollow cursor is logically at the end";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection answers without a move attempt";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the rejection keeps the state unchanged";
    k.iov_len = d.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_ENODATA)
        << "the hollow position stays unreadable";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The eof-hard Xb twin: the whole dupset of the multi-value last key deleted by another cursor
 * under a positioned one (the mechanics-measure mc-17 shape with the new last key keeping a single
 * value): the victim lands past-the-end of the remaining data, and since the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/691 GET_CURRENT refuses the park instead of
 * reading the last record. PREV_MULTIPLE from there is the entry rejection: MDBX_ENODATA without a
 * move attempt and without a state mutation, and the record under the park stays reachable by
 * MDBX_PREV. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_from_eof_hard_xb) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v0000");
  must_put(txn.handle(), dbi, "k2", "b0000");
  must_put(txn.handle(), dbi, "k3", "c0000");
  must_put(txn.handle(), dbi, "k3", "c0001");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed victim = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k3"), d;
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_LAST_DUP), MDBX_SUCCESS);
    mdbx::cursor_managed deleter = txn.open_cursor(mdbx::map_handle(dbi));
    k = val_of("k3");
    ASSERT_EQ(mdbx_cursor_get(deleter.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_del(deleter.handle(), MDBX_ALLDUPS), MDBX_SUCCESS)
        << "the whole dupset of the last key vanishes under the positioned victim";
    EXPECT_TRUE(mdbx_cursor_eof(victim.handle())) << "the victim is past the end after the deletion";
    k.iov_len = d.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the eof-hard park refuses the read (issue "
           "https://github.com/Mithril-mine/libmdbx-devel/issues/691)";
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection answers without a move attempt";
    EXPECT_TRUE(mdbx_cursor_eof(victim.handle())) << "the rejection keeps the state unchanged";
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the rejection answers the same way again";
    /* The record under the park is still there: PREV re-enters it. */
    k.iov_len = d.iov_len = 0;
    d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b0000");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The eof-hard Xv twin: the whole dupset of the multi-value last key deleted by another cursor
 * under a positioned one (the mechanics-measure mc-17 shape with the new last key keeping several
 * values): the victim lands past-the-end with the inner reset - since the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/691 both the value read and the key-only
 * probe of GET_CURRENT refuse the park with MDBX_NOTFOUND. PREV_MULTIPLE from there is the entry
 * rejection the same way - MDBX_ENODATA, the state unchanged, the last key's records reachable by
 * MDBX_PREV. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_from_eof_hard_xv) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v0000");
  must_put(txn.handle(), dbi, "k2", "b0000");
  must_put(txn.handle(), dbi, "k2", "b0001");
  must_put(txn.handle(), dbi, "k3", "c0000");
  must_put(txn.handle(), dbi, "k3", "c0001");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed victim = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k3"), d;
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_LAST_DUP), MDBX_SUCCESS);
    mdbx::cursor_managed deleter = txn.open_cursor(mdbx::map_handle(dbi));
    k = val_of("k3");
    ASSERT_EQ(mdbx_cursor_get(deleter.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_del(deleter.handle(), MDBX_ALLDUPS), MDBX_SUCCESS)
        << "the whole dupset of the last key vanishes under the positioned victim";
    EXPECT_TRUE(mdbx_cursor_eof(victim.handle())) << "the victim is past the end after the deletion";
    k.iov_len = d.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the eof-hard park refuses the read (issue "
           "https://github.com/Mithril-mine/libmdbx-devel/issues/691)";
    k.iov_len = d.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(victim.handle(), &k, nullptr, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the key-only probe refuses the same way";
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection answers without a move attempt";
    EXPECT_TRUE(mdbx_cursor_eof(victim.handle())) << "the rejection keeps the state unchanged";
    /* The last key's records are still there: PREV re-enters the key. The value it lands on is the
     * dupset navigation of the re-entry shape, not the contract this unit pins. */
    k.iov_len = d.iov_len = 0;
    d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(victim.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k2");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The park with an unpointed inner: single-value keys are stored as plain nodes, so the couple parked
 * by the NEXT_NODUP miss keeps no pointed inner. The park-cancel gate fires before the ENODATA entry
 * rejection of the PREV_MULTIPLE branch, so the backward move answers MDBX_ENODATA already without
 * the mark: the cursor stays readable on the parked pair and remains steppable. */
TEST(missed_backward_keeps_eof_gh0967, dupfixed_prev_multiple_from_park_unpointed_inner) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v0000");
  must_put(txn.handle(), dbi, "k2", "b0000");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b0000", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection after the up-front park cancel: the inner is unpointed";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "the backward move cancels the eof mark: a data is available";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the cancelled park keeps the position readable on the same pair";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b0000");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "the cursor remains steppable: PREV answers the previous record";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v0000");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The bring-with-eof origin of the park: MDBX_LAST on a plain node leaves the very z_eof_soft byte
 * (cursor_brim/cursor_bring, `!tend2first`), as does put(APPEND) with an equal key via outer_last()
 * (src/cursor-mut.c). The gate is byte-level, so the rule is the same whatever the origin: on a
 * table of one record - MDBX_LAST, then the missed MDBX_PREV (a plain table) and the missed
 * MDBX_PREV_DUP (a DUPSORT with a single key of a single value, a plain node again) - the answers
 * stay MDBX_NOTFOUND, but the mark must go: mdbx_cursor_eof() answers FALSE, MDBX_GET_CURRENT
 * answers the record, the batch read (mdbx_cursor_get_batch(), MDBX_NEXT, two pairs requested)
 * returns the parked record as the last chunk with MDBX_RESULT_TRUE and the following MDBX_NEXT
 * refuses only because no next record exists. On
 * the engine without the fix the mark survived the miss and mdbx_cursor_eof() kept reporting the
 * end. */
TEST(missed_backward_keeps_eof_gh0967, last_origin_prev_miss_single_record) {
  const env_files_guard guard({kDbPlain, kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  {
    mdbx::env_managed env = open_env(kDbPlain);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
    must_put(txn.handle(), dbi, "k1", "v1");
    ASSERT_NO_THROW(txn.commit());

    txn = env.start_write();
    {
      mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val k, d;
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST), MDBX_SUCCESS);
      EXPECT_EQ(text_of(k), "k1");
      EXPECT_EQ(text_of(d), "v1");
      EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "LAST on a plain node leaves the readable eof-soft mark";
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND)
          << "PREV misses at the table's first record";
      k.iov_len = d.iov_len = 0;
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
          << "the missed backward step keeps the position readable on the same record";
      EXPECT_EQ(text_of(k), "k1");
      EXPECT_EQ(text_of(d), "v1");
      EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
          << "the missed backward step cancels the eof mark: a data is available";
      /* The batch read is the same eof consumer (`is_eof()` early-return of its MDBX_NEXT,
       * src/api-cursor.c): after the backward miss it proceeds from the parked record instead of
       * the eof refusal - two pairs requested, the parked record's one pair comes back as the
       * last chunk (`count` counts the MDBX_val items, so one pair is 2). */
      MDBX_val batch[4];
      size_t batch_count = 0;
      ASSERT_EQ(mdbx_cursor_get_batch(cursor.handle(), &batch_count, batch, 4, MDBX_NEXT), MDBX_RESULT_TRUE)
          << "the batch read proceeds from the parked record after the backward miss";
      EXPECT_EQ(batch_count, 2) << "the parked record's one pair is the last chunk";
      EXPECT_EQ(text_of(batch[0]), "k1");
      EXPECT_EQ(text_of(batch[1]), "v1");
      EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
          << "the refusal is right by accident: no next record exists";
    }
    ASSERT_NO_THROW(txn.abort());
  }
  {
    /* The DUPSORT twin: a single key of a single value is a plain node, so MDBX_LAST parks the same
     * way and MDBX_PREV_DUP answers the at-once MDBX_NOTFOUND without a move attempt. */
    mdbx::env_managed env = open_env(kDbDup);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
    must_put(txn.handle(), dbi, "k2", "b");
    ASSERT_NO_THROW(txn.commit());

    txn = env.start_write();
    {
      mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val k, d;
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST), MDBX_SUCCESS);
      EXPECT_EQ(text_of(k), "k2");
      EXPECT_EQ(text_of(d), "b");
      EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "LAST on a plain node leaves the readable eof-soft mark";
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_DUP), MDBX_NOTFOUND)
          << "PREV_DUP answers at once: the single-value key has no previous duplicate";
      k.iov_len = d.iov_len = 0;
      ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
          << "the missed backward step keeps the position readable on the same record";
      EXPECT_EQ(text_of(k), "k2");
      EXPECT_EQ(text_of(d), "b");
      EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
          << "the missed backward step cancels the eof mark: a data is available";
      EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
          << "the refusal is right by accident: no next record exists";
    }
    ASSERT_NO_THROW(txn.abort());
  }
}

/* The put(APPEND) origin of the park: the append block of cursor_put() reads the last key through
 * outer_last() (@anchor:cursor-put-append-equal-update-inplace, src/cursor-mut.c), whose eof leg
 * leaves the very z_eof_soft byte, and a key equal to the last one goes to the in-place update
 * without clearing it - the cursor stays parked exactly as after MDBX_LAST. On a table of one
 * record the missed MDBX_PREV answers MDBX_NOTFOUND, but the mark must go: mdbx_cursor_eof()
 * answers FALSE, MDBX_GET_CURRENT answers the record and the following MDBX_NEXT refuses only
 * because no next record exists. On the engine without the fix the mark survived the miss and
 * mdbx_cursor_eof() kept reporting the end. */
TEST(missed_backward_keeps_eof_gh0967, append_equal_key_prev_miss_single_record) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
  must_put(txn.handle(), dbi, "k1", "v1");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("k1"), d = val_of("v1");
    ASSERT_EQ(mdbx_cursor_put(cursor.handle(), &k, &d, MDBX_APPEND), MDBX_SUCCESS)
        << "put(APPEND) with a key equal to the last one succeeds by the in-place update";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle()))
        << "the append block's outer_last() leaves the readable eof-soft mark";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the park keeps the position readable on the same record";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v1");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_NOTFOUND)
        << "PREV misses at the table's first record";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the missed backward step keeps the position readable on the same record";
    EXPECT_EQ(text_of(k), "k1");
    EXPECT_EQ(text_of(d), "v1");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
        << "the refusal is right by accident: no next record exists";
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The input refusals of the MDBX_PREV_MULTIPLE branch stand BEFORE the park-cancel gate, so they do
 * not touch the mark: from the park on a DUPSORT table without MDBX_DUPFIXED the call answers
 * MDBX_EINVAL (null data) and MDBX_INCOMPATIBLE (no DUPFIXED) without a move attempt -
 * mdbx_cursor_eof() keeps answering TRUE and the parked pair stays readable. */
TEST(missed_backward_keeps_eof_gh0967, prev_multiple_park_input_rejections) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDup);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "sorted", MDBX_DUPSORT);
  must_put(txn.handle(), dbi, "k1", "a");
  must_put(txn.handle(), dbi, "k2", "b1");
  must_put(txn.handle(), dbi, "k2", "b2");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    park_by_miss(cursor.handle(), "k2", "b2", MDBX_NEXT_NODUP);
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, nullptr, MDBX_PREV_MULTIPLE), MDBX_EINVAL)
        << "the null-data refusal stands before the park-cancel gate";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the refusal does not touch the eof mark";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the refusal keeps the parked pair readable";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_INCOMPATIBLE)
        << "the non-DUPFIXED refusal stands before the park-cancel gate";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the refusal does not touch the eof mark";
    k.iov_len = d.iov_len = 0;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
        << "the refusal keeps the parked pair readable";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b2");
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The park over the deleted tail (E.Vt): after the delete consumed the last value of the single key
 * (one more value remains), the missed MDBX_NEXT parks the outer while the inner stays past the
 * deleted tail with z_inner_tail_deleted and z_eof_hard (src/cursor-mut.c marking). Such a park
 * reads through the inner, so MDBX_GET_CURRENT answers MDBX_NOTFOUND already in it. The missed
 * MDBX_PREV_NODUP (the key-level turn at the table's first key) answers MDBX_NOTFOUND as before,
 * but the mark must go: mdbx_cursor_eof() answers FALSE, and the position remains steppable. The
 * intermediate MDBX_GET_CURRENT probe itself steps the couple (the tail-deleted branch of
 * cursor_ops(), src/cursor-seek.c): its MDBX_NEXT miss parks the outer with z_eof_soft|z_eof_hard
 * (cursor_sibling_right) and the GET_CURRENT path runs no eof-hard downgrade, so the full MDBX_PREV
 * goes by the outer's eof-hard leg of cursor_step() (src/cursor-nav.c), re-lands on the last record
 * and answers the last remaining value - the same answer. */
TEST(missed_backward_keeps_eof_gh0967, tail_deleted_park_prev_nodup) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k2", "b001");
  must_put(txn.handle(), dbi, "k2", "b002");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, d;
    k = val_of("k2");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST_DUP), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)), MDBX_SUCCESS)
        << "the key's last value is consumed, one value remains";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
        << "the forward step misses and parks the cursor";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the outer parks in the readable eof-soft state";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the inner past the deleted tail reads through as MDBX_NOTFOUND";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_NODUP), MDBX_NOTFOUND)
        << "PREV_NODUP misses at the table's first key";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()))
        << "the missed backward step cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the guard keeps the inner's tail-deleted mark, so the probe answers as before";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "the cursor remains steppable: the last remaining value of the parked key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b001");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The twin over the two-key table: the same park over the deleted tail of the last key, and the
 * missed MDBX_PREV_MULTIPLE from it - the entry rejection of the branch (the inner is not filled)
 * stands right after the park-cancel gate, so the refusal answers already without the mark: eof()
 * FALSE and the position remains steppable the same way. */
TEST(missed_backward_keeps_eof_gh0967, tail_deleted_park_prev_multiple) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbDupFix);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED);
  must_put(txn.handle(), dbi, "k1", "v000");
  must_put(txn.handle(), dbi, "k2", "b001");
  must_put(txn.handle(), dbi, "k2", "b002");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, d;
    k = val_of("k2");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_SET), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_LAST_DUP), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)), MDBX_SUCCESS)
        << "the key's last value is consumed, one value remains";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND)
        << "the forward step misses and parks the cursor";
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the outer parks in the readable eof-soft state";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV_MULTIPLE), MDBX_ENODATA)
        << "the entry rejection after the up-front park cancel: the inner is not filled";
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle())) << "the backward move cancels the eof mark: a data is available";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_GET_CURRENT), MDBX_NOTFOUND)
        << "the guard keeps the inner's tail-deleted mark, so the probe answers as before";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_PREV), MDBX_SUCCESS)
        << "the cursor remains steppable: the last remaining value of the parked key";
    EXPECT_EQ(text_of(k), "k2");
    EXPECT_EQ(text_of(d), "b001");
    EXPECT_FALSE(mdbx_cursor_eof(cursor.handle()));
  }
  ASSERT_NO_THROW(txn.abort());
}

/* The mdbx_cursor_delete_range() scenario of the bunches-removal unit (ut/gc/bunches_removal.c++,
 * the "usual" plain table): with `end == nullptr` the implementation clones `begin` into a service
 * stack cursor_couple_t and positions the clone by MDBX_LAST, which parks it in the readable
 * eof-soft state `E` (the cursor_bring() eof leg on a plain node); the cut then walks the clone back
 * by MDBX_PREV_NODUP inside src/tree-cutoff.c:cutoff_storey() - a backward move from the park, so
 * the up-front cancel of `@anchor:cursor-step-eof-soft-backward-miss` fires. A plain-table couple
 * has no linked inner - cursor_clone() copies the couple's inner only when the source has one, so
 * the stack clone's inner part stays uninitialized - and the cancel must touch the outer only. */
TEST(missed_backward_keeps_eof_gh0967, delete_range_null_end_park_cancel) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env(kDbPlain);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = must_open(txn.handle(), "plain", MDBX_CREATE);
  must_put(txn.handle(), dbi, "k1", "v1");
  must_put(txn.handle(), dbi, "k2", "v2");
  must_put(txn.handle(), dbi, "k3", "v3");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed begin = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(begin.handle(), &k, &d, MDBX_FIRST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k1");
    uint64_t count = 0;
    ASSERT_EQ(mdbx_cursor_delete_range(begin.handle(), nullptr, false, &count), MDBX_SUCCESS)
        << "the cut from the first record to the parked last one (exclusive): the end clone's backward"
           " MDBX_PREV_NODUP from the park must cancel the park without touching a non-existing inner";
    EXPECT_EQ(count, 2) << "k1 and k2 are deleted, the parked last record k3 stays";
  }
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k, d;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_FIRST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(k), "k3");
    EXPECT_EQ(text_of(d), "v3");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &k, &d, MDBX_NEXT), MDBX_NOTFOUND);
  }
  ASSERT_NO_THROW(txn.abort());
}

} // namespace
