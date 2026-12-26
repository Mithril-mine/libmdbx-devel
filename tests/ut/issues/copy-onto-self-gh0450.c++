#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace {

/* The file size via the C stdio, avoiding any platform-specific stat APIs. */
long long file_size(const char *path) {
  FILE *f = std::fopen(path, "rb");
  if (!f)
    return -1;
  std::fseek(f, 0, SEEK_END);
  const long long size = std::ftell(f);
  std::fclose(f);
  return size;
}

} // namespace

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/450:
 * copying an environment onto its own (still live) data file, or onto its
 * lock file, destroys the live database: osal_fsetsize(fd, 0) truncates the
 * mapped file, and with the legacy per-process F_SETLK locking no lock
 * conflict detects it (POSIX F_SETLK locks never conflict within one
 * process, and no flock is held on a data file in the operational mode).
 * The copy must be rejected with MDBX_EINVAL by the file-identity check
 * before any lock or destructive step. */
TEST(copy_onto_self_gh0450, copy_onto_own_live_dxb_rejected) {
  MDBX_TST_TIMEOUT_SKIP();
#ifdef _WIN32
  /* the legacy multi-open is a POSIX-only mode */
#else
  /* Exercise the legacy per-process locking: it cannot detect same-process
   * conflicts, so without the fix the copy destroys the database. The flag
   * is consumed at the library initialization, i.e. must be set before the
   * first mdbx call (the env_files_guard below). */
  mdbx_tst_setenv("MDBX_DBG_LEGACY_MULTIOPEN", "1");
#endif

  const char *const kDb = "issue450.mdbx";
  const env_files_guard files({kDb});

  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  char value[256];
  for (int i = 0; i < 100; ++i) {
    char key[16];
    std::snprintf(key, sizeof key, "key%03d", i);
    std::memset(value, 'a' + (i % 26), sizeof value);
    MDBX_val k = {key, std::strlen(key)}, v = {value, sizeof value};
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());

  const long long size_before = file_size(kDb);
  ASSERT_GT(size_before, 0);

  /* every kind of the copy onto the env's own data file must be rejected */
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_copy(env.handle(), kDb, MDBX_CP_OVERWRITE));
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_copy(env.handle(), kDb, MDBX_CP_DEFAULTS));
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_copy(env.handle(), kDb, MDBX_CP_COMPACT));

  /* and onto the lock file too (NOSUBDIR: the "<db>-lck" file) */
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string lck_path(kDb);
  lck_path += "-lck";
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_copy(env.handle(), lck_path.c_str(), MDBX_CP_OVERWRITE));

  /* the live database must be intact */
  EXPECT_EQ(size_before, file_size(kDb));
  txn = env.start_read();
  int count = 0;
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val k, v;
  int rc;
  for (rc = mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_FIRST); rc == MDBX_SUCCESS;
       rc = mdbx_cursor_get(cursor.handle(), &k, &v, MDBX_NEXT)) {
    ++count;
    EXPECT_EQ(v.iov_len, sizeof value);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc);
  cursor.close();
  ASSERT_NO_THROW(txn.abort());
  EXPECT_EQ(100, count) << "the live database must keep all of its records";

  /* the environment must remain fully usable */
  txn = env.start_write();
  {
    MDBX_val wk = {const_cast<void *>(static_cast<const void *>("after")), 5}, wv = {value, sizeof value};
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &wk, &wv, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());
}
