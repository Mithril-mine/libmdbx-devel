/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx engine sources does NOT apply to this file.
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

#include "../../support/engine-log-file.h++"
#include "../../support/env-guard.h++"     /* the debug_flags_guard of the jitter leg */
#include "../../support/env-var-guard.h++" /* the lost-record pin's registration-export guard */
#include "../../support/isolated-db-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <gtest/gtest-spi.h> /* the lost-record pin's EXPECT_NONFATAL_FAILURE below */

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1048,
// https://github.com/Mithril-mine/libmdbx-devel/issues/1063 and
// https://github.com/Mithril-mine/libmdbx-devel/issues/1106
//
// The publication protocol of a reader-table slot is safe64_reset(&slot->txnid, true) (the
// UINT64_MAX marker), then the snapshot_pages_used/snapshot_pages_retired stores
// (mo_AcquireRelease - the release-stores carrying the marker→data edge), then
// safe64_write(&slot->txnid, ...) (the release publish). A C11 release orders only the stores
// preceding it, so the release-stores of the data fields order the marker before the fresh
// data: an acquire read of the fresh data synchronizes with the release-store (C11 5.1.2.4p11),
// so the UINT64_MAX marker precedes the reader's re-reads and the stale txnid is ruled out
// (5.1.2.4p22) - the "fresh data + stale txnid" pair, the accounting distortion of the lemma
// `@anchor:reader-slot-double-read-validation-fence`
// (docs/engineering/libmdbx-invariants/lemma-reader-slot-double-read-validation-fence.md) that no consumer-side anchor
// can close, is unobservable; no explicit fence, on TSO a release-store is a plain mov. The unpublish protocol of the
// ending transaction's slot (ro_slot_clean() of src/txn-ro.c and the defensive bailout of mdbx_txn_clone(),
// src/api-txn.c) is the same marker-first shape, the owner's decision of issue #1063: the
// marker precedes the zeroing of the data fields, and the zeros are released stores too, so
// a reader that acquires the fresh zeros cannot anchor the still-valid txnid; mdbx_reader_list()
// joins the acquire shape with the fix of issue #1072 - its revalidation re-reads the data
// fields with acquire before the final txnid re-read, so its rows carry the same closure on
// every platform. The clone publication revalidates its source by the same shape before
// publishing anything into the clone's slot: the doomed (T, used = 0) publication of an origin
// aborting mid-clone is refused before any store (issue #1106).
//
// The state "a slot holding a valid txnid with the zeroed used" never exists: the lemma
// `@anchor:zero-used-never-held-with-valid-txnid`
// (docs/engineering/libmdbx-invariants/lemma-zero-used-never-held-with-valid-txnid.md) walks every write path. A (valid
// txnid, zeroed used) row a reader assembles is the cross-instant composite of a stretched revalidation span, not a
// slot state; mdbx_reader_list() skips such rows and counts them (the diagnostics counter exposed by
// mdbx_tst_reader_list_zeroed_rows() of the testing API) - this unit holds the counter
// within the calibrated gross-amplification budget over its run.
//
// The choreography: the main thread commits a growing record set, capped by the modest geometry
// upper (256 MiB, safe under the win32 32-bit map ceiling; on a leg faster or longer-budgeted
// than the reference one the writer reaches the cap and MDBX_MAP_FULL ends the budget
// gracefully - the property held, the run stays non-empty and green), and, after every commit,
// derives the known state from its own quiet read transaction's mdbx_txn_info() - the
// transaction's own geo, read from the meta-page, never from the reader table - and records the
// exact pair (txnid -> used bytes) into a ledger. Two publisher threads churn read transactions
// through the publication paths (plain mdbx_txn_begin() and the mdbx_txn_clone() pair), an
// observer thread rounds mdbx_reader_list()/mdbx_txn_info() and checks every reported slot pair
// (txnid, bytes_used) against the ledger, plus the round-trip: the rows carrying the observer's
// own snapshot txnid must report exactly its own txn_space_used. A torn publication shows up as
// (stale txnid, fresh used) - a pair whose used differs from the ledger's - or as a row of a
// live snapshot reporting another snapshot's used. A slot may legitimately carry a txnid that
// is already committed but not yet ledger-recorded (the quiet read transaction of the writer
// trails its commit), so a row whose txnid is strictly newer than every recorded entry is
// skipped; an unknown txnid at or below the recorded maximum is a violation - the copies are
// isolated by the isolated_db_guard factory, so no foreign rows exist and no tolerance is due.
//
// The copies are isolated: the isolated_db_guard factory gives each process its own
// "<base>.<pid>.<stamp>" instance claimed by the exclusive marker, and every deletion of
// the factory runs behind the engine's ENSURE_UNUSED refusal gates (no bare unlink of a
// live copy's files), so the concurrent copies (parallel ctest workers, multi-copy audit
// runs) neither collide on the path nor share the reader table
// (https://github.com/Mithril-mine/libmdbx-devel/issues/1117).
//
// The slot-owner journal (the same issue's next-level instrument, the owner's
// append-only per-process scheme): the CI cells still see the wipe-guard panic fire -
// the "published pid with a raw zero txnid" shape no engine path produces - and the
// panic's message names the slot and the pid but not the slot's recent history. The
// journal answers exactly that: every modifying action on the lock region lands as
// one append-only element carrying the operation's brief, its code location (a
// static site label) and the two osal_cpu_cycles() stamps of its begin and end - the
// CPU's own counter, never the OS timer ticks. The engine's own slot lifecycle (the
// seize, the publication protocol, the releases/cleanups, the clone's
// publish/rollback/bailout and the kicks) reports through the testing API's
// installed hook (mdbx_tst_journal_hook(), "the test installs the hook"), the
// choreography's calls are bracketed by the roles, and an audit thread snapshots the
// raw reader table and the wipe-guard pair every 5 ms through the guardless
// instruments (mdbx_tst_reader_slots()/mdbx_tst_lck_wipe_guards()) - the per-slot
// delta rows join slot<->txnid, a wipe-guard change marks the second initialization
// itself, and the hunted shape is journalled the tick it appears. The fire hunt's
// file-vs-map leg rides the same journal: every row names its producing thread, the
// first hunted-form catch runs the one-shot discriminator (a fresh read of the lck
// file answers what the file holds against the mapping), and a background file-tap
// journals the lck file's words' changes beside the name-identity swap check.
//
// The file (see slot_journal below): each process journals into its own
// ".slot-journal.<pid>.<body>.log", created exclusively (never an existing file's
// rewrite, across restarts and pid reuse included) and appended entry by entry, each
// handed to the kernel before the append returns - so the record survives SIGABRT and SIGKILL by
// construction and no dump pass exists at all. The header anchors the cycle counter
// against CLOCK_MONOTONIC (two back-to-back pairs), for the post-analysis alignment
// of the per-process files over the possible inter-core drift of the CPU counter.
// This unit forks nothing; a forked child would name its own pid and create its own
// file the same way. The harness collects the files into the red cell's artifacts.
//
// The jitter injection (MDBX_DBG_JITTER via mdbx_setup_debug(), which requires an MDBX_DEBUG>0
// build; in other builds the flag is silently dropped and the unit runs unjittered) widens the
// marker-to-data windows, since jitter4testing() sits inside safe64_reset()/safe64_write()/
// safe64_read(). The unit compiles and runs in every build shape, no probes gate.
//
// The consumer-side edge of #1072 itself (the (valid old txnid, fresh used) pair in
// mdbx_reader_list()'s rows, caught as the ledger verdict 1) keeps its red leg probabilistic
// like the #1048 publication direction: on the TSO x86-64 hosts the store-store edge holds
// architecturally and the race is not reproducible either way; the susceptible shapes are the
// weakly-ordered CI cells (AArch64) with the jitter leg on, and the honest proof of the closing
// direction there is the herd7 litmus recorded in the lemma (the methodology of
// Mithril-mine/libmdbx#382): on the weak models the reader litmus answers Sometimes with the
// relaxed data stores and Never with the release stores of the data fields.

