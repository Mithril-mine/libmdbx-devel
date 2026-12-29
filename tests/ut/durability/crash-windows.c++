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
///  - the recovery must succeed (the environment reopens cleanly, the file passes the structural mdbx_env_chk());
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
/// or the syncing mdbx_env_close() - at the pre-sync of the data pages (both
/// transports of the accumulating MDBX_SAFE_NOSYNC payload), at the
/// weak-to-steady meta update of the sync's dxb_sync_locked() (the shared
/// engine of commit/checkpoint/close, src/dxb.c; MDBX_SAFE_NOSYNC) or at the
/// meta-pages flush of meta_sync() (src/meta.c; MDBX_WRITEMAP |
/// MDBX_NOMETASYNC, the half-synchronous-weak-last recipe). The accumulating
/// legs run the same commit windows under the accumulating transports; the
/// durable-default windows reopen plain, the accumulating ones with
/// MDBX_ACCEDE (the recorded mode) - see expect_recovery_state().
///
/// The windows assume a disk-backed cwd: the process-death model and the
/// sync paths they kill inside need a real (non-in-core) filesystem, so an
/// in-core cwd (tmpfs/ramfs and friends - the engine's
/// osal_check_fs_incore() family) and overlayfs skip the unit.
///
/// Windows: the fork-based victim is POSIX-only, so the suite is registered
/// for non-Windows targets only (the multi-actor Windows coverage stays with
/// the mdbx_test framework's --inject-writefault smoke scenarios).

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fs-type.h++"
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
#include <strings.h>
#include <vector>

#if defined(MDBX_PROBES)

