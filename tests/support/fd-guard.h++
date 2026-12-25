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

/// The descriptors of a test's choreography with its children: the RAII owner
/// of one descriptor, the pipes a test commands a child through, and the I/O
/// through them. POSIX only - include it from the units that use descriptors
/// of their own:
///
///     mdbx_tst::pipes_guard<2> pipes;
///     ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
///     int (&to_child)[2] = pipes.ends[0], (&to_parent)[2] = pipes.ends[1];
///
/// Every end that is not given away or dropped is closed on any exit path of
/// the test. An end the test gives to a child, or closes itself, is dropped
/// by drop_fd() - the owner closes each descriptor once. The code of a path
/// that ends in _exit() or exec() closes by hand: no destructor runs there.
/// The bytes through the descriptors go by xwrite() and xread(): one call,
/// restarted when a signal interrupts it (tests/AGENTS.md,
/// `@anchor:tests-agents-md-determinism`) - a message no longer than PIPE_BUF
/// is written by one call. The dup2() of the
/// child-side rewiring goes by xdup2() on the same terms.

#pragma once

#include <cerrno>
#include <cstddef>
#include <unistd.h>

namespace mdbx_tst {

/// \brief Closes the descriptor when it is one, and forgets it.
inline void drop_fd(int &fd) {
  if (fd >= 0) {
    close(fd);
    fd = -1;
  }
}

/// \brief One write() through the descriptor, restarted when a signal
///   interrupts it (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`):
///   the result of the call, -1
///   on an error - a partial write is the caller's to see.
inline ssize_t xwrite(const int fd, const void *const buf, const size_t len) {
  ssize_t n;
  do
    n = ::write(fd, buf, len);
  while (n < 0 && errno == EINTR);
  return n;
}

/// \brief One read() through the descriptor, restarted when a signal
///   interrupts it (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`):
///   the bytes read, 0 at the
///   end of the file, -1 on an error.
inline ssize_t xread(const int fd, void *const buf, const size_t len) {
  ssize_t n;
  do
    n = ::read(fd, buf, len);
  while (n < 0 && errno == EINTR);
  return n;
}

/// \brief One dup2(), restarted when a signal interrupts it (tests/AGENTS.md,
///   section 10): the result of the call - the caller decides what a failure
///   means, as with xwrite()/xread().
inline int xdup2(const int oldfd, const int newfd) {
  int rc;
  do
    rc = ::dup2(oldfd, newfd);
  while (rc < 0 && errno == EINTR);
  return rc;
}

/// \brief The RAII owner of one descriptor: closed on every exit path of the
///   scope; a negative value is "none".
struct fd_guard {
  int fd;
  explicit fd_guard(int fd = -1) : fd(fd) {}
  fd_guard(const fd_guard &) = delete;
  fd_guard &operator=(const fd_guard &) = delete;
  ~fd_guard() { drop_fd(fd); }
};

/// \brief The RAII owner of N pipes: every end not given away or dropped is
///   closed on any exit path of the scope.
template <unsigned N> struct pipes_guard {
  int ends[N][2] /* [pipe][end]: 0 reads, 1 writes */;
  pipes_guard() {
    for (auto &pair : ends)
      pair[0] = pair[1] = -1;
  }
  pipes_guard(const pipes_guard &) = delete;
  pipes_guard &operator=(const pipes_guard &) = delete;
  ~pipes_guard() {
    for (auto &pair : ends) {
      drop_fd(pair[0]);
      drop_fd(pair[1]);
    }
  }
  /// \brief Makes the pipes; false when one fails - the pipes made by then
  ///   are closed by the destructor.
  bool make() {
    for (auto &pair : ends) {
      pair[0] = pair[1] = -1 /* pipe() leaves them unspecified when it fails */;
      if (::pipe(pair) != 0)
        return false;
    }
    return true;
  }
};

} // namespace mdbx_tst
