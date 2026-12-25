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
/// software or the use or dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* mdbx_env_defrag() API contracts, complementary to defrag-cycle (metrics of
 * a full cycle), defrag-cursors (the discontinue path) and issue gh0306
 * (adopted-txn data persistence):
 *
 *  - the argument-validation matrix (MDBX_EINVAL);
 *  - the refusal inside a nested write transaction (MDBX_BAD_TXN, the
 * https://github.com/Mithril-mine/libmdbx-devel/issues/306 semantics: a basal write txn is adopted, a nested one is
 * refused);
 *  - the completion report: rc == MDBX_SUCCESS with a sane result
 *    (pages_moved > 0, pages_whole > 0, permille <= 1000, cycles >= 1) and
 *    the progress callback firing at least once per begun cycle;
 *  - the time-limit stop through the adaptive-batch path
 *    (time_limit set, preferred_batch = 0);
 *  - the stop where the trees allow no more pages to be moved (a page has no
 *    free page for itself and the copies of its parents): MDBX_RESULT_TRUE
 *    with no stopping reason, the page in obstructed_pgno and no
 *    MDBX_defrag_error, since a limit of the structure is not an error;
 *  - the unconditional time limit (defrag-time-limit-unreachable-goal):
 *    the limit is evaluated regardless of the defrag_atleast goal
 *    reachability and stops an unreachable-goal run;
 *  - the naming of the reached time limit (defrag-time-limit-named-at-
 *    minimal-limit): with the minimal non-zero limit the verdict carries
 *    the bit deterministically, whichever of the checkpoints or the walk's
 *    exit crossed it - the invariant of the issue 697 verdict;
 *  - the adopted-txn mid-commit semantics documented in mdbx.h: the
 *    per-cycle checkpoint commits the caller's pending writes mid-transaction
 *    and detaches the caller's cursors (further use returns MDBX_EINVAL). */

namespace {

struct progress_probe {
  unsigned calls = 0;
  static int on_progress(void *ctx, const MDBX_defrag_result_t *) noexcept {
    static_cast<progress_probe *>(ctx)->calls += 1;
    return 0; /* continue */
  }
};

void churn_fragment(const char *dbname, const char *table) {
  mdbx::env_managed env(dbname, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), table, MDBX_CREATE, &dbi));
    char keybuf[16], valbuf[192];
    for (uint32_t i = 0; i < 6000; ++i) {
      std::memset(keybuf, 0, sizeof keybuf);
      std::memcpy(keybuf, &i, sizeof i);
      MDBX_val key{keybuf, sizeof keybuf}, val{valbuf, sizeof valbuf};
      for (size_t j = 0; j < sizeof valbuf; ++j)
        valbuf[j] = static_cast<char>('a' + (i + j) % 26);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT));
    }
    ASSERT_NO_THROW(txn.commit());
  }
  {
    /* a single delete pass of every second record - the proven recipe from
     * defrag-cycle that leaves enough retired pages for real defrag cycles */
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), table, MDBX_DB_DEFAULTS, &dbi));
    char keybuf[16];
    for (uint32_t i = 0; i < 6000; i += 2) {
      std::memset(keybuf, 0, sizeof keybuf);
      std::memcpy(keybuf, &i, sizeof i);
      MDBX_val key{keybuf, sizeof keybuf};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_del(txn.handle(), dbi, &key, nullptr));
    }
    ASSERT_NO_THROW(txn.commit());
  }
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), table, MDBX_DB_DEFAULTS, &dbi));
    char keybuf[16], valbuf[160];
    for (uint32_t i = 0; i < 4000; ++i) {
      const uint32_t k = i + 0x10000u;
      std::memset(keybuf, 0, sizeof keybuf);
      std::memcpy(keybuf, &k, sizeof k);
      MDBX_val key{keybuf, sizeof keybuf}, val{valbuf, sizeof valbuf};
      for (size_t j = 0; j < sizeof valbuf; ++j)
        valbuf[j] = static_cast<char>('A' + (i + j) % 26);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT));
    }
    ASSERT_NO_THROW(txn.commit());
  }
}

} // namespace

