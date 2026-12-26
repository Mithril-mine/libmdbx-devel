/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
/// \author Andrea Lanfranchi (https://github.com/AndreaLanfranchi)

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/689 "after MDBX_SET_RANGE past the
// last key, a fresh cursor still reads and overwrites the last record"
//
// MDBX_SET_RANGE with a key greater than every key answers MDBX_NOTFOUND. Before the fix the state it left
// depended on the cursor's history. From a positioned cursor the fast path (`@anchor:cursor-seek-eof-right-edge`)
// parked the cursor in the past-the-end slot ki == numkeys with z_eof_soft | z_eof_hard, where
// MDBX_GET_CURRENT refuses (`@anchor:cursor-ops-eof-hard-notfound`) and a mdbx_cursor_put(MDBX_CURRENT) is
// refused with it (`@anchor:cursor-put-current-get-ekeymismatch`). A fresh cursor went through the tree search
// instead, and on a miss beyond the last key the sibling exhaustion (`@anchor:cursor-seek-inexact-leaf-sibling`,
// the cursor_sibling_right() tail) parked it on the LAST record (ki == numkeys - 1) keeping the same eof flags.
// From that state MDBX_GET_CURRENT answered the last record on a plain table
// (`@anchor:cursor-ops-get-current-node-read`) and MDBX_ENODATA on a DUPSORT one (the inner cursor is
// unpositioned), and a mdbx_cursor_put(MDBX_CURRENT) followed its own inner MDBX_GET_CURRENT: on a plain table
// it overwrote the last record (release builds; the is_filled(mc) assertion trips in checking ones), on a
// DUPSORT one it answered MDBX_ENODATA. The state a failed search leaves the cursor in must not depend on the
// cursor's history (docs/engineering/cursor-mechanics.md section 5.2, the unified past-the-end slot; the same
// family as issue https://github.com/Mithril-mine/libmdbx-devel/issues/669).
//
// The cases follow the issue: a fresh cursor on a plain table, on an MDBX_DUPSORT table whose last key keeps a
// sub-page of values, on an MDBX_DUPFIXED table (the dupfix read of the inner page), and the positioned control.
// The probes run in the order that keeps each probe's state intact: the miss, MDBX_GET_CURRENT, then the write
// attempt - all before any movement. The order is kept as a discipline: from the unified past-the-end slot a
// failed MDBX_NEXT answers MDBX_NOTFOUND without moving the cursor (the forward step of cursor-nav.c refuses
// outright while ki == numkeys, so eof_hard_clear() is a no-op and nothing is re-parked), and the read must pin
// its answer before the write could mask it; the
// PREV/NEXT re-entry probes therefore run on a separate fresh cursor after the write attempt. On the unfixed
// code the read probe fails (the plain table answers the record, a DUPSORT one answers MDBX_ENODATA) and the
// write probe is skipped by its gate - otherwise a checking build would meet the is_filled(mc) panic instead of
// a test failure. The positioned control pins the baseline with and without the fix: standing on a record the
// read answers it and the write replaces it, from the positioned miss the probes answer the contract.

namespace {

constexpr size_t kKeys = 5;

/* The write probes' value, named at the namespace level: an MDBX_val
 * borrows its buffer (see val_of below). */
const std::string kOverwritten = "overwritten-by-gh689";

const char *const kDbPlain = "issue689-plain.mdbx";
const char *const kDbDup = "issue689-dupsort.mdbx";
const char *const kDbDupFix = "issue689-dupfixed.mdbx";

MDBX_val val_of(const char *text, size_t len) { return MDBX_val{const_cast<char *>(text), len}; }
MDBX_val val_of(const std::string &s) { return val_of(s.data(), s.size()); }
/* The one place explaining the borrows-its-buffer rule: an MDBX_val from a
 * temporary std::string once dangled by the following call (the positioned
 * case's own red) - the rvalues are refused at compile time. */
MDBX_val val_of(const std::string &&) = delete;

std::string key_at(size_t i) { return "k" + std::to_string(i); }

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *k, const char *v) {
  MDBX_val key = val_of(k, strlen(k)), data = val_of(v, strlen(v));
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

std::string text_of(const MDBX_val &v) { return std::string((const char *)v.iov_base, v.iov_len); }

/* Asserts the cursor stands on the given pair. */
void expect_on(MDBX_cursor *mc, const std::string &key, const std::string &data) {
  MDBX_val k, d;
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS);
  EXPECT_EQ(text_of(k), key) << "the key under the cursor";
  EXPECT_EQ(text_of(d), data) << "the value under the cursor";
}

