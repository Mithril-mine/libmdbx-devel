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
/// Common test-environment header for the gtest-based unit tests.
///
/// Provides:
///  - class runtime_limiter: a CI execution-time guard (pattern adopted from
///    libfpta's GTEST_IS_EXECUTION_TIMEOUT). The deadline is read at
///    construction from two environment variables: GTEST_RUNTIME_LIMIT (a
///    relative budget in seconds from the start) and GTEST_RUNTIME_DEADLINE
///    (an absolute deadline in UTC seconds since the epoch, so a whole
///    parallel run shares one moment in time); when both are set the earliest
///    wins. The clock is std::chrono::steady_clock, so changing the system
///    time does not affect the limiter. When the deadline is exceeded the
///    test reports "[  SKIPPED ] RUNTIME_LIMIT was reached" once and the
///    caller is expected to GTEST_SKIP() itself. On a run that must not skip
///    (a scheduled scope: the CI runners export the
///    MDBX_TEST_EXPECT_NO_RUNTIME_SKIP marker instead of the budgets - the
///    SKIP-mechanics policy of issue
///    https://github.com/Mithril-mine/libmdbx-devel/issues/1160, extended to
///    every scheduled scope by issue
///    https://github.com/Mithril-mine/libmdbx-devel/issues/1279; the canonical
///    rule is tests/AGENTS.md, the coverage-honesty budget-bearing rule) a
///    firing limiter fails the TEST instead, once per binary
///    (`@anchor:runtime-limiter-no-skip-enforcement`). The limiter keeps a
///    capped run useful: the suites truncate into skips instead of the whole
///    binary being killed by the CI timeout.
///
///    ADOPTION RULES:
///      - place the MDBX_GTEST_IS_EXECUTION_TIMEOUT() check immediately after
///        the file guard where the body carries one, otherwise at the top of
///        the body - never before the guard (tests/AGENTS.md,
///        `@anchor:tests-agents-md-hygiene`, the rule that the preamble follows the guard), in EVERY
///        TEST(), TEST_F() or TEST_P() body that should be skippable; do NOT put it into a
///        fixture's SetUp()/TearDown() or a helper called once per binary,
///        otherwise the deadline is evaluated once instead of per test;
///      - GTEST_SHUFFLE=1 is set by the CI scripts for nightly runs only
///        (CI_NIGHTLY=1), so routine cells execute in the deterministic gtest
///        order and the limiter skips the same tail of the suite every time.
///
///  - mdbx_tst_ci_crt_suppress_popup(): on Windows and ONLY on CI (env CI or
///    MDBX_TEST_NO_CRT_POPUP is set) redirects the CRT debug/assert popups to
///    stderr so a debug assertion does not hang the headless runner waiting
///    for a dialog; the OS error dialogs are suppressed for every _WIN32
///    toolchain, while the CRT debug-report calls are MSVC-specific
///    (MinGW defines _WIN32 but its <crtdbg.h> pairing is unreliable).
///    Locally the popups are preserved for interactive debugging.
///
/// Both the single `ci_runtime_limiter` instance and the single popup
/// suppressor object are defined in test-env.c++, which cmake compiles into
/// EVERY gtest target (see add_gtest() in cmake/testing.cmake) — exactly one
/// copy per test binary, constructed before main(), regardless of whether
/// that binary references the limiter. Including this header alone adds no
/// objects and has no side effects.

#pragma once

#ifdef _WIN32
/* Windows-header hygiene, the same set src/preface.h and mdbx++/begin.h++ use:
 * this header is included before the libmdbx ones (in particular it is
 * force-included first by the shared PCH), and gtest pulls <windows.h> in, so
 * the macros must be defined here. Without NOMINMAX the min/max macros break
 * std::min/std::max in mdbx++/decl-buffer.h++ (MSVC C2589). */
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
#endif /* _WIN32 */

#include <gtest/gtest.h>

#include "mdbx.h" /* the testing API tail: mdbx_tst_running_on_valgrind() */

/* The CRT-deprecation-silencing getenv lookup: the single copy lives in the
 * support leaf header, this one includes it instead of carrying its own
 * pragma ladder (see tst-getenv.h++). */
