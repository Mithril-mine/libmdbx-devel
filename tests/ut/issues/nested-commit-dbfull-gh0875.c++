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

#include "../../support/env-guard.h++"
#include "../test-env.h++"
#include "mdbx.h"
#include "tool_runner.h++"
#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif /* _WIN32 */

/* The tolerated failed nested commit of the scenario harness (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/875): pop_txn()
 * tolerates an MDBX_MAP_FULL of a nested transaction's commit when
 * --ignore-dbfull is given, and a failed nested commit releases the handle
 * inside the engine - txn_nested_commit() ends with nested_free() - so the
 * tolerated path must not touch the handle. The pre-fix code aborted the
 * freed handle there.
 *
 * Both legs, by the code:
 *  - Green (the fix applied): the child runs `mdbx_test --nested
 *    --ignore-dbfull` with the writemap and tree-options randomness pinned
 *    off (--random-writemap=no, --random-treeopts=no - without the former
 *    db_open()'s flipcoin() re-adds MDBX_WRITEMAP over the --mode=-writemap
 *    that cleared it, and the run died on the first push_txn() of the
 *    writemap-only environment), so nested transactions are available and
 *    not a single path-deciding coin is tossed ahead of the actor's own
 *    scenario: the writemap and tree-options randomness is pinned off by
 *    the options, and the draws db_open() still makes (jitter_delay() and
 *    friends) do not gate the path. The probe-bus
 *    file IPC (MDBX_PROBE_CTL=<dir>) carries `fault
 *    nested_join_entry_enomem <MDBX_MAP_FULL>` into the child's library:
 *    the nested_join() entry fault site fails every nested commit with
 *    exactly MDBX_MAP_FULL at a point where nothing is mutated yet.
 *    pop_txn() takes the tolerated branch on each of them - no handle
 *    touch. That branch itself is silent: the two notices ("nested: skip
 *    commit/restart after head-grow" / "nested: bailout at commit/restart
 *    after tail-trim") print only at the main-loop call sites of
 *    nested.c++, while a tolerated pop and the final drain
 *    (`while (!stack.empty()) pop_txn(false)`) print nothing - so a run
 *    may also complete its --nops budget with exit 0 and no notice at
 *    all; the child's exit 0 is one of the prescribed outcomes.
 *  - Red (no fix): the same tolerated branch calls mdbx_txn_abort() on the
 *    handle nested_free() has already released - a heap-use-after-free in
 *    the child. The child's stdout and stderr are captured into files the
 *    unit reads - the harness prints its log, the tolerated-bailout notices
 *    included, to stdout - and the AddressSanitizer report lands on stderr
 *    (the cells set
 *    ASAN_OPTIONS=detect_odr_violation=0:abort_on_error=1:disable_coredump=0,
 *    no log_path, so the default stderr report is in force). On the plain
 *    cells the freed-memory read
 *    is not observable and a run may pass - the red leg is the
 *    sanitizer-only one, carried by the AddressSanitizer cell of the
 *    push-quick profile (tests/ci/config.json, run-cell.py fast tier).
 *
 * The nesting depth and the pop/push coin flow of the actor are not
 * controllable from the command line, so the seed is walked over a small
 * range: with the fault armed, a tolerated commit at one of the main-loop's
 * commit/restart sites shows one of the tolerated-bailout notices, and the
 * unit requires at least one such run - a run set where the coin never
 * produced one fails honestly instead of passing silently. The arming is
 * per-run: every child
 * re-drains the request from its own offset zero and appends its own "ok"
 * to the reply file, so a run without a reply growth armed nothing and the
 * failure names it. A failure is any outcome besides
 * the prescribed ones: a clean exit 0, or the tolerated-bailout
 * degradation, always without an AddressSanitizer report and with the
 * injection applied. POSIX-only: mkdir(2) and the fork/exec env
 * inheritance; the win32 cells do not cover this pin. */

