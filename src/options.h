/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

/*******************************************************************************
 *******************************************************************************
 *
 * BUILD TIME
 *
 *         ####   #####    #####     #     ####   #    #   ####
 *        #    #  #    #     #       #    #    #  ##   #  #
 *        #    #  #    #     #       #    #    #  # #  #   ####
 *        #    #  #####      #       #    #    #  #  # #       #
 *        #    #  #          #       #    #    #  #   ##  #    #
 *         ####   #          #       #     ####   #    #   ####
 *
 *
 */

#pragma once

#include "essentials.h"

/** \defgroup build_option Build options
 * The libmdbx build options.
 @{ */

/** Using fcntl(F_FULLFSYNC) with 5-10 times slowdown */
#define MDBX_OSX_WANNA_DURABILITY 0
/** Using fsync() with chance of data lost on power failure */
#define MDBX_OSX_WANNA_SPEED 1

#ifndef MDBX_APPLE_SPEED_INSTEADOF_DURABILITY
/** Choices \ref MDBX_OSX_WANNA_DURABILITY or \ref MDBX_OSX_WANNA_SPEED
 * for OSX & iOS */
#define MDBX_APPLE_SPEED_INSTEADOF_DURABILITY MDBX_OSX_WANNA_DURABILITY
#endif /* MDBX_APPLE_SPEED_INSTEADOF_DURABILITY */

/** Controls checking PID against reuse DB environment after the fork() */
#ifndef MDBX_ENV_CHECKPID
#if defined(MADV_DONTFORK) || IS_WINDOWS
/* PID check could be omitted:
 *  - on Linux when madvise(MADV_DONTFORK) is available, i.e. after the fork()
 *    mapped pages will not be available for child process.
 *  - in Windows where fork() not available. */
#define MDBX_ENV_CHECKPID 0
#else
#define MDBX_ENV_CHECKPID 1
#endif
#define MDBX_ENV_CHECKPID_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_ENV_CHECKPID)
#elif !(MDBX_ENV_CHECKPID == 0 || MDBX_ENV_CHECKPID == 1)
#error MDBX_ENV_CHECKPID must be defined as 0 or 1
#else
#define MDBX_ENV_CHECKPID_CONFIG MDBX_STRINGIFY(MDBX_ENV_CHECKPID)
#endif /* MDBX_ENV_CHECKPID */

/** The target architecture provides the TSO (Total Store Ordering) memory model: x86 and SPARC do,
 * most others (arm64, riscv, ppc, mips) are weaker. Today this option no longer affects the engine's
 * code paths: since the stepped write of the meta (issues
 * https://github.com/Mithril-mine/libmdbx-devel/issues/710 and
 * https://github.com/Mithril-mine/libmdbx/issues/380) the commit discipline is the same on every
 * architecture, and the option remains only as the build-info report item of `mdbx_build.options`.
 * Its removal is the owner's decision.
 */
#ifndef MDBX_ARCH_TSO
#if defined(__ia32__) || defined(__amd64__) || defined(__sparc__) || defined(__sparc64__)
/* x86, x86-64 and SPARC (32/64) provide the TSO memory model */
#define MDBX_ARCH_TSO 1
#else
#define MDBX_ARCH_TSO 0
#endif
/** The build-info report item of the MDBX_ARCH_TSO option: "AUTO=N" when resolved
 * by the autodetection, "N" when set explicitly by the user. */
#define MDBX_ARCH_TSO_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_ARCH_TSO)
#elif !(MDBX_ARCH_TSO == 0 || MDBX_ARCH_TSO == 1)
#error MDBX_ARCH_TSO must be defined as 0 or 1
#else
#define MDBX_ARCH_TSO_CONFIG MDBX_STRINGIFY(MDBX_ARCH_TSO)
#endif /* MDBX_ARCH_TSO */

/** Controls checking transaction owner thread against misuse transactions from
 * other threads. */
#ifndef MDBX_TXN_CHECKOWNER
#define MDBX_TXN_CHECKOWNER 1
#define MDBX_TXN_CHECKOWNER_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_TXN_CHECKOWNER)
#elif !(MDBX_TXN_CHECKOWNER == 0 || MDBX_TXN_CHECKOWNER == 1)
#error MDBX_TXN_CHECKOWNER must be defined as 0 or 1
#else
#define MDBX_TXN_CHECKOWNER_CONFIG MDBX_STRINGIFY(MDBX_TXN_CHECKOWNER)
#endif /* MDBX_TXN_CHECKOWNER */

/** Does a system have battery-backed Real-Time Clock or just a fake. */
#ifndef MDBX_TRUST_RTC
#if defined(__linux__) || defined(__gnu_linux__) || defined(__NetBSD__) || defined(__OpenBSD__)
#define MDBX_TRUST_RTC 0 /* a lot of embedded systems have a fake RTC */
#else
#define MDBX_TRUST_RTC 1
#endif
#define MDBX_TRUST_RTC_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_TRUST_RTC)
#elif !(MDBX_TRUST_RTC == 0 || MDBX_TRUST_RTC == 1)
#error MDBX_TRUST_RTC must be defined as 0 or 1
#else
#define MDBX_TRUST_RTC_CONFIG MDBX_STRINGIFY(MDBX_TRUST_RTC)
#endif /* MDBX_TRUST_RTC */

/** Controls profiling of GC search and updates. */
#ifndef MDBX_ENABLE_PROFGC
#define MDBX_ENABLE_PROFGC 0
#elif !(MDBX_ENABLE_PROFGC == 0 || MDBX_ENABLE_PROFGC == 1)
#error MDBX_ENABLE_PROFGC must be defined as 0 or 1
#endif /* MDBX_ENABLE_PROFGC */

/** Controls the collection of statistics on pages modification operations. */
#ifndef MDBX_ENABLE_PGOP_STAT
#define MDBX_ENABLE_PGOP_STAT 1
#elif !(MDBX_ENABLE_PGOP_STAT == 0 || MDBX_ENABLE_PGOP_STAT == 1)
#error MDBX_ENABLE_PGOP_STAT must be defined as 0 or 1
#endif /* MDBX_ENABLE_PGOP_STAT */

/** Controls the collection of statistics on pages access operations for each transaction. */
#ifndef MDBX_ENABLE_PGET_STAT
#define MDBX_ENABLE_PGET_STAT 1
#elif !(MDBX_ENABLE_PGET_STAT == 0 || MDBX_ENABLE_PGET_STAT == 1)
#error MDBX_ENABLE_PGET_STAT must be defined as 0 or 1
#endif /* MDBX_ENABLE_PGET_STAT */

/** Controls using Unix' mincore() to determine whether DB-pages
 * are resident in memory. */
#ifndef MDBX_USE_MINCORE
#if defined(MINCORE_INCORE) || !IS_WINDOWS
#define MDBX_USE_MINCORE 1
#else
#define MDBX_USE_MINCORE 0
#endif
#define MDBX_USE_MINCORE_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_USE_MINCORE)
#elif !(MDBX_USE_MINCORE == 0 || MDBX_USE_MINCORE == 1)
#error MDBX_USE_MINCORE must be defined as 0 or 1
#endif /* MDBX_USE_MINCORE */