namespace {

constexpr unsigned kBaselineTxns = 3;
constexpr unsigned kVictimTxns = 2;
constexpr size_t kVictimValueSize = 1000;
constexpr unsigned kVictimRecords = 16;

/* The victim children arm their own scaled alarm (the runaway cap, the
 * crash-storm/dead-owner/lock-events pattern) and the parent's wait is
 * bounded a grace past it: a stranded lock or a hung victim must fail as a
 * bounded assertion - the SIGALRM death reads "got signal 14", an
 * uncollected one dies by this budget - never as the cluster's TIMEOUT
 * (the same failure mode the dead-owner skip ladder avoids,
 * https://github.com/Mithril-mine/libmdbx-devel/issues/565). The parent's
 * budget must exceed the child's: on a hang the child's own alarm is what
 * kills it, and the parent collects that death. */
constexpr unsigned kVictimWatchdogSeconds = 10;
constexpr unsigned kCollectDeadlineSeconds = kVictimWatchdogSeconds + 5;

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
 * refuses with MDBX_EPERM.
 *
 * The victim bodies run in the forked child and die by SIGKILL inside these
 * very C calls (the kill sites are the C API's own steps, the exit ladder is
 * _exit), so the managed classes cannot own here - the raw handles stay,
 * the reason at the site (tests/AGENTS.md, "Hygiene and handles"). */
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

/* The shared reset/arm ladder of the victims: zero the reset_target's
 * counters ("commit_*" for the commit windows - the baseline commits
 * evaluated the commit-step sites too; the exact site's name for the
 * checkpoint/close ones - every commit completed before it, so the first
 * evaluation belongs to the checkpoint/close itself) and arm the kill at
 * the kill_at-th evaluation of the rule after the reset. Both requests are
 * checked; the reply content is unused, a failed request exits with the
 * victim's own failure ladder. */
void arm_kill(const char *reset_target, const char *kill_rule, unsigned kill_at) {
  char reply[256], cmd[128];
  std::snprintf(cmd, sizeof cmd, "reset %s", reset_target);
  if (mdbx_probe_ctl(cmd, reply, sizeof reply) != 0)
    _exit(113);
  std::snprintf(cmd, sizeof cmd, "kill %s %u", kill_rule, kill_at);
  if (mdbx_probe_ctl(cmd, reply, sizeof reply) != 0)
    _exit(114);
}

/* The victim of a commit window: opens the environment, commits the baseline,
 * then arms the kill-rule and commits the victim transactions - the process
 * must die by SIGKILL inside one of them. Reaching the end alive means the
 * kill-rule did not fire and the caller must fail the test. */
void run_victim(MDBX_env_flags_t flags, const char *kill_rule, unsigned kill_at) {
  alarm(mdbx_tst_scaled_wait_seconds(
      kVictimWatchdogSeconds)); /* the runaway cap: a stranded lock must not hang the test */
  MDBX_env *const env = victim_open(flags, false);
  MDBX_dbi dbi = victim_baseline(env);

  arm_kill("commit_*", kill_rule, kill_at);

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
  alarm(mdbx_tst_scaled_wait_seconds(
      kVictimWatchdogSeconds)); /* the runaway cap: a stranded lock must not hang the test */
  MDBX_env *const env = victim_open(flags, zero_presync_threshold);
  MDBX_dbi dbi = victim_baseline(env);
  victim_payload(env, dbi);

  arm_kill(kill_site, kill_site, 1);

  /* The death must land inside the checkpoint or the syncing close; a return
   * (of any code) means the kill-rule did not land. */
  const int rc = death_in_close ? mdbx_env_close(env) : mdbx_env_sync_ex(env, true, false);
  (void)rc;
  _exit(42);
}

/* Runs the victim body in a forked child and requires a SIGKILL death.
 * The wait is bounded (a grace past the victim's own scaled alarm), so a
 * hung victim fails as a bounded assertion - the SIGALRM death reads
 * "got signal 14", an uncollected one dies by this budget - instead of
 * eating the cluster's TIMEOUT. */
template <typename VICTIM> void expect_victim_killed(VICTIM victim) {
  child_summary child;
  child.pid = fork();
  ASSERT_GE(child.pid, 0) << "fork() failed";
  if (child.pid == 0)
    victim(); /* never returns */
  /* kills and reaps the child on an exit path that did not wait for it */
  mdbx_tst::child_guard child_lifetime(child.pid);
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status_within(child.pid, &status, mdbx_tst_scaled_wait_seconds(kCollectDeadlineSeconds)))
      << "the victim was not collected within the watchdog budget";
  child_lifetime.release();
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
 * committed txn reading as absent is a failure). */
enum class victim_fate { mid_commit_absent, mid_commit_weak_present, all_committed };

/* The shared skip ladder of the fork-kill scenarios; the reason each
 * condition makes the scenario unrunnable is stated at its arm. Returns the
 * skip reason, an empty string when the scenario runs:
 *  - the dead-owner recovery: the scenarios whose kill site evaluates under
 *    the held writer lock leave the write lock dead-owned, and every
 *    subsequent commit/open strands - the documented
 *    https://github.com/Mithril-mine/libmdbx-devel/issues/565 limitation turns the rounds into watchdog
 *    timeouts (as observed on the 2026-11-24 nightly, once the lock-1988/2001 cells ran this corpus for the first
 * time); under the Windows locking there is no fork at all. The skip enumerates exactly the modes the scenario cannot
 * work in: a newly added locking mode falls through to the honest run-or-fail, never to a silent skip (the
 * dead-owner.c++ corpus carries the strand characterization for these modes);
 *  - the WRITEMAP fork-kill scenarios wedge the Valgrind-instrumented
 *    process: after the victim's death the parent's recovery reopen spins
 *    at 100% CPU for hours issuing nothing but the rt_sigprocmask/gettid
 *    pairs of valgrind's own syscall-wrapping loop - 1.5M syscalls per 10
 *    seconds, three quarters of it kernel time, with no client-relevant
 *    syscall at all (no futex, no I/O, no mmap). The non-WRITEMAP siblings
 *    pass, and enabling valgrind's gdbserver (--vgdb=yes) changes the
 *    behavior entirely, so the wedge is valgrind-internal and cannot be
 *    worked around here;
 *  - the disk-backed-cwd premise: the windows assume a disk-backed cwd - on
 *    an in-core filesystem the environment opens with env->incore set and
 *    skips the sync paths the windows kill inside (the engine's
 *    osal_check_fs_incore() family, src/osal/posix/osal-fs.c), so the armed
 *    kill sites never evaluate - and overlayfs (the CI containers' shape)
 *    sits outside the durability model the matrix verifies the same way;
 *  - the RUNTIME_LIMIT budget: the scenario degrades to the documented skip
 *    state instead of digging past the soft deadline. */
