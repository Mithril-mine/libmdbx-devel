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

#include "../../support/child-log.h++"
#include "../../support/env-guard.h++"
#include "../../support/mapping-layout.h++"
#include "../../support/meta-alias-skip.h++"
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

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/315
//
// 1. mdbx_env_set_geometry() that changes the upper bound may re-create the mapping at another address. On POSIX the
//    only veto was a reader of this process in ANOTHER thread that is not parked, so a read transaction of the calling
//    thread, a parked read transaction and the caller's own write transaction kept pointers into the old mapping: the
//    next access through a cursor or a value read before the call crashed.
// 2. mdbx_env_warmup() without a transaction took the used size from the newest meta. Another process may have grown
//    the database past this process's mapping (only a transaction start extends the mapping), so warmup touched pages
//    beyond the end of the mapping and crashed.
//
// The tests reserve the address range right after the mapping, so the mapping cannot grow in place: a resize that may
// move the mapping then has to move it, and a touch past the end of the mapping faults. A mapping that must stay in
// place reports MDBX_UNABLE_EXTEND_MAPSIZE instead. A raise with the move permission and no live readers relocates
// the mapping when the room above is occupied (the same behavior on every platform); a live reader of this process
// or the caller's own write transaction vetoes the move, so those cases keep the mapping in place or get the refusal;
// the warmup case reproduces on every platform.

namespace {

constexpr intptr_t kMiB = intptr_t(1) << 20;
constexpr intptr_t kUpper = 16 * kMiB;
constexpr int kRecords = 2000;
const char kValue[] = "a value read before the resize and dereferenced after it";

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

/* Opens the unnamed (main) table per the public API: the same handle the
 * internal MAIN_DBI refers to. */
MDBX_dbi main_dbi(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi));
  return dbi;
}

/* no durability is needed; the child process of the warmup case must open with the same mode.
 * With `nosticky` the environment opens with MDBX_NOSTICKYTHREADS: any thread of the process may
 * work with the database, so none of them can be frozen or vetted for a remap (see
 * resize_nosticky() below). */
void open_env(const char *path, intptr_t upper, mdbx::env_managed &env, const bool nosticky = false) {
  env =
      mdbx::env_managed(path,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, kMiB, upper, kMiB, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail().no_sticky_threads(nosticky), false);
}

/* Like open_env(), but creates the datafile notably larger than the data written afterwards and with a
 * fine-grained grow/shrink granularity: the shrink target is aligned up to the growth step (a coarse 1MiB step
 * would align the truncation away), and the shrink predicate requires a gap between the file size and the used
 * size, which appears when the data is deleted below a file that was grown beforehand. */
void open_env_fine(const char *path, intptr_t upper, mdbx::env_managed &env) {
  env = mdbx::env_managed(
      path,
      mdbx::env_managed::create_parameters()
          .set_geometry(mdbx::geometry(-1, 15 * kMiB, upper, intptr_t(1) << 16, intptr_t(1) << 18, -1))
          .set_file_mode_bits(0644),
      mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
}

void seed(mdbx::env_managed &env) {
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

/* Binds `cursor`, which its constructor has created, to `txn`, positions it at the first record and returns
 * the value it points to. */
void position_first(mdbx::txn_managed &txn, mdbx::cursor_managed &cursor, MDBX_val *held) {
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bind(txn.handle(), cursor.handle(), main_dbi(txn.handle())));
  MDBX_val key;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &key, held, MDBX_FIRST));
  ASSERT_EQ(sizeof(kValue), held->iov_len);
}

/* Raises the upper bound while `txn` holds the cursor and the value read through it. The mapping must stay where it
 * is, and both must remain usable afterwards. */
