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

/// The `MDBX_opt_release_cache_on_close` contract
/// (https://github.com/Mithril-mine/libmdbx-devel/issues/53): a durable close
/// of the last user advises the OS to drop the data file's clean cached pages,
/// and nothing of this happens by default, for a non-last-user close, or when
/// the close leaves pages unsynced (a `dont_sync` close of an async-commit
/// environment), while a `dont_sync` close of a fully synced environment is
/// durable in effect and still advises. The read-only last-user close advises
/// as well (its pages are clean), and an environment opened without a lock
/// file never performs the release - the two stated contracts of the option's
/// Doxygen (mdbx.h), each pinned by its own leg. The residency is measured by
/// `mincore()` over a read-only
/// mapping, the fincore way of the issue: such a measurement does not fault
/// the pages in.
///
/// The residency legs are compile-gated on `POSIX_FADV_DONTNEED` and skipped
/// with the reason elsewhere: those platforms (Windows et al) take the
/// `MDBX_ENOSYS` contract leg below, which is their coverage; the residency
/// legs are covered by the Linux cells. The drop assertions are strict
/// relative (the residue must fall at least four-fold against the measured
/// before-close residency), not an absolute zero: the kernel noise floor of a
/// shared machine is unnamed but nonzero, while the engine's own effect is a
/// full drop of the clean pages.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../test-env.h++"

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/vfs.h>
#endif /* __linux__ */
#endif /* !_WIN32 */

/* The POSIX-only residency legs are compile-gated on POSIX_FADV_DONTNEED:
 * the support headers of the busy-holder leg (sys/wait.h and friends
 * inside) here, the helpers and the size constants under the second gate
 * below. On the platforms without the advise (Windows et al) nothing of
 * them is compiled and the ENOSYS contract leg (the first TEST) carries
 * the coverage instead. Everything the gated legs use sits under a gate as
 * well - a top-level symbol outside one is an unused-variable error on a
 * no-fadvise platform. */
#if defined(POSIX_FADV_DONTNEED)
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/lck-unwritable.h++"
#include "../../support/sigpipe-guard.h++"
#endif /* POSIX_FADV_DONTNEED */

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

#if defined(POSIX_FADV_DONTNEED)

/* 4096 records of 1 KiB each grow the data file to ~6 MiB of b-tree pages:
 * enough to measure a residency drop, small enough to keep every leg fast.
 * The element size is fixed, so the page-size difference absorbs into the
 * pages' count, not into the scenario's runtime. */
constexpr unsigned kRecords = 4096;
constexpr size_t kValueSize = 1024;

/* The whole-file advise needs the data file unmapped and the pages clean:
 * both hold after a durable close, which is why the measurement always goes
 * after mdbx_env_close()/mdbx_env_close_ex(). The unit drives the close
 * through the managed env (env_managed::close(dont_sync) is the
 * mdbx_env_close_ex() call), the residency measured between the close and
 * the handle's destruction - after an explicit close the destructor holds
 * nothing. The durability mode is the scenario's subject: the close's
 * durability gates the advise, so the writable constructions whose close
 * must be durable name robust_synchronous, while the no_drop_on_dont_sync
 * leg names lazy_weak_tail - its weak commits are what leave the close
 * non-durable there (tests/AGENTS.md, "Hygiene and handles"). */
bool fill_env(mdbx::env_managed &env) {
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  MDBX_dbi dbi;
  if (mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS) {
    EXPECT_NO_THROW(txn.abort());
    return false;
  }
  char value[kValueSize];
  for (unsigned i = 0; i < kRecords; ++i) {
    uint64_t key = i;
    for (size_t j = 0; j < kValueSize; ++j)
      value[j] = static_cast<char>('a' + (i + j) % 26);
    MDBX_val key_val = {&key, sizeof(key)};
    MDBX_val value_val = {value, kValueSize};
    if (mdbx_put(txn.handle(), dbi, &key_val, &value_val, MDBX_UPSERT) != MDBX_SUCCESS) {
      EXPECT_NO_THROW(txn.abort());
      return false;
    }
  }
  return mdbx_tst_rc_of([&] { txn.commit(); }) == MDBX_SUCCESS;
}

/* Rewrites every record in place: a transaction that does not grow the file.
 * With MDBX_SAFE_NOSYNC such a commit leaves its pages unsynced without a
 * steady-commit point in the way (a steady one is forced by a file-size
 * increase), so the `dont_sync` close has really something unsynced. */