namespace {

#ifndef _WIN32

/* The directory of the probe-bus file IPC: created with the request line
 * already in <dir>/cmd, exported to the child through MDBX_PROBE_CTL,
 * removed on every exit path. Every child process starts its drain offset
 * at zero, so each of them re-applies the line and appends its own "ok" to
 * <dir>/rep - the reply file must grow by one "ok" after every run. The
 * starter's MDBX_PROBE_CTL, if any, is saved and restored: the class owns
 * the variable for its lifetime only. Every setup step is reported at the
 * step - a fixture failure must not surface later as the distant
 * "the probe-bus applied no command" verdict against the bus. */
class probe_ctl_dir {
  std::string dir_;
  std::string previous_ctl_;
  bool had_previous_ctl_ = false;

  static void remove_content(const std::string &dir) {
    std::string path = dir + "/cmd";
    remove(path.c_str());
    path = dir + "/rep";
    remove(path.c_str());
    rmdir(dir.c_str());
  }

public:
  explicit probe_ctl_dir(const char *name, const char *request) : dir_(name) {
    remove_content(dir_) /* a leftover of a crashed earlier run */;
    if (mkdir(dir_.c_str(), 0755) != 0 && errno != EEXIST)
      ADD_FAILURE() << "probe_ctl_dir: mkdir(`" << dir_ << "`) failed, errno " << errno;
    const std::string path = dir_ + "/cmd";
    FILE *cmd = fopen(path.c_str(), "wb");
    if (!cmd)
      ADD_FAILURE() << "probe_ctl_dir: fopen(`" << path << "`, \"wb\") failed, errno " << errno;
    else {
      const size_t length = strlen(request);
      const size_t written = fwrite(request, 1, length, cmd);
      const bool closed = fclose(cmd) == 0;
      if (written != length)
        ADD_FAILURE() << "probe_ctl_dir: fwrite(`" << path << "`) wrote " << written << " of " << length << ", errno "
                      << errno;
      if (!closed)
        ADD_FAILURE() << "probe_ctl_dir: fclose(`" << path << "`) failed, errno " << errno;
    }
    if (const char *const previous = mdbx_tst_getenv("MDBX_PROBE_CTL")) {
      previous_ctl_ = previous;
      had_previous_ctl_ = true;
    }
    mdbx_tst_setenv("MDBX_PROBE_CTL", dir_.c_str());
    const char *const applied = mdbx_tst_getenv("MDBX_PROBE_CTL");
    if (!applied || dir_ != applied)
      ADD_FAILURE() << "probe_ctl_dir: mdbx_tst_setenv(MDBX_PROBE_CTL) did not stick, got `"
                    << (applied ? applied : "null") << "`";
  }
  probe_ctl_dir(const probe_ctl_dir &) = delete;
  probe_ctl_dir &operator=(const probe_ctl_dir &) = delete;
  ~probe_ctl_dir() {
    remove_content(dir_);
    if (had_previous_ctl_)
      mdbx_tst_setenv("MDBX_PROBE_CTL", previous_ctl_.c_str());
    else
      mdbx_tst_unsetenv("MDBX_PROBE_CTL");
  }
  std::string reply_path() const { return dir_ + "/rep"; }
};

/* The scratch captures of the child runs' stdout and stderr, removed on
 * every exit path of the test. */
class scratch_guard {
  std::vector<std::string> paths;

