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

/* Reads one unsigned decimal from a one-line cgroupfs file: the trailing
 * whitespace is stripped, the unlimited sentinel is the exact "max" token
 * (not any max-prefixed string), any other non-numeric content yields
 * nothing. */
__cold static bool cgroup_read_value(const char *path, uint64_t *out) {
  FILE *const file = fopen(path, "r");
  if (!file)
    return false;
  char buf[64];
  const bool got = fgets(buf, sizeof(buf), file) != nullptr;
  fclose(file);
  if (!got)
    return false;
  buf[strcspn(buf, " \t\r\n")] = 0;
  if (strcmp(buf, "max") == 0) {
    *out = UINT64_MAX;
    return true;
  }
  if (buf[0] < '0' || buf[0] > '9')
    return false;
  *out = strtoull(buf, nullptr, 10);
  return true;
}

/* Reads one "key value" line of a flat-keyed file (memory.stat). */
__cold static bool cgroup_read_keyed(const char *path, const char *key, uint64_t *out) {
  FILE *const file = fopen(path, "r");
  if (!file)
    return false;
  char line[256];
  const size_t key_length = strlen(key);
  bool got = false;
  while (!got && fgets(line, sizeof(line), file) != nullptr) {
    if (strncmp(key, line, key_length) == 0 && line[key_length] == ' ') {
      *out = strtoull(line + key_length + 1, nullptr, 10);
      got = true;
    }
  }
  fclose(file);
  return got;
}

/* The cgroup path of the current process in one hierarchy of
 * /proc/self/cgroup: the unified "0::" line for cgroups v2, the line whose
 * comma-separated controller list contains "memory" for cgroups v1. No
 * warning here: an unreadable /proc/self/cgroup fails both hierarchies,
 * and the both-fail decision of process_memory_limit() reports that - once
 * per process. */
__cold static bool cgroup_own_path(char *path, size_t size, const bool unified) {
  FILE *const file = fopen("/proc/self/cgroup", "r");
  if (!file)
    return false;
  char line[4096];
  bool found = false;
  while (!found && fgets(line, sizeof(line), file) != nullptr) {
    const char *from = nullptr;
    if (unified) {
      if (strncmp(line, "0::", 3) == 0)
        from = line + 3;
    } else {
      const char *const first = strchr(line, ':');
      const char *const second = first ? strchr(first + 1, ':') : nullptr;
      if (first && second) {
        for (const char *token = first + 1; token < second;) {
          const char *const comma = (const char *)memchr(token, ',', (size_t)(second - token));
          const size_t length = (comma ? comma : second) - token;
          if (length == 6 && memcmp(token, "memory", 6) == 0) {
            from = second + 1;
            break;
          }
          token = comma ? comma + 1 : second;
        }
      }
    }
    if (from) {
      snprintf(path, size, "%.*s", (int)strcspn(from, "\n"), from);
      found = true;
    }
  }
  fclose(file);
  return found;
}

/* cgroups v2: the smallest numeric memory.max along the own cgroup path up
 * to the mount root, where "max" means no limit at the level. found =
 * whether the hierarchy yields an answer at all, numeric = whether a real
 * numeric limit was seen: a literal "0" is a kernel-accepted zero-byte
 * limit, it is a candidate like any numeric value and is never replaced by
 * an ancestor (the walk takes the smaller numeric value), while the
 * unlimited answers are no candidates. The walk runs from the own level
 * upward, so on equal numeric limits the descendant wins the tie and keeps
 * its usage reading. The usage and the reclaimable file pages are read
 * where the binding limit sits, for an ancestor's limit covers its whole
 * subtree. Inside a container with a private cgroup namespace the own path
 * is "/" and the files are the container's own, so the walk works
 * unchanged; a limit set above the namespace root is invisible from inside
 * it, the same accepted limitation as the JVM's implementation has. */
