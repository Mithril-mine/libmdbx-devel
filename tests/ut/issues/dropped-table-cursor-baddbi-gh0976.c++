/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "../../support/env-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include <atomic>
#include <climits>
#include <cstring>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/976 "cursor: a cursor of a read
// transaction aborts the process after its table is dropped and deleted by another committed transaction".
//
// A read transaction opens a table's cursor and reads through it; another thread drops the table with
// mdbx_drop(dbi, del=true) and commits. The reader continues on its own snapshot, where the table still exists,
// but the env-level dbi slot is released (env->dbs_flags[dbi] cleared, env->n_dbi shrunk, the sequence bumped) -
// the cursor is "drowned". Every cursor operation that enters cursor_check() then reaches cursor_is_tracked()
// and cursor_dbi() before any validity check, and cursor_dbi()'s `dbi < env->n_dbi` assertion fires: the call
// aborts the process (SIGABRT) instead of answering an error. On a build without assertions the same path
// computes a handle of a released slot.
//
// The expectation: such a cursor answers MDBX_BAD_DBI from its operations that return an error code, exactly
// as mdbx_dbi_stat()/mdbx_get() of the same reader do (the `@anchor:cursor-check-drowned-baddbi` recognition).
// The legs cover the entry points that pass through cursor_check(): the reads (cursor_get/eof/count/scan/
// scan_from/compare/copy and estimate_distance over two cursors) and the writes (cursor_put/cursor_del, which
// answer the transaction-mismatch MDBX_EACCESS of a read-only transaction before any dbi-dependent check -
// independent of the slot's position, pinned by the two_tables leg with a kept higher table). The rebind leg
// pins the recognition at the cursor_rebind() family: mdbx_cursor_dbi() answers UINT_MAX (as for a non-live
// cursor), mdbx_cursor_renew() answers MDBX_BAD_DBI via dbi_check() on the dropped handle, while the bind to
// a valid handle of the same transaction succeeds - the documented mdbx_cursor_bind() contract, the cursor
// is usable again - and mdbx_cursor_unbind() touches no table and succeeds. On the base engine these two
// SUCCESS answers are red in Debug only (the cursor_dbi assert there); in NDEBUG the base already answers
// SUCCESS - covered, not pinned red. The copy_dest leg pins mdbx_cursor_copy() onto the drowned destination
// the same way. The unbind_nested leg pins the unbind of the outer transaction's drowned cursor while
// another nested transaction is active (`@anchor:api-cursor-unbind-drowned-baddbi`): the nested-chain
// special case computes cursor_dbi() and aborted on the base (in NDEBUG it used the wild slot number and
// answered MDBX_EINVAL). The mdbx_dbi_stat()/mdbx_get() legs are green-on-base controls. The foreign-close
// leg pins crash-freedom, not a supported use: mdbx_dbi_close() of a handle behind a live transaction is the
// API misuse mdbx.h forbids - the env slot is released the same way. The txn_state_priority leg pins the
// transaction-state priority the contract states (mdbx.h, the master \retval MDBX_BAD_DBI of
// mdbx_cursor_get()): the state checks of the transaction outrank the drowned recognition for the
// operations whose check includes the state's bit, and yield to it where the bit is absent.

namespace {

const char *const kPath = "issue0976.mdbx";

MDBX_val val_of(const char *text) { return MDBX_val{const_cast<char *>(text), strlen(text)}; }

int scan_predicate(void *, MDBX_val *, MDBX_val *, void *) MDBX_CXX17_NOEXCEPT { return MDBX_RESULT_FALSE; }

/* Creates the named two-row table (the issue's pre-drop state). */
void create_table(mdbx::env_managed &env, const char *name, MDBX_dbi *dbi) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, name, MDBX_CREATE, dbi));
  MDBX_val k1 = val_of("k1"), v1 = val_of("v1"), k2 = val_of("k2"), v2 = val_of("v2");
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, *dbi, &k1, &v1, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, *dbi, &k2, &v2, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
}

void create_table(mdbx::env_managed &env, MDBX_dbi *dbi) { create_table(env, "t", dbi); }

/* Opens two cursors of the read transaction over the table and proves both readable. */
void open_cursors_and_read(MDBX_txn *ro, MDBX_dbi dbi, MDBX_cursor **first, MDBX_cursor **second) {
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(ro, dbi, first));
  ASSERT_NE(*first, nullptr);
  MDBX_val k = val_of("k1"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(*first, &k, &v, MDBX_FIRST));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(ro, dbi, second));
  ASSERT_NE(*second, nullptr);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(*second, &k, &v, MDBX_FIRST));
}

