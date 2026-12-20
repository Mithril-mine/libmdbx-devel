/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/flush-scene.h++"
#include "../../support/scratch-file.h++"

#include <chrono>
#include <thread>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/1015: the flush model
// of osal_fsync()/osal_msync() (`enum osal_flushmode`, the model comment in src/osal/osal.h) is
// a contract of its own, independent of the engine's commit paths: the wait modifiers are
// validated before any action (flush_wait | flush_nowait together - MDBX_EINVAL; flush_nowait
// on a non-kick operation - MDBX_ENOSYS, for the strictly-async request of a blocking-only
// operation), flush_none is the explicit no-action success, and every servable request succeeds
// on a scratch file - kick (the writeback without the device queue, sync_file_range() on POSIX,
// a no-op for fd on Windows), kick | wait, barrier (with and without size/data), data, size and
// full. The unit drives the live osal_fsync() through the testing API's mdbx_tst_osal_fsync()
// (the MDBX_TST_FLUSH_* mirrors of the internal enum, pinned by STATIC_ASSERTs in tests/api.c),
// so the contract holds on every platform the code compiles for - this is the same contract the
// engine's sites of dxb_sync_locked()/env.c/meta.c rely on (the sites table of the plan of
// https://github.com/Mithril-mine/libmdbx-devel/issues/1015).
//
// Red-before-green: on the unfixed code the testing API has neither mdbx_tst_osal_fsync() nor
// the MDBX_TST_FLUSH_* mirrors (the internal enum was the undocumented level-based one, with
// different names and no wait modifiers), so this file neither compiles nor links - the red leg is the
// build break itself, no runtime counter can predate the contract.

namespace {

constexpr const char *const kTempPath = "issue1015-flushmode.tmp";
constexpr const char *const kMsyncPath = "issue1015-msync-wait.tmp";
constexpr const char *const kNometasyncIoPath = "issue1015-nometasync-io.mdbx";
constexpr const char *const kNometasyncMmapPath = "issue1015-nometasync-mmap.mdbx";
constexpr const char *const kNosyncIoPath = "issue1015-nosync-io.mdbx";

/* The expected values of the shared flush_mode probe site (the engine's
 * requests, aggregated as count + last value), spelled through the
 * MDBX_TST_FLUSH_* mirrors. */
constexpr long kFlushBarrierData = MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_DATA;
constexpr long kFlushKickNowait = MDBX_TST_FLUSH_KICK | MDBX_TST_FLUSH_NOWAIT;

} // namespace

TEST(osal_flushmode_gh1015, flushmode_contract_on_temp_file) {
  const env_files_guard guard({kTempPath});

  scratch_file::guard file(kTempPath);
  ASSERT_FALSE(scratch_file::bad(file.fd)) << "open the scratch file";

  /* The modifier couples: wait and nowait together are invalid, whatever the
   * operation asks. */
  EXPECT_EQ(MDBX_EINVAL, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_WAIT | MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_EINVAL,
            mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_DATA | MDBX_TST_FLUSH_WAIT | MDBX_TST_FLUSH_NOWAIT));

  /* A non-kick operation with nowait: the strictly-async request of a
   * blocking-only operation is refused, the engine never submits it. */
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_DATA | MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_SIZE | MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_FULL | MDBX_TST_FLUSH_NOWAIT));

  /* flush_none: nothing requested - the explicit success without action. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_NONE));

  /* The servable requests of the model: the kick with and without the wait
   * (the kick|nowait couple is what the engine submits at the no-sync
   * commits' step#1), the barrier alone and combined with the size/data legs
   * of the commit's step#1, and the durability grades of the step#2. */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_KICK));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_KICK | MDBX_TST_FLUSH_NOWAIT));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_KICK | MDBX_TST_FLUSH_WAIT));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_BARRIER));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_SIZE));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_DATA));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_DATA));
  EXPECT_EQ(MDBX_SUCCESS,
            mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_DATA | MDBX_TST_FLUSH_SIZE));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_SIZE));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_fsync(file.fd, MDBX_TST_FLUSH_FULL));
}


/* The mapped-file leg of the wait contract (osal_msync(), the flush model of
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1015): a request with flush_wait is served by the mapping's
 * blocking flush (kick|wait succeeds over a scratch mapping), a strictly-non-blocking non-kick request is refused, and
 * a bare kick succeeds - through the testing API's mdbx_tst_osal_msync(), which maps the caller's descriptor for the
 * call. */
