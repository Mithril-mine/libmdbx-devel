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

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include "../../support/exit-code.h++"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#endif

namespace tool_runner {

/* Directory of the running test executable, so that sibling command-line
 * tools (mdbx_dump, mdbx_load, mdbx_stat) can be located without depending on
 * environment variables, which is unreliable on multi-config Windows builds. */
inline std::string executable_dir() {
#if defined(_WIN32)
  std::vector<char> buf(32768);
  const DWORD n = GetModuleFileNameA(nullptr, buf.data(), (DWORD)buf.size());
  if (n == 0 || n >= buf.size())
    return ".";
  std::string exe(buf.data(), n);
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buf(size);
  _NSGetExecutablePath(buf.data(), &size);
  std::string exe(buf.data(), size);
#else
  std::vector<char> buf(32768);
  const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size());
  if (n <= 0 || (size_t)n >= buf.size())
    return ".";
  std::string exe(buf.data(), (size_t)n);
#endif
  const size_t slash = exe.find_last_of("/\\");
  return slash == std::string::npos ? std::string(".") : exe.substr(0, slash);
}

/* Full path to a sibling tool (takes the .exe suffix into account on
 * Windows, where the platform-specific tools are installed next to the
 * test executables). */
inline std::string tool_path(const char *tool) {
  std::string path = executable_dir();
  path += '/';
  path += tool;
#if defined(_WIN32)
  path += ".exe";
#endif
  return path;
}

/* The binary of the test suite's driver (mdbx_test), overridable by the
 * MDBX_TEST_EXE environment variable for out-of-tree runs. */
inline std::string test_bin() {
  const char *via_env = std::getenv("MDBX_TEST_EXE");
  return (via_env && *via_env) ? std::string(via_env) : tool_path("mdbx_test");
}

/* Launch an external tool with an explicit argument vector, optionally
 * redirecting its standard streams to files. The shell is bypassed entirely
 * (fork+execvp on POSIX, CreateProcess on Windows), so command lines with
 * quoted paths behave identically on every platform — unlike std::system(),
 * whose cmd.exe quoting on Windows breaks commands like
 * `"C:\dir\tool.exe" -f "a" "b"`.
 *
 * budget_seconds bounds the wait for the child: 0 (the default) keeps the
 * legacy unbounded wait of the short-lived tools, a positive value kills a
 * child that still runs when the budget expires and makes run() return -2
 * for it - the kill answer, no exit-code query serves that leg. On Windows
 * the expiry kills and reaps with both answers checked, so -2 there answers
 * for a child known dead and reaped, and a refusal of the pair keeps the
 * spawn/wait failure 255 instead; on POSIX the kill goes out unchecked and
 * one reap attempt follows, its answer discarded too - the -2 there names
 * the kill, not a verified reap. A refused exit-code query of a child that
 * exited on its own (the Windows leg) keeps the spawn/wait failure 255 (the
 * child's own codes are 0..255, 255 stays the spawn/wait failure). A redirect
 * file that cannot be opened is answered before the spawn on Windows, with
 * the same 255; on POSIX the failed redirection open rides the forked child, which
 * exits 126 for it. The budget is the caller's: scale it through
 * mdbx_tst_scaled_wait_seconds() like any other in-test wait (tests/AGENTS.md,
 * "Test timeouts", the in-test budgets bullet), and give a child whose own
 * output is the diagnostics an output file - whatever was flushed before the
 * kill survives there, so a hang stays diagnosable.
 *
 * Passing the same file as both stdout_file and stderr_file is supported: it
 * is opened once and both streams share one write position, so their output
 * interleaves - two independent opens would carry independent offsets that
 * overwrite each other's bytes. */
