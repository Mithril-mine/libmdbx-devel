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
/// \author Alkoyd <alkoyd@symbolsyndicate.us> \date 2026

// Measuring program for docs/engineering/cursor-mechanics.md.
//
// For every combination of table, starting state, operation and argument case it brings a cursor into
// the starting state with public API calls only, runs the operation, and records the resulting state
// with the probe set (on mdbx_cursor_copy() copies, so the probes do not move the cursor under test).
// It RECORDS the matrix into the record file named after the unit (mechanics-measure.log
// under the ctest entry, the executable's own name in a direct run): one line per operation case, one `CM|start` per
// table and start recipe, the 11 setup header lines and the `put_del` service line. Lines start with `CM|`. No row's
// outcome is asserted - the setup steps are asserted, and the behaviour is pinned by the per-phase digests. The lines
// emitted while a phase is open are passed through the platform mask
// (page/maxkey/depth/long-value fields vary per platform) and accumulated into that phase's digest;
// each phase TEST asserts its digest against the committed constants inline
// (order-independent), so ANY behaviour change breaks the build until the golden
// constants and docs/engineering/cursor-mechanics.md are updated together (the
// golden is the regression contract the mechanics document claims in its
// verification section).
// The golden digest is asserted inline at the end of each phase TEST
// (order-independent, safe under GTEST_SHUFFLE), and the contract is
// enforced separately from the measurement: a global test-environment
// listener - which never skips and runs after all the TESTs, whatever order
// GTEST_SHUFFLE dealt them - fails the unit unless every phase completed its
// matrix and matched the committed constant. A phase skipped by the runtime
// budget (a truncated run) therefore makes the unit red to ctest instead of
// passing as a silent green skip (issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/746).
//
// Five tests (each asserts its phase digest inline at the end; the
// environment listener checks the complete set afterwards):
//   1. mechanics_measure.get_matrix   - every MDBX_cursor_op x every starting state x argument cases;
//   2. mechanics_measure.put_del      - post-states of mdbx_cursor_put()/mdbx_cursor_del();
//   3. mechanics_measure.multicursor  - cross-cursor effects of mutations and structural events
//                                       (split/merge/rebalance/empty-tree/nested-txn/txn-end);
// based on the contract-measure.c++ measuring program by Alkoyd (branch contract/cursor).

#include "mdbx.h++"

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/log-file.h++"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../test-env.h++"

namespace {

const char *const kDb = "mechanics-measure.mdbx";

/* Deletes the leftover database file before the first TEST runs (a stale
 * file of an earlier crashed run) and after the last one exits - once per
 * binary, since the environment (and the file) are shared by all the TESTs
 * (see shared()). Without this guard the file outlives the binary and the
 * hygiene-scan fails listing it as a leftover. */
const env_files_guard g_mech_files_guard({kDb});

// ---------------------------------------------------------------------------------------------
// Small helpers

std::string rcname(int rc) {
  if (rc == MDBX_SUCCESS)
    return "OK";
  if (rc == MDBX_NOTFOUND)
    return "NOTFOUND";
  if (rc == MDBX_ENODATA)
    return "ENODATA";
  if (rc == MDBX_RESULT_TRUE)
    return "TRUE";
  if (rc == MDBX_RESULT_FALSE)
    return "FALSE";
  if (rc == MDBX_EINVAL)
    return "EINVAL";
  if (rc == MDBX_BAD_VALSIZE)
    return "BAD_VALSIZE";
  if (rc == MDBX_EBADSIGN)
    return "EBADSIGN";
  if (rc == MDBX_KEYEXIST)
    return "KEYEXIST";
  if (rc == MDBX_EKEYMISMATCH)
    return "EKEYMISMATCH";
  if (rc == MDBX_INCOMPATIBLE)
    return "INCOMPATIBLE";
  return "rc" + std::to_string(rc);
}

std::string show(const MDBX_val &v) {
  if (!v.iov_base || !v.iov_len)
    return "";
  const std::string s(static_cast<const char *>(v.iov_base), v.iov_len);
  // keys are short; long values are shown as the first byte, a tilde and the length
  if (s.size() <= 8)
    return s;
  return s.substr(0, 1) + "~" + std::to_string(s.size());
}

MDBX_val val_of(const std::string &s) {
  MDBX_val v;
  v.iov_base = const_cast<char *>(s.data());
  v.iov_len = s.size();
  return v;
}

// ---------------------------------------------------------------------------------------------
// Tables

struct table {
  const char *name;
  bool dup;
  bool aux = false;      // the aux tables serve the get-phase scope only
  bool integer = false;  // MDBX_INTEGERKEY: the keys are fixed-width native integers
  bool dupfixed = false; // MDBX_DUPFIXED: the MULTIPLE-family ops are legal
  bool empty;
  std::vector<std::string> keys;
  std::vector<int> nvals; // values per key (dup tables)
  size_t pad;             // value padding
  MDBX_dbi dbi = 0;
  unsigned depth = 0;

