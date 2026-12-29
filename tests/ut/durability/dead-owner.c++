/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other
/// liability, whether in an action of contract, tort or otherwise, arising from, out of or in connection with
/// the software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// The dead-writer recovery matrix of the durability test program
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/564, cluster C): a writer dies while holding the
/// write-transaction lock, and the surviving processes must either recover or - for the modes without dead-owner
/// recovery - strand in the documented way (issue https://github.com/Mithril-mine/libmdbx-devel/issues/565).
///
/// `writers_exclude_each_other_after_writer_death`: the writers queued behind
/// the holder at its death and the ones arriving right after it never share
/// the write transaction, whatever the flavor: they recover one by one or
/// strand all. Red when a second writer gets in beside the first, or when the
/// C-library aborts a queued one
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/562).
///
/// The MDBX_LOCKING_FUTEX flavor builds its robust mutexes itself
/// (src/lck-futex.c): a held lock word is classified at the acquisition by
/// the holder's generation - a thread of this process, a leftover of a dead
/// predecessor, or a foreign process whose liveness is probed; the try-lock
/// never waits behind a live holder; the leftovers of a crash are healed at
/// the open of the process that re-used the dead owner's pid. Darwin has no
/// PTHREAD_MUTEX_ROBUST; the other flavors have no counterpart of these
/// scenarios (the kernel releases the SYSV semaphores and marks the robust
/// POSIX mutexes), and the tests skip there.
///
/// `resurrected_child_holds_the_write_lock`: a child that resurrected the
/// environment after fork() and holds the write lock keeps it while the
/// parent waits - the parent acquires strictly after the child's commit -
/// and every try-lock of the parent during that hold answers MDBX_BUSY
/// promptly. Red when a live foreign holder is stolen from (the parent gets
/// in before the child's commit), or when the try-lock sleeps before
/// answering BUSY.
///
/// `stale_same_pid_word_is_reclaimed`: a leftover naming the current pid - with
/// no waiter's flag on it, and with one - is reclaimed by the first acquisition,
/// the blocking one and the try-lock alike, at once. Red when it is refused
/// with MDBX_BUSY, probed, left in place, or never let go.
///
/// `dead_foreign_word_is_stolen_after_two_probes`: the word of a dead
/// foreign holder is reclaimed, and never faster than the two liveness
/// probes that confirm the death, a base interval apart. Red when one free
/// answer is taken for the confirmation, or when the second probe waits for
/// the schedule's cap instead of following the first one.
///
/// `stale_word_of_reused_pid_is_healed_at_open`: the process that re-used
/// the dead owner's pid heals the leftover - a waiter's flag on it included -
/// at its open, while it keeps the DB opened. Red when the word survives that
/// open.
///
/// `hooks_answer_on_every_flavor`: the testing API's flavor hooks answer
/// MDBX_SUCCESS on the FUTEX flavor and MDBX_ENOSYS on every other one - the
/// flavor files select the definition at compile time, the pin lives
/// here so every POSIX cell proves its own leg; the WIN32FILES leg of the
/// unit is compile-only, its stubs are executed by no cell
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/734).
///
/// `heal_survives_the_waiter_racing_it`: the heal frees the leftover even
/// when the first waiter of another process raises its flag on it between
/// the heal's read of the words and their release - the waiter is played by
/// the testing API at that moment. Red when the heal gives up after its
/// failed release and leaves the leftover in place: that waiter would sleep
/// behind a dead holder for as long as the opener keeps the DB opened.
///
/// `try_is_prompt_behind_a_sibling_thread`: the try-lock behind a write
/// transaction of another thread of the same process answers MDBX_BUSY
/// promptly. Red when it sleeps before answering.
///
/// `forked_child_takes_a_stamp_of_its_own`: a child that resurrected the
/// environment after fork() writes the lock words with a stamp of its own,
/// not the parent's. Red when the stamp is inherited: the leftover of an
/// ancestor that died holding the word would then pass for the child's own
/// generation once a descendant is given the ancestor's pid.
///
/// `wake_reaches_an_unrelated_process`: the waiter of another process is woken
/// by the release, not by the expiry of its own wait. The holder of the write
/// lock is a second copy of this executable started by exec(), an address
/// space of its own unlike a forked child. Red when the hand-off costs the
/// waiter its 640 ms wait, or when the waiter takes the lock from the live
/// holder.
///
/// `blocking_waits_for_the_sibling_thread`: two blocking acquisitions wait for
/// the word a thread of this process holds, take it only after the release,
/// and are woken by it - the second waiter waits on the word with the flag of
/// the first on it. Red when the own generation is taken over: a second writer
/// gets in; when a waiter is answered MDBX_BUSY; or when the release leaves a
/// waiter to sleep out a second wait of its own.
///
/// `readers_continue_after_writer_death`: a writer dies holding the write
/// lock, and the readers continue wait-free - a read transaction never touches
/// the write lock (mvcc_bind_slot() takes the reader-table lock alone): the
/// pre-death snapshot of the deathbed reader stays alive across the death and
/// its new ones begin at once, a fresh reader opener attaches and reads behind
/// the dead writer's lock, and on the flavors with the dead-owner recovery the
/// recovering writer's commit is seen by the new snapshots while the
/// recovery-spanning one stays fixed. The flavors whose writers strand
/// (POSIX-1988, the documented
/// https://github.com/Mithril-mine/libmdbx-devel/issues/565 limitation) strand
/// the writers only, the recovery row there is the existing writers matrix's:
/// the readers continue all the same. POSIX-2001 is skipped while its
/// dead-owner recovery rework is in flight
/// (https://github.com/Mithril-mine/libmdbx-devel/pull/1314, the continuation
/// of the 2001 rework expected as PR 1394): remove the skip and cover the
/// flavor when the rework lands. Red
/// when a read transaction waits for the dead writer's lock, when a fresh
/// opener wedges, or when a live snapshot leaks another transaction's commit.
///
/// `forked_child_aborts_inherited_write_txn`: a child forking an environment
/// with an active write transaction resurrects it - the inheritance is aborted
/// by mdbx_env_resurrect_after_fork(), whose unlock of the lock it does not
/// own is swallowed (the forked child's unlock: the lock belongs to the
/// parent, the `ipclock_unlock_forkswallow` probe site) - and takes the write
/// lock only after the parent's own abort releases it. Red when the resurrect
/// wedges or answers an error, when the child takes the lock beside the
/// parent's live hold, or when the parent's abort or the data state betray a
/// disturbed inheritance. POSIX-2001 is skipped for the same rework-in-flight
/// reason as above.
///
/// `resurrect_leaves_the_live_write_hold`: the resurrect alone, with the child
/// taking no lock of its own, leaves the parent's held write transaction
/// untouched - the parent commits normally after the child's exit, and the
/// next acquisition is healthy. Red when the resurrect releases or steals the
/// live hold (the parent's commit then dies on the double release), or wedges
/// the next acquisition. POSIX-2001 is skipped for the same rework-in-flight
/// reason as above.

/// POSIX-only at the fork level, like the crash-windows corpus.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/reaped-pid.h++"
#include "../../support/sigpipe-guard.h++"
#include "../../support/thread-guard.h++"
#include "../issues/tool_runner.h++"
#include "../test-env.h++"

#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kAttemptWatchdogSeconds = 15;
const char *const kDb = "dead-owner.mdbx";

/* The wall-clock watchdogs scale through the shared mdbx_tst_scaled_wait_seconds()
 * (tests/ut/test-env.h++), whose Valgrind detection is a runtime function -
 * accurate whether or not the build carries ENABLE_MEMCHECK. */

enum attempt_outcome {
  attempt_succeeded = 0, /* the write txn began (dead-owner recovery or free lock) */
  attempt_stranded,      /* the attempt was still waiting when the watchdog fired */
  attempt_aborted,       /* the attempt died by its own abort (glibc assert on a dead owner) */
  attempt_failed         /* the attempt returned an error */
};

/* The flavors without the dead-owner recovery: the lock of a dead holder
 * stays held, and the waits for it never end. */
bool flavor_strands() {
  const int locking = mdbx_tst_config_locking_scheme();
  return locking == MDBX_TST_LOCKING_POSIX2001 || locking == MDBX_TST_LOCKING_POSIX1988;
}

/* The page the forked participants of the exclusion test share. */
struct exclusion_page {
  std::atomic<int> ready{0};      /* the holder inside its transaction, the writers with the environment open */
  std::atomic<int> arrive{0};     /* the holder is killed: the arriving writers start */
  std::atomic<int> inside{0};     /* the writers inside a write transaction right now */
  std::atomic<int> max_inside{0}; /* the most of them at once */
};
static_assert(ATOMIC_INT_LOCK_FREE == 2, "the page is shared by processes, so its atomics must be lock-free");

/* The forked writer: begins a write transaction (thus holds the write lock)
 * and kills itself - the lock is left owned by a dead process. With a page it
 * reports there and waits to be killed by the parent instead. */
void run_victim_writer(exclusion_page *page = nullptr) {
  /* a forked child before _exit(): the C calls stay raw, an exception here
   * would not exit with the code but terminate the child */
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(101);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS)
    _exit(102);
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    _exit(103);
  fprintf(stderr, "dead-owner: the victim holds the write lock, dying\n");
  fflush(stderr);
  if (page) {
    alarm(mdbx_tst_scaled_wait_seconds(kAttemptWatchdogSeconds)); /* not to outlive a killed parent */
    page->ready.fetch_add(1);
    for (;;)
      pause();
  }
  raise(SIGKILL);
  _exit(104); /* unreachable */
}

/* The forked attempter: joins the environment and tries to begin a write
 * transaction, with a watchdog so a stranded lock cannot hang the test. */
void run_lock_attempt() {
  /* a forked child before _exit(): the C calls stay raw, an exception here
   * would not exit with the code but terminate the child */
  alarm(mdbx_tst_scaled_wait_seconds(kAttemptWatchdogSeconds));
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(111);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(112);
  }
  MDBX_txn *txn = nullptr;
  const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
  fprintf(stderr, "dead-owner: the lock attempt returned %d\n", rc);
  fflush(stderr);
  if (rc != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(113); /* attempt_failed, the code is not transported */
  }
  mdbx_txn_abort(txn);
  /* Close the environment before _exit: the attempter exits by design, and
   * Valgrind's leak-check would otherwise drown the still-open env's pools
   * into possibly-lost reports (the tests/AGENTS.md hygiene rule). */
  mdbx_env_close(env);
  _exit(0); /* attempt_succeeded */
}

