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

#include "handshake-journal.h++"
#include "test.h++"

#if IS_WINDOWS

/* Map a result from an NTAPI call to WIN32 error code (the test-framework
 * local copy; the test TU does not include the library's internal headers). */
MDBX_MAYBE_UNUSED static int test_ntstatus2errcode(NTSTATUS status) {
  DWORD dummy;
  OVERLAPPED ov;
  memset(&ov, 0, sizeof(ov));
  ov.Internal = status;
  /* Zap: '_Param_(1)' could be '0' */
  MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(6387);
  return GetOverlappedResult(nullptr, &ov, &dummy, FALSE) ? MDBX_SUCCESS : (int)GetLastError();
}

int osal_waitstatus2errcode(DWORD result) {
  switch (result) {
  case WAIT_OBJECT_0:
    return MDBX_SUCCESS;
  case WAIT_FAILED:
    return (int)GetLastError();
  case WAIT_ABANDONED:
    return ERROR_ABANDONED_WAIT_0;
  case WAIT_IO_COMPLETION:
    return ERROR_USER_APC;
  case WAIT_TIMEOUT:
    return ERROR_TIMEOUT;
  default:
    return test_ntstatus2errcode(result);
  }
}

static std::unordered_map<unsigned, HANDLE> events;
static HANDLE hBarrierShared, hBarrierEvent, hReadySemaphore;
static volatile LONG *barrier_countdown;
static HANDLE hProgressActiveEvent, hProgressPassiveEvent;

void osal_wait4barrier(void) {
  /* Real counting barrier in shared memory (mirrors the POSIX1988 flavor):
   * each actor InterlockedDecrement()s the countdown; the LAST one to reach 0
   * sets hBarrierEvent, everyone else waits on it (manual-reset event stays
   * signaled, so all proceed together). The error codes are captured before
   * the journal's emit, whose CRT calls may clobber the LastError. */
  handshake_journal::emitf("barrier:enter", "countdown=%ld", (long)*barrier_countdown);
  const LONG left = InterlockedDecrement(barrier_countdown);
  handshake_journal::emitf("barrier:decrement", "left=%ld", (long)left);
  if (left > 0) {
    const DWORD rc = WaitForSingleObject(hBarrierEvent, INFINITE);
    const int err = (rc != WAIT_OBJECT_0) ? osal_waitstatus2errcode(GetLastError()) : 0;
    handshake_journal::emitf("barrier:wait-event", "rc=%lu", (unsigned long)rc);
    if (rc != WAIT_OBJECT_0)
      failure_perror("WaitForSingleObject(BarrierEvent)", err);
  } else {
    const BOOL opened = SetEvent(hBarrierEvent);
    const int err = opened ? 0 : (int)GetLastError();
    handshake_journal::emit("barrier:set-event", opened ? "rc=ok" : "rc=error");
    if (!opened)
      failure_perror("SetEvent(BarrierEvent)", err);
  }
  /* Report readiness to the overlord (which does NOT participate in the
   * barrier anymore): every actor posts exactly once, so acquiring `need`
   * times means "everyone is at the start line". */
  const BOOL posted = ReleaseSemaphore(hReadySemaphore, 1, nullptr);
  const int err = posted ? 0 : (int)GetLastError();
  handshake_journal::emit("ready:post", posted ? "rc=ok" : "rc=error");
  if (!posted)
    failure_perror("ReleaseSemaphore(ReadySemaphore)", err);
}

static HANDLE make_inheritable(HANDLE hHandle) {
  assert(hHandle != NULL && hHandle != INVALID_HANDLE_VALUE);
  if (!DuplicateHandle(GetCurrentProcess(), hHandle, GetCurrentProcess(), &hHandle, 0, TRUE,
                       DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS))
    failure_perror("DuplicateHandle()", GetLastError());
  return hHandle;
}

/* Wait until all `need` actors have posted the ready semaphore, bounded by the
 * --timeout deadline (chrono::infinite() = wait forever). Returns false if the
 * deadline passed first, true when everyone is ready. */