namespace {

constexpr const char *const kDbPath = "issue1048.mdbx";
constexpr unsigned kBudgetSeconds = 15;
/* nearly a page per record: the used bytes of the snapshot advance at (almost) every commit, so
 * a torn pair straddling a commit shows up as a used mismatch against the ledger */
constexpr size_t kValueSize = 3500;
/* the modest geometry upper: bounds the record set on every platform - win32 included, whose
 * 32-bit map ceiling would otherwise kill the writer with MDBX_MAP_FULL mid-run; the writer
 * treats MDBX_MAP_FULL as the graceful end of the budget */
constexpr intptr_t kSizeUpperBytes = 256 * 1024 * 1024;
constexpr int kMaxReaders = 16;
/* The begin-time MDBX_PROBLEM tolerance of every begin leg the unit spawns (the clone loop,
 * the plain publisher, the observer and the ledger's quiet read): the engine's read-begin
 * path answers MDBX_PROBLEM from its churn/coherency backpressure valves - the ro_seize()
 * snapshot loop's 42-attempts exhaustion ("bailout waiting for valid snapshot / meta-pages
 * are too volatile") and the same-shaped coherency_timeout() workaround - both ERROR-logged
 * give-ups under a churning meta-troika, the churn this unit's writer creates itself, at
 * ~1300 commits/s. The cloner leg's CI fire (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1186) was one such transient: a
 * single begin that spent its own ~209 ms (the journal's [t0,t1]) and returned MDBX_PROBLEM,
 * with the run continuing green around it; the publisher leg's fire (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1238) was the same valve on the leg
 * left unguarded then - the class is the valve, not the incident's leg, so the budget now
 * covers every begin leg the unit spawns. The budget bounds the consecutive tolerated
 * give-ups: each one costs the engine's whole volatility budget (~0.2 s observed), so four
 * in a row (~0.8 s, ~5% of the run's budget) is no longer a straggler commit but a sustained
 * or hosed state, which fails the cell through the regular error shape - the same "a few
 * transients absorbed, then the honest answer" shape as the engine's own
 * mvcc_snapshot_oldest_rw() `passes > 4` bound. A non-PROBLEM error, or the budget spent,
 * keeps the old counted failure; the environment's fatal state answers MDBX_PANIC and is
 * never tolerated. */
constexpr unsigned kBeginProblemBudget = 4;

/* The known state: every committed txnid of the run with the exact used bytes of its snapshot,
 * derived from the writer's own quiet read transactions (mdbx_txn_info(), the transaction's own
 * geo). The reader-table rows must agree with it. The check() verdicts: 0 the pair agrees (or
 * the txnid is newer than every recorded entry - the legitimate window between a commit landing
 * and the writer's quiet read transaction recording it), 1 a mismatch (a torn pair or a
 * recycled-slot distortion, *expected carries the ledger's value), 2 an unknown txnid at or
 * below the recorded maximum - a violation: the copies are isolated, so the ledger's universe
 * covers every head, and a miss means a row this run never produced. */
struct ledger_t {
  std::mutex mtx;
  std::map<uint64_t, uint64_t> used_bytes;
  uint64_t max_recorded = 0;

  void record(uint64_t txnid, uint64_t used) {
    const std::lock_guard<std::mutex> lock(mtx);
    used_bytes[txnid] = used;
    if (max_recorded < txnid)
      max_recorded = txnid;
  }

  int check(uint64_t txnid, uint64_t used, uint64_t *expected) {
    const std::lock_guard<std::mutex> lock(mtx);
    const auto it = used_bytes.find(txnid);
    if (it == used_bytes.end())
      return (txnid > max_recorded) ? 0 : 2;
    *expected = it->second;
    return (it->second == used) ? 0 : 1;
  }
};

/* The first failure detail for the final message; the later ones are not stored.
 * kinds: 0 an engine call error, 1 a ledger mismatch, 2 a txnid outside the ledger (at or
 * below the recorded maximum), 3 a round-trip mismatch, 4 the observer's own row missed.
 * The tolerated transients are not stored here and never reach these kinds nor the failures
 * counter: the begin legs' tolerated MDBX_PROBLEM bailouts (their je_fail rows with the
 * "<leg>:begin-problem" sites and the rc in the txnid column) are counted in the legs' own
 * shared_state::*_begin_bailouts fields and land in the journal only (issues
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1186 and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1238); a begin-problem beyond the
 * kBeginProblemBudget is no longer tolerated and arrives here as the kind-0 shape. */
struct first_note_t {
  std::atomic<bool> set{false};
  std::atomic<unsigned> kind{0};
  std::atomic<uint64_t> txnid{0}, expected{0}, got{0};
  void store(unsigned k, uint64_t t, uint64_t e, uint64_t g) {
    bool expect_false = false;
    if (set.compare_exchange_strong(expect_false, true, std::memory_order_relaxed)) {
      kind.store(k, std::memory_order_relaxed);
      txnid.store(t, std::memory_order_relaxed);
      expected.store(e, std::memory_order_relaxed);
      got.store(g, std::memory_order_relaxed);
    }
  }
};

struct shared_state {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi = 0;
  /* The lock file's path (the instance's "-lck" companion): the file-vs-map
   * discriminator and the file-tap open it fresh, never the engine's descriptors */
  std::string lck_path;
  /* The one-shot guard of the file-vs-map discriminator: the first catcher of the
   * hunted shape runs it, the later catches only journal the form itself */
  std::atomic<bool> form_hunted{false};
  ledger_t ledger;
  first_note_t note;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> kind_counts[5]{};
  std::atomic<uint64_t> commits{0};
  std::atomic<uint64_t> publications{0};
  std::atomic<uint64_t> clones{0};
  std::atomic<uint64_t> clone_bailouts{0};
  /* The tolerated begin-time MDBX_PROBLEM transients of the begin legs (the ro_seize()
   * volatility valve, issues https://github.com/Mithril-mine/libmdbx-devel/issues/1186 and
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1238): diagnostics visibility,
   * never a failure - see kBeginProblemBudget. One field per leg: the clone loop's, the
   * plain publisher's, the observer's and the ledger quiet read's (record_ro_snapshot). */
  std::atomic<uint64_t> begin_bailouts{0};
  std::atomic<uint64_t> publisher_begin_bailouts{0};
  std::atomic<uint64_t> observer_begin_bailouts{0};
  std::atomic<uint64_t> ledger_begin_bailouts{0};
  std::atomic<uint64_t> observations{0};
  std::atomic<uint64_t> checked_pairs{0};

