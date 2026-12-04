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

/// The RAII guard of a test that talks to its children through pipes: SIGPIPE
/// is ignored for the span of the guard. POSIX only - include it from the
/// units that fork and command a child, and construct the guard before the
/// first command:
///
///     const sigpipe_guard sigpipe;
///     ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
///
/// A child that died early closes its end of the pipe, and the parent's next
/// command write raises SIGPIPE: with the default disposition that kills the
/// whole test binary - every test of it, with no message. With the signal
/// ignored the write reports EPIPE instead: a failure with the message of
/// its own assertion. The previous disposition is restored on every exit
/// path of the test.

#pragma once

#include <signal.h>

#include <cstring>

/// \brief SIGPIPE ignored for the span of a test that talks to its children
/// through pipes.
struct sigpipe_guard {
  struct sigaction saved /* declared first: filled before `armed` is tested */;
  const bool armed;
  static bool ignore(struct sigaction &previous) {
    struct sigaction ign;
    memset(&ign, 0, sizeof(ign));
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    return sigaction(SIGPIPE, &ign, &previous) == 0;
  }
  sigpipe_guard() : armed(ignore(saved)) {}
  sigpipe_guard(const sigpipe_guard &) = delete;
  ~sigpipe_guard() {
    if (armed)
      sigaction(SIGPIPE, &saved, nullptr);
  }
};
