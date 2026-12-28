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
/// operational lock and its byte, otherwise only the byte of the data file
/// would tell it from a dead one. The restore acts only under the
/// classic per-process F_SETLK, which MDBX_DBG_LEGACY_MULTIOPEN forces -
/// and the choice_fcntl() selection is one-shot per process, made at the
/// process' first open. Hence this unit is a standalone binary (its own
/// process), enabling the flag before any open. On the pre-change
/// code the byte belonged to the reader registration: a sibling without a
/// read transaction had registered no reader pid, held no byte at all,
/// and the first case below is unrepresentable rather than passing.
///
/// The first two tests pin the restore and its order:
///  - `byte_survives_sibling_close`: the byte is back after the close;
///  - `byte_is_back_before_the_operational_restore_waits`: the byte is taken
///    back before the operational byte, whose blocking restore may wait for a
///    fresh opener that holds that byte exclusively. Red when the operational
///    byte is restored first: the liveness byte is absent for the whole wait.
///
/// `live_reader_is_known_without_the_byte`: until the byte is taken back, or
/// for longer when the restoring thread is preempted or the process is stopped,
/// the live process is known by the byte of its pid in the data file
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/1318). Another process
/// cleans the table of the readers when one of the two bytes is absent. Red
/// when the reader is thrown out of the table: writers may reuse its pages.
///
/// `dead_reader_is_cleaned_beside_a_lckless_one`: a read-only environment that
/// could not open the lock file locks the whole data file, so the byte of any
/// pid is locked there. Red when the readers of a dead process are taken for
/// live ones because of that, and stay in the table.
///
/// The next case belongs here for the same one-shot reason: two environments
/// of one process exist only under this mode. `heal_leaves_the_live_sibling_alone`
/// (the FUTEX flavor only): the open of a sibling environment, with the first
/// one holding the write lock, leaves the live holder's word alone - the heal
/// of the dead-owner leftovers of that flavor (src/lck-futex.c) takes a word
/// of the opener's pid only when its stamp is not this process' one. Red when
/// any word naming the opener's pid is taken for a leftover: the second writer
/// gets in while the holder lives.
///
/// Two more closes of the same class
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/692) drop the sibling's
/// byte with no restore at all, and are pinned here by the same probe:
///  - `byte_survives_the_fileid_failure_close`: the failure branch of the
///    identity query of the just-opened lck descriptor, reached through a
///    failing second open with the fault injected by the probe-bus;
///  - `delete_refuses_while_the_sibling_is_open`: the refused deletion - under
///    the classic locks mdbx_env_delete() answers MDBX_BUSY while an
///    environment of this process is open, and the refusal runs before any
///    descriptor of the lck-file is opened: the sibling's byte is intact when
///    the refused call returns;
///  - `delete_refuses_on_the_identity_query_failure`: a failed query of the
///    lck-file's identity fails the deletion with the query's error, in both
///    modes and with the files intact - the query is forced to fail by the
///    probe-bus, the site's hits prove the queries fired, the answers prove
///    the injection;
///  - `delete_refuses_after_the_absent_stat`: the race window of the lookup -
///    the stat's absence is injected while the file is there by the open, the
///    refusal keys on the descriptor's query, the close restores the byte it
///    dropped, and the failure of that query itself is pinned as the
///    deletion's error answer.
/// `byte_survives_the_fileid_failure_close` and the two delete cases after
/// `delete_refuses_while_the_sibling_is_open` need the probe-bus compiled in
/// (MDBX_PROBES=ON at configure time, the registration's per-target define for
/// probe-ctl.h++) together with its runtime activation (`MDBX_PROBES=1`,
/// exported by the unit's ENVIRONMENT property) and self-skip without them;
/// `delete_refuses_while_the_sibling_is_open` runs everywhere this unit runs.
/// The delete's close of the descriptor it opens for a proceeding deletion
/// runs the same restore; the absent-stat case reaches the branch of that
/// restore finding a live sibling - through the race window's key, the close
/// of the refused deletion's own descriptor drops the sibling's byte and the
/// same identity takes it back.

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/sigpipe-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../probe-ctl.h++"
#include "../test-env.h++"
#include "lck-livepid-probe.h++"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <string>
#include <thread>

