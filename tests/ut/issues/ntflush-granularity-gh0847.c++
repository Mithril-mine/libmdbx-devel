/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

#include <cstdio>
#include <cstring>
#include <string>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/847: on Windows without
// MDBX_WRITEMAP the MDBX_NOMETASYNC mode paid a full FlushFileBuffers() per commit, several times
// slower than the durable modes. The fix routes both flush transports through the single granular
// classifier (`@anchor:windows-msync-fsync-granularity` of src/osal/windows/osal-io.c), whose
// granularity rides the derived grade of the request:
//
//   DATA                => FLUSH_FLAGS_FILE_DATA_ONLY,
//   DATA | SIZE         => FLUSH_FLAGS_NO_SYNC,
//   DATA | IODQ         => FLUSH_FLAGS_FILE_DATA_SYNC_ONLY,
//   DATA | SIZE | IODQ  => FlushFileBuffers().
//
// The grade is derived by the implementation from the environment state
// (`osal_io_derive_data_grade()`, src/osal/osal-io.c): DATA always, the SIZE bit when the file
// grew past the steady checkpoint, and - the deliberate deficiency fix #1073 п.1
// (windows-nometasync-steady-meta-ahead-of-its-data) - the storage sync (IODQ) for EVERY
// steady-signing commit, so the master's shapes change deliberately here: the small NOMETASYNC
// commit's step#1 asks DATA|IODQ (the data-sync-only flush) where master asked DATA-only, and the
// growing NOMETASYNC commit asks DATA|SIZE|IODQ (the full flush) where master asked DATA|SIZE.
// Each re-pinned expectation cites the deficiency, the fix and the proof in its scenario below.
// A durable write_file_io commit pays no flush leg at all: its pages go through the write-through
// handles of the Windows durable_iopath (the env-level provisioning io_provision(), src/env-io.c)
// - the overlapped descriptor for the data, the dsync descriptor for the metas (fd4meta) - so the
// order step of the merged commit-tail point finds nothing unsynced and the meta tail is skipped
// by the meta handle not being the lazy one, i.e. no flush call is ever made (confirmed by the
// first probes run in CI). The DATA|IODQ requests are driven by the public sync_to_disk() (the
// wrapper of mdbx_env_sync_ex()) of a NOMETASYNC environment: env_sync() strips MDBX_NOMETASYNC
// and, when forced, clears the rest of the bits, so its dxb_sync_locked() asks the flush at the
// durable grade - DATA|IODQ while the file size stands at the steady meta's one. The seizer's
// lck-init msync (DATA|SIZE through the mapped twin) pins the delegation.
//
// The granular flush is latched per volume (the dispatch tables latch the per-volume capability,
// issue https://github.com/Mithril-mine/libmdbx-devel/issues/1004) by the pointer-swap fallback
// pattern: the first refusal of a granular NtFlushBuffersFileEx() call swaps the environment's
// flush-leg entry to the full-flush implementation, and no granular request is attempted for
// that environment again - the full flush serves everything after it. The fallback scenario
// (driven by the msync_fsync_ntflush_err FAULT site, injected with STATUS_INVALID_PARAMETER)
// pins that swap; the evidence is per-environment (the entry's identity), so the scenario's
// position in the file is unrestricted - it stays last to keep the swap's effects confined to
// its own environment's window.
//
// The flush legs are observed through the probe-bus COLLECT sites inside the classifier, so the
// leg assertions need a build with MDBX_PROBES and MDBX_PROBES=1 in the environment. Where the
// bus is unavailable the unit says so and skips them; the first TEST pins the functional outcome
// alone and runs in every Windows cell. Red-before-green: on the unfixed code the sites do not
// exist, so the positive counter expectations read 0 and fail (the queries themselves succeed;
// the zero expectations are no proof) - provable on a Windows probes build only (no local Windows
// host here; the normal Windows CI cells run the functional TEST, the leg TEST skips there).
// The re-pinned rows are red against the pre-#1073 п.1 derivation the same way (the old counts
// read 0 against the new stream), judged by the win cells per the arm64 precedent of
// tests/AGENTS.md.