/** Enables chunking long list of retired pages during huge transactions commit
 * to avoid use sequences of pages. */
#ifndef MDBX_ENABLE_BIGFOOT
#define MDBX_ENABLE_BIGFOOT 1
#elif !(MDBX_ENABLE_BIGFOOT == 0 || MDBX_ENABLE_BIGFOOT == 1)
#error MDBX_ENABLE_BIGFOOT must be defined as 0 or 1
#endif /* MDBX_ENABLE_BIGFOOT */

/** Commits the metas of a writable non-WRITEMAP environment through a read-write alias of the
 * meta-pages region: an extra mapping of the same file's first NUM_METAS pages, through which
 * the commit makes its direct ordered stores (the L6 protocol of `meta_update_begin/-end`),
 * with one idempotent `pwrite()` carrying only the durability. This saves one buffered
 * `pwrite()` of a meta page against the option-off two-write draft-then-commit protocol (a
 * write-through one on the Windows exclusive fastpath); the synchronous durability step (the
 * dsync identity write or the fdatasync tail) stays in both transports. The price: the process
 * then holds a WRITABLE view of the metas outside the main mapping, so the wild-write
 * protection is lost - a stray store through a stale decoded pointer damages the metas (the
 * guarded span of \ref MDBX_META_RW_GUARD traps only writes beyond the alias view, not
 * through it); a failed reattach of the alias around a remap/resize (or a failed re-placement
 * after the main mapping's move) retires the alias with an ERROR logged - the environment
 * degrades to the two-write `pwrite()` transport and keeps working - and an alias the system
 * placed may cap further mapsize raises with a repeatable MDBX_UNABLE_EXTEND_MAPSIZE. On by
 * default, i.e. the alias transport is the default behavior and the option-off build runs the
 * master's temporary two-write `pwrite()` protocol; see the `meta-rw-alias` lemma of
 * docs/engineering/libmdbx-invariants/verification-catalog.md. */
#ifndef MDBX_META_RW_ALIAS
#define MDBX_META_RW_ALIAS 1
#elif !(MDBX_META_RW_ALIAS == 0 || MDBX_META_RW_ALIAS == 1)
#error MDBX_META_RW_ALIAS must be defined as 0 or 1
#endif /* MDBX_META_RW_ALIAS */

/** Places the read-write alias of the meta pages (the commit without MDBX_WRITEMAP) inside a
 * guarded span `[guard | view | guard]` of inaccessible pages, to trap a stray write beyond the
 * alias view or a use of a stale decoded pointer. A debugging aid, on by default: the span
 * reserves extra address space around every such environment's alias, which exists only under
 * \ref MDBX_META_RW_ALIAS (without it the option has nothing to guard and is pinned off). */
#ifndef MDBX_META_RW_GUARD
#define MDBX_META_RW_GUARD 1
#elif !(MDBX_META_RW_GUARD == 0 || MDBX_META_RW_GUARD == 1)
#error MDBX_META_RW_GUARD must be defined as 0 or 1
#endif /* MDBX_META_RW_GUARD */

/*> dist-cutoff-begin */
/** Gates the testing API (tests/api.{h,c}, the mdbx_tst_* extensions):
 * defaults to on for the development builds; the CMake config provides
 * the exact value and the amalgamated sources strip this default, so the
 * testing API is never present in the distributed code. */
#ifndef MDBX_ENABLE_TESTS
#define MDBX_ENABLE_TESTS 1
#endif /* MDBX_ENABLE_TESTS */
/*< dist-cutoff-end */

/** Disable some checks to reduce an overhead and detection probability of
 * database corruption to a values closer to the LMDB. */
#ifndef MDBX_DISABLE_VALIDATION
#define MDBX_DISABLE_VALIDATION 0
#elif !(MDBX_DISABLE_VALIDATION == 0 || MDBX_DISABLE_VALIDATION == 1)
#error MDBX_DISABLE_VALIDATION must be defined as 0 or 1
#endif /* MDBX_DISABLE_VALIDATION */

/** Controls pre-allocation of page number lists (PNL) for the radix sort. */
#ifndef MDBX_PNL_PREALLOC_FOR_RADIXSORT
#define MDBX_PNL_PREALLOC_FOR_RADIXSORT 1
#elif !(MDBX_PNL_PREALLOC_FOR_RADIXSORT == 0 || MDBX_PNL_PREALLOC_FOR_RADIXSORT == 1)
#error MDBX_PNL_PREALLOC_FOR_RADIXSORT must be defined as 0 or 1
#endif /* MDBX_PNL_PREALLOC_FOR_RADIXSORT */

/** Controls pre-allocation of dirty page lists (DPL) for the radix sort. */
#ifndef MDBX_DPL_PREALLOC_FOR_RADIXSORT
#define MDBX_DPL_PREALLOC_FOR_RADIXSORT 1
#elif !(MDBX_DPL_PREALLOC_FOR_RADIXSORT == 0 || MDBX_DPL_PREALLOC_FOR_RADIXSORT == 1)
#error MDBX_DPL_PREALLOC_FOR_RADIXSORT must be defined as 0 or 1
#endif /* MDBX_DPL_PREALLOC_FOR_RADIXSORT */

/** Controls pre-allocation of dirty multi-page lists (DML) for the radix sort. */
#ifndef MDBX_DML_PREALLOC_FOR_RADIXSORT
#define MDBX_DML_PREALLOC_FOR_RADIXSORT 1
#elif !(MDBX_DML_PREALLOC_FOR_RADIXSORT == 0 || MDBX_DML_PREALLOC_FOR_RADIXSORT == 1)
#error MDBX_DML_PREALLOC_FOR_RADIXSORT must be defined as 0 or 1
#endif /* MDBX_DML_PREALLOC_FOR_RADIXSORT */

/** Controls the DPL-cache size in pages; the reasonable default depends
 * on the target architecture. */
#ifndef MDBX_DPL_CACHE_NPAGES
#if MDBX_WORDBITS >= 64
#define MDBX_DPL_CACHE_NPAGES 1
#else
#define MDBX_DPL_CACHE_NPAGES 0
#endif
#elif !(MDBX_DPL_CACHE_NPAGES == 0 || MDBX_DPL_CACHE_NPAGES == 1)
#error MDBX_DPL_CACHE_NPAGES must be defined as 0 or 1
#endif /* MDBX_DPL_CACHE_NPAGES */

/** Controls dirty pages tracking, spilling and persisting in `MDBX_WRITEMAP`.
 *
 * \details In other words, disables in-memory database updating with consequent
 * flush-to-disk/msync syscall.
 *
 * 0/OFF = Don't track dirty pages at all, don't spill ones, and use msync() to
 * persist data. This is by-default on Linux and other systems where kernel
 * provides properly LRU tracking and effective flushing on-demand.
 *
 * 1/ON = Tracking of dirty pages but with LRU labels for spilling and explicit
 * persist ones by write(). This may be reasonable for goofy systems (Windows)
 * which low performance of msync() and/or zany LRU tracking. */
