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

/* rthc_lckless.c — rthc_thread_dtor() dereferences a null lck_mmap.lck for any
 * lck-less environment registered in the same process. */
#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

/* The assertion cannot run from the pthread body (a gtest ASSERT records
 * and returns only within the calling function, and gtest is not
 * thread-safe beyond the main thread): the body reports its outcome
 * through the return code, the TEST asserts it after the join - loudly,
 * like the former exit(2) was. */
static int reader_thread_body(MDBX_env *env) {
  MDBX_txn *txn = NULL;
  /* binds a reader slot -> thread_rthc_set() -> dtor will run at thread exit */
  const int rc = mdbx_txn_begin(env, NULL, MDBX_TXN_RDONLY, &txn);
  if (rc != MDBX_SUCCESS)
    return rc;
  mdbx_txn_abort(txn);
  return MDBX_SUCCESS;
}

static void *reader_thread(void *arg) { return (void *)(intptr_t)reader_thread_body((MDBX_env *)arg); }

TEST(rthc_lckless_dtor_gh0016, all) {
  const env_files_guard guard({"issue_gh16.norm.db"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *dir = "issue_gh16";
  char rodb[512], normdb[512], buf[600];
  snprintf(rodb, sizeof(rodb), "%s/ro.db", dir);
  snprintf(normdb, sizeof(normdb), "%s.norm.db", dir);

  /* fresh state */
  chmod(dir, 0755);
  snprintf(buf, sizeof(buf), "%s/ro.db", dir);
  unlink(buf);
  snprintf(buf, sizeof(buf), "%s/ro.db-lck", dir);
  unlink(buf);
  rmdir(dir);
  unlink(normdb);
  snprintf(buf, sizeof(buf), "%s-lck", normdb);
  unlink(buf);
  if (mkdir(dir, 0755) && access(dir, F_OK)) {
    perror("mkdir");
    FAIL();
    return;
  }

  /* 1. create the soon-to-be read-only DB normally, then close it */
  {
    MDBX_env *env = NULL;
    MDBX_TST_CHECK(mdbx_env_create(&env), "mdbx_env_create(rodb)");
    MDBX_TST_CHECK(mdbx_env_open(env, rodb, MDBX_NOSUBDIR, 0664), "mdbx_env_open(rodb)");
    MDBX_txn *txn = NULL;
    MDBX_TST_CHECK(mdbx_txn_begin(env, NULL, (MDBX_txn_flags_t)0, &txn), "mdbx_txn_begin(rodb)");
    MDBX_TST_CHECK(mdbx_txn_commit(txn), "mdbx_txn_commit(rodb)");
    mdbx_env_close(env);
  }
  /* Make the lck FILE itself read-only, keeping it present and the directory
   * writable, so osal_openfile() returns EACCES verbatim and lck_setup() falls
   * back to lck-less mode.  Deleting the lck file instead does NOT work. */
  snprintf(buf, sizeof(buf), "%s/ro.db-lck", dir);
  if (chmod(buf, 0444)) {
    perror("chmod lck");
    FAIL();
    return;
  }

  /* 2. a normal env, whose reader thread will trigger the dtor */
  MDBX_env *normal_env = NULL;
  MDBX_TST_CHECK(mdbx_env_create(&normal_env), "mdbx_env_create(normal_env)");
  MDBX_TST_CHECK(mdbx_env_open(normal_env, normdb, MDBX_NOSUBDIR, 0664), "mdbx_env_open(normdb)");

  /* 3. the lck-less env, registered in the same process */
  MDBX_env *lckless = NULL;
  MDBX_TST_CHECK(mdbx_env_create(&lckless), "mdbx_env_create(lckless)");
  int rc = mdbx_env_open(lckless, rodb, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0664);
  printf("lck-less env open -> %s (%d)\n", mdbx_strerror(rc), rc);
  if (rc != MDBX_SUCCESS) {
    printf("RESULT: inconclusive - could not force lck-less mode\n");
    mdbx_env_close(lckless);
    mdbx_env_close(normal_env);
    chmod(buf, 0644);
    FAIL() << "could not force lck-less mode";
    return;
  }

  /* 4. thread takes a read txn on the normal env and exits ->
   *    rthc_thread_dtor() walks BOTH envs, including the lck-less one */
  pthread_t th;
  void *thread_rc = NULL;
  if (pthread_create(&th, NULL, reader_thread, normal_env)) {
    FAIL();
    return;
  }
  pthread_join(th, &thread_rc);
  ASSERT_EQ(MDBX_SUCCESS, (int)(intptr_t)thread_rc);
  if (pthread_create(&th, NULL, reader_thread, lckless)) {
    FAIL();
    return;
  }
  pthread_join(th, &thread_rc);
  ASSERT_EQ(MDBX_SUCCESS, (int)(intptr_t)thread_rc);
  printf("reader thread joined (rthc_thread_dtor has run)\n");

  mdbx_env_close(lckless);
  mdbx_env_close(normal_env);
  chmod(buf, 0644);
  /* remove the directory environment left by the test (rodb lives inside) */
  unlink(rodb);
  snprintf(buf, sizeof(buf), "%s/ro.db-lck", dir);
  unlink(buf);
  rmdir(dir);
  printf("RESULT: done\n");
}

} // namespace
