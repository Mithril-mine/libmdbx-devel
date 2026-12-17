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
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include <cstdio>
#include <cstring>

// Windows-only test for issue https://github.com/Mithril-mine/libmdbx-devel/issues/847: the granular
// flush of osal_fsync(), NtFlushBuffersFileEx() with FLUSH_FLAGS_FILE_DATA_SYNC_ONLY in place of the
// per-commit FlushFileBuffers().
//
// The granularity rides the existing sync mode bits: with MDBX_NOMETASYNC a steady small commit asks
// for MDBX_SYNC_DATA alone, which the Windows osal_fsync() serves by the data-only flush while the
// file's size is unchanged since the last full flush (the airtight measured-EOF rule), and by the full
// FlushFileBuffers() otherwise. The outcomes are observed through the probe-bus sites of
// src/osal/windows/osal-file.c:
//   - osal_sync_data_only     — the data-only attempt was made (value = its NTSTATUS);
//   - osal_sync_full          — the full-flush leg was taken (value = the reason);
//   - osal_sync_data_only_err — the FAULT site injecting the flag rejection, to exercise the
//                               fallback and the per-process latch without an old Windows.
//
// The legs are ordered so that no assertion depends on a state an earlier leg has permanently changed:
// the fault leg runs LAST, for it sets the process-wide fallback latch, after which no data-only
// attempt is possible anymore - the legs that observe data-only flushes (the steady state, the
// growth, the copy, the close and the reopen) all come before it.
//
// Requires a build with MDBX_PROBES=ON (the registration in tests/ut/issues/CMakeLists.txt is gated,
// for the probe-ctl.h++ machinery and mdbx_probe_ctl() exist only in the MDBX_PROBES builds) and
// MDBX_PROBES=1 in the environment, on a system where the data-only flush works (Windows 10 1607+ for
// the flag). The first data-only attempt decides: on a system without the import or with the flag
// rejected at the first attempt the unit self-skips with the reason (tests/AGENTS.md, "Coverage
// honesty"); the assertions never run where they could not pass.

namespace {

const char *const kTestPath = "issue847-ntflush.mdbx";
const char *const kCopyPath = "issue847-ntflush-copy.mdbx";

/* STATUS_INVALID_PARAMETER, 0xC000000D, the plausible rejection of an unsupported
 * flag (MS Learn documents no exact code for that case): the fault value arrives
 * as the signed 32-bit NTSTATUS. */
constexpr int kStatusInvalidParameter = -1073741811;

/* One transaction with `count` unique puts: the growth phase needs the whole
 * extension inside a single commit, for the grown-EOF flush decision to be
 * observed exactly once, at that commit. */
bool commit_put_batch(mdbx::env_managed &env, MDBX_dbi dbi, unsigned serial, unsigned count, unsigned value_bytes) {
  mdbx::txn_managed txn(env.start_write());
  for (unsigned i = 0; i < count; ++i) {
    char key[32], value[1024];
    std::snprintf(key, sizeof key, "key-%u", serial + i);
    std::memset(value, static_cast<int>((serial + i) & 255), sizeof value);
    MDBX_val k = {key, std::strlen(key)}, v = {value, value_bytes};
    if (mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS) {
      txn.abort();
      return false;
    }
  }
  try {
    txn.commit();
    return true;
  } catch (const mdbx::exception &) {
    return false;
  }
}

bool commit_put_unique(mdbx::env_managed &env, MDBX_dbi dbi, unsigned serial, unsigned value_bytes = 1) {
  return commit_put_batch(env, dbi, serial, /* count */ 1, value_bytes);
}

} /* namespace */

#if defined(_WIN32) || defined(_WIN64)

