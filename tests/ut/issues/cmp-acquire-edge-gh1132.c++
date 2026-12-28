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
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1132
//
// The public comparators mdbx_cmp()/mdbx_dcmp() read the shared dbi-slot's clc (the comparator
// fields of env->kvs[]) which a concurrent re-creation (dbi_rebind()) or a rollback-restore
// (dbi_rebind_rollback()) swaps - the writer-side release-stores of the bumped sequence carry the
// publication edge (issues #1094/#1116). The reader-side edge lived only inside the tASSERT0()
// wrapper (the dbi_changed() mirror, dbi.h), which the release builds compile away: a release
// reader could dereference the comparator in a state unboundedly stale relative to the publication
// (ADD-5 of the atomics audit: the edge must exist on both sides). The fix plants the always-on
// acquire load of the slot's sequence before the dereference, in both functions
// (`@anchor:mdbx-cmp-reader-publication-edge` of src/api-misc.c).
//
// The red direction is honestly marked (the gh1048/gh1094 precedent): the raced window is
// microseconds wide and the testing API carries no comparator-swap injector, so no leg of this
// unit is deterministically red on the unfixed code - on x86-64's TSO, and practically on the
// arm64 cells whose relaxed order the MP litmus probe demonstrated (the memory-order cells are
// where a red proof of such an edge could come from), the stale dereference is not observed in
// runs. What the unit pins deterministically is the validity contract around the edge: the slot's
// sequence moves with every publication (mdbx_tst_dbi_seq(), the writer-side edge), and the sign of
// every settled cmp/dcmp verdict follows the comparator of the currently published incarnation -
// never a zero for two items that differ in both the lexical and the reverse order. The verdicts
// are pinned by their sign alone, never by libc's magnitude: the public contract (mdbx.h) is
// `< 0 / 0 / > 0`, and the default ncmp_lexical/ncmp_lenfast return memcmp()'s raw result, whose
// magnitude POSIX/ISO leaves implementation-defined (glibc 2.39 on AMD EPYC returned -8355839 for
// the equal-length data near the end of a memory page - issues
// https://github.com/Mithril-mine/libmdbx-devel/issues/1303 and
// https://github.com/Mithril-mine/libmdbx-devel/issues/1308).
//
// The verdicts on a stale handle (the handle imported before the rebinds and never re-validated)
// are callable only in the checking-off builds: in the checking builds (MDBX_CHECKING >= 1, the
// Debug cells by default) the debug form of this same edge - tASSERT0()'s dbi_changed() mirror -
// panics on a stale handle by design, so a cmp/dcmp call there would trip the debug edge instead
// of testing the release one. Those legs skip with the reason where checking is on; the
// release/checking-off cells carry them (tests/AGENTS.md, "Coverage honesty").