namespace {

constexpr const char kDb[] = "test-lck-livepid-legacy.db";
constexpr const char kLck[] = "test-lck-livepid-legacy.db-lck";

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
  const ssize_t n = mdbx_tst::xread(fd, &byte, 1);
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
  if (mdbx_tst::xwrite(report_fd, "h", 1) != 1)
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
  return mdbx_tst::xread(fd, &sink, 1) == 0 /* the EOF, not a byte */;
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

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::env_managed env_b(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  /* Both are open, no read transaction anywhere: the bytes are held by the
   * opens alone, the second hold being an idempotent self-replace under the
   * classic F_SETLK. */

  ASSERT_NO_THROW(env_a.close());

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env_b.close(); }); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }

  const int verdict = waited_exit_code(child);
  if (verdict >= 10)
    ADD_FAILURE() << "the prober itself failed, code " << verdict;
  else
    EXPECT_EQ(verdict, 0)
        << "the live sibling's byte did not survive the sibling-env close (the restore in lck_destroy())";
}

TEST(ut_lck_livepid_legacy, byte_is_back_before_the_operational_restore_waits) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::env_managed env_b(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  mdbx_tst::pipes_guard<3> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&go)[2] = pipes.ends[0] /* the parent starts the prober, then closes it to stop the prober */;
  int (&arm)[2] = pipes.ends[1] /* the parent tells the contender to take the operational byte */;
  int (&report)[2] = pipes.ends[2] /* the contender reports "holding" */;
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
    mdbx_tst::drop_fd(go[1]);
    mdbx_tst::drop_fd(arm[0]);
    mdbx_tst::drop_fd(arm[1]);
    mdbx_tst::drop_fd(report[0]);
    mdbx_tst::drop_fd(report[1]);
    mdbx_tst_rc_of([&] { env_b.close(); }); /* the inherited (atfork-drowned) handles: free them */
    mdbx_tst_rc_of([&] { env_a.close(); });
    _exit(prober_child(self, go[0]));
  }
  const pid_t contender = fork();
  ASSERT_GE(contender, 0) << "fork() failed";
  if (contender == 0) {
    mdbx_tst::drop_fd(go[0]);
    mdbx_tst::drop_fd(go[1]);
    mdbx_tst::drop_fd(arm[1]);
    mdbx_tst::drop_fd(report[0]);
    mdbx_tst_rc_of([&] { env_b.close(); }); /* the inherited (atfork-drowned) handles: free them */
    mdbx_tst_rc_of([&] { env_a.close(); });
    _exit(contender_child(arm[0], report[1]));
  }
  /* The parent keeps the opposite ends of the pipes it talks through. */
  mdbx_tst::drop_fd(go[0]);
  mdbx_tst::drop_fd(arm[0]);
  mdbx_tst::drop_fd(report[1]);

  /* The operational byte is given away for the choreography: a fresh opener
   * can hold it exclusively only once this process's hold of it is gone,
   * which in the real world happens inside the close itself. The descriptor
   * stays open to the end of the test: its close would drop the process's
   * locks on the file again, with nothing to take them back. */
  const mdbx_tst::fd_guard raw(open(kLck, O_RDWR));
  ASSERT_GE(raw.fd, 0) << "open() of the lck-file failed, errno " << errno;
  struct flock unlock;
  memset(&unlock, 0, sizeof(unlock));
  unlock.l_type = F_UNLCK;
  unlock.l_whence = SEEK_SET;
  unlock.l_start = 0;
  unlock.l_len = 1;
  ASSERT_EQ(fcntl(raw.fd, F_SETLK, &unlock), 0) << "fcntl(F_UNLCK) failed, errno " << errno;

  EXPECT_EQ(mdbx_tst::xwrite(arm[1], "a", 1), 1);
  EXPECT_EQ(read_byte_within(report[0], handshake_ms()), 'h') << "the contender did not get the operational byte";
  EXPECT_EQ(mdbx_tst::xwrite(go[1], "g", 1), 1);

  /* The close drops the process's locks on the lck-file; the operational
   * restore of lck_destroy() then waits for the contender's exclusive byte,
   * and the prober watches the liveness byte meanwhile. */
  const auto close_begin = std::chrono::steady_clock::now();
  ASSERT_NO_THROW(env_a.close());
  const auto close_micros =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - close_begin).count();
  mdbx_tst::drop_fd(go[1]) /* the prober's samples now span the hold */;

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
  EXPECT_NO_THROW(env_b.close());
}

