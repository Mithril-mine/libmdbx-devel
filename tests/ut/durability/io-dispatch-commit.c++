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
/// The I/O dispatch's correctness legs (the io-dispatch.md design record,
/// the invariants of the dispatch lemma): the commit's request stream per
/// mode and leg, the fault injection at every durability point, and the
/// flush-policy re-selection on an option change.
///
/// - CommitShape: per mode x leg, the steady-state stream of one small
///   commit is asserted through the dispatch's probe sites - the hits and
///   the monotonic sequence stamps prove the shape, and on the explicit
///   -write legs whose commits sign steady the ordering point goes
///   strictly before the meta write (the ordering invariant I1; the
///   weak-tail commits carry no flush request at all - the #1073 п.2
///   fix's probe witness). The WRITEMAP leg's data and meta flushes ride
///   one point (msync_range), so their intra-point order is pinned by the
///   engine's natural order (the I1 success-flag assert in
///   dxb_sync_locked()) and the leg pins the counts (the budget agreement
///   I4, the io-budget unit's own channel).
/// - FaultPoints: every durability point is failed by the fault injection -
///   the commit reports the injected error, the environment goes fatal, the
///   next mdbx_txn_begin() answers MDBX_PANIC, and nothing is signed steady
///   over the unsynced data (the failure invariant I3). The copy's
///   flush_whole/set_size faults leave the environment healthy (a copy's
///   failure is not the environment's).
/// - PolicyOption: the flush-policy option's change re-runs the selection
///   synchronously - `definitely-no` elides the flush requests of the
///   following commits, `auto` restores them (on a disk-backed tree; a
///   tmpfs build tree resolves auto to the flush-less outcome itself, see
///   the details area's io-dispatch unit).
///
/// Registered only where the probe bus is compiled in (the MDBX_PROBES
/// CMake gate) and activated (the MDBX_PROBES environment the registration
/// exports; a run without it skips with the reason - coverage honesty).

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../probe-ctl.h++"

#if !defined(_WIN32)
#include <sys/statfs.h>
#endif /* !Windows */

namespace {

constexpr const char *site_write_pages = "osal_io_write_pages";
constexpr const char *site_write_meta = "osal_io_write_meta";
constexpr const char *site_flush_data = "osal_io_flush_after_data";
constexpr const char *site_flush_meta = "osal_io_flush_after_meta";
constexpr const char *site_kick = "osal_io_kick";
constexpr const char *site_msync_range = "osal_io_msync_range";
constexpr const char *site_flush_whole = "osal_io_flush_whole";
constexpr const char *site_set_size = "osal_io_set_size";
constexpr const char *site_commit_tail = "osal_io_commit_tail";
constexpr const char *site_commit_sign = "osal_io_commit_sign";
constexpr const char *site_push_sfr = "osal_sfr_write";

/* the sign actions of the commit (the OSAL_SIGN_* values of
 * src/osal/osal.h; the engine's commit-sign site carries one per commit,
 * the tests read the site's last value) */
constexpr size_t sign_steady = 0;
constexpr size_t sign_keep = 1;
constexpr size_t sign_weak = 2;

/* the FAULT sites beside the COLLECT ones: the injection points carry the
 * `_err` names in the bus registry */
constexpr const char *fault_write_pages = "osal_io_write_pages_err";
constexpr const char *fault_write_meta = "osal_io_write_meta_err";
constexpr const char *fault_flush_data = "osal_io_flush_data_err";
constexpr const char *fault_flush_meta = "osal_io_flush_meta_err";
constexpr const char *fault_kick = "osal_io_kick_err";
constexpr const char *fault_msync_range = "osal_io_msync_range_err";
constexpr const char *fault_flush_whole = "osal_io_flush_whole_err";
constexpr const char *fault_set_size = "osal_io_set_size_err";

/* The scenario's sites: only these are scanned for the deltas and the
 * sequence stamps (a site's bus record exists once it fired; a site that
 * never fires in a scenario has none to query). */
const char *scenario_sites[9] = {};

void use_sites(const char *const *names) {
  memset(scenario_sites, 0, sizeof(scenario_sites));
  for (unsigned i = 0; names[i] != nullptr; ++i) {
    scenario_sites[i] = names[i];
    /* precreate the site's bus record (an arm with the zero code injects
     * nothing: the fires count as hits, the site's own answer stands) - a
     * site's record exists only once it fired or was precreated, and the
     * queries below must not fail on a not-yet-fired one */
    char reply[64];
    const std::string request = "fault " + std::string(names[i]) + " 0";
    EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
  }
}

/* Zeroes the scenario sites' counters after a warmup commit: the measured
 * window's hit assertions read their own deltas alone, not the warmup's
 * residue. The sequence stamps survive (the resets touch the counters, not
 * the captured values the order legs compare). */
void reset_site_counters() {
  char reply[64];
  for (unsigned i = 0; i < 8 && scenario_sites[i] != nullptr; ++i) {
    const std::string request = "reset " + std::string(scenario_sites[i]);
    EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
  }
}

int site_index(const char *name) {
  for (unsigned i = 0; i < 8; ++i)
    if (strcmp(scenario_sites[i], name) == 0)
      return (int)i;
  ADD_FAILURE() << "the site is not in the scenario's list: " << name;
  return 0;
}

size_t hits_of(const char *name) { return mdbx_tst::site_hits(name); }
size_t value_of(const char *name) { return mdbx_tst::site_value(name); }

/* The probe bus must be activated for the legs: the FAULT sites and the
 * sequence stamps live in it. The CMake gate builds the unit only where
 * the bus is compiled in; the runtime activation is the MDBX_PROBES
 * environment the registration exports. */
void require_probes() {
  if (!mdbx_tst_probes_active())
    GTEST_SKIP() << "the probe bus is not activated (MDBX_PROBES is not set)";
}

/* The small put of the reference workload: one entry, no geometry change. */
void put_one(MDBX_txn *txn, MDBX_dbi dbi, unsigned n) {
  char keybuf[32];
  char valbuf[64];
  memset(valbuf, int(n & 0xFF), sizeof valbuf);
  MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", n))};
  MDBX_val data = {valbuf, sizeof valbuf};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT));
}

