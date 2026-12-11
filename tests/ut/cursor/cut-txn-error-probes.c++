/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "cut-model.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* The transaction-poisoning contract of the cut APIs, mdbx_cursor_bunch_delete() and
 * mdbx_cursor_delete_range() (issue https://github.com/Mithril-mine/libmdbx-devel/issues/670):
 * a cut cannot be undone once a record is deleted, so an error returned after that moment must leave the
 * transaction not committable; an error returned before the first deletion breaks nothing by itself.
 *
 * The two matrices run every bunch action and every form of the range cut with a fault armed at the two
 * places an error returns right after a deletion:
 *  - cursor_del_after_delete_err, the tail of cursor_del(): the validation of the audit is the last step
 *    of a deletion that leaves the table non-empty, and the site stands in for its failure on a build
 *    without the audit;
 *  - tree_cutoff_twig_child_errno, the loop of tree_cutoff_twig() over the subtrees it retires: where a
 *    cut of the whole tree - MDBX_DELETE_WHOLE, a range from its first record to its last one - fails
 *    after a page is gone.
 * The count of the table follows the deletion before either site: a whole key is counted before it is
 * deleted, one value of a DUPSORT key on the error exit of its nested delete too, and the duplicate loop
 * of cutoff_storey() makes the count of the table and the copy of the other cursor follow the b-tree on
 * every exit. The header of a nested tree is written on the success path by the tail of the cut - the
 * outer cursor_del() copies the refreshed tree into the node or removes the node with the last values of
 * the key - and on the error exit by the exit itself, since the error returns past that tail. The count
 * of a purged table is reset only once the purge completes,
 * and the purge marks the transaction by itself. Each cell pins the injected error, number_of_affected,
 * the commit that refuses and the table intact after the rollback. number_of_affected tells where the
 * injected failure arrived: at the tail of the cut's own delete (the records the cut deleted before it
 * are counted); inside the purge of the whole tree, after the pages of the table are retired - while
 * the count stays zero until the purge completes and the purge marks the transaction by itself; or,
 * before any deletion of the table, for a delete of the engine itself - the early clean
 * of the page allocation deletes a stale reclaimed record of the freedb through the same cursor_del()
 * (src/gc-get.c), and the mark that the failed audit tail gives (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/757) escalates that internal delete's error into
 * the allocation's failure, so the transaction is poisoned while the table's records are untouched. A cell
 * whose operation failed on an error of the engine's own (not the injected one) pins the same count
 * contract for that outcome: number_of_affected counts exactly what the cut deleted before the failure.
 * The cells tell the injected failures from the engine's own ones by the hits counter of the armed sites,
 * which the probe registry keeps beyond the disarm.
 *
 * The first five TESTs fail the loops of cutoff_storey() at their navigation steps, the FAULT sites
 * cutoff_storey_inner_prev_errno and cutoff_storey_outer_prev_errno: a step runs before a deletion and
 * after one, as the scenario needs.
 *
 * The unit owns its environment, transactions and cursors through the managed classes of the C++ API. The
 * cut itself is a C call on the handle of the cursor: number_of_affected after a failure is one half of
 * what is pinned here, and the C++ wrappers of the cut APIs return the count of a successful cut alone.
 *
 * Requires the probe bus: the FAULT sites are no-ops outside the probe build. */

