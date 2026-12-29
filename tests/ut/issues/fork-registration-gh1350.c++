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

/// A thread reads for the first time, so the library asks the C or the C++ one to call it back at the end of the
/// thread. Another thread forks meanwhile. The fork has to wait: otherwise the child inherits the state in the middle
/// of that request, with nobody to finish it. On musl it is the pthread_once() inside of libstdc++, and the child
/// waited for it for ever at its first read (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1350).
///
/// The function of the C or the C++ library is replaced here by one that holds the thread for a while, and then calls
/// the original. Red when the fork gets through while the thread is held. So the unit is standalone, and for Linux
/// only.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"

#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <thread>

namespace {

const char *const kDb = "fork-registration-gh1350.mdbx";

std::atomic<bool> armed{false}, held{false}, forked{false}, forked_while_held{false};

using registration = int (*)(void (*dtor)(void *), void *obj, void *dso);

int hold_and_register(const char *const name, void (*dtor)(void *), void *obj, void *dso) {
  if (armed.exchange(false)) {
    held.store(true);
    for (int ms = 0; ms < 200 && !forked.load(); ++ms)
      usleep(1000);
    forked_while_held.store(forked.load());
  }
  const registration original = reinterpret_cast<registration>(dlsym(RTLD_NEXT, name));
  return original ? original(dtor, obj, dso) : -1 /* then the library does it by itself */;
}

int read_once(MDBX_env *const env) {
  MDBX_txn *txn = nullptr;
  const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  return txn ? mdbx_txn_abort(txn) : rc;
}

} /* namespace */

extern "C" {
#if defined(__GLIBC__) || defined(__BIONIC__)
int __cxa_thread_atexit_impl(void (*dtor)(void *), void *obj, void *dso);
int __cxa_thread_atexit_impl(void (*dtor)(void *), void *obj, void *dso) {
  return hold_and_register("__cxa_thread_atexit_impl", dtor, obj, dso);
}
#else
int __cxa_thread_atexit(void (*dtor)(void *), void *obj, void *dso) noexcept;
int __cxa_thread_atexit(void (*dtor)(void *), void *obj, void *dso) noexcept {
  return hold_and_register("__cxa_thread_atexit", dtor, obj, dso);
}
#endif
}

TEST(fork_registration_gh1350, fork_waits_for_the_registration_of_another_thread) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
  int rc = INT32_MAX;
  std::atomic<bool> done{false};
  armed.store(true);
  mdbx_tst::thread_joiner reader([&] {
    rc = read_once(env.handle());
    done.store(true);
  });
  while (!held.load() && !done.load())
    std::this_thread::yield();
  const pid_t child = fork();
  if (child == 0) {
    if (mdbx_env_resurrect_after_fork(env.handle()) != MDBX_SUCCESS)
      _exit(1);
    _exit(read_once(env.handle()) == MDBX_SUCCESS ? 0 : 2);
  }
  forked.store(true);
  reader.join_now();
  ASSERT_GE(child, 0);
  EXPECT_EQ(waited_exit_code(child), 0) << "1 - the environment is not revived, 2 - the child can not read";
  EXPECT_TRUE(held.load()) << "the library has not asked to be called back";
  EXPECT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc);
  EXPECT_FALSE(forked_while_held.load()) << "the child inherits an unfinished request of another thread";
}
