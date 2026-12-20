/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-mmap.c (POSIX part) — memory mapping: mmap/munmap/mresize/msync
/// and filesystem checks for a mapped device.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "../posix/private.h"

int osal_msync(const osal_mmap_t *map, size_t length, enum osal_syncmode_bits mode_bits) {
  if (!MDBX_MMAP_NEEDS_JOLT && mode_bits == MDBX_SYNC_NONE)
    return MDBX_SUCCESS;

#if defined(__linux__) || defined(__gnu_linux__)
  /* Since Linux 2.6.19, MS_ASYNC is in fact a no-op. The kernel properly
   * tracks dirty pages and flushes ones as necessary. */
  //
  // However, this behavior may be changed in custom kernels,
  // so just leave such optimization to the libc discretion.
  // NOTE: The MDBX_MMAP_NEEDS_JOLT must be defined to 1 for such cases.
  //
  // ASSERT(mdbx.linux_kernel_version > 0x02061300);
  // if (mode_bits <= MDBX_SYNC_KICK)
  //   return MDBX_SUCCESS;
#endif /* Linux */
  /* testing: the mapped-transport legs of the syscall budget, see
   * docs/engineering/io-durability.md (@anchor:io-budget-posix-writemap);
   * the size leg's fsync() is otherwise invisible to any sync-class counter */
  if (mode_bits & MDBX_SYNC_DATA)
    MPROBE_COLLECT(osal_msync_ms_sync, mode_bits);
  else
    MPROBE_COLLECT(osal_msync_ms_async, mode_bits);
  if (msync(map->base, length, (mode_bits & MDBX_SYNC_DATA) ? MS_SYNC : MS_ASYNC))
    return errno;
  if (mode_bits & MDBX_SYNC_SIZE) {
    MPROBE_COLLECT(osal_msync_size_fsync, mode_bits);
    if (fsync(map->fd))
      return errno;
  }
  return MDBX_SUCCESS;
}