/// The cleaner of the readers: another process that works with the database
/// and looks for dead readers while the byte of `pid` is absent in one of the
/// files. The exit code is the number of the dead ones, 9 when the byte is in
/// its place, or 10+ on a failure.
static int cleaner_child(const char *const file_without_byte, const pid_t pid, const int report_fd, const int go_fd) {
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    return 12;
  int dead = 0, code = 13;
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR | MDBX_ACCEDE, 0644) == MDBX_SUCCESS &&
      mdbx_tst::xwrite(report_fd, "r", 1) == 1 && read_byte_within(go_fd, handshake_ms()) == 'g') {
    code = probe_child(file_without_byte, pid);
    if (code == 0)
      code = 9;
    else if (code == 1) {
      const int rc = mdbx_reader_check(env, &dead);
      code = (rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE) ? std::min(dead, 8) : 14;
    }
  }
  mdbx_env_close(env);
  return code;
}

TEST(ut_lck_livepid_legacy, live_reader_is_known_without_the_byte) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  for (const char *const file : {kLck, kDb}) {
    SCOPED_TRACE(std::string("the byte is absent in ").append(file));
    mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
    mdbx_tst::pipes_guard<2> pipes;
    ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
    int (&report)[2] = pipes.ends[0] /* the cleaner has opened the database */;
    int (&go)[2] = pipes.ends[1] /* the byte is absent, the cleaner may look */;

    const pid_t self = getpid();
    const pid_t cleaner = fork();
    ASSERT_GE(cleaner, 0) << "fork() failed";
    if (cleaner == 0) {
      mdbx_tst::drop_fd(report[0]);
      mdbx_tst::drop_fd(go[1]);
      mdbx_tst_rc_of([&] { env.close(); }) /* the inherited (atfork-drowned) handle: free it */;
      _exit(cleaner_child(file, self, report[1], go[0]));
    }
    mdbx_tst::drop_fd(report[1]);
    mdbx_tst::drop_fd(go[0]);
    EXPECT_EQ(read_byte_within(report[0], handshake_ms()), 'r') << "the cleaner has not opened the database";

    mdbx::txn_managed reader;
    EXPECT_NO_THROW(reader = env.start_read());
    /* the close drops the locks of the process, as the one of a sibling does until the restore */
    int raw = open(file, O_RDWR);
    EXPECT_GE(raw, 0) << "open() failed, errno " << errno;
    mdbx_tst::drop_fd(raw);
    EXPECT_EQ(mdbx_tst::xwrite(go[1], "g", 1), 1);
    EXPECT_EQ(waited_exit_code(cleaner), 0) << "the live reader is thrown out of the table";
    EXPECT_NO_THROW(reader.abort());
  }
}

/// A process that opens the database for reading, begins a transaction and
/// waits to be killed with it.
static void doomed_reader(const int report_fd) {
  MDBX_env *env = nullptr;
  MDBX_txn *txn = nullptr;
  if (mdbx_env_create(&env) == MDBX_SUCCESS &&
      mdbx_env_open(env, kDb, MDBX_NOSUBDIR | MDBX_RDONLY, 0) == MDBX_SUCCESS &&
      mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) == MDBX_SUCCESS && mdbx_tst::xwrite(report_fd, "r", 1) == 1)
    std::this_thread::sleep_for(std::chrono::milliseconds(handshake_ms()));
  _exit(1);
}

/// Locks the whole data file for reading, as an environment without a lock file does.
static void lckless_reader(const int report_fd, const int go_fd) {
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = F_RDLCK;
  lock.l_whence = SEEK_SET;
  const int fd = open(kDb, O_RDONLY);
  if (fd >= 0 && fcntl(fd, F_SETLK, &lock) == 0 && mdbx_tst::xwrite(report_fd, "l", 1) == 1)
    _exit(read_byte_within(go_fd, handshake_ms()) == 'g' ? 0 : 2);
  _exit(1);
}

