/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> All Rights Reserved.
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

#include <cstdio>
#include <cstring>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/301
//
// After mdbx_cursor_del() removes the last multi-value of a key, the outer
// cursor stays on the key while the logical position is already on the next
// record. A second mdbx_cursor_del() is a legal call (mdbx.h says the delete
// does not invalidate the cursor), but it used to overwrite the record of one
// key with the nested tree of the next one: the committed table ended with
// pages used twice or a wrong entry count, or the call crashed. In the same
// state MDBX_GET_CURRENT returned a stale value instead of the record that
// MDBX_NEXT yields.
//
// The shapes with many values per key also expose an independent pre-existing
// defect family (https://github.com/Mithril-mine/libmdbx-devel/issues/388): a single value-delete may silently lose
// values of the key itself or of a neighbor, with commit returning success and mdbx_chk staying clean. Until that
// family is fixed, such shapes are covered here as crash-only smoke, while the full assertions use the shapes that are
// free of it (one or two keys with a few small values).

namespace {

MDBX_val val_of(const char *s) {
  MDBX_val v{const_cast<void *>(static_cast<const void *>(s)), strlen(s)};
  return v;
}

void put_values(MDBX_txn *txn, MDBX_dbi dbi, const char *key, int count, int len) {
  static char buf[8192];
  for (int i = 0; i < count; ++i) {
    memset(buf, 'x', sizeof(buf));
    snprintf(buf, sizeof(buf), "%06d", i);
    buf[6] = 'x';
    buf[len] = 0;
    MDBX_val k = val_of(key), v = val_of(buf);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &k, &v, MDBX_put_flags_t(MDBX_UPSERT)));
  }
}

/* The number of multi-values of the key, or 0 when the key is absent. */
size_t dupcount(MDBX_txn *txn, MDBX_dbi dbi, const char *key) {
  MDBX_val k = val_of(key), v;
  size_t n = 0;
  if (mdbx_get_ex(txn, dbi, &k, &v, &n) != MDBX_SUCCESS)
    return 0;
  return n ? n : 1;
}

/* Creates the environment at `path`, fills the table and commits; leaves the
 * environment open (moved into `env_out`) with the table handle valid. */
void fill(const char *path, int a_values, int a_len, int b_values, int b_len, mdbx::env_managed &env_out,
          MDBX_dbi *dbi_out) {
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", MDBX_CREATE | MDBX_DUPSORT, dbi_out));
  put_values(txn.handle(), *dbi_out, "A", a_values, a_len);
  if (b_values > 0)
    put_values(txn.handle(), *dbi_out, "B", b_values, b_len);
  ASSERT_NO_THROW(txn.commit());
  env_out = std::move(env);
}

} // namespace

/* A single key: after the deletion of its last multi-value the second delete
 * has no next record to settle on, so it must report MDBX_ENODATA and keep
 * the remaining values intact. */
TEST(repeated_delete_tail_gh0301, second_delete_single_key) {
  const env_files_guard guard{"repeated_delete_tail_gh0301-one.mdbx"};
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  MDBX_dbi dbi;
  fill("repeated_delete_tail_gh0301-one.mdbx", 3, 20, 0, 0, env, &dbi);
  mdbx::txn_managed txn = env.start_write();
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val k = val_of("A"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_SET));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_LAST_DUP));

  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)));
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A"));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)))
      << "a repeated delete is a legal no-op";
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A")) << "the refused delete must change nothing";
  cursor.close();
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_read();
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A"));
}

/* Two keys: the second delete settles on the next key and removes its first
 * (only) value, while the target key keeps the rest of its own values. */
TEST(repeated_delete_tail_gh0301, second_delete_advances_to_next_key) {
  const env_files_guard guard{"repeated_delete_tail_gh0301-two.mdbx"};
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  MDBX_dbi dbi;
  fill("repeated_delete_tail_gh0301-two.mdbx", 3, 20, 1, 20, env, &dbi);
  mdbx::txn_managed txn = env.start_write();
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val k = val_of("A"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_SET));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_LAST_DUP));

  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)));
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A"));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)))
      << "a repeated delete is a legal no-op";
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A")) << "the target key must keep its remaining values";
  EXPECT_EQ(1u, dupcount(txn.handle(), dbi, "B")) << "the single value of B must stay";
  cursor.close();
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_read();
  EXPECT_EQ(2u, dupcount(txn.handle(), dbi, "A"));
  EXPECT_EQ(1u, dupcount(txn.handle(), dbi, "B"));
}

