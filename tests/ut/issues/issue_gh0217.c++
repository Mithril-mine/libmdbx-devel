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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/log-file.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"
#include "tool_runner.h++"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

// Issue https://github.com/Mithril-mine/libmdbx-devel/issues/217: the Windows datafile-shrink throttle (added for
// https://github.com/Mithril-mine/libmdbx-devel/issues/170, MDBX_opt_shrink_retry_period) must rate-limit only *doomed*
// attempts — those skipped because another process keeps the datafile mapped.
//
//  1. single_process_shrink_not_throttled: with no other process and no pinned
//     reader in this process, a shrink-warranted commit must shrink the file
//     immediately, even when consecutive shrink-warranted commits would
//     normally fall inside the retry period.
//
//  2. foreign_read_process_skips_shrink: a live read transaction in ANOTHER
//     process (a child spawned via tool_runner) puts a foreign pid into the
//     shared reader table, so the parent's shrink-warranted commit must be
//     deferred (the file must stay large) while the child holds the reader,
//     and must shrink once the child is gone.
//
// Windows-only: on POSIX dxb_shrink_attempt_allowed() is a no-op and the
// shrink is never gated by exclusivity (see src/lck-windows.c / src/dxb.c).

#if defined(_WIN32) || defined(_WIN64)

namespace {

const char *const kTestPathFp = "issue217-foreign.mdbx";

/* The unit's internal budgets in native seconds (tests/AGENTS.md, "Test
 * timeouts", the in-test budgets bullet: every one of them goes through
 * mdbx_tst_scaled_wait_seconds() at the use site). Their sum, with the child
 * spawn and gtest startup spent on top, must stay under the manifest entry
 * (shrink-throttle-scope-gh0217=60 of tests/test-timeouts.cmake):
 * 20 (slot wait) + 25 (child lifetime bound of tool_runner::run()) +
 * 5 (post-foreign shrink convergence) + 1 (the bounded release-file removal)
 * = 51. The child's watchdog (23) stays below the child lifetime bound, so a
 * released child always leaves by its own exit, never by the parent's
 * budget. */
constexpr unsigned kSlotWaitSeconds = 20;
constexpr unsigned kChildRunSeconds = 25;
constexpr unsigned kShrinkWaitSeconds = 5;
constexpr unsigned kReleaseRemoveSeconds = 1;
constexpr unsigned kChildWatchdogSeconds = 23;

/* The whole file's bytes - the same locally-owned helper the tool-output
 * units carry (issue_gh0485_stat_readers_lckless.c++, issue_gh0875.c++). */
std::string slurp(const char *path) {
  std::string out;
  FILE *f = fopen(path, "rb");
  if (!f)
    return out;
  char chunk[512];
  size_t n;
  while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
    out.append(chunk, n);
  fclose(f);
  return out;
}

/* The path of the child's captured output: the unit's record-name derivation
 * (MDBX_TST_UNIT_NAME plus a suffix, tests/support/log-file.h++, with the
 * executable's own name outside ctest) with `-child` in place of the `.log`
 * one - the file lands in the unit's working directory, the build tree's
 * tests/ut/issues/, where the cell-failure artifact collects every *.log of
 * the tests tree. */
std::string child_log_path() {
  std::string base =
      unit_log_file::derive_record_name(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), ::testing::internal::GetArgvs());
  if (base.size() > 4 && base.compare(base.size() - 4, 4, ".log") == 0)
    base.resize(base.size() - 4);
  return base + "-child.log";
}

/* The bounded removal: on Windows the child's polling fopen() holds the
 * release-file open up to a scheduling instant, and a sharing violation makes
 * std::remove() fail transiently - retry until the scaled budget elapses
 * instead of ignoring the result. False means the file stayed, and the child
 * cannot see the release signal: it will run to its watchdog. */