namespace {

const char *const kDb = "cut-txn-error-probes.mdbx";
const char *const kInnerStepFault = "cutoff_storey_inner_prev_errno";
const char *const kOuterStepFault = "cutoff_storey_outer_prev_errno";
const char *const kAfterDeleteFault = "cursor_del_after_delete_err";
const char *const kPurgeStepFault = "tree_cutoff_twig_child_errno";

/* The number of times the site has fired since the process started. The counters survive the
 * disarm, so the delta of this value over an operation tells whether its outcome was driven by
 * the injected failure: the engine can fail the same operation with its own MDBX_EIO - on Windows
 * MDBX_EIO is ERROR_WRITE_FAULT (29), the code a failed page allocation reports (the failure path
 * of gc_alloc_ex(), src/gc-get.c, which marks the transaction by itself) - and the code of the
 * operation cannot tell that failure from the injected one. */
uint64_t probe_hits(const char *site) {
  char reply[512];
  const std::string request = std::string("query ") + site;
  const int ctl = mdbx_probe_ctl(request.c_str(), reply, sizeof reply);
  EXPECT_EQ(0, ctl) << request << ": " << reply;
  char name[64], origin[128];
  unsigned kind = 0, armed = 0;
  unsigned long long seen = 0, hits = 0, suppressed = 0, value = 0;
  const int parsed = std::sscanf(reply, "ok site %63s %u %u %llu %llu %llu %llu %127s", name, &kind, &armed, &seen,
                                 &hits, &suppressed, &value, origin);
  if (parsed >= 6)
    return hits;
  ADD_FAILURE() << "unexpected probe registry reply: " << reply;
  return 0;
}

using cut_model::range_form;
using cut_model::record_t;
using cut_model::shape;

/* Every dupset of this DUPSORT table is a sub-page, so its cuts run the
 * duplicate loop of cutoff_storey() and never the zikkurat level. */
const shape kSubpage{"dupsort", true, {1, 4, 4}, 0, false};
/* The two tables of the pages of 4 KiB: the values of the DUPSORT one are too
 * many and too long for a sub-page, so each dupset is a tree of its own; the
 * plain one has a dozen of leaves, enough for the zikkurat level to retire
 * whole pages between two endpoints. */
const shape kNestedTree{"dupsort", true, {1, 200, 200}, 200, true};
const shape kPagedPlain{"plain", false, std::vector<unsigned>(200, 1), 200, true};

/* Opens the environment of one file - the page size is the one given or the
 * default of the platform - and answers the handle of its main table loaded
 * with the shape in a committed transaction.
 *
 * The environments answer a commit without a flush (`MDBX_SAFE_NOSYNC`), the
 * lightest mode for a test that does not test durability
 * (docs/engineering/test-durability-strategy.md, §1): the matrices commit a
 * transaction per cell, and a durable commit costs from tens to hundreds of
 * milliseconds on the Windows runners of CI, where the unit ran up to 26
 * seconds against its limit of 30. */
MDBX_dbi load(const char *path, mdbx::env_managed &env, const shape &s, intptr_t pagesize = -1) {
  env = mdbx::env_managed(path,
                          mdbx::env_managed::create_parameters()
                              .set_geometry(mdbx::geometry(-1, -1, -1, -1, -1, pagesize))
                              .set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  const MDBX_db_flags_t flags = static_cast<MDBX_db_flags_t>((s.dupsort ? MDBX_DUPSORT : 0) | MDBX_CREATE);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, flags, &dbi));
  cut_model::fill(txn.handle(), dbi, s);
  EXPECT_NO_THROW(txn.commit()) << "the load of the table";
  return dbi;
}

/* The environment of the matrices with its two tables, a plain and a DUPSORT
 * one; the shapes of a kind are loaded into the table of that kind. */
struct matrix_env {
  mdbx::env_managed env;
  MDBX_dbi plain = 0, dupsort = 0;

  matrix_env()
      : env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
            mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false) {
    mdbx::txn_managed txn = env.start_write();
    const int opened_plain = mdbx_dbi_open(txn.handle(), "cut-plain", MDBX_CREATE, &plain);
    const int opened_dupsort = mdbx_dbi_open(txn.handle(), "cut-dupsort", MDBX_DUPSORT | MDBX_CREATE, &dupsort);
    EXPECT_EQ(MDBX_SUCCESS, opened_plain);
    EXPECT_EQ(MDBX_SUCCESS, opened_dupsort);
    EXPECT_NO_THROW(txn.commit());
  }

  MDBX_dbi table(const shape &s) const { return s.dupsort ? dupsort : plain; }
};

/* Loads the table with all the records of the shape but the last one, which
 * the transaction of the cut appends itself: so the pages of the tree belong
 * to that transaction, and a cut of the whole tree walks them instead of
 * retiring a tree it does not own at once. False when the fixture itself
 * fails. */
bool load_for_faults(mdbx::env &env, MDBX_dbi dbi, const shape &s) {
  mdbx::txn_managed txn = env.start_write();
  if (mdbx_drop(txn.handle(), dbi, false) != MDBX_SUCCESS ||
      !cut_model::fill(txn.handle(), dbi, s, cut_model::records(s).size() - 1)) {
    ADD_FAILURE() << "the table is not loaded";
    return false;
  }
  EXPECT_NO_THROW(txn.commit());
  return true;
}

/* The outcome of one cell of the matrices, recorded for the completeness dump:
 * where the failure arrived, what the cut counted and which sites fired. The
 * table's name and page-span are copied, since the shapes of a matrix live in
 * a temporary vector that does not outlive the run. */
