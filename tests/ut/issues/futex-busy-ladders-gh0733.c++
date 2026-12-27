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
/// system calls that cannot be provoked from the outside. The busy-ladders'
/// injection hooks of the testing API (`mdbx_tst_lck_inject_probe_err()` and
/// `mdbx_tst_lck_inject_wait_err()`, tests/api.{h,c}) arm a chosen error at
/// the probe and at the wait - they work without MDBX_PROBES; the FAULT
/// sites `lck_futex_probe_err` and `lck_futex_wait_err` (the flavor's
/// acquisition in src/lck-futex.c, reached through the probe-bus) stay as
/// the diagnostics and the hits oracle. The reader-table leg is planted by
/// `mdbx_tst_lck_poke_rdt_owner()`. The oracle here is the public API
/// outcome plus the hits of the injected site. Behind the recoverable
/// MDBX_BUSY the environment stays usable: the next acquisition without the
/// injection confirms the dead holder's death and takes the word over.
///
/// The boundary of the unit: both legs of the ladders are covered, the five
/// of the issue's five scenarios. The write-lock leg drives the FAULT sites
/// alone and skips in the builds without the probe-bus; the reader-table
/// leg of a read-only transaction is planted by mdbx_tst_lck_poke_rdt_owner()
/// and driven by the injection hooks - the RO legs cover the two recoverable
/// ladders only, the broken wait and the non-blocking takes are the
/// write-lock leg's. The contended-CAS try-lock exits of lck_futex_acquire()
/// are not ladder failures - ordinary BUSY semantics, not covered by this
/// unit.
///
/// The flavor exists on POSIX (macOS 14.4 and later) only: the units skip on
/// the other locking flavors, and the unit is not registered on Windows.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/reaped-pid.h++"
#include "../../support/thread-guard.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <thread>

namespace {

const char *const kDb = "futex-busy-ladders-gh0733.mdbx";

/* The fault-injection sites of the flavor's acquisition ladder. */
constexpr const char *kProbeErrSite = "lck_futex_probe_err";
constexpr const char *kWaitErrSite = "lck_futex_wait_err";

#if defined(MDBX_PROBES)
/* The write-lock leg's machinery: only its FAULT-driven TESTs use it, and
 * those skip in the builds without the probe-bus (no hits oracle there),
 * where the RO legs run on the testing API's hooks alone. */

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
#endif /* MDBX_PROBES */

/* The blocking acquisition of a read transaction: its outcome through
 * `mdbx_tst_rc_of()`, the transaction (null when none was started) through
 * the out-reference - the reader-table lock's leg. */
int ro_begin(mdbx::env_managed &env, mdbx::txn_managed &txn) {
  return mdbx_tst_rc_of([&env, &txn] { txn = env.start_read(); });
}

/* A live foreign holder: a forked child that opens the database of its own,
 * so its liveness byte is held while it lives - the acquisitions of a word
 * naming it probe a held answer - and stays until the test kills it, which
 * releases the byte with the process. The inherited (atfork-drowned) handle
 * is freed by the child; the bounded stay keeps a lost parent from hanging
 * the runner. Returns the child's pid, or -1 with the failure reported. */
pid_t live_foreign_holder(mdbx::env_managed &env) {
  /* The holder opens with the parent env's usable flags, read before the
   * fork, first of all the durability mode: the parent runs lazy_weak_tail,
   * and a SAFE_NOSYNC difference from the region's stored envmode is refused
   * with MDBX_INCOMPATIBLE (env_rigorous_envmode_diff(), the mdbx_env_open()
   * contract) - the refusal would kill this holder before the parent can
   * observe the byte held. The read is here for the child's use alone: the
   * child frees the inherited (atfork-drowned) handle before its own open. */
  unsigned flags = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_flags(env.handle(), &flags))
      << "the parent env's usable flags are not available for the holder's open";
  const pid_t pid = fork();
  EXPECT_GE(pid, 0) << "fork() failed";
  if (pid != 0)
    return pid /* the parent: the child is the holder, or -1 from the failed fork */;
  /* the child: free the inherited (atfork-drowned) handle, then a fresh
   * open of its own takes the liveness byte (tests/AGENTS.md, the test
   * machinery: raw C calls of a forked child, `_exit()` - the inherited
   * in-flight allocations are not the child's to release) */
  mdbx_tst_rc_of([&env] { env.close(); });
  MDBX_env *own = nullptr;
  int rc = mdbx_env_create(&own);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(own, kDb, (MDBX_env_flags_t)flags, 0644);
  if (rc != MDBX_SUCCESS) {
    if (own)
      mdbx_env_close(own);
    _exit(2);
  }
  const auto stay_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(60));
  while (std::chrono::steady_clock::now() < stay_deadline) /* the parent kills the holder */
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  mdbx_env_close(own);
  _exit(0);
}

/* The bounded wait for the holder to take its liveness byte: the wall-clock
 * deadline scales with the suite (tests/AGENTS.md, "Test timeouts"). Returns
 * false - and reports the failure itself - when the byte is not held in
 * time, so the caller's assertions read a well-defined state. */