  void fail(unsigned kind, uint64_t txnid, uint64_t expected, uint64_t got) {
    note.store(kind, txnid, expected, got);
    kind_counts[kind < 5 ? kind : 0].fetch_add(1, std::memory_order_relaxed);
    failures.fetch_add(1, std::memory_order_relaxed);
  }
};

/* ---------------------------------------------------------------------------
 * The slot-owner journal (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117),
 * reworked to the owner's append-only per-process scheme: "журнал физически может
 * быть один, но (как правило) проще вести свой журнал в каждом процессе, а при
 * анализе собирать информацию из всех журналов; ... никогда не переписывать
 * существующий; при изменяющих действиях с lck ... в журнал добавляется элемент; в
 * каждом элементе журнала указывается краткая информация об операции с указанием
 * локации в коде, а также две высокоточных monotonic-отметки времени о начале и
 * завершении операции".
 *
 * The elements: every modifying action on the lock region lands as one text row
 * carrying the operation's brief (the single letters below), its code location (a
 * static site label, e.g. "ro_seize:publish" or "publisher:begin") and the two
 * osal_cpu_cycles() stamps of the operation's begin and end - the CPU's own counter
 * (the x86 invariant TSC, the arm64 CNTVCT_EL0), strictly not the OS timer ticks.
 * The sources are three: (a) the choreography's engine calls, bracketed by the
 * roles; (b) the engine's own slot lifecycle reported through the testing API's
 * installed hook (mdbx_tst_journal_hook(), "the test installs the hook", the
 * contract in tests/api.h) - the seize, the publication protocol, the
 * releases/cleanups, the clone's publish/rollback/bailout and the kicks, each with
 * its engine-side stamps and the slot's index, so a row answers "who and when
 * touched the slot" without any symbolization; (c) the audit thread below, which
 * snapshots the raw reader table and the wipe-guard pair every 5 ms through the
 * guardless instruments (mdbx_tst_reader_slots()/mdbx_tst_lck_wipe_guards()) - the
 * per-slot delta rows join slot<->txnid, a wipe-guard change marks the second
 * initialization itself, and the hunted shape (a published pid with a raw zero
 * txnid) is journalled the tick it appears.
 *
 * The tier discipline of the instrument (the owner's directive, the section
 * `@anchor:tests-agents-md-slot-journal` of tests/AGENTS.md): the engine's
 * rows exist only where the build carries the hooks (MDBX_DEBUG > 0; at
 * MDBX_DEBUG < 1 the engine's sites are compiled out - no traces of the
 * instrument in the engine's code), the CHECKING tiers carry none of it, and
 * the runtime enablement is the receiver's install alone (the
 * mdbx_tst_journal_hook() call below). The unit compiles and passes in every
 * build shape - the graceful degradation, no obligatoriness of the
 * instrument: without the hooks the journal degrades to the unit's own rows,
 * the audit and the file-tap, and the `# leg:` line (mark_engine_leg(), the
 * behavioral probe below) marks which leg the run was on, so a journal
 * analysis never mixes them.
 *
 * The file-vs-map discriminator and the lck file-tap (the fire hunt's next step:
 * the engine can write only the marker's family or a real head txnid into the
 * slot's word - a raw zero with a published pid must come from outside the
 * engine, through the file, or the anomaly is memory-only): every row carries
 * its producing thread's OS identity (mdbx_tst_thread_self(), the same value the
 * engine stores in the slots' tid field - the join key for "which thread did
 * this"); the discriminator is the audit's one-shot companion of the first
 * hunted-form catch (a fresh read-only descriptor on the lck file re-resolves
 * the name, and one pread of the slot's txnid word answers what the file holds
 * against what the mapping shows - the lck mapping covers the file from offset
 * 0, so the file offset is the in-mapping offset the layout accessors give);
 * the tap is a background thread of its own role (t), holding a once-opened
 * read-only descriptor of the lck file (the fd pins the original inode even if
 * the name is re-pointed) and journalling every change of the slots' file words
 * beside the ~500 ms identity check of the name against the pinned inode - the
 * parallel-copies swap detector. The tap's markers (slot 65535) carry the
 * payload in the txnid column and the site string; a pread error journals its
 * errno and keeps the tick, the fd is never re-opened.
 *
 * The file: append-only, never rewritten. The process opens its own
 * ".slot-journal.<pid>.<body>.log" exclusively (mdbx_tst_fopen_exclusive(),
 * the exclusive create the classic msvcrt's fopen() cannot express); a
 * name that already exists - a previous run's leftover, the pid reuse
 * included - is never touched, the body suffix just bumps to the next
 * free name. Each element is one fwrite of a
 * fully formatted line on the unbuffered stream - the write syscall itself - so the
 * line is in the kernel's page cache the moment the element's append returns: the
 * record survives SIGABRT and SIGKILL by construction - no dump pass, no in-death
 * handler (a SIGABRT handler cannot reliably format a record, and
 * std::set_terminate does not fire on the engine's assert->osal_panic->abort path).
 * This unit forks nothing; a forked process would name its own pid and create its
 * own file the same way. The cost is one formatted write syscall per element (the
 * choreography's loops slow accordingly, their rates are assertions-free) and the
 * stdio stream's short lock per line, which the owner's append scheme accepts in
 * exchange for the complete record.
 *
 * The clock and its drift: the stamps are the cycles of osal_cpu_cycles(); the
 * x86 TSC is not architecturally guaranteed to be synchronized across the
 * cores/packages, so cross-process comparisons are approximate. The header anchors
 * the counter against CLOCK_MONOTONIC with two back-to-back pairs taken at the
 * journal's birth, which the analysis uses to align the per-process files (the
 * anchor pairs also expose the counter's rate). A leg without a user-space counter
 * journals zeros - the all-zero stream is the documented "no hardware clock" shape.
 *
 * The seq column is the per-journal element ordinal (a fetch_add): the analysis
 * requires the set 1..max to be complete - a gap means a lost line, which the
 * one-shot failure report and the destructor's ADD_FAILURE() below turn into a red
 * run (tests/AGENTS.md: a unit does not pass with a lost record). The lines of
 * different threads may be locally transposed in the file (each line lands when its
 * writer reaches the stream), but every line's own [begin, end] window is exact and
 * each thread's subsequence is in order. The file is the unit's own record derived
 * from the registration's unit name, so it survives the run (tests/AGENTS.md: a log
 * is part of the evidence, not a database file) and the harness collects the
 * per-process files into the `cell-failure` artifact of a red cell. */

enum journal_event : uint8_t {
  je_begin,      /* a read transaction began: the slot's seize and bind bracketed by the call */
  je_begin_rw,   /* a write transaction began */
  je_clone,      /* the clone published its own slot */
  je_info,       /* the role's mdbx_txn_info() returned */
  je_list_enter, /* mdbx_reader_list() entered - the scan is in flight (the in-flight
                    marker: its end stamp is the enter stamp, the operation's own
                    bracket is the following list-exit row's [begin, end]) */
  je_list_exit,  /* mdbx_reader_list() returned; [begin, end] spans the whole call */
  je_abort,      /* the transaction aborted: the slot released */
  je_commit,     /* the write transaction committed */
  je_fail,       /* an engine call refused; the txnid column carries the rc. Every begin leg
                    carries two sites: "<leg>:begin-fail" (a counted failure) and
                    "<leg>:begin-problem" (the tolerated ro_seize() volatility transient,
                    issues https://github.com/Mithril-mine/libmdbx-devel/issues/1186 and
                    https://github.com/Mithril-mine/libmdbx-devel/issues/1238) */
  je_audit,      /* the audit's per-slot delta row: the raw slot state after the change */
  je_guard,      /* the lock region's wipe-guard changed - the wipe; txnid is the region's
                    value, retired the environment's adopted copy */
  je_form,       /* the hunted shape: a published pid with a raw zero txnid */
  je_engine,     /* the engine's own slot lifecycle, via the installed hook */
  je_summary,    /* the teardown's run counters; txnid commits, tid publications,
                    pid clones, used observations */
  je_tap,        /* the lck file-tap: a slot's file txnid word changed (role t,
                    the word in the txnid column), or a marker row (slot 65535) */
};

enum journal_role : uint8_t {
  jr_writer,
  jr_publisher,
  jr_cloner,
  jr_observer,
  jr_ledger,
  jr_audit,
  jr_engine,
  jr_tap /* the lck file-tap thread */
};

/* The single letters of the rows, in the events' and roles' enum order:
 * B begin, W begin-rw, C clone, I info, L list-enter, E list-exit, A abort, M commit,
 * X fail, D slot-audit, G wipe-guard, F form (role a) and the lck file-tap (role t),
 * N engine hook, S summary;
 * w writer, p publisher, c cloner, o observer, l ledger, a audit, e engine, t file-tap. */
static inline char journal_event_letter(journal_event e) {
  static const char letters[] = "BWCILEAMXDGFNSF";
  return letters[e];
}
static inline char journal_role_letter(journal_role r) {
  static const char letters[] = "wpcolaet";
  return letters[r];
}

constexpr uint16_t kSlotUnknown = 0xFFFF; /* the role events' slot: no slot number in the API */
constexpr unsigned kAuditSlotsCap = 64;   /* >= the unit's kMaxReaders, the raw snapshot's rows */
constexpr unsigned kAuditTickMs = 5;      /* the audit's cadence */
/* The lck file-tap (the file-vs-map discriminator's continuous leg): the covered
 * slots' count, the tick's cadence and the name-identity check's cadence */
constexpr unsigned kTapSlots = 8;        /* min(kMaxReaders, 8) */
constexpr unsigned kTapTickMs = 2;       /* the tap's pread cadence */
constexpr unsigned kTapInoCheckMs = 500; /* the tap's name-vs-fd inode check cadence */

/* The journal's own file name: derived from the registration's unit name (the
 * record-path derivation of tests/support/log-file.h++), with the pid and a
 * free-name body suffix - each process journals into its own file and never
 * touches an existing one (the parallel copies of a multi-copy audit run, which
 * share the working directory and the unit's name, neither collide on the file
 * nor overwrite each other's records; a restart with the pid reused lands on
 * the next free body). */
static std::string slot_journal_path(const unsigned body) {
  std::string name =
      unit_log_file::derive_record_name(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), ::testing::internal::GetArgvs());
  if (name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0)
    name.resize(name.size() - 4);
  return name + ".slot-journal." + std::to_string(mdbx_tst::process_id()) + "." + std::to_string(body) + ".log";
}

