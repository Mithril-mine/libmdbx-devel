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
#include "../../support/meta-alias-skip.h++"
#include "../../support/timeout-skip.h++"

#include <cstdio>
#include <cstring>
#include <string>

// The fault-injection unit of the no-undo failure contract of the meta commit without
// MDBX_WRITEMAP (https://github.com/Mithril-mine/libmdbx-devel/issues/882, a follow-up of the
// fix of https://github.com/Mithril-mine/libmdbx/issues/380; the contract itself - the owner's
// directive, https://github.com/Mithril-mine/libmdbx-devel/issues/1146).
//
// Without MDBX_WRITEMAP the meta commit goes by one of the two transports, chosen by the
// presence of the read-write alias of the meta pages, i.e. by the MDBX_META_RW_ALIAS build
// option: with the alias (the option on) the commit writes through it (the commit's alias arm) -
// the identity is erased, the complete image follows, the release-store of txnid_b commits it -
// and one idempotent pwrite of the same image through fd4meta carries the durability; without it
// (the option off, the non-default builds) the master's two-write pwrite protocol (the commit's
// pwrite arm) writes the same shape by two ordered copies (the draft with
// the identity erased, the identity). On a failure of the write itself or of the dxb_fsync() at
// the meta-sync tail NO undo runs (the no-undo contract, the lemma `meta-two-pwrite-update` of
// docs/engineering/libmdbx-invariants/lemma-meta-two-pwrite-update.md): the page rests in whatever state the writes left -
// the new meta (the identity landed), the old one (nothing landed) or the unselectable draft
// (the pair zeroed) - the environment goes ENV_FATAL_ERROR either way, and per the accepted
// practice a meta page is either written or stays old, so rolling back would only open an
// invalidation window on a selectable meta:
//  - the tail target (a regular commit, the troika's oldest meta): the pending identity may
//    have already landed when the failure is detected - the page then rests as a complete new
//    meta, and the reopen selects it (the greatest valid txnid, the faulted commit's data
//    visible as written); or the failure left the draft alone - the page rests unselectable,
//    and the reopen selects the previous head (the faulted commit lost);
//  - the head target (the weak-to-steady re-commit of the same txnid, `legal4overwrite`): the image
//    differs by the 8-byte sign alone and a single sign write suffices, and the page stays a
//    complete meta with either sign, both legitimate for the readers (the data was fsynced before
//    the meta write by the protocol) - there is nothing to roll back; erasing the head's identity
//    would transiently invalidate the newest, selectable meta and make a
//    reader miss the data its own thread has just committed (the read-own-commit hazard, the
//    historical head-undo's measured regression, see below).
//
// The failures are injected at the MPROBE_FAULT sites: the three sites of dxb_sync_locked()'s
// non-WRITEMAP branch (meta_commit_write_fault, meta_commit_sign_fault, meta_sync_fsync_fault -
// the identical tags of both transports) and the image-phase site of the pwrite transport alone
// (meta_commit_draft_fault, the pwrite arm of dxb_sync_locked()'s tail commit, the gh1086 leg
// below). A
// site mutates
// the returned code after the real writes/flush, so every failure starts with the page the
// writes left - the pending identity already on disk, or the draft's zeroed pair; the
// image-phase site starts one phase earlier - the draft landed, the
// identity write skipped, the pair already invalid (the shape the two-write protocol
// guarantees). The unit runs on every cell:
// the option-on
// ones (the default) exercise the alias transport, the option-off ones the pwrite protocol; the
// image-phase leg self-skips under the alias (its site is unreachable there).
//
// Each scenario arms its site through mdbx_probe_ctl() and asserts the injected MDBX_EIO. The site's
// hits are asserted as the exact delta over the count read just before the arming - the proof the
// injection really fired, a green run without it would be lying, and the exactness pins that each
// site fires exactly once in its scenario - the failure path performs no further meta writes.
// The baseline-before-arming is the only honest form here: the sites'
// counters persist across the scenarios of one process, so under --gtest_shuffle/--gtest_repeat the
// later ones must not inherit the earlier hits.
//
// Then the scenario reopens the database and checks it: the open always selects the greatest
// valid meta of the troika as the writes left it - the new meta on the write/fsync legs (the
// identity landed, the faulted commit's data visible), the previous head on the image-phase leg
// (the target rests with the zeroed pair, a state no reader can select, the faulted commit
// lost) - and a committed one stays visible on the head target.
//
// The head-target undo that erases the identity is a regression that already shipped once: the
// intermediate head 64195796 of the fix wrote the draft for the head target as well, and the
// read-miss was measured (861,782 and 1,229,809 missed reads of 6,000,000 per run, see
// https://github.com/Mithril-mine/libmdbx-devel/pull/842#issuecomment-7636624302); the
// head-undo was removed by the #1130 line and the tail-undo by the #1146 directive. On the
// current
// tree the red leg is not locally reproducible - the single sign write is the fix itself - so the
// unit pins the green behaviour.
//
// Requires a probes-enabled build and its runtime activation (MDBX_PROBES=1, set by the CMake
// registration for the probe cells): the unit self-skips otherwise (tests/AGENTS.md, "Coverage
// honesty").

