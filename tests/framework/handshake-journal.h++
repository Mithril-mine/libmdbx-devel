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

#include "../support/tst-getenv.h++"
#include "base.h++"
#include "chrono.h++"

#include <sys/stat.h>

/* The multi-actor start-handshake diagnostic journal: every phase of the
 * overlord-actors start handshake (the spawn, the barrier's decrement/wait/
 * open, the ready-posts and their acceptance, the poll's timeouts) lands as a
 * row in a per-process append-only file, so an intermittent hang of the
 * multi-process smoke scenarios is discriminated from its logs alone - the
 * witness of who reached which phase survives the ctest's kill of the hung
 * process tree, where the captured stdout dies with it.
 *
 * The tier discipline follows the gh1048 slot journal (the owner's scheme):
 * append-only per-process files ("wbx" + _IONBF, a row is its own write
 * syscall, so it survives SIGKILL and is never torn), the row's stamp taken
 * at the emit's entry, the one-shot latch of a failed record, static site
 * literals for the phases. The deviation is deliberate: the gate is runtime
 * (the MDBX_TEST_HANDSHAKE_JOURNAL variable, any non-empty value, inherited
 * by the actors; --handshake-journal is its CLI form; the Windows smoke cells
 * of the hang hunt carry it via MDBX_SMOKE_EXTRA) and not the build-level
 * MDBX_DEBUG - the instrument must ride the very release cells where the hang
 * is caught, and the handshake sites are cold (once per actor, the poll's
 * timeouts at a 60s cadence), so the unarmed cost is one cached flag check
 * per site. Default-off: an ordinary run neither prints nor creates anything.
 *
 * The files live in the process's working directory (the unit's working
 * directory in CI, where the failure-artifact collection gathers the log
 * files under the tests' directory) and are named
 * "handshake-journal.<pid>.<body>.log": the body bumps past an existing file
 * (a pid reuse, the sequential runs of the chain's units in the same
 * directory), the rows carry the process's own pid.
 * The clock is chrono::now_monotonic() - the QPC on Windows, the
 * CLOCK_MONOTONIC on POSIX - system-wide in both, so the rows of all the
 * processes of a run align; the header stamps a monotonic/realtime anchor
 * pair for the absolute mapping. */

