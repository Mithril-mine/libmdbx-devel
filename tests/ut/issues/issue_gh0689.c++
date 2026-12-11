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
#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/689 "after MDBX_SET_RANGE past the
// last key, a fresh cursor still reads and overwrites the last record"
//
// MDBX_SET_RANGE with a key greater than every key answers MDBX_NOTFOUND, but the state it leaves depends on
// the cursor's history. From a positioned cursor the fast path (`@anchor:cursor-seek-eof-right-edge`) parks the
// cursor in the past-the-end slot ki == numkeys with z_eof_soft | z_eof_hard, where MDBX_GET_CURRENT refuses
// (`@anchor:cursor-ops-ki-numkeys-notfound`) and a mdbx_cursor_put(MDBX_CURRENT) is refused with it
// (`@anchor:cursor-put-current-get-ekeymismatch`). A fresh cursor goes through the tree search instead, and on a
// miss beyond the last key the sibling exhaustion (`@anchor:cursor-seek-inexact-leaf-sibling`, the
// cursor_sibling_right() tail) parks it on the LAST record (ki == numkeys - 1) keeping the same eof flags. From that
// state a DUPSORT-unaware history makes MDBX_GET_CURRENT deliver the last record (a plain table), and a
// following mdbx_cursor_put(MDBX_CURRENT) overwrites it in release builds or trips the is_filled(mc) assertion
// in checking ones. The state the cursor is left in by a failed search must not depend on the cursor's history
// (docs/engineering/cursor-mechanics.md, the Xa/Xb rows of section 5.2; the same family as issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/669).
//
// The cases follow the issue: a fresh cursor on a plain table, on an MDBX_DUPSORT table whose last key keeps a
// sub-page of values, on an MDBX_DUPFIXED table (the dupfix read of the inner page), and the positioned control
// that already answers the contract. The probes are the issue's: the miss, MDBX_GET_CURRENT, MDBX_PREV (the
// re-entry into the last key's record), MDBX_NEXT, then the refused mdbx_cursor_put(MDBX_CURRENT) and the
// record left intact. The write probe runs only after MDBX_GET_CURRENT has refused - on the unfixed code the
// test fails at the GET_CURRENT probe and does not reach the write, which a checking build would otherwise meet
// as the is_filled(mc) panic instead of a test failure.

namespace {

constexpr size_t kKeys = 5;

const char *const kDbPlain = "issue689-plain.mdbx";
const char *const kDbDup = "issue689-dupsort.mdbx";
const char *const kDbDupFix = "issue689-dupfixed.mdbx";

MDBX_val val_of(const char *text, size_t len) { return MDBX_val{const_cast<char *>(text), len}; }
MDBX_val val_of(const std::string &s) { return val_of(s.data(), s.size()); }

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
 * answers. prev_data is the value PREV re-enters (the last value of the last key), first_data is the value the
 * last key answers with from MDBX_LAST (its first value). The write probe runs only after MDBX_GET_CURRENT has
 * refused, so the unfixed code fails at the probe instead of writing the last record or panicking a checking
 * build. */
void probe_fresh_miss(mdbx::txn &txn, MDBX_dbi dbi, const std::string &absent_key, const std::string &last_key,
                      const std::string &prev_data, const std::string &first_data) {
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));

  /* a fresh cursor, the seek is past the last key */
  MDBX_val key = val_of(absent_key), data;
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_NOTFOUND);
  EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the cursor is logically past the end";

  /* the defect: GET_CURRENT must refuse the past-the-end position, not answer a record of it */
  key.iov_len = 0;
  data.iov_len = 0;
  const int gc_rc = mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_CURRENT);
  EXPECT_EQ(gc_rc, MDBX_NOTFOUND)
      << "GET_CURRENT after a failed SET_RANGE past the end must answer MDBX_NOTFOUND, not " << gc_rc;

  /* the re-entry: PREV answers the last key's record from either encoding of the past-end state */
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_PREV), MDBX_SUCCESS);
  EXPECT_EQ(text_of(key), last_key) << "PREV re-enters the last record";
  EXPECT_EQ(text_of(data), prev_data) << "PREV re-enters the last value";

  /* and the walk forward from it ends at once */
  EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT), MDBX_NOTFOUND);

  /* the write consequence: MDBX_CURRENT must be refused from the past-the-end state */
  if (gc_rc != MDBX_NOTFOUND) {
    ADD_FAILURE() << "the cursor stays readable after a failed SET_RANGE past the end: the write probe is "
                     "skipped, for a checking build would panic in it and a release one would overwrite the record";
  } else {
    key = val_of(last_key);
    data = val_of("overwritten-by-gh689");
    EXPECT_EQ(mdbx_cursor_put(cursor.handle(), &key, &data, MDBX_CURRENT), MDBX_NOTFOUND)
        << "put(MDBX_CURRENT) must be refused while the cursor is past the end";
  }

  /* the last record must keep its value whatever the probes above wrote */
  {
    mdbx::cursor_managed probe = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val pk, pd;
    ASSERT_EQ(mdbx_cursor_get(probe.handle(), &pk, &pd, MDBX_LAST), MDBX_SUCCESS);
    EXPECT_EQ(text_of(pk), last_key) << "the last key of the table";
    EXPECT_EQ(text_of(pd), first_data) << "the last record's value is intact";
  }

  ASSERT_NO_THROW(cursor.close());
}