class slot_journal {
  static constexpr unsigned kLineCap = 384; /* the extended rows (the discriminator's four
                                             * extra columns) must fit whole */
  std::atomic<uint64_t> seq{0};
  std::atomic<uint64_t> engine_rows{0};
  const mdbx_pid_t self_pid;
  FILE *file = nullptr;
  std::string path;
  bool failed = false;
  bool reported = false;

  /* the one-shot failure report (the record contract of tests/AGENTS.md: a unit
   * does not pass with a lost record) */
  void latch(const char *what) {
    if (!reported) {
      fprintf(stderr, "slot_journal: %s `%s`: %s\n", what, path.c_str(), std::strerror(errno));
      fflush(stderr);
      reported = true;
    }
    failed = true;
  }

  /* The OS's monotonic clock of the header's anchors only: the elements
   * themselves are stamped by osal_cpu_cycles() alone (never the OS timer
   * ticks, per the owner's scheme). steady_clock is CLOCK_MONOTONIC on the
   * POSIX legs and the QPC on Windows - the anchor needs the OS clock's
   * identity, not its exact spelling. */
  static uint64_t mono_ns() {
    return uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }

  /* One element = one formatted line, handed to the kernel before the append
   * returns (the stream is unbuffered, so the fwrite is the write syscall
   * itself): the record survives SIGABRT and SIGKILL without any dump pass.
   * The stream's own short lock serializes the concurrent appends of the
   * roles/audit/engine-hook callers - a line is never torn. */
  void append_line(const uint64_t t0, const uint64_t t1, const journal_event event, const journal_role who,
                   const uint16_t slot, const uint64_t txnid, const uint64_t tid, const uint32_t pid,
                   const uint32_t used, const uint64_t retired, const char *site) noexcept {
    if (!file || failed)
      return;
    /* the producing thread's OS identity (osal_thread_self()), taken on the append:
     * the caller thread performed the operation, the engine hook's receiver included
     * (it runs synchronously in the engine's own thread) */
    const uint64_t thread_id = mdbx_tst_thread_self();
    char line[kLineCap];
    const int length =
        snprintf(line, sizeof(line),
                 "%" PRIu64 " %" PRIu64 " %" PRIu64 " %c%c %u 0x%016" PRIx64 " 0x%016" PRIx64 " %u %u 0x%016" PRIx64
                 " 0x%016" PRIx64 " %s\n",
                 seq.fetch_add(1, std::memory_order_relaxed) + 1, t0, t1, journal_event_letter(event),
                 journal_role_letter(who), unsigned(slot), txnid, tid, unsigned(pid), used, retired, thread_id, site);
    if (length <= 0 || unsigned(length) >= sizeof(line)) {
      latch("format error on");
      return;
    }
    if (fwrite(line, 1, unsigned(length), file) != unsigned(length))
      latch("write error on");
  }

public:
  slot_journal() : self_pid(mdbx_tst::process_id()) {
    /* the exclusive create: an existing file is never opened, let alone
     * rewritten - the body suffix bumps to the next free name */
    for (unsigned body = 0;; ++body) {
      path = slot_journal_path(body);
      file = mdbx_tst_fopen_exclusive(path.c_str());
      if (file)
        break;
      if (errno != EEXIST) {
        latch("cannot create");
        return;
      }
    }
    (void)setvbuf(file, nullptr, _IONBF, 0) /* each element is its own write syscall */;
    /* the header: the clock's identity and the cycles<->CLOCK_MONOTONIC anchor
     * pairs of the journal's birth (the CPU counter may drift between the
     * cores/packages - the pairs are what the analysis aligns the per-process
     * files over, and they expose the counter's rate) */
    const uint64_t cycles_a = mdbx_tst_cpu_cycles();
    const uint64_t mono_a = mono_ns();
    const uint64_t cycles_b = mdbx_tst_cpu_cycles();
    const uint64_t mono_b = mono_ns();
    fprintf(file,
            "# gh1048 slot journal v3: append-only, never rewritten; pid %d, audit tick %u ms, tap tick %u ms\n"
            "# clock: osal_cpu_cycles (the CPU's own counter, never the OS timer ticks; a zero stream = no counter)\n"
            "# anchor: cycles %" PRIu64 " = mono-ns %" PRIu64 "; cycles %" PRIu64 " = mono-ns %" PRIu64
            " (~%.3f cycles/ns)\n"
            "# columns: seq t0 t1 ev role slot txnid tid pid used retired tid_thread site\n"
            "# rows: B/W/C/I/L/E/A/M/X the roles' calls, D audit delta, G wipe-guard, F the hunted shape (role a) "
            "and the lck file-tap (role t), N engine hook, S summary; the `# leg:` line below names the "
            "instrument's leg (hooks-on/hooks-off, see tests/AGENTS.md)\n"
            "# the discriminator's one-shot F/a row (site audit:hunted-form-vs-file) appends four columns before "
            "site: file-txnid pread-errno ino-fd ino-name; the tap's marker rows carry slot 65535\n",
            int(self_pid), kAuditTickMs, kTapTickMs, cycles_a, mono_a, cycles_b, mono_b,
            (mono_b > mono_a && cycles_b > cycles_a) ? double(cycles_b - cycles_a) / double(mono_b - mono_a) : 0.0);
  }
  slot_journal(const slot_journal &) = delete;
  slot_journal &operator=(const slot_journal &) = delete;
  ~slot_journal() {
    if (file && fclose(file) != 0)
      latch("close error on");
    if (failed)
      ADD_FAILURE() << "slot_journal: the record was lost (" << path << ")";
  }

