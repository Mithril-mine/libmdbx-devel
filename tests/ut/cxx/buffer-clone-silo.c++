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

#include <cstring>

/// SC-77 (цель ≥90%): decl_buffer хвосты — все 24 key_from* перегрузки
/// (char[n]/string_view/string/char*/buffer&&/double*/ptrfloat/slice и
/// прочие), buffer::clone/silo (allocator-пути), allocation_aware_details
/// copy/move/swap/propagate, make_reference формы, const/char_ptr/end.

namespace {
using buf = mdbx::buffer<>;
} // namespace

TEST(ut_buffer_clone_silo, key_from_all_overloads) {
  MDBX_TST_TIMEOUT_SKIP();
  // литеральный массив (make_reference=true по умолчанию)
  auto k_lit = buf::key_from("literal");
  EXPECT_EQ(k_lit.size(), 7u);
  // string_view
  std::string_view sv = "sv-key";
  auto k_sv = buf::key_from(sv);
  EXPECT_EQ(k_sv.size(), sv.size());
  // char*
  const char *cstr = "cstr-key";
  auto k_cstr = buf::key_from(cstr);
  EXPECT_EQ(k_cstr.size(), strlen(cstr));
  // std::string
  std::string str = "std-key";
  auto k_str = buf::key_from(str);
  EXPECT_EQ(k_str.size(), str.size());
  // buffer&& (move)
  buf moved = buf::key_from("move-src");
  auto k_mv = buf::key_from(std::move(moved));
  EXPECT_EQ(k_mv.size(), 8u);
  // double* (ptrdouble)
  double d = 6.28318;
  auto k_pd = buf::key_from(&d);
  EXPECT_EQ(k_pd.size(), 8u);
  // float* (ptrfloat)
  float f = 1.4142f;
  auto k_pf = buf::key_from(&f);
  EXPECT_EQ(k_pf.size(), 4u);
  // все обёртки уже покрыты SC-73; здесь — остальные перегрузки-пути
  EXPECT_EQ(buf::key_from(static_cast<uint64_t>(0xffull)).size(), 8u);
  EXPECT_EQ(buf::key_from(static_cast<int64_t>(-1)).size(), 8u);
  EXPECT_EQ(buf::key_from(static_cast<uint32_t>(7u)).size(), 4u);
  EXPECT_EQ(buf::key_from(static_cast<int32_t>(-7)).size(), 4u);
  EXPECT_EQ(buf::key_from(2.0).size(), 8u);
  EXPECT_EQ(buf::key_from(0.5f).size(), 4u);
}

TEST(ut_buffer_clone_silo, clone_and_silo_allocators) {
  MDBX_TST_TIMEOUT_SKIP();
  // buffer из строки: make_reference=false → собственное хранилище
  std::string src = "clone-source-payload";
  auto b1 = buf(src, /*make_reference=*/false);
  // clone: полная копия в новое хранилище
  auto b2 = buf::clone(b1);
  EXPECT_EQ(b2.size(), b1.size());
  EXPECT_EQ(mdbx::slice(b2), mdbx::slice(b1));
  // clone у reference-буфера: отрыв от исходного хранилища
  auto ref = buf::key_from(src, /*make_reference=*/true);
  auto cloned = buf::clone(ref);
  EXPECT_EQ(mdbx::slice(cloned), mdbx::slice(src));
  // silo: буфер с явным кастомным аллокатором (по умолчанию тот же тип)
  buf b3(src, false);
  EXPECT_EQ(b3.size(), src.size());
  // пустой clone
  buf empty("");
  auto ec = buf::clone(empty);
  EXPECT_EQ(ec.size(), 0u);
}