/* The issue's scenario: the seek misses past the end, then the probes tell what the state left by the miss
 * answers. prev_data is the value PREV re-enters (the last value of the last key), last_data is the value the
 * last key answers with from MDBX_LAST (its last value, doc 5.4; it equals prev_data when the last key keeps a
 * single value). The read and write probes run on the state the miss left, before any movement - from the
 * unified past-the-end slot a failed NEXT refuses without moving, so the order is pure discipline: the read
 * pins its answer first, a write could not mask it. The write probe runs only if
 * MDBX_GET_CURRENT has refused with MDBX_NOTFOUND - on the unfixed code the read probe fails first and the write
 * is skipped. The movement probes run on a separate fresh cursor afterwards. */
void probe_fresh_miss(mdbx::txn &txn, MDBX_dbi dbi, const std::string &absent_key, const std::string &last_key,
                      const std::string &prev_data, const std::string &last_data, const std::string &write_value) {
  /* the miss, the read probe and the write probe on one fresh cursor */
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));

    /* a fresh cursor, the seek is past the last key */
    MDBX_val key = val_of(absent_key), data;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_NOTFOUND);
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the cursor is logically past the end";

    /* the defect: GET_CURRENT must refuse the past-the-end position; on the unfixed code a plain table answers
     * the last record and a DUPSORT one answers MDBX_ENODATA */
    key.iov_len = 0;
    data.iov_len = 0;
    const int gc_rc = mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_CURRENT);
    EXPECT_EQ(gc_rc, MDBX_NOTFOUND) << "GET_CURRENT after a failed SET_RANGE past the end must answer "
                                       "MDBX_NOTFOUND, not "
                                    << gc_rc;

    /* the write consequence: MDBX_CURRENT must be refused from the past-the-end state; on the unfixed code a
     * plain table lets it overwrite the last record, a DUPSORT one answers its MDBX_ENODATA */
    if (gc_rc != MDBX_NOTFOUND) {
      ADD_FAILURE() << "the cursor stays readable after a failed SET_RANGE past the end: the write probe is "
                       "skipped, for a checking build would panic in it and a release one would overwrite the "
                       "record";
    } else {
      key = val_of(last_key);
      data = val_of(write_value);
      EXPECT_EQ(mdbx_cursor_put(cursor.handle(), &key, &data, MDBX_CURRENT), MDBX_NOTFOUND)
          << "put(MDBX_CURRENT) must be refused while the cursor is past the end - a value of the table's own "
             "size, for a wrong-sized one is refused with MDBX_BAD_VALSIZE before the state's refusal";
    }
  }

  /* the re-entry probes on a separate fresh cursor: PREV answers the last key's record from the unified
   * past-end state, and the walk forward from it ends at once */
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val key = val_of(absent_key), data;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_NOTFOUND);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_PREV), MDBX_SUCCESS);
    EXPECT_EQ(text_of(key), last_key) << "PREV re-enters the last record";
    EXPECT_EQ(text_of(data), prev_data) << "PREV re-enters the last value";
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT), MDBX_NOTFOUND);
  }

  /* the last record must keep its value whatever the probes above wrote */
  {
    mdbx::cursor_managed probe = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val pk, pd;
    ASSERT_EQ(mdbx_cursor_get(probe.handle(), &pk, &pd, MDBX_LAST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(pk), last_key) << "the last key of the table";
    EXPECT_EQ(text_of(pd), last_data) << "the last record's value is intact";
  }
}

/* Seeds the plain table k1..k5 = v1..v5 of the issue's repro and runs the probes. */
TEST(set_range_past_end_gh689, fresh_cursor_plain_table) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDbPlain, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i <= kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), ("v" + std::to_string(i)).c_str());
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  probe_fresh_miss(txn, dbi, "k9", "k5", "v5", "v5", "overwritten-by-gh689");
  ASSERT_NO_THROW(txn.abort());
}

