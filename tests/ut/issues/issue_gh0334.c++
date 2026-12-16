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
/// \author Andrea Lanfranchi (https://github.com/AndreaLanfranchi)

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/child-log.h++"
#include "../../support/env-guard.h++"
#include "../../support/mapping-layout.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"
#include "tool_runner.h++"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif /* !_WIN32 */

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/334 (read-only part)
//
// In a process that opened the database with MDBX_RDONLY, osal_mresize() (POSIX) recorded the size of the database,
// clamped to the NEW upper bound, before it tried to grow the mapping. When the growth failed, the recorded size
// stayed larger than the mapping: the first read transaction failed with MDBX_UNABLE_EXTEND_MAPSIZE, the next one
// found the recorded size large enough, succeeded and read past the end of the mapping (Debug builds abort on the
// size/limit assertion of dxb_resize()).
//
// The test opens the database read-only, lets a child process (the same binary) raise the upper bound and grow the
// database to about twice the read-only mapping, and reserves the address range right after the mapping, so the
// mapping cannot grow in place (the usual case on Linux, where the mapping lies right below other mappings). Every
// read transaction must then either fail or see a mapping as large as the recorded size. The child's raise relocates
// the mapping when the room above is occupied (the move is permitted and no reader of the child holds a snapshot),
// so the recorded-size scenario is exercised on every platform.

namespace {

constexpr intptr_t kMiB = intptr_t(1) << 20;
constexpr intptr_t kUpper = 16 * kMiB;
constexpr int kRecords = 2000;
const char *const kPath = "issue334.mdbx";
const char *const kChildVar = "MDBX_TEST_GH334_CHILD";
const char kValue[] = "a value of the records written before the database grows";

/* Reserves the address range right after the mapping of the environment until destruction. When the reservation
 * fails, the range is already in use by something else, which blocks the growth in place as well. */
class block_after_mapping {
  void *addr = nullptr;
  size_t len = 0;

public:
  explicit block_after_mapping(const MDBX_env *env) {
    void *base = nullptr;
    size_t limit = 0;
    if (mdbx_tst_env_mapping(env, &base, &limit, nullptr) != MDBX_SUCCESS)
      return;
    void *const want = static_cast<char *>(base) + limit;
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    len = si.dwAllocationGranularity;
    addr = VirtualAlloc(want, len, MEM_RESERVE, PAGE_NOACCESS);
#else
    const long page = sysconf(_SC_PAGESIZE);
    len = (page > 0) ? size_t(page) : 4096;
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
    flags |= MAP_FIXED_NOREPLACE;
#endif
    void *const got = mmap(want, len, PROT_NONE, flags, -1, 0);
    if (got == want)
      addr = got;
    else if (got != MAP_FAILED)
      munmap(got, len);
#endif
  }
  block_after_mapping(const block_after_mapping &) = delete;
  block_after_mapping &operator=(const block_after_mapping &) = delete;
  ~block_after_mapping() {
    if (addr) {
#if defined(_WIN32)
      VirtualFree(addr, 0, MEM_RELEASE);
#else
      munmap(addr, len);
#endif
    }
  }
};

/* Sets the variable that marks the child process, and clears it on every exit path. */
struct child_var_scope {
  static void set(bool on) {
#if defined(_WIN32)
    /* the Win32 environment block, which CreateProcess() passes to the child */
    SetEnvironmentVariableA(kChildVar, on ? "1" : nullptr);
#else
    if (on)
      setenv(kChildVar, "1", 1);
    else
      unsetenv(kChildVar);
#endif
  }
  child_var_scope() { set(true); }
  ~child_var_scope() { set(false); }
  child_var_scope(const child_var_scope &) = delete;
  child_var_scope &operator=(const child_var_scope &) = delete;
};

/* The child's lifetime budget in native seconds (tests/AGENTS.md, "Test
 * timeouts", the in-test budgets bullet: it goes through
 * mdbx_tst_scaled_wait_seconds() at the use site). At the bound
 * tool_runner::run() kills and reaps a hung child and answers -2 for it. The
 * parent's own legs are light (a small database, three reads), so the bound
 * ends the unit inside its manifest entry (mapsize-fail-ro-gh0334=30 of
 * tests/test-timeouts.cmake). */
constexpr unsigned kChildRunSeconds = 20;

/* Opens the unnamed (main) table per the public API: the same handle the
 * internal MAIN_DBI refers to. */
MDBX_dbi main_dbi(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi));
  return dbi;
}