void resize_under_live_txn(MDBX_env *env, MDBX_txn *txn, MDBX_cursor *cursor, const MDBX_val &held, bool park) {
  const block_after_mapping block(env);
  void *base = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env, &base, nullptr, nullptr));
  if (park) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_park(txn, false));
  }
  const int rc = mdbx_env_set_geometry(env, -1, -1, 4 * kUpper, -1, -1, -1);
  /* the raise is refused with MDBX_UNABLE_EXTEND_MAPSIZE on every platform: on POSIX the caller's
   * own write transaction or a live reader of this process (a parked one keeps its slot) vetoes the
   * move/un-map, so the raise cannot grow in place over the blocked room; on Windows the same veto
   * legs apply (a write transaction, or the own live slot of a read transaction), plus the raise is
   * refused at the exclusive remap-lock takeover when the read transaction holds it shared - the
   * probe then reports MDBX_UNABLE_EXTEND_MAPSIZE */
  EXPECT_EQ(MDBX_UNABLE_EXTEND_MAPSIZE, rc) << rc << " " << mdbx_strerror(rc);
  if (park) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_unpark(txn, false));
  }
  void *base_after = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env, &base_after, nullptr, nullptr));
  ASSERT_EQ(base, base_after) << "the mapping moved under a live transaction";
  EXPECT_EQ(0, std::memcmp(held.iov_base, kValue, sizeof(kValue)));
  MDBX_val key, value;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &value, MDBX_NEXT));
}

/* Reads the seed's first record back through a fresh read transaction: pins the moved (or intact)
 * mapping, the reattached/relocated meta alias and the coherence of the views - valid whether the
 * raise moved the base or was refused. The transaction is ended on every path, so the checks after
 * its begin are non-fatal; a fatal failure here propagates to the caller's ASSERT_NO_FATAL_FAILURE. */
void read_back_seed_first(MDBX_env *env, const char *const cursor_context) {
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn));
  MDBX_cursor *cursor = nullptr;
  MDBX_val key, value;
  /* the checks after the cursor's open are non-fatal, so the single close here covers every path */
  if (mdbx_cursor_open(txn, main_dbi(txn), &cursor) == MDBX_SUCCESS) {
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &value, MDBX_FIRST));
    EXPECT_EQ(sizeof(kValue), value.iov_len);
    EXPECT_EQ(0, std::memcmp(value.iov_base, kValue, sizeof(kValue)));
    /* a cursor created by mdbx_cursor_open() is owned by the caller and must be closed explicitly,
     * the transaction's end leaves it allocated */
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_close2(cursor));
  } else
    ADD_FAILURE() << "unable to open a cursor " << cursor_context;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_abort(txn));
}

/* Without live transactions the resize may move the mapping again: a stale reader slot must not veto it.
 * With the move permission and no live readers, a raise whose growth room is occupied relocates the
 * mapping (the same behavior POSIX already had), so the raise succeeds on every platform. */
void resize_without_txn(MDBX_env *env) {
  const block_after_mapping block(env);
  const int rc = mdbx_env_set_geometry(env, -1, -1, 8 * kUpper, -1, -1, -1);
  EXPECT_EQ(MDBX_SUCCESS, rc) << mdbx_strerror(rc);
  /* the raise may have moved the base: a committing write transaction exercises the meta commit
   * through the reattached (Windows) or relocated (POSIX) alias, whose view must stay coherent
   * after the remap; the added record's key sorts after the seed's ones, so the read-back below
   * still sees the seed's first record */
  MDBX_txn *wtxn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &wtxn));
  MDBX_val wk = {const_cast<char *>("post-move"), 9}, wv = {const_cast<char *>(kValue), sizeof(kValue)};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(wtxn, main_dbi(wtxn), &wk, &wv, MDBX_UPSERT));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_txn_commit(wtxn));
  /* the seed's first record must read back through a fresh read transaction, which pins the moved
   * mapping, the meta alias and the coherence of the views (on POSIX the mapping may or may not
   * have moved, the read-back is valid either way) */
  ASSERT_NO_FATAL_FAILURE(read_back_seed_first(env, "over the raised mapping"));
}

void resize_under_read_txn(const char *path, bool park) {
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env(path, kUpper, env));
  ASSERT_NO_FATAL_FAILURE(seed(env));
  {
    mdbx::txn_managed txn = env.start_read();
    mdbx::cursor_managed cursor;
    MDBX_val held;
    ASSERT_NO_FATAL_FAILURE(position_first(txn, cursor, &held));
    ASSERT_NO_FATAL_FAILURE(resize_under_live_txn(env.handle(), txn.handle(), cursor.handle(), held, park));
  }
  ASSERT_NO_FATAL_FAILURE(resize_without_txn(env.handle()));
}