struct cell_outcome {
  const char *table;
  bool multipage;
  record_t at;
  const char *kind;
  int rc;
  uint64_t affected;
  uint64_t del_hits;
  uint64_t purge_hits;
  const char *verdict;
};

/* The checks of a cell of the matrices after the cut. The contract holds for
 * every kind of the failure, and number_of_affected tells where it arrived:
 *  - the cut that removes nothing meets no site and succeeds;
 *  - the injected failure at the tail of the cut's own delete counts the
 *    records the cut deleted before it and leaves the transaction not
 *    committable (a partial cut);
 *  - the injected failure that fired inside the purge of the whole tree
 *    arrives after the pages of the table are retired, while the count of a
 *    purged table is reset only once the purge completes, so it stays zero;
 *    the purge marks the transaction by itself;
 *  - the injected failure that fired for a delete of the engine itself - the
 *    early clean of the page allocation deletes a stale reclaimed record of
 *    the freedb through cursor_del() too (src/gc-get.c) - arrives before any
 *    deletion of the table, since the mark the failed audit tail gives now
 *    escalates that internal delete's error into the allocation's failure;
 *    the transaction is poisoned and the table's records are untouched;
 *  - an error of the engine's own (not the injected one) counts what the cut
 *    deleted as well; whether the engine marked the transaction is the
 *    internal failure's own affair, so the transaction is aborted here.
 * Either way the records of the table are on the disk as the transaction left
 * them: the record the cell appended goes with a transaction that is not
 * committed. The commit of a transaction marked by an error refuses with
 * MDBX_BAD_TXN. */
void expect_failed_cut(mdbx::env &env, MDBX_dbi dbi, const shape &s, const std::vector<record_t> &all,
                       const std::vector<record_t> &removed, mdbx::txn_managed &txn, int rc, uint64_t affected,
                       bool injected, uint64_t purge_hits, bool &failed_after_a_deletion, const char *&verdict) {
  bool committed = true;
  if (removed.empty()) {
    EXPECT_EQ(MDBX_SUCCESS, rc) << mdbx_strerror(rc);
    EXPECT_EQ(0u, affected);
    EXPECT_NO_THROW(txn.commit());
    verdict = "success";
  } else if (affected != 0) {
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_LE(affected, removed.size()) << "number_of_affected against what the cut would remove";
    /* the count of a purged table is reset only when the purge completes */
    if (removed.size() < all.size()) {
      EXPECT_GE(affected, 1u) << "number_of_affected counts the record removed before the failure";
    }
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); })) << "a partial cut must not stay committable";
    committed = false;
    failed_after_a_deletion = true;
    verdict = "partial-cut";
  } else if (purge_hits != 0) {
    /* the purge site fires only after pages of the table are retired, while
     * the count of a purged table is reset only once the purge completes
     * (tbl_purge), which marks the transaction by itself */
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(0u, affected)
        << "the purge reports the count only once it completes; pages of the table are retired by then";
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); }))
        << "the transaction poisoned by the failed purge must not stay committable";
    committed = false;
    failed_after_a_deletion = true;
    verdict = "purge-partial";
  } else if (injected) {
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(0u, affected) << "nothing of the table is deleted before the failure";
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); }))
        << "the transaction poisoned by the failed internal delete must not stay committable";
    committed = false;
    failed_after_a_deletion = false;
    verdict = "poisoned-early";
  } else {
    EXPECT_NE(MDBX_SUCCESS, rc) << mdbx_strerror(rc);
    EXPECT_LE(affected, removed.size()) << "number_of_affected against what the cut would remove";
    txn.abort();
    committed = false;
    failed_after_a_deletion = false;
    verdict = "own-error";
  }
  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, committed ? all : cut_model::without(all, {all.back()}), s);
}

/* One cell of the bunch actions: the cursor stands on the record, both sites
 * are armed, the action runs. False when the fixture itself fails. The
 * outcome of the cell is recorded for the completeness dump. */
