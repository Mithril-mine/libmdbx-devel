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

/// The library knows a thread by the id of the system (mdbx_tid_t), and tells the user both this id and the
/// thread in the terms of the platform's API (mdbx_thread_t), issue
/// https://github.com/Mithril-mine/libmdbx-devel/issues/1320.
///
/// `each_reader_of_a_full_table`: every place of the reader table is taken, and each reader is listed with
/// its own pair. Red when a place has no room for the mdbx_thread_t, or the room of another one; and when there
/// are less places than the slots alone would have in the same page.
///
/// `each_row_names_one_thread`: the places pass from thread to thread all the time. Red when a row has the id of one
/// thread and the mdbx_thread_t of another.
///
/// `parked_reader_keeps_its_thread`: the id of a parked reader gives way to the mark, the mdbx_thread_t stays.
///
/// `reader_without_a_thread`: with MDBX_NOSTICKYTHREADS both are zero. Red when the mdbx_thread_t of the
/// former owner of the slot is told.
///
/// `forked_child_has_an_id_of_its_own`: the only thread of a forked child has got another id. Red when the
/// library goes on with the parent's one.
///
/// `forked_child_drops_the_transaction_of_another_thread`: the write transaction which another thread of the parent
/// has begun passes to the only thread of the child, to be dropped. Red when that thread is not its owner.
///
/// `slow_reader_is_named_to_the_callback`, `slow_reader_is_named_by_the_defragmentation`: who holds the old
/// pages. Red when it is anybody else.
///
/// `namesake_of_a_dead_writer`, `namesake_of_a_dead_writer_by_the_id`: a thread dies inside its write
/// transaction, and a new one gets its pthread_t, or its id as well. The new one is not the owner of that
/// transaction. Red when it is taken for the dead one: refused with MDBX_TXN_OVERLAPPING or MDBX_BUSY for ever,
/// or aborted at the close.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/forced-fault.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#ifndef _WIN32
#include "../../support/exit-code.h++"
#include "../../support/fd-guard.h++"
#include "../../support/sigpipe-guard.h++"

#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif /* Linux */
#endif /* !Windows */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <ostream>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

const char *const kDb = "thread-id-gh1320.mdbx";

/* A thread as the test itself gets it from the system. */
struct identity {
  mdbx_pid_t pid;
  mdbx_tid_t tid;
  mdbx_thread_t thread;

  static identity mine() {
#if defined(_WIN32)
    return {GetCurrentProcessId(), GetCurrentThreadId(), GetCurrentThreadId()};
#elif defined(__linux__)
    return {getpid(), static_cast<mdbx_tid_t>(syscall(SYS_gettid)), pthread_self()};
#elif defined(__APPLE__)
    uint64_t tid = 0;
    EXPECT_EQ(pthread_threadid_np(nullptr, &tid), 0);
    return {getpid(), tid, pthread_self()};
#else
    return {getpid(), static_cast<mdbx_tid_t>(mdbx_tst_thread_self()), pthread_self()};
#endif
  }
};

bool operator==(const identity &a, const identity &b) {
  return a.pid == b.pid && a.tid == b.tid && a.thread == b.thread;
}

std::ostream &operator<<(std::ostream &out, const identity &it) {
  return out << "{pid " << it.pid << ", tid " << static_cast<int64_t>(it.tid) << ", thread " << std::hex
             << (uintptr_t)it.thread << std::dec << "}";
}

mdbx::operate_parameters modestly() { return mdbx::operate_parameters().write_file_io().lazy_weak_tail(); }

mdbx::env_managed open_db(const mdbx::operate_parameters &how = modestly(),
                          const intptr_t size_upper = 16 * mdbx::env::geometry::MiB) {
  return mdbx::env_managed(kDb,
                           mdbx::env_managed::create_parameters().set_file_mode_bits(0644).set_geometry(
                               mdbx::env::geometry(-1, -1, size_upper, -1, -1, 4096)),
                           how, false);
}

