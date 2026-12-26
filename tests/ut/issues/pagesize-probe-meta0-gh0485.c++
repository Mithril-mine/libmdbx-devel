/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

namespace {

/* Regression for the defect pagesize-discovery-damaged-meta-blindspot of the verification campaign
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/485):
 * dxb_read_header() probes meta-1/meta-2 at multiples of the system page
 * size until a meta latches the real one. With a damaged meta-0 and a
 * database page size other than the system one, every such offset landed
 * mid-page, no page size was ever latched, and the open failed with
 * MDBX_CORRUPTED despite two intact meta pages. */

static uint32_t detect_system_pagesize() {
  /* a create-without-open probe has no managed counterpart (the managed
   * constructor always opens), so it stays a raw handle owned by the C calls */
  MDBX_env *probe = nullptr;
  if (mdbx_env_create(&probe) != MDBX_SUCCESS)
    return 0;
  /* for a not-open environment mi_dxb_pagesize reports the initial
   * page-size guess, i.e. the (clamped) system page size */
  MDBX_envinfo info;
  std::memset(&info, 0, sizeof(info));
  const int rc = mdbx_env_info_ex(probe, nullptr, &info, sizeof(info));
  mdbx_env_close(probe);
  return (rc == MDBX_SUCCESS) ? info.mi_dxb_pagesize : 0;
}

static void tear_meta0(const char *path) {
  /* zero the beginning of the file: the meta-0 page header (pgno, flags)
   * and the magic_and_version field of the meta live in the first bytes */
  std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
  ASSERT_TRUE(file.good());
  const char zeros[48] = {0};
  file.seekp(0);
  file.write(zeros, sizeof(zeros));
  ASSERT_TRUE(file.good());
}

TEST(pagesize_probe_meta0_gh0485, open_via_intact_metas_with_damaged_meta0) {
  const uint32_t sys_pagesize = detect_system_pagesize();
  ASSERT_GE(sys_pagesize, MDBX_MIN_PAGESIZE);
  /* the blind spot needs a database page size different from the system
   * one; pick one of the two candidates that always differs from it */
  const uint32_t pagesize = (sys_pagesize != 256) ? 256 : 16384;

  const env_files_guard guard({"issue485_meta0.mdbx"});

  {
    mdbx::env_managed env("issue485_meta0.mdbx",
                          mdbx::env_managed::create_parameters()
                              .set_geometry(mdbx::geometry(0, 0, 0, -1, -1, (int)pagesize))
                              .set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_CREATE, &dbi));
    const char key_data[] = "k", value_data[] = "v";
    MDBX_val key = {const_cast<char *>(key_data), 1};
    MDBX_val value = {const_cast<char *>(value_data), 1};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &value, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
    /* the env is closed by the scope before the file is torn */
  }

  tear_meta0("issue485_meta0.mdbx");

  /* meta-1/meta-2 are intact: the open must succeed through them
   * (was MDBX_CORRUPTED when the page size differs from the system one) */
  mdbx::env_managed env;
  const auto open = [&] {
    env = mdbx::env_managed("issue485_meta0.mdbx", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().readonly(), false);
  };
  const int rc = mdbx_tst_rc_of(open);
  ASSERT_EQ(MDBX_SUCCESS, rc) << "two intact meta pages must survive a damaged meta-0";
  if (rc == MDBX_SUCCESS) {
    MDBX_envinfo info;
    std::memset(&info, 0, sizeof(info));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)));
    EXPECT_EQ(pagesize, info.mi_dxb_pagesize) << "the real page size must be discovered";
  }
}

} // namespace