MDBX_dbi open_main(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi));
  return dbi;
}

/* The raw-C environment owner of the legs whose open flags the C++
 * parameters have no counterpart for: the pure MDBX_SAFE_NOSYNC (without
 * MDBX_NOMETASYNC) - tests/AGENTS.md keeps the C calls on a raw handle for
 * exactly this case, the reason at the site. */
struct raw_env_t {
  MDBX_env *env = nullptr;
  raw_env_t(const char *path, MDBX_env_flags_t flags) {
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
    if (env) {
      EXPECT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, flags, 0644));
    }
  }
  ~raw_env_t() {
    if (env) {
      mdbx_env_close_ex(env, true);
      env = nullptr;
    }
  }
  raw_env_t(const raw_env_t &) = delete;
  raw_env_t &operator=(const raw_env_t &) = delete;
  operator MDBX_env *() noexcept { return env; }
};

MDBX_txn *start_write(MDBX_env *env) {
  MDBX_txn *txn = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  return txn;
}

void commit_small(MDBX_env *env, unsigned n) {
  MDBX_txn *txn = start_write(env);
  ASSERT_NE(nullptr, txn);
  put_one(txn, open_main(txn), n);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
}

/* A write transaction whose commit must fail with the armed fault. */
void put_and_fail(MDBX_env *env) {
  MDBX_txn *txn = start_write(env);
  ASSERT_NE(nullptr, txn);
  put_one(txn, open_main(txn), 1);
  EXPECT_NE(MDBX_SUCCESS, mdbx_txn_commit(txn));
}

/* One steady-state commit and its dispatch stream: the deltas of every
 * scenario site's hits, plus the sites' sequence stamps. */
struct stream_t {
  size_t hits[8];
  size_t value[8];
};

stream_t run_commit(MDBX_env *env, unsigned n) {
  stream_t before = {};
  for (unsigned i = 0; i < 8; ++i)
    before.hits[i] = scenario_sites[i] ? hits_of(scenario_sites[i]) : 0;
  commit_small(env, n);
  stream_t after = {};
  for (unsigned i = 0; i < 8; ++i) {
    after.hits[i] = scenario_sites[i] ? hits_of(scenario_sites[i]) : 0;
    after.value[i] = scenario_sites[i] ? value_of(scenario_sites[i]) : 0;
  }
  for (int i = 0; i < 8; ++i)
    after.hits[i] -= before.hits[i];
  return after;
}

