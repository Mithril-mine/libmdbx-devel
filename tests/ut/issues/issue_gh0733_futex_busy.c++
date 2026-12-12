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

/// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/733.
///
/// The FUTEX locking flavor's blocking acquisition answers MDBX_BUSY when its
/// liveness probe fails three times in a row, and when its wait primitive
/// fails three times in a row with a transient last error; a third failure of
/// another kind answers the error of the primitive and fails the environment.
/// The non-blocking take answers MDBX_BUSY at the first failure of either.
/// No test could turn these sentences red: both failures are answers of
/// system calls that cannot be provoked from the outside. The FAULT sites
/// `lck_futex_probe_err` and `lck_futex_wait_err` (the flavor's acquisition
/// in src/lck-futex.c, reached through the probe-bus) let a test arm a chosen
/// error at the probe and at the wait; the oracle here is the public API
/// outcome plus the hits of the injected site. Behind the recoverable
/// MDBX_BUSY the environment stays usable: the next acquisition without the
/// injection confirms the dead holder's death and takes the word over.
///
/// The flavor exists on POSIX (macOS 14.4 and later) only: the units skip on
/// the other locking flavors, and the unit is not registered on Windows.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/thread-guard.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace {

const char *const kDb = "futex-busy-ladders-gh733.mdbx";

/* The fault-injection sites of the flavor's acquisition ladder. */
constexpr const char *kProbeErrSite = "lck_futex_probe_err";
constexpr const char *kWaitErrSite = "lck_futex_wait_err";

/* The pid of a process dead for sure: a reaped child that has never opened
 * the database, so nobody holds its liveness byte. A planted word naming it
 * reads as a crashed writer's leftover, and the acquisition's liveness
 * probes of it are real probes of the lock file. */
uint32_t reaped_foreign_pid() {
  const pid_t gone = fork();
  EXPECT_GE(gone, 0) << "fork() failed";
  if (gone < 0)
    return 0 /* fork failed: the pid is unusable */;
  if (gone == 0)
    _exit(0) /* the child: reaped by the caller, nothing of its own to clean */;
  EXPECT_EQ(waited_exit_code(gone), 0);
  return static_cast<uint32_t>(gone);
}

/* A holder of this process' write lock: a thread that begins a write
 * transaction of the given environment and keeps it until released - the
 * own-generation holder, which an acquisition waits for without probing, so
 * every wait of its ladder goes through the injected site. */
struct write_holder {
  MDBX_env *env;
  std::atomic<bool> holding{false};
  std::atomic<bool> stop{false};
  std::atomic<int> begin_rc{MDBX_SUCCESS};

  void run() {
    /* The raw C calls of a thread function (tests/AGENTS.md, the test
     * machinery): the environment is shared, the transaction is begun and
     * aborted by this thread alone. */
    MDBX_txn *txn = nullptr;
    const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
    begin_rc.store(rc, std::memory_order_release);
    if (rc != MDBX_SUCCESS)
      return;
    holding.store(true, std::memory_order_release);
    while (!stop.load(std::memory_order_acquire))
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    mdbx_txn_abort(txn);
  }
};

/* The bounded wait for the holder to take the lock: the wall-clock deadline
 * scales with the suite (tests/AGENTS.md, "Test timeouts"). Returns false -
 * and reports the failure itself - when the holder has not taken the lock in
 * time, so the caller's assertions read a well-defined state. */
bool wait_holding(write_holder &holder) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(10));
  while (!holder.holding.load(std::memory_order_acquire)) {
    if (std::chrono::steady_clock::now() > deadline) {
      ADD_FAILURE() << "the holder has not taken the write lock: begin answered "
                    << mdbx_strerror(holder.begin_rc.load(std::memory_order_acquire));
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(holder.begin_rc.load(std::memory_order_acquire), MDBX_SUCCESS);
  return true;
}

/* The blocking acquisition of a write transaction: its outcome through
 * `mdbx_tst_rc_of()`, the transaction (null when none was started) through
 * the out-reference. */
int blocking_begin(mdbx::env_managed &env, mdbx::txn_managed &txn) {
  return mdbx_tst_rc_of([&env, &txn] { txn = env.start_write(); });
}

} // namespace

/* The first ladder: a blocking acquisition behind a dead foreign holder's
 * word, with every liveness probe answering the injected error. Three strikes
 * end it with the recoverable MDBX_BUSY; the environment is not failed by it,
 * and the next acquisition without the injection confirms the death and takes
 * the word over. */
TEST(futex_busy_ladders_gh733, blocking_busy_after_three_failing_probes) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  const uint32_t gone = reaped_foreign_pid();
  ASSERT_NE(gone, 0) << "no dead foreign holder's pid to plant";
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), gone, false), MDBX_SUCCESS);

  {
    mdbx_tst::reset_counters(kProbeErrSite);
    mdbx_tst::faults_guard guard({kProbeErrSite});
    mdbx_tst::arm_fault(kProbeErrSite, EBADF);
    mdbx::txn_managed txn;
    const int rc = blocking_begin(env, txn);
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn) << "the write transaction must not start behind the three failing probes";
    EXPECT_EQ(mdbx_tst::probe_hits(kProbeErrSite), 3u)
        << "the strikes of the ladder have not all passed through the injected site";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}