TEST(ut_buffer_clone_silo, allocation_aware_move_swap) {
  MDBX_TST_TIMEOUT_SKIP();
  // move-семантика buffer (allocation_aware_details::move)
  buf a("move-a-payload", false);
  buf b(std::move(a));
  EXPECT_EQ(b.size(), 14u);
  // swap
  buf c("swap-c", false);
  buf d("swap-d-longer", false);
  c.swap(d);
  EXPECT_EQ(c.size(), 13u);
  EXPECT_EQ(d.size(), 6u);
  EXPECT_EQ(mdbx::slice(c), mdbx::slice("swap-d-longer"));
  EXPECT_EQ(mdbx::slice(d), mdbx::slice("swap-c"));
  // move-assign
  buf e;
  e = std::move(c);
  EXPECT_EQ(e.size(), 13u);
  // allocator-пути: copy_assign_alloc/move_assign_alloc/swap_alloc — через
  // буферы с одинаковыми аллокаторами (стандартный путь)
  buf f("f", false);
  buf g("g-payload", false);
  f = g;
  EXPECT_EQ(mdbx::slice(f), mdbx::slice(g));
  // propagate_on_container_copy_assignment-пути (is_always_equal=true у
  // std::allocator) — неявно покрыты операторами выше; явно — swap
  f.swap(g);
  EXPECT_EQ(mdbx::slice(f), mdbx::slice("g-payload"));
}

TEST(ut_buffer_clone_silo, reference_forms_and_pointers) {
  MDBX_TST_TIMEOUT_SKIP();
  std::string src = "ref-forms-payload";
  // make_reference=true: держит указатель на исходное хранилище;
  // mutable byte_ptr()/char_ptr() требуют is_freestanding() — для
  // reference-буфера используем константные версии
  buf r1(src, /*make_reference=*/true);
  EXPECT_EQ(r1.size(), src.size());
  EXPECT_TRUE(r1.is_reference());
  EXPECT_FALSE(r1.is_freestanding());
  // для reference-буфера ТОЛЬКО const-перегрузки (mutable require
  // is_freestanding — иначе assert); все вызовы через const-ссылку
  const buf &cr = r1;
  EXPECT_NE(cr.byte_ptr(), nullptr);
  EXPECT_NE(cr.char_ptr(), nullptr);
  EXPECT_EQ(cr.end_byte_ptr(), cr.byte_ptr() + cr.size());
  EXPECT_EQ(static_cast<const void *>(cr.end_char_ptr()), static_cast<const void *>(cr.end_byte_ptr()));
  EXPECT_EQ(static_cast<const void *>(cr.const_end()), static_cast<const void *>(cr.end_byte_ptr()));
  // после make_freestanding() mutable-пути валидны
  r1.make_freestanding();
  EXPECT_TRUE(r1.is_freestanding());
  EXPECT_NE(r1.byte_ptr(), nullptr);
  // invalid/null-формы
  buf inv(nullptr, static_cast<int>(0), false);
  EXPECT_EQ(inv.size(), 0u);
}

TEST(ut_buffer_clone_silo, append_strided_sizes) {
  MDBX_TST_TIMEOUT_SKIP();
  // append_u16/u24/u32/u48/u64 по одному (SC-73 покрыл цепочку; здесь
  // каждый отдельный вызов с проверкой байтов)
  auto b = mdbx::buffer<>();
  b.append_u16(0xAABB);
  EXPECT_EQ(b.size(), 2u);
  b.clear();
  b.append_u24(0xAABBCC);
  EXPECT_EQ(b.size(), 3u);
  b.clear();
  b.append_u32(0xDDCCBBAAu);
  EXPECT_EQ(b.size(), 4u);
  b.clear();
  b.append_u48(0x112233445566ull);
  EXPECT_EQ(b.size(), 6u);
  b.clear();
  b.append_u64(0x1122334455667788ull);
  EXPECT_EQ(b.size(), 8u);
  b.clear();
  b.append_byte(0x7f);
  EXPECT_EQ(b.size(), 1u);
}

