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

#include "../../support/engine-log-file.h++"
#include "../../support/env-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1049
//
// mvcc_kick_laggards() sampled the stuck slot's snapshot_pages_retired once,
// mo_Relaxed, while selecting it, and its post-check revalidated only
// txnid/tid/pid - so a torn/interleaved read, or a value stale by the time of
// the call, reached the MDBX_hsr_func callback's `space` argument, the advisory
// "space that actually become available for reuse after this reader finished".
// The fix revalidates the sampled (retired, txnid) pair in the
// mvcc_snapshot_oldest_rw() shape - the acquire retired re-read first, then the
// acquire txnid re-read, any mismatch re-selects the slot - closing the
// consumer edge that the lemma
// `@anchor:reader-slot-double-read-validation-fence`
// (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) names open; the producer edge
// of the same lemma is issue https://github.com/Mithril-mine/libmdbx-devel/issues/1048.
//
// The choreography drives the real kick: an environment of a modest geometry
// upper, a reader thread holding the oldest snapshot in each round, and a
// writer filling the file until the GC detent is pinned and the kick loop
// reaches the registered callback. The callback cross-checks every reported
// (laggard, space) pair against mdbx_reader_list(): the row carrying the
// reported laggard must carry the reported pid and exactly the reported space
// as its bytes_retained - both derive from the same head pages_retired and the
// slot's snapshot_pages_retired, and nothing else writes either while the
// writer thread runs the callback. It then returns zero to let the loop rescan
// and asks the reader to finish; the reader's abort lands asynchronously, so
// the later events of the same turn may legitimately miss the row (the slot is
// already released) - such events are counted, not failed. A mismatching space
// on a matching row is the defect's own direction and fails the unit.
//
// Coverage honesty: there is no deterministic red leg. The defect window needs
// weak-memory reordering (on TSO the load order holds), so on the x86-64
// reference cells this unit is green on both sides of the fix - it pins the
// form: the kick path with a registered callback actually runs, and every
// reported pair is consistent, so any regression of the pairing itself (a
// wrong slot selected, a stale-by-construction estimate, a forged or
// non-positive pid reaching the callback) fails deterministically. The
// torn-read direction the fix closes is proven by the lemma's herd7 litmus,
// not by this unit. The jitter injection (MDBX_DBG_JITTER, debug builds only;
// silently dropped elsewhere) widens the safe64 windows the loop revalidates.

namespace {

constexpr const char *const kDbPath = "issue1049.mdbx";
constexpr int kRounds = 4; /* kick turns the unit asks for */
constexpr int kMaxCommitsPerRound = 1024;
constexpr unsigned kBudgetSeconds = 20;
constexpr intptr_t kSizeUpperBytes = 64 * 1024 * 1024;
constexpr int kMaxReaders = 8;
constexpr size_t kValueSize = 2048;
constexpr int kRecordsPerCommit = 8;

/* kinds: 0 an engine call error, 1 a pid mismatch on the matching row,
 * 2 a space/retained mismatch on the matching row (the defect's direction),
 * 3 duplicated rows of the reported laggard, 4 the reported laggard is not the
 * round's reader, 5 a non-positive pid on a real event. */
constexpr unsigned kKindEngineError = 0;
constexpr unsigned kKindPidMismatch = 1;
constexpr unsigned kKindSpaceMismatch = 2;
constexpr unsigned kKindDuplicateRow = 3;
constexpr unsigned kKindLaggardMismatch = 4;
constexpr unsigned kKindForgedPid = 5;
constexpr unsigned kKindCount = 6;

struct first_note_t {
  std::atomic<bool> set{false};
  std::atomic<unsigned> kind{0};
  std::atomic<uint64_t> laggard{0}, expected{0}, got{0};
  void store(unsigned k, uint64_t l, uint64_t e, uint64_t g) {
    bool expect_false = false;
    if (set.compare_exchange_strong(expect_false, true, std::memory_order_relaxed)) {
      kind.store(k, std::memory_order_relaxed);
      laggard.store(l, std::memory_order_relaxed);
      expected.store(e, std::memory_order_relaxed);
      got.store(g, std::memory_order_relaxed);
    }
  }
};

struct kick_state_t {
  MDBX_env *env = nullptr;
  first_note_t note;
  std::atomic<uint64_t> expected_laggard{0};
  std::atomic<unsigned> round{0};
  std::atomic<uint64_t> events{0};    /* real kick events (a positive pid) */
  std::atomic<uint64_t> loop_ends{0}; /* the end-of-loop notifications */
  std::atomic<uint64_t> pair_checks{0};
  std::atomic<uint64_t> row_gone{0}; /* events whose row was already released */
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> kind_counts[kKindCount]{};
  std::atomic<bool> reader_ready{false};
  std::atomic<bool> release_reader{false};
  std::atomic<uint64_t> laggard_txnid{0};
  std::atomic<int> reader_abort_rc{-1};
  std::atomic<int> reader_begin_rc{-1};
  std::atomic<int> reader_info_rc{-1};
  /* the first events' trace for the failure diagnostics */
  static constexpr unsigned kTraceMax = 16;
  std::atomic<unsigned> trace_n{0};
  uint64_t trace_round[kTraceMax]{};
  uint64_t trace_laggard[kTraceMax]{};
  uint64_t trace_expected[kTraceMax]{};
  int trace_retry[kTraceMax]{};
  unsigned trace_rows[kTraceMax]{};

