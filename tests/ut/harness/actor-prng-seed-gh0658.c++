/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "../../support/env-guard.h++"
#include "../issues/tool_runner.h"
#include "../test-env.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

/* The per-actor PRNG seed (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/658): the seed an
 * actor applies - execute_thunk()'s prng_seed() of the seed carried in the
 * actor's config - must be the one derived from its own space id, for the
 * maker's salt is a function of the PRNG state at the actor's construction.
 * Two halves make the seed reach the actors: configure_actor() derives it
 * into the stored config (before the actor is emplaced - its params is a
 * by-value copy, the cases-per-space-seed-derive anchor), and the actor
 * applies the carried seed instead of running the parent process' state
 * inherited at the fork time.
 *
 * The pin: one multi-actor run with two `append` actors of the same params
 * (their private TBL0001/TBL0002 tables, nops-bounded, fixed seed) must
 * write DIFFERENT contents into the two tables. Red without the fix: no
 * prng_seed() in execute_thunk(), both children start from the same
 * fork-inherited state, take the same coin flips and write byte-identical
 * tables. Green with it: the stored seeds differ (bleach(1) against
 * bleach(2) added to the seed 3), the applied streams diverge from the
 * first draw.
 *
 * The seed 3 puts both actors' configure-time review coins (the
 * ordered/unordered keygen choice, one flipcoin_x3() per actor drawn from
 * the parent process' stream) into the unordered/non-linear mode, where the
 * keygen mesh is non-zero and the maker salt - the direct function of the
 * applied seed - shapes the generated keys. So the tables diverge with the
 * fix applied and match without it, for the seed's own sake and not by an
 * accident of the keygen mode. */

namespace {

static std::string test_bin() {
  const char *via_env = std::getenv("MDBX_TEST_BIN");
  return (via_env && *via_env) ? std::string(via_env) : tool_runner::tool_path("mdbx_test");
}

/* The exact walk of a named table appending every key and value byte to the
 * digest, so the two actors' contents are compared pairwise. */
static bool scan_named_table(MDBX_env *env, const char *name, std::string &digest) {
  MDBX_txn *txn = nullptr;
  if (int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": mdbx_txn_begin(), error " << rc << " " << mdbx_strerror(rc);
    return false;
  }
  MDBX_dbi dbi = 0;
  if (int rc = mdbx_dbi_open(txn, name, MDBX_DB_ACCEDE, &dbi); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": mdbx_dbi_open(), error " << rc << " " << mdbx_strerror(rc);
    mdbx_txn_abort(txn);
    return false;
  }
  MDBX_cursor *cursor = nullptr;
  if (int rc = mdbx_cursor_open(txn, dbi, &cursor); rc != MDBX_SUCCESS) {
    ADD_FAILURE() << name << ": mdbx_cursor_open(), error " << rc << " " << mdbx_strerror(rc);
    mdbx_txn_abort(txn);
    return false;
  }

  MDBX_val key, data;
  int rc = mdbx_cursor_get(cursor, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    digest.append(static_cast<const char *>(key.iov_base), key.iov_len);
    digest.push_back('|');
    digest.append(static_cast<const char *>(data.iov_base), data.iov_len);
    digest.push_back('\n');
    rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT_DUP);
    if (rc == MDBX_NOTFOUND)
      rc = mdbx_cursor_get(cursor, &key, &data, MDBX_NEXT);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << name << ": cursor walk failed, rc " << rc;

  mdbx_cursor_close(cursor);
  mdbx_txn_abort(txn);
  return rc == MDBX_NOTFOUND;
}

} // namespace

TEST(actor_prng_seed_gh0658, per_space_streams) {
  const env_files_guard guard({"aps-gh0658.db"});
  const std::string bin = test_bin();
  /* Two actors of the same params: `--append --append` takes the space ids
   * 1 and 2 (configure_actor() assigns last_space_id + 1), i.e. the private
   * tables TBL0001 and TBL0002 of one database. */
  const int rc =
      tool_runner::run({bin, "--nops=256", "--prng-seed=3", "--repeat=1", "--pathname=aps-gh0658.db",
                        "--dont-cleanup-after", "--loglevel=notice", "--console=no", "--append", "--append"});
  ASSERT_EQ(0, rc) << "mdbx_test exited " << rc;

  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, "aps-gh0658.db", MDBX_RDONLY | MDBX_NOSUBDIR, 0));
  std::string first, second;
  const bool ok_first = scan_named_table(env, "TBL0001", first);
  const bool ok_second = scan_named_table(env, "TBL0002", second);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_close(env));

  ASSERT_TRUE(ok_first);
  ASSERT_TRUE(ok_second);
  EXPECT_FALSE(first.empty()) << "TBL0001 is empty, the first actor inserted nothing";
  EXPECT_FALSE(second.empty()) << "TBL0002 is empty, the second actor inserted nothing";
  EXPECT_NE(first, second) << "both actors produced identical content - the per-actor PRNG seed did not reach them";
}