  /* The element's append: the begin stamp comes from the caller (captured
   * before the operation), the end stamp is taken here at the operation's
   * completion - the formatting and the write stay outside the window. */
  void push(const journal_event event, const journal_role who, const uint16_t slot, const uint64_t txnid,
            const uint64_t tid, const uint32_t pid, const uint32_t used, const uint64_t retired, const char *site,
            const uint64_t t0) noexcept {
    append_line(t0, mdbx_tst_cpu_cycles(), event, who, slot, txnid, tid, pid, used, retired, site);
  }
  /* the engine hook's rows: both stamps are the engine's own, captured around
   * the operation inside the engine (see mdbx_tst_journal_hook() in tests/api.h) */
  void push_engine(const uint16_t slot, const uint64_t txnid, const char *site, const uint64_t t0,
                   const uint64_t t1) noexcept {
    engine_rows.fetch_add(1, std::memory_order_relaxed);
    append_line(t0, t1, je_engine, jr_engine, slot, txnid, 0, uint32_t(self_pid), 0, 0, site);
  }
  /* The instrument-level leg marker: the engine's rows exist only where the
   * build carries the hooks (MDBX_DEBUG > 0 - the tier discipline of
   * `@anchor:tests-agents-md-slot-journal`, tests/AGENTS.md). The probe is
   * behavioral and race-free: the first read transaction's seize must land as
   * an engine row when the hooks are compiled in (the receiver runs
   * synchronously in the engine's own thread), and the call happens before
   * the event-producing threads exist. The line tells the journal's analysis
   * which leg this run was on. */
  void mark_engine_leg() noexcept {
    if (!file || failed)
      return;
    const uint64_t rows = engine_rows.load(std::memory_order_relaxed);
    fprintf(file, "# leg: %s (%" PRIu64 " engine rows)\n", rows ? "hooks-on" : "hooks-off", rows);
  }
  /* a role's bracket around an engine call: t0 is the pre-call stamp, the end
   * stamp lands here on the call's return */
  void role(const journal_event event, const journal_role who, const uint64_t txnid, const uint64_t t0,
            const char *site) noexcept {
    push(event, who, kSlotUnknown, txnid, 0, uint32_t(self_pid), 0, 0, site, t0);
  }
  /* the audit's row of a raw slot */
  void slot_row(const journal_event event, const MDBX_tst_reader_slot_t &row, const char *site,
                const uint64_t t0) noexcept {
    push(event, jr_audit, uint16_t(row.slot), row.txnid_raw, row.tid, row.pid, row.pages_used, row.pages_retired, site,
         t0);
  }
  /* the teardown's run counters, one element: txnid commits, tid publications,
   * pid clones, used observations */
  void summary(const uint64_t commits, const uint64_t publications, const uint64_t clones,
               const uint64_t observations) noexcept {
    const uint64_t now = mdbx_tst_cpu_cycles();
    append_line(now, now, je_summary, jr_writer, kSlotUnknown, commits, publications, uint32_t(self_pid),
                unsigned(clones), observations, "summary");
  }
  /* The file-tap's header line: the identity of the descriptor it pinned (st_ino of
   * the fd, on POSIX) - the base every later name-identity check compares against */
  void tap_header(const uint64_t ino_fd) noexcept {
    /* the record is lost: the one-shot latch has reported it, the destructor
     * will fail the unit - nothing to dereference here (the mingw-32
     * nightlies' SEGFAULT was exactly this call on a null stream, issue
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1336) */
    if (!file || failed)
      return;
    fprintf(file, "# tap: lck-fd st_ino %" PRIu64 "\n", ino_fd);
  }
  /* The file-tap's row of a changed file word: the word in the txnid column, the
   * tapping process in the pid column (the merged multi-copy analysis reads the
   * rows by role), zeros for the fields the file word alone does not carry */
  void tap_row(const uint16_t slot, const uint64_t file_txnid, const char *site, const uint64_t t0) noexcept {
    push(je_tap, jr_tap, slot, file_txnid, 0, uint32_t(self_pid), 0, 0, site, t0);
  }
  /* The file-tap's marker row (slot 65535): the payload (the errno, the swapped
   * name's ino) rides in the txnid column and the site string */
  void tap_marker(const uint64_t payload, const char *site, const uint64_t t0) noexcept {
    push(je_tap, jr_tap, kSlotUnknown, payload, 0, uint32_t(self_pid), 0, 0, site, t0);
  }
  /* The discriminator's one-shot row of the hunted shape (the extended set: the
   * four extra columns ride before the site, the site stays last). The base
   * columns carry the map's word (txnid), the catcher's process (pid) and thread
   * (tid_thread); the extra columns the file's word, the pread's errno and the
   * two identities of the lck file (the fd's and the by-name, st_ino on POSIX). */
  void form_vs_file(const uint16_t slot, const uint64_t map_txnid, const uint64_t file_txnid, const int pread_errno,
                    const uint64_t ino_fd, const uint64_t ino_name, const char *site, const uint64_t t0) noexcept {
    if (!file || failed)
      return;
    const uint64_t thread_id = mdbx_tst_thread_self();
    char line[kLineCap];
    const int length = snprintf(line, sizeof(line),
                                "%" PRIu64 " %" PRIu64 " %" PRIu64 " %c%c %u 0x%016" PRIx64 " 0 %u 0 0 0x%016" PRIx64
                                " 0x%016" PRIx64 " %d %" PRIu64 " %" PRIu64 " %s\n",
                                seq.fetch_add(1, std::memory_order_relaxed) + 1, t0, mdbx_tst_cpu_cycles(),
                                journal_event_letter(je_form), journal_role_letter(jr_audit), unsigned(slot), map_txnid,
                                uint32_t(self_pid), thread_id, file_txnid, pread_errno, ino_fd, ino_name, site);
    if (length <= 0 || unsigned(length) >= sizeof(line)) {
      latch("format error on");
      return;
    }
    if (fwrite(line, 1, unsigned(length), file) != unsigned(length))
      latch("write error on");
  }
};

/* the engine hook's receiver: installed before the threads
 * (mdbx_tst_journal_hook(engine_slot_event, &journal)) and uninstalled at the
 * teardown, so no engine event outlives the journal */
void engine_slot_event(void *ctx, const char *site, unsigned slot, uint64_t txnid, uint64_t t0, uint64_t t1) noexcept {
  static_cast<slot_journal *>(ctx)->push_engine(uint16_t(slot), txnid, site, t0, t1);
}

/* The file-vs-map discriminator of the hunted shape: the first catcher (the one-shot
 * guard of shared_state) opens the lck file fresh and preads the slot's txnid word,
 * journalling the extended form_vs_file row whatever the outcome - the errno and the
 * two identities tell what failed, the fields stay zeroed where nothing was read
 * (the evidence is never silently missing). The file offset is the in-mapping offset
 * (the lck mapping covers the file from offset 0, the osal_mmap() call of lck_setup()):
 * the rdt base (mdbx_tst_lck_offset_rdt()) plus the slot's stride
 * (mdbx_tst_reader_slot_stride()) and the txnid word's offset
 * (mdbx_tst_reader_slot_txnid_offset()). The fresh descriptor is closed before return. */
void form_vs_file_hunt(shared_state *st, slot_journal *jr, const unsigned slot, const uint64_t map_txnid,
                       const uint64_t t0) noexcept {
  bool expect_false = false;
  if (!st->form_hunted.compare_exchange_strong(expect_false, true, std::memory_order_relaxed))
    return /* the first catcher does the work, the later catches only journal the form */;
  const size_t word_offset =
      mdbx_tst_lck_offset_rdt() + size_t(slot) * mdbx_tst_reader_slot_stride() + mdbx_tst_reader_slot_txnid_offset();
  int err = 0;
  uint64_t file_txnid = 0, ino_fd = 0, ino_name = 0;
  mdbx_filehandle_t fd;
  int rc = mdbx_tst_file_open_readonly(st->env, st->lck_path.c_str(), &fd);
  if (rc == MDBX_SUCCESS) {
    rc = mdbx_tst_file_pread(fd, word_offset, &file_txnid, sizeof(file_txnid));
    if (rc == MDBX_SUCCESS) {
      uint64_t dev_fd = 0, dev_name = 0;
      rc = mdbx_tst_file_id_by_fd(fd, &dev_fd, &ino_fd);
      if (rc == MDBX_SUCCESS)
        rc = mdbx_tst_file_id_by_path(st->lck_path.c_str(), &dev_name, &ino_name);
    }
    mdbx_tst_file_close(fd);
  }
  if (rc != MDBX_SUCCESS)
    err = rc;
  jr->form_vs_file(uint16_t(slot), map_txnid, file_txnid, err, ino_fd, ino_name, "audit:hunted-form-vs-file", t0);
}

/* The lck file-tap thread: the one-shot open of the lock file by name (the fd pins
 * the original inode even if the name is re-pointed - no reopen ever), then a ~2 ms
 * tick of one pread of the block covering the txnid words of the slots 0..kTapSlots-1,
 * a row (je_tap, role t) per slot whose file word changed from the previous tick, and
 * the ~500 ms identity check of the name against the pinned inode - the parallel
 * copies' swap detector. A pread error journals its errno and keeps the tick; the
 * name-identity failure journals its errno the same way. The thread must be joined
 * before the environment closes (the thread_releaser covers it). */