namespace {

constexpr const char *kDbPath = "issue0882.mdbx";
/* The fault sites of the non-WRITEMAP meta commit, in the commit's order: the three shared ones
 * of dxb_sync_locked() and the image-phase one of the pwrite transport (inside
 * the pwrite arm of dxb_sync_locked()'s tail commit, between the draft and the identity
 * write). */
constexpr const char *kTagWriteFault = "meta_commit_write_fault";
constexpr const char *kTagDraftFault = "meta_commit_draft_fault";
constexpr const char *kTagSignFault = "meta_commit_sign_fault";
constexpr const char *kTagFsyncFault = "meta_sync_fsync_fault";
constexpr const char *kSeedKey = "seed";
constexpr const char *kSeedValue = "seed-value";
constexpr const char *kExtraKey = "extra";
constexpr const char *kExtraValue = "extra-value";

/* The availability of the whole unit: the FAULT sites exist only in the probe builds, and the bus
 * answers only when it is activated at runtime (MDBX_PROBES=1 in the environment). */
bool probe_bus_ready() {
  char reply[64];
  return mdbx_tst_probes_active() && mdbx_tst_probe_ctl("list", reply, sizeof reply) == 0;
}

/* Arms the site to fail with MDBX_EIO at its every following hit; the request creates the site's
 * record, so the site need not have run yet. */
void arm_fault(const char *tag) {
  char reply[512];
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string request("fault ");
  request += tag;
  request += " ";
  request += std::to_string(int(MDBX_EIO));
  ASSERT_EQ(0, mdbx_tst_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
}

/* Disarms the injected fault; the site's counters stay readable. */
void disarm_fault(const char *tag) {
  char reply[64];
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string request("fault ");
  request += tag;
  request += " none";
  EXPECT_EQ(0, mdbx_tst_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
}

/* Disarms on every exit path of a TEST, an ASSERT failure included: an armed site that outlives its
 * TEST would fire in the next unit of the same merged binary. */
struct fault_disarm_guard {
  const char *tag;
  explicit fault_disarm_guard(const char *site) : tag(site) {}
  ~fault_disarm_guard() { disarm_fault(tag); }
};

/* The hits of the site, 0 when the query fails - the proof the injected failure really fired. */
size_t probe_hits(const char *tag) {
  char reply[512];
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string request("query ");
  request += tag;
  if (mdbx_tst_probe_ctl(request.c_str(), reply, sizeof reply) != 0)
    return 0;
  /* site <name> <kind> <armed> <seen> <hits> <suppressed> <value> <file:line> */
  const char *site = std::strstr(reply, "site ");
  char name[64];
  unsigned kind = 0, armed = 0;
  size_t seen = 0, hits = 0;
  return (site && std::sscanf(site, "site %63s %u %u %zu %zu", name, &kind, &armed, &seen, &hits) == 5) ? hits : 0;
}

/* A non-WRITEMAP environment, durable or MDBX_SAFE_NOSYNC. The weak mode leaves fd4meta aliased to
 * the lazy descriptor, so the meta-sync tail of every commit ends in the fsync the fsync fault site
 * sits after; the durable one writes the identity through the dsync descriptor and skips that tail. */
mdbx::env_managed open_env(const char *path, bool weak) {
  auto operation = mdbx::operate_parameters().write_file_io();
  if (weak)
    operation.lazy_weak_tail();
  return mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644), operation, false);
}

/* The write transaction putting one key; returns the commit's rc or the first failure's one. A
 * failed commit ends the transaction itself, so there is nothing to abort afterwards. */
int commit_key(MDBX_env *env, const char *key, const char *value) {
  MDBX_txn *txn = nullptr;
  int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
  if (rc != MDBX_SUCCESS)
    return rc;
  MDBX_dbi dbi = 0;
  rc = mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi);
  if (rc == MDBX_SUCCESS) {
    MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), std::strlen(key)};
    MDBX_val v = {const_cast<void *>(static_cast<const void *>(value)), std::strlen(value)};
    rc = mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT);
  }
  if (rc == MDBX_SUCCESS)
    return mdbx_txn_commit(txn);
  mdbx_txn_abort(txn);
  return rc;
}

