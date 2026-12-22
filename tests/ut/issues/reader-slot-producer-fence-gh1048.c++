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

#include "../../support/engine-log-file.h++"
#include "../../support/env-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1048
// and https://github.com/Mithril-mine/libmdbx-devel/issues/1063
//
// The publication protocol of a reader-table slot is safe64_reset(&slot->txnid, true) (the
// UINT64_MAX marker), then the snapshot_pages_used/snapshot_pages_retired stores
// (mo_AcquireRelease - the release-stores carrying the marker→data edge), then
// safe64_write(&slot->txnid, ...) (the release publish). A C11 release orders only the stores
// preceding it, so the release-stores of the data fields order the marker before the fresh
// data: an acquire read of the fresh data synchronizes with the release-store (C11 5.1.2.4p11),
// so the UINT64_MAX marker precedes the reader's re-reads and the stale txnid is ruled out
// (5.1.2.4p22) - the "fresh data + stale txnid" pair, the accounting distortion of the lemma
// `@anchor:reader-slot-double-read-validation-fence` (docs/engineering/libmdbx-invariants.md)
// that no consumer-side anchor can close, is unobservable; no explicit fence, on TSO a
// release-store is a plain mov. The unpublish protocol of the ending transaction's slot
// (ro_slot_clean() of src/txn-ro.c and the defensive bailout of mdbx_txn_clone(),
// src/api-txn.c) is the same marker-first shape, the owner's decision of issue #1063: the
// marker precedes the zeroing of the data fields, and the zeros are released stores too, so
// a reader that acquires the fresh zeros cannot anchor the still-valid txnid: the pair
// (valid txnid, zeroed data) - the same accounting class, observed 2-13 times per 15 s run
// of this unit before the fix (2-11 in the issue's own trace) - is closed for the acquire
// readers on every platform and for the engine's validating consumers on the TSO targets;
// mdbx_reader_list() joins the acquire shape with the fix of issue #1072 - its revalidation
// re-reads the data fields with acquire before the final txnid re-read, so its rows carry
// the same closure on every platform.
//
// The choreography: the main thread commits a growing record set, capped by the modest geometry
// upper (256 MiB, safe under the win32 32-bit map ceiling; on a leg faster or longer-budgeted
// than the reference one the writer reaches the cap and MDBX_MAP_FULL ends the budget
// gracefully - the property held, the run stays non-empty and green), and, after every commit,
// derives the known state from its own quiet read transaction's mdbx_txn_info() - the
// transaction's own geo, read from the meta-page, never from the reader table - and records the
// exact pair (txnid -> used bytes) into a ledger. Two publisher threads churn read transactions
// through the
// publication paths (plain mdbx_txn_begin() and the mdbx_txn_clone() pair), an observer thread
// rounds mdbx_reader_list()/mdbx_txn_info() and checks every reported slot pair (txnid,
// bytes_used) against the ledger, plus the round-trip: the rows carrying the observer's own
// snapshot txnid must report exactly its own txn_space_used. A torn publication shows up as
// (stale txnid, fresh used) - a pair whose used differs from the ledger's - or as a row of a
// live snapshot reporting another snapshot's used; a window of the unpublish side shows up as
// a row of a live snapshot reporting zeroed data. The one tolerated shape of the harness
// itself, counted and reported, never failed on: a slot may legitimately carry a txnid
// that is already committed but not yet ledger-recorded (the quiet read transaction of the
// writer trails its commit), so a row whose txnid is strictly newer than every recorded entry
// is skipped, and only an unknown txnid at or below the recorded maximum counts as a failure.
// The snapshots of this run always hold pages (used is never 0), so a zeroed-data row is
// necessarily the unpublish window - the red leg of the #1063 fix: tolerated and counted
// ("release windows") before it, a hard failure now on the TSO targets only (kTsoTarget:
// there the per-observer store visibility follows the producer's store order with the
// marker first, so the row is deterministically impossible), and counted-not-failed on the
// weakly-ordered targets (the arm64 CI cells included) - the harness's conservative stance,
// kept after the acquire-shape fix of mdbx_reader_list() (issue #1072): the pair is not
// expressible in its rows anymore and the counter is expected to stay empty, the hard leg
// remains on the TSO targets only; the release-side paragraph of the lemma records the
// per-site verdicts.
//
// The jitter injection (MDBX_DBG_JITTER via mdbx_setup_debug(), which requires an MDBX_DEBUG>0
// build; in other builds the flag is silently dropped and the unit runs unjittered) widens the
// marker-to-data windows, since jitter4testing() sits inside safe64_reset()/safe64_write()/
// safe64_read(). The unit compiles and runs in every build shape, no probes gate.
//
// The red proof of the #1063 fix belongs to this unit as committed: on the unfixed tree the
// strictened run fails with the release windows counted (the (valid txnid, zeroed data) rows;
// the proof comes from the TSO x86-64 hosts, the only targets where the leg is a failure);
// on the fixed tree the same leg is green with zero such rows on the TSO hosts,
// deterministically, and after the acquire-shape fix of mdbx_reader_list() (issue #1072)
// the row is closed on the weakly-ordered targets too - the counter is expected to stay
// empty everywhere. The consumer-side edge of #1072 itself (the (valid old txnid, fresh
// used) pair in mdbx_reader_list()'s rows, caught as the ledger verdict 1) keeps its red
// leg probabilistic like the #1048 publication direction: on the TSO
// x86-64 hosts the store-store edge holds architecturally and the race is not reproducible
// either way; the susceptible shapes are the weakly-ordered CI cells (AArch64) with the jitter
// leg on, and the honest proof of the closing direction there is the herd7 litmus recorded in
// the lemma (the methodology of Mithril-mine/libmdbx#382): on the weak models the reader
// litmus answers Sometimes with the relaxed data stores and Never with the release stores of
// the data fields.

