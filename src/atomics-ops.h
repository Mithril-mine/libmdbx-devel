/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

#ifndef MDBX_64BIT_ATOMIC
#error "The MDBX_64BIT_ATOMIC must be defined before"
#endif /* MDBX_64BIT_ATOMIC */

#ifndef MDBX_64BIT_CAS
#error "The MDBX_64BIT_CAS must be defined before"
#endif /* MDBX_64BIT_CAS */

#ifndef __cplusplus

MDBX_MAYBE_UNUSED static __always_inline void atomic_yield(void) {
#if IS_WINDOWS
  YieldProcessor();
#elif defined(__ia32__) || defined(__e2k__)
  __builtin_ia32_pause();
#elif defined(__ia64__)
#if defined(__HP_cc__) || defined(__HP_aCC__)
  _Asm_hint(_HINT_PAUSE);
#else
  __asm__ __volatile__("hint @pause");
#endif
#elif defined(__aarch64__) || (defined(__ARM_ARCH) && __ARM_ARCH > 6) || defined(__ARM_ARCH_6K__)
#ifdef __CC_ARM
  __yield();
#else
  __asm__ __volatile__("yield");
#endif
#elif (defined(__mips64) || defined(__mips64__)) && defined(__mips_isa_rev) && __mips_isa_rev >= 2
  __asm__ __volatile__("pause");
#elif defined(__mips) || defined(__mips__) || defined(__mips64) || defined(__mips64__) || defined(_M_MRX000) ||        \
    defined(_MIPS_) || defined(__MWERKS__) || defined(__sgi)
  __asm__ __volatile__(".word 0x00000140");
#else
  osal_yield();
#endif
}

#if !defined(MDBX_HAVE_C11ATOMICS) && defined(_MSC_VER) && !__ia32__
#error "Something wrong: C11 atomics are required with MSVC for non-x86 platform/target. Please use CMake with Ninja."
#endif /* MDBX_HAVE_C11ATOMICS */

/* The compiler-only barrier is needed only for the non-C11 atomic fallback
 * below: with C11 atomics the compiler itself handles the ordering at the
 * fence. It has exactly one user: the beginning of the memory fence, where
 * it keeps the compiler from moving memory accesses across the fence's
 * lowering. */
MDBX_MAYBE_UNUSED static inline void osal_compiler_barrier(void) {
#if defined(__clang__) || defined(__GNUC__)
  __asm__ __volatile__("" ::: "memory");
#elif defined(_MSC_VER)
  _ReadWriteBarrier();
#elif defined(__INTEL_COMPILER) /* LY: Intel Compiler may mimic GCC and MSC */
  __memory_barrier();
#elif defined(__SUNPRO_C) || defined(__sun) || defined(sun)
  __compiler_barrier();
#elif (defined(_HPUX_SOURCE) || defined(__hpux) || defined(__HP_aCC)) && (defined(HP_IA64) || defined(__ia64))
  _Asm_sched_fence(/* LY: no-arg meaning 'all expect ALU', e.g. 0x3D3D */);
#elif defined(_AIX) || defined(__ppc__) || defined(__powerpc__) || defined(__ppc64__) || defined(__powerpc64__)
  __fence();
#else
#error "Could not guess the kind of compiler, please report to us."
#endif
}

#ifdef MDBX_HAVE_C11ATOMICS
#define osal_memory_fence(order, write) atomic_thread_fence((write) ? mo_c11_store(order) : mo_c11_load(order))
#else /* MDBX_HAVE_C11ATOMICS */
/* Without C11 atomics nothing is known about the target memory model,
 * so a weakly-ordered CPU must be assumed and only the compiler/platform
 * primitives may lower the cost of the ordering. On the load side the fence
 * must be applied after the access, on the store side before it (see the
 * fallbacks of the atomic_load and atomic_store helpers below). */
#define osal_memory_fence(order, write)                                                                                \
  do {                                                                                                                 \
    osal_compiler_barrier();                                                                                           \
    if ((order) > mo_Relaxed) {                                                                                        \
      if (write)                                                                                                       \
        osal_fence_producer();                                                                                         \
      else                                                                                                             \
        osal_fence_consumer();                                                                                         \
    }                                                                                                                  \
  } while (0)
#endif /* MDBX_HAVE_C11ATOMICS */

/* The whole-word 64-bit macros must follow the same whole-width gate as the
 * atomic_load64()/atomic_store64() functions they replace below: the 32-bit
 * macros are width-safe always, so only the width of both sides gates the
 * 64-bit ones. */
