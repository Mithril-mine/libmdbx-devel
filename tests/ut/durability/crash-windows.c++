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

/// The crash-window matrix of the durability test program (https://github.com/Mithril-mine/libmdbx-devel/issues/564): a
/// forked victim process arms the probe-bus kill-rule, so it dies (SIGKILL, exactly as a real writer's crash) at the
/// chosen point of the commit or checkpoint pipeline; the parent reopens the database and verifies the durability
/// contract end-to-end:
///  - the recovery must succeed (the environment reopens cleanly);
///  - every transaction committed before the crash is fully present;
///  - the transaction that was mid-commit at the crash is present if and only
///    if its meta-page update had completed before the kill (a written-but-
///    uncommitted meta update is accepted as weak by the boot-id check);
///  - transactions committed after the mid-commit one are absent;
///  - the recovered tree stays usable for further writes.
///
/// The matrix is per window x durability mode. The commit windows kill inside
/// a victim transaction; the checkpoint/close windows let every victim
/// transaction commit first and kill inside the following mdbx_env_sync_ex()
/// or the syncing mdbx_env_close() - at the pre-sync of the data pages
/// (non-WRITEMAP MDBX_SAFE_NOSYNC, the accumulating recipe of the
/// flush-error-fatal-gh0322 unit) or at the meta-pages flush (MDBX_WRITEMAP |
/// MDBX_NOMETASYNC, the half-synchronous-weak-last recipe). The accumulating
/// legs run the same commit windows under the accumulating transports.
///
/// Windows: the fork-based victim is POSIX-only, so the suite is registered
/// for non-Windows targets only (the multi-actor Windows coverage stays with
/// the mdbx_test framework's --inject-writefault smoke scenarios).

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../test-env.h++"

#if defined(MDBX_PROBES)
#include "../probe-ctl.h++"
#endif /* MDBX_PROBES */

#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(MDBX_PROBES)

namespace {

constexpr unsigned kBaselineTxns = 3;
constexpr unsigned kVictimTxns = 2;
constexpr size_t kVictimValueSize = 1000;
constexpr unsigned kVictimRecords = 16;

const char *const kDb = "crash-window.mdbx";

struct child_summary {
  pid_t pid = -1;
  bool signaled = false;
  int termsig = 0;
  int exit_code = 0;
};

/* The victim's opening ladder: the per-process probe activation, the
 * environment open with the window's flags and, for the accumulating
 * non-WRITEMAP transports, the zero presync threshold that makes the
 * explicit sync always take the pre-sync leg (the recipe of the
 * flush-error-fatal-gh0322 unit). The threshold is an option of the opened
 * environment: before the open the lck does not exist yet and the setter
 * refuses with MDBX_EPERM. */
MDBX_env *victim_open(MDBX_env_flags_t flags, bool zero_presync_threshold) {
  mdbx_tst_setenv("MDBX_PROBES", "1"); /* per-process probe activation, must precede the first site hit */

  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(101);
  if (mdbx_env_open(env, kDb, flags, 0644) != MDBX_SUCCESS)
    _exit(102);
  if (zero_presync_threshold && mdbx_env_set_option(env, MDBX_opt_presync_threshold, 0) != MDBX_SUCCESS)
    _exit(103);
  return env;
}

/* The victim's named dbi and the baseline commits. */
MDBX_dbi victim_baseline(MDBX_env *env) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    _exit(104);
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
    _exit(105);
  if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
    _exit(106);

  char key[32], value[256];
  for (unsigned i = 0; i < kBaselineTxns; ++i) {
    if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
      _exit(107);
    std::snprintf(key, sizeof key, "base%u", i);
    std::snprintf(value, sizeof value, "baseline-%u", i);
    MDBX_val k{key, std::strlen(key)}, v{value, std::strlen(value)};
    if (mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS)
      _exit(108);
    if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
      _exit(109);
  }
  return dbi;
}

/* The victim payload: kVictimTxns commits of kVictimRecords 1000-byte
 * records each. For the commit windows the kill-rule is armed before them
 * and the death lands inside one; for the checkpoint/close windows they run
 * unarmed, accumulating the unsynced payload (or the metasync debt) for the
 * checkpoint to flush. */