TEST(ut_lck_livepid_legacy, dead_reader_is_cleaned_beside_a_lckless_one) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                    mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false)
      .close();

  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&report)[2] = pipes.ends[0], (&go)[2] = pipes.ends[1];
  mdbx::env_managed env(kDb, mdbx::operate_parameters().readonly(), false);

  const pid_t dead = fork();
  ASSERT_GE(dead, 0) << "fork() failed";
  if (dead == 0) {
    mdbx_tst_rc_of([&] { env.close(); }) /* the inherited (atfork-drowned) handle: free it */;
    doomed_reader(report[1]);
  }
  {
    const mdbx_tst::child_guard killer(dead) /* the end of the scope is the death in the middle of the transaction */;
    ASSERT_EQ(read_byte_within(report[0], handshake_ms()), 'r') << "the reader has not begun its transaction";
  }

  const pid_t lckless = fork();
  ASSERT_GE(lckless, 0) << "fork() failed";
  if (lckless == 0) {
    mdbx_tst_rc_of([&] { env.close(); });
    lckless_reader(report[1], go[0]);
  }
  mdbx_tst::child_guard lckless_reaper(lckless);
  ASSERT_EQ(read_byte_within(report[0], handshake_ms()), 'l') << "the data file is not locked";

  EXPECT_EQ(mdbx_tst_lck_livepid_check(env.handle(), (uint32_t)getpid()), MDBX_RESULT_FALSE)
      << "the own pid is taken for the one of another process: the FUTEX flavor would leave the leftovers of the dead "
         "owner of this pid in place at the open";
  int cleaned = 0;
  const int rc = mdbx_reader_check(env.handle(), &cleaned);
  EXPECT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE) << mdbx_strerror(rc);
  EXPECT_EQ(cleaned, 1) << "the dead reader stays in the table";
  EXPECT_EQ(mdbx_tst::xwrite(go[1], "g", 1), 1);
  lckless_reaper.release();
  EXPECT_EQ(waited_exit_code(lckless), 0);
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

  /* The holder's environment and its write transaction stay raw with no
   * owner: on the defect path below (the sibling takes the lock) they are
   * left open on purpose, and a handle left open on purpose has no managed
   * counterpart. On the paths the test takes they are closed below; a
   * failed check in between leaves them open until the process ends. */
  MDBX_env *first = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&first));
  /* The sibling below opens lazy_weak_tail, so the region's stored envmode
   * must carry the same SAFE_NOSYNC mode: a durability-flags difference
   * between the envmode and an opener's request is refused with
   * MDBX_INCOMPATIBLE (env_rigorous_envmode_diff(), the mdbx_env_open()
   * contract), and the refusal would end the sibling's open after the heal
   * it drives, before the word checks below. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(first, kDb, MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, 0644));

  /* The first environment holds the write lock: its word is the generation of
   * this process, the stamp every environment of the process carries. */
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(first, nullptr, MDBX_TXN_READWRITE, &txn));
  uint64_t holder = 0;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(first, &holder, sizeof(holder)), (ptrdiff_t)sizeof(holder));
  ASSERT_NE(holder, UINT64_C(0));

  /* The second environment opens while the first one holds: its heal reads
   * the words, and the generation of its own process is no leftover. */
  mdbx::env_managed second(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  uint64_t word = UINT64_C(0xDEADBEEF) /* anything but a healed zero */;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(second.handle(), &word, sizeof(word)), (ptrdiff_t)sizeof(word));
  EXPECT_EQ(word, holder) << "the open of the sibling environment healed the word of the live holder";

  /* The sibling sees the word as the generation of its own process: its
   * try-lock answers MDBX_BUSY at once, never a takeover. */
  mdbx::txn_managed probe;
  const int try_rc = mdbx_tst_rc_of([&] { probe = second.start_write(true); });
  if (try_rc != MDBX_BUSY) {
    if (!probe) {
      /* nothing was taken: the holder ends in the ordinary way, as the owners it had would end it */
      mdbx_txn_abort(txn);
      mdbx_env_close(first);
    }
    /* The robbed holder (the defect: the sibling took the lock) is left as it is, transaction and environment: its
     * unlock would come after the sibling's own, on a word that is no longer ours - and a failed unlock is a panic. */
    FAIL() << "the sibling environment's try-lock answered " << try_rc << " instead of MDBX_BUSY"
           << (probe ? ": it took the lock the first one holds" : "");
  }
  ASSERT_EQ(probe.handle(), nullptr);

  /* The holder's commit releases the word, and the sibling takes it in the
   * ordinary way. */
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  {
    probe = second.start_write();
    ASSERT_NO_THROW(probe.abort());
  }

  ASSERT_NO_THROW(second.close());
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close(first));
}

