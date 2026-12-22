/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file osal-sysinfo (POSIX part) — system RAM info (page size, total/available pages).

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "../posix/private.h"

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

#if defined(__linux__) || defined(__gnu_linux__)
static intptr_t proc_meminfo_availpages(void) {
  intptr_t availpages = -1;
  FILE *const proc_meminfo = fopen("/proc/meminfo", "r");
  if (!proc_meminfo)
    return availpages;

  char buf[64], unit[16] = {0}, *line;
  while ((line = fgets(buf, sizeof(buf), proc_meminfo)) != nullptr) {
    if (strncmp("MemAvailable:", line, 13))
      continue;
    size_t value = 0;
    if (sscanf(line + 13, "%zu %15s", &value, unit) < 1)
      availpages = -1;
    else {
      if (!unit[0] || strcasecmp(unit, "b") == 0 || strcasecmp(unit, "bytes") == 0)
        availpages = value >> globals.sys_pagesize_ln2;
      else if (strcasecmp(unit, "kb") == 0 || strcasecmp(unit, "kbytes") == 0)
        availpages = (intptr_t)(((uint64_t)value << 10) >> globals.sys_pagesize_ln2);
      else if (strcasecmp(unit, "mb") == 0 || strcasecmp(unit, "mbytes") == 0)
        availpages = (intptr_t)(((uint64_t)value << 20) >> globals.sys_pagesize_ln2);
    }
    break;
  }
  fclose(proc_meminfo);
  return availpages;
}
#endif /* Linux */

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

#if defined(__linux__) || defined(__gnu_linux__)
  struct sysinfo si;
  if (sysinfo(&si) == 0) {
    /* both totalram and freeram are in units of mem_unit bytes, which is greater than 1
     * when the corresponding values are too large to fit in 32 bits */
    if (total_pages)
      *total_pages = (intptr_t)(((uint64_t)si.totalram * si.mem_unit) >> log2page);
    if (avail_pages) {
      *avail_pages = proc_meminfo_availpages();
      if (*avail_pages < 0)
        *avail_pages = (intptr_t)(((uint64_t)si.freeram * si.mem_unit) >> log2page);
    }
    return MDBX_SUCCESS;
  }
#endif /* Linux */

  if (total_pages) {
#if defined(_SC_PHYS_PAGES)
    const intptr_t total_ram_pages = sysconf(_SC_PHYS_PAGES);
    if (total_ram_pages == -1)
      return LOG_IFERR(errno);
#elif defined(_SC_AIX_REALMEM)
    const intptr_t total_ram_Kb = sysconf(_SC_AIX_REALMEM);
    if (total_ram_Kb == -1)
      return LOG_IFERR(errno);
    const intptr_t total_ram_pages = (total_ram_Kb << 10) >> log2page;
#elif defined(HW_USERMEM) || defined(HW_PHYSMEM64) || defined(HW_MEMSIZE) || defined(HW_PHYSMEM)
    size_t ram, len = sizeof(ram);
    static const int mib[] = {CTL_HW,
#if defined(HW_USERMEM)
                              HW_USERMEM
#elif defined(HW_PHYSMEM64)
                              HW_PHYSMEM64
#elif defined(HW_MEMSIZE)
                              HW_MEMSIZE
#else
                              HW_PHYSMEM
#endif
    };
    if (sysctl(
#ifdef SYSCTL_LEGACY_NONCONST_MIB
            (int *)
#endif
                mib,
            ARRAY_LENGTH(mib), &ram, &len, nullptr, 0) != 0)
      return LOG_IFERR(errno);
    if (len != sizeof(ram))
      return LOG_IFERR(MDBX_ENOSYS);
    const intptr_t total_ram_pages = (intptr_t)(ram >> log2page);
#else
#error "FIXME: Get User-accessible or physical RAM"
#endif
    *total_pages = total_ram_pages;
    if (total_ram_pages < 1)
      return LOG_IFERR(MDBX_ENOSYS);
  }

  if (avail_pages) {
#if defined(_SC_AVPHYS_PAGES)
    const intptr_t avail_ram_pages = sysconf(_SC_AVPHYS_PAGES);
    if (avail_ram_pages == -1)
      return LOG_IFERR(errno);
#elif defined(__MACH__)
    mach_msg_type_number_t count;
    mach_port_t mport = mach_host_self();
#if defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 100600
    struct vm_statistics64 vmstat;
    count = HOST_VM_INFO64_COUNT;
    kern_return_t kerr = host_statistics64(mport, HOST_VM_INFO64, (host_info64_t)&vmstat, &count);
    const intptr_t avail_ram_pages = vmstat.free_count + vmstat.purgeable_count;
#else
    vm_statistics_data_t vmstat;
    count = HOST_VM_INFO_COUNT;
    kern_return_t kerr = host_statistics(mport, HOST_VM_INFO, (host_info_t)&vmstat, &count);
    const intptr_t avail_ram_pages = vmstat.free_count;
#endif
    mach_port_deallocate(mach_task_self(), mport);
    if (unlikely(kerr != KERN_SUCCESS))
      return LOG_IFERR(MDBX_ENOSYS);
#elif defined(VM_TOTAL) || defined(VM_METER)
    struct vmtotal info;
    size_t len = sizeof(info);
    static const int mib[] = {CTL_VM,
#if defined(VM_TOTAL)
                              VM_TOTAL
#elif defined(VM_METER)
                              VM_METER
#endif
    };
    if (sysctl(
#ifdef SYSCTL_LEGACY_NONCONST_MIB
            (int *)
#endif
                mib,
            ARRAY_LENGTH(mib), &info, &len, nullptr, 0) != 0)
      return LOG_IFERR(errno);
    if (len != sizeof(info))
      return LOG_IFERR(MDBX_ENOSYS);
    const intptr_t avail_ram_pages = info.t_free + info.t_inact / 2;
#else
#error "FIXME: Get Available RAM"
#endif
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

/* Reads a small sysfs attribute; false on any failure (the answer stays
 * UNKNOWN - the conservative default). */
__cold static bool io_sysfs_read(const char *path, char *buf, size_t buf_size) {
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

/* The file->whole-disk sysfs walk of the staged plan: resolve st_dev to
 * /sys/dev/block/M:m, walk up through the partition to the whole-disk
 * directory (queue/ lives only there), mark the transports whose optimistic
 * answers must not be trusted (the virtual and DM/MD stacks; the design
 * record, the transport distrust). The mechanism set is sourced in the
 * design record, the walk itself is code - any failure leaves the cache
 * answers UNKNOWN. */
__cold static void io_probe_storage_linux(MDBX_env *env, osal_io_caps_t *caps) {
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
__cold static void io_probe_power_linux(osal_io_caps_t *caps) {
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

__cold void osal_io_probe_target(MDBX_env *env, osal_io_caps_t *caps) {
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
