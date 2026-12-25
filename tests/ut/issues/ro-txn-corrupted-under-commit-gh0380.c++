/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx engine sources does NOT apply to this file.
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
#include "../test-env.h++"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx/issues/380
//
// On the CPUs whose kernel copies pwrite() with fast-string operations (rep movsb of the ERMS
// CPUs without FSRM), the stores within one copy may become visible out of address order (Intel
// SDM Vol. 3A, "Fast-String Operation and Out-of-Order Stores"): an mmap reader could take the
// new txnid pair of the meta page being rewritten with the old tree descriptors, then the writer
// reclaims the pages of that old tree, and mdbx_get() fails with MDBX_CORRUPTED ("invalid page'
// txnid for parent-page' txnid" — the failed transaction's own id equals the page's txnid, and
// the parent's is three commits older, the three-meta-page rotation). The fix writes the meta
// without MDBX_WRITEMAP through the read-write ALIAS mapping of the meta-pages region
// (the commit's alias arm, the direct ordered stores) on all architectures: the identity is
// erased first (both halves of the txnid pair), the complete image follows, and the release-store
// of txnid_b commits it for the readers; a single idempotent pwrite through fd4meta carries the
// durability. A reader consumes a meta only through the troika selection, which takes
// the greatest valid txnid: the page being updated is the troika's tail, so while its pair reads the
// previous values no reader can select it whatever field mixture is visible, the zeroed pair makes
// the meta read the zero txnid below MIN_TXNID (and a half-zeroed pair reads txnid_a != txnid_b),
// and the pair reads the new values only on the already-complete image.
//
// The choreography is the reporter's, converted from the issue's repro program: a fresh environment per
// round (MDBX_UTTERLY_NOSYNC | MDBX_NOSTICKYTHREADS, no MDBX_WRITEMAP), 200 write transactions per round
// overwriting one key, each begun and committed on a helper thread with mdbx_put() called from the main
// thread (the MDBX_NOSTICKYTHREADS-legal split, the calls never overlap) while a reader thread loops
// begin/get/abort. The split pacing is essential: in the reporter's counts this mode failed 29 rounds of
// 2000, the all-on-helper mode 2 of 2000, the all-on-main mode 0 of 2000.
//
// The race reproduces only on the susceptible CPUs (e.g. Cascade Lake) with the reader and the
// writer running on different physical cores; it stays silent on Ice Lake hosts. The red leg is
// real but rare: on a Kaby Lake host a run of this unit with the unfixed code failed 2 of 20 times
// (about 1 in 10 per run), and a single green CI run of this unit is not evidence that the race is
// gone - a green unit on an Ice Lake runner proves nothing either way.

namespace {

constexpr const char *const kDbPath = "issue0380.mdbx";
constexpr unsigned kTxnsPerRound = 200;
constexpr unsigned kRoundBudgetSeconds = 20;

/* The Valgrind relief of kRoundBudgetSeconds above: a quarter of the budget (5s native, ~210s at the
 * detector's x42), with the rounds' choreography and kTxnsPerRound unchanged - only the round count
 * shrinks under the detector. The full budget remains for the non-Valgrind scopes (tests/AGENTS.md,
 * "Coverage honesty"). */
constexpr unsigned kRoundBudgetSecondsUnderValgrind = kRoundBudgetSeconds / 4;

struct shared_state {
  MDBX_env *env = nullptr;
  std::atomic<bool> stop{false};
  /* the round mutex serializes the reader's iterations against the round setup/teardown:
   * round_active is read and written only under it, so the flag needs no memory order */
  std::mutex round_mutex;
  std::atomic<bool> round_active{false};
  std::atomic<uint64_t> reads{0};
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> rounds{0};
};

/* The reader thread: begin a read-only transaction, get the key, abort - in a tight loop, as the repro
 * does. Any reader-side error - of mdbx_txn_begin(), mdbx_dbi_open() or mdbx_get() - counts as a
 * failure of the kind the issue reports.
 * The round mutex holds the thread out of a closing environment completely: the teardown takes the
 * same mutex before dropping the handle, so it waits out the reader's current iteration, and any
 * later iteration of the reader sees round_active=false stored under the same mutex - there is no
 * interleaving in which mdbx_txn_begin() could run against a closed environment. */
void reader_loop(shared_state *st) {
  const MDBX_val key = {const_cast<char *>("n"), 1};
  while (!st->stop.load(std::memory_order_relaxed)) {
    bool ran = false;
    {
      std::lock_guard<std::mutex> round_lock(st->round_mutex);
      if (st->round_active.load(std::memory_order_relaxed)) {
        ran = true;
        MDBX_txn *txn = nullptr;
        if (mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS) {
          /* the tearing may show as any reader-side error, not only as mdbx_get() failures */
          st->failures.fetch_add(1, std::memory_order_relaxed);
        } else {
          st->reads.fetch_add(1, std::memory_order_relaxed);
          MDBX_dbi dbi = 0;
          if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
            st->failures.fetch_add(1, std::memory_order_relaxed);
          else {
            MDBX_val value;
            const int rc = mdbx_get(txn, dbi, &key, &value);
            if (rc != MDBX_SUCCESS)
              st->failures.fetch_add(1, std::memory_order_relaxed);
          }
          mdbx_txn_abort(txn);
        }
      }
    }
    if (!ran)
      std::this_thread::yield();
  }
}

/* The split writer: the helper thread begins and commits each write transaction, the main thread
 * (the TEST body) does the mdbx_put() in between. Mutex+condvar hand-offs stand in for the repro's
 * semaphores: an OS-level hand-off (a futex sleep/wake) per operation, the calls never overlap. */
enum writer_request { wr_none = 0, wr_begin = 1, wr_commit = 2, wr_abort = 3 };

struct writer_stage {
  std::mutex mtx;
  std::condition_variable cv;
  int request = wr_none;
  bool replied = false;
  int rc = MDBX_SUCCESS;
  MDBX_txn *txn = nullptr;