/* The thread that holds the write lock by one environment comes for it by
 * another one of the same process. The mutex carries the id of this very
 * thread, exactly as a leftover does when the id of its dead owner has come to
 * the thread, and the POSIX-2001 flavor takes such a leftover at once. Red when
 * the thread robs itself: there would be two writers. */
TEST(ut_lck_livepid_legacy, lock_held_by_a_sibling_is_not_taken) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::env_managed env_b(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed holder = env_a.start_write(), robber;
  const int refusal = mdbx_tst_rc_of([&] { robber = env_b.start_write(true); });
  EXPECT_TRUE(refusal == MDBX_BUSY || refusal == EDEADLK) << mdbx_strerror(refusal);
  const int locking = mdbx_tst_config_locking_scheme();
  if (locking == MDBX_TST_LOCKING_POSIX2001 || locking == MDBX_TST_LOCKING_POSIX2008) {
    /* the other flavors do not know who holds the lock, and wait for themselves */
    EXPECT_EQ(mdbx_tst_rc_of([&] { robber = env_b.start_write(); }), EDEADLK);
  }
  if (robber) {
    EXPECT_NO_THROW(robber.abort());
  }
  EXPECT_NO_THROW(holder.commit());
  EXPECT_NO_THROW(robber = env_b.start_write());
  EXPECT_NO_THROW(robber.abort());
}

/* The failing-open path of the same per-process drop: the failure branch of the
 * identity query of the just-opened lck descriptor
 * (`@anchor:lck-setup-fileid-failure-restore`) closes the fresh descriptor and,
 * before the fix, leaves the live sibling without its byte - from that moment
 * only the byte of the data file tells that the process is alive.
 * The query failure is rare in nature (a fstat on an open descriptor) and is
 * forced by the probe-bus fault site: the case needs the probe-bus compiled in
 * (MDBX_PROBES=ON at configure time, the registration's per-target define for
 * probe-ctl.h++) together with its runtime activation (`MDBX_PROBES=1`,
 * exported by the unit's ENVIRONMENT property - without it the control bus
 * refuses every request and the arming would fail loudly), and self-skips
 * without the compile-time probes. The data-file half of the scenario is
 * outside the probe's reach (probe_by_fd() reads the lck-file only) and is
 * tracked in https://github.com/Mithril-mine/libmdbx-devel/issues/869. */
TEST(ut_lck_livepid_legacy, byte_survives_the_fileid_failure_close) {
#if defined(MDBX_PROBES)
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  mdbx_tst::arm_fault("lck_setup_fileid_err", MDBX_EIO);
  const mdbx_tst::faults_guard faults({"lck_setup_fileid_err"});

  /* The second open of the same database passes the neighbors-check (the
   * legacy mode allows it), opens its own lck descriptor, and its identity
   * query is forced to fail: the fresh descriptor is closed by the failure
   * branch, dropping the process's classic locks on the file. */
  MDBX_env *env_b = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env_b));
  EXPECT_EQ(MDBX_EIO, mdbx_env_open(env_b, kDb, MDBX_NOSUBDIR, 0644))
      << "the injected identity-query failure did not reach the open";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env_b));

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env_a.close(); }); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }

  const int verdict = waited_exit_code(child);
  if (verdict >= 10)
    ADD_FAILURE() << "the prober itself failed, code " << verdict;
  else
    EXPECT_EQ(verdict, 0)
        << "the live sibling's byte did not survive the failing open's close of the fresh lck descriptor "
           "(the restore in lck_setup())";