__cold static uint64_t cgroup_v2_limit(const char *root, bool *found, bool *numeric, uint64_t *usage,
                                       uint64_t *reclaimable) {
  char rel[4096];
  *found = false;
  *numeric = false;
  if (!cgroup_own_path(rel, sizeof(rel), true))
    return 0;
  uint64_t limit = 0;
  for (;;) {
    /* the plain concatenation: the own path is "/" or "/dir/subdir" */
    const char *const sub = (rel[1] ? rel : "");
    char file[sizeof(rel) + 128];
    snprintf(file, sizeof(file), "%s%s/memory.max", root, sub);
    uint64_t value;
    if (cgroup_read_value(file, &value)) {
      *found = true;
      if (value != UINT64_MAX && (!*numeric || value < limit)) {
        *numeric = true;
        limit = value;
        snprintf(file, sizeof(file), "%s%s/memory.current", root, sub);
        if (!cgroup_read_value(file, usage)) {
          *usage = 0;
          WARNING("unreadable %s", file);
        }
        snprintf(file, sizeof(file), "%s%s/memory.stat", root, sub);
        if (!cgroup_read_keyed(file, "inactive_file", reclaimable)) {
          *reclaimable = 0;
          WARNING("unreadable %s", file);
        }
      }
    }
    char *const slash = strrchr(rel, '/');
    if (!slash || slash == rel) {
      if (rel[1] == '\0')
        break; /* the mount root has been processed */
      strcpy(rel, "/");
      continue;
    }
    *slash = '\0';
  }
  return limit;
}

/* cgroups v1: the hierarchical_memory_limit of the memory hierarchy already
 * folds in every ancestor; the layout is the canonical "<root>/memory/<own>"
 * of systemd - a controller mounted directly at the mount root is missed.
 * The kernel reports "no limit" as PAGE_COUNTER_MAX pages rounded to the
 * page size, so values of 2^62 and above mean unlimited. On the 32-bit
 * kernels the same sentinel is smaller, PAGE_COUNTER_MAX << PAGE_SHIFT ≈
 * 2^43, below this threshold - such an "unlimited" is taken for a ~8 TiB
 * limit, which is harmless: the clamp reports the smaller of the host RAM
 * and the limit, and a 32-bit host's RAM (PAE, up to 64 GiB) never reaches
 * it. found = whether the hierarchy yields an answer, seen = whether it
 * exists for this process at all (its unreadable memory.stat is reported by
 * the both-fail decision of process_memory_limit() when it matters there,
 * not here), numeric = whether a real numeric limit was seen. */
__cold static uint64_t cgroup_v1_limit(const char *root, bool *found, bool *seen, bool *numeric, uint64_t *usage,
                                       uint64_t *reclaimable) {
  char rel[4096];
  *found = false;
  *seen = false;
  *numeric = false;
  if (!cgroup_own_path(rel, sizeof(rel), false))
    return 0;
  *seen = true;
  const char *const sub = (rel[1] ? rel : "");
  char file[sizeof(rel) + 160];
  snprintf(file, sizeof(file), "%s/memory%s/memory.stat", root, sub);
  uint64_t limit;
  if (!cgroup_read_keyed(file, "hierarchical_memory_limit", &limit))
    return 0;
  *found = true;
  if (limit >= (UINT64_C(1) << 62))
    return 0; /* the kernel's PAGE_COUNTER_MAX "unlimited" */
  *numeric = true;
  if (!cgroup_read_keyed(file, "total_inactive_file", reclaimable)) {
    *reclaimable = 0;
    WARNING("unreadable %s", file);
  }
  snprintf(file, sizeof(file), "%s/memory%s/memory.usage_in_bytes", root, sub);
  if (!cgroup_read_value(file, usage)) {
    *usage = 0;
    WARNING("unreadable %s", file);
  }
  return limit;
}

/* The hard memory limit (bytes) of the current process from the Linux
 * cgroups, 0 = no limit: both hierarchies are probed and the smaller of
 * the determined numeric limits is taken, for both are hard limits on the
 * same process and on a hybrid v1+v2 host it may sit in either of them.
 * memory.high and RLIMIT_AS are deliberate neither: a throttling threshold
 * and an address-space limit are not hard memory limits. The mount root is
 * "/sys/fs/cgroup", overridden only through the testing API
 * (globals.sys_cgroup_root via mdbx_tst_sysram_cgroup_root()) - the
 * test-suite's seam for a fake cgroupfs tree. */