/* How the forked attempter or writer has ended. */
attempt_outcome outcome_of(const pid_t pid) {
  int status = 0;
  if (!mdbx_tst::waited_status(pid, &status))
    return attempt_failed;
  if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
    return attempt_succeeded;
  if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM)
    return attempt_stranded;
  if (WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT)
    return attempt_aborted;
  fprintf(stderr, "dead-owner: a child has failed with the wait status 0x%x\n", (unsigned)status);
  return attempt_failed;
}

attempt_outcome run_attempt() {
  const pid_t pid = fork();
  if (pid < 0)
    return attempt_failed;
  if (pid == 0)
    run_lock_attempt(); /* never returns */
  return outcome_of(pid);
}

constexpr int kQueuedWriters = 3;   /* wait for the lock while its holder dies */
constexpr int kArrivingWriters = 5; /* come for it right after the death */
constexpr int kExclusionWatchdogSeconds = 5;

/* The forked writer of the exclusion test: one write transaction, begun at
 * once when the writer queues behind the holder, or after the holder's death. */
void run_exclusion_writer(exclusion_page *page, const bool queued) {
  /* a forked child before _exit(): the C calls stay raw, an exception here
   * would not exit with the code but terminate the child */
  alarm(mdbx_tst_scaled_wait_seconds(kExclusionWatchdogSeconds));
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(111);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(112);
  }
  page->ready.fetch_add(1);
  while (!queued && !page->arrive.load())
    /* a busy wait: the arrival has to fall into the short time after the death */;
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    _exit(113);
  const int inside = page->inside.fetch_add(1) + 1;
  int most = page->max_inside.load();
  while (most < inside && !page->max_inside.compare_exchange_weak(most, inside))
    /* `most` is re-read by the failed exchange */;
  usleep(2000); /* long enough for a second writer to be seen beside this one */
  page->inside.fetch_sub(1);
  if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
    _exit(114);
  mdbx_env_close(env);
  _exit(0);
}

/*----------------------------------------------------------------------------*/
/* The MDBX_LOCKING_FUTEX flavor (src/lck-futex.c): the classification of a
 * held word, the prompt try-lock and the heal at the open. */

/* The samples of a latency measurement: their count gives the median its
 * robustness, the gap keeps the samples apart. */
constexpr unsigned kLatencySamples = 50;
constexpr auto kLatencyGap = std::chrono::milliseconds(1);

/* How long the resurrected child keeps the write lock after the parent's
 * release command: the parent's blocking transaction is for sure waiting
 * while the child still holds. */
constexpr int kTailHoldMillis = 50;

/* Named so as not to collide with the C clock() of <time.h>. */
using monotonic_clock = std::chrono::steady_clock;

int64_t now_micros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(monotonic_clock::now().time_since_epoch()).count();
}

/* The upper bound of a single try-lock's latency, in microseconds: scales
 * with the suite's wall-clock scale (tests/AGENTS.md, "Test timeouts"), but
 * stays below half of the 10 ms base interval that a sleeping try-lock adds
 * to every attempt - the assertion must keep telling the defect from a slow
 * host. */
int64_t try_latency_limit_micros() {
  const long scaled = 3L * static_cast<long>(mdbx_tst_timeout_scale()) * (mdbx_tst_running_on_valgrind() ? 42L : 1L);
  return std::min(scaled, 5L) * 1000;
}

/* The lower bound of the reclaim of a dead foreign holder, in microseconds:
 * the two liveness probes that confirm the death are a base interval
 * (10 ms) apart at least, so a reclaim that takes less than half of the
 * interval has skipped the confirmation. */
constexpr int64_t reclaim_min_micros() { return INT64_C(5000); }

/* The EINTR-restarting pipe I/O of the choreographies is the support's
 * (tests/support/fd-guard.h++, tests/AGENTS.md,
 * `@anchor:tests-agents-md-determinism`): a signal-interrupted call must not
 * surface as a false test failure. */
using mdbx_tst::xread;
using mdbx_tst::xwrite;

/* The watchdog of a forked child: a child that hangs in the choreography
 * dies by its own alarm instead of running the test into its CTest timeout. */
void arm_child_watchdog() { alarm(mdbx_tst_scaled_wait_seconds(30)); }

/* The median of the latency samples, in microseconds. */
int64_t median_micros(std::vector<int64_t> samples) {
  const auto mid = samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2);
  std::nth_element(samples.begin(), mid, samples.end());
  return *mid;
}

/* The stamp half of a lock word, the waiter's flag masked out. */
constexpr uint64_t stamp_of(const uint64_t word) { return (word & ~MDBX_TST_LCK_WAITERS_FLAG) >> 32; }

/* The latencies, in microseconds, of kLatencySamples write acquisitions.
 * Before each attempt a leftover word is planted when `planted_pid` is the
 * caller's own pid, and the word of a dead foreign holder when it is another
 * pid (0: nothing is planted, the lock is held by a live holder); with
 * `planted_waiters` the planted word carries the waiter's flag. Every
 * attempt must answer `expected`: MDBX_BUSY behind a live holder - a try-lock
 * that takes it is the two-writers defect - and MDBX_SUCCESS otherwise.
 * `flags` is one of the two begins the callers use, MDBX_TXN_TRY or
 * MDBX_TXN_READWRITE; any other flag has no counterpart here. */
std::vector<int64_t> acquisition_latencies_micros(mdbx::env_managed &env, const MDBX_txn_flags_t flags,
                                                  const int expected, const uint32_t planted_pid,
                                                  const bool planted_waiters = false) {
  std::vector<int64_t> samples;
  samples.reserve(kLatencySamples);
  for (unsigned i = 0; i < kLatencySamples; ++i) {
    if (planted_pid) {
      EXPECT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), planted_pid, planted_waiters), MDBX_SUCCESS);
    }
    mdbx::txn_managed txn;
    const int64_t begun = now_micros();
    const int rc = mdbx_tst_rc_of([&] { txn = (flags & MDBX_TXN_TRY) ? env.start_write(true) : env.start_write(); });
    samples.push_back(now_micros() - begun);
    EXPECT_EQ(rc, expected) << "attempt " << i << " answered " << mdbx_strerror(rc);
    if (txn) {
      /* What has been acquired is released at once: a reclaimed word by the
       * commit, a lock wrongly taken from a live holder just the same (the
       * failure is recorded above). */
      EXPECT_NO_THROW(txn.commit());
    }
    std::this_thread::sleep_for(kLatencyGap);
  }
  return samples;
}

/*----------------------------------------------------------------------------*/
/* The data probes of the readers-continue and the fork-inheritance scenarios:
 * the keys are put and read back through the raw C calls, in the children
 * included - a forked child before _exit() must not throw, so nothing below
 * leaves the C error funnel. */

constexpr char kBaselineKey[] = "baseline";
constexpr char kUncommittedKey[] = "uncommitted";
constexpr char kChildKey[] = "child";
constexpr char kAfterDeathKey[] = "after-death";
constexpr char kHeldKey[] = "held";
constexpr char kBaselineValue[] = "the baseline of the scenario";
constexpr char kAfterDeathValue[] = "the recovering writer's commit";

/* The verdict of a data probe. */
enum probe_verdict { probe_ok = 0, probe_missing, probe_mismatch, probe_error };

/* Whether the key holds exactly the expected value, within the given
 * transaction (`expected` nullptr: the key must be absent). */
probe_verdict probe_in_txn(MDBX_txn *txn, const MDBX_dbi dbi, const char *const key, const char *const expected) {
  const MDBX_val k = {const_cast<char *>(key), strlen(key)};
  MDBX_val v = {};
  const int rc = mdbx_get(txn, dbi, &k, &v);
  if (rc == MDBX_NOTFOUND)
    return expected ? probe_missing : probe_ok;
  if (rc != MDBX_SUCCESS)
    return probe_error;
  if (!expected)
    return probe_mismatch;
  return (v.iov_len == strlen(expected) && memcmp(v.iov_base, expected, v.iov_len) == 0) ? probe_ok : probe_mismatch;
}

/* The same, in the probe's own read transaction of the main table. */
probe_verdict probe_key(MDBX_env *env, const char *const key, const char *const expected) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS)
    return probe_error;
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS) {
    mdbx_txn_abort(txn);
    return probe_error;
  }
  const probe_verdict verdict = probe_in_txn(txn, dbi, key, expected);
  mdbx_txn_abort(txn);
  return verdict;
}

/* The put of a key with its value, into the given write transaction. */
bool put_in_txn(MDBX_txn *txn, const char *const key, const char *const value) {
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
    return false;
  const MDBX_val k = {const_cast<char *>(key), strlen(key)};
  MDBX_val v = {const_cast<char *>(value), strlen(value)};
  return mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) == MDBX_SUCCESS;
}

/* The put of a key with its value, in the put's own write transaction. */
bool put_key(MDBX_env *env, const char *const key, const char *const value) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    return false;
  if (!put_in_txn(txn, key, value) || mdbx_txn_commit(txn) != MDBX_SUCCESS)
    return false;
  return true;
}

/*----------------------------------------------------------------------------*/
/* The readers-continue scenario (the reader side of the dead-writer matrix):
 * the forked participants and the legs they run on the parent's commands. */

/* How long a reader's acquisition may take to count as wait-free: a read
 * transaction takes the reader-table lock alone, so a healthy begin costs the
 * mutex round-trips; a begin that waits for the dead writer's lock runs into
 * the child's watchdog instead. The bound scales as every wall-clock bound of
 * the suite. */
int64_t reader_begin_limit_micros() { return int64_t{mdbx_tst_scaled_wait_seconds(2)} * 1000000; }