bool wait_byte_held(mdbx::env_managed &env, uint32_t pid) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(10));
  for (;;) {
    const int alive = mdbx_tst_lck_livepid_check(env.handle(), pid);
    if (alive == MDBX_RESULT_TRUE)
      return true;
    if (alive != MDBX_RESULT_FALSE) {
      ADD_FAILURE() << "the holder's liveness probe failed: " << mdbx_strerror(alive);
      return false;
    }
    if (std::chrono::steady_clock::now() > deadline) {
      ADD_FAILURE() << "the holder has not taken its liveness byte in time";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

} // namespace

/* The first ladder: a blocking acquisition behind a dead foreign holder's
 * word, with every liveness probe answering the injected error. Three strikes
 * end it with the recoverable MDBX_BUSY; the environment is not failed by it,
 * and the next acquisition without the injection confirms the death and takes
 * the word over. The write-lock leg drives the FAULT sites of the probe-bus:
 * it skips in the builds without the bus, where the RO legs carry the
 * ladders through the testing API's hooks. */
TEST(futex_busy_ladders_gh0733, blocking_busy_after_three_failing_probes) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");
#if defined(MDBX_PROBES)

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  const uint32_t gone = mdbx_tst::reaped_foreign_pid(&env);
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
    EXPECT_EQ(mdbx_tst::site_hits(kProbeErrSite), 3u)
        << "the strikes of the ladder have not all passed through the injected site";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
#else
  GTEST_SKIP() << "the write-lock legs drive the FAULT sites: no probe-bus in this build";
#endif /* MDBX_PROBES */
}

/* The second ladder: a blocking acquisition behind the own-generation holder
 * (a thread of this process), with every wait answering the injected
 * transient ENOMEM - the low-memory early return of the primitive. Three
 * strikes end it with the recoverable MDBX_BUSY, and the takeover after the
 * holder is gone proves the environment usable. */
TEST(futex_busy_ladders_gh0733, blocking_busy_after_three_transient_waits) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");
#if defined(MDBX_PROBES)

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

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
    EXPECT_EQ(mdbx_tst::site_hits(kWaitErrSite), 3u)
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
#else
  GTEST_SKIP() << "the write-lock legs drive the FAULT sites: no probe-bus in this build";
#endif /* MDBX_PROBES */
}

/* The third strike of another kind: a broken wait primitive, whose EINVAL is
 * never a transient one. The acquisition answers the error of the primitive
 * itself - not the recoverable MDBX_BUSY - and the environment is failed by
 * it: the next call answers MDBX_PANIC. This test leaves the environment
 * fatal on purpose (the sole unit of the file that does so), and closes it
 * all the same. */
TEST(futex_busy_ladders_gh0733, broken_waits_fail_the_environment) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");
#if defined(MDBX_PROBES)

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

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
    EXPECT_EQ(mdbx_tst::site_hits(kWaitErrSite), 3u);
  }

  /* The fatal funnel has marked the environment: the next call fails with
   * MDBX_PANIC, not with the flavor's recoverable answer. The answer is taken
   * through the raw C call: the C++ layer maps MDBX_PANIC to mdbx::fatal, whose
   * destructor terminates the process by contract, so no throwing call can be
   * caught here (tests/ut/cxx/exceptions.c++ keeps the same distance). */
  MDBX_txn *txn = nullptr;
  const int rc = mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn);
  EXPECT_EQ(rc, MDBX_PANIC) << mdbx_strerror(rc);
  EXPECT_EQ(txn, nullptr);

  joiner.release_and_join();
#else
  GTEST_SKIP() << "the write-lock legs drive the FAULT sites: no probe-bus in this build";
#endif /* MDBX_PROBES */
}

/* The non-blocking take behind a dead foreign holder's word: the injected
 * wait fails its one confirmation pause, and MDBX_BUSY is answered at the
 * first failure - where without the injection the confirmation would have
 * completed and the crashed writer's word would have been taken over. */
TEST(futex_busy_ladders_gh0733, try_lock_busy_at_first_failing_wait) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");
#if defined(MDBX_PROBES)

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  const uint32_t gone = mdbx_tst::reaped_foreign_pid(&env);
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
    EXPECT_EQ(mdbx_tst::site_hits(kWaitErrSite), 1u) << "the try-lock's confirmation pause is exactly one wait";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
#else
  GTEST_SKIP() << "the write-lock legs drive the FAULT sites: no probe-bus in this build";
#endif /* MDBX_PROBES */
}

/* The non-blocking take against the injected probe: the liveness probe of the
 * holder's word answers the injected error, and MDBX_BUSY is answered at that
 * first failure, with no sleep - where without the injection the probes would
 * have confirmed the holder's death and the word would have been taken over. */
