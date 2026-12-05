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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

/// The sibling-close restore of the process-liveness byte: a sibling env's
/// close drops ALL the process's classic locks on the lck-file (the POSIX
/// per-process rule), so lck_destroy() must restore the live sibling's
/// operational lock and its byte, otherwise the live sibling would read as
/// dead and be stealable/reclaimable. The restore acts only under the
/// classic per-process F_SETLK, which MDBX_DBG_LEGACY_MULTIOPEN forces -
/// and the choice_fcntl() selection is one-shot per process, made at the
/// process' first open. Hence this unit is a standalone binary (its own
/// process), enabling the flag before any open. On the pre-change
/// code the byte belonged to the reader registration: a sibling without a
/// read transaction had registered no reader pid, held no byte at all,
/// and the first case below is unrepresentable rather than passing.
///
/// The two tests pin the restore and its order:
///  - `byte_survives_sibling_close`: the byte is back after the close;
///  - `byte_is_back_before_the_operational_restore_waits`: the byte is taken
///    back before the operational byte, whose blocking restore may wait for a
///    fresh opener that holds that byte exclusively. Red when the operational
///    byte is restored first: the whole wait leaves the live process reading
///    as dead, and the flavors that reclaim a dead owner's lock (FUTEX first
///    of all) steal its words after two liveness probes.
///
/// The third case belongs here for the same one-shot reason: two environments
/// of one process exist only under this mode. `heal_leaves_the_live_sibling_alone`
/// (the FUTEX flavor only): the open of a sibling environment, with the first
/// one holding the write lock, leaves the live holder's word alone - the heal
/// of the dead-owner leftovers of that flavor (src/lck-futex.c) takes a word
/// of the opener's pid only when its stamp is not this process' one. Red when
/// any word naming the opener's pid is taken for a leftover: the second writer
/// gets in while the holder lives.

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/sigpipe-guard.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../test-env.h++"
#include "lck-livepid-probe.h++"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <thread>