#if defined(MDBX_HAVE_C11ATOMICS) && defined(__LCC__) && MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS
#define atomic_store32(p, value, order)                                                                                \
  ({                                                                                                                   \
    const uint32_t value_to_store = (value);                                                                           \
    atomic_store_explicit(MDBX_c11a_rw(uint32_t, p), value_to_store, mo_c11_store(order));                             \
    value_to_store;                                                                                                    \
  })
#define atomic_load32(p, order) atomic_load_explicit(MDBX_c11a_ro(uint32_t, p), mo_c11_load(order))
#define atomic_store64(p, value, order)                                                                                \
  ({                                                                                                                   \
    const uint64_t value_to_store = (value);                                                                           \
    atomic_store_explicit(MDBX_c11a_rw(uint64_t, p), value_to_store, mo_c11_store(order));                             \
    value_to_store;                                                                                                    \
  })
#define atomic_load64(p, order) atomic_load_explicit(MDBX_c11a_ro(uint64_t, p), mo_c11_load(order))
#endif /* LCC && C11 atomics && the whole-width gate */

#ifndef atomic_store32
MDBX_MAYBE_UNUSED static __always_inline uint32_t atomic_store32(volatile mdbx_atomic_uint32_t *p, const uint32_t value,
                                                                 enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_atomic_uint32_t) == 4);
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_store_explicit(MDBX_c11a_rw(uint32_t, p), value, mo_c11_store(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  osal_memory_fence(order, true);
  p->weak = value;
#endif /* MDBX_HAVE_C11ATOMICS */
  return value;
}
#endif /* atomic_store32 */

#ifndef atomic_load32
MDBX_MAYBE_UNUSED static __always_inline uint32_t atomic_load32(const volatile mdbx_atomic_uint32_t *p,
                                                                enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_atomic_uint32_t) == 4);
#ifdef MDBX_HAVE_C11ATOMICS
  return atomic_load_explicit(MDBX_c11a_ro(uint32_t, p), mo_c11_load(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  const uint32_t value = p->weak;
  osal_memory_fence(order, false);
  return value;
#endif /* MDBX_HAVE_C11ATOMICS */
}
#endif /* atomic_load32 */

MDBX_MAYBE_UNUSED static __always_inline mdbx_pid_t atomic_load_pid(const volatile mdbx_atomic_uint32_t *p,
                                                                    enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_pid_t) == sizeof(uint32_t));
  return (mdbx_pid_t)atomic_load32(p, order);
}

MDBX_MAYBE_UNUSED static __always_inline mdbx_pid_t atomic_store_pid(mdbx_atomic_uint32_t *p, const mdbx_pid_t value,
                                                                     enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_pid_t) == sizeof(uint32_t));
  return (mdbx_pid_t)atomic_store32(p, value, order);
}

/*------------------------------------------------------------------------------
 * safe read/write volatile 64-bit fields on 32-bit architectures. */

/* LY: for testing non-atomic 64-bit txnid on 32-bit arches.
 * #define xMDBX_TXNID_STEP (UINT32_MAX / 3) */
#ifndef xMDBX_TXNID_STEP
#if MDBX_64BIT_CAS
#define xMDBX_TXNID_STEP 1u
#else
#define xMDBX_TXNID_STEP 2u
#endif
#endif /* xMDBX_TXNID_STEP */

/* Unlike the width-gated whole-word legs of atomic_load64() (the lemma
 * `@anchor:atomic64-whole-width-gate`), this store stays whole-word on
 * every configuration: gating its C11 leg is an open owner decision on
 * the store side of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1087 -
 * the fields written here are advisory, fail-closed or re-validated by
 * their readers. Do not "symmetrize" blindly. */
#ifndef atomic_store64
MDBX_MAYBE_UNUSED static __always_inline uint64_t atomic_store64(volatile mdbx_atomic_uint64_t *p, const uint64_t value,
                                                                 enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_atomic_uint64_t) == 8);
#if __GNUC_PREREQ(11, 0)
  STATIC_ASSERT(__alignof__(mdbx_atomic_uint64_t) >= __alignof__(uint64_t));
#endif /* GNU C >= 11 */
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_store_explicit(MDBX_c11a_rw(uint64_t, p), value, mo_c11_store(order));
#elif MDBX_64BIT_ATOMIC
  osal_memory_fence(order, true);
  p->weak = value;
#else  /* !MDBX_64BIT_ATOMIC */
  osal_fence_producer();
  atomic_store32(&p->low, (uint32_t)value, mo_Relaxed);
  jitter4testing(true);
  atomic_store32(&p->high, (uint32_t)(value >> 32), order);
  jitter4testing(true);
