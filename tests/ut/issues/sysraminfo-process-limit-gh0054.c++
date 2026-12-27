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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-var-guard.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(__linux__)
#include <filesystem>
#endif

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#endif

namespace {

/* The helpers of the legs, gated with the legs themselves: a cell running
 * neither leg must see no unused-function warnings
 * (tests/AGENTS.md, "Cross-platform correctness"). */
#if defined(__linux__) || defined(_WIN32) || defined(_WIN64)

constexpr const char *const kLegacyVar = "MDBX_SYSRAM_LEGACY";

int log2_of_pagesize(intptr_t page_size) {
  int log2page = 0;
  while ((size_t(1) << log2page) < size_t(page_size))
    ++log2page;
  return log2page;
}

/* The host-wide baseline (pages): the legacy report ignores any process
 * limit, a real job's included, and the testing API's cgroup-root override
 * alike, so it is the stable reference of a cell. */
intptr_t legacy_report(const char *var, intptr_t *avail_pages = nullptr) {
  env_var_guard guard(var);
  mdbx_tst_setenv(var, "1");
  intptr_t total_pages = -1;
  if (mdbx_get_sysraminfo(nullptr, &total_pages, avail_pages) != MDBX_SUCCESS)
    return -1;
  return total_pages;
}

#if defined(__linux__)

/* The fake limits (bytes): 256 MiB binding, 64 MiB used with 16 MiB of
 * reclaimable file pages, so the available estimate within the limit is
 * 208 MiB. One page size never appears: the expectations are derived from
 * the reported page size (tests/AGENTS.md, "Cross-platform correctness"). */
constexpr uint64_t kLimitBytes = UINT64_C(268435456);     /* 256 MiB */
constexpr uint64_t kUsageBytes = UINT64_C(67108864);      /*  64 MiB */
constexpr uint64_t kFileBytes = UINT64_C(16777216);       /*  16 MiB */
constexpr uint64_t kRootLimitBytes = UINT64_C(134217728); /* 128 MiB, on the fake mount root */

/* The own cgroup path of the current process in the unified hierarchy, from
 * /proc/self/cgroup - the independent oracle of the engine's discovery, not a
 * copy of it (tests/AGENTS.md, "no simulacra"). Empty when there is no "0::"
 * line, i.e. no cgroups v2. */
std::string own_cgroup_v2_path() {
  FILE *const file = fopen("/proc/self/cgroup", "r");
  if (!file)
    return std::string();
  char line[4096];
  std::string path;
  while (path.empty() && fgets(line, sizeof(line), file)) {
    if (strncmp(line, "0::", 3) == 0) {
      path = line + 3;
      while (!path.empty() && path.back() == '\n')
        path.pop_back();
    }
  }
  fclose(file);
  return path;
}

/* The own cgroup path of the current process in the v1 memory hierarchy,
 * from /proc/self/cgroup - the independent oracle of the engine's
 * discovery, not a copy of it. Empty when there is no memory-controller
 * line, i.e. no cgroups v1 for this process. */
std::string own_cgroup_v1_path() {
  FILE *const file = fopen("/proc/self/cgroup", "r");
  if (!file)
    return std::string();
  char line[4096];
  std::string path;
  while (path.empty() && fgets(line, sizeof(line), file)) {
    const char *const first = strchr(line, ':');
    const char *const second = first ? strchr(first + 1, ':') : nullptr;
    if (!first || !second)
      continue;
    /* the comma-separated controller list contains "memory" */
    const char *token = first + 1;
    while (token < second) {
      const char *const comma = (const char *)memchr(token, ',', (size_t)(second - token));
      const size_t length = (size_t)((comma ? comma : second) - token);
      if (length == 6 && memcmp(token, "memory", 6) == 0) {
        path = std::string(second + 1);
        while (!path.empty() && path.back() == '\n')
          path.pop_back();
        break;
      }
      token = comma ? comma + 1 : second;
    }
  }
  fclose(file);
  return path;
}

/* The RAII owner of the fake cgroupfs tree: wiped on construction (leftovers
 * of an earlier crashed run) and removed on every exit path, a failed
 * ASSERT_* included. The error_code overloads keep the destructor
 * non-throwing. Plain files, not database ones, so the hygiene scan has
 * nothing to see here; still removed (tests/AGENTS.md, "Test hygiene &
 * cleanup"). */
struct fake_cgroup_root {
  std::string path;
  explicit fake_cgroup_root(const char *name) : path(name) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  ~fake_cgroup_root() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  bool put(const std::string &rel, const char *content) {
    /* the plain concatenation, not std::filesystem::operator/: the own cgroup
     * path is absolute and a path::operator/ with it would discard the root */
    const std::filesystem::path file = std::filesystem::path(path + rel);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    FILE *const out = fopen(file.string().c_str(), "wb");
    if (!out) {
      return false;
    }
    if (fputs(content, out) == EOF) {
      fclose(out);
      return false;
    }
    return fclose(out) == 0;
  }
};

/* The RAII owner of the cgroupfs-root override through the testing API
 * (mdbx_tst_sysram_cgroup_root()): the destructor restores the default on
 * every exit path, a failed ASSERT_* included. The guard keeps the tree, so
 * the path's owner outlives the override - declare it after the tree. */
struct cgroup_root_override {
  fake_cgroup_root &tree;
  explicit cgroup_root_override(fake_cgroup_root &owner) : tree(owner) {
    mdbx_tst_sysram_cgroup_root(owner.path.c_str());
  }
  ~cgroup_root_override() { mdbx_tst_sysram_cgroup_root(nullptr); }
  cgroup_root_override(const cgroup_root_override &) = delete;
  cgroup_root_override &operator=(const cgroup_root_override &) = delete;
};

#endif /* Linux */

#endif /* Linux or Windows: the legs' helpers */

} // namespace

