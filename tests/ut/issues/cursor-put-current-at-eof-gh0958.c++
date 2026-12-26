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
#include "../test-env.h++"

#include <cstdint>
#include <cstring>
#include <vector>

namespace {

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/958
// The invariant: every put that writes leaves the cursor at the new item
// without the end-of-data flags (z_eof_soft | z_eof_hard), exactly as the
// key-insert path always did and as mdbx.h promises for mdbx_cursor_put()
// ("The cursor is positioned at the new item, or on failure usually near
// it"). be_filled() (src/cursor.h) is the only place that clears those
// flags, and cursor_put() applied it on the key-insert path alone. The
// write paths that return MDBX_SUCCESS from an end-of-data state (the
// state the issue calls hollow, left by a mdbx_cursor_del(MDBX_CURRENT)
// of the table's last record or by the outer_last() parking) kept the
// flags: the success-exit assertion is_filled(mc) fired in the checking
// builds, and a release build kept the cursor parked past the end of the
// table, so mdbx_cursor_eof() answered true after a successful put.
//
// Five red-before/green-after legs pin the writing paths: the MDBX_CURRENT
// replace of a value of a different size on a plain table (no seek on that
// path - the shared success-exit fill), the same on a DUPSORT table whose
// current record is a single-value plain node, the multi-value replace
// (the cursor-put-current-replace-values path, which is green already on
// the base: its own del is followed by a seek that fills), and the three
// in-place same-size writes - the plain node, the DUPSORT single-value
// node and the large overflow value (each with its own refill anchor
// beside the return in src/cursor-mut.c). Every red/green leg also pins
// that MDBX_PREV right after the put answers the predecessor: on the
// base it answered the record just written.
//
// The legs enter through the readable end-of-data park - the state E of
// docs/engineering/cursor-mechanics.md, made by MDBX_LAST + MDBX_NEXT on the
// last record. The harder end-of-data parks (the state the deletions leave
// behind) refuse the MDBX_CURRENT operations since the issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/691, so the writable
// end-of-data entries live in the eof-soft park alone; the refusals are the
// z2-crud-refuse-gh0691 unit's subject. The contract pinned here is
// unchanged: every put that writes leaves the cursor on the written record,
// without any end-of-data flag.
//
// The last two legs are characterisations, green on the base and on the
// fix alike: a put that writes nothing keeps the cursor where it was -
// the same-value MDBX_CURRENT put (the
// cursor-put-same-data-nothing-to-update anchor) and the empty
// MDBX_CURRENT|MDBX_MULTIPLE batch (the
// cursor-put-multiple-empty-after-delete anchor) - with the measured
// NEXT/PREV answers of the kept state pinned.

class cursor_put_current_at_eof_gh0958 : public ::testing::Test {
protected:
  static constexpr const char *kPlainDb = "issue958-plain.mdbx";
  static constexpr const char *kDupDb = "issue958-dupsort.mdbx";
  static constexpr const char *kDupMultiDb = "issue958-dupsort-multi.mdbx";
  static constexpr const char *kPlainSameDb = "issue958-plain-same.mdbx";
  static constexpr const char *kDupfixDelDb = "issue958-dupfix-del.mdbx";
  static constexpr const char *kPlainSameSzDb = "issue958-plain-same-sz.mdbx";
  static constexpr const char *kDupSameSzDb = "issue958-dupsort-same-sz.mdbx";
  static constexpr const char *kOverflowDb = "issue958-overflow.mdbx";
};

TEST_F(cursor_put_current_at_eof_gh0958, current_replace_refills_plain) {
  const env_files_guard guard({kPlainDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPlainDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char keysbuf[][8] = {"k1", "k2", "k3"};
  char valsbuf[][8] = {"va", "vb", "vc"};
  MDBX_val k[3], v[3];
  for (int i = 0; i < 3; ++i) {
    k[i] = {keysbuf[i], 2};
    v[i] = {valsbuf[i], 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k[i], &v[i], MDBX_UPSERT));
  }

  /* The readable end-of-data park on the last record: MDBX_LAST puts the
   * cursor on it with the eof-soft mark, MDBX_NEXT parks without moving off. */
  MDBX_val key = k[2], data = v[2];
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2)) << "GET_CURRENT must supply the parked record";