/* The scenario's parameters: the io-mode (the leg) and the durability
 * (the mode). */
mdbx::env::operate_parameters ops(mdbx::env::mode mode, mdbx::env::durability durability) {
  return mdbx::operate_parameters().set_mode(mode).set_durability(durability);
}

void set_writethrough_zero(MDBX_env *env) {
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_writethrough_threshold, 0));
}

/* Reads the last committed txnid over the metas on disk: the
 * "nothing signed steady" witness of the fault legs - a faulted commit
 * never moves it. */
uint64_t head_recent_txnid(MDBX_env *env) {
  MDBX_envinfo info;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  return info.mi_recent_txnid;
}

/* The reopen witness: reopens the files read-only and reads the head over
 * them - nothing signed steady over the unsynced data, and the faulted
 * transaction's write is absent. The faults must be disarmed before this
 * runs (the reopen's own open-path I/O must stay live). */
void reopen_witness(const char *path, uint64_t head_before, unsigned n_absent) {
  MDBX_envinfo info;
  {
    mdbx::env_managed reader(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                             mdbx::operate_parameters().set_mode(mdbx::env::mode::readonly), false);
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(reader, nullptr, &info, sizeof(info)));
    mdbx::txn_managed txn = reader.start_read();
    MDBX_dbi dbi = 0;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
    char keybuf[32];
    MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", n_absent))};
    MDBX_val data = {nullptr, 0};
    EXPECT_EQ(MDBX_NOTFOUND, mdbx_get(txn.handle(), dbi, &key, &data));
  }
  EXPECT_EQ(head_before, info.mi_recent_txnid);
}

/* True when the working tree is a tmpfs: there the auto policy resolves to
 * the flush-less outcome by itself (the RAM-backed rule). */
bool tree_is_tmpfs() {
#if defined(_WIN32)
  return false;
#else
  struct statfs sfs;
  if (statfs(".", &sfs) != 0)
    return false;
  return (uint64_t)sfs.f_type == 0x01021994u /* TMPFS_MAGIC */;
#endif
}

} /* namespace */

/* The explicit-write (fd) durable leg: the small commit's data rides the
 * write-through dsync descriptor, so the commit pays no flush request at
 * all - the stream is write_pages then write_meta, nothing else. */