TEST(osal_flushmode_gh1015, msync_wait_contract_on_temp_file) {
  const env_files_guard guard({kMsyncPath});

  scratch_file::guard file(kMsyncPath);
  ASSERT_FALSE(scratch_file::bad(file.fd)) << "open the scratch file";
  ASSERT_TRUE(scratch_file::fill(file.fd));

  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_msync(file.fd, MDBX_TST_FLUSH_KICK));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_tst_osal_msync(file.fd, MDBX_TST_FLUSH_KICK | MDBX_TST_FLUSH_WAIT));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_tst_osal_msync(file.fd, MDBX_TST_FLUSH_BARRIER | MDBX_TST_FLUSH_NOWAIT));
}

/* The engine's requests, observed through the shared flush_mode probe site
 * of dxb_msync()/dxb_fsync() (value = the mode, aggregated as count + last
 * value): a NOMETASYNC commit pays exactly one flush request - the
 * barrier|data of the step#1, the data durability before the meta update -
 * and the step#2 asks nothing (the deferred meta is counted, not flushed);
 * the mapped transport adds the explicit none of the step#2, so two
 * requests with the none seen last; a SAFE_NOSYNC commit kicks the
 * writeback without waiting (kick|nowait) and asks nothing at the step#2.
 * The windows are read before env.close(), for the close flush of the last
 * process would add its own flush_full request. */
TEST(osal_flushmode_gh1015, engine_flush_requests_follow_flushmode) {
  if (!flush_scene::ready())
    GTEST_SKIP() << "the probe-bus is not built in (MDBX_PROBES off) or not activated "
                    "(MDBX_PROBES=1 expected in the environment); the engine's flush-request "
                    "modes stay unpinned here";

  const env_files_guard guard({kNometasyncIoPath, kNometasyncMmapPath, kNosyncIoPath});

  {
    mdbx::env_managed env(kNometasyncIoPath,
                          mdbx::env_managed::create_parameters().set_geometry(flush_scene::scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(flush_scene::open_main_dbi(env, dbi));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "warmup", "w"));
    ASSERT_TRUE(flush_scene::reset("flush_mode"));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "measured", "w"));
    const flush_scene::probe_state st = flush_scene::query("flush_mode");
    EXPECT_EQ(1, st.seen) << "exactly one flush request per NOMETASYNC commit";
    /* the page-size dependent growth: on a 16 KiB-page system (macOS) a small
     * commit may grow the file by whole pages, adding the flush_size bit */
    EXPECT_TRUE(st.value == kFlushBarrierData || st.value == (kFlushBarrierData | MDBX_TST_FLUSH_SIZE))
        << "the step#1 asks the barrier|data[|size], the step#2 asks nothing";
    ASSERT_NO_THROW(env.close());
  }

  {
    mdbx::env_managed env(kNometasyncMmapPath,
                          mdbx::env_managed::create_parameters().set_geometry(flush_scene::scenario_geometry()),
                          mdbx::operate_parameters().write_mapped_io().half_synchronous_weak_last(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(flush_scene::open_main_dbi(env, dbi));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "warmup", "w"));
    ASSERT_TRUE(flush_scene::reset("flush_mode"));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "measured", "w"));
    const flush_scene::probe_state st = flush_scene::query("flush_mode");
    if (mdbx_tst_config_avoid_msync() == 0) {
      /* the mapped transport serves both steps by dxb_msync(): the barrier|data
       * of the step#1 and the explicit none of the step#2, seen last */
      EXPECT_EQ(2, st.seen) << "the step#1 and the step#2 of one NOMETASYNC commit";
      EXPECT_EQ(MDBX_TST_FLUSH_NONE, st.value) << "the step#2 asks the explicit none, seen last";
    } else {
      /* MDBX_AVOID_MSYNC builds route persistence through the explicit writes:
       * the step#1 goes through dxb_fsync() and the step#2 has no flush call
       * (the meta stays deferred), so exactly one request is seen */
      EXPECT_EQ(1, st.seen) << "the AVOID_MSYNC step#1 is the only flush request";
      EXPECT_EQ(kFlushBarrierData, st.value) << "the step#1 asks the barrier|data";
    }
    ASSERT_NO_THROW(env.close());
  }

  {
    mdbx::env_managed env(kNosyncIoPath,
                          mdbx::env_managed::create_parameters().set_geometry(flush_scene::scenario_geometry()),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
    MDBX_dbi dbi = 0;
    ASSERT_TRUE(flush_scene::open_main_dbi(env, dbi));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "warmup", "w"));
    ASSERT_TRUE(flush_scene::reset("flush_mode"));
    ASSERT_TRUE(flush_scene::commit_put(env, dbi, "measured", "w"));
    const flush_scene::probe_state st = flush_scene::query("flush_mode");
    EXPECT_EQ(1, st.seen) << "exactly one flush request per SAFE_NOSYNC commit";
    EXPECT_EQ(kFlushKickNowait, st.value) << "the step#1 kicks the writeback without waiting";
    ASSERT_NO_THROW(env.close());
  }
}
