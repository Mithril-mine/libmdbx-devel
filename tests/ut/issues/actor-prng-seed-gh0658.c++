/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"

#include "../../support/check.h++"
#include "../../support/child-log.h++"
#include "../../support/env-guard.h++"
#include "../test-env.h++"
#include "tool_runner.h++"
#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

/* The per-actor PRNG seed (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/658): the seed an
 * actor applies - execute_thunk()'s prng_seed() of the seed carried in the
 * actor's config - must be the one derived from its own space id, for the
 * maker's salt is not formed at the actor's construction but later, in
 * maker::setup(), from the PRNG state at the scenario's own setup()/run().
 * Applying the carried seed at the actor's start is what makes it govern the
 * stream: it discards the parent's inherited state before any draw of the
 * actor's own. Two halves make the seed reach the actors: configure_actor()
 * derives it into the stored config (before the actor is emplaced - its
 * params is a by-value copy, the cases-per-space-seed-derive anchor), and
 * the actor applies the carried seed instead of running the parent process'
 * state inherited at the fork time.
 *
 * The pin: two `append` invocations of the same command-line parameters and
 * fixed seed. The multi-actor run (`--append --append`, the space ids 1 and
 * 2, the private TBL0001/TBL0002 tables of one database) must write
 * DIFFERENT contents into the two tables. The single-process run (`--append`,
 * the space id 1 again, its own database) must write the SAME content as the
 * pair's first actor - the cross-process contract of
 * tests/mdbx-test-options.md («the same per-actor operation sequence ...
 * between the single-process and multi-actor invocations of the same command
 * line»). Red without the fix: no prng_seed() in execute_thunk(), the pair's
 * children start from the same fork-inherited state and write byte-identical
 * tables, while the single actor - whose process had drawn one review coin
 * where the pair's configure had drawn two - runs a different state than the
 * pair's first child and writes different content. These red legs rest on
 * nothing drawing from the PRNG between the fork loop's iterations - the
 * start path (osal_setup(), logging::setup(), osal_actor_start()) draws
 * nothing today; a draw added there would diversify the pre-fix children on
 * their own and let this pin pass on the unfixed code for the wrong reason.
 * Green with it: each stream runs from its carried seed alone (3 +
 * unsigned(bleach64(space_id)), i.e. 129622288 against 259252765 for the
 * space ids 1 and 2, the single actor carrying the first one), the pair's
 * streams diverge from their first draws and the single stream repeats the
 * pair's first one byte-for-byte.
 *
 * The seed 3 puts the configure-time review coins (the ordered/unordered
 * keygen choice, one flipcoin_x3() per actor drawn from the parent process'
 * stream) into the unordered/non-linear mode, where the keygen mesh is
 * non-zero and the maker salt - the direct function of the applied seed -
 * shapes the generated keys. So the tables diverge with the fix applied and
 * match without it, for the seed's own sake and not by an accident of the
 * keygen mode. */

namespace {

/* Each mdbx_test child's lifetime budget in native seconds (tests/AGENTS.md,
 * "Test timeouts", the in-test budgets bullet: it goes through
 * mdbx_tst_scaled_wait_seconds() at the use site). At the bound
 * tool_runner::run() kills and reaps a hung child and answers -2 for it. Two
 * bounded children plus the parent's own table scans stay inside the unit's
 * manifest entry (actor-prng-seed-gh0658=150 of tests/test-timeouts.cmake).
 *
 * The budget is sized for the Windows cells' process-spawn latency, not for
 * the pair's runtime (0.07-0.33 s normally): starting a fresh mdbx_test
 * process on the loaded hosted runners there takes tens of seconds - the
 * win-mingw-64 run (51930117503) killed the pair child by the former 10 s
 * bound with no output at all, its neighbors' spawn-dominated times
 * inflated 39-87x in the same run, while master's own run of the same cell
 * passed the unit at 0.33 s. The 60 s native bound keeps the healthy-under-
 * load starts inside, the env-open-contention-gh0317 shape (its 75 s child
 * budget, manifest 150). */
constexpr unsigned kChildRunSeconds = 60;

/* The reader owns its environment through the managed C++ API (tests/AGENTS.md,
 * "Hygiene and handles"), the construction's code goes through
 * mdbx_tst_rc_of() so the helper keeps reporting and returning false. A
 * freshly opened environment stays at the CORE_DBS floor until the
 * named-tables limit is raised - the DBI limit is a per-handle setting,
 * neither carried in the database nor derived at the open - and
 * mdbx_dbi_open() of any named table answers MDBX_DBS_FULL beyond that
 * floor. */
bool open_reader(const char *path, mdbx::env_managed &keeper) {
  const int rc = mdbx_tst_rc_of([&] {
    keeper = mdbx::env_managed(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                               mdbx::operate_parameters().set_max_maps(2).readonly().lazy_weak_tail(), false);
  });
  if (rc != MDBX_SUCCESS) {
    ADD_FAILURE() << path << ": open the reader environment, error " << rc << " " << mdbx_strerror(rc);
    return false;
  }
  return true;
}

/* The exact walk of a named table appending every key and value byte to the
 * digest, so the runs' contents are compared pairwise. A plain MDBX_NEXT
 * advances through the duplicates of a DUPSORT table as well as over the
 * keys, so one op covers both table kinds. The transaction and the cursor
 * own their handles through the managed classes; the destructor order
 * (the cursor first, then the transaction) is the original explicit
 * close-then-abort order, the codes the original dropped stay dropped. */
bool scan_named_table(mdbx::env_managed &env, const char *name, std::string &digest) {
  mdbx::txn_managed txn;
  if (int rc = mdbx_tst_rc_of([&] { txn = env.start_read(); }); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": begin the read transaction, error " << rc << " " << mdbx_strerror(rc);
    return false;
  }
  MDBX_dbi dbi = 0;
  if (int rc = mdbx_dbi_open(txn.handle(), name, MDBX_DB_ACCEDE, &dbi); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": mdbx_dbi_open(), error " << rc << " " << mdbx_strerror(rc);
    return false;
  }
  mdbx::cursor_managed cursor;
  if (int rc = mdbx_tst_rc_of([&] { cursor = txn.open_cursor(dbi); }); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": mdbx_cursor_open(), error " << rc << " " << mdbx_strerror(rc);
    return false;
  }

  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    digest.append(static_cast<const char *>(key.iov_base), key.iov_len);
    digest.push_back('|');
    digest.append(static_cast<const char *>(data.iov_base), data.iov_len);
    digest.push_back('\n');
    rc = mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << name << ": cursor walk failed, rc " << rc;

  return rc == MDBX_NOTFOUND;
}

} // namespace