TEST(CommitShape, DurableFd) {
  require_probes();
  const env_files_guard guard({"io-dispatch-durable-fd.db"});
  mdbx::env_managed env("io-dispatch-durable-fd.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  const char *const sites[] = {site_write_pages, site_write_meta, nullptr};
  use_sites(sites);
  commit_small(env, 0);
  const stream_t st = run_commit(env, 1);
  EXPECT_EQ(1u, st.hits[site_index(site_write_pages)]);
  EXPECT_EQ(1u, st.hits[site_index(site_write_meta)]);
  /* the data batch is written before the meta write */
  EXPECT_LT(value_of(site_write_pages), value_of(site_write_meta));
}

/* The explicit-write NOMETASYNC leg: the steady-state stream is
 * write_pages -> the per-commit push -> write_meta - ONE operation per
 * commit, the asynchronous writeback push from offset zero covering the
 * data pages and the meta pages written before it (the owner's concept of
 * 22.12: data(N) is pushed by commit N's op, meta(N) by commit N+1's one -
 * the temporal separation is the order guarantee behind the STEADY sign).
 * The push goes strictly before the meta write (the ordering invariant
 * I1), the blocking flush point does not fire, and the meta-sync stays
 * deferred (the meta handle is the buffered one here). Red-before-green:
 * on the tree without the push leg the site does not exist and the
 * expectations read zeros. */
TEST(CommitShape, NometasyncFd) {
  require_probes();
  const env_files_guard guard({"io-dispatch-nometasync-fd.db"});
  mdbx::env_managed env("io-dispatch-nometasync-fd.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::half_synchronous_weak_last), false);
  const char *const sites[] = {site_write_pages, site_push_sfr,    site_flush_data,
                               site_write_meta,  site_commit_sign, nullptr};
  use_sites(sites);
  commit_small(env, 0);
  /* the second commit is the steady state: the first one's unsynced page
   * makes the data batch take the buffered descriptor and the commit pays
   * its one op - the push - before the meta write */
  (void)run_commit(env, 1);
  const stream_t st = run_commit(env, 2);
  EXPECT_EQ(1u, st.hits[site_index(site_write_pages)]);
  EXPECT_EQ(1u, st.hits[site_index(site_push_sfr)])
      << "the NOMETASYNC commit's one op is the writeback push from offset zero";
  EXPECT_EQ(0u, st.hits[site_index(site_flush_data)]) << "no blocking flush for the push-served shape";
  EXPECT_EQ(1u, st.hits[site_index(site_write_meta)]);
  /* I1: the push (the order step) strictly before the meta write */
  EXPECT_LT(value_of(site_push_sfr), value_of(site_write_meta));
  EXPECT_LT(value_of(site_write_pages), value_of(site_push_sfr));
  /* the STEADY sign rides the temporal separation */
  EXPECT_EQ(sign_steady, value_of(site_commit_sign));
}

/* The explicit-write SAFE_NOSYNC leg (which includes the NOMETASYNC bit by
 * design, the sync_modes contract): the weak-tail commit's stream is
 * write_pages -> write_meta with NO flush request at all - the step 1 of
 * the weak tail and the meta's durability flush are both skipped, the meta
 * stays deferred and the unsynced accounting unchanged (the #1073 п.2
 * fix's probe witness: no durability request for the weak-tail commits;
 * the ordering point does not exist for them - nothing signs steady).
 * The checkpoint-class flushes stay: the forced sync (the durable shape)
 * pays the order point and the commit durability. */
TEST(CommitShape, SafeNosyncFd) {
  require_probes();
  const env_files_guard guard({"io-dispatch-safenosync-fd.db"});
  mdbx::env_managed env("io-dispatch-safenosync-fd.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::lazy_weak_tail), false);
  const char *const sites[] = {site_write_pages, site_flush_data, site_write_meta, site_flush_meta, nullptr};
  use_sites(sites);
  commit_small(env, 0);
  (void)run_commit(env, 1);
  const stream_t st = run_commit(env, 2);
  EXPECT_EQ(1u, st.hits[site_index(site_write_pages)]);
  EXPECT_EQ(0u, st.hits[site_index(site_flush_data)]);
  EXPECT_EQ(1u, st.hits[site_index(site_write_meta)]);
  EXPECT_EQ(0u, st.hits[site_index(site_flush_meta)]);
  /* the weak-tail stream: the data batch before the meta write */
  EXPECT_LT(value_of(site_write_pages), value_of(site_write_meta));

  /* the checkpoint-class flushes stay: the forced sync clears the flags to
     the durable shape - the order point and the commit durability fire */
  const size_t data_before = hits_of(site_flush_data);
  const size_t meta_before = hits_of(site_flush_meta);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_sync_ex(env, true, false));
  EXPECT_EQ(1u, hits_of(site_flush_data) - data_before);
  EXPECT_EQ(1u, hits_of(site_flush_meta) - meta_before);
}

/* The merged commit-tail point's witness: ONE indirect call per commit -
 * the three tail actions (the order of the data, the meta write through
 * the engine's callback, the post-meta durability) served by a single
 * dispatch entry, its internal steps' own sites firing inside. The fd and
 * the WRITEMAP legs both pin the one-fire shape beside their internal
 * legs' counts. */
TEST(CommitShape, MergedPoint) {
  require_probes();
  {
    const env_files_guard guard({"io-dispatch-merged-fd.db"});
    mdbx::env_managed env("io-dispatch-merged-fd.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
    const char *const sites[] = {site_commit_tail, site_write_pages, site_write_meta, nullptr};
    use_sites(sites);
    commit_small(env, 0);
    const stream_t st = run_commit(env, 1);
    EXPECT_EQ(1u, st.hits[site_index(site_commit_tail)]) << "one merged-point call per commit";
    EXPECT_EQ(1u, st.hits[site_index(site_write_pages)]);
    EXPECT_EQ(1u, st.hits[site_index(site_write_meta)]);
    EXPECT_LT(value_of(site_write_pages), value_of(site_write_meta)) << "the data before the meta";
  }
  {
    const env_files_guard guard({"io-dispatch-merged-wm.db"});
    mdbx::env_managed env("io-dispatch-merged-wm.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          ops(mdbx::env::mode::write_mapped_io, mdbx::env::durability::robust_synchronous), false);
    const char *const sites[] = {site_commit_tail, site_msync_range, nullptr};
    use_sites(sites);
    commit_small(env, 0);
    const stream_t st = run_commit(env, 1);
    EXPECT_EQ(1u, st.hits[site_index(site_commit_tail)]) << "one merged-point call per commit";
    EXPECT_EQ(2u, st.hits[site_index(site_msync_range)]) << "the order and the meta flush inside it";
  }
}

/* The WRITEMAP durable leg: the data and the meta flushes ride the mapped
 * transport's point (msync_range) - two requests per durable commit, the
 * data's one before the meta's one (the same point, so the intra-point
 * order is the engine's natural order, pinned by the I1 success-flag
 * assert; the leg pins the counts - the budget agreement I4). */
TEST(CommitShape, DurableWritemap) {
  require_probes();
  const env_files_guard guard({"io-dispatch-durable-wm.db"});
  mdbx::env_managed env("io-dispatch-durable-wm.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_mapped_io, mdbx::env::durability::robust_synchronous), false);
  const char *const sites[] = {site_msync_range, nullptr};
  use_sites(sites);
  commit_small(env, 0);
  const stream_t st = run_commit(env, 1);
  EXPECT_EQ(2u, st.hits[site_index(site_msync_range)]);
}

/* The fault at the ordering point (flush_after_data) of a durable
 * explicit-write commit with the buffered data descriptor: the commit
 * reports the injected error, the environment goes fatal, the next
 * mdbx_txn_begin() answers MDBX_PANIC, and the committed head stays where
 * it was - nothing signed steady over the unsynced data (I3). The faults
 * are disarmed before the reopen, whose own open-path I/O must stay live. */
TEST(FaultPoints, FlushAfterData) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-data.db"});
  const char *const path = "io-dispatch-fault-data.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);
  const uint64_t head_before = head_recent_txnid(env);

  {
    mdbx_tst::faults_guard guard_faults({fault_flush_data});
    mdbx_tst::arm_fault(fault_flush_data, MDBX_EIO);
    put_and_fail(env);
    /* the environment went fatal: the next txn_begin answers MDBX_PANIC */
    MDBX_txn *refused = nullptr;
    EXPECT_EQ(MDBX_PANIC, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &refused));
  }
  env.close(true);
  reopen_witness(path, head_before, 1);
}

/* The fault at the meta write (write_meta): the draft/identity erasure has
 * landed, the durability write fails, the undo runs best-effort, the
 * commit fails and the head stays the old steady one. */
TEST(FaultPoints, WriteMeta) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-meta.db"});
  const char *const path = "io-dispatch-fault-meta.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  commit_small(env, 0);
  const uint64_t head_before = head_recent_txnid(env);

  {
    mdbx_tst::faults_guard guard_faults({fault_write_meta});
    mdbx_tst::arm_fault(fault_write_meta, MDBX_EIO);
    put_and_fail(env);
    MDBX_txn *refused = nullptr;
    EXPECT_EQ(MDBX_PANIC, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &refused));
  }
  env.close(true);
  reopen_witness(path, head_before, 1);
}

/* The fault at the commit durability point (flush_after_meta): the
 * meta_sync of the forced sync - after the steady sync - fails with the
 * injected error, the environment goes fatal (env_sync()'s failure path)
 * and the next mdbx_txn_begin() answers MDBX_PANIC. */
TEST(FaultPoints, FlushAfterMeta) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-flushmeta.db"});
  mdbx::env_managed env("io-dispatch-fault-flushmeta.db",
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::lazy_weak_tail), false);
  commit_small(env, 0);

  mdbx_tst::faults_guard guard_faults({fault_flush_meta});
  mdbx_tst::arm_fault(fault_flush_meta, MDBX_EIO);
  EXPECT_NE(MDBX_SUCCESS, mdbx_env_sync_ex(env, true, false));
  MDBX_txn *refused = nullptr;
  EXPECT_EQ(MDBX_PANIC, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &refused));
}

