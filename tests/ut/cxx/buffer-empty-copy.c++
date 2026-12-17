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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/timeout-skip.h++"

#include <utility>

/// A copy of a `mdbx::buffer` value never refers to the source's storage
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/990): an empty
/// (size zero with a live pointer), null or default-constructed source yields
/// a freestanding empty copy, and the `buffer_pair_spec` members built from
/// buffers are detached the same way. The documented slice-source rule of the
/// `buffer(const slice &, const allocator_type &)` constructor ("empty or
/// null slices are referenced instead of copied") stays as it is, as well as
/// the explicit `make_reference = true` forms, the move constructor and
/// `clone()`.

namespace {
using buf = mdbx::default_buffer;
static_assert(::std::is_same<buf, mdbx::buffer<>>::value,
              "mdbx::default_buffer must be the default-templated mdbx::buffer<>");
} // namespace

TEST(ut_buffer_empty_copy, copy_construction_is_freestanding) {
  MDBX_TST_TIMEOUT_SKIP();
  /* an empty buffer owning its inplace storage: the case of the issue */
  buf empty_owning("", /*make_reference=*/false);
  ASSERT_TRUE(empty_owning.is_freestanding());
  buf copy_empty(empty_owning);
  EXPECT_FALSE(copy_empty.is_reference());
  EXPECT_TRUE(copy_empty.is_freestanding());
  EXPECT_NE(copy_empty.const_data(), empty_owning.const_data());
  EXPECT_EQ(copy_empty.size(), 0u);

  /* a null buffer */
  buf null_source = buf::null();
  buf copy_null(null_source);
  EXPECT_FALSE(copy_null.is_reference());
  EXPECT_NE(copy_null.const_data(), null_source.const_data());
  EXPECT_EQ(copy_null.size(), 0u);

  /* a default-constructed buffer */
  buf default_source;
  buf copy_default(default_source);
  EXPECT_FALSE(copy_default.is_reference());
  EXPECT_EQ(copy_default.size(), 0u);

  /* an empty reference to live user memory (a zero-length slice of a valid pointer) */
  char empty_mem[1] = "";
  buf empty_reference(mdbx::slice(empty_mem, size_t(0)), /*make_reference=*/true);
  ASSERT_TRUE(empty_reference.is_reference());
  buf copy_of_reference(empty_reference);
  EXPECT_FALSE(copy_of_reference.is_reference());
  EXPECT_NE(copy_of_reference.const_data(), static_cast<const void *>(empty_mem));
  EXPECT_EQ(copy_of_reference.size(), 0u);

  /* the empty sources of the copy-promising range/string constructors: the
   * fixed sites must store their (empty) content instead of inheriting the
   * slice-source empty-or-null reference rule */
  const char *empty_c_str = "";
  buf copy_c_str(empty_c_str);
  EXPECT_FALSE(copy_c_str.is_reference());
  EXPECT_TRUE(copy_c_str.empty());
  EXPECT_NE(copy_c_str.const_data(), static_cast<const void *>(empty_c_str));

  buf copy_view(::std::string_view{});
  EXPECT_FALSE(copy_view.is_reference());
  EXPECT_TRUE(copy_view.empty());

  const ::std::string empty_string;
  buf copy_string(empty_string);
  EXPECT_FALSE(copy_string.is_reference());
  EXPECT_TRUE(copy_string.empty());
  EXPECT_NE(copy_string.const_data(), static_cast<const void *>(empty_string.data()));

  const void *empty_range_ptr = empty_mem;
  buf copy_zero_range(empty_range_ptr, size_t(0));
  EXPECT_FALSE(copy_zero_range.is_reference());
  EXPECT_TRUE(copy_zero_range.empty());
  EXPECT_NE(copy_zero_range.const_data(), empty_range_ptr);

  buf copy_null_range(nullptr, 0);
  EXPECT_FALSE(copy_null_range.is_reference());
  EXPECT_TRUE(copy_null_range.empty());

  /* a non-empty copy stays a copy of its own storage */
  buf payload("payload", /*make_reference=*/false);
  buf copy_payload(payload);
  EXPECT_FALSE(copy_payload.is_reference());
  EXPECT_NE(copy_payload.const_data(), payload.const_data());
  EXPECT_EQ(copy_payload.size(), payload.size());
  EXPECT_EQ(mdbx::slice(copy_payload), mdbx::slice(payload));
}

TEST(ut_buffer_empty_copy, copy_outlives_source) {
  MDBX_TST_TIMEOUT_SKIP();
  /* The copy is constructed inside each lambda while the source is alive;
   * the source dies at the lambda's exit and the copy must stand alone. An
   * explicit copy-constructor call is never elided. */
  auto made = []() {
    buf src("", /*make_reference=*/false);
    EXPECT_TRUE(src.is_freestanding());
    return buf(src);
  }();
  EXPECT_FALSE(made.is_reference());
  EXPECT_EQ(made.size(), 0u);

  auto made_null = []() {
    buf src = buf::null();
    return buf(src);
  }();
  EXPECT_FALSE(made_null.is_reference());
  EXPECT_EQ(made_null.size(), 0u);

  auto made_default = []() {
    buf src;
    return buf(src);
  }();
  EXPECT_FALSE(made_default.is_reference());
  EXPECT_EQ(made_default.size(), 0u);
}