  void trace(unsigned r, uint64_t laggard, uint64_t expected, int retry, unsigned rows) {
    const unsigned n = trace_n.fetch_add(1, std::memory_order_relaxed);
    if (n < kTraceMax) {
      trace_round[n] = r;
      trace_laggard[n] = laggard;
      trace_expected[n] = expected;
      trace_retry[n] = retry;
      trace_rows[n] = rows;
    }
  }

  void fail(unsigned kind, uint64_t laggard, uint64_t expected, uint64_t got) {
    note.store(kind, laggard, expected, got);
    kind_counts[kind < kKindCount ? kind : 0].fetch_add(1, std::memory_order_relaxed);
    failures.fetch_add(1, std::memory_order_relaxed);
  }
};

kick_state_t *g_state = nullptr;

/* The RAII owner of the g_state pointer: the constructor publishes the state
 * for the callback, the destructor clears it on every exit path after the
 * state is published (the MDBX_TST_TIMEOUT_SKIP() preamble above precedes the
 * publication and leaves nothing to clear) - a failed ASSERT_* leaves the body
 * before any trailing assignment would run, and the process-global state must
 * be restored on all of them (tests/AGENTS.md, "Merged clusters run each unit
 * in its own process"). */
struct g_state_guard_t {
  explicit g_state_guard_t(kick_state_t *st) { g_state = st; }
  g_state_guard_t(const g_state_guard_t &) = delete;
  g_state_guard_t &operator=(const g_state_guard_t &) = delete;
  ~g_state_guard_t() { g_state = nullptr; }
};

/* The reader_list visitor of the pair canary: collects the rows carrying the
 * reported laggard. Everything is counted, the verdicts are made by the
 * callback. */
struct pair_ctx_t {
  kick_state_t *st;
  uint64_t laggard;
  mdbx_pid_t pid;
  size_t space;
  unsigned rows;
};

int pair_row_visitor(void *ctx, int number, int slot, mdbx_pid_t pid, mdbx_tid_t thread, uint64_t txnid, uint64_t lag,
                     size_t bytes_used, size_t bytes_retained) noexcept {
  (void)number;
  (void)slot;
  (void)thread;
  (void)lag;
  (void)bytes_used;
  pair_ctx_t *const p = static_cast<pair_ctx_t *>(ctx);
  if (txnid != p->laggard || p->laggard == 0)
    return MDBX_SUCCESS;
  p->rows += 1;
  if (pid != p->pid)
    p->st->fail(kKindPidMismatch, p->laggard, (uint64_t)p->pid, (uint64_t)pid);
  if (bytes_retained != p->space)
    p->st->fail(kKindSpaceMismatch, p->laggard, (uint64_t)p->space, (uint64_t)bytes_retained);
  return MDBX_SUCCESS;
}

/* The HSR callback: the pair canary on every real event, then the release of
 * the round's reader with the loop-continuing answer. The engine's own
 * ousting/park branches never reach the callback, so a positive pid is the
 * only legitimate real-event shape here. */
int hsr_pair_probe(const MDBX_env *env, const MDBX_txn *txn, mdbx_pid_t pid, mdbx_tid_t tid, uint64_t laggard,
                   unsigned gap, size_t space, int retry) noexcept {
  (void)txn;
  (void)tid;
  (void)gap;
  kick_state_t *const st = g_state;
  if (!st)
    return -1 /* the unit is not running: nothing sensible to answer */;
  if (retry < 0) {
    /* the end-of-loop notification: the engine ignores the answer */
    st->loop_ends.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  if ((intptr_t)pid <= 0) {
    st->fail(kKindForgedPid, laggard, 0, (uint64_t)pid);
    return -1;
  }
  st->events.fetch_add(1, std::memory_order_relaxed);
  const uint64_t expected = st->expected_laggard.load(std::memory_order_relaxed);

  pair_ctx_t pctx = {st, laggard, pid, space, 0};
  const int rc = mdbx_reader_list(env, pair_row_visitor, &pctx);
  if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE)
    st->fail(kKindEngineError, laggard, (uint64_t)space, (uint64_t)rc);
  st->trace(st->round.load(std::memory_order_relaxed), laggard, expected, retry, pctx.rows);
  if (expected != laggard)
    st->fail(kKindLaggardMismatch, laggard, expected, laggard);
  if (pctx.rows == 0)
    /* the reader released mid-window, the slot is free or idle */
    st->row_gone.fetch_add(1, std::memory_order_relaxed);
  else if (pctx.rows > 1)
    st->fail(kKindDuplicateRow, laggard, 1, pctx.rows);
  else
    st->pair_checks.fetch_add(1, std::memory_order_relaxed);

  st->release_reader.store(true, std::memory_order_release);
  return 0 /* the loop rescans; the reader is finishing */;
}

void reader_thread(kick_state_t *st) {
  MDBX_txn *reader = nullptr;
  int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &reader);
  st->reader_begin_rc.store(rc, std::memory_order_relaxed);
  if (rc != MDBX_SUCCESS) {
    st->fail(kKindEngineError, 0, 0, (uint64_t)rc);
    st->reader_ready.store(true, std::memory_order_release);
    return;
  }
  MDBX_txn_info info{};
  rc = mdbx_txn_info(reader, &info, false);
  st->reader_info_rc.store(rc, std::memory_order_relaxed);
  if (rc != MDBX_SUCCESS) {
    st->fail(kKindEngineError, 0, 0, (uint64_t)rc);
    st->reader_ready.store(true, std::memory_order_release);
    mdbx_txn_abort(reader);
    return;
  }
  st->laggard_txnid.store(info.txn_id, std::memory_order_relaxed);
  st->reader_ready.store(true, std::memory_order_release);
  while (!st->release_reader.load(std::memory_order_acquire))
    std::this_thread::yield();
  rc = mdbx_txn_abort(reader);
  st->reader_abort_rc.store(rc, std::memory_order_relaxed);
}

