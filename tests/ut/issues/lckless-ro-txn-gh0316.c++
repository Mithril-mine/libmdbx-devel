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
/// \author Andrea Lanfranchi (https://github.com/AndreaLanfranchi)

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <sys/stat.h>

// Regression tests for https://github.com/Mithril-mine/libmdbx-devel/issues/316
// In without-lck mode a read transaction has no reader slot (txn->ro.slot is
// null). Parking/unparking such a transaction is impossible in principle:
// there is nowhere to store and track the transaction's MVCC snapshot in a
// way visible outside the transaction, and while a write transaction is
// running (in exclusive mode) no read transaction can hold a different
// snapshot, so no ousting can occur. Therefore mdbx_txn_park() and
// mdbx_txn_unpark() must refuse such transactions with MDBX_EPERM instead of
// crashing (the original symptom), and mdbx_env_copy() with
// MDBX_CP_THROTTLE_MVCC silently proceeds without throttling.
//
// The other tests sweep the public API of a read-only transaction in
// without-lck mode (reads, cursor positioning, transaction/env information
// and operations, write refusals, multiple transactions) to pin down the
// deterministic outcomes and guard against slot-related regressions.

namespace {

const std::string kDb = "issue316.mdbx", kLck = kDb + "-lck", kCopy = "issue316-copy.mdbx";

// The database files are owned by env_files_guard (tests/AGENTS.md,
// "Test hygiene & cleanup", `@anchor:tests-agents-md-hygiene`), not by a
// hand-rolled remover: it reports deletion failures (ADD_FAILURE in the
// destructor), removes directory environments and the wide-suffix lck
// companions on unicode Windows builds. Neither an RAII guard nor any other
// in-process cleanup covers a kill by the CTest timeout, whose leftovers went
// red on hygiene-scan (issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/983) - the guard's
// constructor keeps the next run clean in that case. Removing the files the
// without-lck setup left read-by-mode (chmod 0444) deletes fine only while
// the unit is registered on the non-Windows leg of
// tests/ut/issues/CMakeLists.txt: the Windows osal_removefile() is a plain
// DeleteFileW, which does not clear the read-only attribute.

MDBX_val val_of(const char *s) {
  MDBX_val v{(void *)s, strlen(s)};
  return v;
}

int make_withoutlck_ro(mdbx::env_managed &env, mdbx::txn_managed &txn, MDBX_dbi *main_out, MDBX_dbi *dups_out,
                       MDBX_dbi *fixed_out) {
  const auto open_write = [&] {
    env = mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
  };
  int rc = mdbx_tst_rc_of(open_write);
  if (rc != MDBX_SUCCESS)
    /* a failed open leaves `env` empty: the constructor closes the created handle on the way out */
    return rc;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  if (rc == MDBX_SUCCESS)
    rc = mdbx_tst_rc_of([&] { txn = env.start_write(); });
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), "dups", MDBX_CREATE | MDBX_DUPSORT, &dups);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &fixed);
  MDBX_val kv_main[] = {val_of("k1"), val_of("v1"), val_of("k2"), val_of("v2"), val_of("k3"), val_of("v3")};
  MDBX_val k_a = val_of("A"), v_a1 = val_of("a1"), v_a2 = val_of("a2");
  MDBX_val k_b = val_of("B"), v_b1 = val_of("b1");
  char fixed16[16];
  memset(fixed16, 0, sizeof(fixed16));
  const MDBX_val k_f = val_of("f1");
  MDBX_val v_f = {fixed16, sizeof(fixed16)};
  for (int i = 0; rc == MDBX_SUCCESS && i < 3; ++i)
    rc = mdbx_put(txn.handle(), main, &kv_main[i * 2], &kv_main[i * 2 + 1], MDBX_UPSERT);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_put(txn.handle(), dups, &k_a, &v_a1, MDBX_UPSERT);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_put(txn.handle(), dups, &k_a, &v_a2, MDBX_UPSERT);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_put(txn.handle(), dups, &k_b, &v_b1, MDBX_UPSERT);
  memcpy(fixed16, "f00000000000001", 15);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_put(txn.handle(), fixed, &k_f, &v_f, MDBX_UPSERT);
  memcpy(fixed16, "f00000000000002", 15);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_put(txn.handle(), fixed, &k_f, &v_f, MDBX_UPSERT);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_tst_rc_of([&] { txn.commit(); });
  if (rc != MDBX_SUCCESS) {
    /* the transaction may be empty (the begin failed) or already ended (the commit
     * failed): the old calls ignored the codes of this best-effort cleanup, so
     * must their replacements */
    mdbx_tst_rc_of([&] { txn.abort(); });
    mdbx_tst_rc_of([&] { env.close(); });
    return rc;
  }
  /* dispose the write-mode handle: the same handle cannot be re-opened */
  EXPECT_NO_THROW(env.close());

  /* read-only files: the open falls back to without-lck mode, where a read
   * transaction has no reader slot. The read-only open of the database with
   * an unwritable lock file returns MDBX_RESULT_TRUE: the environment falls
   * back to the without-lck mode */
  if (chmod(kLck.c_str(), 0444) != 0 || chmod(kDb.c_str(), 0444) != 0)
    return MDBX_RESULT_TRUE;
  const auto open_withoutlck = [&] {
    env = mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0),
                            mdbx::operate_parameters().set_max_maps(4).readonly().exclusive(), false);
  };
  rc = mdbx_tst_rc_of(open_withoutlck);
  if (rc != MDBX_SUCCESS)
    /* a failed open leaves `env` empty: the constructor closes the created handle on the way out */
    return rc;
  MDBX_envinfo info = {};
  rc = mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info));
  if (rc != MDBX_SUCCESS) {
    mdbx_tst_rc_of([&] { env.close(); });
    return rc;
  }
  if (info.mi_numreaders != INT32_MAX) {
    /* without-lck mode not reached (the lock file is writable, e.g. when
     * running as root) */
    mdbx_tst_rc_of([&] { env.close(); });
    return MDBX_RESULT_TRUE;
  }

  rc = mdbx_tst_rc_of([&] { txn = env.start_read(); });
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), "dups", MDBX_DUPSORT, &dups);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_dbi_open(txn.handle(), "fixed", MDBX_DUPSORT | MDBX_DUPFIXED, &fixed);
  if (rc != MDBX_SUCCESS) {
    mdbx_tst_rc_of([&] { txn.abort(); });
    mdbx_tst_rc_of([&] { env.close(); });
    return rc;
  }
  *main_out = main;
  *dups_out = dups;
  *fixed_out = fixed;
  return MDBX_SUCCESS;
}