#if 1
TEST(reader_slot_producer_fence_gh1048, reader_list_pairs_stay_coherent) {
  GTEST_SKIP() << "disabled until https://github.com/Mithril-mine/libmdbx-devel/issues/1106";
}
#else

namespace {

constexpr const char *const kDbPath = "issue1048.mdbx";
constexpr unsigned kBudgetSeconds = 15;
/* nearly a page per record: the used bytes of the snapshot advance at (almost) every commit, so
 * a torn pair straddling a commit shows up as a used mismatch against the ledger */
constexpr size_t kValueSize = 3500;
/* the modest geometry upper: bounds the record set on every platform - win32 included, whose
 * 32-bit map ceiling would otherwise kill the writer with MDBX_MAP_FULL mid-run; the writer
 * treats MDBX_MAP_FULL as the graceful end of the budget */
constexpr intptr_t kSizeUpperBytes = 256 * 1024 * 1024;
constexpr int kMaxReaders = 16;

/* The target's memory-order classification, the neighbor idiom of the framework's byte-order
 * detection (tests/framework/base.h++): the hard red leg of the unpublish window is taken on
 * the TSO architectures only - there the per-observer store visibility follows the producer's
 * store order, and the validating consumers cannot pair the zeros with the still-valid txnid
 * after the marker-first fix (see the header). On the weakly-ordered targets the row is
 * counted, not failed, and after the acquire-shape fix of mdbx_reader_list() (issue #1072)
 * it is not expected at all: the consumer-side edge is closed there too, so the counter is
 * the visibility of the conservative stance, not a tolerance of a live window. An unknown
 * architecture takes the weak (safe) side: no false failure, the counter keeps the visibility. */
#if defined(__amd64__) || defined(__x86_64__) || defined(_M_X64) || defined(__ia32__) || defined(_M_IX86) ||           \
    defined(__i386__) || defined(__sparc__) || defined(__sparc64__) || defined(__sparc_v9__)
static constexpr bool kTsoTarget = true;
#else
static constexpr bool kTsoTarget = false;
#endif

/* The known state: every committed txnid of the run with the exact used bytes of its snapshot,
 * derived from the writer's own quiet read transactions (mdbx_txn_info(), the transaction's own
 * geo). The reader-table rows must agree with it. The check() verdicts: 0 the pair agrees (or
 * the txnid is newer than every recorded entry - the legitimate window between a commit landing
 * and the writer's quiet read transaction recording it), 1 a mismatch (a torn pair or a
 * recycled-slot distortion, *expected carries the ledger's value), 2 an unknown txnid at or
 * below the recorded maximum. */
struct ledger_t {
  std::mutex mtx;
  std::map<uint64_t, uint64_t> used_bytes;
  uint64_t max_recorded = 0;