bool remove_file_bounded(const std::string &path, unsigned native_seconds) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(native_seconds));
  for (;;) {
    if (std::remove(path.c_str()) == 0)
      return true;
    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

bool commit_put(MDBX_env *env, MDBX_dbi dbi, const char *key) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, (MDBX_txn_flags_t)0, &txn) != MDBX_SUCCESS)
    return false;
  MDBX_val k = {const_cast<char *>(key), std::strlen(key)}, v = {const_cast<char *>("v"), 1};
  if (mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS) {
    mdbx_txn_abort(txn);
    return false;
  }
  return mdbx_txn_commit(txn) == MDBX_SUCCESS;
}

uint64_t dxb_fsize(MDBX_env *env) {
  MDBX_envinfo info;
  std::memset(&info, 0, sizeof info);
  if (mdbx_env_info_ex(env, nullptr, &info, sizeof info) != MDBX_SUCCESS)
    return 0;
  return info.mi_dxb_fsize;
}

/* Open a fresh env on `path`, create the default table and force an implicit
 * shrink to become warranted: the physical file is explicitly grown far beyond
 * the data extent. The file size afterwards is > 4 MiB. */
MDBX_env *open_with_shrink_warranted(const char *path, uint32_t flags, MDBX_dbi *dbi) {
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    return nullptr;
  mdbx_env_set_maxdbs(env, 4);
  mdbx_env_set_geometry(env, 256 << 10, -1, 64 << 20, 64 << 10, 64 << 10, -1);
  if (mdbx_env_open(env, path, (MDBX_env_flags_t)(MDBX_NOSUBDIR | flags), 0644) != MDBX_SUCCESS)
    goto fail;
  {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env, nullptr, (MDBX_txn_flags_t)0, &txn) != MDBX_SUCCESS)
      goto fail;
    if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, dbi) != MDBX_SUCCESS) {
      mdbx_txn_abort(txn);
      goto fail;
    }
    if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
      goto fail;
  }
  if (!commit_put(env, *dbi, "seed"))
    goto fail;
  if (mdbx_env_set_geometry(env, -1, 8 << 20, -1, -1, -1, -1) != MDBX_SUCCESS)
    goto fail;
  return env;
fail:
  mdbx_env_close(env);
  return nullptr;
}

/* Wait until `env`'s file size drops below `threshold` (the shrink converged)
 * or `budget_ms` elapses. Returns true when it shrunk in time. */
bool wait_shrunk(MDBX_env *env, uint64_t threshold, int budget_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (dxb_fsize(env) < threshold)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

/* Reader-table slot scan callback: remember whether a slot with a pid other
 * than `my_pid` is present. */
struct foreign_slot_probe {
  mdbx_pid_t my_pid;
  bool foreign_found = false;
};

static int foreign_slot_probe_fn(void *ctx, int num, int slot, mdbx_pid_t pid, mdbx_tid_t thread, uint64_t txnid,
                                 uint64_t lag, size_t bytes_used, size_t bytes_retained) noexcept {
  (void)num;
  (void)slot;
  (void)txnid;
  (void)lag;
  (void)thread;
  (void)bytes_used;
  (void)bytes_retained;
  foreign_slot_probe *probe = static_cast<foreign_slot_probe *>(ctx);
  if (pid && pid != probe->my_pid)
    probe->foreign_found = true;
  return 0;
}

/* Wait until a foreign-process reader slot appears in the shared reader table
 * (i.e. the spawned child has opened the database and begun its read
 * transaction), or `budget_ms` elapses. Returns true when the foreign slot is
 * present.
 *
 * A fixed sleep is NOT enough here: the child must be scheduled, perform the
 * full gtest startup, open its environment and begin the read transaction.
 * On loaded CI runners this takes far longer than the previous 400 ms, and
 * when the parent's shrink-warranted commit runs before the child registered
 * its slot, the shrink is NOT deferred — the file shrinks and the test fails
 * spuriously. */
bool wait_foreign_reader_slot(MDBX_env *env, mdbx_pid_t my_pid, int budget_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    foreign_slot_probe probe = {my_pid, false};
    mdbx_reader_list(env, foreign_slot_probe_fn, &probe);
    if (probe.foreign_found)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

/* Child mode: open the foreign path read-only and hold a read transaction,
 * refreshing it occasionally, until the parent DELETES the release-file
 * `<db-path>.gh217-release` (or the watchdog fires). A fixed lifespan is
 * NOT enough: on a loaded CI runner the parent may take seconds to observe
 * the child's reader slot and perform its shrink-warranted commit, and a
 * child that exits early lets the foreign pid vanish from the reader table —
 * the parent's shrink then succeeds and the test fails spuriously. The
 * release-file is used instead of an inherited environment variable because
 * a Windows child gets a COPY of the parent's environment at CreateProcess
 * time and never sees later changes. */
int foreign_reader_child() {
  const std::string release_file = std::string(kTestPathFp) + ".gh217-release";
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    return 2;
  if (mdbx_env_open(env, kTestPathFp, MDBX_NOSUBDIR | MDBX_RDONLY, 0) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    return 2;
  }
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    return 2;
  }
  /* Watchdog: 23 scaled seconds - 3 above the parent's slot wait
   * (kSlotWaitSeconds), so a parent that consumed its whole slot wait still
   * finds the child alive for the deferred-shrink commit and the bounded
   * release-file removal that follow it; 2 below the child lifetime bound of
   * tool_runner::run() (kChildRunSeconds), so the parent's wait always ends
   * by the child's own exit, never by the budget. The release-file removal
   * normally comes first, right after the parent checked the deferred
   * shrink. */
  const unsigned watchdog_ms = 1000u * mdbx_tst_scaled_wait_seconds(kChildWatchdogSeconds);
  unsigned waited = 0;
  while (waited < watchdog_ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    waited += 20;
    FILE *f = std::fopen(release_file.c_str(), "r");
    if (f == nullptr)
      break; /* the parent removed the release-file: release the database */
    std::fclose(f);
    /* re-issue the read txn to keep it fresh (a reader slot stays occupied). */
    mdbx_txn_abort(txn);
    if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS) {
      mdbx_env_close(env);
      return 2;
    }
  }
  mdbx_txn_abort(txn);
  mdbx_env_close(env);
  std::remove(release_file.c_str());
  return 0;
}