namespace handshake_journal {

struct state_t {
  FILE *file;
  char path[64];
  uint64_t seq;
  bool broken;
  bool latch_reported;
  state_t() : file(nullptr), seq(0), broken(false), latch_reported(false) { path[0] = '\0'; }
};

inline state_t &state(void) {
  static state_t instance;
  return instance;
}

/* Whether the journal is armed: the MDBX_TEST_HANDSHAKE_JOURNAL variable is
 * read once, at the first call (the sites run after the options parsing, so
 * the CLI form --handshake-journal, which sets the variable, is honored
 * alike). Cached: the unarmed cost of a site is this one flag check. */
inline bool enabled(void) {
  static const bool armed = mdbx_tst_getenv("MDBX_TEST_HANDSHAKE_JOURNAL") != nullptr;
  return armed;
}

/* The one-shot failure report (the record contract: a lost record must be
 * visible), then the journal is a no-op for the rest of the process. */
inline void latch(const char *what, int errnum) {
  state_t &s = state();
  if (!s.latch_reported) {
    char reason[1024];
    fprintf(stderr, "handshake-journal: %s `%s`: %s\n", what, s.path, mdbx_strerror_r(errnum, reason, sizeof(reason)));
    fflush(stderr);
    s.latch_reported = true;
  }
  s.broken = true;
}

/* The fork-child handoff (the POSIX flavors): the child inherits the
 * overlord's open file, so it forgets it at once - the child's own rows open
 * its own journal named by its own pid. A no-op elsewhere (the actors do not
 * inherit the CRT file of the overlord). */
inline void reset_for_child(void) {
  state_t &s = state();
  if (s.file) {
    fclose(s.file) /* unbuffered, nothing to flush */;
    s.file = nullptr;
  }
  s.path[0] = '\0';
  s.seq = 0;
  s.broken = false;
  s.latch_reported = false;
}

/* One row: the phase (a static literal naming the site) and the detail.
 * The stamp is taken at the entry, before the formatting and the write. */
inline void emit(const char *phase, const char *detail) {
  if (!enabled())
    return;
  state_t &s = state();
  const chrono::time now = chrono::now_monotonic();
  if (!s.file) {
    /* the lazy open: exclusive-create with the body bump, an existing file is
     * never opened, let alone rewritten */
    for (unsigned body = 0;; ++body) {
      snprintf(s.path, sizeof(s.path), "handshake-journal.%lu.%u.log", (unsigned long)mdbx_tst_osal_getpid(), body);
      s.file = mdbx_tst_fopen(s.path, "wbx");
      if (s.file)
        break;
      const int err = errno;
      if (err != EEXIST) {
        latch("cannot create", err);
        return;
      }
    }
    (void)setvbuf(s.file, nullptr, _IONBF, 0) /* a row is its own write syscall: survives the kill */;
    const chrono::time real = chrono::now_realtime();
    fprintf(s.file,
            "# mdbx-test handshake journal: append-only, never rewritten; pid %lu\n"
            "# enable: MDBX_TEST_HANDSHAKE_JOURNAL (or --handshake-journal); clock: chrono::now_monotonic\n"
            "# anchor: mono %u.%06u = realtime %u.%06u\n"
            "# columns: seq mono-sec.us pid phase detail\n",
            (unsigned long)mdbx_tst_osal_getpid(), now.seconds(), chrono::fractional2us(now.fractional), real.seconds(),
            chrono::fractional2us(real.fractional));
  }
  if (s.broken)
    return;
  char row[384];
  const int length =
      snprintf(row, sizeof(row), "%" PRIu64 " %u.%06u %lu %s %s\n", ++s.seq, now.seconds(),
               chrono::fractional2us(now.fractional), (unsigned long)mdbx_tst_osal_getpid(), phase, detail);
  if (length <= 0 || unsigned(length) >= sizeof(row)) {
    latch("format error", 0);
    return;
  }
  if (fwrite(row, 1, unsigned(length), s.file) != unsigned(length))
    latch("write error", errno);
}

inline void emitf(const char *phase, const char *fmt, ...) {
  char detail[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(detail, sizeof(detail), fmt, ap);
  va_end(ap);
  if (n < 0)
    return;
  emit(phase, detail);
}

/* The open window of the actor's environment: the rows around the single
 * mdbx_env_open() call every actor makes (testcase::db_open(), the one
 * helper all the opens route through) - `open:enter` before the call, the
 * lock-state row at the enter, `open:exit rc=<code>` after it. The diag run
 * of the smoke-writemap hang caught four actors silent between the
 * handshake's ready:accept and their first "accede" log line, so this
 * window had no witness; the lock-state row is the plain stat (the
 * existence and the size, no file reading, nothing created) of the lock
 * file and the database beside it - a foreign or leftover lck at the open
 * is the leading hypothesis of the hang. The paths mirror the library's
 * layout (env_handle_pathname() of src/api-env.c): with NOSUBDIR the lock
 * is "<pathname>-lck" beside the database itself, without it both live
 * inside the "<pathname>" directory ("<pathname>/mdbx.lck",
 * "<pathname>/mdbx.dat"). The library's auto-switches (an existing
 * directory, a dxb-suffixed name) do not apply: the framework's pathnames
 * are plain file names, as the actors' serialized config carries them. */

inline void stat_file(const char *path, char *buf, size_t bufsize) {
#if defined(_WIN32)
  struct _stat64 st;
  if (::_stat64(path, &st) != 0)
#else
  struct stat st;
  if (::stat(path, &st) != 0)
#endif
  {
    if (errno == ENOENT)
      snprintf(buf, bufsize, "absent");
    else
      snprintf(buf, bufsize, "err=%d", errno);
    return;
  }
  snprintf(buf, bufsize, "%llu", (unsigned long long)st.st_size);
}

inline void emit_open_locks(const char *pathname, unsigned mode) {
  if (!enabled())
    return;
  std::string db_path(pathname), lck_path(pathname);
  if (mode & unsigned(MDBX_NOSUBDIR)) {
    lck_path += "-lck";
  } else {
    db_path += "/mdbx.dat";
    lck_path += "/mdbx.lck";
  }
  char lck_state[32], db_state[32];
  stat_file(lck_path.c_str(), lck_state, sizeof(lck_state));
  stat_file(db_path.c_str(), db_state, sizeof(db_state));
  emitf("open:locks", "lck=%s db=%s", lck_state, db_state);
}

} /* namespace handshake_journal */