bool bunch_cell(mdbx::env &env, MDBX_dbi dbi, const shape &s, const record_t &at, MDBX_bunch_action_t action,
                bool &failed_after_a_deletion, cell_outcome &outcome) {
  const std::vector<record_t> all = cut_model::records(s);
  const std::vector<record_t> removed = cut_model::bunch_cut(all, cut_model::index_of(all, at), action);
  outcome = cell_outcome{s.name, s.multipage, at, cut_model::name(action), MDBX_SUCCESS, 0, 0, 0, "skipped"};
  /* The whole tree is cut by retiring the pages of its tree, and a tree of one
   * page is retired at once: there is no step to fail after. */
  if (removed.size() == all.size() && !s.multipage)
    return true;
  if (!load_for_faults(env, dbi, s))
    return false;
  mdbx::txn_managed txn = env.start_write();
  if (!cut_model::put(txn.handle(), dbi, s, all.back()))
    return false;
  uint64_t affected = 777;
  int rc;
  bool injected;
  {
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    if (!cut_model::seek(mc.handle(), s, at))
      return false;
    const mdbx_tst::faults_guard disarm{kAfterDeleteFault, kPurgeStepFault};
    mdbx_tst::arm_fault(kAfterDeleteFault, MDBX_EIO);
    mdbx_tst::arm_fault(kPurgeStepFault, MDBX_EIO);
    const uint64_t del_hits_before = probe_hits(kAfterDeleteFault);
    const uint64_t purge_hits_before = probe_hits(kPurgeStepFault);
    rc = mdbx_cursor_bunch_delete(mc.handle(), action, &affected);
    outcome.del_hits = probe_hits(kAfterDeleteFault) - del_hits_before;
    outcome.purge_hits = probe_hits(kPurgeStepFault) - purge_hits_before;
    injected = outcome.del_hits != 0 || outcome.purge_hits != 0;
  }
  outcome.rc = rc;
  outcome.affected = affected;
  expect_failed_cut(env, dbi, s, all, removed, txn, rc, affected, injected, outcome.purge_hits, failed_after_a_deletion,
                    outcome.verdict);
  return true;
}

/* One cell of the range cut, the same way: the cursor of the tested endpoint
 * of the form stands on the record, the other endpoint is the first or the
 * last record of the table, or the NULL of the form. The outcome of the cell
 * is recorded for the completeness dump. */
bool range_cell(mdbx::env &env, MDBX_dbi dbi, const shape &s, const record_t &at, range_form range,
                bool &failed_after_a_deletion, cell_outcome &outcome) {
  const std::vector<record_t> all = cut_model::records(s);
  outcome = cell_outcome{s.name, s.multipage, at, cut_model::name(range), MDBX_SUCCESS, 0, 0, 0, "skipped"};
  /* No index is the NULL cursor of the API: the first record for the begin,
   * the last one for the end. */
  const size_t tested = cut_model::index_of(all, at);
  const size_t first = cut_model::begin_is_tested(range) ? tested : 0;
  const size_t last = cut_model::begin_is_tested(range) ? all.size() - 1 : tested;
  const bool null_begin = cut_model::begin_is_null(range), null_end = cut_model::end_is_null(range);
  std::vector<record_t> removed;
  if (!cut_model::range_cut(all, null_begin ? nullptr : &first, null_end ? nullptr : &last,
                            cut_model::end_including(range), removed)) {
    ADD_FAILURE() << "the begin of the range is after its end";
    return false;
  }
  if (removed.size() == all.size() && !s.multipage)
    return true;
  if (!load_for_faults(env, dbi, s))
    return false;
  mdbx::txn_managed txn = env.start_write();
  if (!cut_model::put(txn.handle(), dbi, s, all.back()))
    return false;
  uint64_t affected = 777;
  int rc;
  bool injected;
  {
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    const record_t begin_at = cut_model::begin_is_tested(range) ? at : all.front();
    const record_t end_at = cut_model::begin_is_tested(range) ? all.back() : at;
    if ((!null_begin && !cut_model::seek(begin.handle(), s, begin_at)) ||
        (!null_end && !cut_model::seek(end.handle(), s, end_at)))
      return false;
    const mdbx_tst::faults_guard disarm{kAfterDeleteFault, kPurgeStepFault};
    mdbx_tst::arm_fault(kAfterDeleteFault, MDBX_EIO);
    mdbx_tst::arm_fault(kPurgeStepFault, MDBX_EIO);
    const uint64_t del_hits_before = probe_hits(kAfterDeleteFault);
    const uint64_t purge_hits_before = probe_hits(kPurgeStepFault);
    rc = mdbx_cursor_delete_range(null_begin ? nullptr : begin.handle(), null_end ? nullptr : end.handle(),
                                  cut_model::end_including(range), &affected);
    outcome.del_hits = probe_hits(kAfterDeleteFault) - del_hits_before;
    outcome.purge_hits = probe_hits(kPurgeStepFault) - purge_hits_before;
    injected = outcome.del_hits != 0 || outcome.purge_hits != 0;
  }
  outcome.rc = rc;
  outcome.affected = affected;
  expect_failed_cut(env, dbi, s, all, removed, txn, rc, affected, injected, outcome.purge_hits, failed_after_a_deletion,
                    outcome.verdict);
  return true;
}