/* The same on MDBX_DUPSORT: the last key keeps three values in a sub-page, so the probes read the last record
 * through the inner cursor. */
TEST(set_range_past_end_gh689, fresh_cursor_dupsort_subpage) {
  const env_files_guard guard({kDbDup});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDbDup, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "sorted", MDBX_CREATE | MDBX_DUPSORT, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i < kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), "x");
  must_put(txn.handle(), dbi, "k5", "a");
  must_put(txn.handle(), dbi, "k5", "b");
  must_put(txn.handle(), dbi, "k5", "c");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  /* PREV re-enters the last value "c"; MDBX_LAST answers the last value "c" too (doc 5.4) */
  probe_fresh_miss(txn, dbi, "k9", "k5", "c", "c", "overwritten");
  ASSERT_NO_THROW(txn.abort());
}

/* The same on MDBX_DUPSORT | MDBX_DUPFIXED: the last key keeps a dupfix sub-page, so the probes read the last
 * record through the dupfix leg of the inner page. */
TEST(set_range_past_end_gh689, fresh_cursor_dupfixed_subpage) {
  const env_files_guard guard({kDbDupFix});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDbDupFix, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i < kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), "X001");
  must_put(txn.handle(), dbi, "k5", "E001");
  must_put(txn.handle(), dbi, "k5", "E002");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  /* PREV re-enters the last value "E002"; MDBX_LAST answers the last value "E002" too (doc 5.4) */
  probe_fresh_miss(txn, dbi, "k9", "k5", "E002", "E002", "new4");
  ASSERT_NO_THROW(txn.abort());
}

/* The control: standing on a record the read answers it and the write replaces it - with and without the fix;
 * from a positioned cursor the same miss parks the past-the-end slot ki == numkeys, where the probes answer the
 * contract. Green before the fix; pins the state the fresh-cursor path must come to. */
TEST(set_range_past_end_gh689, positioned_cursor_reference) {
  const env_files_guard guard({kDbPlain});
  MDBX_TST_TIMEOUT_SKIP();
  /* The keys are named strings: an MDBX_val borrows its buffer (see val_of). */
  const std::string k1 = "k1", k5 = "k5", k9 = "k9";
  const std::string replaced = "replaced-on-a-record-by-gh689";
  mdbx::env_managed env(kDbPlain, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i <= kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), ("v" + std::to_string(i)).c_str());
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));

    /* the baseline: standing on a record, the read answers it and the write replaces it */
    MDBX_val key = val_of(k1), data;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS);
    expect_on(cursor.handle(), "k1", "v1");
    key = val_of(k1);
    data = val_of(replaced);
    EXPECT_EQ(mdbx_cursor_put(cursor.handle(), &key, &data, MDBX_CURRENT), MDBX_SUCCESS)
        << "put(MDBX_CURRENT) from a cursor standing on a record must replace it";
    expect_on(cursor.handle(), "k1", "replaced-on-a-record-by-gh689");

    /* position kept: the same miss as in the fresh cases, from a positioned cursor */
    key = val_of(k9);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_NOTFOUND);
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the cursor is logically past the end";

    /* the contract: the past-the-end slot yields no record and no write */
    key.iov_len = 0;
    data.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_CURRENT), MDBX_NOTFOUND);
    key = val_of(k5);
    data = val_of(kOverwritten);
    EXPECT_EQ(mdbx_cursor_put(cursor.handle(), &key, &data, MDBX_CURRENT), MDBX_NOTFOUND)
        << "put(MDBX_CURRENT) must be refused while the cursor is past the end";

    /* the re-entry: PREV answers the last record, the walk forward from it ends at once */
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_PREV), MDBX_SUCCESS);
    EXPECT_EQ(text_of(key), "k5") << "PREV re-enters the last record";
    EXPECT_EQ(text_of(data), "v5") << "PREV re-enters the last value";
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT), MDBX_NOTFOUND);
  }
  {
    mdbx::cursor_managed probe = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val pk, pd;
    ASSERT_EQ(mdbx_cursor_get(probe.handle(), &pk, &pd, MDBX_LAST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(pk), "k5") << "the last key of the table";
    EXPECT_EQ(text_of(pd), "v5") << "the last record's value is intact";
  }
  ASSERT_NO_THROW(txn.abort());
}

} // namespace
