/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c (POSIX part) — the dispatch table's implementations and
/// the stage-1 capability probes for the POSIX flavours. The implementations
/// are thin wrappers over the existing osal primitives: the primitive choice,
/// the handles, the fail-and-retry legs and the flush-policy elision live
/// here; the engine calls the table's points (io-dispatch.md design record).
/// The probe set is the staged plan's stage 1: unprivileged, bounded by
/// OSAL_IO_PROBE_BUDGET_MS at the open, any failure leaves the tristate
/// answer UNKNOWN, which never changes behaviour.

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"

#include <dirent.h>
#include <unistd.h>

#if defined(__linux__) || defined(__gnu_linux__)
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#endif /* Linux */
#if defined(__FreeBSD__)
#include <sys/mount.h>
#include <sys/sysctl.h>
#endif /* FreeBSD */

/*----------------------------------------------------------------------------*/
/* the dispatch table's implementations (the POSIX flavour) */

/* The stage-1 elision of the flush requests: the resolved NEVER outcome (a
 * RAM-backed target, or a device whose flush is provably a no-op) serves the
 * durability-mode flush requests as no-ops - a flush cannot persist anything
 * the RAM does not already hold, or the device holds the data once the write
 * completes (io-dispatch.md, the auto resolution). */
static bool io_flush_elided(const MDBX_env *env) {
  return env->osal_io.flush_resolved == OSAL_FLUSH_RESOLVED_NEVER;
}

/* The per-request probe stamp: every dispatch request bumps the sequence and
 * fires its COLLECT site with it, so the tests read the per-site last values
 * to prove the requests' order (the ordering point before the meta write).
 * Single writer under the write lock, no fence required. */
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

/* Reads a small sysfs attribute; false on any failure (the answer stays
 * UNKNOWN - the conservative default). */
static bool io_sysfs_read(const char *path, char *buf, size_t buf_size) {
  const int fd = open(path, O_RDONLY);
  if (unlikely(fd < 0))
    return false;
  const ssize_t got = read(fd, buf, buf_size - 1);
  close(fd);
  if (unlikely(got < 0))
    return false;
  buf[(got < (ptrdiff_t)buf_size - 1) ? got : (ptrdiff_t)buf_size - 1] = '\0';
  return true;
}

#if defined(__linux__) || defined(__gnu_linux__)

/* The tmpfs/ramfs magics of the kernel's UAPI (include/uapi/linux/magic.h);
 * spelled here for the toolchains whose headers lack them. */
#define IO_TMPFS_MAGIC 0x01021994U
#define IO_RAMFS_MAGIC 0x858458f6U

/* The file→whole-disk sysfs walk of the staged plan: resolve st_dev to
 * /sys/dev/block/M:m, walk up through the partition to the whole-disk
 * directory (queue/ lives only there), mark the transports whose optimistic
 * answers must not be trusted (the virtual and DM/MD stacks; io-dispatch.md,
 * the transport distrust). The mechanism set is sourced in io-dispatch.md,
 * the walk itself is code - any failure leaves the cache answers UNKNOWN. */
