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
// fresh empty table (the clone/create leg stores no limits, so the slot is fill-eligible), the filler
// thread opens a cursor (the fill of tbl_setup_ifneed()), and the writer thread re-creates the empty
// table with MDBX_INTEGERKEY (the dbi_rebind() leg: the flags differ, the table is empty). The two
// fire on a per-round handshake with a swept stagger (the order alternates, the delay sweeps 0..3 us
// in 128 ns steps), centering the rebind's sequence bump inside the fill's store window. The verdict
// is taken after the round settles, deterministically: with the INTEGERKEY incarnation live and
// committed, a fresh writer's put of a 2-byte key must answer MDBX_BAD_VALSIZE (keysize_min() of
// INTEGERKEY is 4) - an acceptance means the slot serves the default-flags limits under the
// INTEGERKEY incarnation, i.e. the raced fill survived. On the fixed tree the drift detection routes
// the raced fill to the repair and the verdict holds; on the unfixed tree the acceptance fires
// probabilistically - the interleaving of two threads' individual stores cannot be forced from
// outside the library (the testing API carries no dbi-side delay injectors, unlike the lck hooks of
// first-open-choice-race-gh0891), so this leg is an honestly-marked stress in the gh1048 precedent:
// the red proof is a counter firing under load, the green direction is asserted as the verdict of
// every settled round. The MDBX_DBG_JITTER arm (a no-op where the build carries no MDBX_DEBUG,
// silently dropped as in reader-slot-producer-fence-gh1048) widens the windows where available, since
// jitter4testing() sits inside the atomic accesses of the sequences themselves.
//
// Residual documented with the fix (the two bumps of dbi_rebind() carry distinct values - two
// dbi_seq_next() calls: the poison-window bump-store and the publication release-store after its
// config stores - so a fill's pre-read can interleave between them, and the fill's plain stores
// carry no edge of their own): a rebind that started before the fill's pre-read and publishes after
// its stores may still interleave - the same accepted-residual class as the dbi_open() fastpath's
// validation window (`@anchor:dbi-open-fastpath-consumer-fence` of src/dbi.c). The deterministic
// rollback-publication leg of this issue lives in the rollback_publishes_restored_config test.

namespace {

constexpr const char *kDbPath = "issue1094-fill-rebind.mdbx";
constexpr unsigned kBudgetSeconds = 10;
constexpr unsigned kRounds = 1500;
constexpr unsigned kStaggerSteps = 24;          /* the sweep 0..3 us in 128 ns steps */
constexpr unsigned kStaggerStepNs = 128;
constexpr unsigned kMaxMaps = 16;               /* one cycling user slot over the core ones */
constexpr unsigned kPhaseWaitSeconds = 5;       /* the per-phase stall bound, scaled below */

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
  std::atomic<unsigned> first_bad_round{0};
  std::atomic<int> first_bad_rc{0};
  std::atomic<int> first_err_rc{0};
  std::atomic<unsigned> first_err_round{0};
  std::atomic<unsigned> first_err_who{0}; /* 1 filler, 2 writer */

  void err(unsigned who, unsigned round, int rc) {
    unsigned expect = 0;
    if (first_err_who.compare_exchange_strong(expect, who, std::memory_order_relaxed)) {
      first_err_rc.store(rc, std::memory_order_relaxed);
      first_err_round.store(round, std::memory_order_relaxed);
    }
  }
  void violation(unsigned round, int rc) {
    unsigned expect = 0;
    if (first_bad_round.compare_exchange_strong(expect, round, std::memory_order_relaxed))
      first_bad_rc.store(rc, std::memory_order_relaxed);
    violations.fetch_add(1, std::memory_order_relaxed);
  }
};

/* wait outcomes: 0 the flag reached the target, 1 a stall, 2 the unit is stopping - every wait of
 * this unit is bounded and checks the stop flag, no unwind path can hang the join */
enum wait_verdict { WAIT_OK = 0, WAIT_STALL = 1, WAIT_STOP = 2 };

wait_verdict wait_ge(const shared_state *st, const std::atomic<unsigned> &flag, unsigned target,
                     const std::chrono::steady_clock::time_point &until) {
  while (flag.load(std::memory_order_acquire) < target) {
    if (st->stop.load(std::memory_order_relaxed))
      return WAIT_STOP;
    if (std::chrono::steady_clock::now() >= until)
      return WAIT_STALL;
    std::this_thread::yield();
  }
  return WAIT_OK;
}

void spin_ns(uint64_t ns, const std::chrono::steady_clock::time_point &until) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(ns);
  while (std::chrono::steady_clock::now() < deadline) {
    if (std::chrono::steady_clock::now() >= until)
      return;
    std::this_thread::yield();
  }
}

/* the filler thread: per round - stage a RO txn with a bound handle, then fire the cursor open
 * (the lazy fill) on the go_fill phase, immediately ending its txn before the verdict phase */