inline int run(const std::vector<std::string> &args, const char *stdin_file = nullptr,
               const char *stdout_file = nullptr, const char *stderr_file = nullptr, int budget_seconds = 0) {
  std::vector<std::string> owned = args;
  std::vector<char *> argv;
  for (auto &a : owned)
    argv.push_back(&a[0]);
  argv.push_back(nullptr);

  /* The same file given for both streams (the common capture of a
   * diagnostic run): one open serves both - two independent opens would
   * carry independent write positions that overwrite each other's output. */
  const bool same_out_err = stdout_file && stderr_file && std::strcmp(stdout_file, stderr_file) == 0;

#if defined(_WIN32)
  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  sa.lpSecurityDescriptor = nullptr;

  HANDLE hIn = stdin_file ? CreateFileA(stdin_file, GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr)
                          : nullptr;
  const DWORD in_error = GetLastError();
  HANDLE hOut = stdout_file ? CreateFileA(stdout_file, GENERIC_WRITE, FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL, nullptr)
                            : nullptr;
  const DWORD out_error = GetLastError();
  HANDLE hErr = (stderr_file && !same_out_err) ? CreateFileA(stderr_file, GENERIC_WRITE, FILE_SHARE_WRITE, &sa,
                                                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)
                                               : nullptr;
  const DWORD err_error = GetLastError();

  /* A descriptor is "open" only when it is neither nullptr (no redirection
   * was requested) nor INVALID_HANDLE_VALUE (the open was refused): one
   * predicate serves the refusal check here and the tail's closes. */
  const auto opened_ok = [](HANDLE h) { return h != nullptr && h != INVALID_HANDLE_VALUE; };

  /* CreateFileA() answers a refusal with INVALID_HANDLE_VALUE, never with
   * nullptr - a null here means "no redirection" - and an unchecked
   * INVALID_HANDLE_VALUE would reach both the child's standard handles
   * (si.hStd*) and the CloseHandle() of the common tail: the caller would
   * get the generic 255 without a reason, or a child started with a broken
   * standard stream. So a refused open is answered before the spawn: one
   * line of diagnostics, the successfully opened descriptors closed (and
   * only them), the spawn/wait failure code returned. */
  const char *refused_path = nullptr;
  DWORD refused_error = 0;
  if (hIn == INVALID_HANDLE_VALUE) {
    refused_path = stdin_file;
    refused_error = in_error;
  } else if (hOut == INVALID_HANDLE_VALUE) {
    refused_path = stdout_file;
    refused_error = out_error;
  } else if (hErr == INVALID_HANDLE_VALUE) {
    refused_path = stderr_file;
    refused_error = err_error;
  }
  if (refused_path) {
    fprintf(stderr, "tool_runner::run(): CreateFileA(\"%s\") refused, error %lu\n", refused_path,
            (unsigned long)refused_error);
    if (opened_ok(hIn))
      CloseHandle(hIn);
    if (opened_ok(hOut))
      CloseHandle(hOut);
    if (opened_ok(hErr))
      CloseHandle(hErr);
    return 255;
  }

  STARTUPINFOA si;
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = hIn ? hIn : GetStdHandle(STD_INPUT_HANDLE);
  si.hStdOutput = hOut ? hOut : GetStdHandle(STD_OUTPUT_HANDLE);
  si.hStdError = hErr ? hErr : (same_out_err ? hOut : GetStdHandle(STD_ERROR_HANDLE));

  std::string cmdline;
  for (size_t i = 0; i < owned.size(); ++i) {
    if (i)
      cmdline += ' ';
    cmdline += '"';
    for (char c : owned[i])
      if (c == '"')
        cmdline += '\\';
      else
        cmdline += c;
    cmdline += '"';
  }

  PROCESS_INFORMATION pi;
  memset(&pi, 0, sizeof(pi));
  int rc = 255; /* the spawn/wait failure code: what the common tail returns */
  if (CreateProcessA(argv[0], &cmdline[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
    const DWORD timeout_ms = budget_seconds > 0 ? (DWORD)budget_seconds * 1000u : INFINITE;
    bool reaped = false;
    /* The kill-and-reap pair of the budget expiry and the refusal paths.
     * TerminateProcess is asynchronous - it only starts the termination, and
     * the process handle is not signaled until the child is actually gone -
     * so the wait blocks until then: the return (and the caller's cleanup
     * guards - the child-log remove, the environment teardown) must not race
     * a live child holding the output files open, which is the "kills and
     * reaps" the docstring promises. Both fallible calls are checked: a
     * refusal answers false, no further waiting follows it, and the refusal
     * paths answer 255, like a broken wait. */
    const auto kill_and_reap = [&]() {
      return TerminateProcess(pi.hProcess, (DWORD)-2) && WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0;
    };
    const DWORD waited = WaitForSingleObject(pi.hProcess, timeout_ms);
    if (waited == WAIT_OBJECT_0 || waited == WAIT_TIMEOUT) {
      reaped = waited == WAIT_OBJECT_0;
      if (waited == WAIT_TIMEOUT) {
        /* the budget expired: the pair above kills and reaps, and the -2
         * below names the kill - it does not depend on the dead child's
         * exit code, so this leg runs no exit-code query */
        reaped = kill_and_reap();
        if (reaped)
          rc = -2;
      } else {
        DWORD code = 0;
        /* A refused GetExitCodeProcess() leaves `code` at the zero above,
         * which would read as the child's successful exit - so the query is
         * checked, and a refusal keeps rc at the spawn/wait failure code
         * (255), like a broken wait. */
        if (GetExitCodeProcess(pi.hProcess, &code))
          rc = (int)code;
      }
    }
    /* WAIT_FAILED above, or the pair above refused: rc stays 255, but the
     * child is not known reaped - the wait itself broke, or the termination
     * never started, or never signaled - so the same pair runs once more
     * before the common tail below closes the handles. The repeat is
     * idempotent - terminating an already-dead child is refused, and a wait
     * on a signaled handle answers at once - and its answer changes
     * nothing: the caller is told a spawn or wait failed either way. */
    if (!reaped)
      (void)kill_and_reap();
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
  if (opened_ok(hIn))
    CloseHandle(hIn);
  if (opened_ok(hOut))
    CloseHandle(hOut);
  if (opened_ok(hErr))
    CloseHandle(hErr);
  return rc;
#else
  pid_t pid = fork();
  if (pid < 0)
    return 255;
  if (pid == 0) {
    if (stdin_file) {
      int fd = ::open(stdin_file, O_RDONLY);
      if (fd < 0 || dup2(fd, STDIN_FILENO) < 0)
        _exit(126);
      ::close(fd);
    }
    if (stdout_file) {
      int fd = ::open(stdout_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0)
        _exit(126);
      ::close(fd);
    }
    if (stderr_file && !same_out_err) {
      int fd = ::open(stderr_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (fd < 0 || dup2(fd, STDERR_FILENO) < 0)
        _exit(126);
      ::close(fd);
    } else if (same_out_err) {
      /* the single open above serves both streams: one shared write position */
      if (dup2(STDOUT_FILENO, STDERR_FILENO) < 0)
        _exit(126);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }
  int status = 0;
  /* A broken wait - one that failed for a reason other than a signal
   * interruption, which waited_status() restarts (tests/AGENTS.md,
   * "Blocking calls are retried on EINTR") - leaves the child the way the
   * expiry does: killed and reaped, never a zombie - run() returns with the
   * child gone, never with one the caller's cleanup guards would race. The
   * pid is this process's child and nobody else waits for it - the suite's
   * only waitpid(-1) is the actor poll of the overlord, in its own process,
   * and SIGCHLD is never ignored - so a failed wait has not handed the pid
   * to another waiter, and the kill cannot hit a reused number. */
  const auto kill_and_reap = [&]() {
    kill(pid, SIGKILL);
    mdbx_tst::waited_status(pid, &status) /* the child is reaped; a wait that failed leaves the 255 below to speak */;
  };
  if (budget_seconds > 0) {
    /* The budgeted form of the blocking wait below, the waited_status_within()
     * shape (tests/support/exit-code.h++): one WNOHANG attempt, the deadline
     * check, a short sleep; an interrupted waitpid restarts. On the expiry the
     * child is killed and reaped - the caller sees -2, not the signal code, so
     * a budget kill is distinguishable from any child's own outcome. */
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(budget_seconds);
    for (;;) {
      const pid_t got = waitpid(pid, &status, WNOHANG);
      if (got == pid)
        break;
      if (got < 0 && errno != EINTR) {
        kill_and_reap();
        return 255; /* the wait itself broke */
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        kill_and_reap();
        return -2;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  } else if (!mdbx_tst::waited_status(pid, &status)) {
    kill_and_reap();
    return 255; /* the wait itself broke */
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return 255;
#endif
}

} // namespace tool_runner
