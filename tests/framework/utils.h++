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
#include "base.h++"

#if !defined(__BYTE_ORDER__) || !defined(__ORDER_LITTLE_ENDIAN__) || !defined(__ORDER_BIG_ENDIAN__)
#error __BYTE_ORDER__ should be defined.
#endif

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__ && __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
#error Unsupported byte order.
#endif

#define is_byteorder_le() (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define is_byteorder_be() (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)

//-----------------------------------------------------------------------------

#ifndef rot64
static inline uint64_t rot64(uint64_t v, unsigned s) { return (v >> s) | (v << (64 - s)); }
#endif /* rot64 */

static inline bool is_power2(size_t x) { return (x & (x - 1)) == 0; }

#undef roundup2
static inline size_t roundup2(size_t value, size_t granularity) {
  assert(is_power2(granularity));
  return (value + granularity - 1) & ~(granularity - 1);
}

//-----------------------------------------------------------------------------

static inline void cpu_relax() {
#if defined(__ia32__)
  _mm_pause();
#elif IS_WINDOWS || defined(YieldProcessor)
  YieldProcessor();
#else
/* nope */
#endif
}

//-----------------------------------------------------------------------------

struct simple_checksum {
  uint64_t value{0};

  simple_checksum() = default;

  void push(const uint32_t &data) {
    value += data * UINT64_C(9386433910765580089) + 1;
    value ^= value >> 41;
    value *= UINT64_C(0xBD9CACC22C6E9571);
  }

  void push(const uint64_t &data) {
    push((uint32_t)data);
    push((uint32_t)(data >> 32));
  }

  void push(const bool data) { push(data ? UINT32_C(0x780E) : UINT32_C(0xFA18E)); }

  void push(const void *ptr, size_t bytes) {
    const uint8_t *data = (const uint8_t *)ptr;
    for (size_t i = 0; i < bytes; ++i)
      push((uint32_t)data[i]);
  }

  void push(const double &data) { push(&data, sizeof(double)); }
  void push(const char *cstr) { push(cstr, strlen(cstr)); }
  void push(const std::string &str) { push(str.data(), str.size()); }

  void push(unsigned salt, const MDBX_val &val) {
    push(unsigned(val.iov_len));
    push(salt);
    push(val.iov_base, val.iov_len);
  }

#if IS_WINDOWS
  void push(const HANDLE &handle) { push(&handle, sizeof(handle)); }
#endif /* _WINDOWS */
};

std::string data2hex(const void *ptr, size_t bytes, simple_checksum &checksum);
bool hex2data(const char *hex_begin, const char *hex_end, void *ptr, size_t bytes, simple_checksum &checksum);
bool is_samedata(const MDBX_val *a, const MDBX_val *b);
inline bool is_samedata(const MDBX_val &a, const MDBX_val &b) { return is_samedata(&a, &b); }
std::string format(const char *fmt, ...);

static inline uint64_t bleach64(uint64_t x) {
  // NASAM from Tommy Ettinger,
  // https://www.blogger.com/profile/04953541827437796598
  // http://mostlymangling.blogspot.com/2020/01/nasam-not-another-strange-acronym-mixer.html
  x ^= rot64(x, 25) ^ rot64(x, 47);
  x *= UINT64_C(0x9E6C63D0676A9A99);
  x ^= x >> 23 ^ x >> 51;
  x *= UINT64_C(0x9E6D62D06F6A9A9B);
  x ^= x >> 23 ^ x >> 51;
  return x;
}

static inline uint32_t bleach32(uint32_t x) {
  // https://github.com/skeeto/hash-prospector
  // exact bias: 0.10760229515479501
  x ^= x >> 16;
  x *= UINT32_C(0x21f0aaad);
  x ^= 0x3027C563 ^ (x >> 15);
  x *= UINT32_C(0x0d35a2d97);
  x ^= x >> 15;
  return x;
}

static inline uint64_t prng64_map1_careless(uint64_t state) { return state * UINT64_C(6364136223846793005) + 1; }

static inline uint64_t prng64_map2_careless(uint64_t state) {
  return (state + UINT64_C(1442695040888963407)) * UINT64_C(6364136223846793005);
}

static inline uint64_t prng64_map1_white(uint64_t state) { return bleach64(prng64_map1_careless(state)); }

static inline uint64_t prng64_map2_white(uint64_t state) { return bleach64(prng64_map2_careless(state)); }