/* Under MDBX_NOSTICKYTHREADS no thread of this process can be frozen or vetted, so a raise whose
 * growth room is occupied must neither move the mapping nor run the same-address un-map/remap of
 * a larger extent: the POSIX veto strips the un-map/move permission and the raise is refused with
 * the mapping and the base untouched, on Windows the occupied-room probe refuses before the
 * un-map/remap. The test pins both refusals, the intact base and the data. */
void resize_nosticky(const char *path) {
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env(path, kUpper, env, true));
  ASSERT_NO_FATAL_FAILURE(seed(env));
  const block_after_mapping block(env.handle());
  void *base = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base, nullptr, nullptr));
  const int rc = mdbx_env_set_geometry(env.handle(), -1, -1, 4 * kUpper, -1, -1, -1);
  /* the refusal is exactly MDBX_UNABLE_EXTEND_MAPSIZE on every platform: without the move/un-map
   * permission the Linux mremap() fails with ENOMEM, the non-Linux arm reaches its un-map-forbidden
   * leg, and the Windows occupied-room probe refuses before the un-map */
  EXPECT_EQ(MDBX_UNABLE_EXTEND_MAPSIZE, rc) << rc << " " << mdbx_strerror(rc);
  void *base_after = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base_after, nullptr, nullptr));
  ASSERT_EQ(base, base_after) << "the mapping moved under MDBX_NOSTICKYTHREADS";
  /* the mapping stays intact: a fresh read transaction reads the seed's first record back */
  ASSERT_NO_FATAL_FAILURE(read_back_seed_first(env.handle(), "over the refused raise"));
}

MDBX_envinfo measure_env(MDBX_env *env) {
  MDBX_envinfo info;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(env, nullptr, &info, sizeof(info)));
  return info;
}

const char *const kGrowPath = "issue315-warmup.mdbx";
const char *const kChildVar = "MDBX_TEST_GH315_CHILD";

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
 * budget is the unit's only in-test wait: the parent's own legs and the
 * sibling legs of the binary are light in-process resizes, so a child that
 * runs to the bound ends the unit inside its manifest entry
 * (geometry-mapping-gh0315=30 of tests/test-timeouts.cmake). */
constexpr unsigned kChildRunSeconds = 20;

} // namespace