void file_tap_loop(shared_state *st, slot_journal *jr) {
  const size_t word_offset = mdbx_tst_lck_offset_rdt() + mdbx_tst_reader_slot_txnid_offset();
  const size_t stride = mdbx_tst_reader_slot_stride();
  /* the block's byte span: the txnid words sit stride bytes apart, one pread covers
   * the whole span and the words are extracted at their offsets (memcpy - the span
   * is not a word array, the slot stride is the runtime layout fact) */
  const size_t block_bytes = (kTapSlots - 1) * stride + sizeof(uint64_t);
  std::vector<uint8_t> block(block_bytes);
  uint64_t prev[kTapSlots] = {};
  bool have_prev[kTapSlots] = {};
  mdbx_filehandle_t fd;
  int rc = mdbx_tst_file_open_readonly(st->env, st->lck_path.c_str(), &fd);
  if (rc != MDBX_SUCCESS) {
    jr->tap_marker((uint64_t)rc, "tap:open-failed", mdbx_tst_cpu_cycles());
    return /* the tap is diagnostics: its absence is journalled, the run carries on */;
  }
  uint64_t fd_dev = 0, fd_ino = 0;
  rc = mdbx_tst_file_id_by_fd(fd, &fd_dev, &fd_ino);
  if (rc == MDBX_SUCCESS)
    jr->tap_header(fd_ino);
  unsigned ino_ms_since = kTapInoCheckMs /* the first check lands on the first tick */;
  while (!st->stop.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kTapTickMs));
    if (st->stop.load(std::memory_order_relaxed))
      break;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    rc = mdbx_tst_file_pread(fd, word_offset, block.data(), block_bytes);
    if (rc != MDBX_SUCCESS) {
      /* the anomaly's own shape is the evidence: journal the errno, keep the tick,
       * never re-open the descriptor */
      char site[32];
      snprintf(site, sizeof(site), "tap:pread-error:%d", rc);
      jr->tap_marker(0, site, t0);
    } else {
      for (unsigned s = 0; s < kTapSlots; ++s) {
        uint64_t word;
        memcpy(&word, block.data() + s * stride, sizeof(word));
        if (have_prev[s] && word != prev[s])
          jr->tap_row(uint16_t(s), word, "tap:file-word", t0);
        prev[s] = word;
        have_prev[s] = true;
      }
      ino_ms_since += kTapTickMs;
      if (ino_ms_since >= kTapInoCheckMs) {
        ino_ms_since = 0;
        uint64_t name_dev = 0, name_ino = 0;
        const int id_rc = mdbx_tst_file_id_by_path(st->lck_path.c_str(), &name_dev, &name_ino);
        if (id_rc != MDBX_SUCCESS) {
          char site[32];
          snprintf(site, sizeof(site), "tap:name-id-failed:%d", id_rc);
          jr->tap_marker(0, site, t0);
        } else if (name_dev != fd_dev || name_ino != fd_ino) {
          char site[64];
          snprintf(site, sizeof(site), "lck-name-swapped:%" PRIu64, name_ino);
          jr->tap_marker(0, site, t0);
        }
      }
    }
  }
  mdbx_tst_file_close(fd);
}

/* The audit thread: the guardless raw snapshots of the reader table and of the wipe-guard
 * pair, the per-slot delta rows, the hunted form's detection. The scan holds no engine
 * lock and can neither panic nor block the choreography; the thread must be joined
 * before the environment closes (the thread_releaser covers it). No dump exists in the
 * append-only scheme: every row is in the file the moment its append returns. */
void audit_loop(shared_state *st, slot_journal *jr) {
  MDBX_tst_reader_slot_t rows[kAuditSlotsCap];
  MDBX_tst_reader_slot_t prev[kAuditSlotsCap];
  bool have_prev[kAuditSlotsCap] = {};
  uint64_t prev_region = 0;
  bool have_region = false;
  while (!st->stop.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kAuditTickMs));
    if (st->stop.load(std::memory_order_relaxed))
      break;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    uint64_t region = 0, env_copy = 0;
    int rc = mdbx_tst_lck_wipe_guards(st->env, &region, &env_copy);
    if (rc != MDBX_SUCCESS) {
      jr->role(je_fail, jr_audit, (uint64_t)rc, t0, "audit:guard-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
      continue;
    }
    if (!have_region || region != prev_region) {
      /* a second initialization of the lock region - the wipe itself - in this window */
      jr->push(je_guard, jr_audit, kSlotUnknown, region, 0, 0, 0, env_copy, "audit:wipe-guard", t0);
    }
    prev_region = region;
    have_region = true;
    size_t filled = 0;
    rc = mdbx_tst_reader_slots(st->env, rows, kAuditSlotsCap, &filled);
    if (rc != MDBX_SUCCESS) {
      jr->role(je_fail, jr_audit, (uint64_t)rc, t0, "audit:snapshot-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
      continue;
    }
    for (size_t r = 0; r < filled; ++r) {
      const MDBX_tst_reader_slot_t &row = rows[r];
      const bool changed = !have_prev[row.slot] || prev[row.slot].pid != row.pid || prev[row.slot].tid != row.tid ||
                           prev[row.slot].txnid_raw != row.txnid_raw || prev[row.slot].pages_used != row.pages_used ||
                           prev[row.slot].pages_retired != row.pages_retired;
      if (row.pid != 0 && row.txnid_raw == 0) {
        /* the hunted shape, journalled every tick it persists (the resample evidence:
         * a raw zero with a published pid is not a transient); the one-shot
         * discriminator runs beside the first catch (the file-vs-map verdict) */
        jr->slot_row(je_form, row, "audit:hunted-form", t0);
        form_vs_file_hunt(st, jr, row.slot, row.txnid_raw, t0);
      } else if (changed) {
        jr->slot_row(je_audit, row, "audit:delta", t0);
      }
      prev[row.slot] = row;
      have_prev[row.slot] = true;
    }
  }
}

/* The reader_list callback's context: the ledger pass over all rows, and the round-trip pass
 * against the observer's own live snapshot when it is active. */
struct observe_ctx_t {
  shared_state *st;
  bool roundtrip;
  uint64_t own_txnid;
  uint64_t own_used;
  int own_rows;
  int own_rows_ok;
};

int observe_row(void *ctx, int num, int slot, mdbx_pid_t pid, mdbx_tid_t thread, uint64_t txnid, uint64_t lag,
                size_t bytes_used, size_t bytes_retained) noexcept {
  observe_ctx_t *const c = static_cast<observe_ctx_t *>(ctx);
  shared_state *const st = c->st;
  (void)num;
  (void)slot;
  (void)pid;
  (void)thread;
  (void)lag;
  (void)bytes_retained;
  if (txnid == 0)
    return MDBX_SUCCESS /* a free/reset slot, the txnid is hidden */;
  st->checked_pairs.fetch_add(1, std::memory_order_relaxed);
  uint64_t expected = 0;
  const int verdict = st->ledger.check(txnid, bytes_used, &expected);
  if (verdict != 0)
    st->fail((unsigned)verdict, txnid, expected, bytes_used);
  if (c->roundtrip && txnid == c->own_txnid) {
    c->own_rows += 1;
    if (bytes_used == c->own_used)
      c->own_rows_ok += 1;
    else
      st->fail(3u, txnid, c->own_used, bytes_used);
  }
  return MDBX_SUCCESS;
}

/* One quiet read transaction: its own snapshot's (txnid, used bytes) for the ledger. */
void record_ro_snapshot(shared_state *st, slot_journal *jr) {
  MDBX_txn *txn = nullptr;
  /* the begin leg's tolerance of the begin-time MDBX_PROBLEM transients (see
   * kBeginProblemBudget, issue https://github.com/Mithril-mine/libmdbx-devel/issues/1238):
   * this leg is a single begin per call, not a loop, so the budget is spent within the
   * call - consecutive give-ups are retried here until kBeginProblemBudget is reached,
   * any success ends the call and the next call starts with the fresh budget; the next
   * give-up, or a non-PROBLEM error, takes the old counted-failure path */
  uint64_t t0 = 0;
  for (unsigned begin_problem_streak = 0;;) {
    t0 = mdbx_tst_cpu_cycles();
    const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc == MDBX_SUCCESS)
      break;
    if (rc == MDBX_PROBLEM && begin_problem_streak < kBeginProblemBudget) {
      jr->role(je_fail, jr_ledger, (uint64_t)rc, t0, "ledger:begin-problem");
      st->ledger_begin_bailouts.fetch_add(1, std::memory_order_relaxed);
      begin_problem_streak += 1;
      std::this_thread::yield();
      continue;
    }
    jr->role(je_fail, jr_ledger, (uint64_t)rc, t0, "ledger:begin-fail");
    st->fail(0u, 0, 0, (uint64_t)rc);
    return;
  }
  const uint64_t id = mdbx_txn_id(txn);
  jr->role(je_begin, jr_ledger, id, t0, "ledger:begin");
  MDBX_txn_info info{};
  const uint64_t t1 = mdbx_tst_cpu_cycles();
  const int info_rc = mdbx_txn_info(txn, &info, false);
  jr->role(je_info, jr_ledger, id, t1, "ledger:info");
  if (info_rc == MDBX_SUCCESS)
    st->ledger.record(info.txn_id, info.txn_space_used);
  else
    st->fail(0u, 0, 0, (uint64_t)info_rc);
  const uint64_t t2 = mdbx_tst_cpu_cycles();
  mdbx_txn_abort(txn);
  jr->role(je_abort, jr_ledger, id, t2, "ledger:abort");
}