bool update_env(mdbx::env_managed &env) {
  mdbx::txn_managed txn;
  if (mdbx_tst_rc_of([&] { txn = env.start_write(); }) != MDBX_SUCCESS)
    return false;
  MDBX_dbi dbi;
  if (mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS) {
    EXPECT_NO_THROW(txn.abort());
    return false;
  }
  char value[kValueSize];
  for (unsigned i = 0; i < kRecords; ++i) {
    uint64_t key = i;
    for (size_t j = 0; j < kValueSize; ++j)
      value[j] = static_cast<char>('A' + (i + j) % 26);
    MDBX_val key_val = {&key, sizeof(key)};
    MDBX_val value_val = {value, kValueSize};
    if (mdbx_put(txn.handle(), dbi, &key_val, &value_val, MDBX_UPSERT) != MDBX_SUCCESS) {
      EXPECT_NO_THROW(txn.abort());
      return false;
    }
  }
  return mdbx_tst_rc_of([&] { txn.commit(); }) == MDBX_SUCCESS;
}

struct file_residency {
  uint64_t file_bytes = 0;
  uint64_t resident_bytes = 0;
};

/* The issue's fincore snippet: a read-only shared mapping and mincore(),
 * which reports the page-cache residency without faulting the pages in. */
file_residency measure_file_residency(const char *path) {
  file_residency result;
  const int fd = open(path, O_RDONLY);
  if (fd < 0)
    return result;
  struct stat st;
  if (fstat(fd, &st) == 0 && st.st_size > 0) {
    const long page = sysconf(_SC_PAGESIZE);
    const size_t pages = (size_t)((st.st_size + page - 1) / page);
    void *const map = mmap(nullptr, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    auto *vec = static_cast<unsigned char *>(calloc(pages, 1));
    if (map != MAP_FAILED && vec && mincore(map, (size_t)st.st_size, vec) == 0) {
      result.file_bytes = (uint64_t)st.st_size;
      size_t resident = 0;
      for (size_t i = 0; i < pages; ++i)
        resident += vec[i] & 1;
      result.resident_bytes = (uint64_t)resident * (uint64_t)page;
    }
    free(vec);
    if (map != MAP_FAILED)
      munmap(map, (size_t)st.st_size);
  }
  close(fd);
  return result;
}

/* A tmpfs file is its own page cache: the kernel never reclaims its pages and
 * the advise is a no-op there, so the residency legs are meaningless (the
 * build tree is kept on a disk-backed filesystem, but a user's run may not
 * be). TMPFS_MAGIC is the Linux/Android filesystem stamp; elsewhere the
 * check answers false and a red drop assertion reports the honest failure. */
bool filesystem_in_core(const char *path) {
#if defined(TMPFS_MAGIC)
  struct statfs sfs;
  return statfs(path, &sfs) == 0 && sfs.f_type == TMPFS_MAGIC;
#else
  (void)path;
  return false;
#endif /* TMPFS_MAGIC */
}

/* The second user of the database: an open read-only environment of another
 * process holds its shared lock of the data file for the env's lifetime, so
 * the parent's close cannot obtain the exclusive access and must not take
 * the advise path. The parent passes its already-opened handle over: the
 * fork follows the open (the parent must hold the lck at the fork time, as
 * the leg requires), so the child inherits the atfork-drowned copy and frees
 * it first. rthc_afterfork() has unmapped its mappings, stubbed its lck and
 * reset the registration, and the PID check of mdbx_env_close_ex()
 * legitimizes the after-fork call as the disposal of the inherited
 * resources; the child owns no lock of its own (the POSIX file locks are not
 * inherited), so the parent's holds are untouched. Then it opens its own env
 * as soon as it runs, signals `ready`, and waits for the parent's release
 * byte to close and leave. Every path ends in _exit(): the child's code is
 * its exit code (tests/AGENTS.md), and there are no guards to destroy. */
void child_reader_holder(MDBX_env *inherited, const char *path, const int ready_fd, const int done_fd) {
  /* Deadline guard: an orphaned child (the parent died before the release
   * signal) must exit, not wait forever. */
  alarm(mdbx_tst_scaled_wait_seconds(120));
  /* rc deliberately discarded: the disposal of the inherited (atfork-drowned)
   * handle - the PID check of mdbx_env_close_ex() legitimizes the after-fork
   * call as the resources' disposal, and the contract answers MDBX_PANIC. */
  (void)mdbx_env_close_ex(inherited, false);
  MDBX_env *child = nullptr;
  if (mdbx_env_create(&child) != MDBX_SUCCESS)
    _exit(5);
  const int rc = mdbx_env_open(child, path, MDBX_RDONLY | MDBX_NOSTICKYTHREADS | MDBX_NOSUBDIR, 0644);
  if (rc != MDBX_SUCCESS) {
    fprintf(stderr, "release-cache-on-close: the child's read-only open failed %d (%s)\n", rc, mdbx_strerror(rc));
    mdbx_env_close(child);
    _exit(7);
  }
  char byte = 'r';
  if (mdbx_tst::xwrite(ready_fd, &byte, 1) != 1)
    _exit(8);
  if (mdbx_tst::xread(done_fd, &byte, 1) != 1)
    _exit(9); /* the parent died before the release signal */
  mdbx_env_close(child);
  _exit(0);
}

#endif /* POSIX_FADV_DONTNEED */

} // namespace