TEST(actor_prng_seed_gh0658, per_space_streams) {
  const env_files_guard guard({"aps-gh0658.db", "aps-gh0658-single.db"});
  const std::string bin = tool_runner::test_bin();
  /* Two actors of the same params: `--append --append` takes the space ids
   * 1 and 2 (configure_actor() assigns last_space_id + 1), i.e. the private
   * tables TBL0001 and TBL0002 of one database; the single-process run
   * repeats the same command line with one `--append` - the space id 1
   * again, in its own database. */
  /* --nops=64: under `ctest --parallel` the loaded Windows runners gave the
   * pair of children 10.4-13.2 s against the 10 s child budget, so 256 ops
   * missed it - A quarter of the operations: they are the larger share of the
   * unit's time where it matters (0.07 s at 256 against 0.03 s at 64 on Linux,
   * the rest being the children's start; the unit ran 1.3-11.3 s on the
   * Windows runners before the change), which leaves headroom under the child
   * budget. (https://github.com/Mithril-mine/libmdbx-devel/issues/972); the
   * pin compares the streams, not the number of ops. */
  const std::vector<std::string> shared = {
      bin, "--nops=64", "--prng-seed=3", "--repeat=1", "--dont-cleanup-after", "--loglevel=notice", "--console=no"};
  std::vector<std::string> pair_args = shared;
  pair_args.insert(pair_args.end(), {"--pathname=aps-gh0658.db", "--append", "--append"});
  std::vector<std::string> single_args = shared;
  single_args.insert(single_args.end(), {"--pathname=aps-gh0658-single.db", "--append"});

  /* The children's captured output (the tests/support/child-log.h++ bundle).
   * One file serves both runs: the single run's open truncates the pair
   * run's capture, and every reachable failure reads the file before the
   * next run starts - the pair run is asserted, and its capture rides the
   * reader's failure message, before the single one begins. On a normal run
   * the file may stay empty: the children run with --console=no. */
  const std::string child_log = mdbx_tst::child_log_path();
  const mdbx_tst::child_log_guard log_guard{child_log};
  const int rc_pair = tool_runner::run(pair_args, nullptr, child_log.c_str(), child_log.c_str(),
                                       (int)mdbx_tst_scaled_wait_seconds(kChildRunSeconds));
  ASSERT_EQ(0, rc_pair) << "mdbx_test (the pair run) exited " << rc_pair
                        << " (-2 means killed by the child lifetime budget); its output:\n"
                        << mdbx_tst::child_log_excerpt(child_log.c_str());
  mdbx::env_managed pair_keeper;
  ASSERT_TRUE(open_reader("aps-gh0658.db", pair_keeper))
      << "the pair run's database cannot be opened; the pair child's output:\n"
      << mdbx_tst::child_log_excerpt(child_log.c_str());
  std::string first, second;
  const bool ok_first = scan_named_table(pair_keeper, "TBL0001", first);
  const bool ok_second = scan_named_table(pair_keeper, "TBL0002", second);

  const int rc_single = tool_runner::run(single_args, nullptr, child_log.c_str(), child_log.c_str(),
                                         (int)mdbx_tst_scaled_wait_seconds(kChildRunSeconds));
  ASSERT_EQ(0, rc_single) << "mdbx_test (the single run) exited " << rc_single
                          << " (-2 means killed by the child lifetime budget); its output:\n"
                          << mdbx_tst::child_log_excerpt(child_log.c_str());
  mdbx::env_managed single_keeper;
  ASSERT_TRUE(open_reader("aps-gh0658-single.db", single_keeper))
      << "the single run's database cannot be opened; the single child's output:\n"
      << mdbx_tst::child_log_excerpt(child_log.c_str());
  std::string single;
  const bool ok_single = scan_named_table(single_keeper, "TBL0001", single);

  ASSERT_TRUE(ok_first);
  ASSERT_TRUE(ok_second);
  ASSERT_TRUE(ok_single);
  EXPECT_FALSE(first.empty()) << "TBL0001 is empty, the first actor inserted nothing";
  EXPECT_FALSE(second.empty()) << "TBL0002 is empty, the second actor inserted nothing";
  EXPECT_NE(first, second) << "both actors produced identical content - the per-actor PRNG seed did not reach them";
  EXPECT_EQ(first, single)
      << "the single-process run's TBL0001 differs from the pair's - the per-actor sequence is not reproducible "
         "across the invocation modes";
}