  std::string value(size_t, int vi) const { return std::string(1, char('a' + vi)) + std::string(pad, 'p'); }
  /* strictly between the values "b"+pad and "c"+pad; the length must stay
   * within the dupset's lmin..lmax - a DUPFIXED dupset refuses a longer
   * value with BAD_VALSIZE instead of seeking it */
  std::string value_between_b_and_c() const { return "b" + std::string(pad - 1, 'p') + "q"; }
  size_t n() const { return keys.size(); }
};

std::string make_key(size_t i) {
  char buf[16];
  snprintf(buf, sizeof(buf), "k%05zu", i);
  return buf;
}

table make_table(const char *name, bool dup, size_t count, size_t pad) {
  table t;
  t.name = name;
  t.dup = dup;
  t.empty = count == 0;
  t.pad = pad;
  for (size_t i = 0; i < count; ++i) {
    t.keys.push_back(make_key((i + 1) * 10));
    t.nvals.push_back(dup ? ((i + 1 == count || (i & 1)) ? 3 : 1) : 1);
  }
  return t;
}

MDBX_db_flags_t dbi_flags(const table &t) {
  MDBX_db_flags_t flags = MDBX_CREATE;
  if (t.dup)
    flags |= MDBX_DUPSORT;
  if (t.dupfixed)
    flags |= MDBX_DUPFIXED;
  if (t.integer)
    flags |= MDBX_INTEGERKEY;
  return flags;
}

/* The key argument at the API boundary. An INTEGERKEY table takes a key of
 * 4 or 8 bytes compared as native integers (check_key in src/cogs.h: the
 * uint32_t/uint64_t widths of the mdbx.h contract), so the harness's decimal
 * key strings ("k00120") are converted to the sizeof(size_t) integer form on
 * the way in and decoded back to the canonical string by key_show() on the
 * way out. The log lines keep the decimal form on every platform, so the
 * digests carry no byte order. */
MDBX_val key_val(const table &t, const std::string &key, std::string &buf) {
  if (!t.integer)
    return val_of(key);
  size_t v = 0;
  /* The empty key of the NOKEY calls is not a harness key either, and the
   * scan would read past its NUL; a one-byte key scans the NUL itself and
   * stops, taking the same raw-bytes branch either way. */
  if (key.size() < 2 || sscanf(key.c_str() + 1, "%zu", &v) != 1)
    return val_of(key); /* not a harness key - the too-long probe of the 5.2 row: raw bytes, wrong length */
  buf.assign(sizeof(size_t), '\0');
  memcpy(buf.data(), &v, sizeof(size_t)); /* the native order the library compares */
  MDBX_val k;
  k.iov_base = buf.data();
  k.iov_len = buf.size();
  return k;
}

/* The decode leg of key_val(): only the harness's own sizeof(size_t) keys
 * are decoded back to the decimal form, anything else (the too-long probe)
 * is shown as-is - the table only ever holds keys of the harness's width. */
std::string key_show(const table *t, const MDBX_val &v) {
  if (!t || !t->integer || !v.iov_base || v.iov_len != sizeof(size_t))
    return show(v);
  size_t x = 0;
  memcpy(&x, v.iov_base, sizeof(size_t));
  char buf[16];
  snprintf(buf, sizeof(buf), "k%05zu", x);
  return buf;
}

void fill(MDBX_txn *txn, const table &t) {
  for (size_t i = 0; i < t.n(); ++i) {
    std::string kbuf;
    MDBX_val k = key_val(t, t.keys[i], kbuf);
    for (int v = 0; v < t.nvals[i]; ++v) {
      const std::string s = t.value(i, v);
      MDBX_val d = val_of(s);
      ASSERT_EQ(mdbx_put(txn, t.dbi, &k, &d, MDBX_UPSERT), MDBX_SUCCESS);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Probe set and the state classifier

struct probes {
  std::string eof, first, last, fdup, ldup, gc, gc_key, next, prev;
};

std::string tf(int rc) {
  if (rc == MDBX_RESULT_TRUE)
    return "T";
  if (rc == MDBX_RESULT_FALSE)
    return "F";
  return rcname(rc);
}

template <typename F> std::string on_copy(const MDBX_cursor *src, F &&f) {
  MDBX_cursor *c = mdbx_cursor_create(nullptr);
  if (!c)
    return "nocursor";
  std::string r;
  const int rc = mdbx_cursor_copy(src, c);
  if (rc != MDBX_SUCCESS)
    r = "copy:" + rcname(rc);
  else
    r = f(c);
  mdbx_cursor_close(c);
  return r;
}

std::string get_rec(const MDBX_cursor *src, const table *t, MDBX_cursor_op op) {
  return on_copy(src, [&](MDBX_cursor *c) {
    MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
    const int rc = mdbx_cursor_get(c, &k, &d, op);
    return rc == MDBX_SUCCESS ? "{" + key_show(t, k) + "/" + show(d) + "}" : rcname(rc);
  });
}

// The probes that never move nor mutate the observed cursor (eof,
// on_first/on_last, on_*_dup) share ONE copy; every GET_CURRENT variant
// (GC, GCK) and the moving NEXT/PREV take their own fresh copy, because
// GET_CURRENT consumes the after-delete/tail-deleted marks and advances
// the cursor (the doc's L-3). 5 copies instead of 8 keeps the
// 22k-scenario matrix affordable on the slow CI platforms. The table is
// needed only to decode the keys of an INTEGERKEY table (key_show); the
// callers without one at hand pass nullptr, for the keys stay as-is.
probes probe(const MDBX_cursor *src, const table *t = nullptr) {
  probes p;
  p.eof = on_copy(src, [&](MDBX_cursor *c) {
    const std::string eof = tf(mdbx_cursor_eof(c));
    p.first = tf(mdbx_cursor_on_first(c));
    p.last = tf(mdbx_cursor_on_last(c));
    p.fdup = tf(mdbx_cursor_on_first_dup(c));
    p.ldup = tf(mdbx_cursor_on_last_dup(c));
    p.eof = eof;
    return p.eof;
  });
  // a failed copy (unbound cursor) must fill every probe field alike
  if (p.eof.rfind("copy:", 0) == 0)
    p.first = p.last = p.fdup = p.ldup = p.eof;
  p.gc = get_rec(src, t, MDBX_GET_CURRENT);
  p.gc_key = on_copy(src, [&](MDBX_cursor *c) {
    MDBX_val kk = {nullptr, 0};
    const int rc = mdbx_cursor_get(c, &kk, nullptr, MDBX_GET_CURRENT);
    return rc == MDBX_SUCCESS ? "{" + key_show(t, kk) + "}" : rcname(rc);
  });
  p.next = get_rec(src, t, MDBX_NEXT);
  p.prev = get_rec(src, t, MDBX_PREV);
  return p;
}

bool is_rec(const std::string &s) { return !s.empty() && s[0] == '{'; }

// Maps the observation to the cursor-mechanics document's state names.
std::string classify(const probes &p, bool dup) {
  // U: unbound - created-but-never-bound AND after the transaction end; the
  // probes cannot tell them apart (even mdbx_cursor_copy() refuses with EINVAL)
  if (p.gc.rfind("copy:", 0) == 0 && p.next.rfind("copy:", 0) == 0 && p.prev.rfind("copy:", 0) == 0)
    return "U";
  std::string st;
  if (p.eof == "T") {
    if (p.gc == "ENODATA") {
      if (p.next == "ENODATA" && p.prev == "ENODATA")
        st = (p.first == "T" && p.last == "T") ? "P-or-H" : "H"; // both TRUE: an empty stack or a one-key page
      else if (is_rec(p.next) && is_rec(p.prev))
        st = "N";
      else if (p.next == "NOTFOUND" && p.prev == "NOTFOUND")
        st = "N-or-D0"; // N on an empty table, or D0: the probes cannot tell them apart
      else if (p.next == "NOTFOUND" && is_rec(p.prev))
        st = "Xv"; // past-end on a dup couple: GET_CURRENT says ENODATA, PREV re-enters the last record
    } else if (p.gc == "NOTFOUND") {
      if (p.next == "NOTFOUND" && is_rec(p.prev))
        st = (p.gc_key.empty() || p.gc_key[0] != '{') ? "Xa" : "Xb.Vx"; // outer Xb + the inner stuck in Vx
    } else if (is_rec(p.gc)) {
      if (p.next == "NOTFOUND")
        st = (p.prev == p.gc) ? "Xb" : "E";
    }
  } else if (p.eof == "F") {
    if (is_rec(p.gc))
      st = (p.next == p.gc) ? "D" : "R";
    else if (p.gc == "NOTFOUND" && is_rec(p.prev))
      return is_rec(p.next) ? "Vx" : "Vx-or-Vt(last key)"; // dup tables only: past the last value of the key
  }
  if (st.empty())
    return "unmatched";
  if (dup && (st == "R" || st == "E" || st == "D" || st == "Xb")) {
    if (p.fdup == "T" && p.ldup == "T")
      st += ".Vs";
    else if (p.fdup == "T" && p.ldup == "F")
      st += ".V1";
    else if (p.fdup == "F" && p.ldup == "F")
      st += ".Vm";
    else if (p.fdup == "F" && p.ldup == "T")
      st += ".Vn";
  }
  return st;
}

std::string raw(const probes &p) {
  return "eof=" + p.eof + " first=" + p.first + " last=" + p.last + " fdup=" + p.fdup + " ldup=" + p.ldup +
         " GC=" + p.gc + " GCK=" + p.gc_key + " NEXT=" + p.next + " PREV=" + p.prev;
}

// ---------------------------------------------------------------------------------------------
// Golden contract: every CM| line emitted while a phase is open goes through
// the platform mask and into that phase's digest (the setup header lines and
// the service notes are record-only); the golden test asserts the digests
// against the committed constants below.

std::vector<std::string> g_cm_lines;
const char *g_cm_phase = nullptr;

// Masks the platform-dependent fields: page size, maxkey limits, tree depth
// (depends on the page size) and the value-length suffixes (values are sized
// from the page size). Everything else - keys, counts, return codes, states -
// is deterministic.
std::string cm_mask(const std::string &line) {
  std::string s = line;
  const char *const pats[][2] = {{"page_size=", "page_size=P"},
                                 {"maxkey_plain=", "maxkey_plain=M"},
                                 {"maxkey_dup=", "maxkey_dup=M"},
                                 {"depth=", "depth=D"}};
  for (auto &pat : pats) {
    size_t at = s.find(pat[0]);
    while (at != std::string::npos) {
      size_t end = s.find_first_not_of("0123456789", at + strlen(pat[0]));
      s.replace(at, (end == std::string::npos ? s.size() : end) - at, pat[1]);
      at = s.find(pat[0], at + strlen(pat[1]));
    }
  }
  // value-length suffixes: "a~683" -> "a~L"
  for (size_t at = s.find('~'); at != std::string::npos; at = s.find('~', at + 2)) {
    size_t end = s.find_first_not_of("0123456789", at + 1);
    if (end == std::string::npos || end == at + 1)
      continue;
    s.replace(at + 1, end - at - 1, "L");
  }
  // depth transitions in action labels: "depth 2->3" -> "depth D->D"
  for (size_t at = s.find("depth "); at != std::string::npos; at = s.find("depth ", at + 9)) {
    const size_t dash = s.find("->", at + 6);
    if (dash == std::string::npos)
      continue;
    const size_t d0 = s.find_first_not_of("0123456789", at + 6);
    if (d0 != dash)
      continue;
    const size_t d1 = s.find_first_not_of("0123456789", dash + 2);
    if (d1 == std::string::npos)
      continue;
    s.replace(at + 6, d1 - (at + 6), "D->D");
    break;
  }
  return s;
}

// The per-scenario CM| record goes to the unit's log file, not to stdout: a
// runner fleet was measured to cost ~1 ms for every line captured by ctest
// from the pipe (22k lines made the unit outlive its TIMEOUT there, see the
// windows cells), while the same writes to a buffered file cost nothing.
// Only the CM|golden summary lines stay on stdout. The file is the record
// and survives the run: the harness collects it into the cell-failure
// artifact on a red cell (tests/AGENTS.md,
// `@anchor:tests-agents-md-hygiene`), and the red-cell procedure reads it
// (AGENTS.md, `@anchor:agents-md-build-ci`). The name comes from the unit
// registration: the ctest entry exports MDBX_TST_UNIT_NAME and the owner
// derives it at the first open. The digests in memory are unaffected.
unit_log_file g_cm_record;

void cm_emit(const std::string &line) {
  g_cm_record.line(line);
  if (g_cm_phase)
    g_cm_lines.push_back(cm_mask(line));
}

uint64_t cm_digest(const std::vector<std::string> &lines) {
  // a local FNV-1a chain; the digests are characterization constants pinned in
  // this file next to the committed expectations, not a security primitive
  uint64_t h = 1469598103934665603ull;
  for (const auto &l : lines) {
    for (char ch : l) {
      h ^= (uint8_t)ch;
      h *= 1099511628211ull;
    }
    h ^= (uint8_t)'\n';
    h *= 1099511628211ull;
  }
  return h;
}

void cm_begin_phase(const char *phase) {
  g_cm_phase = phase;
  g_cm_lines.clear();
}

// the committed golden contract: phase -> "lines/digest" of the masked CM|
// lines. Asserted inline by cm_end_phase() from the very TEST that produced
// the phase, so the check does not depend on the TEST execution order, and
// re-checked after all the TESTs by the golden_contract_listener below.
// Values measured by a green run of this tree. Versus the af5e100f4ded
// base (the master the harness extension was written on): get
// 23362/0e6918f445146267 -> 34278/0831b7878efa3845 (the aux tables
// plain_int/dupfix_small join the get matrix; from the Xb starts
// GET_CURRENT answers NOTFOUND - the eof-zone gate of issue 691), put_del
// 250/2bb0a9a71d30c836 -> 346/92bac3bebc4bd37a (the past-the-end starts
// Xr_fromN/Xub_lastrec join the put/del matrix and the current_last case
// adds the CURRENT legs of Xb/Xa - the section 5.12/5.13 rows; every
// CURRENT put leg from Xb answers NOTFOUND likewise), put_flags_lifecycle
// 29/9e2af280fce782e6 -> 31/5f19bc8b57ee1ecd (the two dup ALLDUPS cells
// join); mc and bunch carry the same issue-691 refusals in their
// post-state probes.
static const char *const kGoldenDigests[][2] = {
    {"get", "34278/0831b7878efa3845"}, {"put_del", "346/92bac3bebc4bd37a"},
    {"mc", "23/a185f159ef6edc2b"}, // the depth mask covers the "depth N->M" action labels
    {"bunch", "198/c4677bb4e1c9df1e"}, {"put_flags_lifecycle", "31/5f19bc8b57ee1ecd"},
};

/* The golden constant of a phase (the "lines/digest" string), or nullptr
 * when the phase has none - the single lookup over the committed table,
 * shared by the inline assert of cm_end_phase() and by the contract listener
 * below (one source of truth, no copied constants). */
const char *cm_golden_of(const char *phase) {
  for (auto &g : kGoldenDigests)
    if (strcmp(g[0], phase) == 0)
      return g[1];
  return nullptr;
}

/* The completed-phase ledger: phase -> the "lines/digest" string that the
 * phase's own cm_end_phase() computed. A phase skipped by the runtime budget
 * (at the top of its TEST, or the get_matrix mid-matrix truncation) reaches
 * no cm_end_phase() and leaves no entry here. */
std::map<std::string, std::string> g_cm_phase_results;

void cm_end_phase(const char *phase) {
  char got[64];
  snprintf(got, sizeof(got), "%zu/%016llx", g_cm_lines.size(), (unsigned long long)cm_digest(g_cm_lines));
  printf("CM|golden phase=%s got=%s\n", phase, got);
  g_cm_record.flush();
  /* the record is part of the unit's contract: one check here covers every
   * phase TEST, wherever the flush of the buffered lines lands */
  EXPECT_TRUE(static_cast<bool>(g_cm_record)) << "the CM| record file failed";
  g_cm_phase = nullptr;
  g_cm_lines.clear();
  g_cm_phase_results[phase] = got;
  const char *const golden = cm_golden_of(phase);
  if (golden) {
    // EXPECT (non-fatal) in the phase's own TEST: order-independent
    EXPECT_EQ(std::string(phase) + "=" + golden, std::string(phase) + "=" + got)
        << "the measured behaviour diverged from docs/engineering/"
           "cursor-mechanics.md - update the golden constant AND the doc "
           "tables together (the full CM| record is in the unit's "
           "record file: mechanics-measure.log under the ctest entry, "
           "the executable's own name in a direct run)";
    return;
  }
  ADD_FAILURE() << "phase " << phase << " has no golden digest constant";
}

/* The never-skipping enforcement of the golden contract, separate from the
 * measurement: the phase TESTs keep their graceful RUNTIME_LIMIT skip, but a
 * skipped, truncated or aborted phase reaches no cm_end_phase(), leaves no
 * ledger entry, and this listener - a global test environment whose
 * TearDown() runs after ALL the TESTs of the binary, whatever order
 * GTEST_SHUFFLE dealt them (the enforced-contract rule: tests/AGENTS.md,
 * `@anchor:tests-agents-md-golden-contract-enforced`; the shuffle safety:
 * `@anchor:tests-agents-md-determinism`) - fails the unit
 * naming the phase. A truncated run is thus red to ctest without
 * -V instead of passing as a green skip (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/746). The committed
 * constants and their lookup are the phases' own: this checks them, it does
 * not copy them. */
class golden_contract_listener : public ::testing::Environment {
public:
  void TearDown() override {
    for (auto &g : kGoldenDigests) {
      const auto it = g_cm_phase_results.find(g[0]);
      if (it == g_cm_phase_results.end())
        ADD_FAILURE() << "the golden contract is incomplete: phase " << g[0]
                      << " did not complete its matrix (skipped, truncated, or "
                         "aborted - the record file and the TEST's own output "
                         "name the cause); a truncated run must fail, "
                         "not pass silently";
      else if (it->second != g[1])
        ADD_FAILURE() << "the golden contract is broken: phase " << g[0] << " got " << it->second << ", expected "
                      << g[1] << " (the full CM| record is in the unit's record file)";
    }
  }
};

/* Registered before main() runs, so the environment covers every TEST of
 * this binary however the run was ordered or filtered. */
const ::testing::Environment *const g_mech_golden_contract_env [[maybe_unused]] =
    ::testing::AddGlobalTestEnvironment(new golden_contract_listener);

// ---------------------------------------------------------------------------------------------
// Starting states

struct start {
  const char *name;
  const char *intended; // the document's state name this recipe aims at
  bool anchored;        // the cursor keeps a position (not N, P, D0)
  bool rightmost;       // the anchor is on the rightmost leaf page
  bool for_dup_only;
  bool for_nonempty_only;
  bool one_only;                                         // only for the single-record tables
  bool (*run)(MDBX_txn *, MDBX_cursor *, const table &); // returns false if a setup step failed
};

int cget(const table &t, MDBX_cursor *c, MDBX_cursor_op op, const std::string &key, const std::string *data = nullptr) {
  std::string kbuf;
  MDBX_val k = key_val(t, key, kbuf), d = {nullptr, 0};
  if (data)
    d = val_of(*data);
  return mdbx_cursor_get(c, &k, &d, op);
}

int cmove(MDBX_cursor *c, MDBX_cursor_op op) {
  MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
  return mdbx_cursor_get(c, &k, &d, op);
}

const std::string kHigh = "k99999";
const std::string kLow = "k00005";

std::string mid_miss(const table &t) {
  size_t v = 0;
  sscanf(t.keys[t.n() / 2].c_str() + 1, "%zu", &v);
  return make_key(v + 5);
}

#define OK_(x) ((x) == MDBX_SUCCESS)

bool st_new(MDBX_txn *, MDBX_cursor *, const table &) { return true; }

bool st_P(MDBX_txn *txn, MDBX_cursor *c, const table &t) {
  if (!OK_(cget(t, c, MDBX_SET, t.keys[t.n() / 2])))
    return false;
  if (!OK_(mdbx_drop(txn, t.dbi, false)))
    return false;
  for (size_t i = 0; i < t.n(); ++i) {
    std::string kbuf;
    MDBX_val k = key_val(t, t.keys[i], kbuf);
    for (int v = 0; v < t.nvals[i]; ++v) {
      const std::string s = t.value(i, v);
      MDBX_val d = val_of(s);
      if (!OK_(mdbx_put(txn, t.dbi, &k, &d, MDBX_UPSERT)))
        return false;
    }
  }
  return true;
}

bool st_Hlo(MDBX_txn *, MDBX_cursor *c, const table &t) { return cget(t, c, MDBX_SET, kLow) == MDBX_NOTFOUND; }
bool st_Hmid(MDBX_txn *, MDBX_cursor *c, const table &t) { return cget(t, c, MDBX_SET, mid_miss(t)) == MDBX_NOTFOUND; }
bool st_Hhi(MDBX_txn *, MDBX_cursor *c, const table &t) { return cget(t, c, MDBX_SET, kHigh) == MDBX_NOTFOUND; }

bool st_Rf(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[0])); }
bool st_Rm(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[t.n() / 2])); }
bool st_Rr(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 2])); }
bool st_Rl(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])); }

