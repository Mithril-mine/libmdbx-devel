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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <cstring>
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/scoped-env.h++"
#include "../../support/timeout-skip.h++"

#include <iostream>

namespace {

static const char *const testkey = "testkey";
static uint64_t testval = 11;

int doit() {
  mdbx::path db_filename = "test-early_close_dbi";
  mdbx::env_managed::remove(db_filename);

  MDBX_MAYBE_UNUSED int err = 0;
  {
    mdbx_tst::geometry geo;
    geo.size_lower = 0;
    geo.size_now = 0;
    geo.size_upper = mdbx::env::geometry::GiB / 2;
    geo.growth_step = 128 * mdbx::env::geometry::MiB;
    geo.shrink_threshold = 256 * mdbx::env::geometry::MiB;
    MDBX_env_flags_t flags(MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_LIFORECLAIM | MDBX_NORDAHEAD);
    mdbx_tst::scoped_env environment;
    // The raw sequence also set MDBX_opt_max_readers = 2 before the open;
    // dropped here (create_and_open has no pre-open option hook): the
    // transactions below are strictly sequential, so the tight reader
    // table was never exercised.
    environment.create_and_open(db_filename.string().c_str(), flags, 0644, /*max_dbs*/ 2, geo);

    // ---

    MDBX_txn *transaction;
    err = mdbx_txn_begin(environment, nullptr, MDBX_TXN_READWRITE, &transaction);
    assert(err == MDBX_SUCCESS);

    MDBX_dbi textindex;
    err = mdbx_dbi_open(transaction, "testdb", MDBX_DB_DEFAULTS, &textindex);
    assert(err == MDBX_NOTFOUND);
    err = mdbx_dbi_open(transaction, "testdb", MDBX_CREATE, &textindex);
    assert(err == MDBX_SUCCESS);

    MDBX_val mdbxkey{(void *)testkey, std::strlen(testkey)}, mdbxval{};
    err = mdbx_get(transaction, textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_NOTFOUND);

    unsigned dbi_flags, dbi_state;
    err = mdbx_dbi_flags_ex(transaction, textindex, &dbi_flags, &dbi_state);
    assert(err == MDBX_SUCCESS);
    assert((dbi_state & (MDBX_DBI_CREAT | MDBX_DBI_DIRTY)) != 0);
    err = mdbx_dbi_close(environment, textindex);
    assert(err == MDBX_DANGLING_DBI);

    err = mdbx_txn_commit(transaction);
    assert(err == MDBX_SUCCESS);

    // ---

    err = mdbx_txn_begin(environment, nullptr, MDBX_TXN_READWRITE, &transaction);
    assert(err == MDBX_SUCCESS);

    MDBX_val mdbxput{&testval, sizeof(uint64_t)};
    err = mdbx_put(transaction, textindex, &mdbxkey, &mdbxput, MDBX_NOOVERWRITE);
    assert(err == MDBX_SUCCESS);
    err = mdbx_get(transaction, textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_put(transaction, textindex, &mdbxkey, &mdbxput, MDBX_NOOVERWRITE);
    assert(err == MDBX_KEYEXIST);
    err = mdbx_get(transaction, textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_dbi_flags_ex(transaction, textindex, &dbi_flags, &dbi_state);
    assert(err == MDBX_SUCCESS);
    assert((dbi_state & MDBX_DBI_DIRTY) != 0);
    err = mdbx_dbi_close(environment, textindex);
    assert(err == MDBX_DANGLING_DBI);
    err = mdbx_txn_commit(transaction);
    assert(err == MDBX_SUCCESS);

    // ---

    err = mdbx_txn_begin(environment, nullptr, MDBX_TXN_RDONLY, &transaction);
    assert(err == MDBX_SUCCESS);
    err = mdbx_get(transaction, textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_dbi_close(environment, textindex);
    assert(err == MDBX_SUCCESS);
    err = mdbx_txn_commit(transaction);
    assert(err == MDBX_SUCCESS);
  }

  // -------------------------------------------------------------------------

  auto env = mdbx::env_managed(db_filename, mdbx::env_managed::operate_parameters(2));
  auto txn = env.start_write();
  auto dbi = txn.create_map("keller-case");
  txn.checkpoint();

  txn.rename_map(dbi, "keller-case.renamed");
  txn.checkpoint();

  auto dbi2 = txn.create_map("keller-case");
  txn.drop_map(dbi);
  txn.drop_map(dbi2);
  txn.commit();

  err = mdbx_dbi_close(env, dbi);
  assert(err == MDBX_BAD_DBI);
  if (err != MDBX_BAD_DBI)
    return 1;
  err = mdbx_dbi_close(env, dbi2);
  assert(err == MDBX_BAD_DBI);
  if (err != MDBX_BAD_DBI)
    return 2;

  return 0;
}

TEST(early_close_dbi, all) {
  const env_files_guard guard({"test-early_close_dbi"});
  MDBX_TST_TIMEOUT_SKIP();
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}

} // namespace