#include "../support/tst-getenv.h++"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <iostream>

#ifdef _WIN32
#include <windows.h>
/* The CRT debug-report API is MSVC-specific: MinGW defines _WIN32 but its
 * <crtdbg.h>/msvcrt pairing does not reliably provide _CrtSetReportMode,
 * so the calls below are compiled for MSVC only. */
#ifdef _MSC_VER
#include <crtdbg.h>
#endif /* _MSC_VER */
#endif /* _WIN32 */

/* The platform/configuration test-timeout factor, exported by the CMake test
 * registration into the MDBX_TEST_TIMEOUT_SCALE environment (see
 * mdbx_test_timeout_scale_factor() in cmake/utils.cmake and the same-named
 * CMake variable). It multiplies the CTest TIMEOUTs for the setups whose
 * runners are systematically slower than the reference x86-64 Linux one; the
 * in-test wall-clock budgets (fork-scenario watchdogs and the like) must
 * scale by the same factor, for they are calibrated for that reference and
 * the two mechanisms are one scheme (see tests/AGENTS.md, "Test timeouts").
 * Defaults to 1 when unset; clamped to keep a typo from inflating a budget
 * absurdly. */
static inline unsigned mdbx_tst_timeout_scale() {
  const char *env = mdbx_tst_getenv("MDBX_TEST_TIMEOUT_SCALE");
  if (env) {
    const long parsed = std::atol(env);
    if (parsed > 0)
      return static_cast<unsigned>(parsed < 64 ? parsed : 64);
  }
  return 1;
}

/* The single shared copy of the wall-clock budget scaler (the tests/AGENTS.md
 * "Test timeouts" scheme): the platform/config scale of MDBX_TEST_TIMEOUT_SCALE
 * times the x42 Valgrind factor, exactly as mdbx_scale_dir_test_timeouts()
 * composes them for the CTest TIMEOUTs.
 *
 * The Valgrind detection (mdbx_tst_running_on_valgrind) is declared by the
 * testing API (the mdbx.h tail, implemented in tests/api.c) - a FUNCTION, not
 * the RUNNING_ON_VALGRIND macro: the macro belongs to the library's preface.h
 * and is the plain 0 in the non-ENABLE_MEMCHECK builds, while the runtime
 * client request is accurate for the wall-clock budgets regardless of the
 * build config. The public mdbx.h is included above for that declaration -
 * the engine sources stay out of reach. */
[[maybe_unused]] static inline unsigned mdbx_tst_scaled_wait_seconds(unsigned native_seconds) {
  return native_seconds * mdbx_tst_timeout_scale() * (mdbx_tst_running_on_valgrind() ? 42u : 1u);
}

/* Ограничитель по времени выполнения (образец: libfpta fpta_test.h).
 * Нужен для предотвращения таймаута тестов в CI. Предполагается, что он
 * используется вместе с установкой GTEST_SHUFFLE=1, что в сумме дает
 * выполнение части тестов в случайном порядке, пока не будет превышен лимит,
 * заданный через переменные среды окружения:
 *  - GTEST_RUNTIME_LIMIT — относительный лимит в секундах от момента старта;
 *  - GTEST_RUNTIME_DEADLINE — абсолютный дедлайн в UTC-секундах (epoch),
 *    позволяет ограничить суммарное время набора тестов, запускаемых
 *    параллельно и в случайном порядке, единым моментом времени.
 * Если заданы обе переменные, действует более ранний дедлайн. Отсчет ведется
 * от std::chrono::steady_clock, поэтому перевод системного времени не влияет. */
class runtime_limiter {
  const std::chrono::steady_clock::time_point edge;