bool st_Elast(MDBX_txn *, MDBX_cursor *c, const table &) { return OK_(cmove(c, MDBX_LAST)); }
bool st_Enext(MDBX_txn *, MDBX_cursor *c, const table &) {
  return OK_(cmove(c, MDBX_LAST)) && cmove(c, MDBX_NEXT) == MDBX_NOTFOUND;
}
bool st_EnextRl(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])) && (!t.dup || OK_(cmove(c, MDBX_LAST_DUP))) &&
         cmove(c, MDBX_NEXT) == MDBX_NOTFOUND;
}

bool st_XrN(MDBX_txn *, MDBX_cursor *c, const table &t) { return cget(t, c, MDBX_SET_RANGE, kHigh) == MDBX_NOTFOUND; }
bool st_XrRl(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])) && cget(t, c, MDBX_SET_RANGE, kHigh) == MDBX_NOTFOUND;
}
bool st_XrRf(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[0])) && cget(t, c, MDBX_SET_RANGE, kHigh) == MDBX_NOTFOUND;
}
bool st_XubL(MDBX_txn *, MDBX_cursor *c, const table &t) {
  // exact pair of the very last record, then SET_UPPERBOUND: nothing greater
  const std::string &k = t.keys[t.n() - 1];
  const std::string d = t.value(t.n() - 1, t.nvals[t.n() - 1] - 1);
  std::string kbuf;
  MDBX_val kk = key_val(t, k, kbuf), dd = val_of(d);
  return mdbx_cursor_get(c, &kk, &dd, MDBX_SET_UPPERBOUND) == MDBX_NOTFOUND;
}

bool del_(MDBX_cursor *c, const table &t) { return OK_(mdbx_cursor_del(c, t.dup ? MDBX_ALLDUPS : MDBX_CURRENT)); }
bool st_Dmid(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() / 2])) && del_(c, t);
}
bool st_Dfirst(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[0])) && del_(c, t);
}
bool st_Dlast(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])) && del_(c, t);
}

// DUPSORT value axis (keys[1] has three values, so does the last key)
bool st_Rv1(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[1])); }
bool st_Rvm(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[1])) && OK_(cmove(c, MDBX_NEXT_DUP));
}
bool st_Rvn(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[1])) && OK_(cmove(c, MDBX_LAST_DUP));
}
bool st_Rvs(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[0])); }
bool st_RvnLast(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])) && OK_(cmove(c, MDBX_LAST_DUP));
}
bool st_Vd(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[1])) && OK_(cmove(c, MDBX_NEXT_DUP)) && OK_(mdbx_cursor_del(c, MDBX_CURRENT));
}
bool st_Vt(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[1])) && OK_(cmove(c, MDBX_LAST_DUP)) && OK_(mdbx_cursor_del(c, MDBX_CURRENT));
}
bool st_VtLast(MDBX_txn *, MDBX_cursor *c, const table &t) {
  return OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])) && OK_(cmove(c, MDBX_LAST_DUP)) &&
         OK_(mdbx_cursor_del(c, MDBX_CURRENT));
}
bool vx(MDBX_cursor *c, const table &t, size_t ki) {
  if (!OK_(cget(t, c, MDBX_SET, t.keys[ki])))
    return false;
  // a miss of the exact pair search among the values of an existing key
  const std::string btw = t.value_between_b_and_c();
  return cget(t, c, MDBX_TO_PAIR_EQUAL, t.keys[ki], &btw) == MDBX_NOTFOUND;
}
bool st_Vx(MDBX_txn *, MDBX_cursor *c, const table &t) { return vx(c, t, 1); }
bool st_VxLast(MDBX_txn *, MDBX_cursor *c, const table &t) { return vx(c, t, t.n() - 1); }

bool st_D0(MDBX_txn *, MDBX_cursor *c, const table &t) { return OK_(cget(t, c, MDBX_SET, t.keys[0])) && del_(c, t); }

//                                                  name        int  anch  rmost dup    nonempty one
const start kStarts[] = {
    {"N", "N", false, false, false, false, false, st_new},
    {"P", "P", false, false, false, true, false, st_P},
    {"Hlo", "H", true, false, false, true, false, st_Hlo},
    {"Hmid", "H", true, false, false, true, false, st_Hmid},
    {"Hhi", "H", true, true, false, true, false, st_Hhi},
    {"Rfirst", "R", true, false, false, true, false, st_Rf},
    {"Rmid", "R", true, false, false, true, false, st_Rm},
    {"Rnearlast", "R", true, true, false, true, false, st_Rr},
    {"Rlast", "R", true, true, false, true, false, st_Rl},
    // E_afterLAST on a plain table is E (the LAST bring marks eof-soft on a
    // plain node); on a dup table the last key always carries three values,
    // so the same recipe lands in R.Vn - read the dup cells from this start
    // by the log's state column, not by the name
    {"E_afterLAST", "E", true, true, false, true, false, st_Elast},
    {"E_afterNEXT", "E", true, true, false, true, false, st_Enext},
    {"E_afterNEXT_Rlast", "E", true, true, false, true, false, st_EnextRl},
    {"Xr_fromN", "Xa", true, true, false, true, false, st_XrN},
    {"Xr_fromRlast", "Xa", true, true, false, true, false, st_XrRl},
    {"Xr_fromRfirst", "Xa", true, true, false, true, false, st_XrRf},
    {"Xub_lastrec", "Xb", true, true, false, true, false, st_XubL},
    {"Dmid", "D", true, false, false, true, false, st_Dmid},
    {"Dfirst", "D", true, false, false, true, false, st_Dfirst},
    {"Dlast", "Xb", true, true, false, true, false, st_Dlast},
    {"Rv1", "R.V1", true, false, true, true, false, st_Rv1},
    {"Rvm", "R.Vm", true, false, true, true, false, st_Rvm},
    {"Rvn", "R.Vn", true, false, true, true, false, st_Rvn},
    {"Rvs", "R.Vs", true, false, true, true, false, st_Rvs},
    {"RvnLastKey", "R.Vn", true, true, true, true, false, st_RvnLast},
    {"Vd", "R.Vd", true, false, true, true, false, st_Vd},
    {"Vt", "R.Vt", true, false, true, true, false, st_Vt},
    {"VtLastKey", "R.Vt", true, true, true, true, false, st_VtLast},
    {"Vx", "R.Vx", true, false, true, true, false, st_Vx},
    {"VxLastKey", "R.Vx", true, true, true, true, false, st_VxLast},
    {"D0", "D0", false, false, false, true, true, st_D0},
};

// ---------------------------------------------------------------------------------------------
// Operations: the full MDBX_cursor_op matrix

struct opinfo {
  MDBX_cursor_op op;
  const char *name;
  bool dup_only;      // meaningful only on DUPSORT tables
  bool dupfixed_only; // requires MDBX_DUPFIXED
  bool key_required;  // EINVAL when the key argument is NULL
  bool data_required; // EINVAL when the data argument is NULL
  bool value_family;  // the data argument is a sought value (pair/value families)
};