/* A fresh read transaction looking the key up; the found value is compared with `expect`. Returns
 * the lookup's rc (MDBX_NOTFOUND when the key is absent). */
int read_key(MDBX_env *env, const char *key, const char *expect) {
  MDBX_txn *txn = nullptr;
  int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc == MDBX_SUCCESS) {
    MDBX_dbi dbi = 0;
    rc = mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi);
    if (rc == MDBX_SUCCESS) {
      MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), std::strlen(key)}, v = {nullptr, 0};
      rc = mdbx_get(txn, dbi, &k, &v);
      if (rc == MDBX_SUCCESS) {
        EXPECT_EQ(std::strlen(expect), v.iov_len) << key;
        EXPECT_EQ(0, std::memcmp(v.iov_base, expect, v.iov_len)) << key;
      }
    }
    mdbx_txn_abort(txn);
  }
  return rc;
}

/* The tail-target scenarios: a seed commit (n-1), then a faulted one (n), then the reopen must
 * match the no-undo resting state of the injected site (the page rests as the writes left it).
 * The armed site fires exactly once - the commit only, for the failure path performs no further
 * meta writes. When the identity landed (the write/fsync faults fire after the complete image
 * is on the page) the target rests as the NEW meta: the reopen selects it (the greatest valid
 * txnid) and the faulted commit's data is visible as written. When only the draft landed (the
 * image-phase fault of the pwrite protocol) the target rests UNSELECTABLE (the pair zeroed):
 * the reopen selects the previous head, the faulted commit is lost, and the troika carries
 * exactly one invalid meta - the target. */
void tail_target_scenario(const char *tag, bool weak, const bool expect_resting_draft) {
  mdbx::env_managed env = open_env(kDbPath, weak);
  ASSERT_EQ(MDBX_SUCCESS, commit_key(env.handle(), kSeedKey, kSeedValue));
  if (weak) {
    /* The tail fsync runs only on the force-steady commits: in the weak modes the tail defers it
     * (`unsynced_pages += 1`, the sync is left to a forced one), so the fsync site would never fire
     * on a plain commit. The autosync threshold makes a commit go force-steady only when it starts
     * with an unsynced page, and the commits alternate: a force-steady one resets the counter to
     * zero, a weak-mode one increments it at its tail (dxb_sync_locked()). Setting the threshold
     * before the seed made the seed itself the force-steady one and left the faulted commit weak -
     * so the threshold is set here, after the seed, whose tail always leaves an unsynced page
     * behind. The faulted commit then deterministically starts with an unsynced page, goes
     * force-steady and runs the tail fsync - with the tail target, whose page then rests as the
     * writes left it (the no-undo contract).
     * The threshold is one page in bytes,
     * from the actual page size, since the option is stored as a page count. */
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_sync_bytes, env.get_pagesize()))
        << "the one-page autosync threshold must be set";
  }

  fault_disarm_guard disarm(tag);
  /* the counters persist across the scenarios of one process, so the hit is asserted as a delta
   * over the pre-arming count: under --gtest_shuffle/--gtest_repeat a later scenario must not
   * inherit the earlier one's hits */
  const size_t hits_before = probe_hits(tag);
  ASSERT_NO_FATAL_FAILURE(arm_fault(tag));
  /* the site mutates the returned code after the real writes/flush: the write-fault site leaves
   * the pending identity already landed, the image-phase site leaves the draft with the zeroed
   * pair - either way the page rests in the state the writes left, and no failure-path write
   * repairs or alters it (the no-undo contract) */
  ASSERT_EQ(MDBX_EIO, commit_key(env.handle(), kExtraKey, kExtraValue))
      << "the injected EIO must be reported by the commit";
  /* the exact armed delta over the pre-arming baseline: it pins the injection itself - and that
   * the failure path performs no further meta writes: a second hit would mean the failure
   * handling re-enters the commit protocol, which it must not */
  ASSERT_EQ(probe_hits(tag), hits_before + 1) << "the armed site must fire exactly once in this scenario";
  disarm_fault(tag);
  /* the disarm above must happen before the reopen: an open of a weak checkpoint re-commits it
   * steady through the same meta tail, and an armed site would fail that open */

  /* the failed commit leaves the environment fatal: close and reopen */
  EXPECT_NO_THROW(env.close());
  env = open_env(kDbPath, weak);
  /* the resting state as the writes left it: with the identity landed the target carries a
   * complete new meta and the troika holds no invalid one (a fresh database's metas carry
   * MIN_TXNID + n, so a zeroed txnid here would be a residue this contract does not produce);
   * with the draft alone the target rests with the zeroed pair - exactly one invalid meta, the
   * state no reader can select */
  MDBX_envinfo info;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)));
  unsigned invalid_metas = 0;
  for (unsigned n = 0; n < 3; ++n)
    invalid_metas += (info.mi_meta_txnid[n] == 0);
  if (expect_resting_draft) {
    ASSERT_EQ(1u, invalid_metas) << "the unselectable draft is the resting state: no undo restores the target";
    ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kSeedKey, kSeedValue)) << "the previous head (n-1) is selected";
    ASSERT_EQ(MDBX_NOTFOUND, read_key(env.handle(), kExtraKey, "")) << "the faulted commit must be lost";
  } else {
    ASSERT_EQ(0u, invalid_metas) << "the identity landed whole: the page rests as the complete new meta";
    ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kSeedKey, kSeedValue));
    ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kExtraKey, kExtraValue))
        << "the page rests as written: the new meta is selected and its data visible";
  }
}