int osal_mmap(const int flags, osal_mmap_t *map, size_t size, const size_t limit, const unsigned options,
              const pathchar_t *pathname4logging) {
  ASSERT(size <= limit);
  map->limit = 0;
  map->current = 0;
  map->base = nullptr;
  map->filesize = 0;

  int err = osal_check_fs_local(map->fd, flags);
  if (unlikely(err != MDBX_SUCCESS)) {
    switch (err) {
    case MDBX_RESULT_TRUE:
#if MDBX_ENABLE_NON_READONLY_EXPORT
      WARNING("%" MDBX_PRIsPATH " is exported via NFS, avoid using the file on a remote side!", pathname4logging);
      break;
#else
      ERROR("%" MDBX_PRIsPATH " is exported via NFS", pathname4logging);
      return MDBX_EREMOTE;
#endif /* MDBX_PROHIBIT_NON_READONLY_EXPORT */
    case MDBX_EREMOTE:
      ERROR("%" MDBX_PRIsPATH " is on a remote file system, the %s is required", pathname4logging, "MDBX_EXCLUSIVE");
      __fallthrough /* fall through */;
    default:
      return LOG_IFERR(err);
    }
  }

  err = check_mmap_limit(limit);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  if ((flags & MDBX_RDONLY) == 0 && (options & MMAP_OPTION_SETLENGTH) != 0) {
    err = osal_fsetsize(map->fd, size);
    VERBOSE("osal_fsetsize %zu, err %d", size, err);
    if (err != MDBX_SUCCESS)
      return LOG_IFERR(err);
    map->filesize = size;
    map->current = size;
  } else {
    err = osal_filesize(map->fd, &map->filesize);
    VERBOSE("filesize %" PRIu64 ", err %d", map->filesize, err);
    if (err != MDBX_SUCCESS)
      return LOG_IFERR(err);
    map->current = (map->filesize > limit) ? limit : (size_t)map->filesize;
  }

#ifndef MAP_TRYFIXED
#define MAP_TRYFIXED 0
#endif

#ifndef MAP_HASSEMAPHORE
#define MAP_HASSEMAPHORE 0
#endif

#ifndef MAP_CONCEAL
#define MAP_CONCEAL 0
#endif

#ifndef MAP_NOSYNC
#define MAP_NOSYNC 0
#endif

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0
#endif

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

  map->limit = limit;
retry:
  map->base = mmap(nullptr, map->limit, (flags & MDBX_WRITEMAP) ? PROT_READ | PROT_WRITE : PROT_READ,
                   MAP_SHARED | MAP_FILE | MAP_NORESERVE | (F_ISSET(flags, MDBX_UTTERLY_NOSYNC) ? MAP_NOSYNC : 0) |
                       ((options & MMAP_OPTION_SEMAPHORE) ? MAP_HASSEMAPHORE | MAP_NOSYNC : MAP_CONCEAL),
                   map->fd, 0);

  if (unlikely(map->base == MAP_FAILED)) {
    err = errno;
    ASSERT(err != 0);
    if ((RUNNING_ON_ASAN || mdbx_running_on_Valgrind()) && err == EINVAL && map->limit - map->current > MEGABYTE) {
      map->limit -= (map->limit - map->current) / 2;
      map->limit = max_unsigned(size, floor_powerof2(map->limit, MEGABYTE));
      goto retry;
    }
    map->limit = 0;
    map->current = 0;
    map->base = nullptr;
    return LOG_IFERR(err);
  }
  if (unlikely(map->limit < limit) && (RUNNING_ON_ASAN || mdbx_running_on_Valgrind()))
    NOTICE("Mapping size has been reduced from %zu to %zu for compatibility with %s", limit, map->limit,
           RUNNING_ON_VALGRIND ? "Valgrind" : "AddressSanitizer");

#ifdef MADV_DONTFORK
  if (unlikely(madvise(map->base, map->limit, MADV_DONTFORK) != 0)) {
    err = errno;
    ASSERT(err != 0);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTFORK */
#ifdef MADV_NOHUGEPAGE
  (void)madvise(map->base, map->limit, MADV_NOHUGEPAGE);
#endif /* MADV_NOHUGEPAGE */

  VALGRIND_MAKE_MEM_DEFINED(map->base, map->current);
  MDBX_ASAN_UNPOISON_MEMORY_REGION(map->base, map->current);
  return MDBX_SUCCESS;
}

void osal_munmap(osal_mmap_t *map) {
  VALGRIND_MAKE_MEM_NOACCESS(map->base, map->current);
  /* Unpoisoning is required for ASAN to avoid false-positive diagnostic
   * when this memory will re-used by malloc or another mmapping.
   * See https://libmdbx.dqdkfa.ru/dead-github/pull/93#issuecomment-613687203 */
  MDBX_ASAN_UNPOISON_MEMORY_REGION(map->base,
                                   (map->filesize && map->filesize < map->limit) ? map->filesize : map->limit);
  if (unlikely(munmap(map->base, map->limit)))
    ERROR("Unexpected munmap(%p, %zi) error %d", map->base, map->limit, errno);

  map->limit = 0;
  map->current = 0;
  map->base = nullptr;
}

/* The read-write alias view: a second MAP_SHARED mapping of the same file. A non-null
 * fixed_base is a pure hint here (POSIX never reattaches, and the hint keeps the view out of
 * the main mapping's growth room, where the mremap in place needs free space); the system
 * chooses the address otherwise. See osal.h for the contract. */
int osal_alias_map(const osal_mmap_t *map, size_t view_bytes, void *fixed_base, void **result_base) {
  *result_base = nullptr;
  /* view_bytes arrives pre-clamped to the file/section size by the caller (a view may not
   * exceed a section on Windows; only the meta region inside is ever accessed, which is always
   * within the file - the geometry lower bound is NUM_METAS pages) */
  void *const ptr = mmap(fixed_base, view_bytes, PROT_READ | PROT_WRITE,
                         MAP_SHARED | MAP_FILE | MAP_CONCEAL | MAP_NORESERVE, map->fd, 0);
  if (unlikely(ptr == MAP_FAILED))
    return LOG_IFERR(errno);

#ifdef MADV_DONTFORK
  if (unlikely(madvise(ptr, view_bytes, MADV_DONTFORK) != 0)) {
    const int err = errno;
    (void)munmap(ptr, view_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTFORK */
#ifdef MADV_NOHUGEPAGE
  (void)madvise(ptr, view_bytes, MADV_NOHUGEPAGE);
#endif /* MADV_NOHUGEPAGE */
#ifdef MADV_DONTDUMP
  if (unlikely(madvise(ptr, view_bytes, MADV_DONTDUMP) != 0)) {
    const int err = errno;
    (void)munmap(ptr, view_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTDUMP */

  /* the second view's addresses are unknown to the tools until marked */
  VALGRIND_MAKE_MEM_DEFINED(ptr, view_bytes);
  MDBX_ASAN_UNPOISON_MEMORY_REGION(ptr, view_bytes);

  *result_base = ptr;
  return MDBX_SUCCESS;
}

int osal_alias_unmap(void *base, size_t view_length, size_t span_bytes, bool guarded) {
  /* the span to free: the pre-held slot's whole reservation when the caller passes it (the
   * guarded shape maps the slot's interior, the plain one the slot itself - both begin at the
   * slot's base, and the bare reservation beyond the clamped view goes with it), otherwise the
   * guarded/plain shape's own span around the view; every range is freed exactly once */
  const size_t bytes = span_bytes ? span_bytes : osal_alias_span_bytes(view_length, guarded);
  void *const begin = guarded ? ptr_disp(base, -(ptrdiff_t)META_RW_ALIAS_GUARD_BYTES) : base;
  MDBX_ASAN_UNPOISON_MEMORY_REGION(begin, bytes);
  if (unlikely(munmap(begin, bytes)))
    return LOG_IFERR(errno);
  return MDBX_SUCCESS;
}

/* The guarded span `[guard | view | guard]`: one anonymous PROT_NONE reservation with the file
 * view mapped MAP_FIXED inside it, placed at the hint's address. */
int osal_alias_guard_map(const osal_mmap_t *map, size_t view_bytes, uintptr_t hint, void **result_base) {
  *result_base = nullptr;
  const size_t span_bytes = 2 * META_RW_ALIAS_GUARD_BYTES + view_bytes;
  void *const span = mmap((void *)hint, span_bytes, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
  if (unlikely(span == MAP_FAILED))
    return LOG_IFERR(errno);

  void *const base = ptr_disp(span, META_RW_ALIAS_GUARD_BYTES);
  void *const ptr =
      mmap(base, view_bytes, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_SHARED | MAP_FILE | MAP_NORESERVE, map->fd, 0);
  if (unlikely(ptr != base)) {
    const int err = (ptr == MAP_FAILED) ? errno : EINVAL;
    if (ptr != MAP_FAILED)
      (void)munmap(ptr, view_bytes);
    (void)munmap(span, span_bytes);
    return LOG_IFERR(err);
  }

#ifdef MADV_DONTFORK
  if (unlikely(madvise(span, span_bytes, MADV_DONTFORK) != 0)) {
    const int err = errno;
    (void)munmap(span, span_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTFORK */
#ifdef MADV_NOHUGEPAGE
  (void)madvise(span, span_bytes, MADV_NOHUGEPAGE);
#endif /* MADV_NOHUGEPAGE */
#ifdef MADV_DONTDUMP
  if (unlikely(madvise(span, span_bytes, MADV_DONTDUMP) != 0)) {
    const int err = errno;
    (void)munmap(span, span_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTDUMP */

  /* the view's addresses are unknown to the tools until marked (the span's flanks are
   * PROT_NONE and need no mark) */
  VALGRIND_MAKE_MEM_DEFINED(base, view_bytes);
  MDBX_ASAN_UNPOISON_MEMORY_REGION(base, view_bytes);

  *result_base = base;
  return MDBX_SUCCESS;
}

/* Places the alias view into a span pre-reserved by osal_address_hold(): POSIX maps the view
 * into the held reservation with MAP_FIXED - no release-remap, no race, the sanctioned
 * own-reservation pattern; the guarded shape keeps its PROT_NONE flanks (the view replaces only
 * the reservation's middle). The view length is the caller's clamp (bounded by the
 * file/section); any slot tail beyond the clamp stays a bare reservation, which is why the
 * slot's whole span arrives as slot_span_bytes and every failure path releases the slot by it. */
int osal_alias_place_preheld(const osal_mmap_t *map, size_t view_bytes, size_t slot_span_bytes, void *preheld,
                             bool guarded, void **result_base, size_t *placed_bytes) {
  *result_base = nullptr;
  *placed_bytes = 0;
  /* the view is mapped with the CALLER's clamp: the file/section bounds the view (beyond it
   * the mapping is unmappable, and that tail stays a bare reservation inside the slot - the
   * unmap releases the whole reservation, tail included) */
  const size_t map_bytes = view_bytes;
  void *const base = guarded ? ptr_disp(preheld, (ptrdiff_t)META_RW_ALIAS_GUARD_BYTES) : preheld;
  void *const ptr =
      mmap(base, map_bytes, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_SHARED | MAP_FILE | MAP_NORESERVE, map->fd, 0);
  if (unlikely(ptr != base)) {
    const int err = (ptr == MAP_FAILED) ? errno : EINVAL;
    if (ptr != MAP_FAILED)
      (void)munmap(ptr, map_bytes);
    (void)munmap(preheld, slot_span_bytes);
    return LOG_IFERR(err);
  }

#if defined(MADV_DONTFORK) || defined(MADV_NOHUGEPAGE) || defined(MADV_DONTDUMP)
  /* scoped here: the platforms defining none of the advices (macOS) must not keep the state;
   * the whole slot is advised, the bare-reservation tail included */
  const size_t span_bytes = slot_span_bytes;
#ifdef MADV_DONTFORK
  if (unlikely(madvise(preheld, span_bytes, MADV_DONTFORK) != 0)) {
    const int err = errno;
    (void)munmap(preheld, span_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTFORK */
#ifdef MADV_NOHUGEPAGE
  (void)madvise(preheld, span_bytes, MADV_NOHUGEPAGE);
#endif /* MADV_NOHUGEPAGE */
#ifdef MADV_DONTDUMP
  if (unlikely(madvise(preheld, span_bytes, MADV_DONTDUMP) != 0)) {
    const int err = errno;
    (void)munmap(preheld, span_bytes);
    return LOG_IFERR(err);
  }
#endif /* MADV_DONTDUMP */
#endif /* any of the MADV advices */

  /* the view's addresses are unknown to the tools until marked (any slot tail beyond the clamp
   * stays a bare reservation and is never accessed) */
  VALGRIND_MAKE_MEM_DEFINED(base, map_bytes);
  MDBX_ASAN_UNPOISON_MEMORY_REGION(base, map_bytes);

  *result_base = base;
  *placed_bytes = map_bytes;
  return MDBX_SUCCESS;
}

/* The POSIX twins of the Windows osal_address_hold()/release(): an anonymous PROT_NONE
 * reservation and its munmap. The system-chosen placement follows the platform's own mmap
 * policy (Linux places it top-down), which is fine for the twins' callers: on POSIX the
 * below-the-main-mapping placement is only an optimization, the geometry changes tolerate a
 * neighbor through the mremap(MAYMOVE) relocation. */
int osal_address_hold(uintptr_t hint, size_t bytes, void **held_base) {
  void *const ptr = mmap((void *)hint, bytes, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
  if (unlikely(ptr == MAP_FAILED))
    return LOG_IFERR(errno);
  *held_base = ptr;
  return MDBX_SUCCESS;
}

int osal_address_release(void *base, size_t bytes) {
  if (unlikely(munmap(base, bytes)))
    return LOG_IFERR(errno);
  return MDBX_SUCCESS;
}

int osal_mresize(const int flags, osal_mmap_t *map, size_t size, size_t limit) {
  int rc = osal_filesize(map->fd, &map->filesize);
  VERBOSE("flags 0x%x, size %zu, limit %zu, filesize %" PRIu64, flags, size, limit, map->filesize);
  ASSERT(size <= limit);
  if (rc != MDBX_SUCCESS) {
    map->filesize = 0;
    return rc;
  }

  if (flags & MDBX_RDONLY) {
    if (size > map->filesize)
      rc = MDBX_UNABLE_EXTEND_MAPSIZE;
    else if (size < map->filesize && map->filesize > limit)
      rc = MDBX_EPERM;
    /* not beyond the mapping as it is now, since growing it below may fail */
    const size_t mapped = (limit < map->limit) ? limit : map->limit;
    map->current = (map->filesize > mapped) ? mapped : (size_t)map->filesize;
  } else {
    if (map->filesize != size) {
      if (size > map->filesize) {
        rc = osal_fsetsize(map->fd, size);
        VERBOSE("osal_fsetsize-%s %zu, err %d", "extend", size, rc);
      } else if (flags & MDBX_MRESIZE_MAY_SHRINK) {
        rc = osal_fsetsize(map->fd, size);
        VERBOSE("osal_fsetsize-%s %zu, err %d", "shrink", size, rc);
      }
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
      map->filesize = size;
    }

    if (map->current > size) {
      /* Clearing asan's bitmask for the region which released in shrinking,
       * since:
       *  - after the shrinking we will get an exception when accessing
       *    this region and (therefore) do not need the help of ASAN.
       *  - this allows us to clear the mask only within the file size
       *    when closing the mapping. */
      MDBX_ASAN_UNPOISON_MEMORY_REGION(ptr_disp(map->base, size),
                                       ((map->current < map->limit) ? map->current : map->limit) - size);
    }
    map->current = (size < map->limit) ? size : map->limit;
  }

  if (limit == map->limit)
    return rc;

  if (limit < map->limit) {
    /* unmap an excess at end of mapping. */
    // coverity[offset_free : FALSE]
    if (unlikely(munmap(ptr_disp(map->base, limit), map->limit - limit))) {
      ASSERT(errno != 0);
      return errno;
    }
    map->limit = limit;
    return rc;
  }

  int err = check_mmap_limit(limit);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  ASSERT(limit > map->limit);
  void *ptr = MAP_FAILED;

#if (defined(__linux__) || defined(__gnu_linux__)) && defined(_GNU_SOURCE)
  int mremap_injected = 0;
  /* testing: fail as mremap() with this errno, e.g. EFAULT when the mapping spans several areas */
  MPROBE_FAULT(mresize_mremap_errno, mremap_injected);
  if (unlikely(mremap_injected))
    errno = mremap_injected;
  else
    ptr = mremap(map->base, map->limit, limit,
#if defined(MREMAP_MAYMOVE)
                 (flags & MDBX_MRESIZE_MAY_MOVE) ? MREMAP_MAYMOVE :
#endif /* MREMAP_MAYMOVE */
                                                 0);
  if (ptr == MAP_FAILED) {
    err = errno;
    ASSERT(err != 0);
    switch (err) {
    default:
      return err;
    case 0 /* paranoia */:
    case EAGAIN:
    case ENOMEM:
      return MDBX_UNABLE_EXTEND_MAPSIZE;
    case EFAULT /* MADV_DODUMP / MADV_DONTDUMP are mixed for mmap-range */:
      break;
    }
  }
#endif /* Linux & _GNU_SOURCE */

  const unsigned mmap_flags =
      MAP_CONCEAL | MAP_SHARED | MAP_FILE | MAP_NORESERVE | (F_ISSET(flags, MDBX_UTTERLY_NOSYNC) ? MAP_NOSYNC : 0);
  const unsigned mmap_prot = (flags & MDBX_WRITEMAP) ? PROT_READ | PROT_WRITE : PROT_READ;

  if (ptr == MAP_FAILED) {
    /* Try to mmap additional space beyond the end of mapping. */
    ptr = mmap(ptr_disp(map->base, map->limit), limit - map->limit, mmap_prot, mmap_flags | MAP_FIXED_NOREPLACE,
               map->fd, map->limit);
    if (ptr == ptr_disp(map->base, map->limit))
      /* успешно прилепили отображение в конец */
      ptr = map->base;
    else if (ptr != MAP_FAILED) {
      /* the desired address is busy, unmap unsuitable one */
      if (unlikely(munmap(ptr, limit - map->limit))) {
        ASSERT(errno != 0);
        return errno;
      }
      ptr = MAP_FAILED;
    } else {
      err = errno;
      ASSERT(err != 0);
      switch (err) {
      default:
        return err;
      case 0 /* paranoia */:
      case EAGAIN:
      case ENOMEM:
        return MDBX_UNABLE_EXTEND_MAPSIZE;
      case EEXIST: /* address busy */
      case EINVAL: /* kernel don't support MAP_FIXED_NOREPLACE */
        break;
      }
    }
  }

  if (ptr == MAP_FAILED) {
    /* unmap and map again whole region */
    if ((flags & MDBX_MRESIZE_MAY_UNMAP) == 0) {
      /* TODO: Perhaps here it is worth to implement suspend/resume threads
       * and perform unmap/map as like for Windows. */
      return MDBX_UNABLE_EXTEND_MAPSIZE;
    }

    int mmap_injected = 0;
    /* testing: fail as mmap() of the whole range with this errno, e.g. ENOMEM without address space for it;
     * evaluated before the munmap(), so the probe bus cannot take the unmapped range */
    MPROBE_FAULT(mresize_mmap_errno, mmap_injected);

    if (unlikely(munmap(map->base, map->limit))) {
      ASSERT(errno != 0);
      return errno;
    }

    if (unlikely(mmap_injected))
      errno = mmap_injected;
    else
      // coverity[pass_freed_arg : FALSE]
      ptr = mmap(map->base, limit, mmap_prot,
                 (flags & MDBX_MRESIZE_MAY_MOVE) ? mmap_flags
                                                 : mmap_flags | (MAP_FIXED_NOREPLACE ? MAP_FIXED_NOREPLACE : MAP_FIXED),
                 map->fd, 0);
    if (MAP_FIXED_NOREPLACE != 0 && MAP_FIXED_NOREPLACE != MAP_FIXED && unlikely(ptr == MAP_FAILED) &&
        !(flags & MDBX_MRESIZE_MAY_MOVE) && errno == /* kernel don't support MAP_FIXED_NOREPLACE */ EINVAL)
      // coverity[pass_freed_arg : FALSE]
      ptr = mmap(map->base, limit, mmap_prot, mmap_flags | MAP_FIXED, map->fd, 0);

    if (unlikely(ptr == MAP_FAILED)) {
      /* try to restore prev mapping */
      // coverity[pass_freed_arg : FALSE]
      ptr = mmap(map->base, map->limit, mmap_prot,
                 (flags & MDBX_MRESIZE_MAY_MOVE) ? mmap_flags
                                                 : mmap_flags | (MAP_FIXED_NOREPLACE ? MAP_FIXED_NOREPLACE : MAP_FIXED),
                 map->fd, 0);
      if (MAP_FIXED_NOREPLACE != 0 && MAP_FIXED_NOREPLACE != MAP_FIXED && unlikely(ptr == MAP_FAILED) &&
          !(flags & MDBX_MRESIZE_MAY_MOVE) && errno == /* kernel don't support MAP_FIXED_NOREPLACE */ EINVAL)
        // coverity[pass_freed_arg : FALSE]
        ptr = mmap(map->base, map->limit, mmap_prot, mmap_flags | MAP_FIXED, map->fd, 0);
      if (unlikely(ptr == MAP_FAILED)) {
        VALGRIND_MAKE_MEM_NOACCESS(map->base, map->current);
        /* Unpoisoning is required for ASAN to avoid false-positive diagnostic
         * when this memory will re-used by malloc or another mmapping.
         * See https://libmdbx.dqdkfa.ru/dead-github/pull/93#issuecomment-613687203 */
        MDBX_ASAN_UNPOISON_MEMORY_REGION(map->base, (map->current < map->limit) ? map->current : map->limit);
        map->limit = 0;
        map->current = 0;
        map->base = nullptr;
        ASSERT(errno != 0);
        return errno;
      }
      rc = MDBX_UNABLE_EXTEND_MAPSIZE;
      limit = map->limit;
      size = map->current /* clamped to the old limit above, the mapping did not grow */;
    }
  }

  ASSERT(ptr && ptr != MAP_FAILED);
  if (map->base != ptr) {
    VALGRIND_MAKE_MEM_NOACCESS(map->base, map->current);
    /* Unpoisoning is required for ASAN to avoid false-positive diagnostic
     * when this memory will re-used by malloc or another mmapping.
     * See
     * https://libmdbx.dqdkfa.ru/dead-github/pull/93#issuecomment-613687203
     */
    MDBX_ASAN_UNPOISON_MEMORY_REGION(map->base, (map->current < map->limit) ? map->current : map->limit);

    VALGRIND_MAKE_MEM_DEFINED(ptr, map->current);
    MDBX_ASAN_UNPOISON_MEMORY_REGION(ptr, map->current);
    map->base = ptr;
  }
  map->limit = limit;
  map->current = size;

#ifdef MADV_DONTFORK
  if (unlikely(madvise(map->base, map->limit, MADV_DONTFORK) != 0)) {
    ASSERT(errno != 0);
    return errno;
  }
#endif /* MADV_DONTFORK */
#ifdef MADV_NOHUGEPAGE
  (void)madvise(map->base, map->limit, MADV_NOHUGEPAGE);
#endif /* MADV_NOHUGEPAGE */

  /* Zap: Redundant code */
  MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(6287);
  ASSERT(rc != MDBX_SUCCESS || (map->base != nullptr && map->base != MAP_FAILED && map->current == size &&
                                map->limit == limit && map->filesize >= size));
  return rc;
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