const opinfo kOps[] = {
    {MDBX_GET_CURRENT, "GET_CURRENT", false, false, false, false, false},
    {MDBX_FIRST, "FIRST", false, false, false, false, false},
    {MDBX_FIRST_DUP, "FIRST_DUP", true, false, false, true, false},
    {MDBX_LAST, "LAST", false, false, false, false, false},
    {MDBX_LAST_DUP, "LAST_DUP", true, false, false, true, false},
    {MDBX_NEXT, "NEXT", false, false, false, false, false},
    {MDBX_NEXT_DUP, "NEXT_DUP", true, false, false, false, false},
    {MDBX_NEXT_NODUP, "NEXT_NODUP", false, false, false, false, false},
    {MDBX_PREV, "PREV", false, false, false, false, false},
    {MDBX_PREV_DUP, "PREV_DUP", true, false, false, false, false},
    {MDBX_PREV_NODUP, "PREV_NODUP", false, false, false, false, false},
    {MDBX_SET, "SET", false, false, true, false, false},
    {MDBX_SET_KEY, "SET_KEY", false, false, true, false, false},
    {MDBX_SET_RANGE, "SET_RANGE", false, false, true, false, false},
    {MDBX_GET_BOTH, "GET_BOTH", true, false, true, true, true},
    {MDBX_GET_BOTH_RANGE, "GET_BOTH_RANGE", true, false, true, true, true},
    {MDBX_GET_MULTIPLE, "GET_MULTIPLE", true, true, false, true, false},
    {MDBX_NEXT_MULTIPLE, "NEXT_MULTIPLE", true, true, false, true, false},
    {MDBX_PREV_MULTIPLE, "PREV_MULTIPLE", true, true, false, true, false},
    {MDBX_SEEK_AND_GET_MULTIPLE, "SEEK_AND_GET_MULTIPLE", true, true, true, true, false},
    {MDBX_SET_LOWERBOUND, "SET_LOWERBOUND", false, false, true, true, false},
    {MDBX_SET_UPPERBOUND, "SET_UPPERBOUND", false, false, true, true, false},
    {MDBX_TO_KEY_LESSER_THAN, "TO_KEY_LESSER_THAN", false, false, true, false, false},
    {MDBX_TO_KEY_LESSER_OR_EQUAL, "TO_KEY_LESSER_OR_EQUAL", false, false, true, false, false},
    {MDBX_TO_KEY_EQUAL, "TO_KEY_EQUAL", false, false, true, false, false},
    {MDBX_TO_KEY_GREATER_OR_EQUAL, "TO_KEY_GREATER_OR_EQUAL", false, false, true, false, false},
    {MDBX_TO_KEY_GREATER_THAN, "TO_KEY_GREATER_THAN", false, false, true, false, false},
    {MDBX_TO_EXACT_KEY_VALUE_LESSER_THAN, "TO_EXACT_KEY_VALUE_LESSER_THAN", true, false, true, true, true},
    {MDBX_TO_EXACT_KEY_VALUE_LESSER_OR_EQUAL, "TO_EXACT_KEY_VALUE_LESSER_OR_EQUAL", true, false, true, true, true},
    {MDBX_TO_EXACT_KEY_VALUE_EQUAL, "TO_EXACT_KEY_VALUE_EQUAL", true, false, true, true, true},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL, "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL", true, false, true, true, true},
    {MDBX_TO_EXACT_KEY_VALUE_GREATER_THAN, "TO_EXACT_KEY_VALUE_GREATER_THAN", true, false, true, true, true},
    {MDBX_TO_PAIR_LESSER_THAN, "TO_PAIR_LESSER_THAN", true, false, true, true, true},
    {MDBX_TO_PAIR_LESSER_OR_EQUAL, "TO_PAIR_LESSER_OR_EQUAL", true, false, true, true, true},
    {MDBX_TO_PAIR_EQUAL, "TO_PAIR_EQUAL", true, false, true, true, true},
    {MDBX_TO_PAIR_GREATER_OR_EQUAL, "TO_PAIR_GREATER_OR_EQUAL", true, false, true, true, true},
    {MDBX_TO_PAIR_GREATER_THAN, "TO_PAIR_GREATER_THAN", true, false, true, true, true},
};

// ---------------------------------------------------------------------------------------------
// Calls

enum class cls {
  HIT,       // an existing key (value families: an existing pair)
  GT,        // absent key, a greater one exists (value families: pair absent, a greater pair exists)
  GTV,       // dup: the key exists, the value is greater than all of its values, a next key exists
  PAST,      // greater than the last key
  PASTV,     // dup: the last key, the value is greater than all of its values
  LASTHIT,   // the very last record
  NOKEY,     // a relative op: no key argument at all
  NULLKEY,   // key parameter is NULL
  BADKEY,    // key longer than the limit
  DATA_NULL, // the data parameter is NULL
  DATA_PTR0, // the data parameter points to a value with a NULL pointer
};

struct call {
  std::string label;
  cls c;
  bool key_null = false;
  std::string key;
  bool data_null = false;
  bool data_ptr0 = false;
  bool has_data = false;
  std::string data;
};

std::vector<call> make_calls(const opinfo &o, const table &t, size_t maxkey) {
  std::vector<call> v;
  auto add = [&](const char *label, cls c, std::string key, const std::string *data = nullptr) {
    call x;
    x.label = label;
    x.c = c;
    x.key = std::move(key);
    if (data) {
      x.has_data = true;
      x.data = *data;
    }
    v.push_back(std::move(x));
  };
  const bool pairs = o.value_family;
  const std::string midk = t.empty ? make_key(30) : t.keys[t.n() / 2];
  const std::string k1 = t.n() >= 2 ? t.keys[1] : t.empty ? make_key(20) : t.keys[0];
  const std::string lastk = t.empty ? make_key(30) : t.keys[t.n() - 1];
  const std::string kmiss = t.empty ? make_key(35) : mid_miss(t);
  const std::string zero = "";
  const std::string zz = "z";
  const std::string a = t.empty ? "a" : t.value(0, 0);

  if (o.dupfixed_only && !t.dup) {
    // MULTIPLE family on a plain table: keep only the INCOMPATIBLE probe
    call x;
    x.label = "plain_table";
    x.c = cls::HIT;
    x.key = midk;
    v.push_back(x);
    return v;
  }

  if (!o.key_required && !o.dup_only && !o.value_family) {
    // relative and current-position ops: no arguments
    add("plain", cls::NOKEY, "");
    return v;
  }

  if (pairs) {
    // the pair/value families and LB/UB on a dup table
    const std::string b = t.value(1, 1), c = t.value(1, 2), btw = t.value_between_b_and_c();
    if (!t.empty) {
      add("hit_pair_single", cls::HIT, midk, &a);
      add("hit_pair_multi_mid", cls::HIT, k1, &b);
      add("hit_pair_multi_last", cls::HIT, k1, &c);
      add("pair_between_values", cls::GT, k1, &btw);
      add("key_hit_value_below_all", cls::HIT, k1, &zero);
      add("key_hit_value_above_all", cls::GTV, k1, &zz);
      // the first single-value key, chosen by t.nvals instead of the position parity: the value above it
      // is the single-key miss of the pair/value families, the value below it - the answer of the key's
      // single value (https://github.com/Mithril-mine/libmdbx-devel/issues/674). The single-record table
      // has no single-value key: its only key holds the three values, so there both cells are multi-key
      // ones.
      size_t ksingle = t.n() / 2;
      for (size_t i = 0; i < t.n(); ++i)
        if (t.nvals[i] == 1) {
          ksingle = i;
          break;
        }
      add("key_single_value_above_all", cls::GTV, t.keys[ksingle], &zz);
      add("key_single_value_below_all", cls::HIT, t.keys[ksingle], &zero);
      add("last_key_value_above_all", cls::PASTV, lastk, &zz);
      add("last_record_pair", o.op == MDBX_SET_UPPERBOUND ? cls::LASTHIT : cls::HIT, lastk, &a);
    }
    add("miss_low", cls::GT, kLow, &a);
    add("miss_mid", cls::GT, kmiss, &a);
    add("miss_high", cls::PAST, kHigh, &a);
    // "last_record_pair" must carry the real last value of the last key
    for (auto &x : v)
      if (x.label == "last_record_pair")
        x.data = t.empty ? a : t.value(t.n() - 1, t.nvals[t.n() - 1] - 1);
  } else {
    // LB/UB on a plain table still need a data parameter; the value is ignored for the search
    const std::string *d = (o.op == MDBX_SET_LOWERBOUND || o.op == MDBX_SET_UPPERBOUND) ? &zero : nullptr;
    add("hit_mid", cls::HIT, midk, d);
    add("hit_last", o.op == MDBX_SET_UPPERBOUND ? cls::LASTHIT : cls::HIT, lastk, d);
    add("miss_low", cls::GT, kLow, d);
    add("miss_mid", cls::GT, kmiss, d);
    add("miss_high", cls::PAST, kHigh, d);
    if (t.dup && !t.empty && (o.op == MDBX_SET || o.op == MDBX_SET_KEY || o.op == MDBX_SET_RANGE))
      add("hit_multi", cls::HIT, k1, d);
  }

  // API-caused errors
  if (o.key_required) {
    call x;
    x.label = "key_NULL";
    x.c = cls::NULLKEY;
    x.key_null = true;
    x.has_data = pairs || o.op == MDBX_SET_LOWERBOUND || o.op == MDBX_SET_UPPERBOUND;
    x.data = a;
    v.push_back(x);
    call y;
    y.label = "key_too_long";
    y.c = cls::BADKEY;
    y.key = std::string(maxkey + 1, 'k');
    y.has_data = x.has_data;
    y.data = a;
    v.push_back(y);
  }
  if (o.data_required && !o.dupfixed_only) {
    call x;
    x.label = "data_NULL";
    x.c = cls::DATA_NULL;
    x.key = midk;
    x.data_null = true;
    v.push_back(x);
  }
  if (o.op == MDBX_SET_LOWERBOUND && t.dup && !t.empty) {
    call x;
    x.label = "data_ptr_NULL";
    x.c = cls::DATA_PTR0;
    x.key = k1;
    x.data_ptr0 = true;
    x.has_data = true;
    v.push_back(x);
  }
  if (o.dupfixed_only && t.dup) {
    call x;
    x.label = "data_NULL";
    x.c = cls::DATA_NULL;
    x.key = midk;
    x.data_null = true;
    v.push_back(x);
  }
  return v;
}

// ---------------------------------------------------------------------------------------------
// The runner

struct setup_ctx {
  mdbx::env_managed env;
  std::vector<table> tabs;
  size_t maxkey_plain = 0, maxkey_dup = 0;
  size_t psize = 0;
  int setup_failures = 0;
  int scenarios = 0;

  bool open_env(const char *db) {
    if (env.handle()) /* the shared environment is opened once for all the TESTs */
      return drop_and_refill();
    const auto open = [&] {
      /* The exclusive mode: the unit is single-process and measures cursor
       * mechanics, not cooperative locking - the per-txn OS locking buys it
       * nothing here. On Windows the lck path skips those locks for
       * MDBX_EXCLUSIVE; on POSIX the per-txn ipclock stays, and this unit
       * keeps it uncontended. */
      env = mdbx::env_managed(db,
                              mdbx::env_managed::create_parameters()
                                  .set_geometry(mdbx::geometry(-1, -1, 64 << 20, -1, -1, -1))
                                  .set_file_mode_bits(0644),
                              mdbx::operate_parameters().set_max_maps(16).whole_fragile().write_file_io().exclusive(),
                              false);
    };
    if (mdbx_tst_rc_of(open) != MDBX_SUCCESS)
      return false;
    MDBX_stat st;
    if (mdbx_env_stat_ex(env.handle(), nullptr, &st, sizeof(st)) != MDBX_SUCCESS)
      return false;
    psize = st.ms_psize;
    maxkey_plain = size_t(mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DB_DEFAULTS));
    maxkey_dup = size_t(mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DUPSORT));
    // Tables. Values are sized from the page size so that the "multi" tables get several leaf pages.
    tabs.push_back(make_table("plain_small", false, 5, 4));
    tabs.push_back(make_table("plain_multi", false, 60, psize / 6));
    tabs.push_back(make_table("dup_small", true, 5, 4));
    tabs.push_back(make_table("dup_multi", true, 60, psize / 16));
    /* The INTEGERKEY table: the same shape as plain_small, but the keys are
     * fixed-width integers - the §5.2 row of a wrong-length key (BAD_VALSIZE
     * before any cursor touch) and every other op become measured against it. */
    tabs.push_back(make_table("plain_int", false, 5, 4));
    tabs.back().aux = true;
    tabs.back().integer = true;
    /* The DUPFIXED table: the whole MULTIPLE family of §5.7 (GET/NEXT/PREV/
     * SEEK_AND_GET_MULTIPLE) requires MDBX_DUPFIXED and was @code-only before;
     * every key carries three values, so each batch is a real multi-value one. */
    tabs.push_back(make_table("dupfix_small", true, 5, 4));
    tabs.back().aux = true;
    tabs.back().dupfixed = true;
    for (auto &nv : tabs.back().nvals)
      nv = 3;
    tabs.push_back(make_table("plain_one", false, 1, 4));
    tabs.push_back(make_table("dup_one", true, 1, 4));
    tabs.push_back(make_table("plain_empty", false, 0, 4));
    tabs.push_back(make_table("dup_empty", true, 0, 4));
    return drop_and_refill();
  }

  /* Drops the tables (along with any leftover rows of a previous phase or
   * of a previous binary run) and fills them from scratch, so the per-phase
   * digests stay deterministic for every TEST sharing this environment. */
  bool drop_and_refill() {
    mdbx::txn_managed txn;
    if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
      return false;
    bool ok = true;
    for (auto &t : tabs) {
      if (mdbx_dbi_open(txn.handle(), t.name, dbi_flags(t), &t.dbi) != MDBX_SUCCESS)
        return false;
      if (mdbx_drop(txn.handle(), t.dbi, true) != MDBX_SUCCESS)
        return false;
      if (mdbx_dbi_open(txn.handle(), t.name, dbi_flags(t), &t.dbi) != MDBX_SUCCESS)
        return false;
      fill(txn.handle(), t);
      MDBX_stat ds;
      if (mdbx_dbi_stat(txn.handle(), t.dbi, &ds, sizeof(ds)) != MDBX_SUCCESS)
        return false;
      t.depth = ds.ms_depth;
      if (t.n() > 5 && t.depth < 2)
        ok = false; // the tree must have more than one leaf page
    }
    if (mdbx_tst_rc_of([&] { txn.commit(); }) != MDBX_SUCCESS)
      ok = false;
    const std::string env_line = "CM|env page_size=" + std::to_string(psize) +
                                 " maxkey_plain=" + std::to_string(maxkey_plain) +
                                 " maxkey_dup=" + std::to_string(maxkey_dup) + " setup_ok=" + std::to_string(ok);
    cm_emit(env_line);
    for (const auto &t : tabs) {
      const std::string tl = "CM|table " + std::string(t.name) + " dup=" + std::to_string(t.dup) +
                             " keys=" + std::to_string(t.n()) + " depth=D";
      cm_emit(tl);
    }
    return ok;
  }

  /* Returns the shared environment, opening it (and filling the tables)
   * on the first call: the TESTs of this binary share one environment, and
   * each of them starts by dropping and refilling the tables. */
  static setup_ctx *shared() {
    static setup_ctx x;
    static bool ready = false;
    if (!ready)
      ready = x.open_env(kDb);
    return ready ? &x : nullptr;
  }
};

