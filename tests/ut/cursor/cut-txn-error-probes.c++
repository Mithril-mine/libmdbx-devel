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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/scoped-env.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* The transaction-poisoning contract of the cut APIs, mdbx_cursor_bunch_delete() and
 * mdbx_cursor_delete_range() (issue https://github.com/Mithril-mine/libmdbx-devel/issues/670):
 * a cut cannot be undone once a record is deleted, so an error returned after that moment must
 * leave the transaction not committable; an error returned before the first deletion breaks
 * nothing by itself. The signal is the count of the table: the duplicate loop of cutoff_storey()
 * deletes through one cursor alone - a complete clone with a private copy of the nested tree,
 * when it is the begin-side trimmer of a range - and makes the count of the table, the copy of
 * the other cursor and the header of the nested tree follow the b-tree on every exit, an error
 * included. The FAULT sites of the cutoff_storey() loops make a loop fail deterministically,
 * before its first deletion or after one, as the scenario needs.
 *
 * A cut that fails on the audit validation at the tail of cursor_del(), the
 * last step of every deletion: the FAULT site there stands in for a failed
 * validation on a build without the audit. The tests of it pin that the count
 * of the table follows the deletion on that exit as well - for one value
 * deleted through the nested cursor, for the whole dupset with its count
 * lowered before the deletion, and for the tail actions of a dupset.
 *
 * Requires the probe bus: the FAULT sites are no-ops outside the probe
 * build. */

namespace {

const char *const kDb = "cut-txn-error-probes.mdbx";
const char *const kInnerStepFault = "cutoff_storey_inner_prev_errno";
const char *const kOuterStepFault = "cutoff_storey_outer_prev_errno";
const char *const kAfterDeleteFault = "cursor_del_after_delete_err";
constexpr unsigned kPlainRecords = 200;
constexpr size_t kPlainValueSize = 200;
/* The values of the nested-tree table: too many and too long for a sub-page
 * of the 4 KiB page, so their dupset is a tree of its own. */
constexpr unsigned kTreeValues = 200;
constexpr size_t kTreeValueSize = 200;
/* the DUPSORT table of the sub-page tests, as the number of duplicates per key */
const std::vector<unsigned> kIntact{1, 4, 4};
/* the same for the table of two values per key */
const std::vector<unsigned> kTwoIntact{1, 2, 2};
/* the same for the nested-tree table */
const std::vector<unsigned> kTreeIntact{1, kTreeValues, kTreeValues};

/* The RAII owner of a cursor: closes it exactly once, on every exit path. */
struct cursor_ptr {
  MDBX_cursor *mc = nullptr;
  cursor_ptr(const cursor_ptr &) = delete;
  cursor_ptr &operator=(const cursor_ptr &) = delete;

  cursor_ptr() = default;
  ~cursor_ptr() {
    if (mc)
      mdbx_cursor_close(mc);
  }
};

/* Sends a control request to the probe bus; a refused request fails the test. */
void probe_ctl(const char *request) {
  char reply[512];
  ASSERT_EQ(0, mdbx_probe_ctl(request, reply, sizeof reply)) << request << ": " << reply;
}

/* Makes the FAULT site return `code` at its every following hit, until
 * disarm_fault(); the site may not have run yet, `fault` creates its record. */
void arm_fault(const char *site, int code) {
  char request[128];
  std::snprintf(request, sizeof request, "fault %s %d", site, code);
  probe_ctl(request);
}

void disarm_fault(const char *site) { probe_ctl((std::string("fault ") + site + " none").c_str()); }

MDBX_val key_of(char *buf, unsigned k) {
  std::snprintf(buf, 16, "k%04u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

/* The value `v` of the DUPSORT table in `buf`, which holds at least
 * kTreeValueSize bytes: the zero-padded number alone, so that the values
 * ascend as byte strings in the order of `v` (the table is loaded with
 * MDBX_APPENDDUP), or padded with 'v' up to `bytes` when a nonzero length
 * is given. */
MDBX_val dup_of(char *buf, unsigned v, size_t bytes = 0) {
  const size_t room = bytes ? bytes : 16;
  std::snprintf(buf, room, "v%03u", v);
  const size_t len = std::strlen(buf);
  if (bytes > len)
    std::memset(buf + len, 'v', bytes - len);
  return MDBX_val{buf, bytes ? bytes : len};
}

/* Creates the DUPSORT table of the environment and fills it with k0000={v000},
 * and k0001, k0002 with `values` duplicates of `value_bytes` bytes each.
 * The default, four short values, fits every dupset into one sub-page, so
 * the cuts run the duplicate loop of cutoff_storey() and never its zikkurat
 * level; kTreeValues values of kTreeValueSize bytes overflow into a nested
 * tree. The table is the main DB; its handle is returned for the following
 * transactions of the same environment. */
void fill_dupsort(MDBX_txn *txn, MDBX_dbi *dbi, unsigned values = 4, size_t value_bytes = 0) {
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DUPSORT | MDBX_CREATE, dbi));
  ASSERT_LE(value_bytes, kTreeValueSize);
  char vb[kTreeValueSize], kb[16];
  for (unsigned k = 0; k < 3; ++k) {
    const unsigned count = (k == 0) ? 1 : values;
    for (unsigned v = 0; v < count; ++v) {
      MDBX_val key = key_of(kb, k), dup = dup_of(vb, v, value_bytes);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, *dbi, &key, &dup, MDBX_APPENDDUP));
    }
  }
}

