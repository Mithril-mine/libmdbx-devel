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
/* the dispatch table's implementations (the Windows flavour) */

/* The stage-1 elision of the flush requests: the resolved NEVER outcome (a
 * RAM-disk target, or a device whose flush is provably a no-op) serves the
 * durability-mode flush requests as no-ops (io-dispatch.md, the auto
 * resolution). */
static bool io_flush_elided(const MDBX_env *env) {
  return env->osal_io.flush_resolved == OSAL_FLUSH_RESOLVED_NEVER;
}

/* The per-request probe stamp: every dispatch request bumps the sequence and
 * fires its COLLECT site with it, so the tests read the per-site last values
 * to prove the requests' order. Single writer under the write lock. */
static uint32_t io_seq_stamp(MDBX_env *env) { return ++env->osal_io.seq; }

static int io_write_pages(MDBX_env *env, iov_ctx_t *ctx) {
  MPROBE_COLLECT(osal_io_write_pages, io_seq_stamp(env));
  const osal_ioring_write_result_t r = osal_ioring_write(ctx->ior, ctx->fd);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += r.wops;
  int rc = r.err;
  MPROBE_FAULT(osal_io_write_pages_err, rc);
  return rc;
}

static int io_write_meta(MDBX_env *env, const void *buf, size_t bytes, uint64_t offset) {
  MPROBE_COLLECT(osal_io_write_meta, io_seq_stamp(env));
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += 1;
  int rc = osal_pwrite(env->fd4meta, buf, bytes, offset);
  MPROBE_FAULT(osal_io_write_meta_err, rc);
  return rc;
}

static int io_flush_after_data(MDBX_env *env, unsigned mode_bits) {
  MPROBE_COLLECT(osal_io_flush_after_data, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_data_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (io_flush_elided(env))
    return MDBX_SUCCESS;
  return osal_fsync(env->lazy_fd, mode_bits);
}

static int io_flush_after_meta(MDBX_env *env, unsigned mode_bits) {
  MPROBE_COLLECT(osal_io_flush_after_meta, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_meta_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (io_flush_elided(env))
    return MDBX_SUCCESS;
  return osal_fsync(env->lazy_fd, mode_bits);
}

static int io_kick(MDBX_env *env, size_t length_pages, unsigned mode_bits) {
  MPROBE_COLLECT(osal_io_kick, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_kick_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (env->flags & MDBX_WRITEMAP) {
    if (MDBX_ENABLE_PGOP_STAT)
      env->lck->pgops.msync.weak += (MDBX_MMAP_NEEDS_JOLT || mode_bits > MDBX_SYNC_NONE);
    return osal_msync(&env->dxb_mmap, pgno_ceil2sp_bytes(env, length_pages), mode_bits);
  }
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += (mode_bits > MDBX_SYNC_NONE);
  return osal_fsync(env->lazy_fd, mode_bits);
}

static int io_flush_whole(MDBX_env *env, mdbx_filehandle_t fd, unsigned mode_bits) {
  MPROBE_COLLECT(osal_io_flush_whole, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_whole_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  /* the elision serves the environment's own datafile alone: a copy's
     destination or another foreign file keeps the mode's flush stream */
  if (fd == env->dxb_mmap.fd && io_flush_elided(env))
    return MDBX_SUCCESS;
  return osal_fsync(fd, mode_bits);
}

static int io_set_size(MDBX_env *env, mdbx_filehandle_t fd, uint64_t bytes) {
  MPROBE_COLLECT(osal_io_set_size, io_seq_stamp(env));
  (void)env;
  int rc = osal_fsetsize(fd, bytes);
  MPROBE_FAULT(osal_io_set_size_err, rc);
  return rc;
}

static int io_msync_range(MDBX_env *env, const osal_mmap_t *map, size_t bytes, unsigned mode_bits) {
  MPROBE_COLLECT(osal_io_msync_range, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_msync_range_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  const bool is_dxb = (map == &env->dxb_mmap);
  if (is_dxb && io_flush_elided(env))
    return MDBX_SUCCESS;
  if (is_dxb && MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.msync.weak += (MDBX_MMAP_NEEDS_JOLT || mode_bits > MDBX_SYNC_NONE);
  return osal_msync(map, bytes, mode_bits);
}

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
  const BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, query, sizeof(*query), &wcp, sizeof(wcp), &returned,
                                  nullptr);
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

static void io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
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

void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  /* the dispatch table's entries: thin wrappers over the raw osal
     primitives, the flavour owns the primitive choice and the handles */
  io->write_pages = io_write_pages;
  io->write_meta = io_write_meta;
  io->flush_after_data = io_flush_after_data;
  io->flush_after_meta = io_flush_after_meta;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->set_size = io_set_size;
  io->msync_range = io_msync_range;
  io_probe_target(env, &io->caps);
}

#endif /* Windows */

/*< dist-cutoff-end */