struct ctx {
  MDBX_env *env = nullptr;
  size_t maxkey_plain = 0, maxkey_dup = 0;
  int setup_failures = 0;
  int scenarios = 0;
};

void print_start(setup_ctx &x, const table &t, const start &s) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    return;
  MDBX_cursor *c = nullptr;
  if (mdbx_cursor_open(txn, t.dbi, &c) == MDBX_SUCCESS) {
    const bool ok = s.run(txn, c, t);
    const probes p = probe(c, &t);
    cm_emit("CM|start tbl=" + std::string(t.name) + " depth=D start=" + s.name + " intended=" + s.intended +
            " setup_ok=" + std::to_string(ok) + " state=" + classify(p, t.dup) + " " + raw(p));
    mdbx_cursor_close(c);
  }
  mdbx_txn_abort(txn);
}

void run_scenario(setup_ctx &x, const table &t, const start &s, const opinfo &o, const call &k) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS) {
    ++x.setup_failures;
    return;
  }
  MDBX_cursor *c = nullptr;
  bool ok = mdbx_cursor_open(txn, t.dbi, &c) == MDBX_SUCCESS;
  std::string s0 = "-";
  if (ok) {
    ok = s.run(txn, c, t);
    if (!ok) {
      ++x.setup_failures;
      g_cm_record.line(std::string("CM|SETUP-FAIL tbl=") + t.name + " start=" + s.name);
    }
    const probes p0 = probe(c, &t);
    s0 = classify(p0, t.dup);
  }
  if (ok) {
    std::string kbuf;
    MDBX_val key = key_val(t, k.key, kbuf), data = {nullptr, 0};
    std::string dstr = k.data;
    if (k.has_data)
      data = val_of(dstr);
    if (k.data_ptr0) {
      data.iov_base = nullptr;
      data.iov_len = 0;
    }
    MDBX_val *kp = k.key_null ? nullptr : &key;
    MDBX_val *dp = k.data_null ? nullptr : &data;
    // The start recipe may have deleted the searched key or value: reclassify such a "hit" as a miss.
    call kc = k;
    if (kc.c == cls::HIT || kc.c == cls::LASTHIT) {
      bool exists;
      if (t.dup && kc.has_data && !kc.data.empty()) {
        MDBX_cursor *tmp = nullptr;
        exists = mdbx_cursor_open(txn, t.dbi, &tmp) == MDBX_SUCCESS;
        if (exists) {
          std::string k2buf;
          MDBX_val k2 = key_val(t, kc.key, k2buf), d2 = val_of(kc.data);
          exists = mdbx_cursor_get(tmp, &k2, &d2, MDBX_GET_BOTH) == MDBX_SUCCESS;
          mdbx_cursor_close(tmp);
        }
      } else {
        std::string k2buf;
        MDBX_val k2 = key_val(t, kc.key, k2buf), d2 = {nullptr, 0};
        exists = mdbx_get(txn, t.dbi, &k2, &d2) == MDBX_SUCCESS;
      }
      if (!exists) {
        std::string k2buf;
        MDBX_val k2 = key_val(t, kc.key, k2buf), d2 = {nullptr, 0};
        kc.c = mdbx_get_equal_or_great(txn, t.dbi, &k2, &d2) == MDBX_NOTFOUND ? cls::PAST : cls::GT;
      }
    } else if ((kc.c == cls::GT || kc.c == cls::PAST) && !(t.dup && kc.has_data)) {
      // the table may be too small for "a key between": decide GT or PAST from the data
      std::string k2buf;
      MDBX_val k2 = key_val(t, kc.key, k2buf), d2 = {nullptr, 0};
      kc.c = mdbx_get_equal_or_great(txn, t.dbi, &k2, &d2) == MDBX_NOTFOUND ? cls::PAST : cls::GT;
    }
    const int rc = mdbx_cursor_get(c, kp, dp, o.op);
    std::string ret;
    if (rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE) {
      ret = "{";
      if (kp)
        ret += key_show(&t, *kp);
      ret += "/";
      if (dp)
        ret += show(*dp);
      ret += "}";
    }
    const probes p1 = probe(c, &t);
    cm_emit("CM|op=" + std::string(o.name) + "|tbl=" + t.name + "|start=" + s.name + "|intended=" + s.intended +
            "|start_state=" + s0 + "|case=" + k.label + "|rc=" + rcname(rc) + "|ret=" + ret + "|" + raw(p1) +
            "|state=" + classify(p1, t.dup));
    ++x.scenarios;
  }
  if (c)
    mdbx_cursor_close(c);
  mdbx_txn_abort(txn);
}

} // namespace

// =============================================================================================
// 1. The full get-op matrix

TEST(ut_cursor_mechanics_measure, get_matrix) {
  /* The environment is shared by all the TESTs of this binary and opened
   * once; each TEST drops and refills the tables it uses. The runtime-limit
   * check truncates the heavy matrix gracefully (the digest assert is
   * skipped for the truncated run) instead of hitting the ctest timeout;
   * the golden_contract_listener fails the unit for the truncation at the
   * end of the run, so the graceful skip bounds the damage without hiding
   * it. */
  setup_ctx *xp = setup_ctx::shared();
  ASSERT_TRUE(xp != nullptr);
  setup_ctx &x = *xp;
  /* the counters of the shared setup are per-test: reset them so the
   * done-line and the digests stay deterministic for every TEST */
  x.setup_failures = 0;
  x.scenarios = 0;
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  cm_begin_phase("get");

  // C-1: every call on an unbound cursor
  {
    MDBX_cursor *u = mdbx_cursor_create(nullptr);
    ASSERT_NE(u, nullptr);
    for (const auto &o : kOps) {
      MDBX_val k = val_of(x.tabs[0].keys[1]), d = {nullptr, 0};
      const int rc = mdbx_cursor_get(u, &k, &d, o.op);
      cm_emit("CM|op=" + std::string(o.name) + "|tbl=unbound|start=U|rc=" + rcname(rc));
    }
    mdbx_cursor_close(u);
  }

  for (const auto &t : x.tabs) {
    const size_t maxkey = t.dup ? x.maxkey_dup : x.maxkey_plain;
    for (const auto &s : kStarts) {
      if (s.for_dup_only && !t.dup)
        continue;
      if (s.for_nonempty_only && t.empty)
        continue;
      const bool one = t.n() == 1;
      if (s.one_only && !one)
        continue;
      if (one && !s.one_only && std::string(s.name) != "N" && std::string(s.name) != "Rlast")
        continue; // the single-record tables are only for N, R on the only record, and D0
      if (!one && !t.empty && s.one_only)
        continue;
      if (std::string(s.name) == "Rlast" && t.empty)
        continue;
      print_start(x, t, s);
      for (const auto &o : kOps) {
        if (o.dup_only && !t.dup)
          continue;
        for (const auto &k : make_calls(o, t, maxkey))
          run_scenario(x, t, s, o, k);
      }
      /* The heaviest phase of this binary: degrade gracefully on the slow
       * runners - when the runtime budget is exhausted the matrix is
       * truncated, the golden digest of this run is not asserted and the
       * test reports itself skipped instead of hitting the ctest timeout;
       * the truncation itself is reported by the golden_contract_listener
       * at the end of the run. */
      if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
        cm_emit("CM|done phase=get TRUNCATED-BY-BUDGET scenarios=" + std::to_string(x.scenarios) +
                " setup_failures=" + std::to_string(x.setup_failures));
        GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT (the get_matrix phase truncated)";
      }
    }
  }
  cm_emit("CM|done phase=get scenarios=" + std::to_string(x.scenarios) +
          " setup_failures=" + std::to_string(x.setup_failures));
  cm_end_phase("get");
  fflush(stdout);
  EXPECT_EQ(x.setup_failures, 0);
}

// =============================================================================================
// 2. put/del post-states

namespace {

void run_mutation(ctx &x, const table &t, const start &s, const char *act, MDBX_put_flags_t put_flags,
                  const std::string &key, const std::string &data, bool via_put) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS) {
    ++x.setup_failures;
    return;
  }
  MDBX_cursor *c = nullptr;
  bool ok = mdbx_cursor_open(txn, t.dbi, &c) == MDBX_SUCCESS;
  if (ok) {
    ok = s.run(txn, c, t);
    if (!ok)
      ++x.setup_failures;
  }
  if (ok) {
    std::string kbuf;
    MDBX_val k = key_val(t, key, kbuf), d = val_of(data);
    int rc;
    if (via_put)
      rc = mdbx_cursor_put(c, &k, &d, put_flags);
    else
      rc = mdbx_cursor_del(c, put_flags);
    MDBX_stat ds;
    std::string stat = "-";
    if (mdbx_dbi_stat(txn, t.dbi, &ds, sizeof(ds)) == MDBX_SUCCESS)
      stat = "items=" + std::to_string(ds.ms_entries) + " depth=" + std::to_string(ds.ms_depth);
    const probes p1 = probe(c);
    cm_emit("CM|phase=mutation|tbl=" + std::string(t.name) + "|start=" + s.name + "|act=" + act +
            "|arg=" + key.substr(0, 10) + "/" + show(d) + "|rc=" + rcname(rc) + "|" + raw(p1) + "|" +
            classify(p1, t.dup) + "|" + stat);
    ++x.scenarios;
  }
  if (c)
    mdbx_cursor_close(c);
  mdbx_txn_abort(txn);
}

} // namespace