#ifndef MDBX_AVOID_MSYNC
#if IS_WINDOWS
#define MDBX_AVOID_MSYNC 1
#else
#define MDBX_AVOID_MSYNC 0
#endif
#elif !(MDBX_AVOID_MSYNC == 0 || MDBX_AVOID_MSYNC == 1)
#error MDBX_AVOID_MSYNC must be defined as 0 or 1
#endif /* MDBX_AVOID_MSYNC */

/** Controls whether `MDBX_EXCLUSIVE` on Windows keeps the normal (fast) durable
 * i/o path: the data-file handles are opened shareable and exclusivity is
 * enforced by constant byte-range locks (meta region via `fd4meta`, body via
 * `fd4data`) held for the whole env lifetime, plus the unshareable lock-file.
 *
 * 0/OFF = Historical behavior: the data file is opened with ShareMode == 0 and
 * the overlapped write-through / dsync handles are not opened at all, so an
 * exclusive durable env commits through lazy writes + the per-commit flush
 * (the granular osal_fsync(); its historical FlushFileBuffers() shape was ~2x
 * slower, see https://github.com/Mithril-mine/libmdbx-devel/issues/179).
 *
 * 1/ON = The exclusive env uses the very same i/o path as a non-exclusive one.
 * Ignored on non-Windows platforms (POSIX exclusive never switched the path)
 * and under Wine (incomplete LockFileEx emulation falls back to ShareMode=0). */
#ifndef MDBX_ENABLE_EXCLUSIVE_FASTPATH
#if IS_WINDOWS
#define MDBX_ENABLE_EXCLUSIVE_FASTPATH 1
#else
#define MDBX_ENABLE_EXCLUSIVE_FASTPATH 0
#endif
#elif !(MDBX_ENABLE_EXCLUSIVE_FASTPATH == 0 || MDBX_ENABLE_EXCLUSIVE_FASTPATH == 1)
#error MDBX_ENABLE_EXCLUSIVE_FASTPATH must be defined as 0 or 1
#endif /* MDBX_ENABLE_EXCLUSIVE_FASTPATH */

/** Controls a supporting sparse sets of DBI-handles to reduce transaction startup and processing overhead. */
#ifndef MDBX_ENABLE_DBI_SPARSE
#define MDBX_ENABLE_DBI_SPARSE 1
#elif !(MDBX_ENABLE_DBI_SPARSE == 0 || MDBX_ENABLE_DBI_SPARSE == 1)
#error MDBX_ENABLE_DBI_SPARSE must be defined as 0 or 1
#endif /* MDBX_ENABLE_DBI_SPARSE */

/** Controls support of lock-free opening of DBI-handles and deferred destroying ones. */
#ifndef MDBX_ENABLE_DBI_LOCKFREE
#define MDBX_ENABLE_DBI_LOCKFREE 1
#elif !(MDBX_ENABLE_DBI_LOCKFREE == 0 || MDBX_ENABLE_DBI_LOCKFREE == 1)
#error MDBX_ENABLE_DBI_LOCKFREE must be defined as 0 or 1
#endif /* MDBX_ENABLE_DBI_LOCKFREE */

/** Windows: Avoids dependence from MSVC CRT or other libraries provided by compiler, but use ntdll.dll instead. */
#ifndef MDBX_WITHOUT_MSVC_CRT
#if defined(MDBX_BUILD_CXX) && !MDBX_BUILD_CXX && IS_WINDOWS
#define MDBX_WITHOUT_MSVC_CRT 1
#else
#define MDBX_WITHOUT_MSVC_CRT 0
#endif
#elif !(MDBX_WITHOUT_MSVC_CRT == 0 || MDBX_WITHOUT_MSVC_CRT == 1)
#error MDBX_WITHOUT_MSVC_CRT must be defined as 0 or 1
#endif /* MDBX_WITHOUT_MSVC_CRT */

/** Windows: Controls a method for using structural exception handling.
 * \details
 * When `MDBX_NATIVE_SEH` is `1/ON` the `__try`/`__except`/`__finally` operators provided by the compiler will be used,
 * which may lead to a dependency on MSVC CRT. When `MDBX_NATIVE_SEH` is `0/OFF` the simplified internal implementation
 * will be used. However, this can lead to regression in specific complex scenarios and raise suspicions when using
 * automated code analysis tools. */
#if !defined(MDBX_NATIVE_SEH)
#if !(defined(_MSC_VER) || defined(__try)) || (MDBX_WITHOUT_MSVC_CRT && defined(__ia32__))
#define MDBX_NATIVE_SEH 0
#else
#define MDBX_NATIVE_SEH 1
#endif
#elif !(MDBX_NATIVE_SEH == 0 || MDBX_NATIVE_SEH == 1)
#error MDBX_NATIVE_SEH must be defined as 0 or 1
#endif /* MDBX_NATIVE_SEH */

/** Size of buffer used during copying a environment/database file. */
#ifndef MDBX_ENVCOPY_WRITEBUF
#define MDBX_ENVCOPY_WRITEBUF 1048576u
#elif MDBX_ENVCOPY_WRITEBUF < 65536u || MDBX_ENVCOPY_WRITEBUF > 1073741824u || MDBX_ENVCOPY_WRITEBUF % 65536u
#error MDBX_ENVCOPY_WRITEBUF must be defined in range 65536..1073741824 and be multiple of 65536
#endif /* MDBX_ENVCOPY_WRITEBUF */

/** Forces assertion checking corresponding to define \ref MDBX_CHECKING as 2.
 * \deprecated Please use \ref MDBX_CHECKING instead. */
#ifndef MDBX_FORCE_ASSERTIONS
#define MDBX_FORCE_ASSERTIONS 0
#elif !(MDBX_FORCE_ASSERTIONS == 0 || MDBX_FORCE_ASSERTIONS == 1)
#error MDBX_FORCE_ASSERTIONS must be defined as 0 or 1
#endif /* MDBX_FORCE_ASSERTIONS */

/** Presumed malloc size overhead for each allocation
 * to adjust allocations to be more aligned. */
#ifndef MDBX_ASSUME_MALLOC_OVERHEAD
#ifdef __SIZEOF_POINTER__
#define MDBX_ASSUME_MALLOC_OVERHEAD (__SIZEOF_POINTER__ * 2u)
#else
#define MDBX_ASSUME_MALLOC_OVERHEAD (sizeof(void *) * 2u)
#endif
#elif MDBX_ASSUME_MALLOC_OVERHEAD < 0 || MDBX_ASSUME_MALLOC_OVERHEAD > 64 || MDBX_ASSUME_MALLOC_OVERHEAD % 4
#error MDBX_ASSUME_MALLOC_OVERHEAD must be defined in range 0..64 and be multiple of 4
#endif /* MDBX_ASSUME_MALLOC_OVERHEAD */

/** If defined then enables integration with Valgrind,
 * a memory analyzing tool. */
