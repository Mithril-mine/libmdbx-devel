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

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <string>

namespace {

static std::string to_std_string(const mdbx::slice &s) {
  return s.as_string<char, std::char_traits<char>, std::allocator<char>>();
}

TEST(ut_transforms, key_value_transforms) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  // int32: numerical order is preserved, roundtrip decodes correctly
  const uint32_t k1 = mdbx::key_from_int32(1);
  const uint32_t k10 = mdbx::key_from_int32(10);
  const uint32_t k2 = mdbx::key_from_int32(2);
  EXPECT_LT(k1, k2);
  EXPECT_LT(k2, k10);
  EXPECT_EQ(mdbx::int32_from_key(mdbx::slice(&k1, sizeof(k1))), 1);
  EXPECT_EQ(mdbx::int32_from_key(mdbx::slice(&k10, sizeof(k10))), 10);

  // int64 roundtrip
  const uint64_t i64 = mdbx::key_from_int64(-1234567890123ll);
  EXPECT_EQ(mdbx::int64_from_key(mdbx::slice(&i64, sizeof(i64))), -1234567890123ll);

  // double: ordering + roundtrip
  const uint64_t d1 = mdbx::key_from_double(-1.5);
  const uint64_t d2 = mdbx::key_from_double(0.0);
  const uint64_t d3 = mdbx::key_from_double(2.25);
  EXPECT_LT(d1, d2);
  EXPECT_LT(d2, d3);
  EXPECT_DOUBLE_EQ(mdbx::double_from_key(mdbx::slice(&d3, sizeof(d3))), 2.25);

  // float roundtrip
  const uint32_t f = mdbx::key_from_float(3.5f);
  EXPECT_FLOAT_EQ(mdbx::float_from_key(mdbx::slice(&f, sizeof(f))), 3.5f);

  // JSON integers are comparable with doubles
  const uint64_t j = mdbx::key_from_jsonInteger(42);
  EXPECT_EQ(mdbx::jsonInteger_from_key(mdbx::slice(&j, sizeof(j))), 42);
}

TEST(ut_transforms, numeric_slice_adapters) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const uint64_t u64 = 0x0102030405060708ull;
  EXPECT_EQ(mdbx::slice::wrap(u64).as_uint64_adapt(), u64);

  const uint32_t u32 = 0xDEADBEEFu;
  EXPECT_EQ(mdbx::slice::wrap(u32).as_uint32_adapt(), u32);
  EXPECT_EQ(mdbx::slice::wrap(u32).as_uint64_adapt(), uint64_t(u32)) << "wider adapter reads shorter payload";

  const int64_t s64 = INT64_MIN;
  EXPECT_EQ(mdbx::slice::wrap(s64).as_int64_adapt(), s64);
  const int32_t s32 = -1234567;
  EXPECT_EQ(mdbx::slice::wrap(s32).as_int32_adapt(), s32);
  EXPECT_EQ(mdbx::slice::wrap(s32).as_int64_adapt(), int64_t(s32));

  EXPECT_EQ(mdbx::slice().as_uint8_adapt(), 0u) << "empty slice adapts to zero";
  EXPECT_EQ(mdbx::slice::wrap(uint8_t(0xAB)).as_uint8_adapt(), 0xABu);

  EXPECT_THROW((void)mdbx::slice("abc").as_uint64_adapt(), mdbx::bad_value_size);
  EXPECT_THROW((void)mdbx::slice("0123456789").as_uint64_adapt(), mdbx::bad_value_size);
  EXPECT_THROW((void)mdbx::slice("abc").as_uint8_adapt(), mdbx::bad_value_size);
  EXPECT_THROW((void)mdbx::slice::wrap(u64).as_uint32_adapt(), mdbx::bad_value_size)
      << "narrower adapter refuses a longer payload";
}

TEST(ut_transforms, dump_val) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  EXPECT_EQ(mdbx::dump_val(mdbx::slice("hello")), "hello");
  EXPECT_EQ(mdbx::dump_val(mdbx::slice()), "<empty>");

  unsigned char binary[] = {0x00, 0x01, 0xFE, 0xFF};
  const std::string dumped = mdbx::dump_val(mdbx::slice(binary, sizeof(binary)));
  EXPECT_NE(dumped.find('<'), std::string::npos);
  EXPECT_NE(dumped.find('>'), std::string::npos);
  EXPECT_NE(dumped.find("fe"), std::string::npos);
}