TEST(ut_cursor_mechanics_measure, put_del) {
  setup_ctx *xp = setup_ctx::shared();
  ASSERT_TRUE(xp != nullptr);
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }

  ctx x;
  x.env = xp->env.handle();
  cm_begin_phase("put_del");

  MDBX_stat st;
  ASSERT_EQ(mdbx_env_stat_ex(x.env, nullptr, &st, sizeof(st)), MDBX_SUCCESS);
  const size_t psize = st.ms_psize;
  std::vector<table> tabs;
  tabs.push_back(make_table("plain_small", false, 5, 4));
  tabs.push_back(make_table("plain_multi", false, 60, psize / 6));
  tabs.push_back(make_table("dup_small", true, 5, 4));
  tabs.push_back(make_table("plain_empty", false, 0, 4));
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    for (auto &t : tabs) {
      ASSERT_EQ(mdbx_dbi_open(txn, t.name, t.dup ? (MDBX_CREATE | MDBX_DUPSORT) : MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
      fill(txn, t);
      MDBX_stat ds;
      ASSERT_EQ(mdbx_dbi_stat(txn, t.dbi, &ds, sizeof(ds)), MDBX_SUCCESS);
      t.depth = ds.ms_depth;
    }
    ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
  }
  /* a service line: the record-only write keeps it out of the put_del digest */
  g_cm_record.line("CM|env page_size=" + std::to_string(psize));

  // put argument sets: a new key between, an existing key, the tail key, beyond the tail
  struct pvar {
    const char *name;
    MDBX_put_flags_t flags;
    int which; // 0 = new mid key, 1 = existing key, 2 = beyond-last key, 3 = new value under an existing dup key,
               // 4 = the last record's key (from the Xb start the eof-zone gate answers NOTFOUND for every CURRENT leg)
    const char *data;
  };
  const pvar pvars[] = {
      {"upsert_new", MDBX_UPSERT, 0, "x"},
      {"upsert_same", MDBX_UPSERT, 1, nullptr}, // the existing data, resolved per table
      {"upsert_diff", MDBX_UPSERT, 1, "z"},
      {"noover_new", MDBX_NOOVERWRITE, 0, "x"},
      {"noover_existing", MDBX_NOOVERWRITE, 1, "z"},
      {"current_same", MDBX_CURRENT, 1, nullptr},
      {"current_diff", MDBX_CURRENT, 1, "zz"},
      {"current_last", MDBX_CURRENT, 4, nullptr}, // the existing data of the last record, resolved per table
      {"append_tail", MDBX_APPEND, 2, "x"},
      {"append_nontail", MDBX_APPEND, 0, "x"},
  };
  /* Xr_fromN and Xub_lastrec add the past-the-end starts to the mutation
   * matrix: put(MDBX_CURRENT) from Xb answers NOTFOUND like from Xa - the
   * eof-zone gate refuses the CURRENT read before any key compare or write
   * (the current_last/current_same/current_diff cases, the §5.12 row; before
   * #691 the plain table answered the same-data SUCCESS and a mismatch
   * EKEYMISMATCH, the dup one ENODATA via the nested del); del answers
   * ENODATA from both (the §5.12/§5.13 rows) - measured on the plain and
   * the dup table alike. */
  const char *const put_start_list[] = {"N",    "Rfirst", "Rmid",     "Rlast",      "E_afterNEXT",
                                        "Hmid", "Dmid",   "Xr_fromN", "Xub_lastrec"};

  for (const auto &t : tabs) {
    for (const char *sn : put_start_list) {
      const start *s = nullptr;
      for (const auto &cand : kStarts)
        if (std::string(cand.name) == sn) {
          s = &cand;
          break;
        }
      ASSERT_NE(s, nullptr);
      if (s->for_nonempty_only && t.empty)
        continue;
      if (std::string(sn) == "Dmid" && t.empty)
        continue;
      if (std::string(sn) == "E_afterNEXT" && (t.empty || t.n() < 2))
        continue;
      for (const auto &pv : pvars) {
        if (pv.which == 3 && !t.dup)
          continue;
        std::string key, data;
        if (t.empty) {
          key = make_key(30);
          data = pv.data ? pv.data : "x";
        } else {
          switch (pv.which) {
          case 0:
            key = mid_miss(t);
            break;
          case 1:
            key = t.keys[t.n() / 2];
            break;
          case 2:
            key = make_key(size_t(-1)); // replaced below with last+step
            {
              size_t v = 0;
              sscanf(t.keys[t.n() - 1].c_str() + 1, "%zu", &v);
              key = make_key(v + 10);
            }
            break;
          case 4:
            key = t.keys[t.n() - 1];
            break;
          default:
            key = t.keys[1];
            break;
          }
          if (std::string(pv.name) == "upsert_same" || std::string(pv.name) == "current_same")
            data = t.value(t.n() / 2, 0);
          else if (std::string(pv.name) == "current_last")
            data = t.value(t.n() - 1, t.dup ? t.nvals[t.n() - 1] - 1 : 0); // the last record's own data
          else
            data = pv.data;
        }
        run_mutation(x, t, *s, pv.name, pv.flags, key, data, true);
      }
      // del variants
      run_mutation(x, t, *s, "del_current", MDBX_CURRENT, t.empty ? make_key(30) : t.keys[t.n() / 2], "", false);
      if (t.dup)
        run_mutation(x, t, *s, "del_alldups", MDBX_ALLDUPS, t.keys[1], "", false);
      run_mutation(x, t, *s, "del_after_eof", MDBX_CURRENT, kHigh, "", false);
    }
  }
  cm_emit("CM|done phase=put_del scenarios=" + std::to_string(x.scenarios) +
          " setup_failures=" + std::to_string(x.setup_failures));
  cm_end_phase("put_del");
  fflush(stdout);
  EXPECT_EQ(x.setup_failures, 0);
}

// =============================================================================================
// 3. multi-cursor effects: mutations and structural events seen by other cursors

namespace {

struct mcs {
  MDBX_env *env = nullptr;
  MDBX_dbi dbi = 0;
  int scenarios = 0;

  ~mcs() {
    // the env is owned by the shared setup_ctx of the TESTs, not by this struct
    env = nullptr;
    dbi = 0;
  }
};

std::string state_of(MDBX_cursor *c, bool dup) {
  const probes p = probe(c);
  return classify(p, dup) + " [" + raw(p) + "]";
}

void mc_print(const char *id, const char *tbl, const char *act, MDBX_cursor *b, MDBX_cursor *cc, bool dup,
              MDBX_txn *txn, MDBX_dbi d) {
  MDBX_stat ds;
  std::string stat = "-";
  if (mdbx_dbi_stat(txn, d, &ds, sizeof(ds)) == MDBX_SUCCESS)
    stat = "items=" + std::to_string(ds.ms_entries) + " depth=" + std::to_string(ds.ms_depth);
  cm_emit("CM|phase=mc|id=" + std::string(id) + "|tbl=" + tbl + "|act=" + act + "|stat=" + stat +
          "|B=" + state_of(b, dup) + "|C=" + (cc ? state_of(cc, dup) : "-"));
  (void)txn;
}

bool mc_open_all(MDBX_txn *txn, MDBX_dbi dbi, MDBX_cursor **a, MDBX_cursor **b, MDBX_cursor **c) {
  if (mdbx_cursor_open(txn, dbi, a) != MDBX_SUCCESS)
    return false;
  if (mdbx_cursor_open(txn, dbi, b) != MDBX_SUCCESS)
    return false;
  if (c && mdbx_cursor_open(txn, dbi, c) != MDBX_SUCCESS)
    return false;
  return true;
}

} // namespace

