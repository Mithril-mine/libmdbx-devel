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
/// Regression tests for https://github.com/Mithril-mine/libmdbx-devel/issues/322
///
/// The pre-sync of data pages in env_sync() and the meta_sync() calls from
/// env_sync() and txn_basal_commit() returned a failed flush to the caller
/// but left the environment usable, unlike every other flush on the commit
/// and sync path (ENV_FATAL_ERROR, then MDBX_PANIC). On Linux a writeback
/// error is reported once and the pages that failed may be dropped, so a
/// retry of mdbx_env_sync() succeeded and signed a steady meta page over
/// data that never reached the disk (or recorded a meta page as synced when
/// it was not). Now all these paths mark the environment fatal, as
/// dxb_sync_locked() already did.
///
/// Requires a probes-enabled build: the flush failures are injected via the
/// probe-bus fault sites.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

namespace {

/* commits 2000 records, so the following sync has something to flush */
void put_some(mdbx::env_managed &env) {
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  char kbuf[16], vbuf[100];
  MDBX_val key = {kbuf, 0}, val = {vbuf, sizeof(vbuf)};
  memset(vbuf, 'v', sizeof(vbuf));
  ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
  for (unsigned i = 0; i < 2000; ++i) {
    key.iov_len = (size_t)snprintf(kbuf, sizeof(kbuf), "%08u", i);
    ASSERT_EQ(mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT), MDBX_SUCCESS);
  }
  ASSERT_NO_THROW(txn.commit());
}

/* Item 1: a failed pre-sync of data pages must make the environment fatal,
 * so a retry cannot sign a steady meta over the lost pages. */
TEST(flush_error_fatal_gh0322, pp1_failed_presync_marks_env_fatal) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0322a.mdbx";
  const env_files_guard guard({db.c_str()});
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::presync_threshold, 0));
  ASSERT_NO_FATAL_FAILURE(put_some(env));

  char reply[256];
  ASSERT_EQ(0, mdbx_probe_ctl("fault presync_data_flush_err 5", reply, sizeof reply));
  /* the injected raw code surfaces as-is on Windows (ERROR_ACCESS_DENIED),
   * while POSIX maps EIO(5) to MDBX_EIO; the contract is the error + the
   * env-fatal state below, not the exact code */
  EXPECT_TRUE(mdbx_env_sync_ex(env.handle(), true, false) != MDBX_SUCCESS);
  ASSERT_EQ(0, mdbx_probe_ctl("fault presync_data_flush_err none", reply, sizeof reply));

  /* the environment must be fatal: a retry reports MDBX_PANIC and attempts
   * no flush, instead of reporting success over the lost pages */
  EXPECT_EQ(mdbx_env_sync_ex(env.handle(), true, false), MDBX_PANIC);
  EXPECT_EQ(mdbx_env_sync_ex(env.handle(), true, false), MDBX_PANIC);
  EXPECT_NO_THROW(env.close());
}

/* Item 2: a failed flush of the meta pages must make the environment fatal,
 * so a retry cannot record a meta page as synced when it was not. */
TEST(flush_error_fatal_gh0322, pp2_failed_meta_sync_marks_env_fatal) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0322c.mdbx";
  const env_files_guard guard({db.c_str()});
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_mapped_io().half_synchronous_weak_last(), false);
  ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::presync_threshold, 0));
  ASSERT_NO_FATAL_FAILURE(put_some(env));

  char reply[256];
  ASSERT_EQ(0, mdbx_probe_ctl("fault meta_sync_flush_err 5", reply, sizeof reply));
  EXPECT_TRUE(mdbx_env_sync_ex(env.handle(), true, false) != MDBX_SUCCESS);
  ASSERT_EQ(0, mdbx_probe_ctl("fault meta_sync_flush_err none", reply, sizeof reply));

  /* the environment must be fatal: a retry reports MDBX_PANIC and attempts
   * no flush, instead of recording the meta page as synced */
  EXPECT_EQ(mdbx_env_sync_ex(env.handle(), true, false), MDBX_PANIC);
  EXPECT_EQ(mdbx_env_sync_ex(env.handle(), true, false), MDBX_PANIC);
  EXPECT_NO_THROW(env.close());
}

} /* namespace */
