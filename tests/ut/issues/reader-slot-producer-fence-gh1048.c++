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
#include "../../support/env-guard.h++" /* the debug_flags_guard of the jitter leg */
#include "../../support/isolated-db-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>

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
// `@anchor:reader-slot-double-read-validation-fence` (docs/engineering/libmdbx-invariants.md)
// that no consumer-side anchor can close, is unobservable; no explicit fence, on TSO a
// release-store is a plain mov. The unpublish protocol of the ending transaction's slot
// (ro_slot_clean() of src/txn-ro.c and the defensive bailout of mdbx_txn_clone(),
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
// `@anchor:zero-used-never-held-with-valid-txnid` (docs/engineering/libmdbx-invariants.md)
// walks every write path. A (valid txnid, zeroed used) row a reader assembles is the
// cross-instant composite of a stretched revalidation span, not a slot state;
// mdbx_reader_list() skips such rows and counts them (the diagnostics counter exposed by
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
// The slot-owner journal (the same issue's next-level instrument): the CI cells still
// see the wipe-guard panic fire - the "published pid with a raw zero txnid" shape no
// engine path produces - and the panic's message names the slot and the pid but not
// the slot's recent history. The journal (see slot_journal below the shared state)
// brackets every choreography engine call with a role event carrying the transaction's
// txnid, and an audit thread snapshots the raw reader table and the lock region's
// wipe-guard pair through the guardless testing-API instruments
// (mdbx_tst_reader_slots()/mdbx_tst_lck_wipe_guards()) - the per-slot delta rows join
// slot<->txnid, a wipe-guard change marks the second initialization itself, and the
// hunted shape is journalled the tick it appears. The ring's newest window is dumped
// in place into the unit's own per-copy ".slot-journal.<pid>.<body>.log" every ~20 ms
// (immediately on the wipe and the first form tick), so the record survives the abort,
// the parallel copies of an audit run do not overwrite each other's snapshots, and the
// harness collects the files into the red cell's artifacts.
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
 * below the recorded maximum), 3 a round-trip mismatch, 4 the observer's own row missed. */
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
  ledger_t ledger;
  first_note_t note;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> failures{0};
  std::atomic<uint64_t> kind_counts[5]{};
  std::atomic<uint64_t> commits{0};
  std::atomic<uint64_t> publications{0};
  std::atomic<uint64_t> clones{0};
  std::atomic<uint64_t> clone_bailouts{0};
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
 * the next-level instrument of the CI-abort investigation: the wipe-guard panic of
 * mdbx_reader_list() names the suffering slot and its pid, but not the slot's recent
 * history - who owned it last, in which phase the slot was between, and whether the
 * lock region was re-initialized under the run. This journal answers exactly that.
 *
 * The unit side cannot observe the engine's slot transitions from inside (no engine
 * instrumentation, mvcc_bind_slot() is not a place a test touches), so the journal
 * brackets the choreography's engine calls: after every mdbx_txn_begin/abort/clone/
 * info/reader_list/commit the role pushes an event carrying its transaction's txnid
 * (mdbx_txn_id(), a plain field read). The public API exposes no reader-slot number,
 * so the role events carry the txnid only (slot == kSlotUnknown) and the correlation
 * slot<->txnid is the job of the audit thread below, which snapshots the raw reader
 * table through mdbx_tst_reader_slots() - the guardless testing-API instrument - and
 * journals every slot's state change as a row with the full raw shape (pid, tid, the
 * raw txnid word, used, retired). The same scan watches the lock region's wipe-guard
 * pair (mdbx_tst_lck_wipe_guards()): a change of the region's value is the second
 * initialization itself - the wipe - journalled with both values. The hunted shape
 * (a published pid with a raw zero txnid) is journalled every tick it persists and
 * triggers an immediate dump.
 *
 * The dump: a text snapshot of the ring's newest window, rewritten in place into one
 * file every ~20 ms (and immediately on the wipe and the first form tick) - the
 * mechanism chosen over any in-death handler (a SIGABRT handler cannot reliably
 * format the record, and std::set_terminate does not fire on the engine's
 * assert->osal_panic->abort path; a periodic dump also survives a SIGKILL, e.g. the
 * timeout harness's kill). The file is the unit's own `.slot-journal.log` derived
 * from the registration's unit name, so it survives the run (tests/AGENTS.md: a log
 * is part of the evidence, not a database file) and the harness collects it into the
 * `cell-failure` artifact of a red cell.
 *
 * The append is a lock-free MPSC ticket: one fetch_add + the payload stores + one
 * release store per event, no syscalls, no blocking - a mutex here would inject
 * futex wakeups and dump-thread serialization into exactly the choreography timing
 * the investigation measures. A preempted writer whose ring position is reused (a
 * stall across a full wrap) cannot produce a misleading row: the checksum is
 * computed from the append's arguments, stored before the seq, and the dump
 * validates both the seq against the expected ticket and the checksum against the
 * stored payload - an inconsistent (torn or mixed) row is skipped and counted.
 * The engine is untouched; the choreography's per-call cost is one field read and
 * one ring append.
 *
 * The writer tickets (the third instrument, engine-side): the journal above sees
 * the choreography and the raw slot shapes, but not the writes themselves - which
 * write, of what value, touched the suffering slot's txnid word last. The engine's
 * dev-only ring (MDBX_PROBES builds, `@anchor:wideword-writer-tickets` of
 * src/logging_and_debug.h) records exactly that: every write to a reader-slot's
 * txnid word through the engine's safe64_tst_* forms appends {the word's address,
 * the written value, the monotonic ms, the kind}, and mdbx_tst_wide_word_tickets()
 * fetches the newest-first window. The audit reads the global last ticket every
 * tick, and at a form tick joins the window with the form slot's raw word address
 * (MDBX_tst_reader_slot_t::txnid_word_addr) into a verdict row (T): 0 no ticket for
 * the word in the window, 1 the engine's newest write to the word is the unpublish
 * marker while the word reads zero - the zeroing writer is proven to be outside the
 * engine, 3 the word holds its newest engine write's value - the shape was a
 * transient of the choreography, 4 the marker is the engine's newest write but the
 * word moved on to a real value, 5 a publication is the engine's newest write while
 * the word reads zero - the word was zeroed after the publication, again from
 * outside. Every dump carries the tickets' newest window, so the fire's own
 * fine-grained word history survives the abort. Outside the MDBX_PROBES builds the
 * ring does not exist: no T rows and an empty tickets window in every dump.
 *
 * The inode control (the fourth instrument, the file-level twin of the wipe-guard):
 * the audit latches the lock file's identity (dev+ino, mdbx_tst_lck_fileid() of the
 * environment's lck fd) at its start and compares it every tick - a divergence is
 * the file being replaced or re-opened under the run, journalled (N) and dumped at
 * once. One fstat per tick. */

