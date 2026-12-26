/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-mmap.c (Windows part) — memory mapping: mmap/munmap/mresize/msync
/// and filesystem checks for a mapped device.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "osal/windows/private.h"

/* We use native NT APIs to setup the memory map, so that we can
 * let the DB file grow incrementally instead of always preallocating
 * the full size. These APIs are defined in <wdm.h> and <ntifs.h>
 * but those headers are meant for driver-level development and
 * conflict with the regular user-level headers, so we explicitly
 * declare them here. Using these APIs also means we must link to
 * ntdll.dll, which is not linked by default in user code. */

extern NTSTATUS NTAPI NtCreateSection(OUT PHANDLE SectionHandle, IN ACCESS_MASK DesiredAccess,
                                      IN OPTIONAL POBJECT_ATTRIBUTES ObjectAttributes,
                                      IN OPTIONAL PLARGE_INTEGER MaximumSize, IN ULONG SectionPageProtection,
                                      IN ULONG AllocationAttributes, IN OPTIONAL HANDLE FileHandle);

extern NTSTATUS NTAPI NtMapViewOfSection(IN HANDLE SectionHandle, IN HANDLE ProcessHandle, IN OUT PVOID *BaseAddress,
                                         IN ULONG_PTR ZeroBits, IN SIZE_T CommitSize,
                                         IN OUT OPTIONAL PLARGE_INTEGER SectionOffset, IN OUT PSIZE_T ViewSize,
                                         IN SECTION_INHERIT InheritDisposition, IN ULONG AllocationType,
                                         IN ULONG Win32Protect);

extern NTSTATUS NTAPI NtUnmapViewOfSection(IN HANDLE ProcessHandle, IN OPTIONAL PVOID BaseAddress);

/* Zap: Inconsistent annotation for 'NtClose'... */
MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(28251)
extern NTSTATUS NTAPI NtClose(HANDLE Handle);

extern NTSTATUS NTAPI NtAllocateVirtualMemory(IN HANDLE ProcessHandle, IN OUT PVOID *BaseAddress, IN ULONG_PTR ZeroBits,
                                              IN OUT PSIZE_T RegionSize, IN ULONG AllocationType, IN ULONG Protect);

extern NTSTATUS NTAPI NtFreeVirtualMemory(IN HANDLE ProcessHandle, IN PVOID *BaseAddress, IN OUT PSIZE_T RegionSize,
                                          IN ULONG FreeType);

#ifndef STATUS_OBJECT_NOT_EXTERNALLY_BACKED
#define STATUS_OBJECT_NOT_EXTERNALLY_BACKED ((NTSTATUS)0xC000046DL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif

#ifndef FILE_DEVICE_FILE_SYSTEM
#define FILE_DEVICE_FILE_SYSTEM 0x00000009
#endif

#ifndef FSCTL_GET_EXTERNAL_BACKING
#define FSCTL_GET_EXTERNAL_BACKING CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 196, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif

#ifndef ERROR_NOT_CAPABLE
#define ERROR_NOT_CAPABLE 775L
#endif

/*----------------------------------------------------------------------------*/

/* The write right on the section handle is needed by the WRITEMAP main view and by the alias
 * view (the MDBX_META_RW_ALIAS option on, a writable non-WRITEMAP environment), nothing else:
 * a read-only environment maps only the read-only main view and never has the alias. */
static inline bool section_write_needed(const int flags) {
  return (flags & MDBX_WRITEMAP) || (MDBX_META_RW_ALIAS && (flags & (MDBX_RDONLY | MDBX_WRITEMAP)) == 0);
}

int osal_msync(const osal_mmap_t *map, size_t length, enum osal_syncmode_bits mode_bits) {
  if (!MDBX_MMAP_NEEDS_JOLT && mode_bits == MDBX_SYNC_NONE)
    return MDBX_SUCCESS;

  if (!FlushViewOfFile(map->base, length))
    return (int)GetLastError();
  /* The flush granularity and the FlushFileBuffers() fallback live in the
   * osal_fsync() (`@anchor:windows-msync-fsync-granularity`), shared with
   * the explicit-write path instead of a second copy of the same logic. */
  return osal_fsync(map->fd, mode_bits);
}