/* Removes the unit's auxiliary files - the release-file marker and the
 * child's captured output log - when the TEST scope that owns them is
 * destroyed, fatal assertions included; a timeout kill runs no destructors
 * and leaves the log in the cell-failure artifact on purpose (the artifact
 * collects every *.log of the tests tree). Neither file is a database file,
 * so this is not env_files_guard's contract (mdbx_env_delete, teardown
 * failure reporting): on Windows the child's polling fopen() holds the
 * release-file open up to a scheduling instant and its std::remove() fails
 * transiently - a teardown reporting that would be a spurious red. A
 * namespace-level class with an explicit constructor, brace-initialized at
 * the use site: the previous local aggregate initialized by the
 * parenthesized braced-list form (`guard({a, b})`) is rejected by MSVC arm64
 * (C2665) while GCC, Clang and the MSVC x86/x64 legs accept it - a
 * constructed class is brace-initialized only. */
class auxiliary_files_guard {
  const std::string release_file;
  const std::string child_log;

public:
  auxiliary_files_guard(const std::string &release, const std::string &log) : release_file(release), child_log(log) {}
  auxiliary_files_guard(const auxiliary_files_guard &) = delete;
  auxiliary_files_guard &operator=(const auxiliary_files_guard &) = delete;
  ~auxiliary_files_guard() {
    std::remove(release_file.c_str());
    std::remove(child_log.c_str());
  }
};

/* The child's command line: the unit re-runs itself as the foreign reader
 * child, filtered to this very TEST. */
std::vector<std::string> child_command_line() {
  std::string child = tool_runner::executable_dir();
  child += '/';
  child += "t_shrink-throttle-scope-gh0217";
#ifdef _WIN32
  child += ".exe";
#endif
  const std::string filter = "--gtest_filter=shrink_throttle_scope_gh0217.foreign_read_process_skips_shrink";
  return {child, filter, "--gtest_brief=1"};
}

/* Create the release-file marker BEFORE the child is spawned. Release-file
 * handshake: the child holds the reader while this file EXISTS; the parent
 * removes it after the deferred-shrink check. An inherited environment
 * variable is not usable as the signal: a Windows child gets a COPY of the
 * parent's environment at CreateProcess time and never sees later changes. */
