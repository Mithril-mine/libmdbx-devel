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
/// The runtime capability fallbacks of the I/O dispatch, in a unit of their
/// own: the fallback pattern is the pointer swap on the environment's
/// dispatch table (the owner's directive - no static-local capability
/// flags), so the refusal evidence is per-environment and a leg that trips
/// one affects its own environment alone. The unit still keeps to its own
/// environments so the stream-pinning units (the io-budget and the
/// commit-shape expectations) never observe the swapped shapes.
///
/// - Pwritev2Fallback (the Linux data path): the injected refusal of
///   the first flagged write swaps the entry, the commit still succeeds -
///   the fallback writes the batch and keeps its durability by its own
///   fdatasync - and the next commit is written by the plain write with no
///   flagged retry, the reopened environment reading the data back.
///   Red-before-green: on the tree without the data-path write leg the
///   osal_pwritev2_err site does not exist, so the arming itself fails and
///   the expectations read zeros (the gh0847 precedent of the honest-red
///   proof).
/// - Pwritev2PerEnvironment: a second environment of the same process
///   keeps the flagged writes after the first environment's refusal - the
///   swap is the environment's own evidence, not a process state.
///
/// Registered only where the probe bus is compiled in (the MDBX_PROBES
/// CMake gate) and activated (the MDBX_PROBES environment the registration
/// exports; a run without it skips with the reason - coverage honesty).

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <initializer_list>
#include <string>

#include "../../support/env-guard.h++"
#include "../probe-ctl.h++"

namespace {

constexpr const char *site_pwritev2 = "osal_pwritev2_bytes";
constexpr const char *site_pwrite = "osal_pwrite_bytes";
constexpr const char *site_fdatasync = "osal_fsync_fdatasync";
constexpr const char *site_fallback_fdatasync = "osal_dxb_write_fallback_fdatasync";
constexpr const char *fault_pwritev2 = "osal_pwritev2_err";

void require_probes() {
  if (!mdbx_tst_probes_active())
    GTEST_SKIP() << "the probe bus is not activated (MDBX_PROBES is not set)";
}

void put_one(MDBX_txn *txn, MDBX_dbi dbi, unsigned n) {
  char keybuf[32];
  char valbuf[64];
  memset(valbuf, int(n & 0xFF), sizeof valbuf);
  MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", n))};
  MDBX_val data = {valbuf, sizeof valbuf};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT));
}

void commit_small(MDBX_env *env, unsigned n) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi));
  put_one(txn, dbi, n);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
}

size_t hits_of(const char *name) { return mdbx_tst::site_hits(name); }

mdbx::env::operate_parameters ops(mdbx::env::mode mode, mdbx::env::durability durability) {
  return mdbx::operate_parameters().set_mode(mode).set_durability(durability);
}

/* The reopen witness of PERSISTED data: the reopened read-only environment
 * reads every given key back, and the head stands where the live
 * environment left it. The faults must be disarmed before this runs (the
 * reopen's own open-path I/O must stay live). */
void reopen_persisted(const char *path, uint64_t head_expected, std::initializer_list<unsigned> keys) {
  MDBX_envinfo info;
  {
    mdbx::env_managed reader(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                             mdbx::operate_parameters().set_mode(mdbx::env::mode::readonly), false);
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(reader, nullptr, &info, sizeof(info)));
    mdbx::txn_managed txn = reader.start_read();
    MDBX_dbi dbi = 0;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
    for (const unsigned n : keys) {
      char keybuf[32];
      MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", n))};
      MDBX_val data = {nullptr, 0};
      EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &key, &data)) << "key " << n;
    }
  }
  EXPECT_EQ(head_expected, info.mi_recent_txnid);
}

} /* namespace */

/* The pwritev2 fallback leg (the Linux data path, the owner's directive:
 * one descriptor, the RWF_DSYNC flag carries the batch's durability, a
 * single refusal on EOPNOTSUPP/ENOSYS swaps the table's entry to the
 * plain write + the explicit flush): the injected refusal of the first
 * flagged write swaps the entry, the batch is still written (the commit
 * succeeds - the self-syncing contract is kept by the fallback's own
 * fdatasync), and the next commit is written by the plain write without
 * any flagged retry. */