void victim_payload(MDBX_env *env, MDBX_dbi dbi) {
  char key[32];
  std::vector<char> big(kVictimValueSize, 'x');
  for (unsigned i = 0; i < kVictimTxns; ++i) {
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
      _exit(110);
    for (unsigned j = 0; j < kVictimRecords; ++j) {
      std::snprintf(key, sizeof key, "victim%u-%02u", i, j);
      MDBX_val k{key, std::strlen(key)}, v{big.data(), big.size()};
      if (mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS)
        _exit(111);
    }
    if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
      _exit(112);
  }
}

/* The victim of a commit window: opens the environment, commits the baseline,
 * then arms the kill-rule and commits the victim transactions - the process
 * must die by SIGKILL inside one of them. Reaching the end alive means the
 * kill-rule did not fire and the caller must fail the test. */
void run_victim(MDBX_env_flags_t flags, const char *kill_rule, unsigned kill_at) {
  MDBX_env *const env = victim_open(flags, false);
  MDBX_dbi dbi = victim_baseline(env);

  /* Zero the commit-step counters (the baseline commits evaluated the sites
   * too) and arm the kill at the kill_at-th evaluation after the reset. */
  char reply[256];
  if (mdbx_probe_ctl("reset commit_*", reply, sizeof reply) != 0)
    _exit(113);
  char cmd[128];
  std::snprintf(cmd, sizeof cmd, "kill %s %u", kill_rule, kill_at);
  if (mdbx_probe_ctl(cmd, reply, sizeof reply) != 0)
    _exit(114);
  std::snprintf(cmd, sizeof cmd, "query %s", kill_rule);
  mdbx_probe_ctl(cmd, reply, sizeof reply);

  victim_payload(env, dbi);

  /* Survived: the kill-rule never fired. */
  mdbx_env_close(env);
  _exit(42);
}

/* The victim of a checkpoint/close window: every commit completes first -
 * the metasync site evaluates on the commit path too (the prev-meta sync of
 * the NOMETASYNC commit, for one), so arming must wait until after the
 * commits - then the exact site's counter is reset, the kill
 * armed at its first evaluation, and the checkpoint (mdbx_env_sync_ex) or
 * the syncing close (mdbx_env_close, which calls the same env_sync(force)
 * internally) must die inside it. Reaching the end alive means the kill-rule
 * did not land and the caller must fail the test. */
void run_checkpoint_victim(MDBX_env_flags_t flags, bool zero_presync_threshold, const char *kill_site,
                           bool death_in_close) {
  MDBX_env *const env = victim_open(flags, zero_presync_threshold);
  MDBX_dbi dbi = victim_baseline(env);
  victim_payload(env, dbi);

  /* Zero the exact site's counter by its name and arm the kill at the first
   * evaluation after the reset. */
  char reply[256], cmd[128];
  std::snprintf(cmd, sizeof cmd, "reset %s", kill_site);
  if (mdbx_probe_ctl(cmd, reply, sizeof reply) != 0)
    _exit(113);
  std::snprintf(cmd, sizeof cmd, "kill %s 1", kill_site);
  if (mdbx_probe_ctl(cmd, reply, sizeof reply) != 0)
    _exit(114);
  std::snprintf(cmd, sizeof cmd, "query %s", kill_site);
  mdbx_probe_ctl(cmd, reply, sizeof reply);

  /* The death must land inside the checkpoint or the syncing close; a return
   * (of any code) means the kill-rule did not land. */
  const int rc = death_in_close ? mdbx_env_close(env) : mdbx_env_sync_ex(env, true, false);
  (void)rc;
  _exit(42);
}

