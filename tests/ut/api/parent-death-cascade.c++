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

/// The regression unit of the framework's parent-death cascade (the #1262
/// residuals): the invariant is stated at tests/AGENTS.md,
/// `@anchor:framework-parent-death-cascade`, and this unit pins it through
/// the same arming primitive the framework runs
/// (tests/support/parent-death.h++, the single shared copy):
///
///  - the cascade leg (Linux): a fork child arms
///    `arm_parent_death_signal()` for itself expecting the test's pid, forks
///    a sleeping grandchild that arms expecting the child's pid, reports the
///    grandchild's pid and exits - the orphaned grandchild must die by the
///    armed PR_SET_PDEATHSIG SIGKILL within a bounded wait, and its wait
///    status must name SIGKILL (the mechanism, not a coincidental exit).
///    A broken arming leaves the grandchild sleeping past the deadline -
///    red. On the other POSIX targets the signal facility does not exist
///    (the probe-only residual, the skip names it); the macOS/BSD cells
///    carry that skip evidence.
///  - the race-probe leg (every POSIX target): a child that arms with a
///    foreign expected_parent must refuse to run on - the documented
///    contract is the silent _exit(EXIT_SUCCESS) of the fork-to-prctl race
///    orphan; reaching the child's own tail instead (a probe regression)
///    turns the leg red through the exit code and the captured marker.
///    The loud-refusal contract (the fixed literal + _exit(EXIT_FAILURE))
///    belongs to the prctl refusal, which has no behaviorally inducible
///    failure on an unprivileged run - it stays pinned by the helper's
///    source and the lemma, not faked here.
///  - the Windows leg: the framework's Windows arming is the actors' job of
///    osal-windows.c++ (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, the actor
///    assigned at the suspended start, the handle non-inheritable and never
///    closed), which no unit process can call - what this leg pins is the
///    facility contract through the local API: a job created the way
///    actors_job() creates it, a victim role (this binary re-invoked for
///    the DISABLED_job_victim_role test, the windows-mmap-extent.c++
///    pattern) assigned before its first op, and the death of the assigned
///    process on the job handle's close. The framework's own actor-spawn
///    cascade is exercised by the framework cells on Windows, not faked
///    here.
///
/// The unit stands alone (the crash-safety rule of tests/CMakeLists.txt): it
/// forks children and re-executes its own binary for the Windows role, and
/// such units must not share a binary with the core. It creates no database
/// files; every process it spawns is killed and reaped on every exit path
/// (the child_guard/orphan_guard destructors, the Windows role's finish()),
/// and the choreography pipes are the pipes_guard's.

#include "../test-env.h++"

#include <gtest/gtest.h>

#include "../../support/parent-death.h++"
#include "../../support/tst-getenv.h++"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if !defined(_WIN32)
/* the POSIX-only choreography leaves: the fork-and-wait helpers and the
 * descriptors and pipes of tests/support, included by the POSIX legs alone */
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"

#include <cerrno>
#include <chrono>

namespace {

/// The bounds of the POSIX choreographies, in the native seconds the scaler
/// inflates for the slow configurations (tests/AGENTS.md, "Test timeouts").
/// The capture drains wait for the end of a stream whose writers are reaped
/// (the EOF comes at once) or whose straggler bounds the wait instead of
/// hanging it. The handshake budget lives in the Linux block below - its
/// only users are the cascade choreography's pipes, and a namespace-scope
/// constant unused on the other POSIX targets is a clang
/// -Wunused-const-variable red there.
constexpr unsigned kDrainSeconds = 2;

/* The bounded drain of a capture pipe: the bytes available within the
 * budget, then the end. All the write ends are closed by the reaped
 * children and the parent's own drops, so the happy path reaches the EOF at
 * once; a live grandchild holding its inherited stderr end only bounds the
 * wait instead of hanging the drain. */
std::string drain_capture_within(const int fd, const double seconds) {
  std::string out;
  char chunk[512];
  for (;;) {
    const ssize_t n = mdbx_tst::xread_within(fd, chunk, sizeof(chunk), seconds);
    if (n > 0)
      out.append(chunk, static_cast<size_t>(n));
    else
      /* the end of the file, the budget's ETIMEDOUT or a read error - the
         bytes gathered are the caller's diagnostics either way */
      return out;
  }
}

} // namespace
#endif /* POSIX drain */