TEST(kick_laggards_retired_revalidate_gh1049, hsr_space_pair_matches_reader_table) {
  const env_files_guard guard({kDbPath});
  MDBX_TST_TIMEOUT_SKIP();
  /* the jitter leg widens the safe64 windows the kick loop revalidates */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);
  /* the engine's hsr-kick NOTICE records route into the unit's record file,
   * not the captured stdout */
  unit_engine_logger engine_log;

  kick_state_t st;
  const g_state_guard_t state_guard(&st);
  mdbx::env_managed env(kDbPath,
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644).set_geometry(
                            mdbx::env::geometry().set_size_upper(kSizeUpperBytes)),
                        mdbx::operate_parameters().set_max_readers(kMaxReaders).write_file_io().lazy_weak_tail(),
                        false);
  st.env = env.handle();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_hsr(st.env, hsr_pair_probe));

  MDBX_dbi dbi = 0;
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }

  uint8_t value[kValueSize];
  std::memset(value, 'x', sizeof(value));
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  uint64_t key_seq = 0;
  bool map_full = false;

  for (int round = 0; round < kRounds && st.events.load(std::memory_order_relaxed) < kRounds && !map_full &&
                      std::chrono::steady_clock::now() < deadline;
       ++round) {
    st.round.store((unsigned)round, std::memory_order_relaxed);
    st.laggard_txnid.store(0, std::memory_order_relaxed);
    /* reset before the spawn: the previous round's release and ready must not
     * leak into this round's handshake */
    st.release_reader.store(false, std::memory_order_relaxed);
    st.reader_ready.store(false, std::memory_order_relaxed);
    std::thread worker(reader_thread, &st);
    /* the reader waits on release_reader: the releaser sets it and joins, on
     * the failed-round paths as well as the good ones */
    mdbx_tst::thread_releaser releaser(worker, st.release_reader);
    /* the reader must actually take its slot before the writer pins the detent */
    const auto ready_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(10));
    while (!st.reader_ready.load(std::memory_order_acquire)) {
      ASSERT_LT(std::chrono::steady_clock::now(), ready_deadline) << "the reader has not started";
      std::this_thread::yield();
    }
    ASSERT_EQ(0u, st.failures.load(std::memory_order_relaxed)) << "the reader leg failed";
    ASSERT_GT(st.laggard_txnid.load(std::memory_order_relaxed), 0u)
        << "the reader leg has no snapshot to hold: begin rc " << st.reader_begin_rc.load() << ", info rc "
        << st.reader_info_rc.load();
    st.expected_laggard.store(st.laggard_txnid.load(std::memory_order_relaxed), std::memory_order_relaxed);

    for (int commits = 0; commits < kMaxCommitsPerRound && st.events.load(std::memory_order_relaxed) < kRounds &&
                          std::chrono::steady_clock::now() < deadline;
         ++commits) {
      MDBX_txn *txn = nullptr;
      int rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
      if (rc != MDBX_SUCCESS) {
        ADD_FAILURE() << "mdbx_txn_begin(rw) " << mdbx_strerror(rc);
        break;
      }
      for (int j = 0; j < kRecordsPerCommit; ++j) {
        uint8_t key[8];
        const uint64_t n = key_seq++;
        for (int i = 0; i < 8; ++i)
          key[i] = (uint8_t)(n >> (56 - i * 8));
        MDBX_val k = {key, sizeof(key)}, v = {value, sizeof(value)};
        rc = mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT);
        if (rc != MDBX_SUCCESS)
          break;
      }
      if (rc == MDBX_SUCCESS)
        rc = mdbx_txn_commit(txn);
      else
        mdbx_txn_abort(txn);
      if (rc == MDBX_MAP_FULL) {
        /* the geometry upper reached: the growth stops, the budget ends
         * gracefully - the kicks of the earlier rounds stay the pin's
         * evidence */
        map_full = true;
        break;
      }
      if (rc != MDBX_SUCCESS) {
        ADD_FAILURE() << "the writer loop " << mdbx_strerror(rc);
        break;
      }
      if (st.release_reader.load(std::memory_order_acquire))
        break /* this round's kick happened */;
    }
    st.expected_laggard.store(0, std::memory_order_relaxed);
    st.release_reader.store(true, std::memory_order_release);
    releaser.release_and_join();
    EXPECT_EQ(MDBX_SUCCESS, st.reader_abort_rc.load(std::memory_order_relaxed))
        << "the round's reader must abort cleanly";
    st.reader_abort_rc.store(-1, std::memory_order_relaxed);
  }

  std::cout << "[ gh1049 ] events " << st.events.load() << ", loop ends " << st.loop_ends.load() << ", pair checks "
            << st.pair_checks.load() << ", row gone " << st.row_gone.load() << ", failures " << st.failures.load()
            << " (engine " << st.kind_counts[kKindEngineError].load() << ", pid "
            << st.kind_counts[kKindPidMismatch].load() << ", space " << st.kind_counts[kKindSpaceMismatch].load()
            << ", duplicate " << st.kind_counts[kKindDuplicateRow].load() << ", laggard "
            << st.kind_counts[kKindLaggardMismatch].load() << ", forged pid " << st.kind_counts[kKindForgedPid].load()
            << ")" << std::endl;
  if (st.failures.load() != 0) {
    /* the failure diagnostics: the trace of the first events and the reader
     * leg's codes */
    for (unsigned i = 0; i < st.trace_n.load() && i < kick_state_t::kTraceMax; ++i)
      std::cout << "[ gh1049 ] event " << i << ": round " << st.trace_round[i] << ", retry " << st.trace_retry[i]
                << ", laggard " << st.trace_laggard[i] << ", expected " << st.trace_expected[i] << ", rows "
                << st.trace_rows[i] << std::endl;
    std::cout << "[ gh1049 ] reader leg: begin rc " << st.reader_begin_rc.load() << ", info rc "
              << st.reader_info_rc.load() << ", laggard " << st.laggard_txnid.load() << std::endl;
  }

  EXPECT_GT(st.events.load(), 0u) << "the kick loop must reach the callback for the pair pin to run";
  EXPECT_GT(st.pair_checks.load(), 0u) << "the pair canary must actually check at least one event";
  EXPECT_GT(st.loop_ends.load(), 0u) << "the engine must notify the end of the kick loop";
  EXPECT_EQ(st.failures.load(), 0u) << "inconsistent (laggard, space) pairs: first of " << st.failures.load()
                                    << ", kind " << st.note.kind.load() << ", laggard " << st.note.laggard.load()
                                    << ", expected " << st.note.expected.load() << ", got " << st.note.got.load();
}

} /* namespace */