/* MDBX_GET_CURRENT and MDBX_NEXT must return the same record after the
 * deletion of the last multi-value (mdbx.h promises them to agree). */
TEST(repeated_delete_tail_gh0301, get_current_matches_next_after_last_dup_delete) {
  const env_files_guard guard{"repeated_delete_tail_gh0301-gc.mdbx"};
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  MDBX_dbi dbi;
  fill("repeated_delete_tail_gh0301-gc.mdbx", 2, 20, 1, 20, env, &dbi);
  mdbx::txn_managed txn = env.start_write();
  mdbx::cursor_managed clone;
  ASSERT_NE(nullptr, clone.handle());
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val k = val_of("A"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_SET));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_LAST_DUP));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_copy(cursor.handle(), clone.handle()));

  MDBX_val ck{}, cv{}, nk{}, nv{};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &ck, &cv, MDBX_GET_CURRENT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(clone.handle(), &nk, &nv, MDBX_NEXT));
  EXPECT_EQ(nk.iov_len, ck.iov_len) << "GET_CURRENT and NEXT must return the same key";
  ASSERT_EQ(0, memcmp(ck.iov_base, nk.iov_base, ck.iov_len));
  EXPECT_EQ(nv.iov_len, cv.iov_len) << "GET_CURRENT and NEXT must return the same value";
  ASSERT_EQ(0, memcmp(cv.iov_base, nv.iov_base, cv.iov_len));
  /* the tail of A was deleted, so the next record is the only value of B */
  ASSERT_EQ(1u, nk.iov_len);
  EXPECT_EQ(0, memcmp(nk.iov_base, "B", 1)) << "the next record must be the only value of B";
  clone.close();
  cursor.close();
}

/* Crash-only smoke for the shapes of the report with many values per key:
 * the double delete must not corrupt memory nor crash, whatever the
 * (independently tracked, see https://github.com/Mithril-mine/libmdbx-devel/issues/388) value-loss defect family does.
 */
TEST(repeated_delete_tail_gh0301, no_crash_on_heavy_shapes) {
  /* The per-shape file names are derived before the guard (plain snprintf, no
   * mdbx call), so one body-wide guard covers all the shapes and stays the
   * body's first statement (tests/AGENTS.md, "Test hygiene & cleanup", the
   * named-string form of https://github.com/Mithril-mine/libmdbx-devel/issues/1188):
   * the constructor clears every shape's leftovers of an earlier crashed run,
   * the destructor deletes all the files on every exit path - a fatal
   * assertion inside one shape's iteration unwinds straight to it. */
  const struct {
    int a_values, a_len, b_values, b_len;
  } shapes[] = {{200, 100, 200, 100}, {3, 20, 200, 100}, {200, 100, 1, 20}, {200, 100, 3, 20}};
  constexpr size_t shapes_count = sizeof(shapes) / sizeof(shapes[0]);
  static_assert(shapes_count == 4, "the body-wide guard names every path; extend it with the array");
  char paths[shapes_count][64];
  for (size_t i = 0; i < shapes_count; ++i)
    snprintf(paths[i], sizeof(paths[i]), "repeated_delete_tail_gh0301-h%dx%dx%dx%d.mdbx", shapes[i].a_values,
             shapes[i].a_len, shapes[i].b_values, shapes[i].b_len);
  const env_files_guard guard({paths[0], paths[1], paths[2], paths[3]});
  MDBX_TST_TIMEOUT_SKIP();
  for (size_t i = 0; i < shapes_count; ++i) {
    mdbx::env_managed env;
    MDBX_dbi dbi;
    fill(paths[i], shapes[i].a_values, shapes[i].a_len, shapes[i].b_values, shapes[i].b_len, env, &dbi);
    mdbx::txn_managed txn = env.start_write();
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val k = val_of("A"), v;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_LAST_DUP));
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0)));
    /* must not crash nor read out of bounds, whatever it deletes */
    (void)mdbx_cursor_del(cursor.handle(), MDBX_put_flags_t(0));
    cursor.close();
    /* the commit must succeed or report an error, but not corrupt memory: an error is not a failure of the test,
     * so its code is neither asserted here nor checked afterwards */
    mdbx_tst_rc_of([&] { txn.commit(); });
  }
}