std::string crash_window_skip_reason(bool dead_owner_at_death, bool writemap) {
  /* the cwd is process-global: one check answers for every scenario. The
   * in-core classification mirrors the engine's rule (osal_check_fs_incore(),
   * src/osal/posix/osal-fs.c): the four name-rule filesystems case-
   * insensitively (the BSD/macOS f_fstypename carries mfs, the names' case
   * varies there), the magic-rule ones exactly - overlayfs joins them for
   * the containers' shape. */
  const std::string fstype = mdbx_tst::filesystem_type_of(".");
  const auto incore_fs = [](const std::string &name) {
    return strcasecmp(name.c_str(), "tmpfs") == 0 || strcasecmp(name.c_str(), "mfs") == 0 ||
           strcasecmp(name.c_str(), "ramfs") == 0 || strcasecmp(name.c_str(), "romfs") == 0 || name == "cramfs" ||
           name == "squashfs" || name == "overlayfs";
  };
  if (incore_fs(fstype))
    return "SKIPPED: the cwd is on " + fstype + ", the windows assume a disk-backed cwd";
  if (dead_owner_at_death) {
    const int locking = mdbx_tst_config_locking_scheme();
    if (locking == MDBX_TST_LOCKING_POSIX1988 || locking == MDBX_TST_LOCKING_POSIX2001 ||
        locking == MDBX_TST_LOCKING_WIN32FILES)
      return "SKIPPED: the dead-owner recovery is unavailable with this locking mode "
             "(see https://github.com/Mithril-mine/libmdbx-devel/issues/565)";
  }
  if (writemap && mdbx_tst_running_on_valgrind())
    return "SKIPPED under Valgrind: the WRITEMAP fork-kill recovery wedges the instrumented process";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT())
    return "SKIPPED by RUNTIME_LIMIT";
  return std::string();
}

/* Reopens the database and verifies the durability contract: the recovery
 * must succeed (with the structural mdbx_env_chk() pass), the baseline must
 * be intact, the victim-phase keys must be present per the window's fate,
 * and the recovered tree must stay writable.
 *
 * The accede flag selects the recovery open's mode. The nine durable-default
 * windows reopen PLAIN (MDBX_NOSUBDIR only), asserting the plain durable
 * reopen path itself - a blanket MDBX_ACCEDE would never exercise it; the
 * accumulating legs and the checkpoint/close rows open with MDBX_ACCEDE.
 * The dead writer's durability mode (the MDBX_SAFE_NOSYNC/MDBX_NOMETASYNC
 * legs) stays recorded in the lock file, and a plain durable open refuses it
 * with MDBX_INCOMPATIBLE whenever the lck seize attaches cooperatively - a
 * foreign-held byte-0 lock turns the exclusive seize into the shared fallback
 * (src/lck-posix.c, `@anchor:lck-seize-shared-return-false`), the region wipe
 * runs on the exclusive seize only (src/lck.c,
 * `@anchor:lck-setup-locked-memset-wipe`) and the open-time rigorous check
 * then compares the stale recorded mode against the opener's flags
 * (env_rigorous_envmode_diff(), src/env.c): any recorded ENV_DURABILITY_FLAGS
 * mode (MDBX_SAFE_NOSYNC | MDBX_UTTERLY_NOSYNC | MDBX_NOMETASYNC,
 * src/internals.h) pulls MDBX_WRITEMAP into the rigorous mask as well, so
 * the MDBX_WRITEMAP | MDBX_NOMETASYNC legs keep ACCEDE too - a plain durable
 * open of them refuses on the WRITEMAP diff alone, exactly as in
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1255. That refusal is the documented mode-mixing
 * contract (the MDBX_ACCEDE description in mdbx.h), so the ACCEDE reopen
 * asserts the data presence after the recovery, not the mode acceptance. */
