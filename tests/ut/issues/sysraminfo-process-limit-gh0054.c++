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

#include "../../support/child-log.h++"
#include "../../support/env-guard.h++"
#include "../../support/env-var-guard.h++"
#include "../../support/legacy-mode-guard.h++"
#include "../test-env.h++"
#include "tool_runner.h++"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(__linux__)
#include <filesystem>
#include <unistd.h>
#endif

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#endif

namespace {

/* The platform-neutral helpers, usable on every platform: the fixture's
 * SetUp() calls them wherever the unit runs, so they stay out of the
 * legs' gates - on a host with neither cgroup leg they are still defined,
 * still used and warning-free, and the gate below keeps only the
 * platform-bound pieces (tests/AGENTS.md, "Cross-platform correctness"). */

int log2_of_pagesize(intptr_t page_size) {
  int log2page = 0;
  while ((size_t(1) << log2page) < size_t(page_size))
    ++log2page;
  return log2page;
}

/* The host-wide baseline (pages): the legacy mode ignores any process
 * limit, a real job's included, and the testing API's cgroup-root override
 * alike, so it is the stable reference of a cell. */
intptr_t legacy_report(intptr_t *avail_pages = nullptr) {
  const legacy_mode_guard legacy(true);
  intptr_t total_pages = -1;
  if (mdbx_get_sysraminfo(nullptr, &total_pages, avail_pages) != MDBX_SUCCESS)
    return -1;
  return total_pages;
}

#if defined(__linux__)

/* The fake limits (bytes): 256 MiB binding, 64 MiB used with 16 MiB of
 * inactive and 8 MiB of active file pages, so the available estimate
 * within the limit is 216 MiB. One page size never appears: the
 * expectations are derived from the reported page size
 * (tests/AGENTS.md, "Cross-platform correctness"). */
constexpr uint64_t kLimitBytes = UINT64_C(268435456);     /* 256 MiB */
constexpr uint64_t kUsageBytes = UINT64_C(67108864);      /*  64 MiB */
constexpr uint64_t kFileBytes = UINT64_C(25165824);       /*  24 MiB: 16 inactive + 8 active */
constexpr uint64_t kRootLimitBytes = UINT64_C(134217728); /* 128 MiB, on the fake mount root */
constexpr uint64_t kGeoLimitBytes = UINT64_C(67108864);   /*  64 MiB, for the geometry legs */

/* The own cgroup path of the current process in the unified hierarchy, from
 * /proc/self/cgroup - the independent oracle of the engine's discovery, not a
 * copy of it (tests/AGENTS.md, "no simulacra"). Empty when there is no "0::"
 * line, i.e. no cgroups v2. Used by the legs that pin the real discovery;
 * the seam-based legs present their own hierarchy lines instead. */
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
  bool mkdir(const std::string &rel) {
    /* a directory standing where a knob file is expected: the shape of a
     * knob that exists but cannot be read, inducible as root too */
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path + rel), ec);
    return !ec;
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

/* The RAII owner of the /proc/self/cgroup override (the testing API's
 * mdbx_tst_sysram_proc_cgroup_path()): the fake tree carries the hierarchy
 * lines in its "proc-self-cgroup" file, so the v1 and hybrid legs run on
 * any Linux host, the v2-only runners included. As with the root override,
 * the guard keeps the tree and restores the default on every exit path. */
struct proc_cgroup_file_override {
  const std::string file;
  explicit proc_cgroup_file_override(const fake_cgroup_root &owner) : file(owner.path + "/proc-self-cgroup") {
    mdbx_tst_sysram_proc_cgroup_path(file.c_str());
  }
  ~proc_cgroup_file_override() { mdbx_tst_sysram_proc_cgroup_path(nullptr); }
  proc_cgroup_file_override(const proc_cgroup_file_override &) = delete;
  proc_cgroup_file_override &operator=(const proc_cgroup_file_override &) = delete;
};

/* The owner of a raw C-API env handle: closes it on every exit path, a
 * failed ASSERT_* included, so the file guard's deletion never races an
 * open handle (tests/AGENTS.md, "Test hygiene & cleanup"; the geometry
 * legs are Linux-only, where an unlink alongside a live mapping is legal -
 * the close-before-delete order still holds on every successful path). */
struct env_closer {
  MDBX_env *handle = nullptr;
  int close() {
    MDBX_env *const pending = handle;
    handle = nullptr;
    return pending ? mdbx_env_close(pending) : MDBX_SUCCESS;
  }
  ~env_closer() {
    if (handle) {
      EXPECT_EQ(mdbx_env_close(handle), MDBX_SUCCESS);
    }
  }
  env_closer() = default;
  env_closer(const env_closer &) = delete;
  env_closer &operator=(const env_closer &) = delete;
};