#ifndef ENABLE_MEMCHECK
#endif /* ENABLE_MEMCHECK */

/** If defined then enables use C11 atomics,
 *  otherwise detects ones availability automatically. */
#ifndef MDBX_USE_C11ATOMICS
#if !defined(MDBX_ATOMIC_C11A) || !(MDBX_ATOMIC_C11A == 0 || MDBX_ATOMIC_C11A == 1)
#error MDBX_USE_C11ATOMICS must be defined as 0 or 1
#endif
#define MDBX_USE_C11ATOMICS MDBX_ATOMIC_C11A
#define MDBX_USE_C11ATOMICS_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_USE_C11ATOMICS)
#elif !(MDBX_USE_C11ATOMICS == 0 || MDBX_USE_C11ATOMICS == 1)
#error MDBX_USE_C11ATOMICS must be defined as 0 or 1
#else
#define MDBX_USE_C11ATOMICS_CONFIG MDBX_STRINGIFY(MDBX_USE_C11ATOMICS)
#endif /* MDBX_USE_C11ATOMICS */

/** MDBX_CHECK_MEMZEROLEN controls guards for mem(...)-family calls with a
 * possibly-zero length: ASAN/UBSAN/MEMCHECK tools treat such calls as UB,
 * while the actual platforms handle the zero-length case internally. The raw-UBSan probe is a
 * Clang/GCC 14+ builtin — see the MDBX_UNALIGNED_OK ladder comment and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1053; older GCC requires ENABLE_UBSAN. */
#ifndef MDBX_CHECK_MEMZEROLEN
#if defined(ENABLE_MEMCHECK) || defined(ENABLE_UBSAN) || defined(ENABLE_ASAN) || defined(__SANITIZE_ADDRESS__) ||      \
    defined(__SANITIZE_UNDEFINED__) || __has_feature(undefined_behavior_sanitizer)
#define MDBX_CHECK_MEMZEROLEN 1
#elif defined(__GLIBC__) || defined(_MSC_VER) || defined(__MINGW__) || defined(__ANDROID_API__) ||                     \
    defined(__APPLE__) || defined(_DARWIN_C_SOURCE) || defined(__FreeBSD__) || defined(__NetBSD__) ||                  \
    defined(__OpenBSD__) || defined(__BSD__)
#define MDBX_CHECK_MEMZEROLEN 0
#else
#define MDBX_CHECK_MEMZEROLEN 1
#endif
#elif !(MDBX_CHECK_MEMZEROLEN == 0 || MDBX_CHECK_MEMZEROLEN == 1)
#error MDBX_CHECK_MEMZEROLEN must be defined as 0 or 1
#endif /* MDBX_CHECK_MEMZEROLEN */

/** If defined then enables use the GCC's `__builtin_cpu_supports()`
 * for runtime dispatching depending on the CPU's capabilities.
 * \note Defining `MDBX_HAVE_BUILTIN_CPU_SUPPORTS` to `0` should avoided unless
 * build for particular single-target platform, since on AMD64/x86 this disables
 * dynamic choice (at runtime) of SSE2 / AVX2 / AVX512 instructions
 * with fallback to non-accelerated baseline code. */
#ifndef MDBX_HAVE_BUILTIN_CPU_SUPPORTS
#if defined(__APPLE__) || defined(BIONIC)
/* Never use any modern features on Apple's or Google's OSes
 * since a lot of troubles with compatibility and/or performance */
#define MDBX_HAVE_BUILTIN_CPU_SUPPORTS 0
#elif defined(__e2k__)
#define MDBX_HAVE_BUILTIN_CPU_SUPPORTS 0
#elif __has_builtin(__builtin_cpu_supports) || defined(__BUILTIN_CPU_SUPPORTS__) ||                                    \
    (defined(__ia32__) && __GNUC_PREREQ(4, 8) && __GLIBC_PREREQ(2, 23))
#define MDBX_HAVE_BUILTIN_CPU_SUPPORTS 1
#else
#define MDBX_HAVE_BUILTIN_CPU_SUPPORTS 0
#endif
#elif !(MDBX_HAVE_BUILTIN_CPU_SUPPORTS == 0 || MDBX_HAVE_BUILTIN_CPU_SUPPORTS == 1)
#error MDBX_HAVE_BUILTIN_CPU_SUPPORTS must be defined as 0 or 1
#endif /* MDBX_HAVE_BUILTIN_CPU_SUPPORTS */

/** if enabled then treats the commit of pure (nothing changes) transactions as special
 * cases and return \ref MDBX_RESULT_TRUE instead of \ref MDBX_SUCCESS. */
#ifndef MDBX_NOSUCCESS_PURE_COMMIT
#define MDBX_NOSUCCESS_PURE_COMMIT 0
#elif !(MDBX_NOSUCCESS_PURE_COMMIT == 0 || MDBX_NOSUCCESS_PURE_COMMIT == 1)
#error MDBX_NOSUCCESS_PURE_COMMIT must be defined as 0 or 1
#endif /* MDBX_NOSUCCESS_PURE_COMMIT */

/** if enabled then instead of the returned error `MDBX_REMOTE`, only a warning is issued, when
 * the database being opened in non-read-only mode is located in a file system exported via NFS. */
#ifndef MDBX_ENABLE_NON_READONLY_EXPORT
#define MDBX_ENABLE_NON_READONLY_EXPORT 0
#elif !(MDBX_ENABLE_NON_READONLY_EXPORT == 0 || MDBX_ENABLE_NON_READONLY_EXPORT == 1)
#error MDBX_ENABLE_NON_READONLY_EXPORT must be defined as 0 or 1
#endif /* MDBX_ENABLE_NON_READONLY_EXPORT */

/** Enables fake nested read-only transactions, which are much cheaper but do not restore
 * the state of cursors in case of transaction abortion. */
#ifndef MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS
#define MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS 0
#elif !(MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS == 0 || MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS == 1)
#error MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS must be defined as 0 or 1
#endif /* MDBX_ENABLE_FAKE_NESTED_READONLY_TRANSACTIONS */

/** Forces rounding size of memory mapped regions and files to system allocation granularity rather to system page size.
 *
 * \details In most operating systems, RAM is allocated in larger chunks consisting of several pages.
 * Thus, rounding up to the size of the system page, rather than the actual size of the block used
 * for memory allocation, does not save resources, but only hides what is really happening.
 * On the other hand, system allocation granularity may depend not only on the type of operating system,
 * but also on the version, settings, and amount of available resources (RAM), so increasing the rounding
 * unit may lead to doubtful and unexpected behavior for the user. */
#ifndef MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY
#define MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY 0
#elif !(MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY == 0 || MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY == 1)
#error MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY must be defined as 0 or 1
#endif /* MDBX_ROUNDING_TO_ALLOCATION_GRANULARITY */

//------------------------------------------------------------------------------

/** Win32 File Locking API for \ref MDBX_LOCKING */
#define MDBX_LOCKING_WIN32FILES -1

/** SystemV IPC semaphores for \ref MDBX_LOCKING */
#define MDBX_LOCKING_SYSV 5