void expect_recovery_state(victim_fate fate, bool accede) {
  /* The plain durable reopen is the asserted subject of the durable-default
   * windows - the robust_synchronous naming is that plainness (the C++
   * construction's accede flag is the original's conditional MDBX_ACCEDE). */
  mdbx::env_managed env;
  ASSERT_EQ(mdbx_tst_rc_of([&] {
              env = mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                                      mdbx::operate_parameters().write_file_io().robust_synchronous(), accede);
            }),
            MDBX_SUCCESS)
      << "the recovery must succeed";

  /* The structural check of the recovered file (the mdbx_chk level of the
   * crash-window matrix): the recovery must leave the file structurally clean, not
   * merely readable. The zeroed callbacks instance is silent (the
   * chk-verdicts corpus's idiom), a counted problem surfaces as the
   * MDBX_PROBLEM result, and a problem an application accounts itself goes
   * through mdbx_env_chk_encount_problem() into this same context. */
  MDBX_chk_callbacks_t cb;
  std::memset(&cb, 0, sizeof cb);
  MDBX_chk_context_t ctx;
  std::memset(&ctx, 0, sizeof ctx);
  ASSERT_EQ(mdbx_env_chk(env.handle(), &cb, &ctx, MDBX_CHK_DEFAULTS, MDBX_chk_result, 0), MDBX_SUCCESS)
      << "the recovered file must be structurally clean";
  ASSERT_EQ(ctx.result.total_problems, 0u) << "the recovered file must be structurally clean";

  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);

  char key[32];
  MDBX_val k, v;
  char expect[64];
  for (unsigned i = 0; i < kBaselineTxns; ++i) {
    std::snprintf(key, sizeof key, "base%u", i);
    std::snprintf(expect, sizeof expect, "baseline-%u", i);
    k = {key, std::strlen(key)};
    ASSERT_EQ(mdbx_get(txn.handle(), dbi, &k, &v), MDBX_SUCCESS) << "baseline key " << key << " must survive";
    ASSERT_EQ(v.iov_len, std::strlen(expect)) << "baseline value corrupted";
    ASSERT_EQ(std::memcmp(v.iov_base, expect, v.iov_len), 0) << "baseline value corrupted";
  }

  /* The victim-phase keys per the window's fate: the first N victim txns
   * must be fully present - every key with its full 1000-byte value - and
   * the rest absent. N = 0 for the mid_commit_absent fate, N = 1 for the
   * mid_commit_weak_present one, N = kVictimTxns for the all_committed one.
   * One loop for all three fates, pinning every key: a victim txn's key set
   * is atomic - all the keys with their full values or none - so a torn
   * (partially visible) txn must fail, and a present-but-unchecked key
   * cannot hide one. */
  const unsigned present_txns =
      fate == victim_fate::mid_commit_absent ? 0u : (fate == victim_fate::mid_commit_weak_present ? 1u : kVictimTxns);
  const std::vector<char> big(kVictimValueSize, 'x');
  for (unsigned i = 0; i < kVictimTxns; ++i)
    for (unsigned j = 0; j < kVictimRecords; ++j) {
      std::snprintf(key, sizeof key, "victim%u-%02u", i, j);
      k = {key, std::strlen(key)};
      if (i < present_txns) {
        ASSERT_EQ(mdbx_get(txn.handle(), dbi, &k, &v), MDBX_SUCCESS)
            << "the victim txn " << i << " must be fully present, key " << key;
        ASSERT_EQ(v.iov_len, big.size()) << "the victim txn " << i << " is torn, key " << key;
        ASSERT_EQ(std::memcmp(v.iov_base, big.data(), v.iov_len), 0)
            << "the victim txn " << i << " is torn, key " << key;
      } else {
        EXPECT_EQ(mdbx_get(txn.handle(), dbi, &k, &v), MDBX_NOTFOUND)
            << "the victim txn " << i << " must be absent (never committed), key " << key;
      }
    }
  ASSERT_NO_THROW(txn.abort());

  /* The recovered tree must stay usable. */
  ASSERT_NO_THROW(txn = env.start_write());
  char postkey[] = "post-crash", postval[] = "writable";
  MDBX_val pk{postkey, 10}, pv{postval, 8};
  ASSERT_EQ(mdbx_put(txn.handle(), dbi, &pk, &pv, MDBX_UPSERT), MDBX_SUCCESS);
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close()) << "the close must succeed after the recovery";
}