/* The option's boolean contract, on every platform: default 0, settable to
 * 0/1, EINVAL beyond 1, UINT64_MAX resets to the default - and MDBX_ENOSYS
 * for every operation where the platform has no per-file mechanism (Windows
 * and the ones without POSIX_FADV_DONTNEED), which is this platform's
 * coverage leg there. */
TEST(release_cache_on_close, option_contract) {
  const env_files_guard guard({"test-release-cache-opt"});
  const char *const testdb = "test-release-cache-opt";
  mdbx::env_managed env(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  uint64_t value = 42;
#if defined(POSIX_FADV_DONTNEED)
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(0u, value);
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(1u, value);
  EXPECT_EQ(MDBX_EINVAL, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 2))
      << "boolean, so >1 is EINVAL";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, UINT64_MAX));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(0u, value) << "UINT64_MAX resets to the default";
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 0));
#else
  EXPECT_EQ(MDBX_ENOSYS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(MDBX_ENOSYS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 2));
#endif /* POSIX_FADV_DONTNEED */
  ASSERT_NO_THROW(env.close());
}

#if defined(POSIX_FADV_DONTNEED)

/* The core leg: with the option on, the durable close of the last user drops
 * the data file's clean cached pages. */
TEST(release_cache_on_close, drop_at_last_user_close) {
  const env_files_guard guard({"test-release-cache-drop"});
  const char *const testdb = "test-release-cache-drop";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));
  uint64_t value = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(1u, value);
  ASSERT_TRUE(fill_env(env));

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u) << "the just-written pages must be resident";
  /* The pages were written through the page cache, so a substantial share of
   * the data's bytes is resident unless the kernel reclaimed them under
   * pressure; a written minority would make the drop assertion below
   * meaningless. The file is larger than the data (the geometry cap and the
   * never-written tail), so the share is taken of the data's bytes, not of
   * the file's size. */
  ASSERT_GT(before.resident_bytes, kRecords * kValueSize / 4)
      << "resident " << before.resident_bytes << " of " << before.file_bytes << " bytes";

  ASSERT_NO_THROW(env.close());

  const file_residency after = measure_file_residency(testdb);
  EXPECT_LT(after.resident_bytes, before.resident_bytes) << "the advise must drop the pages";
  /* Strict drop with the noise floor: the residue must fall at least
   * four-fold, not merely by a page or two. The engine's own effect is a
   * full drop (the issue measured 92.1 -> 0.0 GiB), the unnamed residue is
   * the shared machine's noise. */
  EXPECT_LE(after.resident_bytes * 4, before.resident_bytes)
      << "resident before " << before.resident_bytes << ", after " << after.resident_bytes << " bytes";
}

/* The stated contract "Read-only environments may use it as well, for their
 * pages are clean" (the option's Doxygen in mdbx.h): the closing read-only
 * environment is the last user - with no other holder, its whole-file F_RDLCK
 * take of the data file succeeds and the close obtains the exclusive access -
 * so the durable read-only close takes the advise path. The writer phase
 * leaves the pages resident on purpose (the pages_remain_without_option
 * leg's shape), so the read-only close drops the pages a previous user left
 * behind. */