enum journal_event : uint8_t {
  je_begin,      /* a read transaction began: the slot's seize and bind bracketed by the call */
  je_begin_rw,   /* a write transaction began */
  je_clone,      /* the clone published its own slot */
  je_info,       /* the role's mdbx_txn_info() returned */
  je_list_enter, /* mdbx_reader_list() entered - the scan is in flight */
  je_list_exit,  /* mdbx_reader_list() returned */
  je_abort,      /* the transaction aborted: the slot released */
  je_commit,     /* the write transaction committed */
  je_fail,       /* an engine call refused; the txnid column carries the rc */
  je_audit,      /* the audit's per-slot delta row: the raw slot state after the change */
  je_guard,      /* the lock region's wipe-guard changed - the wipe; txnid is the region's
                    value, retired the environment's adopted copy */
  je_form,       /* the hunted shape: a published pid with a raw zero txnid */
  je_ticket,     /* the reconciliation row at a form tick: the engine's global last
                    writer ticket; txnid is the ticket's value, tid the ticket's word,
                    pid the ticket's seq, used the form slot's verdict code, retired the
                    ticket's monotonic ms */
  je_inode,      /* the lock file's identity (dev+ino) changed under the run: the file
                    was replaced or re-opened; txnid the new id's first word, retired
                    the second */
};

enum journal_role : uint8_t { jr_writer, jr_publisher, jr_cloner, jr_observer, jr_ledger, jr_audit };