int osal_mmap(const int flags, osal_mmap_t *map, size_t size, const size_t limit, const unsigned options,
              const pathchar_t *pathname4logging) {
  ASSERT(size <= limit);
  map->limit = 0;
  map->current = 0;
  map->base = nullptr;
  map->filesize = 0;
  map->section = nullptr;

  int err = osal_check_fs_local(map->fd, flags);
  if (unlikely(err != MDBX_SUCCESS)) {
    if (globals.running_under_Wine)
      NOTICE("%s", "Please use native Linux application or WSL at least, instead of trouble-full Wine!");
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
  } else {
    err = osal_filesize(map->fd, &map->filesize);
    VERBOSE("filesize %" PRIu64 ", err %d", map->filesize, err);
    if (err != MDBX_SUCCESS)
      return LOG_IFERR(err);
    if (map->filesize < size) {
      WARNING("file size (%zu) less than requested for mapping (%zu)", (size_t)map->filesize, size);
      size = (size_t)map->filesize;
    }
  }

  LARGE_INTEGER SectionSize;
  SectionSize.QuadPart = size;
  err = NtCreateSection(&map->section,
                        /* DesiredAccess */
                        SECTION_QUERY | SECTION_MAP_READ | SECTION_EXTEND_SIZE |
                            (section_write_needed(flags) ? SECTION_MAP_WRITE : 0),
                        /* ObjectAttributes */ nullptr,
                        /* MaximumSize (InitialSize) */ &SectionSize,
                        /* SectionPageProtection */
                        (flags & MDBX_RDONLY) ? PAGE_READONLY : PAGE_READWRITE,
                        /* AllocationAttributes */ SEC_RESERVE, map->fd);
  if (!NT_SUCCESS(err))
    return osal_ntstatus2errcode(err);

  SIZE_T ViewSize = (flags & MDBX_RDONLY) ? 0 : globals.running_under_Wine ? size : limit;
  err = NtMapViewOfSection(map->section, GetCurrentProcess(), &map->base,
                           /* ZeroBits */ 0,
                           /* CommitSize */ 0,
                           /* SectionOffset */ nullptr, &ViewSize,
                           /* InheritDisposition */ ViewUnmap,
                           /* AllocationType */ (flags & MDBX_RDONLY) ? 0 : MEM_RESERVE,
                           /* Win32Protect */
                           (flags & MDBX_WRITEMAP) ? PAGE_READWRITE : PAGE_READONLY);
  if (!NT_SUCCESS(err)) {
    NtClose(map->section);
    map->section = 0;
    map->base = nullptr;
    return osal_ntstatus2errcode(err);
  }
  ASSERT(map->base != MAP_FAILED);

  map->current = (size_t)SectionSize.QuadPart;
  map->limit = ViewSize;
  /* The RDONLY extent of the windows-readonly-mmap-extent-fixed-at-open
   * shape: the section is created with MaximumSize of the open-time size and
   * the view is mapped with ViewSize=0, i.e. the whole section - so both
   * current and limit collapse to the open-time size, and a growth committed
   * by another process stays beyond this mapping's extent. */
  VERBOSE("mmap: section %zu bytes, view %zu bytes%s", (size_t)SectionSize.QuadPart, ViewSize,
          (flags & MDBX_RDONLY) ? " (RDONLY maps the whole section)" : "");
  MPROBE_WATCH_IF(flags & MDBX_RDONLY, osal_mmap_rdonly_whole_section_view, (intptr_t)ViewSize);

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
  if (map->section) {
    NtClose(map->section);
    map->section = 0;
  }
  NTSTATUS err = NtUnmapViewOfSection(GetCurrentProcess(), map->base);
  if (!NT_SUCCESS(err))
    ERROR("Unexpected NtUnmapViewOfSection(%p, %zi) error %d", map->base, map->limit, osal_ntstatus2errcode(err));

  map->limit = 0;
  map->current = 0;
  map->base = nullptr;
}

/* The read-write alias view: a second view of the SAME file mapping object (the section that
 * dxb_mmap uses), which keeps the section alive while mapped. A non-null fixed_base requests
 * the exact address - the reattach after an un-map/remap must land there, for a writer frozen
 * by the thread-suspension of dxb_resize() may stand between two protocol stores with the
 * decoded address in a register. See osal.h for the contract. */
