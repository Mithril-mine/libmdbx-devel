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

/// The wait for a forked child, harvested by the units that fork: its exit
/// code, or its whole status for a test that asks how the child died; and the
/// guard that kills and reaps a child the test did not wait for. POSIX only -
/// include it from the units that fork a child and wait for it.

#pragma once

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>

namespace mdbx_tst {

/// \brief Waits for the forked child and fills in its wait status, restarted
///   on EINTR (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`): false
///   when the wait failed for another reason - the status is not the child's
///   then.
inline bool waited_status(const pid_t child, int *status) {
  pid_t got;
  do
    got = waitpid(child, status, 0);
  while (got < 0 && errno == EINTR);
  return got == child;
}

/// \brief Waits for the forked child without blocking: one WNOHANG waitpid()
///   attempt, then the deadline check, then a short sleep - so the budget of
///   seconds (the caller scales it, tests/AGENTS.md, "Test timeouts") bounds
///   loop and a non-positive budget leaves exactly one attempt. True with
///   the wait status filled when the child exited within the budget, false
///   when it still hangs or the wait failed - the caller kills and reaps it
///   then. The budgeted form of waited_status(): an interrupted waitpid() is
///   restarted (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`). The
///   poll step is usec_poll
///   microseconds; a unit with its own calibrated step passes it.
inline bool waited_status_within(const pid_t child, int *status, const double seconds,
                                 const unsigned usec_poll = 1000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  for (;;) {
    const pid_t got = waitpid(child, status, WNOHANG);
    if (got == child)
      return true;
    if (got < 0 && errno != EINTR)
      return false;
    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    usleep(usec_poll);
  }
}

/// \brief Kills and reaps the forked child when the test leaves by an exit
///   path that did not wait for it; `release()` disarms the guard for a child
///   the test has waited for itself.
class child_guard {
  pid_t pid_;

public:
  explicit child_guard(pid_t pid) : pid_(pid) {}
  child_guard(const child_guard &) = delete;
  child_guard &operator=(const child_guard &) = delete;
  ~child_guard() {
    if (pid_ > 0) {
      kill(pid_, SIGKILL);
      int status = 0;
      waited_status(pid_, &status) /* the child is reaped; a wait that failed is not a destructor's to report */;
    }
  }
  void release() { pid_ = -1; }
};

} // namespace mdbx_tst

/// \brief Waits for the child and returns its _exit() code, or -1 on any wait
///   error or abnormal termination (a signal, the child never exited).
/// The wait restarts on EINTR (tests/AGENTS.md,
/// `@anchor:tests-agents-md-determinism`): a
/// signal-interrupted waitpid() must not surface as a false test failure.
/// A test that asks how the child died takes the status by
/// mdbx_tst::waited_status() instead.
inline int waited_exit_code(const pid_t child) {
  int status = 0;
  if (!mdbx_tst::waited_status(child, &status) || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}