/* The single letters of the dump's rows, in the events' and roles' enum order:
 * B begin, W begin-rw, C clone, I info, L list-enter, E list-exit, A abort, M commit,
 * X fail, D slot-audit, G wipe-guard, F form, T writer-ticket, N inode; w writer,
 * p publisher, c cloner, o observer, l ledger, a audit. */
static inline char journal_event_letter(journal_event e) {
  static const char letters[] = "BWCILEAMXDGFTN";
  return letters[e];
}
static inline char journal_role_letter(journal_role r) {
  static const char letters[] = "wpcola";
  return letters[r];
}

constexpr unsigned kJournalCapacity = 4096; /* the ring's entries, a power of two */
constexpr uint16_t kSlotUnknown = 0xFFFF;   /* the role events' slot: no slot number in the API */
constexpr unsigned kAuditSlotsCap = 64;     /* >= the unit's kMaxReaders, the raw snapshot's rows */
constexpr unsigned kAuditTickMs = 5;        /* the audit's cadence */
constexpr unsigned kDumpPeriodTicks = 4;    /* the dump every 4th tick, ~20 ms */
/* the engine's writer tickets: the reconciliation fetch at a form tick and the dump's
 * newest window (the ring holds 1024, the newest 256 cover ~a dump period of the churn) */
constexpr size_t kAuditTicketsCap = 256;
constexpr size_t kDumpTicketsRows = 128;

struct journal_entry {
  std::atomic<uint32_t> seq; /* the append ticket + 1, release-stored last */
  uint32_t checksum;         /* the payload's fold, stored just before the seq */
  uint32_t tick_ms;
  uint8_t event;
  uint8_t role;
  uint16_t slot;
  uint64_t txnid; /* the role's txnid / the raw slot word of the audit rows */
  uint64_t tid;
  uint32_t pid;
  uint32_t used;
  uint64_t retired;
};
static_assert(sizeof(journal_entry) == 48, "the journal entry's packed layout");

static inline uint32_t journal_checksum(uint32_t tick, uint8_t event, uint8_t role, uint16_t slot, uint64_t txnid,
                                        uint64_t tid, uint32_t pid, uint32_t used, uint64_t retired) {
  uint32_t acc = tick ^ (uint32_t(event) << 24) ^ (uint32_t(role) << 16) ^ (uint32_t(slot) << 8);
  const auto fold = [&acc](uint64_t w) {
    acc = (acc << 3) | (acc >> 29);
    acc ^= uint32_t(w);
    acc = (acc << 15) | (acc >> 17);
    acc ^= uint32_t(w >> 32);
  };
  fold(txnid);
  fold(tid);
  fold(retired);
  return (acc * 31 + pid) ^ (used * 0x9E3779B9u);
}

/* The dump file's name: derived from the registration's unit name (the record-path
 * derivation of tests/support/log-file.h++), with the journal's own per-copy token -
 * the engine record and this journal stay apart (the single-writer-per-file rule), and
 * the parallel copies of a multi-copy audit run, which share the working directory and
 * the unit's name, neither collide on the file nor overwrite each other's snapshots:
 * the abort's pid names its own file ("<unit>.slot-journal.<pid>.<body>.log"). */
static std::string slot_journal_path() {
  static std::atomic<unsigned> body{0};
  std::string name =
      unit_log_file::derive_record_name(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), ::testing::internal::GetArgvs());
  if (name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0)
    name.resize(name.size() - 4);
  return name + ".slot-journal." + std::to_string(mdbx_tst::process_id()) + "." +
         std::to_string(body.fetch_add(1, std::memory_order_relaxed)) + ".log";
}

class slot_journal {
  journal_entry ring[kJournalCapacity];
  std::atomic<uint64_t> tail{0};
  const std::chrono::steady_clock::time_point start;
  const mdbx_pid_t self_pid;
  FILE *file = nullptr;
  std::string path;
  bool failed = false;
  bool reported = false;
  bool form_dumped = false;
  /* the run's counters for the dump's header, set at the teardown */
  bool has_counters = false;
  uint64_t n_commits{0}, n_publications{0}, n_clones{0}, n_observations{0};