  /* Deadline math shared by the default constructor and the self-test:
   * `limit_seconds` is a relative budget (<=0 means unset), `utc_deadline`
   * an absolute wall-clock deadline in UTC seconds (<=0 means unset).
   * The earliest of the two wins; both unset give a zero (disabled) edge.
   * int64_t because time_t is 64-bit on Windows while `long` is 32-bit there
   * (MSVC C4244 under /WX). */
  static std::chrono::steady_clock::time_point compute(const std::int64_t limit_seconds,
                                                       const std::int64_t utc_deadline) {
    const auto now = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point result;
    if (limit_seconds > 0)
      result = now + std::chrono::seconds(limit_seconds);
    if (utc_deadline > 0) {
      const std::int64_t delta = utc_deadline - static_cast<std::int64_t>(std::time(nullptr));
      const auto absolute = delta > 0 ? now + std::chrono::seconds(delta) : now - std::chrono::seconds(1);
      if (result == std::chrono::steady_clock::time_point() || absolute < result)
        result = absolute;
    }
    return result;
  }

  static std::chrono::steady_clock::time_point fetch() {
    std::int64_t limit_seconds = 0;
    const char *const limit = mdbx_tst_getenv("GTEST_RUNTIME_LIMIT");
    if (limit)
      limit_seconds = std::atoll(limit);
    std::int64_t utc_deadline = 0;
    const char *const deadline = mdbx_tst_getenv("GTEST_RUNTIME_DEADLINE");
    if (deadline)
      utc_deadline = std::atoll(deadline);
    return compute(limit_seconds, utc_deadline);
  }

public:
  runtime_limiter() : edge(fetch()) {}

  /// Tag for the testing constructor below (disambiguates it from the
  /// environment-driven one).
  struct for_testing {};

  /// Testing constructor: an explicit steady-clock offset from now (zero
  /// disables the limiter, a negative one makes is_timeout() true
  /// immediately), with no sleeping and no environment involved (see
  /// ut/api/test-env-selftest.c++).
  runtime_limiter(for_testing, const std::chrono::seconds offset)
      : edge(offset.count() == 0 ? std::chrono::steady_clock::time_point()
                                 : std::chrono::steady_clock::now() + offset) {}

  /// The same deadline math the environment-driven constructor performs,
  /// exposed for the self-test without touching the environment.
  static std::chrono::steady_clock::time_point compute_edge(const std::int64_t limit_seconds,
                                                            const std::int64_t utc_deadline) {
    return compute(limit_seconds, utc_deadline);
  }

  bool is_timeout() {
    if (edge != std::chrono::steady_clock::time_point() && std::chrono::steady_clock::now() > edge) {
      /* The SKIP-mechanics policy enforcement (issue
       * https://github.com/Mithril-mine/libmdbx-devel/issues/1160): on a run
       * that must not skip (a scheduled scope: the CI runners export the
       * MDBX_TEST_EXPECT_NO_RUNTIME_SKIP marker instead of the runtime-limit
       * environment) a firing limiter means the budgets leaked into this
       * process - the guard's GTEST_SKIP() would end the TEST green-skipped
       * while its tail coverage silently never runs. In the
       * MDBX_TEST_EXPECT_LOCKING manner the TEST fails instead, once per
       * binary, and the guard's skip branch still ends it. The failure is the
       * nonfatal ADD_FAILURE: is_timeout() is bool-returning, so the fatal
       * FAIL() (a bare `return` in gtest) neither compiles here nor could it
       * fall through to the timeout report. The correct scheduled state - no
       * budget exported, the limiter disabled - never reaches this branch
       * (see ut/api/test-env-selftest.c++ for the pins). */
      /* @anchor: runtime-limiter-no-skip-enforcement */
      if (mdbx_tst_getenv("MDBX_TEST_EXPECT_NO_RUNTIME_SKIP")) {
        static bool no_skip_failure_reported;
        if (!no_skip_failure_reported) {
          no_skip_failure_reported = true;
          ADD_FAILURE() << "RUNTIME_LIMIT was reached on a run that must not skip (MDBX_TEST_EXPECT_NO_RUNTIME_SKIP): "
                           "the runtime limits must not be exported there, a guard would skip its coverage silently";
        }
        return true;
      }
      const auto current = ::testing::UnitTest::GetInstance();
      static const void *last_reported;
      if (last_reported != current) {
        last_reported = current;
        std::cout << "[  SKIPPED ] RUNTIME_LIMIT was reached" << std::endl;
      }
      return true;
    }
    return false;
  }
};