bool osal_wait4ready(size_t need, uint64_t deadline_fixedpoint) {
  handshake_journal::emitf("ready:enter", "need=%zu deadline=%s", need,
                           (deadline_fixedpoint != chrono::infinite().fixedpoint) ? "bounded" : "infinite");
  for (size_t i = 0; i < need; ++i) {
    DWORD timeout_ms = INFINITE;
    if (deadline_fixedpoint != chrono::infinite().fixedpoint) {
      const uint64_t now = chrono::now_monotonic().fixedpoint;
      if (now >= deadline_fixedpoint) {
        handshake_journal::emitf("ready:deadline-out", "accepted=%zu need=%zu", i, need);
        return false;
      }
      const uint64_t left = deadline_fixedpoint - now;
      const uint64_t left_ms = ((left >> 32) * 1000) + (((left & 0xffffffffu) * 1000u) >> 32);
      timeout_ms = (left_ms >= INFINITE) ? INFINITE : (DWORD)left_ms;
    }
    const DWORD rc = WaitForSingleObject(hReadySemaphore, timeout_ms);
    if (rc != WAIT_OBJECT_0) {
      handshake_journal::emitf("ready:wait-fail", "accepted=%zu need=%zu rc=%lu", i, need, (unsigned long)rc);
      return false;
    }
    handshake_journal::emitf("ready:accept", "accepted=%zu of=%zu", i + 1, need);
  }
  return true;
}

void osal_setup(const std::vector<actor_config> &actors) {
  assert(events.empty());
  const size_t n = actors.size() + 1;
  events.reserve(n);

  for (unsigned i = 0; i < n; ++i) {
    HANDLE hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hEvent)
      failure_perror("CreateEvent()", GetLastError());
    hEvent = make_inheritable(hEvent);
    log_trace("osal_setup: event %u -> %p", i, hEvent);
    events[i] = hEvent;
  }

  hBarrierShared = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(LONG), NULL);
  if (!hBarrierShared)
    failure_perror("CreateFileMapping(BarrierShared)", GetLastError());
  hBarrierShared = make_inheritable(hBarrierShared);
  barrier_countdown = (volatile LONG *)MapViewOfFile(hBarrierShared, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LONG));
  if (!barrier_countdown)
    failure_perror("MapViewOfFile(BarrierShared)", GetLastError());
  *barrier_countdown = (LONG)actors.size();

  hBarrierEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  if (!hBarrierEvent)
    failure_perror("CreateEvent(BarrierEvent)", GetLastError());
  hBarrierEvent = make_inheritable(hBarrierEvent);

  hReadySemaphore = CreateSemaphoreW(NULL, 0, (LONG)actors.size(), NULL);
  if (!hReadySemaphore)
    failure_perror("CreateSemaphore(ReadySemaphore)", GetLastError());
  hReadySemaphore = make_inheritable(hReadySemaphore);

  hProgressActiveEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!hProgressActiveEvent)
    failure_perror("CreateEvent(ProgressActiveEvent)", GetLastError());
  hProgressActiveEvent = make_inheritable(hProgressActiveEvent);

  hProgressPassiveEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!hProgressPassiveEvent)
    failure_perror("CreateEvent(ProgressPassiveEvent)", GetLastError());
  hProgressPassiveEvent = make_inheritable(hProgressPassiveEvent);

  handshake_journal::emitf("setup:actors", "%zu", actors.size());
}

void osal_broadcast(unsigned id) {
  log_trace("osal_broadcast: event %u", id);
  if (!SetEvent(events.at(id)))
    failure_perror("SetEvent()", GetLastError());
}

int osal_waitfor(unsigned id) {
  log_trace("osal_waitfor: event %u", id);
  DWORD rc = WaitForSingleObject(events.at(id), INFINITE);
  return osal_waitstatus2errcode(rc);
}

int osal_delay(unsigned seconds) {
  Sleep(seconds * 1000u);
  return 0;
}

//-----------------------------------------------------------------------------

const std::string actor_config::osal_serialize(simple_checksum &checksum) const {
  checksum.push(hBarrierShared);
  checksum.push(hBarrierEvent);
  checksum.push(hReadySemaphore);
  checksum.push(hProgressActiveEvent);
  checksum.push(hProgressPassiveEvent);

  HANDLE hWait = INVALID_HANDLE_VALUE;
  if (wait4id) {
    hWait = events.at(wait4id);
    checksum.push(hWait);
  }

  HANDLE hSignal = INVALID_HANDLE_VALUE;
  if (wanna_event4signalling()) {
    hSignal = events.at(actor_id);
    checksum.push(hSignal);
  }

  return format("%p.%p.%p.%p.%p.%p.%p", hBarrierShared, hBarrierEvent, hReadySemaphore, hWait, hSignal,
                hProgressActiveEvent, hProgressPassiveEvent);
}