TEST(ntflush_granularity_gh0847, data_only_full_and_fallback) {
  const env_files_guard guard({kTestPath, kCopyPath});
  MDBX_TST_TIMEOUT_SKIP();
  /* Activation is env-driven; the CI cell sets MDBX_PROBES=1. */
  const char *activated = mdbx_tst_getenv("MDBX_PROBES");
  ASSERT_NE(nullptr, activated) << "the probe-bus requires MDBX_PROBES=1 in the environment";
  ASSERT_EQ('1', activated[0]) << "the probe-bus requires MDBX_PROBES=1 in the environment";

  /* The probe counters are process-wide, and the records appear only at the
   * site's first fire or an exact-tag control request: precreate them by the
   * zero-code arm (a WATCH site ignores the fault code, so nothing is
   * injected and its fires count as hits) and zero the residue of the other
   * units of a merged binary (tests/AGENTS.md, "Order independence"). */
  mdbx_tst::arm_fault("osal_sync_data_only", 0);
  mdbx_tst::arm_fault("osal_sync_full", 0);
  mdbx_tst::arm_fault("osal_sync_data_only_err", 0);
  mdbx_tst::reset_counters("osal_sync_data_only");
  mdbx_tst::reset_counters("osal_sync_full");
  mdbx_tst::reset_counters("osal_sync_data_only_err");

  /* Pin the geometry: the lower bound small, room to grow in the growth phase,
   * and the shrink threshold at the upper bound so no shrink disturbs the
   * observed EOF-unchanged steady state. */
  mdbx::env_managed env(kTestPath,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(256 << 10, 1 << 20, 16 << 20, -1, 16 << 20, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).half_synchronous_weak_last(), false);

  /* The dbi is opened together with a put, in one committing transaction: the
   * transaction whose flush is observed carries data (a pure commit writes
   * nothing and moves no probe counter). */
  mdbx::txn_managed txn(env.start_write());
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  {
    char key[32], value[1] = {0};
    std::snprintf(key, sizeof key, "key-%u", 0u);
    MDBX_val k = {key, std::strlen(key)}, v = {value, sizeof(value)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(txn.commit());

  /* Warm-up: the first commits settle the latch (the first flush of the handle
   * is a full one, for the empty latch) and register the probe sites. */
  unsigned serial = 1;
  for (; serial < 5; ++serial)
    ASSERT_TRUE(commit_put_unique(env, dbi, serial));

  /* The first data-only attempt decides whether this system provides the
   * flag at all: without the import (Windows 7 and older, Wine) or with the
   * flag rejected at the first attempt (an old Windows, a non-NTFS volume)
   * the rejection latches the process onto the full flush and the commit
   * below moves no data-only hit. The unit skips - the granularity it pins
   * does not exist here - and the steady-state assertions never run where
   * they could not pass (tests/AGENTS.md, "Coverage honesty"). */
  const size_t decided_before = mdbx_tst::site_hits("osal_sync_data_only");
  ASSERT_TRUE(commit_put_unique(env, dbi, serial++));
  if (mdbx_tst::site_hits("osal_sync_data_only") == decided_before)
    GTEST_SKIP() << "the system does not provide the data-only flush flag (no NtFlushBuffersFileEx import, "
                    "or the flag rejected at the first attempt)";

  /* Steady state, the file's size unchanged: each small NOMETASYNC commit
   * flushes data-only, none takes the full-flush leg. */
  size_t data_only_before = mdbx_tst::site_hits("osal_sync_data_only");
  size_t full_before = mdbx_tst::site_hits("osal_sync_full");
  ASSERT_TRUE(commit_put_unique(env, dbi, serial++));
  ASSERT_TRUE(commit_put_unique(env, dbi, serial++));
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_data_only"), data_only_before)
      << "an unchanged-size commit must take the data-only flush";
  EXPECT_EQ(mdbx_tst::site_hits("osal_sync_full"), full_before)
      << "an unchanged-size commit must not take the full-flush leg";

  /* Growth: enough data in one transaction to extend the file beyond its
   * current size - that commit's flush must be a full one (a data-only flush
   * does not guarantee that a grown EOF reaches the medium), with no
   * data-only attempt. */
  data_only_before = mdbx_tst::site_hits("osal_sync_data_only");
  full_before = mdbx_tst::site_hits("osal_sync_full");
  ASSERT_TRUE(commit_put_batch(env, dbi, serial, /* count */ 1500, /* value_bytes */ 1024));
  serial += 1500;
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_full"), full_before) << "a file-extending commit must take the full flush";
  EXPECT_EQ(mdbx_tst::site_hits("osal_sync_data_only"), data_only_before)
      << "a file-extending commit must not attempt the data-only flush";

  /* The copy destination is flushed the full way by its mode bits, regardless
   * of the latch, and must not attempt the data-only flush. */
  full_before = mdbx_tst::site_hits("osal_sync_full");
  data_only_before = mdbx_tst::site_hits("osal_sync_data_only");
  ASSERT_NO_THROW(env.copy(mdbx::path(kCopyPath), false));
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_full"), full_before) << "the copy legs must take the full flush";
  EXPECT_EQ(mdbx_tst::site_hits("osal_sync_data_only"), data_only_before)
      << "the copy must not attempt the data-only flush";

  /* The stale-latch guard: after a close Windows may hand the same handle
   * number to the next opener, so the latch must die with its handle - the
   * fresh handle starts with the unknown state and its first flush is a full
   * one, however well the numbers coincide.
   *
   * The baselines are taken AFTER mdbx_env_open() returned: the opener that
   * seizes the lock flushes the lock file itself (the lck_setup()
   * initialization msync carries MDBX_SYNC_DATA | MDBX_SYNC_SIZE - a full
   * flush by the mode bits), and the probe counters are process-wide, so the
   * baselines must not include the open's own flushes.
   *
   * The green side is derived from the engine, not assumed. (a) A pure commit
   * (no dirty pages) takes the fast pure-commit completion of
   * txn_basal_commit() and writes nothing, so it moves no probe counter.
   * (b) A clean NOMETASYNC re-open flushes nothing of its own beyond the
   * possible meta.geo update (the dxb_sync_locked() call of dxb_shape())
   * and the lock-file initialization above the baselines: the deferred meta
   * rides the next committing transaction's own sync (txn_basal_commit()'s
   * need_flush_for_nometasync fold), and with the single-unsynced-page skip
   * of dxb_sync_locked() the exact commit carrying the first flush is
   * model-dependent. So the leg pins no commit index: the base counters are
   * taken immediately after mdbx_env_open() returned, puts drive the commits
   * until the first full flush shows up, and the invariant makes every step
   * deterministic - with the latch reset at osal_openfile()
   * (`@anchor:windows-full-flush-eof-latch`), every flush of the reopened
   * data handle until its first full flush is itself a full one and a
   * data-only attempt is impossible (the candidate check requires the exact
   * handle number), and the close before the open cannot attempt a data-only
   * flush either (the data-only leg serves only a bare MDBX_SYNC_DATA
   * request: the close path's flushes come from env_sync(), whose main sync
   * computes its mode bits with IODQ after MDBX_NOMETASYNC is stripped from
   * the working flags, and whose meta-pages flush hardcodes IODQ; its
   * presync leg is the only bare-MDBX_SYNC_DATA flush, but it runs only when
   * unsynced_pages exceeds the presync threshold (256 KiB in whole pages by
   * default) - out of reach for the single deferred meta page the commits of
   * this leg leave). The run of this leg on a Windows+MPROBE cell stays with
   * the CI. */
  ASSERT_NO_THROW(env.close());
  mdbx::env_managed reopened(kTestPath,
                             mdbx::env_managed::create_parameters()
                                 .set_geometry(mdbx::geometry(256 << 10, 1 << 20, 16 << 20, -1, 16 << 20, -1))
                                 .set_file_mode_bits(0644),
                             mdbx::operate_parameters().set_max_maps(4).half_synchronous_weak_last(), false);
  /* The baselines, immediately after the open returned (the lock-file
   * initialization flush is already inside them). */
  const size_t data_only_before_reopen = mdbx_tst::site_hits("osal_sync_data_only");
  const size_t full_before_reopen = mdbx_tst::site_hits("osal_sync_full");

  /* The main dbi is (re)opened together with a put, in one committing
   * transaction: the transaction whose flush is observed carries data. */
  mdbx::txn_managed reopened_txn(reopened.start_write());
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(reopened_txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
  {
    char key[32], value[1] = {0};
    std::snprintf(key, sizeof key, "key-%u", serial);
    MDBX_val k = {key, std::strlen(key)}, v = {value, sizeof(value)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(reopened_txn.handle(), dbi, &k, &v, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(reopened_txn.commit());
  serial += 1;

  /* Further puts, one commit each, until the first flush of the reopened
   * handle; bounded, for the engine reading above leaves no room for a
   * longer run of flush-less commits, and a broken engine must fail, not
   * hang. */
  unsigned attempts = 0;
  for (; attempts < 8 && mdbx_tst::site_hits("osal_sync_full") == full_before_reopen; ++attempts)
    ASSERT_TRUE(commit_put_unique(reopened, dbi, serial++));
  ASSERT_LT(attempts, 8u) << "the reopened handle never reached its first flush";
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_full"), full_before_reopen)
      << "the first flush of the reopened handle must be a full one";
  EXPECT_EQ(mdbx_tst::site_hits("osal_sync_data_only"), data_only_before_reopen)
      << "no data-only attempt may happen before the first full flush of the reopened handle";

  /* That full flush rebuilt the latch: a steady commit is data-only again,
   * so the resets do not wedge the granularity off. The commit right after a
   * flushing one always syncs (the flushing commit left its own meta
   * unsynced), and the small put stays within the grown file's slack, so the
   * EOF is unchanged. */
  const size_t data_only_after_reopen = mdbx_tst::site_hits("osal_sync_data_only");
  ASSERT_TRUE(commit_put_unique(reopened, dbi, serial++));
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_data_only"), data_only_after_reopen)
      << "after the reopen's full flush the steady commits must be data-only again";

  /* The fallback leg, LAST: it sets the process-wide fallback latch, so no
   * assertion may follow it that needs a data-only flush. The guard disarms
   * the fault site on every exit path, a failed assertion included - an
   * armed site must not outlive its TEST() (tests/AGENTS.md, "Armed
   * faults"). */
  {
    const mdbx_tst::faults_guard faults({"osal_sync_data_only_err"});
    mdbx_tst::arm_fault("osal_sync_data_only_err", kStatusInvalidParameter);
    data_only_before = mdbx_tst::site_hits("osal_sync_data_only");
    full_before = mdbx_tst::site_hits("osal_sync_full");
    ASSERT_TRUE(commit_put_unique(reopened, dbi, serial++))
        << "the commit must succeed through the FlushFileBuffers() fallback";
    EXPECT_EQ(data_only_before + 1, mdbx_tst::site_hits("osal_sync_data_only"))
        << "the armed fault must be observed exactly once, at the single attempt";
    EXPECT_GT(mdbx_tst::site_hits("osal_sync_full"), full_before)
        << "the rejected attempt must fall back to the full flush";
  } /* the fault disarmed here by the guard, on every exit path */
  /* The latch: the site disarmed, but the attempt must not happen anymore. */
  data_only_before = mdbx_tst::site_hits("osal_sync_data_only");
  full_before = mdbx_tst::site_hits("osal_sync_full");
  ASSERT_TRUE(commit_put_unique(reopened, dbi, serial++));
  EXPECT_EQ(data_only_before, mdbx_tst::site_hits("osal_sync_data_only"))
      << "once rejected, the data-only attempt must be latched off for the process";
  EXPECT_GT(mdbx_tst::site_hits("osal_sync_full"), full_before) << "the latched-off commits flush the full way";
}
#else
TEST(ntflush_granularity_gh0847, windows_only) {
  const env_files_guard guard({kTestPath});
  MDBX_TST_TIMEOUT_SKIP();
  /* The granular flush sites live in the Windows osal-file.c; the registration
   * is the WIN32+MDBX_PROBES branch of tests/ut/issues/CMakeLists.txt, this
   * leg is the insurance for a stray POSIX build of the file. */
  GTEST_SKIP() << "the NtFlushBuffersFileEx granularity is Windows-only";
}
#endif /* Windows */
