/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include <stdio.h>

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/check.h++"
#include "../../support/timeout-skip.h++"

namespace {

static int get(MDBX_txn *txn, MDBX_dbi dbi) {
  MDBX_val key = {(void *)"k", 1};
  MDBX_val val;
  return mdbx_get(txn, dbi, &key, &val);
}

TEST(nested_drop_abort, all) {
  const env_files_guard guard({"nested_drop_abort"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *dbfile = "nested_drop_abort";
  mdbx_env_delete(dbfile, MDBX_ENV_JUST_DELETE);
  mdbx::env_managed env(dbfile, mdbx::env_managed::create_parameters().set_file_mode_bits(0660),
                        mdbx::operate_parameters().set_max_maps(16).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed parent;
  ASSERT_NO_THROW(parent = env.start_write()) << "begin parent";

  MDBX_dbi dbi;
  MDBX_TST_CHECK(mdbx_dbi_open(parent.handle(), "t", MDBX_CREATE, &dbi), "create t");
  MDBX_val key = {(void *)"k", 1};
  MDBX_val val = {(void *)"v", 1};
  MDBX_TST_CHECK(mdbx_put(parent.handle(), dbi, &key, &val, (MDBX_put_flags_t)0), "put");
  MDBX_TST_CHECK(get(parent.handle(), dbi), "get before child");

  mdbx::txn_managed child;
  ASSERT_NO_THROW(child = parent.start_nested()) << "begin child";
  MDBX_TST_CHECK(mdbx_drop(child.handle(), dbi, true), "drop in child");
  ASSERT_NO_THROW(child.abort()) << "abort child";

  int old_rc = get(parent.handle(), dbi);
  MDBX_dbi reopened;
  int open_rc = mdbx_dbi_open(parent.handle(), "t", (MDBX_db_flags_t)0, &reopened);
  int get_rc = open_rc == MDBX_SUCCESS ? get(parent.handle(), reopened) : open_rc;

  printf("libmdbx %u.%u.%u.%u (%s)\n", mdbx_version.major, mdbx_version.minor, mdbx_version.patch, mdbx_version.tweak,
         mdbx_version.git.describe);
  printf("old DBI after child abort: %d (%s)\n", old_rc, mdbx_strerror(old_rc));
  printf("reopen after child abort: %d (%s)\n", open_rc, mdbx_strerror(open_rc));
  printf("get through reopened DBI: %d (%s)\n", get_rc, mdbx_strerror(get_rc));

  ASSERT_NO_THROW(parent.abort()) << "abort parent";
}

} // namespace