/** POSIX-1 Shared anonymous semaphores for \ref MDBX_LOCKING */
#define MDBX_LOCKING_POSIX1988 1988

/** POSIX-2001 Shared Mutexes for \ref MDBX_LOCKING.
 *
 * The mutexes are not robust, so the recovery after the death of a lock owner
 * is up to libmdbx. It works on Linux and Android: glibc, musl and bionic keep
 * the owner inside of the mutex, and the next one who comes for the lock takes
 * it from a dead owner.
 * - A waiting call does it within about 0.65 seconds after the death, a call
 *   with \ref MDBX_TXN_TRY does it at once.
 * - The lock of a live owner is never taken away, however long it is held.
 * - An owner that died within the few instructions of the C library which take
 *   or release the mutex leaves no trace of itself. Its lock stays held until
 *   every process closes the environment, a call that waits for it logs a
 *   warning.
 * - If the owner is not found where the C library is expected to keep it, the
 *   environment is not opened: \ref MDBX_INCOMPATIBLE.
 *
 * On other systems there is no recovery: the lock of a process that died
 * holding it stays held until every process closes the environment. A call that
 * waits for such a lock never returns, and \ref MDBX_TXN_TRY answers
 * \ref MDBX_BUSY. */
#define MDBX_LOCKING_POSIX2001 2001

/** POSIX-2008 Robust Mutexes for \ref MDBX_LOCKING */
#define MDBX_LOCKING_POSIX2008 2008

/** Futex-like wait-on-address robust mutexes: the lock
 * word carries the holder's generation (a per-process stamp and the pid), a
 * waiter waits with a timeout, probes the liveness of a foreign owner and
 * steals the lock from a dead one. The generic mechanics are OS-agnostic
 * (src/lck-futex.c), each OS is bound through the osal wait-on-address
 * primitives (src/osal/posix/osal-futex.c); currently only macOS 14.4+
 * (os_sync_wait_on_address) is bound.
 *
 * With this locking a call that waits for the write-transaction lock or for
 * the lock of the reader table (a read transaction takes the latter as well)
 * may answer \ref MDBX_BUSY in borderline situations. Such an answer is not
 * a failure of the environment: the environment stays usable and the next
 * attempt proceeds - a retry is the remedy.
 * - A blocking take (a transaction started without \ref MDBX_TXN_TRY, and
 *   every other call that returns the outcome of a wait for one of these
 *   locks) answers \ref MDBX_BUSY when the liveness probe of a foreign
 *   holder fails three times in a row, or when the wait primitive fails
 *   three times in a row and the last failure is a transient one (the host
 *   is short of memory); every such failure is logged.
 * - A non-blocking take (\ref MDBX_TXN_TRY, \ref mdbx_txn_lock() with
 *   `dont_wait=true`, and the rest) answers \ref MDBX_BUSY at the first
 *   failure of the liveness probe or of the wait primitive of its
 *   confirmation pause: it does not wait behind a holder whose liveness it
 *   could not establish. Such a take pauses only to confirm that a holder
 *   of another process is dead before taking its lock over, and the pause
 *   is about 10 milliseconds.
 *
 * One of the methods of \ref MDBX_LOCKING */
#define MDBX_LOCKING_FUTEX 6

/* The MDBX_LOCKING_FUTEX flavor is bound through the osal wait-on-address
 * primitives, and so far only the macOS binding exists: an explicit request
 * for it is refused for any other OS/SDK at preprocessing time - Windows
 * included, whose leg below would otherwise redefine the choice quietly -
 * rather than failing obscurely at the open. Only a request is checked here:
 * the auto-selection below never asks for the flavor elsewhere. */
#if defined(MDBX_LOCKING) && MDBX_LOCKING == MDBX_LOCKING_FUTEX
#if !defined(__APPLE__) || !__has_include(<os/os_sync_wait_on_address.h>)
#error                                                                                                                 \
    "The MDBX_LOCKING_FUTEX (wait-on-address) locking has no binding for this OS/SDK yet, see src/osal/posix/osal-futex.c"
#endif
#endif /* MDBX_LOCKING_FUTEX binding availability */

/** Advanced: Choices the locking implementation (autodetection by default). */
#if IS_WINDOWS
#define MDBX_LOCKING MDBX_LOCKING_WIN32FILES
#else
#ifndef MDBX_LOCKING
#if defined(_POSIX_THREAD_PROCESS_SHARED) && _POSIX_THREAD_PROCESS_SHARED >= 200112L
#if !defined(__FreeBSD__)
/* Some platforms define the EOWNERDEAD error code even though they
 * don't support Robust Mutexes. Without robust mutexes the kernel does
 * not recover the lock of a dead owner. Therefore the System V
 * semaphores are preferred as the fallback: SEM_UNDO releases them
 * on a process death and the owner's pid stays detectable in the lock
 * word. The POSIX-2001 mutexes remain available opt-in, for the setups
 * where the System V IPC is unusable: libmdbx recovers them itself, but on
 * Linux only (see the textbook's "Lock Implementations" and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/565). */
#if defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) &&                                                          \
    __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 140400 && __has_include(<os/os_sync_wait_on_address.h>)
/* Darwin provides no PTHREAD_MUTEX_ROBUST at all, so the robust behavior is
 * built by the MDBX_LOCKING_FUTEX flavor itself on top of the kernel's
 * futex-like wait-on-address primitive (macOS 14.4 and later; the shared
 * mode works across the processes over the shared lck-file mapping). The
 * auto-selection engages only for the builds targeting macOS 14.4 or
 * newer (the deployment target, not the SDK version): a build with an
 * older target keeps the System V locking and runs on the older hosts,
 * while a 14.4+-targeted one is guaranteed the kernel support at runtime.
 * The compiler defines __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ for the
 * macOS targets only, so the other Apple targets (iOS, tvOS, watchOS, where
 * the primitive has its own availability ages) keep their previous choice.
 * See src/lck-futex.c and src/osal/posix/osal-futex.c. */
#define MDBX_LOCKING MDBX_LOCKING_FUTEX
#elif defined(EOWNERDEAD) && _POSIX_THREAD_PROCESS_SHARED >= 200809L &&                                                \
    ((defined(_POSIX_THREAD_ROBUST_PRIO_INHERIT) && _POSIX_THREAD_ROBUST_PRIO_INHERIT > 0) ||                          \
     (defined(_POSIX_THREAD_ROBUST_PRIO_PROTECT) && _POSIX_THREAD_ROBUST_PRIO_PROTECT > 0) ||                          \
     defined(PTHREAD_MUTEX_ROBUST) || defined(PTHREAD_MUTEX_ROBUST_NP)) &&                                             \
    (!defined(__GLIBC__) || __GLIBC_PREREQ(2, 10) /* troubles with Robust mutexes before 2.10 */) &&                   \
    !defined(__OHOS__) /* Harmony OS doesn't support robust mutexes at the end of 2025 */