static inline uint64_t prng64_careless(uint64_t &state) {
  state = prng64_map1_careless(state);
  return state;
}

static inline double u64_to_double1(uint64_t v) {
  union {
    uint64_t u64;
    double d;
  } casting;

  casting.u64 = UINT64_C(0x3ff) << 52 | (v >> 12);
  assert(casting.d >= 1.0 && casting.d < 2.0);
  return casting.d - 1.0;
}

uint64_t prng64_white(uint64_t &state);
uint32_t prng32_white(uint64_t &state);
uint32_t prng32_fast(uint64_t &state);
void prng_fill(uint64_t &state, void *ptr, size_t bytes);

extern uint64_t prng_state;
void prng_seed(uint64_t seed);
void prng_salt(unsigned salt);
uint32_t prng32(void);
uint64_t prng64(void);
void prng_fill(void *ptr, size_t bytes);
inline uint32_t prng32_range(unsigned minimal, unsigned miximal) {
  return (minimal < miximal) ? minimal + prng32() % (miximal - minimal) : miximal;
}

bool flipcoin();
bool flipcoin_x2();
bool flipcoin_x3();
bool flipcoin_x4();
bool flipcoin_n(unsigned n);
bool jitter(unsigned probability_percent);
void jitter_delay(bool extra = false);

//-----------------------------------------------------------------------------

#if !IS_WINDOWS
#if defined(__linux__) || defined(__gnu_linux__)
#include <sys/prctl.h>
#endif /* Linux */

/* Die with the parent: the fork clears PR_SET_PDEATHSIG, so every fork child
 * of the framework arms its own here at its start and probes the forker's
 * liveness; the fork.c++ run() entry folds onto this helper too, arming the
 * forking process before its own forks - no fork window precedes the call
 * there, so the probe is trivially true and the checked prctl is what the
 * fold shares. An overlord's death that runs no framework code - the
 * lifetime-budget SIGKILL of tool_runner::run()
 * (tests/ut/issues/tool_runner.h++) and the ctest hard TIMEOUT - kills the
 * overlord alone, and the actor sits in a process group of its own
 * (osal-unix.c++, osal_actor_start), so no external group kill and no handler
 * of its own save it: a hung actor survives holding the database files and
 * poisons the hygiene scan (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1249, the POSIX mirror
 * of the Windows job object of osal-windows.c++). The signal fires on the
 * direct parent's death, so the fork chain covers transitively per-link: the
 * deep fork children of the fork.* workloads arm their own the same way.
 * SIGKILL, not the graceful INT/TERM the killall starts with: the budget kill
 * fires exactly on a hung run, whose actors never reach the op boundary a
 * TERM drain waits for (the fork.c++ precedent); the semaphore-set drowning
 * of the graceful drain is foregone on the killall's final SIGKILL phase
 * anyway, and an external kill takes the overlord's
 * atexit(reclaim_semaphore_sets) with it
 * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/693).
 * The prctl answer is checked: a refusal (say, a seccomp-filtered
 * environment) would void the cure silently - a fork child is armed
 * before any framework stdout/stdio state is established for it (the
 * inherited streams are the forker's; the child's own logging starts at
 * the reset_for_child() right after the arming), so the refusal is
 * emitted without stdio or allocation - a fixed literal to stderr via a
 * bare async-signal-safe write(), then _exit(EXIT_FAILURE) loudly fails
 * the run. The run-entry caller has the full framework logging at hand
 * and folds onto the same shape for uniformity. The liveness probe
 * covers the fork-to-prctl race: a parent that died
 * first can never fire the signal, and the orphan _exits(EXIT_SUCCESS) -
 * nothing failed and the code is unobservable, for the mismatch means the
 * parent is dead. Only Linux carries the signal facility; elsewhere the
 * probe answers at its arming-moment check alone - a parent's death after
 * it stays uncovered, a declared residual, the same as before the cure. */
static inline void arm_parent_death_signal(const mdbx_pid_t expected_parent) {
#if defined(__linux__) || defined(__gnu_linux__)
  if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
    static const char msg[] = "test framework: prctl(PR_SET_PDEATHSIG) failed - the parent-death cure is void\n";
    (void)!write(STDERR_FILENO, msg, sizeof(msg) - 1);
    _exit(EXIT_FAILURE);
  }
#endif /* Linux */
  if (getppid() != expected_parent)
    _exit(EXIT_SUCCESS);
}
#endif /* !Windows */