#if defined(_WIN32) || defined(_WIN64)
namespace {

constexpr const char *const kDurabilityPath = "issue847-durability.mdbx";
constexpr const char *const kDataOnlyPath = "issue847-data-only.mdbx";
constexpr const char *const kNoSyncPath = "issue847-no-sync.mdbx";
constexpr const char *const kDurableNoFlushPath = "issue847-durable-no-flush.mdbx";
constexpr const char *const kSyncDataIodqPath = "issue847-sync-data-iodq.mdbx";
constexpr const char *const kFallbackPath = "issue847-fallback.mdbx";
constexpr const char *const kMsyncLckPath = "issue847-msync-lck.mdbx";

/* The granular flush sites of osal_fsync() and the fault site at the NtFlushBuffersFileEx()
 * answer. Reach through the testing API's mdbx_tst_probe_ctl(), the always-available seam: the
 * probe-ctl.h++ accessors compile only with a per-target MDBX_PROBES definition, which this unit
 * does not carry (its registration must not depend on the build's probe option). */
constexpr const char *const kSiteDataOnly = "msync_fsync_data_only";
constexpr const char *const kSiteNoSync = "msync_fsync_no_sync";
constexpr const char *const kSiteDataSyncOnly = "msync_fsync_data_sync_only";
constexpr const char *const kSiteFull = "msync_fsync_full";
constexpr const char *const kSiteFault = "msync_fsync_ntflush_err";

/* The injected NTSTATUS for the fallback leg: STATUS_INVALID_PARAMETER (0xC000000D) as the
 * signed decimal the bus parses; it must arrive negative to fail NT_SUCCESS(). The oracle stays
 * count-based: the sufficient Flags per leg are pinned by the site counters below, so no
 * duplicate of the specification's FLUSH_FLAGS_* values is kept here. */
constexpr long kStatusInvalidParameter = -1073741811;

/* The `seen` counter of a probe site; 0 for a site that has not fired yet, negative when the
 * operation itself fails (the unfixed code, a non-probes build or a not-activated bus) - the
 * caller's assertions fail on that. The `query` operation answers `ok` even for a name with no
 * registry record: the probe sites register lazily at their first hit, so an `ok` reply without
 * a `site` line means the site has never fired and its count is zero. Reply format:
 *   site <name> <kind> <armed> <seen> <hits> <suppressed> <value> <file>:<line> */
long probe_seen(const char *tag) {
  char request[128], reply[1024];
  std::snprintf(request, sizeof request, "query %s", tag);
  if (mdbx_tst_probe_ctl(request, reply, sizeof reply) != 0)
    return -1;
  const char *const site = std::strstr(reply, "site ");
  if (!site)
    return 0; /* the operation succeeded, no record - the site has not fired yet */
  unsigned seen = 0;
  if (std::sscanf(site, "site %*s %*u %*u %u", &seen) != 1)
    return -1;
  return (long)seen;
}

bool probe_ctl(const char *request) {
  char reply[256];
  return mdbx_tst_probe_ctl(request, reply, sizeof reply) == 0;
}

void reset_flush_sites() {
  ASSERT_TRUE(probe_ctl((std::string("reset ") + kSiteDataOnly).c_str()));
  ASSERT_TRUE(probe_ctl((std::string("reset ") + kSiteNoSync).c_str()));
  ASSERT_TRUE(probe_ctl((std::string("reset ") + kSiteDataSyncOnly).c_str()));
  ASSERT_TRUE(probe_ctl((std::string("reset ") + kSiteFull).c_str()));
  ASSERT_TRUE(probe_ctl((std::string("reset ") + kSiteFault).c_str()));
}

/* The one guard a unit arming a FAULT site needs: an armed site outliving its TEST would fire in
 * the next unit of the same binary. The local RAII mirrors the purpose of probe-ctl.h++'s
 * faults_guard, which compiles only with the per-target MDBX_PROBES definition. */
struct fault_guard {
  const bool armed;
  explicit fault_guard(long code)
      : armed(probe_ctl(("fault " + std::string(kSiteFault) + " " + std::to_string(code)).c_str())) {
    if (!armed)
      ADD_FAILURE() << "arming " << kSiteFault << " failed";
  }
  ~fault_guard() {
    if (armed) {
      char reply[256];
      EXPECT_EQ(0, mdbx_tst_probe_ctl("fault msync_fsync_ntflush_err none", reply, sizeof reply));
    }
  }
  fault_guard(const fault_guard &) = delete;
};

bool commit_put(mdbx::env_managed &env, MDBX_dbi dbi, const char *key, const std::string &value) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    return false;
  MDBX_val k = {const_cast<char *>(key), std::strlen(key)}, v = {const_cast<char *>(value.data()), value.size()};
  if (mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS) {
    mdbx_txn_abort(txn);
    return false;
  }
  return mdbx_txn_commit(txn) == MDBX_SUCCESS;
}