std::vector<identity> readers_of(mdbx::env &env) {
  std::vector<identity> readers;
  auto visitor = [&](const mdbx::env::reader_info &info, int) -> int {
    readers.push_back({info.pid, info.tid, info.thread});
    return mdbx::continue_loop;
  };
  env.enumerate_readers(visitor);
  return readers;
}

/* A thread with a read transaction, which ends by the release only. The thread functions must not throw: raw. */
class reader_thread {
  std::atomic<bool> release_{false}, ready_{false};
  identity self_{};
  int rc_{INT32_MAX}, end_rc_{INT32_MAX};
  std::thread thread_;

public:
  explicit reader_thread(MDBX_env *const env)
      : thread_([this, env] {
          self_ = identity::mine();
          MDBX_txn *txn = nullptr;
          rc_ = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
          ready_.store(true, std::memory_order_release);
          while (!release_.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          end_rc_ = txn ? mdbx_txn_abort(txn) : MDBX_SUCCESS;
        }) {
    while (!ready_.load(std::memory_order_acquire))
      std::this_thread::yield();
  }
  reader_thread(const reader_thread &) = delete;
  reader_thread &operator=(const reader_thread &) = delete;
  ~reader_thread() { finish(); }
  const identity &self() const { return self_; }
  int begin_rc() const { return rc_; }
  void release() { release_.store(true, std::memory_order_release); }
  int finish() {
    release();
    if (thread_.joinable())
      thread_.join();
    return end_rc_;
  }
};

TEST(thread_id_gh1320, each_reader_of_a_full_table) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db(modestly().set_max_readers(1));
  const size_t places = env.get_info().mi_maxreaders;
  intptr_t page_size = 0;
  ASSERT_EQ(mdbx_get_sysraminfo(&page_size, nullptr, nullptr), MDBX_SUCCESS);
  EXPECT_GE(places, (size_t(page_size) - mdbx_tst_lck_offset_rdt()) / mdbx_tst_reader_slot_stride())
      << "less readers than in one page of the slots alone";
  if (places > 1000) {
    GTEST_SKIP() << "SKIPPED: too many threads are needed with the memory pages of " << page_size << " bytes";
  }

  std::vector<std::unique_ptr<reader_thread>> threads;
  while (threads.size() < places) {
    threads.emplace_back(new reader_thread(env.handle()));
    ASSERT_EQ(threads.back()->begin_rc(), MDBX_SUCCESS) << "the reader " << threads.size() << " of " << places;
  }
  EXPECT_EQ(reader_thread(env.handle()).begin_rc(), MDBX_READERS_FULL);

  /* the threads took the slots one by one */
  const std::vector<identity> readers = readers_of(env);
  ASSERT_EQ(readers.size(), places);
  for (size_t i = 0; i < places; ++i)
    EXPECT_EQ(readers[i], threads[i]->self()) << "the reader " << i + 1 << " of " << places;
  for (const auto &thread : threads)
    thread->release();
  for (const auto &thread : threads)
    EXPECT_EQ(thread->finish(), MDBX_SUCCESS);
}

TEST(thread_id_gh1320, each_row_names_one_thread) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  /* widens the windows, in the debug builds only */
  const debug_flags_guard jitter(MDBX_DBG_JITTER);
  mdbx::env_managed env = open_db();
  using pair_of_ids = std::pair<uint64_t, uintptr_t>;
  const auto pair_of = [](const identity &it) { return pair_of_ids(uint64_t(it.tid), (uintptr_t)it.thread); };
  std::mutex lock;
  std::set<pair_of_ids> known, listed;
  std::atomic<bool> stop{false};
  std::atomic<int> rc{MDBX_SUCCESS};
  std::thread spawners[8];
  mdbx_tst::thread_releaser releaser(spawners, stop);
  for (auto &spawner : spawners)
    spawner = std::thread([&] {
      /* Each thread takes a place once: if it came back to the former one while the row is being read, then the row
       * could tell the mdbx_thread_t of who was there meanwhile. */
      while (!stop.load(std::memory_order_acquire))
        std::thread([&] {
          const pair_of_ids mine = pair_of(identity::mine());
          {
            const std::lock_guard<std::mutex> locked(lock);
            known.insert(mine);
          }
          int err = mdbx_thread_register(env.handle());
          std::this_thread::yield();
          if (err == MDBX_SUCCESS)
            err = mdbx_thread_unregister(env.handle());
          if (err != MDBX_SUCCESS)
            rc.store(err, std::memory_order_relaxed);
        }).join();
    });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (std::chrono::steady_clock::now() < deadline || /* on a slow machine */ listed.empty())
    for (const identity &row : readers_of(env))
      listed.insert(pair_of(row));
  releaser.release_and_join();
  EXPECT_EQ(rc.load(), MDBX_SUCCESS) << mdbx_strerror(rc.load());
  for (const pair_of_ids &row : listed)
    EXPECT_TRUE(known.count(row)) << "no thread has had both the id " << row.first << " and the mdbx_thread_t "
                                  << std::hex << row.second;
}