/* Seeds the plain table k1..k5 = v1..v5 of the issue's repro and runs the probes. */
TEST(set_range_past_end_gh689, fresh_cursor_plain_table) {
  const env_files_guard guard({kDbPlain});
  mdbx::env_managed env(kDbPlain, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i <= kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), ("v" + std::to_string(i)).c_str());
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  probe_fresh_miss(txn, dbi, "k9", "k5", "v5", "v5");
  ASSERT_NO_THROW(txn.abort());
}

/* The same on MDBX_DUPSORT: the last key keeps three values in a sub-page, so the probes read the last record
 * through the inner cursor. */
TEST(set_range_past_end_gh689, fresh_cursor_dupsort_subpage) {
  const env_files_guard guard({kDbDup});
  mdbx::env_managed env(kDbDup, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io(), false);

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
  /* PREV re-enters the last value "c"; MDBX_LAST answers the first one "a" */
  probe_fresh_miss(txn, dbi, "k9", "k5", "c", "a");
  ASSERT_NO_THROW(txn.abort());
}

/* The same on MDBX_DUPSORT | MDBX_DUPFIXED: the last key keeps a dupfix sub-page, so the probes read the last
 * record through the dupfix leg of the inner page. */
TEST(set_range_past_end_gh689, fresh_cursor_dupfixed_subpage) {
  const env_files_guard guard({kDbDupFix});
  mdbx::env_managed env(kDbDupFix, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i < kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), "X001");
  must_put(txn.handle(), dbi, "k5", "E001");
  must_put(txn.handle(), dbi, "k5", "E002");
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  /* PREV re-enters the last value "E002"; MDBX_LAST answers the first one "E001" */
  probe_fresh_miss(txn, dbi, "k9", "k5", "E002", "E001");
  ASSERT_NO_THROW(txn.abort());
}

/* The control: from a positioned cursor the same miss leaves the state the contract describes - GET_CURRENT
 * refuses, the write is refused, the record is intact. Green before the fix; pins the state the fresh-cursor
 * path must come to. */
TEST(set_range_past_end_gh689, positioned_cursor_reference) {
  const env_files_guard guard({kDbPlain});
  mdbx::env_managed env(kDbPlain, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi), MDBX_SUCCESS);
  for (size_t i = 1; i <= kKeys; ++i)
    must_put(txn.handle(), dbi, key_at(i).c_str(), ("v" + std::to_string(i)).c_str());
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_write();
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));

    /* position, then the same miss as in the fresh cases */
    MDBX_val key = val_of("k1"), data;
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS);
    expect_on(cursor.handle(), "k1", "v1");
    key = val_of("k9");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_NOTFOUND);
    EXPECT_TRUE(mdbx_cursor_eof(cursor.handle())) << "the cursor is logically past the end";

    /* the contract: the past-the-end slot yields no record and no write */
    key.iov_len = 0;
    data.iov_len = 0;
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_CURRENT), MDBX_NOTFOUND);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_PREV), MDBX_SUCCESS);
    EXPECT_EQ(text_of(key), "k5") << "PREV re-enters the last record";
    EXPECT_EQ(text_of(data), "v5") << "PREV re-enters the last value";
    EXPECT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT), MDBX_NOTFOUND);

    key = val_of("k5");
    data = val_of("overwritten-by-gh689");
    EXPECT_EQ(mdbx_cursor_put(cursor.handle(), &key, &data, MDBX_CURRENT), MDBX_NOTFOUND)
        << "put(MDBX_CURRENT) must be refused while the cursor is past the end";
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