TEST(ut_cursor_mechanics_measure, multicursor) {
  setup_ctx *xp = setup_ctx::shared();
  ASSERT_TRUE(xp != nullptr);
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }

  mcs x;
  x.env = xp->env.handle();
  MDBX_stat st;
  ASSERT_EQ(mdbx_env_stat_ex(x.env, nullptr, &st, sizeof(st)), MDBX_SUCCESS);
  const size_t pad = st.ms_psize / 6;
  cm_begin_phase("mc");

  // ---------------------------------------------------------------- mc-1: leaf split seen by other cursors
  {
    table t = make_table("mc_plain_multi", false, 60, pad);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr, *c = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, &c));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[1])));
    ASSERT_TRUE(OK_(cget(t, c, MDBX_SET, t.keys[t.n() - 1])));
    mc_print("mc-1-before", t.name, "-", b, c, t.dup, txn, t.dbi);
    // insert enough mid keys to force at least one leaf split
    int inserted = 0;
    for (int i = 0; i < 40; ++i) {
      char buf[16];
      snprintf(buf, sizeof(buf), "n%04d~", 100 + i);
      const std::string ks(buf), dv(std::string(pad, 'x'));
      MDBX_val k = val_of(ks), d = val_of(dv);
      if (mdbx_cursor_put(a, &k, &d, MDBX_UPSERT) == MDBX_SUCCESS)
        ++inserted;
    }
    std::string act = "put_n0001..n0139_inserted=" + std::to_string(inserted);
    mc_print("mc-1-after", t.name, act.c_str(), b, c, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-2: root split seen by other cursors
  {
    table t = make_table("mc_dup_rootsplit", true, 40, pad);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[0])));
    MDBX_stat before;
    ASSERT_EQ(mdbx_dbi_stat(txn, t.dbi, &before, sizeof(before)), MDBX_SUCCESS);
    mc_print("mc-2-before", t.name, "-", b, nullptr, t.dup, txn, t.dbi);
    for (int i = 0; i < 1500; ++i) {
      char buf[16];
      snprintf(buf, sizeof(buf), "n%04d~", 100 + i);
      const std::string ks(buf), dv(std::string(pad, 'x'));
      MDBX_val k = val_of(ks), d = val_of(dv);
      mdbx_cursor_put(a, &k, &d, MDBX_UPSERT);
    }
    MDBX_stat after;
    ASSERT_EQ(mdbx_dbi_stat(txn, t.dbi, &after, sizeof(after)), MDBX_SUCCESS);
    std::string act = "put_n_x1500 depth " + std::to_string(before.ms_depth) + "->" + std::to_string(after.ms_depth);
    mc_print("mc-2-after", t.name, act.c_str(), b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-3: merge/rebalance seen by other cursors
  {
    table t = make_table("mc_plain_merge", false, 60, pad);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[t.n() - 1])));
    mc_print("mc-3-before", t.name, "-", b, nullptr, t.dup, txn, t.dbi);
    for (size_t i = 0; i < 30; ++i) {
      MDBX_val k = val_of(t.keys[i]);
      ASSERT_EQ(mdbx_del(txn, t.dbi, &k, nullptr), MDBX_SUCCESS);
    }
    mc_print("mc-3-after", t.name, "del_k00010..k00300", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-4: other cursor ON the deleted slot
  {
    table t = make_table("mc_del_same", false, 20, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[5])));
    mc_print("mc-4-before", t.name, "-", b, nullptr, t.dup, txn, t.dbi);
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[5])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS);
    mc_print("mc-4-after", t.name, "del_same_slot", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-5: other cursor right of the deleted slot
  {
    table t = make_table("mc_del_right", false, 20, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[6])));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[5])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS);
    mc_print("mc-5-after", t.name, "del_left_neighbor", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-6: deleting the last record, B behind it
  {
    table t = make_table("mc_del_last", false, 20, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[t.n() - 1])));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[t.n() - 2])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS); // now b sits past the new tail
    mc_print("mc-6-after", t.name, "del_below_b", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-7: emptying the tree under a positioned cursor
  {
    table t = make_table("mc_empty_tree", false, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[3])));
    ASSERT_TRUE(OK_(cmove(a, MDBX_FIRST)));
    for (size_t i = 0; i < t.n(); ++i)
      ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS);
    mc_print("mc-7-after", t.name, "del_all", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-8: dup value deleted under a parked cursor
  {
    table t = make_table("mc_dup_valdel", true, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[1]))); // keys[1] has three values
    ASSERT_TRUE(OK_(cmove(b, MDBX_NEXT_DUP)));         // parked on the second value
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[1]))); // a on the first value
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS);
    mc_print("mc-8-after", t.name, "del_first_value_under_b", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-9: whole dupset deleted under a parked cursor
  {
    table t = make_table("mc_dup_alldups", true, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[1])));
    ASSERT_TRUE(OK_(cmove(b, MDBX_NEXT_DUP)));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[1])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_ALLDUPS), MDBX_SUCCESS);
    mc_print("mc-9-after", t.name, "alldups_under_b", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-10: append past a parked cursor at the tail
  {
    table t = make_table("mc_append_tail", false, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[t.n() - 1])));
    const std::string ks(make_key(99999)), dv("x");
    MDBX_val k = val_of(ks), d = val_of(dv);
    ASSERT_EQ(mdbx_cursor_put(a, &k, &d, MDBX_APPEND), MDBX_SUCCESS);
    mc_print("mc-10-after", t.name, "append_tail", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-11: nested txn, commit keeps the child position
  {
    table t = make_table("mc_nested_commit", false, 10, 4);
    MDBX_txn *parent = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &parent), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(parent, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(parent, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(parent, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[3])));
    MDBX_txn *child = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, parent, MDBX_TXN_READWRITE, &child), MDBX_SUCCESS);
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[3]))); // the cursor transparently works in the child
    const std::string dchild("child");
    MDBX_val k = val_of(t.keys[3]), d = val_of(dchild);
    ASSERT_EQ(mdbx_cursor_put(b, &k, &d, MDBX_CURRENT), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_txn_commit(child), MDBX_SUCCESS);
    mc_print("mc-11-after", t.name, "nested_commit_put_current", b, nullptr, t.dup, parent, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(parent);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-12: nested txn, abort restores the shadow
  {
    table t = make_table("mc_nested_abort", false, 10, 4);
    MDBX_txn *parent = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &parent), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(parent, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(parent, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(parent, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[3])));
    MDBX_txn *child = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, parent, MDBX_TXN_READWRITE, &child), MDBX_SUCCESS);
    MDBX_val k = val_of(t.keys[3]);
    ASSERT_EQ(mdbx_del(child, t.dbi, &k, nullptr), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_txn_abort(child), MDBX_SUCCESS);
    mc_print("mc-12-after", t.name, "nested_abort_del", b, nullptr, t.dup, parent, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(parent);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-13: cursor survives the transaction end
  {
    table t = make_table("mc_keep", false, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[3])));
    ASSERT_EQ(mdbx_txn_commit(txn), MDBX_SUCCESS);
    mc_print("mc-13-after", t.name, "txn_commit_keep", b, nullptr, t.dup, txn, t.dbi);
    // renew into a fresh txn
    MDBX_txn *txn2 = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn2), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_renew(txn2, b), MDBX_SUCCESS);
    mc_print("mc-13-renewed", t.name, "renew", b, nullptr, t.dup, txn2, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn2);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-14: three cursors around a mid-table insert
  {
    table t = make_table("mc_three", false, 30, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr, *c = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, &c));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[2])));
    ASSERT_TRUE(OK_(cget(t, c, MDBX_SET, t.keys[8])));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[4])));
    const std::string kmid(mid_miss(t)), dv("x");
    MDBX_val k = val_of(kmid), d = val_of(dv);
    ASSERT_EQ(mdbx_cursor_put(a, &k, &d, MDBX_UPSERT), MDBX_SUCCESS);
    mc_print("mc-14-after", t.name, "put_mid_between_b_and_c", b, c, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-15: delete_range under other cursors
  {
    table t = make_table("mc_delrange", true, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[5])));
    ASSERT_TRUE(OK_(cmove(b, MDBX_NEXT_DUP)));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[1])));
    ASSERT_TRUE(OK_(cmove(a, MDBX_NEXT_DUP))); // begin after the first value of keys[1]
    MDBX_cursor *rend = nullptr;
    ASSERT_TRUE(mdbx_cursor_open(txn, t.dbi, &rend) == MDBX_SUCCESS);
    ASSERT_TRUE(OK_(cget(t, rend, MDBX_SET, t.keys[7])));
    ASSERT_TRUE(OK_(cmove(rend, MDBX_LAST_DUP)));
    uint64_t affected = 0;
    ASSERT_EQ(mdbx_cursor_delete_range(a, rend, true, &affected), MDBX_SUCCESS);
    mc_print("mc-15-after", t.name, ("delete_range_covering_b affected=" + std::to_string(affected)).c_str(), b,
             nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_cursor_close(rend);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-16: a single-value key below the last
  // deleted while another cursor sits on the last key's last value: the
  // deleted key is not the last one, so b stays where it was - on the last
  // key, whose values are untouched
  {
    table t = make_table("mc_dup_dellast", true, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[t.n() - 1])));
    ASSERT_TRUE(OK_(cmove(b, MDBX_LAST_DUP)));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[t.n() - 2])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_CURRENT), MDBX_SUCCESS); // deletes a single-value key that is not the last
    mc_print("mc-16-after", t.name, "del_below_b_dup", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  // ---------------------------------------------------------------- mc-17: the whole dupset of the LAST key
  // deleted under a parked cursor: the new last key (keys[n-2]) carries one
  // value, so the parked cursor lands in the Xb class, not Xv
  {
    table t = make_table("mc_dup_xv", true, 10, 4);
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env, nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_dbi_open(txn, t.name, MDBX_CREATE | MDBX_DUPSORT, &t.dbi), MDBX_SUCCESS);
    fill(txn, t);
    MDBX_cursor *a = nullptr, *b = nullptr;
    ASSERT_TRUE(mc_open_all(txn, t.dbi, &a, &b, nullptr));
    ASSERT_TRUE(OK_(cget(t, b, MDBX_SET, t.keys[t.n() - 1]))); // the last key, three values
    ASSERT_TRUE(OK_(cmove(b, MDBX_LAST_DUP)));
    ASSERT_TRUE(OK_(cget(t, a, MDBX_SET, t.keys[t.n() - 1])));
    ASSERT_EQ(mdbx_cursor_del(a, MDBX_ALLDUPS), MDBX_SUCCESS); // its whole dupset vanishes
    mc_print("mc-17-after", t.name, "alldups_last_key_under_b", b, nullptr, t.dup, txn, t.dbi);
    mdbx_cursor_close(a);
    mdbx_cursor_close(b);
    mdbx_txn_abort(txn);
    ++x.scenarios;
  }

  cm_emit("CM|done phase=mc scenarios=" + std::to_string(x.scenarios));
  cm_end_phase("mc");
  fflush(stdout);
}

// =============================================================================================
// 4. bunch_delete actions

namespace {

void run_bunch(setup_ctx &x, const table &t, const start &s, MDBX_bunch_action_t action, const char *aname) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS) {
    ++x.setup_failures;
    return;
  }
  MDBX_cursor *c = nullptr;
  bool ok = mdbx_cursor_open(txn, t.dbi, &c) == MDBX_SUCCESS;
  if (ok) {
    ok = s.run(txn, c, t);
    if (!ok)
      ++x.setup_failures;
  }
  if (ok) {
    uint64_t affected = 0;
    const int rc = mdbx_cursor_bunch_delete(c, action, &affected);
    MDBX_stat ds;
    std::string stat = "-";
    if (mdbx_dbi_stat(txn, t.dbi, &ds, sizeof(ds)) == MDBX_SUCCESS)
      stat = "items=" + std::to_string(ds.ms_entries) + " depth=" + std::to_string(ds.ms_depth);
    const probes p1 = probe(c);
    cm_emit("CM|phase=bunch|tbl=" + std::string(t.name) + "|start=" + s.name + "|action=" + aname +
            "|rc=" + rcname(rc) + "|affected=" + std::to_string((unsigned long long)affected) + "|" + raw(p1) +
            "|state=" + classify(p1, t.dup) + "|" + stat);
    ++x.scenarios;
  }
  if (c)
    mdbx_cursor_close(c);
  mdbx_txn_abort(txn);
}

} // namespace

TEST(ut_cursor_mechanics_measure, bunch_delete) {
  setup_ctx *xp = setup_ctx::shared();
  ASSERT_TRUE(xp != nullptr);
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }

  setup_ctx &x = *xp;
  /* the counters of the shared setup are per-test: reset them so the
   * done-line and the digests stay deterministic for every TEST */
  x.setup_failures = 0;
  x.scenarios = 0;
  cm_begin_phase("bunch");

  const struct {
    MDBX_bunch_action_t action;
    const char *name;
  } actions[] = {
      {MDBX_DELETE_CURRENT_VALUE, "DELETE_CURRENT_VALUE"},
      {MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING, "MULTIVAL_BEFORE_EXCLUDING"},
      {MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING, "MULTIVAL_BEFORE_INCLUDING"},
      {MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING, "MULTIVAL_AFTER_INCLUDING"},
      {MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING, "MULTIVAL_AFTER_EXCLUDING"},
      {MDBX_DELETE_CURRENT_MULTIVAL_ALL, "MULTIVAL_ALL"},
      {MDBX_DELETE_BEFORE_EXCLUDING, "DELETE_BEFORE_EXCLUDING"},
      {MDBX_DELETE_BEFORE_INCLUDING, "DELETE_BEFORE_INCLUDING"},
      {MDBX_DELETE_AFTER_INCLUDING, "DELETE_AFTER_INCLUDING"},
      {MDBX_DELETE_AFTER_EXCLUDING, "DELETE_AFTER_EXCLUDING"},
      {MDBX_DELETE_WHOLE, "DELETE_WHOLE"},
  };
  // NOTE: the phase characterizes the positioned starts alone - R on the
  // plain tables, R.Vm/R.Vn on the DUPSORT ones - and never starts from N
  // or from any edge state. For every action but DELETE_WHOLE a fresh (N)
  // cursor is refused with MDBX_ENODATA by the admission guard before any
  // deletion (5.15; DELETE_WHOLE needs no record), as is every state
  // without the record the action acts on; the edge states of a cursor -
  // after a delete, hollow, past the end, fresh - are the cut_state_matrix
  // of delete-range-contracts, which pins the admission of each action of
  // the cut APIs to the record of its own scope
  // (https://github.com/Mithril-mine/libmdbx-devel/issues/670). The lines of
  // the last-record starts show the cursor an *_AFTER_EXCLUDING action leaves
  // with nothing after the current record; nothing_after_keeps_cursor_usable
  // of the same unit pins it from a seek and from MDBX_LAST alike
  // (https://github.com/Mithril-mine/libmdbx-devel/issues/814).
  const char *const starts[] = {"Rfirst", "Rmid", "Rlast", "Rvm", "Rvn"};

  for (const auto &t : x.tabs) {
    if (t.empty || t.aux)
      continue; // the aux tables serve the get phase (5.2/5.7); the bunch matrix stays "plain and dup" (5.15)
    for (const char *sn : starts) {
      const start *s = nullptr;
      for (const auto &cand : kStarts)
        if (std::string(cand.name) == sn) {
          s = &cand;
          break;
        }
      ASSERT_NE(s, nullptr);
      if (s->for_dup_only && !t.dup)
        continue;
      if (t.n() < 2 && (std::string(sn) == "Rvm" || std::string(sn) == "Rvn"))
        continue; // the R.Vm/Vn recipes need keys[1]
      for (const auto &a : actions) {
        if ((a.action == MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING ||
             a.action == MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING ||
             a.action == MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING ||
             a.action == MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING ||
             a.action == MDBX_DELETE_CURRENT_MULTIVAL_ALL) &&
            !t.dup)
          continue; // multival actions are DUPSORT-only
        run_bunch(x, t, *s, a.action, a.name);
      }
    }
  }
  cm_emit("CM|done phase=bunch scenarios=" + std::to_string(x.scenarios) +
          " setup_failures=" + std::to_string(x.setup_failures));
  cm_end_phase("bunch");
  fflush(stdout);
  EXPECT_EQ(x.setup_failures, 0);
}

// =============================================================================================
// 5. put flags, lifecycle corners

