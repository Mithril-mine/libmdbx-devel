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
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/710
//
// Without MDBX_WRITEMAP the commit writes the meta-page with pwrite() calls, and the readers see
// that page through the file mapping while the kernel copies it. The copy does not order its bytes:
// the kernel copies with fast-string operations (rep movsb on the CPUs with ERMS), whose stores may
// become visible out of address order on any architecture, TSO included (Intel SDM Vol. 3A,
// "Fast-String Operation and Out-of-Order Stores"). A reader could take the new txnid pair with the
// old tree roots as a valid snapshot (constmeta_txnid() requires only a == b), then the writer
// reclaims the pages it still walks, and mdbx_get() returns MDBX_CORRUPTED. With MDBX_WRITEMAP the
// meta update goes through meta_update_begin()/meta_update_end() and has no such pwrite copy; the
// durability mode does not shield the readers: the reporter of the second issue observed a failure
// (MDBX_BAD_TXN) in the default durable mode through a Rust binding, though the attribution of that
// particular failure to this tearing is not proven. The fix of the original issue wrote the meta in
// two steps on the non-TSO architectures only; https://github.com/Mithril-mine/libmdbx/issues/380
// showed the same tearing on the TSO CPUs and the fix is extended to every architecture: the
// draft-then-commit write of dxb_pwrite_meta_draft_then_commit() was the fix's first step, and the
// read-write meta alias replaced it under the MDBX_META_RW_ALIAS build option - the meta is then
// committed by the direct ordered stores through the alias of the meta pages (the L6 protocol of
// meta_update_begin/-end), with a single idempotent pwrite through fd4meta for the durability only.
// The option-off builds (non-default) commit by the restored two-write pwrite protocol of the
// draft-with-zeroed-pair → identity shape; both transports protect the readers by making every intermediate state
// unselectable, so this unit runs on all cells and pins the reader safety under whichever transport
// the build carries.

namespace {

constexpr const char *const kDbPath = "nonwritemap_meta_torn_read_gh0710.mdbx";
constexpr unsigned kReaders = 11;
constexpr unsigned kWriters = 2;
constexpr uint64_t kKeys = 100000;
constexpr int kWindows = 10;
constexpr int kWindowSeconds = 2;

struct shared_state {
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> corrupted{0};
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> reads{0};
  std::atomic<uint64_t> writes{0};
  MDBX_env *env = nullptr;
  MDBX_dbi dbi;
};

/* Thread functions: the transactions stay raw C calls over `st->env`, nothing may throw here. */
void reader_loop(shared_state *st, unsigned seed) {
  std::minstd_rand rnd(seed);
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS) {
      /* the tearing may show as any reader-side error, not only as MDBX_CORRUPTED */
      st->failures.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    uint64_t i = rnd() % kKeys;
    MDBX_val key = {&i, sizeof(i)};
    MDBX_val value;
    const int rc = mdbx_get(txn, st->dbi, &key, &value);
    if (rc == MDBX_CORRUPTED)
      st->corrupted.fetch_add(1, std::memory_order_relaxed);
    else if (rc == MDBX_SUCCESS)
      st->reads.fetch_add(1, std::memory_order_relaxed);
    else
      /* any other non-success is a failure too, MDBX_NOTFOUND included: no writer of this
       * choreography deletes a key, so this cannot fire today - and must stay a failure, not a
       * silently tolerated result, if a writer loop ever starts deleting */
      st->failures.fetch_add(1, std::memory_order_relaxed);
    mdbx_txn_abort(txn);
  }
}

/* A thread function as well: raw C calls, nothing may throw here. */
void writer_loop(shared_state *st, unsigned seed) {
  std::minstd_rand rnd(seed);
  uint64_t i = rnd() % kKeys;
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(st->env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
      continue;
    MDBX_val key = {&i, sizeof(i)};
    /* the value must change on every commit: a re-put of the same key/value
     * changes nothing on the b-tree, and without the page churn the torn
     * meta-page read cannot reproduce (see the issue's follow-up by
     * @Zabrane: 0.93M real commits vs 11.8M no-op ones in the same window) */
    uint64_t v = i + 1 + st->writes.load(std::memory_order_relaxed);
    MDBX_val value = {&v, sizeof(v)};
    if (mdbx_put(txn, st->dbi, &key, &value, MDBX_UPSERT) == MDBX_SUCCESS && mdbx_txn_commit(txn) == MDBX_SUCCESS) {
      st->writes.fetch_add(1, std::memory_order_relaxed);
      i = (i + 1) % kKeys;
    } else {
      mdbx_txn_abort(txn);
    }
  }
}

} /* namespace */

TEST(nonwritemap_meta_torn_read_gh0710, readers_survive_concurrent_commits) {
  MDBX_TST_TIMEOUT_SKIP();

  const env_files_guard guard({kDbPath});
  /* No custom geometry: the default one grows as the 100K-key seed and the churn need, and a
   * hand-set size upper would be a constant the 32-bit legs cannot fit into their envelope
   * (on win32 a 1 GiB upper failed the open with MDBX_TOO_LARGE). */
  mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_use_subdirectory().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().whole_fragile(), false);

  MDBX_dbi dbi;
  {
    mdbx::txn_managed seed_txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(seed_txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
    for (uint64_t i = 0; i < kKeys; ++i) {
      MDBX_val key = {&i, sizeof(i)};
      MDBX_val value = {&i, sizeof(i)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(seed_txn.handle(), dbi, &key, &value, MDBX_UPSERT));
    }
    ASSERT_NO_THROW(seed_txn.commit());
  }

  shared_state st;
  st.env = env.handle();
  st.dbi = dbi;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kWindows * kWindowSeconds);
  std::thread threads[kReaders + kWriters];
  for (unsigned r = 0; r < kReaders; ++r)
    threads[r] = std::thread(reader_loop, &st, 42u + r);
  for (unsigned w = 0; w < kWriters; ++w)
    threads[kReaders + w] = std::thread(writer_loop, &st, 1042u + w);
  mdbx_tst::thread_releaser releaser(threads, st.stop);
  while (std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  /* the explicit call makes the counters final before the checks; the destructor repeats it as a no-op */
  releaser.release_and_join();

  /* the torn meta-page read is impossible once the meta is committed by the ordered L6 stores
   * through the read-write alias, so the corruption count must stay zero regardless of how many
   * commits the bounded window allowed; the non-zero read/write counts prove the choreography
   * actually ran */
  std::cout << "[ gh0710 ] reads " << st.reads.load() << ", writes " << st.writes.load() << ", failures "
            << st.failures.load() << ", MDBX_CORRUPTED " << st.corrupted.load() << std::endl;
  EXPECT_GT(st.reads.load(), 0u) << "the reader choreography must actually run";
  EXPECT_GT(st.writes.load(), 0u) << "the writer choreography must actually run";
  EXPECT_EQ(st.failures.load(), 0u) << "reads " << st.reads.load() << ", writes " << st.writes.load()
                                    << ": a reader-side operation failed against a live environment";
  EXPECT_EQ(st.corrupted.load(), 0u) << "reads " << st.reads.load() << ", writes " << st.writes.load()
                                     << ": the meta-page was accepted with the new txnids and the old trees";
}