void create_release_file(const std::string &release_file) {
  FILE *f = std::fopen(release_file.c_str(), "w");
  ASSERT_NE(f, nullptr) << "cannot create the release-file " << release_file;
  std::fclose(f);
}

/* The child mode rides to the child by inheritance (a Windows child gets a
 * COPY of the parent's environment at CreateProcess time), so the flag is
 * set before the spawn and cleared after the child is joined - a later
 * change would never reach it. */
void set_child_mode(bool enabled) {
#ifdef _WIN32
  _putenv(enabled ? "MDBX_TEST_GH217_CHILD=1" : "MDBX_TEST_GH217_CHILD=");
#else
  if (enabled)
    setenv("MDBX_TEST_GH217_CHILD", "1", 1);
  else
    unsetenv("MDBX_TEST_GH217_CHILD");
#endif
}

/* The budgeted child run: tool_runner::run() blocks until the child exits or
 * its kChildRunSeconds budget expires (-2 for the budget kill), so the TEST
 * calls it on a background thread owned by mdbx_tst::thread_joiner. */
int run_foreign_reader_child(const std::vector<std::string> &args, const std::string &child_log) {
  return tool_runner::run(args, nullptr, child_log.c_str(), child_log.c_str(),
                          (int)mdbx_tst_scaled_wait_seconds(kChildRunSeconds));
}

/* The parent's shrink-warranted commit while the foreign reader is alive
 * must be deferred: the file must NOT shrink. The child is still holding the
 * reader here: it exits only after the caller removes the release-file. */
void check_shrink_deferred(MDBX_env *env, MDBX_dbi dbi, uint64_t grown) {
  ASSERT_TRUE(commit_put(env, dbi, "while-foreign"));
  EXPECT_GE(dxb_fsize(env), grown) << "a shrink must be deferred while a foreign process keeps the file mapped";
}

/* The observability pin: on a normal run the child reached gtest's own
 * summary and the file carries it - an empty file means the child never
 * really started, or its output plumbing broke, the state that made the
 * issue's hang undiagnosable. */
void check_child_result(int child_rc, const std::string &child_log) {
  const std::string child_out = slurp(child_log.c_str());
  EXPECT_FALSE(child_out.empty()) << "the foreign reader child wrote nothing into " << child_log;
  EXPECT_EQ(0, child_rc) << "foreign reader child must exit cleanly (rc=" << child_rc
                         << ", -2 means killed by the child lifetime budget); its output:\n"
                         << (child_out.empty() ? std::string("<empty>") : child_out);
}

/* After the foreign reader is gone, a subsequent shrink-warranted commit
 * must shrink the file (the throttle, if any, is ineffective now). */
void check_shrink_converged(MDBX_env *env, MDBX_dbi dbi, uint64_t grown) {
  ASSERT_TRUE(commit_put(env, dbi, "after-foreign"));
  EXPECT_TRUE(wait_shrunk(env, grown, 1000 * mdbx_tst_scaled_wait_seconds(kShrinkWaitSeconds)))
      << "the shrink must converge once the foreign process is gone";
}

} // namespace