#endif /* !MDBX_64BIT_ATOMIC */
  return value;
}
#endif /* atomic_store64 */

#ifndef atomic_load64
MDBX_MAYBE_UNUSED static
#if MDBX_64BIT_ATOMIC
    __always_inline
#endif /* MDBX_64BIT_ATOMIC */
        uint64_t atomic_load64(const volatile mdbx_atomic_uint64_t *p, enum mdbx_memory_order order) {
#if defined(MDBX_HAVE_C11ATOMICS) && MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS
  /* The whole-word C11 load is legal only when both sides of the word are
   * lock-free whole-width - here and in the writers. C11 atomics, or even a
   * lock-free `long long` (MDBX_64BIT_CAS), alone are not enough: at
   * MDBX_64BIT_ATOMIC 0 the safe64 writers publish by two half-word stores
   * (low relaxed, then high release) without holding any lock - the
   * ARMv7/thumb2 case, where MDBX_64BIT_CAS is 1 while MDBX_64BIT_ATOMIC is
   * 0, as with the lock-based llong of armv5/mips32/ppc32/sparcv8, where
   * MDBX_64BIT_CAS is 0 and the load's hidden llong lock is not held by the
   * half-writers. A single whole-word load could latch a cross-instant
   * "new high + old low" pair, pass SAFE64_INVALID_THRESHOLD with it and
   * hand out a torn txnid as a valid one - the inflated oldest would let GC
   * reuse the pages of a live reader (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1087).
   * The lemma `@anchor:atomic64-whole-width-gate`
   * (docs/engineering/libmdbx-invariants/lemma-atomic64-whole-width-gate.md) states the rule. */
  return atomic_load_explicit(MDBX_c11a_ro(uint64_t, p), mo_c11_load(order));
#elif !defined(MDBX_HAVE_C11ATOMICS) && MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS
  /* the same width rule without C11 atomics: the plain whole-word read is
   * legal only where the writers do not publish by halves (the lemma
   * `@anchor:atomic64-whole-width-gate` states the rule) */
  const uint64_t value = p->weak;
  osal_memory_fence(order, false);
  return value;
#else  /* the whole-word width is not guaranteed on both sides: the split-read ladder */
  uint64_t value = (uint64_t)atomic_load32(&p->high, order) << 32;
  jitter4testing(true);
  value |= atomic_load32(&p->low, (order == mo_Relaxed) ? mo_Relaxed : mo_AcquireRelease);
  jitter4testing(true);
  for (;;) {
    /* the consumer fence follows the first pair (the ladder's rule): it
     * orders that pair before the re-read and pairs with the writer's
     * release-store of the high half; ahead of the very first pair there is
     * nothing to order, so there is no fence */
    osal_fence_consumer();
    uint64_t again = (uint64_t)atomic_load32(&p->high, order) << 32;
    jitter4testing(true);
    again |= atomic_load32(&p->low, (order == mo_Relaxed) ? mo_Relaxed : mo_AcquireRelease);
    jitter4testing(true);
    if (likely(value == again))
      return value;
    value = again;
    atomic_yield();
  }
#endif /* the whole-width gate, otherwise the split-read ladder */
}
#endif /* atomic_load64 */

#if MDBX_64BIT_CAS
MDBX_MAYBE_UNUSED static __always_inline bool atomic_cas64(mdbx_atomic_uint64_t *p, uint64_t c, uint64_t v) {
#ifdef MDBX_HAVE_C11ATOMICS
  STATIC_ASSERT(sizeof(long long) >= sizeof(uint64_t));
  return atomic_compare_exchange_strong(MDBX_c11a_rw(uint64_t, p), &c, v);
#elif defined(__GNUC__) || defined(__clang__)
  return __sync_bool_compare_and_swap(&p->weak, c, v);
#elif defined(_MSC_VER)
  return c == (uint64_t)_InterlockedCompareExchange64((volatile __int64 *)&p->weak, v, c);
#elif defined(__APPLE__)
  return OSAtomicCompareAndSwap64Barrier(c, v, &p->weak);
#else
#error FIXME: Unsupported compiler
#endif
}
#endif /* MDBX_64BIT_CAS */

