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

/// The exit code of a forked child, harvested by the units that fork. POSIX
/// only - include it from the units that fork a child and wait for it.

#pragma once

#include <sys/types.h>
#include <sys/wait.h>

#include <cerrno>

/// \brief Waits for the child and returns its _exit() code, or -1 on any wait
///   error or abnormal termination (a signal, the child never exited).
/// The wait restarts on EINTR (tests/AGENTS.md, section 10): a
/// signal-interrupted waitpid() must not surface as a false test failure.
inline int waited_exit_code(const pid_t child) {
  int status = 0;
  pid_t got;
  do
    got = waitpid(child, &status, 0);
  while (got < 0 && errno == EINTR);
  if (got != child || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}