int osal_alias_map(const osal_mmap_t *map, size_t view_bytes, void *fixed_base, void **result_base) {
  *result_base = nullptr;
  void *base = fixed_base;
  /* view_bytes arrives pre-clamped to the section size by the caller (a view may not exceed a
   * section on Windows; only the meta region inside is ever accessed, which is always within
   * the file - the geometry lower bound is NUM_METAS pages) */
  SIZE_T ViewSize = view_bytes;
  const NTSTATUS status = NtMapViewOfSection(map->section, GetCurrentProcess(), &base,
                                             /* ZeroBits */ 0,
                                             /* CommitSize */ 0,
                                             /* SectionOffset */ nullptr, &ViewSize,
                                             /* InheritDisposition */ ViewUnmap,
                                             /* AllocationType */ 0,
                                             /* Win32Protect */ PAGE_READWRITE);
  if (!NT_SUCCESS(status))
    return osal_ntstatus2errcode(status);
  /* the second view's addresses are unknown to the tools until marked */
  VALGRIND_MAKE_MEM_DEFINED(base, view_bytes);
  MDBX_ASAN_UNPOISON_MEMORY_REGION(base, view_bytes);
  *result_base = base;
  return MDBX_SUCCESS;
}

int osal_alias_unmap(void *base, size_t view_length, size_t span_bytes, bool guarded) {
  /* the guarded shape's guards are the two adjacent reservations flanking the view at
   * base-GUARD and base+view_length (Windows cannot place a section view inside a MEM_RESERVE
   * range, so they are separate allocations); the slot's own span reservation, if any, was
   * released before the view was placed, so `span_bytes` is not needed here */
  (void)span_bytes;
  NTSTATUS status;
  if (guarded) {
    PVOID before_base = ptr_disp(base, -(ptrdiff_t)META_RW_ALIAS_GUARD_BYTES);
    SIZE_T before_size = META_RW_ALIAS_GUARD_BYTES;
    status = NtFreeVirtualMemory(GetCurrentProcess(), &before_base, &before_size, MEM_RELEASE);
    if (!NT_SUCCESS(status))
      return osal_ntstatus2errcode(status);
    PVOID after_base = ptr_disp(base, (ptrdiff_t)view_length);
    SIZE_T after_size = META_RW_ALIAS_GUARD_BYTES;
    status = NtFreeVirtualMemory(GetCurrentProcess(), &after_base, &after_size, MEM_RELEASE);
    if (!NT_SUCCESS(status))
      return osal_ntstatus2errcode(status);
  }
  status = NtUnmapViewOfSection(GetCurrentProcess(), base);
  return NT_SUCCESS(status) ? MDBX_SUCCESS : osal_ntstatus2errcode(status);
}

int osal_address_hold(uintptr_t hint, size_t bytes, void **held_base) {
  PVOID BaseAddress = (hint != 0) ? (PVOID)hint : nullptr;
  SIZE_T RegionSize = bytes;
  const NTSTATUS status =
      NtAllocateVirtualMemory(GetCurrentProcess(), &BaseAddress, 0, &RegionSize, MEM_RESERVE, PAGE_NOACCESS);
  if (!NT_SUCCESS(status))
    return osal_ntstatus2errcode(status);
  if (held_base)
    *held_base = BaseAddress;
  return MDBX_SUCCESS;
}

int osal_address_release(void *base, size_t bytes) {
  /* NtFreeVirtualMemory(MEM_RELEASE) takes BaseAddress = the allocation's base (as
   * osal_address_hold() returned it) and RegionSize = 0: with MEM_RELEASE the size must be
   * zero, for the whole allocation is freed and no partial release exists (MS Learn,
   * NtFreeVirtualMemory). That is what every caller wants, so `bytes` - the parameter the POSIX
   * twin munmaps with - is unused here. */
  (void)bytes;
  PVOID BaseAddress = base;
  SIZE_T RegionSize = 0;
  const NTSTATUS status = NtFreeVirtualMemory(GetCurrentProcess(), &BaseAddress, &RegionSize, MEM_RELEASE);
  return NT_SUCCESS(status) ? MDBX_SUCCESS : osal_ntstatus2errcode(status);
}

