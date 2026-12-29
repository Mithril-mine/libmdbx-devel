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

/// The data-file classic locks of an in-process sibling were not restored on
/// the delete's dxb close and the failed-open cleanup
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/869). With the
/// classic per-process `fcntl(F_SETLK)` locks (forced by
/// `MDBX_DBG_LEGACY_MULTIOPEN`, and the only kind in builds or on filesystems
/// without the per-descriptor OFD locks), a close of ANY descriptor of a file
/// drops ALL the locks the process holds on it. The lck-file side of this
/// rule is handled by the sibling restore
/// (https://github.com/Mithril-mine/libmdbx-devel/pull/865 of
/// https://github.com/Mithril-mine/libmdbx-devel/issues/692); the data file
/// was not: on the base no code restored the sibling's classic data-file
/// locks on the two paths that close a dxb descriptor:
///
///  - `the refused delete's own dxb descriptor`: `mdbx_env_delete()` opens
///    the dxb descriptor for a proceeding deletion, and a deletion refused
///    afterwards (here: by the whole-file lock of the lck-file held by
///    another process) closed that descriptor on the base by the plain
///    `osal_closefile(dxb_handle)` of mdbx_env_deleteW() (src/api-env.c) -
///    no dxb-side restore existed (the close of the same call's lck
///    descriptor is the restore-carrying
///    `@anchor:env-delete-lck-close-restore`). The victim was a live
///    in-process sibling that the refusal lookup of
///    `@anchor:env-delete-classic-sibling-refusal` could not see: an
///    exclusive environment running without-lck (its lck open failed,
///    `@anchor:lck-setup-without-lck-entry` zeroes its lck-fileid and leaves
///    its lck descriptor unpublished, and rthc_sibling_find() skips an
///    environment with an unpublished descriptor), whose only gate was the
///    whole-file classic lock of the data file (lck_seize(),
///    src/lck-posix.c). The deletion answered MDBX_BUSY (the refusal looked
///    sound), removed nothing - and the sibling's exclusive lock was gone.
///    Now the deletion refuses on the identity of the data file itself,
///    before its own dxb descriptor is opened
///    (`@anchor:env-delete-dxb-classic-sibling-refusal`), so the close that
///    drops nothing of the siblings is the only one.
///
///  - `the failed-open cleanup`: an open that fails after its dxb descriptor
///    was opened but before any lck descriptor was published
///    (`@anchor:env-open-lck-rc-propagate` returns lck_setup()'s error with
///    env->lazy_fd open) is cleaned up by mdbx_env_close() -> rthc_remove()
///    -> rthc_drown() (src/rthc.c) -> lck_destroy() (src/lck-posix.c).
///    rthc_drown() takes its inprocess_neighbor from rthc_sibling_find() only
///    behind `env->lck_mmap.fd != INVALID_HANDLE_VALUE` - false here, the lck
///    descriptor was never published - so lck_destroy() closed the doomed
///    environment's dxb descriptor with `inprocess_neighbor == nullptr` and
///    its dxb-side restore (`classic_locks_p() && inprocess_neighbor`) did
///    not run: the sibling's data-file lock was dropped by that very close.
///    Now lck_destroy() enumerates every neighbor registered on the same
///    data file itself (`rthc_sibling_find_by_dxb()`, src/rthc.c) and takes
///    each one's form back under the same close.
///
/// In both cases the sibling environment lived on, believing it held the
/// data-file lock that no longer existed: a fresh opener of another process
/// that needed only that lock got in, and two environments that believed
/// themselves mutually exclusive ran concurrently. The cure keys the restore
/// of every neighbor and the widened refusal on the identity of the data
/// file, so the sibling's locks come back under the very close that dropped
/// them.
///
/// The nine legs of the unit take their classic-locks victims deterministically:
///  - `data_locks_survive_the_refused_delete_close`: an exclusive read-only
///    environment forced into the without-lck mode by the fault site at the
///    lck open (`MDBX_RDONLY | MDBX_EXCLUSIVE` is the combination the
///    `@anchor:lck-setup-eaccess-exclusive-branch` admits the EACCES with,
///    as the lckless tests of the weak-checkpoint-open-gh0182 unit open it),
///    a forked contender holding the lck-file's operational byte of another
///    process to refuse the deletion after both descriptors were opened, and
///    a forked probe taking the whole-file write lock of the data file: on
///    the red path the whole-file probe is answered taken - the sibling's
///    lock is gone behind the sound-looking `MDBX_BUSY`; the refusal keyed
///    on the data-file identity is what greens the leg;
///  - `data_locks_survive_the_failed_open_cleanup`: a plain holder with a
///    write transaction (the classic write lock of the data file through
///    lck_upgrade(), src/lck-posix.c), a second open whose lck open is forced
///    to fail with EACCES (the flags are neither MDBX_RDONLY nor
///    MDBX_EXCLUSIVE, so the refusal of the same fault site takes the
///    switch's default branch and refuses the open), and the same whole-file
///    probe of the holder's lock: red - the lock is taken after the cleanup;
///    green - the neighbor found by the data-file identity has it restored
///    under the very close that dropped it;
///  - `data_locks_survive_the_holder_close_with_a_lckless_sibling`: a holder
///    with a published lck descriptor and an exclusive read-only sibling
///    forced into the without-lck mode by the same fault site, coexisting
///    under `MDBX_DBG_LEGACY_MULTIOPEN`: the lck-keyed neighbor search of
///    rthc_drown() behind the holder's published-descriptor gate skips the
///    sibling (no published descriptor to be found by), and the close of the
///    holder's dxb descriptor drops the sibling's whole-file lock - the same
///    whole-file probe answers taken on the red path and refused on the
///    green one, where the dxb-keyed fallback hands the sibling to the
///    restore;
///  - `delete_refuses_under_a_lckless_sibling_without_the_lck_file`: the
///    without-lck sibling of the first leg with its lck file gone from the
///    filesystem (unlinked after the open): the deletion's lck-keyed refusal
///    stats the file absent and keys nothing, and the deletion's lck open
///    swallows the absence - no refusal has run when the files are removed
///    under the live sibling on the red path, where `MDBX_BUSY` and the
///    intact data file are expected; the refusal keyed on the data-file
///    identity after the swallowed absence greens the leg;
///  - `data_locks_survive_the_preopen_descriptor_close`: a holder with its
///    locks on the data file, and `mdbx_preopen_snapinfo_exW()`
///    (src/api-env.c) over the same database: the inspection opens a dxb
///    descriptor of a stack environment that is registered nowhere, and its
///    bailout closes it through env_close() -> rthc_remove() -> rthc_drown()
///    -> lck_destroy() - a close of ANY descriptor of the file drops all the
///    classic locks of the process on it. Red: the stack environment has no
///    dxb identity of its own (env_open()'s osal_fileid_by_fd() has no
///    counterpart here), so the neighbor search keys on nothing and the
///    holder's lock is dropped with nobody to take it back; green: the
///    identity is formed at the open the same way, the search finds the
///    holder by it, and the restore returns the lock under the close;
///  - `data_locks_survive_the_holder_close_with_a_lckless_ro_sibling`: a
///    read-only sibling WITHOUT `MDBX_EXCLUSIVE` forced into the without-lck
///    mode by the injected EROFS at the lck open together with the injected
///    read-only answer of the filesystem check
///    (`@anchor:lck-setup-rofs-verdict`, the `fs_rdonly_flag` site - the way
///    a real read-only mount enters the mode, the combination the EACCES
///    branch does not admit): its whole-file lock is restored as the pid
///    byte alone when the form comes from the flags only, and the probe of a
///    byte that is no pid of this process is answered taken where the
///    whole-file extent must refuse it - the oracle takes the extent apart
///    from the byte;
///  - `data_locks_survive_the_holder_close_with_mixed_forms`: three
///    environments of two lock shapes on one database - a holder whose open
///    met a sibling and was downgraded to its pid byte, and a lck-less
///    sibling's whole-file lock - where the close of one holder drops both,
///    and a restore of the first-found neighbor's form alone leaves the
///    other shape gone; the whole-file and the byte probes are answered
///    refused only when both shapes are back;
///  - `data_locks_survive_the_preopen_close_with_a_cooperative_ro_holder`:
///    a cooperative read-only holder WITH its lck (a plain `MDBX_RDONLY`
///    open, no without-lck entry, its open ending downgraded to the pid
///    byte, lck_downgrade(), src/env.c) and the same preopen inspection as
///    the fifth leg: on the pre-fix code the form table gave a cooperative
///    reader nothing at all (the early return of lck_dxb_form_take() took
///    the downgrade for a lockless state, though it leaves the byte of the
///    pid taken as `F_RDLCK`), and the whole-file probe of another process
///    was answered taken; now the reader's byte is taken back in the read
///    pass - the probe at the reader's own byte stays refused, and the byte
///    that is no pid of any process stays free, the form being the byte
///    alone;
///  - `close_returns_under_a_window_contention`: the take of a restored form
///    is non-blocking (`op_setlk()`), for the restore runs under the
///    `rthc_lock()` of the drown that led to it and a blocking take there
///    would wedge every open and close of the process behind a contender
///    that took a conflicting form in the close-to-restore window. The
///    contender is real: a forked child whose blocking `F_SETLKW` of the
///    byte at `kOtherByte` conflicts with the whole-file lock the process
///    holds until the close drops it, and the kernel grants it in the
///    window. The determinism is the testing-API hold of the take's
///    `lck_op()` entry (`mdbx_tst_lck_op_hold_arm()`, the OFD-locks builds
///    alone - the leg skips without it): the parent's releaser thread waits
///    for the contender's grant report and only then releases the held
///    take, so the non-blocking take meets the granted contender whatever
///    the scheduling was. The close returns the take's error, the contended
///    sibling is flagged `ENV_FATAL_ERROR` (its `mdbx_env_info_ex()`
///    answers `MDBX_PANIC`) and the next neighbor's byte form comes back in
///    the same loop. Red on the previous, blocking form of the take: the
///    close hangs inside the restore waiting for the contender's byte,
///    until the unit's own timeout kills it.
///
/// The legs need the probe-bus compiled in (`MDBX_PROBES=ON`, the
/// registration's per-target define for probe-ctl.h++) and activated at
/// runtime (`MDBX_PROBES=1`, exported by the unit's ENVIRONMENT property) to
/// arm the fault sites; the registration builds the unit in the probe-bus
/// configurations only, so the bodies carry no skip of their own - but the
/// ninth leg skips where the testing-API hold of the take (its determinizer)
/// does not exist, the builds without the OFD locks. The case
/// family of the lck-livepid-legacy unit (tests/ut/env/lck-livepid-legacy.c++)
/// runs in the same configurations. POSIX-only: the fork choreography and the
/// classic per-process close rule itself.
///
/// The choreography's children are forked before any environment of the leg
/// is opened, so they inherit no engine state at all - no atfork-drowned
/// handles to dispose of, and no locks of their own processes to confound
/// the probe; the gtest asserts stay in the parent, the children talk
/// through pipes and their exit codes.
///
/// The legs pin the cure per leg: a restore of EVERY neighbor's data-file
/// locks - each in its own shape, the whole-file one for a lck-less or an
/// exclusive neighbor, the pid byte for a cooperative one, read-write or
/// read-only alike - greens the close legs (the second and the third are
/// beyond the refusal cures: a failed-open cleanup and a holder's close are
/// not deletions, and only a restore can return the sibling's lock there;
/// the fifth and the sixth are the same restore reached through the
/// preopen's close and taken apart by the extent probe; the seventh takes
/// the both-shapes restoration apart; the eighth is the same restore for a
/// cooperative read-only holder, its byte taken back alone), and a refusal
/// keyed on the data-file identity greens the first and the fourth - the
/// fourth is beyond any restore, for a proceeding deletion removes the
/// files themselves and nothing is left to restore.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/sigpipe-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <thread>