bool actor_config::osal_deserialize(const char *str, const char *end, simple_checksum &checksum) {

  std::string copy(str, end - str);
  TRACE(">> osal_deserialize(%s)\n", copy.c_str());

  assert(hBarrierShared == 0);
  assert(hBarrierEvent == 0);
  assert(hReadySemaphore == 0);
  assert(hProgressActiveEvent == 0);
  assert(hProgressPassiveEvent == 0);
  assert(events.empty());

  HANDLE hWait, hSignal;
  if (sscanf_s(copy.c_str(), "%p.%p.%p.%p.%p.%p.%p", &hBarrierShared, &hBarrierEvent, &hReadySemaphore, &hWait,
               &hSignal, &hProgressActiveEvent, &hProgressPassiveEvent) != 7) {
    TRACE("<< osal_deserialize: failed\n");
    return false;
  }
  barrier_countdown = (volatile LONG *)MapViewOfFile(hBarrierShared, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LONG));
  if (!barrier_countdown) {
    TRACE("<< osal_deserialize: MapViewOfFile(BarrierShared) failed\n");
    return false;
  }

  checksum.push(hBarrierShared);
  checksum.push(hBarrierEvent);
  checksum.push(hReadySemaphore);
  checksum.push(hProgressActiveEvent);
  checksum.push(hProgressPassiveEvent);

  if (wait4id) {
    checksum.push(hWait);
    events[wait4id] = hWait;
  }

  if (wanna_event4signalling()) {
    checksum.push(hSignal);
    events[actor_id] = hSignal;
  }

  TRACE("<< osal_deserialize: OK\n");
  return true;
}

//-----------------------------------------------------------------------------

typedef std::pair<HANDLE, actor_status> child;
static std::unordered_map<mdbx_pid_t, child> children;
static std::mutex children_mutex;

static bool children_empty(void) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return children.empty();
}

static size_t children_size(void) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return children.size();
}

static void children_store(mdbx_pid_t pid, child value) {
  std::lock_guard<std::mutex> lock(children_mutex);
  children[pid] = value;
}

static child children_at(mdbx_pid_t pid) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return children.at(pid);
}

static void children_set_status(mdbx_pid_t pid, actor_status status) {
  std::lock_guard<std::mutex> lock(children_mutex);
  children.at(pid).second = status;
}

static std::vector<std::pair<mdbx_pid_t, child>> children_snapshot(void) {
  std::lock_guard<std::mutex> lock(children_mutex);
  return std::vector<std::pair<mdbx_pid_t, child>>(children.begin(), children.end());
}

bool osal_multiactor_mode(void) { return hProgressActiveEvent || hProgressPassiveEvent; }

bool osal_progress_push(bool active) {
  if (!children_empty()) {
    if (!SetEvent(active ? hProgressActiveEvent : hProgressPassiveEvent))
      failure_perror("osal_progress_push: SetEvent(overlord.progress)", GetLastError());
    return true;
  }

  return false;
}

static void ArgvQuote(std::string &CommandLine, const std::string &Argument, bool Force = false)

/*++

https://blogs.msdn.microsoft.com/twistylittlepassagesallalike/2011/04/23/everyone-quotes-command-line-arguments-the-wrong-way/

Routine Description:

    This routine appends the given argument to a command line such
    that CommandLineToArgvW will return the argument string unchanged.
    Arguments in a command line should be separated by spaces; this
    function does not add these spaces.

Arguments:

    Argument - Supplies the argument to encode.

    CommandLine - Supplies the command line to which we append the encoded
argument string.

    Force - Supplies an indication of whether we should quote
            the argument even if it does not contain any characters that would
            ordinarily require quoting.

Return Value:

    None.

Environment:

    Arbitrary.

--*/