TEST(ut_transforms, txn_copy) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const mdbx::path testdb = "test-transforms";
  const mdbx::path copydb = "test-transforms-copy";
  mdbx::env::remove(testdb);
  mdbx::env::remove(copydb);
  {
    mdbx::env_managed env(testdb, mdbx::create_parameters(),
                          mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
    auto txn = env.start_write();
    auto table = txn.create_map("table-1");
    for (int i = 0; i < 100; ++i) {
      auto key = std::to_string(i);
      txn.upsert(table, mdbx::slice(key), mdbx::slice("value"));
    }
    txn.commit();

    // copy the consistent MVCC-snapshot of a read transaction
    auto reader = env.start_read();
    reader.copy(copydb.c_str(), /*compactify=*/true);
  }
  {
    mdbx::env_managed copyenv(copydb.c_str(), mdbx::create_parameters(),
                              mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
    auto txn = copyenv.start_read();
    auto table = txn.open_map("table-1");
    EXPECT_EQ(to_std_string(txn.get(table, mdbx::slice("0"))), "value");
    EXPECT_EQ(to_std_string(txn.get(table, mdbx::slice("99"))), "value");
  }
  mdbx::env::remove(copydb);
  mdbx::env::remove(testdb);
}

TEST(ut_transforms, txn_copy_fd) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const mdbx::path testdb = "test-transforms";
  const mdbx::path copydb = "test-transforms-copy-fd";
  mdbx::env::remove(testdb);
  mdbx::env::remove(copydb);
  {
    mdbx::env_managed env(testdb, mdbx::create_parameters(),
                          mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
    auto txn = env.start_write();
    auto table = txn.create_map("table-1");
    txn.upsert(table, mdbx::slice("key"), mdbx::slice("value"));
    txn.commit();

#if defined(_WIN32) || defined(_WIN64)
    const HANDLE fd =
        ::CreateFileW(copydb.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(fd, INVALID_HANDLE_VALUE);
    auto reader = env.start_read();
    reader.copy(mdbx::filehandle(fd), /*compactify=*/false);
    ::CloseHandle(fd);
#else
    const int fd = ::open(copydb.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
    ASSERT_GE(fd, 0);
    auto reader = env.start_read();
    reader.copy(fd, /*compactify=*/false);
    ::close(fd);
#endif
  }
  {
    mdbx::env_managed copyenv(copydb.c_str(), mdbx::create_parameters(),
                              mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
    auto txn = copyenv.start_read();
    auto table = txn.open_map("table-1");
    EXPECT_EQ(to_std_string(txn.get(table, mdbx::slice("key"))), "value");
  }
  mdbx::env::remove(copydb);
  mdbx::env::remove(testdb);
}

TEST(ut_transforms, cursor_count_ex) {
  const env_files_guard guard({"test-transforms", "test-transforms-copy", "test-transforms-copy-fd"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const mdbx::path testdb = "test-transforms";
  mdbx::env::remove(testdb);
  mdbx::env_managed env(testdb, mdbx::create_parameters(), mdbx::operate_parameters().set_max_maps(8).lazy_weak_tail());
  {
    auto txn = env.start_write();
    auto table = txn.create_map("table-1", mdbx::key_mode::usual, mdbx::value_mode::multi);
    txn.upsert(table, mdbx::slice("key"), mdbx::slice("first"));
    mdbx::slice second("second");
    txn.put(table, mdbx::slice("key"), &second, MDBX_APPENDDUP);
    txn.commit();
  }

  auto txn = env.start_read();
  auto cursor = txn.open_cursor(txn.open_map("table-1", mdbx::key_mode::usual, mdbx::value_mode::multi));
  EXPECT_TRUE(cursor.lower_bound(mdbx::slice("key")));
  EXPECT_EQ(cursor.count_multivalue(), 2u);
  MDBX_stat stat{};
  EXPECT_EQ(cursor.count_multivalue(&stat), 2u);
  EXPECT_GT(stat.ms_entries, 0u);
  txn.abort();
  env.close();
  mdbx::env::remove(testdb);
}

} // namespace