/* Creates a plain table with kPlainRecords records of kPlainValueSize bytes
 * each: on 4 KiB pages this is a dozen of leaves, enough for the zikkurat
 * level of cutoff_storey() to retire whole pages between two endpoints. */
void fill_plain(MDBX_txn *txn, MDBX_dbi *dbi) {
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_CREATE, dbi));
  char value[kPlainValueSize], kb[16];
  std::memset(value, 'v', sizeof value);
  for (unsigned k = 0; k < kPlainRecords; ++k) {
    MDBX_val key = key_of(kb, k), data{value, sizeof value};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, *dbi, &key, &data, MDBX_APPEND));
  }
}

/* Positions a cursor of the DUPSORT table on the given key and value; the
 * `value_bytes` is the length the table was filled with. */
void seek_both(MDBX_cursor *mc, unsigned key_index, unsigned value_index, size_t value_bytes = 0) {
  char kb[16], vb[kTreeValueSize];
  MDBX_val key = key_of(kb, key_index), dup = dup_of(vb, value_index, value_bytes);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &key, &dup, MDBX_GET_BOTH));
}

void open_cursor(MDBX_txn *txn, MDBX_dbi dbi, cursor_ptr &mc) {
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc.mc));
}

/* The number of values of every key of the DUPSORT table, in the key order,
 * counted by walking the records: the number mdbx_cursor_count() reports is
 * the table's own record of it, which a half-done cut can leave stale. */
std::vector<unsigned> dup_counts(MDBX_txn *txn, MDBX_dbi dbi) {
  cursor_ptr mc;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc.mc));
  std::vector<unsigned> counts;
  MDBX_val key, data;
  std::string last_key;
  int rc = mdbx_cursor_get(mc.mc, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    const bool same_key = !counts.empty() && last_key.size() == key.iov_len &&
                          std::memcmp(last_key.data(), key.iov_base, key.iov_len) == 0;
    if (same_key)
      ++counts.back();
    else
      counts.push_back(1);
    last_key.assign(static_cast<const char *>(key.iov_base), key.iov_len);
    rc = mdbx_cursor_get(mc.mc, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc);
  return counts;
}

size_t record_count(MDBX_txn *txn, MDBX_dbi dbi) {
  cursor_ptr mc;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc.mc));
  MDBX_val key, data;
  size_t count = 0;
  int rc = mdbx_cursor_get(mc.mc, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ++count;
    rc = mdbx_cursor_get(mc.mc, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc);
  return count;
}

/* One cut of the nested-tree table: the range from the given value of k0001
 * to the last value of k0002, inclusive, fails on the injected inner_prev()
 * of the duplicate loop of the begin-side trimmer, the only trimmer to run.
 * The environment is created per cut, so that a cut committed halfway - what
 * the loop without the reconciliation makes of it - cannot take the record
 * the next cut starts at away with it. */
void nested_tree_cut_from(unsigned begin_value) {
  const env_files_guard guard({kDb});
  mdbx_tst::geometry geo;
  geo.pagesize = 4096;
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 0, geo);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_dupsort(txn.get(), &dbi, kTreeValues, kTreeValueSize);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr begin, end;
    open_cursor(txn.get(), dbi, begin);
    open_cursor(txn.get(), dbi, end);
    seek_both(begin.mc, 1, begin_value, kTreeValueSize);
    seek_both(end.mc, 2, kTreeValues - 1, kTreeValueSize);

    /* As in the sub-page scenario, only the begin-side trimmer runs: its
     * clone cuts the tail of the tree of k0001, and the inner_prev() of the
     * duplicate loop is injected with MDBX_EIO. */
    arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected);
    disarm_fault(kInnerStepFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_GT(affected, 0u) << "the count of the table has followed the clone's deletions";
  }
  EXPECT_EQ(MDBX_RESULT_TRUE, txn.commit()) << "a partial cut must not stay committable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(kTreeIntact, dup_counts(verify.get(), dbi)) << "the rollback must keep every value";
}