TEST(thread_id_gh1320, parked_reader_keeps_its_thread) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db();
  mdbx::txn_managed txn = env.start_read();
  const identity mine = identity::mine();
  EXPECT_EQ(readers_of(env), std::vector<identity>{mine});
  txn.park_reading();
  EXPECT_EQ(readers_of(env), (std::vector<identity>{{mine.pid, static_cast<mdbx_tid_t>(-1), mine.thread}}));
  txn.unpark_reading();
  EXPECT_EQ(readers_of(env), std::vector<identity>{mine});
}

/* Changes the values again and again: with a reader of an older snapshot the space runs out several times over. */
int fill_up(mdbx::env &env, const std::atomic<bool> &enough) {
  for (unsigned n = 0; n < 100 && !enough.load(std::memory_order_acquire); ++n) {
    const std::string value(env.get_pagesize() * 4, char(n)) /* the same one is not written */;
    mdbx::txn_managed txn = env.start_write();
    const mdbx::map_handle map = txn.open_map(nullptr);
    const uint32_t number = n % 21;
    const MDBX_val key = mdbx::slice::wrap(number);
    MDBX_val data = mdbx::slice(value);
    const int rc = mdbx_put(txn.handle(), map.dbi, &key, &data, MDBX_UPSERT);
    if (rc != MDBX_SUCCESS)
      return rc;
    txn.commit();
  }
  return MDBX_SUCCESS;
}

struct hsr_context {
  reader_thread *reader{nullptr};
  std::vector<identity> named;
  unsigned ends{0};
  identity end{};
  std::atomic<bool> enough{false};
};

int hsr_callback(const MDBX_env *env, const MDBX_txn *, mdbx_pid_t pid, mdbx_tid_t tid, mdbx_thread_t thread, uint64_t,
                 unsigned, size_t, int retry) MDBX_CXX17_NOEXCEPT {
  hsr_context *const ctx = static_cast<hsr_context *>(mdbx_env_get_userctx(env));
  if (retry < 0) {
    ctx->ends += 1;
    ctx->end = {pid, tid, thread};
    ctx->enough.store(true, std::memory_order_release);
    return MDBX_SUCCESS;
  }
  ctx->named.push_back({pid, tid, thread});
  ctx->reader->finish();
  return MDBX_SUCCESS /* rescan */;
}

TEST(thread_id_gh1320, slow_reader_is_named_to_the_callback) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db(modestly(), 1 * mdbx::env::geometry::MiB);
  hsr_context ctx;
  env.set_context(&ctx);
  env.set_HandleSlowReaders(hsr_callback);
  ASSERT_EQ(fill_up(env, std::atomic<bool>{false}), MDBX_SUCCESS) << "without a reader the space is reused";

  reader_thread reader(env.handle());
  ASSERT_EQ(reader.begin_rc(), MDBX_SUCCESS);
  ctx.reader = &reader;
  EXPECT_EQ(fill_up(env, ctx.enough), MDBX_SUCCESS);
  EXPECT_EQ(ctx.named, std::vector<identity>{reader.self()});
  EXPECT_EQ(ctx.ends, 1u);
  EXPECT_EQ(ctx.end, identity{}) << "nobody is named at the end";
}

