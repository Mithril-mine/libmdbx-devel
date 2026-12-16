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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/child-log.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"
#include "tool_runner.h++"

#include <cstdio>
#include <string>
#include <vector>

// Issue https://github.com/Mithril-mine/libmdbx-devel/issues/970: the Win32
// leg of tool_runner::run() must answer its own fallible Win32 calls.
//
//  1. failed_capture_open_answers_255: CreateFileA() answers a refusal with
//     INVALID_HANDLE_VALUE (never nullptr - a null here means "no
//     redirection"), so a redirect file that cannot be opened (its directory
//     does not exist) must fail the run before the spawn: run() answers
//     exactly 255 - its spawn/wait failure code - and the child never
//     starts. The child's obligatory artifact, the database its `--append`
//     scenario must leave at a normal run, stays absent. All three redirect
//     legs are driven: stdout_file, stderr_file and stdin_file in a
//     nonexistent directory.
//
//  2. capture_run_control: the same child with one capture file serving
//     both its stdout and stderr (the actor-prng-seed-gh0658 shape: one
//     open serves both streams) answers the child's own code (0) and leaves
//     both the capture file and the child's database - the control that
//     stays green on the unfixed code; the shared capture carries the
//     child's stderr, so the excerpt a failure prints names the cause.
//
// The child is the scenario driver (mdbx_test, tool_runner::test_bin()) on
// the gh0658 shape. Windows-only: the refusal legs drive CreateFileA() of
// the Win32 leg; on POSIX the redirection opens ride the forked child and
// report through its exit code 126.

#if defined(_WIN32) || defined(_WIN64)

namespace {

/* The control child's lifetime budget in native seconds (tests/AGENTS.md,
 * "Test timeouts", the in-test budgets bullet: it goes through
 * mdbx_tst_scaled_wait_seconds() at the use site). At the bound
 * tool_runner::run() kills and reaps a hung child and answers -2 for it.
 * One bounded child stays far inside the unit's manifest entry
 * (tool-runner-win32-failures-gh0970=30 of tests/test-timeouts.cmake). */
constexpr unsigned kChildRunSeconds = 10;

/* The database the child must leave at a normal run: the artifact whose
 * absence in the refusal legs tells that the child never started. */
const char *const kChildDb = "issue-gh0970-child.db";

/* A directory that does not exist: CreateFileA() refuses a file inside it
 * with ERROR_PATH_NOT_FOUND, the issue's refusal shape. */
const char *const kNoSuchDir = "no-such-dir-gh0970";

bool file_exists(const char *path) {
  FILE *f = std::fopen(path, "rb");
  if (f == nullptr)
    return false;
  std::fclose(f);
  return true;
}

/* The harmless child: the scenario driver's single `--append` actor of the
 * gh0658 shape - it creates the database at `--pathname` and keeps it
 * (`--dont-cleanup-after`). `--console=no` keeps the notice log of
 * mdbx_test off the unit's console (actor-prng-seed-gh0658 does the same):
 * the child's output rides the capture file of the control leg alone, and
 * the file exists after the run whether or not the child writes into it. */
std::vector<std::string> child_command_line() {
  return {tool_runner::test_bin(),
          "--nops=64",
          "--prng-seed=3",
          "--repeat=1",
          "--dont-cleanup-after",
          "--loglevel=notice",
          "--console=no",
          "--pathname=" + std::string(kChildDb),
          "--append"};
}

} // namespace

TEST(tool_runner_win32_failures_gh0970, failed_capture_open_answers_255) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::vector<std::string> args = child_command_line();
  const std::string bad_stdout = std::string(kNoSuchDir) + "/capture.log";
  const std::string bad_stderr = std::string(kNoSuchDir) + "/error.log";
  const std::string bad_stdin = std::string(kNoSuchDir) + "/input.txt";

  /* Every refusal leg holds its own guard: the constructor deletes the
   * child's database and its lck before the leg, so an error or an accidental
   * spawn in one leg cannot pollute the EXPECT_FALSE of the following ones,
   * and the destructor cleans up on every exit path. */
  {
    /* The stdout leg: the capture file's directory does not exist, so the
     * CreateFileA(CREATE_ALWAYS) of the Win32 leg refuses. The run must answer
     * its spawn/wait failure code before the spawn, and the child's database
     * must stay absent. */
    const env_files_guard db_guard({kChildDb});
    const int rc_stdout = tool_runner::run(args, nullptr, bad_stdout.c_str());
    EXPECT_EQ(255, rc_stdout) << "a refused stdout capture must answer 255 before the spawn, got " << rc_stdout;
    EXPECT_FALSE(file_exists(kChildDb)) << "the child must not start when its stdout capture cannot be opened";
  }
  {
    /* The stderr leg: the same refusal through the error-stream redirect. */
    const env_files_guard db_guard({kChildDb});
    const int rc_stderr = tool_runner::run(args, nullptr, nullptr, bad_stderr.c_str());
    EXPECT_EQ(255, rc_stderr) << "a refused stderr capture must answer 255 before the spawn, got " << rc_stderr;
    EXPECT_FALSE(file_exists(kChildDb)) << "the child must not start when its stderr capture cannot be opened";
  }
  {
    /* The stdin leg: the same refusal through the input redirect. */
    const env_files_guard db_guard({kChildDb});
    const int rc_stdin = tool_runner::run(args, bad_stdin.c_str());
    EXPECT_EQ(255, rc_stdin) << "a refused stdin redirect must answer 255 before the spawn, got " << rc_stdin;
    EXPECT_FALSE(file_exists(kChildDb)) << "the child must not start when its stdin redirect cannot be opened";
  }
}

TEST(tool_runner_win32_failures_gh0970, capture_run_control) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard db_guard({kChildDb});
  /* The child's captured output (the tests/support/child-log.h++ bundle).
   * One file serves both streams, the actor-prng-seed-gh0658 shape: the
   * child's stderr rides the same capture, so the excerpt a failure prints
   * carries the cause. */
  const std::string capture = mdbx_tst::child_log_path();
  const mdbx_tst::child_log_guard capture_guard{capture};
  const std::vector<std::string> args = child_command_line();
  const int rc = tool_runner::run(args, nullptr, capture.c_str(), capture.c_str(),
                                  (int)mdbx_tst_scaled_wait_seconds(kChildRunSeconds));
  ASSERT_EQ(0, rc) << "mdbx_test exited " << rc << " (-2 means killed by the child lifetime budget); its output:\n"
                   << mdbx_tst::child_log_excerpt(capture.c_str());
  EXPECT_TRUE(file_exists(kChildDb)) << "the control child must leave its database at a normal run";
  EXPECT_TRUE(file_exists(capture.c_str())) << "the valid stdout capture must exist after a normal run";
}

#else
TEST(tool_runner_win32_failures_gh0970, windows_only) {
  MDBX_TST_TIMEOUT_SKIP();
  /* The refusal legs drive CreateFileA() of the Win32 leg, which does not
   * exist on POSIX: the redirection opens there ride the forked child. */
  GTEST_SKIP() << "the Win32 leg of tool_runner::run() executes in the Windows cells alone";
}
#endif /* Windows */