/* The forked reader of the death: its legs run on the parent's commands, one
 * read transaction at a time (the reader slot is the thread's own - a second
 * concurrent one answers MDBX_BAD_RSLOT). First the pre-death snapshot: taken
 * while the victim holds the write lock, alive across the death. Then the
 * wait-free leg ('d', the death done): the held one is released, a new read
 * transaction begins while the dead writer's lock is unrecovered, and a third
 * one is taken to span the recovery. On 'r' (the recovery done) the new
 * snapshots see the recovering commit while the recovery-spanning one stays
 * fixed; on 'x' (the writers strand here) it proves the recovery-spanning
 * snapshot alive and leaves. */
void run_deathbed_reader(exclusion_page *page, const int to_parent, const int from_parent) {
  arm_child_watchdog();
  MDBX_env *env = nullptr;
  /* the exit funnel: the held transactions are aborted and the environment
   * closed on every failure leg, as tests/AGENTS.md's fork hygiene requires -
   * the nulling keeps a double abort out of the funnel */
  MDBX_txn *held = nullptr, *txn = nullptr, *spanning = nullptr;
  const auto bail = [env, &held, &spanning](const int code) {
    if (held)
      mdbx_txn_abort(held);
    if (spanning)
      mdbx_txn_abort(spanning);
    mdbx_env_close(env);
    _exit(code);
  };
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    bail(2);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS)
    bail(3);
  /* the pre-death snapshot: taken while the victim still holds the write
   * lock; the main table's handle rides in it */
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &held) != MDBX_SUCCESS)
    bail(4);
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(held, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
    bail(5);
  if (probe_in_txn(held, dbi, kBaselineKey, kBaselineValue) != probe_ok)
    bail(6);
  page->ready.fetch_add(1);

  char command = 0;
  if (xread(from_parent, &command, 1) != 1 || command != 'd')
    bail(7);
  /* the pre-death snapshot is alive across the death */
  if (probe_in_txn(held, dbi, kBaselineKey, kBaselineValue) != probe_ok)
    bail(8);
  mdbx_txn_abort(held);
  held = nullptr;

  /* the wait-free leg: a new read transaction while the dead writer's lock is
   * still unrecovered (or stranded) */
  const int64_t begun = now_micros();
  const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc != MDBX_SUCCESS) {
    fprintf(stderr, "dead-owner: the deathbed reader's begin returned %d\n", rc);
    bail(9);
  }
  const int64_t acquired = now_micros() - begun;
  const probe_verdict probe = probe_in_txn(txn, dbi, kBaselineKey, kBaselineValue);
  if (probe != probe_ok) {
    fprintf(stderr, "dead-owner: the deathbed reader's probe verdict %d\n", probe);
    bail(10);
  }
  mdbx_txn_abort(txn);
  /* the recovery-spanning snapshot: taken after the death, before the
   * recovery, kept across the recovering commit */
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &spanning) != MDBX_SUCCESS)
    bail(11);
  char status = 'a';
  if (xwrite(to_parent, &status, 1) != 1 || xwrite(to_parent, &acquired, sizeof(acquired)) != (ssize_t)sizeof(acquired))
    bail(12);

  if (xread(from_parent, &command, 1) != 1)
    bail(13);
  if (command == 'x') {
    /* the writers strand on this flavor: the recovery row is the existing
     * writers matrix's, this reader proves its spanning snapshot is alive */
    const probe_verdict alive = probe_in_txn(spanning, dbi, kBaselineKey, kBaselineValue);
    mdbx_txn_abort(spanning);
    spanning = nullptr;
    if (alive != probe_ok)
      bail(14);
    mdbx_env_close(env);
    _exit(0);
  }
  if (command != 'r')
    bail(15);
  /* the recovery leg: the spanning snapshot - held across the recovering
   * commit - stays fixed, and the next one sees the recovering commit */
  if (probe_in_txn(spanning, dbi, kAfterDeathKey, nullptr) != probe_ok) {
    /* the spanning snapshot saw another transaction's commit: the reader
     * table or the oldest computation was disturbed by the death/recovery */
    bail(16);
  }
  mdbx_txn_abort(spanning);
  spanning = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS)
    bail(17);
  const probe_verdict fresh = probe_in_txn(txn, dbi, kAfterDeathKey, kAfterDeathValue);
  mdbx_txn_abort(txn);
  if (fresh != probe_ok)
    bail(18);
  mdbx_env_close(env);
  _exit(0);
}

/* The forked fresh reader: opens the environment behind the dead writer's
 * unrecovered lock - the attach must not wedge - and re-checks the baseline. */
void run_fresh_reader() {
  arm_child_watchdog();
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(21);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(22);
  }
  const probe_verdict verdict = probe_key(env, kBaselineKey, kBaselineValue);
  mdbx_env_close(env);
  _exit(verdict == probe_ok ? 0 : 23);
}

/* The forked writer of the recovery leg: begins a write transaction - the
 * dead-owner recovery, or the strand of the flavors without it - and on
 * success commits the after-death key. A strand dies by its own watchdog
 * (attempt_stranded, the outcome_of() mapping). */
void run_recovering_writer() {
  alarm(mdbx_tst_scaled_wait_seconds(kAttemptWatchdogSeconds));
  MDBX_env *env = nullptr;
  if (mdbx_env_create(&env) != MDBX_SUCCESS)
    _exit(111);
  if (mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(112);
  }
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS) {
    mdbx_env_close(env);
    _exit(113); /* attempt_failed, the code is not transported */
  }
  if (!put_in_txn(txn, kAfterDeathKey, kAfterDeathValue) || mdbx_txn_commit(txn) != MDBX_SUCCESS) {
    mdbx_txn_abort(txn);
    mdbx_env_close(env);
    _exit(114);
  }
  mdbx_env_close(env);
  _exit(0); /* attempt_succeeded */
}

} // namespace

TEST(dead_owner, fresh_opener_recovers_after_writer_death) {
  const env_files_guard files({kDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  /* A fresh opener always recovers: the exclusive re-seize resets the lck
   * region once no other process holds it (the coarse repair path). */
  const pid_t victim = fork();
  ASSERT_GE(victim, 0);
  if (victim == 0)
    run_victim_writer(); /* never returns */
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(victim, &status))
      << "the victim " << victim << " could not be waited for, errno " << errno;
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << "the victim must die by SIGKILL";

  /* this open stays on the raw C calls: the database was created by the
   * victim's geometry-less open, and the C++ constructor would preconfigure
   * a geometry that this re-open applies while it alone holds the lock,
   * resizing the file */
  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644)) /* the fresh opener must recover */;
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS)
      << "the fresh opener must acquire the write lock";
  ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}