namespace {

/* The full option token `CHECKING=0`, exactly as src/global.c emits it into mdbx_build.options
 * (the tokens carry no MDBX_ prefix) - the only seam a prebuilt library exposes for its
 * compile-time constants, the meta-alias-skip.h++ pattern. An unknown (NULL) options string means
 * "not present" - the honest default, since mdbx.h documents the build-info strings as possibly
 * NULL. */
bool checking_off_build() { return mdbx_build.options && std::strstr(mdbx_build.options, "CHECKING=0") != nullptr; }

constexpr unsigned kBudgetSeconds = 10;

/* The incarnations the writer cycles the table through: each consecutive pair differs in the
 * persistent flags (the re-create leg of dbi_bind() requires it, over an empty table), and each
 * incarnation swaps at least one of the two comparators:
 *  - default:            key = ncmp_lexical,  data = ncmp_lenfast;
 *  - REVERSEKEY:         key = ncmp_reverse,  data = ncmp_lenfast;
 *  - DUPSORT|REVERSEDUP: key = ncmp_lexical,  data = ncmp_reverse. */
constexpr MDBX_db_flags_t kIncarnations[] = {(MDBX_db_flags_t)0, MDBX_REVERSEKEY, MDBX_DUPSORT | MDBX_REVERSEDUP};

/* "ab" vs "ba" and the matching values: every incarnation's comparator orders each pair
 * strictly, and the sign flips with the swaps (lexical/lenfast negative, reverse positive) - so a
 * zero or an incoherent verdict is the observable of a stale/incoherent dereference. */
constexpr uint8_t kKeyA[2] = {0x61, 0x62}; /* "ab" */
constexpr uint8_t kKeyB[2] = {0x62, 0x61}; /* "ba" */
constexpr uint8_t kValA[2] = {0x01, 0x02};
constexpr uint8_t kValB[2] = {0x02, 0x01};

/* the lvalues the comparator calls take the addresses of */
const MDBX_val kValKeyA = {const_cast<uint8_t *>(kKeyA), sizeof(kKeyA)};
const MDBX_val kValKeyB = {const_cast<uint8_t *>(kKeyB), sizeof(kKeyB)};
const MDBX_val kValDataA = {const_cast<uint8_t *>(kValA), sizeof(kValA)};
const MDBX_val kValDataB = {const_cast<uint8_t *>(kValB), sizeof(kValB)};

/* The choreography's phases, driven explicitly by the TESTs so a stale reader can import its
 * handle at the right moment: the base incarnation, the rebind window over it (the honest
 * re-create leg: the nested drop makes the record absent from the writer's snapshot, so the abort
 * rolls the registry back instead of closing the slot - the gh1094 rollback shape), and the
 * committed rebinds cycling the incarnations. Each phase pins the writer-side publication edge
 * through mdbx_tst_dbi_seq(). */

MDBX_dbi choreography_base(MDBX_env *const h, const char *const name) {
  MDBX_txn *txn = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE, &dbi));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  EXPECT_NE(mdbx_tst_dbi_seq(h, dbi), 0u);
  return dbi;
}

void choreography_window(MDBX_env *const h, const char *const name, MDBX_dbi dbi, uint32_t seq_before) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  {
    MDBX_txn *nested = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, txn, MDBX_TXN_READWRITE, &nested));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(nested, name, MDBX_DB_ACCEDE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(nested, dbi, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(nested));
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE | MDBX_REVERSEKEY, &dbi));
  mdbx_txn_abort(txn);
  EXPECT_GT(mdbx_tst_dbi_seq(h, dbi), seq_before)
      << "the rollback restored the slot without a publication edge (the writer-side #1116 bump)";
}

void choreography_cycle(MDBX_env *const h, const char *const name, MDBX_dbi dbi, MDBX_db_flags_t flags,
                        uint32_t seq_before) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE | flags, &dbi));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  EXPECT_GT(mdbx_tst_dbi_seq(h, dbi), seq_before) << "the committed rebind's publication is missing";
}

/* the fresh-reader verdicts: a new RO txn per phase imports the slot through the slowpath
 * (dbi_check()/dbi_import()) and the comparators must serve the currently published incarnation.
 * The expected verdicts are signs (-1/+1), compared by sign: the default ncmp_lexical/ncmp_lenfast
 * return memcmp()'s raw result, whose magnitude POSIX/ISO leaves implementation-defined (glibc 2.39
 * on AMD EPYC returned -8355839 for the equal-length data near the end of a memory page -
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1308). EXPECT (not ASSERT) keeps the txn
 * abort reachable on a failure, EXPECT_LT/GT keeps the raw verdict in the failure output. */
void expect_fresh_reader_verdicts(MDBX_env *const h, MDBX_dbi dbi, int expect_kcmp, int expect_vcmp,
                                  const char *const phase) {
  MDBX_txn *rd = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_RDONLY, &rd));
  if (rd) {
    unsigned flags = 0, state = 0;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_flags_ex(rd, dbi, &flags, &state)) << phase;
    const int kcmp = mdbx_cmp(rd, dbi, &kValKeyA, &kValKeyB);
    const int vcmp = mdbx_dcmp(rd, dbi, &kValDataA, &kValDataB);
    if (expect_kcmp < 0)
      EXPECT_LT(kcmp, 0) << phase << ": the key verdict must follow the published incarnation";
    else
      EXPECT_GT(kcmp, 0) << phase << ": the key verdict must follow the published incarnation";
    if (expect_vcmp < 0)
      EXPECT_LT(vcmp, 0) << phase << ": the data verdict must follow the published incarnation";
    else
      EXPECT_GT(vcmp, 0) << phase << ": the data verdict must follow the published incarnation";
    mdbx_txn_abort(rd);
  }
}

} /* namespace */

