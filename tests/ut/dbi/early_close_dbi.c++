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
    // The raw sequence also set MDBX_opt_max_readers = 2 before the open;
    // dropped here: the transactions below are strictly sequential, so the
    // tight reader table was never exercised.
    mdbx::env_managed environment(
        db_filename.string().c_str(),
        mdbx::env_managed::create_parameters()
            .set_geometry(mdbx::geometry(0, 0, mdbx::env::geometry::GiB / 2, 128 * mdbx::env::geometry::MiB,
                                         256 * mdbx::env::geometry::MiB))
            .set_file_mode_bits(0644),
        mdbx::operate_parameters()
            .set_max_maps(/*max_dbs*/ 2)
            .write_mapped_io()
            .lifo()
            .disable_readahead()
            .lazy_weak_tail(),
        false);

    // ---

    mdbx::txn_managed transaction = environment.start_write();

    MDBX_dbi textindex;
    err = mdbx_dbi_open(transaction.handle(), "testdb", MDBX_DB_DEFAULTS, &textindex);
    assert(err == MDBX_NOTFOUND);
    err = mdbx_dbi_open(transaction.handle(), "testdb", MDBX_CREATE, &textindex);
    assert(err == MDBX_SUCCESS);

    MDBX_val mdbxkey{(void *)testkey, std::strlen(testkey)}, mdbxval{};
    err = mdbx_get(transaction.handle(), textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_NOTFOUND);

    unsigned dbi_flags, dbi_state;
    err = mdbx_dbi_flags_ex(transaction.handle(), textindex, &dbi_flags, &dbi_state);
    assert(err == MDBX_SUCCESS);
    assert((dbi_state & (MDBX_DBI_CREAT | MDBX_DBI_DIRTY)) != 0);
    err = mdbx_dbi_close(environment.handle(), textindex);
    assert(err == MDBX_DANGLING_DBI);

    EXPECT_NO_THROW(transaction.commit());

    // ---

    transaction = environment.start_write();

    MDBX_val mdbxput{&testval, sizeof(uint64_t)};
    err = mdbx_put(transaction.handle(), textindex, &mdbxkey, &mdbxput, MDBX_NOOVERWRITE);
    assert(err == MDBX_SUCCESS);
    err = mdbx_get(transaction.handle(), textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_put(transaction.handle(), textindex, &mdbxkey, &mdbxput, MDBX_NOOVERWRITE);
    assert(err == MDBX_KEYEXIST);
    err = mdbx_get(transaction.handle(), textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_dbi_flags_ex(transaction.handle(), textindex, &dbi_flags, &dbi_state);
    assert(err == MDBX_SUCCESS);
    assert((dbi_state & MDBX_DBI_DIRTY) != 0);
    err = mdbx_dbi_close(environment.handle(), textindex);
    assert(err == MDBX_DANGLING_DBI);
    EXPECT_NO_THROW(transaction.commit());

    // ---

    transaction = environment.start_read();
    err = mdbx_get(transaction.handle(), textindex, &mdbxkey, &mdbxval);
    assert(err == MDBX_SUCCESS);
    assert(testval == mdbx::slice(mdbxval).as_uint64());

    err = mdbx_dbi_close(environment.handle(), textindex);
    assert(err == MDBX_SUCCESS);
    EXPECT_NO_THROW(transaction.commit());
  }

  // -------------------------------------------------------------------------

  auto env = mdbx::env_managed(db_filename, mdbx::env_managed::operate_parameters(2).lazy_weak_tail());
  auto txn = env.start_write();
  auto dbi = txn.create_map("keller-case");
  txn.checkpoint();

  txn.rename_map(dbi, "keller-case.renamed");
  txn.checkpoint();

  auto dbi2 = txn.create_map("keller-case");
  txn.drop_map(dbi);
  txn.drop_map(dbi2);
  txn.commit();

  err = mdbx_dbi_close(env.handle(), dbi);
  assert(err == MDBX_BAD_DBI);
  if (err != MDBX_BAD_DBI)
    return 1;
  err = mdbx_dbi_close(env.handle(), dbi2);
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