TEST(dead_owner, surviving_opener_after_writer_death) {
  const env_files_guard files({kDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  /* The sibling's environment is open BEFORE the death, so the sibling hits
   * the dead-owned lock directly (no re-seize). */
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  const pid_t victim = fork();
  ASSERT_GE(victim, 0);
  if (victim == 0)
    run_victim_writer(); /* never returns; opens its own env on the same db */
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(victim, &status))
      << "the victim " << victim << " could not be waited for, errno " << errno;
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << "the victim must die by SIGKILL";

  const attempt_outcome outcome = run_attempt();
  /* The outcome is selected by the locking flavor the build resolved (the
   * runtime accessor, no config includes): the plain POSIX-2001 mutexes and
   * the POSIX-1988 named semaphores cannot detect a dead owner (the
   * documented https://github.com/Mithril-mine/libmdbx-devel/issues/565 limitation - the survivors strand inside the
   * C-library until the watchdog; the CHARACTERIZATION ROW flips to attempt_succeeded when the dead-owner repair
   * protocol lands), while the robust POSIX-2008 mutexes and the System V semaphores (SEM_UNDO) recover: the survivor
   * acquires the lock. */
  EXPECT_EQ(outcome, flavor_strands() ? attempt_stranded : attempt_succeeded)
      << "the surviving opener must recover from a dead writer, or strand where the flavor has no recovery";
}

TEST(dead_owner, writers_exclude_each_other_after_writer_death) {
  const env_files_guard files({kDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }
  void *const shared = mmap(nullptr, sizeof(exclusion_page), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  ASSERT_NE(shared, MAP_FAILED) << "mmap() failed, errno " << errno;
  exclusion_page *const page = new (shared) exclusion_page; /* unmapped by the exit of the process */

  const auto everyone_ready = [page](const int count) {
    const auto deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(3));
    while (page->ready.load() < count && monotonic_clock::now() < deadline)
      usleep(1000);
    return page->ready.load() == count;
  };

  const pid_t victim = fork();
  ASSERT_GE(victim, 0);
  if (victim == 0)
    run_victim_writer(page); /* never returns */
  mdbx_tst::child_guard victim_reaper(victim);
  ASSERT_TRUE(everyone_ready(1)) << "the victim has not taken the write lock";

  pid_t writers[kQueuedWriters + kArrivingWriters];
  std::vector<std::unique_ptr<mdbx_tst::child_guard>> reapers;
  for (int i = 0; i < kQueuedWriters + kArrivingWriters; ++i) {
    writers[i] = fork();
    ASSERT_GE(writers[i], 0);
    if (writers[i] == 0)
      run_exclusion_writer(page, i < kQueuedWriters); /* never returns */
    reapers.emplace_back(new mdbx_tst::child_guard(writers[i]));
  }
  ASSERT_TRUE(everyone_ready(1 + kQueuedWriters + kArrivingWriters)) << "the writers have not opened the environment";
  usleep(100 * 1000); /* the queued ones get to the wait for the lock; a late one is just one more arriving */

  ASSERT_EQ(kill(victim, SIGKILL), 0);
  page->arrive.store(1);
  for (int i = 0; i < kQueuedWriters + kArrivingWriters; ++i) {
    const attempt_outcome outcome = outcome_of(writers[i]);
    reapers[i]->release();
    EXPECT_EQ(outcome, flavor_strands() ? attempt_stranded : attempt_succeeded)
        << (i < kQueuedWriters ? "queued" : "arriving") << " writer #" << i;
  }
  EXPECT_LE(page->max_inside.load(), 1) << "several writers were inside a write transaction at once";
}

TEST(dead_owner, readers_continue_after_writer_death) {
  const env_files_guard files({kDb});
  if (mdbx_tst_config_locking_scheme() == MDBX_TST_LOCKING_POSIX2001)
    GTEST_SKIP() << "SKIPPED: the 2001 dead-owner recovery is being reworked"
                 << " (https://github.com/Mithril-mine/libmdbx-devel/pull/1314, the continuation of the 2001"
                 << " rework expected as PR 1394): remove this skip and cover the flavor when the rework lands";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* SIGPIPE ignored: a reader gone before its report fails the read below, not this binary. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  void *const shared = mmap(nullptr, sizeof(exclusion_page), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  ASSERT_NE(shared, MAP_FAILED) << "mmap() failed, errno " << errno;
  exclusion_page *const page = new (shared) exclusion_page; /* unmapped by the exit of the process */

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  ASSERT_TRUE(put_key(env.handle(), kBaselineKey, kBaselineValue)) << "the baseline put failed";

  const auto everyone_ready = [page](const int count) {
    const auto deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(3));
    while (page->ready.load() < count && monotonic_clock::now() < deadline)
      usleep(1000);
    return page->ready.load() == count;
  };

  /* The victim: holds the write transaction when it dies. */
  const pid_t victim = fork();
  ASSERT_GE(victim, 0);
  if (victim == 0)
    run_victim_writer(page); /* never returns */
  mdbx_tst::child_guard victim_reaper(victim);
  ASSERT_TRUE(everyone_ready(1)) << "the victim has not taken the write lock";

  /* The deathbed reader: its long-lived snapshot is taken while the victim
   * still holds the lock - a read transaction must not wait for a writer
   * either - and stays held across the death. */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0], (&to_reader)[2] = pipes.ends[1];
  const pid_t reader = fork();
  ASSERT_GE(reader, 0);
  if (reader == 0) {
    close(to_parent[0]);
    close(to_reader[1]);
    run_deathbed_reader(page, to_parent[1], to_reader[0]); /* never returns */
  }
  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::drop_fd(to_reader[0]);
  mdbx_tst::child_guard reader_reaper(reader);
  ASSERT_TRUE(everyone_ready(2)) << "the deathbed reader has not taken its snapshot";

  /* The death: the reader's snapshot and the readers below must not notice it
   * beyond the recovery's own duties. */
  ASSERT_EQ(kill(victim, SIGKILL), 0);
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(victim, &status))
      << "the victim " << victim << " could not be waited for, errno " << errno;
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << "the victim must die by SIGKILL";
  victim_reaper.release();

  /* The wait-free leg: a new read transaction of the deathbed reader, begun
   * while the dead writer's lock is still unrecovered. */
  const char death_done = 'd';
  ASSERT_EQ(xwrite(to_reader[1], &death_done, 1), 1) << "the deathbed reader is gone before the death command";
  char status_byte = 0;
  ASSERT_EQ(xread(to_parent[0], &status_byte, 1), 1) << "the deathbed reader died in the wait-free leg";
  int64_t acquired = 0;
  ASSERT_EQ(xread(to_parent[0], &acquired, sizeof(acquired)), (ssize_t)sizeof(acquired))
      << "the deathbed reader did not report its begin latency";
  ASSERT_EQ(status_byte, 'a') << "the deathbed reader reported an unexpected status";
  EXPECT_LT(acquired, reader_begin_limit_micros())
      << "the read transaction waited for the dead writer's lock instead of beginning wait-free";

  /* The fresh opener: attaches and reads behind the dead writer's lock. */
  const pid_t fresh = fork();
  ASSERT_GE(fresh, 0);
  if (fresh == 0)
    run_fresh_reader(); /* never returns */
  EXPECT_EQ(waited_exit_code(fresh), 0) << "the fresh reader opener wedged behind the dead writer's lock";

  if (flavor_strands()) {
    /* The writers strand here (the documented issue 565 limitation): the
     * recovery row is the existing writers matrix's. This reader proves its
     * snapshot is still alive, and the readers-continue contract holds without
     * the recovery all the same. */
    const char leave = 'x';
    ASSERT_EQ(xwrite(to_reader[1], &leave, 1), 1) << "the deathbed reader is gone before the leave command";
    reader_reaper.release();
    EXPECT_EQ(waited_exit_code(reader), 0) << "the deathbed reader failed in its leave leg";
    return;
  }

  /* The recovery: a fresh writer takes the dead writer's lock and commits. */
  const pid_t writer = fork();
  ASSERT_GE(writer, 0);
  if (writer == 0)
    run_recovering_writer(); /* never returns */
  EXPECT_EQ(outcome_of(writer), attempt_succeeded) << "the recovering writer did not take the dead writer's lock";
  /* The parent process is a reader too: its own new snapshot sees the commit. */
  EXPECT_EQ(probe_key(env.handle(), kAfterDeathKey, kAfterDeathValue), probe_ok)
      << "the parent's reader does not see the recovering commit";

  /* The snapshot leg: the new snapshots see the recovering commit, the
   * long-lived one stays fixed. */
  const char recovery_done = 'r';
  ASSERT_EQ(xwrite(to_reader[1], &recovery_done, 1), 1) << "the deathbed reader is gone before the recovery command";
  reader_reaper.release();
  EXPECT_EQ(waited_exit_code(reader), 0) << "the deathbed reader failed in its recovery leg";
}

TEST(dead_owner, forked_child_aborts_inherited_write_txn) {
  const env_files_guard files({kDb});
  if (mdbx_tst_config_locking_scheme() == MDBX_TST_LOCKING_POSIX2001)
    GTEST_SKIP() << "SKIPPED: the 2001 dead-owner recovery is being reworked"
                 << " (https://github.com/Mithril-mine/libmdbx-devel/pull/1314, the continuation of the 2001"
                 << " rework expected as PR 1394): remove this skip and cover the flavor when the rework lands";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* SIGPIPE ignored: a child gone before its report fails the read below, not this binary. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  ASSERT_TRUE(put_key(env.handle(), kBaselineKey, kBaselineValue)) << "the baseline put failed";

  /* The parent's write transaction: held across the fork, aborted after the
   * child's resurrect - the child's inheritance is aborted inside the child,
   * whose unlock of the lock it does not own is swallowed (the lock belongs to
   * the parent). The swallow itself is not observable on POSIX-2008: there the
   * child's lck is the zeroed stub left by rthc_afterfork(), whose unlock
   * succeeds silently - the swallow carries the System V, FUTEX and 2001
   * legs, where the stub's unlock answers EPERM. */
  MDBX_txn *held = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &held), MDBX_SUCCESS);
  ASSERT_TRUE(put_in_txn(held, kUncommittedKey, "never committed")) << "the held transaction's put failed";

  mdbx_tst::pipes_guard<1> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0];

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    arm_child_watchdog();
    close(to_parent[0]);
    /* a forked child before _exit(): the resurrect and its transactions stay
     * raw over the inherited handle, an exception would not exit with the code */
    int exit_code = 2;
    MDBX_txn *txn = nullptr;
    if (mdbx_env_resurrect_after_fork(env.handle()) == MDBX_SUCCESS) {
      exit_code = 3;
      const char resurrected = 1;
      if (xwrite(to_parent[1], &resurrected, 1) == 1) {
        /* the write lock belongs to the parent until its abort: this begin
         * waits for it, and must never answer MDBX_BUSY or take the live hold */
        if (mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) == MDBX_SUCCESS) {
          exit_code = 4;
          const int64_t acquired_at = now_micros();
          if (put_in_txn(txn, kChildKey, "the child's own commit")) {
            exit_code = 5;
            if (mdbx_txn_commit(txn) == MDBX_SUCCESS) {
              txn = nullptr;
              exit_code = 6;
              if (probe_key(env.handle(), kBaselineKey, kBaselineValue) == probe_ok &&
                  probe_key(env.handle(), kUncommittedKey, nullptr) == probe_ok &&
                  probe_key(env.handle(), kChildKey, "the child's own commit") == probe_ok &&
                  xwrite(to_parent[1], &acquired_at, sizeof(acquired_at)) == (ssize_t)sizeof(acquired_at))
                exit_code = 0;
            }
          }
        }
      }
    }
    if (txn)
      mdbx_txn_abort(txn);
    mdbx_tst_rc_of([&] { env.close(); });
    close(to_parent[1]);
    _exit(exit_code);
  }
  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::child_guard child_lifetime(child);

  char resurrected = 0;
  ASSERT_EQ(xread(to_parent[0], &resurrected, 1), 1) << "the child died before its resurrect";

  /* The parent's abort: healthy across the child's resurrect, and the release
   * the child's begin waits for. */
  const int64_t released_at = now_micros();
  ASSERT_EQ(mdbx_txn_abort(held), MDBX_SUCCESS) << "the parent's abort died across the child's resurrect";

  int64_t acquired_at = 0;
  ASSERT_EQ(xread(to_parent[0], &acquired_at, sizeof(acquired_at)), (ssize_t)sizeof(acquired_at))
      << "the child died in its own write transaction";
  child_lifetime.release();
  EXPECT_EQ(waited_exit_code(child), 0) << "the child must complete its resurrect-begin-commit-verify flow";
  /* The strict ordering: a steal from the parent's live hold lets the child in
   * before the parent's abort. */
  EXPECT_GE(acquired_at, released_at) << "the child took the write lock beside the parent's live hold";

  /* The data: the parent's aborted put is absent, the child's commit is
   * present, the baseline is intact. */
  EXPECT_EQ(probe_key(env.handle(), kBaselineKey, kBaselineValue), probe_ok) << "the baseline was disturbed";
  EXPECT_EQ(probe_key(env.handle(), kUncommittedKey, nullptr), probe_ok)
      << "the aborted parent's put leaked into the database";
  EXPECT_EQ(probe_key(env.handle(), kChildKey, "the child's own commit"), probe_ok) << "the child's commit is absent";

  /* The sibling-thread variant: the inherited transaction belongs to another
   * thread of the parent, not to the forking one. The fork hands it to the
   * child's own thread (the atfork owner handoff of rthc_afterfork), the
   * resurrect aborts it there, and the holder's abort on the parent side stays
   * healthy. Red when the handoff misses the foreign thread's ownership: the
   * resurrect then aborts the inheritance under the holder's thread identity. */
  {
    std::atomic<bool> held_flag{false}, release_flag{false};
    std::atomic<int> begin_rc{INT32_MAX}, abort_rc{INT32_MAX};
    std::thread holder([&] {
      /* a thread function must not throw: the transaction stays raw over the
       * owner's handle, its codes go to the atomics */
      MDBX_txn *sibling = nullptr;
      begin_rc.store(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &sibling), std::memory_order_release);
      if (!sibling)
        return;
      if (!put_in_txn(sibling, kHeldKey, "the sibling's hold")) {
        mdbx_txn_abort(sibling);
        return;
      }
      held_flag.store(true, std::memory_order_release);
      const auto deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
      while (!release_flag.load(std::memory_order_acquire) && monotonic_clock::now() < deadline)
        std::this_thread::sleep_for(kLatencyGap);
      abort_rc.store(mdbx_txn_abort(sibling), std::memory_order_release);
    });
    mdbx_tst::thread_releaser holder_releaser(holder, release_flag);

    const auto held_deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
    while (!held_flag.load(std::memory_order_acquire) && begin_rc.load(std::memory_order_acquire) == INT32_MAX &&
           monotonic_clock::now() < held_deadline)
      std::this_thread::sleep_for(kLatencyGap);
    ASSERT_TRUE(held_flag.load(std::memory_order_acquire))
        << "the sibling thread did not take the write lock, rc " << begin_rc.load(std::memory_order_acquire);

    const pid_t child2 = fork();
    ASSERT_GE(child2, 0) << "fork() failed";
    if (child2 == 0) {
      arm_child_watchdog();
      const int resurrect_rc = mdbx_env_resurrect_after_fork(env.handle());
      mdbx_tst_rc_of([&] { env.close(); });
      _exit(resurrect_rc == MDBX_SUCCESS ? 0 : 3);
    }
    EXPECT_EQ(waited_exit_code(child2), 0) << "the child's resurrect failed to abort the sibling thread's inheritance";

    holder_releaser.release_and_join();
    EXPECT_EQ(abort_rc.load(std::memory_order_acquire), MDBX_SUCCESS) << "the sibling thread's abort failed";

    /* The write lock is free after the sibling's abort, and nothing leaked. */
    MDBX_txn *next = nullptr;
    ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &next), MDBX_SUCCESS)
        << "the write lock wedged after the sibling-thread inheritance";
    ASSERT_EQ(mdbx_txn_abort(next), MDBX_SUCCESS);
    EXPECT_EQ(probe_key(env.handle(), kHeldKey, nullptr), probe_ok)
        << "the sibling thread's uncommitted put leaked into the database";
  }
}