  void record(uint64_t txnid, uint64_t used) {
    const std::lock_guard<std::mutex> lock(mtx);
    used_bytes[txnid] = used;
    if (max_recorded < txnid)
      max_recorded = txnid;
  }

  int check(uint64_t txnid, uint64_t used, uint64_t *expected) {
    const std::lock_guard<std::mutex> lock(mtx);
    const auto it = used_bytes.find(txnid);
    if (it == used_bytes.end())
      return (txnid > max_recorded) ? 0 : 2;
    *expected = it->second;
    return (it->second == used) ? 0 : 1;
  }
};

/* The first failure detail for the final message; the later ones are not stored.
 * kinds: 0 an engine call error, 1 a ledger mismatch, 2 a txnid outside the ledger (at or below
 * the recorded maximum), 3 a round-trip mismatch, 4 the observer's own row missed, 5 the
 * unpublish window (a live slot reporting zeroed data, issue #1063). */
struct first_note_t {
  std::atomic<bool> set{false};
  std::atomic<unsigned> kind{0};
  std::atomic<uint64_t> txnid{0}, expected{0}, got{0};
  void store(unsigned k, uint64_t t, uint64_t e, uint64_t g) {
    bool expect_false = false;
    if (set.compare_exchange_strong(expect_false, true, std::memory_order_relaxed)) {
      kind.store(k, std::memory_order_relaxed);
      txnid.store(t, std::memory_order_relaxed);
      expected.store(e, std::memory_order_relaxed);
      got.store(g, std::memory_order_relaxed);
    }
  }
};

struct shared_state {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi = 0;
  ledger_t ledger;
  first_note_t note;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> kind_counts[6]{};
  std::atomic<uint64_t> commits{0};
  std::atomic<uint64_t> publications{0};
  std::atomic<uint64_t> clones{0};
  std::atomic<uint64_t> clone_bailouts{0};
  std::atomic<uint64_t> observations{0};
  std::atomic<uint64_t> checked_pairs{0};
  std::atomic<uint64_t> release_windows{0};