__cold static uint64_t process_memory_limit(uint64_t *usage, uint64_t *reclaimable) {
  const char *root = globals.sys_cgroup_root;
  if (!root || !*root)
    root = "/sys/fs/cgroup";
  bool found_v2 = false, numeric_v2 = false, found_v1 = false, seen_v1 = false, numeric_v1 = false;
  uint64_t usage_v2 = 0, reclaimable_v2 = 0, usage_v1 = 0, reclaimable_v1 = 0;
  const uint64_t limit_v2 = cgroup_v2_limit(root, &found_v2, &numeric_v2, &usage_v2, &reclaimable_v2);
  const uint64_t limit_v1 = cgroup_v1_limit(root, &found_v1, &seen_v1, &numeric_v1, &usage_v1, &reclaimable_v1);
  if (!found_v2 && !found_v1) {
    /* Neither hierarchy yields an answer: the host-wide figures stand. The
     * warning is one-shot per process - the probe runs on every public
     * mdbx_get_sysraminfo() query, the env open and the readahead verdicts
     * among them, so a cgroup-less host must not flood the log (the
     * probe-bus lazy-init pattern). The
     * discovery failures (no own-hierarchy line, an unreadable v1
     * memory.stat) are reported here, once, only when they affect the
     * outcome; the binding level's usage sub-file failures always warn, for
     * there the limit is determined but its state is partially unknown. */
    static mdbx_atomic_uint32_t warned;
    if (0 == atomic_load32(&warned, mo_Relaxed)) {
      atomic_store32(&warned, 1, mo_Relaxed);
      if (seen_v1)
        WARNING("cgroups v1 memory.stat unreadable under \"%s\"", root);
      else
        WARNING("the process's memory limit cannot be determined at \"%s\"", root);
    }
    return 0;
  }
  /* the smaller numeric limit is the effective one: the unlimited answers
   * ("max", the v1 sentinel) are no candidates, and a literal "0" is the
   * real zero-byte one that stays a candidate (the sub-page floor of
   * sysram_apply_process_limit() is what ignores it) */
  const bool v2_candidate = found_v2 && numeric_v2;
  const bool v1_candidate = found_v1 && numeric_v1;
  if (v1_candidate && (!v2_candidate || limit_v1 <= limit_v2)) {
    *usage = usage_v1;
    *reclaimable = reclaimable_v1;
    return limit_v1;
  }
  if (v2_candidate) {
    *usage = usage_v2;
    *reclaimable = reclaimable_v2;
    return limit_v2;
  }
  return 0;
}
#endif /* Linux (the cgroups probe) */

/* The host-wide RAM figures (pages), before any process's-memory-limit
 * clamp: the total from sysinfo() with the sysconf()/sysctl() arms as the
 * fallbacks, the available figure from /proc/meminfo's MemAvailable with
 * the freeram fallback. The consumers that budget live memory (the
 * automatic MDBX_opt_txn_dp_limit, the readahead verdicts) reach these
 * through mdbx_get_sysraminfo(), which applies the process limit on top;
 * the RAM-derived default geometry (assume_ram_pages(), src/global.c) uses
 * this helper directly - a database file need not fit in RAM, so the limit
 * must not shrink the default geo.upper (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1258). */