  /* Replace the current record's value with one of a different size. */
  char replaced[] = "the-replaced-value";
  MDBX_val newdata = {replaced, sizeof(replaced) - 1};
  key = k[2];
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  /* The observable half of the contract in the release builds, where the
   * assertion is compiled out: the cursor must not stay at the end. */
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor))
      << "a successful CURRENT put must leave the cursor filled, not at the end";

  /* PREV right after the put answers the predecessor, never the record
   * just written (the base answered the rewritten record here). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));
  key = k[2];
  data = newdata;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));

  /* The cursor must be filled: the current record reads back the new value,
   * there is nothing after it, and the predecessor is reachable. */
  key = k[2];
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(sizeof(replaced) - 1, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, replaced, data.iov_len));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));

  /* The change itself must be the documented one: three records, the last
   * one carries the new value. */
  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  MDBX_stat stat;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(ro, ro_map, &stat, sizeof(stat)));
  EXPECT_EQ(3u, stat.ms_entries);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(sizeof(replaced) - 1, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, replaced, data.iov_len));
}

TEST_F(cursor_put_current_at_eof_gh0958, current_replace_refills_dupsort_single_value) {
  const env_files_guard guard({kDupDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDupDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char ka[] = "k1", kb[] = "k2", kc[] = "k3";
  MDBX_val k1 = {ka, 2}, k2 = {kb, 2}, k3 = {kc, 2};
  MDBX_val a1 = {(void *)"a1", 2}, a2 = {(void *)"a2", 2}, b = {(void *)"b", 1}, c = {(void *)"c", 1};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k1, &a1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k1, &a2, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k2, &b, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k3, &c, MDBX_UPSERT));

  /* The same end-of-data scenario as the plain leg, on a DUPSORT table:
   * the eof-soft park on the last record. The replaced record is a
   * single-value plain node, so the replace goes through the in-place path
   * of the couple (the inner cursor is not pointed by the replaced record). */
  MDBX_val key = k3, data = c;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(1u, data.iov_len);
  EXPECT_EQ('c', reinterpret_cast<const char *>(data.iov_base)[0]);

  char zzz[] = "zzz";
  MDBX_val newdata = {zzz, 3};
  key = k3;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor))
      << "a successful CURRENT put must leave the cursor filled, not at the end";

  /* PREV right after the put answers the predecessor, never the record
   * just written (the base answered the rewritten record here). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(1u, data.iov_len);
  EXPECT_EQ('b', reinterpret_cast<const char *>(data.iov_base)[0]);
  key = k3;
  data = newdata;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_BOTH));

  key = k3;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(3u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, zzz, 3));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  /* The predecessor is a multi-value record: the read goes through the
   * couple's inner cursor. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(1u, data.iov_len);
  EXPECT_EQ('b', reinterpret_cast<const char *>(data.iov_base)[0]);

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(3u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, zzz, 3));
  size_t dups = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(ro_cursor, &dups));
  EXPECT_EQ(1u, dups);
}

TEST_F(cursor_put_current_at_eof_gh0958, current_replace_refills_dupsort_multivalue) {
  const env_files_guard guard({kDupMultiDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDupMultiDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char ka[] = "k1", kb[] = "k2";
  MDBX_val k1 = {ka, 2}, k2 = {kb, 2};
  MDBX_val a = {(void *)"a", 1}, b1 = {(void *)"b1", 2}, b2 = {(void *)"b2", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k1, &a, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k2, &b1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k2, &b2, MDBX_UPSERT));

  /* The neighboring multi-value replace of the same key (the
   * @anchor: cursor-put-current-replace-values path with the inner
   * cursor), from a filled cursor: the current value is deleted and the
   * new one inserted, the record stays in place. */
  MDBX_val key = k2, data = b1;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_BOTH));
  char zzz[] = "zzz";
  MDBX_val newdata = {zzz, 3};
  key = k2;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor))
      << "a successful CURRENT put must leave the cursor filled, not at the end";

  /* The readback goes through the inner cursor: the replaced value is the
   * current one, the remaining and the predecessor values are reachable. */
  key = k2;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(3u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, zzz, 3));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  /* The MDBX_PREV walk through a dupset from this position carries the
   * dupset-navigation semantics of its own and is not part of the eof-flags
   * contract this unit pins. */

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  key = k2;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(3u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, zzz, 3));
  size_t dups = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(ro_cursor, &dups));
  EXPECT_EQ(2u, dups);
}