// Feature pin for https://github.com/Mithril-mine/libmdbx-devel/issues/54:
// mdbx_get_sysraminfo() reports the effective figures - the host RAM clamped
// by the process's hard memory limit (Linux cgroups v2/v1, Windows job
// objects) - so the defaults built on it (the automatic MDBX_opt_txn_dp_limit,
// the readahead verdicts, the assumed RAM) follow the limit. The
// MDBX_SYSRAM_LEGACY environment variable restores the legacy host-wide
// report; the testing API's mdbx_tst_sysram_cgroup_root() redirects the
// cgroupfs root, which is how the Linux legs present a fake limit
// deterministically (the mount root, not the engine's own logic).
//
// The cgroup legs are Linux-only at runtime and skip elsewhere with the
// reason (tests/AGENTS.md, "Coverage honesty"); the v1 and hybrid legs
// additionally need a v1 memory-controller line in /proc/self/cgroup, so
// the v2-only hosts skip them. The Windows job-object leg puts the process
// into a real job (the issue's appendix B) and runs on the Windows cells.
// Red-before-green: on the unfixed code the limit probe does not exist, so
// both clamp legs report the host values and their exact expectations
// fail; the opt-out, sentinel, zero and undetermined legs are the restated
// legacy contract and pass either way.

/* The binding limit at the own cgroup level clamps both figures: the total
 * by the limit itself, the available by the room left within it after the
 * (usage - reclaimable file) pages. */
