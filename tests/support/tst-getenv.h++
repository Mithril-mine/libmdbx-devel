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

#include <cerrno>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
/* Windows-header hygiene, the same set env-guard.h++ and test-env.h++ use
 * before <windows.h>: mdbx.h pulls <windows.h> on Windows
 * (mdbx.h `@anchor:mdbx-h-windows-h-include`) and without NOMINMAX its
 * min/max macros break the mdbx++ headers parsed right after us. When this
 * header is included after <windows.h> was pulled without the hygiene
 * (e.g. by gtest in a NO_PCH build), the undefs below still sanitize the
 * macros. */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 /* Windows 10 baseline, as in src/preface.h */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef small
#undef small /* rpcndr.h: #define small char - breaks test-local variables */
#endif
#include <fcntl.h>    /* _O_EXCL and friends of mdbx_tst_fopen_exclusive() */
#include <io.h>       /* _open/_close of mdbx_tst_fopen_exclusive() */
#include <sys/stat.h> /* _S_IREAD/_S_IWRITE of mdbx_tst_fopen_exclusive() */
#include <windows.h>
#endif /* _WIN32 */

/* The environment-helpers leaf: the single copy of the CRT-deprecation-
 * silencing wrappers of getenv, of the setenv/unsetenv pair, of fopen and
 * of the journals' exclusive-create mdbx_tst_fopen_exclusive().
 * MSVC (/W4 /WX) and clang-cl (-Werror) promote the CRT C4996 deprecations
 * ('getenv is unsafe', 'fopen is unsafe') to hard errors, so the calls are
 * wrapped once here and the consumers include this leaf instead of carrying
 * their own pragma ladders.
 *
 * On Windows the setters write BOTH stores. The Win32 process environment
 * block is the store the engine reads through GetEnvironmentVariableA
 * (osal_getenv_singlethreaded) and the one a CreateProcess() child inherits
 * when it is spawned with lpEnvironment = nullptr; the CRT table backs the
 * getenv() reads of the test side (the selftests' set-to-read roundtrips,
 * mdbx_tst_scaled_wait_seconds(), the env_var_guard save path). The CRT
 * only copies the block at the process startup and never propagates back -
 * under the classic msvcrt (the MinGW cells) a block-only write would
 * strand those readers on the stale startup copy, and a CRT-only write
 * would never reach the engine and the spawned children - so the setters
 * write both, keeping the readers coherent and sidestepping the msvcrt/UCRT
 * divergence entirely. The reads stay CRT (mdbx_tst_getenv()), so the
 * startup-present variables are coherent by construction. The POSIX legs
 * are ::setenv()/::unsetenv().
 *
 * Both setters are void and ignore the API's failure return (a zero from
 * SetEnvironmentVariableA(), a nonzero from setenv()/_putenv_s()): the
 * callers assert on the variable's effect - the marker reaching the engine,
 * the spawned child or the next read - not on the call's return, and a
 * failed set surfaces there. */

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

static inline FILE *mdbx_tst_fopen(const char *path, const char *mode) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  FILE *file = ::fopen(path, mode);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
  return file;
}

/* The journals' exclusive-create of a fresh record file: a free name is
 * created exclusively for writing, an existing one is never opened, let alone
 * rewritten (the record contract of tests/AGENTS.md, the slot-journal
 * section - the caller bumps its body suffix past an EEXIST). The shape is
 * the C11 'x' mode of fopen() - which the classic msvcrt, the runtime of
 * the msys2 mingw32 toolchain behind the win-mingw-32 cells, does not
 * implement: its fopen() refuses the whole mode string with EINVAL, and
 * every creation of the gh1048 slot journal failed there (the journal's
 * lost-record path then SEGFAULTed, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1336). mingw-w64's
 * own crt/tmpfile.c works around the same refusal by the O_EXCL descriptor
 * open, and every Windows CRT takes that one path here: one shape of the
 * create and of the handle on all the Windows legs, no EINVAL-probing
 * retry of a two-path variant (the UCRT/MSVC native "wbx" left the handle
 * inheritable where the msvcrt fallback did not). The POSIX legs take the
 * native fopen() 'x' create. _O_NOINHERIT is deliberate and is the one
 * difference from the native 'x' create: the record file is not inherited
 * by the spawned children (the actors of the multi-process units), so a
 * child never holds a journal open that it did not create. */
static inline FILE *mdbx_tst_fopen_exclusive(const char *path) {
#if defined(_WIN32)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  FILE *file = nullptr;
  const int fd = ::_open(path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
  if (fd >= 0) {
    file = ::_fdopen(fd, "wb");
    if (!file) {
      /* keep the _fdopen() errno for the caller's EEXIST branch: _close() may
       * overwrite it, and a nullptr without a meaningful errno reads as a
       * refusal of an unknown kind */
      const int fdopen_errno = errno;
      ::_close(fd);
      errno = fdopen_errno;
    }
  }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
  return file;
#else
  /* the POSIX legs implement 'x': an EINVAL of fopen() is the caller's own
   * malformed state (the path, the name) and is reported as it is */
  return mdbx_tst_fopen(path, "wbx");
#endif
}

static inline void mdbx_tst_setenv(const char *name, const char *value) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#if defined(_WIN32)
  /* the block for the engine and the spawned children, the CRT table for
   * the getenv readers of the test side (see the header comment above) */
  ::SetEnvironmentVariableA(name, value /* nullptr deletes, as unsetenv() does */);
  ::_putenv_s(name, value ? value : "");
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
  ::SetEnvironmentVariableA(name, nullptr);
  ::_putenv_s(name, "" /* the CRT-table removal idiom */);
#else
  ::unsetenv(name);
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
}