/* Drops the table from another thread, with del=true, and commits before returning (the issue's scenario).
 * The writer ends by itself, so the suite's thread_joiner owns it - a fatal assertion leaves no joinable
 * thread behind, and the rc read after join_now() is final. */
void drop_and_commit_behind_reader(mdbx::env_managed &env, MDBX_dbi dbi) {
  std::atomic<bool> reader_ready(false);
  std::atomic<int> writer_rc(MDBX_SUCCESS);
  mdbx_tst::thread_joiner writer([&] {
    while (!reader_ready.load(std::memory_order_acquire))
      std::this_thread::yield();
    MDBX_txn *txn = nullptr;
    writer_rc.store(mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn), std::memory_order_release);
    if (writer_rc.load(std::memory_order_relaxed) == MDBX_SUCCESS) {
      writer_rc.store(mdbx_drop(txn, dbi, true), std::memory_order_release);
      if (writer_rc.load(std::memory_order_relaxed) == MDBX_SUCCESS)
        writer_rc.store(mdbx_txn_commit(txn), std::memory_order_release);
      else
        mdbx_txn_abort(txn);
    }
  });
  reader_ready.store(true, std::memory_order_release);
  writer.join_now();
  ASSERT_EQ(MDBX_SUCCESS, writer_rc.load(std::memory_order_acquire));
}

/* Closes the table's dbi-handle from another thread (the foreign-close twin of the scenario),
 * owned by the suite's thread_joiner for the same reason. */
void close_behind_reader(mdbx::env_managed &env, MDBX_dbi dbi) {
  std::atomic<bool> reader_ready(false);
  std::atomic<int> closer_rc(MDBX_SUCCESS);
  mdbx_tst::thread_joiner closer([&] {
    while (!reader_ready.load(std::memory_order_acquire))
      std::this_thread::yield();
    closer_rc.store(mdbx_dbi_close(env.handle(), dbi), std::memory_order_release);
  });
  reader_ready.store(true, std::memory_order_release);
  closer.join_now();
  ASSERT_EQ(MDBX_SUCCESS, closer_rc.load(std::memory_order_acquire));
}

} // namespace

/* The issue's exact scenario: the first cursor_get after the foreign drop+commit. */
TEST(dropped_table_cursor_baddbi_gh0976, get) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  MDBX_cursor *mc = nullptr, *extra = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &extra));
  mdbx_cursor_close(extra);
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

  MDBX_val k = val_of("k1"), v;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
  mdbx_cursor_close(mc);
}

/* The remaining read entry points that pass through cursor_check(): the pure checks
 * (eof/count/compare), the scanning (scan/scan_from), the copying, and the estimation. */
TEST(dropped_table_cursor_baddbi_gh0976, read_entries) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  MDBX_cursor *mc = nullptr, *second = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &second));
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

  /* green-on-base controls: the non-cursor answers of the same reader */
  MDBX_stat st;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_dbi_stat(ro.handle(), dbi, &st, sizeof(st)));
  MDBX_val k = val_of("k1"), v;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_get(ro.handle(), dbi, &k, &v));

  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_eof(mc));
  size_t count = 0;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_count(mc, &count));
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_scan(mc, scan_predicate, nullptr, MDBX_FIRST, MDBX_NEXT, nullptr));
  k = val_of("k1");
  v = val_of("v1");
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_scan_from(mc, scan_predicate, nullptr, MDBX_SET_KEY, &k, &v, MDBX_NEXT, nullptr));
  /* the compare's answer for an invalid cursor is not specified: the ordering
   * sentinels come from the implementation's arithmetic, not from the contract,
   * so only crash-freedom is pinned here - the value is not asserted */
  (void)mdbx_cursor_compare(mc, second, false);
  MDBX_cursor *dest = mdbx_cursor_create(nullptr);
  ASSERT_NE(dest, nullptr);
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_copy(mc, dest));
  ptrdiff_t distance = -1;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_estimate_distance(mc, second, &distance));
  mdbx_cursor_close(dest);
  mdbx_cursor_close(second);
  mdbx_cursor_close(mc);
}