/* Opens the unnamed table through a one-shot write transaction; the bool-returning
 * form for the helpers - it reports the failure and returns false, and the caller's
 * assertion propagates it. A throwing commit propagates to the TEST by itself. */
bool open_main_dbi(mdbx::env_managed &env, MDBX_dbi &dbi) {
  mdbx::txn_managed txn = env.start_write();
  const int rc = mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi);
  if (rc != MDBX_SUCCESS) {
    EXPECT_EQ(MDBX_SUCCESS, rc) << "mdbx_dbi_open";
    return false;
  }
  EXPECT_NO_THROW(txn.commit());
  return true;
}

/* Reads a key back through a fresh read transaction, expecting the given value. */
void expect_persisted(mdbx::env_managed &env, MDBX_dbi dbi, const char *key, const std::string &value) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn));
  MDBX_val k = {const_cast<char *>(key), std::strlen(key)}, v = {};
  const int rc = mdbx_get(txn, dbi, &k, &v);
  ASSERT_EQ(MDBX_SUCCESS, rc) << "key " << key;
  ASSERT_EQ(value.size(), v.iov_len) << "key " << key;
  ASSERT_EQ(0, memcmp(v.iov_base, value.data(), value.size())) << "key " << key;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(txn));
}

/* The small two-leg geometry of the flush scenarios: a fresh file starts at the lower bound, so
 * a commit whose data exceed it carries the MDBX_SYNC_SIZE bit, small ones do not. */
mdbx::geometry scenario_geometry() { return mdbx::geometry(64 << 10, -1, 32 << 20, 4 << 10, 4 << 10, -1); }

const std::string kSmallValue = "v";
const std::string kGrowValue(2 << 20, 'x');

} // namespace