TEST(defrag_contract, argument_validation) {
  const env_files_guard guard({"defrag-contract-validate.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-validate.mdbx";
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);
  MDBX_defrag_result_t result;

  /* defrag_enough below defrag_atleast (and not zero) is refused */
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_defrag(env.handle(), 16, 0, 4, 0, 0, 0, nullptr, nullptr, &result));
  /* time_limit below time_atleast (and not zero) is refused */
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_defrag(env.handle(), 0, 65536, 0, 2, 0, 0, nullptr, nullptr, &result));
  /* a notification context without the callback is refused */
  int dummy = 0;
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_defrag(env.handle(), 0, 0, 0, 0, 0, 0, nullptr, &dummy, &result));
}

TEST(defrag_contract, nested_write_txn_refused) {
  const env_files_guard guard({"defrag-contract-nested.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-nested.mdbx";
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed parent = env.start_write();
  mdbx::txn_managed nested = parent.start_nested();
  MDBX_defrag_result_t result;
  /* the https://github.com/Mithril-mine/libmdbx-devel/issues/306 semantics: the basal write transaction is adopted, but
   * a nested one cannot be - refuse with MDBX_BAD_TXN and keep both usable */
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_env_defrag(env.handle(), 1, 0, 16, 0, 0, 4096, nullptr, nullptr, &result));
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(nested.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  MDBX_val key = {(void *)"k", 1}, value = {(void *)"v", 1};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(nested.handle(), dbi, &key, &value, MDBX_UPSERT));
}

TEST(defrag_contract, completion_reports_success) {
  const env_files_guard guard({"defrag-contract-cycle.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-cycle.mdbx";
  churn_fragment(kDb, "main");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  progress_probe probe;
  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  const int rc = mdbx_env_defrag(env.handle(), 1, 0, 16, 0, 0, 4096, progress_probe::on_progress, &probe, &result);
  ASSERT_EQ(MDBX_SUCCESS, rc);
  EXPECT_GT(result.pages_moved, 0u);
  EXPECT_GT(result.pages_whole, 0u);
  EXPECT_LE(result.rough_estimation_cycle_progress_permille, 1000u);
  EXPECT_GE(result.cycles, 1u);
  EXPECT_GE(probe.calls, result.cycles) << "the callback fires at the beginning and the end of every cycle";
  /* a stop that leaves more free pages than the backlash accepts is no success
   * and names the page where it stopped: pinned by the
   * structure_limit_is_not_an_error test below */

  /* the data is intact after the defrag cycles */
  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "main", MDBX_DB_DEFAULTS, &dbi));
  MDBX_stat stat;
  std::memset(&stat, 0, sizeof stat);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &stat, sizeof stat));
  EXPECT_EQ(stat.ms_entries, 6000u - 3000u + 4000u);
}