#include <sys/wait.h>

namespace {

constexpr const char kDb[] = "test-issue-gh0869.db";
constexpr const char kLck[] = "test-issue-gh0869.db-lck";

/// The create-parameters every environment of the unit opens with: besides
/// the file mode, a modest explicit upper bound of the database. Each env
/// maps the db's upper bound, and on the 32-bit legs the RAM-derived default
/// geometry (reasonable_db_maxsize(), src/global.c) exceeds a gigabyte - the
/// legs keep several environments open at once, their maps exhaust the
/// address space and the later opens fail with ENOMEM (issue
/// https://github.com/Mithril-mine/libmdbx-devel/issues/1335). The legs keep
/// no data beyond the meta pages, so the bound costs nothing on the 64-bit
/// legs; the raw C API opens inherit the db's meta geometry, the small upper
/// is inherited with it.
mdbx::env_managed::create_parameters leg_env_parameters() {
  mdbx::env_managed::create_parameters result;
  return result.set_file_mode_bits(0644).set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1));
}

/// One byte from a pipe within `timeout_ms` (EINTR-safe, a bounded wait):
/// the byte, or -1 on a timeout, an error or a closed pipe.
int read_byte_within(const int fd, const int timeout_ms) {
  struct pollfd pfd;
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  int prc;
  do
    prc = poll(&pfd, 1, timeout_ms);
  while (prc < 0 && errno == EINTR);
  if (prc <= 0)
    return -1;
  char byte = 0;
  const ssize_t n = mdbx_tst::xread(fd, &byte, 1);
  return (n == 1) ? (unsigned char)byte : -1;
}

/// The bound of every handshake wait of the choreography, in the scheme of
/// tests/AGENTS.md "Test timeouts": the platform scale and the Valgrind
/// factor, as the CTest timeout of the unit is scaled.
int handshake_ms() { return (int)mdbx_tst_scaled_wait_seconds(5) * 1000; }

/// The whole-file write-lock probe of the data file, i.e. whether the
/// process's classic locks are on it: F_SETLK takes the lock of
/// `lck_seize()`'s shape and reports the outcome. The verdicts: 0 the lock
/// was TAKEN (nothing of the process is on the file - the defect), 1 it was
/// refused (EAGAIN and the sharing-violation class - the sibling's locks are
/// alive), 3+ the probe's own failure.
int probe_child(const char *const path) {
  const int fd = open(path, O_RDWR);
  if (fd < 0)
    return 3;
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = F_WRLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = 0;
  lock.l_len = 0 /* the whole file */;
  const int rc = fcntl(fd, F_SETLK, &lock);
  const int err = errno;
  close(fd);
  if (rc == 0)
    return 0;
  return (err == EAGAIN || err == EACCES || err == EDEADLK) ? 1 : 4;
}