/* One commit-window crash scenario end-to-end. The accumulating mode runs
 * the same window under the accumulating transport - MDBX_SAFE_NOSYNC on
 * the non-WRITEMAP leg, MDBX_NOMETASYNC on the WRITEMAP one: the durability
 * axis of the matrix. The commit windows kill inside a write transaction,
 * under the held writer lock, so the dead-owner skip ladder always applies.
 * The accumulating legs reopen with MDBX_ACCEDE (the recorded mode), the
 * durable-default ones reopen plain - see expect_recovery_state(). */
void run_crash_window(bool writemap, const char *kill_rule, unsigned kill_at, bool victim_first_present,
                      bool accumulating = false) {
  const env_files_guard files({kDb});
  const std::string skip_reason = crash_window_skip_reason(true, writemap);
  if (!skip_reason.empty())
    GTEST_SKIP() << skip_reason;
  /* The accumulating transports: MDBX_SAFE_NOSYNC on the non-WRITEMAP leg,
   * MDBX_NOMETASYNC on the WRITEMAP one. */
  MDBX_env_flags_t flags = MDBX_NOSUBDIR;
  if (writemap)
    flags |= MDBX_WRITEMAP;
  if (accumulating)
    flags |= writemap ? MDBX_NOMETASYNC : MDBX_SAFE_NOSYNC;
  ASSERT_NO_FATAL_FAILURE(expect_victim_killed([&] { run_victim(flags, kill_rule, kill_at); }));
  ASSERT_NO_FATAL_FAILURE(expect_recovery_state(
      victim_first_present ? victim_fate::mid_commit_weak_present : victim_fate::mid_commit_absent, accumulating));
}

/* One checkpoint/close crash-window scenario end-to-end. The single
 * `presync` flag carries the whole correlation the two derived flags of the
 * former signature held: only the presync site (presync_data_flush_err)
 * evaluates in env_sync() after the pre-sync flush returned and before
 * lck_txn_lock(), so it alone dies with the writer lock NOT held - the zero
 * presync threshold of the victim open and the dead-owner-free skip ladder
 * of the scenario; every other site - the meta update and the meta sync of
 * dxb_sync_locked() (src/dxb.c), the meta_sync() flush (src/meta.c) - fires
 * under the held writer lock and the reopen must seize the dead owner,
 * exactly as the commit windows do. The checkpoint/close rows all run on the
 * accumulating transports, so the recovery always opens with MDBX_ACCEDE
 * (the recorded mode) - see expect_recovery_state(). */
/* presync=true pairs only with the presync_data_flush_err site (the only lock-free
 * death); all other sites die under the held writer lock and must pass presync=false. */