  int call(int op) {
    std::unique_lock<std::mutex> lock(mtx);
    request = op;
    replied = false;
    lock.unlock();
    cv.notify_one();
    lock.lock();
    cv.wait(lock, [this] { return replied; });
    return rc;
  }

  void serve(shared_state *st) {
    std::unique_lock<std::mutex> lock(mtx);
    for (;;) {
      /* a timed wait: the releaser's stop flips the atomic without a notify, so
       * an untimed wait would sleep forever on every exit path of the TEST body */
      cv.wait_for(lock, std::chrono::milliseconds(1),
                  [this, st] { return request != wr_none || st->stop.load(std::memory_order_relaxed); });
      if (request == wr_none) {
        /* an idle tick of the timed wait: the environment is being re-opened
         * between the rounds, there is nothing to serve yet */
        if (st->stop.load(std::memory_order_relaxed))
          return;
        continue;
      }
      if (request == wr_begin)
        rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_READWRITE, &txn);
      else if (request == wr_commit) {
        rc = mdbx_txn_commit(txn);
        txn = nullptr;
      } else if (request == wr_abort) {
        /* the owner thread ends the transaction; an abort from another thread would only break it */
        mdbx_txn_abort(txn);
        txn = nullptr;
      }
      request = wr_none;
      replied = true;
      lock.unlock();
      cv.notify_one();
      lock.lock();
    }
  }
};

/* The round teardown on every exit path (ASSERT_* failures included): take the round mutex - it
 * waits out the reader's current iteration and keeps every later one out - then let the owner thread
 * end the write transaction the stage may still hold and drop the handle, so the env_managed
 * destructor that follows never races the threads. The abort must be served by the helper thread:
 * with MDBX_NOSTICKYTHREADS an abort from another thread would only break the transaction
 * (MDBX_THREAD_MISMATCH) and leave it live, leaking the environment with it. */
struct round_guard {
  shared_state *st;
  writer_stage *stage;
  ~round_guard() {
    std::lock_guard<std::mutex> round_lock(st->round_mutex);
    st->round_active.store(false, std::memory_order_relaxed);
    if (stage->txn)
      stage->call(wr_abort);
    st->env = nullptr;
  }
};

void remove_db_files(const char *path) {
  try {
    mdbx::env::remove(mdbx::path(path));
  } catch (const mdbx::error &) {
    /* not required to exist beforehand */
  }
}

} /* namespace */

TEST(ro_txn_corrupted_under_commit_gh0380, reader_never_sees_reused_pages) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});

  shared_state st;
  writer_stage stage;
  std::thread threads[2] = {std::thread([&stage, &st] { stage.serve(&st); }), std::thread(reader_loop, &st)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);

  /* The deadline scales with the platform factors to keep the round count on the slower hosts; under
   * Valgrind the budget pares to a quarter first (kRoundBudgetSecondsUnderValgrind), so the detector's
   * x42 lands at ~210s instead of the former ~850s wall (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1074). The loop still exits by the deadline,
   * the cost stays bounded by the ctest timeout. Unlike gh0710, whose window is fixed. */
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(mdbx_tst_scaled_wait_seconds(
                            mdbx_tst_running_on_valgrind() ? kRoundBudgetSecondsUnderValgrind : kRoundBudgetSeconds));
  do {
    remove_db_files(kDbPath);
    mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().whole_fragile().no_sticky_threads(), false);
    st.env = env.handle();
    round_guard teardown{&st, &stage};

    MDBX_val key = {const_cast<char *>("n"), 1};
    /* the seed write with the reader still parked, as the repro's put(0) before starting the reader */
    uint64_t seed = 0;
    ASSERT_EQ(MDBX_SUCCESS, stage.call(wr_begin));
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(stage.txn, nullptr, MDBX_DB_DEFAULTS, &dbi));
    MDBX_val value = {&seed, sizeof(seed)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(stage.txn, dbi, &key, &value, MDBX_UPSERT));
    ASSERT_EQ(MDBX_SUCCESS, stage.call(wr_commit));

    {
      std::lock_guard<std::mutex> round_lock(st.round_mutex);
      st.round_active.store(true, std::memory_order_relaxed);
    }
    for (uint64_t n = 1; n <= kTxnsPerRound; ++n) {
      /* the split choreography: begin on the helper thread, put here, commit on the helper thread */
      ASSERT_EQ(MDBX_SUCCESS, stage.call(wr_begin));
      MDBX_dbi put_dbi = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(stage.txn, nullptr, MDBX_DB_DEFAULTS, &put_dbi));
      MDBX_val put_value = {&n, sizeof(n)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(stage.txn, put_dbi, &key, &put_value, MDBX_UPSERT));
      ASSERT_EQ(MDBX_SUCCESS, stage.call(wr_commit));
    }
    st.rounds.fetch_add(1, std::memory_order_relaxed);
  } while (std::chrono::steady_clock::now() < deadline);

  std::cout << "[ gh0380 ] rounds " << st.rounds.load() << ", reads " << st.reads.load() << ", failures "
            << st.failures.load() << std::endl;
  EXPECT_GT(st.rounds.load(), 0) << "the writer choreography must actually run";
  EXPECT_GT(st.reads.load(), 0) << "the reader must actually run";
  EXPECT_EQ(st.failures.load(), 0) << "rounds " << st.rounds.load() << ", reads " << st.reads.load()
                                   << ": a read snapshot reached a page the writer had already rewritten";
}