/// The prober: runs the whole-file probe (probe_child() above) at every
/// phase byte of the parent - 'b' the baseline, 'v' the verdict - and
/// reports each verdict as one byte ('0' taken, '1' refused, 'f' a failed
/// probe) through `report_fd`. The parent's EOF (its close of `go_fd`) ends
/// the prober with the exit code 0; a malformed phase or a failed report
/// ends it with 5+.
[[noreturn]] void prober_child(const int go_fd, const int report_fd) {
  for (;;) {
    char phase = 0;
    if (1 != mdbx_tst::xread(go_fd, &phase, 1))
      _exit(0) /* the parent's EOF or a failed read: nothing to report to */;
    if (phase != 'b' && phase != 'v')
      _exit(5);
    const int verdict = probe_child(kDb);
    const char report = (verdict == 0 || verdict == 1) ? (char)('0' + verdict) : 'f';
    if (mdbx_tst::xwrite(report_fd, &report, 1) != 1)
      _exit(6);
    if (phase == 'v')
      _exit(0);
  }
}

/// The contender: takes the lck-file's operational byte (offset 0, the
/// `lck_seize()` exclusive byte) for the parent's refusal - the whole-file
/// lock the deletion takes on its own fresh lck descriptor conflicts with
/// it, as it would with any other process's environment - reports 'h' once
/// holding, and keeps the byte until the parent's byte through `go_fd`.
/// The exit code is 0, or 12+ on a failure.
[[noreturn]] void contender_child(const int go_fd, const int report_fd) {
  const int fd = open(kLck, O_RDWR);
  if (fd < 0)
    _exit(13);
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = F_WRLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = 0;
  lock.l_len = 1;
  if (fcntl(fd, F_SETLK, &lock) != 0) {
    close(fd);
    _exit(12);
  }
  if (mdbx_tst::xwrite(report_fd, "h", 1) != 1) {
    close(fd);
    _exit(15);
  }
  char sink = 0;
  (void)mdbx_tst::xread(go_fd, &sink, 1) /* blocks until the parent releases it */;
  close(fd);
  _exit(0);
}

/// The fork of a choreography child: no environment of the leg is open at
/// the fork, so the child inherits nothing of the engine and owns no lock.
/// The child's path ends in _exit() and drops the parent's ends itself, and
/// the parent drops the ends given away to the child. The reaper is released
/// once the healthy child's pid goes to the caller, and the caller arms its
/// own guard over the returned pid at once - that guard covers the child's
/// whole lifetime, to the end_child() below that it is handed to, so an
/// assertion failure in between kills and reaps the child (tests/AGENTS.md,
/// the hygiene of the choreography children). Returns the child's pid, or -1
/// with a failure recorded.
pid_t fork_choreo_child(void (*const child_body)(int, int), int (&go)[2], int (&report)[2], const char *const what) {
  fflush(nullptr) /* no buffered records into the forked child */;
  const pid_t child = fork();
  if (child < 0) {
    ADD_FAILURE() << what << ": fork, errno " << errno;
    return -1;
  }
  if (child == 0) {
    /* A path that ends in _exit() drops its ends itself: no destructor runs
     * there, and the parent's two are not the child's
     * (tests/support/fd-guard.h++). */
    mdbx_tst::drop_fd(go[1]);
    mdbx_tst::drop_fd(report[0]);
    child_body(go[0], report[1]) /* never returns: _exit()s */;
  }
  mdbx_tst::child_guard reaper(child);
  mdbx_tst::drop_fd(go[0]) /* given away to the child */;
  mdbx_tst::drop_fd(report[1]) /* given away to the child */;
  reaper.release() /* the pid goes to the caller */;
  return child;
}

/// One phase of the prober's choreography: the phase byte to the prober,
/// its verdict byte back, both bounded by the handshake. Returns the verdict
/// byte, or -1 on a timeout/an error, with a failure recorded.
int run_probe_phase(const int go_fd, const int report_fd, const char phase, const char *const what) {
  if (mdbx_tst::xwrite(go_fd, &phase, 1) != 1) {
    ADD_FAILURE() << what << ": the phase byte, errno " << errno;
    return -1;
  }
  const int verdict = read_byte_within(report_fd, handshake_ms());
  if (verdict < 0)
    ADD_FAILURE() << what << ": the prober did not report within the handshake";
  return verdict;
}

/// One probe request of the parameterized prober: the phase byte and the
/// shape of the lock to try - the type (`F_WRLCK`/`F_RDLCK`), the start and
/// the length, `len == 0` being the whole file from `start`. Written and read
/// whole, well under PIPE_BUF: one call each way
/// (tests/support/fd-guard.h++).
struct probe_request {
  char phase;
  int l_type;
  off_t start;
  off_t len;
};

/// The parameterized probe of the data file: whether the requested range can
/// be locked by another process, i.e. whether the process's classic locks
/// leave it free - the extent and the type of the request are what takes a
/// restored whole-file lock apart from a restored pid byte. The verdicts are
/// the whole-file probe's ones.
int probe_child_spec(const char *const path, const probe_request &request) {
  const int fd = open(path, O_RDWR);
  if (fd < 0)
    return 3;
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = (short)request.l_type;
  lock.l_whence = SEEK_SET;
  lock.l_start = request.start;
  lock.l_len = request.len;
  const int rc = fcntl(fd, F_SETLK, &lock);
  const int err = errno;
  close(fd);
  if (rc == 0)
    return 0;
  return (err == EAGAIN || err == EACCES || err == EDEADLK) ? 1 : 4;
}

/// The parameterized prober: runs the request's probe at every message of
/// the parent and reports the verdict as one byte ('0' taken, '1' refused,
/// 'f' a failed probe) through `report_fd`; the phase 'v' ends it after the
/// report. The parent's EOF (its close of `go_fd`) ends the prober with the
/// exit code 0; a malformed request or a failed report ends it with 5+.
[[noreturn]] void prober_child_spec(const int go_fd, const int report_fd) {
  for (;;) {
    probe_request request = {};
    if (sizeof(request) != (size_t)mdbx_tst::xread(go_fd, &request, sizeof(request)))
      _exit(0) /* the parent's EOF or a failed read: nothing to report to */;
    if (request.phase != 'b' && request.phase != 'w' && request.phase != 'v')
      _exit(5);
    const int verdict = probe_child_spec(kDb, request);
    const char report = (verdict == 0 || verdict == 1) ? (char)('0' + verdict) : 'f';
    if (mdbx_tst::xwrite(report_fd, &report, 1) != 1)
      _exit(6);
    if (request.phase == 'v')
      _exit(0);
  }
}

/// One phase of the parameterized prober's choreography: the request whole,
/// its verdict byte back, both bounded by the handshake. Returns the verdict
/// byte, or -1 on a timeout/an error, with a failure recorded.
int run_probe_phase_spec(const int go_fd, const int report_fd, const char phase, const int l_type, const off_t start,
                         const off_t len, const char *const what) {
  /* Zeroed first, as the prober child's copy is: the aggregate form leaves
   * the struct's padding uninitialized, and the request travels whole
   * through the pipe - memcheck flags the write of the untouched bytes. */
  probe_request request = {};
  request.phase = phase;
  request.l_type = l_type;
  request.start = start;
  request.len = len;
  if (mdbx_tst::xwrite(go_fd, &request, sizeof(request)) != (ssize_t)sizeof(request)) {
    ADD_FAILURE() << what << ": the request, errno " << errno;
    return -1;
  }
  const int verdict = read_byte_within(report_fd, handshake_ms());
  if (verdict < 0)
    ADD_FAILURE() << what << ": the prober did not report within the handshake";
  return verdict;
}

