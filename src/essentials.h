/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#define LIBMDBX_INTERNALS
#define MDBX_DEPRECATED

#ifdef _MSC_VER
#if _MSC_VER > 1800
#pragma warning(disable : 4464) /* relative include path contains '..' */
#endif
#pragma warning(disable : 4996) /* The POSIX name is deprecated... */
#endif                          /* _MSC_VER (warnings) */

#ifdef MDBX_CONFIG_H
#include MDBX_CONFIG_H
#endif

#include "preface.h"

/* NOTE: the POSIX errno/E*-macros poison for the Windows dev-tree builds
 * is NOT pushed here. essentials.h is also included by the library's
 * consumers (tests, tools, examples) together with the STL and other
 * non-library headers, and the poison would break their parsing (the STL
 * uses EINVAL/EAGAIN and errno internally). The poison is pushed instead
 * by src/internals.h - the library-internal entry header - so it covers
 * exactly the library code. The amalgamated (dist) sources carry no
 * poison at all: the dist rules strip the push/pop include lines. */

#if defined(xMDBX_ALLOY) && !defined(xMDBX_TOOLS)
/* Amalgamated build */
#define MDBX_INTERNAL static
#else
/* Non-amalgamated build */
#define MDBX_INTERNAL
#endif /* xMDBX_ALLOY */

#if MDBX_WITHOUT_MSVC_CRT && !defined(_DEBUG) && defined(_MSC_VER) && !defined(__clang__)
#pragma check_stack(off)
#pragma runtime_checks("scu", off)
#endif /* MDBX_WITHOUT_MSVC_CRT && !_DEBUG */

/*----------------------------------------------------------------------------*/
/* Basic constants and types */

typedef struct iov_ctx iov_ctx_t;

typedef union bin128 {
  __anonymous_struct_extension__ struct {
    uint64_t x, y;
  };
  __anonymous_struct_extension__ struct {
    uint32_t a, b, c, d;
  };
  __anonymous_struct_extension__ struct {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint64_t l, h;
#elif __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    uint64_t h, l;
#else
#error "FIXME: Unsupported byte order"
#endif /* __BYTE_ORDER__ */
  };

#if defined(__SIZEOF_INT128__)
#define MDBX_HAVE_NATIVE_U128 1
  __int128_t i128;
  __uint128_t u128;
#else
#define MDBX_HAVE_NATIVE_U128 0
#endif
} bin128_t;

#include "osal/osal.h"

#include "options.h"

#include "atomics-types.h"

#include "layout-dxb.h"
#include "layout-lck.h"

#define MIN_MAPSIZE (MDBX_MIN_PAGESIZE * MIN_PAGENO)
#if IS_WINDOWS
#define MAX_MAPSIZE32 UINT32_C(0x38000000)
#else
#define MAX_MAPSIZE32 UINT32_C(0x7f000000)
#endif
#define MAX_MAPSIZE64 ((MAX_PAGENO + 1) * (uint64_t)MDBX_MAX_PAGESIZE)

#if MDBX_WORDBITS >= 64
#define MAX_MAPSIZE MAX_MAPSIZE64
#define PAGELIST_LIMIT ((size_t)MAX_PAGENO)
#else
#define MAX_MAPSIZE MAX_MAPSIZE32
#define PAGELIST_LIMIT (MAX_MAPSIZE32 / MDBX_MIN_PAGESIZE)
#endif /* MDBX_WORDBITS */

#define MEGABYTE ((size_t)1 << 20)
#define GIGABYTE ((size_t)1 << 30)

/*----------------------------------------------------------------------------*/

union logger_union {
  void *ptr;
  MDBX_debug_func fmt;
  MDBX_debug_func_nofmt nofmt;
};

struct libmdbx_globals {
  bin128_t bootid;
  unsigned sys_pagesize, sys_allocation_granularity;
  size_t assume_ram_pages, mmap_limit, reasonable_db_maxsize;
  /* The MDBX_SYSRAM_LEGACY opt-out (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/54): restores the
   * legacy host-wide report of mdbx_get_sysraminfo() instead of the values
   * clamped by the process's memory limit. Read once at the library init
   * from the environment (src/global.c, mdbx_init()). */
  /*> dist-cutoff-begin */
  /* The test suite toggles it in-process through the testing API
   * (mdbx_tst_sysram_report_legacy()). */
  /*< dist-cutoff-end */
  bool sysram_report_legacy;
  /* The cgroupfs mount root for the process's-memory-limit probe of
   * mdbx_get_sysraminfo(), nullptr = the default "/sys/fs/cgroup". */
  /*> dist-cutoff-begin */
  /* Written only through the testing API (tests/api.{h,c},
   * mdbx_tst_sysram_cgroup_root()): the seam for the tests' fake cgroupfs
   * tree, never a user-facing knob. */
  /*< dist-cutoff-end */
  const char *sys_cgroup_root;
  /* The /proc/self/cgroup file for the own-cgroup discovery of the same
   * probe, nullptr = the real file. */
  /*> dist-cutoff-begin */
  /* Written only through the testing API
   * (mdbx_tst_sysram_proc_cgroup_path()): the seam that lets the v1 and
   * hybrid legs of the sysraminfo unit run on the v2-only hosts, never a
   * user-facing knob. */
  /*< dist-cutoff-end */
  const char *sys_proc_cgroup_path;
#ifdef AT_UCACHEBSIZE
  unsigned sys_unified_cache_block;
#endif /* AT_UCACHEBSIZE */
  uint8_t sys_pagesize_ln2;
  uint8_t runtime_flags;
  uint8_t loglevel;
#if IS_WINDOWS
  bool running_under_Wine;
  DWORD thread_serial_key; /* see osal_thread_serial() */
#elif defined(__linux__) || defined(__gnu_linux__)
  bool running_on_WSL1 /* Windows Subsystem 1 for Linux */;
#ifdef ENABLE_MEMCHECK
  uint8_t running_on_Valgrind;
#endif /* ENABLE_MEMCHECK */
  uint32_t linux_kernel_version;
#endif /* Linux */
  union logger_union logger;
  osal_fastmutex_t debug_lock;
  size_t logger_buffer_size;
  char *logger_buffer;
  MDBX_panic_func panic_func; /*  Callback for assertion failures */
};

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

extern struct libmdbx_globals globals;
#if IS_WINDOWS
extern struct libmdbx_imports imports;
#endif /* Windows */

static inline unsigned mdbx_running_on_Valgrind(void) {
#ifdef ENABLE_MEMCHECK
  return globals.running_on_Valgrind;
#else
  return 0;
#endif /* ENABLE_MEMCHECK */
}

/* Whether the process is running under Wine; always false on non-Windows.
 * Used to fall back to conservative behavior where Wine's Win32 emulation
 * is incomplete (e.g. LockFileEx byte-range lock semantics). */
static inline bool mdbx_running_under_Wine(void) {
#if IS_WINDOWS
  return globals.running_under_Wine;
#else
  return false;
#endif /* Windows */
}

#include "logging_and_debug.h"

#include "utils.h"

#include "pnl.h"

#ifdef __cplusplus
}
#endif /* __cplusplus */

#define mdbx_sourcery_anchor XCONCAT(mdbx_sourcery_, MDBX_BUILD_SOURCERY)
#if defined(xMDBX_TOOLS)
extern LIBMDBX_API const char *const mdbx_sourcery_anchor;
#endif

#define MDBX_IS_ERROR(rc) ((rc) != MDBX_RESULT_TRUE && (rc) != MDBX_RESULT_FALSE)