void create_database() {
  mdbx::env_managed env(kPath,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, kMiB, kUpper, kMiB, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  mdbx::txn_managed txn = env.start_write();
  const MDBX_dbi dbi = main_dbi(txn.handle());
  for (int i = 0; i < kRecords; ++i) {
    char key[16];
    const int n = std::snprintf(key, sizeof(key), "k%08d", i);
    MDBX_val k = {key, size_t(n)}, v = {const_cast<char *>(kValue), sizeof(kValue)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(txn.commit());
}

/* Starts a read transaction; when it succeeds, reads every record, which touches the whole used part of the
 * database. Either way the recorded size must not exceed the mapping. */
void read_all(mdbx::env_managed &env) {
  mdbx::txn_managed txn;
  const int rc = mdbx_tst_rc_of([&] { txn = env.start_read(); });
  ASSERT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_UNABLE_EXTEND_MAPSIZE) << rc << " " << mdbx_strerror(rc);
  size_t limit = 0, current = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), nullptr, &limit, &current));
  ASSERT_LE(current, limit) << "the recorded size exceeds the mapping";
  if (rc != MDBX_SUCCESS)
    return;
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(main_dbi(txn.handle())));
  MDBX_val key, value;
  size_t count = 0;
  for (int err = mdbx_cursor_get(cursor.handle(), &key, &value, MDBX_FIRST); err == MDBX_SUCCESS;
       err = mdbx_cursor_get(cursor.handle(), &key, &value, MDBX_NEXT))
    count += value.iov_len;
  cursor.close();
  EXPECT_GT(count, size_t(0));
}

} // namespace

/* Child process of read_only_size_stays_within_mapping: raises the upper bound and grows the database to about twice
 * the read-only mapping (each value takes five pages). The parent owns the database files. */