TEST(release_cache_on_close, drop_at_read_only_last_user_close) {
  const env_files_guard guard({"test-release-cache-ro"});
  const char *const testdb = "test-release-cache-ro";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed writer(testdb,
                           mdbx::env_managed::create_parameters()
                               .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                               .set_file_mode_bits(0644),
                           mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  ASSERT_TRUE(fill_env(writer));
  /* no option: the plain durable close leaves the pages resident */
  ASSERT_NO_THROW(writer.close());

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u);
  /* The writer's plain close leaves the pages resident on purpose (the
   * pages_remain_without_option leg's shape), so a substantial share of the
   * data's bytes is resident unless the kernel reclaimed them under
   * pressure; a written minority would make the drop assertion below
   * meaningless. As in the core drop leg, the share is taken of the data's
   * bytes, not of the file's size. */
  ASSERT_GT(before.resident_bytes, kRecords * kValueSize / 4)
      << "resident " << before.resident_bytes << " of " << before.file_bytes << " bytes";

  /* the read-only closer: the option is on, its pages are clean, its close
   * is durable by construction */
  mdbx::env_managed reader(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().readonly(), false);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(reader.handle(), MDBX_opt_release_cache_on_close, 1));
  ASSERT_NO_THROW(reader.close());

  const file_residency after = measure_file_residency(testdb);
  EXPECT_LT(after.resident_bytes, before.resident_bytes) << "the advise must drop the pages";
  /* Strict drop with the noise floor, as the core drop leg: the residue must
   * fall at least four-fold, not merely by a page or two. The engine's own
   * effect is a full drop, the unnamed residue is the shared machine's
   * noise. */
  EXPECT_LE(after.resident_bytes * 4, before.resident_bytes)
      << "resident before " << before.resident_bytes << ", after " << after.resident_bytes << " bytes";
}

/* With the option off, the close leaves the pages resident: today's behaviour,
 * byte-identical to the pre-feature library. */
TEST(release_cache_on_close, pages_remain_without_option) {
  const env_files_guard guard({"test-release-cache-remain"});
  const char *const testdb = "test-release-cache-remain";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  uint64_t value = 1;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_get_option(env.handle(), MDBX_opt_release_cache_on_close, &value));
  EXPECT_EQ(0u, value) << "the default is off";
  ASSERT_TRUE(fill_env(env));

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u);
  ASSERT_NO_THROW(env.close());

  const file_residency after = measure_file_residency(testdb);
  /* No advise was taken, so the pages remain; the kernel may reclaim a clean
   * minority under pressure, hence the half-file floor instead of equality. */
  EXPECT_GE(after.resident_bytes, before.resident_bytes / 2)
      << "resident before " << before.resident_bytes << ", after " << after.resident_bytes << " bytes";
}

/* The option is on, but another process holds the database open: the closing
 * process does not obtain the exclusive access, and the advise path must not
 * be taken (the last-user condition is about not slowing other users down). */