  uint32_t tick_now() const {
    return uint32_t(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
  }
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

public:
  slot_journal() : start(std::chrono::steady_clock::now()), self_pid(mdbx_tst::process_id()) {
    path = slot_journal_path();
    file = fopen(path.c_str(), "w+b");
    if (!file) {
      latch("cannot open");
      return;
    }
    if (setvbuf(file, nullptr, _IOFBF, 1 << 20) != 0)
      fprintf(stderr, "slot_journal: cannot enlarge the buffer of `%s`\n", path.c_str());
    dump() /* the format's birth record: the header, an empty window */;
  }
  slot_journal(const slot_journal &) = delete;
  slot_journal &operator=(const slot_journal &) = delete;
  ~slot_journal() {
    dump();
    if (file && fclose(file) != 0)
      latch("close error on");
    if (failed)
      ADD_FAILURE() << "slot_journal: the record was lost (" << path << ")";
  }

  /* The MPSC append: the ticket buys the position, the payload and the checksum
   * (from the arguments, not the ring) are stored first, the seq publishes last. */
  void push(journal_event event, journal_role role, uint16_t slot, uint64_t txnid, uint64_t tid, uint32_t pid,
            uint32_t used, uint64_t retired) noexcept {
    const uint64_t ticket = tail.fetch_add(1, std::memory_order_relaxed);
    journal_entry &e = ring[ticket & (kJournalCapacity - 1)];
    const uint32_t tick = tick_now();
    e.tick_ms = tick;
    e.event = uint8_t(event);
    e.role = uint8_t(role);
    e.slot = slot;
    e.txnid = txnid;
    e.tid = tid;
    e.pid = pid;
    e.used = used;
    e.retired = retired;
    e.checksum = journal_checksum(tick, e.event, e.role, slot, txnid, tid, pid, used, retired);
    e.seq.store(uint32_t(ticket + 1), std::memory_order_release);
  }
  /* a role's event around an engine call: the role's txnid, no slot number */
  void role(journal_event event, journal_role who, uint64_t txnid) noexcept {
    push(event, who, kSlotUnknown, txnid, 0, uint32_t(self_pid), 0, 0);
  }
  /* the audit's row of a raw slot */
  void slot_row(journal_event event, const MDBX_tst_reader_slot_t &row) noexcept {
    push(event, jr_audit, uint16_t(row.slot), row.txnid_raw, row.tid, row.pid, row.pages_used, row.pages_retired);
  }

  /* The snapshot of the ring's newest window: rewritten in place, the sentinel line
   * bounds the previous longer dump's stale tail. */
  void dump() noexcept {
    if (!file || failed)
      return;
    if (fseek(file, 0, SEEK_SET) != 0) {
      latch("seek error on");
      return;
    }
    fprintf(file,
            "# gh1048 slot journal v2: pid %d, capacity %u, audit tick %u ms, dump every %u ticks\n"
            "# columns: seq tick slot event role txnid tid pid used retired\n"
            "# slot 65535 = unknown (a role event), txnid 0x... a raw word, D/G/F rows carry the raw shapes\n"
            "# T rows (the engine's writer tickets, newest first): seq kind ok tick word value\n"
            "# a T row's T-slot verdict codes: 0 no ticket for the word, 1 engine's newest write is\n"
            "# the marker while the word reads 0 (the zeroing writer is outside the engine),\n"
            "# 3 the word holds its newest engine write (transient), 4 marker then the word moved on,\n"
            "# 5 a publication is the engine's newest write while the word reads 0 (zeroed after it)\n",
            int(self_pid), kJournalCapacity, kAuditTickMs, kDumpPeriodTicks);
    if (has_counters)
      fprintf(file,
              "# run counters: commits %" PRIu64 ", publications %" PRIu64 ", clones %" PRIu64 ", observations %" PRIu64
              "\n",
              n_commits, n_publications, n_clones, n_observations);
    const uint64_t t_tail = tail.load(std::memory_order_relaxed);
    const uint64_t first = t_tail > kJournalCapacity ? t_tail - kJournalCapacity : 0;
    uint64_t rows = 0, torn = 0;
    for (uint64_t t = first; t < t_tail; ++t) {
      const journal_entry &e = ring[t & (kJournalCapacity - 1)];
      const uint32_t s = e.seq.load(std::memory_order_acquire);
      if (s != uint32_t(t + 1) || e.checksum != journal_checksum(e.tick_ms, e.event, e.role, e.slot, e.txnid, e.tid,
                                                                 e.pid, e.used, e.retired)) {
        ++torn /* a torn or overwritten row: skipped */;
        continue;
      }
      fprintf(file, "%u %u %u %c %c 0x%016" PRIx64 " 0x%016" PRIx64 " %u %u 0x%016" PRIx64 "\n", unsigned(s), e.tick_ms,
              unsigned(e.slot), journal_event_letter(journal_event(e.event)), journal_role_letter(journal_role(e.role)),
              e.txnid, e.tid, e.pid, e.used, e.retired);
      ++rows;
    }
    fprintf(file, "# end of dump: tail %" PRIu64 ", rows %" PRIu64 ", torn %" PRIu64 "\n", t_tail, rows, torn);
    /* the engine's writer tickets: the newest window, newest first (the MDBX_PROBES
     * builds; elsewhere the ring does not exist and this window is honestly empty) */
    MDBX_tst_wide_word_ticket_t tickets[kDumpTicketsRows];
    size_t t_filled = 0;
    uint64_t t_appended = 0, t_torn = 0;
    const int t_rc = mdbx_tst_wide_word_tickets(tickets, kDumpTicketsRows, &t_filled, &t_appended, &t_torn);
    fprintf(file, "# wide-word tickets: rc %d, appended %" PRIu64 ", walk-torn %" PRIu64 ", newest %" PRIu64 "\n", t_rc,
            t_appended, t_torn, t_filled ? tickets[0].seq : 0);
    for (size_t i = 0; i < t_filled; ++i)
      fprintf(file, "T 0x%016" PRIx64 " %u %u %u 0x%016" PRIx64 " 0x%016" PRIx64 "\n", tickets[i].seq, tickets[i].kind,
              tickets[i].ok, tickets[i].tick_ms, tickets[i].word, tickets[i].value);
    if (fflush(file) != 0)
      latch("flush error on");
  }
  /* the teardown's snapshot: the counters join the header of this and any later dump */
  void final_dump(uint64_t commits, uint64_t publications, uint64_t clones, uint64_t observations) noexcept {
    has_counters = true;
    n_commits = commits;
    n_publications = publications;
    n_clones = clones;
    n_observations = observations;
    dump();
  }
  void dump_on_first_form() noexcept {
    if (!form_dumped) {
      form_dumped = true;
      dump();
    }
  }
};

/* The audit thread: the guardless raw snapshots of the reader table and of the wipe-guard
 * pair, the per-slot delta rows, the hunted form's detection, the writer-tickets
 * reconciliation, the lock-file identity control and the periodic dump. The scan holds no
 * engine lock and can neither panic nor block the choreography; the thread must be joined
 * before the environment closes (the thread_releaser covers it). */
void audit_loop(shared_state *st, slot_journal *jr) {
  MDBX_tst_reader_slot_t rows[kAuditSlotsCap];
  MDBX_tst_reader_slot_t prev[kAuditSlotsCap];
  bool have_prev[kAuditSlotsCap] = {};
  uint64_t prev_region = 0;
  bool have_region = false;
  /* the lock file's identity latched at the audit's start, the inode control's baseline */
  uint64_t lck_id_a = 0, lck_id_b = 0;
  bool have_lck_id = false;
  /* the engine's global last writer ticket, re-read every tick (the newest-first fetch
   * of one row) */
  MDBX_tst_wide_word_ticket_t tickets[kAuditTicketsCap];
  MDBX_tst_wide_word_ticket_t last_ticket{};
  bool have_last_ticket = false;
  for (unsigned tick = 0; !st->stop.load(std::memory_order_relaxed); ++tick) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kAuditTickMs));
    if (st->stop.load(std::memory_order_relaxed))
      break;
    uint64_t region = 0, env_copy = 0;
    int rc = mdbx_tst_lck_wipe_guards(st->env, &region, &env_copy);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      continue;
    }
    if (!have_region || region != prev_region) {
      /* a second initialization of the lock region - the wipe itself - in this window */
      jr->push(je_guard, jr_audit, kSlotUnknown, region, 0, 0, 0, env_copy);
      jr->dump();
    }
    prev_region = region;
    have_region = true;
    size_t filled = 0;
    rc = mdbx_tst_reader_slots(st->env, rows, kAuditSlotsCap, &filled);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      continue;
    }
    /* the inode control: one fstat per tick, a divergence is the lock file replaced or
     * re-opened under the run - the file-level twin of the wipe-guard change */
    uint64_t id_a = 0, id_b = 0;
    rc = mdbx_tst_lck_fileid(st->env, &id_a, &id_b);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      continue;
    }
    if (id_a || id_b) {
      if (!have_lck_id) {
        lck_id_a = id_a;
        lck_id_b = id_b;
        have_lck_id = true;
      } else if (lck_id_a != id_a || lck_id_b != id_b) {
        jr->push(je_inode, jr_audit, kSlotUnknown, id_a, 0, 0, 0, id_b);
        lck_id_a = id_a;
        lck_id_b = id_b;
        jr->dump();
      }
    }
    /* the engine's global last writer ticket (the MDBX_PROBES builds; elsewhere the
     * ring does not exist and appended stays zero) */
    uint64_t appended = 0, tickets_torn = 0;
    size_t last_filled = 0;
    if (mdbx_tst_wide_word_tickets(tickets, 1, &last_filled, &appended, &tickets_torn) == MDBX_SUCCESS &&
        last_filled > 0) {
      last_ticket = tickets[0];
      have_last_ticket = true;
    }
    bool form = false;
    for (size_t r = 0; r < filled; ++r) {
      const MDBX_tst_reader_slot_t &row = rows[r];
      const bool changed = !have_prev[row.slot] || prev[row.slot].pid != row.pid || prev[row.slot].tid != row.tid ||
                           prev[row.slot].txnid_raw != row.txnid_raw || prev[row.slot].pages_used != row.pages_used ||
                           prev[row.slot].pages_retired != row.pages_retired;
      if (row.pid != 0 && row.txnid_raw == 0) {
        /* the hunted shape, journalled every tick it persists (the resample evidence:
         * a raw zero with a published pid is not a transient) */
        jr->slot_row(je_form, row);
        form = true;
        /* the reconciliation: join the engine's tickets with this slot's raw word
         * address and journal the verdict beside the form row - the newest-first
         * walk's first ticket for the word decides (see the T-row codes above) */
        unsigned verdict = 0;
        size_t t_filled = 0;
        if (mdbx_tst_wide_word_tickets(tickets, kAuditTicketsCap, &t_filled, &appended, &tickets_torn) ==
                MDBX_SUCCESS &&
            t_filled > 0) {
          for (size_t i = 0; i < t_filled; ++i) {
            if (tickets[i].word != row.txnid_word_addr)
              continue;
            if (tickets[i].kind == MDBX_TST_MWW_WRITE)
              verdict = (row.txnid_raw == tickets[i].value) ? 3 : 5;
            else if (tickets[i].ok /* a reset or a reset-compare hit: the marker is the newest engine write */)
              verdict = (row.txnid_raw == 0) ? 1 : 4;
            else
              continue /* a refused reset-compare wrote nothing: look further back */;
            break;
          }
        }
        /* the row carries the engine's global last ticket (the task's "the last
         * ticket" reading) beside the form row; the word's own newest window rides
         * in the dump fired at this tick */
        jr->push(je_ticket, jr_audit, uint16_t(row.slot), have_last_ticket ? last_ticket.value : 0,
                 have_last_ticket ? last_ticket.word : 0, have_last_ticket ? last_ticket.seq : 0, verdict,
                 have_last_ticket ? last_ticket.tick_ms : 0);
      } else if (changed) {
        jr->slot_row(je_audit, row);
      }
      prev[row.slot] = row;
      have_prev[row.slot] = true;
    }
    if (form)
      jr->dump_on_first_form();
    if (tick % kDumpPeriodTicks == kDumpPeriodTicks - 1)
      jr->dump();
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
  const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
  if (rc != MDBX_SUCCESS) {
    jr->role(je_fail, jr_ledger, (uint64_t)rc);
    st->fail(0u, 0, 0, (uint64_t)rc);
    return;
  }
  const uint64_t id = mdbx_txn_id(txn);
  jr->role(je_begin, jr_ledger, id);
  MDBX_txn_info info{};
  const int info_rc = mdbx_txn_info(txn, &info, false);
  jr->role(je_info, jr_ledger, id);
  if (info_rc == MDBX_SUCCESS)
    st->ledger.record(info.txn_id, info.txn_space_used);
  else
    st->fail(0u, 0, 0, (uint64_t)info_rc);
  mdbx_txn_abort(txn);
  jr->role(je_abort, jr_ledger, id);
}