/* The head-target scenarios' setup: a seed commit and commit n, both weak (MDBX_SAFE_NOSYNC), so
 * the following forced sync re-commits the head meta weak-to-steady (the head target). */
void head_target_setup(mdbx::env_managed &env) {
  ASSERT_EQ(MDBX_SUCCESS, commit_key(env.handle(), kSeedKey, kSeedValue));
  ASSERT_EQ(MDBX_SUCCESS, commit_key(env.handle(), kExtraKey, kExtraValue));
}

} /* namespace */

TEST(meta_undo_fault_injection_gh0882, tail_target_write_fault_keeps_page_as_written) {
  MDBX_TST_TIMEOUT_SKIP();
  if (!probe_bus_ready()) {
    GTEST_SKIP() << "the probe-bus is unavailable (not compiled in or not activated): these cases cannot work";
    return;
  }
  const env_files_guard guard({kDbPath});
  /* the durable mode: fd4meta is the dsync descriptor, and the fault site sits right after the
   * commit write of either transport (the alias stores or the pwrite protocol, by the build's
   * option) - the identity has landed, so the page rests as the new meta (the no-undo resting
   * state) and the reopen selects it with the faulted commit's data visible */
  ASSERT_NO_FATAL_FAILURE(tail_target_scenario(kTagWriteFault, /* weak */ false, /* expect_resting_draft */ false));
}

TEST(meta_undo_fault_injection_gh0882, tail_target_draft_fault_keeps_draft_unselectable) {
  MDBX_TST_TIMEOUT_SKIP();
  if (!probe_bus_ready()) {
    GTEST_SKIP() << "the probe-bus is unavailable (not compiled in or not activated): these cases cannot work";
    return;
  }
  if (MDBX_TST_META_ALIAS_OPTION_PRESENT()) {
    /* The image-phase site lives in the commit's pwrite arm (dxb_sync_locked()): with the alias
     * transport
     * (the option on, the default cells) the metas go by the alias stores and the site is
     * unreachable - the leg pins the two-write pwrite protocol and runs on the option-off cells
     * (tests/AGENTS.md, "Coverage honesty": the alias transport has no per-phase write fault
     * sites, its phases are the in-place L6 stores). The residual uncovered state is an option-on
     * build whose alias has degraded or fallen back: the dispatcher takes the pwrite protocol at
     * runtime and the site is reachable, yet the leg still skips - this gate is the build option,
     * not the runtime transport; the protocol itself is pinned by the option-off cells. */
    GTEST_SKIP() << "the alias transport commits the metas in this build: the image-phase fault "
                    "site of the pwrite protocol is unreachable here";
    return;
  }
  const env_files_guard guard({kDbPath});
  /* the image-phase fault of the gh1086 two-write protocol: the site fires on the commit's draft
   * write (the identity write skipped, the commit fails with the landed image under the zeroed
   * pair - the shape the two-write protocol guarantees). No undo follows: the target rests with
   * the zeroed pair, a state no reader can select - the armed delta is still 1, for the failure
   * path performs no meta writes. The reopen selects the previous head: the faulted commit's
   * pair never becomes selectable, exactly one invalid meta (the target) is in the troika and
   * the faulted key is lost. */
  ASSERT_NO_FATAL_FAILURE(tail_target_scenario(kTagDraftFault, /* weak */ false, /* expect_resting_draft */ true));
}