/// A byte of the data file that is no pid of any process: beyond every pid
/// (the byte forms sit at the offsets of the pids - lck_downgrade() and
/// lck_upgrade() leave or take the byte at `env->pid` on the data file,
/// src/lck-posix.c, and a pid stays under the kernel's `pid_max`, 2^22 on
/// Linux and under 10^5 on the BSDs and macOS), yet inside the extent the
/// whole-file forms cover - `lck_seize()` takes `[0, OFF_T_MAX)` on the data
/// file, and 2^23 lies far inside that extent on every leg: the 32-bit
/// `off_t` formula of src/osal/osal.h gives `0x7FFF0000`, more than 250
/// times 2^23. So a probe of this byte answers about the extent
/// of the process's locks (a whole-file form covers it, a pid byte does
/// not), never about the byte some pid holds.
constexpr off_t kOtherByte = (off_t)1 << 23;

/// The contender of the contention leg: waits for the parent's 'l' order
/// byte through `go_fd` - the request may be placed only behind the
/// whole-file lock the leg baselines first, or it would be granted at once
/// and block the sibling's own seize instead - reports 'p' once it is about
/// to place its request, then takes the byte at `kOtherByte` of the data
/// file with a BLOCKING `F_SETLKW` - refused while the process holds its
/// whole-file lock, granted in the window the holder's close opens (the
/// drop wakes the waiter), reported 'g' once granted - and keeps the byte
/// until the parent's release byte through `go_fd`. The grant report is
/// what the parent's releaser thread waits for before it releases the held
/// take (the leg's determinism), so a failed or dead contender is seen
/// instead of a false green. The exit code is 0, or 12+ on a failure.
[[noreturn]] void contender_byte_child(const int go_fd, const int report_fd) {
  char order = 0;
  if (1 != mdbx_tst::xread(go_fd, &order, 1) || order != 'l')
    _exit(14) /* the parent's order to place the request */;
  const int fd = open(kDb, O_RDWR);
  if (fd < 0)
    _exit(13);
  struct flock lock;
  memset(&lock, 0, sizeof(lock));
  lock.l_type = F_WRLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = kOtherByte;
  lock.l_len = 1;
  if (mdbx_tst::xwrite(report_fd, "p", 1) != 1) {
    close(fd);
    _exit(15);
  }
  if (fcntl(fd, F_SETLKW, &lock) != 0) {
    close(fd);
    _exit(12);
  }
  if (mdbx_tst::xwrite(report_fd, "g", 1) != 1) {
    close(fd);
    _exit(15);
  }
  char sink = 0;
  (void)mdbx_tst::xread(go_fd, &sink, 1) /* blocks until the parent releases it */;
  close(fd);
  _exit(0);
}

/// The end of a choreography child: the release byte to it (the prober ends
/// by the EOF of its `go_fd` instead), the bounded wait, a clean exit
/// expected. The reaper is the caller's guard, armed over the pid since the
/// fork and covering the child's whole lifetime; a hung child is killed and
/// reaped by it here instead of staying a zombie.
void end_child(const pid_t child, mdbx_tst::child_guard &reaper, int &go_fd, const char release,
               const char *const what) {
  if (release) {
    if (mdbx_tst::xwrite(go_fd, &release, 1) != 1)
      ADD_FAILURE() << what << ": the release byte, errno " << errno;
  } else {
    mdbx_tst::drop_fd(go_fd) /* the child ends by the EOF */;
  }
  int status = 0;
  if (!mdbx_tst::waited_status_within(child, &status, mdbx_tst_scaled_wait_seconds(10))) {
    ADD_FAILURE() << what << " hangs";
    return /* the reaper's destructor kills and reaps it */;
  }
  reaper.release();
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << what << " failed";
}

} // namespace

