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
#include "../../support/env-guard.h++"
#include "../test-env.h++"
/* The child-opens waits below scale their budgets through the shared
 * mdbx_tst_scaled_wait_seconds(), in line with the ctest timeouts' scaling. */

#include <cstdio>
#include <cstring>
#include <string>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/338
// The MDBX_envinfo::mi_mode field is documented as "Current environment mode,
// the same as mdbx_env_get_flags() returns", but it reported the mode recorded in
// the lock file by the first process that opened the database for writing: it was
// masked to the so-called mode flags, so changeable flags set at open were missing,
// and later mdbx_env_set_flags() calls were not reflected at all. An environment
// without a lock file (MDBX_EXCLUSIVE) reported the raw internal flags instead.

namespace {

const char *const kPath = "issue338.mdbx";
const MDBX_env_flags_t kDurable = static_cast<MDBX_env_flags_t>(0);

// The database files are owned by env_files_guard (tests/AGENTS.md,
// "Test hygiene & cleanup", `@anchor:tests-agents-md-hygiene`), not by a
// hand-rolled remover: it reports deletion failures (ADD_FAILURE in the
// destructor), removes directory environments and the wide-suffix lck
// companions on unicode Windows builds. Neither an RAII guard nor any other
// in-process cleanup covers a kill by the CTest timeout, whose leftovers went
// red on hygiene-scan (issue
// https://github.com/Mithril-mine/libmdbx-devel/issues/983) - the guard's
// constructor keeps the next run clean in that case.

unsigned get_flags(MDBX_env *env) {
  unsigned flags = 0;
  EXPECT_EQ(mdbx_env_get_flags(env, &flags), MDBX_SUCCESS);
  return flags;
}

MDBX_envinfo get_info(MDBX_env *env) {
  MDBX_envinfo info;
  memset(&info, 0, sizeof(info));
  EXPECT_EQ(mdbx_env_info_ex(env, nullptr, &info, sizeof(info)), MDBX_SUCCESS);
  return info;
}

/* The open modes are the unit's subject: each construction mirrors the
 * original flags exactly, the durability naming included. Returns an empty
 * (closed) environment on a failure, so the callers' `handle() != nullptr`
 * checks are the original's nullptr checks; the failure is reported here. */
mdbx::env_managed open_env(MDBX_env_flags_t extra) {
  const bool writemap = (extra & MDBX_WRITEMAP) != 0;
  const bool safe_nosync = (extra & MDBX_SAFE_NOSYNC) != 0;
  mdbx::env::operate_parameters op = mdbx::operate_parameters().write_file_io().robust_synchronous();
  if (writemap)
    op = mdbx::operate_parameters().write_mapped_io().robust_synchronous();
  else if (safe_nosync)
    op = mdbx::operate_parameters().write_file_io().lazy_weak_tail();
  op.options.disable_clear_memory = (extra & MDBX_NOMEMINIT) != 0;
  mdbx::env_managed env;
  const int rc = mdbx_tst_rc_of([&] {
    env = mdbx::env_managed(kPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0640), op, false);
  });
  EXPECT_EQ(rc, MDBX_SUCCESS);
  return env;
}

#if !defined(_WIN32)
/* A child process that opens the database with the given flags, reports its
 * mdbx_env_open() result through the "ready" file, holds the environment
 * until the "go" file appears, and exits.
 *
 * The report is published by an atomic rename(), so the existence of the
 * "ready" file implies its content is complete: a plain create-then-write
 * made the file visible (and thus readable) while still empty, so under CI
 * scheduling the parent could get a short read and mistake it for a timeout.
 *
 * The fork happens in spawn_holder(), which the callers invoke BEFORE
 * opening their own environment (the fork hygiene rule, tests/AGENTS.md,
 * `@anchor:tests-agents-md-root-cause`): the child waits for the "arm"
 * file and only then opens its environment, so the fork image carries no
 * parent's env allocations for Valgrind to drown into possibly-lost
 * reports. The holder is released on every exit path of a test,
 * including gtest ASSERT failures, otherwise an orphaned child would
 * hold the environment and its locks forever. */