#if defined(__linux__) || defined(__gnu_linux__)
namespace {

/// The bounds of the cascade choreography, in the native seconds the scaler
/// inflates for the slow configurations (tests/AGENTS.md, "Test timeouts"):
/// the grandchild's survival must exceed the reap deadline for a broken
/// arming to be seen alive at it, and both exceed every real-world
/// propagation delay, which is milliseconds. The handshake budget bounds
/// the pipes' bytes of a well-behaving child (the grandchild's readiness
/// byte, the child's report of the grandchild's pid).
constexpr unsigned kHandshakeSeconds = 10;
constexpr unsigned kGrandchildSleepSeconds = 40;
constexpr unsigned kReapSeconds = 10;

/// The test process as the children's subreaper: the grandchild is adopted
/// at its parent's death and becomes this process' child, so the test reaps
/// it itself (waitpid) instead of polling /proc and instead of leaving the
/// reap to whatever pid 1 a CI container runs. The mode is process-global:
/// restored on every exit path, a failed assertion included.
class child_subreaper {
  bool armed;

public:
  child_subreaper() : armed(prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) == 0) {}
  child_subreaper(const child_subreaper &) = delete;
  child_subreaper &operator=(const child_subreaper &) = delete;
  ~child_subreaper() {
    if (armed)
      prctl(PR_SET_CHILD_SUBREAPER, 0, 0, 0, 0);
  }
  explicit operator bool() const { return armed; }
};

/// The kill-and-reap owner of the orphaned grandchild: the guard runs on
/// every exit path that leaves the grandchild unreaped, the fatal
/// assertions included. Unlike child_guard, the pid may not be this
/// process' child yet (the adoption lands at the parent's death), so the
/// reap is best-effort: a kill of a live process, then one reaping wait
/// that succeeds once the adoption has landed and tolerates an ECHILD
/// (nothing left to reap - the process is gone either way).
class orphan_guard {
  pid_t pid;

public:
  explicit orphan_guard(pid_t pid = -1) : pid(pid) {}
  orphan_guard(const orphan_guard &) = delete;
  orphan_guard &operator=(const orphan_guard &) = delete;
  void adopt(const pid_t adopted) { pid = adopted; }
  void release() { pid = -1; }
  ~orphan_guard() {
    if (pid > 0) {
      if (kill(pid, 0) == 0)
        kill(pid, SIGKILL);
      int status = 0;
      mdbx_tst::waited_status(pid, &status) /* reaped, or already gone - no destructor's to report */;
      pid = -1;
    }
  }
};

/// The verdict of wait_descendant_gone(): `reaped` carries the wait status,
/// `gone` is a verifiably dead process (ESRCH) the test could not reap, and
/// `alive` is a budget that ran out with the process living.
enum class descendant_verdict { reaped, gone, alive };

/// The bounded wait for a fork-descendant the test does not hold from birth:
/// waitpid() answers ECHILD until the adoption lands (the subreaper above),
/// and the liveness is kill(pid, 0) until then. Both waits are restarted on
/// EINTR (tests/AGENTS.md, `@anchor:tests-agents-md-determinism`); the poll
/// step and the deadline scale (tests/AGENTS.md, "Test timeouts").
descendant_verdict wait_descendant_gone(const pid_t pid, int *status, const double seconds) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  for (;;) {
    const pid_t got = waitpid(pid, status, WNOHANG);
    if (got == pid)
      return descendant_verdict::reaped;
    if (got < 0 && errno != EINTR && errno != ECHILD)
      return descendant_verdict::alive;
    if (kill(pid, 0) != 0 && errno == ESRCH)
      return descendant_verdict::gone;
    if (std::chrono::steady_clock::now() >= deadline)
      return descendant_verdict::alive;
    usleep(10000);
  }
}

} // namespace
#endif /* Linux cascade machinery */

