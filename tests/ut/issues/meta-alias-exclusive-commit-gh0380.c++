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
#include "../../support/meta-alias-skip.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <cstring>

// The read-write meta alias for https://github.com/Mithril-mine/libmdbx/issues/380: without MDBX_WRITEMAP the commit
// writes the metas through the read-write ALIAS mapping of the meta-pages region (the commit's
// alias arm, the direct ordered stores), with a single idempotent pwrite through fd4meta for the durability. The alias
// exists only under the MDBX_META_RW_ALIAS build option (ON by default), so an option-off build self-skips it.
//
// On Windows the MDBX_EXCLUSIVE mode enforces exclusivity by the persistent per-handle byte-range locks
// of the meta region (the exclusive fastpath, lck-windows.c): a locked region may be written only through
// the lock owner's descriptor, and the old draft-then-commit pwrite was routed accordingly. The mapped
// stores of the alias bypass the byte-range locks entirely - "Locking a region of a file does not prevent
// reading or writing from a mapped file view" (MS Learn, LockFileEx), the sentence the meta-rw-alias
// lemma quotes. This unit proves that the alias-present commit works in the EXCLUSIVE+durable mode
// there: a series of commits rolling through the troika's tails, then the reads, then a close/reopen
// with the data still selectable and readable.
//
// The case is Windows-specific: the persistent meta-region byte-range locks of the exclusive
// fastpath (lck-windows.c) exist there only, so the LOCKS-vs-mapped-writes scenario has no
// POSIX counterpart. The body is `#ifdef _WIN32`-gated and compiles on every platform (the
// mingw syntax check pins it); on the POSIX cells the unit self-skips through GTEST_SKIP() with
// the reason below (tests/AGENTS.md, "Coverage honesty" - a skip must explain itself), and the
// commit protocol itself (either transport) is exercised everywhere by
// nonwritemap-meta-torn-read-gh0710 and meta-undo-fault-injection-gh0882. The ctest registration
// stays on every CXX-capable cell, so the option-off ones show an explicitly-skipped unit rather
// than a silently missing one; the option is ON by default, so the _WIN32 body runs in every
// C++17+ Windows cell (win-gate carries the std17/std23 ones), the option-off cells are named
// in the registry (the linux-gcc-...-cxx-on-alt-options and win-cxx-v145-...-std23-nodbisp ones
// carry -DMDBX_META_RW_ALIAS:BOOL=OFF) and take the #else skip below.

namespace {
constexpr const char *kDbPath = "meta_alias_exclusive_commit_gh0380.mdbx";
} /* namespace */

/* The fixture owns both the file guard and the handle, in this order: TearDown()
 * runs first (gtest calls it before the members are destroyed), closes the
 * environment on every exit path - an ASSERT_* failure included - and only then
 * the guard's destructor removes the database files. The opens mirror the
 * original flags exactly: the directory environment (no NOSUBDIR) with
 * MDBX_EXCLUSIVE - the wrapper's operate_options has the exclusive counterpart
 * - and the durable open names robust_synchronous. */
class meta_alias_exclusive_commit_gh0380 : public ::testing::Test {
protected:
  void TearDown() override {
    if (env.handle()) {
      EXPECT_NO_THROW(env.close());
    }
  }

  mdbx::env_managed env;
  const env_files_guard guard{kDbPath};
};

TEST_F(meta_alias_exclusive_commit_gh0380, exclusive_durable_commit_via_alias) {
  MDBX_TST_TIMEOUT_SKIP();
  MDBX_TST_META_ALIAS_OPTION_SKIP();

#ifdef _WIN32
  constexpr unsigned kCommits = 50;
  const int open_rc = mdbx_tst_rc_of([&] {
    env = mdbx::env_managed(kDbPath,
                            mdbx::env_managed::create_parameters().set_use_subdirectory(true).set_file_mode_bits(0644),
                            mdbx::operate_parameters().write_file_io().robust_synchronous().exclusive(), false);
  });
  if (open_rc != MDBX_SUCCESS)
    FAIL() << "mdbx_env_open: " << mdbx_strerror(open_rc);

  /* The seed transaction opens the table; exactly one writer transaction of a thread may exist
   * at a time (txn_basal_start() refuses a same-thread second writer), so every phase commits
   * (or aborts) before the next transaction begins. */
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  ASSERT_NO_THROW(txn.commit());

  /* a series of commits: each one writes the troika's tail through the alias, and the rotation
   * walks the tail slot through all three meta-pages */
  for (unsigned i = 0; i < kCommits; ++i) {
    txn = env.start_write();
    const uint64_t key = i;
    const uint64_t value = i * 2 + 1;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {const_cast<void *>(static_cast<const void *>(&value)), sizeof(value)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
  }

  /* the readers consume the main read-only mapping, not the alias: everything committed through
   * the alias must be visible and complete there */
  txn = env.start_read();
  for (unsigned i = 0; i < kCommits; ++i) {
    const uint64_t key = i;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k, &v)) << "key " << i;
    const uint64_t expect = i * 2 + 1;
    ASSERT_EQ(sizeof(expect), v.iov_len) << "key " << i;
    ASSERT_EQ(0, memcmp(&expect, v.iov_base, sizeof(expect))) << "key " << i;
  }
  ASSERT_NO_THROW(txn.abort());

  /* the forced steady checkpoint under the same locks: everything is already synced by the
   * durable commits, so MDBX_RESULT_TRUE (nothing to sync) is as good as MDBX_SUCCESS */
  const int sync_rc = mdbx_env_sync(env.handle());
  ASSERT_TRUE(sync_rc == MDBX_SUCCESS || sync_rc == MDBX_RESULT_TRUE) << "mdbx_env_sync: " << sync_rc;
  EXPECT_NO_THROW(env.close());

  /* the reopen selects a valid meta triplet and sees the data */
  const int reopen_rc = mdbx_tst_rc_of([&] {
    env = mdbx::env_managed(kDbPath,
                            mdbx::env_managed::create_parameters().set_use_subdirectory(true).set_file_mode_bits(0644),
                            mdbx::operate_parameters().readonly().exclusive(), false);
  });
  if (reopen_rc != MDBX_SUCCESS)
    FAIL() << "mdbx_env_open (reopen): " << mdbx_strerror(reopen_rc);
  txn = env.start_read();
  for (unsigned i = 0; i < kCommits; i += 7) {
    const uint64_t key = i;
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
    MDBX_val v = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k, &v)) << "key " << i << " after the reopen";
    const uint64_t expect = i * 2 + 1;
    ASSERT_EQ(sizeof(expect), v.iov_len) << "key " << i << " after the reopen";
    ASSERT_EQ(0, memcmp(&expect, v.iov_base, sizeof(expect))) << "key " << i << " after the reopen";
  }
  ASSERT_NO_THROW(txn.abort());
#else
  GTEST_SKIP() << "the _WIN32-gated body (the byte-range-locks-vs-mapped-writes scenario is "
                  "Windows-specific: the persistent meta-region locks of the exclusive fastpath "
                  "exist there only) cannot run here; the alias commit itself is exercised by "
                  "nonwritemap-meta-torn-read-gh0710 and meta-undo-fault-injection-gh0882";
#endif /* _WIN32 */
}