TEST(geometry_mapping_gh0315, geometry_keeps_mapping_of_read_txn_in_calling_thread) {
  const env_files_guard guard({"issue315-read.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  resize_under_read_txn("issue315-read.mdbx", false);
}

TEST(geometry_mapping_gh0315, geometry_keeps_mapping_of_parked_read_txn) {
  const env_files_guard guard({"issue315-parked.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  resize_under_read_txn("issue315-parked.mdbx", true);
}

TEST(geometry_mapping_gh0315, geometry_keeps_mapping_of_write_txn_in_calling_thread) {
  const env_files_guard guard({"issue315-write.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env("issue315-write.mdbx", kUpper, env));
  ASSERT_NO_FATAL_FAILURE(seed(env));
  {
    mdbx::txn_managed txn = env.start_write();
    {
      mdbx::cursor_managed cursor;
      MDBX_val held;
      ASSERT_NO_FATAL_FAILURE(position_first(txn, cursor, &held));
      ASSERT_NO_FATAL_FAILURE(resize_under_live_txn(env.handle(), txn.handle(), cursor.handle(), held, false));
    }
    /* the write transaction stays usable */
    MDBX_val k = {const_cast<char *>("after"), 5}, v = {const_cast<char *>(kValue), sizeof(kValue)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi(txn.handle()), &k, &v, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_NO_FATAL_FAILURE(resize_without_txn(env.handle()));
}

/* Under MDBX_NOSTICKYTHREADS a raise is refused instead of running an un-map/remap that no thread
 * could be frozen or vetted for (see resize_nosticky() above). */
TEST(geometry_mapping_gh0315, resize_under_nostickythreads) {
  const env_files_guard guard({"issue315-nosticky.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  resize_nosticky("issue315-nosticky.mdbx");
}

/* Checks the shrink chain end-to-end: a committing transaction must truncate the oversized datafile down to
 * the used size, without moving the mapping base and without harming the data. */
TEST(geometry_mapping_gh0315, commit_shrinks_file) {
  const env_files_guard guard({"issue315-shrink.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env_fine("issue315-shrink.mdbx", kUpper, env));
  const MDBX_envinfo grown = measure_env(env.handle());
  ASSERT_GT(uint64_t(grown.mi_dxb_fsize), uint64_t(kUpper) * 3 / 4) << "the datafile was not created oversized";
  void *base = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base, nullptr, nullptr));
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_val k = {const_cast<char *>("kept"), 4}, v = {const_cast<char *>(kValue), sizeof(kValue)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi(txn.handle()), &k, &v, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
  }
  const MDBX_envinfo shrunk = measure_env(env.handle());
  EXPECT_LT(uint64_t(shrunk.mi_dxb_fsize), uint64_t(grown.mi_dxb_fsize) - 8 * kMiB)
      << "the committing transaction did not truncate the datafile";
  void *base_after = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base_after, nullptr, nullptr));
  EXPECT_EQ(base, base_after) << "the shrink moved the mapping base";
  const MDBX_val key = {const_cast<char *>("kept"), 4};
  MDBX_val value;
  {
    mdbx::txn_managed txn = env.start_read();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), main_dbi(txn.handle()), &key, &value));
    EXPECT_EQ(sizeof(kValue), value.iov_len);
    EXPECT_EQ(0, std::memcmp(value.iov_base, kValue, sizeof(kValue)));
  }
  {
    /* the environment reopens consistently over the truncated file */
    /* the database carries the geometry open_env_fine() created it with and nothing changed it since, so
     * the same helper passes that geometry again (the C form of this reopen passed none) */
    ASSERT_NO_THROW(env.close());
    ASSERT_NO_FATAL_FAILURE(open_env_fine("issue315-shrink.mdbx", kUpper, env));
    mdbx::txn_managed txn = env.start_read();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), main_dbi(txn.handle()), &key, &value));
    EXPECT_EQ(sizeof(kValue), value.iov_len);
    EXPECT_EQ(0, std::memcmp(value.iov_base, kValue, sizeof(kValue)));
  }
}

/* The shrink alongside a parked reader: the committing transactions must succeed on every platform, the file
 * gets truncated (in place on POSIX even while the reader is parked; deferred until the reader is gone on
 * Windows, where the parked reader holds the remap-lock shared), and the parked reader survives on POSIX. */
TEST(geometry_mapping_gh0315, commit_shrink_with_parked_reader) {
  const env_files_guard guard({"issue315-shrink-parked.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env_fine("issue315-shrink-parked.mdbx", kUpper, env));
  const MDBX_envinfo grown = measure_env(env.handle());
  ASSERT_GT(uint64_t(grown.mi_dxb_fsize), uint64_t(kUpper) * 3 / 4) << "the datafile was not created oversized";
  {
    mdbx::txn_managed reader = env.start_read();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_park(reader.handle(), false));
    {
      mdbx::txn_managed txn = env.start_write();
      MDBX_val k = {const_cast<char *>("kept"), 4}, v = {const_cast<char *>(kValue), sizeof(kValue)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi(txn.handle()), &k, &v, MDBX_UPSERT));
      ASSERT_NO_THROW(txn.commit());
    }
#if !defined(_WIN32)
    EXPECT_TRUE(measure_env(env.handle()).mi_dxb_fsize < grown.mi_dxb_fsize - 8 * kMiB)
        << "a parked reader must not block the in-place shrink";
#endif
    /* the reader either survives, or is ousted/reset as a GC laggard by design */
    const int unpark_rc = mdbx_txn_unpark(reader.handle(), false);
    ASSERT_TRUE(unpark_rc == MDBX_SUCCESS || unpark_rc == MDBX_OUSTED) << unpark_rc;
    ASSERT_NO_THROW(reader.abort());
  }
  /* on Windows the attempt was deferred until the reader released the remap-lock: a later commit completes it */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_val k = {const_cast<char *>("touch"), 5}, v = {const_cast<char *>(kValue), sizeof(kValue)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi(txn.handle()), &k, &v, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
  }
  EXPECT_LT(uint64_t(measure_env(env.handle()).mi_dxb_fsize), uint64_t(grown.mi_dxb_fsize) - 8 * kMiB)
      << "the shrink did not settle";
}

/* Child process of warmup_stays_within_mapping: raises the upper bound and grows the database to about twice the
 * mapping of the parent (each value takes five pages). The parent owns the database files. */
TEST(geometry_mapping_gh0315, DISABLED_grow_database) {
  const char *const spawned = std::getenv(kChildVar);
  if (!spawned || !*spawned) {
    GTEST_SKIP() << "runs only as the child process of warmup_stays_within_mapping";
    return;
  }
  /* the raise and the grow run in both transports: the scenario is the original warmup behavior of
   * this issue (the child raises the upper bound and grows the database past the parent's mapping),
   * skipping it in the option-off cells would leave the parent's own assertions unmet; only the
   * alias witness below is pinned to the MDBX_META_RW_ALIAS build option */
  /* the database was created by the parent through open_env() and nothing changed it before this open, so
   * the same helper passes that geometry here (the C form of this open passed none); the open shares the
   * parent's lock, so the database's own geometry is taken in any case */
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env(kGrowPath, kUpper, env));
  /* the raise's Windows probe conflicts are only diagnosable from here (see gh0334's child) */
  /* the witness is read BEFORE the raise (the placement the raise's probe needs) and again
   * after (the raise may remap the base); both labeled, the raise asserted once */
  void *base = nullptr;
  size_t limit = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), &base, &limit, nullptr));
  /* the layout before the raise: whatever occupies the raise-probe range may be mapped during the
   * open, not only at the raise - both snapshots separate the two */
  dump_mapping_layout("gh0315-child-before", base, kUpper, 4 * kUpper);
  const int below_open = mdbx_tst_meta_alias_below(env.handle());
  const int raise_rc = mdbx_env_set_geometry(env.handle(), -1, -1, 4 * kUpper, -1, -1, -1);
  const int below_after = mdbx_tst_meta_alias_below(env.handle());
  std::cout << "[gh0315-child ] alias_below_main(open)=" << below_open << " raise_rc=" << raise_rc
            << " alias_below_main(after)=" << below_after << std::endl;
  if (raise_rc != MDBX_SUCCESS)
    /* the occupant of the range above the mapping is seen only from this process */
    dump_mapping_raise_refusal("gh0315-child", base, kUpper, limit, 4 * kUpper);
  ASSERT_EQ(MDBX_SUCCESS, raise_rc);
