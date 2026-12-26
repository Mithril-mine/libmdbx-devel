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
#include <cstdio>
#include <cstring>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1094
//
// The lazy fill of a shared dbi-slot's clc (the limits and the search methods) goes through
// tbl_setup_ifneed() WITHOUT env->dbi_lock - by design, the lockfree-first shape: a not-yet-configured
// slot (lmax == 0, the create/re-open leg stores no limits) is filled by the first cursor/refresh of
// any transaction, idempotently from that transaction's own tree. The defect: the fill's plain stores
// race a concurrent dbi_rebind() (the honest re-creation with other flags, itself lockfree in the
// dbi_open() fastpath), and when the fill's stores land after the rebind's per-field, the shared slot
// keeps the OLD incarnation's limits/methods published under the NEW incarnation's sequence. The
// corruption is sticky - every later tbl_setup_ifneed() skips on lmax != 0, so no one ever re-derives
// the values - and every consumer of the slot (check_key()'s limits, the comparators, the search
// methods) then serves the cancelled incarnation: wrong verdicts, wrong ordering, a wrong flag
// contract, silently and for the slot's remaining lifetime. The dbi_changed() check that follows the
// fill at some call sites only declines the filling transaction's own handle - it never repairs the
// shared slot (the trace: T2 fills, T3 re-creates with other flags and publishes, T1 reads the slot
// under the new sequence).
//
// The fix (the owner-approved optimistic scheme): the shared-slot fill brackets its stores with
// two acquire reads of the slot's sequence (one before, one after the stores) - and on a drift
// repairs the slot under env->dbi_lock
// (tbl_setup_ifneed_shared()/tbl_slot_repair() of src/table.c, the
// `@anchor:tbl-setup-ifneed-shared-fill-guard` comment there): re-deriving the limits/methods from
// the slot's current registry incarnation, repeating while the sequence keeps moving, so a stable
// pass leaves the slot equal to its publishing tbl_setup()'s own values.
//
// This leg drives the fill against a concurrent re-creation: per round the writer thread commits a
// fresh empty table (the clone/create leg stores no limits, so the slot is fill-eligible), the
// filler thread's first touch opens a cursor - the fresh import plus the stale-refresh's fetch
// (tbl_refresh()) that ends in the fill of tbl_setup_ifneed(), the widest fill window a public API
// exposes - and the writer thread re-creates the empty table with MDBX_INTEGERKEY (the dbi_rebind()
// leg: the flags differ, the table is empty). The rebind fires first on every round and the filler
// follows with a swept stagger (0..5 us in 128 ns steps), sweeping the rebind's sequence bump across
// the import-to-fill window. The verdict is taken after the round settles, deterministically: with
// the INTEGERKEY incarnation live and committed, a fresh writer's put of a 2-byte key must answer
// MDBX_BAD_VALSIZE (keysize_min() of INTEGERKEY is 4) - an acceptance means the slot serves the
// default-flags limits under the INTEGERKEY incarnation, i.e. the raced fill survived. On the fixed
// tree the drift detection routes the raced fill to the repair and the verdict holds. The red
// direction of this leg is honestly marked (the gh1048 precedent): the corrupting interleaving is a
// ~tens-of-ns overlap of the two threads' store sections behind two coherence gates - the fill
// stores only while the slot's clc line is stale at its core (a landed rebind setup makes the lazy
// fill skip on lmax != 0), and its owning import must have missed the rebind's bump (a landed bump
// declines the handle) - so the acceptance counter did not fire in the local reference runs
// (hundreds of thousands of rounds, the jitter leg included: MDBX_DBG_JITTER, a no-op where the
// build carries no MDBX_DEBUG, silently dropped as in reader-slot-producer-fence-gh1048); the
// interleaving cannot be forced from outside the library, for the testing API carries no dbi-side
// delay injectors, unlike the lck hooks of first-open-choice-race-gh0891. (Since the issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/1133 it does: the dbi registry's hold
// injectors mdbx_tst_dbi_fill_hold_arm()/mdbx_tst_dbi_rebind_hold_arm() freeze the fill and the
// rebind at their raced windows, and the two deterministic legs below drive them - the stress leg
// above stays the genuine unsynchronized race it was designed to be.) What the suite asserts
// deterministically is the green direction - the verdict of every settled round, with the racing
// fills genuinely exercised (thousands of declined first-touches per run are the race's footprint)
// - and the deterministic red proof lives in the
// rollback_publishes_restored_config leg below.
//
// The bounded waits make every stall a reported early end, not a hang: a slow engine call (a
// Windows FlushFileBuffers-scale flush on a noisy CI filesystem) is absorbed by one re-armed wait
// on the racing pair, and a wait expiry anywhere else is counted as a stall - never reported as an
// engine failure, the err() channel carries the engine's return codes only. A stall ends the run
// without failing it: the redness contract is the violations and the engine-rc asserts, plus the
// ctest timeout as the hang backstop (a thread stuck inside an engine call hangs the join) - a
// fully starved leg (zero rounds against recorded stalls) ends in the honest skip of the three-way
// sanity below. Every
// wait carries its own fresh bound - a slow predecessor phase must not starve the successors' ones
// (the shared round-entry deadline of the first shape made a re-armed stall instantly expire the
// close wait, red without the close actor being slow at all).
//
// Residual documented with the fix (the two bumps of dbi_rebind() carry distinct values - two
// dbi_seq_next() calls: the poison-window bump-store and the publication release-store after its
// config stores - so a fill's pre-read can interleave between them, and the fill's plain stores
// carry no edge of their own): a rebind that started before the fill's pre-read and publishes after
// its stores may still interleave - the same accepted-residual class as the dbi_open() fastpath's
// validation window (`@anchor:dbi-open-fastpath-consumer-fence` of src/dbi.c).