TEST(thread_id_gh1320, slow_reader_is_named_by_the_defragmentation) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db();
  const std::string value(env.get_pagesize() / 3, '*');
  const auto change = [&](const bool insert) {
    mdbx::txn_managed txn = env.start_write();
    const mdbx::map_handle map = txn.open_map(nullptr);
    for (uint64_t n = 0; n < 1000; ++n)
      if (insert)
        txn.insert(map, mdbx::slice::wrap(n), mdbx::slice(value));
      else if (n % 7)
        txn.erase(map, mdbx::slice::wrap(n));
    txn.commit();
  };
  change(true);
  reader_thread reader(env.handle());
  ASSERT_EQ(reader.begin_rc(), MDBX_SUCCESS);
  change(false);

  MDBX_defrag_result_t result = {};
  const int rc = mdbx_env_defrag(env.handle(), 0, 0, 0, 0, -1, 0, nullptr, nullptr, &result);
  EXPECT_EQ(rc, MDBX_LAGGARD_READER) << mdbx_strerror(rc);
  EXPECT_TRUE(result.stopping_reasons & MDBX_defrag_laggard_reader) << "the reasons are " << result.stopping_reasons;
  EXPECT_EQ((identity{result.obstructor_pid, result.obstructor_tid, result.obstructor_thread}), reader.self());
}

/* The kernel forgets a thread a bit later than join() returns, and till then the owner of a lock is alive for the
 * recovery of the POSIX-2001 mutexes. */
void wait_for_the_end(const identity &thread) {
#if defined(__linux__)
  while (syscall(SYS_tgkill, thread.pid, thread.tid, 0) == 0)
    std::this_thread::yield();
#else
  (void)thread;
#endif /* Linux */
}

/* What a new thread gets from the environment, in which a dead one has left its write transaction. */
struct namesake_answers {
  int read, write_try, write, close;
};

/* Whether the given thread, a new one, is a namesake of the dead one. */
using is_namesake = bool (*)(const identity &dead, const identity &mine);

void check_namesake(const is_namesake chosen, const bool forced_id, const namesake_answers &expected) {
  const struct {
    const char *name;
    int answer;
    int (*call)(MDBX_env *env);
  } calls[] = {{"a read transaction", expected.read,
                [](MDBX_env *env) {
                  MDBX_txn *txn = nullptr;
                  const int rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn);
                  return txn ? mdbx_txn_abort(txn) : rc;
                }},
               {"a write transaction without waiting", expected.write_try,
                [](MDBX_env *env) {
                  MDBX_txn *txn = nullptr;
                  return mdbx_txn_begin(env, nullptr, MDBX_TXN_TRY, &txn);
                }},
               {"the lock without waiting", expected.write_try, [](MDBX_env *env) { return mdbx_txn_lock(env, true); }},
               {"the lock", expected.write, [](MDBX_env *env) { return mdbx_txn_lock(env, false); }},
               {"a write transaction", expected.write,
                [](MDBX_env *env) {
                  MDBX_txn *txn = nullptr;
                  return mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn);
                }},
               {"the lock taken inside of another call", expected.write,
                [](MDBX_env *env) { return mdbx_env_set_geometry(env, -1, -1, -1, -1, -1, -1); }},
               {"the close alone", MDBX_SUCCESS, [](MDBX_env *) { return int(MDBX_SUCCESS); }}};
  for (const auto &call : calls) {
    if (call.answer == INT32_MAX)
      continue /* waits for ever */;
    SCOPED_TRACE(call.name);
    const env_files_guard guard({kDb});
    MDBX_env *env = nullptr;
    ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);
    int rc = INT32_MAX, close_rc = INT32_MAX;
    identity dead{};
    std::thread([&] {
      dead = identity::mine();
      MDBX_txn *abandoned = nullptr;
      rc = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &abandoned);
    }).join();
    ASSERT_EQ(rc, MDBX_SUCCESS);
    wait_for_the_end(dead);

    /* With a pthread_t it is mostly the very next thread. The ids are given in turn: on Windows the turn is short. */
    bool found = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!found && std::chrono::steady_clock::now() < deadline)
      std::thread([&] {
        found = chosen(dead, identity::mine());
        if (found) {
          std::unique_ptr<mdbx_tst::forced_fault> id, owned;
          if (forced_id) {
            id.reset(new mdbx_tst::forced_fault("thread_id", int(dead.tid)));
            /* the id inside of a mutex is not forced */
            owned.reset(new mdbx_tst::forced_fault("ipclock_owned", 1));
          }
          rc = call.call(env);
          close_rc = mdbx_env_close(env);
        }
      }).join();
    if (close_rc != MDBX_SUCCESS) {
      mdbx_tst_env_forget_writer(env);
      EXPECT_EQ(mdbx_env_close(env), MDBX_SUCCESS);
    }
    if (!found) {
      GTEST_SKIP() << "SKIPPED: the system does not give it to a new thread soon enough";
    }
    EXPECT_EQ(rc, call.answer) << mdbx_strerror(rc);
    EXPECT_EQ(close_rc, expected.close) << mdbx_strerror(close_rc);
  }
}

