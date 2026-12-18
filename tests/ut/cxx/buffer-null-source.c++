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

#include "../test-env.h++"

#include "../../support/timeout-skip.h++"

#include <cstring>

/// Характеризация контракта null-источника append()/add_header(): нулевой
/// указатель с ненулевой длиной отклоняется mdbx::bad_value_size — тот же
/// контракт, что у конструкторов и assign() через check_nullptr_length(),
/// а не детерминированное падение в memmove() с адресом-источником ноль;
/// null-источник с нулевой длиной остаётся допустимым no-op.

namespace {
using buf = mdbx::default_buffer;
} // namespace

TEST(ut_buffer_null_source, append_null_nonzero_length_throws) {
  MDBX_TST_TIMEOUT_SKIP();
  // хвостовой запас достаточен, чтобы на незалеченном коде путь шёл напрямую
  // в memmove() с нулевым адресом-источником, минуя ветку копирования через
  // конструктор buffer(nullptr, ...), который отклонил бы такой аргумент сам
  buf b;
  b.clear_and_reserve(16, 5);
  ASSERT_EQ(b.headroom(), 5u);
  ASSERT_EQ(b.length(), 0u);
  ASSERT_GE(b.tailroom(), 5u);
  EXPECT_THROW(b.append(nullptr, 5), mdbx::bad_value_size);
  EXPECT_EQ(b.length(), 0u);
}

TEST(ut_buffer_null_source, add_header_null_nonzero_length_throws) {
  MDBX_TST_TIMEOUT_SKIP();
  // головной запас достаточен по той же причине: без него memmove() с нулевым
  // адресом-источником и на незалеченном коде был бы единственным исходом
  buf b;
  b.clear_and_reserve(16, 8);
  ASSERT_EQ(b.headroom(), 8u);
  ASSERT_EQ(b.length(), 0u);
  EXPECT_THROW(b.add_header(nullptr, 5), mdbx::bad_value_size);
  EXPECT_EQ(b.length(), 0u);
}

TEST(ut_buffer_null_source, append_null_zero_length_noop) {
  MDBX_TST_TIMEOUT_SKIP();
  buf b("payload", /*make_reference=*/false);
  ASSERT_EQ(b.length(), 7u);
  b.append(nullptr, 0);
  EXPECT_EQ(b.length(), 7u);
  EXPECT_EQ(0, memcmp(b.byte_ptr(), "payload", 7));
}

TEST(ut_buffer_null_source, add_header_null_zero_length_noop) {
  MDBX_TST_TIMEOUT_SKIP();
  buf b("payload", /*make_reference=*/false);
  ASSERT_EQ(b.length(), 7u);
  b.add_header(nullptr, 0);
  EXPECT_EQ(b.length(), 7u);
  EXPECT_EQ(0, memcmp(b.byte_ptr(), "payload", 7));
}