/* The same begin-side trimmer on a dupset stored as a nested tree, where
 * the clone's private copy is a whole tree. Two cuts of that tree:
 *  - from the first values: the range of the clone covers whole leaves,
 *    which the zikkurat level of cutoff_storey() retires; the duplicate loop
 *    that follows meets the injected step back at its first iteration;
 *  - from the third value from the end: no level to retire, the clone
 *    deletes the last value of its private copy and the loop goes on to its
 *    step back, the injected one. The loop goes on only while a value remains
 *    between the two: after that deletion cursor_sibling_right() lands the
 *    loop's cursor on the last value left, and with the begin one value
 *    closer the cut would simply complete.
 * Nothing but the reconciliation on the exit of the loop brings these
 * deletions into the count of the table: both cuts are blind to a comparison
 * made without it. The environment is created per cut, so that a cut
 * committed halfway - what the loop without the reconciliation makes of it -
 * cannot take the record the next cut starts at away with it. */
void nested_tree_cut_from(unsigned begin_value) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env;
  const MDBX_dbi dbi = load(kDb, env, kNestedTree, 4096);

  mdbx::txn_managed txn = env.start_write();
  {
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    ASSERT_TRUE(cut_model::seek(begin.handle(), kNestedTree, record_t(1, begin_value)));
    ASSERT_TRUE(cut_model::seek(end.handle(), kNestedTree, record_t(2, 199)));

    /* As in the sub-page scenario, only the begin-side trimmer runs: its
     * clone cuts the tail of the tree of k0001, and the inner_prev() of the
     * duplicate loop is injected with MDBX_EIO. */
    const mdbx_tst::faults_guard disarm{kInnerStepFault};
    mdbx_tst::arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_GT(affected, 0u) << "the count of the table has followed the clone's deletions";
  }
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); })) << "a partial cut must not stay committable";

  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, cut_model::records(kNestedTree), kNestedTree);
}

} // namespace

/* A duplicate-only cut of mdbx_cursor_bunch_delete() interrupted after its
 * first deletion: the count of the table has followed the deletion on the
 * error exit of the loop - the transaction must refuse to commit. */
TEST(cut_txn_error, bunch_dup_only_partial_cut_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env;
  const MDBX_dbi dbi = load(kDb, env, kSubpage);

  mdbx::txn_managed txn = env.start_write();
  {
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    ASSERT_TRUE(cut_model::seek(mc.handle(), kSubpage, record_t(1, 2)));

    /* BEFORE_INCLUDING deletes v2 of k0001 first; the inner_prev() of the
     * duplicate loop that follows is injected with MDBX_EIO. */
    const mdbx_tst::faults_guard disarm{kInnerStepFault};
    mdbx_tst::arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING, &affected);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(1u, affected) << "the value deleted before the error is counted";
  }
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); })) << "a partial cut must not stay committable";

  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, cut_model::records(kSubpage), kSubpage);
}

/* The range that starts inside a dupset is cut through an internal clone
 * holding a private copy of the nested tree: the clone's deletions move the
 * clone's copy of the count alone. A failure after the clone's first
 * deletion must refuse to commit all the same: the exit of the loop makes the
 * count of the table follow the clone's deletion. */
TEST(cut_txn_error, range_partial_cut_on_the_begin_trimmer_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env;
  const MDBX_dbi dbi = load(kDb, env, kSubpage);

  mdbx::txn_managed txn = env.start_write();
  {
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    ASSERT_TRUE(cut_model::seek(begin.handle(), kSubpage, record_t(1, 1)));
    ASSERT_TRUE(cut_model::seek(end.handle(), kSubpage, record_t(2, 3)));

    /* The range starts inside k0001 and ends at the last value of k0002, so
     * only the begin-side trimmer runs: it deletes v3 of k0001 on its clone,
     * and the inner_prev() that follows is injected with MDBX_EIO. */
    const mdbx_tst::faults_guard disarm{kInnerStepFault};
    mdbx_tst::arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(1u, affected) << "the count of the table has followed the clone's deletion";
  }
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); })) << "a partial cut must not stay committable";

  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, cut_model::records(kSubpage), kSubpage);
}