TEST(mapsize_fail_ro_gh0334, DISABLED_grow_database) {
  const char *const spawned = std::getenv(kChildVar);
  if (!spawned || !*spawned) {
    GTEST_SKIP() << "runs only as the child process of read_only_size_stays_within_mapping";
    return;
  }
  /* the raise and the grow run in both transports: the scenario is the original grow behavior of
   * this issue, skipping it in the option-off cells would leave the parent's own assertions unmet;
   * the alias-below-main witness below is diagnostic only (no alias in the option-off build,
   * the witness reads zero) and is not pinned to the MDBX_META_RW_ALIAS build option here */
  /* the database was created by create_database() with its geometry and nothing changed it before this
   * open, so the same geometry is passed here (the C form of this open passed none; the open shares the
   * parent's lock, so the database's own geometry is taken in any case) */
  mdbx::env_managed env(kPath,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, kMiB, kUpper, kMiB, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  /* the raise's Windows probe conflicts are only diagnosable from here: the alias-below-main
   * witness and the geometry verdict go into the captured gtest output (the address itself is
   * never exposed, see mdbx_tst_meta_alias_below) */
  /* the witness is read BEFORE the raise (the placement the raise's probe needs) and again
   * after (the raise may remap the base); both labeled, the raise asserted once */
  void *base = nullptr;
  size_t limit = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base, &limit, nullptr));
  /* the layout before the raise: whatever occupies the raise-probe range may be mapped during the
   * open, not only at the raise - both snapshots separate the two */
  dump_mapping_layout("gh0334-child-before", base, kUpper, 4 * kUpper);
  const int below_open = mdbx_tst_meta_alias_below(env.handle());
  const int raise_rc = mdbx_env_set_geometry(env.handle(), -1, -1, 4 * kUpper, -1, -1, -1);
  const int below_after = mdbx_tst_meta_alias_below(env.handle());
  std::cout << "[gh0334-child ] alias_below_main(open)=" << below_open << " raise_rc=" << raise_rc
            << " alias_below_main(after)=" << below_after << std::endl;
  if (raise_rc != MDBX_SUCCESS)
    /* the occupant of the range above the mapping is seen only from this process */
    dump_mapping_raise_refusal("gh0334-child", base, kUpper, limit, 4 * kUpper);
  ASSERT_EQ(MDBX_SUCCESS, raise_rc);
  MDBX_envinfo info;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)));
  /* sized in pages: the element size, not the count, absorbs the page size */
  const std::vector<char> value(size_t(info.mi_dxb_pagesize) * 4, 'g');
  const int count = int(kUpper * 3 / 2 / intptr_t(value.size()));
  mdbx::txn_managed txn = env.start_write();
  const MDBX_dbi dbi = main_dbi(txn.handle());
  for (int i = 0; i < count; ++i) {
    char key[16];
    const int n = std::snprintf(key, sizeof(key), "g%08d", i);
    MDBX_val k = {key, size_t(n)}, v = {const_cast<char *>(value.data()), value.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &k, &v, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(txn.commit());
}

TEST(mapsize_fail_ro_gh0334, read_only_size_stays_within_mapping) {
  const env_files_guard guard({kPath});
  MDBX_TST_TIMEOUT_SKIP();
  ASSERT_NO_FATAL_FAILURE(create_database());

  /* the database carries the geometry create_database() gave it and nothing changed it at this open,
   * so the same geometry is passed (the C form of this read-only open passed none; a read-only open
   * takes the database's own geometry in any case) */
  mdbx::env_managed env(kPath,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, kMiB, kUpper, kMiB, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().readonly(), false);
  ASSERT_NO_FATAL_FAILURE(read_all(env));

  /* CTest passes the path of this executable, since executable_dir() falls back to "." where /proc/self/exe is
   * missing (e.g. FreeBSD); a direct run without it looks next to the running executable */
  const char *const self = std::getenv("MDBX_TEST_GH334_SELF");
  std::string child = tool_runner::executable_dir() + "/t_mapsize-fail-ro-gh0334";
#if defined(_WIN32)
  child += ".exe";
#endif
  if (self && *self)
    child = self;
  {
    const child_var_scope child_var;
    /* The child's stdout/stderr go into one captured file (run() opens it
     * once for both streams): the child prints the raise's diagnostics there
     * (the alias witness and a raise refusal's mapping layout), and whatever
     * it flushed survives the budget kill, so a hang stays diagnosable. */
    const std::string child_log = mdbx_tst::child_log_path();
    const mdbx_tst::child_log_guard log_guard{child_log};
    ASSERT_EQ(0, tool_runner::run({child, "--gtest_filter=mapsize_fail_ro_gh0334.DISABLED_grow_database",
                                   "--gtest_also_run_disabled_tests", "--gtest_brief=1"},
                                  nullptr, child_log.c_str(), child_log.c_str(),
                                  (int)mdbx_tst_scaled_wait_seconds(kChildRunSeconds)))
        << "the child process failed to grow the database"
           " (-2 means killed by the child lifetime budget); its output:\n"
        << mdbx_tst::child_log_excerpt(child_log.c_str());
  }

  MDBX_envinfo info;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)));
  ASSERT_GT((info.mi_last_pgno + 1) * info.mi_dxb_pagesize, info.mi_mapsize)
      << "the database did not grow past the read-only mapping";

  const block_after_mapping block(env.handle());
  ASSERT_NO_FATAL_FAILURE(read_all(env));
  ASSERT_NO_FATAL_FAILURE(read_all(env));
}