#else
  GTEST_SKIP() << "probe-bus is disabled (build without MDBX_PROBES=ON): "
                  "the identity-query failure cannot be injected";
#endif /* MDBX_PROBES */
}

/* The delete path (`@anchor:env-delete-lck-close-restore`). Under the classic
 * locks the delete's own whole-file lock is a self-replace (the per-process
 * rule), so the lock cannot see an environment of this process: the deletion
 * looks it up and answers MDBX_BUSY instead of removing the files under it -
 * what the per-descriptor locks and Windows answer by the conflict of the
 * lock itself. The lookup runs before any descriptor of the lck-file is
 * opened, for the close of one drops the process's classic locks on the
 * file: the refused call opens none, and the sibling's byte is intact when
 * it returns. */
TEST(ut_lck_livepid_legacy, delete_refuses_while_the_sibling_is_open) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  /* Both modes above the unconditional one answer MDBX_BUSY at once, and the
   * files stay. */
  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_WAIT_FOR_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the refused delete removed the data file";
  ASSERT_EQ(0, access(kLck, F_OK)) << "the refused delete removed the lock file";

  /* A prober of another process reads the sibling's byte through the name
   * that still exists. */
  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env_a.close(); }); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }
  const int verdict = waited_exit_code(child);
  if (verdict >= 10)
    ADD_FAILURE() << "the prober itself failed, code " << verdict;
  else
    EXPECT_EQ(verdict, 0) << "the live sibling's byte did not survive the refused delete";

  /* The sibling is none the worse: it takes the write lock and gives it back. */
  {
    mdbx::txn_managed txn = env_a.start_write();
    EXPECT_TRUE(txn);
    ASSERT_NO_THROW(txn.abort());
  }

  /* With the environment closed, the same call deletes the environment. */
  ASSERT_NO_THROW(env_a.close());
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  EXPECT_NE(0, access(kDb, F_OK)) << "the data file survived the delete";
}

/* The lookup keys on the identity of the lck-file, and a failed query of it
 * fails the deletion: nothing is found out about the siblings, so nothing may
 * be removed. With the query forced to fail (the probe-bus fault site at the
 * delete's pathname stat) both modes answer the query's error at once and the
 * files stay; the live sibling is untouched, for the refused call opens no
 * descriptor. The site's hits prove the queries fired, the answers prove the
 * injection: with a moved or renamed site the case would answer MDBX_BUSY
 * instead. The case needs the probe-bus compiled in and self-skips without
 * it. */
TEST(ut_lck_livepid_legacy, delete_refuses_on_the_identity_query_failure) {
#if defined(MDBX_PROBES)
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  mdbx_tst::arm_fault("lck_delete_fileid_err", MDBX_EIO);
  const mdbx_tst::faults_guard faults({"lck_delete_fileid_err"});
  const size_t hits_before = mdbx_tst::site_hits("lck_delete_fileid_err");

  /* Both modes above the unconditional one answer the query's error at once,
   * and the files stay. */
  EXPECT_EQ(MDBX_EIO, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  EXPECT_EQ(MDBX_EIO, mdbx_env_delete(kDb, MDBX_ENV_WAIT_FOR_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the refused delete removed the data file";
  ASSERT_EQ(0, access(kLck, F_OK)) << "the refused delete removed the lock file";
  /* One query per call, each answered by its own injection. */
  EXPECT_EQ(2u, mdbx_tst::site_hits("lck_delete_fileid_err") - hits_before)
      << "the identity query did not fail by the injection";

  /* A prober of another process reads the sibling's byte through the name
   * that still exists. */
  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env_a.close(); }); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }
  const int verdict = waited_exit_code(child);
  if (verdict >= 10)
    ADD_FAILURE() << "the prober itself failed, code " << verdict;
  else
    EXPECT_EQ(verdict, 0) << "the live sibling's byte did not survive the refused delete";
#else
  GTEST_SKIP() << "probe-bus is disabled (build without MDBX_PROBES=ON): "
                  "the delete's identity-query failure cannot be injected";
#endif /* MDBX_PROBES */
}