/* The write entry points on the drowned cursor of a read transaction: before the fix they aborted
 * the process. The answer is the read-only transaction's own MDBX_EACCESS from check_txn(), which
 * runs before any dbi-dependent check - regardless of the drowned recognition, exactly as on the
 * base engine (where the cursor_check()'s check_txn answered it too). */
TEST(dropped_table_cursor_baddbi_gh0976, write_entries) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  MDBX_cursor *mc = nullptr, *extra = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &extra));
  mdbx_cursor_close(extra);
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

  MDBX_val k = val_of("k1"), v = val_of("x");
  EXPECT_EQ(MDBX_EACCESS, mdbx_cursor_put(mc, &k, &v, MDBX_UPSERT));
  EXPECT_EQ(MDBX_EACCESS, mdbx_cursor_del(mc, MDBX_CURRENT));
  mdbx_cursor_close(mc);
}

/* The twin of the same class: the env slot is released by mdbx_dbi_close() of another thread
 * instead of a drop, the reader's cursor is left over the released slot. This pins crash-freedom,
 * not a supported use: mdbx.h forbids closing a table handle behind a live transaction. */
TEST(dropped_table_cursor_baddbi_gh0976, foreign_dbi_close) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  MDBX_cursor *mc = nullptr, *extra = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &extra));
  mdbx_cursor_close(extra);
  ASSERT_NO_FATAL_FAILURE(close_behind_reader(env, dbi));

  MDBX_val k = val_of("k1"), v;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
  mdbx_cursor_close(mc);
}

/* The rebind family on the drowned cursor of its own read transaction: the public dbi getter,
 * the renew, the bind to a valid handle of another table and the unbind. Before the fix the
 * getter and the same-transaction rebind aborted the process on the cursor_dbi assertion (the
 * wild slot number inside mdbx_cursor_dbi()/cursor_rebind()); the renew and the unbind were
 * already safe and are pinned as-is. Binding to a valid handle succeeds per the documented
 * mdbx_cursor_bind() contract (the assert-free dbi_state comparison) and leaves the cursor
 * usable again - on the base engine this answer is red in Debug only, in NDEBUG the base
 * already answers SUCCESS (coverage honesty). The dropped table is created last, so its slot
 * is the top one and the release shrinks env->n_dbi behind the reader - the actual drowned
 * state; the valid handle stays below. Binding to the dead handle itself is answered by
 * dbi_check() on any engine and says nothing about the recognition - hence the live second
 * table. */
TEST(dropped_table_cursor_baddbi_gh0976, rebind) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi live = 0, dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, "u", &live));
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(ro.handle(), "u", MDBX_DB_DEFAULTS, &live));
  MDBX_cursor *mc = nullptr, *extra = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &extra));
  mdbx_cursor_close(extra);
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

  /* the getter answers UINT_MAX - its existing answer for a non-live cursor - instead of
   * computing the wild dbi number */
  EXPECT_EQ(UINT_MAX, mdbx_cursor_dbi(mc));
  /* renew of the drowned cursor answers MDBX_BAD_DBI via dbi_check() on the dropped handle */
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_renew(ro.handle(), mc));
  /* binding the drowned cursor to a valid handle of its own transaction succeeds - the
   * documented mdbx_cursor_bind() contract - and the cursor is usable again */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_bind(ro.handle(), mc, live));
  EXPECT_EQ(live, mdbx_cursor_dbi(mc));
  MDBX_val k = val_of("k1"), v;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
  /* unbind touches no table, so it succeeds and leaves the cursor reusable */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_unbind(mc));
  mdbx_cursor_close(mc);
}

/* mdbx_cursor_copy() with the drowned cursor as the destination and a valid cursor of the
 * lower table as the source: the bind of the copy succeeds per the documented
 * mdbx_cursor_bind() contract (the assert-free dbi_state comparison) and the destination is
 * usable again - before the fix the same wild-number path aborted the process (the Debug
 * assert), while in NDEBUG the base already answers SUCCESS (coverage honesty, red in Debug
 * only). */
TEST(dropped_table_cursor_baddbi_gh0976, copy_dest) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi live = 0, dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, "u", &live));
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  mdbx::txn_managed ro = env.start_read();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(ro.handle(), "u", MDBX_DB_DEFAULTS, &live));
  MDBX_cursor *mc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(ro.handle(), dbi, &mc));
  MDBX_cursor *src = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(ro.handle(), live, &src));
  MDBX_val k = val_of("k1"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(src, &k, &v, MDBX_FIRST));
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_copy(src, mc));
  EXPECT_EQ(live, mdbx_cursor_dbi(mc));
  k = val_of("k1");
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT));
  mdbx_cursor_close(src);
  mdbx_cursor_close(mc);
}