/* Places the alias view into a span pre-reserved by osal_address_hold(): Windows releases the
 * MEM_RESERVE span first (a section view cannot map inside a reservation) and then places the
 * view at that address - with the two flanking guard reservations, when the guarded shape is
 * requested. That the slot lands below the main mapping's base is the caller's design
 * assumption (a base-less reservation carries no documented placement), which the caller
 * re-checks after this call; the release-then-place window may also lose the range to a
 * concurrent allocation, in which case this function fails and the caller's chain falls to
 * the system choice. */
int osal_alias_place_preheld(const osal_mmap_t *map, size_t view_bytes, size_t slot_span_bytes, void *preheld,
                             bool guarded, void **result_base, size_t *placed_bytes) {
  *result_base = nullptr;
  *placed_bytes = 0;
  /* the view length is the caller's clamp (meta_rw_view_bytes() has bounded the view by the file
   * and the section sizes, a view may not exceed a section), like the POSIX twin maps the
   * caller's clamp - the placed length comes back to the caller.
   * slot_span_bytes names the reservation being released (the POSIX twin needs it for the
   * failure releases; the MEM_RELEASE below frees the whole allocation regardless) */
  (void)slot_span_bytes;
  const size_t placed = view_bytes;
  const size_t span_bytes = osal_alias_span_bytes(placed, guarded);
  int rc = osal_address_release(preheld, span_bytes);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  if (!guarded) {
    void *base = preheld;
    rc = osal_alias_map(map, placed, preheld, &base);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    *result_base = base;
    *placed_bytes = placed;
    return MDBX_SUCCESS;
  }

  void *guard_before = preheld;
  rc = osal_address_hold((uintptr_t)preheld, META_RW_ALIAS_GUARD_BYTES, nullptr);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  void *base = ptr_disp(preheld, META_RW_ALIAS_GUARD_BYTES);
  rc = osal_alias_map(map, placed, base, &base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    (void)osal_address_release(guard_before, META_RW_ALIAS_GUARD_BYTES);
    return rc;
  }
  rc = osal_address_hold((uintptr_t)ptr_disp(base, placed), META_RW_ALIAS_GUARD_BYTES, nullptr);
  if (unlikely(rc != MDBX_SUCCESS)) {
    /* the internal teardown: the view is unmapped and the before-flank released UNCONDITIONALLY,
     * so a failing teardown step neither leaks its reservation nor masks the hold failure that
     * caused this path - the teardown's statuses go to the log, the hold failure is the rc */
    const NTSTATUS unmap = NtUnmapViewOfSection(GetCurrentProcess(), base);
    if (!NT_SUCCESS(unmap))
      VERBOSE("the teardown unmap of the placed alias view failed, errcode %d", osal_ntstatus2errcode(unmap));
    LOG_IFERR(osal_address_release(guard_before, META_RW_ALIAS_GUARD_BYTES));
    return rc;
  }
  *result_base = base;
  *placed_bytes = placed;
  return MDBX_SUCCESS;
}

/* The guarded span `[guard | view | guard]`: Windows cannot place a section view inside a
 * MEM_RESERVE range (and cannot partially release one), so the guards are the two adjacent
 * inaccessible reservations with the view mapped exactly between them. A failed attempt tears
 * down its own pieces; the caller retries another hint. The view's marks are taken by the
 * osal_alias_map() inside (the tools' addresses), the PROT_NOACCESS flanks need none. */
