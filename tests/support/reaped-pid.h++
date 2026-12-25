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

/// The pid of a process dead for sure: a forked child that exits immediately
/// and is reaped (POSIX only, like exit-code.h++ whose reap it uses).
/// Includes "mdbx.h++" for the inherited handle's type.

#pragma once

#include <gtest/gtest.h>

#include "check.h++"
#include "exit-code.h++"
#include "mdbx.h++"

#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>

namespace mdbx_tst {

/// \brief The pid of a process dead for sure: a reaped child that has never
///   opened the database, so nobody holds its liveness byte. A planted word
///   naming it reads as a crashed holder's leftover. An environment open
///   before the fork leaves its inherited (atfork-drowned) handle in the
///   child - pass it to be freed there
///   (tests/AGENTS.md, `@anchor:tests-agents-md-root-cause`); a call
///   made before any environment is open passes nothing. A failed fork
///   reports through the test and answers zero - the pid is unusable then.
inline uint32_t reaped_foreign_pid(mdbx::env_managed *inherited = nullptr) {
  const pid_t gone = fork();
  EXPECT_GE(gone, 0) << "fork() failed";
  if (gone < 0)
    return 0 /* fork failed: the pid is unusable */;
  if (gone == 0) {
    /* the child: the inherited (atfork-drowned) handle is freed here - a
     * site that cannot own a managed object keeps the raw C calls */
    if (inherited)
      mdbx_tst_rc_of([inherited] { inherited->close(); });
    _exit(0) /* the child: reaped by the caller, nothing of its own to clean */;
  }
  EXPECT_EQ(waited_exit_code(gone), 0);
  return static_cast<uint32_t>(gone);
}

} // namespace mdbx_tst
