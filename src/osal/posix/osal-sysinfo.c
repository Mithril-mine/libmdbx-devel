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
 * (not any max-prefixed string), any other non-numeric content yields no
 * value. Returns MDBX_SUCCESS with *out set, MDBX_ENOFILE when the file
 * does not exist - a missing knob means "no limit at the level", not a
 * failure - and MDBX_ENOSYS for any other read or parsage failure. */
__cold static int cgroup_read_value(const char *path, uint64_t *out) {
  FILE *const file = fopen(path, "r");
  if (!file)
    return (errno == ENOENT) ? MDBX_ENOFILE : MDBX_ENOSYS;
  char buf[64];
  const bool got = fgets(buf, sizeof(buf), file) != nullptr;
  fclose(file);
  if (!got)
    return MDBX_ENOSYS;
  buf[strcspn(buf, " \t\r\n")] = 0;
  if (strcmp(buf, "max") == 0) {
    *out = UINT64_MAX;
    return MDBX_SUCCESS;
  }
  if (buf[0] < '0' || buf[0] > '9')
    return MDBX_ENOSYS;
  /* the strict numeric parse: a partial number ("12x") or an out-of-range
   * one is an unparsable source, not a silently truncated value (the
   * mdbx.h contract warns for it once) */
  char *end = nullptr;
  errno = 0;
  const unsigned long long value = strtoull(buf, &end, 10);
  if (errno == ERANGE || *end != '\0')
    return MDBX_ENOSYS;
  *out = value;
  return MDBX_SUCCESS;
}

/* Reads one "key value" line of a flat-keyed file (memory.stat), with the
 * same MDBX_SUCCESS/MDBX_ENOFILE/MDBX_ENOSYS contract as
 * cgroup_read_value() above; a file read but lacking the key is an
 * MDBX_ENOSYS. */
__cold static int cgroup_read_keyed(const char *path, const char *key, uint64_t *out) {
  FILE *const file = fopen(path, "r");
  if (!file)
    return (errno == ENOENT) ? MDBX_ENOFILE : MDBX_ENOSYS;
  char line[256];
  const size_t key_length = strlen(key);
  while (fgets(line, sizeof(line), file) != nullptr) {
    if (strncmp(key, line, key_length) == 0 && line[key_length] == ' ') {
      /* the strict numeric parse, as cgroup_read_value() above: the value
       * may be followed by whitespace only */
      const char *const text = line + key_length + 1;
      char *end = nullptr;
      errno = 0;
      const unsigned long long value = strtoull(text, &end, 10);
      while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')
        ++end;
      if (errno == ERANGE || end == text || *end != '\0') {
        fclose(file);
        return MDBX_ENOSYS;
      }
      *out = value;
      fclose(file);
      return MDBX_SUCCESS;
    }
  }
  fclose(file);
  return MDBX_ENOSYS;
}

/* The cgroup path of the current process in one hierarchy of
 * /proc/self/cgroup: the unified "0::" line for cgroups v2, the line whose
 * comma-separated controller list contains "memory" for cgroups v1. */
/* > dist-cutoff-begin */
/* The file is the testing API's seam (globals.sys_proc_cgroup_path via
 * mdbx_tst_sysram_proc_cgroup_path()), nullptr = the real
 * /proc/self/cgroup. */
/* < dist-cutoff-end */
/* No warning here: an unreadable /proc/self/cgroup fails both hierarchies,
 * and the both-fail decision of process_memory_limit() reports that - once
 * per process. */