TEST(ut_buffer_empty_copy, pair_from_buffers_is_detached) {
  MDBX_TST_TIMEOUT_SKIP();
  /* both members empty */
  buf empty_owning("", /*make_reference=*/false);
  buf null_source = buf::null();
  mdbx::default_buffer_pair p(empty_owning, null_source);
  EXPECT_FALSE(p.key.is_reference());
  EXPECT_FALSE(p.value.is_reference());
  EXPECT_NE(p.key.const_data(), empty_owning.const_data());
  EXPECT_EQ(p.key.size(), 0u);
  EXPECT_EQ(p.value.size(), 0u);

  /* a non-empty key with an empty value */
  buf key("key", /*make_reference=*/false);
  buf value("", /*make_reference=*/false);
  mdbx::default_buffer_pair mixed(key, value);
  EXPECT_FALSE(mixed.key.is_reference());
  EXPECT_FALSE(mixed.value.is_reference());
  EXPECT_EQ(mixed.key.size(), 3u);
  EXPECT_NE(mixed.value.const_data(), value.const_data());

  /* the std::pair constructor delegates to the buffer-pair constructor */
  ::std::pair<buf, buf> sp(empty_owning, null_source);
  mdbx::default_buffer_pair from_sp(sp);
  EXPECT_FALSE(from_sp.key.is_reference());
  EXPECT_FALSE(from_sp.value.is_reference());

  /* the pair's copy constructor copies the members through the buffer's
   * copy constructor */
  mdbx::default_buffer_pair copy(p);
  EXPECT_FALSE(copy.key.is_reference());
  EXPECT_FALSE(copy.value.is_reference());
  EXPECT_NE(copy.key.const_data(), p.key.const_data());
}

TEST(ut_buffer_empty_copy, copy_assignment_and_assign_own) {
  MDBX_TST_TIMEOUT_SKIP();
  buf empty_owning("", /*make_reference=*/false);
  buf target;
  target = empty_owning; /* copy assignment of a named empty lvalue */
  EXPECT_FALSE(target.is_reference());
  EXPECT_EQ(target.size(), 0u);

  buf null_source = buf::null();
  buf target_of_null;
  target_of_null = null_source; /* copy assignment of a null buffer */
  EXPECT_FALSE(target_of_null.is_reference());

  buf assigned;
  assigned.assign(empty_owning); /* assign(buffer) defaults to copying */
  EXPECT_FALSE(assigned.is_reference());

  buf assigned_slice;
  assigned_slice.assign(mdbx::slice::null()); /* assign(slice) defaults to copying */
  EXPECT_FALSE(assigned_slice.is_reference());

  MDBX_val raw{nullptr, 0};
  buf assigned_val;
  assigned_val.assign(raw); /* assign(MDBX_val) defaults to copying */
  EXPECT_FALSE(assigned_val.is_reference());
}

TEST(ut_buffer_empty_copy, documented_forms_stay) {
  MDBX_TST_TIMEOUT_SKIP();
  /* the documented slice-source rule: empty or null slices are referenced
   * instead of copied by the slice-taking constructor */
  char empty_mem[1] = "";
  buf from_empty_slice(mdbx::slice(empty_mem, size_t(0)));
  EXPECT_TRUE(from_empty_slice.is_reference());
  EXPECT_EQ(from_empty_slice.const_data(), static_cast<const void *>(empty_mem));

  /* the explicit make_reference = true form stays a reference */
  buf owned("", /*make_reference=*/false);
  buf explicit_reference(owned, /*make_reference=*/true);
  EXPECT_TRUE(explicit_reference.is_reference());
  EXPECT_EQ(explicit_reference.const_data(), owned.const_data());

  /* the explicit make_reference = false form detaches even for empty */
  buf explicit_owning(owned, /*make_reference=*/false);
  EXPECT_FALSE(explicit_owning.is_reference());

  /* the move constructor keeps an empty buffer freestanding */
  buf moved_from("", /*make_reference=*/false);
  buf moved(::std::move(moved_from));
  EXPECT_FALSE(moved.is_reference());
  EXPECT_EQ(moved.size(), 0u);

  /* clone() stays freestanding for an empty source */
  buf cloned = buf::clone(owned);
  EXPECT_FALSE(cloned.is_reference());
  EXPECT_EQ(cloned.size(), 0u);

  /* the deliberately invalid state keeps flowing by reference, without
   * copying or checks (the slice::invalid() contract) */
  buf invalid_marker = buf::invalid();
  ASSERT_FALSE(invalid_marker.is_valid());
  buf copy_of_invalid(invalid_marker);
  EXPECT_FALSE(copy_of_invalid.is_valid());
  EXPECT_TRUE(copy_of_invalid.is_reference());
  EXPECT_EQ(copy_of_invalid.const_data(), nullptr);

  /* the same through the pair constructors: the invalid member refers,
   * staying a defined non-owning marker (the null member's detach is pinned
   * by pair_from_buffers_is_detached above) */
  mdbx::default_buffer_pair invalid_pair(invalid_marker, buf::null());
  EXPECT_TRUE(invalid_pair.key.is_reference());
  EXPECT_FALSE(invalid_pair.key.is_valid());
}