void publisher_loop(shared_state *st, slot_journal *jr) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    const int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      jr->role(je_fail, jr_publisher, (uint64_t)rc);
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    const uint64_t id = mdbx_txn_id(txn);
    jr->role(je_begin, jr_publisher, id);
    st->publications.fetch_add(1, std::memory_order_relaxed);
    mdbx_txn_abort(txn);
    jr->role(je_abort, jr_publisher, id);
  }
}

void clone_loop(shared_state *st, slot_journal *jr) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *origin = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &origin);
    if (rc != MDBX_SUCCESS) {
      jr->role(je_fail, jr_cloner, (uint64_t)rc);
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    const uint64_t origin_id = mdbx_txn_id(origin);
    jr->role(je_begin, jr_cloner, origin_id);
    MDBX_txn *clone = nullptr;
    rc = mdbx_txn_clone(origin, &clone, nullptr);
    if (rc == MDBX_SUCCESS && clone) {
      const uint64_t clone_id = mdbx_txn_id(clone);
      jr->role(je_clone, jr_cloner, clone_id);
      st->clones.fetch_add(1, std::memory_order_relaxed);
      mdbx_txn_abort(clone);
      jr->role(je_abort, jr_cloner, clone_id);
    } else if (rc == MDBX_OUSTED || rc == MDBX_MVCC_RETARDED) {
      /* a legit outcome under the churn: the origin's snapshot aged out mid-clone, and the
       * doomed source (issue #1106) is refused before any publication */
      jr->role(je_fail, jr_cloner, (uint64_t)rc);
      st->clone_bailouts.fetch_add(1, std::memory_order_relaxed);
    } else {
      jr->role(je_fail, jr_cloner, (uint64_t)rc);
      st->fail(0u, 0, 0, (uint64_t)rc);
    }
    mdbx_txn_abort(origin);
    jr->role(je_abort, jr_cloner, origin_id);
  }
}