/* A cut of the table of two values per key deletes through cursor_del() and
 * fails after the deletion - the fault site at the tail of cursor_del() stands
 * in for its failed audit validation on a build without the audit. The cursor
 * is on the first value of k0001; the cut deletes `deleted` values, and the
 * count of the table follows them on the error exit: number_of_affected counts
 * them and the transaction refuses to commit.
 *
 * The range is the first value of k0001, the second one excluded. The bunch
 * actions reach the deletion three ways: DELETE_CURRENT_VALUE deletes one
 * value through the nested cursor; DELETE_CURRENT_MULTIVAL_ALL the whole
 * dupset, with the count of the table lowered before the deletion itself;
 * the AFTER actions cut the tail of the dupset through tree_cutoff_range() -
 * AFTER_INCLUDING the whole dupset, AFTER_EXCLUDING the second value alone. */
void failed_after_deletion(const bool by_range, const MDBX_bunch_action_t action = MDBX_DELETE_CURRENT_VALUE,
                           const uint64_t deleted = 1) {
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_dupsort(txn.get(), &dbi, 2);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr begin;
    open_cursor(txn.get(), dbi, begin);
    uint64_t affected = 777;
    int rc;
    if (by_range) {
      cursor_ptr end;
      open_cursor(txn.get(), dbi, end);
      seek_both(begin.mc, 1, 0);
      seek_both(end.mc, 1, 1);
      arm_fault(kAfterDeleteFault, MDBX_EIO);
      rc = mdbx_cursor_delete_range(begin.mc, end.mc, false, &affected);
    } else {
      seek_both(begin.mc, 1, 0);
      arm_fault(kAfterDeleteFault, MDBX_EIO);
      rc = mdbx_cursor_bunch_delete(begin.mc, action, &affected);
    }
    disarm_fault(kAfterDeleteFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(deleted, affected) << "the values are deleted, the count of the table has followed them";
  }
  EXPECT_EQ(MDBX_RESULT_TRUE, txn.commit()) << "a partial cut must not stay committable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(kTwoIntact, dup_counts(verify.get(), dbi)) << "the rollback must keep every record";
}

} // namespace

/* A duplicate-only cut of mdbx_cursor_bunch_delete() interrupted after its
 * first deletion: the count of the table has followed the deletion on the
 * error exit of the loop - the transaction must refuse to commit. */
TEST(cut_txn_error_probes, bunch_dup_only_partial_cut_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_dupsort(txn.get(), &dbi);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr mc;
    open_cursor(txn.get(), dbi, mc);
    seek_both(mc.mc, 1, 2);

    /* BEFORE_INCLUDING deletes v2 of k0001 first; the inner_prev() of the
     * duplicate loop that follows is injected with MDBX_EIO. */
    arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING, &affected);
    disarm_fault(kInnerStepFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(1u, affected) << "the value deleted before the error is counted";
  }
  EXPECT_EQ(MDBX_RESULT_TRUE, txn.commit()) << "a partial cut must not stay committable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(kIntact, dup_counts(verify.get(), dbi)) << "the rollback must keep every record";
}

/* The range that starts inside a dupset is cut through an internal clone
 * holding a private copy of the nested tree: the clone's deletions move the
 * clone's copy of the count alone. A failure after the clone's first
 * deletion must refuse to commit all the same: the exit of the loop makes
 * the count of the table follow the clone's deletion. */
TEST(cut_txn_error_probes, range_partial_cut_on_the_begin_trimmer_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_dupsort(txn.get(), &dbi);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr begin, end;
    open_cursor(txn.get(), dbi, begin);
    open_cursor(txn.get(), dbi, end);
    seek_both(begin.mc, 1, 1);
    seek_both(end.mc, 2, 3);

    /* The range starts inside k0001 and ends at the last value of k0002, so
     * only the begin-side trimmer runs: it deletes v3 of k0001 on its clone,
     * and the inner_prev() that follows is injected with MDBX_EIO. */
    arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected);
    disarm_fault(kInnerStepFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(1u, affected) << "the count of the table has followed the clone's deletion";
  }
  EXPECT_EQ(MDBX_RESULT_TRUE, txn.commit()) << "a partial cut must not stay committable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(kIntact, dup_counts(verify.get(), dbi)) << "the rollback must keep every record";
}

