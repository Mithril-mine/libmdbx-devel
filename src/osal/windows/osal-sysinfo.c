/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-sysinfo (Windows part) — system RAM info (page size, total/available pages).

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "osal/windows/private.h"

/* The hard memory limit (bytes) of the current process from the job object
 * it belongs to, 0 = none: JOB_OBJECT_LIMIT_JOB_MEMORY and/or
 * JOB_OBJECT_LIMIT_PROCESS_MEMORY, whichever flag(s) say active, the smaller
 * taken. A NULL handle queries the job the calling process is associated
 * with; jobs nest since Windows 8, but whether the ancestors' limits are
 * folded into the answer is unverified - a limit above the innermost job
 * may be invisible, the same accepted limitation as the cgroup one above
 * a namespace root. These limits bound committed private memory, not the
 * file-backed pages of an MDBX_WRITEMAP mapping. */
__cold static uint64_t job_memory_limit(void) {
  BOOL in_job = FALSE;
  if (!IsProcessInJob(GetCurrentProcess(), nullptr, &in_job)) {
    WARNING("IsProcessInJob() error %d", (int)GetLastError());
    return 0;
  }
  if (!in_job)
    return 0;
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
  memset(&info, 0, sizeof(info));
  if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &info, sizeof(info), nullptr)) {
    WARNING("QueryInformationJobObject() error %d", (int)GetLastError());
    return 0;
  }
  const DWORD flags = info.BasicLimitInformation.LimitFlags;
  uint64_t limit = (flags & JOB_OBJECT_LIMIT_JOB_MEMORY) ? (uint64_t)info.JobMemoryLimit : 0;
  if ((flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) && (limit == 0 || info.ProcessMemoryLimit < limit))
    limit = (uint64_t)info.ProcessMemoryLimit;
  return limit;
}

__cold int mdbx_get_sysraminfo(intptr_t *page_size, intptr_t *total_pages, intptr_t *avail_pages) {
  if (!page_size && !total_pages && !avail_pages)
    return LOG_IFERR(MDBX_EINVAL);
  if (total_pages)
    *total_pages = -1;
  if (avail_pages)
    *avail_pages = -1;

  const intptr_t pagesize = globals.sys_pagesize;
  if (page_size)
    *page_size = pagesize;
  if (unlikely(pagesize < MDBX_MIN_PAGESIZE || !is_powerof2(pagesize)))
    return LOG_IFERR(MDBX_INCOMPATIBLE);

  /* page-size-only queries need no RAM figures and no job probe */
  if (!total_pages && !avail_pages)
    return MDBX_SUCCESS;

  const int log2page = globals.sys_pagesize_ln2;
  ASSERT(pagesize == (INT64_C(1) << log2page));
  (void)log2page;

  MEMORYSTATUSEX info;
  memset(&info, 0, sizeof(info));
  info.dwLength = sizeof(info);
  if (!GlobalMemoryStatusEx(&info))
    return LOG_IFERR((int)GetLastError());

  if (total_pages) {
    const intptr_t total_ram_pages = (intptr_t)(info.ullTotalPhys >> log2page);
    *total_pages = total_ram_pages;
    if (total_ram_pages < 1)
      return LOG_IFERR(MDBX_ENOSYS);
  }

  if (avail_pages) {
    const intptr_t avail_ram_pages = (intptr_t)(info.ullAvailPhys >> log2page);
    *avail_pages = avail_ram_pages;
    if (avail_ram_pages < 1)
      return LOG_IFERR(MDBX_ENOSYS);
  }

  if (!sysram_report_legacy()) {
    /* The job limits bound committed private memory and give no usage
     * figure to fold in, so both figures are clamped by the limit as is;
     * this also keeps avail <= total
     * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/54). The
     * narrowing is safe: a value is stored only after it is proven smaller
     * than the host figure, which fits intptr_t. */
    const uint64_t limit_bytes = job_memory_limit();
    const uint64_t limit_pages = limit_bytes >> log2page;
    if (limit_pages) {
      /* a limit below one page is skipped over: clamping to 0 pages would
       * starve the RAM-derived defaults */
      if (total_pages && (uint64_t)*total_pages > limit_pages)
        *total_pages = (intptr_t)limit_pages;
      if (avail_pages && (uint64_t)*avail_pages > limit_pages)
        *avail_pages = (intptr_t)limit_pages;
    }
  }

  return MDBX_SUCCESS;
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