#define MDBX_LOCKING MDBX_LOCKING_POSIX2008
#else
/* Bionic has no robust mutexes, and Android has no System V semaphores:
 * bionic declares them since the API level 26, but the kernels are built
 * without CONFIG_SYSVIPC and answer ENOSYS. So the POSIX-2001 mutexes are
 * the best choice left there. */
#if defined(__ANDROID_API__)
#define MDBX_LOCKING MDBX_LOCKING_POSIX2001
#else
#define MDBX_LOCKING MDBX_LOCKING_SYSV
#endif
#endif
#else /* FreeBSD: the __GLIBC_PREREQ() macro is unavailable there, so the robust check is separate. */
/* The process-shared robust mutexes are supported since 11.0 (2016): the kernel
 * maintains the per-thread umtx robust lists and performs the dead-owner recovery
 * in the shared memory by itself. Without the robust attribute the mutexes hang
 * forever on a dead owner, so SysV is the only safe fallback. */
#if defined(EOWNERDEAD) && _POSIX_THREAD_PROCESS_SHARED >= 200809L &&                                                  \
    (defined(_POSIX_THREAD_ROBUST_PRIO_INHERIT) || defined(_POSIX_THREAD_ROBUST_PRIO_PROTECT) ||                       \
     defined(PTHREAD_MUTEX_ROBUST) || defined(PTHREAD_MUTEX_ROBUST_NP))
#define MDBX_LOCKING MDBX_LOCKING_POSIX2008
#else
#define MDBX_LOCKING MDBX_LOCKING_SYSV
#endif
#endif
#elif defined(__sun) || defined(__SVR4) || defined(__svr4__) || defined(__HAIKU__)
/* POSIX shared anonymous semaphores (POSIX1988) cannot detect a dead lock owner,
 * while System V IPC (SysV) can: SEM_UNDO releases the semaphore and the owner's
 * pid stays in the lock word. Solaris/SVR4 and Haiku keep POSIX1988 as before,
 * so their lock-file format does not change. */
#define MDBX_LOCKING MDBX_LOCKING_POSIX1988
#else
#define MDBX_LOCKING MDBX_LOCKING_SYSV
#endif
#define MDBX_LOCKING_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_LOCKING)
#else
#define MDBX_LOCKING_CONFIG MDBX_STRINGIFY(MDBX_LOCKING)
#endif /* MDBX_LOCKING */

#endif /* !Windows */

/** Advanced: Using POSIX OFD-locks (autodetection by default). */
#ifndef MDBX_USE_OFDLOCKS
#if ((defined(F_OFD_SETLK) && defined(F_OFD_SETLKW) && defined(F_OFD_GETLK)) ||                                        \
     (defined(F_OFD_SETLK64) && defined(F_OFD_SETLKW64) && defined(F_OFD_GETLK64))) &&                                 \
    !defined(MDBX_SAFE4QEMU) && !defined(__sun) /* OFD-lock are broken on Solaris */
#define MDBX_USE_OFDLOCKS 1
#else
#define MDBX_USE_OFDLOCKS 0
#endif
#define MDBX_USE_OFDLOCKS_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_USE_OFDLOCKS)
#elif !(MDBX_USE_OFDLOCKS == 0 || MDBX_USE_OFDLOCKS == 1)
#error MDBX_USE_OFDLOCKS must be defined as 0 or 1
#else
#define MDBX_USE_OFDLOCKS_CONFIG MDBX_STRINGIFY(MDBX_USE_OFDLOCKS)
#endif /* MDBX_USE_OFDLOCKS */

/** Advanced: Using own collision-resistant key derivation for the System V IPC
 * locking instead of the system ftok(); default OFF keeps the system behavior. */
#ifndef MDBX_AVOID_FTOK
#define MDBX_AVOID_FTOK 0
#endif

/** Advanced: Using sendfile() syscall (autodetection by default). */
#ifndef MDBX_USE_SENDFILE
#if ((defined(__linux__) || defined(__gnu_linux__)) && !defined(__ANDROID_API__)) ||                                   \
    (defined(__ANDROID_API__) && __ANDROID_API__ >= 21)
#define MDBX_USE_SENDFILE 1
#else
#define MDBX_USE_SENDFILE 0
#endif
#elif !(MDBX_USE_SENDFILE == 0 || MDBX_USE_SENDFILE == 1)
#error MDBX_USE_SENDFILE must be defined as 0 or 1
#endif /* MDBX_USE_SENDFILE */

/** Advanced: Using copy_file_range() syscall (autodetection by default). */
#ifndef MDBX_USE_COPYFILERANGE
#if __GLIBC_PREREQ(2, 27) && defined(_GNU_SOURCE)
#define MDBX_USE_COPYFILERANGE 1
#else
#define MDBX_USE_COPYFILERANGE 0
#endif
#elif !(MDBX_USE_COPYFILERANGE == 0 || MDBX_USE_COPYFILERANGE == 1)
#error MDBX_USE_COPYFILERANGE must be defined as 0 or 1
#endif /* MDBX_USE_COPYFILERANGE */

/** Advanced: Using posix_fallocate() or fcntl(F_PREALLOCATE) on OSX (autodetection by default). */
#ifndef MDBX_USE_FALLOCATE
#if defined(__APPLE__)
#define MDBX_USE_FALLOCATE 0 /* Too slow and unclean, but not required to prevent SIGBUS */
#elif (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L) || (__GLIBC_PREREQ(2, 10) && defined(_GNU_SOURCE))
#define MDBX_USE_FALLOCATE 1
#else
#define MDBX_USE_FALLOCATE 0
#endif
#define MDBX_USE_FALLOCATE_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_USE_FALLOCATE)
#elif !(MDBX_USE_FALLOCATE == 0 || MDBX_USE_FALLOCATE == 1)
#error MDBX_USE_FALLOCATE must be defined as 0 or 1
#else
#define MDBX_USE_FALLOCATE_CONFIG MDBX_STRINGIFY(MDBX_USE_FALLOCATE)
#endif /* MDBX_USE_FALLOCATE */

/** Controls using 128-bit accumulators for internal histograms, which is
 * reasonable on 64-bit architectures. */
#ifndef MDBX_HISTOGRAM_USING_128BIT
#if MDBX_WORDBITS >= 64
#define MDBX_HISTOGRAM_USING_128BIT 1
#else
#define MDBX_HISTOGRAM_USING_128BIT 0
#endif
#elif !(MDBX_HISTOGRAM_USING_128BIT == 0 || MDBX_HISTOGRAM_USING_128BIT == 1)
#error MDBX_HISTOGRAM_USING_128BIT must be defined as 0 or 1
#endif /* MDBX_HISTOGRAM_USING_128BIT */

//------------------------------------------------------------------------------

/** Indicates that writes to the memory-mapped region are not coherent with
 * the file, i.e. an explicit sync is required; known only on OpenBSD. */