/* The fault at the data batch write (write_pages) of a durable
 * explicit-write commit: nothing was flushed nor written, the commit fails
 * before the meta write - and the failure is not the environment's fatal
 * state (the pages belong to the aborted transaction alone), so the
 * environment stays usable and the head stays. */
TEST(FaultPoints, WritePages) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-pages.db"});
  const char *const path = "io-dispatch-fault-pages.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);
  const uint64_t head_before = head_recent_txnid(env);

  {
    mdbx_tst::faults_guard guard_faults({fault_write_pages});
    mdbx_tst::arm_fault(fault_write_pages, MDBX_EIO);
    put_and_fail(env);
    /* the write failure is not fatal: the next write transaction begins */
    MDBX_txn *txn = start_write(env);
    ASSERT_NE(nullptr, txn);
    mdbx_txn_abort(txn);
  }
  /* nothing of the faulted transaction is on the disk */
  env.close(true);
  reopen_witness(path, head_before, 1);
}

/* The fault at the mapped transport's point (msync_range) of a WRITEMAP
 * durable commit: the meta is not signed steady over the unsynced
 * mapping. */
TEST(FaultPoints, MsyncRange) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-msync.db"});
  const char *const path = "io-dispatch-fault-msync.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_mapped_io, mdbx::env::durability::robust_synchronous), false);
  commit_small(env, 0);
  const uint64_t head_before = head_recent_txnid(env);

  {
    mdbx_tst::faults_guard guard_faults({fault_msync_range});
    mdbx_tst::arm_fault(fault_msync_range, MDBX_EIO);
    put_and_fail(env);
    MDBX_txn *refused = nullptr;
    EXPECT_EQ(MDBX_PANIC, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &refused));
  }
  env.close(true);
  reopen_witness(path, head_before, 1);
}

