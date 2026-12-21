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

#if defined(__cplusplus)
#define MDBX_HAVE_C11ATOMICS
#include <atomic>
#if defined(__CODEGEARC__)
/* Embarcadero: Clang falls back to a broken Dinkumware <stdatomic.h>/<cstdatomic>
 * when pulled into a C++ TU (undeclared _Atomic_flag_t/_Bool/memory_order/_Uint1_t).
 * The bare (non-std::) C11 atomic_* names are never used from C++ in this codebase
 * (only under "#ifndef __cplusplus" below), so skip the include; std::atomic suffices. */
#elif !defined(__STDC_NO_ATOMICS__)
#if defined(__cpp_lib_stdatomic_h)
#include <stdatomic.h>
#elif __has_include(<cstdatomic>)
#include <cstdatomic>
#endif
#endif /* ! __STDC_NO_ATOMICS__*/

#else /* __cplusplus */

#if defined(__CODEGEARC__)
/* Embarcadero Clang falls back to Dinkumware stdatomic.h on x86.
 * Fix incompatible atomic_* expansions for volatile _Atomic objects:
 * Dinkumware macros do (pobj)->_Atom which breaks on scalar _Atomic.
 * Use Clang __c11_atomic_* builtins directly instead.
 * Provide missing fence and memory-order macros for C mode. */