/* Runs the victim body in a forked child and requires a SIGKILL death. */
template <typename VICTIM> void expect_victim_killed(VICTIM victim) {
  child_summary child;
  child.pid = fork();
  ASSERT_GE(child.pid, 0) << "fork() failed";
  if (child.pid == 0)
    victim(); /* never returns */
  int status = 0;
  ASSERT_EQ(waitpid(child.pid, &status, 0), child.pid) << "waitpid failed";
  if (WIFSIGNALED(status)) {
    child.signaled = true;
    child.termsig = WTERMSIG(status);
  } else if (WIFEXITED(status)) {
    child.exit_code = WEXITSTATUS(status);
  }
  /* 42 = the victim survived (the kill-rule did not fire); any other exit
   * code is the victim's own failure-path ladder. */
  ASSERT_TRUE(child.signaled && child.termsig == SIGKILL)
      << "the victim must die by SIGKILL inside the armed commit, got " << (child.signaled ? "signal" : "exit") << " "
      << (child.signaled ? child.termsig : child.exit_code);
}

/* The victim-phase expectation of a window: mid_commit_absent - the kill
 * landed before the first victim txn's meta update completed, the txn is
 * absent; mid_commit_weak_present - the kill landed after it, the
 * written-but-uncommitted meta update is accepted as weak by the boot-id
 * check and the txn is visible; all_committed - the kill landed in the
 * checkpoint/close that followed ALL the commits, so every committed txn
 * must be fully present (the process-death model keeps the page cache, a
 * committed txn reading as absent is a failure), with no torn txn: a victim
 * txn's key set is atomic, all the keys with their full values or none. */
enum class victim_fate { mid_commit_absent, mid_commit_weak_present, all_committed };

/* Reopens the database and verifies the durability contract: the recovery
 * must succeed, the baseline must be intact, the victim-phase keys must be
 * present per the window's fate, and the recovered tree must stay writable.
 *
 * The reopen carries MDBX_ACCEDE: the dead writer's durability mode (the
 * MDBX_SAFE_NOSYNC/MDBX_NOMETASYNC legs) stays recorded in the lock file, and
 * a plain durable open refuses it with MDBX_INCOMPATIBLE whenever the lck
 * seize attaches cooperatively - a foreign-held byte-0 lock turns the
 * exclusive seize into the shared fallback (src/lck-posix.c,
 * `@anchor:lck-seize-shared-return-false`), the region wipe runs on the
 * exclusive seize only (src/lck.c, `@anchor:lck-setup-locked-memset-wipe`) and
 * the open-time rigorous check then compares the stale recorded mode against
 * the opener's durable flags. That refusal is the documented mode-mixing
 * contract (the MDBX_ACCEDE description in mdbx.h), so the recovery opens in
 * the recorded mode: this asserts the data presence after the recovery, not
 * the mode acceptance. */
void expect_recovery_state(victim_fate fate) {
  MDBX_env *env = nullptr;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR | MDBX_ACCEDE, 0644), MDBX_SUCCESS) << "the recovery must succeed";
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);

  char key[32];
  MDBX_val k, v;
  char expect[64];
  for (unsigned i = 0; i < kBaselineTxns; ++i) {
    std::snprintf(key, sizeof key, "base%u", i);
    std::snprintf(expect, sizeof expect, "baseline-%u", i);
    k = {key, std::strlen(key)};
    ASSERT_EQ(mdbx_get(txn, dbi, &k, &v), MDBX_SUCCESS) << "baseline key " << key << " must survive";
    ASSERT_EQ(v.iov_len, std::strlen(expect)) << "baseline value corrupted";
    ASSERT_EQ(std::memcmp(v.iov_base, expect, v.iov_len), 0) << "baseline value corrupted";
  }

  if (fate == victim_fate::all_committed) {
    /* Full presence: every key of every victim txn with its full value. */
    const std::vector<char> big(kVictimValueSize, 'x');
    for (unsigned i = 0; i < kVictimTxns; ++i)
      for (unsigned j = 0; j < kVictimRecords; ++j) {
        std::snprintf(key, sizeof key, "victim%u-%02u", i, j);
        k = {key, std::strlen(key)};
        ASSERT_EQ(mdbx_get(txn, dbi, &k, &v), MDBX_SUCCESS)
            << "the victim txn " << i << " committed before the kill must be fully present, key " << key;
        ASSERT_EQ(v.iov_len, big.size()) << "the victim txn " << i << " is torn, key " << key;
        ASSERT_EQ(std::memcmp(v.iov_base, big.data(), v.iov_len), 0)
            << "the victim txn " << i << " is torn, key " << key;
      }
  } else {
    for (unsigned i = 0; i < kVictimTxns; ++i) {
      std::snprintf(key, sizeof key, "victim%u-00", i);
      k = {key, std::strlen(key)};
      const int rc = mdbx_get(txn, dbi, &k, &v);
      if (i == 0)
        EXPECT_EQ(rc, fate == victim_fate::mid_commit_weak_present ? MDBX_SUCCESS : MDBX_NOTFOUND)
            << "the first victim txn (killed mid-commit) is "
            << (fate == victim_fate::mid_commit_weak_present ? "expected to be" : "not")
            << " visible after the recovery";
      else
        EXPECT_EQ(rc, MDBX_NOTFOUND) << "the second victim txn must be absent (never committed)";
    }
  }
  ASSERT_EQ(mdbx_txn_abort(txn), MDBX_SUCCESS);

  /* The recovered tree must stay usable. */
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
  char postkey[] = "post-crash", postval[] = "writable";
  MDBX_val pk{postkey, 10}, pv{postval, 8};
  ASSERT_EQ(mdbx_put(txn, dbi, &pk, &pv, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_close(env), MDBX_SUCCESS) << "the close must succeed after the recovery";
}