extern runtime_limiter ci_runtime_limiter;

#define MDBX_GTEST_IS_EXECUTION_TIMEOUT() ci_runtime_limiter.is_timeout()

/// The skip of a test that applies to one locking flavor only (`required`, a
/// MDBX_TST_LOCKING_* value): the build took another one, and the test is
/// skipped with the reason. On a build that declares the flavor it must take
/// (the CMake cache variable MDBX_TEST_EXPECT_LOCKING, set by the cells of tests/ci/config.json
/// whose id starts with `macos-lock-futex`) a skip of that declared flavor is a failure instead,
/// and the test ends there: a green cell whose flavor units all skipped proves nothing (AGENTS.md,
/// section 9). The units of the other flavors skip as usual on such a cell - it is not theirs. A
/// build that declares no expected flavor takes 0, which is no locking scheme.
#ifndef MDBX_TEST_EXPECT_LOCKING
#define MDBX_TEST_EXPECT_LOCKING 0
#endif /* MDBX_TEST_EXPECT_LOCKING */
#define MDBX_TST_FLAVOR_SKIP(required, message)                                                                        \
  do {                                                                                                                 \
    if (mdbx_tst_config_locking_scheme() != (required)) {                                                              \
      if ((required) == MDBX_TEST_EXPECT_LOCKING) {                                                                    \
        FAIL() << "the build took the locking flavor " << mdbx_tst_config_locking_scheme()                             \
               << " instead of the expected " << MDBX_TEST_EXPECT_LOCKING << ": " << message;                          \
        return;                                                                                                        \
      }                                                                                                                \
      GTEST_SKIP() << "SKIPPED: " << message;                                                                          \
    }                                                                                                                  \
  } while (0)

/// Whether the locking of the build lets the others go on after the death of a lock
/// owner. The POSIX-1988 semaphores do not know their owner, and for the POSIX-2001
/// mutexes the library knows where to look for it on Linux only. A new
/// flavor is taken for a recovering one, so its scenarios run and tell.
static inline bool mdbx_tst_recovers_dead_owner() {
  switch (mdbx_tst_config_locking_scheme()) {
  case MDBX_TST_LOCKING_WIN32FILES:
  case MDBX_TST_LOCKING_POSIX1988:
    return false;
  case MDBX_TST_LOCKING_POSIX2001:
#if defined(__linux__)
    return true;
#else
    return false;
#endif /* Linux */
  default:
    return true;
  }
}

static inline void mdbx_tst_ci_crt_suppress_popup() {
#ifdef _WIN32
  /* Keep the interactive CRT popups for local debugging: suppress them only
   * on CI (env CI is set by the runners) or when explicitly requested via
   * MDBX_TEST_NO_CRT_POPUP. */
  if (!mdbx_tst_getenv("CI") && !mdbx_tst_getenv("MDBX_TEST_NO_CRT_POPUP"))
    return;
#ifdef _MSC_VER
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif /* _MSC_VER */
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif /* _WIN32 */
}

/* --- gcov flushing on mingw-w64 (Windows) -------------------------------
 * mingw-w64 does not flush gcov counters at normal process exit the way
 * Linux glibc does: .gcda files are only written when __gcov_dump() is
 * called explicitly. Without this, the win-mingw coverage cell (CI
 * coverage profile) produced an empty lines.info even though the tests
 * ran fine (all .gcno present in the build tree, no .gcda anywhere).
 * tests/CMakeLists.txt defines MDBX_GCOV_FLUSH only for ENABLE_GCOV
 * MINGW/MSYS/CYGWIN test targets; the hook below registers
 * __gcov_dump() via atexit, so counters are flushed right before
 * process termination — after all tests ran. No-op elsewhere. */
#if defined(MDBX_GCOV_FLUSH)
#include <cstdlib>
extern "C" void __gcov_dump(void);
namespace {
struct gcov_flush_hook {
  gcov_flush_hook() {
    std::atexit([] { __gcov_dump(); });
  }
};
__attribute__((unused)) static gcov_flush_hook gcov_flush_hook_instance;
} // namespace
#endif /* MDBX_GCOV_FLUSH */
