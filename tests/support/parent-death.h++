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

/// The parent-death arming primitive of the suite, shared by the framework
/// (tests/framework/fork.c++, osal-unix.c++, the former home of the helper
/// tests/framework/utils.h++) and by the regression unit of the cascade
/// (`parent-death-cascade`, tests/ut/api/) - the single copy, so the unit
/// exercises the same code the framework runs. The invariant it implements is
/// the framework's parent-death cascade: tests/AGENTS.md,
/// `@anchor:framework-parent-death-cascade`. POSIX only - include it from the
/// units that fork; on Windows it carries nothing (the framework's Windows
/// cascade is the actors' job of osal-windows.c++).

#pragma once

#if !defined(_WIN32) && !defined(_WIN64)

#include "../../mdbx.h"

#include <signal.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__linux__) || defined(__gnu_linux__)
#include <sys/prctl.h>
#endif /* Linux */

#include <cstdlib>

/* Die with the parent: the fork clears PR_SET_PDEATHSIG, so every fork child
 * of the framework arms its own here at its start and probes the forker's
 * liveness; the fork.c++ run() entry folds onto this helper too, arming the
 * forking process before its own forks - no fork window precedes the call
 * there, so the probe is trivially true and the checked prctl is what the
 * fold shares. An overlord's death that runs no framework code - the
 * lifetime-budget SIGKILL of tool_runner::run()
 * (tests/ut/issues/tool_runner.h++) and the ctest hard TIMEOUT - kills the
 * overlord alone, and the actor sits in a process group of its own
 * (osal-unix.c++, osal_actor_start), so no external group kill and no handler
 * of its own save it: a hung actor survives holding the database files and
 * poisons the hygiene scan (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1249, the POSIX mirror
 * of the Windows job object of osal-windows.c++). The signal fires on the
 * direct parent's death, so the fork chain covers transitively per-link: the
 * deep fork children of the fork.* workloads arm their own the same way.
 * SIGKILL, not the graceful INT/TERM the killall starts with: the budget kill
 * fires exactly on a hung run, whose actors never reach the op boundary a
 * TERM drain waits for (the fork.c++ precedent); the semaphore-set drowning
 * of the graceful drain is foregone on the killall's final SIGKILL phase
 * anyway, and an external kill takes the overlord's
 * atexit(reclaim_semaphore_sets) with it
 * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/693).
 * The prctl answer is checked: a refusal (say, a seccomp-filtered
 * environment) would void the cure silently - a fork child is armed
 * before any framework stdout/stdio state is established for it (the
 * inherited streams are the forker's; the child's own logging starts at
 * the reset_for_child() right after the arming), so the refusal is
 * emitted without stdio or allocation - a fixed literal to stderr via a
 * bare async-signal-safe write(), then _exit(EXIT_FAILURE) loudly fails
 * the run. The run-entry caller has the full framework logging at hand
 * and folds onto the same shape for uniformity. The liveness probe
 * covers the fork-to-prctl race: a parent that died
 * first can never fire the signal, and the orphan _exits(EXIT_SUCCESS) -
 * nothing failed and the code is unobservable, for the mismatch means the
 * parent is dead. Only Linux carries the signal facility; elsewhere the
 * probe answers at its arming-moment check alone - a parent's death after
 * it stays uncovered, a declared residual, the same as before the cure. */
static inline void arm_parent_death_signal(const mdbx_pid_t expected_parent) {
#if defined(__linux__) || defined(__gnu_linux__)
  if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
    static const char msg[] = "test framework: prctl(PR_SET_PDEATHSIG) failed - the parent-death cure is void\n";
    (void)!write(STDERR_FILENO, msg, sizeof(msg) - 1);
    _exit(EXIT_FAILURE);
  }
#endif /* Linux */
  if (getppid() != expected_parent)
    _exit(EXIT_SUCCESS);
}

#endif /* Windows */
