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

#include <cstring>

namespace {

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/691
//
// The end-of-data park with the hard eof flag - the cursor-mechanics document's
// Xb class: mdbx_cursor_eof() answers true while the cursor physically stands
// on the table's last record (left there by the deletion of the record after
// it, or of the last key's whole dupset). The owner's contract: from such a
// park all three record-scoped operations refuse -
// mdbx_cursor_get(MDBX_GET_CURRENT) with MDBX_NOTFOUND,
// mdbx_cursor_put(MDBX_CURRENT) with MDBX_NOTFOUND (it follows the same
// internal GET_CURRENT, `@anchor:cursor-ops-eof-hard-notfound`), and
// mdbx_cursor_del() with MDBX_ENODATA - leaving the park unchanged, so the
// record stays reachable by MDBX_PREV and the table untouched. The park after
// a seek miss past the end (Xa) refused already; the eof-soft park on the last
// record (the document's E, after MDBX_LAST + MDBX_NEXT) stays readable and
// CRUD-capable, which the last leg pins as the control.
//
// On the base GET_CURRENT from the del park answered the last record and
// consumed the park (the anchor `@anchor:cursor-ops-get-current-node-read`),
// so the put with the same data succeeded without writing and the put with
// other data silently replaced the last record - the asymmetry the issue is
// about.

class z2_crud_refuse_gh0691 : public ::testing::Test {
protected:
  static constexpr const char *kPlainDb = "issue691-plain.mdbx";
  static constexpr const char *kDupDb = "issue691-dupsort.mdbx";
  static constexpr const char *kControlDb = "issue691-control.mdbx";

  static MDBX_val val(const char *s) { return {const_cast<char *>(s), std::strlen(s)}; }
  static bool eq(const MDBX_val &v, const char *s) {
    return v.iov_len == std::strlen(s) && std::memcmp(v.iov_base, s, v.iov_len) == 0;
  }
  static void put_kv(mdbx::txn_managed &txn, mdbx::map_handle map, const char *k, const char *v) {
    MDBX_val kk = val(k), vv = val(v);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, map, &kk, &vv, MDBX_UPSERT));
  }
  static uint64_t entries(mdbx::txn_managed &txn, mdbx::map_handle map) {
    MDBX_stat st;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn, map, &st, sizeof(st)));
    return st.ms_entries;
  }
};

/* The del park on a plain table: the last record deleted, the cursor parked on
 * the new last one with eof() true. All three CURRENT operations refuse, the
 * park survives them, and PREV re-enters the record. */