/* One commit-window crash scenario end-to-end. The accumulating mode runs
 * the same window under the accumulating transport - MDBX_SAFE_NOSYNC on
 * the non-WRITEMAP leg, MDBX_NOMETASYNC on the WRITEMAP one: the durability
 * axis of the matrix. */
void run_crash_window(bool writemap, const char *kill_rule, unsigned kill_at, bool victim_first_present,
                      bool accumulating = false) {
  const env_files_guard files({kDb});
  /* The matrix requires the dead-owner recovery: the killed victim leaves
   * the write lock dead-owned and every subsequent commit/open strands -
   * the documented https://github.com/Mithril-mine/libmdbx-devel/issues/565 limitation turns the rounds into watchdog
   * timeouts (as observed on the 2026-11-24 nightly, once the lock-1988/2001 cells ran this corpus for the first time);
   * under the Windows locking there is no fork at all. The skip enumerates exactly the modes the scenario cannot work
   * in: a newly added locking mode falls through to the honest run-or-fail, never to a silent skip (the dead-owner.c++
   * corpus carries the strand characterization for these modes). */
  const int locking = mdbx_tst_config_locking_scheme();
  if (locking == MDBX_TST_LOCKING_POSIX1988 || locking == MDBX_TST_LOCKING_POSIX2001 ||
      locking == MDBX_TST_LOCKING_WIN32FILES) {
    GTEST_SKIP() << "SKIPPED: the dead-owner recovery is unavailable with this locking mode "
                    "(see https://github.com/Mithril-mine/libmdbx-devel/issues/565)";
  }
  /* The WRITEMAP fork-kill scenarios wedge the Valgrind-instrumented
   * process: after the victim's death the parent's recovery reopen spins
   * at 100% CPU for hours issuing nothing but the rt_sigprocmask/gettid
   * pairs of valgrind's own syscall-wrapping loop - 1.5M syscalls per 10
   * seconds, three quarters of it kernel time, with no client-relevant
   * syscall at all (no futex, no I/O, no mmap). The non-WRITEMAP siblings
   * pass, and enabling valgrind's gdbserver (--vgdb=yes) changes the
   * behavior entirely, so the wedge is valgrind-internal and cannot be
   * worked around here. */
  if (writemap && mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the WRITEMAP fork-kill recovery wedges the instrumented process";
  }
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  /* The accumulating transports: MDBX_SAFE_NOSYNC on the non-WRITEMAP leg,
   * MDBX_NOMETASYNC on the WRITEMAP one. */
  MDBX_env_flags_t flags = MDBX_NOSUBDIR;
  if (writemap)
    flags |= MDBX_WRITEMAP;
  if (accumulating)
    flags |= writemap ? MDBX_NOMETASYNC : MDBX_SAFE_NOSYNC;
  ASSERT_NO_FATAL_FAILURE(expect_victim_killed([&] { run_victim(flags, kill_rule, kill_at); }));
  ASSERT_NO_FATAL_FAILURE(expect_recovery_state(victim_first_present ? victim_fate::mid_commit_weak_present
                                                                     : victim_fate::mid_commit_absent));
}

