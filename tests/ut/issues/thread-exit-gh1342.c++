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

/// What a thread which has read leaves behind when it finishes. The library learns about its end from the C or
/// the C++ library, and these do it in different ways. Both defects are of musl, and are played on the other
/// systems through the probe bus.
///
/// `finished_thread_frees_its_place`: the place in the reader table is free again. Red when the C library has
/// cleared the value of the key of the environment before the destructor of the thread was called: then the
/// places run out, and a new thread is refused with MDBX_READERS_FULL
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1342).
///
/// `forked_child_exits_in_the_ordinary_way`: a child forked by such a thread leaves by exit(). Red when the
/// library counts the threads with a destructor by itself, for there is no __cxa_thread_atexit(), and has
/// forgotten in the child that its only thread is counted: the child is aborted at the end
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1339).
///
/// POSIX only: on Windows the library is told about the end of a thread by the system itself.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <thread>

namespace {

const char *const kDb = "thread-exit-gh1342.mdbx";

mdbx::env_managed open_db() {
  return mdbx::env_managed(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().set_max_readers(1).write_file_io().lazy_weak_tail(), false);
}

int read_once(MDBX_env *const env) {
  MDBX_txn *txn = nullptr;
  const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
  return txn ? mdbx_txn_abort(txn) : rc;
}

size_t places_in_use(mdbx::env &env) {
  size_t count = 0;
  auto visitor = [&](const mdbx::env::reader_info &, int) -> int {
    ++count;
    return mdbx::continue_loop;
  };
  env.enumerate_readers(visitor);
  return count;
}

TEST(thread_exit_gh1342, finished_thread_frees_its_place) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const mdbx_tst::faults_guard faults({"rthc_value_cleared"});
  for (const bool cleared : {false, true}) {
    SCOPED_TRACE(cleared ? "the value of the key has been cleared before" : "as the C library does it");
    mdbx::env_managed env = open_db();
    mdbx_tst::arm_fault("rthc_value_cleared", cleared);
    const unsigned places = env.get_info().mi_maxreaders;
    for (unsigned n = 0; n < places + 1; ++n) {
      int rc = INT32_MAX;
      std::thread([&] { rc = read_once(env.handle()); }).join();
      ASSERT_EQ(rc, MDBX_SUCCESS) << mdbx_strerror(rc) << ", after " << n << " finished threads, the places are "
                                  << places;
    }
    EXPECT_EQ(places_in_use(env), 0u);
  }
}

/* The main thread of a process of its own, for the library asks about the end of a thread at its first read only.
 * Reads, and forks a child which leaves with the destructors, i.e. by exit(). Returns zero when all of it is well. */
int read_and_fork(const bool revived) {
  mdbx::env_managed env = open_db();
  if (read_once(env.handle()) != MDBX_SUCCESS)
    return 2;
  const pid_t child = fork();
  if (child == 0) {
    int rc = revived ? mdbx_env_resurrect_after_fork(env.handle()) : MDBX_SUCCESS;
    if (rc == MDBX_SUCCESS && revived)
      rc = read_once(env.handle());
    if (rc == MDBX_SUCCESS)
      rc = mdbx_env_close(env.handle());
    exit(rc == MDBX_SUCCESS ? 0 : 3);
  }
  const int code = (child > 0) ? waited_exit_code(child) : -2;
  return (code < 0) ? 4 : code;
}

TEST(thread_exit_gh1342, forked_child_exits_in_the_ordinary_way) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  const mdbx_tst::faults_guard faults({"rthc_atexit_absent"});
  for (const bool absent : {false, true})
    for (const bool revived : {false, true}) {
      SCOPED_TRACE(absent ? "there is no __cxa_thread_atexit()" : "as the C library does it");
      SCOPED_TRACE(revived ? "the child reads" : "the child only closes");
      mdbx_tst::arm_fault("rthc_atexit_absent", absent);
      const pid_t reader = fork();
      ASSERT_GE(reader, 0);
      if (reader == 0)
        _exit(read_and_fork(revived));
      EXPECT_EQ(waited_exit_code(reader), 0) << "2 - the read has failed, 3 - the child has, 4 - it was aborted";
    }
}

} /* namespace */