/* The unbind of the outer transaction's cursor after a drop committed by a nested transaction.
 * Before the nested-commit fix of issue 1003 the nested commit released the env slot (the deferred
 * DBI_SLAIN path of mdbx_drop() for a handle the outer transaction uses), drowning the outer's
 * cursor; the next nested transaction left the cursor unimported (no backup), so
 * mdbx_cursor_unbind() reached the nested-chain special case that computes cursor_dbi() - on the
 * base engine the Debug assertion fired there, and without assertions the wild slot number was
 * used and the answer was MDBX_EINVAL.
 * With the nested-commit discharge removed (the drop becomes visible to other transactions only
 * at the outer commit) the slot stays alive, the cursor is not drowned, and the wild-slot path is
 * unreachable: the unbind answers the regular MDBX_EINVAL of the unsupported parent-attached
 * cursor under an active nested transaction (the cursor is not imported in it), computed on a
 * valid slot; the slain handle keeps answering MDBX_BAD_DBI on use through the dbi-sequence and
 * state mechanism. */
TEST(dropped_table_cursor_baddbi_gh0976, unbind_nested) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi live = 0, dbi = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, "u", &live));
  ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
  MDBX_txn *outer = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &outer));
  MDBX_cursor *mc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(outer, dbi, &mc));
  MDBX_val k = val_of("k1"), v;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
  MDBX_txn *nested = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(nested, dbi, true));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(nested));
  /* the slot survives the nested commit (issue 1003): the cursor is not drowned; start another
   * nested transaction without touching the handle, so the cursor stays unimported (no backup) */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
  EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_unbind(mc));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(nested));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_close2(mc));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(outer));
}

/* The not-top slot: with a higher table kept open the dropped slot is not the
 * top one, env->n_dbi is not truncated and the drowned predicate is false - the
 * recognition does not fire. The former base answers are pinned here as unchanged
 * (not part of the new contract): the reads answer MDBX_BAD_DBI through the
 * dbi-sequence mechanism as before, the writes answer the read-only transaction's
 * MDBX_EACCESS from check_txn() exactly as for the top slot, the public getter
 * keeps returning the slot's number, and the unbind under an active nested
 * transaction keeps the base MDBX_EINVAL of the nested-chain special case
 * (no aborts were there and none are added). */
TEST(dropped_table_cursor_baddbi_gh0976, two_tables) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi lower = 0, higher = 0, topmost = 0;
  ASSERT_NO_FATAL_FAILURE(create_table(env, &lower));
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "u", MDBX_CREATE, &higher));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, "w", MDBX_CREATE, &topmost));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  ASSERT_LT(lower, higher);
  ASSERT_LT(higher, topmost);

  /* the write twin of the same not-top state: the nested drop+commit releases
   * the middle slot behind the outer's cursor (the topmost table keeps env->n_dbi
   * above it), the drowned predicate stays false, so the unbind under an active
   * nested transaction reaches the nested-chain special case and keeps its base
   * MDBX_EINVAL instead of the drowned-gate MDBX_BAD_DBI */
  MDBX_txn *outer = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &outer));
  MDBX_cursor *wmc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(outer, higher, &wmc));
  MDBX_txn *nested = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(nested, higher, true));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(nested));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
  EXPECT_EQ(higher, mdbx_cursor_dbi(wmc));
  EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_unbind(wmc));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(nested));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_close2(wmc));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(outer));

  /* the reader part of the same not-top state */
  mdbx::txn_managed ro = env.start_read();
  MDBX_cursor *mc = nullptr, *extra = nullptr;
  ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), lower, &mc, &extra));
  mdbx_cursor_close(extra);
  ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, lower));

  MDBX_val k = val_of("k1"), v;
  EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
  /* the getter keeps the base answer - the slot's number, not UINT_MAX, since
   * the release of the not-top slot did not truncate env->n_dbi */
  EXPECT_EQ(lower, mdbx_cursor_dbi(mc));
  /* only a top-truncating slot release is recognized (see mdbx.h): the base MDBX_SUCCESS stands */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_set_userctx(mc, nullptr));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_ignord(mc));
  v = val_of("x");
  EXPECT_EQ(MDBX_EACCESS, mdbx_cursor_put(mc, &k, &v, MDBX_UPSERT));
  EXPECT_EQ(MDBX_EACCESS, mdbx_cursor_del(mc, MDBX_CURRENT));
  mdbx_cursor_close(mc);
}