#ifndef MDBX_MMAP_INCOHERENT_FILE_WRITE
#ifdef __OpenBSD__
#define MDBX_MMAP_INCOHERENT_FILE_WRITE 1
#else
#define MDBX_MMAP_INCOHERENT_FILE_WRITE 0
#endif
#elif !(MDBX_MMAP_INCOHERENT_FILE_WRITE == 0 || MDBX_MMAP_INCOHERENT_FILE_WRITE == 1)
#error MDBX_MMAP_INCOHERENT_FILE_WRITE must be defined as 0 or 1
#endif /* MDBX_MMAP_INCOHERENT_FILE_WRITE */

/** Indicates that the CPU data-cache is not coherent with the memory-mapped
 * region, i.e. an explicit cache management is required; known only on MIPS. */
#ifndef MDBX_MMAP_INCOHERENT_CPU_CACHE
#if defined(__mips) || defined(__mips__) || defined(__mips64) || defined(__mips64__) || defined(_M_MRX000) ||          \
    defined(_MIPS_) || defined(__MWERKS__) || defined(__sgi)
/* MIPS has cache coherency issues. */
#define MDBX_MMAP_INCOHERENT_CPU_CACHE 1
#else
/* LY: assume no relevant mmap/dcache issues. */
#define MDBX_MMAP_INCOHERENT_CPU_CACHE 0
#endif
#elif !(MDBX_MMAP_INCOHERENT_CPU_CACHE == 0 || MDBX_MMAP_INCOHERENT_CPU_CACHE == 1)
#error MDBX_MMAP_INCOHERENT_CPU_CACHE must be defined as 0 or 1
#endif /* MDBX_MMAP_INCOHERENT_CPU_CACHE */

/** Assume system needs explicit syscall to sync/flush/write modified mapped
 * memory. */
#ifndef MDBX_MMAP_NEEDS_JOLT
#if MDBX_MMAP_INCOHERENT_FILE_WRITE || MDBX_MMAP_INCOHERENT_CPU_CACHE || !(defined(__linux__) || defined(__gnu_linux__))
#define MDBX_MMAP_NEEDS_JOLT 1
#else
#define MDBX_MMAP_NEEDS_JOLT 0
#endif
#define MDBX_MMAP_NEEDS_JOLT_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_MMAP_NEEDS_JOLT)
#elif !(MDBX_MMAP_NEEDS_JOLT == 0 || MDBX_MMAP_NEEDS_JOLT == 1)
#error MDBX_MMAP_NEEDS_JOLT must be defined as 0 or 1
#endif /* MDBX_MMAP_NEEDS_JOLT */

/** Indicates availability of 64-bit atomic operations; the reasonable default
 * depends on the target architecture. */
#ifndef MDBX_64BIT_ATOMIC
#if MDBX_USE_C11ATOMICS && defined(__GCC_ATOMIC_LLONG_LOCK_FREE)
#if (__SIZEOF_LONG__ == 8 && __GCC_ATOMIC_LONG_LOCK_FREE > 1) ||                                                       \
    (__SIZEOF_LONG_LONG__ == 8 && __GCC_ATOMIC_LLONG_LOCK_FREE > 1)
#define MDBX_64BIT_ATOMIC 1
#else
#define MDBX_64BIT_ATOMIC 0
#endif
#elif MDBX_USE_C11ATOMICS && defined(__CLANG_ATOMIC_LLONG_LOCK_FREE)
#if (__SIZEOF_LONG__ == 8 && __CLANG_ATOMIC_LONG_LOCK_FREE > 1) ||                                                     \
    (__SIZEOF_LONG_LONG__ == 8 && __CLANG_ATOMIC_LLONG_LOCK_FREE > 1)
#define MDBX_64BIT_ATOMIC 1
#else
#define MDBX_64BIT_ATOMIC 0
#endif
#elif defined(ATOMIC_LLONG_LOCK_FREE)
#if ATOMIC_LLONG_LOCK_FREE > 1
#define MDBX_64BIT_ATOMIC 1
#else
#define MDBX_64BIT_ATOMIC 0
#endif
#elif MDBX_WORDBITS >= 64 || defined(DOXYGEN)
#define MDBX_64BIT_ATOMIC 1
#else
#define MDBX_64BIT_ATOMIC 0
#endif
#define MDBX_64BIT_ATOMIC_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_64BIT_ATOMIC)
#elif !(MDBX_64BIT_ATOMIC == 0 || MDBX_64BIT_ATOMIC == 1)
#error MDBX_64BIT_ATOMIC must be defined as 0 or 1
#else
#define MDBX_64BIT_ATOMIC_CONFIG MDBX_STRINGIFY(MDBX_64BIT_ATOMIC)
#endif /* MDBX_64BIT_ATOMIC */

/** Indicates availability of the 64-bit compare-and-swap operation; the
 * reasonable default depends on the target toolchain. */
#ifndef MDBX_64BIT_CAS
#if MDBX_USE_C11ATOMICS && MDBX_64BIT_ATOMIC
#define MDBX_64BIT_CAS 1
#elif defined(_MSC_VER) || defined(__APPLE__) || (defined(__GNUC__) && __GNUC__ >= 4) || defined(DOXYGEN)
#define MDBX_64BIT_CAS 1
#else
#define MDBX_64BIT_CAS 0
#endif
#define MDBX_64BIT_CAS_CONFIG "AUTO=" MDBX_STRINGIFY(MDBX_64BIT_CAS)
#elif !(MDBX_64BIT_CAS == 0 || MDBX_64BIT_CAS == 1)
#error MDBX_64BIT_CAS must be defined as 0 or 1
#else
#define MDBX_64BIT_CAS_CONFIG MDBX_STRINGIFY(MDBX_64BIT_CAS)
#endif /* MDBX_64BIT_CAS */

/** Controls allowing of unaligned access; the value is the maximum size
 * in bytes of a word that could be accessed unaligned. */
#ifndef MDBX_UNALIGNED_OK
/* Sanitizer builds must take the aligned access forms: the deliberate unaligned widening
 * of the 64-bit meta-page fields (the on-disk format puts them at offsets 4 modulo 8, since
 * PAGEHDRSZ is 20 and meta_t cannot be 8-aligned without a format change) is tolerated by
 * the platforms but reported by UBSan. Modern GCC and Clang do not define
 * __SANITIZE_UNDEFINED__, so raw -fsanitize=undefined builds are detected by the
 * __has_feature() probe, safe everywhere owing to the preface.h stub. The probe is a
 * builtin on Clang and GCC 14+ only: older GCC (mingw gcc 13 included) stubs it to 0,
 * such builds are not covered by the detection and require ENABLE_UBSAN; the
 * ENABLE_UBSAN define serves the CMake/make forms and any sanitizer flavor the probe
 * does not see. See https://github.com/Mithril-mine/libmdbx-devel/issues/1053 */
#if defined(__ALIGNED__) || defined(__SANITIZE_UNDEFINED__) || defined(ENABLE_UBSAN) ||                                \
    __has_feature(undefined_behavior_sanitizer)