/* The predicate for mdbx_cursor_scan(): counts the scanned pairs. */
int scan_count(void *context, MDBX_val *, MDBX_val *, void *) noexcept {
  ++*static_cast<size_t *>(context);
  return MDBX_RESULT_FALSE;
}

/* The core regression: park and unpark must refuse a read transaction
 * without a reader slot, the transaction must stay usable. */
TEST(lckless_ro_txn_gh0316, park_unpark_eperm) {
  const env_files_guard cleanup({kDb.c_str(), kCopy.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  mdbx::txn_managed txn;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  const int setup = make_withoutlck_ro(env, txn, &main, &dups, &fixed);
  if (setup == MDBX_RESULT_TRUE) {
    GTEST_SKIP() << "without-lck mode not reached (the lock file is writable, e.g. when running as root)";
    return;
  }
  ASSERT_EQ(setup, MDBX_SUCCESS);

  EXPECT_EQ(MDBX_EPERM, mdbx_txn_park(txn.handle(), false));
  EXPECT_EQ(0, mdbx_txn_flags(txn.handle()) & MDBX_TXN_PARKED) << "a refused park leaves no parked flag";
  EXPECT_EQ(MDBX_EPERM, mdbx_txn_park(txn.handle(), true)) << "autounpark makes no difference";
  /* nothing was parked (the park above was refused), so the unpark is a
   * quiet no-op success */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_unpark(txn.handle(), false));

  /* the transaction remains fully usable after the refusals */
  MDBX_val key = val_of("k1"), data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v1"));
  EXPECT_EQ(0, mdbx_txn_flags(txn.handle()) & MDBX_TXN_PARKED);
  EXPECT_NO_THROW(txn.commit());
}

/* A throttled copy parks the read transaction internally; in without-lck
 * mode the park is refused and the throttling silently skipped: the copy
 * proceeds and the caller's transaction stays untouched. */
TEST(lckless_ro_txn_gh0316, copy_throttle_mvcc_unthrottled) {
  const env_files_guard cleanup({kDb.c_str(), kCopy.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  mdbx::txn_managed txn;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  const int setup = make_withoutlck_ro(env, txn, &main, &dups, &fixed);
  if (setup == MDBX_RESULT_TRUE) {
    GTEST_SKIP() << "without-lck mode not reached (the lock file is writable, e.g. when running as root)";
    return;
  }
  ASSERT_EQ(setup, MDBX_SUCCESS);

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_copy(env.handle(), kCopy.c_str(), MDBX_CP_THROTTLE_MVCC));
  EXPECT_EQ(0, mdbx_txn_flags(txn.handle()) & MDBX_TXN_PARKED) << "the copy must not park the transaction";

  /* the copy is usable and reflects the snapshot */
  mdbx::env_managed copy_env(kCopy, mdbx::env_managed::create_parameters().set_file_mode_bits(0),
                             mdbx::operate_parameters().readonly(), false);
  mdbx::txn_managed copy_txn = copy_env.start_read();
  MDBX_dbi copy_main = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(copy_txn.handle(), nullptr, MDBX_DB_DEFAULTS, &copy_main));
  MDBX_val key = val_of("k1"), data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(copy_txn.handle(), copy_main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v1"));
}

/* The API sweep for a read-only transaction in without-lck mode: transaction
 * operations, env information/operations and the write refusals. */
TEST(lckless_ro_txn_gh0316, withoutlck_ro_txn_and_env_ops) {
  const env_files_guard cleanup({kDb.c_str(), kCopy.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  mdbx::txn_managed txn;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  const int setup = make_withoutlck_ro(env, txn, &main, &dups, &fixed);
  if (setup == MDBX_RESULT_TRUE) {
    GTEST_SKIP() << "without-lck mode not reached (the lock file is writable, e.g. when running as root)";
    return;
  }
  ASSERT_EQ(setup, MDBX_SUCCESS);

  /* transaction information, with and without the (expensive) reader-table scan */
  MDBX_txn_info tinfo = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_info(txn.handle(), &tinfo, false));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_info(txn.handle(), &tinfo, true));
  EXPECT_NE(0, mdbx_txn_flags(txn.handle()) & MDBX_TXN_RDONLY);

  /* no stale readers could exist in without-lck mode */
  int dead = -1;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_reader_check(env.handle(), &dead));
  EXPECT_EQ(0, dead);

  /* a read-only environment has nothing to sync */
  EXPECT_EQ(MDBX_EACCESS, mdbx_env_sync_ex(env.handle(), true, false));

  /* the env-level information and statistics are available */
  MDBX_envinfo envinfo = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), txn.handle(), &envinfo, sizeof(envinfo)));
  MDBX_stat envstat = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_stat_ex(env.handle(), txn.handle(), &envstat, sizeof(envstat)));

  /* the write-side operations on the read-only environment are refused */
  MDBX_val key = val_of("k1"), data = val_of("x");
  EXPECT_EQ(MDBX_EACCESS, mdbx_put(txn.handle(), main, &key, &data, MDBX_UPSERT));
  EXPECT_EQ(MDBX_EACCESS, mdbx_del(txn.handle(), main, &key, nullptr));
  MDBX_dbi tmp = 0;
  EXPECT_EQ(MDBX_EACCESS, mdbx_dbi_open(txn.handle(), "new", MDBX_CREATE, &tmp));
  EXPECT_EQ(MDBX_EACCESS, mdbx_env_set_flags(env.handle(), MDBX_SAFE_NOSYNC, true));
  EXPECT_NE(MDBX_SUCCESS, mdbx_env_set_geometry(env.handle(), -1, -1, -1, -1, -1, -1));

  /* the read transaction stays usable */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v1"));
}