/* The transaction-state priority the contract states (mdbx.h, the master \retval MDBX_BAD_DBI of
 * mdbx_cursor_get()): the transaction-state checks outrank the drowned recognition for the
 * operations whose check includes the state's bit, and yield to it where the bit is absent.
 * Three mutually exclusive states, each with its own transaction/cursor setup:
 *  (a) an erroneous read transaction (mdbx_txn_break() sets MDBX_TXN_ERROR): the entry check
 *      of the data operations includes the bit, so cursor_get answers MDBX_BAD_TXN; the bind
 *      family's check_txn() call omits the bit, so the bind of the drowned cursor to a valid
 *      handle succeeds; set_userctx runs no transaction gate at all (cursor_check(mc, 0)) and
 *      answers the drowned MDBX_BAD_DBI;
 *  (b) a parked read transaction (mdbx_txn_park() without autounpark, which answers
 *      MDBX_SUCCESS for a read transaction in lck mode): the data operations' check includes
 *      the parked bit - cursor_get answers MDBX_BAD_TXN; the pure check of cursor_eof passes
 *      a parked transaction and the drowned gate answers MDBX_BAD_DBI;
 *  (c) a drowned cursor of the outer write transaction while a nested transaction of its own
 *      transaction is active: the entry check strips MDBX_TXN_HAS_CHILD from its gate, so
 *      cursor_get answers the drowned MDBX_BAD_DBI, while the renew's check_txn() call
 *      carries the bit and answers MDBX_BAD_TXN (the unbind's own gate is pinned by the
 *      unbind_nested leg). */
TEST(dropped_table_cursor_baddbi_gh0976, txn_state_priority) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);

  /* (a) the erroneous reader; the dropped table is created last, so its slot is the top one */
  {
    MDBX_dbi live = 0, dbi = 0;
    ASSERT_NO_FATAL_FAILURE(create_table(env, "u", &live));
    ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
    mdbx::txn_managed ro = env.start_read();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(ro.handle(), "u", MDBX_DB_DEFAULTS, &live));
    MDBX_cursor *mc = nullptr, *second = nullptr;
    ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &second));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_break(ro.handle()));
    ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

    MDBX_val k = val_of("k1"), v;
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
    /* the bind family's check omits the erroneous bit - the drowned cursor rebinds as usual */
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_bind(ro.handle(), mc, live));
    EXPECT_EQ(live, mdbx_cursor_dbi(mc));
    /* no transaction gate here - the drowned recognition answers */
    EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_set_userctx(second, nullptr));
    mdbx_cursor_close(second);
    mdbx_cursor_close(mc);
  }

  /* (b) the parked reader */
  {
    MDBX_dbi dbi = 0;
    ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
    mdbx::txn_managed ro = env.start_read();
    MDBX_cursor *mc = nullptr, *second = nullptr;
    ASSERT_NO_FATAL_FAILURE(open_cursors_and_read(ro.handle(), dbi, &mc, &second));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_park(ro.handle(), false));
    ASSERT_NO_FATAL_FAILURE(drop_and_commit_behind_reader(env, dbi));

    MDBX_val k = val_of("k1"), v;
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
    EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_eof(mc));
    mdbx_cursor_close(mc);
    mdbx_cursor_close(second);
  }

  /* (c) the drowned cursor of the outer write transaction with an active nested one,
   * the unbind_nested choreography with the data-op and renew assertions */
  {
    MDBX_dbi dbi = 0;
    ASSERT_NO_FATAL_FAILURE(create_table(env, &dbi));
    MDBX_txn *outer = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &outer));
    MDBX_cursor *mc = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(outer, dbi, &mc));
    MDBX_val k = val_of("k1"), v;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
    MDBX_txn *nested = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(nested, dbi, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(nested));
    /* the outer's cursor is drowned now; start another nested transaction without touching
     * the dead handle, so the cursor stays unimported (no backup) */
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), outer, MDBX_TXN_READWRITE, &nested));
    EXPECT_EQ(MDBX_BAD_DBI, mdbx_cursor_get(mc, &k, &v, MDBX_FIRST));
    EXPECT_EQ(MDBX_BAD_TXN, mdbx_cursor_renew(outer, mc));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(nested));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_close2(mc));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_abort(outer));
  }
}