TEST(ntflush_granularity_gh0847, commits_survive_reopen_across_flush_legs) {
  const env_files_guard guard({kDurabilityPath});

  /* The NOMETASYNC commits go through the granular legs: whatever the system serves, the commit
   * must persist the data and the reopened environment must read it back. */
  {
    mdbx::env_managed env(kDurabilityPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "nometa-1", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "nometa-2", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "nometa-3", kGrowValue));
    ASSERT_NO_THROW(env.close());
  }
  {
    mdbx::env_managed env(kDurabilityPath, mdbx::env_managed::create_parameters(),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    expect_persisted(env, dbi, "nometa-1", kSmallValue);
    expect_persisted(env, dbi, "nometa-2", kSmallValue);
    expect_persisted(env, dbi, "nometa-3", kGrowValue);
    ASSERT_NO_THROW(env.close());
  }

  /* The durable commits persist through the write-through handles of the durable_iopath (they
   * pay no osal_fsync() leg at all), so whatever the system serves, the commit must persist the
   * data and the reopened environment must read it back. */
  {
    mdbx::env_managed env(kDurabilityPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "durable-1", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "durable-2", kGrowValue));
    ASSERT_NO_THROW(env.close());
  }
  {
    mdbx::env_managed env(kDurabilityPath, mdbx::env_managed::create_parameters(),
                          mdbx::operate_parameters().write_file_io(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    expect_persisted(env, dbi, "durable-1", kSmallValue);
    expect_persisted(env, dbi, "durable-2", kGrowValue);
    ASSERT_NO_THROW(env.close());
  }
}

TEST(ntflush_granularity_gh0847, flush_legs_follow_syncmode_bits) {
  char reply[256];
  if (mdbx_tst_probes_active() != 1 || mdbx_tst_probe_ctl("sync", reply, sizeof reply) != 0)
    GTEST_SKIP() << "the probe-bus is not built in (MDBX_PROBES off) or not activated "
                    "(MDBX_PROBES=1 expected in the environment)";

  const env_files_guard guard(
      {kDataOnlyPath, kNoSyncPath, kDurableNoFlushPath, kSyncDataIodqPath, kFallbackPath, kMsyncLckPath});

  /* A small NOMETASYNC commit asks DATA|IODQ: each of its three measured commits is served by
   * the data-sync-only flush, and never by the full one. Re-pinned deliberately (master asked
   * DATA-only here): the deficiency windows-nometasync-steady-meta-ahead-of-its-data (#1073 п.1)
   * - master's NOMETASYNC step#1 flush synced the data pages but not the storage cache, so the
   * steady meta of the previous commit could be ordered ahead of its data; the fix derives the
   * storage sync (IODQ) for every steady-signing commit (osal_io_derive_data_grade(),
   * src/osal/osal-io.c); the proof is this very count (3 x data_sync_only, zero data-only - the
   * old expectation reads 0 against the new stream). The count of three is exact, per the merged
   * commit-tail point: a NOMETASYNC env has no write-through overlapped handle (the
   * durable_iopath of the env-level provisioning excludes the mode), so every commit's data pages
   * go through the buffered lazy_fd and stand in unsynced_pages on top of the previous commit's
   * deferred meta (+1 of the durability step); at least 2 unsynced pages means the single-page
   * shortcut never fires, the order step is paid once, and the durability step under NOMETASYNC
   * pays none (the meta stays deferred). The commit-begin presync of txn_basal_commit() is
   * suppressed by need_flush_for_nometasync (the previous writer's meta_sync_txnid matches the
   * NOMETASYNC_LAZY_FD distance), and no env_sync() caller runs inside the window - hence exactly
   * one flush per commit. */
  {
    mdbx::env_managed env(kDataOnlyPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "warmup-1", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "warmup-2", kSmallValue));
    reset_flush_sites();
    ASSERT_TRUE(commit_put(env, dbi, "one", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "two", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "three", kSmallValue));
    EXPECT_EQ(3, probe_seen(kSiteDataSyncOnly)) << "each small NOMETASYNC commit asks the data-sync-only flush";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly)) << "master's data-only shape is gone (the #1073 п.1 fix)";
    EXPECT_EQ(0, probe_seen(kSiteNoSync)) << "no size change, so no metadata flush";
    EXPECT_EQ(0, probe_seen(kSiteFull)) << "a small NOMETASYNC commit must not pay FlushFileBuffers()";
    ASSERT_NO_THROW(env.close());
  }

  /* A NOMETASYNC commit growing the file asks DATA|SIZE|IODQ: the full flush, exactly once, with
   * no other leg taken. Re-pinned deliberately (master asked DATA|SIZE - the NO_SYNC metadata
   * flush without the storage sync): the same #1073 п.1 deficiency as the scenario above - the
   * storage sync rides every steady-signing commit now, and DATA|SIZE|IODQ is the full flush by
   * the classifier's mapping; the proof is this very count (1 x full, zero no_sync - the old
   * expectation reads 0 against the new stream). */
  {
    mdbx::env_managed env(kNoSyncPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "warmup", kSmallValue));
    reset_flush_sites();
    ASSERT_TRUE(commit_put(env, dbi, "grow", kGrowValue));
    EXPECT_EQ(1, probe_seen(kSiteFull)) << "the growing NOMETASYNC commit asks the full flush";
    EXPECT_EQ(0, probe_seen(kSiteNoSync)) << "master's NO_SYNC shape is gone (the #1073 п.1 fix)";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly));
    EXPECT_EQ(0, probe_seen(kSiteDataSyncOnly));
    ASSERT_NO_THROW(env.close());
  }

  /* A durable write_file_io commit pays no flush call at all on Windows: the durable_iopath of
   * the env-level provisioning (io_provision(), src/env-io.c) opens the write-through handles -
   * the overlapped descriptor carries the data pages (the transport shape of txn_basal_commit()),
   * the dsync descriptor is fd4meta - so the order step of the merged commit-tail point finds no
   * unsynced pages and the durability step is skipped by the meta handle not being the lazy one.
   * Measured by the first probes run in CI: all the counters stay 0. */
  {
    mdbx::env_managed env(kDurableNoFlushPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "warmup", kSmallValue));
    reset_flush_sites();
    ASSERT_TRUE(commit_put(env, dbi, "one", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "two", kSmallValue));
    EXPECT_EQ(0, probe_seen(kSiteDataOnly));
    EXPECT_EQ(0, probe_seen(kSiteNoSync));
    EXPECT_EQ(0, probe_seen(kSiteDataSyncOnly)) << "the write-through handles leave no flush for osal_fsync()";
    EXPECT_EQ(0, probe_seen(kSiteFull));
    ASSERT_NO_THROW(env.close());
  }

  /* The DATA|IODQ request through the public sync: a NOMETASYNC environment with a backlog of
   * small commits, then the forced sync_to_disk() (the wrapper of mdbx_env_sync_ex()). env_sync()
   * strips MDBX_NOMETASYNC and, being forced, clears the rest of the bits, so the order step of
   * the merged commit-tail point flushes the backlog by DATA|IODQ - no SIZE bit, the file size is
   * unchanged since the steady meta - and the meta write re-commits the head steady paying one
   * more DATA|IODQ (the durability step's leg, the meta handle being the buffered lazy_fd of the
   * NOMETASYNC mode). The presync of env_sync() stays silent: its 256 KiB threshold is far above
   * the few-page backlog. */
  {
    mdbx::env_managed env(kSyncDataIodqPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "warmup-1", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "warmup-2", kSmallValue));
    ASSERT_TRUE(commit_put(env, dbi, "warmup-3", kSmallValue));
    reset_flush_sites();
    ASSERT_TRUE(env.sync_to_disk(true));
    EXPECT_GE(probe_seen(kSiteDataSyncOnly), 1) << "the forced sync asks the data-sync flush at the durable grade";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly));
    EXPECT_EQ(0, probe_seen(kSiteNoSync));
    EXPECT_EQ(0, probe_seen(kSiteFull));
    ASSERT_NO_THROW(env.close());
  }

  /* The mapped-file twin (`osal_msync`): the seizer's lck-init msync (DATA|SIZE through
   * osal_msync()) must be served by the metadata flush of the shared osal_fsync(), without a
   * data-only or full leg. The window covers the whole construction and stays exact: the fresh
   * file's metas are pwritten by dxb_setup() with no flush at all, the geometry setters do not
   * reach env_sync(), and the seizer's msync is the only request of the open path. */
  {
    reset_flush_sites();
    mdbx::env_managed env(kMsyncLckPath, mdbx::env_managed::create_parameters(),
                          mdbx::operate_parameters().write_file_io(), false);
    EXPECT_EQ(1, probe_seen(kSiteNoSync)) << "the seizer's lck msync (DATA|SIZE) rides the osal_msync() twin";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly));
    EXPECT_EQ(0, probe_seen(kSiteFull));
    ASSERT_NO_THROW(env.close());
  }

  /* The fallback and the latch (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1004): a rejected granular attempt must
   * serve the request by the full flush and leave the commit successful - and it LATCHES the
   * volume's capability: the next request is served by the full flush WITHOUT a granular attempt
   * (a known-rejected request is not repeated; master retried it per call, the deficiency the
   * dispatch tables fix). The granular attempt of this scenario's commits is the data-sync-only
   * flush (the same #1073 п.1 deficiency as the first scenario: the storage sync rides every
   * steady-signing commit, so the small NOMETASYNC commit's order step derives DATA|IODQ and the
   * classifier serves it by FLUSH_FLAGS_FILE_DATA_SYNC_ONLY - master's attempt went through the
   * data-only site, and the re-pinned expectations follow the derivation; the proof is this very
   * count pair: data_sync_only 1 / data_only 0 against the new stream). Each window's counts are
   * exact: the commit-begin presync of txn_basal_commit() is suppressed by
   * need_flush_for_nometasync and no other flush-path caller runs here, so `full` counts the
   * injected attempt's fallback alone, then the swapped request's serving alone. The fault must be disarmed before the
   * second commit: the `fault` op only stores fault_code and the `reset` op clears the seen/hits/suppressed counters
   * (src/logging_and_debug.c), so a mere reset would leave the injection armed and the second
   * commit would pay the injected failure again. The scenario keeps to its own environment's
   * window: the swap is that environment's evidence (the dispatch table's flush-leg entry), the
   * earlier scenarios' environments are untouched. */
  {
    mdbx::env_managed env(kFallbackPath, mdbx::env_managed::create_parameters().set_geometry(scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(open_main_dbi(env, dbi));
    ASSERT_TRUE(commit_put(env, dbi, "warmup", kSmallValue));
    reset_flush_sites();
    const fault_guard fault(kStatusInvalidParameter);
    ASSERT_TRUE(commit_put(env, dbi, "injected", kSmallValue));
    EXPECT_EQ(1, probe_seen(kSiteDataSyncOnly)) << "the granular attempt was made";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly)) << "master's data-only shape is gone (the #1073 п.1 fix)";
    EXPECT_EQ(0, probe_seen(kSiteNoSync)) << "no size change, so no metadata flush";
    EXPECT_EQ(1, probe_seen(kSiteFull)) << "the rejected attempt fell back to the full flush";
    ASSERT_TRUE(probe_ctl((std::string("fault ") + kSiteFault + " none").c_str())) << "disarm the injected fault";
    reset_flush_sites();
    ASSERT_TRUE(commit_put(env, dbi, "after", kSmallValue));
    EXPECT_EQ(0, probe_seen(kSiteDataSyncOnly)) << "no granular retry after the swap (issue 1004)";
    EXPECT_EQ(0, probe_seen(kSiteDataOnly)) << "master's data-only shape is gone (the #1073 п.1 fix)";
    EXPECT_EQ(0, probe_seen(kSiteNoSync)) << "no size change, so no metadata flush";
    EXPECT_EQ(1, probe_seen(kSiteFull)) << "the swapped request is served by the full flush alone";
    ASSERT_NO_THROW(env.close());
  }
}

#else /* !Windows */

TEST(ntflush_granularity_gh0847, commits_survive_reopen_across_flush_legs) {
  GTEST_SKIP() << "the granular NtFlushBuffersFileEx() flush lives in the Windows "
                  "osal_fsync()/osal_msync() (issue 847)";
}

TEST(ntflush_granularity_gh0847, flush_legs_follow_syncmode_bits) {
  GTEST_SKIP() << "the granular NtFlushBuffersFileEx() flush lives in the Windows "
                  "osal_fsync()/osal_msync() (issue 847)";
}

#endif /* Windows */