TEST(defrag_contract, time_limit_stop_with_adaptive_batch) {
  const env_files_guard guard({"defrag-contract-time.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-time.mdbx";
  churn_fragment(kDb, "main");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  /* time_limit set with preferred_batch = 0 selects the adaptive batch
   * (the cycle size aims at a fraction of the remaining time budget).
   * The scenario may stop before the limit, where the trees allow no more
   * pages to be moved, so the time-limit assertion is conditional. */
  const size_t kLimitDot16 = 65536 / 4;
  const int rc = mdbx_env_defrag(env.handle(), 0, 0, 0, kLimitDot16, 0, 0, nullptr, nullptr, &result);
  ASSERT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE) << "rc=" << rc;
  EXPECT_GE(result.cycles, 1u);
  EXPECT_LE(result.rough_estimation_cycle_progress_permille, 1000u);
  if (rc == MDBX_RESULT_TRUE) {
    /* A partial stop says what stopped it: a reason, or the page that the structure of the trees keeps in place. */
    EXPECT_TRUE(result.stopping_reasons != 0 || result.obstructed_pgno != 0)
        << "a partial stop must say what stopped it, got noobstacles and no page";
    EXPECT_EQ(0u, result.stopping_reasons & MDBX_defrag_error);
  }
  if (result.spent_time_dot16 >= kLimitDot16) {
    EXPECT_TRUE(result.stopping_reasons & MDBX_defrag_time_limit)
        << "the reached time limit must be named, got " << result.stopping_reasons;
  }
}

TEST(defrag_contract, time_limit_named_at_minimal_limit) {
  const env_files_guard guard({"defrag-contract-minimal-time.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-minimal-time.mdbx";
  churn_fragment(kDb, "main");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  /* the minimal non-zero limit, 1 dot16 (1/65536 s): the walk grinds the GC
   * and writes pages of the fragmented database, which cannot complete
   * within the minimal limit, so the verdict must carry the time-limit bit
   * deterministically - named at a checkpoint of the first cycle or, as for
   * the issue 697, after its last cycle, where only the walk's exit
   * evaluates the spent time over the reasons named before. The crossing of
   * the exit-to-report window cannot be pinned: the fsync of the final commit
   * is the variable - the exit arm is covered structurally by the
   * unconditional call at the walk's exit and by the adaptive-limit pin. */
  const size_t kMinimalDot16 = 1;
  const int rc = mdbx_env_defrag(env.handle(), 0, 0, 0, kMinimalDot16, 0, 4096, nullptr, nullptr, &result);
  EXPECT_EQ(MDBX_RESULT_TRUE, rc) << "rc=" << rc << ", stopping_reasons=" << result.stopping_reasons;
  EXPECT_NE(0u, result.stopping_reasons & MDBX_defrag_time_limit)
      << "the minimal limit is reached by any work of the walk, stopping_reasons=" << result.stopping_reasons;
  EXPECT_EQ(0u, result.stopping_reasons & MDBX_defrag_error);
}

TEST(defrag_contract, time_limit_stop_with_unreachable_goal) {
  const env_files_guard guard({"defrag-contract-unreachable.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-unreachable.mdbx";
  churn_fragment(kDb, "main");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  /* the defrag_atleast goal exceeds any achievable shrink: the goal edge is
   * clamped to the payload (the complete-defrag edge) and stays unreachable.
   * The limit (65536/8192 dot16, i.e. ~1/8 of a millisecond - far below the
   * few-milliseconds of cycles this scenario grinds) must stop the run
   * regardless of the goal, naming MDBX_defrag_time_limit, instead of
   * grinding the cycles to a stuck-retry. */
  const int rc = mdbx_env_defrag(env.handle(), 1 << 20, 0, 0, 65536 / 8192, 0, 4096, nullptr, nullptr, &result);
  EXPECT_EQ(MDBX_RESULT_TRUE, rc) << "rc=" << rc << ", stopping_reasons=" << result.stopping_reasons;
  EXPECT_NE(0u, result.stopping_reasons & MDBX_defrag_time_limit)
      << "an unreachable goal must not disable the time limit, stopping_reasons=" << result.stopping_reasons;
  EXPECT_EQ(0u, result.stopping_reasons & MDBX_defrag_error);
  EXPECT_GT(result.pages_whole, 0u);
}

TEST(defrag_contract, adopted_txn_checkpoint_commits_and_detaches) {
  const env_files_guard guard({"defrag-contract-adopt.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *kDb = "defrag-contract-adopt.mdbx";
  churn_fragment(kDb, "main");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "main", MDBX_DB_DEFAULTS, &dbi));
  MDBX_val key = {(void *)"pending-key", 11}, value = {(void *)"pending-value", 13};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &value, MDBX_UPSERT));
  mdbx::cursor_managed mc = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val k = {(void *)"any", 3}, d;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &k, &d, MDBX_SET_RANGE));

  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  const int rc = mdbx_env_defrag(env.handle(), 1, 0, 16, 0, 0, 4096, nullptr, nullptr, &result);
  ASSERT_EQ(MDBX_SUCCESS, rc);

  /* the documented adopted-txn semantics (see the note in mdbx.h): the
   * per-cycle checkpoint committed the user's pending write mid-transaction
   * and detached the user's cursors: any further cursor operation is refused
   * with MDBX_EINVAL ... */
  EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_get(mc.handle(), &k, &d, MDBX_GET_CURRENT));
  mc.close();
  ASSERT_NO_THROW(txn.abort());
  {
    mdbx::txn_managed check = env.start_read();
    MDBX_dbi rdbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(check.handle(), "main", MDBX_DB_DEFAULTS, &rdbi));
    MDBX_val got;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_get(check.handle(), rdbi, &key, &got))
        << "the pending write survives the abort: committed by the defrag checkpoint";
  }
}