namespace {

constexpr const char kDb[] = "test-lck-livepid-legacy.db";
constexpr const char kLck[] = "test-lck-livepid-legacy.db-lck";

/// The RAII owner of the pipes of the choreography below: every end not
/// given away or dropped is closed on any exit path of the test (§4).
struct pipes_guard {
  int go[2] = {-1, -1} /* the parent starts the prober, then closes it to stop the prober */;
  int arm[2] = {-1, -1} /* the parent tells the contender to take the operational byte */;
  int report[2] = {-1, -1} /* the contender reports "holding" */;
  pipes_guard() = default;
  pipes_guard(const pipes_guard &) = delete;
  ~pipes_guard() {
    for (int *const fd : {&go[0], &go[1], &arm[0], &arm[1], &report[0], &report[1]}) {
      if (*fd >= 0)
        close(*fd);
    }
  }
  bool make() { return pipe(go) == 0 && pipe(arm) == 0 && pipe(report) == 0; }
  static void drop(int &fd) {
    if (fd >= 0) {
      close(fd);
      fd = -1;
    }
  }
};

/// The RAII owner of a raw descriptor (a negative value is "none").
struct fd_guard {
  const int fd;
  explicit fd_guard(const int fd) : fd(fd) {}
  fd_guard(const fd_guard &) = delete;
  ~fd_guard() {
    if (fd >= 0)
      close(fd);
  }
};

/// One byte into a pipe, restarted on EINTR (§10); false on an error.
bool write_byte(const int fd, const char byte) {
  ssize_t n;
  do
    n = write(fd, &byte, 1);
  while (n < 0 && errno == EINTR);
  return n == 1;
}

/// One byte from a pipe within `timeout_ms` (EINTR-safe, a bounded wait):
/// the byte, or -1 on a timeout, an error or a closed pipe.
int read_byte_within(const int fd, const int timeout_ms) {
  struct pollfd pfd;
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  int prc;
  do
    prc = poll(&pfd, 1, timeout_ms);
  while (prc < 0 && errno == EINTR);
  if (prc <= 0)
    return -1;
  char byte = 0;
  ssize_t n;
  do
    n = read(fd, &byte, 1);
  while (n < 0 && errno == EINTR);
  return (n == 1) ? (unsigned char)byte : -1;
}

/// The bound of every handshake wait of the choreography, in the scheme of
/// tests/AGENTS.md "Test timeouts": the platform scale and the Valgrind
/// factor, as the CTest timeout of the unit is scaled.
int handshake_ms() { return (int)mdbx_tst_scaled_wait_seconds(5) * 1000; }

constexpr int kHoldMs = 500 /* the reference hold of the operational byte */;
constexpr int kSampleMs = 20 /* the prober's sampling period */;
constexpr int kSamples = 300 /* the prober's cap: 6 s, above the longest hold */;
/// The longest run of "free" readings a correct restore leaves: the byte is
/// absent between two adjacent syscalls of the restore, shorter than one
/// sampling period. Four samples (80 ms) tolerate a preemption of the
/// restoring thread on a loaded host; the swapped order keeps the byte absent
/// for the whole hold, 25 samples and more.
constexpr int kStreakTolerated = 4;
constexpr int kProberFailure = 100 /* the prober's error codes start here, above any streak */;

/// How long the contender keeps the operational byte: the reference kHoldMs
/// times the same scale, capped at four - the close of the parent must reach
/// the restore while the byte is still held, and the prober's cap must stay
/// above the hold (the scheme of tests/AGENTS.md "Test timeouts").
int hold_ms() {
  return (int)(kHoldMs * std::min(mdbx_tst_timeout_scale() * (mdbx_tst_running_on_valgrind() ? 42u : 1u), 4u));
}

/// The contender, i.e. the fresh opener that has got the lck-file's
/// operational byte exclusively: takes the byte without blocking once the
/// parent has given it away, reports it and keeps it for hold_ms(). The exit
/// code is 0, 12 when the byte is still held by the parent, or 13+ on a
/// failure.
int contender_child(const int arm_fd, const int report_fd) {
  const int fd = open(kLck, O_RDWR);
  if (fd < 0)
    return 13;
  if (read_byte_within(arm_fd, handshake_ms()) != 'a')
    return 14;
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = F_WRLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = 0;
  lock.l_len = 1;
  if (fcntl(fd, F_SETLK, &lock) != 0)
    return 12;
  if (!write_byte(report_fd, 'h'))
    return 15;
  std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms()));
  return 0 /* the exit gives the byte away: the parent's operational restore may finish */;
}

/// Whether the write end of the `go` pipe is gone: the parent's close has
/// returned, and the samples taken so far span the whole hold.
bool go_pipe_closed(const int fd) {
  struct pollfd pfd;
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  int prc;
  do
    prc = poll(&pfd, 1, 0);
  while (prc < 0 && errno == EINTR);
  if (prc <= 0)
    return false;
  char sink;
  return read(fd, &sink, 1) == 0 /* the EOF, not a byte */;
}

/// The prober: samples the liveness byte of `pid` every kSampleMs from the
/// "go" until the parent closes the pipe (or the cap), and reports the
/// longest run of consecutive "free" readings, i.e. the longest time the
/// process read as dead. The exit code is that run (0 = never), or
/// kProberFailure + a probe error.
int prober_child(const pid_t pid, const int go_fd) {
  if (read_byte_within(go_fd, handshake_ms()) != 'g')
    return kProberFailure + 1;
  int streak = 0, longest = 0;
  for (int i = 0; i < kSamples && !go_pipe_closed(go_fd); ++i) {
    const int rc = probe_child(kLck, pid);
    if (rc >= 10)
      return kProberFailure + rc /* the probe itself failed */;
    streak = (rc == 1) ? streak + 1 : 0;
    if (streak > longest)
      longest = streak;
    std::this_thread::sleep_for(std::chrono::milliseconds(kSampleMs));
  }
  return longest;
}

} // namespace

TEST(ut_lck_livepid_legacy, byte_survives_sibling_close) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  MDBX_env *env_a = nullptr;
  env_handle_guard a_guard(&env_a); /* non-const: release() before the own close */
  ASSERT_EQ(mdbx_env_create(&env_a), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_a, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  MDBX_env *env_b = nullptr;
  const env_handle_guard b_guard(&env_b);
  ASSERT_EQ(mdbx_env_create(&env_b), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_b, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  /* Both are open, no read transaction anywhere: the bytes are held by the
   * opens alone, the second hold being an idempotent self-replace under the
   * classic F_SETLK. */

  a_guard.release();
  ASSERT_EQ(mdbx_env_close(env_a), MDBX_SUCCESS);
  env_a = nullptr;

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_env_close(env_b); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }

  EXPECT_EQ(waited_exit_code(child), 0)
      << "the live sibling's byte did not survive the sibling-env close (the restore in lck_destroy())";
}