TEST(release_cache_on_close, no_drop_when_not_last_user) {
  const env_files_guard guard({"test-release-cache-busy"});
  const char *const testdb = "test-release-cache-busy";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  /* ends[0]: the child's `ready` byte to the parent; ends[1]: the parent's
   * release byte to the child. */

  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous().no_sticky_threads(), false);
  ASSERT_TRUE(fill_env(env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u);

  const pid_t pid = fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    /* The fork hygiene (tests/AGENTS.md): the child does not construct the
     * guards, closes its unneeded pipe ends by hand and never returns; the
     * parent's already-opened handle is passed over, for the child to free
     * its inherited copy before its own open (child_reader_holder(), above). */
    close(pipes.ends[0][0]);
    close(pipes.ends[1][1]);
    child_reader_holder(env.handle(), testdb, pipes.ends[0][1], pipes.ends[1][0]);
  }
  mdbx_tst::child_guard child(pid);
  close(pipes.ends[0][1]);
  close(pipes.ends[1][0]);

  char byte = 0;
  ASSERT_EQ(1, (int)mdbx_tst::xread(pipes.ends[0][0], &byte, 1)) << "the child's ready byte";
  ASSERT_NO_THROW(env.close()) << "the non-last-user close";

  const file_residency after = measure_file_residency(testdb);
  EXPECT_GE(after.resident_bytes, before.resident_bytes / 2)
      << "the advise must not be taken while another process holds the database; resident before "
      << before.resident_bytes << ", after " << after.resident_bytes << " bytes";

  byte = 'd';
  ASSERT_EQ(1, (int)mdbx_tst::xwrite(pipes.ends[1][1], &byte, 1)) << "the release byte to the child";
  mdbx_tst::drop_fd(pipes.ends[1][1]);
  int status = 0;
  ASSERT_TRUE(mdbx_tst::waited_status(pid, &status));
  child.release();
  ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
      << "child exit=" << (WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

/* The stated contract "Environments opened without a lock file never perform
 * the release, for without it there is no cross-process coordination and so
 * no knowable 'last user'" (the option's Doxygen in mdbx.h): the lck-less
 * close with the option on must leave the pages resident. The lck-less mode
 * is induced the house way (tests/AGENTS.md): the writer phase creates the
 * lck file, the chmod-induction makes it unwritable, and the EACCES +
 * MDBX_RDONLY|MDBX_EXCLUSIVE entry of lck_setup
 * (`@anchor:lck-setup-eaccess-exclusive-branch`) enters the without-lck mode
 * (`@anchor:lck-setup-without-lck-entry`), verified by the mode's sentinel
 * (mi_numreaders == INT32_MAX, the behavioral pair of the induction). Root
 * bypasses the file permissions, so the leg skips there - as the lck-less
 * unit does. */
TEST(release_cache_on_close, no_drop_without_lck_file) {
  const env_files_guard guard({"test-release-cache-lckless"});
  const char *const testdb = "test-release-cache-lckless";
  const std::string lck_path = std::string(testdb) + MDBX_LOCK_SUFFIX;
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";
  if (::geteuid() == 0)
    GTEST_SKIP() << "the lck-less mode cannot be induced via file permissions under root";

  /* The writer phase leaves the pages resident and creates the lck file. */
  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed writer(testdb,
                           mdbx::env_managed::create_parameters()
                               .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                               .set_file_mode_bits(0644),
                           mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  ASSERT_TRUE(fill_env(writer));
  ASSERT_NO_THROW(writer.close());

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u);

  /* the lck-less closer: the option is on, but the lck-less environment has
   * no cross-process coordination, so no "last user" is knowable and the
   * close must not take the advise path (the act lives inside the
   * lck-bearing branch of lck_destroy()) */
  mdbx::env_managed reader;
  {
    const mdbx_tst::lck_unwritable induction(lck_path);
    ASSERT_EQ(mdbx_tst_rc_of([&] {
                reader = mdbx::env_managed(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                                           mdbx::operate_parameters().readonly().exclusive(), false);
              }),
              MDBX_SUCCESS)
        << "the exclusive open did not survive the induced lck-open failure (the without-lck entry)";
  }
  /* the engagement check of the without-lck mode: without it the leg would
   * prove nothing, for a locked-mode reader would take the advise path */
  MDBX_envinfo info = {};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(reader.handle(), nullptr, &info, sizeof(info)));
  ASSERT_EQ(static_cast<uint32_t>(INT32_MAX), info.mi_numreaders) << "the lck-less mode was not reached";
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(reader.handle(), MDBX_opt_release_cache_on_close, 1));
  ASSERT_NO_THROW(reader.close());

  const file_residency after = measure_file_residency(testdb);
  EXPECT_GE(after.resident_bytes, before.resident_bytes / 2)
      << "the advise must not be taken for a lck-less environment; resident before " << before.resident_bytes
      << ", after " << after.resident_bytes << " bytes";
}

/* The close that leaves pages unsynced is not durable: with the option on and
 * a `dont_sync` close of an environment whose last commit was not synced
 * (MDBX_SAFE_NOSYNC over the write-map), the advise must not be taken.
 * Dropping is safe by construction, but the contract gates on the durable
 * close alone. */