struct holder_child {
  pid_t pid = -1;
  std::string arm_path, ready, pending, go;
  int open_rc = MDBX_EIO;

  holder_child() = default;
  holder_child(holder_child &&o)
      : pid(o.pid), arm_path(std::move(o.arm_path)), ready(std::move(o.ready)), pending(std::move(o.pending)),
        go(std::move(o.go)), open_rc(o.open_rc) {
    o.pid = -1;
  }
  holder_child(const holder_child &) = delete;
  holder_child &operator=(const holder_child &) = delete;

  /* Allows the child to open its environment and waits for the readiness
   * report. 10 seconds natively, scaled to 10*42 under Valgrind (in line
   * with the ctest timeouts' scaling), since the child's env_open() takes
   * tens of seconds there under a loaded machine. */
  void arm() {
    if (pid == -1)
      return;
    if (FILE *f = fopen(arm_path.c_str(), "wb"))
      fclose(f);
    else {
      /* The child waits for this file forever - a failure to create it is
       * reported immediately instead of the guaranteed deadline drift. */
      open_rc = MDBX_EIO;
      fprintf(stderr, "envinfo_mode_gh0338: cannot create the arm file %s\n", arm_path.c_str());
      return;
    }
    const auto ready_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(10));
    while (access(ready.c_str(), F_OK) != 0 && std::chrono::steady_clock::now() < ready_deadline)
      usleep(1000);
    if (FILE *f = fopen(ready.c_str(), "rb")) {
      if (fread(&open_rc, sizeof(open_rc), 1, f) != 1)
        open_rc = MDBX_EIO;
      fclose(f);
    }
  }

  void release() {
    if (pid != -1) {
      if (FILE *f = fopen(go.c_str(), "wb"))
        fclose(f);
      int status = 0;
      waitpid(pid, &status, 0);
      pid = -1;
    }
    std::remove(arm_path.c_str());
    std::remove(ready.c_str());
    std::remove(pending.c_str());
    std::remove(go.c_str());
  }

  ~holder_child() { release(); }
};

holder_child spawn_holder(const char *tag, MDBX_env_flags_t flags) {
  holder_child c;
  c.arm_path = std::string(kPath) + "." + tag + ".arm";
  c.ready = std::string(kPath) + "." + tag + ".ready";
  c.pending = c.ready + ".pending";
  c.go = std::string(kPath) + "." + tag + ".go";
  std::remove(c.arm_path.c_str());
  std::remove(c.ready.c_str());
  std::remove(c.pending.c_str());
  std::remove(c.go.c_str());
  c.pid = fork();
  if (c.pid == 0) {
    /* Wait for the arm signal; the go file doubles as the abort signal for
     * the case the test bails out before arming (the RAII release). The
     * deadline bounds an orphaned child: a hard parent death must not leave
     * an eternal poller behind. */
    const auto arm_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(120));
    while (access(c.arm_path.c_str(), F_OK) != 0 && access(c.go.c_str(), F_OK) != 0 &&
           std::chrono::steady_clock::now() < arm_deadline)
      usleep(1000);
    if (access(c.arm_path.c_str(), F_OK) != 0)
      _exit(5); /* released before armed, or orphaned past the deadline */
    MDBX_env *env = nullptr;
    int rc =
        mdbx_env_create(&env) == MDBX_SUCCESS ? mdbx_env_open(env, kPath, MDBX_NOSUBDIR | flags, 0640) : MDBX_EBADSIGN;
    if (FILE *f = fopen(c.pending.c_str(), "wb")) {
      if (fwrite(&rc, sizeof(rc), 1, f) != 1)
        rc = MDBX_EIO;
      if (fclose(f) != 0 || rename(c.pending.c_str(), c.ready.c_str()) != 0)
        rc = MDBX_EIO;
    } else
      rc = MDBX_EIO;
    if (rc == MDBX_SUCCESS) {
      while (access(c.go.c_str(), F_OK) != 0)
        usleep(1000);
      mdbx_env_close(env);
    }
    _exit(rc == MDBX_SUCCESS ? 0 : 4);
  }
  return c;
}
#endif /* !Windows */

} // namespace

