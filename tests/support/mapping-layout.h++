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
/// \file The address-space layout around a mapping whose limit raise was refused (Windows).
///
/// A raise of the mapping's limit needs the range above the view to be free; when it is not, the library
/// refuses with MDBX_UNABLE_EXTEND_MAPSIZE. On Linux the occupant is read from /proc/self/maps. On Windows
/// there is no such file and the occupant is seen only by the process that met the refusal - a CI cell for a
/// developer without Windows. A test whose raise must succeed therefore prints the layout from the failing
/// process: every region of [base - below, base + new_limit), and the probe of the raise repeated. The base
/// is printed by its address (the testing API hands it to any test); the regions as offsets from it.

#pragma once

#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#include <windows.h>

#include <psapi.h>

/* The lowest address a user mapping can occupy: the null page's allocation-granularity slot is
 * never mapped. A 32-bit process may place a mapping's base below the requested window. */
constexpr uintptr_t kLowestUserAddress = 0x10000;

/* Prints an offset from the base as "-0x.." or "+0x..". */
inline int print_mapping_offset(const intptr_t offset) {
  const uintptr_t magnitude = (offset < 0) ? uintptr_t(-(offset + 1)) + 1 : uintptr_t(offset);
  return std::printf("%c0x%" PRIxPTR, (offset < 0) ? '-' : '+', magnitude);
}

/* Resolves the backing file of a mapped region into the caller's buffer, or an empty string when
 * the region is pagefile-backed or the query fails (a failure is a diagnostic, never an error -
 * the result length is of no use here, so nothing is returned). */
inline void query_mapped_file_name(const void *region, char (&buffer)[MAX_PATH + 1]) {
  buffer[0] = '\0';
  /* the query takes the region's address as a non-const argument although it writes nothing there */
  (void)GetMappedFileNameA(GetCurrentProcess(), const_cast<void *>(region), buffer, sizeof(buffer));
}

/* Prints the regions of [base - below, base + above) as "offset..offset state protect type" (the Win32
 * MEMORY_BASIC_INFORMATION values in hexadecimal); every MEM_MAPPED region carries the name of its backing
 * file, "-" when it has none or the query failed. No-op outside Windows. */
inline void dump_mapping_layout(const char *tag, const void *base, size_t below, size_t above) {
  const uintptr_t origin = reinterpret_cast<uintptr_t>(base);
  const uintptr_t from = (origin > below + kLowestUserAddress) ? origin - below : kLowestUserAddress;
  const uintptr_t to = origin + above;
  std::printf("[%s] the base is %p, the regions of [base-%zu, base+%zu) follow as offset..offset state "
              "protect type:\n",
              tag, base, below, above);
  for (uintptr_t at = from; at < to;) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<const void *>(at), &mbi, sizeof(mbi)) != sizeof(mbi)) {
      std::printf("[%s]   ", tag);
      print_mapping_offset(intptr_t(at - origin));
      std::printf(": VirtualQuery failed, error %lu\n", (unsigned long)GetLastError());
      break;
    }
    const uintptr_t begin = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t end = begin + mbi.RegionSize;
    std::printf("[%s]   ", tag);
    print_mapping_offset(intptr_t(begin - origin));
    std::printf("..");
    print_mapping_offset(intptr_t(end - origin));
    std::printf(" state 0x%08x, protect 0x%08x, type 0x%08x", (unsigned)mbi.State, (unsigned)mbi.Protect,
                (unsigned)mbi.Type);
    if (mbi.Type == MEM_MAPPED) {
      char name[MAX_PATH + 1];
      query_mapped_file_name(mbi.BaseAddress, name);
      std::printf(" name=%s", (name[0] != '\0') ? name : "-");
    }
    std::printf("\n");
    /* a region size is never zero; the fallback keeps the loop finite should the promise break */
    at = (end > at) ? end : at + 0x1000;
  }
}

/* Call it when a raise of the limit was refused: prints the refusal verdict, the layout by
 * dump_mapping_layout() over [base - below, base + new_limit) and then reserves and releases the raise-probe
 * range [base + limit, base + new_limit) to tell whether it is free at the moment of the call. No-op
 * outside Windows. */
inline void dump_mapping_raise_refusal(const char *tag, const void *base, size_t below, size_t limit,
                                       size_t new_limit) {
  std::printf("[%s] the raise of the limit %zu -> %zu was refused; the base is %p:\n", tag, limit, new_limit, base);
  dump_mapping_layout(tag, base, below, new_limit);
  void *const probe = VirtualAlloc(reinterpret_cast<void *>(reinterpret_cast<uintptr_t>(base) + limit),
                                   new_limit - limit, MEM_RESERVE, PAGE_NOACCESS);
  if (probe) {
    std::printf("[%s]   the raise-probe range is free at the moment of this report\n", tag);
    /* the release result is discarded deliberately: a leaked probe reservation cannot alter
     * the failing ASSERT that follows this diagnostic dump, the process is about to die */
    (void)VirtualFree(probe, 0, MEM_RELEASE);
  } else {
    std::printf("[%s]   the raise-probe range is occupied at the moment of this report, error %lu\n", tag,
                (unsigned long)GetLastError());
  }
}
#else
inline void dump_mapping_layout(const char *tag, const void *base, size_t below, size_t above) {
  (void)tag;
  (void)base;
  (void)below;
  (void)above;
}
inline void dump_mapping_raise_refusal(const char *tag, const void *base, size_t below, size_t limit,
                                       size_t new_limit) {
  (void)tag;
  (void)base;
  (void)below;
  (void)limit;
  (void)new_limit;
}
#endif /* _WIN32 */
