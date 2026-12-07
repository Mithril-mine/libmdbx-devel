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

/// The threads of a test's choreography: the RAII owner that joins them.
/// Include it from the units that start a thread of their own:
///
///     std::atomic<bool> release{false};
///     std::thread worker(...);
///     mdbx_tst::thread_releaser releaser(worker, release);
///
/// The releaser sets the release flag and joins every thread on any exit path
/// of the scope: a fatal assertion must not leave a joinable thread behind
/// (that is std::terminate). The threads end by their own loops once they see
/// the flag - the flag is the test's, and so is the loop. A test that reads
/// the threads' final state itself calls release_and_join() explicitly, which
/// the destructor repeats as a no-op; the state observed after the join is
/// final.

#pragma once

#include <atomic>
#include <thread>

namespace mdbx_tst {

/// \brief Joins the thread - every thread of an array as well - on every exit
///   path of the scope, releasing them first.
class thread_releaser {
  std::thread *const threads_;
  const unsigned count_;
  std::atomic<bool> &release_;

public:
  thread_releaser(std::thread &thread, std::atomic<bool> &release) : threads_(&thread), count_(1), release_(release) {}
  template <unsigned N>
  thread_releaser(std::thread (&threads)[N], std::atomic<bool> &release)
      : threads_(threads), count_(N), release_(release) {}
  thread_releaser(const thread_releaser &) = delete;
  thread_releaser &operator=(const thread_releaser &) = delete;
  /// \brief Releases the threads and joins them right away: the state the
  ///   test reads afterwards is final, not whatever the threads reached by
  ///   the moment of the read. The destructor calls it unconditionally, so
  ///   a test that skips the explicit call is covered all the same.
  void release_and_join() {
    release_.store(true, std::memory_order_release);
    for (unsigned i = 0; i < count_; ++i)
      if (threads_[i].joinable())
        threads_[i].join();
  }
  ~thread_releaser() { release_and_join(); }
};

} // namespace mdbx_tst
