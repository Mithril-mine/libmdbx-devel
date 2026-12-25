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
/// Regression test for the upstream user-reported defect
/// https://github.com/Mithril-mine/libmdbx/issues/386:
/// osal_pwritev() (the MDBX_HAVE_PWRITEV branch) neither resumed a short
/// (partial) pwritev() nor reported its cause, but masked every partial
/// transfer as MDBX_EIO (and read a stale errno on its EINTR path). On
/// Linux a multi-segment pwritev() that runs into the file-size limit
/// partway returns the bytes written so far, and only the resumed call
/// fails with EFBIG - so the commit must report EFBIG (ENOSPC/EDQUOT alike
/// on a short device), not MDBX_EIO.
///
/// The unit drives the real kernel path, no wrapping: a non-WRITEMAP
/// environment is opened with the data file pre-grown well beyond the
/// limit, then RLIMIT_FSIZE is lowered to 256 KiB with SIGXFSZ ignored.
/// The next commit dirties more pages than the limit allows, so the first
/// multi-segment pwritev() of osal_ioring_write() straddles the limit and
/// returns a short count. The rlimit and the signal disposition are
/// restored on every exit path by the RAII scopes: a leaked rlimit would
/// poison the sibling units of a merged binary (tests/AGENTS.md,
/// "Test hygiene & cleanup").
///
/// The RLIMIT_FSIZE/SIGXFSZ mechanics are Linux-glibc behavior, so the unit
/// is registered on the Linux cells alone (tests/AGENTS.md, "Coverage
/// honesty").

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/resource.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

namespace {

const char *const kDbName = "pwritev-short-write.mdbx";
/* 256 KiB: large enough to hold the warm-up commit with a margin, small
 * enough to be crossed by the first multi-segment pwritev() of the next one. */
const rlim_t kFsizeLimit = 256 * 1024;
/* Enough records to dirty more than the limit worth of pages on any page size
 * the CI cells use, while the pre-grown file holds it all without growing. */
const unsigned kRecords = 2500;

/* Ignores SIGXFSZ for the scope, restores the previous disposition on every
 * exit path: the resumed write past the limit raises it, and the default
 * action would kill the test binary. */
struct sigxfsz_ignored_scope {
  struct sigaction saved;
  bool armed;
  sigxfsz_ignored_scope() : armed(false) {
    struct sigaction ignore;
    memset(&ignore, 0, sizeof(ignore));
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    armed = sigaction(SIGXFSZ, &ignore, &saved) == 0;
  }
  ~sigxfsz_ignored_scope() {
    if (armed)
      sigaction(SIGXFSZ, &saved, nullptr);
  }
};

/* Lowers the RLIMIT_FSIZE soft limit for the scope, restores it on every exit
 * path (the hard limit stays untouched, so the restore cannot fail). */
struct rlimit_fsize_scope {
  rlim_t saved_cur;
  bool armed;
  explicit rlimit_fsize_scope(rlim_t limit) : saved_cur(RLIM_INFINITY), armed(false) {
    struct rlimit rl;
    if (getrlimit(RLIMIT_FSIZE, &rl) == 0) {
      saved_cur = rl.rlim_cur;
      rl.rlim_cur = limit;
      armed = setrlimit(RLIMIT_FSIZE, &rl) == 0;
    }
  }
  ~rlimit_fsize_scope() {
    if (armed) {
      struct rlimit rl;
      if (getrlimit(RLIMIT_FSIZE, &rl) == 0) {
        rl.rlim_cur = saved_cur;
        setrlimit(RLIMIT_FSIZE, &rl);
      }
    }
  }
};

} // namespace

TEST(pwritev_short_write, commit_reports_real_errno_on_short_pwritev) {
  const env_files_guard guard({kDbName});
  MDBX_TST_TIMEOUT_SKIP();

  /* The data file is pre-grown to 8 MiB at creation (the geometry `now`), so
   * the failing commit below neither extends the file nor touches the
   * fallocate()/ftruncate() leg: the only tripwire left is the write limit. */
  mdbx::env_managed env(kDbName,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(8 << 20, -1, 32 << 20, 4 << 20, 4 << 20, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);

  /* The warm-up commit: everything lands far below the future limit, and the
   * lazy setup (the readers table and friends) is done while no limit holds. */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
    char key[16], val[64];
    memset(val, 'w', sizeof(val));
    MDBX_val k, v = {val, sizeof(val)};
    for (unsigned i = 0; i < 8; ++i) {
      k.iov_len = (size_t)snprintf(key, sizeof(key), "%08u", i);
      k.iov_base = key;
      ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    }
    ASSERT_NO_THROW(txn.commit());
  }

  {
    sigxfsz_ignored_scope sigxfsz;
    ASSERT_TRUE(sigxfsz.armed) << "sigaction(SIGXFSZ) failed: " << strerror(errno);
    rlimit_fsize_scope fsize(kFsizeLimit);
    ASSERT_TRUE(fsize.armed) << "setrlimit(RLIMIT_FSIZE) failed: " << strerror(errno);

    /* More dirty pages than the limit allows: the first multi-segment
     * pwritev() straddles the limit, the kernel returns the bytes written so
     * far, and only the resumed call fails with EFBIG. */
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
    const std::string val(600, 'x');
    char key[16];
    MDBX_val k, v = {const_cast<char *>(val.data()), val.size()};
    for (unsigned i = 0; i < kRecords; ++i) {
      k.iov_len = (size_t)snprintf(key, sizeof(key), "%08u", 10000000 + i);
      k.iov_base = key;
      ASSERT_EQ(mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
    }

    MDBX_txn *const committing = txn.handle();
    const int rc = mdbx_tst_rc_of([&] { txn.commit(); });
    EXPECT_EQ(rc, EFBIG) << "the real errno of the resumed write must reach the commit, "
                            "not the pre-fix masking MDBX_EIO: got "
                         << mdbx_strerror(rc);
    /* the failed commit has ended the transaction itself */
    EXPECT_NE(mdbx_txn_abort(committing), MDBX_SUCCESS) << "the failed commit has ended the transaction";
  }

  /* the environment survived: the warm-up data is readable through a fresh handle */
  ASSERT_NO_THROW(env.close());
  mdbx::env_managed reopened(kDbName, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                             mdbx::operate_parameters().readonly(), false);
  mdbx::txn_managed rd = reopened.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(rd.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  MDBX_val chk_k = {const_cast<void *>(static_cast<const void *>("00000000")), 8}, chk_v;
  ASSERT_EQ(mdbx_get(rd.handle(), dbi, &chk_k, &chk_v), MDBX_SUCCESS) << "the warm-up commit survived";
}