/* The all-builds leg: the publication choreography (the rollback restore of #1116 and the
 * committed rebinds) with the writer-side sequence pins and the fresh-reader validity verdicts -
 * every cmp/dcmp call runs on a re-validated handle, so the checking builds run it too. */
TEST(cmp_acquire_edge_gh1132, rebind_publication_verdicts_fresh_reader) {
  const env_files_guard guard({"issue1132-fresh.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  unit_engine_logger engine_log;

  mdbx::env_managed env("issue1132-fresh.mdbx", mdbx::env_managed::create_parameters(),
                        mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(),
                        false);
  MDBX_env *const h = env.handle();

  const MDBX_dbi dbi = choreography_base(h, "t");
  expect_fresh_reader_verdicts(h, dbi, -1, -1, "the base default incarnation");

  uint32_t seq = mdbx_tst_dbi_seq(h, dbi);
  choreography_window(h, "t", dbi, seq);
  expect_fresh_reader_verdicts(h, dbi, -1, -1, "the restored default incarnation");

  seq = mdbx_tst_dbi_seq(h, dbi);
  choreography_cycle(h, "t", dbi, kIncarnations[1], seq);
  expect_fresh_reader_verdicts(h, dbi, 1, -1, "the REVERSEKEY incarnation");

  seq = mdbx_tst_dbi_seq(h, dbi);
  choreography_cycle(h, "t", dbi, kIncarnations[2], seq);
  expect_fresh_reader_verdicts(h, dbi, -1, 1, "the DUPSORT|REVERSEDUP incarnation");

  seq = mdbx_tst_dbi_seq(h, dbi);
  choreography_cycle(h, "t", dbi, kIncarnations[0], seq);
  expect_fresh_reader_verdicts(h, dbi, -1, -1, "the final default incarnation");
}

/* The stale-reader leg (the checking-off builds only): one reader, whose snapshot and whose
 * imported handle (the base incarnation's sequence, taken through the pre-create first-touch)
 * predate every rebind of the choreography, serves the verdicts through every publication without
 * a re-validation - with the reader-side edge each settled verdict follows the published
 * comparator; without it the release build may dereference a state unboundedly stale relative to
 * the publication. In the checking builds the same call trips the debug form of the edge
 * (tASSERT0()'s dbi_changed() mirror) - a panic by design, not a testable outcome. */
TEST(cmp_acquire_edge_gh1132, rebind_publication_verdicts_stale_reader) {
  const env_files_guard guard({"issue1132-stale.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  if (!checking_off_build()) {
    GTEST_SKIP() << "the checking-off (release) builds only: in the checking builds the debug form "
                    "of the edge panics on a stale handle by design, the release cells carry this leg";
    return;
  }
  unit_engine_logger engine_log;

  mdbx::env_managed env("issue1132-stale.mdbx", mdbx::env_managed::create_parameters(),
                        mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(),
                        false);
  MDBX_env *const h = env.handle();

  /* the reader's snapshot predates the table: the first-touch import below takes the base
   * incarnation's sequence while the lookup misses (the record is absent from the snapshot) and
   * leaves the handle alive - the gh1094 rollback leg's import shape */
  MDBX_txn *rd = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_RDONLY, &rd));
  const MDBX_dbi dbi = choreography_base(h, "t");
  {
    unsigned flags = 0, state = 0;
    EXPECT_EQ(MDBX_NOTFOUND, mdbx_dbi_flags_ex(rd, dbi, &flags, &state))
        << "the pre-create snapshot has no record; the first touch must only import the handle";
  }

  /* the verdicts interleaved with the publications, on the never-re-validated handle: each
   * settled publication must reach the reader - the acquire load orders the comparator's read
   * after the writer's release-store of the sequence. The verdicts are pinned by their signs,
   * not libc's magnitude: the default ncmp_lexical/ncmp_lenfast return memcmp()'s raw result,
   * whose magnitude POSIX/ISO leaves implementation-defined
   * (https://github.com/Mithril-mine/libmdbx-devel/issues/1308) */
  choreography_window(h, "t", dbi, mdbx_tst_dbi_seq(h, dbi));
  EXPECT_LT(mdbx_cmp(rd, dbi, &kValKeyA, &kValKeyB), 0)
      << "the restored default incarnation's verdict must reach the stale reader";
  EXPECT_LT(mdbx_dcmp(rd, dbi, &kValDataA, &kValDataB), 0);

  choreography_cycle(h, "t", dbi, kIncarnations[1], mdbx_tst_dbi_seq(h, dbi));
  EXPECT_GT(mdbx_cmp(rd, dbi, &kValKeyA, &kValKeyB), 0)
      << "the committed REVERSEKEY incarnation's verdict must reach the stale reader";
  EXPECT_LT(mdbx_dcmp(rd, dbi, &kValDataA, &kValDataB), 0)
      << "the REVERSEKEY incarnation flips the key comparator only";

  choreography_cycle(h, "t", dbi, kIncarnations[2], mdbx_tst_dbi_seq(h, dbi));
  EXPECT_LT(mdbx_cmp(rd, dbi, &kValKeyA, &kValKeyB), 0)
      << "the committed DUPSORT|REVERSEDUP incarnation flips the data comparator only";
  EXPECT_GT(mdbx_dcmp(rd, dbi, &kValDataA, &kValDataB), 0);

  choreography_cycle(h, "t", dbi, kIncarnations[0], mdbx_tst_dbi_seq(h, dbi));
  EXPECT_LT(mdbx_cmp(rd, dbi, &kValKeyA, &kValKeyB), 0)
      << "the final default incarnation's verdict must reach the stale reader";
  EXPECT_LT(mdbx_dcmp(rd, dbi, &kValDataA, &kValDataB), 0);
  mdbx_txn_abort(rd);
}

/* The racing leg (the checking-off builds only): the reader thread free-runs cmp/dcmp on one
 * imported handle while the writer thread cycles the table's incarnations with committed
 * re-creates - the comparator swaps cross the readers' dereferences at the race's natural rate.
 * The verdict contract under every interleaving: each of the two items' pairs is ordered strictly
 * by every published comparator, so a zero verdict is the observable of an incoherent
 * dereference; an engine-rc failure of the choreography is its own failure. The budget bounds the
 * run, the counters are asserted after the join.
 *
 * The writer passes explicit comparators (mdbx_dbi_open_ex(), the gh1003 wrapper shape): a plain
 * mdbx_dbi_open() re-create leaves the shared slot with nullptr comparators between the poison
 * bump and the tbl_setup() fill inside dbi_rebind(), and a reader dereferencing the comparator
 * there calls a null pointer - the engine's own readers refuse a poisoned slot (the import
 * answers BAD_DBI on the poison flags), so such a crossing is the handle-invalid UB the public
 * contract names, not a leg of this fix. The explicit comparators keep the rebind window's slot
 * dereferenceable on every interleaving (either the previous or the next incarnation's function),
 * which is exactly the stale-but-valid residual class the gh1094 fill leg documents. */
namespace {

/* the stress's own comparators, deliberately distinct from the builtins: both order every pair
 * of the fixed keys/values strictly, the reverse one flips the sign */
int cmp_forward(const MDBX_val *a, const MDBX_val *b) noexcept {
  const size_t shortest = (a->iov_len < b->iov_len) ? a->iov_len : b->iov_len;
  const int diff = memcmp(a->iov_base, b->iov_base, shortest);
  if (diff)
    return diff;
  return a->iov_len == b->iov_len ? 0 : (a->iov_len < b->iov_len ? -1 : 1);
}

int cmp_reverse(const MDBX_val *a, const MDBX_val *b) noexcept {
  const size_t shortest = (a->iov_len < b->iov_len) ? a->iov_len : b->iov_len;
  for (size_t i = 1; i <= shortest; ++i) {
    const uint8_t ca = static_cast<const uint8_t *>(a->iov_base)[a->iov_len - i];
    const uint8_t cb = static_cast<const uint8_t *>(b->iov_base)[b->iov_len - i];
    if (ca != cb)
      return ca < cb ? -1 : 1;
  }
  return a->iov_len == b->iov_len ? 0 : (a->iov_len < b->iov_len ? -1 : 1);
}

/* the flag-comparator pairs, each consecutive pair differing in the flags (the re-create leg's
 * precondition over an empty table) and swapping at least one comparator */
struct stress_incarnation {
  MDBX_db_flags_t flags;
  MDBX_cmp_func kcmp;
  MDBX_cmp_func vcmp;
};
constexpr stress_incarnation kStressIncarnations[] = {
    {(MDBX_db_flags_t)0, cmp_forward, cmp_forward},
    {MDBX_REVERSEKEY, cmp_reverse, cmp_forward},
    {MDBX_DUPSORT | MDBX_REVERSEDUP, cmp_forward, cmp_reverse},
};

/* mdbx_dbi_open_ex() is deprecated, but is the only public API passing custom comparators (the
 * gh1003 wrapper shape); the deprecation warning is suppressed around the wrapper. */
int stress_open_incarnation(MDBX_txn *txn, MDBX_db_flags_t flags, MDBX_dbi *dbi, MDBX_cmp_func kcmp,
                            MDBX_cmp_func vcmp) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
  return mdbx_dbi_open_ex(txn, "t", MDBX_CREATE | flags, dbi, kcmp, vcmp);
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
}

struct stress_state {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi = 0;
  std::atomic<bool> stop{false};
  std::atomic<bool> staged{false};
  std::atomic<uint64_t> cmps{0};
  std::atomic<uint64_t> rebinds{0};
  std::atomic<unsigned> violations{0};
  std::atomic<int> first_err_rc{0};
  std::atomic<unsigned> first_err_who{0};

  void err(unsigned who, int rc) {
    unsigned expect = 0;
    if (first_err_who.compare_exchange_strong(expect, who, std::memory_order_relaxed))
      first_err_rc.store(rc, std::memory_order_relaxed);
    stop.store(true, std::memory_order_relaxed);
  }
  void violation() { violations.fetch_add(1, std::memory_order_relaxed); }
};

/* the reader thread: one RO txn, the handle imported once (its sequence is the base
 * incarnation's), then the free-running cmp/dcmp loop until the budget or the stop */
void stress_reader(stress_state *st) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  MDBX_txn *txn = nullptr;
  int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc != MDBX_SUCCESS) {
    st->err(1u, rc);
    return;
  }
  unsigned flags = 0, state = 0;
  rc = mdbx_dbi_flags_ex(txn, st->dbi, &flags, &state);
  if (rc != MDBX_SUCCESS) {
    st->err(1u, rc);
    mdbx_txn_abort(txn);
    return;
  }
  st->staged.store(true, std::memory_order_release);

  uint64_t it = 0;
  while (!st->stop.load(std::memory_order_relaxed)) {
    const int kcmp = mdbx_cmp(txn, st->dbi, &kValKeyA, &kValKeyB);
    const int vcmp = mdbx_dcmp(txn, st->dbi, &kValDataA, &kValDataB);
    if (kcmp == 0 || vcmp == 0)
      st->violation();
    if ((++it & 1023) == 0 && std::chrono::steady_clock::now() >= deadline)
      break;
  }
  st->cmps.store(it, std::memory_order_relaxed);
  mdbx_txn_abort(txn);
}