/* The delete's dxb close of the first path, with the refusal that reaches it
 * only after both descriptors were opened. The exclusive without-lck
 * environment is invisible to the refusal lookup by the lck-file identity
 * (no published lck descriptor to be found by), so the deletion opens its
 * own dxb descriptor and refuses on the contender's byte of the lck-file -
 * and the close of that descriptor drops the sibling's whole-file lock, with
 * no dxb-side restore anywhere. Green: the refusal keyed on the data-file
 * identity answers before the deletion's own dxb descriptor is opened, so
 * the close that drops nothing stays the only one, and the sibling's
 * whole-file lock survives it. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_refused_delete_close) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* A first environment creates the files and closes: the without-lck
   * environment below opens against real meta pages, and the contender has
   * an lck-file to take the operational byte of. Its open also makes the
   * process's one-shot choice of the fcntl op-codes, classic by the guard's
   * flag. */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The prober and the contender are forked while the process holds no
   * environment: the children inherit nothing of the engine, and their own
   * processes hold no lock the probe could mistake for the sibling's. The
   * sigpipe guard is armed before any of them can be released by a write. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  mdbx_tst::pipes_guard<2> contender_pipes;
  ASSERT_TRUE(contender_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t contender =
      fork_choreo_child(contender_child, contender_pipes.ends[0], contender_pipes.ends[1], "the contender");
  ASSERT_GE(contender, 0);
  mdbx_tst::child_guard contender_reaper(contender) /* covers the pid to its end_child() */;
  ASSERT_EQ('h', read_byte_within(contender_pipes.ends[1][0], handshake_ms()))
      << "the contender did not take the lck-file's byte";

  /* The exclusive read-only sibling forced into the without-lck mode by the
   * fault site at the lck open (`@anchor:lck-setup-eaccess-exclusive-branch`:
   * the F_ISSET of `MDBX_RDONLY | MDBX_EXCLUSIVE` admits the EACCES, and
   * `@anchor:lck-setup-without-lck-entry` zeroes the lck-fileid and leaves
   * the lck descriptor unpublished); the seize (src/lck-posix.c,
   * lck_seize()) takes the whole-file classic shared lock of the data file
   * as the only gate. Raw C API: a handle whose open is forced through a
   * fault site and whose robbed state the defect may leave behind has no
   * managed counterpart. On the paths the test takes it is closed below; a
   * failed check in between leaves it open until the process ends. */
  MDBX_env *holder = nullptr;
  {
    /* The arming is scoped to the open: only the holder's lck open must
     * fail, loudly when the bus is not activated at runtime. */
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&holder));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(holder, kDb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0))
        << "the exclusive open did not survive the injected lck-open failure (the without-lck entry)";
  }
  /* The engagement check of the without-lck mode (tests/AGENTS.md, the
   * chmod-induction's behavioral pair): without it the whole choreography
   * would prove nothing, for a locked-mode holder would be seen - and
   * refused before any descriptor is opened - by the deletion's lookup. */
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(holder, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the exclusive environment is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected failure did not reach the lck open";

  /* The baseline: the sibling's whole-file lock is on the data file, and a
   * fresh opener of another process is kept out by it. Without this the
   * verdict below would prove nothing - the lock might never have been
   * there. */
  ASSERT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', "the baseline probe"))
      << "the without-lck exclusive environment does not hold the whole-file lock of the data file";

  /* The deletion: the refusal lookup sees no sibling (the without-lck holder
   * has no published lck descriptor), both descriptors are opened, the
   * whole-file lock of the lck-file conflicts with the contender's byte and
   * the deletion answers MDBX_BUSY with the files intact - but its own dxb
   * descriptor is closed on the refusal path, and that close is the drop. */
  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the refused delete removed the data file";
  ASSERT_EQ(0, access(kLck, F_OK)) << "the refused delete removed the lock file";

  /* The contender is released and reaped before the verdict: its byte is on
   * the lck-file, not on the data file, so the verdict probe is its own. */
  end_child(contender, contender_reaper, contender_pipes.ends[0][1], 'r', "the contender");

  EXPECT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', "the verdict probe"))
      << "the live without-lck sibling's whole-file lock of the data file did not survive the refused delete's "
         "close of its own dxb descriptor (the plain osal_closefile(dxb_handle), no restore): the defect's first "
         "path";

  /* The sibling ends in the ordinary way: its close seizes the data file's
   * lock through its own descriptor, which a process can always do for
   * itself, and the lck file is not the without-lck holder's to unlock. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(holder));
  holder = nullptr;

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The failed-open cleanup of the second path: an open refused after its dxb
 * descriptor was opened and before any lck descriptor was published, whose
 * cleanup closes the doomed dxb descriptor with no inprocess_neighbor found
 * (the gate of rthc_drown(), src/rthc.c) and no dxb-side restore
 * (`classic_locks_p() && inprocess_neighbor` of lck_destroy(),
 * src/lck-posix.c) - the holder's lock is dropped by that very close.
 * Green: the neighbor search keyed on the data-file identity reaches past
 * the unpublished lck descriptor, and the restore under the close takes the
 * holder's lock back. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_failed_open_cleanup) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* The prober is forked while the process holds no environment: it inherits
   * nothing of the engine. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The holder is a plain environment of this process; its open ends
   * downgraded to the byte of the process (lck_downgrade() at the open,
   * src/env.c), and that byte is the holder's only classic lock on the data
   * file - a write transaction itself takes only the lock-file mutex
   * (lck_txn_lock(), src/lck-posix.c), and the whole-file shape belongs to
   * lck_upgrade(), whose only caller is mdbx_env_set_flags(). The whole-file
   * probe below is refused by that byte alone. */
  mdbx::env_managed holder(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                           false);
  mdbx::txn_managed txn = holder.start_write();
  EXPECT_TRUE(txn);

  /* The baseline: the holder's byte is on the data file, and a fresh opener
   * of another process is kept out by it. */
  ASSERT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', "the baseline probe"))
      << "the holder does not hold the byte of the process on the data file";

  /* The second open of the same database passes the neighbors-check (the
   * legacy mode allows it), opens its own dxb descriptor, and its lck open
   * is forced to fail with EACCES: the flags are neither MDBX_RDONLY nor
   * MDBX_EXCLUSIVE, so the injected failure takes the switch's default
   * branch and refuses the open - which returns the error with lazy_fd
   * open and no lck descriptor published
   * (`@anchor:env-open-lck-rc-propagate`). The arming is scoped to the
   * doomed open, loudly failing when the bus is not activated at runtime. */
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    MDBX_env *doomed = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&doomed));
    EXPECT_EQ(MDBX_EACCESS, mdbx_env_open(doomed, kDb, MDBX_NOSUBDIR, 0644))
        << "the injected lck-open failure did not reach the doomed open";
    EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(doomed));
  }

  /* The cleanup ran inside mdbx_env_close() above: rthc_drown() found no
   * inprocess_neighbor behind its `env->lck_mmap.fd != INVALID_HANDLE_VALUE`
   * gate, and lck_destroy() closed the doomed environment's dxb descriptor
   * without the restore - the holder's byte went with it. */
  EXPECT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', "the verdict probe"))
      << "the live holder's lock of the data file did not survive the failed-open cleanup (the close of the "
         "doomed environment's dxb descriptor with no inprocess_neighbor found): the defect's second path";

  /* The holder ends in the ordinary way: the unlock of a dropped lock
   * answers nothing, and the holder's own lck-file bytes are intact - the
   * doomed open never touched them. */
  ASSERT_NO_THROW(txn.abort());
  ASSERT_NO_THROW(holder.close());

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The close of a holder with a published lck descriptor beside a without-lck
 * sibling, the third path: the legacy multi-open lets the two coexist on one
 * database, and the sibling's lck open genuinely failed (the fault site, the
 * exclusive read-only entry) leaving it with no published lck descriptor.
 * The lck-keyed neighbor search of rthc_drown() behind the holder's
 * published-descriptor gate finds nobody, and the close of the holder's dxb
 * descriptor drops the sibling's whole-file lock with nobody to restore it.
 * Green: the dxb-keyed fallback of the same branch hands the sibling to the
 * restore, and the whole-file lock is taken back under the close. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_holder_close_with_a_lckless_sibling) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* A first environment creates the files and closes: the without-lck
   * sibling below opens against real meta pages, and its lck open fails on a
   * real lck-file (the fault site, not an absence). Its open also makes the
   * process's one-shot choice of the fcntl op-codes, classic by the guard's
   * flag. */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The prober is forked while the process holds no environment: it inherits
   * nothing of the engine, and its own process holds no lock the probe could
   * mistake for the sibling's. The sigpipe guard is armed first. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The holder is a plain environment of this process with its lck descriptor
   * published; the legacy multi-open lets it coexist with the sibling below. */
  mdbx::env_managed holder(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                           false);

  /* The exclusive read-only sibling forced into the without-lck mode by the
   * fault site at the lck open, the same way the first leg's one is (raw C
   * API, the reasons of the first leg). */
  MDBX_env *sibling = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&sibling));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(sibling, kDb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0))
        << "the exclusive open did not survive the injected lck-open failure (the without-lck entry)";
  }
  /* The engagement check of the without-lck mode, the first leg's one. */
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the sibling is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected failure did not reach the lck open";

  /* The baseline: the sibling's whole-file lock is on the data file, and a
   * fresh opener of another process is kept out by it. */
  ASSERT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', "the baseline probe"))
      << "the without-lck exclusive sibling does not hold the whole-file lock of the data file";

  /* The holder's close: its lck-keyed neighbor search skips the without-lck
   * sibling (no published lck descriptor to be found by), and the close of
   * the holder's dxb descriptor drops the sibling's whole-file lock. */
  ASSERT_NO_THROW(holder.close());

  EXPECT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', "the verdict probe"))
      << "the live without-lck sibling's whole-file lock of the data file did not survive the lck-holder's close "
         "(the lck-keyed search found nobody, no dxb restore ran): the defect's third path";

  /* The sibling ends in the ordinary way: its close seizes the data file's
   * lock through its own descriptor, which a process can always do for
   * itself, and the lck file is not the without-lck holder's to unlock. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(sibling));
  sibling = nullptr;

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The deletion under a without-lck sibling whose lck-file is gone from the
 * filesystem, the fourth path: the deletion's lck-keyed refusal stats the
 * file absent and keys nothing, and the deletion's own lck open swallows the
 * absence - so no refusal has run when the files are removed under the live
 * sibling holding the whole-file lock of the data file. Green: the refusal
 * keyed on the data-file identity runs after the swallowed absence - where
 * the lck-file is genuinely gone, the data file is the only key that
 * reaches the sibling - and answers `MDBX_BUSY` with the files intact. */
