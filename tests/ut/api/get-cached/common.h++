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
#pragma once

/* The shared layer of the get-cached case modules: the implementation
 * selector, the verification helpers, the RNG alias and the tracking
 * timeout base. The per-case modules (trivia/stairway/multithread/
 * error-paths) include this header; doit() and the gtest entry live in
 * get_cached.c++. */

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <random>
#include <string>
#include <vector>

typedef MDBX_cache_result_t (*get_cached_t)(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key, MDBX_val *data,
                                            MDBX_cache_entry_t *entry);

MDBX_MAYBE_UNUSED inline MDBX_cache_result_t cache_get_SingleThreaded_withMutex(const MDBX_txn *txn, MDBX_dbi dbi,
                                                                                const MDBX_val *key, MDBX_val *data,
                                                                                MDBX_cache_entry_t *entry) {
  static std::mutex mutex;
  mutex.lock();
  const auto result = mdbx_cache_get_SingleThreaded(txn, dbi, key, data, entry);
  mutex.unlock();
  return result;
}

inline MDBX_cache_result_t cache_get_multithreaded(const MDBX_txn *txn, MDBX_dbi dbi, const MDBX_val *key,
                                                   MDBX_val *data, MDBX_cache_entry_t *entry) {
  return mdbx_cache_get(txn, dbi, key, data, entry);
}

static bool check_state(const MDBX_cache_result_t &r, const MDBX_error_t wanna_errcode,
                        const MDBX_cache_status_t wanna_status, unsigned line) {
  if (r.errcode == wanna_errcode && r.status == wanna_status)
    return true;
  std::cerr << "unexpected (at " << line
            << "): "
               "err "
            << r.errcode << " (wanna " << wanna_errcode
            << "), "
               "status "
            << r.status << " (wanna " << wanna_status << ")" << std::endl;
  return false;
}

inline bool check_state_and_value(const MDBX_cache_result_t &r, const mdbx::slice &value,
                                  const MDBX_error_t wanna_errcode, const MDBX_cache_status_t wanna_status,
                                  const mdbx::slice &wanna_value, unsigned line) {

  bool ok = check_state(r, wanna_errcode, wanna_status, line);
  if (value != wanna_value) {
    std::cerr << "mismatch value (at " << line << "): " << value << " (wanna " << wanna_value << ")" << std::endl;
    ok = false;
  }
  return ok;
}

static const char *getenv_cstr(const char *name) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996) /* 'getenv': This function or variable may be unsafe */
#endif
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  const char *value = std::getenv(name);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
  return value;
}

static unsigned getenv_uint(const char *name, unsigned fallback) {
  const char *value = getenv_cstr(name);
  if (!value || !*value)
    return fallback;
  char *end = nullptr;
  const unsigned long parsed = std::strtoul(value, &end, 10);
  if (!end || *end || parsed == ULONG_MAX)
    return fallback;
  return (unsigned)parsed;
}

using prng = std::mt19937_64;
MDBX_MAYBE_UNUSED inline std::string format_va(const char *fmt, va_list ap) {
  va_list ones;
  va_copy(ones, ap);
#ifdef _MSC_VER
  int needed = _vscprintf(fmt, ap);
#else
  int needed = vsnprintf(nullptr, 0, fmt, ap);
#endif
  assert(needed >= 0);
  std::string result;
  result.reserve(size_t(needed + 1));
  result.resize(size_t(needed), '\0');
  assert(int(result.capacity()) > needed);
  int actual = vsnprintf(const_cast<char *>(result.data()), result.capacity(), fmt, ones);
  assert(actual == needed);
  (void)actual;
  va_end(ones);
  return result;
}

MDBX_MAYBE_UNUSED inline void debug(int line, const char *msg, ...) {
  va_list ap;
  va_start(ap, msg);
  // std::string result = format_va(msg, ap);
  va_end(ap);
  // std::cout << "line " << line << ": " << result << std::endl;
  // std::cout.flush();
  (void)line;
}

//--------------------------------------------------------------------------------------------

using buffer = mdbx::default_buffer;

MDBX_NORETURN inline void unexpected(unsigned line, const char *msg = nullptr) {
  std::cout.flush();
  std::cerr.flush();
  if (msg)
    throw std::runtime_error(std::string("unexpected (") + msg + std::string(") at line ") + std::to_string(line));
  else
    throw std::runtime_error(std::string("unexpected at line ") + std::to_string(line));
}

inline bool failed(unsigned line, const char *msg = nullptr) {
  std::cout.flush();
  std::cerr.flush();
  if (msg)
    std::cerr << "failed (" << msg << ") at line " << line << std::endl;
  else
    std::cerr << "failed at line " << line << std::endl;
  std::cout.flush();
  std::cerr.flush();
  return false;
}

struct timeout_context {
  const std::chrono::steady_clock::time_point timeout;
  bool is_timeouted() const noexcept { return std::chrono::steady_clock::now() > timeout; }
  timeout_context()
      : timeout(std::chrono::steady_clock::now() +
                std::chrono::seconds(std::max(1u, getenv_uint("MDBX_GET_CACHED_TIMEOUT_SEC", 60)))) {}
  explicit timeout_context(std::chrono::steady_clock::time_point deadline) : timeout(deadline) {}
};

bool case0_trivia(mdbx::env env, get_cached_t get_cached);
bool case1_stairway(mdbx::env env, prng &rnd, get_cached_t get_cached);
bool case2_multithread(mdbx::env env, prng &rnd, get_cached_t get_cached);
bool case3_error_paths(mdbx::env env, get_cached_t get_cached);