/* The local warning capture: a process-wide nofmt sink that counts the
 * engine WARNING records while installed and keeps the last message. The
 * probe's one-shot latch is a process-static, so the warning-bearing
 * scenarios are pinned in one explicitly ordered TEST (the classification
 * before the latch is spent), and the v1-specific message rides a child
 * process with a fresh latch. The DONTCHANGE sentinels keep the unit's
 * logging semantics, only the sink moves (the unit_engine_logger's
 * installation shape). */
class warning_capture {
  char sink_buffer[1024];
  bool installed_ = false;
  static inline int count_ = 0;
  static inline char last_message_[256] = {0};

  static void thunk(MDBX_log_level_t level, const char *, int, const char *msg, unsigned length) noexcept {
    if (level != MDBX_LOG_WARN)
      return;
    ++count_;
    const unsigned n = (length < sizeof(last_message_)) ? length : (unsigned)sizeof(last_message_) - 1;
    memcpy(last_message_, msg, n);
    last_message_[n] = 0;
  }

public:
  warning_capture() {
    const int rc =
        mdbx_setup_debug_nofmt(MDBX_LOG_DONTCHANGE, MDBX_DBG_DONTCHANGE, thunk, sink_buffer, sizeof(sink_buffer));
    installed_ = (rc >= 0);
  }
  ~warning_capture() {
    if (installed_)
      mdbx_setup_debug(MDBX_LOG_DONTCHANGE, MDBX_DBG_DONTCHANGE, nullptr);
  }
  warning_capture(const warning_capture &) = delete;
  warning_capture &operator=(const warning_capture &) = delete;
  bool installed() const { return installed_; }
  int count() const { return count_; }
  const char *last_message() const { return last_message_; }
};

#endif /* Linux */

} // namespace

// Feature pin for https://github.com/Mithril-mine/libmdbx-devel/issues/54:
// mdbx_get_sysraminfo() reports the effective figures - the host RAM clamped
// by the process's hard memory limit (Linux cgroups v2/v1, Windows job
// objects) - so the defaults built on it (the automatic MDBX_opt_txn_dp_limit,
// the readahead verdicts) follow the limit. The clamp takes the smallest
// numeric limit as the total and the smallest room left within any
// constraint level of both hierarchies as the available figure: an
// ancestor's limit covers its whole subtree, so its occupancy bounds the
// room without binding the total, and the room counts the inactive and
// active file pages alike, per the host MemAvailable rule. A missing knob
// means "no limit at the level" - a cgroup that merely carries no limit
// stays silent, and the one-shot warning fires only when neither hierarchy
// yields an answer. The clamp's scope stops at the live-memory budgets:
// the RAM-derived default geometry uses the host-wide figures, for a
// database file need not fit in RAM
// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1258). The
// MDBX_SYSRAM_LEGACY mode (read once at the library
// init, toggled in-process through the testing API's
// mdbx_tst_sysram_report_legacy()) restores the legacy host-wide report;
// the testing API's mdbx_tst_sysram_cgroup_root() redirects the cgroupfs
// root and mdbx_tst_sysram_proc_cgroup_path() the /proc/self/cgroup read -
// together they let the Linux legs, the v1 and hybrid ones included, present
// a fake hierarchy deterministically on any host.
//
// The cgroup legs are Linux-only at runtime and skip elsewhere with the
// reason (tests/AGENTS.md, "Coverage honesty"); the v1, hybrid and
// seam-based legs run on every Linux host through the /proc/self/cgroup
// seam (the cgroup_limit_clamps and ancestor_limit_binds pins keep the
// real discovery and skip on the v1-only hosts, as stated at their
// gates). The Windows
// job-object leg puts the process into a real job (the issue's appendix B)
// and runs on the Windows cells. Red-before-green: the exact clamp
// expectations fail on the unfixed probe - the room read at the binding
// level only (ancestor_occupancy_bounds_avail), the smallest room over both
// hierarchies collapsed to the winner's (hybrid_min_of_v2_and_v1), the
// inactive file pages alone (cgroup_limit_clamps, the v1 and fallback
// legs), the v1 fallback absent (v1_mount_root_fallback), the unparsable
// knob taken for a truncated value (the parsage sub-scenario of
// warning_classification_captured). The warning classification itself is
// pinned by warning_classification_captured through the public nofmt
// logger: the knobless tree stays silent, an existing-but-unreadable knob
// with nothing answered anywhere fires the generic one-shot exactly once
// (the process-static latch pins the "once"), and the v1-specific message
// rides the child process with a fresh latch. The sentinel, zero and mode
// legs are the restated contract and pass either way. For the geometry
// contract the red proof is the assume_ram_pages leg: the engine computes
// the value once at the library init, before any override can be
// installed, so only the fresh computation through
// mdbx_tst_assume_ram_pages() reddens on the unfixed code in-process. The
// env-open and set_geometry legs cannot redden in-process (the default is
// the init-time snapshot, and a pre-created database serves the stored
// geometry): they are characterization pins against a live-recompute
// regression, which the fake root presents in-process without any real
// limit.