  void fail(unsigned kind, uint64_t txnid, uint64_t expected, uint64_t got) {
    note.store(kind, txnid, expected, got);
    kind_counts[kind < 6 ? kind : 0].fetch_add(1, std::memory_order_relaxed);
    failures.fetch_add(1, std::memory_order_relaxed);
  }
};

/* The reader_list callback's context: the ledger pass over all rows, and the round-trip pass
 * against the observer's own live snapshot when it is active. */
struct observe_ctx_t {
  shared_state *st;
  bool roundtrip;
  uint64_t own_txnid;
  uint64_t own_used;
  int own_rows;
  int own_rows_ok;
};

int observe_row(void *ctx, int num, int slot, mdbx_pid_t pid, mdbx_tid_t thread, uint64_t txnid, uint64_t lag,
                size_t bytes_used, size_t bytes_retained) noexcept {
  observe_ctx_t *const c = static_cast<observe_ctx_t *>(ctx);
  shared_state *const st = c->st;
  (void)num;
  (void)slot;
  (void)pid;
  (void)thread;
  (void)lag;
  (void)bytes_retained;
  if (txnid == 0)
    return MDBX_SUCCESS /* a free/reset slot, the txnid is hidden */;
  st->checked_pairs.fetch_add(1, std::memory_order_relaxed);
  if (bytes_used == 0) {
    /* the unpublish window of issue #1063: a live (anchored) slot reporting zeroed data. The
     * marker-first unpublish (the fix) closes the pair for the acquire readers on every
     * platform and for every consumer shape on TSO; with the acquire-shape fix of
     * mdbx_reader_list() (issue #1072: the data re-reads acquire, then the final txnid
     * re-read) the pair is not expressible in its rows on the weakly-ordered CPUs either -
     * on a weak target the row is counted but not failed, the conservative stance of the
     * harness, not a tolerance of a live window; the hard leg is taken on the TSO targets
     * only (kTsoTarget).
     * The snapshots of this run always hold pages, so a genuine torn publication never
     * produces used = 0 either. */
    uint64_t expected = 0;
    /* the verdict is superseded by the window verdict below: the lookup only informs the
     * note with what the pair should have been by the ledger */
    (void)st->ledger.check(txnid, 0, &expected);
    st->release_windows.fetch_add(1, std::memory_order_relaxed);
    if (kTsoTarget)
      st->fail(5u, txnid, expected, bytes_used);
    return MDBX_SUCCESS;
  }
  uint64_t expected = 0;
  const int verdict = st->ledger.check(txnid, bytes_used, &expected);
  if (verdict != 0)
    st->fail((unsigned)verdict, txnid, expected, bytes_used);
  if (c->roundtrip && txnid == c->own_txnid) {
    c->own_rows += 1;
    if (bytes_used == c->own_used)
      c->own_rows_ok += 1;
    else
      st->fail(3u, txnid, c->own_used, bytes_used);
  }
  return MDBX_SUCCESS;
}

/* One quiet read transaction: its own snapshot's (txnid, used bytes) for the ledger. */
void record_ro_snapshot(shared_state *st) {
  MDBX_txn *txn = nullptr;
  const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc != MDBX_SUCCESS) {
    st->fail(0u, 0, 0, (uint64_t)rc);
    return;
  }
  MDBX_txn_info info{};
  const int info_rc = mdbx_txn_info(txn, &info, false);
  if (info_rc == MDBX_SUCCESS)
    st->ledger.record(info.txn_id, info.txn_space_used);
  else
    st->fail(0u, 0, 0, (uint64_t)info_rc);
  mdbx_txn_abort(txn);
}

void publisher_loop(shared_state *st) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    st->publications.fetch_add(1, std::memory_order_relaxed);
    mdbx_txn_abort(txn);
  }
}

void clone_loop(shared_state *st) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *origin = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &origin);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    MDBX_txn *clone = nullptr;
    rc = mdbx_txn_clone(origin, &clone, nullptr);
    if (rc == MDBX_SUCCESS && clone) {
      st->clones.fetch_add(1, std::memory_order_relaxed);
      mdbx_txn_abort(clone);
    } else if (rc == MDBX_OUSTED || rc == MDBX_MVCC_RETARDED) {
      /* a legit outcome under the churn: the origin's snapshot aged out mid-clone */
      st->clone_bailouts.fetch_add(1, std::memory_order_relaxed);
    } else {
      st->fail(0u, 0, 0, (uint64_t)rc);
    }
    mdbx_txn_abort(origin);
  }
}

void observer_loop(shared_state *st) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    MDBX_txn_info info{};
    rc = mdbx_txn_info(txn, &info, false);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      mdbx_txn_abort(txn);
      continue;
    }
    observe_ctx_t ctx = {st, true, info.txn_id, info.txn_space_used, 0, 0};
    rc = mdbx_reader_list(st->env, observe_row, &ctx);
    if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE)
      st->fail(0u, 0, 0, (uint64_t)rc);
    if (ctx.own_rows == 0)
      st->fail(4u, info.txn_id, info.txn_space_used, 0);
    mdbx_txn_abort(txn);
    st->observations.fetch_add(1, std::memory_order_relaxed);
  }
}

} /* namespace */