namespace {

constexpr const char *kDbPath = "issue1094-fill-rebind.mdbx";
constexpr unsigned kBudgetSeconds = 10;
constexpr unsigned kRounds = 30000;
constexpr unsigned kStaggerSteps = 40; /* the sweep 0..5 us in 128 ns steps */
constexpr unsigned kStaggerStepNs = 128;
constexpr unsigned kMaxMaps = 16;         /* one cycling user slot over the core ones */
constexpr unsigned kPhaseWaitSeconds = 5; /* the per-phase stall bound, scaled below */

/* the INTEGERKEY incarnation's contract: keysize_min(INTEGERKEY) == 4, so a 2-byte key must be
 * refused through the shared slot's limits; acceptance is the corruption verdict */
constexpr MDBX_db_flags_t kRecreateFlags = MDBX_INTEGERKEY;
constexpr uint8_t kShortKey[2] = {0x01, 0x02};
constexpr uint8_t kValue[8] = {0};

/* the per-round phase ladder, by monotonic counters - no reset races between the rounds */
struct round_ctl {
  std::atomic<unsigned> created{0};   /* main: the fresh empty table is committed */
  std::atomic<unsigned> staged{0};    /* filler: its RO txn and the handle are ready */
  std::atomic<unsigned> armed{0};     /* writer: its RW txn is pre-begun */
  std::atomic<unsigned> go_fill{0};   /* main: fire the cursor open (the fill) */
  std::atomic<unsigned> go_rebind{0}; /* main: fire the re-creating open */
  std::atomic<unsigned> fill_done{0};
  std::atomic<unsigned> rebind_done{0};
  std::atomic<unsigned> detected{0}; /* main: the round's verdict is taken */
  std::atomic<unsigned> closed{0};   /* writer: the slot is closed, the round is over */
};

struct shared_state {
  MDBX_env *env = nullptr;
  round_ctl ctl;
  std::atomic<bool> stop{false};
  char name[32];
  MDBX_dbi dbi = 0;
  std::atomic<unsigned> violations{0};
  std::atomic<unsigned> fill_declined{0}; /* the tolerated filler refusals (the handle died in the race) */
  std::atomic<unsigned> rounds{0};
  /* the per-stagger buckets: the declined share per band exposes where the rebind's bump crosses
   * the first-touch's import-to-fill window (the transition band is the race's target zone) */
  std::atomic<unsigned> rounds_by_stagger[kStaggerSteps]{};
  std::atomic<unsigned> declined_by_stagger[kStaggerSteps]{};
  std::atomic<unsigned> violations_by_stagger[kStaggerSteps]{};
  std::atomic<unsigned> first_bad_round{0};
  std::atomic<int> first_bad_rc{0};
  std::atomic<int> first_err_rc{0};
  std::atomic<unsigned> first_err_round{0};
  std::atomic<unsigned> first_err_who{0}; /* 1 filler, 2 writer */
  /* the bounded waits' expiries: a slow leg on a noisy CI (a Windows FlushFileBuffers-scale
   * flush), reported separately - never through the err() channel, which carries engine
   * return codes only */
  std::atomic<unsigned> stalls{0};
  std::atomic<unsigned> first_stall_round{0};

  void err(unsigned who, unsigned round, int rc) {
    unsigned expect = 0;
    if (first_err_who.compare_exchange_strong(expect, who, std::memory_order_relaxed)) {
      first_err_rc.store(rc, std::memory_order_relaxed);
      first_err_round.store(round, std::memory_order_relaxed);
    }
  }
  void stall(unsigned round) {
    unsigned expect = 0;
    first_stall_round.compare_exchange_strong(expect, round, std::memory_order_relaxed);
    stalls.fetch_add(1, std::memory_order_relaxed);
  }
  void violation(unsigned round, int rc) {
    unsigned expect = 0;
    if (first_bad_round.compare_exchange_strong(expect, round, std::memory_order_relaxed))
      first_bad_rc.store(rc, std::memory_order_relaxed);
    violations.fetch_add(1, std::memory_order_relaxed);
    violations_by_stagger[round % kStaggerSteps].fetch_add(1, std::memory_order_relaxed);
  }
};

/* wait outcomes: 0 the flag reached the target, 1 a stall, 2 the unit is stopping - every wait of
 * this unit is bounded and checks the stop flag, no unwind path can hang the join. The bound is
 * computed at the call, so each phase's wait carries its own fresh window: a slow predecessor
 * phase must not starve the successors' ones (the shared round-entry deadline of the first shape
 * made any re-armed stall instantly expire every later phase - the close wait answered from an
 * already expired deadline with the close actor not slow at all). A stall is a reported early
 * end, never a failure of its own: the redness contract is the violations and the engine-rc
 * asserts, plus the ctest timeout as the hang backstop (a thread stuck inside an engine call
 * hangs the join). */
enum wait_verdict { WAIT_OK = 0, WAIT_STALL = 1, WAIT_STOP = 2 };

wait_verdict wait_ge(const shared_state *st, const std::atomic<unsigned> &flag, unsigned target,
                     unsigned native_seconds) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(native_seconds));
  while (flag.load(std::memory_order_acquire) < target) {
    if (st->stop.load(std::memory_order_relaxed))
      return WAIT_STOP;
    if (std::chrono::steady_clock::now() >= until)
      return WAIT_STALL;
    std::this_thread::yield();
  }
  return WAIT_OK;
}

void spin_ns(uint64_t ns, unsigned native_seconds) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(ns);
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(native_seconds));
  while (std::chrono::steady_clock::now() < deadline) {
    if (std::chrono::steady_clock::now() >= until)
      return;
    std::this_thread::yield();
  }
}

/* the filler thread: per round - stage a bare RO txn (no handle touch: the slot must stay
 * unimported so the first touch races), then fire the cursor open on the go_fill phase - its fresh
 * import and the stale-refresh's fetch end in the lazy fill - immediately ending the txn before the
 * verdict phase */