MDBX_MAYBE_UNUSED static __always_inline bool atomic_cas32(mdbx_atomic_uint32_t *p, uint32_t c, uint32_t v) {
#ifdef MDBX_HAVE_C11ATOMICS
  STATIC_ASSERT(sizeof(int) >= sizeof(uint32_t));
  return atomic_compare_exchange_strong(MDBX_c11a_rw(uint32_t, p), &c, v);
#elif defined(__GNUC__) || defined(__clang__)
  return __sync_bool_compare_and_swap(&p->weak, c, v);
#elif defined(_MSC_VER)
  STATIC_ASSERT(sizeof(volatile long) == sizeof(volatile uint32_t));
  return c == (uint32_t)_InterlockedCompareExchange((volatile long *)&p->weak, v, c);
#elif defined(__APPLE__)
  return OSAtomicCompareAndSwap32Barrier(c, v, &p->weak);
#else
#error FIXME: Unsupported compiler
#endif
}

MDBX_MAYBE_UNUSED static __always_inline uint32_t atomic_add32(mdbx_atomic_uint32_t *p, uint32_t v) {
#ifdef MDBX_HAVE_C11ATOMICS
  STATIC_ASSERT(sizeof(int) >= sizeof(uint32_t));
  return atomic_fetch_add(MDBX_c11a_rw(uint32_t, p), v);
#elif defined(__GNUC__) || defined(__clang__)
  return __sync_fetch_and_add(&p->weak, v);
#elif defined(_MSC_VER)
  STATIC_ASSERT(sizeof(volatile long) == sizeof(volatile uint32_t));
  return (uint32_t)_InterlockedExchangeAdd((volatile long *)&p->weak, v);
#elif defined(__APPLE__)
  return OSAtomicAdd32Barrier(v, &p->weak);
#else
#error FIXME: Unsupported compiler
#endif
}

#define atomic_sub32(p, v) atomic_add32(p, 0 - (v))

/* The atomic OR for whole-word 32-bit objects, returns the previous value.
 * Unlike the helpers above it takes a plain volatile pointer, for its user is
 * the plain uint32_t env->flags (the ENV_FATAL_ERROR bit, see the
 * env_set_fatal_error() helper in cogs.h); a union-backed user passes &x.weak.
 * Casting a plain object's pointer to the C11 _Atomic-qualified one is
 * formally UB, practically every compiler lowers the fetch-or to the same
 * lock-free RMW instruction as for an _Atomic-qualified object. */
MDBX_MAYBE_UNUSED static __always_inline uint32_t atomic_or32(volatile uint32_t *p, uint32_t v) {
#ifdef MDBX_HAVE_C11ATOMICS
  STATIC_ASSERT(sizeof(int) >= sizeof(uint32_t));
  return atomic_fetch_or((volatile _Atomic uint32_t *)p, v);
#elif defined(__GNUC__) || defined(__clang__)
  return __sync_fetch_and_or(p, v);
#elif defined(_MSC_VER)
  STATIC_ASSERT(sizeof(volatile long) == sizeof(volatile uint32_t));
  return (uint32_t)_InterlockedOr((volatile long *)p, v);
#elif defined(__APPLE__)
  return (uint32_t)OSAtomicOr32OrigBarrier(v, (volatile int32_t *)p);
#else
#error FIXME: Unsupported compiler
#endif
}

/* Word-size atomic helpers (mdbx_atomic_size_t): 32-bit RMW on 32-bit
 * platforms, 64-bit on 64-bit ones. Used by the probe-bus counters and the
 * shared clc slot length constraints. */