/* The same begin-side trimmer on a dupset stored as a nested tree, where
 * the clone's private copy is a whole tree. Two cuts of that tree:
 *  - from the first values: the clone retires whole leaves through the
 *    zikkurat level of cutoff_storey() first, then deletes one value more;
 *  - from the third value from the end: no level to retire, the clone
 *    deletes the last value of its private copy and the loop goes on to its
 *    step back, the injected one. The loop goes on only while a value remains
 *    between the two: after that deletion cursor_sibling_right() lands the
 *    loop's cursor on the last value left, and with the begin one value
 *    closer the cut would simply complete.
 * Nothing but the reconciliation on the exit of the loop brings these
 * deletions into the count of the table: both cuts are blind to a comparison
 * made without it. */
TEST(cut_txn_error_probes, range_partial_cut_in_a_nested_tree_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  nested_tree_cut_from(1);
  nested_tree_cut_from(kTreeValues - 3);
}

/* The control: the same injected failure before the first deletion removes
 * nothing and leaves the transaction committable - the count of the table is
 * intact, where an unconditional marking of every failure would catch this
 * one too. */
TEST(cut_txn_error_probes, failure_before_the_first_deletion_keeps_txn_committable) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_dupsort(txn.get(), &dbi);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr begin, end;
    open_cursor(txn.get(), dbi, begin);
    open_cursor(txn.get(), dbi, end);
    seek_both(begin.mc, 0, 0);
    seek_both(end.mc, 2, 2);

    /* The range excludes its end at k0002/v2, so the end-side trimmer runs
     * and steps its end back from v2 before the first deletion: the injected
     * MDBX_EIO fires on that step. */
    arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.mc, end.mc, false, &affected);
    disarm_fault(kInnerStepFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(0u, affected);
  }
  EXPECT_EQ(MDBX_SUCCESS, txn.commit()) << "nothing was deleted, the transaction must stay usable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(kIntact, dup_counts(verify.get(), dbi));
}

/* A cut that has already retired whole pages through the zikkurat level of
 * cutoff_storey() and fails right after: no cutoff_leaf() call has run yet,
 * but that level has lowered the count of the table per retired page, so the
 * count sees the cut. */
TEST(cut_txn_error_probes, range_partial_cut_on_the_zikkurat_level_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::geometry geo;
  geo.pagesize = 4096;
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 0, geo);
  MDBX_dbi dbi;
  {
    mdbx_tst::scoped_txn txn;
    txn.begin(env.get());
    fill_plain(txn.get(), &dbi);
    ASSERT_EQ(MDBX_SUCCESS, txn.commit());
  }

  mdbx_tst::scoped_txn txn;
  txn.begin(env.get());
  {
    cursor_ptr begin, end;
    open_cursor(txn.get(), dbi, begin);
    open_cursor(txn.get(), dbi, end);
    MDBX_val key, data;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.mc, &key, &data, MDBX_FIRST));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.mc, &key, &data, MDBX_LAST));

    /* The zikkurat level retires the leaves between the endpoints, then the
     * loop of cutoff_storey() steps its end back towards the begin, and that
     * outer_prev() is injected with MDBX_EIO. */
    arm_fault(kOuterStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.mc, end.mc, false, &affected);
    disarm_fault(kOuterStepFault);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
  }
  EXPECT_EQ(MDBX_RESULT_TRUE, txn.commit()) << "a partial cut must not stay committable";

  mdbx_tst::scoped_txn verify;
  verify.begin(env.get(), MDBX_TXN_RDONLY);
  EXPECT_EQ(size_t(kPlainRecords), record_count(verify.get(), dbi)) << "the rollback must keep every record";
}

/* The nested delete of a value fails after the deletion, by the bunch action
 * that deletes the current value. */
TEST(cut_txn_error_probes, bunch_nested_delete_failed_after_deletion_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  failed_after_deletion(false);
}

/* The same through the range cut. */
TEST(cut_txn_error_probes, range_nested_delete_failed_after_deletion_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  failed_after_deletion(true);
}

/* The whole dupset of the key: the count of the table is lowered before the
 * deletion itself here, and the belt of mdbx_cursor_bunch_delete() is the
 * only mark the error gets. */
TEST(cut_txn_error_probes, bunch_multival_all_failed_after_deletion_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  failed_after_deletion(false, MDBX_DELETE_CURRENT_MULTIVAL_ALL, 2);
}

/* The tail of the dupset from the current value - the whole dupset here - is
 * cut through tree_cutoff_range(). */
TEST(cut_txn_error_probes, bunch_multival_after_including_failed_after_deletion_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  failed_after_deletion(false, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING, 2);
}

/* The tail of the dupset after the current value: the second value alone,
 * the last of the dupset, deleted through the nested cursor. */
TEST(cut_txn_error_probes, bunch_multival_after_excluding_failed_after_deletion_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  failed_after_deletion(false, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING, 1);
}
