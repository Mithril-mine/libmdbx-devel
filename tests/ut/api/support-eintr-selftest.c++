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

/* The self-test of the EINTR-restarting pipe I/O of tests/support
 * (fd-guard.h++): a signal that interrupts a blocked xread()/xwrite() must
 * reach the call and the primitive must carry the I/O to completion across
 * the interruptions (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`,
 * the EINTR bullet). The counting handler is installed WITHOUT SA_RESTART -
 * the kernel must deliver EINTR, for a silent in-kernel restart would leave
 * the primitive's loop untested. The unset-scale identity of
 * mdbx_tst_scaled_wait_seconds() (test-env.h++) is pinned here - the
 * composition from the environment is test-env-selftest's pin - for this
 * unit's own periods and delays derive from that scaler, exactly as the
 * "Test timeouts" section of tests/AGENTS.md demands. The pipe legs are
 * POSIX-only and explain their skip where the POSIX API is absent (the
 * Linux cells carry the coverage).
 * The unit stands alone, for it owns the process-global signal disposition
 * and the ITIMER_REAL timer of its process. */

#include "../test-env.h++"

#include <gtest/gtest.h>

#include "../../support/env-var-guard.h++"

#ifndef _WIN32
#include "../../support/fd-guard.h++"
#include "../../support/thread-guard.h++"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/time.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#endif /* !_WIN32 */

namespace {

#ifndef _WIN32

/* The bytes of one leg's message: atomic for a pipe (no partial write or
 * partial read around an interruption), far below any PIPE_BUF or capacity. */
constexpr size_t kLegBytes = 256;

/* The ticks delivered during the blocked call: sig_atomic_t, and the
 * increment is the handler's only action - async-signal-safe. */
volatile sig_atomic_t g_sigalrm_hits = 0;

/* The two-access form, not `++`: the compound increment of a volatile is
 * deprecated in C++20, and the cells build at more than one standard. */
void sigalrm_counting_handler(int) { g_sigalrm_hits = g_sigalrm_hits + 1; }

/* The choreography's signal side: the counting handler without SA_RESTART,
 * SIGALRM blocked before the helper thread is created (it inherits the mask,
 * so every tick is delivered to this thread's blocked call, never to the
 * sleeper) and the periodic ITIMER_REAL timer. The destructor takes the
 * process apart so that no tick can reach a foreign handler: the delivery is
 * stopped first (the mask), then the generation (the disarm); a tick that
 * slipped in between is drained from the pending set, and only then are the
 * saved disposition and mask restored. The signal calls are the pthread_
 * forms throughout: the mask is a per-thread property, and this process is
 * multithreaded for most of the choreography. */
class sigalrm_probe {
  struct sigaction saved_action_{};
  sigset_t saved_mask_{};
  bool installed_ = false;
  bool mask_saved_ = false;

public:
  /* The set of SIGALRM alone, shared by the class and the leg's unblock. */
  static bool set_of_sigalrm(sigset_t *set) { return sigemptyset(set) == 0 && sigaddset(set, SIGALRM) == 0; }

  /* Arms the choreography; 0 on success, otherwise the failing call's return
   * code (-1 when a set could not be built) - the caller reports it. */
  int install(const uint64_t period_usec) {
    struct sigaction action{};
    action.sa_handler = sigalrm_counting_handler;
    /* no SA_RESTART: the delivery of EINTR is what the unit tests */
    action.sa_flags = 0;
    int rc = sigemptyset(&action.sa_mask);
    if (rc == 0)
      rc = sigaction(SIGALRM, &action, &saved_action_);
    if (rc != 0)
      return rc;
    installed_ = true;
    sigset_t blocked;
    rc = set_of_sigalrm(&blocked) ? 0 : -1;
    if (rc == 0)
      rc = pthread_sigmask(SIG_BLOCK, &blocked, &saved_mask_);
    if (rc != 0)
      return rc;
    mask_saved_ = true;
    struct itimerval timer{};
    timer.it_value.tv_sec = static_cast<time_t>(period_usec / 1000000u);
    timer.it_value.tv_usec = static_cast<suseconds_t>(period_usec % 1000000u);
    timer.it_interval = timer.it_value;
    return setitimer(ITIMER_REAL, &timer, nullptr);
  }

