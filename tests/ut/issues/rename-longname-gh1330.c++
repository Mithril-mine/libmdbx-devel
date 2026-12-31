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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../test-env.h++"

#include <string>

namespace {

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1330
// mdbx_dbi_rename2() did not check the new name's length against the bound
// dbi_open() enforces before any lookup (the leaf-node bound of the MAIN-dbi's
// N_TREE record). A name in the interval (name_bound, MAIN-key-limit] passed
// the MAIN key-length check inside the rename, reached the node layer and
// answered the internal MDBX_PROBLEM (-30779) instead of a clean refusal,
// leaving the transaction poisoned. The fix refuses any name longer than the
// dbi_open() bound with MDBX_BAD_VALSIZE, before touching the registry.
// The bounds are derived at runtime from the API limits (no page-size
// constants, one source for both host-width legs): the name bound is the
// MDBX_DUPSORT API limit, the MAIN-dbi key limit (what the rename's internal
// put checks against) is the defaults-flag one.

struct name_bounds {
  int name_limit;
  int put_limit;
};

name_bounds derive_bounds(const MDBX_env *env) {
  name_bounds bounds;
  bounds.name_limit = mdbx_env_get_maxkeysize_ex(env, MDBX_DUPSORT);
  bounds.put_limit = mdbx_env_get_maxkeysize_ex(env, MDBX_DB_DEFAULTS);
  /* The dbi_open() gate (the leaf-node bound) sits strictly below the MAIN-dbi
   * key limit (the branch-node bound), so the middle length class is non-empty
   * on every page size. */
  EXPECT_GT(bounds.put_limit, bounds.name_limit) << "the middle length class must be non-empty";
  EXPECT_GT(bounds.name_limit, 0);
  return bounds;
}

std::string name_of_length(int len) { return std::string((size_t)len, 'n'); }

MDBX_val val_of(const std::string &name) { return MDBX_val{const_cast<char *>(name.data()), name.size()}; }

mdbx::env_managed open_issue_env(const std::string &testdb) {
  return mdbx::env_managed(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
}

/* The premise pin: the dbi_open() gate accepts a name of exactly the name-bound
 * length (the lookup answers MDBX_NOTFOUND, not EINVAL) and refuses a longer
 * one with MDBX_EINVAL before any lookup. */
void check_dbi_open_gate(mdbx::env_managed &env, const name_bounds &bounds) {
  mdbx::txn_managed rtxn = env.start_read();
  MDBX_dbi dbi = 0;
  const std::string at_limit = name_of_length(bounds.name_limit);
  MDBX_val name = val_of(at_limit);
  EXPECT_EQ(MDBX_NOTFOUND, mdbx_dbi_open2(rtxn.handle(), &name, MDBX_DB_DEFAULTS, &dbi))
      << "a name of the bound length must pass the dbi_open() gate";
  const std::string over_limit = name_of_length(bounds.name_limit + 1);
  name = val_of(over_limit);
  EXPECT_EQ(MDBX_EINVAL, mdbx_dbi_open2(rtxn.handle(), &name, MDBX_DB_DEFAULTS, &dbi))
      << "a name one byte over the bound must be refused by the dbi_open() gate";
  ASSERT_NO_THROW(rtxn.abort());
}

} // namespace

/* A name of exactly the bound length stays legal: the rename succeeds, commits
 * and the table is reachable under the new name. */
TEST(rename_longname_gh1330, boundary_name_at_limit_succeeds) {
  const env_files_guard guard({"issue1330-boundary.mdbx"});
  const std::string testdb = "issue1330-boundary.mdbx";
  mdbx::env_managed env = open_issue_env(testdb);
  const name_bounds bounds = derive_bounds(env.handle());
  check_dbi_open_gate(env, bounds);

  MDBX_dbi dbi = 0;
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "seed", MDBX_CREATE, &dbi));
    ASSERT_NO_THROW(txn.commit());
  }

  /* rename to a name of exactly the bound length: success. */
  {
    mdbx::txn_managed txn = env.start_write();
    const std::string at_limit = name_of_length(bounds.name_limit);
    MDBX_val name = val_of(at_limit);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_rename2(txn.handle(), dbi, &name));
    ASSERT_NO_THROW(txn.commit());
  }

  /* the table is reachable under the new name, and renaming back works. */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi reopened = 0;
    const std::string at_limit = name_of_length(bounds.name_limit);
    MDBX_val name = val_of(at_limit);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_DB_DEFAULTS, &reopened));
    ASSERT_EQ(dbi, reopened);
    const std::string back = "seed";
    name = val_of(back);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_rename2(txn.handle(), dbi, &name));
    ASSERT_NO_THROW(txn.commit());
  }

  ASSERT_NO_THROW(env.close());
  mdbx::env::remove(testdb);
}

/* Any name longer than the dbi_open() bound is refused with a clean
 * MDBX_BAD_VALSIZE, before any registry work: the middle class (past the open
 * gate, still within the MAIN-dbi key limit) included - on the unfixed code
 * those lengths answered the internal MDBX_PROBLEM and poisoned the
 * transaction. After each refusal the transaction must stay usable. */
TEST(rename_longname_gh1330, over_limit_refused_bad_valsize) {
  const env_files_guard guard({"issue1330-overlimit.mdbx"});
  const std::string testdb = "issue1330-overlimit.mdbx";
  mdbx::env_managed env = open_issue_env(testdb);
  const name_bounds bounds = derive_bounds(env.handle());
  check_dbi_open_gate(env, bounds);

  MDBX_dbi dbi = 0;
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "seed", MDBX_CREATE, &dbi));
    ASSERT_NO_THROW(txn.commit());
  }

  /* The refused lengths: just past the open gate, the largest one that still
   * passes the rename's internal MAIN-key-length check (the unfixed middle
   * class), and the first one beyond it. */
  const int lengths[] = {bounds.name_limit + 1, bounds.put_limit, bounds.put_limit + 1};
  std::string current = "seed";
  for (int i = 0; i < 3; ++i) {
    mdbx::txn_managed txn = env.start_write();

    /* the refusal itself: MDBX_BAD_VALSIZE, not the internal MDBX_PROBLEM. */
    const std::string over = name_of_length(lengths[i]);
    MDBX_val name = val_of(over);
    EXPECT_EQ(MDBX_BAD_VALSIZE, mdbx_dbi_rename2(txn.handle(), dbi, &name))
        << "rc of the refused rename at length " << lengths[i];

    /* the refusal left the registry and the transaction intact: the table is
     * still reachable under the committed name and a valid rename succeeds in
     * the same transaction. */
    MDBX_val current_val = val_of(current);
    MDBX_dbi reopened = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &current_val, MDBX_DB_DEFAULTS, &reopened));
    ASSERT_EQ(dbi, reopened);
    const std::string next = "renamed-" + std::to_string(i);
    MDBX_val next_val = val_of(next);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_rename2(txn.handle(), dbi, &next_val));
    ASSERT_NO_THROW(txn.commit());
    current = next;
  }

  ASSERT_NO_THROW(env.close());
  mdbx::env::remove(testdb);
}
