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
/* The stage-1 capability probes of the POSIX flavour; the dispatch table's
 * implementations are platform-neutral and live in src/osal/osal-io.c (the
 * primitives behind the points are the same osal calls on every platform,
 * the fail-and-retry legs included). The OSAL_IO_PROBE_BUDGET_MS budget is
 * a design constraint of the stage-1 probe set (every probe here is a
 * non-blocking read/syscall, microseconds each), not an enforced deadline
 * - an enforcement thread is the staged plan's stage-2 machinery. */

/*----------------------------------------------------------------------------*/
/* the stage-1 capability probes */

#if defined(__linux__) || defined(__gnu_linux__)

/* The tmpfs/ramfs magics of the kernel's UAPI (include/uapi/linux/magic.h);
 * spelled here for the toolchains whose headers lack them. */
#define IO_TMPFS_MAGIC 0x01021994U
#define IO_RAMFS_MAGIC 0x858458f6U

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

/* The file->whole-disk sysfs walk of the staged plan: resolve st_dev to
 * /sys/dev/block/M:m, walk up through the partition to the whole-disk
 * directory (queue/ lives only there), mark the transports whose optimistic
 * answers must not be trusted (the virtual and DM/MD stacks; the design
 * record, the transport distrust). The mechanism set is sourced in the
 * design record, the walk itself is code - any failure leaves the cache
 * answers UNKNOWN. */
static void io_probe_storage_linux(MDBX_env *env, osal_io_caps_t *caps) {
  if (env->dxb_mmap.fd == INVALID_HANDLE_VALUE)
    return;
  struct stat st;
  if (unlikely(fstat(env->dxb_mmap.fd, &st)))
    return;
  /* the /sys/dev/block/M:m node is a SYMLINK into the device tree
     (/sys/devices/.../block/sda/sda2): resolve it, then strip the last
     component (the partition) to reach the whole-disk directory - the
     queue/ attributes live only there (the staged plan's walk) */
  char node[768];
  snprintf(node, sizeof(node), "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
  char disk[512];
  const ssize_t resolved = readlink(node, disk, sizeof(disk) - 1);
  if (resolved > 0) {
    disk[resolved] = '\0';
    if (disk[0] != '/')
      snprintf(node, sizeof(node), "/sys/dev/block/%s", disk);
    else
      memcpy(node, disk, (size_t)resolved + 1);
  }
  char *const last = strrchr(node, '/');
  if (!last || !last[1])
    return;
  *last = '\0';
  strcpy(disk, node);
  char buf[64];
  char probe[600];
  snprintf(probe, sizeof(probe), "%s/queue/write_cache", disk);
  if (!io_sysfs_read(probe, buf, sizeof(buf))) {
    /* no whole-disk directory found: the slaves/ subtree marks a DM/MD
       stack, whose cache answers are not this file's own - distrust and
       stay UNKNOWN */
    snprintf(probe, sizeof(probe), "%s/slaves", disk);
    if (access(probe, F_OK) == 0) {
      caps->distrust = true;
      return;
    }
    return;
  }
  /* the virtual stack (loop, zram, md) and the USB bridges may lie about
     the caching (the design record): mark the distrust, the optimistic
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
 * battery rule stays off (the design record, "UPS is not AC"). */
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

void osal_io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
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
     trustworthy answer here, macOS stays UNKNOWN in stage 1 and the caps
     are not consumed - today's behaviour (io-dispatch.md, the known gaps
     of the staged plan). */
  (void)env;
  (void)caps;
#endif /* platform */
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
