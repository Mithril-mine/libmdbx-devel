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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/79
// The shared reader-table occupancy counter (rdt_length) lives in the
// externally-writable lock file and is read without clamping to max_readers at
// every reader-table scan, so a too-large value drives out-of-bounds reads of
// the fixed-size rdt[] array (and, on 32-bit, a heap overflow in
// mvcc_cleanup_dead()). The test opens an environment, writes a too-large
// rdt_length into its (MAP_SHARED) lock file, and runs mdbx_reader_list(),
// which scans the whole table: it must clamp the count to max_readers instead
// of walking past the array.

static void write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
  p[3] = uint8_t(v >> 24);
}

static int reader_list_cb(void *, int, int, mdbx_pid_t, mdbx_tid_t, mdbx_thread_t, uint64_t, uint64_t, size_t,
                          size_t) noexcept {
  return 0;
}

static void poison_rdt_length(const std::string &lck_path) {
  /* The lock file is memory-mapped MAP_SHARED, so a write to the file is
   * visible in the environment's mapping. Poison rdt_length with a value far
   * beyond max_readers. */
  const size_t rdt_length_off = mdbx_tst_lck_offset_rdt_length();
  std::fstream f(lck_path, std::ios::in | std::ios::out | std::ios::binary);
  ASSERT_TRUE(f.is_open()) << "must be able to open the lock file";
  f.seekp((std::streamoff)(rdt_length_off), std::ios::beg);
  uint8_t value[4];
  write_u32_le(value, 0x40000000u);
  f.write(reinterpret_cast<char *>(value), sizeof(value));
  ASSERT_TRUE(f.good());
  f.flush();
  f.close();
}

static MDBX_env *create_open_env(const std::string &testdb, const std::string &lck_path) {
  try {
    mdbx::env::remove(testdb);
  } catch (const mdbx::error &) {
  }
  std::remove(lck_path.c_str());

  constexpr uint32_t pagesize = 4096;
  MDBX_env *env = nullptr;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_maxreaders(env, 8));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, -1, -1, -1, -1, pagesize));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_open(env, testdb.c_str(), MDBX_NOSUBDIR, 0644)) << "the base environment must open";
  return env;
}

TEST(rdt_length_clamp_gh0079, oversized_rdt_length_clamped) {
  const env_files_guard guard({"issue79.mdbx", "issue79-envinfo.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const std::string testdb = "issue79.mdbx";
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string lck_path(testdb);
  lck_path += "-lck";
  MDBX_env *env = create_open_env(testdb, lck_path);
  ASSERT_NE(nullptr, env);

  poison_rdt_length(lck_path);

  /* mdbx_reader_list() scans every reader-table slot; the poisoned count must
   * be clamped to max_readers instead of walking out of the array. */
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_reader_list(env, reader_list_cb, nullptr))
      << "rdt_length beyond max_readers must be clamped, not scanned out of bounds";

  mdbx_env_close(env);
  mdbx::env::remove(testdb);
  std::remove(lck_path.c_str());
}

TEST(rdt_length_clamp_gh0079, env_info_clamps_rdt_length) {
  const env_files_guard guard({"issue79.mdbx", "issue79-envinfo.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const std::string testdb = "issue79-envinfo.mdbx";
  // not `operator+`: GCC-14/15 -O2+LTO dead-SSO-leg FP (https://github.com/Mithril-mine/libmdbx-devel/issues/1107)
  std::string lck_path(testdb);
  lck_path += "-lck";
  MDBX_env *env = create_open_env(testdb, lck_path);
  ASSERT_NE(nullptr, env);

  poison_rdt_length(lck_path);

  /* mdbx_env_info_ex() must also clamp the reader-table scan to max_readers:
   * before the fix it stored the raw rdt_length into mi_numreaders and walked
   * past the end of the fixed-sized reader table. */
  MDBX_envinfo info;
  memset(&info, 0, sizeof(info));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)))
      << "the poisoned rdt_length must be clamped, not scanned out of bounds";
  EXPECT_LE(info.mi_numreaders, info.mi_maxreaders) << "mi_numreaders must not exceed max_readers";

  mdbx_env_close(env);
  mdbx::env::remove(testdb);
  std::remove(lck_path.c_str());
}

} // namespace