void run_checkpoint_crash_window(MDBX_env_flags_t flags, bool presync, const char *kill_site, bool death_in_close) {
  const env_files_guard files({kDb});
  const std::string skip_reason = crash_window_skip_reason(!presync, (flags & MDBX_WRITEMAP) != 0);
  if (!skip_reason.empty())
    GTEST_SKIP() << skip_reason;
  ASSERT_NO_FATAL_FAILURE(
      expect_victim_killed([&] { run_checkpoint_victim(flags, presync, kill_site, death_in_close); }));
  ASSERT_NO_FATAL_FAILURE(expect_recovery_state(victim_fate::all_committed, true));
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

/* The checkpoint (mdbx_env_sync_ex(force)) and the syncing close
 * (mdbx_env_close(), which calls the same env_sync(force) internally) share
 * the one engine - env_sync() and its dxb_sync_locked()/meta_sync() legs
 * (src/dxb.c, src/meta.c) - so every sync-side window has its close-side
 * twin. The rows are grouped per window, the sync side first within a pair;
 * the durability modes are the accumulating transports, whose recorded mode
 * makes the recovery open with MDBX_ACCEDE. */

/* The pre-sync of the data pages (env_sync()'s pre-sync leg, the presync
 * site after the flush returned and before lck_txn_lock()): the writer lock
 * is NOT held at the death and the reopen is clean in every locking flavor.
 * On the non-WRITEMAP leg the pre-sync flushes the accumulating
 * MDBX_SAFE_NOSYNC payload (the recipe of the flush-error-fatal-gh0322
 * unit). */
TEST(crash_windows, checkpoint_kill_at_presync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", false);
}

TEST(crash_windows, close_kill_at_presync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", true);
}

/* The same pre-sync window on the WRITEMAP transport: the pre-sync flush is
 * the msync of the data pages under the remap lock (src/env.c), the
 * MDBX_SAFE_NOSYNC commits accumulate the unsynced pages for it. */
TEST(crash_windows, checkpoint_kill_at_presync_writemap) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", false);
}

TEST(crash_windows, close_kill_at_presync_writemap) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_SAFE_NOSYNC, true, "presync_data_flush_err", true);
}

/* The weak-to-steady meta update of the checkpoint/close: under
 * MDBX_SAFE_NOSYNC the commits leave the head weak, so the sync's
 * dxb_sync_locked() (src/dxb.c, the shared engine of commit/checkpoint/
 * close) runs its meta update - the four windows kill inside it, under the
 * held writer lock (the dead-owner skip ladder applies). At the begin of
 * the meta update the head stays weak; past its done - and through the
 * meta-pages flush that follows it - the written state is what the recovery
 * accepts. */
TEST(crash_windows, checkpoint_kill_at_meta_update_begin) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_update_begin", false);
}

TEST(crash_windows, checkpoint_kill_at_meta_update_done) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_update_done", false);
}

TEST(crash_windows, checkpoint_kill_at_meta_sync_begin) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_sync_begin", false);
}

TEST(crash_windows, checkpoint_kill_at_meta_sync_done) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_sync_done", false);
}

/* The close-side twins of the meta-update windows: mdbx_env_close() runs
 * the same env_sync(force) internally, so the same four sites kill there. */
TEST(crash_windows, close_kill_at_meta_update_begin) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_update_begin", true);
}

TEST(crash_windows, close_kill_at_meta_update_done) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_update_done", true);
}

TEST(crash_windows, close_kill_at_meta_sync_begin) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_sync_begin", true);
}

TEST(crash_windows, close_kill_at_meta_sync_done) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_SAFE_NOSYNC, false, "commit_meta_sync_done", true);
}

/* The meta-pages flush of meta_sync() (src/meta.c): with the head steady and
 * the unsynced pages none, the sync skips dxb_sync_locked() and fires the
 * meta_sync() leg - under the held writer lock, so the reopen must seize
 * the dead owner (the dead-owner skip ladder applies). On the half-
 * synchronous-weak-last transport (MDBX_WRITEMAP | MDBX_NOMETASYNC). */
TEST(crash_windows, checkpoint_kill_at_metasync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_NOMETASYNC, false, "meta_sync_flush_err", false);
}