{
  //
  // Unless we're told otherwise, don't quote unless we actually
  // need to do so --- hopefully avoid problems if programs won't
  // parse quotes properly
  //

  if (Force == false && Argument.empty() == false && Argument.find_first_of(" \t\n\v\"") == Argument.npos) {
    CommandLine.append(Argument);
  } else {
    CommandLine.push_back('"');

    for (auto It = Argument.begin();; ++It) {
      size_t NumberBackslashes = 0;

      while (It != Argument.end() && *It == '\\') {
        ++It;
        ++NumberBackslashes;
      }

      if (It == Argument.end()) {
        //
        // Escape all backslashes, but let the terminating
        // double quotation mark we add below be interpreted
        // as a metacharacter.
        //
        CommandLine.append(NumberBackslashes * 2, '\\');
        break;
      } else if (*It == L'"') {
        //
        // Escape all backslashes and the following
        // double quotation mark.
        //
        CommandLine.append(NumberBackslashes * 2 + 1, '\\');
        CommandLine.push_back(*It);
      } else {
        //
        // Backslashes aren't special here.
        //
        CommandLine.append(NumberBackslashes, '\\');
        CommandLine.push_back(*It);
      }
    }

    CommandLine.push_back('"');
  }
}

/* The actors' job is the kill-on-close backstop of the spawn: every actor is
 * assigned to it (osal_actor_start), the job carries the
 * JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE limit, and so the OS terminates every
 * member when the overlord's job handle closes - i.e. at the overlord's
 * death, however it dies. The invariant is the Windows leg of the
 * parent-death cascade, tests/AGENTS.md,
 * `@anchor:framework-parent-death-cascade`. The framework's own kill paths
 * (osal_killall_actors*, abort_deadline) TerminateProcess the direct actors
 * themselves; the case the job is here for is an external kill of the
 * overlord - the lifetime-budget kill of tool_runner::run() or the ctest
 * hard TIMEOUT: no framework code runs on such a death (Windows has no
 * signal-driven graceful phase), and without the job the actor grandchildren
 * survive it as orphans holding the database files, which cascades into
 * hygiene-scan reds (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1243). The POSIX
 * sibling covers every kill that runs framework code: the actors sit in
 * process groups of their own (osal-unix.c++, osal_actor_start), so the
 * framework's killall reaches each whole group, and an external SIGTERM
 * lands in the overlord's handler and drains through the same killall. An
 * external kill that runs no framework code does not: tool_runner::run()'s
 * budget expiry is kill(pid, SIGKILL) (tool_runner.h++), the ctest hard
 * TIMEOUT kills the overlord alone, and the self-grown groups survive
 * holding the database files - the Linux mirror of this cascade, filed as
 * issue https://github.com/Mithril-mine/libmdbx-devel/issues/1249.
 *
 * Two properties make the mechanism sound, and both are load-bearing:
 *  - the job handle is NOT inheritable (the CreateJobObjectW's NULL security
 *    attributes): the actor is spawned with bInheritHandles = TRUE, and an
 *    inheritable handle would be duplicated into it, keeping the job alive
 *    after the overlord's death - the kill-on-close would never fire;
 *  - the actor is assigned before its first op (the suspended start), so
 *    nothing an actor does can precede its membership.
 * The mechanism requires a nested-job-capable host (Windows 8+) wherever a
 * wrapping job exists (CI agents create such): on Win7 - the floor base.h++
 * sets (_WIN32_WINNT 0x0601) - under a wrapping job the assignment fails
 * with ERROR_ACCESS_DENIED and the run aborts at the first actor spawn; a
 * pre-Win8 runtime fallback is the owner's separate decision, none is
 * implemented here. Win7 without a wrapping job is unaffected.
 * The actor's own children join the job by default (a child of a job member
 * is a member itself), so the reap covers the tree beyond the direct actors.
 * The creation is lazy - once, on the first actor (the only spawn site is
 * main.c++'s single-threaded actor loop) - so the invariant lives on the
 * spawn path that relies on it. The handle is never closed: the kill-on-close
 * must fire at the overlord's death, whenever and however it comes. */
static HANDLE hActorsJob = nullptr;

static HANDLE actors_job(void) {
  if (!hActorsJob) {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job)
      failure_perror("CreateJobObject(ActorsJob)", GetLastError());
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
      failure_perror("SetInformationJobObject(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)", GetLastError());
    hActorsJob = job;
    handshake_journal::emitf("setup:job", "kill-on-close=%p", hActorsJob);
  }
  return hActorsJob;
}

