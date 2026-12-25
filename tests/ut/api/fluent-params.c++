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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#if defined(__cpp_lib_filesystem) && __cpp_lib_filesystem >= 201703L
#include <filesystem>
#endif /* __cpp_lib_filesystem >= 201703L */

#if defined(__cpp_lib_filesystem) && __cpp_lib_filesystem >= 201703L

namespace {
const char *kPathA = "test-fluent-a";
const char *kPathB = "test-fluent-b";

mdbx::path path_of(const char *name) { return mdbx::path(name); }

uintmax_t file_size_of(const mdbx::path &p) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(p.string(), ec);
  return ec ? 0 : size;
}
} // namespace

TEST(ut_fluent_params, geometry_fluent_matches_c_api) {
  const env_files_guard guard({"test-fluent-a", "test-fluent-b", "test-fluent-opt"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  mdbx::env::remove(path_of(kPathA));
  mdbx::env::remove(path_of(kPathB));

  const intptr_t two_mb = 2 * 1024 * 1024;

  {
    mdbx::create_parameters params;
    params.geometry.set_size_lower(two_mb).set_size_now(two_mb);
    mdbx::env_managed env(path_of(kPathA), params, mdbx::operate_parameters().lazy_weak_tail());
  }

  {
    MDBX_env *raw = nullptr;
    ASSERT_EQ(mdbx_env_create(&raw), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_env_set_geometry(raw, -1, two_mb, -1, -1, -1, -1), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_env_open(raw, kPathB, MDBX_NOSUBDIR, 0664), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_env_close(raw), MDBX_SUCCESS);
  }

  const auto size_a = file_size_of(path_of(kPathA));
  const auto size_b = file_size_of(path_of(kPathB));
  EXPECT_EQ(size_a, size_b) << "fluent geometry must produce the same initial file size as mdbx_env_set_geometry";
  EXPECT_GE(size_a, uintmax_t(two_mb));

  mdbx::env::remove(path_of(kPathA));
  mdbx::env::remove(path_of(kPathB));
}

#else /* !(filesystem available) */

TEST(ut_fluent_params, geometry_fluent_matches_c_api) {
  const env_files_guard guard({"test-fluent-a", "test-fluent-b", "test-fluent-opt"});
  GTEST_SKIP() << "requires <filesystem> (C++17), disabled since the requested standard is older";
}

TEST(ut_fluent_params, runtime_options_roundtrip) {
  const env_files_guard guard({"test-fluent-a", "test-fluent-b", "test-fluent-opt"});
  GTEST_SKIP() << "requires <filesystem> (C++17), disabled since the requested standard is older";
}

#endif /* __cpp_lib_filesystem >= 201703L */

TEST(ut_fluent_params, runtime_options_roundtrip) {
  const env_files_guard guard({"test-fluent-a", "test-fluent-b", "test-fluent-opt"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  mdbx::env::remove(path_of("test-fluent-opt"));
  mdbx::env_managed env(path_of("test-fluent-opt"), mdbx::create_parameters(),
                        mdbx::operate_parameters().lazy_weak_tail());

  env.set_sync_threshold(16 * 1024);
  EXPECT_EQ(env.sync_threshold(), 16u * 1024) << "sync threshold round-trips (in whole pages)";

  const mdbx::duration period(49152u); /* 0.75 s in 1/65536 units */
  env.set_sync_period(period);
  const auto actual = env.sync_period();
  EXPECT_EQ(actual.count(), period.count()) << "sync period round-trips in 1/65536-second units";

  EXPECT_GT(env.max_readers(), 0u);

  env.close();
  mdbx::env::remove(path_of("test-fluent-opt"));
}