TEST(crash_windows, close_kill_at_metasync) {
  run_checkpoint_crash_window(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_NOMETASYNC, false, "meta_sync_flush_err", true);
}

/* --- the accumulating-mode legs of the commit windows --------------------- */

/* The same commit windows under the accumulating transports: the matrix is
 * per window x durability mode. On the non-WRITEMAP leg the SAFE_NOSYNC
 * commits leave the head weak, and the weak head triggers the weak-to-steady
 * re-sign inside the victim txn's first page allocation - the gc-kick-steady
 * path of src/gc-get.c calling dxb_sync_locked(), whose meta-update step
 * evaluates commit_meta_update_begin unconditionally in its non-WRITEMAP arm
 * (src/dxb.c) - so the first post-reset evaluation of both meta-update sites
 * belongs to that re-sign, not to the victim txn's own meta update. A
 * kill_at=1 rule lands in the re-sign: the head is re-signed steady before
 * any victim page is written, the victim's own meta update never happens,
 * and the durable twin's "meta update completed" presence does not transfer
 * (the merged kill_at=1 form pinned exactly this wrong window: the
 * reviewer's strace and mdbx_chk showed the head reading 6.w, the previous
 * weak state, with the victim data absent). Hence kill_at = 2 for both
 * meta-update windows here: evaluation 1 is the re-sign's, evaluation 2 the
 * victim txn's own meta update - at its begin the txn is absent (the update
 * incomplete), at its done present (the written-but-uncommitted meta update
 * is accepted as weak by the boot-id check). The commit_meta_sync_* sites
 * stay excluded: they evaluate shifted by one commit there (the victim txn
 * carrying them completes fully), for the same reason - and pinning those
 * windows would take kill-rule counting beyond the cloning scope, so the
 * meta-sync step itself stays covered by the WRITEMAP legs below and by the
 * checkpoint/close windows above. */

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
  /* kill_at = 2: evaluation 1 is the weak head's re-sign (see the NOTE
   * above), evaluation 2 the victim txn's own meta update begin. */
  run_crash_window(false, "commit_meta_update_begin", 2, false, true);
}

TEST(crash_windows, safe_nosync_kill_after_meta_update) {
  /* kill_at = 2: the death lands past the victim txn's own meta-update-done,
   * the re-sign's evaluation is skipped - the head is weak at the death and
   * the first victim txn is visible (see the NOTE above). */
  run_crash_window(false, "commit_meta_update_done", 2, true, true);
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

/* NOTE: what the after-meta-sync window pins depends on the build's
 * JOLT/AVOID_MSYNC combination. On the Linux default (MDBX_MMAP_NEEDS_JOLT =
 * 0) the NOMETASYNC meta-sync passes MDBX_SYNC_NONE and osal_msync()
 * early-returns before any probe and any msync syscall
 * (src/osal/posix/osal-mmap.c), so the begin->done span carries no flush:
 * the kill lands right past the (degenerate) meta-sync call - effectively
 * the begin window's moment - and the process-death model, not a real
 * flush, is what keeps the meta page readable there. The sites themselves
 * bracket the meta-sync block of dxb_sync_locked() (src/dxb.c) - the
 * dxb_msync() call on the mapped path, its MDBX_AVOID_MSYNC pwrite twin
 * (with no fsync under MDBX_NOMETASYNC) otherwise - so
 * commit_meta_sync_done collects wherever the block runs; an in-core cwd
 * skips the block whole (the disk-backed-cwd skip above). */
TEST(crash_windows, writemap_nometasync_kill_after_meta_sync) {
  run_crash_window(true, "commit_meta_sync_done", 1, true, true);
}

#else /* !MDBX_PROBES: the kill-rule requires the probe machinery */

TEST(crash_windows, disabled_without_probes) { GTEST_SKIP() << "requires the probe-bus build (MDBX_PROBES)"; }

#endif /* MDBX_PROBES */