int osal_actor_start(const actor_config &config, mdbx_pid_t &pid) {
  if (children_size() == MAXIMUM_WAIT_OBJECTS)
    failure("Couldn't manage more that %u actors on Windows\n", MAXIMUM_WAIT_OBJECTS);

  _flushall();

  STARTUPINFOA StartupInfo;
  GetStartupInfoA(&StartupInfo);

  char exename[_MAX_PATH + 1];
  DWORD exename_size = sizeof(exename);
  if (!QueryFullProcessImageNameA(GetCurrentProcess(), 0, exename, &exename_size))
    failure_perror("QueryFullProcessImageName()", GetLastError());

  if (exename[1] != ':') {
    exename_size = GetModuleFileNameA(NULL, exename, sizeof(exename));
    if (exename_size >= sizeof(exename))
      return ERROR_BAD_LENGTH;
  }

  std::string cmdline = "$ ";
  ArgvQuote(cmdline, thunk_param(config));

  if (cmdline.size() >= 32767)
    return ERROR_BAD_LENGTH;

  PROCESS_INFORMATION ProcessInformation;
  /* CREATE_SUSPENDED: the actor is assigned to the overlord's job (see
   * actors_job) before its first op - a running actor could finish an
   * operation, or the whole run, before the assignment lands, and a dead one
   * cannot be assigned at all. */
  if (!CreateProcessA(exename, const_cast<char *>(cmdline.c_str()),
                      NULL, // Retuned process handle is not inheritable.
                      NULL, // Retuned thread handle is not inheritable.
                      TRUE, // Child inherits all inheritable handles.
                      NORMAL_PRIORITY_CLASS | INHERIT_PARENT_AFFINITY | CREATE_SUSPENDED,
                      NULL, // Inherit the parent's environment.
                      NULL, // Inherit the parent's current directory.
                      &StartupInfo, &ProcessInformation))
    failure_perror(exename, GetLastError());

  if (!AssignProcessToJobObject(actors_job(), ProcessInformation.hProcess)) {
    /* On this leg the suspended child is NOT a job member yet: without the
     * explicit kill the noreturn failure below would leave it suspended
     * forever. (A ResumeThread failure needs no such kill - the child is
     * already a job member, so the overlord's death reaps it.) */
    TerminateProcess(ProcessInformation.hProcess, STATUS_CONTROL_C_EXIT);
    failure_perror("AssignProcessToJobObject()", GetLastError());
  }
  if (ResumeThread(ProcessInformation.hThread) == (DWORD)-1)
    failure_perror("ResumeThread()", GetLastError());

  CloseHandle(ProcessInformation.hThread);
  pid = ProcessInformation.dwProcessId;
  children_store(pid, std::make_pair(ProcessInformation.hProcess, as_running));
  handshake_journal::emitf("spawn:actor", "#%u.%u pid=%lu", config.actor_id, config.space_id, (unsigned long)pid);
  return 0;
}

actor_status osal_actor_info(const mdbx_pid_t pid) {
  actor_status status = children_at(pid).second;
  if (status > as_running)
    return status;

  DWORD ExitCode;
  if (!GetExitCodeProcess(children_at(pid).first, &ExitCode))
    failure_perror("GetExitCodeProcess()", GetLastError());

  switch (ExitCode) {
  case STILL_ACTIVE:
    return as_running;
  case EXIT_SUCCESS:
    status = as_successful;
    break;
  case EXCEPTION_BREAKPOINT:
  case EXCEPTION_SINGLE_STEP:
    status = as_debugging;
    break;
  case STATUS_CONTROL_C_EXIT:
  case /* STATUS_INTERRUPTED */ 0xC0000515L:
    status = as_killed;
    break;
  case EXCEPTION_ACCESS_VIOLATION:
  case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
  case EXCEPTION_DATATYPE_MISALIGNMENT:
  case EXCEPTION_STACK_OVERFLOW:
  case EXCEPTION_INVALID_DISPOSITION:
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_NONCONTINUABLE_EXCEPTION:
  case /* STATUS_STACK_BUFFER_OVERRUN, STATUS_BUFFER_OVERFLOW_PREVENTED */
      0xC0000409L:
  case /* STATUS_ASSERTION_FAILURE */ 0xC0000420L:
  case /* STATUS_HEAP_CORRUPTION */ 0xC0000374L:
  case /* STATUS_CONTROL_STACK_VIOLATION */ 0xC00001B2L:
    log_error("pid %zu, exception 0x%x", (intptr_t)pid, (unsigned)ExitCode);
    status = as_coredump;
    break;
  default:
    log_error("pid %zu, exit code %u", (intptr_t)pid, (unsigned)ExitCode);
    status = as_failed;
    break;
  }

  children_set_status(pid, status);
  return status;
}