#if defined(_WIN32)
namespace {

/// The bounds of the Windows choreography, in the native seconds the scaler
/// inflates for the slow configurations (tests/AGENTS.md, "Test timeouts").
constexpr unsigned kVictimSleepSeconds = 60;
constexpr unsigned kSyncSeconds = 15;
constexpr unsigned kJobKillSeconds = 15;

/// The marker env-var of the spawned victim role: its presence enables the
/// DISABLED_job_victim_role test below, its value is the parent's pid (the
/// named events are scoped by it) - the windows-mmap-extent.c++ pattern.
constexpr char kVictimRoleVar[] = "MDBX_TST_PARENT_DEATH_JOB_VICTIM";
constexpr char kVictimRoleFilter[] = "parent_death_cascade.DISABLED_job_victim_role";

std::string victim_event_name(const char *what, unsigned long pid) {
  return std::string("Local\\mdbx-parent-death-cascade-") + what + "-" + std::to_string(pid);
}

/// The close-on-scope owner of one Windows handle: the destructor closes
/// what is still held, a failed assertion's exit included - the raw
/// `HANDLE` local of a choreography with ASSERTs in it leaks for the
/// process lifetime otherwise. `release()` forgets a handle the test has
/// closed or handed over deliberately.
struct handle_guard {
  HANDLE handle;

  explicit handle_guard(HANDLE h = nullptr) : handle(h) {}
  handle_guard(const handle_guard &) = delete;
  handle_guard &operator=(const handle_guard &) = delete;
  ~handle_guard() {
    if (handle)
      CloseHandle(handle);
  }
  void release() { handle = nullptr; }
};

/// The spawned victim role (the windows-mmap-extent.c++ reader_role
/// pattern): start() creates the ready event, spawns this binary suspended
/// for the DISABLED_job_victim_role test, assigns the suspended process to
/// the caller's job - before its first op, the order the framework's
/// arming relies on (osal-windows.c++, osal_actor_start) - and waits for
/// the role's readiness. finish() reaps the role on every parent exit path
/// (a failed assertion included): a role that is still alive is terminated,
/// the handles are closed.
struct job_victim_role {
  PROCESS_INFORMATION pi{};
  HANDLE ready = nullptr;