/* the writer thread: the committed re-creates cycling the incarnations - each round's flags
 * differ from the registry's, the table stays empty, so the re-create leg (dbi_rebind()) fires
 * and publishes per round; the rounds wait for the reader's staged import (bounded by the same
 * budget and the stop flag, so no path can hang the join) */
void stress_writer(stress_state *st) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  while (!st->staged.load(std::memory_order_acquire)) {
    if (st->stop.load(std::memory_order_relaxed))
      return;
    if (std::chrono::steady_clock::now() >= deadline)
      return;
    std::this_thread::yield();
  }
  uint64_t rounds = 0;
  while (!st->stop.load(std::memory_order_relaxed)) {
    const stress_incarnation &inc = kStressIncarnations[(rounds + 1) % 3];
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      st->err(2u, rc);
      return;
    }
    MDBX_dbi dbi = 0;
    rc = stress_open_incarnation(txn, inc.flags, &dbi, inc.kcmp, inc.vcmp);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc != MDBX_SUCCESS) {
      st->err(2u, rc);
      return;
    }
    st->rebinds.fetch_add(1, std::memory_order_relaxed);
    if ((rounds & 15) == 0 && std::chrono::steady_clock::now() >= deadline)
      break;
    ++rounds;
  }
}

} /* namespace */