TEST(shrink_throttle_scope_gh0217, foreign_read_process_skips_shrink) {
  MDBX_TST_TIMEOUT_SKIP();
  if (std::getenv("MDBX_TEST_GH217_CHILD")) {
    ASSERT_EQ(0, foreign_reader_child());
    return;
  }
  /* The guards live after the child-mode check above: this TEST body re-runs
   * itself as the foreign reader child (via MDBX_TEST_GH217_CHILD), and the
   * child owns its own cleanup (tests/AGENTS.md, "Test hygiene & cleanup",
   * the re-run caveat). The database guard deletes on every exit path, and
   * its constructor clears the leftovers of a run killed by its timeout - a
   * kill runs no destructors, so in-process cleanup cannot cover it (the
   * leftovers that failed the hygiene scan behind
   * https://github.com/Mithril-mine/libmdbx-devel/issues/929). */
  const env_files_guard db_guard({kTestPathFp});
  MDBX_dbi dbi = 0;
  MDBX_env *env = open_with_shrink_warranted(kTestPathFp, 0, &dbi);
  ASSERT_NE(nullptr, env);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env, MDBX_opt_shrink_retry_period, 0 /* no throttle noise */));
  const uint64_t grown = dxb_fsize(env);
  EXPECT_GT(grown, (uint64_t)(4 << 20));

  /* Spawn a foreign reader: an independent process opening the same database
   * read-only and holding a read transaction (so its pid occupies a shared
   * reader-table slot). */
  const std::vector<std::string> args = child_command_line();
  const std::string release_file = std::string(kTestPathFp) + ".gh217-release";
  /* The child's own stdout/stderr go to a file next to the unit's record (the
   * same name derivation, a `-child` suffix): the child prints its gtest
   * preamble and verdict there, and whatever it flushed survives a hard kill
   * - ctest's TerminateProcess drops the rest, so without the file a hung
   * child stays undiagnosable (the kill behind
   * https://github.com/Mithril-mine/libmdbx-devel/issues/929 printed nothing
   * but this parent's [ RUN ] line). The file is a log, not a database: the
   * hygiene scan does not flag it, the cell-failure artifact collects every
   * *.log of the tests tree, and the auxiliary guard removes it on the paths
   * that complete - together with the release-file marker, whose leftovers
   * would otherwise lie about a live reader. */
  const std::string child_log = child_log_path();
  ASSERT_NO_FATAL_FAILURE(create_release_file(release_file));
  const auxiliary_files_guard auxiliary_guard{release_file, child_log};
  set_child_mode(true);

  /* tool_runner::run() blocks until the child exits, so run it in a background
   * thread while the parent performs its commit with the foreign reader alive.
   * The thread is not commanded by a release flag - it ends when the child
   * does, within run()'s budget - so the join-only owner fits, and a fatal
   * assertion leaves no joinable std::thread behind (that is std::terminate). */
  int child_rc = -1;
  mdbx_tst::thread_joiner child_thread([&] { child_rc = run_foreign_reader_child(args, child_log); });

  /* Wait until the child actually registers its reader slot in the shared
   * reader table. A fixed sleep is not enough: on loaded CI runners the
   * child's process spawn + gtest startup + env open can easily exceed
   * 400 ms, and then the shrink-warranted commit below runs with NO foreign
   * reader registered — the shrink succeeds and the test fails spuriously. */
  const mdbx_pid_t my_pid = GetCurrentProcessId();
  ASSERT_TRUE(wait_foreign_reader_slot(env, my_pid, 1000 * mdbx_tst_scaled_wait_seconds(kSlotWaitSeconds)))
      << "the foreign reader did not register its slot in time (child startup is too slow or it died); "
         "the child's own output file "
      << child_log << " carries whatever it managed to flush";

  ASSERT_NO_FATAL_FAILURE(check_shrink_deferred(env, dbi, grown));

  /* The deferred-shrink check is done: tell the child to release the file.
   * The removal retries within its own budget: on Windows the child's polling
   * fopen() holds the file open up to a scheduling instant, a sharing
   * violation makes the removal fail transiently, and an unnoticed failure
   * would ride the child's watchdog to its full span instead of the 20 ms
   * handshake. */
  ASSERT_TRUE(remove_file_bounded(release_file, kReleaseRemoveSeconds))
      << "cannot remove the release-file " << release_file << " - the child cannot see the release signal";

  /* Wait for the child to finish (it stops its reader and exits). */
  child_thread.join_now();
  check_child_result(child_rc, child_log);
  set_child_mode(false);

  ASSERT_NO_FATAL_FAILURE(check_shrink_converged(env, dbi, grown));

  mdbx_env_close(env);
}

#else
TEST(shrink_throttle_scope_gh0217, windows_only) {
  MDBX_TST_TIMEOUT_SKIP();
  /* The Windows-only shrink-exclusivity gate does not exist on POSIX
   * (dxb_shrink_attempt_allowed() always allows), so there is nothing to test. */
  GTEST_SKIP() << "shrink-attempt throttling is Windows-only";
}
#endif /* Windows */