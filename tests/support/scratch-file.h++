/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// \file The scratch-file bundle of the units that drive the OSAL file primitives on a plain file.

#pragma once

#ifdef _WIN32
/* Windows-header hygiene, the same set env-guard.h++ uses before <windows.h>. */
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
#endif /* _WIN32 */

#include "mdbx.h"
#include <gtest/gtest.h>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

/* The scratch-file bundle for the units that drive the OSAL file primitives
 * (osal_fsync/osal_msync and friends) on a plain file: the cross-platform
 * open/bad/close/fill trio, and the RAII owner of the handle - the file must
 * be closed on every exit path (a failed ASSERT included) before the unit's
 * env_files_guard teardown deletes it, for on Windows an open file cannot be
 * deleted. Extracted from the gh1015 unit's verbatim helpers. */
namespace scratch_file {

inline mdbx_filehandle_t open(const char *pathname) {
#ifdef _WIN32
  wchar_t wide[MAX_PATH];
  if (MultiByteToWideChar(CP_UTF8, 0, pathname, -1, wide, MAX_PATH) <= 0)
    return INVALID_HANDLE_VALUE;
  return CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
  return ::open(pathname, O_RDWR | O_CREAT, 0644);
#endif
}

inline bool bad(mdbx_filehandle_t fd) {
#ifdef _WIN32
  return fd == INVALID_HANDLE_VALUE;
#else
  return fd < 0;
#endif
}

inline void close(mdbx_filehandle_t fd) {
#ifdef _WIN32
  CloseHandle(fd);
#else
  ::close(fd);
#endif
}

/* Fills the file with a few bytes, so a mapping of it is non-empty
 * (msync()/FlushViewOfFile() over a zero-length mapping is not the shapes
 * the flush contract speaks about); the bool-returning form for the helpers
 * - it reports the failure and returns false, and the caller's assertion
 * propagates it. */
inline bool fill(mdbx_filehandle_t fd) {
#ifdef _WIN32
  DWORD written = 0;
  if (!WriteFile(fd, "scratch", 7, &written, nullptr) || written != 7u) {
    ADD_FAILURE() << "WriteFile of the scratch bytes failed";
    return false;
  }
  return true;
#else
  if (::write(fd, "scratch", 7) != 7) {
    ADD_FAILURE() << "write of the scratch bytes failed";
    return false;
  }
  return true;
#endif
}

struct guard {
  const mdbx_filehandle_t fd;
  explicit guard(const char *pathname) : fd(open(pathname)) {}
  ~guard() {
    if (!bad(fd))
      close(fd);
  }
  guard(const guard &) = delete;
};

} // namespace scratch_file