/* The fault at the presync's order point (the fd-leg presync rides
 * flush_after_data; the WRITEMAP one rides msync_range; the kick serves
 * the spill's and the resize's writeback begins) of a SAFE_NOSYNC
 * environment (the mode whose commits accumulate the unsynced pages): the
 * sync call reports the injected error and the environment goes fatal - the
 * same failure-is-fatal contract as the commit's own flushes. */
TEST(FaultPoints, PresyncFlushData) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-kick.db"});
  /* the SAFE_NOSYNC shape (which includes the NOMETASYNC bit): its commits
   * accumulate the unsynced pages without resetting the counter, what the
   * presync's threshold needs */
  mdbx::env_managed env("io-dispatch-fault-kick.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::lazy_weak_tail), false);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_presync_threshold, 1));
  /* three commits: the unsynced pages above the one-page presync threshold */
  commit_small(env, 0);
  commit_small(env, 1);
  commit_small(env, 2);

  mdbx_tst::faults_guard guard_faults({fault_flush_data});
  mdbx_tst::arm_fault(fault_flush_data, MDBX_EIO);
  EXPECT_NE(MDBX_SUCCESS, mdbx_env_sync_ex(env, false, false));
  MDBX_txn *refused = nullptr;
  EXPECT_EQ(MDBX_PANIC, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &refused));
}

/* The copy's whole-file flush point failed: the copy reports the error and
 * the environment itself stays healthy - a copy's failure is not the
 * environment's. */
TEST(FaultPoints, CopyFlushWhole) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-copy-src.db", "io-dispatch-fault-copy-dst.db"});
  mdbx::env_managed env("io-dispatch-fault-copy-src.db",
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  commit_small(env, 0);

  mdbx_tst::faults_guard guard_faults({"osal_copy_sync_data_err"});
  mdbx_tst::arm_fault("osal_copy_sync_data_err", MDBX_EIO);
  EXPECT_NE(MDBX_SUCCESS, mdbx_env_copy(env, "io-dispatch-fault-copy-dst.db", MDBX_CP_DEFAULTS));
  /* the environment itself is healthy */
  commit_small(env, 1);
}

/* The copy's size-change point failed: the copy reports the error, the
 * environment stays healthy. The source's geometry carries slack above the
 * used space, so the copy's whole size exceeds the used one and the
 * size-change point fires. */
TEST(FaultPoints, CopySetSize) {
  require_probes();
  const env_files_guard guard({"io-dispatch-fault-size-src.db", "io-dispatch-fault-size-dst.db"});
  mdbx::env_managed env("io-dispatch-fault-size-src.db",
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  commit_small(env, 0);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, 1 << 20, 2 << 20, -1, -1, -1));

  mdbx_tst::faults_guard guard_faults({"osal_copy_set_size_err"});
  mdbx_tst::arm_fault("osal_copy_set_size_err", MDBX_EIO);
  EXPECT_NE(MDBX_SUCCESS, mdbx_env_copy(env, "io-dispatch-fault-size-dst.db", MDBX_CP_DEFAULTS));
  commit_small(env, 1);
}