  void start(HANDLE job) {
    const unsigned long self = GetCurrentProcessId();
    ready = CreateEventA(nullptr, TRUE, FALSE, victim_event_name("ready", self).c_str());
    ASSERT_TRUE(ready) << "CreateEventA() failed: " << GetLastError();
    ResetEvent(ready);
    char exe[MAX_PATH];
    const DWORD exe_size = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    ASSERT_TRUE(exe_size > 0 && exe_size < MAX_PATH) << "GetModuleFileNameA() failed: " << GetLastError();
    /* non-const: CreateProcessA takes a mutable LPSTR and may rewrite it */
    std::string cmdline =
        "\"" + std::string(exe) + "\" --gtest_filter=" + kVictimRoleFilter + " --gtest_also_run_disabled_tests";
    /* the helper reaches the environment block this CreateProcess() child
     * inherits; a failed set surfaces as the role's skip - the "ended before
     * reporting ready" FAIL below carries the verdict */
    mdbx_tst_setenv(kVictimRoleVar, std::to_string(self).c_str());
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    /* CREATE_SUSPENDED: the assignment precedes the first op. The spawn
     * inherits handles (TRUE, the osal_actor_start shape), and the load-
     * bearing property this leg pins is that the job's handle is NOT
     * inheritable (the CreateJobObjectW's NULL security attributes): the
     * role duplicates no job handle, so the last handle's close is the
     * test's. Were the job handle inheritable, the role would keep the job
     * alive past the test's close and the wait below would fail. */
    const BOOL started =
        CreateProcessA(exe, &cmdline[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    const DWORD start_error = GetLastError();
    mdbx_tst_unsetenv(kVictimRoleVar);
    ASSERT_TRUE(started) << "CreateProcessA() failed: " << start_error;
    ASSERT_TRUE(AssignProcessToJobObject(job, pi.hProcess))
        << "AssignProcessToJobObject() failed: " << GetLastError()
        << " - a nested-job-incapable host (pre-Win8 under a wrapping job)?";
    ASSERT_NE(ResumeThread(pi.hThread), DWORD(-1)) << "ResumeThread() failed: " << GetLastError();
    const HANDLE ready_or_gone[2] = {ready, pi.hProcess};
    const DWORD got =
        WaitForMultipleObjects(2, ready_or_gone, FALSE, mdbx_tst_scaled_wait_seconds(kSyncSeconds) * 1000);
    if (got == WAIT_OBJECT_0 + 1) {
      DWORD code = 0;
      GetExitCodeProcess(pi.hProcess, &code);
      FAIL() << "the victim role ended before reporting ready, exit code " << code;
    }
    ASSERT_EQ(got, WAIT_OBJECT_0) << "the victim role did not report ready within " << kSyncSeconds << "s";
  }

  bool alive_now() const { return pi.hProcess && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT; }

  void finish() {
    if (pi.hProcess) {
      if (alive_now())
        TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, INFINITE);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
      pi = PROCESS_INFORMATION{};
    }
    if (ready) {
      CloseHandle(ready);
      ready = nullptr;
    }
  }

  ~job_victim_role() { finish(); }
};

} // namespace
#endif /* _WIN32 */

/* The cascade leg: the orphaned grandchild dies by the armed PR_SET_PDEATHSIG
 * SIGKILL and is reaped within the budget. On the other POSIX targets the
 * signal facility does not exist - the probe-only residual of the arming
 * helper, a declared gap the skip states (tests/AGENTS.md, coverage
 * honesty). */
TEST(parent_death_cascade, child_death_reaps_the_orphaned_grandchild) {
#if defined(_WIN32)
  GTEST_SKIP() << "POSIX-only: the fork choreography and PR_SET_PDEATHSIG";
#elif !defined(__linux__) && !defined(__gnu_linux__)
  GTEST_SKIP() << "PR_SET_PDEATHSIG is a Linux-only facility: the other POSIX targets carry the probe-only residual";
#else
  const child_subreaper subreaper;
  ASSERT_TRUE(static_cast<bool>(subreaper))
      << "prctl(PR_SET_CHILD_SUBREAPER) failed, errno " << errno
      << " - the orphaned grandchild could not be made this process' child for the reap";

  mdbx_tst::pipes_guard<3> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&report)[2] = pipes.ends[0];  /* the child reports the grandchild's pid */
  int (&ready)[2] = pipes.ends[1];   /* the grandchild reports its armed sleep */
  int (&capture)[2] = pipes.ends[2]; /* the children's stderr */

