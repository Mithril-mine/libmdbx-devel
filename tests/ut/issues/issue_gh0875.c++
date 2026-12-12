/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "../../support/env-guard.h++"
#include "../test-env.h++"
#include "mdbx.h"
#include "tool_runner.h"
#include <gtest/gtest.h>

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
 *    touch - and the actor either completes its --nops budget or degrades
 *    through its own tolerated-bailout notices ("nested: skip
 *    commit/restart after head-grow" / "nested: bailout at
 *    commit/restart after tail-trim"). The child's exit 0 is one of the
 *    prescribed outcomes.
 *  - Red (no fix): the same tolerated branch calls mdbx_txn_abort() on the
 *    handle nested_free() has already released - a heap-use-after-free in
 *    the child. The child's stderr is captured into files the unit reads,
 *    and the AddressSanitizer report lands exactly there (the cells set
 *    ASAN_OPTIONS=detect_odr_violation=0 only, no log_path, so the default
 *    stderr report is in force). On the plain cells the freed-memory read
 *    is not observable and a run may pass - the red leg is the
 *    sanitizer-only one, carried by the AddressSanitizer cell of the
 *    push-quick profile (tests/ci/config.json, run-cell.py fast tier).
 *
 * The nesting depth and the pop/push coin flow of the actor are not
 * controllable from the command line, so the seed is walked over a small
 * range: with the fault armed, a flow that reaches any nested commit shows
 * one of the tolerated-bailout notices, and the unit requires at least one
 * such run - a run set where the coin never produced a nested commit fails
 * honestly instead of passing silently. A failure is any outcome besides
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
 * <dir>/rep. */
class probe_ctl_dir {
  std::string dir_;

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
    mkdir(dir_.c_str(), 0755);
    const std::string path = dir_ + "/cmd";
    FILE *cmd = fopen(path.c_str(), "wb");
    if (cmd) {
      fwrite(request, 1, strlen(request), cmd);
      fclose(cmd);
    }
    mdbx_tst_setenv("MDBX_PROBE_CTL", dir_.c_str());
  }
  probe_ctl_dir(const probe_ctl_dir &) = delete;
  probe_ctl_dir &operator=(const probe_ctl_dir &) = delete;
  ~probe_ctl_dir() {
    remove_content(dir_);
    mdbx_tst_unsetenv("MDBX_PROBE_CTL");
  }
  std::string reply_path() const { return dir_ + "/rep"; }
};

/* The scratch stderr captures of the child runs, removed on every exit
 * path of the test. */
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
      paths.push_back(stem + std::to_string(seed) + ".stderr");
    for (const auto &path : paths)
      remove_one(path, false);
  }
  scratch_guard(const scratch_guard &) = delete;
  scratch_guard &operator=(const scratch_guard &) = delete;
  ~scratch_guard() {
    for (const auto &path : paths)
      remove_one(path, true);
  }
  std::string path_for(const std::string &stem, int seed) const { return stem + std::to_string(seed) + ".stderr"; }
};

static std::string slurp(const char *path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static std::string test_bin() {
  const char *via_env = std::getenv("MDBX_TEST_BIN");
  return (via_env && *via_env) ? std::string(via_env) : tool_runner::tool_path("mdbx_test");
}

#endif /* _WIN32 */

} // namespace

TEST(nested_commit_dbfull_gh0875, tolerated_commit_of_freed_nested_handle) {
#ifdef _WIN32
  GTEST_SKIP() << "the probe-bus file-IPC choreography is POSIX-only here";
#else
  constexpr int kFirstSeed = 42, kLastSeed = 49;
  const std::string kErrStem = "ncd-gh0875-";
  const env_files_guard guard({"ncd-gh0875.db"});
  const scratch_guard scratches(kErrStem, kFirstSeed, kLastSeed);

  if (!mdbx_tst_probes_active()) {
    /* The probe-bus registry is compiled out: the injection is impossible
     * and the pin would be a silent no-run pass. The cells that run the
     * ut corpus build the library with MDBX_PROBES on (its default is
     * MDBX_ENABLE_TESTS), so this is a configuration, not a coverage. */
    GTEST_SKIP() << "the probe-bus is not compiled in";
  }

  /* `fault <site> <code>` with the signed decimal of MDBX_MAP_FULL, drained
   * by the child's library at the fault site's fires. The line bound is the
   * probe-bus IPC line limit (MPROBE_IPC_LINE_MAX of src/logging_and_debug.c,
   * 256); the request is far below it. */
  constexpr size_t kProbeIpcLineMax = 256;
  char request[kProbeIpcLineMax];
  snprintf(request, sizeof(request), "fault nested_join_entry_enomem %d\n", MDBX_MAP_FULL);
  probe_ctl_dir ctl("ncd-gh0875-ctl", request);

  const std::string bin = test_bin();
  bool tolerated_seen = false;

  for (int seed = kFirstSeed; seed <= kLastSeed; ++seed) {
    const std::string err_path = scratches.path_for(kErrStem, seed);
    const int rc = tool_runner::run({bin, "--nops=64", "--prng-seed=" + std::to_string(seed), "--repeat=1",
                                     "--mode=-writemap,-nosync-safe,-lifo", "--random-writemap=no",
                                     "--random-treeopts=no", "--ignore-dbfull", "--pathname=ncd-gh0875.db",
                                     "--loglevel=notice", "--console=no", "--nested"},
                                    nullptr, nullptr, err_path.c_str());
    const std::string out = slurp(err_path.c_str());
    const bool bailout_by_tolerance = out.find("skip commit/restart after head-grow") != std::string::npos ||
                                      out.find("bailout at commit/restart after tail-trim") != std::string::npos;
    if (out.find("AddressSanitizer") != std::string::npos) {
      /* the red-leg signature: the freed-handle access under the sanitizer */
      ADD_FAILURE() << "seed " << seed << ": the child hit the freed-handle access (AddressSanitizer report):\n"
                    << slurp(err_path.c_str()).substr(0, 2048);
    } else if (rc != 0) {
      /* The prescribed degradation: the tolerated-bailout notice names the
       * run's failure as the injected dbfull, not something else. */
      if (!bailout_by_tolerance)
        ADD_FAILURE() << "seed " << seed << ": mdbx_test exited " << rc
                      << " without a tolerated-bailout marker; child stderr:\n"
                      << out.substr(0, 2048);
    }
    tolerated_seen |= bailout_by_tolerance;
  }

  const std::string rep = slurp(ctl.reply_path().c_str());
  EXPECT_NE(rep.find("ok"), std::string::npos)
      << "the probe-bus applied no command: the injection never armed, the path was not exercised";
  EXPECT_TRUE(tolerated_seen) << "no run reached the tolerated failed-commit path - the pin exercised nothing";
#endif /* _WIN32 */
}