/* One checkpoint/close crash-window scenario end-to-end. The writer-lock
 * state at the death point selects the locking modes: the presync site
 * (presync_data_flush_err) evaluates in env_sync() after the pre-sync flush
 * returned and before lck_txn_lock(), so the writer lock is NOT held at the
 * death - the reopen is clean in every locking flavor and no dead-owner
 * recovery is needed; the metasync site (meta_sync_flush_err) fires under
 * the held writer lock - the reopen must seize the dead owner, exactly as
 * the commit windows do. */
void run_checkpoint_crash_window(MDBX_env_flags_t flags, bool zero_presync_threshold, const char *kill_site,
                                 bool death_in_close, bool writer_lock_held_at_death) {
  const env_files_guard files({kDb});
  const int locking = mdbx_tst_config_locking_scheme();
  if (writer_lock_held_at_death && (locking == MDBX_TST_LOCKING_POSIX1988 || locking == MDBX_TST_LOCKING_POSIX2001 ||
                                    locking == MDBX_TST_LOCKING_WIN32FILES)) {
    GTEST_SKIP() << "SKIPPED: the dead-owner recovery is unavailable with this locking mode "
                    "(see https://github.com/Mithril-mine/libmdbx-devel/issues/565)";
  }
  /* The WRITEMAP transports carry the same Valgrind wedge as the commit
   * windows (see run_crash_window above for the wedge's characterization). */
  if ((flags & MDBX_WRITEMAP) && mdbx_tst_running_on_valgrind()) {
    GTEST_SKIP() << "SKIPPED under Valgrind: the WRITEMAP fork-kill recovery wedges the instrumented process";
  }
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  ASSERT_NO_FATAL_FAILURE(
      expect_victim_killed([&] { run_checkpoint_victim(flags, zero_presync_threshold, kill_site, death_in_close); }));
  ASSERT_NO_FATAL_FAILURE(expect_recovery_state(victim_fate::all_committed));
}

} // namespace

/* --- the crash-window matrix, non-WRITEMAP transport -------------------- */

TEST(crash_windows, kill_before_write_pages) { run_crash_window(false, "commit_write_pages_begin", 1, false); }

TEST(crash_windows, kill_at_first_dirty_page) { run_crash_window(false, "commit_write_page", 1, false); }

TEST(crash_windows, kill_after_write_pages) { run_crash_window(false, "commit_write_pages_done", 1, false); }

TEST(crash_windows, kill_at_meta_update_begin) { run_crash_window(false, "commit_meta_update_begin", 1, false); }

TEST(crash_windows, kill_after_meta_update) { run_crash_window(false, "commit_meta_update_done", 1, true); }

/* NOTE: the non-WRITEMAP durable default has NO separate meta-sync step: the
 * data and the meta pages are written through the O_DSYNC dsync-fd, so the
 * meta pwrite is durable on return and the commit_meta_sync_* sites only
 * evaluate in the lazy-fd configurations (no O_DSYNC, SAFE_NOSYNC). The
 * msync-bracketed sync window is covered by the WRITEMAP tests below. */

/* --- the crash-window matrix, WRITEMAP transport ------------------------- */

TEST(crash_windows, writemap_kill_at_meta_update_begin) {
  run_crash_window(true, "commit_meta_update_begin", 1, false);
}

TEST(crash_windows, writemap_kill_after_meta_update) { run_crash_window(true, "commit_meta_update_done", 1, true); }

TEST(crash_windows, writemap_kill_before_meta_sync) { run_crash_window(true, "commit_meta_sync_begin", 1, true); }

TEST(crash_windows, writemap_kill_after_meta_sync) { run_crash_window(true, "commit_meta_sync_done", 1, true); }

/* --- the checkpoint/close crash-window matrix ---------------------------- */