TEST(sibling_dxb_locks_gh0869, delete_refuses_under_a_lckless_sibling_without_the_lck_file) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The exclusive read-only sibling forced into the without-lck mode by the
   * fault site at the lck open, the same way the first leg's one is (raw C
   * API, the reasons of the first leg). */
  MDBX_env *sibling = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&sibling));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(sibling, kDb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0))
        << "the exclusive open did not survive the injected lck-open failure (the without-lck entry)";
  }
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the sibling is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected failure did not reach the lck open";

  /* The sibling's lck-file is removed from the filesystem: the sibling's lck
   * open failed (it has no descriptor of the file), nobody else holds it, and
   * the deletion's stat of it answers "absent". */
  ASSERT_EQ(0, unlink(kLck)) << "unlink, errno " << errno;

  /* The refusal must key on the data file's identity where the lck-file's
   * identity is absent: the sibling is registered on that data file, the
   * deletion answers MDBX_BUSY and removes nothing. */
  EXPECT_EQ(MDBX_BUSY, mdbx_env_delete(kDb, MDBX_ENV_ENSURE_UNUSED));
  ASSERT_EQ(0, access(kDb, F_OK)) << "the delete removed the data file under the live without-lck sibling";

  /* The sibling ends in the ordinary way. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(sibling));
  sibling = nullptr;
}

/* The preopen inspection of the fifth path: mdbx_preopen_snapinfo_exW()
 * (src/api-env.c) opens a dxb descriptor of its stack environment - an
 * environment registered nowhere, with no lck descriptor and no dxb identity
 * of its own on the red path - and its bailout closes the descriptor through
 * env_close() -> rthc_remove() -> rthc_drown() -> lck_destroy(). The close
 * drops all the classic locks of the process on the data file, the live
 * holder's among them; on the red path the neighbor search of rthc_drown()
 * keys on nothing (no dxb identity), and the holder's lock is gone behind a
 * succeeding inspection. Green: the identity is formed at the open the same
 * way env_open() forms it, the search finds the holder by it, and the
 * restore takes the holder's lock back under the close. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_preopen_descriptor_close) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* The prober is forked while the process holds no environment: it inherits
   * nothing of the engine. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The holder is a plain environment of this process; its open creates the
   * files and makes the process's one-shot choice of the fcntl op-codes,
   * classic by the guard's flag. */
  mdbx::env_managed holder(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                           false);

  /* The baseline: the holder's locks are on the data file, and a fresh opener
   * of another process is kept out by them. */
  ASSERT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', "the baseline probe"))
      << "the holder does not hold the lock of the data file";

  /* The inspection over the same database: it must succeed and leave the
   * holder's lock alive - a preopen inspection is a read-only look, and the
   * only state it touches is the descriptor it closes on its way out. */
  MDBX_envinfo info = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_preopen_snapinfo_ex(kDb, MDBX_PREOPEN_LEGACY, &info, sizeof(info)))
      << "the preopen inspection failed";

  EXPECT_EQ('1', run_probe_phase(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', "the verdict probe"))
      << "the live holder's lock of the data file did not survive the preopen inspection's close of its stack "
         "environment's dxb descriptor (no dxb identity keyed the neighbor search of rthc_drown()): the defect's "
         "preopen path";

  /* The holder ends in the ordinary way. */
  ASSERT_NO_THROW(holder.close());

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The lock shape of the sixth path: a holder's close beside a read-only
 * sibling that entered the without-lck mode WITHOUT `MDBX_EXCLUSIVE` - the
 * `@anchor:lck-setup-rofs-verdict` entry, forced here by the injected EROFS
 * at the lck open together with the injected read-only answer of the
 * filesystem check (the `fs_rdonly_flag` site), the way a real read-only
 * mount enters it and the combination the EACCES branch does not admit. The
 * sibling's seize takes the whole-file shared lock of the data file, and the
 * close of the holder's dxb descriptor drops it; on the red path the
 * restored form comes from the flags only and puts the pid byte back alone,
 * so the whole-file extent stays open - the probe of a byte that is no pid
 * of this process is answered taken where the extent must refuse it. Green:
 * a lck-less neighbor is restored by its whole-file form, and the same probe
 * is refused. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_holder_close_with_a_lckless_ro_sibling) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* A first environment creates the files and closes: the without-lck
   * sibling below opens against real meta pages and a real lck-file (both
   * fault sites inject answers over objects that exist). */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The parameterized prober is forked while the process holds no
   * environment: it inherits nothing of the engine. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child_spec, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The holder is a plain environment of this process with its lck descriptor
   * published; the legacy multi-open lets it coexist with the sibling below. */
  mdbx::env_managed holder(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                           false);

  /* The read-only sibling without MDBX_EXCLUSIVE, into the without-lck mode
   * by the two injected answers (raw C API: a handle whose open is forced
   * through fault sites and whose robbed state the defect may leave behind
   * has no managed counterpart; on the paths the test takes it is closed
   * below, a failed check in between leaves it open until the process
   * ends). */
  MDBX_env *sibling = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EROFS);
    mdbx_tst::arm_fault("fs_rdonly_flag", 1 /* ST_RDONLY, the ro-mount answer of the statvfs check */);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces", "fs_rdonly_flag"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&sibling));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(sibling, kDb, MDBX_NOSUBDIR | MDBX_RDONLY, 0))
        << "the read-only open did not survive the injected lck-open failure (the rofs without-lck entry)";
  }
  /* The engagement check of the without-lck mode, the first leg's one. */
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the sibling is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected answers did not reach the lck open";

  /* The baseline: the sibling's whole-file lock covers the byte that is no
   * pid of this process, and a fresh opener of another process is refused
   * there. */
  ASSERT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', F_WRLCK, kOtherByte, 1,
                                      "the baseline probe"))
      << "the without-lck read-only sibling does not hold the whole-file lock of the data file";

  /* The holder's close: its lck-keyed neighbor search skips the lck-less
   * sibling (no published lck descriptor to be found by), the dxb-keyed
   * fallback finds it, and the form of the restore is what the leg pins:
   * from the flags only the pid byte comes back, the whole-file extent
   * stays open. */
  ASSERT_NO_THROW(holder.close());

  EXPECT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', F_WRLCK, kOtherByte, 1,
                                      "the verdict probe"))
      << "the live without-lck read-only sibling's whole-file lock of the data file did not survive the holder's "
         "close as a whole (the restored form covered the pid byte alone, the extent stayed open): the defect's "
         "form path";

  /* The sibling ends in the ordinary way. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(sibling));
  sibling = nullptr;

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The lock shapes of the seventh path: three environments of two shapes on
 * one database under the legacy multi-open - cooperative holders (plain
 * read-write environments whose open ends downgraded to the pid byte of the
 * process, lck_downgrade() at the open, src/env.c) and an exclusive
 * read-only lck-less sibling whose whole-file lock is the only gate (the
 * lck-less form). The process's classic locks on one file are one merged
 * state: the lck-less sibling's whole-file take is the last one, so the
 * pre-close state is its whole-file form alone (the open paths collapse the
 * shapes into the last take - that is why the byte has no baseline probe
 * here). The close of a holder drops ALL the classic locks of the process
 * on the data file, and a restore of the first-found neighbor's form alone -
 * the lck-keyed search finds the with-lck holder and its flags give the pid
 * byte - leaves the lck-less sibling's whole-file form gone. Green: every
 * neighbor is restored in its own shape - the whole-file form and the byte
 * form together, which the open paths alone never reach - and both probes
 * are refused. The parameterized prober takes the shapes apart: the write
 * probe of the byte that is no pid of this process answers about the
 * whole-file form, the read probe of the process's own byte - about the
 * byte form. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_holder_close_with_mixed_forms) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* A first environment creates the files and closes. */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The parameterized prober is forked while the process holds no
   * environment: it inherits nothing of the engine. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child_spec, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The cooperative holders: plain read-write environments, each ending its
   * open downgraded to the pid byte. The lck-less sibling of the whole-file
   * form: the exclusive read-only environment forced into the without-lck
   * mode by the fault site at the lck open, the same way the third leg's one
   * is; its open is the last take, so the pre-close state is its whole-file
   * form. */
  mdbx::env_managed holder_first(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                                 false);
  mdbx::env_managed holder_byte(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                                false);
  MDBX_env *sibling = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&sibling));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(sibling, kDb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0))
        << "the exclusive open did not survive the injected lck-open failure (the without-lck entry)";
  }
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the sibling is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected failure did not reach the lck open";

  /* The baseline: the whole-file form is on the data file, and a fresh
   * opener of another process is refused at the byte that is no pid of this
   * process. */
  ASSERT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', F_WRLCK, kOtherByte, 1,
                                      "the whole-file baseline probe"))
      << "the lck-less sibling does not hold the whole-file lock of the data file";

  /* The close of the first holder, whose published lck descriptor keys the
   * lck-side search: the search finds the cooperative holder (the byte
   * form), and the close drops the whole merged state - the lck-less
   * sibling's whole-file lock has nobody to take it back but the restore of
   * every neighbor. */
  ASSERT_NO_THROW(holder_first.close());

  EXPECT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'w', F_WRLCK, kOtherByte, 1,
                                      "the whole-file verdict probe"))
      << "the live lck-less sibling's whole-file lock of the data file did not survive the holder's close (only "
         "the first-found neighbor's form was restored): the defect's shapes path";
  EXPECT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', F_RDLCK, getpid(), 1,
                                      "the byte verdict probe"))
      << "the cooperative holder's pid byte of the data file did not come back with the restore of every neighbor";

  /* The sibling ends in the ordinary way: its close hands the still-living
   * cooperative holder to the restore, and the holder ends after it. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(sibling));
  sibling = nullptr;
  ASSERT_NO_THROW(holder_byte.close());

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The cooperative read-only holder with its lck, the eighth path: a plain
 * `MDBX_RDONLY` environment (no `MDBX_EXCLUSIVE`, no without-lck entry - its
 * lck-file opens) ends its open downgraded to the byte of the process,
 * `lck_downgrade()` at the open (src/env.c): the unlock runs around the byte
 * and the byte itself stays taken as `F_RDLCK`, the reader's only lock on
 * the data file. The preopen inspection over the same database (the fifth
 * leg's close path) drops ALL the classic locks of the process on the data
 * file, the reader's byte among them; on the pre-fix code the form table
 * answered a cooperative reader with nothing at all (the early return took
 * the downgrade for a lockless state), so the whole-file probe of another
 * process was answered taken. Green: the reader's byte is taken back in the
 * read pass, and the extent probes prove the form is the byte alone - the
 * probe at the reader's own byte stays refused, and the byte that is no pid
 * of any process stays free. */