MDBX_MAYBE_UNUSED static __always_inline size_t atomic_store_size(volatile mdbx_atomic_size_t *p, const size_t value,
                                                                  enum mdbx_memory_order order) {
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_store_explicit(MDBX_c11a_rw(size_t, p), value, mo_c11_store(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  osal_memory_fence(order, true);
  p->weak = value;
#endif /* MDBX_HAVE_C11ATOMICS */
  return value;
}

MDBX_MAYBE_UNUSED static __always_inline size_t atomic_load_size(const volatile mdbx_atomic_size_t *p,
                                                                 enum mdbx_memory_order order) {
#ifdef MDBX_HAVE_C11ATOMICS
  return atomic_load_explicit(MDBX_c11a_ro(size_t, p), mo_c11_load(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  const size_t value = p->weak;
  osal_memory_fence(order, false);
  return value;
#endif /* MDBX_HAVE_C11ATOMICS */
}

/* Pointer-width atomic helpers (mdbx_atomic_uintptr_t), the mirrors of the
 * size variants above for the atomically accessed pointer fields - a memory
 * model may size pointers wider than size_t. */
MDBX_MAYBE_UNUSED static __always_inline uintptr_t atomic_store_uintptr(volatile mdbx_atomic_uintptr_t *p,
                                                                        const uintptr_t value,
                                                                        enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_atomic_uintptr_t) == sizeof(void *));
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_store_explicit(MDBX_c11a_rw(uintptr_t, p), value, mo_c11_store(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  osal_memory_fence(order, true);
  p->weak = value;
#endif /* MDBX_HAVE_C11ATOMICS */
  return value;
}

MDBX_MAYBE_UNUSED static __always_inline uintptr_t atomic_load_uintptr(const volatile mdbx_atomic_uintptr_t *p,
                                                                       enum mdbx_memory_order order) {
  STATIC_ASSERT(sizeof(mdbx_atomic_uintptr_t) == sizeof(void *));
#ifdef MDBX_HAVE_C11ATOMICS
  return atomic_load_explicit(MDBX_c11a_ro(uintptr_t, p), mo_c11_load(order));
#else  /* MDBX_HAVE_C11ATOMICS */
  const uintptr_t value = p->weak;
  osal_memory_fence(order, false);
  return value;
#endif /* MDBX_HAVE_C11ATOMICS */
}

MDBX_MAYBE_UNUSED static __always_inline bool atomic_cas_size(mdbx_atomic_size_t *p, size_t c, size_t v) {
#ifdef MDBX_HAVE_C11ATOMICS
  return atomic_compare_exchange_strong(MDBX_c11a_rw(size_t, p), &c, v);
#elif defined(__GNUC__) || defined(__clang__)
  return __sync_bool_compare_and_swap(&p->weak, c, v);
#elif defined(_MSC_VER)
#if MDBX_WORDBITS == 64
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint64_t));
  return c == (size_t)_InterlockedCompareExchange64((volatile __int64 *)&p->weak, (__int64)v, (__int64)c);
#else /* 32-bit */
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint32_t));
  return c == (size_t)_InterlockedCompareExchange((volatile long *)&p->weak, (long)v, (long)c);
#endif
#elif defined(__APPLE__)
#if MDBX_WORDBITS == 64
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint64_t));
  return OSAtomicCompareAndSwap64Barrier((int64_t)c, (int64_t)v, (volatile int64_t *)&p->weak);
#else /* 32-bit */
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint32_t));
  return OSAtomicCompareAndSwap32Barrier((int32_t)c, (int32_t)v, (volatile int32_t *)&p->weak);
#endif
#else
#error FIXME: Unsupported compiler
#endif
}

/* The order argument follows the load/store helpers above, but only the C11
 * leg honors it: there the relaxed order drops the seq_cst fence of the hot
 * counting RMWs (the probe-bus counters, §8.4). Outside C11 atomics there is
 * no relaxed RMW form - the __sync leg and the MSVC/Apple interlocked forms
 * keep the full barrier as before. */
MDBX_MAYBE_UNUSED static __always_inline size_t atomic_add_size(mdbx_atomic_size_t *p, size_t v,
                                                                enum mdbx_memory_order order) {
#ifdef MDBX_HAVE_C11ATOMICS
  return atomic_fetch_add_explicit(MDBX_c11a_rw(size_t, p), v, mo_c11_rmw(order));
#elif defined(__GNUC__) || defined(__clang__)
  /* __atomic_fetch_add() exists only where C11 atomics are available, and
   * __sync_fetch_and_add() has no relaxed form - this leg keeps the full
   * barrier; the relaxed order is honored on the C11 leg only (the MSVC and
   * Apple interlocked forms are full fences regardless). */
  (void)order;
  return __sync_fetch_and_add(&p->weak, v);
#elif defined(_MSC_VER)
  (void)order /* no relaxed interlocked form, a full fence regardless */;
#if MDBX_WORDBITS == 64
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint64_t));
  return (size_t)_InterlockedExchangeAdd64((volatile __int64 *)&p->weak, (__int64)v);
#else /* 32-bit */
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint32_t));
  return (size_t)_InterlockedExchangeAdd((volatile long *)&p->weak, (long)v);
#endif
#elif defined(__APPLE__)
  (void)order /* no relaxed interlocked form, a full fence regardless */;
#if MDBX_WORDBITS == 64
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint64_t));
  return (size_t)OSAtomicAdd64Barrier((int64_t)v, (volatile int64_t *)&p->weak);
#else /* 32-bit */
  STATIC_ASSERT(sizeof(size_t) == sizeof(uint32_t));
  return (size_t)OSAtomicAdd32Barrier((int32_t)v, (volatile int32_t *)&p->weak);
#endif
#else
#error FIXME: Unsupported compiler
#endif
}