__cold static bool cgroup_own_path(char *path, size_t size, const bool unified) {
  const char *const proc_cgroup_path = (globals.sys_proc_cgroup_path && *globals.sys_proc_cgroup_path)
                                           ? globals.sys_proc_cgroup_path
                                           : "/proc/self/cgroup";
  FILE *const file = fopen(proc_cgroup_path, "r");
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

/* The room (bytes) left within one level's limit: the limit less the
 * level's usage beyond the file cache the kernel reclaims first - its
 * inactive AND active file pages, the both classes the host MemAvailable
 * rule counts (the cgroup counterpart of the host
 * MemAvailable-vs-MemFree distinction, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/46). An unreadable
 * key is reported and counts as zero, per the current warning policy for
 * the answer levels' sub-files; the room never goes below zero. */
__cold static uint64_t cgroup_level_room(uint64_t limit, uint64_t usage, uint64_t inactive, uint64_t active) {
  /* the saturating sum: the file-cache pages are host-controlled values,
   * but their addition must not wrap a hand-crafted tree into a false room */
  const uint64_t file = (inactive > UINT64_MAX - active) ? UINT64_MAX : inactive + active;
  if (usage > file)
    usage -= file;
  else
    usage = 0;
  return (limit > usage) ? limit - usage : 0;
}

/* cgroups v2: the smallest numeric memory.max along the own cgroup path up
 * to the mount root, where "max" and a missing memory.max both mean no
 * limit at the level - the v2 mount root carries no knob at all, the
 * kernel answers "no limit here" by the file's absence, so a process
 * sitting at "0::/" stays silent instead of firing the one-shot warning.
 * Returns the smallest numeric limit in bytes, UINT64_MAX when none: a
 * literal "0" is a kernel-accepted zero-byte limit, it is a candidate like
 * any numeric value and is never replaced by an ancestor (the walk takes
 * the smaller numeric value). *answered = whether the hierarchy gave a
 * definitive answer (a knob read at some level, numeric or not, or absent
 * everywhere), for the both-fail decision of process_memory_limit(); a
 * knob that exists but is unreadable answers nothing from its level and
 * is covered by that decision only when nothing answers anywhere. *room =
 * the smallest room left over every numeric level: an ancestor's limit
 * covers its whole subtree, so a parent with a larger limit but occupied
 * by its siblings bounds the room without binding the total (the review of
 * issue https://github.com/Mithril-mine/libmdbx-devel/issues/1258). The
 * walk runs from the own level upward; the usage and the reclaimable file
 * pages are read at every numeric level, where each room is measured.
 * Inside a container with a private cgroup namespace the own path is "/"
 * and the files are the container's own, so the walk works unchanged; a
 * limit set above the namespace root is invisible from inside it, the same
 * accepted limitation as the JVM's implementation has. */
__cold static uint64_t cgroup_v2_limit(const char *root, bool *answered, uint64_t *room) {
  char rel[4096];
  *answered = false;
  *room = UINT64_MAX;
  if (!cgroup_own_path(rel, sizeof(rel), true))
    return UINT64_MAX; /* absent: no "0::" line for this process */
  uint64_t limit = UINT64_MAX;
  for (;;) {
    /* the plain concatenation: the own path is "/" or "/dir/subdir" */
    const char *const sub = (rel[1] ? rel : "");
    char file[sizeof(rel) + 128];
    snprintf(file, sizeof(file), "%s%s/memory.max", root, sub);
    uint64_t value;
    const int err = cgroup_read_value(file, &value);
    if (err == MDBX_SUCCESS) {
      *answered = true;
      if (value != UINT64_MAX) {
        if (limit == UINT64_MAX || value < limit)
          limit = value;
        uint64_t usage = 0, inactive = 0, active = 0;
        snprintf(file, sizeof(file), "%s%s/memory.current", root, sub);
        /* the answer level's sub-file failures warn per occurrence: a
         * broken tree floods its own probe, the policy is deliberate and
         * stays unlatched short of an owner decision */
        if (cgroup_read_value(file, &usage) != MDBX_SUCCESS) {
          usage = 0;
          WARNING("unreadable %s", file);
        }
        snprintf(file, sizeof(file), "%s%s/memory.stat", root, sub);
        if (cgroup_read_keyed(file, "inactive_file", &inactive) != MDBX_SUCCESS) {
          inactive = 0;
          WARNING("unreadable %s (inactive_file)", file);
        }
        if (cgroup_read_keyed(file, "active_file", &active) != MDBX_SUCCESS) {
          active = 0;
          WARNING("unreadable %s (active_file)", file);
        }
        const uint64_t room_level = cgroup_level_room(value, usage, inactive, active);
        if (room_level < *room)
          *room = room_level;
      }
    } else if (err == MDBX_ENOFILE) {
      /* a missing knob: the level answers "no limit here", silently */
      *answered = true;
    }
    /* any other knob error answers nothing from its level and stays
     * silent here: when another level answers, the answer stands and the
     * possibly-binding unreadable knob is not reported - the aggregate
     * one-shot of process_memory_limit() covers only the case where no
     * level of either hierarchy answers (the value legs pin these
     * outcomes; the warnings are pinned by the
     * warning_classification_captured leg) */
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
 * of systemd. When the own group's memory.stat is absent, the mount root's
 * own one is read instead: in a container with the host cgroup namespace
 * (Docker on v1) the bind-mounted root is the group itself, so its
 * memory.stat carries the container's limit; on a shared mount the root's
 * hierarchical_memory_limit is the unlimited sentinel and the answer stays
 * "no limit" - today's behavior. The kernel reports "no limit" as
 * PAGE_COUNTER_MAX pages rounded to the page size, so values of 2^62 and
 * above mean unlimited, mapped to the UINT64_MAX sentinel. On the 32-bit
 * kernels the same sentinel is smaller, PAGE_COUNTER_MAX << PAGE_SHIFT ≈
 * 2^43, below this threshold - such an "unlimited" is taken for a ~8 TiB
 * limit, which is harmless: the clamp reports the smaller of the host RAM
 * and the limit, and a 32-bit host's RAM (PAE, up to 64 GiB) never reaches
 * it. Returns the hierarchical_memory_limit in bytes, UINT64_MAX when no
 * numeric limit was read. *answered = whether the hierarchy gave a
 * definitive answer (its memory.stat read at some level, numeric or the
 * unlimited sentinel, or absent everywhere - a missing memory.stat means
 * "no limit here", not a failure). *unusable = the memory.stat that exists
 * is unreadable - the both-fail decision of process_memory_limit() reports
 * it with the v1-specific message when it matters there, not here;
 * answered and unusable are never both set. *room = the room left within
 * the answer level's limit (see cgroup_level_room()). */
__cold static uint64_t cgroup_v1_limit(const char *root, bool *answered, bool *unusable, uint64_t *room) {
  char rel[4096];
  *answered = false;
  *unusable = false;
  *room = UINT64_MAX;
  if (!cgroup_own_path(rel, sizeof(rel), false))
    return UINT64_MAX; /* absent: no memory-controller line for this process */
  const char *const sub = (rel[1] ? rel : "");
  char dir[sizeof(rel) + 32], file[sizeof(rel) + 160];
  snprintf(dir, sizeof(dir), "%s/memory%s", root, sub);
  snprintf(file, sizeof(file), "%s/memory.stat", dir);
  uint64_t limit;
  int err = cgroup_read_keyed(file, "hierarchical_memory_limit", &limit);
  if (err == MDBX_ENOFILE && sub[0] != '\0') {
    /* the mount-root fallback: the container bind-mount case (Docker on
     * v1), where the root is the own group; on a "/" own path the own dir
     * is the mount root itself - the identical file, no re-read */
    snprintf(dir, sizeof(dir), "%s/memory", root);
    snprintf(file, sizeof(file), "%s/memory.stat", dir);
    err = cgroup_read_keyed(file, "hierarchical_memory_limit", &limit);
  }
  if (err == MDBX_ENOFILE) {
    /* absent everywhere: the memory hierarchy answers "no limit" */
    *answered = true;
    return UINT64_MAX;
  }
  if (err != MDBX_SUCCESS) {
    *unusable = true;
    return UINT64_MAX;
  }
  *answered = true;
  if (limit >= (UINT64_C(1) << 62))
    return UINT64_MAX; /* the kernel's PAGE_COUNTER_MAX "unlimited" */
  uint64_t usage = 0, inactive = 0, active = 0;
  if (cgroup_read_keyed(file, "total_inactive_file", &inactive) != MDBX_SUCCESS) {
    inactive = 0;
    WARNING("unreadable %s (total_inactive_file)", file);
  }
  if (cgroup_read_keyed(file, "total_active_file", &active) != MDBX_SUCCESS) {
    active = 0;
    WARNING("unreadable %s (total_active_file)", file);
  }
  snprintf(file, sizeof(file), "%s/memory.usage_in_bytes", dir);
  if (cgroup_read_value(file, &usage) != MDBX_SUCCESS) {
    usage = 0;
    WARNING("unreadable %s", file);
  }
  *room = cgroup_level_room(limit, usage, inactive, active);
  return limit;
}

/* The hard memory limit (bytes) of the current process from the Linux
 * cgroups, 0 = no limit, with the smallest room left within any constraint
 * level in *room: both hierarchies are probed, the smaller of the numeric
 * limits bounds the total, and the smallest room over every probed level
 * of both hierarchies bounds the available figure - on a hybrid v1+v2 host
 * the total and the room may come from different hierarchies, for an
 * ancestor's limit covers its whole subtree (the review of issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1258).
 * memory.high and RLIMIT_AS are deliberate neither: a throttling threshold
 * and an address-space limit are not hard memory limits. The mount root is
 * "/sys/fs/cgroup". */
/* > dist-cutoff-begin */
/* The mount root is overridden only through the testing API
 * (globals.sys_cgroup_root via mdbx_tst_sysram_cgroup_root()), and the
 * /proc/self/cgroup read of the own-path discovery likewise
 * (mdbx_tst_sysram_proc_cgroup_path()) - the test-suite's seams for a fake
 * cgroupfs tree. */
/* < dist-cutoff-end */
__cold static uint64_t process_memory_limit(uint64_t *room) {
  const char *root = globals.sys_cgroup_root;
  if (!root || !*root)
    root = "/sys/fs/cgroup";
  bool answered_v2 = false, answered_v1 = false, unusable_v1 = false;
  uint64_t room_v2 = UINT64_MAX, room_v1 = UINT64_MAX;
  const uint64_t limit_v2 = cgroup_v2_limit(root, &answered_v2, &room_v2);
  const uint64_t limit_v1 = cgroup_v1_limit(root, &answered_v1, &unusable_v1, &room_v1);
  /* the smaller numeric limit is the effective total, and the smallest
   * room over all the probed levels is the available-budget term: the
   * unlimited answers ("max", the v1 sentinel) are no candidates and stay
   * UINT64_MAX, while a literal "0" is the real zero-byte one that remains
   * a candidate (the sub-page floor of sysram_apply_process_limit() is
   * what ignores it) */
  const uint64_t limit = (limit_v2 < limit_v1) ? limit_v2 : limit_v1;
  const uint64_t room_min = (room_v2 < room_v1) ? room_v2 : room_v1;
  if (limit != UINT64_MAX) {
    *room = room_min;
    return limit;
  }
  if (answered_v2 || answered_v1)
    return 0; /* a definitive no-limit: silent, the host figures stand */
  /* Neither hierarchy yields an answer: the host-wide figures stand. The
   * warning is one-shot per process - the probe runs on every public
   * mdbx_get_sysraminfo() query, the env open and the readahead verdicts
   * among them, so a cgroup-less host must not flood the log (the
   * probe-bus lazy-init pattern). The
   * discovery failures (no own-hierarchy line, an unreadable v1
   * memory.stat, a v2 knob unreadable with nothing answered anywhere) are
   * reported here, once, only when they leave no answer at all; an
   * unreadable knob alongside an answered level stays silent, for the
   * answer stands; the answer levels' usage sub-file failures always
   * warn, for there the limit is determined but its state is partially
   * unknown. */
  static mdbx_atomic_uint32_t warned;
  if (0 == atomic_load32(&warned, mo_Relaxed)) {
    atomic_store32(&warned, 1, mo_Relaxed);
    if (unusable_v1)
      WARNING("cgroups v1 memory.stat unreadable under \"%s\"", root);
    else
      WARNING("the process's memory limit cannot be determined at \"%s\"", root);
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
 * limit: total = min(host, the smallest numeric limit of both hierarchies),
 * avail = min(host, the smallest room left within any constraint level of
 * both hierarchies), the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/54's recipe with the
 * room generalized over the ancestors and both hierarchies (the review of
 * issue https://github.com/Mithril-mine/libmdbx-devel/issues/1258). The
 * room term is the cgroup counterpart of the host MemAvailable-vs-MemFree
 * distinction (issue https://github.com/Mithril-mine/libmdbx-devel/issues/46):
 * the file cache the kernel reclaims first - its inactive and active file
 * pages alike - must not make the estimate under-report the room left
 * within the limit. No limit found means no clamp (the host figures
 * stand), with the WARNING from process_memory_limit() when neither
 * hierarchy yields an answer. */
__cold static void sysram_apply_process_limit(intptr_t *total_pages, intptr_t *avail_pages) {
  const int log2page = globals.sys_pagesize_ln2;
  uint64_t room_bytes = 0;
  const uint64_t limit_bytes = process_memory_limit(&room_bytes);
  if (!limit_bytes)
    return;
  const uint64_t limit_pages = limit_bytes >> log2page;
  if (!limit_pages)
    return; /* a limit below one page: clamping would starve the RAM-derived defaults with 0 pages */
  const uint64_t avail_pages64 = room_bytes >> log2page;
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
  if (!globals.sysram_report_legacy)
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