TEST_F(z2_crud_refuse_gh0691, plain_last_record_park_refuses_current) {
  const env_files_guard guard({kPlainDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPlainDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  for (const char *k : {"k1", "k2", "k3", "k4", "k5"})
    ASSERT_NO_FATAL_FAILURE(put_kv(txn, map, k, k));

  /* The park: position on the last record and delete it - the cursor stays
   * physically on the record that is the last one now (k4), with eof() true. */
  MDBX_val key = val("k5"), data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor, MDBX_CURRENT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  /* GET_CURRENT refuses, with and without the value argument. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT))
      << "GET_CURRENT from the past-the-end park must refuse";
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, nullptr, MDBX_GET_CURRENT))
      << "the key-only read refuses the same way";
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor)) << "a refused read changes no state";

  /* put(MDBX_CURRENT) refuses - both the same-data form that wrote nothing on
   * the base and the other-data form that replaced the record there. */
  key = val("k4");
  MDBX_val samedata = val("k4");
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_put(cursor, &key, &samedata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor)) << "a refused put changes no state";
  char replaced[] = "zz";
  MDBX_val otherdata = {replaced, 2};
  key = val("k4");
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_put(cursor, &key, &otherdata, MDBX_CURRENT))
      << "put(MDBX_CURRENT) from the past-the-end park must refuse, not replace the last record";
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  /* del refuses as before. */
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_del(cursor, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  /* The park survived the refusals: the record under the position is still
   * reachable by PREV, with its original value. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  EXPECT_TRUE(eq(key, "k4")) << "PREV from the park re-enters the last record";
  EXPECT_TRUE(eq(data, "k4")) << "the last record's value is unchanged";

  /* The table is unchanged: four records, the last one with its value. */
  EXPECT_EQ(4u, entries(txn, map));
  mdbx::cursor_managed reader = txn.open_cursor(map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(reader, &key, &data, MDBX_LAST));
  EXPECT_TRUE(eq(key, "k4")) << "the last record's key is unchanged";
  EXPECT_TRUE(eq(data, "k4")) << "the last record's value is unchanged";

  ASSERT_NO_THROW(txn.commit());
}

/* The same park class on a DUPSORT table: the last key's whole dupset deleted
 * with MDBX_ALLDUPS, the cursor parked on the new last key. */
TEST_F(z2_crud_refuse_gh0691, dupsort_last_record_park_refuses_current) {
  const env_files_guard guard({kDupDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDupDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  for (const char *k : {"k1", "k2", "k3", "k4"})
    ASSERT_NO_FATAL_FAILURE(put_kv(txn, map, k, k));
  ASSERT_NO_FATAL_FAILURE(put_kv(txn, map, "k5", "v5a"));
  ASSERT_NO_FATAL_FAILURE(put_kv(txn, map, "k5", "v5b"));

  /* The park: delete the last key's whole dupset. */
  MDBX_val key = val("k5"), data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_SET));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor, MDBX_ALLDUPS));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT))
      << "GET_CURRENT from the past-the-end park must refuse";
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  key = val("k4");
  MDBX_val otherdata = val("zz");
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_put(cursor, &key, &otherdata, MDBX_CURRENT))
      << "put(MDBX_CURRENT) from the past-the-end park must refuse, not replace the last record";
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_del(cursor, MDBX_CURRENT));
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_del(cursor, MDBX_ALLDUPS));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));

  /* The park survived the refusals: PREV re-enters the last record. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_PREV));
  EXPECT_TRUE(eq(key, "k4")) << "PREV from the park re-enters the last record";
  EXPECT_TRUE(eq(data, "k4")) << "the last record's value is unchanged";

  /* The table is unchanged: four keys, the last one with its single value. */
  EXPECT_EQ(4u, entries(txn, map));
  mdbx::cursor_managed reader = txn.open_cursor(map);
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(reader, &key, &data, MDBX_LAST));
  EXPECT_TRUE(eq(key, "k4"));
  EXPECT_TRUE(eq(data, "k4"));

  ASSERT_NO_THROW(txn.commit());
}

/* The controls: the seek-miss park refused before this issue, and the
 * eof-soft park on the last record (after MDBX_LAST + MDBX_NEXT) stays
 * readable and CRUD-capable. */
TEST_F(z2_crud_refuse_gh0691, seek_miss_refuses_and_eof_soft_stays_usable) {
  const env_files_guard guard({kControlDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kControlDb, mdbx::create_parameters(), mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  for (const char *k : {"k1", "k2", "k3", "k4"})
    ASSERT_NO_FATAL_FAILURE(put_kv(txn, map, k, k));

  /* The seek-miss park: GET_CURRENT, put(MDBX_CURRENT) and del refuse. */
  MDBX_val key = val("k99"), data = {nullptr, 0};
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_SET_RANGE));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  key = {nullptr, 0};
  data = {nullptr, 0};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  key = val("k4");
  char replaced[] = "zz";
  MDBX_val otherdata = {replaced, 2};
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_put(cursor, &key, &otherdata, MDBX_CURRENT));
  EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_del(cursor, MDBX_CURRENT));

  /* The eof-soft park on the last record: readable, replaceable, deletable. */
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_LAST));
  ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT));
  ASSERT_EQ(MDBX_RESULT_TRUE, mdbx_cursor_eof(cursor));
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT))
      << "the eof-soft park on the last record stays readable";
  EXPECT_TRUE(eq(key, "k4"));
  key = val("k4");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cursor, &key, &otherdata, MDBX_CURRENT))
      << "the eof-soft park on the last record stays CRUD-capable";
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_eof(cursor)) << "a writing put leaves the park";
  key = {nullptr, 0};
  data = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_CURRENT));
  EXPECT_TRUE(eq(data, "zz"));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor, MDBX_CURRENT));
  EXPECT_EQ(3u, entries(txn, map));

  ASSERT_NO_THROW(txn.commit());
}

} // namespace
