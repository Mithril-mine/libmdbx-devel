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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/710
//
// Without MDBX_WRITEMAP the commit writes the meta-page with a single pwrite() of the whole image,
// whose txnid_a and txnid_b both already hold the new txnid. Readers see that page through the file
// mapping while the kernel copies it, and the copy does not order its bytes: a reader could take the
// new txnid pair with the old tree roots as a valid snapshot (constmeta_txnid() requires only
// a == b), then the writer reclaims the pages it still walks, and mdbx_get() returns MDBX_CORRUPTED.
// The failure shows on the relaxed-memory-order architectures (issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/710: 4 of 30 two-second runs on Apple M4 arm64) and never with
// MDBX_WRITEMAP or MDBX_SYNC_DURABLE. The fix writes the meta in two steps on the non-TSO architectures - the image
// with txnid_b zeroed keeps the meta invalid while it changes, then txnid_b alone - the same order
// meta_update_begin()/meta_update_end() keep for MDBX_WRITEMAP.

namespace {

constexpr const char *const kDbPath = "nonwritemap_meta_torn_read_gh0710.mdbx";
constexpr unsigned kReaders = 11;
constexpr unsigned kWriters = 2;
constexpr uint64_t kKeys = 100000;
constexpr int kWindows = 10;
constexpr int kWindowSeconds = 2;

/* The runtime gate: the torn meta-page read cannot reproduce on the hosts with the TSO memory
 * model, where the single-step write is kept. The ARCH_TSO= item of mdbx_build.options carries
 * "1"/"0" or "AUTO=1"/"AUTO=0" (see MDBX_ARCH_TSO_CONFIG). */
bool build_arch_tso() {
  const char *const found = std::strstr(mdbx_build.options, "ARCH_TSO=");
  if (!found)
    return false; /* the option is not reported: assume the TSO default */
  const char *value = found + 9;
  if (std::strncmp(value, "AUTO=", 5) == 0)
    value += 5;
  return value[0] == '1';
}

struct shared_state {
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> corrupted{0};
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
    if (mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS)
      continue;
    uint64_t i = rnd() % kKeys;
    MDBX_val key = {&i, sizeof(i)};
    MDBX_val value;
    const int rc = mdbx_get(txn, st->dbi, &key, &value);
    if (rc == MDBX_CORRUPTED)
      st->corrupted.fetch_add(1, std::memory_order_relaxed);
    else if (rc == MDBX_SUCCESS)
      st->reads.fetch_add(1, std::memory_order_relaxed);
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
  if (build_arch_tso())
    GTEST_SKIP() << "the host has the TSO memory model (or the ARCH_TSO= build-option is not "
                    "reported): the torn meta-page read cannot reproduce";
  MDBX_TST_TIMEOUT_SKIP();

  const env_files_guard guard({kDbPath});
  mdbx::env_managed env(kDbPath,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry().set_size_upper(static_cast<intptr_t>(1) << 30))
                            .set_use_subdirectory()
                            .set_file_mode_bits(0644),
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
  std::vector<std::thread> threads;
  threads.reserve(kReaders + kWriters);
  for (unsigned r = 0; r < kReaders; ++r)
    threads.emplace_back(reader_loop, &st, 42u + r);
  for (unsigned w = 0; w < kWriters; ++w)
    threads.emplace_back(writer_loop, &st, 1042u + w);
  while (std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  st.stop.store(true, std::memory_order_relaxed);
  for (auto &t : threads)
    t.join();

  /* the torn meta-page read is impossible once the meta is written in two steps, so the corruption
   * count must stay zero regardless of how many commits the bounded window allowed */
  std::cout << "[ gh0710 ] reads " << st.reads.load() << ", writes " << st.writes.load() << ", MDBX_CORRUPTED "
            << st.corrupted.load() << std::endl;
  EXPECT_EQ(st.corrupted.load(), 0u) << "reads " << st.reads.load() << ", writes " << st.writes.load()
                                     << ": the meta-page was accepted with the new txnids and the old trees";
}