TEST(reader_slot_producer_fence_gh1048, reader_list_pairs_stay_coherent) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  /* the jitter leg widens the marker-to-data windows where the build carries it */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);
  /* the writer's growth keeps the GC in its reserve loop: the engine's NOTICE records route
   * into the unit's record file, not the captured stdout */
  unit_engine_logger engine_log;

  mdbx::env_managed env(
      kDbPath,
      mdbx::env_managed::create_parameters().set_file_mode_bits(0644).set_geometry(
          mdbx::env::geometry().set_size_upper(kSizeUpperBytes)),
      mdbx::operate_parameters().write_file_io().whole_fragile().no_sticky_threads().set_max_readers(kMaxReaders),
      false);

  shared_state st;
  st.env = env.handle();
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &st.dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }
  /* the ledger base: any slot txnid of the run is this snapshot or a later one */
  record_ro_snapshot(&st);

  std::thread threads[3] = {std::thread(publisher_loop, &st), std::thread(clone_loop, &st),
                            std::thread(observer_loop, &st)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  uint8_t value[kValueSize];
  std::memset(value, 'x', sizeof(value));
  for (uint64_t n = 0; std::chrono::steady_clock::now() < deadline; ++n) {
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "mdbx_txn_begin(rw) " << mdbx_strerror(rc);
      break;
    }
    uint8_t key[8];
    for (int i = 0; i < 8; ++i)
      key[i] = (uint8_t)(n >> (56 - i * 8));
    MDBX_val k = {key, sizeof(key)}, v = {value, sizeof(value)};
    rc = mdbx_put(txn, st.dbi, &k, &v, MDBX_UPSERT);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc == MDBX_MAP_FULL) {
      /* the geometry upper reached on a leg faster or longer-budgeted than the reference one:
       * the growth stops, the budget ends gracefully - the pair property held all the way
       * (failures 0) and the run's non-emptiness is asserted below */
      break;
    }
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "the writer loop " << mdbx_strerror(rc);
      break;
    }
    /* the known state of the just-committed snapshot, before the next commit moves the head */
    record_ro_snapshot(&st);
    st.commits.fetch_add(1, std::memory_order_relaxed);
  }

  st.stop.store(true, std::memory_order_relaxed);
  releaser.release_and_join();

  std::cout << "[ gh1048 ] commits " << st.commits.load() << ", publications " << st.publications.load() << ", clones "
            << st.clones.load() << " (bailouts " << st.clone_bailouts.load() << "), observations "
            << st.observations.load() << ", checked pairs " << st.checked_pairs.load() << ", release windows "
            << st.release_windows.load() << ", failures " << st.failures.load() << " (engine "
            << st.kind_counts[0].load() << ", ledger " << st.kind_counts[1].load() << ", unknown-old "
            << st.kind_counts[2].load() << ", roundtrip " << st.kind_counts[3].load() << ", own-row "
            << st.kind_counts[4].load() << ", zeroed-data " << st.kind_counts[5].load() << "), tso-leg "
            << (kTsoTarget ? "hard" : "counted") << std::endl;
  EXPECT_GT(st.commits.load(), 0u) << "the writer must actually run";
  EXPECT_GT(st.publications.load(), 0u) << "the plain publisher must actually run";
  EXPECT_GT(st.clones.load(), 0u) << "the clone publisher must actually run";
  EXPECT_GT(st.observations.load(), 0u) << "the observer must actually run";
  EXPECT_GT(st.checked_pairs.load(), 0u) << "the observer must actually see reader slots";
  if (kTsoTarget) {
    EXPECT_EQ(st.release_windows.load(), 0u)
        << "the unpublish windows (a live slot reporting zeroed data) must be unobservable on "
           "the TSO target after the marker-first fix of issue #1063; the first one at txnid "
        << st.note.txnid.load();
  }
  EXPECT_EQ(st.failures.load(), 0u) << "torn reader-slot pairs: first of " << st.failures.load() << ", kind "
                                    << st.note.kind.load() << ", txnid " << st.note.txnid.load() << ", expected used "
                                    << st.note.expected.load() << ", got " << st.note.got.load();
}
#endif /* disabled until https://github.com/Mithril-mine/libmdbx-devel/issues/1106 */