/* The common legs' fixture: fetches once what every leg used to repeat -
 * the legacy host-wide baseline, the page size and its log2 - and converts
 * the fake limits to pages by the reported page size, never by a constant
 * (tests/AGENTS.md, "Cross-platform correctness"). */
class sysraminfo_process_limit_gh0054 : public ::testing::Test {
protected:
  void SetUp() override {
    /* the baseline is fetched before any leg installs its fake roots; the
     * legacy mode ignores the overrides alike, so the values are the
     * reference either way (see the note in cgroup_limit_clamps) */
    host_total_ = legacy_report(&host_avail_);
    ASSERT_GT(host_total_, 0);
    ASSERT_GT(host_avail_, 0);
    intptr_t page_size = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
    ASSERT_GT(page_size, 0);
    log2page_ = log2_of_pagesize(page_size);
  }

  intptr_t pages_of(uint64_t bytes) const { return (intptr_t)(bytes >> log2page_); }
  intptr_t host_total() const { return host_total_; }
  intptr_t host_avail() const { return host_avail_; }

private:
  intptr_t host_total_ = -1;
  intptr_t host_avail_ = -1;
  int log2page_ = 0;
};

/* The binding limit at the own cgroup level clamps both figures: the total
 * by the limit itself, the available by the room left within it after the
 * (usage - reclaimable file) pages, with the reclaimable term counting the
 * inactive and active file pages alike. This leg pins the real discovery
 * against the host's own /proc/self/cgroup (tests/AGENTS.md, "no
 * simulacra") and skips on the v1-only hosts. */