void publisher_loop(shared_state *st, slot_journal *jr) {
  /* the consecutive-tolerance counter of the begin-time MDBX_PROBLEM transients, reset by
   * every successful begin (see kBeginProblemBudget for the bound and its rationale) */
  unsigned begin_problem_streak = 0;
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      if (rc == MDBX_PROBLEM && begin_problem_streak < kBeginProblemBudget) {
        /* the begin path's churn/coherency backpressure valves (see kBeginProblemBudget):
         * the engine's own volatility budget spent under this unit's commit storm - a
         * tolerated transient, counted and journalled, never a failure (issue
         * https://github.com/Mithril-mine/libmdbx-devel/issues/1238) */
        jr->role(je_fail, jr_publisher, (uint64_t)rc, t0, "publisher:begin-problem");
        st->publisher_begin_bailouts.fetch_add(1, std::memory_order_relaxed);
        begin_problem_streak += 1;
        std::this_thread::yield();
        continue;
      }
      jr->role(je_fail, jr_publisher, (uint64_t)rc, t0, "publisher:begin-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    begin_problem_streak = 0;
    const uint64_t id = mdbx_txn_id(txn);
    jr->role(je_begin, jr_publisher, id, t0, "publisher:begin");
    st->publications.fetch_add(1, std::memory_order_relaxed);
    const uint64_t t1 = mdbx_tst_cpu_cycles();
    mdbx_txn_abort(txn);
    jr->role(je_abort, jr_publisher, id, t1, "publisher:abort");
  }
}

void clone_loop(shared_state *st, slot_journal *jr) {
  /* the consecutive-tolerance counter of the begin-time MDBX_PROBLEM transients, reset by
   * every successful begin (see kBeginProblemBudget for the bound and its rationale) */
  unsigned begin_problem_streak = 0;
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *origin = nullptr;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &origin);
    if (rc != MDBX_SUCCESS) {
      if (rc == MDBX_PROBLEM && begin_problem_streak < kBeginProblemBudget) {
        /* the begin path's churn/coherency backpressure valves (see
         * kBeginProblemBudget): the engine's own volatility budget spent under this
         * unit's commit storm - a tolerated transient, the begin-path sibling of the clone
         * bailout below; counted and journalled, never a failure (issue
         * https://github.com/Mithril-mine/libmdbx-devel/issues/1186) */
        jr->role(je_fail, jr_cloner, (uint64_t)rc, t0, "cloner:begin-problem");
        st->begin_bailouts.fetch_add(1, std::memory_order_relaxed);
        begin_problem_streak += 1;
        std::this_thread::yield();
        continue;
      }
      jr->role(je_fail, jr_cloner, (uint64_t)rc, t0, "cloner:begin-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    begin_problem_streak = 0;
    const uint64_t origin_id = mdbx_txn_id(origin);
    jr->role(je_begin, jr_cloner, origin_id, t0, "cloner:begin");
    MDBX_txn *clone = nullptr;
    const uint64_t t1 = mdbx_tst_cpu_cycles();
    rc = mdbx_txn_clone(origin, &clone, nullptr);
    if (rc == MDBX_SUCCESS && clone) {
      const uint64_t clone_id = mdbx_txn_id(clone);
      jr->role(je_clone, jr_cloner, clone_id, t1, "cloner:clone");
      st->clones.fetch_add(1, std::memory_order_relaxed);
      const uint64_t t2 = mdbx_tst_cpu_cycles();
      mdbx_txn_abort(clone);
      jr->role(je_abort, jr_cloner, clone_id, t2, "cloner:clone-abort");
    } else if (rc == MDBX_OUSTED || rc == MDBX_MVCC_RETARDED) {
      /* a legit outcome under the churn: the origin's snapshot aged out mid-clone, and the
       * doomed source (issue #1106) is refused before any publication */
      jr->role(je_fail, jr_cloner, (uint64_t)rc, t1, "cloner:clone-bailout");
      st->clone_bailouts.fetch_add(1, std::memory_order_relaxed);
    } else {
      jr->role(je_fail, jr_cloner, (uint64_t)rc, t1, "cloner:clone-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
    }
    const uint64_t t3 = mdbx_tst_cpu_cycles();
    mdbx_txn_abort(origin);
    jr->role(je_abort, jr_cloner, origin_id, t3, "cloner:abort");
  }
}

void observer_loop(shared_state *st, slot_journal *jr) {
  /* the consecutive-tolerance counter of the begin-time MDBX_PROBLEM transients, reset by
   * every successful begin (see kBeginProblemBudget for the bound and its rationale) */
  unsigned begin_problem_streak = 0;
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      if (rc == MDBX_PROBLEM && begin_problem_streak < kBeginProblemBudget) {
        /* the begin path's churn/coherency backpressure valves (see kBeginProblemBudget):
         * the engine's own volatility budget spent under this unit's commit storm - a
         * tolerated transient, counted and journalled, never a failure (issue
         * https://github.com/Mithril-mine/libmdbx-devel/issues/1238) */
        jr->role(je_fail, jr_observer, (uint64_t)rc, t0, "observer:begin-problem");
        st->observer_begin_bailouts.fetch_add(1, std::memory_order_relaxed);
        begin_problem_streak += 1;
        std::this_thread::yield();
        continue;
      }
      jr->role(je_fail, jr_observer, (uint64_t)rc, t0, "observer:begin-fail");
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    begin_problem_streak = 0;
    const uint64_t id = mdbx_txn_id(txn);
    jr->role(je_begin, jr_observer, id, t0, "observer:begin");
    MDBX_txn_info info{};
    const uint64_t t1 = mdbx_tst_cpu_cycles();
    rc = mdbx_txn_info(txn, &info, false);
    jr->role(je_info, jr_observer, id, t1, "observer:info");
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      const uint64_t t2 = mdbx_tst_cpu_cycles();
      mdbx_txn_abort(txn);
      jr->role(je_abort, jr_observer, id, t2, "observer:abort");
      continue;
    }
    observe_ctx_t ctx = {st, true, info.txn_id, info.txn_space_used, 0, 0};
    /* the scan's bracket: the enter row is the in-flight marker (its end stamp is
     * the pre-call stamp), the exit row carries the whole call's [begin, end] -
     * a death inside mdbx_reader_list() leaves the marker without the exit row */
    const uint64_t t2 = mdbx_tst_cpu_cycles();
    jr->role(je_list_enter, jr_observer, id, t2, "observer:list-enter");
    rc = mdbx_reader_list(st->env, observe_row, &ctx);
    jr->role(je_list_exit, jr_observer, id, t2, "observer:list-exit");
    if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE)
      st->fail(0u, 0, 0, (uint64_t)rc);
    if (ctx.own_rows == 0)
      st->fail(4u, info.txn_id, info.txn_space_used, 0);
    const uint64_t t3 = mdbx_tst_cpu_cycles();
    mdbx_txn_abort(txn);
    jr->role(je_abort, jr_observer, id, t3, "observer:abort");
    st->observations.fetch_add(1, std::memory_order_relaxed);
  }
}

} /* namespace */