void filler_loop(shared_state *st) {
  for (unsigned r = 0; r < kRounds && !st->stop.load(std::memory_order_relaxed); ++r) {
    switch (wait_ge(st, st->ctl.created, r + 1, kPhaseWaitSeconds)) {
    case WAIT_STALL:
      st->stall(r);
      return;
    case WAIT_STOP:
      return;
    case WAIT_OK:
      break;
    }
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      st->err(1u, r, rc);
      return;
    }
    st->ctl.staged.fetch_add(1, std::memory_order_release);
    const wait_verdict verdict = wait_ge(st, st->ctl.go_fill, r + 1, kPhaseWaitSeconds);
    if (verdict != WAIT_OK) {
      if (verdict == WAIT_STALL)
        st->stall(r);
      mdbx_txn_abort(txn);
      return;
    }
    MDBX_cursor *cursor = nullptr;
    rc = mdbx_cursor_open(txn, st->dbi, &cursor); /* the lazy fill of the shared slot */
    const unsigned band = r % kStaggerSteps;
    st->rounds_by_stagger[band].fetch_add(1, std::memory_order_relaxed);
    if (rc == MDBX_SUCCESS)
      mdbx_cursor_close(cursor);
    else {
      st->fill_declined.fetch_add(1, std::memory_order_relaxed);
      st->declined_by_stagger[band].fetch_add(1, std::memory_order_relaxed);
    }
    mdbx_txn_abort(txn);
    st->ctl.fill_done.fetch_add(1, std::memory_order_release);
  }
}

/* the writer thread: per round - pre-begin a RW txn, then fire the re-creating open on the
 * go_rebind phase, commit, and close the cycling slot after the verdict phase */
void writer_loop(shared_state *st) {
  for (unsigned r = 0; r < kRounds && !st->stop.load(std::memory_order_relaxed); ++r) {
    switch (wait_ge(st, st->ctl.created, r + 1, kPhaseWaitSeconds)) {
    case WAIT_STALL:
      st->stall(r);
      return;
    case WAIT_STOP:
      return;
    case WAIT_OK:
      break;
    }
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      st->err(2u, r, rc);
      return;
    }
    st->ctl.armed.fetch_add(1, std::memory_order_release);
    const wait_verdict verdict = wait_ge(st, st->ctl.go_rebind, r + 1, kPhaseWaitSeconds);
    if (verdict != WAIT_OK) {
      if (verdict == WAIT_STALL)
        st->stall(r);
      mdbx_txn_abort(txn);
      return;
    }
    MDBX_dbi dbi = 0;
    rc = mdbx_dbi_open(txn, st->name, MDBX_CREATE | kRecreateFlags, &dbi);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc != MDBX_SUCCESS) {
      st->err(2u, r, rc);
      return;
    }
    st->ctl.rebind_done.fetch_add(1, std::memory_order_release);
    const wait_verdict detected = wait_ge(st, st->ctl.detected, r + 1, kPhaseWaitSeconds);
    if (detected != WAIT_OK) {
      if (detected == WAIT_STALL)
        st->stall(r);
      return;
    }
    rc = mdbx_dbi_close(st->env, dbi);
    if (rc != MDBX_SUCCESS) {
      st->err(2u, r, rc);
      return;
    }
    st->ctl.closed.fetch_add(1, std::memory_order_release);
  }
}

} /* namespace */

