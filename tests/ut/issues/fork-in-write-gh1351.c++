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

/// A thread forks inside of its own write transaction, and the child goes on with another database. The place of the
/// lock file of the first one is given to the memory of the application by then.
///
/// Red when that memory has been written to. On musl the child inherits the list of the mutexes held by the forking
/// thread, and its next lock went by the list to the write lock, unmapped already
/// (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1351). The other C libraries keep no such list, so
/// there it is just a check that such a child works. POSIX only.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/exit-code.h++"
#include "../../support/timeout-skip.h++"

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>

namespace {

const char *const kDb = "fork-in-write-gh1351.mdbx";
const char *const kAnotherDb = "fork-in-write-gh1351-another.mdbx";

mdbx::env_managed open_db(const char *const name) {
  return mdbx::env_managed(name, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                           mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
}

void write_some(mdbx::env &env) {
  for (uint32_t n = 0; n < 10; ++n) {
    mdbx::txn_managed txn = env.start_write();
    txn.upsert(txn.open_map(nullptr), mdbx::slice::wrap(n), mdbx::slice::wrap(n));
    txn.commit();
  }
}

/* Returns the exit status: zero when all is well. */
int child_with_another_database(mdbx::env_managed &inherited) {
  try {
    inherited.close();
    /* page by page, for each to take its own hole, the one after the lock file among them */
    const size_t page_size = size_t(sysconf(_SC_PAGESIZE));
    const char *memory[64];
    for (const char *&page : memory) {
      void *const ptr = mmap(nullptr, page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (ptr == MAP_FAILED)
        return 2;
      page = static_cast<const char *>(ptr);
    }
    mdbx::env_managed another = open_db(kAnotherDb);
    write_some(another);
    another.close();
    for (const char *const page : memory)
      if (std::any_of(page, page + page_size, [](const char byte) { return byte != 0; }))
        return 3;
    return 0;
  } catch (const std::exception &) {
    return 1;
  }
}

} /* namespace */

TEST(fork_in_write_gh1351, child_goes_on_with_another_database) {
  const env_files_guard guard({kDb, kAnotherDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db(kDb);
  write_some(env);
  mdbx::txn_managed txn = env.start_write();
  const pid_t child = fork();
  if (child == 0)
    _exit(child_with_another_database(env));
  ASSERT_GE(child, 0);
  EXPECT_EQ(waited_exit_code(child), 0) << "-1 - it has crashed, 1 - an exception, 3 - the memory is spoiled";
  txn.commit();
  write_some(env);
}