TEST(reader_slot_producer_fence_gh1048, reader_list_pairs_stay_coherent) {
  /* the per-process instance of the db path: the concurrent copies neither collide on the
   * path nor share the reader table (issue #1106) */
  isolated_db_guard guard(kDbPath);
  MDBX_TST_TIMEOUT_SKIP();
  /* the jitter leg widens the marker-to-data windows where the build carries it */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);
  /* the writer's growth keeps the GC in its reserve loop: the engine's NOTICE records route
   * into the unit's record file, not the captured stdout */
  unit_engine_logger engine_log;
  /* the diagnostics counter of the skipped recycle-composite rows: its growth over
   * the run is held within the calibrated budget (see the check at the end) */
  const uint64_t zeroed_rows_before = mdbx_tst_reader_list_zeroed_rows();

  mdbx::env_managed env(
      guard.path(),
      mdbx::env_managed::create_parameters().set_file_mode_bits(0644).set_geometry(
          mdbx::env::geometry().set_size_upper(kSizeUpperBytes)),
      mdbx::operate_parameters().write_file_io().whole_fragile().no_sticky_threads().set_max_readers(kMaxReaders),
      false);

  shared_state st;
  st.env = env.handle();
  /* the lock file's path of this instance: the discriminator and the file-tap open
   * it fresh by name (the "-lck" suffix of the NOSUBDIR open) */
  st.lck_path = guard.path() + "-lck";
  /* the slot-owner journal: the roles, the audit thread and the engine's own
   * hook append into it (declared before the threads, whose lifetime the
   * releaser below bounds); the install precedes every environment operation,
   * so the engine events of the setup transactions land too */
  slot_journal journal;
  mdbx_tst_journal_hook(engine_slot_event, &journal);
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &st.dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }
  /* the ledger base: any slot txnid of the run is this snapshot or a later one;
   * its seize also serves the leg marker's probe - the journal now knows whether
   * the engine's hooks are compiled in (the hooks-on leg) or not (hooks-off,
   * the graceful degradation) */
  record_ro_snapshot(&st, &journal);
  journal.mark_engine_leg();

  std::thread threads[5] = {std::thread(publisher_loop, &st, &journal), std::thread(clone_loop, &st, &journal),
                            std::thread(observer_loop, &st, &journal), std::thread(file_tap_loop, &st, &journal),
                            std::thread(audit_loop, &st, &journal)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  uint8_t value[kValueSize];
  std::memset(value, 'x', sizeof(value));
  for (uint64_t n = 0; std::chrono::steady_clock::now() < deadline; ++n) {
    MDBX_txn *txn = nullptr;
    const uint64_t t0 = mdbx_tst_cpu_cycles();
    int rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "mdbx_txn_begin(rw) " << mdbx_strerror(rc);
      break;
    }
    const uint64_t txn_id = mdbx_txn_id(txn);
    journal.role(je_begin_rw, jr_writer, txn_id, t0, "writer:begin-rw");
    uint8_t key[8];
    for (int i = 0; i < 8; ++i)
      key[i] = (uint8_t)(n >> (56 - i * 8));
    MDBX_val k = {key, sizeof(key)}, v = {value, sizeof(value)};
    rc = mdbx_put(txn, st.dbi, &k, &v, MDBX_UPSERT);
    const uint64_t t1 = mdbx_tst_cpu_cycles();
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc == MDBX_MAP_FULL) {
      journal.role(je_fail, jr_writer, (uint64_t)rc, t1, "writer:map-full");
      /* the geometry upper reached on a leg faster or longer-budgeted than the reference one:
       * the growth stops, the budget ends gracefully - the pair property held all the way
       * (failures 0) and the run's non-emptiness is asserted below */
      break;
    }
    if (rc != MDBX_SUCCESS) {
      journal.role(je_fail, jr_writer, (uint64_t)rc, t1, "writer:fail");
      ADD_FAILURE() << "the writer loop " << mdbx_strerror(rc);
      break;
    }
    journal.role(je_commit, jr_writer, txn_id, t1, "writer:commit");
    /* the known state of the just-committed snapshot, before the next commit moves the head */
    record_ro_snapshot(&st, &journal);
    st.commits.fetch_add(1, std::memory_order_relaxed);
  }

  st.stop.store(true, std::memory_order_relaxed);
  releaser.release_and_join();

  /* the teardown: the run counters land as the summary element (the audit thread
   * is joined, the appends have their single writer back), then the engine hook
   * is uninstalled before the journal dies - the env's own close below must not
   * report into a dead receiver */
  journal.summary(st.commits.load(), st.publications.load(), st.clones.load(), st.observations.load());
  mdbx_tst_journal_hook(nullptr, nullptr);

  std::cout << "[ gh1048 ] commits " << st.commits.load() << ", publications " << st.publications.load() << ", clones "
            << st.clones.load() << " (bailouts " << st.clone_bailouts.load() << ", begin-problems "
            << st.begin_bailouts.load() << "), observations " << st.observations.load() << ", checked pairs "
            << st.checked_pairs.load() << ", publisher-begin-problems " << st.publisher_begin_bailouts.load()
            << ", observer-begin-problems " << st.observer_begin_bailouts.load() << ", ledger-begin-problems "
            << st.ledger_begin_bailouts.load() << ", failures " << st.failures.load() << " (engine "
            << st.kind_counts[0].load() << ", ledger " << st.kind_counts[1].load() << ", unknown-old "
            << st.kind_counts[2].load() << ", roundtrip " << st.kind_counts[3].load() << ", own-row "
            << st.kind_counts[4].load() << ")" << std::endl;
  EXPECT_GT(st.commits.load(), 0u) << "the writer must actually run";
  EXPECT_GT(st.publications.load(), 0u) << "the plain publisher must actually run";
  EXPECT_GT(st.clones.load(), 0u) << "the clone publisher must actually run";
  EXPECT_GT(st.observations.load(), 0u) << "the observer must actually run";
  EXPECT_GT(st.checked_pairs.load(), 0u) << "the observer must actually see reader slots";
  /* The diagnostics counter of the skipped recycle-composite rows (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1106). Coverage honesty: the
   * counter lives only in the probe-bus registry, i.e. the MDBX_PROBES builds - outside
   * them the hook returns zero and the check is trivially true; the pin is active in
   * the dedicated scheduled probes cell (linux-gcc-ubuntu-latest-debug-probes-cxx-on,
   * tests/ci/config.json) and in the local -DMDBX_PROBES=ON builds (the t_details-probes
   * units are the same-gated neighbors).
   *
   * The check is one calibrated budget on every shape, no platform classifier: the
   * composite's rate follows the memory model and the read width, not a platform class.
   * On TSO x86-64 none was observed over the audited ~400K observations; on the weakly
   * ordered arm64 the tight-span composite is expressible too (1.2%: 3 of 258 checked
   * pairs in the CI cell, run 51455121057, job 159006911041, 2026-12-22); the 32-bit
   * split-ladder sits at 1.5-2% (the ladder's jitter stretches the revalidation span).
   * The budget is the gross-amplification detector (4x the run's budget, ~4.6x the
   * historical defect's peak rate ~0.87 rows/s), not a zero-check - the natural-rate
   * detection stays on the ledger verdicts, the own-row accounting and the round-trip
   * pass. The counter is monotonic, the unsigned delta cannot underflow. */
  const uint64_t zeroed_rows_after = mdbx_tst_reader_list_zeroed_rows();
  EXPECT_LT(zeroed_rows_after - zeroed_rows_before, mdbx_tst_scaled_wait_seconds(kBudgetSeconds) * 4)
      << "the reader list skipped zeroed-data rows over this run beyond the budget: a "
         "gross-amplification signal";
  EXPECT_EQ(st.failures.load(), 0u) << "first failure (of " << st.failures.load() << "): kind " << st.note.kind.load()
                                    << ", txnid " << st.note.txnid.load() << ", expected used "
                                    << st.note.expected.load() << ", got " << st.note.got.load();
}

/* The lost-record contract of the journal itself (the record contract of
 * tests/AGENTS.md: a unit does not pass with a lost record): a refusal of
 * the journal file's creation is reported once by the one-shot latch and
 * turns into the destructor's ADD_FAILURE - never into a dereference of
 * the absent stream (the mingw-32 nightlies' SEGFAULT was exactly the
 * file-tap's header on the null stream, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1336). The
 * injection is the journal's own naming input: the registration export is
 * pointed at a name inside a non-existent directory, so the exclusive
 * create refuses with ENOENT - not EEXIST, no body-suffix bumping, the
 * latch fires at once - and every append/mark/tap path of the lost
 * journal is a no-op. The export is restored on every exit path; the
 * failed journal creates no file, so nothing is left to clean up. */
TEST(reader_slot_producer_fence_gh1048, journal_lost_record_reported_never_dereferenced) {
  const env_var_guard unit_name_guard(unit_log_file::kUnitNameEnv);
  mdbx_tst_setenv(unit_log_file::kUnitNameEnv, "gh1048-slot-journal-lost-record/nodir");
  EXPECT_NONFATAL_FAILURE(
      {
        slot_journal journal;
        /* every path of the lost journal: a role's row, the leg marker,
         * the file-tap's header (the SEGFAULT shape), the teardown's
         * summary - all no-ops on the absent stream, one failure total */
        journal.role(je_begin, jr_writer, 0, 0, "lost-record:role");
        journal.mark_engine_leg();
        journal.tap_header(42);
        journal.summary(0, 0, 0, 0);
      },
      "the record was lost");
}