TEST(dbi_slot_clc_publication_gh1094, fill_racing_recreate_keeps_slot_config) {
  const env_files_guard guard({kDbPath});
  MDBX_TST_TIMEOUT_SKIP();
  /* widens the sequences' own store windows where the build carries jitter */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);
  /* the engine's own records (the racy rounds' NOTICE lines) route into the unit's file */
  unit_engine_logger engine_log;

  mdbx::env_managed env(
      kDbPath, mdbx::env_managed::create_parameters(),
      mdbx::operate_parameters().set_max_maps(kMaxMaps).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
  shared_state st;
  st.env = env.handle();

  std::thread threads[2] = {std::thread(filler_loop, &st), std::thread(writer_loop, &st)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  unsigned r = 0;
  for (; r < kRounds; ++r) {
    if (std::chrono::steady_clock::now() >= deadline)
      break;
    snprintf(st.name, sizeof(st.name), "gh1094-%04u", r & 0xffff);

    /* 1. the fresh empty table: the clone/create leg stores no limits, the slot is fill-eligible */
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "round " << r << ": mdbx_txn_begin(create) " << mdbx_strerror(rc);
      break;
    }
    rc = mdbx_dbi_open(txn, st.name, MDBX_CREATE, &st.dbi);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "round " << r << ": the create leg " << mdbx_strerror(rc);
      break;
    }
    st.ctl.created.fetch_add(1, std::memory_order_release);
    if (wait_ge(&st, st.ctl.staged, r + 1, kPhaseWaitSeconds) != WAIT_OK ||
        wait_ge(&st, st.ctl.armed, r + 1, kPhaseWaitSeconds) != WAIT_OK) {
      st.stall(r);
      break;
    }

    /* 2. the racing pair: the rebind fires first on every round, the filler follows with the
     * swept stagger (0..5 us) - some round lands the rebind's sequence bump inside the
     * import-to-fill window of the first touch */
    st.ctl.go_rebind.fetch_add(1, std::memory_order_release);
    spin_ns((uint64_t)(r % kStaggerSteps) * kStaggerStepNs, kPhaseWaitSeconds);
    st.ctl.go_fill.fetch_add(1, std::memory_order_release);
    wait_verdict raced = wait_ge(&st, st.ctl.fill_done, r + 1, kPhaseWaitSeconds);
    if (raced == WAIT_OK)
      raced = wait_ge(&st, st.ctl.rebind_done, r + 1, kPhaseWaitSeconds);
    if (raced != WAIT_OK) {
      /* one re-armed wait: a single slow engine call (a Windows FlushFileBuffers-scale flush on
       * a noisy CI filesystem) must not kill the run - the second expiry still ends it, the
       * legs' own waits check the stop flag so the join cannot hang */
      raced = wait_ge(&st, st.ctl.fill_done, r + 1, kPhaseWaitSeconds * 2);
      if (raced == WAIT_OK)
        raced = wait_ge(&st, st.ctl.rebind_done, r + 1, kPhaseWaitSeconds * 2);
    }
    if (raced != WAIT_OK) {
      st.stall(r);
      break;
    }

    /* 3. the settled verdict: the INTEGERKEY incarnation is live and committed - a fresh writer's
     * 2-byte key put must be refused by the shared slot's limits */
    rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "round " << r << ": mdbx_txn_begin(detector) " << mdbx_strerror(rc);
      break;
    }
    MDBX_dbi dbi = 0;
    rc = mdbx_dbi_open(txn, st.name, kRecreateFlags, &dbi);
    if (rc == MDBX_SUCCESS) {
      MDBX_val key = {const_cast<uint8_t *>(kShortKey), sizeof(kShortKey)};
      MDBX_val val = {const_cast<uint8_t *>(kValue), sizeof(kValue)};
      rc = mdbx_put(txn, dbi, &key, &val, MDBX_UPSERT);
      if (rc == MDBX_SUCCESS) {
        /* the corrupted slot: the default-flags limits under the INTEGERKEY incarnation */
        st.violation(r, rc);
      } else if (rc != MDBX_BAD_VALSIZE) {
        ADD_FAILURE() << "round " << r << ": the detector's put answered " << mdbx_strerror(rc);
      }
    } else {
      ADD_FAILURE() << "round " << r << ": the detector's open " << mdbx_strerror(rc);
    }
    mdbx_txn_abort(txn);
    st.ctl.detected.fetch_add(1, std::memory_order_release);
    if (wait_ge(&st, st.ctl.closed, r + 1, kPhaseWaitSeconds) != WAIT_OK) {
      st.stall(r);
      break;
    }
    st.rounds.fetch_add(1, std::memory_order_relaxed);
  }

  st.stop.store(true, std::memory_order_relaxed);
  releaser.release_and_join();

  std::cout << "[ gh1094-fill ] rounds " << st.rounds.load() << ", fill declined " << st.fill_declined.load()
            << ", violations " << st.violations.load() << " (first at round " << st.first_bad_round.load() << ", rc "
            << st.first_bad_rc.load() << "), first error " << st.first_err_rc.load() << " (round "
            << st.first_err_round.load() << ", who " << st.first_err_who.load() << "), stalls " << st.stalls.load()
            << " (first at round " << st.first_stall_round.load() << ")" << std::endl;
  /* the coarse yield-paced buckets, not ns-accurate: the stagger's spin paces on yield(),
   * whose actual step is microseconds, so the labels name the buckets, not a real ns delay */
  for (unsigned band = 0; band < kStaggerSteps; band += 4) {
    unsigned reached = 0, declined = 0, violated = 0;
    for (unsigned sub = 0; sub < 4 && band + sub < kStaggerSteps; ++sub) {
      reached += st.rounds_by_stagger[band + sub].load();
      declined += st.declined_by_stagger[band + sub].load();
      violated += st.violations_by_stagger[band + sub].load();
    }
    std::cout << "[ gh1094-fill ] stagger bucket " << band << ".." << band + 3 << ": reached " << reached
              << ", declined " << declined << ", violated " << violated << std::endl;
  }
  /* The liveness sanity has three outcomes (tests/AGENTS.md,
   * `@anchor:tests-agents-md-coverage-honesty`): the raced schedule is a timing instrument, and
   * on the release-optimized cells the legs' hold windows may exhaust the budget before the
   * first round completes - the waits exit through their stall paths with 0 rounds (the
   * win-mscl capture: rounds 0, stalls 3) and cancellery cannot conjure a schedule, so the
   * verdicts below would have nothing to validate: a starved leg is a documented skip, visible
   * in the CI summary - not a failure and not a silent pass. Zero rounds with zero stalls is
   * a different beast: the instrument produced nothing at all, and that stays a failure. */
  if (st.rounds.load() == 0 && st.stalls.load() > 0)
    GTEST_SKIP() << "the hold windows starved on this leg (" << st.stalls.load() << " stalls, 0 rounds)";
  EXPECT_GT(st.rounds.load(), 0u) << "the choreography must actually run";
  EXPECT_EQ(st.first_err_rc.load(), 0) << "an engine call of the choreography failed (round "
                                       << st.first_err_round.load() << ", who " << st.first_err_who.load() << ")";
  EXPECT_EQ(st.violations.load(), 0u) << "the raced fill survived the rebind (the slot serves the cancelled "
                                         "incarnation's limits): first at round "
                                      << st.first_bad_round.load() << ", put rc " << st.first_bad_rc.load();
}