  static void remove_one(const std::string &path, bool teardown) {
    if (remove(path.c_str()) != 0 && errno != ENOENT) {
      if (teardown)
        ADD_FAILURE() << "unable to remove `" << path << "`, errno " << errno;
    }
  }

public:
  scratch_guard(const std::string &stem, int first_seed, int last_seed) {
    for (int seed = first_seed; seed <= last_seed; ++seed)
      paths.push_back(stem + std::to_string(seed) + ".log");
    for (const auto &path : paths)
      remove_one(path, false);
  }
  scratch_guard(const scratch_guard &) = delete;
  scratch_guard &operator=(const scratch_guard &) = delete;
  ~scratch_guard() {
    for (const auto &path : paths)
      remove_one(path, true);
  }
  std::string path_for(const std::string &stem, int seed) const { return stem + std::to_string(seed) + ".log"; }
};

static std::string slurp(const char *path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/* The probe-bus replies with one "ok"/"err" line per applied command, so
 * the "ok\n" count is the arming counter of the runs (the same counting as
 * probes_ipc.c++ counts its replies). */
static size_t count_oks(const std::string &rep) {
  size_t oks = 0;
  for (size_t pos = rep.find("ok\n"); pos != std::string::npos; pos = rep.find("ok\n", pos + 3))
    ++oks;
  return oks;
}

/* The capture context around a match: the line found plus a couple of
 * lines on each side - the quote of a verdict, not the capture head. */
static std::string around(const std::string &text, size_t pos) {
  constexpr size_t kContextLines = 2;
  /* `from` trails `begin` by one newline: rfind() searches inclusively,
   * so searching from `begin - 1` would find the same newline again and
   * never move the line start up. */
  size_t begin = pos, from = pos;
  for (size_t n = 0; n <= kContextLines && from > 0; ++n) {
    const size_t nl = text.rfind('\n', from - 1);
    if (nl == std::string::npos) {
      begin = 0;
      break;
    }
    begin = nl + 1;
    from = nl;
  }
  size_t end = pos;
  for (size_t n = 0; n <= kContextLines; ++n) {
    const size_t nl = text.find('\n', end);
    if (nl == std::string::npos) {
      end = text.size();
      break;
    }
    end = nl + 1;
  }
  return text.substr(begin, std::min(end, text.size()) - begin);
}

#endif /* _WIN32 */

} // namespace

TEST(nested_commit_dbfull_gh0875, tolerated_commit_of_freed_nested_handle) {
#ifdef _WIN32
  GTEST_SKIP() << "the probe-bus file-IPC choreography is POSIX-only here";
#else
  const env_files_guard guard({"ncd-gh0875.db"});
  constexpr int kFirstSeed = 42, kLastSeed = 49;
  const std::string kOutStem = "ncd-gh0875-out-", kErrStem = "ncd-gh0875-err-";
  const scratch_guard out_scratches(kOutStem, kFirstSeed, kLastSeed);
  const scratch_guard err_scratches(kErrStem, kFirstSeed, kLastSeed);

  if (!mdbx_tst_probes_active()) {
    /* The probe-bus registry is compiled out: the injection is impossible
     * and the pin would be a silent no-run pass. The cells that run the
     * ut corpus build the library with MDBX_PROBES on (its default is
     * MDBX_ENABLE_TESTS), so this is a configuration, not a coverage. */
    GTEST_SKIP() << "the probe-bus is not compiled in";
  }

  /* `fault <site> <code>` with the signed decimal of MDBX_MAP_FULL. The
   * child's library drains the request at its first probe-site execution -
   * any site, not this one (the drain rides mdbx_probe_fault()/fire(), and
   * a nested begin's first allocation alone fires one) - so the per-run
   * "ok" below proves the bus was activated and the line parsed, not that
   * this fault site has fired. The length is snprintf()'s own return with
   * the truncation asserted here; the library's own line limit is not
   * copied here (MPROBE_IPC_LINE_MAX of src/logging_and_debug.c) to drift
   * from - a too-long line would parse as unknown and show as a missing
   * "ok". */
  char request[128];
  const int need = snprintf(request, sizeof(request), "fault nested_join_entry_enomem %d\n", MDBX_MAP_FULL);
  ASSERT_GE(need, 0);
  ASSERT_LT(static_cast<size_t>(need), sizeof(request));
  probe_ctl_dir ctl("ncd-gh0875-ctl", request);
  /* The baseline after the fixture's cleanup: remove_content() is
   * best-effort, so a stale <dir>/rep of a crashed earlier run must not
   * count as an arming of these runs. */
  size_t replies_ok = count_oks(slurp(ctl.reply_path().c_str()));

  const std::string bin = tool_runner::test_bin();
  bool tolerated_seen = false;
  std::string seeds_without_armed;

  for (int seed = kFirstSeed; seed <= kLastSeed; ++seed) {
    const std::string out_path = out_scratches.path_for(kOutStem, seed);
    const std::string err_path = err_scratches.path_for(kErrStem, seed);
    const int rc = tool_runner::run({bin, "--nops=64", "--prng-seed=" + std::to_string(seed), "--repeat=1",
                                     "--mode=-writemap,-nosync-safe,-lifo", "--random-writemap=no",
                                     "--random-treeopts=no", "--ignore-dbfull", "--pathname=ncd-gh0875.db",
                                     "--loglevel=notice", "--console=no", "--nested"},
                                    nullptr, out_path.c_str(), err_path.c_str());
    /* the notices of stdout and the sanitizer's stderr, searched alike */
    const std::string out = slurp(out_path.c_str()) + slurp(err_path.c_str());
    const bool bailout_by_tolerance = out.find("skip commit/restart after head-grow") != std::string::npos ||
                                      out.find("bailout at commit/restart after tail-trim") != std::string::npos;
    /* The report's header, not the bare word: the library itself names the
     * sanitizer in the notice of a reduced mapping and in the mmap-limit error
     * (src/osal/posix/osal-mmap.c, src/osal/details.c), and neither is a report. */
    if (out.find("ERROR: AddressSanitizer") != std::string::npos) {
      /* the red-leg signature: the freed-handle access under the sanitizer */
      ADD_FAILURE() << "seed " << seed << ": the child hit the freed-handle access (AddressSanitizer report):\n"
                    << slurp(err_path.c_str()).substr(0, 2048);
    } else if (rc != 0) {
      /* The "failure" level of the log line (tests/framework/log.c++) is
       * printed by the harness's failure(), failure_perror() and
       * testcase::failure() - and by the library's FATAL()/panic_internal()
       * lines passed through mdbx_logger. The header renders the level
       * through '%.4s', so the label is the four characters "fail" ahead
       * of the " ] " - the token below matches every failure-level line of
       * both stdout and stderr copies, and no other level prints it. The
       * verdict is conservative by design: a nonzero run carrying the
       * level is quoted and fails - be it a harness defect (e.g. a
       * tolerated commit leaves the state so that trim_tail()'s
       * mdbx_del() fails with EINVAL and "mdbx_del(tail) failed" exits 1
       * already after the bailout notice, or a tolerated head-grow skip is
       * followed by a speculum mismatch that testcase::failure() turns
       * into exit 1) or a library panic that may even return MDBX_PROBLEM
       * without ending the run - not the prescribed degradation: fail with
       * the quote. rc != 0 is accepted only as the silent tolerated-bailout
       * degradation, which the runner ends without any failure() line. */
      const size_t failure_at = out.find("fail ]");
      if (failure_at != std::string::npos)
        ADD_FAILURE() << "seed " << seed << ": mdbx_test exited " << rc << " with a failure-level line (harness or "
                      << "library, conservative by design); the capture around the failure line:\n"
                      << around(out, failure_at);
      else if (!bailout_by_tolerance)
        ADD_FAILURE() << "seed " << seed << ": mdbx_test exited " << rc
                      << " without a tolerated-bailout marker; child stdout+stderr:\n"
                      << out.substr(0, 2048);
    }
    tolerated_seen |= bailout_by_tolerance;
    /* The per-run arming claim: every child starts its drain offset at zero,
     * so every run applies the line and appends its own "ok" to <dir>/rep.
     * A run without a reply growth armed nothing - named here, not hidden
     * by an OR over the whole loop. */
    const size_t oks = count_oks(slurp(ctl.reply_path().c_str()));
    if (oks <= replies_ok)
      seeds_without_armed += (seeds_without_armed.empty() ? "" : ", ") + std::to_string(seed);
    replies_ok = oks;
  }

  EXPECT_TRUE(seeds_without_armed.empty()) << "the probe-bus applied no command in the run(s) " << seeds_without_armed
                                           << ": the injection never armed there, the path was not exercised";
  EXPECT_TRUE(tolerated_seen) << "no run reached the tolerated failed-commit path - the pin exercised nothing";
#endif /* _WIN32 */
}