/* The flush-policy option's change re-selects the implementations
 * synchronously: `definitely-no` elides the flush requests of the
 * following commits, `auto` restores them. Skips on a tmpfs build tree,
 * where the auto policy resolves to the flush-less outcome by itself. */
TEST(PolicyOption, ReSelection) {
  require_probes();
  if (tree_is_tmpfs())
    GTEST_SKIP() << "the build tree is a tmpfs: the auto policy itself resolves to the flush-less outcome";
  const env_files_guard guard({"io-dispatch-policy.db"});
  mdbx::env_managed env("io-dispatch-policy.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);

  /* the elision is asserted at the primitive level: the dispatch point's
     hit counts the request itself (a request served as a no-op still
     fires it), the primitive's own site counts the syscall */
  const char *const sites[] = {"osal_fsync_fdatasync", nullptr};
  use_sites(sites);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 0 /* definitely-no */));
  const stream_t silenced = run_commit(env, 1);
  EXPECT_EQ(0u, silenced.hits[site_index("osal_fsync_fdatasync")]);

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 2 /* auto */));
  const stream_t restored = run_commit(env, 2);
  EXPECT_EQ(1u, restored.hits[site_index("osal_fsync_fdatasync")]);
}

/* The steady-sign rule (the owner's concept of 22.12): the sign follows the
 * order guarantee - with the write order preserved the reader either does
 * not see the new meta, or sees it with its data intact; without the
 * guarantee the meta signs weak, never steady. The legs:
 * - DefinitelyNoDurableFd: the user's explicitly-verdict position takes the
 *   commit's order step away (the flush request is skipped verbatim), the
 *   commit's buffered data stays unordered - the meta signs WEAK, the
 *   unsynced accounting keeps the pages, and the reopen reads the weak
 *   head back (a weak commit is a valid, non-checkpoint head). Red on the
 *   tree without the rule: the sign site reads steady there.
 * - DefinitelyNoRestores: `auto` restores the order step - the sign is
 *   steady again and the accounting resets.
 * - DefinitelyNoNometasyncFd: the NOMETASYNC commit's one op is the
 *   writeback push, not a flush request - the temporal separation keeps
 *   the order guarantee, the sign stays STEADY.
 * - RamBackedStaysSteady (tmpfs trees only): the survey proved persistence
 *   impossible - the order question is vacuous there and the steady sign
 *   stays (the crash-unroll and the bootid recovery cover it). */
TEST(SteadySign, DefinitelyNoDurableFd) {
  require_probes();
  if (tree_is_tmpfs())
    GTEST_SKIP() << "the build tree is a tmpfs: the RAM-backed proof keeps "
                    "the steady sign there (see RamBackedStaysSteady)";
  const env_files_guard guard({"io-dispatch-sign-downgrade.db"});
  const char *const path = "io-dispatch-sign-downgrade.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 0 /* definitely-no */));
  const char *const sites[] = {site_commit_sign, site_flush_data, "osal_fsync_fdatasync", nullptr};
  use_sites(sites);
  reset_site_counters();
  MDBX_envinfo info;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  const uint64_t head_before = info.mi_recent_txnid;
  (void)run_commit(env, 1);
  /* the order step is taken away, the meta signs weak, no flush request */
  EXPECT_EQ(sign_weak, value_of(site_commit_sign)) << "without the order guarantee the meta signs weak, never steady";
  EXPECT_EQ(0u, hits_of(site_flush_data));
  EXPECT_EQ(0u, hits_of("osal_fsync_fdatasync")) << "the position is honoured verbatim: no flush request";
  /* the unsynced accounting keeps the pages (a weak sign resets nothing) */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  EXPECT_GT(info.mi_unsync_volume, 0u) << "the weak commit's pages stay in the unsynced accounting";

  /* the weak commit is a valid head: the reopen reads it and the data. The
   * reopen is read-write on purpose: a weak head leaves the environment in
   * the steady-sync-needed state, a read-only open answers
   * MDBX_WANNA_RECOVERY (it cannot perform the recovery), the read-write
   * one performs the open-path steady sync - which is exactly the weak
   * semantics, the reader either does not see the meta as steady or sees
   * it with the data intact. */
  env.close();
  {
    mdbx::env_managed reader(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                             mdbx::operate_parameters().write_file_io(), false);
    MDBX_envinfo rinfo;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(reader, nullptr, &rinfo, sizeof(rinfo)));
    EXPECT_LT(head_before, rinfo.mi_recent_txnid) << "the weak commit moved the head";
    mdbx::txn_managed txn = reader.start_read();
    MDBX_dbi dbi = 0;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
    char keybuf[32];
    MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", 1u))};
    MDBX_val data = {nullptr, 0};
    EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &key, &data));
  }
}