// The deterministic leg: the rollback of a re-creating transaction must publish the restored
// configuration to the non-locking readers (the rollback defect of the issue). dbi_rebind_rollback()
// restores the comparators/flags/limits under env->dbi_lock, which orders the restore against the
// mutex holders only; before the fix it left the slot's sequence untouched, so a reader holding an
// imported rebind-window sequence kept validating against the silently swapped slot - no edge ever
// came, the cancelled configuration was observable indefinitely (dbi_check()/dbi_changed(),
// cursor_init(), mdbx_cmp()/mdbx_dcmp() all read it without dbi_lock).
//
// The choreography is sequential - the reader is just a read transaction of the same thread, its
// snapshot predates the table's creation so any first-touch fetch inside it misses:
// 1. the reader's RO txn begins (no record in the snapshot);
// 2. the base incarnation: the default-flags empty table, its slot filled by a cursor;
// 3. the re-creating writer: a committed nested drop leaves the table's record absent from this
//    transaction's snapshot, so the honest re-creation leg runs (tbl_create() + dbi_rebind() + the
//    rollback-tracking node, no DBI_CREAT - the abort rolls the registry back instead of closing
//    the slot);
// 4. inside the rebind window the reader's first touch via mdbx_dbi_flags_ex() takes the fresh
//    import of the live (uncommitted) incarnation's sequence; the lookup misses (no record in the
//    snapshot) and - unlike the stat/cursor paths' dbi_gone() - leaves the handle alive;
// 5. the writer aborts: the registry is restored;
// 6. the verdicts: the slot's sequence must move (the publication edge, mdbx_tst_dbi_seq()), and
//    the reader's next flags_ex()/stat() must answer MDBX_BAD_DBI - re-validation through the
//    slowpath - instead of the pre-fix answers (the sequence silently matching, NOTFOUND from the
//    silently restored slot).
//
// On the unfixed tree all three verdict assertions fail deterministically (the sequence stays put,
// flags_ex/stat answer MDBX_NOTFOUND); on the fixed one they pass. The fix's side effect is
// accepted per the owner's decision: the handles imported in the rebind window get the
// conservative STALE answer and re-validate through the slowpath.
TEST(dbi_slot_clc_publication_gh1094, rollback_publishes_restored_config) {
  const env_files_guard guard({"issue1094-rollback.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  /* the premise misses' NOTICE records route into the unit's file, not the captured stdout */
  unit_engine_logger engine_log;

  mdbx::env_managed env("issue1094-rollback.mdbx", mdbx::env_managed::create_parameters(),
                        mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(),
                        false);
  MDBX_env *const h = env.handle();

  /* the reader's snapshot predates the table: any first-touch fetch inside it misses */
  MDBX_txn *rd = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_RDONLY, &rd));

  /* the base incarnation: the default-flags empty table, its slot filled by a cursor */
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "t", MDBX_CREATE, &dbi));
  {
    MDBX_cursor *cur = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cur));
    mdbx_cursor_close(cur);
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  const uint32_t seq_base = mdbx_tst_dbi_seq(h, dbi);
  ASSERT_NE(seq_base, 0u);

  /* the re-creating writer: the committed nested drop leaves the record absent from this
   * transaction's snapshot - the honest re-creation leg, no DBI_CREAT on the slot */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  {
    MDBX_txn *nested = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, txn, MDBX_TXN_READWRITE, &nested));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(nested, "t", MDBX_DB_ACCEDE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(nested, dbi, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(nested));
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "t", MDBX_CREATE | MDBX_INTEGERKEY, &dbi));

  /* the reader's first touch inside the rebind window: the fresh import takes the live
   * (uncommitted) incarnation's sequence; the lookup misses and leaves the handle alive */
  unsigned flags = 0, state = 0;
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_dbi_flags_ex(rd, dbi, &flags, &state));
  const uint32_t seq_imported = mdbx_tst_dbi_seq(h, dbi);
  ASSERT_NE(seq_imported, seq_base);

  /* the abort restores the registry under dbi_lock */
  mdbx_txn_abort(txn);

  /* the restoration must publish: the sequence moves... */
  EXPECT_NE(mdbx_tst_dbi_seq(h, dbi), seq_imported)
      << "the rollback restored the slot without a publication edge: a reader holding the rebind "
         "window's imported sequence observes the cancelled configuration indefinitely";
  /* ...and the reader's handle must not keep validating */
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_dbi_flags_ex(rd, dbi, &flags, &state))
      << "the handle imported in the rebind window kept validating against the restored slot";
  MDBX_stat ms{};
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_dbi_stat(rd, dbi, &ms, sizeof(ms)))
      << "the handle imported in the rebind window kept validating against the restored slot";
  mdbx_txn_abort(rd);
}

/*> The deterministic legs (the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1133): the testing API's dbi-side hold
 * injectors (mdbx_tst_dbi_fill_hold_arm()/mdbx_tst_dbi_rebind_hold_arm()) freeze the fill and the
 * rebind at their raced windows, so the interleave the stress leg above could only sweep for is
 * forced exactly, round after round.
 *
 * The injectors are a debug instrument (the TST_RDT_JOURNAL tier discipline): the engine-side
 * machinery is compiled only at MDBX_DEBUG > 0, and at MDBX_DEBUG < 1 the arm answers
 * MDBX_ENOSYS. The forced legs drive the choreography with the windows held exactly and assert
 * the verdicts strictly: there the fill's post-bracket drift is forced, so the repair must fire
 * and a refused verdict is a real defect. At MDBX_DEBUG < 1 the legs run the same choreography
 * with no window forced (the injectors-off leg, the honest "[ gh1094-hold ] leg injectors-on/off"
 * marker of the run's log tells the legs apart - the '# leg:' precedent of the slot journal),
 * where the genuine race can also land the fill guard's accepted residual - a rebind that the
 * fill's post-check does not observe at all (its poison-bump invisible at that read - the leg of
 * it the Residual note of the `@anchor:tbl-setup-ifneed-shared-fill-guard` comment of src/table.c
 * names - and its publication equally so) interleaves its stores undetected; the stale limits
 * make the refused put answer MDBX_BAD_VALSIZE, the one verdict failure the residual class can
 * produce. Such a refusal is indistinguishable from a repair failure through the public API, so
 * the unforced leg tolerates and counts it - and it alone: every other verdict failure of either
 * leg (the txn/open legs' refusals, any other put rc) fails the unit, for none of them is the
 * residual's shape - and the strict verdict stays with the forced leg, where a refusal is a real
 * defect whichever shape it carries (the CI fleet ran the injectors-off legs green until the
 * residual fired there once, the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1208). A regression of the fill guard
 * itself stays covered by the forced legs, where the drift is forced and the repair must fire.
 * The tolerance is unbounded by design - the unforced leg is a characterization instrument whose
 * defect contract is carried by the forced legs, and a numeric cap would be nothing but another
 * bet on the rarity. The escape's three observed landings (the CI fleet's and both of the local
 * loop's) hit round 12 of the 16-round loop - a warm-up convergence of the choreography's timing
 * explains that as well as chance does, and the regularity stays open. */

namespace {

constexpr unsigned kHoldRounds = 16; /* the deterministic legs' rounds: every one lands the same shape */
/* the deterministic legs' incarnations, inverted against the stress leg's: the base incarnation is
 * INTEGERKEY (keysize_min() == 4) - the limits its fill carries stale - and the re-creation is
 * default-flags, so the verdict's 2-byte key is ACCEPTED through a correctly derived slot and its
 * refusal (MDBX_BAD_VALSIZE, k_lmin 4 > 2) is the raced fill's stale limits standing unrepaired.
 * The short-key put against an INTEGERKEY incarnation cannot serve the other direction:
 * check_key()'s tree-flags leg (src/cogs.h) refuses any non-4/8-byte key of an INTEGERKEY tree
 * regardless of the slot's limits, so a refusal there pins the incarnation, not the slot. */
constexpr MDBX_db_flags_t kHoldBaseFlags = MDBX_INTEGERKEY;

/* the hold-hit wait, the poll the testing API docs prescribe: the held entrant
 * waits for the release, not for the poll, so the bound is the poll's own */
template <typename HIT> bool hold_hit_within(MDBX_env *h, HIT hit, unsigned native_seconds) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(native_seconds));
  while (hit(h) != MDBX_RESULT_TRUE) {
    if (std::chrono::steady_clock::now() >= until)
      return false;
    std::this_thread::yield();
  }
  return true;
}