#if !defined(_WIN32)
  /* pins the relocation: the witness is the alias-below-the-CURRENT-base boolean read after the
   * raise, so without meta_rw_alias_relocate_after_move() a top-down moved base would leave the
   * alias above it and fail here. On Windows the alias keeps its old address across the remap
   * window by design (the frozen-writer protocol, no relocation), so the witness may legitimately
   * differ there and is not asserted. The option-off build has no alias at all (the witness reads
   * zero), so there is nothing to pin in the option-off cells. */
  if (MDBX_TST_META_ALIAS_OPTION_PRESENT()) {
    ASSERT_EQ(1, below_after) << "the alias did not land below the new base after the raise";
  }
#endif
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

TEST(geometry_mapping_gh0315, warmup_stays_within_mapping) {
  const env_files_guard guard({kGrowPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env;
  ASSERT_NO_FATAL_FAILURE(open_env(kGrowPath, kUpper, env));
  ASSERT_NO_FATAL_FAILURE(seed(env));

  /* CTest passes the path of this executable, since executable_dir() falls back to "." where /proc/self/exe is
   * missing (e.g. FreeBSD); a direct run without it looks next to the running executable */
  const char *const self = std::getenv("MDBX_TEST_GH315_SELF");
  std::string child = tool_runner::executable_dir() + "/t_geometry-mapping-gh0315";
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
    ASSERT_EQ(0, tool_runner::run({child, "--gtest_filter=geometry_mapping_gh0315.DISABLED_grow_database",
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
      << "the database did not grow past the mapping of this process";
  const block_after_mapping block(env.handle());
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_warmup(env.handle(), nullptr, MDBX_warmup_force, 0));
  /* the readahead edge set before touching the pages must lie within the mapping, so the test does not depend on
   * the touch past the mapping to fault */
  size_t current = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_env_mapping(env.handle(), nullptr, nullptr, &current));
  EXPECT_LE(mdbx_tst_env_readahead_bytes(env.handle()), uint64_t(current));
}