/* mi_mode must equal mdbx_env_get_flags() right after the open. */
TEST(envinfo_mode_gh0338, mi_mode_matches_get_flags_on_open) {
  const env_files_guard guard({kPath});
  mdbx::env_managed env = open_env(MDBX_WRITEMAP);
  ASSERT_NE(nullptr, env.handle());
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_NO_THROW(env.close());
}

/* Changeable flags set at open must be reported as well. */
TEST(envinfo_mode_gh0338, mi_mode_includes_changeable_flags) {
  const env_files_guard guard({kPath});
  mdbx::env_managed env = open_env(MDBX_NOMEMINIT);
  ASSERT_NE(nullptr, env.handle());
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_NO_THROW(env.close());
}

/* Runtime flag changes via mdbx_env_set_flags() must be reflected. */
TEST(envinfo_mode_gh0338, mi_mode_tracks_set_flags) {
  const env_files_guard guard({kPath});
  mdbx::env_managed env = open_env(MDBX_WRITEMAP);
  ASSERT_NE(nullptr, env.handle());
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, true), MDBX_SUCCESS);
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, false), MDBX_SUCCESS);
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMEMINIT, true), MDBX_SUCCESS);
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_NO_THROW(env.close());
}

/* A process working alone may switch the sync mode at runtime in both
 * directions; the change must be published to the lock file, so that a
 * later process with MDBX_WRITEMAP is refused at open exactly as if the
 * lazy mode was set at open (the original complaint of the issue). */
TEST(envinfo_mode_gh0338, set_flags_sync_mode_switch_when_alone) {
  const env_files_guard guard({kPath});
#if !defined(_WIN32)
  /* The holder is forked before the parent's environment is opened (the
   * fork hygiene rule): it waits for the arm signal below, so it attaches
   * only after the lazy mode is published. */
  holder_child refused = spawn_holder("writemap", MDBX_WRITEMAP);
#endif
  mdbx::env_managed env = open_env(kDurable);
  ASSERT_NE(nullptr, env.handle());
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_SAFE_NOSYNC, true), MDBX_SUCCESS);
  EXPECT_NE(get_flags(env.handle()) & MDBX_SAFE_NOSYNC, 0u);
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));

#if !defined(_WIN32)
  /* while the environment is still open, another process with MDBX_WRITEMAP
   * must be refused: the lazy mode published by the runtime switch is what
   * the open-time check compares against (the original complaint) */
  refused.arm();
  EXPECT_EQ(refused.open_rc, MDBX_INCOMPATIBLE);
  refused.release();
#endif

  ASSERT_NO_THROW(env.close());
  /* the lazy mode must be adopted by the next opener and switchable back */
  env = open_env(MDBX_SAFE_NOSYNC);
  ASSERT_NE(nullptr, env.handle());
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_SAFE_NOSYNC, false), MDBX_SUCCESS);
  EXPECT_EQ(get_flags(env.handle()) & MDBX_SAFE_NOSYNC, 0u);
  ASSERT_NO_THROW(env.close());
  mdbx::env_managed again = open_env(kDurable);
  EXPECT_NE(nullptr, again.handle());
  ASSERT_NO_THROW(again.close());
}

/* While another process is attached, a runtime change that would create the
 * mode mixing refused at mdbx_env_open() must be refused as well, in both
 * directions; MDBX_NOMETASYNC stays changeable since it takes no part in
 * the rigorous conditions. */