TEST(sysraminfo_process_limit_gh0054, cgroup_limit_clamps) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup");
  ASSERT_TRUE(fake.put(own + "/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "cache 8388608\ninactive_file 16777216\n"));
  const cgroup_root_override root_override(fake);

  /* The baseline is the legacy report, not a default one: a default query
   * with the fake root set returns exactly the fake-clamped figures and
   * could never exceed them, so the bind-check below would skip on every
   * host. The legacy report ignores the override, giving the true host
   * figures, and stays stable whatever limit the ambient environment
   * imposes. */
  intptr_t host_total = -1, host_avail = -1;
  host_total = legacy_report(kLegacyVar, &host_avail);
  ASSERT_GT(host_total, 0);
  ASSERT_GT(host_avail, 0);

  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const int log2page = log2_of_pagesize(page_size);
  const intptr_t limit_pages = (intptr_t)(kLimitBytes >> log2page);
  const intptr_t avail_pages_expected = (intptr_t)((kLimitBytes - kUsageBytes + kFileBytes) >> log2page);
  if (host_total <= limit_pages || host_avail <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the process's memory limit was not applied";
  EXPECT_EQ(avail_pages, avail_pages_expected)
      << "the (usage - reclaimable) term of the available estimate was not applied";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The limit may sit on an ancestor: the own cgroup is unlimited while the
 * fake mount root carries 128 MiB, and the walk from the own path to the
 * root must take it. Works whatever the cell's real own path is, for the
 * intermediate levels have no files in the fake tree. */
TEST(sysraminfo_process_limit_gh0054, ancestor_limit_binds) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-ancestor");
  ASSERT_TRUE(fake.put(own + "/memory.max", "max\n"));
  ASSERT_TRUE(fake.put("/memory.max", "134217728\n"));
  /* the usage is read where the binding limit sits: an ancestor's limit
   * covers its whole subtree */
  ASSERT_TRUE(fake.put("/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/memory.stat", "inactive_file 0\n"));
  const cgroup_root_override root_override(fake);

  /* the legacy baseline: see the note in cgroup_limit_clamps */
  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const int log2page = log2_of_pagesize(page_size);
  const intptr_t limit_pages = (intptr_t)(kRootLimitBytes >> log2page);
  if (host_total <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the ancestor's limit was not found by the walk to the root";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The opt-out restores the legacy host-wide report, and the boolean-value
 * conventions of the house environment flags apply ("off" keeps the
 * limit-aware report). */
TEST(sysraminfo_process_limit_gh0054, legacy_optout_restores_host) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup");
  ASSERT_TRUE(fake.put(own + "/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "inactive_file 16777216\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  /* the same host-size guard as the other clamp legs: on a host at or below
   * the fake limit the comparison below proves nothing */
  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const intptr_t limit_pages = (intptr_t)(kLimitBytes >> log2_of_pagesize(page_size));
  if (host_total <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t clamped = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &clamped, nullptr), MDBX_SUCCESS);
  EXPECT_LT(clamped, host_total) << "the fake limit was not applied without the opt-out";

  {
    env_var_guard guard(kLegacyVar);
    mdbx_tst_setenv(kLegacyVar, "1");
    intptr_t legacy_total = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &legacy_total, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(legacy_total, host_total) << "the opt-out did not restore the host-wide report";
  }
  {
    env_var_guard guard(kLegacyVar);
    mdbx_tst_setenv(kLegacyVar, "off");
    intptr_t off_total = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &off_total, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(off_total, clamped) << "\"off\" did not keep the limit-aware report";
  }
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* An empty value of the opt-out variable is the implied ON, exactly per the
 * house boolean table: the legacy host-wide report stands, no clamp. */
TEST(sysraminfo_process_limit_gh0054, legacy_empty_value_is_implied_on) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-empty-var");
  ASSERT_TRUE(fake.put(own + "/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "inactive_file 16777216\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const intptr_t limit_pages = (intptr_t)(kLimitBytes >> log2_of_pagesize(page_size));
  if (host_total <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  {
    env_var_guard guard(kLegacyVar);
    mdbx_tst_setenv(kLegacyVar, "");
    intptr_t empty_total = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &empty_total, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(empty_total, host_total) << "an empty value was not the implied ON";
  }
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The "max" sentinel means no limit at the level: with it everywhere along
 * the path, the host-wide figures stand. */
TEST(sysraminfo_process_limit_gh0054, unlimited_sentinel_reports_host) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-unlimited");
  ASSERT_TRUE(fake.put(own + "/memory.max", "max\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "inactive_file 16777216\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total) << "the \"max\" sentinel was taken for a limit";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The v1 hierarchy binds: the fake <root>/memory/<own> tree carries the
 * hierarchical_memory_limit, the usage and the total_inactive_file, and the
 * v1 leg must clamp by them. Runs only where a v1 memory-controller line
 * exists in /proc/self/cgroup - the v2-only hosts (most of the current CI)
 * skip with the reason (tests/AGENTS.md, "Coverage honesty"). */
TEST(sysraminfo_process_limit_gh0054, v1_hierarchical_limit_clamps) {
#if defined(__linux__)
  const std::string own = own_cgroup_v1_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v1 memory hierarchy (no memory controller line in /proc/self/cgroup)";
  }
  constexpr uint64_t kV1LimitBytes = UINT64_C(134217728); /* 128 MiB */
  constexpr uint64_t kV1UsageBytes = UINT64_C(33554432);  /*  32 MiB */
  constexpr uint64_t kV1FileBytes = UINT64_C(8388608);    /*   8 MiB */
  fake_cgroup_root fake("gh0054-cgroup-v1");
  ASSERT_TRUE(
      fake.put("/memory" + own + "/memory.stat", "hierarchical_memory_limit 134217728\ntotal_inactive_file 8388608\n"));
  ASSERT_TRUE(fake.put("/memory" + own + "/memory.usage_in_bytes", "33554432\n"));
  const cgroup_root_override root_override(fake);

  /* the legacy baseline: see the note in cgroup_limit_clamps */
  intptr_t host_total = -1, host_avail = -1;
  host_total = legacy_report(kLegacyVar, &host_avail);
  ASSERT_GT(host_total, 0);
  ASSERT_GT(host_avail, 0);

  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const int log2page = log2_of_pagesize(page_size);
  const intptr_t limit_pages = (intptr_t)(kV1LimitBytes >> log2page);
  const intptr_t avail_pages_expected = (intptr_t)((kV1LimitBytes - kV1UsageBytes + kV1FileBytes) >> log2page);
  if (host_total <= limit_pages || host_avail <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the v1 hierarchical_memory_limit was not applied";
  EXPECT_EQ(avail_pages, avail_pages_expected)
      << "the v1 (usage - total_inactive_file) term of the available estimate was not applied";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* On a hybrid host both hierarchies answer and the smaller numeric limit
 * wins: the v2 own level carries 256 MiB, the v1 hierarchical one 128 MiB,
 * so the v1 figure must bind - with the v1 usage pair. The v1 runtime
 * condition as in v1_hierarchical_limit_clamps. */
TEST(sysraminfo_process_limit_gh0054, hybrid_min_of_v2_and_v1) {
#if defined(__linux__)
  const std::string own_v2 = own_cgroup_v2_path();
  const std::string own_v1 = own_cgroup_v1_path();
  if (own_v2.empty() || own_v1.empty()) {
    GTEST_SKIP() << "no cgroups v1+v2 hybrid (a hierarchy line is missing in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-hybrid");
  ASSERT_TRUE(fake.put(own_v2 + "/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put(own_v2 + "/memory.current", "0\n"));
  ASSERT_TRUE(fake.put(own_v2 + "/memory.stat", "inactive_file 0\n"));
  ASSERT_TRUE(
      fake.put("/memory" + own_v1 + "/memory.stat", "hierarchical_memory_limit 134217728\ntotal_inactive_file 0\n"));
  ASSERT_TRUE(fake.put("/memory" + own_v1 + "/memory.usage_in_bytes", "0\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t page_size = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const int log2page = log2_of_pagesize(page_size);
  const intptr_t limit_pages = (intptr_t)(kRootLimitBytes >> log2page);
  if (host_total <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the smaller of the v2/v1 limits (the v1's) was not taken";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* A literal "0" of memory.max is a kernel-accepted zero-byte limit: the
 * walk takes it as the smallest numeric one and never replaces it by the
 * ancestor's 128 MiB, and the sub-page floor of the clamp then leaves the
 * host figures standing. */
TEST(sysraminfo_process_limit_gh0054, zero_limit_subpage_floor) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-zero");
  ASSERT_TRUE(fake.put(own + "/memory.max", "0\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "0\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "inactive_file 0\n"));
  ASSERT_TRUE(fake.put("/memory.max", "134217728\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total) << "the sub-page zero limit was not skipped over";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* An unreadable source is reported, not hidden: with the fake root carrying
 * no files at all, neither hierarchy yields an answer and the host-wide
 * figures stand. The engine logs a WARNING for this - once per process -
 * but the suite has no log-capture mechanism for a unit to assert it (no
 * such entry in tests/api.h), so only the value leg is pinned here. */
TEST(sysraminfo_process_limit_gh0054, undetermined_reports_host) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup-empty");
  const cgroup_root_override root_override(fake);

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total) << "an undetermined limit was taken for a clamp";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

#if defined(_WIN32) || defined(_WIN64)

/* The RAII owner of the job handle: CloseHandle on every exit path, a
 * failed ASSERT_* included (the association itself stands until the
 * process exits, which is exactly what the pin needs). */
struct job_handle {
  HANDLE job;
  job_handle() : job(CreateJobObjectW(nullptr, nullptr)) {}
  ~job_handle() {
    if (job != nullptr)
      CloseHandle(job);
  }
  job_handle(const job_handle &) = delete;
  job_handle &operator=(const job_handle &) = delete;
};

/* A real job limits this process for the rest of the run: the in-process
 * shape of the issue's appendix B. The cap (1 GiB) is far above any later
 * unit's need and below every Windows runner's host RAM, so the exact
 * expectation holds. A refusal to join is a skip, not a failure: the CI
 * fleet's outer jobs may disallow nesting. The PROCESS_MEMORY branch rides
 * the same job: activating it along the JOB_MEMORY one must take the
 * smaller of the two active limits. */
TEST(sysraminfo_process_limit_gh0054, job_object_limit_clamps) {
  constexpr uint64_t kJobLimitBytes = UINT64_C(1073741824);    /*   1 GiB */
  constexpr uint64_t kProcessLimitBytes = UINT64_C(536870912); /* 512 MiB */
  job_handle holder;
  ASSERT_NE(holder.job, (HANDLE) nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
  memset(&info, 0, sizeof(info));
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY;
  info.JobMemoryLimit = (SIZE_T)kJobLimitBytes;
  ASSERT_TRUE(SetInformationJobObject(holder.job, JobObjectExtendedLimitInformation, &info, sizeof(info)));
  if (!AssignProcessToJobObject(holder.job, GetCurrentProcess())) {
    GTEST_SKIP() << "AssignProcessToJobObject() refused, error " << (unsigned)GetLastError();
  }

  const intptr_t host_total = legacy_report(kLegacyVar);
  ASSERT_GT(host_total, 0);

  intptr_t page_size = -1, total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, &total_pages, &avail_pages), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  const int log2page = log2_of_pagesize(page_size);
  const intptr_t limit_pages = (intptr_t)(kJobLimitBytes >> log2page);
  EXPECT_LE(avail_pages, total_pages);
  EXPECT_LE(total_pages, limit_pages) << "the job limit was not applied";
  if (host_total > limit_pages) {
    EXPECT_EQ(total_pages, limit_pages) << "the job limit was not applied exactly";
  }

  memset(&info, 0, sizeof(info));
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  info.JobMemoryLimit = (SIZE_T)kJobLimitBytes;
  info.ProcessMemoryLimit = (SIZE_T)kProcessLimitBytes;
  ASSERT_TRUE(SetInformationJobObject(holder.job, JobObjectExtendedLimitInformation, &info, sizeof(info)));

  intptr_t process_total = -1, process_avail = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &process_total, &process_avail), MDBX_SUCCESS);
  const intptr_t process_limit_pages = (intptr_t)(kProcessLimitBytes >> log2page);
  if (host_total <= process_limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }
  EXPECT_LE(process_avail, process_total);
  EXPECT_EQ(process_total, process_limit_pages) << "the PROCESS_MEMORY limit (the smaller active one) was not applied";
}

#else /* not Windows: the leg states its absence */

TEST(sysraminfo_process_limit_gh0054, job_object_limit_clamps) { GTEST_SKIP() << "job objects are Windows-only"; }

#endif /* Windows */