  /* the expected parent of the child's arming, captured before the fork -
   * the osal_actor_start shape, so the helper's identity probe is a real
   * check, not a tautology */
  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed, errno " << errno;
  if (child == 0) {
    /* the child: the parent's ends are dropped, the capture is wired before
     * the arming (a dup2 is no fork - no window precedes the arming probe),
     * the grandchild is forked and reported, the child exits - the moment
     * the cascade must fire */
    mdbx_tst::drop_fd(report[0]);
    mdbx_tst::drop_fd(capture[0]);
    if (mdbx_tst::xdup2(capture[1], STDERR_FILENO) != STDERR_FILENO)
      _exit(EXIT_FAILURE);
    mdbx_tst::drop_fd(capture[1]);
    arm_parent_death_signal(self);
    const pid_t child_pid = getpid();
    const pid_t grand = fork();
    if (grand < 0) {
      static const char msg[] = "parent-death-cascade: the child's fork() of the grandchild failed\n";
      (void)!mdbx_tst::xwrite(STDERR_FILENO, msg, sizeof(msg) - 1);
      _exit(EXIT_FAILURE);
    }
    if (grand == 0) {
      /* the grandchild: the child's ends are dropped, the arming expects the
       * child's pid (captured before this fork), the readiness byte marks
       * the armed sleep, and the survival bound exceeds the test's reap
       * deadline - a broken arming stays visible to it */
      mdbx_tst::drop_fd(report[1]);
      mdbx_tst::drop_fd(ready[0]);
      arm_parent_death_signal(child_pid);
      static const char armed[] = "A";
      if (mdbx_tst::xwrite(ready[1], armed, sizeof(armed) - 1) != ssize_t(sizeof(armed) - 1))
        _exit(EXIT_FAILURE);
      /* the readiness byte is delivered: the write end is no longer the
       * grandchild's to hold through the sleep */
      mdbx_tst::drop_fd(ready[1]);
      sleep(mdbx_tst_scaled_wait_seconds(kGrandchildSleepSeconds));
      static const char msg[] = "parent-death-cascade: the grandchild outlived its parent's death\n";
      (void)!mdbx_tst::xwrite(STDERR_FILENO, msg, sizeof(msg) - 1);
      _exit(EXIT_FAILURE);
    }
    /* back in the child: the grandchild's readiness, its liveness, the report */
    mdbx_tst::drop_fd(ready[1]);
    char armed = 0;
    if (mdbx_tst::xread_within(ready[0], &armed, 1, mdbx_tst_scaled_wait_seconds(kHandshakeSeconds)) != 1)
      _exit(EXIT_FAILURE);
    if (kill(grand, 0) != 0)
      _exit(EXIT_FAILURE);
    char report_buf[16];
    const int report_len = snprintf(report_buf, sizeof(report_buf), "%d\n", static_cast<int>(grand));
    if (report_len <= 0 || report_len >= int(sizeof(report_buf)) ||
        mdbx_tst::xwrite(report[1], report_buf, static_cast<size_t>(report_len)) != report_len)
      _exit(EXIT_FAILURE);
    _exit(EXIT_SUCCESS);
  }

  /* the test process: the child's ends are dropped, the guards are declared
   * in the destruction order - the child is killed first (its death fires
   * the grandchild's PDEATHSIG), the orphan is killed and reaped second */
  mdbx_tst::drop_fd(report[1]);
  mdbx_tst::drop_fd(ready[0]);
  mdbx_tst::drop_fd(ready[1]);
  mdbx_tst::drop_fd(capture[1]);
  orphan_guard grand_guard;
  mdbx_tst::child_guard child_guard_h(child);

  int child_status = 0;
  const bool child_waited = mdbx_tst::waited_status(child, &child_status);
  /* the guard is released for a child the wait has reaped; a failed wait
   * leaves it armed - the destructor kills and reaps at the scope's end */
  if (child_waited)
    child_guard_h.release();
  const std::string child_capture = drain_capture_within(capture[0], mdbx_tst_scaled_wait_seconds(kDrainSeconds));
  ASSERT_TRUE(child_waited) << "waitpid() failed, errno " << errno;
  ASSERT_TRUE(WIFEXITED(child_status) && WEXITSTATUS(child_status) == EXIT_SUCCESS)
      << "the child " << child << " did not exit cleanly, status " << child_status << ", captured: " << child_capture;

