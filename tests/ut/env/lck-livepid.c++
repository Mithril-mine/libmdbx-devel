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

/// The process-liveness byte of the lock file (the one-byte F_WRLCK at the
/// offset of the owner's pid, taken by lck_livepid_set()) must be held from
/// the DB open on, decoupled from the reader registration. The tests pin:
///  - the open-time hold visible to a second process, with no read
///    transaction anywhere;
///  - the cross-process alive/dead verdicts of lck_livepid_check() against
///    a child that opens and then closes its own environment;
///  - the release at env close while the opener is still alive (the
///    explicit clear, not the kernel's death-release).
/// The first two fail on the pre-change code, where the byte was taken
/// lazily at the first reader registration (mvcc_bind_slot) and a
/// write-only opener read as dead while alive; the third pins the release
/// side of the same lifecycle. The sibling-close restore under the legacy
/// multi-open mode lives in the `lck-livepid-legacy` source, for it must
/// run in a process whose locking was chosen before any open.

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "lck-livepid-probe.h++"

#include <cerrno>
#include <cstdint>
#include <unistd.h>

namespace {

constexpr const char kDb[] = "test-lck-livepid.db";
constexpr const char kLck[] = "test-lck-livepid.db-lck";

/// The EINTR-restarting pipe I/O (tests/AGENTS.md,
/// `@anchor:tests-agents-md-determinism`): a signal-interrupted call must
/// not surface as a false test failure.
ssize_t xwrite(const int fd, const void *const buf, const size_t len) {
  ssize_t n;
  do
    n = write(fd, buf, len);
  while (n < 0 && errno == EINTR);
  return n;
}

ssize_t xread(const int fd, void *const buf, const size_t len) {
  ssize_t n;
  do
    n = read(fd, buf, len);
  while (n < 0 && errno == EINTR);
  return n;
}

} // namespace

TEST(ut_lck_livepid, byte_taken_at_open_without_read_txn) {
  const env_files_guard guard({kDb});

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* NO read transaction: the byte must be held by lck_init() alone. The
   * child frees the inherited (atfork-drowned) env handle, then opens the
   * lck-file directly and probes the parent's byte with a raw F_GETLK,
   * which sees both the classic and the OFD holds of other processes. */

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_tst_rc_of([&] { env.close(); }); /* the drowned handle: free, no byte is cleared */
    _exit(probe_child(kLck, self));
  }

  EXPECT_EQ(waited_exit_code(child), 0)
      << "the parent's liveness byte is not held after the DB open without a read transaction";
}

TEST(ut_lck_livepid, check_reports_alive_then_dead_cross_process) {
  const env_files_guard guard({kDb});

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* Two pipes: the child reports its pid, the parent acknowledges after
   * the alive-probe, so the probe is guaranteed to happen while the child
   * is alive and working with the DB. */
  int pid_pipe[2], ack_pipe[2];
  ASSERT_EQ(pipe(pid_pipe), 0) << "pipe() failed";
  ASSERT_EQ(pipe(ack_pipe), 0) << "pipe() failed";

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    /* a forked child must not throw: the inherited handle is freed through
     * mdbx_tst_rc_of, and the child's own environment below stays on the
     * C calls */
    /* The child opens its own environment (a fresh registration in the
     * child's process, no inherited-state reuse), reports its pid and
     * waits for the parent's ack before closing. Every failure path
     * closes what it has opened. */
    close(pid_pipe[0]);
    close(ack_pipe[1]);
    mdbx_tst_rc_of([&] { env.close(); }); /* the inherited (atfork-drowned) handle: free it */
    MDBX_env *child_env = nullptr;
    if (mdbx_env_create(&child_env) != MDBX_SUCCESS) {
      close(pid_pipe[1]);
      close(ack_pipe[0]);
      _exit(3);
    }
    if (mdbx_env_open(child_env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
      mdbx_env_close(child_env);
      close(pid_pipe[1]);
      close(ack_pipe[0]);
      _exit(3);
    }
    const uint32_t self = (uint32_t)getpid();
    if (xwrite(pid_pipe[1], &self, sizeof(self)) != (ssize_t)sizeof(self)) {
      mdbx_env_close(child_env);
      close(pid_pipe[1]);
      close(ack_pipe[0]);
      _exit(4);
    }
    char ack = 0;
    const bool acked = (xread(ack_pipe[0], &ack, 1) == 1);
    mdbx_env_close(child_env);
    close(pid_pipe[1]);
    close(ack_pipe[0]);
    _exit(acked ? 0 : 5);
  }

  close(pid_pipe[1]);
  close(ack_pipe[0]);

  uint32_t child_pid = 0;
  ASSERT_EQ(xread(pid_pipe[0], &child_pid, sizeof(child_pid)), (ssize_t)sizeof(child_pid))
      << "the child died before reporting its pid";

  EXPECT_EQ(mdbx_tst_lck_livepid_check(env.handle(), child_pid), MDBX_RESULT_TRUE)
      << "a live second-process opener of the DB is reported dead";

  const char ack = 1;
  ASSERT_EQ(xwrite(ack_pipe[1], &ack, 1), 1) << "the child is gone before the ack";
  EXPECT_EQ(waited_exit_code(child), 0) << "the child failed to close its environment";
  close(pid_pipe[0]);
  close(ack_pipe[1]);

  EXPECT_EQ(mdbx_tst_lck_livepid_check(env.handle(), child_pid), MDBX_RESULT_FALSE)
      << "the byte survives the opener's death";
}

TEST(ut_lck_livepid, byte_released_at_close_while_alive) {
  const env_files_guard guard({kDb});

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* Close while this process is still alive: the explicit clear of the
   * close path (not the kernel's death-release) must free the byte. */
  ASSERT_NO_THROW(env.close());

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0)
    _exit(probe_child(kLck, self));

  EXPECT_EQ(waited_exit_code(child), 1)
      << "the byte survives the env close while the opener is still alive (a leaked hold)";
}