TEST(ut_lck_livepid_legacy, byte_is_back_before_the_operational_restore_waits) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  MDBX_env *env_a = nullptr;
  env_handle_guard a_guard(&env_a); /* non-const: release() before the own close */
  ASSERT_EQ(mdbx_env_create(&env_a), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_a, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  MDBX_env *env_b = nullptr;
  env_handle_guard b_guard(&env_b);
  ASSERT_EQ(mdbx_env_create(&env_b), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_b, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  pipes_guard pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  /* The prober samples from the "go" until the parent's close has returned,
   * so its samples span the whole hold of the contender. */
  const pid_t self = getpid();
  const pid_t prober = fork();
  ASSERT_GE(prober, 0) << "fork() failed";
  if (prober == 0) {
    /* Only the own end stays open, or the EOF that stops the prober never
     * comes: the other ends belong to the parent and to the contender. */
    pipes_guard::drop(pipes.go[1]);
    pipes_guard::drop(pipes.arm[0]);
    pipes_guard::drop(pipes.arm[1]);
    pipes_guard::drop(pipes.report[0]);
    pipes_guard::drop(pipes.report[1]);
    mdbx_env_close(env_b); /* the inherited (atfork-drowned) handles: free them */
    mdbx_env_close(env_a);
    _exit(prober_child(self, pipes.go[0]));
  }
  const pid_t contender = fork();
  ASSERT_GE(contender, 0) << "fork() failed";
  if (contender == 0) {
    pipes_guard::drop(pipes.go[0]);
    pipes_guard::drop(pipes.go[1]);
    pipes_guard::drop(pipes.arm[1]);
    pipes_guard::drop(pipes.report[0]);
    mdbx_env_close(env_b); /* the inherited (atfork-drowned) handles: free them */
    mdbx_env_close(env_a);
    _exit(contender_child(pipes.arm[0], pipes.report[1]));
  }
  /* The parent keeps the opposite ends of the pipes it talks through. */
  pipes_guard::drop(pipes.go[0]);
  pipes_guard::drop(pipes.arm[0]);
  pipes_guard::drop(pipes.report[1]);

  /* The operational byte is given away for the choreography: a fresh opener
   * can hold it exclusively only once this process's hold of it is gone,
   * which in the real world happens inside the close itself. The descriptor
   * stays open to the end of the test: its close would drop the process's
   * locks on the file again, with nothing to take them back. */
  const fd_guard raw(open(kLck, O_RDWR));
  ASSERT_GE(raw.fd, 0) << "open() of the lck-file failed, errno " << errno;
  struct flock unlock;
  memset(&unlock, 0, sizeof(unlock));
  unlock.l_type = F_UNLCK;
  unlock.l_whence = SEEK_SET;
  unlock.l_start = 0;
  unlock.l_len = 1;
  ASSERT_EQ(fcntl(raw.fd, F_SETLK, &unlock), 0) << "fcntl(F_UNLCK) failed, errno " << errno;

  EXPECT_TRUE(write_byte(pipes.arm[1], 'a'));
  EXPECT_EQ(read_byte_within(pipes.report[0], handshake_ms()), 'h') << "the contender did not get the operational byte";
  EXPECT_TRUE(write_byte(pipes.go[1], 'g'));

  /* The close drops the process's locks on the lck-file; the operational
   * restore of lck_destroy() then waits for the contender's exclusive byte,
   * and the prober watches the liveness byte meanwhile. */
  const auto close_begin = std::chrono::steady_clock::now();
  a_guard.release();
  ASSERT_EQ(mdbx_env_close(env_a), MDBX_SUCCESS);
  env_a = nullptr;
  const auto close_micros =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - close_begin).count();
  pipes_guard::drop(pipes.go[1]) /* the prober's samples now span the hold */;

  EXPECT_GE(close_micros, (long)hold_ms() * 1000 / 2)
      << "the close did not wait for the contender: the operational restore was not blocked, and the prober's "
         "verdict would prove nothing";
  EXPECT_EQ(waited_exit_code(contender), 0) << "the contender failed";
  const int streak = waited_exit_code(prober);
  EXPECT_LT(streak, kProberFailure) << "the prober failed, code " << streak - kProberFailure;
  EXPECT_LE(streak, kStreakTolerated)
      << "the live sibling's liveness byte was absent for " << streak
      << " consecutive probes: it is restored after the waiting operational byte, not before it";

  /* The sibling goes before the raw descriptor: the descriptor's close
   * would drop what the sibling still holds. */
  b_guard.release();
  EXPECT_EQ(mdbx_env_close(env_b), MDBX_SUCCESS);
  env_b = nullptr;
}