/* The race window of the lookup: the stat saw the lck-file absent, and the
 * file is there by the open - a sibling of this process creating it in that
 * window. The refusal then keys on the descriptor's query: the injected
 * absence of the stat drops the identity it wrote, the deletion opens the
 * descriptor, takes the identity from it, re-checks the refusal and answers
 * MDBX_BUSY, and the close of the refused deletion's own descriptor restores
 * the sibling's byte it dropped. The descriptor's query is armed with zero to
 * count its fires without injecting; the stat's one injects ENOENT. Both
 * deletions answer MDBX_BUSY at once, the files stay, and the sibling's byte
 * is intact when they return. The failure of the descriptor's query itself
 * is pinned in the second phase: with the stat's absence still injected and
 * the descriptor's query armed with the injected error, both modes answer
 * the query's error and the files stay - the residual of
 * https://github.com/Mithril-mine/libmdbx-devel/issues/869 pinned as the
 * answer it is, the byte not asserted there. The case needs the probe-bus
 * compiled in and self-skips without it. */
TEST(ut_lck_livepid_legacy, delete_refuses_after_the_absent_stat) {
#if defined(MDBX_PROBES)
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  mdbx::env_managed env_a(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  mdbx_tst::arm_fault("lck_delete_fileid_err", ENOENT);
  mdbx_tst::arm_fault("lck_delete_fileid_fd_err", 0);
  const mdbx_tst::faults_guard faults({"lck_delete_fileid_err", "lck_delete_fileid_fd_err"});
  const size_t stat_before = mdbx_tst::site_hits("lck_delete_fileid_err");
  const size_t fd_before = mdbx_tst::site_hits("lck_delete_fileid_fd_err");

  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_WAIT_FOR_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the refused delete removed the data file";
  ASSERT_EQ(0, access(kLck, F_OK)) << "the refused delete removed the lock file";
  EXPECT_EQ(2u, mdbx_tst::site_hits("lck_delete_fileid_err") - stat_before)
      << "the stat's absence was not injected twice";
  EXPECT_EQ(2u, mdbx_tst::site_hits("lck_delete_fileid_fd_err") - fd_before)
      << "the descriptor's query of the window did not run - the refusal keyed the stale way";

  /* A prober of another process reads the sibling's byte through the name
   * that still exists. */
  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env_a.close(); }); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }
  const int verdict = waited_exit_code(child);
  if (verdict >= 10)
    ADD_FAILURE() << "the prober itself failed, code " << verdict;
  else
    EXPECT_EQ(verdict, 0) << "the live sibling's byte did not survive the refused delete";

  /* The second phase: the descriptor's query failing itself. The refusals
   * answer its error at once, the files stay; the close drops the sibling's
   * byte with no key to take it back - the residual named above, asserted
   * neither here nor anywhere. */
  mdbx_tst::arm_fault("lck_delete_fileid_fd_err", MDBX_EIO);
  const size_t stat_mid = mdbx_tst::site_hits("lck_delete_fileid_err");
  const size_t fd_mid = mdbx_tst::site_hits("lck_delete_fileid_fd_err");

  EXPECT_EQ(MDBX_EIO, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  EXPECT_EQ(MDBX_EIO, mdbx_env_delete(kDb, MDBX_ENV_WAIT_FOR_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the refused delete removed the data file";
  ASSERT_EQ(0, access(kLck, F_OK)) << "the refused delete removed the lock file";
  EXPECT_EQ(2u, mdbx_tst::site_hits("lck_delete_fileid_err") - stat_mid) << "the stat's absence was not injected twice";
  EXPECT_EQ(2u, mdbx_tst::site_hits("lck_delete_fileid_fd_err") - fd_mid)
      << "the descriptor's query was not injected twice";
#else
  GTEST_SKIP() << "probe-bus is disabled (build without MDBX_PROBES=ON): "
                  "the race window of the lookup cannot be injected";
#endif /* MDBX_PROBES */
}