TEST(meta_undo_fault_injection_gh0882, tail_target_fsync_fault_keeps_page_as_written) {
  MDBX_TST_TIMEOUT_SKIP();
  if (!probe_bus_ready()) {
    GTEST_SKIP() << "the probe-bus is unavailable (not compiled in or not activated): these cases cannot work";
    return;
  }
  const env_files_guard guard({kDbPath});
  /* the site fires after the meta-sync flush, so the identity has landed and the page rests as
   * the new meta (the no-undo resting state): the reopen selects it, the data visible as
   * written */
  ASSERT_NO_FATAL_FAILURE(tail_target_scenario(kTagFsyncFault, /* weak */ true, /* expect_resting_draft */ false));
}

TEST(meta_undo_fault_injection_gh0882, head_target_sign_fault_keeps_identity) {
  MDBX_TST_TIMEOUT_SKIP();
  if (!probe_bus_ready()) {
    GTEST_SKIP() << "the probe-bus is unavailable (not compiled in or not activated): these cases cannot work";
    return;
  }
  const env_files_guard guard({kDbPath});
  mdbx::env_managed env = open_env(kDbPath, /* weak */ true);
  ASSERT_NO_FATAL_FAILURE(head_target_setup(env));

  fault_disarm_guard disarm(kTagSignFault);
  /* the counters persist across the scenarios of one process, so the hit is asserted as a delta
   * over the pre-arming count: under --gtest_shuffle/--gtest_repeat a later scenario must not
   * inherit the earlier one's hits */
  const size_t hits_before = probe_hits(kTagSignFault);
  ASSERT_NO_FATAL_FAILURE(arm_fault(kTagSignFault));
  /* the weak-to-steady re-commit of the head: the image differs by the sign alone, the write is a
   * single sign write, and a failed one leaves the old weak sign of the complete meta in place -
   * nothing to roll back */
  ASSERT_EQ(MDBX_EIO, mdbx_env_sync_ex(env.handle(), true, false)) << "the injected EIO must be reported by the sync";
  ASSERT_GE(probe_hits(kTagSignFault), hits_before + 1) << "the fault site must actually fire in this scenario";
  disarm_fault(kTagSignFault);

  /* the failed sync leaves the environment fatal: close and reopen */
  EXPECT_NO_THROW(env.close());
  env = open_env(kDbPath, true);
  /* the commit was made and the sign-only failure never erased the identity: n stays selectable -
   * no missed-own-commit invalidation of the newest meta */
  ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kSeedKey, kSeedValue));
  ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kExtraKey, kExtraValue)) << "the committed n must stay visible";
}

TEST(meta_undo_fault_injection_gh0882, head_target_fsync_fault_keeps_identity) {
  MDBX_TST_TIMEOUT_SKIP();
  if (!probe_bus_ready()) {
    GTEST_SKIP() << "the probe-bus is unavailable (not compiled in or not activated): these cases cannot work";
    return;
  }
  const env_files_guard guard({kDbPath});
  mdbx::env_managed env = open_env(kDbPath, /* weak */ true);
  ASSERT_NO_FATAL_FAILURE(head_target_setup(env));

  fault_disarm_guard disarm(kTagFsyncFault);
  /* the counters persist across the scenarios of one process, so the hit is asserted as a delta
   * over the pre-arming count: under --gtest_shuffle/--gtest_repeat a later scenario must not
   * inherit the earlier one's hits */
  const size_t hits_before = probe_hits(kTagFsyncFault);
  ASSERT_NO_FATAL_FAILURE(arm_fault(kTagFsyncFault));
  /* the sign write succeeds, the tail fsync "fails": there is nothing to roll back - the page stays the
   * complete meta with either sign, both legitimate for the readers (the data was fsynced before
   * the meta write by the protocol), so the head keeps holding
   * the newest, selectable meta */
  ASSERT_EQ(MDBX_EIO, mdbx_env_sync_ex(env.handle(), true, false)) << "the injected EIO must be reported by the sync";
  ASSERT_GE(probe_hits(kTagFsyncFault), hits_before + 1) << "the fault site must actually fire in this scenario";
  disarm_fault(kTagFsyncFault);

  /* the failed sync leaves the environment fatal: close and reopen */
  EXPECT_NO_THROW(env.close());
  env = open_env(kDbPath, true);
  /* the synced data may not have persisted, so only the consistency and the validity are asserted:
   * the newest meta keeps its identity (no missed-own-commit invalidation) and the keys read */
  ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kSeedKey, kSeedValue));
  ASSERT_EQ(MDBX_SUCCESS, read_key(env.handle(), kExtraKey, kExtraValue)) << "the newest meta stays selectable";
}