  ~sigalrm_probe() {
    if (!installed_ && !mask_saved_)
      return;
    /* The block comes first, for the timer is still armed here: until it is
     * disarmed, a tick may fire at any instruction, and it would be delivered
     * to whatever handler the moment has installed - the old one (SIG_DFL,
     * the termination of the whole run) after the disposition is restored.
     * The mask takes the delivery away from this thread, the disarm stops the
     * generation, and a tick that slipped in between the two sits pending -
     * it is drained below, so the restored disposition and mask never see
     * one. This standalone binary (registered outside the merged clusters)
     * links no other ITIMER_REAL user, and nothing in it sends SIGALRM. */
    sigset_t blocked;
    if (set_of_sigalrm(&blocked))
      pthread_sigmask(SIG_BLOCK, &blocked, nullptr);
    struct itimerval disarmed{};
    setitimer(ITIMER_REAL, &disarmed, nullptr);
    sigset_t pending;
    if (sigpending(&pending) == 0 && sigismember(&pending, SIGALRM) == 1) {
      sigset_t stray;
      int delivered = 0;
      if (set_of_sigalrm(&stray))
        sigwait(&stray, &delivered) /* consumes the slipped tick, it is blocked here */;
    }
    if (installed_)
      sigaction(SIGALRM, &saved_action_, nullptr);
    if (mask_saved_)
      pthread_sigmask(SIG_SETMASK, &saved_mask_, nullptr);
    /* The teardown's return codes are not checked: a destructor has no
     * failure channel, and every call here already succeeded once in
     * install() against the same state. */
  }
};

/* One leg of the pipe choreography, both of a kind: the main thread's call
 * blocks for longer than one period (the helper acts only after 5·P), so the
 * ticks at P..4P are due to interrupt it and the primitive under test must
 * restart the interrupted call until the helper's act completes it. The
 * helper is the whole body of its TEST(): an ASSERT_* that leaves it ends
 * the TEST, and the RAII owners below restore the disposition, the mask
 * and the timer on that path as well. */
void pipe_eintr_restart_leg(const bool main_writes) {
  g_sigalrm_hits = 0;

  /* The period and the delay are the scaler's, not raw seconds (the "Test
   * timeouts" scheme of tests/AGENTS.md): P is a scaled 0.05s and the helper
   * acts after 5·P - four ticks are due before the act, a two-fold margin
   * over the at-least-two deliveries the legs assert. */
  const uint64_t second_usec = uint64_t(mdbx_tst_scaled_wait_seconds(1)) * 1000000u;
  const uint64_t period_usec = second_usec / 20u;
  const uint64_t delay_usec = 5u * period_usec;

  sigalrm_probe probe;
  const int armed = probe.install(period_usec);
  ASSERT_EQ(armed, 0) << "the SIGALRM choreography must arm, rc " << armed;
  mdbx_tst::pipes_guard<1> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  const int rfd = pipes.ends[0][0], wfd = pipes.ends[0][1];

  uint8_t payload[kLegBytes];
  for (unsigned i = 0; i < kLegBytes; ++i)
    payload[i] = static_cast<uint8_t>(i * 7u + 1u);

  std::thread helper;
  std::atomic<bool> release{false};
  /* The count of the bytes the helper acted on: a silently partial act (a
   * short write, a short drain) is caught by the assertion after the join.
   * This cannot report a helper that fails before acting at all - such a
   * failure leaves the main thread's call blocked until the hard timeout
   * kills the unit; the count only makes the quiet partial cases loud. */
  std::atomic<ssize_t> helper_act{-1};
  /* Declared last: on any exit path the join - whose helper acts on the
   * still open ends - precedes the closing of the pipes. */
  mdbx_tst::thread_releaser releaser(helper, release);

  /* The wall-clock window of the whole choreography: from here the helper's
   * 5·P delay is measured, so the leg's own elapsed time below is compared
   * against it from the same origin - a preempted main thread only widens
   * the window, it cannot turn the lower bound into a false failure. */
  const auto begun = std::chrono::steady_clock::now();

  /* The page the write leg's drain frees: the kernel's own accounting unit
   * (see the write leg below), and the expected act of its helper. The
   * declaration lives here, beside the leg's owners - an ASSERT_* cannot
   * leave the if block it sits in. */
  const long page_bytes = sysconf(_SC_PAGESIZE);
  ASSERT_GT(page_bytes, 0) << "sysconf(_SC_PAGESIZE) failed";
  ASSERT_GE(unsigned(page_bytes), sizeof(payload)) << "the drain page must cover the atomic write it makes room for";

  if (main_writes) {
    /* The write leg: fill the pipe to its capacity, so the small write of
     * the main thread blocks. The capacity is the environment's (the
     * F_SETPIPE_SZ may have moved it), so it is probed by the non-blocking
     * writes' EAGAIN, never against a constant. */
    const int flags = fcntl(wfd, F_GETFL);
    ASSERT_GE(flags, 0) << "fcntl(F_GETFL) failed, errno " << errno;
    ASSERT_EQ(fcntl(wfd, F_SETFL, flags | O_NONBLOCK), 0) << "fcntl(F_SETFL) failed, errno " << errno;
    size_t filled = 0;
    for (;;) {
      const ssize_t n = mdbx_tst::xwrite(wfd, payload, sizeof(payload));
      if (n < 0 && errno == EAGAIN)
        break; /* the pipe is full */
      ASSERT_GE(n, 0) << "the non-blocking fill failed, errno " << errno;
      filled += size_t(n);
    }
    ASSERT_EQ(fcntl(wfd, F_SETFL, flags), 0) << "the blocking mode must return, errno " << errno;
    /* The helper frees the room after the delay - a whole page of it: the
     * kernel counts the pipe full by whole page buffers (the chunks of the
     * fill merge into pages), so freeing the kLegBytes of room leaves the
     * pipe full as long as the tail page holds its rest, and only a page-sized
     * drain is guaranteed to free at least one whole page - enough for the
     * small write to proceed. The unit is the environment's, not a constant.
     * The assertion guarantees one thing only: the pipe holds at least the
     * drain's page. Below that the helper's page-sized loop could not
     * complete - its last read would block forever on the emptied pipe - and
     * the leg is refused here instead; with exactly the page the loop drains
     * the pipe whole and leaves by its own bound. */
    ASSERT_GE(filled, size_t(page_bytes)) << "the pipe holds less than the drain's page, capacity " << filled;
    helper = std::thread([delay_usec, rfd, page_bytes, &helper_act] {
      std::this_thread::sleep_for(std::chrono::microseconds(delay_usec));
      uint8_t drained[kLegBytes];
      ssize_t total = 0;
      for (; total < ssize_t(page_bytes);) {
        const ssize_t n = mdbx_tst::xread(rfd, drained, sizeof(drained));
        if (n <= 0)
          break /* the data is there, so this cannot happen - the count below reports it */;
        total += n /* the bytes are not read again */;
      }
      helper_act.store(total, std::memory_order_release);
    });
  } else {
    /* The read leg: the pipe is empty, the helper delivers after the delay. */
    helper = std::thread([delay_usec, wfd, payload, &helper_act] {
      std::this_thread::sleep_for(std::chrono::microseconds(delay_usec));
      helper_act.store(mdbx_tst::xwrite(wfd, payload, sizeof(payload)), std::memory_order_release);
    });
  }

  /* This thread alone from here: every tick now reaches the blocked call. */
  sigset_t unblocked;
  const int unblocked_rc =
      sigalrm_probe::set_of_sigalrm(&unblocked) ? pthread_sigmask(SIG_UNBLOCK, &unblocked, nullptr) : -1;
  ASSERT_EQ(unblocked_rc, 0) << "the unblock must let the ticks through, rc " << unblocked_rc;

  uint8_t echoed[kLegBytes];
  const ssize_t got =
      main_writes ? mdbx_tst::xwrite(wfd, payload, sizeof(payload)) : mdbx_tst::xread(rfd, echoed, sizeof(echoed));
  const auto elapsed_usec =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begun).count();

