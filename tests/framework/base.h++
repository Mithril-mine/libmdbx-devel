/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.
/// UNAUTHORIZED COPYING, TRANSFERRING OR REPRODUCTION OF THE CONTENTS OF THIS PROJECT,
/// VIA ANY MEDIUM IS STRICTLY PROHIBITED.
///
/// The receipt or possession of the source code and/or any parts thereof does not convey or imply any right to use them
/// for any purpose other than the purpose for which they were provided to you.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not limited to
/// the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// The above copyright notice and this permission notice shall be included in all copies
/// or substantial portions of the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>
/// \date 2015-2026

#pragma once

/* The framework is a consumer of the public library API and of the testing
 * API (the mdbx.h tail), not of the engine headers: the config knobs and the
 * OSAL primitives come from the testing API at runtime, the platform and
 * compiler idioms are defined locally below (tests/AGENTS.md,
 * `@anchor:tests-agents-md-testing-api`). */

#if defined(_WIN32) || defined(_WIN64)
#define IS_WINDOWS 1
#else
#define IS_WINDOWS 0
#endif

/* The same guards the engine's preface uses before the first windows.h - the
 * public mdbx.h includes it bare (for the Win32 types), so these must be set
 * before the first public-header inclusion, or the min/max macros wreck the
 * C++ standard headers. */
#if IS_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#ifdef _MSC_VER
#pragma warning(push, 1)
#pragma warning(disable : 4548) /* expression before comma has no effect;                                              \
                                   expected expression with side - effect */
#pragma warning(disable : 4530) /* C++ exception handler used, but unwind                                              \
                                   semantics are not enabled. Specify /EHsc */
#pragma warning(disable : 4577) /* 'noexcept' used with no exception handling                                          \
                                   mode specified; termination on exception                                            \
                                   is not guaranteed. Specify /EHsc */
#endif                          /* _MSC_VER (warnings) */

#if IS_WINDOWS
/* The _WIN32_WINNT floor must be set before SDKDDKVer.h: the mingw's
 * sdkddkver.h defaults it to WS03 (0x0502), which hides the Vista+ API
 * declarations the framework uses (e.g. QueryFullProcessImageNameA). The
 * Windows 7 is the oldest platform the framework's scenarios target. */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <SDKDDKVer.h>
#endif /* WINDOWS */

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if IS_WINDOWS
#include <io.h>
#else
#include <fcntl.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#if defined(_BSD_SOURCE) || __has_include(<endian.h>)
#include <endian.h>
#endif

#include <algorithm>
#include <cassert>
#include <cinttypes> // for PRId64, PRIu64
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/* The public API (the C header carries the testing API tail, the C++ wrapper
 * sits on top of it) and, on Windows, the OS headers - the framework
 * previously got them transitively through the engine headers; the same
 * window-include set as the engine's preface keeps that status quo (HANDLE,
 * OVERLAPPED, CRITICAL_SECTION, YieldProcessor, INVALID_HANDLE_VALUE,
 * NTSTATUS, timeBeginPeriod) without the min/max macro pollution. */
#include "../../mdbx.h"
#include "../../mdbx.h++"
#if IS_WINDOWS
#include <mmsystem.h>
#include <windows.h>
#include <winnt.h>
#include <winternl.h>
#endif

/* The compiler/platform idioms the framework uses in its own code. Defined
 * locally instead of including the engine's preface: these are generic
 * compiler idioms, not the library's logic, and the framework compiles
 * against the public headers only. */
#if defined(__GNUC__) || defined(__clang__)
#define likely(cond) __builtin_expect(!!(cond), 1)
#define unlikely(cond) __builtin_expect(!!(cond), 0)
#else
#define likely(cond) (cond)
#define unlikely(cond) (cond)
#endif
#define ARRAY_LENGTH(array) (sizeof(array) / sizeof(array[0]))
/* The byte-order macros: GCC/clang provide them, the rest (MSVC) not - the
 * fallback mirrors the engine's preface ladder in miniature, enough for the
 * platforms the framework runs on. */