/* The FUTEX flavor's heal of the leftovers of a crash (src/lck-futex.c) runs
 * at the open and takes the lock words that name the opener's pid with
 * another stamp - what a dead predecessor that had the pid leaves behind. The
 * word a sibling environment of this process holds names the same pid with
 * the stamp of this process, and must stay where it is. */
TEST(ut_lck_livepid_legacy, heal_leaves_the_live_sibling_alone) {
  const env_files_guard guard({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX,
                       "the heal of the dead-owner leftovers exists in the FUTEX locking flavor only");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  MDBX_env *first = nullptr, *second = nullptr;
  env_handle_guard first_guard(&first), second_guard(&second);
  ASSERT_EQ(mdbx_env_create(&first), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(first, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  /* The first environment holds the write lock: its word is the generation of
   * this process, the stamp every environment of the process carries. */
  MDBX_txn *txn = nullptr;
  txn_handle_guard txn_guard(&txn);
  ASSERT_EQ(mdbx_txn_begin(first, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  uint64_t holder = 0;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(first, &holder, sizeof(holder)), (ptrdiff_t)sizeof(holder));
  ASSERT_NE(holder, UINT64_C(0));

  /* The second environment opens while the first one holds: its heal reads
   * the words, and the generation of its own process is no leftover. */
  ASSERT_EQ(mdbx_env_create(&second), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(second, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  uint64_t word = UINT64_C(0xDEADBEEF) /* anything but a healed zero */;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(second, &word, sizeof(word)), (ptrdiff_t)sizeof(word));
  EXPECT_EQ(word, holder) << "the open of the sibling environment healed the word of the live holder";

  /* The sibling sees the word as the generation of its own process: its
   * try-lock answers MDBX_BUSY at once, never a takeover. */
  MDBX_txn *probe = nullptr;
  const int try_rc = mdbx_txn_begin(second, nullptr, MDBX_TXN_READWRITE | MDBX_TXN_TRY, &probe);
  if (try_rc != MDBX_BUSY) {
    if (probe /* the defect: the sibling took the lock */) {
      /* The robbed holder is left as it is, transaction and environment: its
       * unlock would come after the sibling's own, on a word that is no
       * longer ours - and a failed unlock is a panic. */
      txn_guard.release();
      first_guard.release();
    }
    txn_handle_guard probe_guard(&probe);
    FAIL() << "the sibling environment's try-lock answered " << try_rc << " instead of MDBX_BUSY"
           << (probe ? ": it took the lock the first one holds" : "");
  }
  ASSERT_EQ(probe, nullptr);

  /* The holder's commit releases the word, and the sibling takes it in the
   * ordinary way. Each guard is released before the call it would repeat
   * (tests/AGENTS.md, section 4). */
  txn_guard.release();
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  {
    txn_handle_guard probe_guard(&probe);
    ASSERT_EQ(mdbx_txn_begin(second, nullptr, MDBX_TXN_READWRITE, &probe), MDBX_SUCCESS);
    probe_guard.release();
    ASSERT_EQ(mdbx_txn_abort(probe), MDBX_SUCCESS);
  }

  second_guard.release();
  ASSERT_EQ(mdbx_env_close(second), MDBX_SUCCESS);
  first_guard.release();
  ASSERT_EQ(mdbx_env_close(first), MDBX_SUCCESS);
}