void osal_killall_actors(void) {
  for (const auto &pair : children_snapshot())
    TerminateProcess(pair.second.first, STATUS_CONTROL_C_EXIT);
}

void osal_killall_actors_immediate(void) { osal_killall_actors(); }

/* Windows has no signal-driven graceful phase: the killall is a
 * TerminateProcess, so no termination request is ever pending. */
bool osal_termination_requested(void) { return false; }

std::vector<mdbx_pid_t> osal_actor_pids(void) {
  std::vector<mdbx_pid_t> result;
  for (const auto &pair : children_snapshot())
    result.push_back(pair.first);
  return result;
}

int osal_actor_poll(mdbx_pid_t &pid, unsigned timeout) {
  std::vector<HANDLE> handles;
  const auto children_snap = children_snapshot();
  handles.reserve(children_snap.size() + 2);
  handles.push_back(hProgressActiveEvent);
  handles.push_back(hProgressPassiveEvent);
  for (const auto &pair : children_snap)
    if (pair.second.second <= as_running)
      handles.push_back(pair.second.first);

  while (true) {
    DWORD rc =
        MsgWaitForMultipleObjectsEx((DWORD)handles.size(), &handles[0], (timeout > 60) ? 60 * 1000 : timeout * 1000,
                                    QS_ALLINPUT | QS_ALLPOSTMESSAGE, 0);

    if (rc == WAIT_OBJECT_0) {
      logging::progress_canary(true);
      continue;
    }
    if (rc == WAIT_OBJECT_0 + 1) {
      logging::progress_canary(false);
      continue;
    }

    if (rc >= WAIT_OBJECT_0 + 2 && rc < WAIT_OBJECT_0 + handles.size()) {
      pid = 0;
      for (const auto &pair : children_snap)
        if (pair.second.first == handles[rc - WAIT_OBJECT_0]) {
          pid = pair.first;
          break;
        }
      handshake_journal::emitf("poll:child", "pid=%lu", (unsigned long)pid);
      return 0;
    }

    if (rc == WAIT_TIMEOUT) {
      pid = 0;
      handshake_journal::emitf("poll:timeout", "alive=%zu", children_size());
      return 0;
    }

    const int err = osal_waitstatus2errcode(rc);
    handshake_journal::emitf("poll:error", "rc=%lu err=%d", (unsigned long)rc, err);
    return err;
  }
}

void osal_udelay(size_t us) {
  chrono::time until, now = chrono::now_monotonic();
  until.fixedpoint = now.fixedpoint + chrono::from_us(us).fixedpoint;

  static size_t threshold_us;
  if (threshold_us == 0) {
    unsigned timeslice_ms = 1;
    while (timeBeginPeriod(timeslice_ms) == TIMERR_NOCANDO)
      ++timeslice_ms;
    threshold_us = timeslice_ms * size_t(1500);
    assert(threshold_us > 0);
  }

  do {
    if (us > threshold_us && us > 1000) {
      DWORD rc = SleepEx(unsigned(us / 1000), TRUE);
      if (rc)
        failure_perror("SleepEx()", osal_waitstatus2errcode(rc));
      us = 0;
    }

    YieldProcessor();
    now = chrono::now_monotonic();
  } while (now.fixedpoint < until.fixedpoint);
}

bool osal_istty(int fd) { return _isatty(fd) != 0; }

std::string osal_tempdir(void) {
  char buf[MAX_PATH + 1];
  DWORD len = GetTempPathA(sizeof(buf), buf);
  return std::string(buf, len);
}

#endif /* Windows */