TEST(sibling_dxb_locks_gh0869, data_locks_survive_the_preopen_close_with_a_cooperative_ro_holder) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* A first environment creates the files and closes: the read-only holder
   * below opens against an existing database. */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The parameterized prober is forked while the process holds no
   * environment: it inherits nothing of the engine. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child_spec, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  /* The cooperative read-only holder: a plain MDBX_RDONLY open with its lck
   * published, its open ending downgraded to the byte of the process. */
  mdbx::env_managed holder(kDb, leg_env_parameters(), mdbx::operate_parameters().readonly(), false);

  /* The baseline of the reader's form: the whole-file probe is refused at
   * the reader's own byte, and the byte that is no pid of any process is
   * free - the downgrade left the byte alone, the extent is not held.
   * Without this pair the verdict below would prove nothing: the byte might
   * never have been there, or the extent might have been held instead. */
  ASSERT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', F_WRLCK, getpid(), 1,
                                      "the byte baseline probe"))
      << "the cooperative read-only holder does not hold even the byte of the process on the data file";
  ASSERT_EQ('0', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'w', F_WRLCK, kOtherByte, 1,
                                      "the extent baseline probe"))
      << "the read-only holder holds more than the byte of the process on the data file";

  /* The inspection over the same database: it must succeed and leave the
   * holder's byte alive - a preopen inspection is a read-only look, and the
   * only state it touches is the descriptor it closes on its way out. */
  MDBX_envinfo info = {};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_preopen_snapinfo_ex(kDb, MDBX_PREOPEN_LEGACY, &info, sizeof(info)))
      << "the preopen inspection failed";

  EXPECT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'w', F_WRLCK, getpid(), 1,
                                      "the byte verdict probe"))
      << "the live read-only holder's byte of the data file did not survive the preopen inspection's close of its "
         "stack environment's dxb descriptor (the form of a cooperative reader was taken for nothing): the defect's "
         "cooperative-reader path";
  EXPECT_EQ('0', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', F_WRLCK, kOtherByte, 1,
                                      "the extent verdict probe"))
      << "the restored form of the read-only holder covers more than the byte of the process";

  /* The holder ends in the ordinary way. */
  ASSERT_NO_THROW(holder.close());

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}

/* The contention in the close-to-restore window, the ninth path: the close
 * of an environment drops ALL the classic locks of the process on the data
 * file, and until the restore loop takes the neighbors' forms back there is
 * a window where another process can take a conflicting lock - the take of
 * the restored form is therefore NON-BLOCKING (`op_setlk()`,
 * lck_dxb_form_take(), src/lck-posix.c): the restore runs under the
 * `rthc_lock()` of the drown that led to it, where a blocking take waiting
 * for that contender would wedge every open and close of the process. A
 * contention is a FAILED restore of that neighbor - the close still returns
 * (with the take's error as the outcome, the result having been clean), the
 * contended neighbor is flagged `ENV_FATAL_ERROR` and the loop goes on with
 * the other neighbors, whose forms come back all the same.
 *
 * The contender is real, and the window is made deterministic: the forked
 * contender asks for the byte at `kOtherByte` with a blocking `F_SETLKW`
 * (conflicting with the whole-file lock the process holds until the close
 * drops it), and the parent's releaser thread waits for the contender's
 * grant report before it releases the testing-API hold of the take's
 * `lck_op()` entry (`mdbx_tst_lck_op_hold_arm()`) - so the non-blocking take
 * is decided strictly after the grant, whatever the scheduling was. The hold
 * exists in the OFD-locks builds alone; without it the leg skips, for the
 * window cannot be pinned deterministically there.
 *
 * Red on the previous, blocking form of the take: the close hung inside the
 * restore (the blocking take waited for the contender's byte, the contender
 * waited for the parent's release byte), until the unit's own timeout killed
 * it. */