  /* the child's report of the grandchild's pid: the bytes come in one
   * atomic write (PIPE_BUF), read up to the newline or the end */
  std::string report_text;
  char report_chunk[16];
  for (;;) {
    const ssize_t got = mdbx_tst::xread_within(report[0], report_chunk, sizeof(report_chunk),
                                               mdbx_tst_scaled_wait_seconds(kHandshakeSeconds));
    if (got <= 0)
      break;
    report_text.append(report_chunk, static_cast<size_t>(got));
    if (report_text.find('\n') != std::string::npos || report_text.size() >= sizeof(report_chunk))
      break;
  }
  const pid_t grand = report_text.empty() ? -1 : static_cast<pid_t>(strtol(report_text.c_str(), nullptr, 10));
  ASSERT_GT(grand, 0) << "the child did not report the grandchild's pid, read: " << report_text
                      << ", captured: " << child_capture;
  grand_guard.adopt(grand);

  /* the cascade: the child is dead, so the armed grandchild must die within
   * the budget - and its wait status must name the SIGKILL, the mechanism
   * itself and not a coincidental exit */
  int grand_status = 0;
  const descendant_verdict verdict =
      wait_descendant_gone(grand, &grand_status, mdbx_tst_scaled_wait_seconds(kReapSeconds));
  /* the guard is released for a grandchild the wait has reaped; a failed or
   * timed-out wait leaves it armed - the destructor kills and reaps at the
   * scope's end, the fatal assertion's exit included */
  if (verdict == descendant_verdict::reaped)
    grand_guard.release();
  ASSERT_EQ(verdict, descendant_verdict::reaped)
      << "the orphaned grandchild " << grand << " was not reaped within the budget (verdict "
      << (verdict == descendant_verdict::alive ? "still alive" : "gone unreaped") << ")";
  ASSERT_TRUE(WIFSIGNALED(grand_status) && WTERMSIG(grand_status) == SIGKILL)
      << "the grandchild was not killed by the parent-death SIGKILL, status " << grand_status;

  /* the capture: the happy path is silent - the loud literal belongs to the
   * prctl refusal alone */
  const std::string captured = drain_capture_within(capture[0], mdbx_tst_scaled_wait_seconds(kDrainSeconds));
  ASSERT_TRUE(captured.empty()) << "the cascade choreography wrote to stderr: " << captured;
#endif
}

/* The race-probe leg: a foreign expected_parent must refuse to run on, by
 * the documented contract - the silent _exit(EXIT_SUCCESS) of the
 * fork-to-prctl race orphan, nothing failed and the code is unobservable.
 * The leg runs on every POSIX target: the probe is portable where the
 * signal facility is not. */
TEST(parent_death_cascade, arming_refuses_the_foreign_expected_parent) {
#if defined(_WIN32)
  GTEST_SKIP() << "POSIX-only: fork() and the getppid race probe";
#else
  mdbx_tst::pipes_guard<1> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&capture)[2] = pipes.ends[0];

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed, errno " << errno;
  if (child == 0) {
    mdbx_tst::drop_fd(capture[0]);
    if (mdbx_tst::xdup2(capture[1], STDERR_FILENO) != STDERR_FILENO)
      _exit(EXIT_FAILURE);
    mdbx_tst::drop_fd(capture[1]);
    /* A foreign expected_parent: the child's own pid can never be its
     * parent's. Reaching this tail means the probe did not fire - a loud
     * marker and a failure code turn the leg red. */
    arm_parent_death_signal(getpid());
    static const char msg[] = "parent-death-cascade: the race probe did not fire on a foreign expected_parent\n";
    (void)!mdbx_tst::xwrite(STDERR_FILENO, msg, sizeof(msg) - 1);
    _exit(EXIT_FAILURE);
  }

  mdbx_tst::drop_fd(capture[1]);
  mdbx_tst::child_guard guard(child);
  int status = 0;
  const bool waited = mdbx_tst::waited_status(child, &status);
  /* the guard is released for a child the wait has reaped; a failed wait
   * leaves it armed - the destructor kills and reaps at the scope's end */
  if (waited)
    guard.release();
  const std::string out = drain_capture_within(capture[0], mdbx_tst_scaled_wait_seconds(kDrainSeconds));
  ASSERT_TRUE(waited) << "waitpid() failed, errno " << errno;
  ASSERT_TRUE(WIFEXITED(status)) << "the probe child died by a signal, status " << status;
  ASSERT_EQ(WEXITSTATUS(status), EXIT_SUCCESS)
      << "the race probe must _exit(EXIT_SUCCESS) on a foreign expected_parent";
  ASSERT_TRUE(out.empty()) << "the race-probe orphan must exit silently, captured: " << out;