void observer_loop(shared_state *st, slot_journal *jr) {
  while (!st->stop.load(std::memory_order_relaxed)) {
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st->env, nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      jr->role(je_fail, jr_observer, (uint64_t)rc);
      st->fail(0u, 0, 0, (uint64_t)rc);
      std::this_thread::yield();
      continue;
    }
    const uint64_t id = mdbx_txn_id(txn);
    jr->role(je_begin, jr_observer, id);
    MDBX_txn_info info{};
    rc = mdbx_txn_info(txn, &info, false);
    jr->role(je_info, jr_observer, id);
    if (rc != MDBX_SUCCESS) {
      st->fail(0u, 0, 0, (uint64_t)rc);
      mdbx_txn_abort(txn);
      jr->role(je_abort, jr_observer, id);
      continue;
    }
    observe_ctx_t ctx = {st, true, info.txn_id, info.txn_space_used, 0, 0};
    jr->role(je_list_enter, jr_observer, id);
    rc = mdbx_reader_list(st->env, observe_row, &ctx);
    jr->role(je_list_exit, jr_observer, id);
    if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE)
      st->fail(0u, 0, 0, (uint64_t)rc);
    if (ctx.own_rows == 0)
      st->fail(4u, info.txn_id, info.txn_space_used, 0);
    mdbx_txn_abort(txn);
    jr->role(je_abort, jr_observer, id);
    st->observations.fetch_add(1, std::memory_order_relaxed);
  }
}

} /* namespace */

