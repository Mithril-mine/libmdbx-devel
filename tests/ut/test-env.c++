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
///
/// Единственный общий экземпляр runtime_limiter для всех gtest-таргетов
/// (этот файл компилируется в каждый gtest-таргет, см. add_gtest() в
/// cmake/testing.cmake). Здесь же определяется единственный подавитель
/// CRT-попапов, чтобы он выполнялся ровно один раз на тестовый бинарь
/// (а не по одному на TU, если бы объект был объявлен в заголовке).

#include "test-env.h++"

/* The Valgrind detection (mdbx_tst_running_on_valgrind) lives in the testing
 * API (tests/api.c): one source of truth shared by the gtest units and the
 * scenario framework. valgrind.h is included there and nowhere else, so its
 * macros can never collide with the library's preface.h stubs in the test
 * translation units. */

runtime_limiter ci_runtime_limiter;

namespace detail {
struct ci_crt_popup_suppressor {
  ci_crt_popup_suppressor() { mdbx_tst_ci_crt_suppress_popup(); }
};
} /* namespace detail */

static const ::detail::ci_crt_popup_suppressor ci_crt_popup_suppressor_instance;

/* Собственный main для всех gtest-таргетов: единственный экземпляр общего
 * кода (test-env.c++ компилируется в каждый gtest-таргет через
 * mdbx_test_env OBJECT). Заменяет gtest_main; в coverage-сборках mingw
 * дополнительно сбрасывает gcov-счётчики явно (см. MDBX_GCOV_FLUSH).
 * extern "C" объявление — на namespace scope: внутри функции недопустимо
 * (mingw gcc: "expected unqualified-id before string constant"). */
#if defined(MDBX_GCOV_FLUSH)
extern "C" void __gcov_dump(void);
#endif
int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  const int rc = RUN_ALL_TESTS();
#if defined(MDBX_GCOV_FLUSH)
  __gcov_dump();
#endif
  return rc;
}