int osal_alias_guard_map(const osal_mmap_t *map, size_t view_bytes, uintptr_t hint, void **result_base) {
  *result_base = nullptr;
  void *guard_before = nullptr;
  int rc = osal_address_hold(hint, META_RW_ALIAS_GUARD_BYTES, &guard_before);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  void *base = ptr_disp(guard_before, META_RW_ALIAS_GUARD_BYTES);
  rc = osal_alias_map(map, view_bytes, base, &base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    (void)osal_address_release(guard_before, META_RW_ALIAS_GUARD_BYTES);
    return rc;
  }

  rc = osal_address_hold((uintptr_t)ptr_disp(base, view_bytes), META_RW_ALIAS_GUARD_BYTES, nullptr);
  if (unlikely(rc != MDBX_SUCCESS)) {
    (void)osal_alias_unmap(base, view_bytes, 0, false);
    (void)osal_address_release(guard_before, META_RW_ALIAS_GUARD_BYTES);
    return rc;
  }

  *result_base = base;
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

  ASSERT(size != map->current || limit != map->limit || size < map->filesize);

  NTSTATUS status;
  LARGE_INTEGER SectionSize;
  int err;

  /* The in-place bump leg: an RDONLY mapping grows its current extent without
   * any OS call when the file already carries the data (a view cannot exceed
   * the section, so the term `limit == map->limit` is load-bearing - with the
   * collapsed open-time extent of windows-readonly-mmap-extent-fixed-at-open
   * the caller's requested limit is ABOVE map->limit and this leg is
   * unreachable). */
  VERBOSE("mresize in-place bump terms: limit==map-limit %d, size>current %d (%zu vs %zu), rdonly %d, "
          "filesize>=size %d (%" PRIu64 ")",
          limit == map->limit, size > map->current, size, map->current, (flags & MDBX_RDONLY) != 0,
          map->filesize >= size, (uint64_t)map->filesize);
  if (limit == map->limit && size > map->current) {
    if ((flags & MDBX_RDONLY) && map->filesize >= size) {
      MPROBE_WATCH(osal_mresize_rdonly_bump, (intptr_t)size);
      map->current = size;
      return MDBX_SUCCESS;
    } else if (!(flags & MDBX_RDONLY) &&
               /* workaround for Wine */ imports.NtExtendSection) {
      MPROBE_WATCH(osal_mresize_rw_section_extend, (intptr_t)size);
      /* growth rw-section */
      SectionSize.QuadPart = size;
      status = imports.NtExtendSection(map->section, &SectionSize);
      if (!NT_SUCCESS(status))
        return osal_ntstatus2errcode(status);
      map->current = size;
      if (map->filesize < size)
        map->filesize = size;
      return MDBX_SUCCESS;
    }
  }

  if (limit > map->limit) {
    VERBOSE("mresize raise: requested limit %zu above the mapping limit %zu, current %zu", limit, map->limit,
            map->current);
    err = check_mmap_limit(limit);
    if (unlikely(err != MDBX_SUCCESS))
      return err;

    /* check ability of address space for growth before unmap: the probe is fail-fast for the
     * common free case; a conflicting range with the move permission proceeds to the un-map/remap,
     * which relocates the base when the old base cannot host the new extent (the reservation below
     * conflicts, the fixed-base map view fails, and the MAY_MOVE leg re-maps elsewhere). The caller
     * strips the move permission when a relocation would be unsafe (dxb_resize()). */
    PVOID BaseAddress = (PBYTE)map->base + map->limit;
    SIZE_T RegionSize = limit - map->limit;
    status = NtAllocateVirtualMemory(GetCurrentProcess(), &BaseAddress, 0, &RegionSize, MEM_RESERVE, PAGE_NOACCESS);
    VERBOSE("mresize probe: base+%zu for %zu bytes, NTSTATUS 0x%08lx", (size_t)map->limit, (size_t)RegionSize,
            (unsigned long)status);
    if (NT_SUCCESS(status)) {
      status = NtFreeVirtualMemory(GetCurrentProcess(), &BaseAddress, &RegionSize, MEM_RELEASE);
      if (!NT_SUCCESS(status))
        return osal_ntstatus2errcode(status);
    } else if (status == (NTSTATUS) /* STATUS_CONFLICTING_ADDRESSES */ 0xC0000018) {
      MPROBE_WATCH(osal_mresize_probe_conflict, (intptr_t)limit);
      /* the growth room is occupied: nothing was reserved to release, and the un-map/remap below
       * relocates the base when the move is permitted, otherwise the refusal is immediate */
      if ((flags & MDBX_MRESIZE_MAY_MOVE) == 0) {
        MPROBE_WATCH(osal_mresize_probe_conflict_no_move, (intptr_t)limit);
        return MDBX_UNABLE_EXTEND_MAPSIZE;
      }
    } else
      return osal_ntstatus2errcode(status);
  }

  /* Windows unable:
   *  - shrink a mapped file: this is a limitation of the OS kernel itself, which cannot truncate a file while
   *    it is mapped (a mapped section cannot be resized or re-created in place), so no flag combination other
   *    than un-mapping can perform a shrink, see https://libmdbx.dqdkfa.ru/dead-github/issues/170 and
   *    https://libmdbx.dqdkfa.ru/dead-github/issues/154;
   *  - change size of mapped view;
   *  - extend read-only mapping;
   * Therefore we should unmap/map entire section. */
  if ((flags & MDBX_MRESIZE_MAY_UNMAP) == 0) {
    if (size <= map->current && limit == map->limit) {
      MPROBE_WATCH(osal_mresize_no_unmap_within_current, (intptr_t)size);
      return MDBX_SUCCESS;
    }
    /* MDBX_EPERM here means "the requested resize cannot be done without
     * un-mapping, and un-mapping is not permitted in this context" — i.e. an
     * OS/system limitation, NOT a shortage of resources (address space
     * exhaustion is reported separately as MDBX_UNABLE_EXTEND_MAPSIZE, and a
     * deferred shrink/remap caused by readers holding the remap-lock shared is
     * decided by the caller in dxb_resize()). */
    MPROBE_WATCH(osal_mresize_no_unmap_refusal, (intptr_t)size);
    VERBOSE("mresize refusal without the un-map permission: size %zu vs the view %zu, limit %zu vs %zu", size,
            map->current, limit, map->limit);
    return MDBX_EPERM;
  }

  /* Unpoisoning is required for ASAN to avoid false-positive diagnostic
   * when this memory will re-used by malloc or another mmapping.
   * See https://libmdbx.dqdkfa.ru/dead-github/pull/93#issuecomment-613687203 */
  MDBX_ASAN_UNPOISON_MEMORY_REGION(map->base, map->limit);
  /* The rollback target, saved before the un-map: the MAY_MOVE legs below clear map->base to let
   * the new view be placed anywhere, and a failure of the new placement must restore the previous
   * mapping through the existing rollback leg (below) instead of bailing out with a destroyed
   * mapping (the caller would poison the environment, see dxb_resize()). The restore itself still
   * honours MAY_MOVE: it places the view at the saved old_base only while that range is free - in
   * the race with a non-database thread the range may be taken, and a permitted move then
   * relocates the restored mapping (the conflicting-reservation and map-view legs below). */
  void *const old_base = map->base;
  /* the rollback pass (below) restores the previous mapping and must not touch the datafile */
  bool rollback = false;
  status = NtUnmapViewOfSection(GetCurrentProcess(), map->base);
  if (!NT_SUCCESS(status))
    return osal_ntstatus2errcode(status);
  /* close and zeroed old section handle */
  status = NtClose(map->section);
  map->section = nullptr;
  PVOID ReservedAddress = nullptr;
  SIZE_T ReservedSize = limit;

  if (!NT_SUCCESS(status)) {
  bailout_ntstatus:
    err = osal_ntstatus2errcode(status);
    map->base = nullptr;
    map->current = map->limit = 0;
    if (map->section) {
      NtClose(map->section);
      map->section = nullptr;
    }
    if (ReservedAddress) {
      ReservedSize = 0;
      status = NtFreeVirtualMemory(GetCurrentProcess(), &ReservedAddress, &ReservedSize, MEM_RELEASE);
      ASSERT(NT_SUCCESS(status));
      (void)status;
    }
    return err;
  }

retry_file_and_section:
  /* resizing of the file may take a while,
   * therefore we reserve address space to avoid occupy it by other threads */
  ReservedAddress = map->base;
  status = NtAllocateVirtualMemory(GetCurrentProcess(), &ReservedAddress, 0, &ReservedSize, MEM_RESERVE, PAGE_NOACCESS);
  if (!NT_SUCCESS(status)) {
    ReservedAddress = nullptr;
    if (status != (NTSTATUS) /* STATUS_CONFLICTING_ADDRESSES */ 0xC0000018)
      goto bailout_ntstatus /* no way to recovery */;

    if (flags & MDBX_MRESIZE_MAY_MOVE)
      /* the base address could be changed: the new view may be placed anywhere,
       * old_base above remembers the rollback target */
      map->base = nullptr;
  }

  /* the rollback pass never resizes the datafile, see the rollback leg below */
  if (!rollback && (flags & MDBX_RDONLY) == 0 && map->filesize != size) {
    err = osal_fsetsize(map->fd, size);
    if (err == MDBX_SUCCESS)
      map->filesize = size;
    /* ignore error, because Windows unable shrink file
     * that already mapped (by another process) */
  }

  SectionSize.QuadPart = size;
  status = NtCreateSection(&map->section,
                           /* DesiredAccess */
                           SECTION_QUERY | SECTION_MAP_READ | SECTION_EXTEND_SIZE |
                               (section_write_needed(flags) ? SECTION_MAP_WRITE : 0),
                           /* ObjectAttributes */ nullptr,
                           /* MaximumSize (InitialSize) */ &SectionSize,
                           /* SectionPageProtection */
                           (flags & MDBX_RDONLY) ? PAGE_READONLY : PAGE_READWRITE,
                           /* AllocationAttributes */ SEC_RESERVE, map->fd);

  if (!NT_SUCCESS(status))
    goto bailout_ntstatus;

  if (ReservedAddress) {
    /* release reserved address space */
    ReservedSize = 0;
    status = NtFreeVirtualMemory(GetCurrentProcess(), &ReservedAddress, &ReservedSize, MEM_RELEASE);
    ReservedAddress = nullptr;
    if (!NT_SUCCESS(status))
      goto bailout_ntstatus;
  }

retry_mapview:;
  SIZE_T ViewSize = (flags & MDBX_RDONLY) ? size : limit;
  status = NtMapViewOfSection(map->section, GetCurrentProcess(), &map->base,
                              /* ZeroBits */ 0,
                              /* CommitSize */ 0,
                              /* SectionOffset */ nullptr, &ViewSize,
                              /* InheritDisposition */ ViewUnmap,
                              /* AllocationType */ (flags & MDBX_RDONLY) ? 0 : MEM_RESERVE,
                              /* Win32Protect */
                              (flags & MDBX_WRITEMAP) ? PAGE_READWRITE : PAGE_READONLY);

  if (!NT_SUCCESS(status)) {
    if (status == (NTSTATUS) /* STATUS_CONFLICTING_ADDRESSES */ 0xC0000018 && map->base &&
        (flags & MDBX_MRESIZE_MAY_MOVE) != 0) {
      /* try remap at another base address */
      map->base = nullptr;
      goto retry_mapview;
    }
    NtClose(map->section);
    map->section = nullptr;

    if (old_base && (size != map->current || limit != map->limit)) {
      /* try remap with previously size and limit, but will return
       * MDBX_UNABLE_EXTEND_MAPSIZE on success: the previous mapping is restored
       * at the saved old_base - which the MAY_MOVE legs above may have cleared
       * from map->base - so the environment stays alive and the refusal is
       * repeatable instead of a bailout with the destroyed mapping. The retry
       * restores the mapping at the old extent, and the datafile keeps its size
       * (pass 1's extension included): a size above the mapping is the normal
       * state, the extra tail is reclaimed by the next shrink - no truncation
       * on the rollback pass, or a foreign process's committed tail would be
       * lost, for nothing maps the file here and osal_fsetsize() would succeed */
      rc = (limit > map->limit) ? MDBX_UNABLE_EXTEND_MAPSIZE : MDBX_EPERM;
      size = map->current;
      ReservedSize = limit = map->limit;
      map->base = old_base;
      rollback = true;
      /* not covered by a unit: injecting this failure needs a Windows-only fault
       * injection, the recovery leg is left to review and CI scrutiny */
      goto retry_file_and_section;
    }

    /* no way to recovery */
    goto bailout_ntstatus;
  }
  ASSERT(map->base != MAP_FAILED);

  map->current = (size_t)SectionSize.QuadPart;
  map->limit = ViewSize;

  MDBX_SUPPRESS_GOOFY_MSVC_ANALYZER(6287);
  ASSERT(rc != MDBX_SUCCESS || (map->base != nullptr && map->base != MAP_FAILED && map->current == size &&
                                map->limit == limit && map->filesize >= size));
  return rc;
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