TEST(thread_id_gh1320, namesake_of_a_dead_writer) {
  MDBX_TST_TIMEOUT_SKIP();
#ifdef _WIN32
  GTEST_SKIP() << "SKIPPED: the only name of a thread is its id here";
#else
  /* A lock that belongs to the thread is recovered after its death, while the one of the process stays held for
   * everybody, for the namesake too. */
  const int locking = mdbx_tst_config_locking_scheme();
  const bool of_thread = (locking == MDBX_TST_LOCKING_POSIX2008 || locking == MDBX_TST_LOCKING_POSIX2001) &&
                         mdbx_tst_recovers_dead_owner();
  check_namesake([](const identity &dead, const identity &mine) { return dead.thread == mine.thread; }, false,
                 of_thread ? namesake_answers{MDBX_SUCCESS, MDBX_PANIC, MDBX_PANIC, MDBX_SUCCESS}
                           : namesake_answers{MDBX_SUCCESS, MDBX_BUSY, INT32_MAX, MDBX_BUSY});
#endif /* !Windows */
}

TEST(thread_id_gh1320, namesake_of_a_dead_writer_by_the_id) {
  MDBX_TST_TIMEOUT_SKIP();
  /* With the id of the dead one given away it is clear with any locking that it is dead. */
  const namesake_answers expected = {MDBX_SUCCESS, MDBX_PANIC, MDBX_PANIC, MDBX_SUCCESS};
#ifdef _WIN32
  check_namesake([](const identity &dead, const identity &mine) { return dead.tid == mine.tid; }, false, expected);
#else
  /* It takes too long to wait for it here: the ids are given in turn. */
  if (!mdbx_tst::forced_fault::available()) {
    GTEST_SKIP() << "SKIPPED: the probe bus is not active";
  }
  check_namesake([](const identity &, const identity &) { return true; }, true, expected);
#endif /* !Windows */
}

#ifndef _WIN32

/* Forks a child which revives the environment and runs the body, then waits for its zero exit code. The body is given
 * the pipe to the parent and the one from it. */
template <typename PARENT, typename CHILD> void with_child(const CHILD &child_body, const PARENT &parent_body) {
  const sigpipe_guard sigpipe;
  ASSERT_TRUE(sigpipe.armed) << "sigaction(SIGPIPE) failed, errno " << errno;
  mdbx_tst::pipes_guard<2> pipes;
  ASSERT_TRUE(pipes.make()) << "pipe() failed, errno " << errno;
  int (&to_parent)[2] = pipes.ends[0], (&to_child)[2] = pipes.ends[1];
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    close(to_parent[0]);
    close(to_child[1]);
    _exit(child_body(to_parent[1], to_child[0]));
  }
  mdbx_tst::child_guard reaper(child);
  mdbx_tst::drop_fd(to_parent[1]);
  mdbx_tst::drop_fd(to_child[0]);
  parent_body(to_parent[0], to_child[1]);
  /* a child that still waits for a byte gets the end of the pipe */
  mdbx_tst::drop_fd(to_child[1]);
  reaper.release();
  EXPECT_EQ(waited_exit_code(child), 0);
}

