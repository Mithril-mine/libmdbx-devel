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

#pragma once

#include <cstdlib>

/* The environment-helpers leaf: the single copy of the CRT-deprecation-
 * silencing wrappers of getenv, setenv and unsetenv. MSVC (/W4 /WX) and
 * clang-cl (-Werror) promote the CRT C4996 'getenv is unsafe' deprecation
 * to a hard error, so the lookups are wrapped once here and the consumers
 * include this leaf instead of carrying their own pragma ladders. */

static inline const char *mdbx_tst_getenv(const char *name) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  const char *value = ::getenv(name);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
  return value;
}

static inline void mdbx_tst_setenv(const char *name, const char *value) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(_WIN32)
  (value ? ::_putenv_s(name, value) : ::_putenv_s(name, ""));
#else
  ::setenv(name, value, 1 /* override */);
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
}

static inline void mdbx_tst_unsetenv(const char *name) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(_WIN32)
  ::_putenv_s(name, "");
#else
  ::unsetenv(name);
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
}