/* The cursor sweep for a read-only transaction in without-lck mode:
 * positioning over the plain and the dupsort/fixed tables. */
TEST(lckless_ro_txn_gh0316, withoutlck_ro_cursor_ops) {
  const env_files_guard cleanup({kDb.c_str(), kCopy.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  mdbx::txn_managed txn;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  const int setup = make_withoutlck_ro(env, txn, &main, &dups, &fixed);
  if (setup == MDBX_RESULT_TRUE) {
    GTEST_SKIP() << "without-lck mode not reached (the lock file is writable, e.g. when running as root)";
    return;
  }
  ASSERT_EQ(setup, MDBX_SUCCESS);

  /* the plain table: positioning and the traversal. NOTE: the named tables
   * ("dups", "fixed") are stored as records of the main table, so they are
   * visible to the main-table cursor as well */
  const MDBX_val expected_keys[] = {val_of("dups"), val_of("fixed"), val_of("k1"), val_of("k2"), val_of("k3")};
  mdbx::cursor_managed cur = txn.open_cursor(mdbx::map_handle(main));
  MDBX_val key, data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_FIRST));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[0].iov_base, key.iov_len));
  for (int i = 1; i < 5; ++i) {
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_NEXT));
    EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[i].iov_base, key.iov_len)) << "i " << i;
  }
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_NEXT));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_LAST));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[4].iov_base, key.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[3].iov_base, key.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV_NODUP));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[2].iov_base, key.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV_NODUP));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[1].iov_base, key.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV_NODUP));
  EXPECT_EQ(0, memcmp(key.iov_base, expected_keys[0].iov_base, key.iov_len));
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV));

  key = val_of("k2");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_SET));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_GET_CURRENT));
  EXPECT_EQ(0, memcmp(key.iov_base, val_of("k2").iov_base, key.iov_len));
  key = val_of("k2x");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_SET_RANGE));
  EXPECT_EQ(0, memcmp(key.iov_base, val_of("k3").iov_base, key.iov_len));
  key = val_of("zz");
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_SET_RANGE));
  cur.close();

  /* the dupsort table: the dup-operations */
  cur = txn.open_cursor(mdbx::map_handle(dups));
  key = val_of("A");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_SET));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_FIRST_DUP));
  EXPECT_EQ(0, memcmp(data.iov_base, val_of("a1").iov_base, data.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_NEXT_DUP));
  EXPECT_EQ(0, memcmp(data.iov_base, val_of("a2").iov_base, data.iov_len));
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_NEXT_DUP));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_LAST_DUP));
  EXPECT_EQ(0, memcmp(data.iov_base, val_of("a2").iov_base, data.iov_len));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_PREV_DUP));
  EXPECT_EQ(0, memcmp(data.iov_base, val_of("a1").iov_base, data.iov_len));
  key = val_of("A");
  data = val_of("a2");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_GET_BOTH));
  key = val_of("A");
  data = val_of("a1");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_GET_BOTH_RANGE));
  EXPECT_EQ(0, memcmp(data.iov_base, val_of("a1").iov_base, data.iov_len));
  size_t count = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cur.handle(), &count));
  EXPECT_EQ(2u, count);
  size_t scanned = 0;
  EXPECT_EQ(MDBX_RESULT_FALSE, mdbx_cursor_scan(cur.handle(), scan_count, &scanned, MDBX_FIRST, MDBX_NEXT, nullptr));
  /* the scan is through: 2 dups of "A" + 1 dup of "B" */
  EXPECT_EQ(3u, scanned);
  cur.close();

  /* the dupfixed table: the multiple-values batch retrieval (the cursor
   * must be positioned on the key first) */
  cur = txn.open_cursor(mdbx::map_handle(fixed));
  key = val_of("f1");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_SET));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_GET_MULTIPLE));
  EXPECT_EQ(2 * 16u, data.iov_len);
  cur.close();
}