TEST(envinfo_mode_gh0338, set_flags_refuses_switch_with_other_process) {
#if !defined(_WIN32)
  const env_files_guard guard({kPath});
  /* Both holders are forked before any environment is opened (the fork
   * hygiene rule); each waits for its arm signal below. */
  holder_child holder = spawn_holder("holder", kDurable);
  holder_child lazy_holder = spawn_holder("lazy-holder", MDBX_SAFE_NOSYNC);
  mdbx::env_managed env = open_env(kDurable);
  ASSERT_NE(nullptr, env.handle());
  const unsigned before = get_flags(env.handle());

  holder.arm();
  ASSERT_EQ(holder.open_rc, MDBX_SUCCESS);
  EXPECT_EQ(mdbx_env_set_flags(env.handle(), MDBX_SAFE_NOSYNC, true), MDBX_INCOMPATIBLE);
  EXPECT_EQ(get_flags(env.handle()), before);
  EXPECT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, true), MDBX_SUCCESS);
  holder.release();
  ASSERT_NO_THROW(env.close());

  /* the same in the opposite direction: a lazy environment with an attached
   * lazy process must refuse to become durable at runtime */
  env = open_env(MDBX_SAFE_NOSYNC);
  ASSERT_NE(nullptr, env.handle());
  lazy_holder.arm();
  ASSERT_EQ(lazy_holder.open_rc, MDBX_SUCCESS);
  EXPECT_EQ(mdbx_env_set_flags(env.handle(), MDBX_SAFE_NOSYNC, false), MDBX_INCOMPATIBLE);
  lazy_holder.release();
  ASSERT_NO_THROW(env.close());
#else
  GTEST_SKIP() << "requires fork()";
#endif
}

/* MDBX_NOMETASYNC does not participate in the rigorous conditions and must
 * stay runtime-changeable, with the change published to the lock file. */
TEST(envinfo_mode_gh0338, set_flags_allows_nometasync_toggle) {
  const env_files_guard guard({kPath});
  mdbx::env_managed env = open_env(kDurable);
  ASSERT_NE(nullptr, env.handle());
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, true), MDBX_SUCCESS);
  EXPECT_NE(get_flags(env.handle()) & MDBX_NOMETASYNC, 0u);
  EXPECT_EQ(get_info(env.handle()).mi_mode, get_flags(env.handle()));
  ASSERT_EQ(mdbx_env_set_flags(env.handle(), MDBX_NOMETASYNC, false), MDBX_SUCCESS);
  EXPECT_EQ(get_flags(env.handle()) & MDBX_NOMETASYNC, 0u);
  ASSERT_NO_THROW(env.close());
  /* the recorded mode must stay usable for the next opener */
  mdbx::env_managed again = open_env(kDurable);
  EXPECT_NE(nullptr, again.handle());
  ASSERT_NO_THROW(again.close());
}

/* The sync mode is freely selectable before mdbx_env_open(). */
TEST(envinfo_mode_gh0338, set_flags_sync_mode_before_open) {
  const env_files_guard guard({kPath});
  /* The flag toggles before the open belong to the not-yet-owned handle: an
   * environment created but not opened has no C++ constructor, and the flags
   * set on it are the scenario's steps - the raw calls stay for this leg
   * (tests/AGENTS.md, "Hygiene and handles"), the release is the explicit
   * close of the opened state below. */
  MDBX_env *env = nullptr;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_NE(env, nullptr);
  EXPECT_EQ(mdbx_env_set_flags(env, MDBX_SAFE_NOSYNC, true), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_env_set_flags(env, MDBX_SAFE_NOSYNC, false), MDBX_SUCCESS);
  EXPECT_EQ(mdbx_env_set_flags(env, MDBX_SAFE_NOSYNC, true), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env, kPath, MDBX_NOSUBDIR, 0640), MDBX_SUCCESS);
  EXPECT_NE(get_flags(env) & MDBX_SAFE_NOSYNC, 0u);
  /* working alone, the runtime switch back to the durable mode is allowed */
  EXPECT_EQ(mdbx_env_set_flags(env, MDBX_SAFE_NOSYNC, false), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_close(env), MDBX_SUCCESS);
}