TEST(sibling_dxb_locks_gh0869, close_returns_under_a_window_contention) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  /* The hold of the next lck_op() entry is the leg's determinizer; it exists
   * in the OFD-locks builds alone. The probe arming is released at once: a
   * consumed hold with the release set up front holds nothing. */
  if (mdbx_tst_lck_op_hold_arm() == MDBX_ENOSYS)
    GTEST_SKIP() << "no fcntl op-codes hold in this build (no OFD locks)";
  mdbx_tst_lck_op_hold_release();

  /* A first environment creates the files and closes: the without-lck
   * environments below open against real meta pages, the contender has the
   * data file to take the byte of, and the choice of the fcntl op-codes is
   * made classic by the guard's flag. */
  {
    mdbx::env_managed creator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    ASSERT_NO_THROW(creator.close());
  }

  /* The prober and the contender are forked while the process holds no
   * environment, and the contender stays at its wait for the parent's order:
   * its blocking request is placed only after the baseline below proved the
   * sibling's whole-file lock is on, so it cannot be granted before the
   * holder's close drops that lock, whichever syscall ordering the kernels
   * choose. The sigpipe guard is armed before any of them can be released by
   * a write. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx_tst::pipes_guard<2> probe_pipes;
  ASSERT_TRUE(probe_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t prober = fork_choreo_child(prober_child_spec, probe_pipes.ends[0], probe_pipes.ends[1], "the prober");
  ASSERT_GE(prober, 0);
  mdbx_tst::child_guard prober_reaper(prober) /* covers the pid to its end_child() */;

  mdbx_tst::pipes_guard<2> contender_pipes;
  ASSERT_TRUE(contender_pipes.make()) << "pipe() failed, errno " << errno;
  const pid_t contender =
      fork_choreo_child(contender_byte_child, contender_pipes.ends[0], contender_pipes.ends[1], "the contender");
  ASSERT_GE(contender, 0);
  mdbx_tst::child_guard contender_reaper(contender) /* covers the pid to its end_child() */;

  /* The contended neighbor: the exclusive read-only sibling forced into the
   * without-lck mode by the fault site at the lck open (the first leg's
   * entry, raw C API for the same reasons), whose whole-file form is what
   * the contender's byte conflicts with. The registered order puts it first
   * in the restore loop's table walk. */
  MDBX_env *sibling = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EACCESS);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&sibling));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(sibling, kDb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0))
        << "the exclusive open did not survive the injected lck-open failure (the without-lck entry)";
  }
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the sibling is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected failure did not reach the lck open";

  /* The neighbor after the contended one: a cooperative read-write holder
   * whose byte form is disjoint from the contender's byte - the same loop
   * restores it while the contended neighbor's take fails. */
  mdbx::env_managed cooperator(kDb, leg_env_parameters(), mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                               false);

  /* The environment whose close makes the window: a read-only lck-less one
   * (the sixth leg's rofs entry, raw C API for the same reasons) - with no
   * published lck descriptor, so neither the lck-livepid clear nor any other
   * `lck_op()` entry of its cleanup can consume the armed hold before the
   * restore's take does. */
  MDBX_env *holder = nullptr;
  {
    mdbx_tst::arm_fault("lck_setup_eacces", MDBX_EROFS);
    mdbx_tst::arm_fault("fs_rdonly_flag", 1 /* ST_RDONLY, the ro-mount answer of the statvfs check */);
    const mdbx_tst::faults_guard faults({"lck_setup_eacces", "fs_rdonly_flag"});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&holder));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(holder, kDb, MDBX_NOSUBDIR | MDBX_RDONLY, 0))
        << "the read-only open did not survive the injected lck-open failure (the rofs without-lck entry)";
  }
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(holder, nullptr, &info, sizeof(info)));
  ASSERT_EQ(INT32_MAX, info.mi_numreaders)
      << "the holder is not in the without-lck mode (mi_numreaders " << info.mi_numreaders
      << "): the probe-bus is not activated at runtime, or the injected answers did not reach the lck open";

  /* The baseline: the whole-file form of the sibling is on the data file,
   * and the contender's request is still waiting behind it. */
  ASSERT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'b', F_WRLCK, 0, 0,
                                      "the whole-file baseline probe"))
      << "the without-lck exclusive sibling does not hold the whole-file lock of the data file";

  /* The contender's blocking request goes out now, behind the baselined
   * whole-file lock: it cannot be granted before the holder's close drops
   * it. The 'p' report says the request is being placed - before or during
   * the holder's close is all the same, for the take is held until the
   * grant is reported. */
  ASSERT_EQ(1, mdbx_tst::xwrite(contender_pipes.ends[0][1], "l", 1))
      << "the order byte to the contender, errno " << errno;
  ASSERT_EQ('p', read_byte_within(contender_pipes.ends[1][0], handshake_ms()))
      << "the contender did not reach its blocking request";

  /* The hold is armed for the next `lck_op()` entry of this process - the
   * restore's take, for nothing between the arming and the close runs one:
   * the holder is lck-less, its cleanup takes the search branch of
   * rthc_drown() with no lck-livepid clear, and lck_destroy() reaches the
   * closes with the neighbor handed in. The releaser thread reads the
   * contender's grant report and only then releases the take; a dead or
   * failed contender releases it all the same, and the leg fails on the
   * grant check instead of hanging. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_lck_op_hold_arm());
  std::atomic<int> granted(0);
  std::thread releaser([&granted, &contender_pipes]() {
    const int report = read_byte_within(contender_pipes.ends[1][0], handshake_ms() * 4);
    if (report == 'g')
      granted.store(1, std::memory_order_release);
    mdbx_tst_lck_op_hold_release() /* the take proceeds whatever the answer was */;
  });

  /* The close: its dxb close drops all the process's classic locks of the
   * file - the contender is granted in the window - and the non-blocking
   * take of the sibling's whole-file form meets the granted contender: a
   * failed restore. The loop goes on, and the cooperator's byte form is
   * taken back by the same close. A failing env_close is reported by
   * mdbx_env_close_ex() as `MDBX_PANIC`; the take's own code is in the log. */
  const int close_rc = mdbx_env_close(holder);
  releaser.join();
  holder = nullptr;

  EXPECT_EQ(1, granted.load(std::memory_order_acquire))
      << "the contender was not granted in the close-to-restore window";
  EXPECT_EQ(MDBX_PANIC, close_rc)
      << "the close of an environment returned success although the sibling's form could not be taken back under "
         "the contender's lock";

  /* The contender's byte is released before the verdict probes: it holds the
   * byte at kOtherByte, not any form of the neighbors. */
  end_child(contender, contender_reaper, contender_pipes.ends[0][1], 'r', "the contender");

  /* The neighbor after the contended one got its form from the same loop:
   * the byte probe of the cooperator is answered refused. */
  EXPECT_EQ('1', run_probe_phase_spec(probe_pipes.ends[0][1], probe_pipes.ends[1][0], 'v', F_WRLCK, getpid(), 1,
                                      "the byte verdict probe"))
      << "the cooperative holder's byte of the data file was not restored by the loop after the contended neighbor";

  /* The contended neighbor is flagged, not left silently bare-and-live. */
  EXPECT_EQ(MDBX_PANIC, mdbx_env_info_ex(sibling, nullptr, &info, sizeof(info)))
      << "the sibling whose whole-file form could not be taken back is not flagged ENV_FATAL_ERROR";

  /* Both environments end in the ordinary way: the sibling's close runs
   * first, with the cooperator still registered beside it - the missing
   * lck-mmap skips its drown's lck-keyed branch, the dxb-keyed one finds
   * the cooperator, the own-locks drown stays skipped and the restore loop
   * takes the cooperator's byte form back; the cooperator's close runs last
   * with nobody registered beside it - no neighbor, no restore, and its
   * own-locks drown seizes the whole file through its own descriptor, which
   * a process can always do for itself. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(sibling));
  sibling = nullptr;
  ASSERT_NO_THROW(cooperator.close());

  /* The prober ends by the parent's EOF of its phase pipe. */
  end_child(prober, prober_reaper, probe_pipes.ends[0][1], 0, "the prober");
}