/* The child reads, tells who it is, and waits for a byte. */
int reading_child(MDBX_env *const env, const int report, const int command) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env, nullptr, MDBX_TXN_RDONLY, &txn) != MDBX_SUCCESS)
    return 2;
  const identity mine = identity::mine();
  char byte;
  if (mdbx_tst::xwrite(report, &mine, sizeof(mine)) != sizeof(mine) || mdbx_tst::xread(command, &byte, 1) != 1)
    return 3;
  return (mdbx_txn_abort(txn) == MDBX_SUCCESS) ? 0 : 4;
}

TEST(thread_id_gh1320, forked_child_has_an_id_of_its_own) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db();
  mdbx::txn_managed txn = env.start_read();
  const identity mine = identity::mine();
  with_child(
      [&](const int report, const int command) {
        const int rc = mdbx_env_resurrect_after_fork(env.handle());
        return (rc == MDBX_SUCCESS) ? reading_child(env.handle(), report, command) : 1;
      },
      [&](const int report, const int command) {
        identity child{};
        ASSERT_EQ(mdbx_tst::xread(report, &child, sizeof(child)), ssize_t(sizeof(child)));
        EXPECT_NE(child.pid, mine.pid);
        EXPECT_NE(child.tid, mine.tid);
        EXPECT_EQ(readers_of(env), (std::vector<identity>{mine, child}));
        ASSERT_EQ(mdbx_tst::xwrite(command, "", 1), 1);
      });
}

TEST(thread_id_gh1320, forked_child_drops_the_transaction_of_another_thread) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db();
  std::atomic<bool> forked{false}, ready{false};
  int begin_rc = INT32_MAX, abort_rc = INT32_MAX;
  std::thread writer([&] {
    MDBX_txn *txn = nullptr;
    begin_rc = mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn);
    ready.store(true, std::memory_order_release);
    while (!forked.load(std::memory_order_acquire))
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    abort_rc = txn ? mdbx_txn_abort(txn) : begin_rc;
  });
  mdbx_tst::thread_releaser releaser(writer, forked);
  while (!ready.load(std::memory_order_acquire))
    std::this_thread::yield();
  ASSERT_EQ(begin_rc, MDBX_SUCCESS);
  with_child(
      [&](const int, const int) {
        if (mdbx_env_resurrect_after_fork(env.handle()) != MDBX_SUCCESS)
          return 1;
        MDBX_txn *txn = nullptr;
        /* the lock is still the parent's */
        return (mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_TRY, &txn) == MDBX_BUSY) ? 0 : 2;
      },
      [](const int, const int) {});
  releaser.release_and_join();
  EXPECT_EQ(abort_rc, MDBX_SUCCESS);
}

TEST(thread_id_gh1320, reader_without_a_thread) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env = open_db(modestly().no_sticky_threads());
  /* first the slot belongs to a process with the sticky threads */
  with_child(
      [&](const int report, const int command) {
        MDBX_env *own = nullptr;
        if (mdbx_env_create(&own) != MDBX_SUCCESS ||
            mdbx_env_open(own, kDb, MDBX_NOSUBDIR | MDBX_ACCEDE, 0) != MDBX_SUCCESS)
          return 1;
        const int rc = reading_child(own, report, command);
        return rc ? rc : (mdbx_env_close(own) == MDBX_SUCCESS) ? 0 : 5;
      },
      [&](const int report, const int command) {
        identity child{};
        ASSERT_EQ(mdbx_tst::xread(report, &child, sizeof(child)), ssize_t(sizeof(child)));
        EXPECT_EQ(readers_of(env), std::vector<identity>{child});
        ASSERT_EQ(mdbx_tst::xwrite(command, "", 1), 1);
      });
  mdbx::txn_managed txn = env.start_read();
  EXPECT_EQ(readers_of(env), (std::vector<identity>{{getpid(), 0, 0}}));
  txn.park_reading();
  EXPECT_EQ(readers_of(env), (std::vector<identity>{{getpid(), static_cast<mdbx_tid_t>(-1), 0}}));
}

#endif /* !Windows */

} /* namespace */