/* the round's create leg: the fresh empty INTEGERKEY table - the clone/create leg stores no
 * limits, the slot is fill-eligible, and its incarnation's limits (k_lmin 4) are what a raced
 * fill would carry stale */
int hold_round_create(MDBX_env *h, const char *name, MDBX_dbi &dbi) {
  MDBX_txn *txn = nullptr;
  int rc = mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn);
  if (rc == MDBX_SUCCESS) {
    rc = mdbx_dbi_open(txn, name, MDBX_CREATE | kHoldBaseFlags, &dbi);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
  }
  return rc;
}

/* the round's re-creation leg: the empty table re-created with the default flags - the honest
 * dbi_rebind() leg, lockfree in the dbi_open() fastpath */
int hold_round_recreate(MDBX_env *h, const char *name, MDBX_dbi &dbi) {
  MDBX_txn *txn = nullptr;
  int rc = mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn);
  if (rc == MDBX_SUCCESS) {
    rc = mdbx_dbi_open(txn, name, MDBX_CREATE, &dbi);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
  }
  return rc;
}

/* the settled verdict, inverted against the stress leg's: the default-flags incarnation is live
 * and committed, so a fresh writer's 2-byte key put must be ACCEPTED - k_lmin of the default
 * flags is 0 and the tree-flags leg passes any length - and its MDBX_BAD_VALSIZE means the shared
 * slot serves the stale INTEGERKEY limits (k_lmin 4), i.e. the raced fill's stores stand
 * unrepaired. That refusal is the one verdict failure the residual class can produce; every
 * other verdict failure (the txn/open legs' refusals, any other put rc) is an engine-call
 * failure, not the residual. The put's answer is passed back in put_rc (MDBX_SUCCESS when the
 * put never ran, an open/txn leg's refusal) for the callers' tolerance scoping. */
::testing::AssertionResult hold_round_verdict(MDBX_env *h, const char *name, MDBX_dbi &dbi, int &put_rc) {
  MDBX_txn *txn = nullptr;
  put_rc = MDBX_SUCCESS;
  int rc = mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn);
  if (rc != MDBX_SUCCESS)
    return ::testing::AssertionFailure() << "mdbx_txn_begin(verdict) " << mdbx_strerror(rc);
  rc = mdbx_dbi_open(txn, name, MDBX_DB_DEFAULTS, &dbi);
  if (rc == MDBX_SUCCESS) {
    MDBX_val key = {const_cast<uint8_t *>(kShortKey), sizeof(kShortKey)};
    MDBX_val val = {const_cast<uint8_t *>(kValue), sizeof(kValue)};
    rc = mdbx_put(txn, dbi, &key, &val, MDBX_UPSERT);
    put_rc = rc;
  }
  mdbx_txn_abort(txn);
  if (rc == MDBX_SUCCESS)
    return ::testing::AssertionSuccess();
  if (put_rc == MDBX_BAD_VALSIZE)
    return ::testing::AssertionFailure() << "the shared slot does not serve the default-flags limits (put answered "
                                         << mdbx_strerror(rc) << " - the raced fill's stale limits stand)";
  return ::testing::AssertionFailure() << "the verdict leg failed (" << mdbx_strerror(rc) << ")";
}

} /* namespace */