TEST(defrag_contract, structure_limit_is_not_an_error) {
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const env_files_guard guard({"defrag-contract-stuck.mdbx"});
  const char *kDb = "defrag-contract-stuck.mdbx";
  mdbx::env_managed env(kDb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, 1024 * 1024, 64 * 1024 * 1024, -1, -1, 4096))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);

  auto put_key = [](MDBX_txn *txn, MDBX_dbi dbi, unsigned k, unsigned seed) {
    char keybuf[16], valbuf[256];
    const unsigned n = 8 + (seed % 200);
    MDBX_val key = {keybuf, (size_t)std::snprintf(keybuf, sizeof keybuf, "k-%08u", k)};
    std::memset(valbuf, (int)(k & 0xFF), sizeof valbuf);
    MDBX_val val = {valbuf, n};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &val, MDBX_UPSERT));
  };
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi main_dbi, named_dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_CREATE, &named_dbi));
    for (unsigned i = 0; i < 12000; ++i)
      put_key(txn.handle(), main_dbi, i, i * 31 + 7);
    for (unsigned i = 0; i < 12000; ++i)
      put_key(txn.handle(), named_dbi, i, i * 17 + 3);
    ASSERT_NO_THROW(txn.commit());
  }
  { /* fragment: delete every other key in both tables */
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi main_dbi, named_dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_DB_DEFAULTS, &named_dbi));
    for (unsigned i = 0; i < 12000; i += 2) {
      char keybuf[16];
      MDBX_val key = {keybuf, (size_t)std::snprintf(keybuf, sizeof keybuf, "k-%08u", i)};
      EXPECT_EQ(MDBX_SUCCESS, mdbx_del(txn.handle(), main_dbi, &key, nullptr));
      EXPECT_EQ(MDBX_SUCCESS, mdbx_del(txn.handle(), named_dbi, &key, nullptr));
    }
    ASSERT_NO_THROW(txn.commit());
  }

  /* Two tables with every other key deleted, no reading transaction and no
   * large pages. The defragmentation goes on until the topmost pages have no
   * free page left for themselves and for the copies of their parents: the
   * structure of the trees allows no more, which is a limit and not an error. */
  MDBX_defrag_result_t result;
  std::memset(&result, 0, sizeof result);
  const int rc = mdbx_env_defrag(env.handle(), 0, 0, 0, 0, 4, 400, nullptr, nullptr, &result);
  EXPECT_EQ(MDBX_RESULT_TRUE, rc) << "the residual is above the backlash, so the work is not a success";
  EXPECT_EQ(0u, result.stopping_reasons) << "a limit of the structure names no reason and is no error";
  EXPECT_NE(0u, result.obstructed_pgno) << "the page that can not be moved any more is named";
  EXPECT_GE(result.cycles, 1u);
  EXPECT_GT(result.pages_moved, 0u);
  EXPECT_LE(result.rough_estimation_cycle_progress_permille, 1000u);

  /* the data is intact after the multi-cycle defrag */
  {
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi named_dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_DB_DEFAULTS, &named_dbi));
    MDBX_stat stat;
    std::memset(&stat, 0, sizeof stat);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named_dbi, &stat, sizeof stat));
    EXPECT_EQ(6000u, stat.ms_entries);
    mdbx::cursor_managed cur = txn.open_cursor(mdbx::map_handle(named_dbi));
    MDBX_val key, data;
    unsigned count = 0;
    int crc = mdbx_cursor_get(cur.handle(), &key, &data, MDBX_FIRST);
    while (crc == MDBX_SUCCESS) {
      ++count;
      ASSERT_LT(count, 6001u);
      EXPECT_EQ(0, std::memcmp(key.iov_base, "k-", 2));
      crc = mdbx_cursor_get(cur.handle(), &key, &data, MDBX_NEXT);
    }
    cur.close();
    EXPECT_EQ(MDBX_NOTFOUND, crc);
    EXPECT_EQ(6000u, count);
  }
}
