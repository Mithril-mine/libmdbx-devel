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

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/85
// mdbx_cursor_scroll() and mdbx_cursor_distance() passed the unsigned
// `deepness` straight into the `int level` parameter of the per-level helpers.
// A value above INT_MAX (e.g. UINT_MAX, the natural way to say "unlimited")
// became a negative level, the cursor stack top was set to -1 and pg[-1]/ki[-1]
// were read/written out of bounds. mdbx_cursor_distribute() already clamps; the
// siblings must clamp the same way.

static void remove_db(const char *path) {
  try {
    mdbx::env::remove(path);
  } catch (const mdbx::error &) {
    /* the test database is not required to exist beforehand */
  }
}

/* Returns an empty (closed) environment on any failure, so the caller's
 * `handle() != nullptr` check is the original's nullptr check. */
static mdbx::env_managed open_env(const char *path, MDBX_dbi *dbi_out) {
  mdbx::env_managed env;
  if (mdbx_tst_rc_of([&] {
        env = mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                                mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
      }) != MDBX_SUCCESS)
    return env;
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return env;
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn.handle(), "multi", MDBX_DUPSORT | MDBX_CREATE, &dbi) != MDBX_SUCCESS)
    /* the transaction aborts and the environment closes on the scope exit,
     * as the original's unchecked calls did */
    return env;
  for (int i = 0; i < 16; ++i) {
    char kb[16], vb[16];
    const int kn = snprintf(kb, sizeof kb, "key%02d", i);
    const int vn = snprintf(vb, sizeof vb, "val%02d", i);
    MDBX_val key = {kb, (size_t)kn};
    MDBX_val val = {vb, (size_t)vn};
    if (mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT) != MDBX_SUCCESS)
      return env;
  }
  if (mdbx_tst_rc_of([&] { txn.commit(); }) != MDBX_SUCCESS)
    return env; /* a failed commit has consumed the transaction */
  *dbi_out = dbi;
  return env;
}

TEST(deepness_clamp_gh0085, scroll_with_unlimited_deepness_is_safe) {
  const env_files_guard guard({"issue85.mdbx", "issue85b.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue85.mdbx";
  remove_db(testdb);
  MDBX_dbi dbi = 0;
  mdbx::env_managed env = open_env(testdb, &dbi);
  ASSERT_NE(nullptr, env.handle());

  mdbx::txn_managed txn = env.start_read();
  mdbx::cursor_managed mc = txn.open_cursor(dbi);

  MDBX_val key = {}, data = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST));
  /* deepness above INT_MAX used to underflow to level -1 and index pg[-1] */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_scroll(mc.handle(), 1, UINT_MAX))
      << "scrolling forward with deepness=UINT_MAX must not corrupt the cursor";

  /* and the reversed direction */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_scroll(mc.handle(), -1, UINT_MAX))
      << "scrolling backward with deepness=UINT_MAX must not corrupt the cursor";

  ASSERT_NO_THROW(mc.close());
  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

TEST(deepness_clamp_gh0085, distance_with_unlimited_deepness_is_safe) {
  const env_files_guard guard({"issue85.mdbx", "issue85b.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const testdb = "issue85b.mdbx";
  remove_db(testdb);
  MDBX_dbi dbi = 0;
  mdbx::env_managed env = open_env(testdb, &dbi);
  ASSERT_NE(nullptr, env.handle());

  mdbx::txn_managed txn = env.start_read();
  mdbx::cursor_managed begin = txn.open_cursor(dbi);
  mdbx::cursor_managed end = txn.open_cursor(dbi);

  MDBX_val key = {}, data = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.handle(), &key, &data, MDBX_FIRST));
  MDBX_val last_key = {const_cast<char *>("key15"), 5};
  MDBX_val last_data = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.handle(), &last_key, &last_data, MDBX_SET));

  intptr_t distance = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_distance(begin.handle(), end.handle(), &distance, UINT_MAX))
      << "cursor_distance() with deepness=UINT_MAX must not corrupt the cursor";
  EXPECT_GT(distance, 0);

  ASSERT_NO_THROW(begin.close());
  ASSERT_NO_THROW(end.close());
  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(env.close());
  remove_db(testdb);
}

} // namespace