TEST(dead_owner, resurrect_leaves_the_live_write_hold) {
  const env_files_guard files({kDb});
  if (mdbx_tst_config_locking_scheme() == MDBX_TST_LOCKING_POSIX2001)
    GTEST_SKIP() << "SKIPPED: the 2001 dead-owner recovery is being reworked"
                 << " (https://github.com/Mithril-mine/libmdbx-devel/pull/1314, the continuation of the 2001"
                 << " rework expected as PR 1394): remove this skip and cover the flavor when the rework lands";
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  ASSERT_TRUE(put_key(env.handle(), kBaselineKey, kBaselineValue)) << "the baseline put failed";

  /* The parent's write transaction held across the fork; the child resurrects
   * and takes no lock of its own - the inheritance's abort inside the child
   * must release nothing of the parent's live hold. */
  MDBX_txn *held = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &held), MDBX_SUCCESS);
  ASSERT_TRUE(put_in_txn(held, kHeldKey, "the parent's hold")) << "the held transaction's put failed";

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    arm_child_watchdog();
    /* a forked child before _exit(): the resurrect stays raw over the
     * inherited handle, an exception would not exit with the code */
    const int resurrect_rc = mdbx_env_resurrect_after_fork(env.handle());
    mdbx_tst_rc_of([&] { env.close(); });
    _exit(resurrect_rc == MDBX_SUCCESS ? 0 : 2);
  }
  EXPECT_EQ(waited_exit_code(child), 0) << "the child's resurrect failed or wedged";

  /* The parent's commit: the live hold survived the child's resurrect. A
   * released or stolen hold dies here on the double release. */
  ASSERT_EQ(mdbx_txn_commit(held), MDBX_SUCCESS) << "the parent's hold did not survive the child's resurrect";
  EXPECT_EQ(probe_key(env.handle(), kBaselineKey, kBaselineValue), probe_ok) << "the baseline was disturbed";
  EXPECT_EQ(probe_key(env.handle(), kHeldKey, "the parent's hold"), probe_ok) << "the parent's committed put is absent";

  /* The next acquisition is healthy after the resurrect. */
  MDBX_txn *next = nullptr;
  ASSERT_EQ(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &next), MDBX_SUCCESS)
      << "the next write transaction wedged after the child's resurrect";
  ASSERT_EQ(mdbx_txn_abort(next), MDBX_SUCCESS);
}

TEST(dead_owner, resurrected_child_holds_the_write_lock) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* SIGPIPE ignored: a child gone before its command fails the write below, not this binary. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* One committed write transaction before the fork: the write lock is a
   * word the parent has taken and released, the state the child inherits. */
  {
    mdbx::txn_managed warm = env.start_write();
    ASSERT_NO_THROW(warm.commit());
  }

  /* Two pipes: the child reports that it holds the write lock and, later,
   * its commit time; the parent commands the release. */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0], (&to_child)[2] = pipes.ends[1];

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    /* The child: resurrect the environment, take the write lock, report it,
     * keep it until the parent's release command, commit, and report the
     * commit time. Every failure path closes what it has opened. */
    arm_child_watchdog();
    close(to_parent[0]);
    close(to_child[1]);
    /* a forked child before _exit(): the resurrect and its transaction stay
     * raw over the inherited handle, an exception would not exit with the code */
    int exit_code = 2;
    MDBX_txn *txn = nullptr;
    if (mdbx_env_resurrect_after_fork(env.handle()) == MDBX_SUCCESS &&
        mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) == MDBX_SUCCESS) {
      exit_code = 3;
      const char held = 1;
      if (xwrite(to_parent[1], &held, 1) == 1) {
        exit_code = 4;
        char release = 0;
        if (xread(to_child[0], &release, 1) == 1) {
          std::this_thread::sleep_for(std::chrono::milliseconds(kTailHoldMillis) * mdbx_tst_timeout_scale());
          const int64_t committed_at = now_micros();
          txn = (mdbx_txn_commit(txn) == MDBX_SUCCESS) ? nullptr : txn;
          exit_code = txn ? 5 : 6;
          if (!txn && xwrite(to_parent[1], &committed_at, sizeof(committed_at)) == (ssize_t)sizeof(committed_at))
            exit_code = 0;
        }
      }
    }
    if (txn)
      mdbx_txn_abort(txn);
    mdbx_tst_rc_of([&] { env.close(); });
    close(to_parent[1]);
    close(to_child[0]);
    _exit(exit_code);
  }

  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::drop_fd(to_child[0]);

  /* The child reports holding the write lock; a child that died before that
   * closes the pipe, and the read reports it. */
  char held = 0;
  ASSERT_EQ(xread(to_parent[0], &held, 1), 1) << "the child died before taking the write lock";

  /* A live foreign holder is never stolen from, and the try-lock never waits
   * behind it: every attempt answers MDBX_BUSY, and promptly. The try-lock
   * that sleeps before its first liveness probe answers 10 ms later at
   * best. */
  const int64_t median = median_micros(acquisition_latencies_micros(env, MDBX_TXN_TRY, MDBX_BUSY, 0));
  EXPECT_LT(median, try_latency_limit_micros())
      << "the try-lock sleeps behind a live foreign holder instead of answering MDBX_BUSY at once";

  /* Release the child, then start the competing blocking transaction: it
   * must wait for the child's commit and never acquire in the middle of the
   * child's hold. */
  const char release = 1;
  ASSERT_EQ(xwrite(to_child[1], &release, 1), 1) << "the child is gone before the release command";

  mdbx::txn_managed txn;
  ASSERT_NO_THROW(txn = env.start_write()) << "the parent's write transaction must succeed after the child's commit";
  const int64_t acquired_at = now_micros();
  ASSERT_NO_THROW(txn.commit());

  int64_t committed_at = 0;
  ASSERT_EQ(xread(to_parent[0], &committed_at, sizeof(committed_at)), (ssize_t)sizeof(committed_at))
      << "the child did not report its commit";
  EXPECT_EQ(waited_exit_code(child), 0)
      << "the child must survive its commit (a steal from the live child ends with the two-writers assertion)";
  /* The strict ordering: a steal from the live child lets the parent in
   * before the child's commit. */
  EXPECT_GE(acquired_at, committed_at) << "the parent acquired the write lock before the child's commit";
}

TEST(dead_owner, stale_same_pid_word_is_reclaimed) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* The word of a live holder is the generation of the process: the stamp
   * minted before any word could exist, never 0, and the own pid. The stamp
   * is what tells a live word of this process from a leftover below. */
  {
    mdbx::txn_managed txn = env.start_write();
    uint64_t owner = 0;
    ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(env.handle(), &owner, sizeof(owner)), (ptrdiff_t)sizeof(owner));
    ASSERT_NE(stamp_of(owner), UINT64_C(0)) << "the stamp of the process must never be 0";
    ASSERT_EQ(static_cast<uint32_t>(owner), static_cast<uint32_t>(getpid())) << "the word names its holder's pid";
    ASSERT_NO_THROW(txn.commit());
  }

  /* The leftover of a crash whose pid the kernel has re-used for this
   * process: a word naming the current pid with a stamp no live process
   * carries - as a crash leaves it, and with the waiter's flag that a
   * contender leaves on the dead holder's word when it stops waiting. The
   * first acquisition reclaims it at once, the blocking one and the try-lock
   * alike - the word alone proves the predecessor dead, so there is nothing
   * to probe and nobody to wait for. The acquisition that probes the
   * leftover, or sleeps before taking it, is 10 ms late at best. The
   * try-lock's round goes first: a reclaim that cannot take the word answers
   * MDBX_BUSY there, at once, while the blocking acquisition behind such a
   * word would never end - and is not attempted once the try-lock failed. */
  const auto own = static_cast<uint32_t>(getpid());
  for (const bool waiters : {false, true}) {
    SCOPED_TRACE(waiters ? "the leftover carries the waiter's flag" : "the leftover carries no flag");
    const int64_t try_median =
        median_micros(acquisition_latencies_micros(env, MDBX_TXN_TRY, MDBX_SUCCESS, own, waiters));
    EXPECT_LT(try_median, try_latency_limit_micros())
        << "the try-lock did not reclaim the leftover of the dead predecessor at once";
    if (HasFailure()) {
      FAIL() << "the try-lock did not take the leftover: the blocking acquisition of the same word is not "
                "attempted - behind a word the reclaim cannot take it never ends";
    }
    const int64_t blocking_median =
        median_micros(acquisition_latencies_micros(env, MDBX_TXN_READWRITE, MDBX_SUCCESS, own, waiters));
    EXPECT_LT(blocking_median, try_latency_limit_micros())
        << "the blocking acquisition did not reclaim the leftover of the dead predecessor at once";
    /* An iteration that failed ends the test: the next one would read the
     * failures of this one as its own (HasFailure()). */
    if (HasFailure())
      return;
  }
}