static void io_probe_storage_linux(MDBX_env *env, osal_io_caps_t *caps) {
  if (env->dxb_mmap.fd == INVALID_HANDLE_VALUE)
    return;
  struct stat st;
  if (unlikely(fstat(env->dxb_mmap.fd, &st)))
    return;
  char disk[512];
  snprintf(disk, sizeof(disk), "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
  char buf[64];
  char probe[600];
  snprintf(probe, sizeof(probe), "%s/queue/write_cache", disk);
  if (!io_sysfs_read(probe, buf, sizeof(buf))) {
    /* a partition or a stacked device: the whole-disk directory is one
       level up; the slaves/ subtree marks a DM/MD stack, whose cache
       answers are not this file's own - distrust and stay UNKNOWN */
    char *const slash = strrchr(disk, '/');
    if (!slash || slash == disk)
      return;
    *slash = '\0';
    snprintf(probe, sizeof(probe), "%s/slaves", disk);
    if (access(probe, F_OK) == 0) {
      caps->distrust = true;
      return;
    }
    snprintf(probe, sizeof(probe), "%s/queue/write_cache", disk);
    if (!io_sysfs_read(probe, buf, sizeof(buf)))
      return;
  }
  /* the virtual stack (loop, zram, md) and the USB bridges may lie about
     the caching (io-dispatch.md): mark the distrust, the optimistic
     answers of rule 2 stay unused */
  char link[512];
  const ssize_t len = readlink(disk, link, sizeof(link) - 1);
  if (len > 0) {
    link[len] = '\0';
    if (strstr(link, "/virtual/") || strstr(link, "/usb"))
      caps->distrust = true;
  }
  caps->probed = true;
  if (strcmp(buf, "write through\n") == 0) {
    caps->volatile_cache = OSAL_TRIT_NO;
    caps->flush_effective = OSAL_TRIT_NO;
  } else if (strcmp(buf, "write back\n") == 0) {
    caps->volatile_cache = OSAL_TRIT_YES;
    caps->flush_effective = OSAL_TRIT_YES;
  }
  snprintf(probe, sizeof(probe), "%s/queue/rotational", disk);
  if (io_sysfs_read(probe, buf, sizeof(buf)))
    caps->media_rotational = (strcmp(buf, "1\n") == 0);
}

/* The power-source scan of the staged plan: the Discharging status of the
 * battery-typed supplies; an UPS-typed supply means "AC may vanish", so the
 * battery rule stays off (io-dispatch.md, "UPS is not AC"). */
static void io_probe_power_linux(osal_io_caps_t *caps) {
  DIR *const dir = opendir("/sys/class/power_supply");
  if (unlikely(!dir))
    return;
  struct dirent *entry;
  while ((entry = readdir(dir)) != nullptr) {
    if (entry->d_name[0] == '.')
      continue;
    char path[300];
    char buf[64];
    snprintf(path, sizeof(path), "/sys/class/power_supply/%s/type", entry->d_name);
    if (!io_sysfs_read(path, buf, sizeof(buf)))
      continue;
    if (strcmp(buf, "UPS\n") == 0) {
      caps->ups = true;
      continue;
    }
    if (strcmp(buf, "Battery\n") != 0)
      continue;
    caps->probed = true;
    snprintf(path, sizeof(path), "/sys/class/power_supply/%s/status", entry->d_name);
    if (io_sysfs_read(path, buf, sizeof(buf)) && strcmp(buf, "Discharging\n") == 0)
      caps->on_battery = true;
  }
  closedir(dir);
}
#endif /* Linux */

static void io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
#if defined(__linux__) || defined(__gnu_linux__)
  struct statfs sfs;
  if (env->pathname.dxb && statfs(env->pathname.dxb, &sfs) == 0) {
    const uint64_t ftype = (uint64_t)sfs.f_type;
    if (ftype == IO_TMPFS_MAGIC || ftype == IO_RAMFS_MAGIC)
      caps->ram_backed = true;
  }
  io_probe_storage_linux(env, caps);
  io_probe_power_linux(caps);
#elif defined(__FreeBSD__)
  struct statfs sfs;
  if (env->pathname.dxb && statfs(env->pathname.dxb, &sfs) == 0 && strcmp(sfs.f_fstypename, "tmpfs") == 0)
    caps->ram_backed = true;
  int acline = -1;
  size_t sz = sizeof(acline);
  if (sysctlbyname("hw.acpi.acline", &acline, &sz, nullptr, 0) == 0) {
    caps->probed = true;
    if (acline == 0)
      caps->on_battery = true;
  }
#else
  /* macOS and the other POSIX flavours: the stage-1 probe set has no
     trustworthy answer here, every input stays UNKNOWN - today's behaviour
     (io-dispatch.md, the known gaps of the staged plan). */
  (void)env;
#endif /* platform */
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

#endif /* !Windows */

/*< dist-cutoff-end */
