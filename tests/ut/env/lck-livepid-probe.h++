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

/// The fork()-child-side helper of the lck-livepid unit: a raw probe of the
/// process-liveness byte.

#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstring>

namespace {

/// The same query through a descriptor the caller holds already: the probe of
/// an lck-file whose name is gone (mdbx_env_delete() removes it), reachable
/// only through a descriptor opened before the removal.
int probe_by_fd(const int fd, const pid_t pid) {
  struct flock probe;
  memset(&probe, 0, sizeof(probe));
  probe.l_type = F_WRLCK;
  probe.l_whence = SEEK_SET;
  probe.l_start = (off_t)pid;
  probe.l_len = 1;
  const int rc = fcntl(fd, F_GETLK, &probe);
  if (rc != 0)
    return 11;
  return (probe.l_type == F_UNLCK) ? 1 : 0;
}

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
  const int verdict = probe_by_fd(fd, pid);
  close(fd);
  return verdict;
}

} // namespace