/* The checkpoint window: with every victim txn committed (MDBX_SAFE_NOSYNC
 * accumulates the unsynced pages), the explicit checkpoint takes the pre-sync
 * leg of env_sync() - the presync site evaluates there after the flush
 * returned and before lck_txn_lock(), so the writer lock is NOT held at the
 * death and the reopen is clean in every locking flavor. */
TEST(crash_windows, checkpoint_kill_at_presync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", false, false);
}

/* The checkpoint window on the half-synchronous-weak-last transport: with
 * the head steady and unsynced_pages zero, the checkpoint skips
 * dxb_sync_locked() and fires the meta_sync() leg - under the held writer
 * lock, so the reopen must seize the dead owner (the commit-window skip
 * ladder applies). */
TEST(crash_windows, checkpoint_kill_at_metasync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_NOMETASYNC, false, "meta_sync_flush_err", false,
                              true);
}

/* The syncing-close window: mdbx_env_close() calls the same env_sync(force)
 * internally, so the accumulating pre-sync leg kills there; the writer lock
 * is not held at the presync death, every locking flavor runs. */
TEST(crash_windows, close_kill_at_presync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", true, false);
}

/* --- the accumulating-mode legs of the commit windows --------------------- */

/* The same commit windows under the accumulating transports: the matrix is
 * per window x durability mode. On the non-WRITEMAP leg the SAFE_NOSYNC
 * commits leave the head weak, and only the windows whose kill sites precede
 * the head's state change clone honestly: the kill_at=1 rule lands at the
 * first evaluation after the reset, and under SAFE_NOSYNC the first
 * evaluation of commit_meta_update_done hits the weak-to-steady re-sign of
 * the weak head inside the victim txn's own commit (the sign-only re-commit
 * of src/dxb.c via the gc-make-steady re-sign of src/gc-get.c), so the
 * victim's own meta update never happens and the durable twin's
 * "meta update completed" presence does not transfer. The
 * commit_meta_sync_* sites evaluate shifted by one commit there (the victim
 * txn carrying them completes fully), for the same reason. Pinning those
 * windows would take kill-rule counting beyond the cloning scope, so the
 * accumulating non-WRITEMAP leg carries the page-writing and the
 * meta-update-begin windows only - the meta-sync step itself stays covered
 * by the WRITEMAP legs below and by the checkpoint/close windows above. */

TEST(crash_windows, safe_nosync_kill_before_write_pages) {
  run_crash_window(false, "commit_write_pages_begin", 1, false, true);
}

TEST(crash_windows, safe_nosync_kill_at_first_dirty_page) {
  run_crash_window(false, "commit_write_page", 1, false, true);
}

TEST(crash_windows, safe_nosync_kill_after_write_pages) {
  run_crash_window(false, "commit_write_pages_done", 1, false, true);
}

TEST(crash_windows, safe_nosync_kill_at_meta_update_begin) {
  run_crash_window(false, "commit_meta_update_begin", 1, false, true);
}

/* The WRITEMAP accumulating transport: the NOMETASYNC commits leave the meta
 * page unsynced (the meta-sync msync goes through with MDBX_SYNC_NONE), but
 * the data pages stay msynced by every commit, so the head carries the
 * steady sign as in the durable default and the kill sites evaluate at the
 * same positions - the windows clone honestly. */

TEST(crash_windows, writemap_nometasync_kill_at_meta_update_begin) {
  run_crash_window(true, "commit_meta_update_begin", 1, false, true);
}

TEST(crash_windows, writemap_nometasync_kill_after_meta_update) {
  run_crash_window(true, "commit_meta_update_done", 1, true, true);
}

TEST(crash_windows, writemap_nometasync_kill_before_meta_sync) {
  run_crash_window(true, "commit_meta_sync_begin", 1, true, true);
}

TEST(crash_windows, writemap_nometasync_kill_after_meta_sync) {
  run_crash_window(true, "commit_meta_sync_done", 1, true, true);
}

#else /* !MDBX_PROBES: the kill-rule requires the probe machinery */

TEST(crash_windows, disabled_without_probes) { GTEST_SKIP() << "requires the probe-bus build (MDBX_PROBES)"; }

#endif /* MDBX_PROBES */