void filler_loop(shared_state *st) {
  for (unsigned r = 0; r < kRounds && !st->stop.load(std::memory_order_relaxed); ++r) {
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kPhaseWaitSeconds));
    switch (wait_ge(st, st->ctl.created, r + 1, until)) {
    case WAIT_STALL:
      st->err(1u, r, -1);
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
    MDBX_dbi dbi = 0;
    rc = mdbx_dbi_open(txn, st->name, MDBX_DB_ACCEDE, &dbi);
    if (rc != MDBX_SUCCESS) {
      st->err(1u, r, rc);
      mdbx_txn_abort(txn);
      return;
    }
    st->ctl.staged.fetch_add(1, std::memory_order_release);
    const wait_verdict verdict = wait_ge(st, st->ctl.go_fill, r + 1, until);
    if (verdict != WAIT_OK) {
      if (verdict == WAIT_STALL)
        st->err(1u, r, -1);
      mdbx_txn_abort(txn);
      return;
    }
    MDBX_cursor *cursor = nullptr;
    rc = mdbx_cursor_open(txn, dbi, &cursor); /* the lazy fill of the shared slot */
    if (rc == MDBX_SUCCESS)
      mdbx_cursor_close(cursor);
    else
      st->fill_declined.fetch_add(1, std::memory_order_relaxed);
    mdbx_txn_abort(txn);
    st->ctl.fill_done.fetch_add(1, std::memory_order_release);
  }
}

/* the writer thread: per round - pre-begin a RW txn, then fire the re-creating open on the
 * go_rebind phase, commit, and close the cycling slot after the verdict phase */
void writer_loop(shared_state *st) {
  for (unsigned r = 0; r < kRounds && !st->stop.load(std::memory_order_relaxed); ++r) {
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kPhaseWaitSeconds));
    switch (wait_ge(st, st->ctl.created, r + 1, until)) {
    case WAIT_STALL:
      st->err(2u, r, -1);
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
    const wait_verdict verdict = wait_ge(st, st->ctl.go_rebind, r + 1, until);
    if (verdict != WAIT_OK) {
      if (verdict == WAIT_STALL)
        st->err(2u, r, -1);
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
    if (wait_ge(st, st->ctl.detected, r + 1, until) != WAIT_OK) {
      st->err(2u, r, -1);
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
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDbPath});
  /* widens the sequences' own store windows where the build carries jitter */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);

  mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters(),
                        mdbx::operate_parameters().set_max_maps(kMaxMaps).no_sticky_threads().write_file_io(), false);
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
    const auto until = deadline;
    if (wait_ge(&st, st.ctl.staged, r + 1, until) != WAIT_OK || wait_ge(&st, st.ctl.armed, r + 1, until) != WAIT_OK) {
      ADD_FAILURE() << "round " << r << ": the staging stalled or stopped";
      break;
    }

    /* 2. the racing pair, with the swept stagger: the order alternates, the delay sweeps
     * 0..3 us - some round lands the rebind's sequence bump inside the fill's stores */
    const bool rebind_first = (r & 1) != 0;
    if (rebind_first) {
      st.ctl.go_rebind.fetch_add(1, std::memory_order_release);
      spin_ns((uint64_t)(r % kStaggerSteps) * kStaggerStepNs, until);
      st.ctl.go_fill.fetch_add(1, std::memory_order_release);
    } else {
      st.ctl.go_fill.fetch_add(1, std::memory_order_release);
      spin_ns((uint64_t)(r % kStaggerSteps) * kStaggerStepNs, until);
      st.ctl.go_rebind.fetch_add(1, std::memory_order_release);
    }
    if (wait_ge(&st, st.ctl.fill_done, r + 1, until) != WAIT_OK ||
        wait_ge(&st, st.ctl.rebind_done, r + 1, until) != WAIT_OK) {
      ADD_FAILURE() << "round " << r << ": the racing legs stalled or stopped";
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
    if (wait_ge(&st, st.ctl.closed, r + 1, until) != WAIT_OK) {
      ADD_FAILURE() << "round " << r << ": the close stalled or stopped";
      break;
    }
    st.rounds.fetch_add(1, std::memory_order_relaxed);
  }

  st.stop.store(true, std::memory_order_relaxed);
  releaser.release_and_join();

  std::cout << "[ gh1094-fill ] rounds " << st.rounds.load() << ", fill declined " << st.fill_declined.load()
            << ", violations " << st.violations.load() << " (first at round " << st.first_bad_round.load() << ", rc "
            << st.first_bad_rc.load() << "), first error " << st.first_err_rc.load() << " (round "
            << st.first_err_round.load() << ", who " << st.first_err_who.load() << ")" << std::endl;
  EXPECT_GT(st.rounds.load(), 0u) << "the choreography must actually run";
  EXPECT_EQ(st.first_err_rc.load(), 0) << "an engine call of the choreography failed (round "
                                       << st.first_err_round.load() << ", who " << st.first_err_who.load() << ")";
  EXPECT_EQ(st.violations.load(), 0u) << "the raced fill survived the rebind (the slot serves the cancelled "
                                         "incarnation's limits): first at round "
                                      << st.first_bad_round.load() << ", put rc " << st.first_bad_rc.load();
}