MDBX_MAYBE_UNUSED static __always_inline uint64_t safe64_txnid_next(uint64_t txnid) {
  txnid += xMDBX_TXNID_STEP;
#if !MDBX_64BIT_CAS
  /* avoid overflow of low-part in safe64_reset() */
  txnid += (UINT32_MAX == (uint32_t)txnid);
#endif
  return txnid;
}

/* The checking reads of the safe64 words are opaque to the optimizer: a real
 * (__noinline) call pins the load at its program point, so the family's
 * stores can neither be reordered past it nor serve it from a register
 * sampled before them - a conforming compiler honors same-object coherence
 * for the inline forms, but the checking code must not depend on that honor.
 * Both inline forms misfired on the weakly-ordered Windows-ARM64 legs (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1257): the plain
 * volatile-view read (`p->weak`, a different union member than the stores'
 * atomic view) carried no model-level ordering relation to the family's
 * stores and was hoisted above the thread's own intervening safe64_reset()
 * store; the same-view atomic_load64() that replaced it (commit 004585c5)
 * still misfired on the win-cxx-v145-winlatest-arm64 cell, where the
 * /experimental:c11atomics codegen served the relaxed load with the value
 * from before the thread's own stores. No schedule can put a foreign real
 * txnid into the slot there (the lemma
 * `@anchor:reader-slot-txnid-writer-set`), so in both cases the checking
 * load itself was served stale, not the word's true content. The pinned
 * opaque read mis-served once more, on the same cell and the
 * ro-txn-corrupted-under-commit-gh0380 unit (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1334), with a value
 * that no writer of the slot produces and no conforming single-copy read
 * may serve: the torn hybrid 0x00000000_FFFFFFFF - the marker's low half
 * over the stale high half of the pre-marker real txnid - i.e. the reading
 * crossed a whole-word marker update at half-granularity. Pinning the
 * program point left the access's width to the toolchain, and that was the
 * remaining degree of freedom.
 *
 * A caller asserts the marker premise - the word must carry the marker
 * (>= SAFE64_INVALID_THRESHOLD) at the check, and the diagnostic below
 * presumes exactly that; a caller expecting a real value must not reuse
 * the helper as-is. The check keeps its full power against a genuine
 * violation while absorbing the mis-servings: a below-threshold reading is
 * re-read (with a yield) until it repeats or turns valid - both observed
 * mis-serving shapes are transient while the writers hold a still word; the
 * loop has no cap, it ends when the word repeats, turns valid, or the writers
 * stop changing it. So only a stable below-threshold reading is the word's
 * true content; that stable value alone is logged, and the caller's assert
 * fires on it exactly as before. The common in-premise case (the
 * first read is valid) stays the single load it was.
 *
 * The footprint: every call site is CHECK0-gated, so the zero footprint holds
 * at MDBX_CHECKING < 1 and the gated expressions are eliminated there, not
 * evaluated. ro_slot_clean()'s FINISHED-leg check moved from the always-on
 * ENSURE_OBJ - which evaluated its inline load at every level - to this
 * assert-level gate: the instrument is an out-of-line call and must not run
 * at the quietest levels.
 *
 * The theorem-premise checking reads of the family's words - the word must
 * carry the marker because of this thread's own stores - all go through this
 * instrument: the safe64_reset()/safe64_write() pairs, the prepare-only slot
 * check of txn_ro_start(), ro_slot_release()'s pre-release assert and
 * ro_slot_clean()'s FINISHED-leg check. The left-inline reads have
 * non-theorem premises - live concurrent state, not an own-store theorem -
 * kept as-is with the per-site reasons:
 *  - the cache entry's last_confirmed_txnid .weak reads and tASSERTs
 *    (api-get-cached.c): user-managed shared state written plainly on the
 *    owner's fast path and through the family on the contested path,
 *    fail-closed and re-validated by its readers - the reads must observe
 *    live updates, there is no own-store theorem to pin;
 *  - txn_ro_park()'s tid/txnid reads: the kick of the slot is a legitimate
 *    concurrent outcome the graceful mismatch refuses - the reads must
 *    observe the current state;
 *  - ro_slot_clean()'s non-parked equality pair (the atomic_load64() and the
 *    "our txnid, above the cached oldest" assert): a concurrent hsr-kick is a
 *    legitimate outcome, not an invariant violation - the read must observe
 *    the current state;
 *  - the parked-ouster kick-assert (mvcc-readers.c): the concurrent reader's
 *    own progress between the sample and the reset-compare is legitimate -
 *    and the #1257-class toolchain violation of same-thread coherence has
 *    already been seen once, so the instrument is one call away;
 *  - the ro_seize() admission assert (@anchor:ro-seize-publish-kick-admission):
 *    the concurrent kick's marker is the admitted state it observes - and the
 *    #1257-class toolchain violation of same-thread coherence has already been
 *    seen once, so the instrument is one call away;
 *  - the tid-word .weak asserts (ro_slot_checkpid/ro_slot_alloc/ro_seize):
 *    same-thread identity values from the bind/park stores; the concurrent
 *    tid legs (parked-ouster, hsr-dead) require the PARKED state or a dead
 *    pid - excluded by the assert's own admitted-state leg and the pid sample;
 *  - the cached_oldest_txnid.weak reads (mvcc_snapshot_oldest_rw/
 *    mvcc_kick_laggards/ro_slot_clean): the writers' concurrently-advancing
 *    advisory cache, protocol-monotone - the asserts validate protocol
 *    monotonicity and live-state relations;
 *  - mdbx_thread_unregister()'s eASSERT (api-extra.c): the eASSERT proves the
 *    premise inapplicable - the word may legitimately carry a real txnid - but
 *    does not shield against the misfire (it evaluates before the functional
 *    BUSY check next to it, at CHECKING >= 1). */