TEST_F(sysraminfo_process_limit_gh0054, cgroup_limit_clamps) {
#if defined(__linux__)
  const std::string own = own_cgroup_v2_path();
  if (own.empty()) {
    GTEST_SKIP() << "no cgroups v2 unified hierarchy (no 0:: line in /proc/self/cgroup)";
  }
  fake_cgroup_root fake("gh0054-cgroup");
  ASSERT_TRUE(fake.put(own + "/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put(own + "/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put(own + "/memory.stat", "cache 8388608\ninactive_file 16777216\nactive_file 8388608\n"));
  const cgroup_root_override root_override(fake);

  /* The baseline is the legacy report, not a default one: a default query
   * with the fake root set returns exactly the fake-clamped figures and
   * could never exceed them, so the bind-check below would skip on every
   * host. The legacy mode ignores the override, giving the true host
   * figures, and stays stable whatever limit the ambient environment
   * imposes (the fixture fetched it before the override was installed). */
  const intptr_t limit_pages = pages_of(kLimitBytes);
  const intptr_t avail_pages_expected = pages_of(kLimitBytes - kUsageBytes + kFileBytes);
  if (host_total() <= limit_pages || host_avail() <= avail_pages_expected) {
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
TEST_F(sysraminfo_process_limit_gh0054, ancestor_limit_binds) {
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
  ASSERT_TRUE(fake.put("/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const cgroup_root_override root_override(fake);

  const intptr_t limit_pages = pages_of(kRootLimitBytes);
  if (host_total() <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the ancestor's limit was not found by the walk to the root";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The room generalizes over the ancestors: the own level carries 1 GiB
 * unused, while the mount root's 1.5 GiB is occupied by 1436 MiB of its
 * siblings - the total stays 1 GiB (the smaller limit), but the available
 * figure must shrink to the root's remaining ~100 MiB, not stay at the own
 * level's room. Runs through the /proc/self/cgroup seam, on any host. */
TEST_F(sysraminfo_process_limit_gh0054, ancestor_occupancy_bounds_avail) {
#if defined(__linux__)
  constexpr uint64_t kOwnLimitBytes = UINT64_C(1073741824);     /*    1 GiB, at the own level */
  constexpr uint64_t kOccupiedRootBytes = UINT64_C(1610612736); /*  1.5 GiB, at the mount root */
  constexpr uint64_t kRootUsageBytes = UINT64_C(1505759232);    /* 1436 MiB used of the root's limit */
  fake_cgroup_root fake("gh0054-cgroup-occupancy");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "1073741824\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  /* for the own path "/v2own" the walk probes the own level and then the
   * mount root; the root carries the bigger, occupied limit, and the walk
   * ends there */
  ASSERT_TRUE(fake.put("/memory.max", "1610612736\n"));
  ASSERT_TRUE(fake.put("/memory.current", "1505759232\n"));
  ASSERT_TRUE(fake.put("/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  const intptr_t total_pages_expected = pages_of(kOwnLimitBytes);
  const intptr_t avail_pages_expected = pages_of(kOccupiedRootBytes - kRootUsageBytes);
  if (host_total() <= total_pages_expected || host_avail() <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, total_pages_expected) << "the own level's limit was not taken as the total";
  EXPECT_EQ(avail_pages, avail_pages_expected) << "the occupied ancestor's room did not bound the available figure";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The warning classification, pinned through the public nofmt logger in
 * one explicitly ordered TEST: the probe's one-shot latch is a
 * process-static, so the warning-bearing scenarios cannot be fresh in
 * separate legs. The order here is (a) the knobless tree - a definitive
 * no-limit answer, no warning; (b) an existing-but-unreadable knob with
 * nothing answered anywhere - the generic one-shot, exactly once; then the
 * unparsable knob - the same aggregate branch, whose warning the spent
 * latch already covers and whose value pin is the strict parse itself; and
 * (c) the v1-specific message, which needs a fresh latch and therefore
 * rides the child process (v1_unreadable_warning_child). The value legs
 * stand either way: the host-wide figures under every no-clamp outcome. */
TEST_F(sysraminfo_process_limit_gh0054, warning_classification_captured) {
#if defined(__linux__)
  warning_capture capture;
  ASSERT_TRUE(capture.installed()) << "the nofmt logger could not be installed";

  /* (a) the knobless tree: every knob along the fake walk is absent - the
   * v2 root's own absence included - and the host-wide figures stand
   * silently (a cgroup that merely carries no limit stays silent). */
  fake_cgroup_root fake_a("gh0054-cgroup-knobless");
  ASSERT_TRUE(fake_a.put("/proc-self-cgroup", "0::/v2own\n"));
  {
    const proc_cgroup_file_override proc_override(fake_a);
    const cgroup_root_override root_override(fake_a);
    intptr_t total_pages = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(total_pages, host_total()) << "a knobless tree was taken for a clamp";
    EXPECT_EQ(capture.count(), 0) << "the knobless tree fired a warning";
  }

  /* (b) the knob exists but cannot be read (a directory in its place,
   * inducible as root too) and nothing answers anywhere: exactly one
   * generic warning. */
  fake_cgroup_root fake_b("gh0054-cgroup-unreadable");
  ASSERT_TRUE(fake_b.put("/proc-self-cgroup", "0::/\n"));
  ASSERT_TRUE(fake_b.mkdir("/memory.max"));
  {
    const proc_cgroup_file_override proc_override(fake_b);
    const cgroup_root_override root_override(fake_b);
    intptr_t total_pages = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(total_pages, host_total()) << "an unreadable knob was taken for a clamp";
    EXPECT_EQ(capture.count(), 1) << "the unreadable knob warning was not one-shot";
    EXPECT_NE(strstr(capture.last_message(), "cannot be determined"), nullptr)
        << "the generic message was not the one logged: " << capture.last_message();
  }

  /* the unparsable knob ("12x"): the strict parse answers nothing from the
   * level, and here the mount root's absence answers "no limit" - the host
   * figures stand. The latch is already spent by (b), so the count staying
   * flat pins the one-shot, while the parse itself is pinned by the value
   * assertion above: a truncated value would clamp. */
  fake_cgroup_root fake_c("gh0054-cgroup-unparsable");
  ASSERT_TRUE(fake_c.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake_c.put("/v2own/memory.max", "12x\n"));
  {
    const proc_cgroup_file_override proc_override(fake_c);
    const cgroup_root_override root_override(fake_c);
    intptr_t total_pages = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(total_pages, host_total()) << "a partial number was taken for a clamp";
    EXPECT_EQ(capture.count(), 1) << "the one-shot latch did not hold for the unparsable knob";
  }

  /* (c) the v1-specific message: the own group's memory.stat exists but
   * cannot be read and nothing answers anywhere - a fresh latch is
   * required, so this scenario rides the child process. */
  char self[4096];
  const ssize_t self_length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
  ASSERT_GT(self_length, 0) << "cannot locate this binary for the child run";
  self[self_length] = 0;
  const std::string child_log = mdbx_tst::child_log_path();
  const mdbx_tst::child_log_guard log_guard{child_log};
  const env_var_guard child_mode("MDBX_TEST_GH054_CHILD_V1_UNREADABLE");
  mdbx_tst_setenv("MDBX_TEST_GH054_CHILD_V1_UNREADABLE", "1");
  const int child_rc = tool_runner::run(
      {std::string(self), "--gtest_filter=sysraminfo_process_limit_gh0054.v1_unreadable_warning_child"}, nullptr,
      child_log.c_str(), child_log.c_str(), (int)mdbx_tst_scaled_wait_seconds(15));
  if (child_rc != 0) {
    ADD_FAILURE() << "the child's v1-specific capture failed, rc " << child_rc << " (-2 means killed by the budget);"
                  << " its output:\n"
                  << mdbx_tst::child_log_excerpt(child_log.c_str());
  } else {
    EXPECT_EQ(capture.count(), 1) << "the child run touched the parent's latch";
  }
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The child-mode leg of warning_classification_captured: a fresh process
 * carries a fresh one-shot latch, so the v1-specific message is observable
 * here and nowhere else. Runs only under the parent's capture leg. */
TEST_F(sysraminfo_process_limit_gh0054, v1_unreadable_warning_child) {
#if defined(__linux__)
  if (std::getenv("MDBX_TEST_GH054_CHILD_V1_UNREADABLE") == nullptr) {
    GTEST_SKIP() << "the child mode runs only under the parent's capture leg";
  }
  warning_capture capture;
  ASSERT_TRUE(capture.installed()) << "the nofmt logger could not be installed";

  /* the v1 hierarchy answers nothing: the own group's memory.stat exists
   * but cannot be read (a directory in its place), and the no-0::-line
   * proc file leaves the v2 arm absent */
  fake_cgroup_root fake("gh0054-cgroup-v1-unreadable");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "11:memory:/v1own\n"));
  ASSERT_TRUE(fake.mkdir("/memory/v1own/memory.stat"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total()) << "an unreadable v1 memory.stat was taken for a clamp";
  EXPECT_EQ(capture.count(), 1) << "the v1-specific warning was not one-shot";
  EXPECT_NE(strstr(capture.last_message(), "memory.stat unreadable"), nullptr)
      << "the v1-specific message was not the one logged: " << capture.last_message();
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The legacy mode restores the host-wide report, and switching it off
 * restores the limit-aware one. The mode is the testing API's toggle now:
 * the MDBX_SYSRAM_LEGACY variable is read once at the library init. Runs
 * through the /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, legacy_mode_restores_host) {
#if defined(__linux__)
  fake_cgroup_root fake("gh0054-cgroup");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 16777216\nactive_file 8388608\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  const intptr_t limit_pages = pages_of(kLimitBytes);
  if (host_total() <= limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  /* the limit-aware leg forces the mode off first: an ambient
   * MDBX_SYSRAM_LEGACY=1 at the library init would otherwise false-red the
   * comparison */
  intptr_t clamped = -1;
  {
    const legacy_mode_guard unaware(false);
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &clamped, nullptr), MDBX_SUCCESS);
  }
  EXPECT_LT(clamped, host_total()) << "the fake limit was not applied in the limit-aware mode";

  {
    const legacy_mode_guard legacy(true);
    intptr_t legacy_total = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &legacy_total, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(legacy_total, host_total()) << "the legacy mode did not restore the host-wide report";
  }
  {
    const legacy_mode_guard legacy(false);
    intptr_t off_total = -1;
    ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &off_total, nullptr), MDBX_SUCCESS);
    EXPECT_EQ(off_total, clamped) << "the limit-aware mode did not keep the clamp";
  }
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The "max" sentinel means no limit at the level: with it everywhere along
 * the path, the host-wide figures stand. Runs through the
 * /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, unlimited_sentinel_reports_host) {
#if defined(__linux__)
  fake_cgroup_root fake("gh0054-cgroup-unlimited");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "max\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 16777216\nactive_file 8388608\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total()) << "the \"max\" sentinel was taken for a limit";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The v1 hierarchy binds through the /proc/self/cgroup seam, on any Linux
 * host: the fake <root>/memory/<own> tree carries the
 * hierarchical_memory_limit, the usage and the total file-page pairs, and
 * the v1 leg must clamp by them. */
TEST_F(sysraminfo_process_limit_gh0054, v1_hierarchical_limit_clamps) {
#if defined(__linux__)
  constexpr uint64_t kV1LimitBytes = UINT64_C(134217728); /* 128 MiB */
  constexpr uint64_t kV1UsageBytes = UINT64_C(33554432);  /*  32 MiB */
  constexpr uint64_t kV1FileBytes = UINT64_C(12582912);   /*  12 MiB: 8 total_inactive + 4 total_active */
  fake_cgroup_root fake("gh0054-cgroup-v1");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "11:memory:/v1own\n"));
  ASSERT_TRUE(fake.put("/memory/v1own/memory.stat",
                       "hierarchical_memory_limit 134217728\ntotal_inactive_file 8388608\ntotal_active_file "
                       "4194304\n"));
  ASSERT_TRUE(fake.put("/memory/v1own/memory.usage_in_bytes", "33554432\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  const intptr_t limit_pages = pages_of(kV1LimitBytes);
  const intptr_t avail_pages_expected = pages_of(kV1LimitBytes - kV1UsageBytes + kV1FileBytes);
  if (host_total() <= limit_pages || host_avail() <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the v1 hierarchical_memory_limit was not applied";
  EXPECT_EQ(avail_pages, avail_pages_expected)
      << "the v1 (usage - total file pages) term of the available estimate was not applied";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* On a hybrid host both hierarchies answer: the smaller numeric limit
 * (the v1's 128 MiB) binds the total, while the room is the smallest over
 * both hierarchies - the v2's 56 MiB here - not the winner's own one. Runs
 * through the /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, hybrid_min_of_v2_and_v1) {
#if defined(__linux__)
  constexpr uint64_t kV2UsageBytes = UINT64_C(218103808); /* 208 MiB used of the v2's 256 MiB */
  constexpr uint64_t kV2FileBytes = UINT64_C(8388608);    /*   8 MiB: 6 inactive + 2 active */
  fake_cgroup_root fake("gh0054-cgroup-hybrid");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n11:memory:/v1own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "268435456\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "218103808\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 6291456\nactive_file 2097152\n"));
  ASSERT_TRUE(fake.put("/memory/v1own/memory.stat",
                       "hierarchical_memory_limit 134217728\ntotal_inactive_file 0\ntotal_active_file 0\n"));
  ASSERT_TRUE(fake.put("/memory/v1own/memory.usage_in_bytes", "0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  const intptr_t limit_pages = pages_of(kRootLimitBytes);
  const intptr_t avail_pages_expected = pages_of(kLimitBytes - kV2UsageBytes + kV2FileBytes);
  if (host_total() <= limit_pages || host_avail() <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the smaller of the v2/v1 limits (the v1's) was not taken";
  EXPECT_EQ(avail_pages, avail_pages_expected) << "the smallest room over both hierarchies (the v2's) was not taken";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The v1 mount-root fallback: the own group's directory is absent from the
 * fake tree entirely (the container bind-mount shape, Docker on v1 - the
 * root is the group itself), so the root's memory.stat carries the limit.
 * On the unfixed code the fallback does not exist and the host figures
 * stand. Runs through the /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, v1_mount_root_fallback) {
#if defined(__linux__)
  constexpr uint64_t kV1LimitBytes = UINT64_C(134217728); /* 128 MiB */
  constexpr uint64_t kV1UsageBytes = UINT64_C(16777216);  /*  16 MiB */
  constexpr uint64_t kV1FileBytes = UINT64_C(8388608);    /*   8 MiB: 4 total_inactive + 4 total_active */
  fake_cgroup_root fake("gh0054-cgroup-v1-fallback");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "11:memory:/v1own\n"));
  /* only the mount root's files: no <root>/memory/v1own/ at all */
  ASSERT_TRUE(
      fake.put("/memory/memory.stat",
               "hierarchical_memory_limit 134217728\ntotal_inactive_file 4194304\ntotal_active_file 4194304\n"));
  ASSERT_TRUE(fake.put("/memory/memory.usage_in_bytes", "16777216\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  const intptr_t limit_pages = pages_of(kV1LimitBytes);
  const intptr_t avail_pages_expected = pages_of(kV1LimitBytes - kV1UsageBytes + kV1FileBytes);
  if (host_total() <= limit_pages || host_avail() <= avail_pages_expected) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }

  intptr_t total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, &avail_pages), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, limit_pages) << "the v1 mount-root fallback was not taken";
  EXPECT_EQ(avail_pages, avail_pages_expected) << "the fallback level's room was not applied";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* A literal "0" of memory.max is a kernel-accepted zero-byte limit: the
 * walk takes it as the smallest numeric one and never replaces it by the
 * ancestor's 128 MiB, and the sub-page floor of the clamp then leaves the
 * host figures standing. Runs through the /proc/self/cgroup seam, on any
 * Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, zero_limit_subpage_floor) {
#if defined(__linux__)
  fake_cgroup_root fake("gh0054-cgroup-zero");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  ASSERT_TRUE(fake.put("/memory.max", "134217728\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  intptr_t total_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &total_pages, nullptr), MDBX_SUCCESS);
  EXPECT_EQ(total_pages, host_total()) << "the sub-page zero limit was not skipped over";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The geometry contract (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1258): the
 * RAM-derived estimate behind the default geometry uses the host-wide
 * figures even when a limit binds - the fresh computation under the fake
 * limit is the red proof, for the engine computes the value once at the
 * library init (see the file comment). The sanitizer reductions of
 * assume_ram_pages() (the ASAN/Valgrind shifts) only lower the result, so
 * the host guard leaves them the headroom they need. Runs through the
 * /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, assume_ram_pages_host_wide_under_limit) {
#if defined(__linux__)
  fake_cgroup_root fake("gh0054-cgroup-geo");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  if ((host_total() + host_avail()) / 16 <= pages_of(kGeoLimitBytes)) {
    /* the /16 headroom covers the sanitizer reductions of
     * assume_ram_pages(): the ASAN halving and the Valgrind >>3 alike */
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind (the sanitizer shifts accounted)";
  }

  const size_t estimate = mdbx_tst_assume_ram_pages();
  EXPECT_GT(estimate, (size_t)pages_of(kGeoLimitBytes))
      << "the RAM-derived default-geometry estimate was clamped by the process's memory limit";
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The user-visible face of the geometry contract: an env open without any
 * explicit geometry derives the same default geo.upper whatever the
 * process's memory limit is. In-process the default is the library-init
 * snapshot and the stored geometry of a pre-created database, so this leg
 * cannot redden there: it is a characterization pin against a
 * live-recompute regression of the same hazard class (see the file
 * comment), which the fake root presents in-process without any real
 * limit; the red proof is the assume_ram_pages leg. */
TEST_F(sysraminfo_process_limit_gh0054, default_geo_upper_invariant_under_limit) {
#if defined(__linux__)
  const env_files_guard guard({"gh0054-geo-default"});
  env_closer env;
  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-geo-default", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  MDBX_envinfo info;
  ASSERT_EQ(mdbx_env_info_ex(env.handle, nullptr, &info, sizeof(info)), MDBX_SUCCESS);
  const uint64_t reference_upper = info.mi_geo.upper;
  ASSERT_GT(reference_upper, 0);
  ASSERT_EQ(env.close(), MDBX_SUCCESS);

  fake_cgroup_root fake("gh0054-cgroup-geo");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-geo-default", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_info_ex(env.handle, nullptr, &info, sizeof(info)), MDBX_SUCCESS);
  EXPECT_EQ(info.mi_geo.upper, reference_upper) << "the default geo.upper shrank under the process's memory limit";
  ASSERT_EQ(env.close(), MDBX_SUCCESS);
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The persistence hazard of the same contract: an explicit
 * mdbx_env_set_geometry() with the all-default arguments on a pre-created
 * database must keep the host-derived upper, not persist a limit-shrunk
 * one that later opens would refuse to grow beyond. Runs through the
 * /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, set_geometry_default_keeps_upper) {
#if defined(__linux__)
  const env_files_guard guard({"gh0054-geo-persist"});
  env_closer env;
  /* the pre-creation, without any limit */
  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-geo-persist", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  MDBX_envinfo info;
  ASSERT_EQ(mdbx_env_info_ex(env.handle, nullptr, &info, sizeof(info)), MDBX_SUCCESS);
  const uint64_t reference_upper = info.mi_geo.upper;
  ASSERT_GT(reference_upper, 0);
  ASSERT_EQ(env.close(), MDBX_SUCCESS);

  fake_cgroup_root fake("gh0054-cgroup-geo");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  /* the reopen under the fake limit, with the explicit all-default
   * geometry request */
  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-geo-persist", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_set_geometry(env.handle, -1, -1, -1, -1, -1, -1), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_info_ex(env.handle, nullptr, &info, sizeof(info)), MDBX_SUCCESS);
  EXPECT_EQ(info.mi_geo.upper, reference_upper) << "the all-default set_geometry persisted a limit-shrunk upper";
  ASSERT_EQ(env.close(), MDBX_SUCCESS);
#else
  GTEST_SKIP() << "cgroups are Linux-only";
#endif
}

/* The clamp's scope stops at the live-memory budgets: the automatic
 * MDBX_opt_txn_dp_limit of an env open still follows the limit (the same
 * query path the geometry legs deliberately bypass). The same /16 headroom
 * as the assume_ram_pages leg keeps the /42 estimates strictly apart, so
 * the EXPECT_LT cannot false-red on an integer-division equality. Runs
 * through the /proc/self/cgroup seam, on any Linux host. */
TEST_F(sysraminfo_process_limit_gh0054, dp_limit_still_clamped_under_limit) {
#if defined(__linux__)
  const env_files_guard guard({"gh0054-dp-limit"});
  /* the same /16 headroom as the assume_ram_pages leg, but over the
   * EFFECTIVE figures - the same clamped report the dp_limit itself is
   * computed from: under an ambient limit the legacy host-wide figures
   * would pass the guard while the real dp_limit could not clear the fake
   * one (a false-red), so the legacy ones would lie here */
  intptr_t ambient_total = -1, ambient_avail = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &ambient_total, &ambient_avail), MDBX_SUCCESS);
  if ((ambient_total + ambient_avail) / 16 <= pages_of(kGeoLimitBytes)) {
    GTEST_SKIP() << "the cell host (under its ambient limit) is too small for the fake limit to bind";
  }
  env_closer env;
  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-dp-limit", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  uint64_t host_dp_limit = 0;
  ASSERT_EQ(mdbx_env_get_option(env.handle, MDBX_opt_txn_dp_limit, &host_dp_limit), MDBX_SUCCESS);
  ASSERT_GT(host_dp_limit, 0);
  ASSERT_EQ(env.close(), MDBX_SUCCESS);

  fake_cgroup_root fake("gh0054-cgroup-geo");
  ASSERT_TRUE(fake.put("/proc-self-cgroup", "0::/v2own\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.max", "67108864\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.current", "0\n"));
  ASSERT_TRUE(fake.put("/v2own/memory.stat", "inactive_file 0\nactive_file 0\n"));
  const proc_cgroup_file_override proc_override(fake);
  const cgroup_root_override root_override(fake);

  ASSERT_EQ(mdbx_env_create(&env.handle), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env.handle, "gh0054-dp-limit", MDBX_env_flags_t(0), 0644), MDBX_SUCCESS);
  uint64_t clamped_dp_limit = 0;
  ASSERT_EQ(mdbx_env_get_option(env.handle, MDBX_opt_txn_dp_limit, &clamped_dp_limit), MDBX_SUCCESS);
  EXPECT_LT(clamped_dp_limit, host_dp_limit) << "the automatic dp_limit was not clamped by the limit";
  ASSERT_EQ(env.close(), MDBX_SUCCESS);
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
TEST_F(sysraminfo_process_limit_gh0054, job_object_limit_clamps) {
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

  const intptr_t limit_pages = pages_of(kJobLimitBytes);
  intptr_t page_size = -1, total_pages = -1, avail_pages = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, &total_pages, &avail_pages), MDBX_SUCCESS);
  ASSERT_GT(page_size, 0);
  EXPECT_LE(avail_pages, total_pages);
  EXPECT_LE(total_pages, limit_pages) << "the job limit was not applied";
  if (host_total() > limit_pages) {
    EXPECT_EQ(total_pages, limit_pages) << "the job limit was not applied exactly";
  }

  memset(&info, 0, sizeof(info));
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  info.JobMemoryLimit = (SIZE_T)kJobLimitBytes;
  info.ProcessMemoryLimit = (SIZE_T)kProcessLimitBytes;
  ASSERT_TRUE(SetInformationJobObject(holder.job, JobObjectExtendedLimitInformation, &info, sizeof(info)));

  intptr_t process_total = -1, process_avail = -1;
  ASSERT_EQ(mdbx_get_sysraminfo(nullptr, &process_total, &process_avail), MDBX_SUCCESS);
  const intptr_t process_limit_pages = pages_of(kProcessLimitBytes);
  if (host_total() <= process_limit_pages) {
    GTEST_SKIP() << "the cell host is too small for the fake limit to bind";
  }
  EXPECT_LE(process_avail, process_total);
  EXPECT_EQ(process_total, process_limit_pages) << "the PROCESS_MEMORY limit (the smaller active one) was not applied";
}

#else /* not Windows: the leg states its absence */

TEST_F(sysraminfo_process_limit_gh0054, job_object_limit_clamps) { GTEST_SKIP() << "job objects are Windows-only"; }

#endif /* Windows */
