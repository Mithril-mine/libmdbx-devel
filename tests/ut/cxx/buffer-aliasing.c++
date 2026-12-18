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
#include <utility>
#include <vector>

/// Характеризация переездов и самоликвидного алиасинга буферов: указатель
/// данных обязан оставаться корректным, когда inplace-хранилище переезжает
/// (move-конструктор/assign/swap) и когда источник append()/add_header()
/// лежит в собственном хранилище, которое растёт. Адресная арифметика
/// предикатов — в целочисленной домене, лемма
/// cxx-api-address-arithmetic-domain (docs/engineering/cxx-api.md).

namespace {
using buf = mdbx::default_buffer;

/* Хранилище inplace-буфера — часть самого объекта, поэтому указатель данных
 * обязан лежать внутри объекта-элемента, а не в освободившемся хранилище
 * источника (проверка детерминированная, без расчета на ASan). */
void expect_data_inside(const buf &b) {
  EXPECT_TRUE(b.is_inplace());
  const mdbx::byte *const first = reinterpret_cast<const mdbx::byte *>(&b);
  const mdbx::byte *const last = first + sizeof(buf) - 1;
  EXPECT_TRUE(mdbx::is_pointer_within_inclusive(static_cast<const mdbx::byte *>(b.const_data()), first, last))
      << "данные inplace-буфера должны лежать внутри его собственного объекта";
}

} // namespace

TEST(ut_buffer_aliasing, move_ctor_relocates_inplace_payload) {
  MDBX_TST_TIMEOUT_SKIP();
  // Размер inplace-хранилища платформенно-зависим: округление его размера
  // определяется alignof(max_align_t) платформы (при 16 -> 31 байт, при
  // 8 -> 15), поэтому размер хранилища выводится из фактического capacity(),
  // а headroom/длины — явные параметры сценария (5+10 и 4+10 ниже, что не
  // больше гарантированного минимума 15); платформенно-зависимые значения
  // не сравниваются с константами (правило "Correctness: units, word width,
  // alignment" корневого AGENTS.md).
  /* дефолт-конструированный буфер не является freestanding и его capacity()
   * есть 0, поэтому зонд — пустой собственный (inplace) буфер */
  const buf probe("", /*make_reference=*/false);
  const size_t inplace_cap = probe.capacity();
  ASSERT_GE(inplace_cap, size_t(5) + 10); // сценарии теста помещаются в гарантированный минимум

  // переезд inplace-буфера move-конструктором (попадание в вектор и рост
  // вектора): содержимое и headroom сохраняются, указатель данных указывает
  // в хранилище ПРИЁМНИКА, а не источника
  buf plain("0123456789", /*make_reference=*/false);
  ASSERT_EQ(plain.length(), 10u);
  ASSERT_TRUE(plain.is_inplace());

  buf shifted;
  shifted.clear_and_reserve(inplace_cap, 5); // headroom 5, 5 + 10 <= минимума 15
  ASSERT_TRUE(shifted.is_inplace());
  ASSERT_EQ(shifted.headroom(), 5u);
  shifted.append("0123456789"); // содержимое со смещением 5
  ASSERT_EQ(shifted.length(), 10u);
  ASSERT_TRUE(shifted.is_inplace());
  const size_t shifted_headroom = shifted.headroom();
  ASSERT_GT(shifted_headroom, 0u); // сдвиг указателя данных нетривиален

  buf holed;
  holed.clear_and_reserve(inplace_cap, 4); // headroom 4, 4 + 10 <= минимума 15
  ASSERT_TRUE(holed.is_inplace());
  ASSERT_EQ(holed.headroom(), 4u);
  holed.append("0123456789");

  std::vector<buf> v;
  v.push_back(std::move(plain));   // move-ctor + фиксап
  v.push_back(std::move(shifted)); // рост вектора 1->2: move-ctor прежних элементов
  v.push_back(std::move(holed));   // рост 2->4: move-ctor прежних элементов
  ASSERT_EQ(v.size(), 3u);

  EXPECT_TRUE(v[0].is_inplace());
  EXPECT_EQ(v[0].length(), 10u);
  EXPECT_EQ(0, memcmp(v[0].byte_ptr(), "0123456789", 10));
  expect_data_inside(v[0]);

  EXPECT_TRUE(v[1].is_inplace());
  EXPECT_EQ(v[1].length(), 10u);
  EXPECT_EQ(0, memcmp(v[1].byte_ptr(), "0123456789", 10));
  EXPECT_EQ(v[1].headroom(), shifted_headroom);
  expect_data_inside(v[1]);

  EXPECT_TRUE(v[2].is_inplace());
  EXPECT_EQ(v[2].length(), 10u);
  EXPECT_EQ(0, memcmp(v[2].byte_ptr(), "0123456789", 10));
  EXPECT_EQ(v[2].headroom(), 4u);
  expect_data_inside(v[2]);
}