#if !defined(__BYTE_ORDER__) && defined(__BYTE_ORDER) && defined(__LITTLE_ENDIAN) && defined(__BIG_ENDIAN)
#define __ORDER_LITTLE_ENDIAN__ __LITTLE_ENDIAN
#define __ORDER_BIG_ENDIAN__ __BIG_ENDIAN
#define __BYTE_ORDER__ __BYTE_ORDER
#endif
#if !defined(__BYTE_ORDER__) && defined(_BYTE_ORDER) && defined(_LITTLE_ENDIAN) && defined(_BIG_ENDIAN)
#define __ORDER_LITTLE_ENDIAN__ _LITTLE_ENDIAN
#define __ORDER_BIG_ENDIAN__ _BIG_ENDIAN
#define __BYTE_ORDER__ _BYTE_ORDER
#endif
#if !defined(__BYTE_ORDER__)
#define __ORDER_LITTLE_ENDIAN__ 1234
#define __ORDER_BIG_ENDIAN__ 4321
#if defined(__LITTLE_ENDIAN__) || defined(_M_IX86) || defined(_M_X64) || defined(_M_ARM) || defined(_M_ARM64) ||       \
    defined(__e2k__) || defined(__ia32__) || defined(__CYGWIN__) || IS_WINDOWS
#define __BYTE_ORDER__ __ORDER_LITTLE_ENDIAN__
#elif defined(__BIG_ENDIAN__) || defined(__MIPSEB__) || defined(__s390x__) || defined(__sparc__)
#define __BYTE_ORDER__ __ORDER_BIG_ENDIAN__
#else
#error "Unsupported byte order."
#endif
#endif
/* The MDBX_MAYBE_UNUSED comes from the public mdbx.h - no local definition. */
#if defined(__GNUC__) || defined(__clang__)
#define __GNUC_PREREQ(maj, min) ((__GNUC__ << 16) + __GNUC_MINOR__ >= ((maj) << 16) + (min))
#else
#define __GNUC_PREREQ(maj, min) (0)
#endif
/* The macro may already come from the public mdbx.h, whose definition is
 * guarded the same way: whichever is included first wins, and the bodies
 * are equivalent, so both include orders yield the same semantics. */
#ifndef __anonymous_struct_extension__
#if defined(__GNUC__)
#define __anonymous_struct_extension__ __extension__
#else
#define __anonymous_struct_extension__
#endif
#endif /* __anonymous_struct_extension__ */
/* The Windows SDK's specstrings_strict.h provides its own __fallthrough. */
#ifndef __fallthrough
#if defined(__cplusplus) && __cplusplus >= 201703L
#define __fallthrough [[fallthrough]]
#elif defined(__GNUC__) || defined(__clang__)
#if !defined(__clang__) && __GNUC_PREREQ(7, 0)
#define __fallthrough __attribute__((__fallthrough__))
#else
#define __fallthrough
#endif
#else
#define __fallthrough
#endif
#endif
#if defined(__GNUC__) && !defined(__clang__)
#define __hot __attribute__((__hot__))
#else
#define __hot
#endif
#if defined(_MSC_VER)
#define MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(warn_id) __pragma(warning(suppress : warn_id))
#else
#define MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(warn_id)
#endif

#ifdef _MSC_VER
#pragma warning(pop)
#pragma warning(disable : 4201) /* nonstandard extension used: nameless                                                \
                                   struct/union */
#pragma warning(disable : 4127) /* conditional expression is constant */
#pragma warning(disable : 4702) /* unreachable code - the exit()-terminated                                            \
                                   legs of the framework end with a return */
#ifndef __thread
#define __thread __declspec(thread) /* the GCC spelling, same as the engine's preface shim */
#endif
#ifndef strcasecmp
#define strcasecmp _stricmp /* the POSIX name, same as the engine's osal shim */
#endif
#if _MSC_VER < 1900
#pragma warning(disable : 4510) /* default constructor could                                                           \
                                   not be generated */
#pragma warning(disable : 4512) /* assignment operator could                                                           \
                                   not be generated  */
#pragma warning(disable : 4610) /* user-defined constructor required */
#ifndef snprintf
#define snprintf(buffer, buffer_size, format, ...) _snprintf_s(buffer, buffer_size, _TRUNCATE, format, __VA_ARGS__)
#endif
#ifndef vsnprintf
#define vsnprintf(buffer, buffer_size, format, args) _vsnprintf_s(buffer, buffer_size, _TRUNCATE, format, args)
#endif
#pragma warning(disable : 4996) /* 'vsnprintf': This function or variable                                              \
                                   may be unsafe */
#endif
#endif /* _MSC_VER */
