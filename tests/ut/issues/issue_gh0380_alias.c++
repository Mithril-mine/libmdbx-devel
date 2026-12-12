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

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <cstring>

// The phase B of https://github.com/Mithril-mine/libmdbx/issues/380: without MDBX_WRITEMAP the commit
// writes the metas through the read-write ALIAS mapping of the meta-pages region (dxb_alias_meta_commit(),
// the direct ordered stores), with a single idempotent pwrite through fd4meta for the durability.
//
// On Windows the MDBX_EXCLUSIVE mode enforces exclusivity by the persistent per-handle byte-range locks
// of the meta region (the exclusive fastpath, lck-windows.c): a locked region may be written only through
// the lock owner's descriptor, and the old draft-then-commit pwrite was routed accordingly. The mapped
// stores of the alias bypass the byte-range locks entirely - "Locking a region of a file does not prevent
// reading or writing from a mapped file view" and, per the second-handle rule, the alias is exactly the
// access "through this second handle" that stays permitted (MS Learn, LockFileEx). This unit proves that
// the alias-present commit works in the EXCLUSIVE+durable mode there: a series of commits rolling through
// the troika's tails, then the reads, then a close/reopen with the data still selectable and readable.
//
// The case is Windows-specific (the persistent meta-region byte-range locks exist there only), so the
// body is _WIN32-gated and the other platforms skip with the reason (tests/AGENTS.md, "Coverage honesty"):
// the alias commit itself is exercised by nonwritemap-meta-torn-read-gh0710 and
// meta-undo-fault-injection-gh0882 on every platform. The body still compiles for POSIX.

namespace {
constexpr const char *kDbPath = "meta_alias_exclusive_commit_gh0380.mdbx";
} /* namespace */

/* MDBX_EXCLUSIVE has no counterpart among the C++ wrapper's create/operate parameters, so this
 * unit drives the raw C API (tests/AGENTS.md, "Hygiene and handles"): the handle lives in the
 * fixture and its TearDown() closes it on every exit path, ASSERT_* included - gtest runs the
 * fixture's TearDown() before reporting a failed ASSERT. The files are removed by the guard. */
class meta_alias_exclusive_commit_gh0380 : public ::testing::Test {
protected:
  void TearDown() override {
    if (env) {
      EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
      env = nullptr;
    }
  }

  MDBX_env *env = nullptr;
};

TEST_F(meta_alias_exclusive_commit_gh0380, exclusive_durable_commit_via_alias) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});

#ifdef _WIN32
  constexpr unsigned kCommits = 50;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  const int open_rc = mdbx_env_open(env, kDbPath, MDBX_EXCLUSIVE, 0644);
  if (open_rc != MDBX_SUCCESS)
    FAIL() << "mdbx_env_open: " << mdbx_strerror(open_rc);

  /* The seed transaction opens the table; exactly one writer transaction of a thread may exist
   * at a time (txn_basal_start() refuses a same-thread second writer), so every phase commits
   * (or aborts) before the next transaction begins. */
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));

  /* a series of commits: each one writes the troika's tail through the alias, and the rotation
   * walks the tail slot through all three meta-pages */
  for (unsigned i = 0; i < kCommits; ++i) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
    const uint64_t key = i;
    const uint64_t value = i * 2 + 1;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {const_cast<void *>(static_cast<const void *>(&value)), sizeof(value)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }

  /* the readers consume the main read-only mapping, not the alias: everything committed through
   * the alias must be visible and complete there */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  for (unsigned i = 0; i < kCommits; ++i) {
    const uint64_t key = i;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn, dbi, &k, &v)) << "key " << i;
    const uint64_t expect = i * 2 + 1;
    ASSERT_EQ(sizeof(expect), v.iov_len) << "key " << i;
    ASSERT_EQ(0, memcmp(&expect, v.iov_base, sizeof(expect))) << "key " << i;
  }
  mdbx_txn_abort(txn);

  /* the forced steady checkpoint under the same locks */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_sync(env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
  env = nullptr;

  /* the reopen selects a valid meta triplet and sees the data */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  const int reopen_rc = mdbx_env_open(env, kDbPath, MDBX_EXCLUSIVE | MDBX_RDONLY, 0644);
  if (reopen_rc != MDBX_SUCCESS)
    FAIL() << "mdbx_env_open (reopen): " << mdbx_strerror(reopen_rc);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  for (unsigned i = 0; i < kCommits; i += 7) {
    const uint64_t key = i;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn, dbi, &k, &v)) << "key " << i << " after the reopen";
    const uint64_t expect = i * 2 + 1;
    ASSERT_EQ(sizeof(expect), v.iov_len) << "key " << i << " after the reopen";
    ASSERT_EQ(0, memcmp(&expect, v.iov_base, sizeof(expect))) << "key " << i << " after the reopen";
  }
  mdbx_txn_abort(txn);
#else
  GTEST_SKIP() << "the byte-range-locks-vs-mapped-writes case is Windows-specific (the persistent "
                  "meta-region locks of the exclusive fastpath exist there only): covered by the win "
                  "cells; the alias commit itself is exercised by nonwritemap-meta-torn-read-gh0710 "
                  "and meta-undo-fault-injection-gh0882 on every platform";
#endif /* _WIN32 */
}
