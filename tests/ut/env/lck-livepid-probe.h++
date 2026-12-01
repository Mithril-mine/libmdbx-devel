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

/// The fork()-child-side helpers of the lck-livepid unit: a raw probe of the
/// process-liveness byte and the child's exit-code harvesting.

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace {

/// The child-side probe: a classic F_GETLK query of the byte at the given
/// pid's offset of the lck-file. The child holds no locks, so F_UNLCK
/// means nobody holds the byte, i.e. the pid reads as dead. Returns the
/// _exit() code: 0 = held (alive), 1 = free (dead), 10/11 = probe errors.
/// The path is a parameter, for the sibling unit's files must not collide
/// with this one's under a parallel ctest run.
int probe_child(const char *const lck_path, const pid_t pid) {
  const int fd = open(lck_path, O_RDONLY);
  if (fd < 0)
    return 10;
  struct flock probe;
  memset(&probe, 0, sizeof(probe));
  probe.l_type = F_WRLCK;
  probe.l_whence = SEEK_SET;
  probe.l_start = (off_t)pid;
  probe.l_len = 1;
  const int rc = fcntl(fd, F_GETLK, &probe);
  close(fd);
  if (rc != 0)
    return 11;
  return (probe.l_type == F_UNLCK) ? 1 : 0;
}

/// Waits for the child and returns its _exit() code, or -1 on any wait
/// error / abnormal termination (signals, the child never exited).
/// The wait restarts on EINTR (§10): a signal-interrupted waitpid() must
/// not surface as a false test failure.
int waited_exit_code(const pid_t child) {
  int status = 0;
  pid_t got;
  do
    got = waitpid(child, &status, 0);
  while (got < 0 && errno == EINTR);
  if (got != child || !WIFEXITED(status))
    return -1;
  return WEXITSTATUS(status);
}

} // namespace
