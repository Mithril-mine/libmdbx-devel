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

#include <gtest/gtest.h>

#include "../../support/isolated-db-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include <cstdio>
#include <vector>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/67
// A nested-transaction begin moves the parent's loose pages into the parent's
// reclaim list one at a time. Before the fix the parent's loose_count was
// zeroed only after the whole loop had finished, so an MDBX_ENOMEM from
// pnl_insert_span() partway through left the still-open parent with loose_count
// overcounting its actual loose-page list (and a stale loose_refund_wl).
// The fix decrements loose_count as each page is unlinked, keeping the counter
// consistent with the list at every exit point.
// The failure is injected deterministically via the probe-bus FAULT site
// `txn_nested_loose_move` placed after the unlink+wash of a page, so the
// injected error happens with one page already moved (K=1). Requires a build
// with MDBX_PROBES=ON and MDBX_PROBES=1 in the environment.
// NB: probe sites are registered lazily on first fire, so the site must be
// "warmed up" by one successful nested begin before it can be armed.

namespace {

/* Accumulate loose pages: store values large enough to spawn single-page
 * overflow, then overwrite them with tiny values — the released overflow
 * pages go to the parent's loose list (page_retire, page-ops.c). */
static void accumulate_loose(MDBX_txn *txn, MDBX_dbi dbi, size_t base, size_t count) {
  MDBX_cursor *cur = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &cur));
  std::vector<char> big(3400, 'x');
  char tiny[8] = {'t', 'i', 'n', 'y', '!', '!', '!', 0};
  char kbuf[32];
  for (size_t i = 0; i < count; i++) {
    int kn = std::snprintf(kbuf, sizeof kbuf, "k%07zu", base + i);
    MDBX_val key = {kbuf, size_t(kn)};
    MDBX_val data = {big.data(), big.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cur, &key, &data, MDBX_UPSERT));
  }
  for (size_t i = 0; i < count; i++) {
    int kn = std::snprintf(kbuf, sizeof kbuf, "k%07zu", base + i);
    MDBX_val key = {kbuf, size_t(kn)};
    MDBX_val data = {tiny, sizeof tiny};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_put(cur, &key, &data, MDBX_UPSERT));
  }
  mdbx_cursor_close(cur);
}

TEST(nested_loose_count_gh0067, loose_count_stays_consistent_on_alloc_failure) {
  /* the per-process instance of the db path (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1117): the concurrent copies neither collide on the path,
   * and a copy killed by its timeout leaves the factory's claim-marked
   * family - reclaimed by the next run's constructor sweep and settled by
   * the hygiene-scan's claim verdicts - instead of a bare fixed-path file
   * that redded the same cell's hygiene-scan. */
  const isolated_db_guard guard("issue67-nested-loosen.mdbx");
  MDBX_TST_TIMEOUT_SKIP();
  const char *const dbname = guard.path().c_str();

  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, -1, 64 << 20, -1, -1, -1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, dbname, MDBX_NOSUBDIR, 0644));

  MDBX_txn *parent = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &parent));
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(parent, nullptr, MDBX_db_flags_t(0), &main_dbi));

  /* Warm-up: let the probe site fire once (it is registered lazily on first
   * fire), so the FAULT rule can be armed below. The successful nested begin
   * moves the parent's loose pages into its reclaim list. */
  const size_t batch = 2000;
  accumulate_loose(parent, main_dbi, 0, batch);
  {
    MDBX_txn *warm = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, parent, MDBX_TXN_READWRITE, &warm));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(warm));
  }

  /* Accumulate loose pages in the parent again. */
  accumulate_loose(parent, main_dbi, batch, batch);

  size_t loose = 0, prelinked = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_txn_loose_pages(parent, &loose, &prelinked));
  if (loose < size_t(2)) {
    /* The scenario's premise: the released overflow pages reach the parent's
     * loose list, so a nested begin moves at least one of them before the
     * injected failure. A platform's GC shape may absorb the loose pages
     * (observed on macOS with the probe instrumentation on: the accumulation
     * yields zero loose pages), and the scenario cannot be formed there. The
     * unit runs in every C++17+ test cell (MDBX_PROBES defaults ON with the
     * tests); the macOS cells skip on this premise, the rest carries the
     * coverage (tests/AGENTS.md, `@anchor:tests-agents-md-coverage-honesty`).
     * A carry-cell skip may also mask an engine regression that empties the
     * loose list - a known gap (AGENTS.md, `@anchor:agents-md-doc-map`). */
    mdbx_txn_abort(parent);
    mdbx_env_close(env);
    GTEST_SKIP() << "the GC shape of this platform absorbs the loose pages: the "
                    "accumulation gave "
                 << loose << ", the scenario needs 2";
  }
  /* sanity: the counter already matches the list before any failure */
  EXPECT_EQ(loose, prelinked);

  {
    /* The arm-and-verify region is scoped so the faults_guard disarms the
     * charged site on every exit path - the FAIL and the fatal ASSERTs
     * included - and the fresh nested begin below runs disarmed
     * (tests/AGENTS.md, "Armed faults"). */
    mdbx_tst::arm_fault("txn_nested_loose_move", (int)MDBX_ENOMEM);
    const mdbx_tst::faults_guard disarm({"txn_nested_loose_move"});

    /* Begin a nested transaction: the injected error is consumed after the
     * first loose page has been unlinked and washed (K=1). */
    MDBX_txn *nested = nullptr;
    const int rc = mdbx_txn_begin(env, parent, MDBX_TXN_READWRITE, &nested);
    if (rc == (int)MDBX_SUCCESS) {
      /* The charged site was not consumed: the nested begin must fail after
       * moving one loose page - the engine no longer runs this path, a
       * regression of the pinned fix. One report and one resource-release
       * path, the return keeps the spurious assert out of the branch. */
      mdbx_txn_abort(nested);
      mdbx_txn_abort(parent);
      mdbx_env_close(env);
      ADD_FAILURE() << "the charged fault site txn_nested_loose_move was not consumed: "
                       "the nested begin succeeded (https://github.com/Mithril-mine/"
                       "libmdbx-devel/issues/67)";
      return;
    }
    ASSERT_EQ((int)MDBX_ENOMEM, rc) << "nested begin must fail with the injected code";

    /* The parent is not aborted on this failure: its loose accounting must stay
     * consistent — loose_count equal to the number of pages still linked. */
    size_t counter = 0, linked = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_txn_loose_pages(parent, &counter, &linked));
    EXPECT_EQ(loose - 1, linked) << "one page was already moved into repnl";
    EXPECT_EQ(linked, counter);
  }
  /* The guard disarmed the site; the parent must remain open and usable. */
  char kbuf[32], vbuf[32];
  int kn = std::snprintf(kbuf, sizeof kbuf, "k%07zu", 2 * batch);
  int vn = std::snprintf(vbuf, sizeof vbuf, "v%07zu", 2 * batch);
  MDBX_val key = {kbuf, size_t(kn)};
  MDBX_val data = {vbuf, size_t(vn)};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(parent, main_dbi, &key, &data, MDBX_UPSERT));

  /* A fresh nested transaction works afterwards. */
  MDBX_txn *child = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, parent, MDBX_TXN_READWRITE, &child));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(child, main_dbi, &key, &data, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(child));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(parent));

  mdbx_env_close(env);
}

} // namespace