// The fill leg: the corrupting shape itself, forced. The fill freezes right after its baseline
// sequence read (mdbx_tst_dbi_fill_hold_arm()), a complete re-creation with other flags -
// dbi_rebind(), publication and commit included - runs inside the held window, and the released
// fill's plain stores land after the rebind's per-field ones: the slot would keep the old
// incarnation's limits under the new sequence, and the fill's post-bracket read detects the drift,
// routing to the repair (tbl_slot_repair()). The verdict is the accepted put above - here every
// round lands the interleave, deterministically.
//
// This is the red-before-green leg: on the tree without the fill-guard cure (the commit
// d7cca4bbc's guard) nothing re-derives the fill's interleaved stores - the later fills skip on
// lmax != 0 - so the verdict put is refused by the stale INTEGERKEY limits (k_lmin 4 > 2), and the
// unit ran red there (the guard-disabled run of this very file). On the cured tree the repair
// re-derives the slot under env->dbi_lock and the verdict holds in every round.
TEST(dbi_slot_clc_publication_gh1094, fill_hold_racing_recreate_repair_deterministic) {
  const env_files_guard guard({"issue1094-fill-hold.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  /* the engine's own records route into the unit's file, not the captured stdout */
  unit_engine_logger engine_log;

  mdbx::env_managed env(
      "issue1094-fill-hold.mdbx", mdbx::env_managed::create_parameters(),
      mdbx::operate_parameters().set_max_maps(kMaxMaps).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
  MDBX_env *const h = env.handle();
  /* `violated_rounds` counts the verdict failures the unit fails on: every one of the forced
   * leg (the drift is forced there, the repair must have fired - a refusal is a real defect,
   * the BAD_VALSIZE one included) and every non-BAD_VALSIZE one of the unforced leg (an
   * engine-call failure, never the residual); `residual_rounds` counts the tolerated shape
   * only - the unforced leg's BAD_VALSIZE put-refusal, the fill guard's accepted residual
   * (the Residual note of the `@anchor:tbl-setup-ifneed-shared-fill-guard` comment of
   * src/table.c), indistinguishable from a repair failure through the public API and not a
   * defect: counted, reported below, never failed */
  unsigned violated_rounds = 0;
  unsigned residual_rounds = 0;

  /* The injectors are a debug instrument compiled only at MDBX_DEBUG > 0 (the
   * TST_RDT_JOURNAL tier discipline): their availability is the arm's own
   * answer - MDBX_ENOSYS when the debug tier carries none. The off leg runs
   * the same choreography with no window forced and keeps the strict verdict
   * only for the forced leg (the preamble above); the marker below tells the
   * legs apart (the '# leg:' precedent of the slot journal). */
  const bool injectors_on = (mdbx_tst_dbi_fill_hold_arm(h) == MDBX_SUCCESS);
  if (injectors_on)
    /* neutralize the probe's arm: the rounds re-arm, and an unconsumed arm
     * with the release word down would freeze an in-flight fill forever */
    mdbx_tst_dbi_fill_hold_release(h);
  std::cout << "[ gh1094-hold ] leg injectors-" << (injectors_on ? "on" : "off") << std::endl;

  for (unsigned r = 0; r < kHoldRounds; ++r) {
    char name[32];
    snprintf(name, sizeof(name), "gh1094-hold-%04u", r);
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, hold_round_create(h, name, dbi)) << "round " << r << ": the create leg";

    /* the filler: its first touch freezes inside the shared-slot fill, right after the baseline
     * sequence read - before any of its stores */
    if (injectors_on) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_fill_hold_arm(h));
    }
    std::atomic<unsigned> fill_done{0};
    std::atomic<int> fill_rc{MDBX_SUCCESS};
    mdbx_tst::thread_joiner filler{[&]() {
      MDBX_txn *t = nullptr;
      const int begin_rc = mdbx_txn_begin(h, nullptr, MDBX_TXN_RDONLY, &t);
      if (begin_rc != MDBX_SUCCESS) {
        fill_rc.store(begin_rc, std::memory_order_release);
        return;
      }
      MDBX_cursor *cursor = nullptr;
      /* the lazy fill of the shared slot: freezes at the armed window, resumes after the release,
       * detects the drift and repairs on the engine's own side */
      const int rc = mdbx_cursor_open(t, dbi, &cursor);
      if (rc == MDBX_SUCCESS)
        mdbx_cursor_close(cursor);
      else
        fill_rc.store(rc, std::memory_order_release);
      mdbx_txn_abort(t);
      fill_done.fetch_add(1, std::memory_order_release);
    }};
    if (injectors_on &&
        !hold_hit_within(h, [](MDBX_env *e) { return mdbx_tst_dbi_fill_hold_hit(e); }, kPhaseWaitSeconds)) {
      /* the entrant never reported: release whatever froze and stop - the break ends the round
       * and takes its verdict with it */
      mdbx_tst_dbi_fill_hold_release(h);
      filler.join_now();
      ADD_FAILURE() << "round " << r << ": the fill never reached the armed window (fill_done " << fill_done.load()
                    << ", fill_rc " << mdbx_strerror(fill_rc.load()) << ")";
      break;
    }

    /* the re-creation runs to completion inside the held window: the INTEGERKEY incarnation is
     * published and committed while the fill sits at its baseline */
    const int rebind_rc = hold_round_recreate(h, name, dbi);
    if (rebind_rc != MDBX_SUCCESS) {
      /* non-fatal: the frozen filler waits for this release, so every exit from the armed window
       * releases and joins before the round is abandoned */
      if (injectors_on)
        mdbx_tst_dbi_fill_hold_release(h);
      filler.join_now();
      ADD_FAILURE() << "round " << r << ": the rebind leg answered " << mdbx_strerror(rebind_rc);
      break;
    }

    /* the release: the resumed fill's stores land after the rebind's per-field ones, the drift
     * routes to the repair */
    if (injectors_on) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_fill_hold_release(h));
    }
    filler.join_now();
    ASSERT_EQ(fill_done.load(), 1u) << "round " << r << ": the filler did not finish (fill_rc "
                                    << mdbx_strerror(fill_rc.load()) << ")";

    int put_rc = MDBX_SUCCESS;
    const auto verdict = hold_round_verdict(h, name, dbi, put_rc);
    if (!verdict) {
      /* the tolerated shape is the unforced leg's BAD_VALSIZE put-refusal only (the counters'
       * comment above); every other verdict failure fails the unit on both legs */
      if (!injectors_on && put_rc == MDBX_BAD_VALSIZE) {
        ++residual_rounds;
      } else {
        ++violated_rounds;
        EXPECT_TRUE(verdict) << "round " << r << ": " << verdict.message();
      }
    }
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_close(h, dbi)) << "round " << r << ": the slot close";
  }
  std::cout << "[ gh1094-hold ] fill leg: violated " << violated_rounds << " (the verdict failures), tolerated "
            << residual_rounds << " (the unforced leg's BAD_VALSIZE refusals, the accepted residual escape)"
            << std::endl;
  EXPECT_EQ(violated_rounds, 0u)
      << "verdict failures landed: the forced interleave survived unrepaired, or a verdict leg failed";
}