__cold int osal_sysram_host_pages(intptr_t *total_pages, intptr_t *avail_pages) {
#if defined(__linux__) || defined(__gnu_linux__)
  struct sysinfo si;
  if (sysinfo(&si) == 0) {
    /* both totalram and freeram are in units of mem_unit bytes, which is greater than 1
     * when the corresponding values are too large to fit in 32 bits */
    const int log2page = globals.sys_pagesize_ln2;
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
      return errno;
#elif defined(_SC_AIX_REALMEM)
    const intptr_t total_ram_Kb = sysconf(_SC_AIX_REALMEM);
    if (total_ram_Kb == -1)
      return errno;
    const intptr_t total_ram_pages = (total_ram_Kb << 10) >> globals.sys_pagesize_ln2;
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
      return errno;
    if (len != sizeof(ram))
      return MDBX_ENOSYS;
    const intptr_t total_ram_pages = (intptr_t)(ram >> globals.sys_pagesize_ln2);
#else
#error "FIXME: Get User-accessible or physical RAM"
#endif
    *total_pages = total_ram_pages;
    if (total_ram_pages < 1)
      return MDBX_ENOSYS;
  }

  if (avail_pages) {
#if defined(_SC_AVPHYS_PAGES)
    const intptr_t avail_ram_pages = sysconf(_SC_AVPHYS_PAGES);
    if (avail_ram_pages == -1)
      return errno;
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
      return MDBX_ENOSYS;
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
      return errno;
    if (len != sizeof(info))
      return MDBX_ENOSYS;
    const intptr_t avail_ram_pages = info.t_free + info.t_inact / 2;
#else
#error "FIXME: Get Available RAM"
#endif
    *avail_pages = avail_ram_pages;
    if (avail_ram_pages < 1)
      return MDBX_ENOSYS;
  }

  return MDBX_SUCCESS;
}

#if defined(__linux__) || defined(__gnu_linux__)

/* Clamps the host-wide RAM figures (pages) by the process's hard memory
 * limit: total = min(host, limit), avail = min(host, limit - (usage -
 * reclaimable)), the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/54's recipe. The
 * (usage - reclaimable) term is the cgroup counterpart of the host
 * MemAvailable-vs-MemFree distinction (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/46): the file cache
 * the kernel reclaims first must not make the estimate under-report the room
 * left within the limit. No limit found means no clamp (the host figures
 * stand), with the WARNING from process_memory_limit() when neither
 * hierarchy yields an answer. */
__cold static void sysram_apply_process_limit(intptr_t *total_pages, intptr_t *avail_pages) {
  const int log2page = globals.sys_pagesize_ln2;
  uint64_t usage = 0, reclaimable = 0;
  const uint64_t limit_bytes = process_memory_limit(&usage, &reclaimable);
  if (!limit_bytes)
    return;
  const uint64_t limit_pages = limit_bytes >> log2page;
  if (!limit_pages)
    return; /* a limit below one page: clamping would starve the RAM-derived defaults with 0 pages */
  const uint64_t used_bytes = (usage > reclaimable) ? usage - reclaimable : 0;
  const uint64_t avail_pages64 = (used_bytes < limit_bytes) ? (limit_bytes - used_bytes) >> log2page : 0;
  /* the narrowing is safe: a value is stored only after it is proven smaller
   * than the host figure, which fits intptr_t */
  if (total_pages && (uint64_t)*total_pages > limit_pages)
    *total_pages = (intptr_t)limit_pages;
  if (avail_pages && (uint64_t)*avail_pages > avail_pages64)
    *avail_pages = (intptr_t)avail_pages64;
}

/* The process's-memory-limit clamp of the host-wide figures, the platform
 * hook of src/osal/osal.h: the Linux arm probes the cgroups and consults
 * the MDBX_SYSRAM_LEGACY opt-out, the non-Linux POSIX arms carry no such
 * probe and the hook is a no-op - so the public call site stays
 * conditional-free (the root AGENTS.md, "Preprocessor"). */
__cold void osal_sysram_apply_process_limit(intptr_t *total_pages, intptr_t *avail_pages) {
  if (!sysram_report_legacy())
    sysram_apply_process_limit(total_pages, avail_pages);
}
#else
/* The non-Linux POSIX arms carry no process's-memory-limit probe: the
 * hook is a no-op. */
__cold void osal_sysram_apply_process_limit(intptr_t *total_pages, intptr_t *avail_pages) {
  (void)total_pages;
  (void)avail_pages;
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

  /* page-size-only queries need no RAM figures, and the limit probe below
   * costs several file reads: nothing to do for them */
  if (!total_pages && !avail_pages)
    return MDBX_SUCCESS;

  ASSERT(pagesize == (INT64_C(1) << globals.sys_pagesize_ln2));

  const int err = osal_sysram_host_pages(total_pages, avail_pages);
  if (unlikely(err != MDBX_SUCCESS))
    return LOG_IFERR(err);

  osal_sysram_apply_process_limit(total_pages, avail_pages);
  return MDBX_SUCCESS;
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