TEST(reader_slot_producer_fence_gh1048, reader_list_pairs_stay_coherent) {
  MDBX_TST_TIMEOUT_SKIP();
  /* the per-process instance of the db path: the concurrent copies neither collide on the
   * path nor share the reader table (issue #1106) */
  isolated_db_guard guard(kDbPath);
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
  /* the slot-owner journal: the roles and the audit thread append into it, the
   * periodic dump keeps the file current (declared before the threads, whose
   * lifetime the releaser below bounds) */
  slot_journal journal;
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &st.dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  }
  /* the ledger base: any slot txnid of the run is this snapshot or a later one */
  record_ro_snapshot(&st, &journal);

  std::thread threads[4] = {std::thread(publisher_loop, &st, &journal), std::thread(clone_loop, &st, &journal),
                            std::thread(observer_loop, &st, &journal), std::thread(audit_loop, &st, &journal)};
  mdbx_tst::thread_releaser releaser(threads, st.stop);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(kBudgetSeconds));
  uint8_t value[kValueSize];
  std::memset(value, 'x', sizeof(value));
  for (uint64_t n = 0; std::chrono::steady_clock::now() < deadline; ++n) {
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(st.env, nullptr, MDBX_TXN_READWRITE, &txn);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "mdbx_txn_begin(rw) " << mdbx_strerror(rc);
      break;
    }
    const uint64_t txn_id = mdbx_txn_id(txn);
    journal.role(je_begin_rw, jr_writer, txn_id);
    uint8_t key[8];
    for (int i = 0; i < 8; ++i)
      key[i] = (uint8_t)(n >> (56 - i * 8));
    MDBX_val k = {key, sizeof(key)}, v = {value, sizeof(value)};
    rc = mdbx_put(txn, st.dbi, &k, &v, MDBX_UPSERT);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_txn_commit(txn);
    else
      mdbx_txn_abort(txn);
    if (rc == MDBX_MAP_FULL) {
      journal.role(je_fail, jr_writer, (uint64_t)rc);
      /* the geometry upper reached on a leg faster or longer-budgeted than the reference one:
       * the growth stops, the budget ends gracefully - the pair property held all the way
       * (failures 0) and the run's non-emptiness is asserted below */
      break;
    }
    if (rc != MDBX_SUCCESS) {
      journal.role(je_fail, jr_writer, (uint64_t)rc);
      ADD_FAILURE() << "the writer loop " << mdbx_strerror(rc);
      break;
    }
    journal.role(je_commit, jr_writer, txn_id);
    /* the known state of the just-committed snapshot, before the next commit moves the head */
    record_ro_snapshot(&st, &journal);
    st.commits.fetch_add(1, std::memory_order_relaxed);
  }

  st.stop.store(true, std::memory_order_relaxed);
  releaser.release_and_join();

  /* the teardown snapshot: the counters row precedes the last window of the ring
   * (the audit thread is joined, the file has its single writer back) */
  journal.final_dump(st.commits.load(), st.publications.load(), st.clones.load(), st.observations.load());

  std::cout << "[ gh1048 ] commits " << st.commits.load() << ", publications " << st.publications.load() << ", clones "
            << st.clones.load() << " (bailouts " << st.clone_bailouts.load() << "), observations "
            << st.observations.load() << ", checked pairs " << st.checked_pairs.load() << ", failures "
            << st.failures.load() << " (engine " << st.kind_counts[0].load() << ", ledger " << st.kind_counts[1].load()
            << ", unknown-old " << st.kind_counts[2].load() << ", roundtrip " << st.kind_counts[3].load()
            << ", own-row " << st.kind_counts[4].load() << ")" << std::endl;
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
  EXPECT_EQ(st.failures.load(), 0u) << "torn reader-slot pairs: first of " << st.failures.load() << ", kind "
                                    << st.note.kind.load() << ", txnid " << st.note.txnid.load() << ", expected used "
                                    << st.note.expected.load() << ", got " << st.note.got.load();
}