/* Several read-only transactions of the same without-lck environment coexist
 * (no reader slots, no coordination needed), the cursors may be moved between
 * them. */
TEST(lckless_ro_txn_gh0316, withoutlck_ro_multi_txn) {
  const env_files_guard cleanup({kDb.c_str(), kCopy.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  mdbx::txn_managed txn;
  MDBX_dbi main = 0, dups = 0, fixed = 0;
  const int setup = make_withoutlck_ro(env, txn, &main, &dups, &fixed);
  if (setup == MDBX_RESULT_TRUE) {
    GTEST_SKIP() << "without-lck mode not reached (the lock file is writable, e.g. when running as root)";
    return;
  }
  ASSERT_EQ(setup, MDBX_SUCCESS);

  mdbx::txn_managed txn2 = env.start_read();

  /* both transactions read the same data */
  MDBX_val key = val_of("k2"), data;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v2"));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn2.handle(), main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v2"));

  /* a cursor may be bound/renewed to the other transaction */
  mdbx::cursor_managed cur = txn.open_cursor(mdbx::map_handle(main));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_bind(txn2.handle(), cur.handle(), main));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_FIRST));
  EXPECT_EQ(0, memcmp(key.iov_base, val_of("dups").iov_base, key.iov_len))
      << "the first record of the main table is the named-table record";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_renew(txn.handle(), cur.handle()));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cur.handle(), &key, &data, MDBX_FIRST));
  EXPECT_EQ(0, memcmp(key.iov_base, val_of("dups").iov_base, key.iov_len));

  /* a copy of the cursor: its constructor creates it and reports MDBX_ENOMEM by throwing */
  mdbx::cursor_managed copy;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_copy(cur.handle(), copy.handle()));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(copy.handle(), &key, &data, MDBX_FIRST));
  EXPECT_EQ(0, memcmp(key.iov_base, val_of("dups").iov_base, key.iov_len));
  copy.close();

  /* aborting one transaction does not affect the other */
  cur.close();
  ASSERT_NO_THROW(txn.abort());
  key = val_of("k2");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn2.handle(), main, &key, &data));
  EXPECT_EQ(data.iov_len, strlen("v2"));
}
} // namespace