TEST(futex_busy_ladders_gh0733, try_lock_busy_at_first_failing_probe) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");
#if defined(MDBX_PROBES)

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  const uint32_t gone = mdbx_tst::reaped_foreign_pid(&env);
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
    EXPECT_EQ(mdbx_tst::site_hits(kProbeErrSite), 1u) << "the try-lock's first failing probe answers at once";
  }

  mdbx::txn_managed txn;
  const int rc = blocking_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.commit()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
#else
  GTEST_SKIP() << "the write-lock legs drive the FAULT sites: no probe-bus in this build";
#endif /* MDBX_PROBES */
}

/* The reader-table leg of the probe ladder: a read-only transaction behind
 * a dead foreign holder's word planted on the reader table's lock, with
 * every liveness probe answering the testing API's injected error - the
 * F_GETLK of the liveness byte cannot be failed from the outside. Three
 * strikes end it with the recoverable MDBX_BUSY; the environment is not
 * failed by it, and the next acquisition without the injection confirms the
 * death and takes the word over. The FAULT site is armed with the zero code
 * for the hits oracle alone, where the probe-bus is built in. */
TEST(futex_busy_ladders_gh0733, ro_txn_busy_after_three_failing_probes) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  const uint32_t gone = mdbx_tst::reaped_foreign_pid(&env);
  ASSERT_NE(gone, 0) << "no dead foreign holder's pid to plant";
  ASSERT_EQ(mdbx_tst_lck_poke_rdt_owner(env.handle(), gone), MDBX_SUCCESS);

  {
#if defined(MDBX_PROBES)
    mdbx_tst::reset_counters(kProbeErrSite);
    mdbx_tst::faults_guard guard({kProbeErrSite});
    mdbx_tst::arm_fault(kProbeErrSite, 0) /* the FAULT site counts the fires without injecting */;
#endif /* MDBX_PROBES */
    ASSERT_EQ(mdbx_tst_lck_inject_probe_err(env.handle(), EBADF, 3), MDBX_SUCCESS);
    mdbx::txn_managed txn;
    const int rc = ro_begin(env, txn);
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn) << "the read transaction must not start behind the three failing probes";
#if defined(MDBX_PROBES)
    EXPECT_EQ(mdbx_tst::site_hits(kProbeErrSite), 3u)
        << "the strikes of the ladder have not all passed through the injected site";
#endif /* MDBX_PROBES */
  }

  mdbx::txn_managed txn;
  const int rc = ro_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.abort()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}

/* The reader-table leg of the wait ladder, the issue's scenario: the second
 * situation ends a read-only transaction as well, through the lock of the
 * reader table. A live foreign holder's word is planted on it - a forked
 * sibling holding the database open - so the probes answer held and the
 * ladder is driven by the waits alone: three transient failures of the wait
 * primitive, injected by the testing API's hook (the primitive itself
 * cannot be failed from the outside), end the acquisition with the
 * recoverable MDBX_BUSY. Once the holder is gone the next acquisition
 * confirms the death and takes the word over. */
TEST(futex_busy_ladders_gh0733, ro_txn_busy_after_three_transient_waits) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the FUTEX locking ladders are the flavor's own");

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  const pid_t holder = live_foreign_holder(env);
  ASSERT_GT(holder, 0) << "no live foreign holder to plant";
  mdbx_tst::child_guard holder_guard(holder);
  ASSERT_TRUE(wait_byte_held(env, (uint32_t)holder));
  ASSERT_EQ(mdbx_tst_lck_poke_rdt_owner(env.handle(), (uint32_t)holder), MDBX_SUCCESS);

  {
#if defined(MDBX_PROBES)
    mdbx_tst::reset_counters(kWaitErrSite);
    mdbx_tst::faults_guard guard({kWaitErrSite});
    mdbx_tst::arm_fault(kWaitErrSite, 0) /* the FAULT site counts the fires without injecting */;
#endif /* MDBX_PROBES */
    ASSERT_EQ(mdbx_tst_lck_inject_wait_err(env.handle(), ENOMEM, 3), MDBX_SUCCESS);
    mdbx::txn_managed txn;
    const int rc = ro_begin(env, txn);
    EXPECT_EQ(rc, MDBX_BUSY) << mdbx_strerror(rc);
    EXPECT_FALSE(txn) << "the read transaction must not start behind the three failing waits";
#if defined(MDBX_PROBES)
    EXPECT_EQ(mdbx_tst::site_hits(kWaitErrSite), 3u)
        << "the strikes of the ladder have not all passed through the injected site";
#endif /* MDBX_PROBES */
  }

  /* The holder is gone: the byte is released with the process, and the next
   * acquisition confirms the death and takes the word over. The kill is the
   * release, so the reap must answer the SIGKILL itself - another death
   * would mean the byte left for a reason the takeover below misreads. */
  ASSERT_EQ(kill(holder, SIGKILL), 0);
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(holder, &status)) << "the holder was not reaped";
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << "the holder died not by the kill";
  holder_guard.release();

  mdbx::txn_managed txn;
  const int rc = ro_begin(env, txn);
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  if (txn) {
    ASSERT_NO_THROW(txn.abort()) << "the environment is not usable behind the recoverable MDBX_BUSY";
  }
}