/* The second ladder: a blocking acquisition behind the own-generation holder
 * (a thread of this process), with every wait answering the injected
 * transient ENOMEM - the low-memory early return of the primitive. Three
 * strikes end it with the recoverable MDBX_BUSY, and the takeover after the
 * holder is gone proves the environment usable. */
TEST(futex_busy_ladders_gh733, blocking_busy_after_three_transient_waits) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  write_holder holder{env.handle()};
  std::thread thread([&holder] { holder.run(); });
  mdbx_tst::thread_releaser joiner(thread, holder.stop);
  ASSERT_TRUE(wait_holding(holder));

  {
    mdbx_tst::reset_counters(kWaitErrSite);
    mdbx_tst::faults_guard guard({kWaitErrSite});
    mdbx_tst::arm_fault(kWaitErrSite, ENOMEM);
    mdbx::txn_managed txn;
    const int rc = blocking_begin(env, txn);
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn) << "the write transaction must not start behind the three failing waits";
    EXPECT_EQ(mdbx_tst::probe_hits(kWaitErrSite), 3u)
        << "the strikes of the ladder have not all passed through the injected site";
  }

  /* The final acquisition waits for nothing: the holder is released (and
   * joined) first, and the free word is taken by the uncontended CAS. */
  joiner.release_and_join();
  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}

/* The third strike of another kind: a broken wait primitive, whose EINVAL is
 * never a transient one. The acquisition answers the error of the primitive
 * itself - not the recoverable MDBX_BUSY - and the environment is failed by
 * it: the next call answers MDBX_PANIC. This test leaves the environment
 * fatal on purpose (the sole unit of the file that does so), and closes it
 * all the same. */
TEST(futex_busy_ladders_gh733, broken_waits_fail_the_environment) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  write_holder holder{env.handle()};
  std::thread thread([&holder] { holder.run(); });
  mdbx_tst::thread_releaser joiner(thread, holder.stop);
  ASSERT_TRUE(wait_holding(holder));

  {
    mdbx_tst::reset_counters(kWaitErrSite);
    mdbx_tst::faults_guard guard({kWaitErrSite});
    mdbx_tst::arm_fault(kWaitErrSite, EINVAL);
    mdbx::txn_managed txn;
    const int rc = blocking_begin(env, txn);
    EXPECT_EQ(rc, EINVAL) << mdbx_strerror(rc);
    EXPECT_FALSE(txn);
    EXPECT_EQ(mdbx_tst::probe_hits(kWaitErrSite), 3u);
  }

  /* The fatal funnel has marked the environment: the next call fails with
   * MDBX_PANIC, not with the flavor's recoverable answer. */
  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_PANIC) << mdbx_strerror(rc);
  EXPECT_FALSE(txn);

  joiner.release_and_join();
}

/* The non-blocking take behind a dead foreign holder's word: the injected
 * wait fails its one confirmation pause, and MDBX_BUSY is answered at the
 * first failure - where without the injection the confirmation would have
 * completed and the crashed writer's word would have been taken over. */
TEST(futex_busy_ladders_gh733, try_lock_busy_at_first_failing_wait) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  const uint32_t gone = reaped_foreign_pid();
  ASSERT_NE(gone, 0) << "no dead foreign holder's pid to plant";
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), gone, false), MDBX_SUCCESS);

  {
    mdbx_tst::reset_counters(kWaitErrSite);
    mdbx_tst::faults_guard guard({kWaitErrSite});
    mdbx_tst::arm_fault(kWaitErrSite, ENOMEM);
    mdbx::txn_managed txn;
    const int rc = mdbx_tst_rc_of([&env, &txn] { txn = env.start_write(true); });
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn);
    EXPECT_EQ(mdbx_tst::probe_hits(kWaitErrSite), 1u) << "the try-lock's confirmation pause is exactly one wait";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}

/* The non-blocking take against the injected probe: the liveness probe of the
 * holder's word answers the injected error, and MDBX_BUSY is answered at that
 * first failure, with no sleep - where without the injection the probes would
 * have confirmed the holder's death and the word would have been taken over. */
TEST(futex_busy_ladders_gh733, try_lock_busy_at_first_failing_probe) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  const uint32_t gone = reaped_foreign_pid();
  ASSERT_NE(gone, 0) << "no dead foreign holder's pid to plant";
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), gone, false), MDBX_SUCCESS);

  {
    mdbx_tst::reset_counters(kProbeErrSite);
    mdbx_tst::faults_guard guard({kProbeErrSite});
    mdbx_tst::arm_fault(kProbeErrSite, EBADF);
    mdbx::txn_managed txn;
    const int rc = mdbx_tst_rc_of([&env, &txn] { txn = env.start_write(true); });
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn);
    EXPECT_EQ(mdbx_tst::probe_hits(kProbeErrSite), 1u) << "the try-lock's first failing probe answers at once";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}