/* @anchor: safe64-checking-read-opaque */
MDBX_MAYBE_UNUSED static __noinline uint64_t safe64_checking_load(const mdbx_atomic_uint64_t *p) {
  uint64_t snap = atomic_load64(p, mo_Relaxed);
  while (unlikely(snap < SAFE64_INVALID_THRESHOLD)) {
    /* the stability filter: the mis-served readings (a stale whole value or
     * a torn hybrid) are transient while the writers hold a still word - the
     * concurrent writers leave the marker only, and the owner cannot publish
     * concurrently with itself. The loop has no cap, on purpose: it ends when
     * the word repeats, turns valid, or the writers stop changing it, and a
     * cap's surrender would fire the old misfire with a log indistinguishable
     * from a genuine violation. */
    atomic_yield();
    const uint64_t again = atomic_load64(p, mo_Relaxed);
    if (likely(again != snap)) {
      snap = again;
      continue;
    }
    ERROR("safe64-checking: the word at %p carries %" PRIaTXN " below the invalid-threshold",
          __Wpedantic_format_voidptr(p), snap);
    break;
  }
  return snap;
}

/* Atomically make target value >= SAFE64_INVALID_THRESHOLD */
MDBX_MAYBE_UNUSED static __always_inline void safe64_reset(mdbx_atomic_uint64_t *p, bool single_writer) {
  if (single_writer) {
#if MDBX_64BIT_ATOMIC
    atomic_store64(p, UINT64_MAX, mo_AcquireRelease);
#else
    atomic_store32(&p->high, UINT32_MAX, mo_AcquireRelease);
#endif /* MDBX_64BIT_ATOMIC */
  } else {
#if MDBX_64BIT_CAS && MDBX_64BIT_ATOMIC
    /* atomically make value >= SAFE64_INVALID_THRESHOLD by 64-bit operation */
    atomic_store64(p, UINT64_MAX, mo_AcquireRelease);
#elif MDBX_64BIT_CAS
    /* atomically make value >= SAFE64_INVALID_THRESHOLD by 32-bit operation */
    atomic_store32(&p->high, UINT32_MAX, mo_AcquireRelease);
#else
    /* it is safe to increment low-part to avoid ABA, since xMDBX_TXNID_STEP > 1
     * and overflow was preserved in safe64_txnid_next() */
    STATIC_ASSERT(xMDBX_TXNID_STEP > 1);
    atomic_add32(&p->low, 1) /* avoid ABA in safe64_reset_compare() */;
    atomic_store32(&p->high, UINT32_MAX, mo_AcquireRelease);
    atomic_add32(&p->low, 1) /* avoid ABA in safe64_reset_compare() */;
#endif /* MDBX_64BIT_CAS && MDBX_64BIT_ATOMIC */
  }
  /* the checking read is opaque - see safe64_checking_load() and its
   * `@anchor:safe64-checking-read-opaque` */
  ASSERT(safe64_checking_load(p) >= SAFE64_INVALID_THRESHOLD);
  jitter4testing(true);
}

