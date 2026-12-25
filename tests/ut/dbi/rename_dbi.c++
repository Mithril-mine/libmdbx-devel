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

/*
Repro for mdbx_dbi_rename() on a DBI created in the current write transaction,
followed by mdbx_dbi_open() of the old name.

Compile from /home/cosmin:

        cc -std=c11 -Wall -Wextra -DMDBX_DEBUG=1 -Isdk/c/mdbx/src \
                sdk/tests/mdbx_rename_repro.c sdk/c/mdbx/src/mdbx.c \
                -pthread -ldl -o /tmp/mdbx_rename_repro

Run:

        /tmp/mdbx_rename_repro top
        /tmp/mdbx_rename_repro nested

Observed with MDBX_DEBUG=1:

        * top: mdbx_dbi_rename() succeeds, mdbx_dbi_open(old name) returns
          MDBX_NOTFOUND, then mdbx_txn_commit() asserts.
        * nested: child commit succeeds, then parent commit asserts.
*/

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/check.h++"
#include "../../support/timeout-skip.h++"

#include <stdio.h>
#include <string.h>

namespace {

static void create_put_rename(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  MDBX_val key = {(void *)"k", 1};
  MDBX_val val = {(void *)"v", 1};
  int rc = mdbx_dbi_open(txn, "t", (MDBX_db_flags_t)0, &dbi);
  if (rc != MDBX_NOTFOUND)
    MDBX_TST_CHECK(rc, "mdbx_dbi_open t without MDBX_CREATE");
  MDBX_TST_CHECK(mdbx_dbi_open(txn, "t", MDBX_CREATE, &dbi), "mdbx_dbi_open t with MDBX_CREATE");
  MDBX_TST_CHECK(mdbx_put(txn, dbi, &key, &val, (MDBX_put_flags_t)0), "mdbx_put t/k");
  MDBX_TST_CHECK(mdbx_dbi_rename(txn, dbi, "u"), "mdbx_dbi_rename t -> u");
}

static void reopen_old_name(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  int rc = mdbx_dbi_open(txn, "t", (MDBX_db_flags_t)0, &dbi);
  if (rc == MDBX_NOTFOUND)
    puts("reopen old name: MDBX_NOTFOUND");
  else
    MDBX_TST_CHECK(rc, "mdbx_dbi_open old name");
}

static void run_top(mdbx::env_managed &env) {
  mdbx::txn_managed txn;
  ASSERT_NO_THROW(txn = env.start_write()) << "mdbx_txn_begin top";
  create_put_rename(txn.handle());
  reopen_old_name(txn.handle());
  puts("top: rename succeeded; committing");
  fflush(stdout);
  ASSERT_NO_THROW(txn.commit()) << "mdbx_txn_commit top";
  puts("top: commit succeeded");
}

static void run_nested(mdbx::env_managed &env) {
  mdbx::txn_managed parent;
  ASSERT_NO_THROW(parent = env.start_write()) << "mdbx_txn_begin parent";
  mdbx::txn_managed child;
  ASSERT_NO_THROW(child = parent.start_nested()) << "mdbx_txn_begin child";
  create_put_rename(child.handle());
  reopen_old_name(child.handle());
  puts("nested: rename succeeded; committing child");
  fflush(stdout);
  ASSERT_NO_THROW(child.commit()) << "mdbx_txn_commit child";
  puts("nested: child commit succeeded; committing parent");
  fflush(stdout);
  ASSERT_NO_THROW(parent.commit()) << "mdbx_txn_commit parent";
  puts("nested: parent commit succeeded");
}

TEST(rename_dbi, all) {
  const env_files_guard guard({"rename_repro"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *path = "rename_repro";
  MDBX_TST_CHECK(mdbx_env_delete(path, MDBX_ENV_JUST_DELETE), "mdbx_env_delete");

  {
    mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0660),
                          mdbx::operate_parameters().set_max_maps(16).write_file_io().lazy_weak_tail(), false);
    run_top(env);
  }
  MDBX_TST_CHECK(mdbx_env_delete(path, MDBX_ENV_JUST_DELETE), "mdbx_env_delete");

  {
    mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_file_mode_bits(0660),
                          mdbx::operate_parameters().set_max_maps(16).write_file_io().lazy_weak_tail(), false);
    run_nested(env);
  }
  MDBX_TST_CHECK(mdbx_env_delete(path, MDBX_ENV_JUST_DELETE), "mdbx_env_delete");
}

} // namespace