TEST(cut_txn_error, range_partial_cut_in_a_nested_tree_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  nested_tree_cut_from(1);
  nested_tree_cut_from(197);
}

/* The control: the same injected failure before the first deletion removes
 * nothing and leaves the transaction committable - the count of the table is
 * intact, where an unconditional marking of every failure would catch this
 * one too. */
TEST(cut_txn_error, failure_before_the_first_deletion_keeps_txn_committable) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env;
  const MDBX_dbi dbi = load(kDb, env, kSubpage);

  mdbx::txn_managed txn = env.start_write();
  {
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    ASSERT_TRUE(cut_model::seek(begin.handle(), kSubpage, record_t(0, 0)));
    ASSERT_TRUE(cut_model::seek(end.handle(), kSubpage, record_t(2, 2)));

    /* The range excludes its end at k0002/v2, so the end-side trimmer runs
     * and steps its end back from v2 before the first deletion: the injected
     * MDBX_EIO fires on that step. */
    const mdbx_tst::faults_guard disarm{kInnerStepFault};
    mdbx_tst::arm_fault(kInnerStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.handle(), end.handle(), false, &affected);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
    EXPECT_EQ(0u, affected);
  }
  EXPECT_NO_THROW(txn.commit()) << "nothing was deleted, the transaction must stay usable";

  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, cut_model::records(kSubpage), kSubpage);
}

/* A cut that has already retired whole pages through the zikkurat level of
 * cutoff_storey() and fails right after: no cutoff_leaf() call has run yet,
 * but that level has lowered the count of the table per retired page, so the
 * count sees the cut. */
TEST(cut_txn_error, range_partial_cut_on_the_zikkurat_level_marks_txn) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx::env_managed env;
  const MDBX_dbi dbi = load(kDb, env, kPagedPlain, 4096);

  mdbx::txn_managed txn = env.start_write();
  {
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    ASSERT_TRUE(cut_model::seek(begin.handle(), kPagedPlain, cut_model::records(kPagedPlain).front()));
    ASSERT_TRUE(cut_model::seek(end.handle(), kPagedPlain, cut_model::records(kPagedPlain).back()));

    /* The zikkurat level retires the leaves between the endpoints, then the
     * loop of cutoff_storey() steps its end back towards the begin, and that
     * outer_prev() is injected with MDBX_EIO. */
    const mdbx_tst::faults_guard disarm{kOuterStepFault};
    mdbx_tst::arm_fault(kOuterStepFault, MDBX_EIO);
    uint64_t affected = 777;
    const int rc = mdbx_cursor_delete_range(begin.handle(), end.handle(), false, &affected);
    EXPECT_EQ(MDBX_EIO, rc) << "the injected failure must propagate";
  }
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_tst_rc_of([&] { txn.commit(); })) << "a partial cut must not stay committable";

  mdbx::txn_managed verify = env.start_read();
  cut_model::expect_records(verify, dbi, cut_model::records(kPagedPlain), kPagedPlain);
}

/* The per-cell outcomes of one kind, for the completeness dump. */
std::string dump_cells(const std::vector<cell_outcome> &cells, const char *kind) {
  std::string dump;
  for (const cell_outcome &oc : cells) {
    if (strcmp(oc.kind, kind) != 0)
      continue;
    char line[192];
    std::snprintf(line, sizeof line,
                  "\n  %s%s anchor (%u,%u): rc=%d (%s), affected=%llu, del_hits+%llu, "
                  "purge_hits+%llu, verdict=%s",
                  oc.table, oc.multipage ? "-multipage" : "-onepage", oc.at.first, oc.at.second, oc.rc,
                  mdbx_strerror(oc.rc), (unsigned long long)oc.affected, (unsigned long long)oc.del_hits,
                  (unsigned long long)oc.purge_hits, oc.verdict);
    dump += line;
  }
  return dump;
}

/* The matrix of the bunch actions: every one of the switch on every record of
 * a table of one page and on the first, the middle and the last record of a
 * table of several pages, a plain and a DUPSORT one, with a fault armed right
 * after a deletion. The last TEST statement is the completeness of the matrix:
 * an action with no cell that failed after a deletion fails it, and dumps the
 * outcomes of all its cells. */