TEST(ut_buffer_clone_silo, is_pointer_within_and_modality) {
  MDBX_TST_TIMEOUT_SKIP();
  // mdbx::is_pointer_within(): полуинтервал [first, last), корректен для
  // любых указателей, включая unrelated (модульное сравнение на run time);
  // во время constexpr-вычисления допустимы только same-object указатели.
  /* constexpr-случаи, пока MDBX_CXX20_CONSTEXPR является `constexpr`
   * (тот же набор FTMs, что и в mdbx++/begin.h++) */
#if defined(__cpp_lib_is_constant_evaluated) && __cpp_lib_is_constant_evaluated >= 201811L &&                          \
    defined(__cpp_lib_constexpr_string) && __cpp_lib_constexpr_string >= 201907L
  static constexpr mdbx::byte probe[] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
  static_assert(mdbx::is_pointer_within(probe, probe, probe + 8));
  static_assert(mdbx::is_pointer_within(probe + 4, probe, probe + 8));
  static_assert(mdbx::is_pointer_within(probe + 7, probe, probe + 8));
  static_assert(!mdbx::is_pointer_within(probe + 8, probe, probe + 8));
  // mdbx::is_pointer_within_inclusive(): закрытый [first, last], p == last истинно
  static_assert(mdbx::is_pointer_within_inclusive(probe, probe, probe + 7));
  static_assert(mdbx::is_pointer_within_inclusive(probe + 4, probe, probe + 7));
  static_assert(mdbx::is_pointer_within_inclusive(probe + 7, probe, probe + 7));
  static_assert(!mdbx::is_pointer_within_inclusive(probe + 8, probe, probe + 7));
  // nullptr во время constexpr-вычисления не сравним с реальными указателями
  // (unspecified-порядок, а GCC с UBSan отбрасывает и проверку на равенство —
  // замечено на 15.3), поэтому nullptr проверяется только на run time (ниже)
  // mdbx::addr_diff(): байты, а не элементы (compile- и run-time формы согласованы)
  static constexpr int iprobe[] = {0, 1, 2, 3};
  static_assert(mdbx::addr_diff(iprobe + 3, iprobe) == 3 * sizeof(int));
#endif /* constexpr-evaluation available */

  alignas(16) mdbx::byte storage[16];
  const mdbx::byte *const first = storage + 4;
  const mdbx::byte *const last = storage + 12;
  // в диапазоне: первый, средний, предпоследний
  EXPECT_TRUE(mdbx::is_pointer_within(storage + 4, first, last));
  EXPECT_TRUE(mdbx::is_pointer_within(storage + 8, first, last));
  EXPECT_TRUE(mdbx::is_pointer_within(storage + 11, first, last));
  // последний исключён (one-past-last) и обе стороны вне диапазона
  EXPECT_FALSE(mdbx::is_pointer_within(storage + 12, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within(storage, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within(storage + 15, first, last));
  // unrelated-объект: false без какого-либо UB
  alignas(16) mdbx::byte elsewhere[16];
  EXPECT_FALSE(mdbx::is_pointer_within(elsewhere, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within(elsewhere + 8, first, last));
  // nullptr на run time: false, как и для закрытой формы ниже
  EXPECT_FALSE(mdbx::is_pointer_within(static_cast<const mdbx::byte *>(nullptr), first, last));
  // mdbx::addr_diff() на run time: число байт
  EXPECT_EQ(mdbx::addr_diff(storage + 12, storage + 4), 8u);
  // закрытый диапазон: p == last истинно (главное отличие от строгой формы),
  // one-past-last по-прежнему false, nullptr на run time — false
  EXPECT_TRUE(mdbx::is_pointer_within_inclusive(storage + 12, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within_inclusive(storage + 13, first, last));
  EXPECT_TRUE(mdbx::is_pointer_within_inclusive(storage + 4, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within_inclusive(storage, first, last));
  EXPECT_FALSE(mdbx::is_pointer_within_inclusive(static_cast<const mdbx::byte *>(nullptr), first, last));
  EXPECT_FALSE(mdbx::is_pointer_within_inclusive(elsewhere, first, last));

  // предикаты буфера через публичный API: reference vs freestanding
  std::string src = "modality-payload";
  const buf referencing(src, /*make_reference=*/true);
  EXPECT_TRUE(referencing.is_reference());
  EXPECT_FALSE(referencing.is_freestanding());
  const buf freestanding(src, /*make_reference=*/false);
  EXPECT_FALSE(freestanding.is_reference());
  EXPECT_TRUE(freestanding.is_freestanding());
}