#undef atomic_is_lock_free
#define atomic_is_lock_free(obj) __c11_atomic_is_lock_free(sizeof(*(obj)))
#undef atomic_store_explicit
#define atomic_store_explicit(obj, val, ord) __c11_atomic_store((obj), (val), (ord))
#undef atomic_load_explicit
#define atomic_load_explicit(obj, ord) __c11_atomic_load((obj), (ord))
#undef atomic_compare_exchange_strong
#define atomic_compare_exchange_strong(obj, exp, val)                                                                  \
  __c11_atomic_compare_exchange_strong((obj), (exp), (val), __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
#undef atomic_fetch_add
#define atomic_fetch_add(obj, val) __c11_atomic_fetch_add((obj), (val), __ATOMIC_SEQ_CST)
#undef atomic_thread_fence
#define atomic_thread_fence(ord) __c11_atomic_thread_fence(ord)
#ifndef memory_order_relaxed
#define memory_order_relaxed __ATOMIC_RELAXED
#define memory_order_acquire __ATOMIC_ACQUIRE
#define memory_order_release __ATOMIC_RELEASE
#define memory_order_seq_cst __ATOMIC_SEQ_CST
#endif
#define MDBX_HAVE_C11ATOMICS
/* #endif __CODEGEARC__ */

#elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L || __has_extension(c_atomic)) &&                       \
    !defined(__STDC_NO_ATOMICS__) &&                                                                                   \
    (__GNUC_PREREQ(4, 9) || __CLANG_PREREQ(3, 8) || !(defined(__GNUC__) || defined(__clang__)))
#include <stdatomic.h>
#define MDBX_HAVE_C11ATOMICS
/* endif C11 atomics */

#elif defined(__GNUC__) || defined(__clang__)
#elif defined(_MSC_VER)
#pragma warning(disable : 4163) /* 'xyz': not available as an intrinsic */
#pragma warning(disable : 4133) /* 'function': incompatible types - from                                               \
                                   'size_t' to 'LONGLONG' */
#pragma warning(disable : 4244) /* 'return': conversion from 'LONGLONG' to                                             \
                                   'std::size_t', possible loss of data */
#pragma warning(disable : 4267) /* 'function': conversion from 'size_t' to                                             \
                                   'long', possible loss of data */
#pragma intrinsic(_InterlockedExchangeAdd, _InterlockedCompareExchange)
#pragma intrinsic(_InterlockedExchangeAdd64, _InterlockedCompareExchange64)
/* #endif _MSC_VER */

#elif defined(__APPLE__)
#include <libkern/OSAtomic.h>
/* #endif __APPLE__ */

#else
#error FIXME atomic-ops
#endif

#endif /* !__cplusplus */

typedef enum mdbx_memory_order {
  mo_Relaxed,
  mo_AcquireRelease
  /* , mo_SequentialConsistency */
} mdbx_memory_order_t;

typedef union {
  volatile uint32_t weak;
#if defined(__cplusplus)
  std::atomic<uint32_t> c11a;
#elif defined(MDBX_HAVE_C11ATOMICS)
  volatile _Atomic uint32_t c11a;
#endif /* MDBX_HAVE_C11ATOMICS */
} mdbx_atomic_uint32_t;

typedef union {
  MDBX_ALIGNAS(8) volatile uint64_t weak;
#if defined(__cplusplus)
  std::atomic<uint64_t> c11a;
#else
#if defined(MDBX_HAVE_C11ATOMICS)
  volatile _Atomic uint64_t c11a;
#endif                                    /* MDBX_HAVE_C11ATOMICS */
#if !MDBX_64BIT_CAS || !MDBX_64BIT_ATOMIC /* || MDBX_WORDBITS < 64 */
  __anonymous_struct_extension__ struct {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    mdbx_atomic_uint32_t low, high;
#elif __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    mdbx_atomic_uint32_t high, low;
#else
#error "FIXME: Unsupported byte order"
#endif /* __BYTE_ORDER__ */
  };
#endif /* !MDBX_64BIT_CAS || !MDBX_64BIT_ATOMIC */
#endif /* __cplusplus */
} mdbx_atomic_uint64_t;

/* Word-size atomic, i.e. 32-bit on 32-bit platforms and 64-bit on 64-bit ones.
 * Derived from size_t so it naturally follows the address-space width: the
 * probe-bus counters and the shared clc slot length constraints only need to
 * track values bounded by the address space / DB geometry, and avoiding a
 * 64-bit RMW on 32-bit platforms keeps the access cheap. */
typedef union {
  volatile size_t weak;
#if defined(__cplusplus)
  std::atomic<size_t> c11a;
#elif defined(MDBX_HAVE_C11ATOMICS)
  volatile _Atomic size_t c11a;
#endif /* MDBX_HAVE_C11ATOMICS */
} mdbx_atomic_size_t;

/* Pointer-width atomic, holds a pointer as uintptr_t rather than size_t: a
 * memory model may size pointers wider than size_t, so the atomically
 * accessed pointer fields - the search-method pointers of the shared clc
 * slots - use this variant. */
typedef union {
  volatile uintptr_t weak;
#if defined(__cplusplus)
  std::atomic<uintptr_t> c11a;
#elif defined(MDBX_HAVE_C11ATOMICS)
  volatile _Atomic uintptr_t c11a;
#endif /* MDBX_HAVE_C11ATOMICS */
} mdbx_atomic_uintptr_t;

#ifdef MDBX_HAVE_C11ATOMICS

/* Crutches for C11 atomic compiler's bugs */
#if defined(__e2k__) && defined(__LCC__) && __LCC__ < /* FIXME */ 127
#define MDBX_c11a_ro(type, ptr) (&(ptr)->weak)
#define MDBX_c11a_rw(type, ptr) (&(ptr)->weak)
#elif defined(__CODEGEARC__)
/* Embarcadero Clang: cast to _Atomic(type)* so __c11_atomic_* builtins accept the pointer. */
#define MDBX_c11a_ro(type, ptr) ((volatile _Atomic(type) *)&(ptr)->c11a)
#define MDBX_c11a_rw(type, ptr) ((volatile _Atomic(type) *)&(ptr)->c11a)
#elif defined(__clang__) && __clang__ < 8
#define MDBX_c11a_ro(type, ptr) ((volatile _Atomic(type) *)&(ptr)->c11a)
#define MDBX_c11a_rw(type, ptr) (&(ptr)->c11a)
#else
#define MDBX_c11a_ro(type, ptr) (&(ptr)->c11a)
#define MDBX_c11a_rw(type, ptr) (&(ptr)->c11a)
#endif /* Crutches for C11 atomic compiler's bugs */

#define mo_c11_store(fence)                                                                                            \
  (((fence) == mo_Relaxed)          ? memory_order_relaxed                                                             \
   : ((fence) == mo_AcquireRelease) ? memory_order_release                                                             \
                                    : memory_order_seq_cst)
#define mo_c11_load(fence)                                                                                             \
  (((fence) == mo_Relaxed)          ? memory_order_relaxed                                                             \
   : ((fence) == mo_AcquireRelease) ? memory_order_acquire                                                             \
                                    : memory_order_seq_cst)
#define mo_c11_rmw(fence)                                                                                              \
  (((fence) == mo_Relaxed)          ? memory_order_relaxed                                                             \
   : ((fence) == mo_AcquireRelease) ? memory_order_acq_rel                                                             \
                                    : memory_order_seq_cst)

#endif /* MDBX_HAVE_C11ATOMICS */

#define SAFE64_INVALID_THRESHOLD UINT64_C(0xffffFFFF00000000)