namespace {

void probe_print(MDBX_env *env, const char *phase, const char *id, const char *tbl, const char *act, MDBX_cursor *c,
                 bool dup, MDBX_txn *txn, MDBX_dbi d, int rc) {
  MDBX_stat ds;
  std::string stat = "-";
  if (txn && mdbx_dbi_stat(txn, d, &ds, sizeof(ds)) == MDBX_SUCCESS)
    stat = "items=" + std::to_string(ds.ms_entries);
  const probes p = c ? probe(c) : probes{};
  const std::string stt = c ? (classify(p, dup) + " [" + raw(p) + "]") : "-";
  cm_emit("CM|phase=" + std::string(phase) + "|id=" + id + "|tbl=" + tbl + "|act=" + act + "|rc=" + rcname(rc) + "|" +
          stt + "|stat=" + stat);
  (void)env;
}

} // namespace

TEST(ut_cursor_mechanics_measure, put_flags_lifecycle) {
  setup_ctx *xp = setup_ctx::shared();
  ASSERT_TRUE(xp != nullptr);
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }

  setup_ctx &x = *xp;
  /* the counters of the shared setup are per-test: reset them so the
   * done-line and the digests stay deterministic for every TEST */
  x.setup_failures = 0;
  x.scenarios = 0;
  cm_begin_phase("put_flags_lifecycle");
  const table &dup = x.tabs[2]; // dup_small
  const table &plain = x.tabs[0];

  // --- RESERVE: plain ok, DUPSORT INCOMPATIBLE
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
    const std::string ks(mid_miss(plain)), dv("r");
    MDBX_val k = val_of(ks), d = val_of(dv);
    const int rc_reserve = mdbx_cursor_put(c, &k, &d, MDBX_RESERVE);
    if (rc_reserve == MDBX_SUCCESS && d.iov_base)
      memset(d.iov_base, 'R', d.iov_len); // the reserved space is the caller's to fill
    probe_print(x.env.handle(), "putflag", "reserve_plain", plain.name, "RESERVE_new", c, false, txn, plain.dbi,
                rc_reserve);
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, dup.dbi, &c), MDBX_SUCCESS);
    const std::string ks(mid_miss(dup)), dv("r");
    MDBX_val k = val_of(ks), d = val_of(dv);
    const int rc_reserve = mdbx_cursor_put(c, &k, &d, MDBX_RESERVE);
    if (rc_reserve == MDBX_SUCCESS && d.iov_base)
      memset(d.iov_base, 'R', d.iov_len);
    probe_print(x.env.handle(), "putflag", "reserve_dup", dup.name, "RESERVE_new", c, true, txn, dup.dbi, rc_reserve);
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  // --- MULTIPLE without DUPFIXED
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, dup.dbi, &c), MDBX_SUCCESS);
    const std::string dv(std::string(dup.pad, 'm'));
    MDBX_val k = val_of(dup.keys[1]);
    MDBX_val d = val_of(dv);
    probe_print(x.env.handle(), "putflag", "multiple_nodupfix", dup.name, "MULTIPLE_batch", c, true, txn, dup.dbi,
                mdbx_cursor_put(c, &k, &d, MDBX_MULTIPLE));
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  // --- CURRENT from non-filled states; NOOVERWRITE existing (KEYEXIST vs EKEYMISMATCH); APPEND key == last
  const char *const cur_starts[] = {"N", "Hmid", "Rmid", "Rlast", "E_afterNEXT"};
  for (const char *sn : cur_starts) {
    const start *s = nullptr;
    for (const auto &cand : kStarts)
      if (std::string(cand.name) == sn) {
        s = &cand;
        break;
      }
    ASSERT_NE(s, nullptr);
    {
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
      MDBX_cursor *c = nullptr;
      ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
      ASSERT_TRUE(s->run(txn, c, plain));
      const std::string ks(plain.keys[plain.n() / 2]), ds("same");
      MDBX_val k = val_of(ks), d = val_of(ds);
      const int rc = mdbx_cursor_put(c, &k, &d, MDBX_CURRENT);
      probe_print(x.env.handle(), "putflag", ("current_from_" + std::string(sn)).c_str(), plain.name, "CURRENT", c,
                  false, txn, plain.dbi, rc);
      mdbx_cursor_close(c);
      mdbx_txn_abort(txn);
    }
    {
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
      MDBX_cursor *c = nullptr;
      ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
      ASSERT_TRUE(s->run(txn, c, plain));
      const std::string ks(plain.keys[plain.n() / 2]), ds("zz");
      MDBX_val k = val_of(ks), d = val_of(ds);
      const int rc = mdbx_cursor_put(c, &k, &d, MDBX_NOOVERWRITE);
      probe_print(x.env.handle(), "putflag", ("noover_existing_from_" + std::string(sn)).c_str(), plain.name,
                  "NOOVERWRITE", c, false, txn, plain.dbi, rc);
      mdbx_cursor_close(c);
      mdbx_txn_abort(txn);
    }
    {
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
      MDBX_cursor *c = nullptr;
      ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
      ASSERT_TRUE(s->run(txn, c, plain));
      const std::string ks(plain.keys[plain.n() - 1]), ds("eq");
      MDBX_val k = val_of(ks), d = val_of(ds);
      const int rc = mdbx_cursor_put(c, &k, &d, MDBX_APPEND);
      probe_print(x.env.handle(), "putflag", ("append_key_equal_last_from_" + std::string(sn)).c_str(), plain.name,
                  "APPEND", c, false, txn, plain.dbi, rc);
      mdbx_cursor_close(c);
      mdbx_txn_abort(txn);
    }
  }
  // --- ALLDUPS without CURRENT on a plain table
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
    ASSERT_TRUE(OK_(cget(plain, c, MDBX_SET, plain.keys[1])));
    const std::string dz("z");
    MDBX_val k = val_of(plain.keys[1]), d = val_of(dz);
    probe_print(x.env.handle(), "putflag", "alldups_plain", plain.name, "ALLDUPS_put", c, false, txn, plain.dbi,
                mdbx_cursor_put(c, &k, &d, MDBX_ALLDUPS));
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  // --- ALLDUPS without CURRENT on a DUPSORT table: the two §5.12 cases the
  // plain twin above cannot reach - the equal single value of a plain node
  // (keys[0] carries one value) writes nothing and answers MDBX_SUCCESS
  // (MDBX_KEYEXIST only when the call also carries MDBX_NODUPDATA - the
  // cursor-put-alldups-equal-single-kept branch), while a multi-value dupset
  // (keys[1] carries three) is replaced wholesale
  // (the alldups-single-value-gh0688 unit pins the legs; here the dup cells
  // join the measurement)
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, dup.dbi, &c), MDBX_SUCCESS);
    ASSERT_TRUE(OK_(cget(dup, c, MDBX_SET, dup.keys[0])));
    const std::string same(dup.value(0, 0));
    MDBX_val k = val_of(dup.keys[0]), d = val_of(same);
    probe_print(x.env.handle(), "putflag", "alldups_dup_single_equal", dup.name, "ALLDUPS_put_equal", c, true, txn,
                dup.dbi, mdbx_cursor_put(c, &k, &d, MDBX_ALLDUPS));
    const std::string dz("z");
    MDBX_val k2 = val_of(dup.keys[1]), d2 = val_of(dz);
    probe_print(x.env.handle(), "putflag", "alldups_dup_multi_replace", dup.name, "ALLDUPS_put_replace", c, true, txn,
                dup.dbi, mdbx_cursor_put(c, &k2, &d2, MDBX_ALLDUPS));
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  // --- lifecycle: copy from U; invalid op; GC-table get in a read txn; get_batch from N/Hmid/Rmid/E_afterNEXT/Dmid
  {
    MDBX_cursor *u = mdbx_cursor_create(nullptr);
    ASSERT_NE(u, nullptr);
    MDBX_cursor *dst = mdbx_cursor_create(nullptr);
    probe_print(x.env.handle(), "lifecycle", "copy_from_unbound", "-", "copy_U", dst, false, nullptr, 0,
                mdbx_cursor_copy(u, dst));
    MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
    probe_print(x.env.handle(), "lifecycle", "invalid_op", "-", "op=999", u, false, nullptr, 0,
                mdbx_cursor_get(u, &k, &d, (MDBX_cursor_op)999));
    mdbx_cursor_close(dst);
    mdbx_cursor_close(u);
  }
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_RDONLY, &txn), MDBX_SUCCESS);
    MDBX_dbi free_dbi = 0;
    ASSERT_EQ(mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &free_dbi), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, free_dbi, &c), MDBX_SUCCESS);
    MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
    /* The stat is omitted here on purpose: the FREE_DBI entry count reflects
     * the environment's lifetime (it grows with every committed transaction
     * of the shared environment) and would make the phase digest depend on
     * the run history instead of the cursor behavior. */
    probe_print(x.env.handle(), "lifecycle", "gc_get_read", "FREE_DBI", "FIRST", c, false, nullptr, free_dbi,
                mdbx_cursor_get(c, &k, &d, MDBX_FIRST));
    mdbx_cursor_close(c);
    mdbx_txn_abort(txn);
  }
  {
    // get_batch from the discriminating states. Dmid (a real D start: the
    // delete leaves records behind) covers the after-delete class - the D0
    // start empties a table and so is reserved for the one-record tables
    const char *const gb_starts[] = {"N", "Hmid", "Rmid", "E_afterNEXT", "Dmid"};
    for (const char *sn : gb_starts) {
      const start *s = nullptr;
      for (const auto &cand : kStarts)
        if (std::string(cand.name) == sn) {
          s = &cand;
          break;
        }
      ASSERT_NE(s, nullptr);
      MDBX_txn *txn = nullptr;
      ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
      MDBX_cursor *c = nullptr;
      ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
      ASSERT_TRUE(s->run(txn, c, plain));
      size_t count = 0;
      MDBX_val pairs[6];
      pairs[0] = {nullptr, 0};
      const int rc = mdbx_cursor_get_batch(c, &count, pairs, 6, MDBX_NEXT);
      std::string got;
      if (rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE)
        got = "first_pair=" + show(pairs[0]) + "/" + show(pairs[1]) + " n=" + std::to_string(count);
      cm_emit("CM|phase=batch|tbl=plain_small|start=" + std::string(sn) + "|rc=" + rcname(rc) + "|" + got);
      mdbx_cursor_close(c);
      mdbx_txn_abort(txn);
      ++x.scenarios;
    }
  }
  // --- release_all_cursors_ex: unbind=true keeps objects ready4dispose
  {
    MDBX_txn *txn = nullptr;
    ASSERT_EQ(mdbx_txn_begin(x.env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), MDBX_SUCCESS);
    MDBX_cursor *c = nullptr;
    ASSERT_EQ(mdbx_cursor_open(txn, plain.dbi, &c), MDBX_SUCCESS);
    ASSERT_TRUE(OK_(cget(plain, c, MDBX_SET, plain.keys[1])));
    size_t count = 0;
    ASSERT_EQ(mdbx_txn_release_all_cursors_ex(txn, true, &count), MDBX_SUCCESS);
    MDBX_val k = {nullptr, 0}, d = {nullptr, 0};
    const int rc = mdbx_cursor_get(c, &k, &d, MDBX_FIRST);
    cm_emit("CM|phase=lifecycle|id=release_all_unbind|rc=" + rcname(rc));
    mdbx_txn_abort(txn);
    mdbx_cursor_close(c);
    ++x.scenarios;
  }
  cm_emit("CM|done phase=put_flags_lifecycle scenarios=" + std::to_string(x.scenarios) +
          " setup_failures=" + std::to_string(x.setup_failures));
  cm_end_phase("put_flags_lifecycle");
  fflush(stdout);
  EXPECT_EQ(x.setup_failures, 0);
}