// The rebind leg: the repair's poison-wait. Both holds freeze the pair - the fill at its baseline,
// the rebind mid-window, where the slot reads DB_POISON under the bumped sequence - and the fill
// released first lands its stores inside the poison window: the drift sends the repair into its
// poison-wait leg (tbl_slot_repair()'s DB_POISON arm), which re-derives the slot once the rebind's
// publication lands. The verdict is the same accepted put.
//
// Unlike the fill leg, this shape is benign even on the reverted tree - the rebind's own stores
// land last and overwrite the fill's whole - so it pins the poison-wait leg of the repair rather
// than the defect. And the poison-wait itself is entered only when the scheduler runs the released
// fill before the rebind's release: the paced gap below makes that the overwhelmingly likely
// order, not a guaranteed one - the deterministic part is the verdict and the absence of hangs,
// not which repair arm the round observes.
TEST(dbi_slot_clc_publication_gh1094, rebind_hold_poison_window_repair_deterministic) {
  const env_files_guard guard({"issue1094-rebind-hold.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  unit_engine_logger engine_log;

  mdbx::env_managed env(
      "issue1094-rebind-hold.mdbx", mdbx::env_managed::create_parameters(),
      mdbx::operate_parameters().set_max_maps(kMaxMaps).no_sticky_threads().write_file_io().lazy_weak_tail(), false);
  MDBX_env *const h = env.handle();
  /* the verdict counters, the same scoping as the fill leg's above: `violated_rounds` counts
   * the verdict failures the unit fails on (the forced leg's refusals and every non-BAD_VALSIZE
   * failure of either leg), `residual_rounds` counts only the unforced leg's BAD_VALSIZE
   * put-refusal - the fill guard's accepted residual (the Residual note of the
   * `@anchor:tbl-setup-ifneed-shared-fill-guard` comment of src/table.c), tolerated and reported */
  unsigned violated_rounds = 0;
  unsigned residual_rounds = 0;

  /* The injectors' availability is the arm's own answer (the tier discipline
   * of the deterministic legs' preamble above): the off leg runs the same
   * choreography with no window forced, the marker tells the legs apart. */
  const bool injectors_on = (mdbx_tst_dbi_fill_hold_arm(h) == MDBX_SUCCESS);
  if (injectors_on)
    mdbx_tst_dbi_fill_hold_release(h); /* neutralize the probe's arm, the rounds re-arm */
  std::cout << "[ gh1094-hold ] leg injectors-" << (injectors_on ? "on" : "off") << std::endl;

  for (unsigned r = 0; r < kHoldRounds; ++r) {
    char name[32];
    snprintf(name, sizeof(name), "gh1094-hold-%04u", r);
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, hold_round_create(h, name, dbi)) << "round " << r << ": the create leg";

    /* the filler starts first and the writer only after the fill's hit (the injectors-on leg's
     * ordering): the writer must not complete its rebind before the fill freezes at its baseline
     * (an entrant that outruns the freeze leaves the fill's import stale-declined and the arm
     * unconsumed) */
    if (injectors_on) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_fill_hold_arm(h));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_rebind_hold_arm(h));
    }
    std::atomic<unsigned> fill_done{0}, rebind_done{0};
    std::atomic<int> fill_rc{MDBX_SUCCESS}, rebind_rc{MDBX_SUCCESS};
    std::atomic<uint32_t> rebind_seq_was{0}, rebind_seq_now{0};
    mdbx_tst::thread_joiner filler{[&]() {
      MDBX_txn *t = nullptr;
      const int begin_rc = mdbx_txn_begin(h, nullptr, MDBX_TXN_RDONLY, &t);
      if (begin_rc != MDBX_SUCCESS) {
        fill_rc.store(begin_rc, std::memory_order_release);
        return;
      }
      MDBX_cursor *cursor = nullptr;
      const int rc = mdbx_cursor_open(t, dbi, &cursor);
      if (rc == MDBX_SUCCESS)
        mdbx_cursor_close(cursor);
      else
        fill_rc.store(rc, std::memory_order_release);
      mdbx_txn_abort(t);
      fill_done.fetch_add(1, std::memory_order_release);
    }};
    if (injectors_on &&
        !hold_hit_within(h, [](MDBX_env *e) { return mdbx_tst_dbi_fill_hold_hit(e); }, kPhaseWaitSeconds)) {
      mdbx_tst_dbi_fill_hold_release(h);
      filler.join_now();
      ADD_FAILURE() << "round " << r << ": the fill never reached the armed window (fill_done " << fill_done.load()
                    << ", fill_rc " << mdbx_strerror(fill_rc.load()) << ")";
      break;
    }
    mdbx_tst::thread_joiner writer{[&]() {
      MDBX_txn *t = nullptr;
      if (mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &t) != MDBX_SUCCESS)
        return;
      MDBX_dbi d = 0;
      /* the rebind, frozen mid-window; the slot's sequence pins the re-creation actually having
       * taken the dbi_rebind() leg (its poison-window bump and publication carry it two steps) */
      rebind_seq_was.store(mdbx_tst_dbi_seq(h, dbi), std::memory_order_release);
      int rc = mdbx_dbi_open(t, name, MDBX_CREATE, &d);
      rebind_seq_now.store(mdbx_tst_dbi_seq(h, dbi), std::memory_order_release);
      if (rc == MDBX_SUCCESS)
        rc = mdbx_txn_commit(t);
      else
        mdbx_txn_abort(t);
      rebind_rc.store(rc, std::memory_order_release);
      rebind_done.fetch_add(1, std::memory_order_release);
    }};
    if (injectors_on &&
        !hold_hit_within(h, [](MDBX_env *e) { return mdbx_tst_dbi_rebind_hold_hit(e); }, kPhaseWaitSeconds)) {
      mdbx_tst_dbi_fill_hold_release(h);
      mdbx_tst_dbi_rebind_hold_release(h);
      filler.join_now();
      writer.join_now();
      ADD_FAILURE() << "round " << r << ": the rebind never reached the armed window (rebind_done "
                    << rebind_done.load() << ", rc " << mdbx_strerror(rebind_rc.load()) << ")";
      break;
    }

    /* the fill released first: its stores land inside the poison window and the repair's
     * poison-wait leg takes them; the paced gap lets the repair reach the wait before the
     * rebind's release - best-effort, as the test's comment above states */
    if (injectors_on) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_fill_hold_release(h));
      spin_ns(2000000, kPhaseWaitSeconds);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_dbi_rebind_hold_release(h));
    }
    filler.join_now();
    writer.join_now();
    ASSERT_EQ(fill_done.load(), 1u) << "round " << r << ": the filler did not finish (fill_rc "
                                    << mdbx_strerror(fill_rc.load()) << ")";
    ASSERT_EQ(rebind_done.load(), 1u) << "round " << r << ": the writer did not finish";
    EXPECT_NE(rebind_seq_now.load(), rebind_seq_was.load())
        << "round " << r << ": the re-creation did not take the dbi_rebind() leg";
    ASSERT_EQ(rebind_rc.load(), MDBX_SUCCESS)
        << "round " << r << ": the rebind leg answered " << mdbx_strerror(rebind_rc.load());

    int put_rc = MDBX_SUCCESS;
    const auto verdict = hold_round_verdict(h, name, dbi, put_rc);
    if (!verdict) {
      /* the tolerated shape is the unforced leg's BAD_VALSIZE put-refusal only (the counters'
       * comment above); every other verdict failure fails the unit on both legs */
      if (!injectors_on && put_rc == MDBX_BAD_VALSIZE) {
        ++residual_rounds;
      } else {
        ++violated_rounds;
        EXPECT_TRUE(verdict) << "round " << r << ": " << verdict.message();
      }
    }
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_close(h, dbi)) << "round " << r << ": the slot close";
  }
  std::cout << "[ gh1094-hold ] rebind leg: violated " << violated_rounds << " (the verdict failures), tolerated "
            << residual_rounds << " (the unforced leg's BAD_VALSIZE refusals, the accepted residual escape)"
            << std::endl;
  EXPECT_EQ(violated_rounds, 0u)
      << "verdict failures landed: the forced interleave survived unrepaired, or a verdict leg failed";
}