TEST(dead_owner, dead_foreign_word_is_stolen_after_two_probes) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* The pid of a process that is dead for sure: a reaped child that has
   * never opened the DB, so its liveness byte is held by nobody. */
  const uint32_t gone = mdbx_tst::reaped_foreign_pid();
  ASSERT_NE(gone, 0) << "fork() failed";

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* The word names the dead pid - what a crashed writer leaves. For the
   * acquirer the holder is foreign: its death is confirmed by two free
   * probes of its liveness byte, a base interval apart, and only then the
   * word is taken over. One free answer confirms nothing (the byte of a live
   * process is absent for the moment of a sibling environment's close): the
   * takeover that skips the confirmation is 10 ms early. */
  const std::vector<int64_t> samples = acquisition_latencies_micros(env, MDBX_TXN_READWRITE, MDBX_SUCCESS, gone);
  EXPECT_GE(*std::min_element(samples.begin(), samples.end()), reclaim_min_micros())
      << "a takeover of the dead holder's word faster than the base interval skipped its second liveness probe";
  /* The upper bound is ten base intervals at the reference scale, and the
   * cap keeps it at twenty. It scales as every wall-clock bound of the suite,
   * but stays below a third of the 640 ms that a takeover waiting for the
   * schedule's cap would cost: the intervals of the schedule are real time
   * whatever the scale or the slowdown of a tool, and the assertion must keep
   * telling that defect from a slow host. */
  const long reclaim_limit_ms = std::min(100L * static_cast<long>(mdbx_tst_timeout_scale()), 200L);
  EXPECT_LT(median_micros(samples), reclaim_limit_ms * 1000)
      << "the dead holder's word was not taken over promptly: the confirmation probe did not follow the first one";
}

TEST(dead_owner, stale_word_of_reused_pid_is_healed_at_open) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* SIGPIPE ignored: a child gone before its command fails the write below, not this binary. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* Two pipes: the parent commands the child's open and, later, its close;
   * the child reports the open. */
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0], (&to_child)[2] = pipes.ends[1];

  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    /* The successor: the process that re-used the dead owner's pid. It opens
     * the DB when the parent commands it - a shared opener, the parent keeps
     * the DB opened - reports the open and stays open until the parent's
     * last command. Every failure path closes what it has opened. */
    arm_child_watchdog();
    close(to_parent[0]);
    close(to_child[1]);
    mdbx_tst_rc_of([&] { env.close(); }) /* the inherited (atfork-drowned) handle: free it */;
    /* a forked child before _exit(): its own environment stays on the raw C
     * calls, an exception would not exit with the code */
    int exit_code = 3;
    MDBX_env *own = nullptr;
    if (mdbx_env_create(&own) == MDBX_SUCCESS) {
      exit_code = 4;
      char command = 0;
      if (xread(to_child[0], &command, 1) == 1) {
        exit_code = 5;
        if (mdbx_env_open(own, kDb, MDBX_NOSUBDIR, 0644) == MDBX_SUCCESS) {
          exit_code = 6;
          const char opened = 1;
          if (xwrite(to_parent[1], &opened, 1) == 1) {
            exit_code = 7;
            if (xread(to_child[0], &command, 1) == 1)
              exit_code = 0;
          }
        }
      }
      mdbx_env_close(own);
    }
    close(to_parent[1]);
    close(to_child[0]);
    _exit(exit_code);
  }

  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::drop_fd(to_child[0]);

  /* The leftover of a crash: a word naming the child's pid, left behind by
   * a dead predecessor, with a waiter's flag on it - planted while the
   * successor has not opened the DB yet, exactly the state the crash leaves
   * for it. The heal takes the word as it is. */
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), static_cast<uint32_t>(child), true), MDBX_SUCCESS);

  const char open_command = 1;
  ASSERT_EQ(xwrite(to_child[1], &open_command, 1), 1) << "the child is gone before the open command";
  char opened = 0;
  ASSERT_EQ(xread(to_parent[0], &opened, 1), 1) << "the successor died before opening the DB";

  /* The heal at the successor's open: the leftover word is gone while the
   * successor keeps the DB opened. Without the heal the word survives, and
   * with the successor's pid reading alive every foreign writer waits for
   * its close. */
  uint64_t owner = UINT64_C(0xDEADBEEF) /* anything but the healed zero */;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(env.handle(), &owner, sizeof(owner)), (ptrdiff_t)sizeof(owner));
  const bool healed = (owner == 0);
  EXPECT_EQ(owner, UINT64_C(0)) << "the leftover word survived the open of the process that re-used its pid";

  if (healed) {
    /* The parent's write transaction no longer waits for the successor's
     * close. */
    mdbx::txn_managed txn;
    const int64_t begun = now_micros();
    EXPECT_NO_THROW(txn = env.start_write()) << "the healed word must not wedge the foreign writer";
    EXPECT_LT(now_micros() - begun, int64_t{mdbx_tst_scaled_wait_seconds(2)} * 1000000)
        << "the foreign writer's acquisition waited for the successor's close";
    if (txn) {
      EXPECT_NO_THROW(txn.commit());
    }
  }

  /* The successor is released on every path, so a failed assertion above
   * leaves no child waiting for a command. */
  const char close_command = 1;
  EXPECT_EQ(xwrite(to_child[1], &close_command, 1), 1);
  EXPECT_EQ(waited_exit_code(child), 0) << "the successor must close its environment cleanly";
}

/* `hooks_answer_on_every_flavor`: the testing API's flavor hooks
 * (mdbx_tst_lck_poke_wrt_owner()/mdbx_tst_lck_poke_rdt_owner()/
 * mdbx_tst_lck_heal_raced_by_waiter()) answer MDBX_SUCCESS where the FUTEX
 * words exist and MDBX_ENOSYS on every other flavor - the entry points of
 * the engine implement the hooks for every flavor, and the flavor files
 * select the definition at compile time (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/734).
 * The contract is pinned here by the build's own constant of the test, not
 * by a cut: the FUTEX cells prove the plant and the heal, the POSIX cells of the
 * other flavors prove the refusal. The WIN32FILES leg is compile-only - the
 * unit registers on POSIX alone, so the Windows cells compile the stubs and
 * execute none of them.
 */
TEST(dead_owner, hooks_answer_on_every_flavor) {
  const env_files_guard files({kDb});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* The runtime accessor of the resolved flavor keeps the source free of
   * cuts: the compiler folds it into the build's constant, and the mirror
   * value is pinned to the internal one by tests/api.c. */
  const bool futex = mdbx_tst_config_locking_scheme() == MDBX_TST_LOCKING_FUTEX;
  const auto own = static_cast<uint32_t>(getpid());
  if (futex) {
    /* The words exist here: the plant succeeds, and the heal of the planted
     * leftovers - a zero stamp names no live holder - answers success too.
     * A null environment reaches the engine body's check and answers
     * MDBX_EINVAL on this leg (the Doxygen of tests/api.h states the
     * by-flavor answer). */
    EXPECT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), own, false), MDBX_SUCCESS);
    EXPECT_EQ(mdbx_tst_lck_poke_rdt_owner(env.handle(), own), MDBX_SUCCESS);
    EXPECT_EQ(mdbx_tst_lck_heal_raced_by_waiter(env.handle()), MDBX_SUCCESS);
    EXPECT_EQ(mdbx_tst_lck_poke_wrt_owner(nullptr, own, false), MDBX_EINVAL);
    EXPECT_EQ(mdbx_tst_lck_poke_rdt_owner(nullptr, own), MDBX_EINVAL);
    EXPECT_EQ(mdbx_tst_lck_heal_raced_by_waiter(nullptr), MDBX_EINVAL);
  } else {
    /* No words on this flavor: the hooks refuse, the environment argument
     * included - the stubs answer MDBX_ENOSYS unconditionally (a null env
     * does not reach the engine's EINVAL check on this leg), so the same
     * expectations pin the NULL-env contract of the stubs here. Note the
     * WIN32FILES leg of this unit is compile-only: the unit registers on
     * POSIX alone, the Windows cells compile the stubs (three unconditional
     * returns) and execute none of them. */
    EXPECT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), own, false), MDBX_ENOSYS);
    EXPECT_EQ(mdbx_tst_lck_poke_rdt_owner(env.handle(), own), MDBX_ENOSYS);
    EXPECT_EQ(mdbx_tst_lck_heal_raced_by_waiter(env.handle()), MDBX_ENOSYS);
    EXPECT_EQ(mdbx_tst_lck_poke_wrt_owner(nullptr, own, false), MDBX_ENOSYS);
    EXPECT_EQ(mdbx_tst_lck_poke_rdt_owner(nullptr, own), MDBX_ENOSYS);
    EXPECT_EQ(mdbx_tst_lck_heal_raced_by_waiter(nullptr), MDBX_ENOSYS);
  }
}