#define MDBX_UNALIGNED_OK 0 /* no unaligned access allowed */
#elif defined(__ARM_FEATURE_UNALIGNED)
#define MDBX_UNALIGNED_OK 4 /* ok unaligned for 32-bit words */
#elif defined(__e2k__) || defined(__elbrus__)
#if __iset__ > 4
#define MDBX_UNALIGNED_OK 8 /* ok unaligned for 64-bit words */
#else
#define MDBX_UNALIGNED_OK 4 /* ok unaligned for 32-bit words */
#endif
#elif defined(__ia32__)
#define MDBX_UNALIGNED_OK 8 /* ok unaligned for 64-bit words */
#elif __CLANG_PREREQ(5, 0) || __GNUC_PREREQ(5, 0)
/* expecting an optimization will well done, also this
 * hushes false-positives from UBSAN (undefined behaviour sanitizer) */
#define MDBX_UNALIGNED_OK 0
#else
#define MDBX_UNALIGNED_OK 0 /* no unaligned access allowed */
#endif
#elif MDBX_UNALIGNED_OK == 1
#undef MDBX_UNALIGNED_OK
#define MDBX_UNALIGNED_OK 32 /* any unaligned access allowed */
#endif                       /* MDBX_UNALIGNED_OK */

/** The size of a CPU cache line in bytes, used for padding and aligning. */
#ifndef MDBX_CACHELINE_SIZE
#if defined(SYSTEM_CACHE_ALIGNMENT_SIZE)
#define MDBX_CACHELINE_SIZE SYSTEM_CACHE_ALIGNMENT_SIZE
#elif defined(__ia64__) || defined(__ia64) || defined(_M_IA64)
#define MDBX_CACHELINE_SIZE 128
#else
#define MDBX_CACHELINE_SIZE 64
#endif
#endif /* MDBX_CACHELINE_SIZE */

/** Max length of iov-vector passed to writev() call, used for auxiliary writes. */
#ifndef MDBX_AUXILARY_IOV_MAX
#define MDBX_AUXILARY_IOV_MAX 64
#endif
#if defined(IOV_MAX) && IOV_MAX < MDBX_AUXILARY_IOV_MAX
#undef MDBX_AUXILARY_IOV_MAX
#define MDBX_AUXILARY_IOV_MAX IOV_MAX
#endif /* MDBX_AUXILARY_IOV_MAX */

/** An extra/custom information provided during library build. */
#ifndef MDBX_BUILD_METADATA
#define MDBX_BUILD_METADATA ""
#endif /* MDBX_BUILD_METADATA */

#ifdef DOXYGEN
/* !!! Actually this is a fake definitions for Doxygen !!! */

/** Controls enabling of debugging features,
 * Mostly controls logging but also assertion checking via defining default value of `MDBX_CHECKING` option.
 *
 *  - `MDBX_DEBUG = 0` (by default) Disables any debugging features,
 *                     including logging and assertion controls.
 *                     Logging level and corresponding debug flags changing
 *                     by \ref mdbx_setup_debug() has no effect.
 *  - `MDBX_DEBUG > 0` Enables code for the debugging features (logging,
 *                     assertions checking and internal audit).
 *                     Simultaneously sets the default logging level
 *                     to the `MDBX_DEBUG` value.
 *                     Also enables \ref MDBX_DBG_AUDIT if `MDBX_DEBUG >= 3`.
 *  - `MDBX_DEBUG < 0` Disables logging and error reporting at all, including any critical cases.
 *
 * \ingroup build_option */
#define MDBX_DEBUG 0...3

/** Controls enabling of all kind of assertion-like checks.
 * By default `MDBX_CHECKING` defined same as `MDBX_DEBUG`, but can be overridden just by a definition.
 *
 *  - `MDBX_CHECKING = 0` Disables all assertion-like checks except those enforced using ENSURE() macros.
 *                        Debug flags \ref MDBX_DBG_ASSERT and \ref MDBX_DBG_AUDIT changing
 *                        by \ref mdbx_setup_debug() has no effect.
 *  - `MDBX_CHECKING = 1` Enables lite-costs checks by `CHECK0()` and `ASSERT()` macros, which are then
 *                        always active in code and NOT controlled by the \ref MDBX_DBG_ASSERT flag,
 *                        since the cost of such control is comparable to a checks itself.
 *                        Debug flags \ref MDBX_DBG_ASSERT and \ref MDBX_DBG_AUDIT
 *                        changing by \ref mdbx_setup_debug() has no effect.
 *  - `MDBX_CHECKING = 2` Additionally to `MDBX_CHECKING=1` enables medium-costs checks by `CHECK1()`,
 *                        which are then could be activated either disabled by the \ref MDBX_DBG_ASSERT flag.
 *  - `MDBX_CHECKING = 3` Additionally to `MDBX_CHECKING=2` enables high-costs checks by `CHECK2()`,
 *                        which are then could be activated either disabled by the \ref MDBX_DBG_ASSERT flag.
 *  - `MDBX_CHECKING < 0` Explicitly disables all checks, including `ENSURE()` macros.
 *                        Debug flags \ref MDBX_DBG_ASSERT and \ref MDBX_DBG_AUDIT changing
 *                        by \ref mdbx_setup_debug() has no effect.
 *
 * \ingroup build_option */
#define MDBX_CHECKING -1...3

/** Disables using of GNU libc extensions. */
#define MDBX_DISABLE_GNU_SOURCE 0 or 1

/** @} end of build options */
/********************************************************************************/
#else /* DOXYGEN */

#ifndef MDBX_DEBUG
#define MDBX_DEBUG 0
#elif MDBX_DEBUG < -1 || MDBX_DEBUG > 3
#error "The MDBX_DEBUG must be defined to -1, 0, 1, 2 or 3"
#endif /* MDBX_DEBUG */

#ifndef MDBX_CHECKING
#if MDBX_FORCE_ASSERTIONS && MDBX_DEBUG < 2
#define MDBX_CHECKING 2
#else
#define MDBX_CHECKING MDBX_DEBUG
#endif
#elif MDBX_CHECKING < -1 || MDBX_CHECKING > 3
#error "The MDBX_CHECKING must be defined to -1, 0, 1, 2 or 3"
#endif /* MDBX_CHECKING */

#if MDBX_FORCE_ASSERTIONS && MDBX_CHECKING < 2
#error "Please use one of MDBX_CHECKING either MDBX_FORCE_ASSERTIONS build options, but not both"
#endif

/********************************************************************************
 * Internal debugging options */

#ifndef MDBX_DEBUG_SPILLING
#define MDBX_DEBUG_SPILLING 0
#endif /* MDBX_DEBUG_SPILLING */

#ifndef MDBX_DEBUG_SEARCH_DISPATCHING
#define MDBX_DEBUG_SEARCH_DISPATCHING MDBX_DEBUG
#endif /* MDBX_DEBUG_SEARCH_DISPATCHING */

#ifndef MDBX_DEBUG_SEARCH_BRANCHLESS
#define MDBX_DEBUG_SEARCH_BRANCHLESS 0
#endif /* MDBX_DEBUG_SEARCH_BRANCHLESS */

#ifndef MDBX_DEBUG_GCU
#define MDBX_DEBUG_GCU 0
#endif /* MDBX_DEBUG_GCU */

#endif /* DOXYGEN */