TEST(ut_buffer_aliasing, move_assign_and_swap_fixup) {
  MDBX_TST_TIMEOUT_SKIP();
  // Размер inplace-хранилища зависит от alignof(max_align_t) платформы,
  // поэтому размер хранилища выводится из фактического capacity(), без
  // литералов; headroom/длины — явные параметры сценария (5+10, 6+6 и 4+10
  // ниже, что не больше гарантированного минимума 15);
  // платформенно-зависимые значения не сравниваются с константами.
  /* зонд — пустой собственный (inplace) буфер: у дефолт-конструированного
   * capacity() есть 0, а размер inplace-хранилища платформенно-зависим */
  const buf probe("", /*make_reference=*/false);
  const size_t inplace_cap = probe.capacity();
  ASSERT_GE(inplace_cap, size_t(5) + 10); // сценарии теста помещаются в гарантированный минимум

  // move-assign inplace -> inplace: приёмник с ненулевым headroom, донор с
  // нулевым — без фиксапа указатель данных остался бы в хранилище донора
  buf receiver;
  receiver.clear_and_reserve(inplace_cap, 5); // 5 + 10 <= минимума 15
  ASSERT_TRUE(receiver.is_inplace());
  ASSERT_EQ(receiver.headroom(), 5u);
  receiver.append("aaaaaaaaaa");
  ASSERT_EQ(receiver.length(), 10u);
  buf donor("0123456789", /*make_reference=*/false);
  ASSERT_TRUE(donor.is_inplace());
  receiver = std::move(donor);
  EXPECT_EQ(receiver.length(), 10u);
  EXPECT_TRUE(receiver.is_inplace());
  EXPECT_EQ(receiver.headroom(), 0u);
  EXPECT_EQ(0, memcmp(receiver.byte_ptr(), "0123456789", 10));
  expect_data_inside(receiver);

  // swap двух inplace-буферов: фиксап требуется обеим сторонам
  buf left("abcdefghij", /*make_reference=*/false);
  buf right;
  right.clear_and_reserve(inplace_cap, 6); // 6 + 6 <= минимума 15
  right.append("klmnop");
  const size_t right_headroom = right.headroom();
  ASSERT_GT(right_headroom, 0u);
  left.swap(right);
  EXPECT_EQ(left.length(), 6u);
  EXPECT_EQ(left.headroom(), right_headroom);
  EXPECT_EQ(0, memcmp(left.byte_ptr(), "klmnop", 6));
  expect_data_inside(left);
  EXPECT_EQ(right.length(), 10u);
  EXPECT_EQ(right.headroom(), 0u);
  EXPECT_EQ(0, memcmp(right.byte_ptr(), "abcdefghij", 10));
  expect_data_inside(right);

  // aliased-ветка assign(buffer&&): источник-ссылка указывает в собственное
  // inplace-хранилище приёмника — байты переносятся в его начало
  buf owner;
  owner.clear_and_reserve(inplace_cap, 4); // 4 + 10 <= минимума 15
  owner.append("0123456789");
  ASSERT_TRUE(owner.is_inplace());
  ASSERT_EQ(owner.headroom(), 4u);
  buf referencing(mdbx::slice(owner), /*make_reference=*/true);
  ASSERT_TRUE(referencing.is_reference());
  owner.assign(std::move(referencing));
  EXPECT_TRUE(owner.is_freestanding());
  EXPECT_TRUE(owner.is_inplace());
  EXPECT_EQ(owner.length(), 10u);
  EXPECT_EQ(owner.headroom(), 0u);
  EXPECT_EQ(0, memcmp(owner.byte_ptr(), "0123456789", 10));
  expect_data_inside(owner);
}

