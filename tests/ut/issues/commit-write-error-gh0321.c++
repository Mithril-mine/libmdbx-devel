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
/// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/321
///
/// When a mid-commit flush of the IO ring fails (a write error such as EIO or ENOSPC), iov_complete()
/// has already released the shadow pages queued before the failure, but txn_write() returned at once
/// and left those pages in the dirty list. The same mdbx_txn_commit() then released them a second
/// time: large pages were passed to free() twice (glibc aborts), single pages were pushed twice onto
/// the shadow-page reserve list. The commit must report the write error, and the transaction must
/// remain abortable without heap corruption.
///
/// The pwrite family is wrapped at link time (--wrap), so every write fails with EIO while the test
/// flag is set. Requires the static libmdbx link, skipped for other configurations.

/* The --wrap interposition catches every pwrite64/pwritev64 reference of the
 * binary, the engine's included, and the engine's TUs pass the 64-bit off_t
 * of _FILE_OFFSET_BITS=64 (src/preface.h). This TU cannot mirror that width
 * by its own off_t: the precompiled header of the test suite freezes the
 * headers before this file's definitions, so on the 32-bit legs the TU's
 * off_t stays the 32-bit long whatever this file defines. Therefore the
 * 64-suffixed interposers below take the offset as int64_t - the same
 * 8-bytes-in-a-pair-of-words representation the i386 pwrite64 ABI passes -
 * where an off_t declaration would narrow the argument and leave the high
 * word with stack garbage: the engine's writes landed at a ~2^54 offset and
 * failed with EFBIG (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1335). The plain
 * pwrite/pwritev symbols have no LFS callers here (the engine's are
 * redirected to the 64-suffixed ones), their off_t stays as is. On the
 * 64-bit legs int64_t and off_t are the same type, the ABI is unchanged. */

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

extern "C" {
int mdbx_test_io_fail = 0;

ssize_t __real_pwrite(int fd, const void *buf, size_t count, off_t offset);
ssize_t __wrap_pwrite(int fd, const void *buf, size_t count, off_t offset) {
  if (mdbx_test_io_fail) {
    errno = EIO;
    return -1;
  }
  return __real_pwrite(fd, buf, count, offset);
}

ssize_t __real_pwrite64(int fd, const void *buf, size_t count, int64_t offset);
ssize_t __wrap_pwrite64(int fd, const void *buf, size_t count, int64_t offset) {
  if (mdbx_test_io_fail) {
    errno = EIO;
    return -1;
  }
  return __real_pwrite64(fd, buf, count, offset);
}

struct iovec;
ssize_t __real_pwritev(int fd, const struct iovec *iov, int count, off_t offset);
ssize_t __wrap_pwritev(int fd, const struct iovec *iov, int count, off_t offset) {
  if (mdbx_test_io_fail) {
    errno = EIO;
    return -1;
  }
  return __real_pwritev(fd, iov, count, offset);
}

ssize_t __real_pwritev64(int fd, const struct iovec *iov, int count, int64_t offset);
ssize_t __wrap_pwritev64(int fd, const struct iovec *iov, int count, int64_t offset) {
  if (mdbx_test_io_fail) {
    errno = EIO;
    return -1;
  }
  return __real_pwritev64(fd, iov, count, offset);
}
} /* extern "C" */

TEST(commit_write_error_gh0321, commit_reports_write_error_without_heap_corruption) {
#if !defined(MDBX_TEST_PWRITE_WRAP)
  GTEST_SKIP() << "SKIPPED: the GNU ld --wrap feature is unavailable on this platform/linker";
#else
  const std::string db = "issue0321.mdbx";
  const env_files_guard guard({db.c_str()});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(db,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, INT64_C(1) << 30, INT64_C(1) << 24, -1, 256))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::dp_limit, UINT64_C(1) << 20));

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  char key[16], val[300];
  memset(val, 'v', sizeof(val));
  MDBX_val k, v = {val, sizeof(val)};
  for (unsigned i = 0; i < 70000; ++i) {
    k.iov_len = (size_t)snprintf(key, sizeof(key), "%08u", i);
    k.iov_base = key;
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
  }

  mdbx_test_io_fail = 1;
  MDBX_txn *const committing = txn.handle();
  const int rc = mdbx_tst_rc_of([&] { txn.commit(); });
  mdbx_test_io_fail = 0;
  EXPECT_NE(rc, MDBX_SUCCESS) << "the write error must be reported";
  EXPECT_EQ(rc, MDBX_EIO) << "the injected EIO must be reported";
  /* the failed commit has ended the transaction itself */
  EXPECT_NE(mdbx_txn_abort(committing), MDBX_SUCCESS) << "the failed commit has ended the transaction";

  /* the database must survive and stay openable/readable */
  EXPECT_NO_THROW(env.close());
  env = mdbx::env_managed(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().readonly(), false);
  mdbx::txn_managed rd = env.start_read();
  MDBX_dbi dbi_rd = 0;
  ASSERT_EQ(mdbx_dbi_open(rd.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi_rd), MDBX_SUCCESS);
  MDBX_val chk_k = {const_cast<void *>(static_cast<const void *>("00000000")), 8}, chk_v;
  ASSERT_EQ(mdbx_get(rd.handle(), dbi_rd, &chk_k, &chk_v), MDBX_NOTFOUND) << "nothing was committed";
#endif /* MDBX_TEST_PWRITE_WRAP */
}