TEST(release_cache_on_close, no_drop_on_dont_sync_close) {
  const env_files_guard guard({"test-release-cache-async"});
  const char *const testdb = "test-release-cache-async";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  /* The whole file is preallocated at the open, so no transaction grows it:
   * with MDBX_SAFE_NOSYNC a file-size increase (or running out of space)
   * forces a steady commit, which syncs everything - and the leg needs the
   * last commit to stay unsynced. Both the fill and the update fit into the
   * preallocated space, so no steady point passes in the way. */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, 32 << 20, 32 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_mapped_io().lazy_weak_tail(), false);
  ASSERT_TRUE(fill_env(env));
  /* The update leaves the last commit's pages unsynced: a no-growth commit
   * with MDBX_SAFE_NOSYNC passes no steady point (the update_env() comment). */
  const bool updated = update_env(env);
  if (!updated) {
    /* the failure path: close before the guard deletes the files */
    ASSERT_NO_THROW(env.close(true));
  }
  ASSERT_TRUE(updated) << "the update transaction failed";
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u) << "the written pages of the write-map are resident";

  ASSERT_NO_THROW(env.close(true /* dont_sync: nothing is synced at the close */))
      << "the last commit stayed unsynced, so this close is not durable";

  const file_residency after = measure_file_residency(testdb);
  EXPECT_GE(after.resident_bytes, before.resident_bytes / 2)
      << "the advise must not be taken for a non-durable close; resident before " << before.resident_bytes << ", after "
      << after.resident_bytes << " bytes";
}

/* The endorsed reading of the gates: `dont_sync` skips only the syncing of
 * what is unsynced, and a fully synced environment (a plain commit of a
 * non-async env) has nothing unsynced - so its close via
 * mdbx_env_close_ex(env, true) is durable in effect and still advises
 * (the option's Doxygen gates on the durable close, not on the performed
 * sync). */
TEST(release_cache_on_close, drop_on_dont_sync_close_of_synced_env) {
  const env_files_guard guard({"test-release-cache-synced"});
  const char *const testdb = "test-release-cache-synced";
  if (filesystem_in_core("."))
    GTEST_SKIP() << "the working filesystem holds the files in-core (tmpfs), residency is not reclaimable there";

  /* cap the file: the data is ~4 MiB, the default upper is much larger */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 16 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().robust_synchronous(), false);
  /* A plain commit syncs as it goes: after it nothing is unsynced, so the
   * `dont_sync` close below has nothing to skip and stays durable. */
  ASSERT_TRUE(fill_env(env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_option(env.handle(), MDBX_opt_release_cache_on_close, 1));

  const file_residency before = measure_file_residency(testdb);
  ASSERT_GT(before.resident_bytes, 0u) << "the just-written pages must be resident";
  /* The same share floor as the core drop leg: a written minority would make
   * the drop assertion below meaningless. */
  ASSERT_GT(before.resident_bytes, kRecords * kValueSize / 4)
      << "resident " << before.resident_bytes << " of " << before.file_bytes << " bytes";

  ASSERT_NO_THROW(env.close(true /* dont_sync: nothing is unsynced, nothing to sync */))
      << "the close of a fully synced environment is durable in effect";

  const file_residency after = measure_file_residency(testdb);
  EXPECT_LT(after.resident_bytes, before.resident_bytes) << "the advise must drop the pages";
  /* Strict drop with the noise floor, as the core drop leg: the residue must
   * fall at least four-fold, not merely by a page or two. The engine's own
   * effect is a full drop, the unnamed residue is the shared machine's noise. */
  EXPECT_LE(after.resident_bytes * 4, before.resident_bytes)
      << "resident before " << before.resident_bytes << ", after " << after.resident_bytes << " bytes";
}

#else /* no POSIX_FADV_DONTNEED: the residency legs skip, the contract leg above is the coverage */

TEST(release_cache_on_close, drop_at_last_user_close) {
  const env_files_guard guard({"test-release-cache-drop"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, drop_at_read_only_last_user_close) {
  const env_files_guard guard({"test-release-cache-ro"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, pages_remain_without_option) {
  const env_files_guard guard({"test-release-cache-remain"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, no_drop_when_not_last_user) {
  const env_files_guard guard({"test-release-cache-busy"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, no_drop_without_lck_file) {
  const env_files_guard guard({"test-release-cache-lckless"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, no_drop_on_dont_sync_close) {
  const env_files_guard guard({"test-release-cache-async"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

TEST(release_cache_on_close, drop_on_dont_sync_close_of_synced_env) {
  const env_files_guard guard({"test-release-cache-synced"});
  GTEST_SKIP() << "no POSIX_FADV_DONTNEED on this platform; the residency legs are covered by the Linux cells";
}

#endif /* POSIX_FADV_DONTNEED */