TEST(ut_buffer_aliasing, append_and_add_header_aliased_with_growth) {
  MDBX_TST_TIMEOUT_SKIP();
  // aliased-путь append()/add_header() при РОСТЕ хранилища: смещение
  // источника вычисляется до резерва и применяется уже к новому хранилищу

  // заполнить inplace-хранилище под завязку известным узором
  const auto pattern = [](size_t i) { return mdbx::byte((i * 7 + 11) & 0xFF); };
  buf b;
  b.clear_and_reserve(4, 0); // без переезда: запрос не больше inplace-хранилища
  ASSERT_TRUE(b.is_inplace());
  ASSERT_EQ(b.headroom(), 0u);
  const size_t cap = b.capacity();
  ASSERT_GT(cap, 8u);
  ASSERT_EQ(b.tailroom(), cap);
  for (size_t i = 0; i < cap; ++i)
    b.byte_ptr()[i] = pattern(i);
  for (size_t i = 0; i < cap; ++i)
    b.append(pattern(i)); // содержимое == узор, tailroom исчерпан
  ASSERT_EQ(b.length(), cap);
  ASSERT_EQ(b.tailroom(), 0u);

  // append из собственного содержимого с ростом: aliased + переезд
  const size_t off = cap / 2;
  b.append(b.byte_ptr() + off, cap - off);
  ASSERT_EQ(b.length(), cap + (cap - off));
  EXPECT_FALSE(b.is_inplace()); // хранилище переехало в выделенное
  for (size_t i = 0; i < cap; ++i)
    EXPECT_EQ(b.byte_ptr()[i], pattern(i)) << "prefix i=" << i;
  for (size_t j = 0; j < cap - off; ++j)
    EXPECT_EQ(b.byte_ptr()[cap + j], pattern(off + j)) << "suffix j=" << j;

  // add_header-близнец: тот же сценарий с препендом
  buf h;
  h.clear_and_reserve(4, 0);
  ASSERT_TRUE(h.is_inplace());
  const size_t hcap = h.capacity();
  ASSERT_GT(hcap, 8u);
  for (size_t i = 0; i < hcap; ++i)
    h.byte_ptr()[i] = pattern(i);
  for (size_t i = 0; i < hcap; ++i)
    h.append(pattern(i));
  ASSERT_EQ(h.length(), hcap);
  ASSERT_EQ(h.headroom(), 0u);
  const size_t hoff = hcap / 4;
  h.add_header(h.byte_ptr() + hoff, hcap - hoff);
  ASSERT_EQ(h.length(), hcap + (hcap - hoff));
  EXPECT_FALSE(h.is_inplace());
  for (size_t j = 0; j < hcap - hoff; ++j)
    EXPECT_EQ(h.byte_ptr()[j], pattern(hoff + j)) << "prepended j=" << j;
  for (size_t i = 0; i < hcap; ++i)
    EXPECT_EQ(h.byte_ptr()[hcap - hoff + i], pattern(i)) << "kept i=" << i;
}

TEST(ut_buffer_aliasing, const_accessors_of_mutable_buffer) {
  MDBX_TST_TIMEOUT_SKIP();
  // const_-префиксованные акцессоры вызываются на НЕконстантном буфере и
  // возвращают те же адреса, что и const-квалифицированные перегрузки,
  // но как read-only указатели (без cast'ов на стороне вызова)
  buf b("payload", /*make_reference=*/false);
  const buf &cb = b;
  EXPECT_EQ(b.const_byte_ptr(), cb.byte_ptr());
  EXPECT_EQ(b.const_end_byte_ptr(), cb.end_byte_ptr());
  EXPECT_EQ(b.const_char_ptr(), cb.char_ptr());
  EXPECT_EQ(b.const_end_char_ptr(), cb.end_char_ptr());
  EXPECT_EQ(b.const_data(), cb.data());
  EXPECT_EQ(b.const_end(), cb.end());
}
