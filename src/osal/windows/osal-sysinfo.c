/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-sysinfo (Windows part) — system RAM info (page size, total/available pages).

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "private.h"

#include <winioctl.h>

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

  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/
/* the stage-1 capability probes of the storage and the power environment
 * (the dispatch's snapshot): everything below is __cold, unprivileged and
 * runs once per configure - see the module's header note. */

/* The write-cache query of the staged plan: one
 * IOCTL_STORAGE_QUERY_PROPERTY(StorageDeviceWriteCacheProperty) against the
 * database file's volume, user-mode by design (MS Learn, the IOCTL page).
 * FlushCacheSupported=FALSE / WriteCacheEnabled=FALSE is the standard
 * "flush is a no-op" signal; any failure leaves the answers UNKNOWN. */
__cold static void io_probe_write_cache(const MDBX_env *env, osal_io_caps_t *caps) {
  if (!env->pathname.dxb)
    return;
  pathchar_t root[MAX_PATH];
  if (!GetVolumePathNameW(env->pathname.dxb, root, ARRAY_LENGTH(root)))
    return;
  pathchar_t volume[MAX_PATH];
  if (!GetVolumeNameForVolumeMountPointW(root, volume, ARRAY_LENGTH(volume)))
    return;
  /* the volume handle: zero access is enough for the property queries */
  HANDLE h = CreateFileW(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return;

  char query_buf[offsetof(STORAGE_PROPERTY_QUERY, AdditionalParameters) + sizeof(STORAGE_WRITE_CACHE_PROPERTY)] = {0};
  STORAGE_PROPERTY_QUERY *const query = (STORAGE_PROPERTY_QUERY *)query_buf;
  query->PropertyId = StorageDeviceWriteCacheProperty;
  query->QueryType = PropertyStandardQuery;
  STORAGE_WRITE_CACHE_PROPERTY wcp = {0};
  DWORD returned = 0;
  const BOOL ok =
      DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, query, sizeof(*query), &wcp, sizeof(wcp), &returned, nullptr);
  CloseHandle(h);
  if (!ok || returned < sizeof(wcp))
    return;
  caps->probed = true;
  if (!wcp.FlushCacheSupported) {
    caps->volatile_cache = OSAL_TRIT_NO;
    caps->flush_effective = OSAL_TRIT_NO;
  } else {
    caps->volatile_cache = wcp.WriteCacheEnabled ? OSAL_TRIT_YES : OSAL_TRIT_NO;
    caps->flush_effective = OSAL_TRIT_YES;
  }
}

__cold void osal_io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
  /* the RAM disk of the staged plan, where the RAM-disk driver reports it:
     DRIVE_RAMDISK answers rule 1; a network/removable volume is distrusted
     (its cache answers are not trustworthy) */
  if (env->pathname.dxb) {
    pathchar_t root[4] = {0};
    if (GetVolumePathNameW(env->pathname.dxb, root, ARRAY_LENGTH(root))) {
      const UINT kind = GetDriveTypeW(root);
      if (kind == DRIVE_RAMDISK)
        caps->ram_backed = true;
      else if (kind == DRIVE_REMOTE || kind == DRIVE_REMOVABLE)
        caps->distrust = true;
    }
  }
  /* the power source: ACLineStatus 0 = on battery, 1 = AC, 255 = unknown -
     the unknown answer stays UNKNOWN (today's behaviour) */
  SYSTEM_POWER_STATUS sps;
  if (GetSystemPowerStatus(&sps)) {
    caps->probed = true;
    if (sps.ACLineStatus == 0)
      caps->on_battery = true;
  }
  io_probe_write_cache(env, caps);
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
