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

/* The subtable root field sits at offset 8 inside a tree_t record:
 * u16 flags, u16 height, u32 dupfix_size, then pgno_t root. The offset is
 * provided by the testing API (mdbx_tst_tree_offset_root()), computed from
 * the live definition - see tests/AGENTS.md, `@anchor:tests-agents-md-testing-api` and issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 3. */
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace {

TEST(subtree_root_corrupt_gh0017, all) {
  const env_files_guard guard({"subtree_root_corrupt_gh0017"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *path = "subtree_root_corrupt_gh0017";
  mdbx_env_delete(path, MDBX_ENV_JUST_DELETE);
  MDBX_env *env = NULL;
  MDBX_TST_CHECK(mdbx_env_create(&env), "env_create");
  MDBX_TST_CHECK(mdbx_env_set_maxdbs(env, 4), "set_maxdbs");
  MDBX_TST_CHECK(mdbx_env_open(env, path, MDBX_NOSUBDIR | MDBX_WRITEMAP | MDBX_EXCLUSIVE, 0664), "env_open");

  MDBX_txn *txn = NULL;
  MDBX_TST_CHECK(mdbx_txn_begin(env, NULL, (MDBX_txn_flags_t)0, &txn), "txn_begin(w)");
  MDBX_dbi sub;
  MDBX_TST_CHECK(mdbx_dbi_open(txn, "s", MDBX_CREATE, &sub), "dbi_open(s)");
  MDBX_val k = {(void *)"k", 1}, v = {(void *)"v", 1};
  MDBX_TST_CHECK(mdbx_put(txn, sub, &k, &v, (MDBX_put_flags_t)0), "put");
  MDBX_TST_CHECK(mdbx_txn_commit(txn), "commit");

  MDBX_TST_CHECK(mdbx_txn_begin(env, NULL, MDBX_TXN_RDONLY, &txn), "txn_begin(r)");
  MDBX_val name = {(void *)"s", 1}, treerec;
  MDBX_TST_CHECK(mdbx_get(txn, 1 /*MAIN_DBI*/, &name, &treerec), "get(MAIN,'s')");
  uint32_t old_root, bad_root = 0x40000000u; /* far beyond first_unallocated, not P_INVALID */
  memcpy(&old_root, (char *)treerec.iov_base + mdbx_tst_tree_offset_root(), 4);
  memcpy((char *)treerec.iov_base + mdbx_tst_tree_offset_root(), &bad_root, 4);
  printf("corrupted subtable root pgno: %u -> %u\n", old_root, bad_root);
  mdbx_txn_abort(txn);

  printf("calling mdbx_env_chk()...\n");
  fflush(stdout);
  MDBX_chk_callbacks_t cb;
  memset(&cb, 0, sizeof(cb));
  MDBX_chk_context_t ctx;
  memset(&ctx, 0, sizeof(ctx));
  int rc = mdbx_env_chk(env, &cb, &ctx, MDBX_CHK_DEFAULTS, MDBX_chk_info, 0);
  printf("mdbx_env_chk returned %s (%d) -- NO CRASH (bug fixed?)\n", mdbx_strerror(rc), rc);
  mdbx_env_close(env);
}

} // namespace
