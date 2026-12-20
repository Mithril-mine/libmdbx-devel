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

/* issue https://github.com/Mithril-mine/libmdbx-devel/issues/58 — mdbx_env_copy(..., MDBX_CP_OVERWRITE) / mdbx_copy -f
 * must not delete a pre-existing destination database on POSIX when it cannot lock it. The destination is not created
 * by this call; it belongs to another live environment. The failure happens before any write, so the file must survive.
 */
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

static bool mkdb(const char *path, const char *tag) {
  MDBX_env *env = NULL;
  if (!mdbx_tst_expect_ok(mdbx_env_create(&env), "mdbx_env_create"))
    return false;
  mdbx_env_set_geometry(env, -1, -1, 16 << 20, -1, -1, -1);
  if (!mdbx_tst_expect_ok(mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644), "mdbx_env_open")) {
    mdbx_env_close(env);
    return false;
  }
  MDBX_txn *txn = NULL;
  if (!mdbx_tst_expect_ok(mdbx_txn_begin(env, NULL, (MDBX_txn_flags_t)0, &txn), "mdbx_txn_begin")) {
    mdbx_env_close(env);
    return false;
  }
  MDBX_dbi dbi;
  if (!mdbx_tst_expect_ok(mdbx_dbi_open(txn, NULL, (MDBX_db_flags_t)0, &dbi), "mdbx_dbi_open")) {
    /* abort BEFORE the close: the write txn is the basal txn, the close
     * destroys it - the reverse order would use the freed handle */
    mdbx_txn_abort(txn);
    mdbx_env_close(env);
    return false;
  }
  MDBX_val key = {.iov_base = (void *)"k", .iov_len = 1};
  MDBX_val value = {.iov_base = (void *)tag, .iov_len = strlen(tag)};
  if (!mdbx_tst_expect_ok(mdbx_put(txn, dbi, &key, &value, (MDBX_put_flags_t)0), "mdbx_put")) {
    mdbx_txn_abort(txn);
    mdbx_env_close(env);
    return false;
  }
  if (!mdbx_tst_expect_ok(mdbx_txn_commit(txn), "mdbx_txn_commit")) {
    mdbx_env_close(env);
    return false;
  }
  mdbx_env_close(env);
  return true;
}

static int exists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}

/* The two databases are NOSUBDIR files inside the directory: their names and
 * the names of their -lck companions are what the env_files_guard takes. The
 * container directory itself is a plain mkdir()ed directory, not a database
 * file - mdbx_env_delete() has no shape for an empty plain directory and would
 * answer ENOFILE for it - so it goes through this scope, which also clears the
 * leftover of an earlier crashed run before the test's mkdir(). */
const std::string kDir = "issue_gh58";
const std::string kSrcDb = kDir + "/src.db";
const std::string kDstDb = kDir + "/dst.db";

struct dir_scope {
  dir_scope() { rmdir(kDir.c_str()); }
  ~dir_scope() { rmdir(kDir.c_str()); }
};

TEST(overwrite_live_dest_gh0058, copy_overwrite_must_not_delete_live_destination) {
  /* the directory scope is declared before the guard, so it is destroyed
   * after it: the files are deleted first, then the emptied directory */
  const dir_scope dir;
  const env_files_guard guard({kSrcDb.c_str(), kDstDb.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  if (mkdir(kDir.c_str(), 0755) && access(kDir.c_str(), F_OK)) {
    perror("mkdir");
    FAIL();
    return;
  }
  ASSERT_TRUE(mkdb(kSrcDb.c_str(), "source")) << "mkdb(src_db)";
  ASSERT_TRUE(mkdb(kDstDb.c_str(), "PRECIOUS-DESTINATION")) << "mkdb(dst_db)";

  /* another live holder of the destination */
  MDBX_env *live = NULL;
  MDBX_TST_CHECK(mdbx_env_create(&live), "mdbx_env_create(live)");
  MDBX_TST_CHECK(mdbx_env_open(live, kDstDb.c_str(), MDBX_NOSUBDIR, 0644), "mdbx_env_open(live)");

  /* the copy source, opened read-only */
  MDBX_env *src = NULL;
  MDBX_TST_CHECK(mdbx_env_create(&src), "mdbx_env_create(src)");
  MDBX_TST_CHECK(mdbx_env_open(src, kSrcDb.c_str(), MDBX_NOSUBDIR | MDBX_RDONLY, 0644), "mdbx_env_open(src)");

  int rc = mdbx_env_copy(src, kDstDb.c_str(), MDBX_CP_OVERWRITE);
  printf("mdbx_env_copy(MDBX_CP_OVERWRITE): %s (%d)\n", mdbx_strerror(rc), rc);
  /* The invariant this test guards is that the destination is never deleted,
   * whatever the outcome of the copy. On classic-fcntl builds an in-process
   * lock does not conflict (fcntl locks are per-process), so the copy may
   * legitimately succeed and overwrite the file; with OFD locks it fails with
   * a lock conflict, and then the live holder must still read its data. */
  EXPECT_TRUE(exists(kDstDb.c_str())) << "the live destination must survive a failed copy";

  if (rc != MDBX_SUCCESS) {
    /* the live holder must still be able to read its value */
    MDBX_txn *txn = NULL;
    MDBX_TST_CHECK(mdbx_txn_begin(live, NULL, MDBX_TXN_RDONLY, &txn), "mdbx_txn_begin(live)");
    MDBX_dbi dbi;
    MDBX_TST_CHECK(mdbx_dbi_open(txn, NULL, (MDBX_db_flags_t)0, &dbi), "mdbx_dbi_open(live)");
    MDBX_val key = {.iov_base = (void *)"k", .iov_len = 1};
    MDBX_val value = {.iov_base = NULL, .iov_len = 0};
    rc = mdbx_get(txn, dbi, &key, &value);
    ASSERT_EQ(rc, MDBX_SUCCESS);
    EXPECT_EQ(value.iov_len, strlen("PRECIOUS-DESTINATION"));
    EXPECT_EQ(memcmp(value.iov_base, "PRECIOUS-DESTINATION", value.iov_len), 0);
    mdbx_txn_abort(txn);
  }

  mdbx_env_close(src);
  mdbx_env_close(live);

  printf("RESULT: destination survived, holder still readable\n");
}

} // namespace