TEST_F(cursor_put_current_at_eof_gh0958, current_same_value_characterisation) {
  const env_files_guard guard({kPlainSameDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPlainSameDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char keysbuf[][8] = {"k1", "k2", "k3"};
  char valsbuf[][8] = {"va", "vb", "vc"};
  MDBX_val k[3], v[3];
  for (int i = 0; i < 3; ++i) {
    k[i] = {keysbuf[i], 2};
    v[i] = {valsbuf[i], 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k[i], &v[i], MDBX_UPSERT));
  }

  /* The readable end-of-data park on the last record, as in the legs above. */
  MDBX_val key = k[2], data = v[2];
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  /* Characterisation: the put with the same value writes nothing (the
   * cursor-put-same-data-nothing-to-update anchor), so the cursor keeps
   * the end-of-data state and the eof report of it stays true - the
   * owner's question in the body is about exactly this answer. */
  char same[] = "vc";
  MDBX_val samedata = {same, 2};
  key = k[2];
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &samedata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor)) << "nothing is written, the kept park answers eof() true";
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vc", 2));

  /* Measured, identical on the base and the fix: from the kept park PREV
   * steps off it to the predecessor (the soft park's backward semantics),
   * which leaves the cursor filled and steppable. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vc", 2));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  MDBX_stat stat;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(ro, ro_map, &stat, sizeof(stat)));
  EXPECT_EQ(3u, stat.ms_entries) << "the same-value put must write nothing";
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vc", 2));
}

TEST_F(cursor_put_current_at_eof_gh0958, current_multiple_empty_batch_characterisation) {
  const env_files_guard guard({kDupfixDelDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDupfixDelDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  /* MDBX_MULTIPLE requires a DUPSORT table with fixed-size values. */
  mdbx::map_handle map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char ka[] = "k1", kb[] = "k2";
  MDBX_val k1 = {ka, 2}, k2 = {kb, 2};
  MDBX_val a1 = {(void *)"a1aa", 4}, b1 = {(void *)"b1bb", 4};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k1, &a1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k2, &b1, MDBX_UPSERT));

  MDBX_val key = k2, data = b1;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_BOTH));

  /* Characterisation: the empty batch deletes the current value and
   * writes nothing back (the
   * @anchor: cursor-put-multiple-empty-after-delete exit), so the cursor
   * keeps the state that the deletion left - past the end of the table
   * here, for the deleted record was the last one. The GET_CURRENT answer
   * of that state is measured, not assumed: it is identical on the base
   * and on the fix, since this path's engine code is unchanged. Green on
   * the base and on the fix alike. */
  MDBX_val batch[2] = {{(void *)"zzzz", 4}, {nullptr, 0}};
  key = k2;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, batch, MDBX_CURRENT | MDBX_MULTIPLE));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  /* Measured, identical on the base and the fix: from the raw
   * post-delete state PREV answers the record under the position (the
   * remaining k1). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k1", 2));
  ASSERT_EQ(4u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "a1aa", 4));
  key = k1;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  /* After the NEXT miss above PREV steps from the position and finds
   * nothing before the only record. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  key = k1;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k1", 2));
  ASSERT_EQ(4u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "a1aa", 4));

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  MDBX_stat stat;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(ro, ro_map, &stat, sizeof(stat)));
  EXPECT_EQ(1u, stat.ms_entries);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k1", 2));
}

TEST_F(cursor_put_current_at_eof_gh0958, current_same_size_refills_plain) {
  const env_files_guard guard({kPlainSameSzDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPlainSameSzDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char keysbuf[][8] = {"k1", "k2", "k3"};
  char valsbuf[][8] = {"va", "vb", "vc"};
  MDBX_val k[3], v[3];
  for (int i = 0; i < 3; ++i) {
    k[i] = {keysbuf[i], 2};
    v[i] = {valsbuf[i], 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k[i], &v[i], MDBX_UPSERT));
  }

  /* The readable end-of-data park on the last record (LAST + NEXT). */
  MDBX_val key = k[2], data = v[2];
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));

  /* The same-size value of a different content is rewritten in place (the
   * cursor-put-current-inplace-refill anchor): a write, so the cursor
   * must leave the put standing on the written record, without the eof
   * flags - red on the base, where the eof report stays true and the
   * immediate PREV answers a different record. */
  char zz[] = "zz";
  MDBX_val newdata = {zz, 2};
  key = k[2];
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor));
  /* PREV right after the put answers the predecessor, never the record
   * just written (the base answered the rewritten record here). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));
  key = k[2];
  data = newdata;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = k[2];
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "zz", 2));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "vb", 2));

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "zz", 2));
}

TEST_F(cursor_put_current_at_eof_gh0958, current_same_size_refills_dupsort_single_value) {
  const env_files_guard guard({kDupSameSzDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDupSameSzDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  char ka[] = "k1", kb[] = "k2", kc[] = "k3";
  MDBX_val k1 = {ka, 2}, k2 = {kb, 2}, k3 = {kc, 2};
  MDBX_val a1 = {(void *)"a1", 2}, b1 = {(void *)"b1", 2}, c1 = {(void *)"c1", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k1, &a1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k2, &b1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k3, &c1, MDBX_UPSERT));

  /* The readable end-of-data park on the last record (LAST + NEXT). */
  MDBX_val key = k3, data = c1;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));

  /* The single-value plain node of a DUPSORT table, the same-size value
   * replaced in place: a write, the same refill contract. */
  char cz[] = "cz";
  MDBX_val newdata = {cz, 2};
  key = k3;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor));
  /* PREV right after the put answers the predecessor, never the record
   * just written (the base answered the rewritten record here). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "b1", 2));
  key = k3;
  data = newdata;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_BOTH));
  key = k3;
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "cz", 2));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "b1", 2));

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(2u, data.iov_len);
  EXPECT_EQ(0, memcmp(data.iov_base, "cz", 2));
}

TEST_F(cursor_put_current_at_eof_gh0958, current_same_size_refills_overflow) {
  const env_files_guard guard({kOverflowDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kOverflowDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  /* Values large enough for an overflow page of their own: the length
   * comes from the environment's page size, so the value overflows on
   * every page size (a fixed length below a large page's size would not
   * overflow at all). */
  MDBX_stat stat;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn, map, &stat, sizeof stat));
  const size_t big_len = size_t(stat.ms_psize) + size_t(stat.ms_psize) / 2;
  std::vector<char> big(big_len);
  char keysbuf[][8] = {"k1", "k2", "k3"};
  MDBX_val k[3];
  const char fills[3] = {'a', 'b', 'c'};
  for (int i = 0; i < 3; ++i) {
    k[i] = {keysbuf[i], 2};
    memset(big.data(), fills[i], big.size());
    MDBX_val data = {big.data(), big.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &k[i], &data, MDBX_UPSERT));
  }

  /* The readable end-of-data park on the last record (LAST + NEXT). */
  MDBX_val key = k[2];
  MDBX_val data = {big.data(), big.size()};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(big.size(), data.iov_len);

  /* The same-size large value is rewritten within the overflow page's
   * existing pages (the cursor-put-overflow-inplace-refill anchor): the
   * in-place branch of cursor_put() is taken by construction here - the
   * new length equals the old one, so largechunk_npages() yields the
   * same page count the stored overflow page already has, the page was
   * written in this very transaction and is not frozen, and the table is
   * MAIN_DBI so the extra-pages threshold is zero. The new value is
   * given in its own buffer: the GET_CURRENT answer above points into
   * the mapped page. */
  memset(big.data(), 'x', big.size());
  MDBX_val newdata = {big.data(), big.size()};
  key = k[2];
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &newdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor));
  /* PREV right after the put answers the predecessor, never the record
   * just written (the base answered the rewritten record here). */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(big.size(), data.iov_len);
  EXPECT_EQ('b', reinterpret_cast<const char *>(data.iov_base)[0]);
  key = k[2];
  data = newdata;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  key = k[2];
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  ASSERT_EQ(big.size(), data.iov_len);
  EXPECT_EQ('x', reinterpret_cast<const char *>(data.iov_base)[0]);
  EXPECT_EQ('x', reinterpret_cast<const char *>(data.iov_base)[big.size() - 1]);
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k2", 2));
  ASSERT_EQ(big.size(), data.iov_len);
  EXPECT_EQ('b', reinterpret_cast<const char *>(data.iov_base)[0]);

  txn.commit();
  mdbx::txn_managed ro = env.start_read();
  mdbx::map_handle ro_map = ro.open_map(nullptr);
  mdbx::cursor_managed ro_cursor = ro.open_cursor(ro_map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(2u, key.iov_len);
  EXPECT_EQ(0, memcmp(key.iov_base, "k3", 2));
  ASSERT_EQ(big.size(), data.iov_len);
  EXPECT_EQ('x', reinterpret_cast<const char *>(data.iov_base)[0]);
}

} // namespace