  EXPECT_EQ(got, ssize_t(sizeof(payload)))
      << "the interrupted " << (main_writes ? "xwrite" : "xread") << " must be carried to completion";
  const int hits = g_sigalrm_hits;
  EXPECT_GE(hits, 2) << "the 5·P block must take several EINTR deliveries, got " << hits;
  EXPECT_GE(uint64_t(elapsed_usec), delay_usec) << "the completion must not precede the helper's 5·P delay";

  /* The helper's act is final after the join, and the count makes a quietly
   * partial act loud here. A helper that fails before acting is not reported
   * by this assertion - it leaves the blocked call above to the hard
   * timeout; the count only covers the partial-act cases. */
  releaser.release_and_join();
  if (main_writes)
    EXPECT_EQ(helper_act.load(), ssize_t(page_bytes)) << "the helper must have drained the whole page";
  else
    EXPECT_EQ(helper_act.load(), ssize_t(sizeof(payload))) << "the helper must have delivered the whole message";
}

#endif /* !_WIN32 */

} // namespace

TEST(support_eintr_selftest, xread_restarts_after_eintr) {
#ifndef _WIN32
  pipe_eintr_restart_leg(false);
#else
  GTEST_SKIP() << "the pipe-EINTR restart needs the POSIX signal/itimer/pipe API";
#endif
}

TEST(support_eintr_selftest, xwrite_restarts_after_eintr) {
#ifndef _WIN32
  pipe_eintr_restart_leg(true);
#else
  GTEST_SKIP() << "the pipe-EINTR restart needs the POSIX signal/itimer/pipe API";
#endif
}

TEST(support_eintr_selftest, scaled_wait_seconds_contract) {
  /* The leg this unit adds to the scaler's pins, stated in constants and not
   * in the helper's own formula (the composition from the environment is
   * already pinned by test-env-selftest's scaled_wait_seconds_composes_the_scheme):
   * a zero budget stays zero, and with the scale unset the budget passes
   * through unchanged - the identity the "Test timeouts" scheme promises -
   * while the Valgrind sweeps compose the detector's x42 over it. */
  const env_var_guard scale("MDBX_TEST_TIMEOUT_SCALE");

  mdbx_tst_unsetenv("MDBX_TEST_TIMEOUT_SCALE");
  EXPECT_EQ(mdbx_tst_scaled_wait_seconds(0), 0u) << "a zero budget stays zero";
  if (mdbx_tst_running_on_valgrind()) {
    EXPECT_EQ(mdbx_tst_scaled_wait_seconds(1), 42u) << "the detector's x42 composes over the identity";
    EXPECT_EQ(mdbx_tst_scaled_wait_seconds(5), 5u * 42u);
  } else {
    EXPECT_EQ(mdbx_tst_scaled_wait_seconds(1), 1u) << "an unset scale passes the budget through";
    EXPECT_EQ(mdbx_tst_scaled_wait_seconds(5), 5u);
  }
}
