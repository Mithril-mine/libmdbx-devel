/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but
/// not limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"

#include <cstdio>
#include <cstring>

#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

// Regression tests for https://github.com/Mithril-mine/libmdbx-devel/issues/388
// The issue's scenario: the table holds the key "A" with three multi-values
// next to a big nested-tree key "B" (200 values) and "C"; one cursor deletes
// A's multi-values one by one, re-positioning via MDBX_SET + MDBX_LAST_DUP
// before every delete. The last round's MDBX_SET — with exactly one value
// left in A — used to return MDBX_NOTFOUND (and a fresh cursor's
// MDBX_SET/MDBX_LAST_DUP ended with MDBX_ENODATA), although the key exists
// and is readable via mdbx_get_ex(). The root cause: mdbx_cursor_del() of a
// key's last-but-one multi-value zeroed the caller's MDBX_val key/data
// arguments... which are not arguments of del() at all — actually it
// clobbered the user's MDBX_val through the positioned-output contract of
// the preceding reads; the effect is a silently emptied `key` for the next
// MDBX_SET, i.e. a search for the empty key.

namespace {

const char *const kDb = "issue388.mdbx";

// The database files are owned by env_files_guard (tests/AGENTS.md,
// "Test hygiene & cleanup", `@anchor:tests-agents-md-hygiene`), not by a
// hand-rolled remover: it reports deletion failures (ADD_FAILURE in the
// destructor), removes directory environments and the wide-suffix lck
// companions on unicode Windows builds. Neither an RAII guard nor any other
// in-process cleanup covers a kill by the CTest timeout, whose leftovers went
// red on hygiene-scan (issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/983) - the guard's
// constructor keeps the next run clean in that case.

MDBX_val val_of(const char *s) {
  MDBX_val v{(void *)s, strlen(s)};
  return v;
}

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *k, const char *v) {
  MDBX_val key = val_of(k), data = val_of(v);
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

/* The geometry mirrors the original's set_geometry() exactly (its now/growth
 * upper and the 4096 pagesize included); returns an empty (closed)
 * environment on a failure, so the callers' `handle() != nullptr` checks are
 * the original's nullptr checks. */
mdbx::env_managed open_env() {
  mdbx::env_managed env;
  mdbx_tst_expect_ok(mdbx_tst_rc_of([&] {
                       env = mdbx::env_managed(
                           kDb,
                           mdbx::env_managed::create_parameters()
                               .set_geometry(mdbx::geometry(-1, 1 << 20, 256 << 20, 1 << 20, -1, 4096))
                               .set_file_mode_bits(0644),
                           mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);
                     }),
                     "open_env");
  return env;
}

size_t dupcount(MDBX_txn *txn, MDBX_dbi dbi, const char *k) {
  MDBX_val key = val_of(k), data;
  size_t n = 0;
  const int rc = mdbx_get_ex(txn, dbi, &key, &data, &n);
  EXPECT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_NOTFOUND);
  return (rc == MDBX_SUCCESS) ? n : 0;
}

TEST(dupset_reduce_set_gh0388, reduced_single_value) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env();
  ASSERT_NE(nullptr, env.handle());
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", (MDBX_db_flags_t)(MDBX_CREATE | MDBX_DUPSORT), &dbi), MDBX_SUCCESS);
  char buf[16];
  for (int i = 0; i < 3; ++i) {
    snprintf(buf, sizeof(buf), "%06d", i);
    must_put(txn.handle(), dbi, "A", buf);
  }
  for (int i = 0; i < 200; ++i) {
    snprintf(buf, sizeof(buf), "%06d", i);
    must_put(txn.handle(), dbi, "B", buf);
  }
  for (int i = 0; i < 3; ++i) {
    snprintf(buf, sizeof(buf), "%06d", i);
    must_put(txn.handle(), dbi, "C", buf);
  }
  ASSERT_NO_THROW(txn.commit());

  mdbx::txn_managed txn2 = env.start_write();
  mdbx::cursor_managed cursor = txn2.open_cursor(dbi);
  MDBX_val key = val_of("A"), data;
  for (int round = 1; round <= 3; ++round) {
    /* correct usage: the key must be re-filled before every positioning,
     * since the pointers returned by mdbx_cursor_get() point into the
     * database pages and a delete rewrites them */
    key = val_of("A");
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS)
        << "round " << round << ": MDBX_SET must succeed while the key exists";
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_LAST_DUP), MDBX_SUCCESS) << "round " << round;
    ASSERT_EQ(mdbx_cursor_del(cursor.handle(), (MDBX_put_flags_t)0), MDBX_SUCCESS) << "round " << round;
  }
  EXPECT_EQ(dupcount(txn2.handle(), dbi, "B"), 200u);
  EXPECT_EQ(dupcount(txn2.handle(), dbi, "C"), 3u);
  ASSERT_NO_THROW(txn2.commit());

  /* reopen: the committed state must be intact */
  mdbx::txn_managed txn3 = env.start_read();
  EXPECT_EQ(dupcount(txn3.handle(), dbi, "A"), 0u);
  EXPECT_EQ(dupcount(txn3.handle(), dbi, "B"), 200u);
  EXPECT_EQ(dupcount(txn3.handle(), dbi, "C"), 3u);
  ASSERT_NO_THROW(txn3.abort());
  ASSERT_NO_THROW(env.close());
}

/* The positive half of the issue: after reducing a key to a single value,
 * a fresh cursor must be able to MDBX_SET on the (still existing) key and
 * read its remaining value, incl. MDBX_LAST_DUP. */
TEST(dupset_reduce_set_gh0388, reduced_to_single_value_set_works) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_env();
  ASSERT_NE(nullptr, env.handle());
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), "t", (MDBX_db_flags_t)(MDBX_CREATE | MDBX_DUPSORT), &dbi), MDBX_SUCCESS);
  must_put(txn.handle(), dbi, "A", "a000000");
  must_put(txn.handle(), dbi, "A", "a000001");
  must_put(txn.handle(), dbi, "B", "b1");
  must_put(txn.handle(), dbi, "C", "c1");
  ASSERT_NO_THROW(txn.commit());

  mdbx::txn_managed txn2 = env.start_write();
  mdbx::cursor_managed cursor = txn2.open_cursor(dbi);
  MDBX_val key = val_of("A"), data;
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_LAST_DUP), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_cursor_del(cursor.handle(), (MDBX_put_flags_t)0), MDBX_SUCCESS);
  EXPECT_EQ(dupcount(txn2.handle(), dbi, "A"), 1u);
  ASSERT_NO_THROW(txn2.commit());

  /* a fresh cursor must see and read the reduced key */
  mdbx::txn_managed txn3 = env.start_write();
  EXPECT_EQ(dupcount(txn3.handle(), dbi, "A"), 1u);
  mdbx::cursor_managed cursor3 = txn3.open_cursor(dbi);
  key = val_of("A");
  data = val_of("never");
  EXPECT_EQ(mdbx_cursor_get(cursor3.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS)
      << "MDBX_SET on the existing reduced key";
  EXPECT_EQ(data.iov_len, strlen("a000000"));
  EXPECT_EQ(mdbx_cursor_get(cursor3.handle(), &key, &data, MDBX_LAST_DUP), MDBX_SUCCESS);
  EXPECT_EQ(data.iov_len, strlen("a000000"));
  ASSERT_NO_THROW(txn3.abort());
  ASSERT_NO_THROW(env.close());
}

} // namespace
