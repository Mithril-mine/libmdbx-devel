/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c (Windows part) — the dispatch table's implementations and
/// the stage-1 capability probes for the Windows flavour. The implementations
/// are thin wrappers over the existing osal primitives (the granular
/// osal_fsync()/osal_msync() legs included); the engine calls the table's
/// points (io-dispatch.md design record). The probe set is the staged
/// plan's stage 1: GetSystemPowerStatus, GetDriveTypeW and the one
/// IOCTL_STORAGE_QUERY_PROPERTY write-cache query - unprivileged, bounded by
/// OSAL_IO_PROBE_BUDGET_MS at the open, any failure leaves the tristate
/// answer UNKNOWN, which never changes behaviour.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "private.h"

#include <winioctl.h>

/*----------------------------------------------------------------------------*/
/* The stage-1 capability probes of the Windows flavour; the dispatch table's
 * implementations are platform-neutral and live in src/osal/osal-io.c (the
 * primitives behind the points are the same osal calls on every platform,
 * the fail-and-retry legs included). */

/*----------------------------------------------------------------------------*/
/* the stage-1 capability probes */

/* The write-cache query of the staged plan: one
 * IOCTL_STORAGE_QUERY_PROPERTY(StorageDeviceWriteCacheProperty) against the
 * database file's volume, user-mode by design (MS Learn, the IOCTL page).
 * FlushCacheSupported=FALSE / WriteCacheEnabled=FALSE is the standard
 * "flush is a no-op" signal; any failure leaves the answers UNKNOWN. */
static void io_probe_write_cache(const MDBX_env *env, osal_io_caps_t *caps) {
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

/* The handle read-backs of the open-mode boundary: the Windows-only ones
 * (the byte-range lock protocol's descriptor and the durable-iopath
 * read-back; the POSIX legs have no consumers for them). */

mdbx_filehandle_t osal_io_data_lock_handle(const MDBX_env *env) {
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->dxb_mmap.fd;
}

bool osal_io_durable_iopath(const MDBX_env *env) { return env->ioring.overlapped_fd != 0; }

void osal_io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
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
#endif /* Windows */
/* < dist-cutoff-end */