TEST(cut_txn_error, bunch_actions_failed_after_a_deletion) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  matrix_env matrix;
  /* the cells that failed after a deletion, per kind of table and per action */
  size_t driven[2][MDBX_DELETE_WHOLE + 1] = {};
  std::vector<cell_outcome> cells;

  for (const shape &s : cut_model::shapes_of(matrix.env)) {
    SCOPED_TRACE(::testing::Message() << s.name << (s.multipage ? " table of several pages" : " table of one page"));
    for (const record_t &at : cut_model::anchors(s)) {
      SCOPED_TRACE(::testing::Message() << "anchored at the record (" << at.first << ", " << at.second << ")");
      /* On a plain table a record is the only value of its key, and the
       * actions on the values of a key turn on that record. */
      for (int action = 0; action <= MDBX_DELETE_WHOLE; ++action) {
        SCOPED_TRACE(cut_model::name(static_cast<MDBX_bunch_action_t>(action)));
        bool failed_after_a_deletion = false;
        cell_outcome outcome;
        if (!bunch_cell(matrix.env, matrix.table(s), s, at, static_cast<MDBX_bunch_action_t>(action),
                        failed_after_a_deletion, outcome))
          return;
        driven[s.dupsort ? 1 : 0][action] += failed_after_a_deletion;
        cells.push_back(outcome);
      }
    }
  }

  for (int action = 0; action <= MDBX_DELETE_WHOLE; ++action) {
    SCOPED_TRACE(cut_model::name(static_cast<MDBX_bunch_action_t>(action)));
    EXPECT_GT(driven[1][action], 0u) << "no cell of the DUPSORT table failed after a deletion"
                                     << dump_cells(cells, cut_model::name(static_cast<MDBX_bunch_action_t>(action)));
    /* The two EXCLUDING actions on the values of the current key never remove
     * a record of a plain table, where a record is the only value of its key. */
    const bool removes_of_a_plain_table = !cut_model::multival(static_cast<MDBX_bunch_action_t>(action)) ||
                                          action == MDBX_DELETE_CURRENT_MULTIVAL_ALL ||
                                          action == MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING ||
                                          action == MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING;
    if (removes_of_a_plain_table) {
      EXPECT_GT(driven[0][action], 0u) << "no cell of the plain table failed after a deletion"
                                       << dump_cells(cells, cut_model::name(static_cast<MDBX_bunch_action_t>(action)));
    }
  }
}

/* The matrix of mdbx_cursor_delete_range(): every form of it - both endpoints,
 * either end NULL, the end included and excluded - on the same tables and
 * records, with a fault armed right after a deletion; complete the same way,
 * with the outcomes of an incomplete form dumped. */
TEST(cut_txn_error, range_forms_failed_after_a_deletion) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  matrix_env matrix;
  constexpr size_t kFormCount = sizeof(cut_model::kRangeForms) / sizeof(cut_model::kRangeForms[0]);
  /* the cells that failed after a deletion, per form */
  size_t driven[kFormCount] = {};
  std::vector<cell_outcome> cells;

  for (const shape &s : cut_model::shapes_of(matrix.env)) {
    SCOPED_TRACE(::testing::Message() << s.name << (s.multipage ? " table of several pages" : " table of one page"));
    for (const record_t &at : cut_model::anchors(s)) {
      SCOPED_TRACE(::testing::Message() << "anchored at the record (" << at.first << ", " << at.second << ")");
      for (size_t i = 0; i < kFormCount; ++i) {
        SCOPED_TRACE(cut_model::name(cut_model::kRangeForms[i]));
        bool failed_after_a_deletion = false;
        cell_outcome outcome;
        if (!range_cell(matrix.env, matrix.table(s), s, at, cut_model::kRangeForms[i], failed_after_a_deletion,
                        outcome))
          return;
        driven[i] += failed_after_a_deletion;
        cells.push_back(outcome);
      }
    }
  }

  for (size_t i = 0; i < kFormCount; ++i) {
    SCOPED_TRACE(cut_model::name(cut_model::kRangeForms[i]));
    EXPECT_GT(driven[i], 0u) << "no cell of the form failed after a deletion"
                             << dump_cells(cells, cut_model::name(cut_model::kRangeForms[i]));
  }
}