TEST(dead_owner, heal_survives_the_waiter_racing_it) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* The leftover of a crash naming this pid: the stamp on it is the dead
   * predecessor's, as a crash leaves the word. */
  const auto own = static_cast<uint32_t>(getpid());
  ASSERT_EQ(mdbx_tst_lck_poke_wrt_owner(env.handle(), own, false), MDBX_SUCCESS);

  /* The heal of such a leftover, as the open of this process performs it,
   * with the first waiter of another process arriving between its read of
   * the words and the release of them: the waiter raises its flag on the
   * word and sleeps on it. The flag is no stamp - the word is as dead as it
   * was read to be - so the release that fails on the changed word is
   * followed by one that reads the word again and frees it. A heal that
   * gives up after the failed release leaves the leftover in place: the
   * waiter then sleeps behind a dead holder for as long as this process
   * keeps the DB opened. */
  ASSERT_EQ(mdbx_tst_lck_heal_raced_by_waiter(env.handle()), MDBX_SUCCESS);
  uint64_t owner = UINT64_C(0xDEADBEEF) /* anything but the healed zero */;
  ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(env.handle(), &owner, sizeof(owner)), (ptrdiff_t)sizeof(owner));
  EXPECT_EQ(owner, UINT64_C(0)) << "the heal left the leftover in place when a waiter raised its flag on it";

  /* The freed word is taken by the ordinary acquisition. */
  mdbx::txn_managed txn;
  EXPECT_NO_THROW(txn = env.start_write()) << "the leftover that survived the heal wedged the writer";
  if (txn) {
    EXPECT_NO_THROW(txn.commit());
  }
}

TEST(dead_owner, try_is_prompt_behind_a_sibling_thread) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* A sibling thread holds a write transaction until released. */
  std::atomic<bool> held{false}, release{false};
  std::atomic<int> begin_rc{INT32_MAX}, commit_rc{INT32_MAX};
  std::thread holder([&] {
    /* a thread function must not throw: the transaction stays raw over the
     * owner's handle, its codes go to the atomics */
    MDBX_txn *txn = nullptr;
    begin_rc.store(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), std::memory_order_release);
    if (!txn)
      return;
    held.store(true, std::memory_order_release);
    const auto deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
    while (!release.load(std::memory_order_acquire) && monotonic_clock::now() < deadline)
      std::this_thread::sleep_for(kLatencyGap);
    commit_rc.store(mdbx_txn_commit(txn), std::memory_order_release);
  });
  mdbx_tst::thread_releaser releaser(holder, release);

  const auto held_deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
  while (!held.load(std::memory_order_acquire) && begin_rc.load(std::memory_order_acquire) == INT32_MAX &&
         monotonic_clock::now() < held_deadline)
    std::this_thread::sleep_for(kLatencyGap);
  ASSERT_TRUE(held.load(std::memory_order_acquire))
      << "the holder thread did not take the write lock, rc " << begin_rc.load(std::memory_order_acquire);

  /* The word of the process' own generation is held by a live thread: the
   * try-lock answers MDBX_BUSY without a liveness probe and without a
   * sleep. The try-lock that sleeps before answering is 10 ms late at
   * best. */
  const int64_t median = median_micros(acquisition_latencies_micros(env, MDBX_TXN_TRY, MDBX_BUSY, 0));
  EXPECT_LT(median, try_latency_limit_micros())
      << "the try-lock sleeps behind a sibling thread instead of answering MDBX_BUSY at once";

  release.store(true, std::memory_order_release);
  holder.join();
  EXPECT_EQ(commit_rc.load(std::memory_order_acquire), MDBX_SUCCESS) << "the holder's commit failed";

  /* After the release the lock is taken by the ordinary acquisition. */
  mdbx::txn_managed txn = env.start_write();
  ASSERT_NO_THROW(txn.commit());
}

TEST(dead_owner, forked_child_takes_a_stamp_of_its_own) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the dead-owner handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* The parent's generation: the word of a write transaction it holds. */
  uint64_t parent_word = 0;
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(mdbx_tst_lck_wrt_lock_bytes(env.handle(), &parent_word, sizeof(parent_word)),
              (ptrdiff_t)sizeof(parent_word));
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_NE(stamp_of(parent_word), UINT64_C(0)) << "the stamp of the parent must never be 0";

  /* The child reports the word of the write lock it holds after the fork. */
  mdbx_tst::pipes_guard<1> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0];
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    arm_child_watchdog();
    mdbx_tst::drop_fd(to_parent[0]) /* the parent's end of the pipe: not the child's to hold */;
    /* a forked child before _exit(): the resurrect and its transaction stay
     * raw over the inherited handle, an exception would not exit with the code */
    int exit_code = 2;
    MDBX_txn *txn = nullptr;
    if (mdbx_env_resurrect_after_fork(env.handle()) == MDBX_SUCCESS &&
        mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) == MDBX_SUCCESS) {
      uint64_t own = 0;
      exit_code = 3;
      if (mdbx_tst_lck_wrt_lock_bytes(env.handle(), &own, sizeof(own)) == (ptrdiff_t)sizeof(own))
        exit_code = (xwrite(to_parent[1], &own, sizeof(own)) == (ssize_t)sizeof(own)) ? 0 : 4;
      mdbx_txn_abort(txn);
    }
    mdbx_tst_rc_of([&] { env.close(); });
    close(to_parent[1]);
    _exit(exit_code);
  }
  mdbx_tst::drop_fd(to_parent[1]);
  uint64_t child_word = 0;
  ASSERT_EQ(xread(to_parent[0], &child_word, sizeof(child_word)), (ssize_t)sizeof(child_word))
      << "the forked child did not take the write lock";
  EXPECT_EQ(waited_exit_code(child), 0) << "the forked child failed";

  EXPECT_EQ(static_cast<uint32_t>(child_word), static_cast<uint32_t>(child))
      << "the word of the child must name the child's own pid";
  EXPECT_NE(stamp_of(child_word), stamp_of(parent_word)) << "the forked child kept the stamp of its parent";
}

/*----------------------------------------------------------------------------*/
/* The release-wake across the processes (src/lck-futex.c): a waiter of another
 * process is woken by the release, and not by the expiry of its own wait. */

namespace {

/* The holder of the write lock is a second copy of this executable started
 * by exec(): a process with an address space of its own. A forked child
 * inherits the parent's mapping of the lock file at the same address, unlike
 * the processes that open one database independently; the kernel matches the
 * waiters of the shared mode by the memory object and the offset behind the
 * word, never by the address (XNU, bsd/kern/sys_ulock.c: uaddr_findobj()),
 * and this is what the test holds the flavor to. The holder is told its
 * protocol by a variable - the hold time and the two descriptors of the
 * pipes, which pipe() makes inheritable across exec(). CTest passes the path
 * of this executable; a direct run finds it next to the running one. */
const char *const kWakeHolderVar = "MDBX_TEST_DEAD_OWNER_WAKE_HOLDER";
const char *const kWakeSelfVar = "MDBX_TEST_DEAD_OWNER_SELF";

/* The cycles of one hand-off each. */
constexpr unsigned kWakeCycles = 3;
/* How long the holder keeps the lock after reporting it. The waiter's
 * schedule (src/lck-futex.c) doubles its interval from 10 ms up to 640 ms:
 * its seventh wait begins 630 ms after the acquisition began and lasts the
 * whole cap. The release comes 200 ms into that wait, far from both of its
 * ends whatever the jitter of the two processes: a waiter that the release
 * does not wake sleeps out the rest of the wait, about 439 ms, while a
 * woken one acquires at once. */
constexpr int kWakeHoldMillis = 10 + 20 + 40 + 80 + 160 + 320 + 200;
/* The upper bound of the hand-offs' latencies, summed over the cycles here.
 * It is a latency and not a watchdog budget, so it does not scale with the
 * suite's wall-clock scale: a woken waiter acquires in two context switches,
 * the unwoken one costs most of the cap in every cycle. */
constexpr int64_t kWakeLatencyLimitMicros = INT64_C(400000);

} // namespace

/* The holder of wake_reaches_an_unrelated_process - not a test of its own:
 * it runs only in the process that test starts, when its variable is set,
 * and skips everywhere else. Per cycle: take the write lock and report it,
 * keep it for the hold, release it and report the times of the release - the
 * one taken before the commit, which the release follows, and the one taken
 * after it. The parent closes the command pipe when the cycles are over. */
TEST(dead_owner, DISABLED_wake_holder) {
  const char *const protocol = std::getenv(kWakeHolderVar);
  if (!protocol || !*protocol)
    GTEST_SKIP() << "runs only as the holder process of wake_reaches_an_unrelated_process";
  int hold_ms = 0, to_parent = -1, from_parent = -1;
  ASSERT_EQ(sscanf(protocol, "%d %d %d", &hold_ms, &to_parent, &from_parent), 3) << "the protocol: " << protocol;
  arm_child_watchdog();

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  char command = 0;
  while (xread(from_parent, &command, 1) == 1) {
    mdbx::txn_managed txn = env.start_write();
    const char held = 1;
    ASSERT_EQ(xwrite(to_parent, &held, 1), 1) << "the parent is gone";
    std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
    int64_t release[2] = {now_micros() /* before: the release is inside the commit */, 0};
    ASSERT_NO_THROW(txn.commit());
    release[1] = now_micros() /* after: for the latency of the hand-off */;
    ASSERT_EQ(xwrite(to_parent, release, sizeof(release)), (ssize_t)sizeof(release)) << "the parent is gone";
  }
}