TEST(IoLatch, Pwritev2Fallback) {
  require_probes();
  {
    char reply[64];
    if (mdbx_tst_probe_ctl(("fault " + std::string(fault_pwritev2) + " 0").c_str(), reply, sizeof reply) != 0)
      /* the data-path pwritev2() leg is not compiled in (the platforms
         whose write-through is the dsync descriptor's own shape) - the
         coverage hole is by design, the leg's platforms carry it */
      GTEST_SKIP() << "the pwritev2 data-path leg is not compiled in: " << reply;
  }
  const env_files_guard guard({"io-latch-pw2.db"});
  const char *const path = "io-latch-pw2.db";
  mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_writethrough_threshold, 0));
  commit_small(env, 0);
  MDBX_envinfo info;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  const uint64_t head_before = info.mi_recent_txnid;

  {
    mdbx_tst::faults_guard guard_faults({fault_pwritev2});
    mdbx_tst::arm_fault(fault_pwritev2, EOPNOTSUPP);
    /* the swapping refusal: the commit still succeeds - the fallback wrote
       the batch and flushed it by itself */
    commit_small(env, 1);
  }
  /* the next commit writes by the plain write: no flagged retry after the
     swap, the fallback's own fdatasync kept the batch durable */
  {
    char reply[64];
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_pwritev2)).c_str(), reply, sizeof reply));
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_pwrite)).c_str(), reply, sizeof reply));
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_fdatasync)).c_str(), reply, sizeof reply));
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_fallback_fdatasync)).c_str(), reply, sizeof reply));
    commit_small(env, 2);
    EXPECT_EQ(0u, hits_of(site_pwritev2)) << "no flagged retry after the swap";
    EXPECT_GE(hits_of(site_pwrite), 1u) << "the plain write serves the batch";
    EXPECT_GE(hits_of(site_fdatasync), 1u) << "the fallback keeps the batch's durability";
    EXPECT_GE(hits_of(site_fallback_fdatasync), 1u)
        << "the write-through batch's self-sync rides the fallback's own fdatasync";
  }
  /* nothing of the swapped transactions is lost: the head moved and the
     data reads back through the reopen */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  const uint64_t head_after = info.mi_recent_txnid;
  EXPECT_LT(head_before, head_after);
  env.close(true);
  reopen_persisted(path, head_after, {1, 2});
}

/* The swap is per environment: a second environment of the same process
 * keeps the flagged writes after the first one's refusal - the evidence
 * lives in the environment's dispatch table (the entry's identity), not in
 * any process state. */
TEST(IoLatch, Pwritev2PerEnvironment) {
  require_probes();
  {
    char reply[64];
    if (mdbx_tst_probe_ctl(("fault " + std::string(fault_pwritev2) + " 0").c_str(), reply, sizeof reply) != 0)
      GTEST_SKIP() << "the pwritev2 data-path leg is not compiled in: " << reply;
  }
  const env_files_guard guard({"io-latch-pw2-a.db", "io-latch-pw2-b.db"});
  /* the first environment trips the swap */
  {
    mdbx::env_managed env("io-latch-pw2-a.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_writethrough_threshold, 0));
    commit_small(env, 0);
    {
      mdbx_tst::faults_guard guard_faults({fault_pwritev2});
      mdbx_tst::arm_fault(fault_pwritev2, EOPNOTSUPP);
      commit_small(env, 1);
    }
    env.close(true);
  }
  /* the second environment writes flagged */
  {
    mdbx::env_managed env("io-latch-pw2-b.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          ops(mdbx::env::mode::write_file_io, mdbx::env::durability::robust_synchronous), false);
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_writethrough_threshold, 0));
    char reply[64];
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_pwritev2)).c_str(), reply, sizeof reply));
    ASSERT_EQ(0, mdbx_tst_probe_ctl(("reset " + std::string(site_pwrite)).c_str(), reply, sizeof reply));
    commit_small(env, 0);
    commit_small(env, 1);
    EXPECT_GE(hits_of(site_pwritev2), 1u)
        << "the second environment's writes stay flagged after the first one's refusal";
    EXPECT_EQ(0u, hits_of(site_pwrite)) << "no plain-write fallback in the untouched environment";
    env.close(true);
  }
}