MDBX_MAYBE_UNUSED static __always_inline bool safe64_reset_compare(mdbx_atomic_uint64_t *p, uint64_t compare) {
  /* LY: This function is used to reset `txnid` from hsr-handler in case
   *     the asynchronously cancellation of read transaction. Therefore,
   *     there may be a collision between the cleanup performed here and
   *     asynchronous termination and restarting of the read transaction
   *     in another process/thread. In general we MUST NOT reset the `txnid`
   *     if a new transaction was started (i.e. if `txnid` was changed). */
#if MDBX_64BIT_CAS
  bool rc = atomic_cas64(p, compare, UINT64_MAX);
#else
  /* LY: There is no gold ratio here since shared mutex is too costly,
   *     in such way we must acquire/release it for every update of txnid,
   *     i.e. twice for each read transaction). */
  bool rc = false;
  if (likely(atomic_load32(&p->low, mo_AcquireRelease) == (uint32_t)compare &&
             atomic_cas32(&p->high, (uint32_t)(compare >> 32), UINT32_MAX))) {
    if (unlikely(atomic_load32(&p->low, mo_AcquireRelease) != (uint32_t)compare))
      atomic_cas32(&p->high, UINT32_MAX, (uint32_t)(compare >> 32));
    else
      rc = true;
  }
#endif /* MDBX_64BIT_CAS */
  jitter4testing(true);
  return rc;
}

MDBX_MAYBE_UNUSED static __always_inline void safe64_write(mdbx_atomic_uint64_t *p, const uint64_t v) {
  /* The checking read of this word is opaque - see safe64_checking_load() and
   * its `@anchor:safe64-checking-read-opaque`: the premise holds in every
   * schedule (the lemma `@anchor:reader-slot-txnid-writer-set` holds the
   * word's writer-set and the publishing thread owns the slot), while the
   * checking read itself misfired thrice on the weakly-ordered Windows-ARM64
   * legs, in the ro_seize() publish-retry schedule (src/txn-ro.c) - as the
   * plain volatile-view read, then as the same-view atomic_load64() under
   * the /experimental:c11atomics codegen (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1257, the
   * win-cxx-v145-winlatest-arm64 cell), and after the opaque pinning as the
   * torn hybrid that the helper's stability re-read absorbs (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1334). On the
   * whole-width legs the relaxed load costs the same single read as the
   * plain one (the split-read legs take the half-load stability ladder
   * instead), and this CHECK0-gated site keeps the zero footprint at
   * MDBX_CHECKING < 1 (every call site of the helper is gated likewise,
   * see the footprint note there). */
  ASSERT(safe64_checking_load(p) >= SAFE64_INVALID_THRESHOLD);
#if MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS
  atomic_store64(p, v, mo_AcquireRelease);
#else  /* MDBX_64BIT_ATOMIC */
  osal_fence_producer();
  /* update low-part but still value >= SAFE64_INVALID_THRESHOLD */
  atomic_store32(&p->low, (uint32_t)v, mo_Relaxed);
  ASSERT(safe64_checking_load(p) >= SAFE64_INVALID_THRESHOLD);
  jitter4testing(true);
  ASSERT(safe64_checking_load(p) >= SAFE64_INVALID_THRESHOLD);
  /* update high-part from SAFE64_INVALID_THRESHOLD to actual value */
  atomic_store32(&p->high, (uint32_t)(v >> 32), mo_AcquireRelease);
#endif /* MDBX_64BIT_ATOMIC */

  if (CHECKS0_ENABLED() && /* In the non-ancient versions, this is became a dangerous extra check, as there are
                              scenarios of contention parallel updates */
      0) {
    uint64_t snap = atomic_load64(p, mo_AcquireRelease);
    ASSERT(snap == v || snap >= SAFE64_INVALID_THRESHOLD);
  }
  jitter4testing(true);
}

MDBX_MAYBE_UNUSED static __always_inline uint64_t safe64_read(const mdbx_atomic_uint64_t *p) {
  jitter4testing(true);
  uint64_t v = atomic_load64(p, mo_AcquireRelease);
  while (!MDBX_64BIT_ATOMIC && unlikely(v != p->weak)) {
    atomic_yield();
    v = atomic_load64(p, mo_AcquireRelease);
  }
  return v;
}

/* The valid-pointer form of the threshold check: a single word-width load
 * (the high half only on the 32-bit legs), unlike a plain split read of the
 * whole value. Used for the parked/liveness thresholds of the reader slots,
 * next to the safe64_read() of the same words. */
MDBX_MAYBE_UNUSED static __always_inline bool safe64_is_valid_ptr(const mdbx_atomic_uint64_t *p) {
#if MDBX_64BIT_ATOMIC
  return atomic_load64(p, mo_AcquireRelease) < SAFE64_INVALID_THRESHOLD;
#else
  return atomic_load32(&p->high, mo_AcquireRelease) != UINT32_MAX;
#endif /* MDBX_64BIT_ATOMIC */
}

#endif /* !__cplusplus */