#endif
}

/* The Windows leg: the facility contract of the framework's arming - the
 * kill-on-close job of osal-windows.c++ actors_job(), exercised through the
 * local API. The framework's own actor-spawn cascade (the assignment at
 * osal_actor_start's suspended start, the overlord's death firing the
 * kill-on-close) is exercised by the framework cells on Windows, which this
 * unit does not fake: what is pinned here is that a process assigned to a
 * job created the way actors_job() creates it dies when the handle closes,
 * and that the assignment precedes the first op. */
TEST(parent_death_cascade, job_object_kills_the_assigned_process_on_close) {
#ifndef _WIN32
  GTEST_SKIP() << "Windows-only: the actors' job of the framework's osal-windows.c++";
#else
  /* the job, created the way actors_job() creates it: the NULL security
   * attributes leave the handle non-inheritable, and the kill-on-close
   * limit makes every member die at the last handle's close */
  handle_guard job_guard(CreateJobObjectW(nullptr, nullptr));
  ASSERT_TRUE(job_guard.handle) << "CreateJobObjectW() failed: " << GetLastError();
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
  memset(&limits, 0, sizeof(limits));
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  ASSERT_TRUE(SetInformationJobObject(job_guard.handle, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
      << "SetInformationJobObject(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) failed: " << GetLastError();

  job_victim_role role;
  role.start(job_guard.handle);
  ASSERT_TRUE(role.alive_now()) << "the assigned victim died before the job's close";

  /* the surrogate overlord's death: closing the last job handle fires the
   * kill-on-close; the guard is released for the closed handle */
  ASSERT_TRUE(CloseHandle(job_guard.handle));
  job_guard.release();
  const DWORD died = WaitForSingleObject(role.pi.hProcess, mdbx_tst_scaled_wait_seconds(kJobKillSeconds) * 1000);
  role.finish() /* the cleanup runs before the verdict, every exit path */;
  ASSERT_EQ(died, WAIT_OBJECT_0) << "the assigned victim outlived the job's close, wait result " << died;
#endif
}

/* The victim role of the Windows leg: this binary re-invoked by the parent
 * test (the marker environment variable is the guard against a standalone
 * run, e.g. a --gtest_also_run_disabled_tests corpus sweep). The role
 * reports ready and then sleeps out a bound that exceeds the parent's
 * kill-on-close budget - on the happy path the job's close kills it long
 * before the bound, so a residual sleeper self-terminates either way. */
TEST(parent_death_cascade, DISABLED_job_victim_role) {
#ifndef _WIN32
  GTEST_SKIP() << "Windows-only role of job_object_kills_the_assigned_process_on_close";
#else
  char arg[64];
  if (GetEnvironmentVariableA(kVictimRoleVar, arg, sizeof(arg)) == 0)
    GTEST_SKIP() << "run by job_object_kills_the_assigned_process_on_close only";
  unsigned long parent_pid = 0;
  ASSERT_EQ(sscanf(arg, "%lu", &parent_pid), 1) << arg;
  handle_guard ready_guard(OpenEventA(EVENT_MODIFY_STATE, FALSE, victim_event_name("ready", parent_pid).c_str()));
  ASSERT_TRUE(ready_guard.handle) << "OpenEventA() failed: " << GetLastError();
  ASSERT_TRUE(SetEvent(ready_guard.handle));
  Sleep(mdbx_tst_scaled_wait_seconds(kVictimSleepSeconds) * 1000);
#endif
}