/* The restoration leg, in one piece: the same environment, the position
 * changed back to auto - the order step returns, the sign is steady and
 * the unsynced accounting resets. (A separate TEST to keep the reopen
 * above self-contained.) */
TEST(SteadySign, DefinitelyNoRestores) {
  require_probes();
  if (tree_is_tmpfs())
    GTEST_SKIP() << "the build tree is a tmpfs: the RAM-backed proof keeps "
                    "the steady sign there (see RamBackedStaysSteady)";
  const env_files_guard guard({"io-dispatch-sign-restore.db"});
  mdbx::env_managed env("io-dispatch-sign-restore.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 0 /* definitely-no */));
  const char *const sites[] = {site_commit_sign, "osal_fsync_fdatasync", nullptr};
  use_sites(sites);
  reset_site_counters();
  (void)run_commit(env, 1);
  EXPECT_EQ(sign_weak, value_of(site_commit_sign));

  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 2 /* auto */));
  (void)run_commit(env, 2);
  EXPECT_EQ(sign_steady, value_of(site_commit_sign)) << "the restored order step signs steady again";
  EXPECT_EQ(1u, hits_of("osal_fsync_fdatasync")) << "the order step's flush request is back";
}

/* The NOMETASYNC one op under the user's verdict: the writeback push is
 * not a flush request, so the temporal separation keeps the order
 * guarantee and the sign stays steady - the mode's minimum does not grow
 * back into flushes. */
TEST(SteadySign, DefinitelyNoNometasyncFd) {
  require_probes();
  if (tree_is_tmpfs())
    GTEST_SKIP() << "the build tree is a tmpfs: the RAM-backed proof keeps "
                    "the steady sign there (see RamBackedStaysSteady)";
  const env_files_guard guard({"io-dispatch-sign-nometasync.db"});
  mdbx::env_managed env("io-dispatch-sign-nometasync.db",
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::half_synchronous_weak_last), false);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_flush_policy, 0 /* definitely-no */));
  const char *const sites[] = {site_commit_sign, site_push_sfr, "osal_fsync_fdatasync", nullptr};
  use_sites(sites);
  commit_small(env, 0);
  reset_site_counters();
  (void)run_commit(env, 1);
  EXPECT_EQ(1u, hits_of(site_push_sfr)) << "the push is not a flush request: the mode's one op stays";
  EXPECT_EQ(0u, hits_of("osal_fsync_fdatasync")) << "no blocking flush request is issued";
  EXPECT_EQ(sign_steady, value_of(site_commit_sign))
      << "the temporal separation keeps the order guarantee behind the steady sign";
}

/* The RAM-backed tree keeps the steady sign: the survey proved persistence
 * impossible, the order question is vacuous there - the flush is pure
 * waste and the state stays consistent (the crash-unroll and the bootid
 * recovery cover it). Runs on tmpfs build trees only; the disk cells skip
 * with the reason. */
TEST(SteadySign, RamBackedStaysSteady) {
  require_probes();
  if (!tree_is_tmpfs())
    GTEST_SKIP() << "the build tree is disk-backed: the RAM-backed proof needs a tmpfs tree";
  const env_files_guard guard({"io-dispatch-sign-ram.db"});
  mdbx::env_managed env("io-dispatch-sign-ram.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  set_writethrough_zero(env);
  commit_small(env, 0);
  const char *const sites[] = {site_commit_sign, nullptr};
  use_sites(sites);
  (void)run_commit(env, 1);
  EXPECT_EQ(sign_steady, value_of(site_commit_sign))
      << "the RAM-backed answer keeps the steady sign - the order question is vacuous there";
}