TEST(dead_owner, wake_reaches_an_unrelated_process) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX, "the release-wake below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  /* SIGPIPE ignored: a child gone before its command fails the write below, not this binary. */
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  std::string holder_exe = tool_runner::executable_dir() + "/t_durability-recovery";
  const char *const self = std::getenv(kWakeSelfVar);
  if (self && *self)
    holder_exe = self;

  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed: " << errno;
  int (&to_parent)[2] = pipes.ends[0], (&to_holder)[2] = pipes.ends[1];
  const std::string protocol =
      std::to_string(kWakeHoldMillis) + " " + std::to_string(to_parent[1]) + " " + std::to_string(to_holder[0]);

  const pid_t holder = fork();
  ASSERT_GE(holder, 0) << "fork() failed";
  if (holder == 0) {
    close(to_parent[0]);
    close(to_holder[1]);
    mdbx_tst_setenv(kWakeHolderVar, protocol.c_str());
    std::string filter = "--gtest_filter=dead_owner.DISABLED_wake_holder";
    std::string disabled = "--gtest_also_run_disabled_tests";
    std::string brief = "--gtest_brief=1";
    char *argv[] = {&holder_exe[0], &filter[0], &disabled[0], &brief[0], nullptr};
    execv(holder_exe.c_str(), argv);
    _exit(127);
  }
  mdbx_tst::child_guard holder_lifetime(holder);
  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::drop_fd(to_holder[0]);

  /* Every cycle: the holder takes the write lock, the parent begins a
   * blocking write transaction behind it and so waits through every interval
   * of its schedule, the holder releases, and the parent's transaction
   * begins - at once when the release wakes it, and never before the
   * release. */
  int64_t latency_micros = 0;
  for (unsigned cycle = 0; cycle < kWakeCycles; ++cycle) {
    const char go = 'g';
    ASSERT_EQ(xwrite(to_holder[1], &go, 1), 1) << "the holder is gone before cycle " << cycle;
    char held = 0;
    ASSERT_EQ(xread(to_parent[0], &held, 1), 1) << "the holder did not start, or died before taking the write lock";

    mdbx::txn_managed txn;
    ASSERT_NO_THROW(txn = env.start_write()) << "the parent's write transaction must begin after the holder's release";
    const int64_t acquired_at = now_micros();
    ASSERT_NO_THROW(txn.abort());

    int64_t release[2] = {0, 0};
    ASSERT_EQ(xread(to_parent[0], release, sizeof(release)), (ssize_t)sizeof(release))
        << "the holder died before reporting its release";
    EXPECT_GE(acquired_at, release[0]) << "the waiter took the write lock from the live holder, cycle " << cycle;
    /* The parent may run before the holder reads its clock after the commit:
     * the release itself precedes both. */
    latency_micros += std::max(acquired_at - release[1], INT64_C(0));
  }
  mdbx_tst::drop_fd(to_holder[1]); /* the closed pipe is the holder's last command */
  EXPECT_EQ(waited_exit_code(holder), 0) << "the holder must complete its cycles";
  holder_lifetime.release();
  EXPECT_LT(latency_micros, kWakeLatencyLimitMicros)
      << "the waiter of another process was not woken by the release: it waited for the expiry of its own wait";
}

/*----------------------------------------------------------------------------*/
/* The own generation of a word: the word a thread of this process holds is
 * waited for, never taken (src/lck-futex.c) - by two blocking waiters of the
 * same process, each woken by the release. The heal of a sibling
 * environment's open, which needs two environments in one process, is pinned
 * by the lck-livepid-legacy unit: that mode exists only under
 * MDBX_DBG_LEGACY_MULTIOPEN, chosen one-shot at the process' first open. */

namespace {

/* How long the holder keeps the write lock: its release is commanded this
 * many milliseconds after the waiters have begun - a real-time span, longer
 * than the capped interval of the waiter's schedule (639.65 ms: 10 ms are
 * 655 units of the 16.16 schedule, and the cap is six doublings of it; a word
 * of the own generation is never probed, its waits run at the cap). The
 * release thus falls into the second wait of every waiter, and only the
 * release-wake ends that wait: one left asleep by the release sleeps it out
 * to its end, two capped waits after the waiter's own call at the earliest. */
constexpr int kSiblingHoldMillis = 800;

/* The waiters behind the holder: the second finds the waiter's flag that the
 * first has raised on the word, and waits on the word as it is. */
constexpr unsigned kSiblingWaiters = 2;

/* The upper bound of a waiter's whole acquisition, counted from its own
 * call: the two capped waits of its schedule (2 * 639.65 = 1279.3 ms) less
 * 100 ms. A waiter that the release wakes ends at the release, about
 * kSiblingHoldMillis after its call; one that the release does not wake
 * ends no earlier than the two of them. Counted from the waiter's own call,
 * the bound holds however late the releasing thread is: a bound counted from
 * the release alone lets a release that wakes nobody pass once that thread
 * oversleeps the hold by 79 ms.
 * The lower end rests on two assumptions. Each waiter reaches its first wait
 * at once after recording its call: one delayed by 160 ms or more meets the
 * release in its first wait, and one left asleep by it may then end before
 * the bound. And no wait of it is cut short: a signal or a spurious return
 * of the primitive ends a wait early, and the next one starts in full from
 * that moment, which shortens the road the same way - no signal is sent to
 * the waiters of this test. Like the waits it counts, the bound is a
 * real-time span, and does not scale. */
constexpr int64_t kSiblingAcquireLimitMicros = INT64_C(1179000);

} // namespace

TEST(dead_owner, blocking_waits_for_the_sibling_thread) {
  const env_files_guard files({kDb});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_FUTEX,
                       "the own-generation handling below is specific to the FUTEX locking flavor");
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
  }

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);

  /* A sibling thread holds a write transaction until released. */
  std::atomic<bool> held{false}, release{false};
  std::atomic<int> begin_rc{INT32_MAX}, commit_rc{INT32_MAX};
  std::thread holder([&] {
    /* a thread function must not throw: the transaction stays raw over the
     * owner's handle, its codes go to the atomics */
    MDBX_txn *txn = nullptr;
    begin_rc.store(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), std::memory_order_release);
    if (!txn)
      return;
    held.store(true, std::memory_order_release);
    const auto deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
    while (!release.load(std::memory_order_acquire) && monotonic_clock::now() < deadline)
      std::this_thread::sleep_for(kLatencyGap);
    commit_rc.store(mdbx_txn_commit(txn), std::memory_order_release);
  });
  mdbx_tst::thread_releaser holder_releaser(holder, release);

  const auto held_deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(30));
  while (!held.load(std::memory_order_acquire) && begin_rc.load(std::memory_order_acquire) == INT32_MAX &&
         monotonic_clock::now() < held_deadline)
    std::this_thread::sleep_for(kLatencyGap);
  ASSERT_TRUE(held.load(std::memory_order_acquire))
      << "the holder thread did not take the write lock, rc " << begin_rc.load(std::memory_order_acquire);

  /* The blocking acquisitions behind the word of the process' own generation.
   * All the releasers hand the same release flag to the holder: a failed
   * assertion further down releases the holder first, and the waiters end by
   * themselves. */
  struct waiter_state {
    std::atomic<bool> acquired{false};
    std::atomic<int> rc{INT32_MAX};
    std::atomic<int64_t> begun{0};
    std::atomic<int64_t> at{0};
  } waiter[kSiblingWaiters];
  std::thread waiter_thread[kSiblingWaiters];
  /* The waiters begin together, when the gate opens: the hold is counted from
   * their calls, and a late start of one thread must not shorten the
   * other's tolerance to the release. The gate ends by the release as well:
   * a creation of a thread that throws unwinds through the releaser, which
   * joins the threads made before it, and nothing opens the gate there. */
  std::atomic<bool> go{false};
  /* Before the first thread exists: a creation that throws must not leave the
   * threads created before it joinable. */
  mdbx_tst::thread_releaser waiter_releaser(waiter_thread, release);
  for (unsigned i = 0; i < kSiblingWaiters; ++i) {
    waiter_thread[i] = std::thread([handle = env.handle(), &waiter, &go, &release, i] {
      /* a thread function must not throw: the transaction stays raw over the
       * copied handle, its codes go to the atomics */
      while (!go.load(std::memory_order_acquire)) {
        if (release.load(std::memory_order_acquire))
          return;
        std::this_thread::yield();
      }
      MDBX_txn *txn = nullptr;
      waiter[i].begun.store(now_micros(), std::memory_order_release);
      waiter[i].rc.store(mdbx_txn_begin(handle, nullptr, MDBX_TXN_READWRITE, &txn), std::memory_order_release);
      waiter[i].at.store(now_micros(), std::memory_order_release);
      if (txn) {
        waiter[i].acquired.store(true, std::memory_order_release);
        mdbx_txn_abort(txn);
      }
    });
  }

  /* The hold is counted from the waiters' own calls, once both have begun
   * behind the gate: the release must fall into the second wait of each
   * (kSiblingHoldMillis).
   * Both waiters must still be waiting when the capped interval of their own
   * wait has passed (the own generation is never probed): a blocking
   * acquisition that takes the own generation lets the second writer in. */
  go.store(true, std::memory_order_release);
  const auto begun_deadline = monotonic_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(2));
  for (unsigned i = 0; i < kSiblingWaiters; ++i) {
    while (waiter[i].begun.load(std::memory_order_acquire) == 0 && monotonic_clock::now() < begun_deadline)
      std::this_thread::sleep_for(kLatencyGap);
    ASSERT_NE(waiter[i].begun.load(std::memory_order_acquire), INT64_C(0))
        << "the waiter thread did not start, waiter " << i;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(kSiblingHoldMillis));
  for (unsigned i = 0; i < kSiblingWaiters; ++i) {
    EXPECT_FALSE(waiter[i].acquired.load(std::memory_order_acquire))
        << "the blocking acquisition took the write lock from the sibling thread that holds it, waiter " << i;
  }

  /* The release wakes every waiter: one left asleep sleeps out the rest of
   * its second capped wait, which kSiblingAcquireLimitMicros tells. The clock
   * is read before the command, for the ordering only. */
  const int64_t commanded_at = now_micros();
  release.store(true, std::memory_order_release);
  holder.join();
  for (unsigned i = 0; i < kSiblingWaiters; ++i)
    waiter_thread[i].join();
  EXPECT_EQ(commit_rc.load(std::memory_order_acquire), MDBX_SUCCESS) << "the holder's commit failed";
  for (unsigned i = 0; i < kSiblingWaiters; ++i) {
    EXPECT_EQ(waiter[i].rc.load(std::memory_order_acquire), MDBX_SUCCESS)
        << "the blocking acquisition did not succeed after the release, waiter " << i;
    EXPECT_TRUE(waiter[i].acquired.load(std::memory_order_acquire))
        << "the blocking acquisition did not end, waiter " << i;
    const int64_t begun = waiter[i].begun.load(std::memory_order_acquire);
    const int64_t at = waiter[i].at.load(std::memory_order_acquire);
    EXPECT_GE(at, commanded_at) << "the waiter took the write lock before the release was commanded, waiter " << i;
    EXPECT_LT(at - begun, kSiblingAcquireLimitMicros)
        << "the waiter was not woken by the release: it slept out a second capped wait of its own, waiter " << i;
  }
}