TEST(cmp_acquire_edge_gh1132, cmp_dcmp_racing_rebinds_verdicts_valid) {
  const env_files_guard guard({"issue1132-stress.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  if (!checking_off_build()) {
    GTEST_SKIP() << "the checking-off (release) builds only: in the checking builds the debug form "
                    "of the edge panics on a stale handle by design, the release cells carry this leg";
    return;
  }
  unit_engine_logger engine_log;

  /* The stress's geometry headroom is mode-robust by design: the pinned
   * reader blocks the GC reclaim for the whole budget, so the file grows
   * monotonically with the rebind rate - and the weak-tail mode multiplies
   * that rate against the robust one, exhausting the default upper after
   * 131k rebinds on the 16-KiB-page macOS cell (MDBX_MAP_FULL from the
   * writer's commit, which aborted the choreography before the verdicts
   * contract was checked). The default upper is no constant but the inverse
   * golden ratio of the RAM-derived mappable limit
   * (reasonable_db_maxsize(), src/global.c), so a scenario whose growth is
   * driven by the budget must name its own bound: 256 GiB on the 64-bit
   * legs - a sparse limit, the file grows only as used - and the maximal
   * acceptable value elsewhere, which the engine clamps to the platform's
   * mappable limit (a 32-bit intptr_t cannot hold the 256 GiB constant; the
   * word-width leg is a runtime check per tests/AGENTS.md, "Cross-platform
   * correctness"). The modest growth step keeps the file's growth granular
   * where the upper-derived step would be gigabytes. */
  const intptr_t stress_upper_bytes = (sizeof(size_t) >= 8)
                                          ? static_cast<intptr_t>(int64_t(256) * mdbx::env::geometry::GiB)
                                          : mdbx::env::geometry::maximal_value;
  mdbx::env_managed env("issue1132-stress.mdbx",
                        mdbx::env_managed::create_parameters().set_geometry(
                            mdbx::env::geometry().set_size_upper(stress_upper_bytes).set_growth_step(64 << 20)),
                        mdbx::operate_parameters().set_max_maps(8).no_sticky_threads().write_file_io().lazy_weak_tail(),
                        false);
  MDBX_env *const h = env.handle();
  stress_state st;
  st.env = h;

  /* the base incarnation is committed and its slot's number is fixed before the threads start,
   * so the reader imports the handle by a stable number */
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(h, nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "t", MDBX_CREATE, &st.dbi));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  const uint32_t seq_base = mdbx_tst_dbi_seq(h, st.dbi);
  ASSERT_NE(seq_base, 0u);

  std::thread threads[2] = {std::thread(stress_reader, &st), std::thread(stress_writer, &st)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);
  /* both threads self-terminate on their own scaled budgets; the main thread gives the run that
   * budget (plus a margin for the budget's own clock skew between the threads) and then releases
   * - the release flag itself only serves the early-error termination paths */
  std::this_thread::sleep_for(std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds) + 1));
  releaser.release_and_join();

  std::cout << "[ gh1132-stress ] cmps " << st.cmps.load() << ", rebinds " << st.rebinds.load() << ", violations "
            << st.violations.load() << ", first error " << st.first_err_rc.load() << " (who " << st.first_err_who.load()
            << ")" << std::endl;
  EXPECT_EQ(st.first_err_rc.load(), 0) << "an engine call of the choreography failed (who " << st.first_err_who.load()
                                       << ")";
  EXPECT_GT(st.cmps.load(), 0u) << "the reader must actually run";
  EXPECT_GT(st.rebinds.load(), 0u) << "the writer must actually re-create the table";
  EXPECT_GT(mdbx_tst_dbi_seq(h, st.dbi), seq_base) << "the rebinds must move the slot's sequence";
  EXPECT_EQ(st.violations.load(), 0u) << "an incoherent comparator verdict: the dereference crossed "
                                         "the swap without the publication edge";
}
