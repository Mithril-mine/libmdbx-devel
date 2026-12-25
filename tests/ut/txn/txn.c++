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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/timeout-skip.h++"

#include MDBX_CONFIG_H

#include <iostream>

#if defined(__cpp_lib_latch) && __cpp_lib_latch >= 201907L
#include <latch>
#include <thread>
#endif

namespace {

#if defined(ENABLE_MEMCHECK) || defined(MDBX_CI)
#if MDBX_DEBUG > 0 || !defined(NDEBUG)
#define RELIEF_FACTOR 16
#else
#define RELIEF_FACTOR 8
#endif
#elif MDBX_DEBUG > 0 || !defined(NDEBUG) || defined(__APPLE__) || defined(_WIN32)
#define RELIEF_FACTOR 4
#elif UINTPTR_MAX > 0xffffFFFFul || ULONG_MAX > 0xffffFFFFul
#define RELIEF_FACTOR 2
#else
#define RELIEF_FACTOR 1
#endif

#if !defined(__cpp_lib_latch) || __cpp_lib_latch < 201907L

TEST(ut_txn, all) { GTEST_SKIP() << "no C++20 std::thread and/or std::latch"; }

#else

bool case0_trivia_sticky_threads(const mdbx::path &path, bool nested = false) {
  mdbx::env_managed::create_parameters createParameters;
  createParameters.geometry.make_dynamic(21 * mdbx::env::geometry::MiB, 84 * mdbx::env::geometry::MiB);

  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  operateParameters.options.no_sticky_threads = false;
  operateParameters.options.nested_transactions = nested;
  mdbx::env_managed env(path, createParameters, operateParameters);
  auto txn = env.start_write(false);
  const auto map = txn.create_map("xyz", mdbx::key_mode::usual, mdbx::value_mode::single);
  txn.clear_map(map);
  for (size_t i = 0; i < 10000; ++i)
    txn.insert(map, mdbx::slice::wrap(i * 3992619971ul % 54493), mdbx::slice::wrap(i));
  txn.commit();

  //-------------------------------------

  txn = env.start_read();
  MDBX_txn *c_txn = nullptr;
  int err = mdbx_txn_begin(env, NULL, MDBX_TXN_RDONLY, &c_txn);
  assert(err == MDBX_BAD_RSLOT);
  bool ok = err == MDBX_BAD_RSLOT;
  err = mdbx_txn_begin(env, NULL, MDBX_TXN_RDONLY_PREPARE, &c_txn);
  assert(err == MDBX_BAD_RSLOT);
  ok = err == MDBX_BAD_RSLOT && ok;
  if (env.is_nested_transactions_available()) {
    err = mdbx_txn_begin(env, txn, MDBX_TXN_RDONLY_PREPARE, &c_txn);
    assert(err == MDBX_EINVAL);
    ok = err == MDBX_EINVAL && ok;
    err = mdbx_txn_begin(env, txn, MDBX_TXN_RDONLY, &c_txn);
    assert(err == MDBX_BAD_TXN);
    ok = err == MDBX_BAD_TXN && ok;
  }
  txn.abort();

  txn = env.prepare_read();
  err = mdbx_txn_renew(txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  txn.abort();

  //-------------------------------------
  txn = env.start_write();
  if (env.is_nested_transactions_available()) {
    err = mdbx_txn_begin(env, txn, MDBX_TXN_RDONLY_PREPARE, &c_txn);
    assert(err == MDBX_EINVAL);
    ok = err == MDBX_EINVAL && ok;
    err = mdbx_txn_begin(env, txn, MDBX_TXN_RDONLY, &c_txn);
    assert(err == MDBX_SUCCESS);
    ok = err == MDBX_SUCCESS && ok;
    err = mdbx_txn_commit(c_txn);
    assert(err == MDBX_SUCCESS);
    ok = err == MDBX_SUCCESS && ok;
    err = mdbx_txn_begin(env, txn, MDBX_TXN_RDONLY, &c_txn);
    assert(err == MDBX_SUCCESS);
    ok = err == MDBX_SUCCESS && ok;
    err = mdbx_txn_abort(c_txn);
    assert(err == MDBX_SUCCESS);
    ok = err == MDBX_SUCCESS && ok;
    auto txn_nested = txn.start_nested();
    auto cursor = txn_nested.open_cursor(map);
    size_t count = 0;
    cursor.fullscan([&](const mdbx::pair &) -> bool {
      count += 1;
      return /* continue scan */ false;
    });
    txn_nested.abort();
    assert(count == txn.get_map_stat(map).ms_entries);
    ok = count == txn.get_map_stat(map).ms_entries && ok;
  }
  c_txn = txn;
  err = mdbx_txn_reset(txn);
  assert(err == MDBX_EINVAL);
  ok = ok && err == MDBX_EINVAL;

  err = mdbx_txn_break(txn);
  assert(err == MDBX_SUCCESS);
  ok = ok && err == MDBX_SUCCESS;

  err = mdbx_txn_commit(txn);
  assert(err == MDBX_RESULT_TRUE);
  ok = ok && err == MDBX_RESULT_TRUE;

  //-------------------------------------
  err = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_SUCCESS);
  ok = ok && err == MDBX_SUCCESS;
  assert(c_txn == (const MDBX_txn *)txn);

  err = mdbx_txn_break(txn);
  assert(err == MDBX_SUCCESS);
  ok = ok && err == MDBX_SUCCESS;

  err = mdbx_txn_reset(txn);
  assert(err == MDBX_EINVAL);
  ok = ok && err == MDBX_EINVAL;

  err = mdbx_txn_commit(txn);
  assert(err == MDBX_RESULT_TRUE);
  ok = ok && err == MDBX_RESULT_TRUE;

  err = mdbx_txn_abort(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  //-------------------------------------
  err = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_SUCCESS);
  ok = ok && err == MDBX_SUCCESS;
  assert(c_txn == (const MDBX_txn *)txn);
  txn.commit();

  err = mdbx_txn_reset(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  err = mdbx_txn_break(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  err = mdbx_txn_abort(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;

  //=====================================

  txn = env.start_read();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.make_broken();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.reset_reading();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.abort();

  //-------------------------------------

  txn = env.start_read();
  txn.reset_reading();
  txn.make_broken();
  txn.abort();

  //=====================================

  std::latch s(1);
  txn = env.start_read();
  c_txn = txn;

  std::thread t([&]() {
    s.wait();
#if MDBX_TXN_CHECKOWNER
    bool local_ok = true;
    int local_err = mdbx_txn_reset(c_txn);
    assert(local_err == MDBX_THREAD_MISMATCH);
    local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
    local_err = mdbx_txn_break(c_txn);
    assert(local_err == MDBX_THREAD_MISMATCH);
    local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
    local_err = mdbx_txn_commit(c_txn);
    assert(local_err == MDBX_THREAD_MISMATCH);
    local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
    local_err = mdbx_txn_abort(c_txn);
    assert(local_err == MDBX_THREAD_MISMATCH);
    local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
#endif /* MDBX_TXN_CHECKOWNER */

    local_err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
#if MDBX_TXN_CHECKOWNER
    assert(local_err == MDBX_THREAD_MISMATCH);
    local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
#else
    assert(local_err == MDBX_BAD_TXN);
    local_ok = local_ok && local_err == MDBX_BAD_TXN;
#endif /* MDBX_TXN_CHECKOWNER */
    if (!local_ok)
      ok = false;
  });

  s.count_down();
  t.join();

  return ok;
}

bool case1_trivia_NO_sticky_threads(const mdbx::path &path, bool nested = true) {
  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  operateParameters.options.no_sticky_threads = true;
  operateParameters.options.nested_transactions = nested;
  mdbx::env_managed env(path, operateParameters);

  //-------------------------------------
  auto txn = env.start_write();
  MDBX_txn *c_txn = txn;
  int err = mdbx_txn_reset(txn);
  assert(err == MDBX_EINVAL);
  bool ok = err == MDBX_EINVAL;

  err = mdbx_txn_break(txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;

  err = mdbx_txn_begin(env, NULL, MDBX_TXN_RDONLY_PREPARE, &c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;

  err = mdbx_txn_commit(txn /* хендл внутри mdbx::txn_managed сохраняется */);
  assert(err == MDBX_RESULT_TRUE);
  ok = err == MDBX_RESULT_TRUE && ok;

  err = mdbx_txn_renew(c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  err = mdbx_txn_break(c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  err = mdbx_txn_reset(c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  err = mdbx_txn_renew(c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  err = mdbx_txn_abort(c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;

  //-------------------------------------
  err = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  assert(c_txn == (const MDBX_txn *)txn);

  err = mdbx_txn_break(txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;

  err = mdbx_txn_reset(txn);
  assert(err == MDBX_EINVAL);
  ok = ok && err == MDBX_EINVAL;

  err = mdbx_txn_commit(txn);
  assert(err == MDBX_RESULT_TRUE);
  ok = ok && err == MDBX_RESULT_TRUE;

  err = mdbx_txn_abort(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  //-------------------------------------
  err = mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_SUCCESS);
  ok = err == MDBX_SUCCESS && ok;
  assert(c_txn == (const MDBX_txn *)txn);
  txn.commit();

  err = mdbx_txn_reset(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  err = mdbx_txn_break(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  err = mdbx_txn_abort(c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;

  //=====================================

  txn = env.start_read();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.make_broken();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.reset_reading();
  err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
  assert(err == MDBX_BAD_TXN);
  ok = ok && err == MDBX_BAD_TXN;
  txn.abort();

  //-------------------------------------

  txn = env.start_read();
  txn.reset_reading();
  txn.make_broken();
  txn.abort();

  //=====================================

  std::latch s1(1), s2(1), s3(1);
  txn = env.start_read();
  c_txn = txn;

  std::thread t([&]() {
    s1.wait();
    int local_err = mdbx_txn_break(c_txn);
    bool local_ok = true;
    assert(local_err == MDBX_SUCCESS);
    local_ok = local_ok && local_err == MDBX_SUCCESS;
    local_err = mdbx_txn_reset(c_txn);
    assert(local_err == MDBX_SUCCESS);
    local_ok = local_ok && local_err == MDBX_SUCCESS;
    txn.renew_reading();
    s2.count_down();

    s3.wait();
    if (env.is_nested_transactions_available()) {
      local_err = mdbx_txn_begin(env, txn, MDBX_TXN_READWRITE, &c_txn);
      assert(local_err == MDBX_SUCCESS);
      local_ok = local_ok && local_err == MDBX_SUCCESS;
      local_err = mdbx_txn_commit(c_txn);
      assert(local_err == MDBX_SUCCESS);
      local_ok = local_ok && local_err == MDBX_SUCCESS;
      c_txn = txn;
      local_err = mdbx_txn_commit(c_txn);
      assert(local_err == MDBX_THREAD_MISMATCH);
      local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
      local_err = mdbx_txn_abort(c_txn);
      assert(local_err == MDBX_THREAD_MISMATCH);
      local_ok = local_ok && local_err == MDBX_THREAD_MISMATCH;
      local_err = mdbx_txn_break(c_txn);
      assert(local_err == MDBX_SUCCESS);
      local_ok = local_ok && local_err == MDBX_SUCCESS;
      local_err = mdbx_txn_reset(c_txn);
      assert(local_err == MDBX_EINVAL);
      local_ok = local_ok && local_err == MDBX_EINVAL;
    }
    if (!local_ok)
      ok = false;
  });

  s1.count_down();
  s2.wait();
  txn.commit();
  txn = env.start_write();
  s3.count_down();

  t.join();
  txn.abort();

  return ok;
}

bool case2_concurrent_read_and_abort(const mdbx::path &path, bool no_sticky_threads,
                                     size_t iterations = 1000000 / RELIEF_FACTOR) {
  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  operateParameters.options.no_sticky_threads = no_sticky_threads;
  mdbx::env_managed env(path, operateParameters);

  std::latch s(1);
  std::vector<std::thread> l;
  for (size_t n = 0; n < 8; ++n)
    l.push_back(std::thread([&]() {
      s.wait();
      for (size_t i = 0; i < iterations; ++i) {
        auto txn = env.start_read();
        txn.abort();
      }
    }));

  s.count_down();
  for (auto &t : l)
    t.join();

  return true;
}

bool case3_fresh_reads(const mdbx::path &path, bool no_sticky_threads) {
  mdbx::env::remove(path);
  mdbx::env_managed::create_parameters createParameters;
  createParameters.geometry.make_dynamic(21 * mdbx::env::geometry::MiB, 84 * mdbx::env::geometry::MiB);
  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  operateParameters.options.no_sticky_threads = no_sticky_threads;
  mdbx::env_managed env(path, createParameters, operateParameters);

  mdbx::pair pair = {"key", "val"};
  const auto N = std::thread::hardware_concurrency() * 2;
  std::latch s0(N + 1), s1(N + 1), s2(N + 1);
  std::vector<std::thread> l;

  bool ok = true;
  for (size_t n = 0; n < N; ++n)
    l.push_back(std::thread([&]() {
      bool local_ok = true;
      try {
        s0.arrive_and_wait();
        {
          auto txn = env.start_read();
          mdbx::slice value;
          int err = mdbx_get(txn, 1, pair.key, &value);
          if (err != MDBX_NOTFOUND) {
            local_ok = false;
            std::cerr << "Unexpected error " << err << "\n";
          }
        }

        s1.arrive_and_wait();
        s2.arrive_and_wait();
        {
          auto txn = env.start_read();
          if (txn.get(1, pair.key) != pair.value)
            local_ok = false;
        }
      } catch (const std::exception &ex) {
        std::cerr << "Exception: " << ex.what() << "\n";
        local_ok = false;
      }
      if (!local_ok)
        ok = false;
    }));

  s0.arrive_and_wait();
  auto txn = env.start_write();
  s1.arrive_and_wait();
  txn.insert(1, pair);
  txn.commit();
  s2.arrive_and_wait();

  for (auto &t : l)
    t.join();

  return ok;
}

static bool probe_cloning(const mdbx::txn_managed &txn, const mdbx::map_handle &table, const mdbx::txn::info &txn_info,
                          const mdbx::txn::map_stat &map_stat, const mdbx::map_handle::info &handle_info) {
  std::vector<std::thread> threads;
  bool ok = true;
  for (auto i = 0; i < 1; ++i)
    threads.push_back(std::thread([&]() {
      bool local_ok = true;
      auto clone = txn.clone();
      std::thread onemore([&]() {
        auto clone_of_clone = txn.clone();
        auto clone_txn_info = clone_of_clone.get_info();
        if (mdbx::memcmp(&clone_txn_info, &txn_info, sizeof(txn_info)))
          local_ok = false;
        auto clone_handle_info = clone_of_clone.get_map_flags(table);
        if (clone_handle_info.state != MDBX_DBI_STALE ||
            mdbx::memcmp(&clone_handle_info, &handle_info, sizeof(handle_info)) == 0)
          local_ok = false;
        clone_of_clone.renew_reading();
        auto clone_map_stat = clone_of_clone.get_map_stat(table);
        if (mdbx::memcmp(&clone_map_stat, &map_stat, sizeof(map_stat)))
          local_ok = false;
        clone_handle_info = clone_of_clone.get_map_flags(table);
        if (mdbx::memcmp(&clone_handle_info, &handle_info, sizeof(handle_info)))
          local_ok = false;
        clone_of_clone.reset_reading();
      });
      auto clone_txn_info = clone.get_info();
      if (mdbx::memcmp(&clone_txn_info, &txn_info, sizeof(txn_info)))
        local_ok = false;
      clone.renew_reading();
      onemore.join();
      auto clone_map_stat = clone.get_map_stat(table);
      if (mdbx::memcmp(&clone_map_stat, &map_stat, sizeof(map_stat)))
        local_ok = false;
      auto clone_handle_info = clone.get_map_flags(table);
      if (mdbx::memcmp(&clone_handle_info, &handle_info, sizeof(handle_info)))
        local_ok = false;
      clone_txn_info = clone.get_info();
      clone_txn_info.txn_pget = txn_info.txn_pget;
      if (mdbx::memcmp(&clone_txn_info, &txn_info, sizeof(txn_info)))
        local_ok = false;
      clone.reset_reading();
      if (!local_ok)
        ok = false;
    }));

  for (auto &t : threads)
    t.join();

  return ok;
}

bool case4_clone(const mdbx::path &path, bool no_sticky_threads) {
  mdbx::env::remove(path);
  mdbx::env_managed::create_parameters createParameters;
  createParameters.geometry.make_dynamic(21 * mdbx::env::geometry::MiB, 84 * mdbx::env::geometry::MiB);
  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  operateParameters.options.no_sticky_threads = no_sticky_threads;
  mdbx::env_managed env(path, createParameters, operateParameters);

  auto txn = env.start_write();
  auto table = txn.create_map("case4");
  for (auto i = 1; i < 9; ++i)
    txn.insert(table, mdbx::slice::wrap(i), mdbx::default_buffer::base58(i * 42));
  txn.commit_embark_read();

  const auto txn_info = txn.get_info();
  const auto map_stat = txn.get_map_stat(table);
  const auto handle_info = txn.get_map_flags(table);

  bool ok = probe_cloning(txn, table, txn_info, map_stat, handle_info);
  txn.reset_reading();
  txn = env.start_write();
  ok = probe_cloning(txn, table, txn_info, map_stat, handle_info) && ok;
  txn.create_map("case4+onemore");
  MDBX_txn *clone = nullptr;
  int err = mdbx_txn_clone(txn, &clone, nullptr);
  ok = err == MDBX_BAD_TXN && ok;

  return ok;
}

int doit() {
  mdbx::path path = "test-txn";
  mdbx::env::remove(path);

  bool ok = true;
  ok = case0_trivia_sticky_threads(path, false) && ok;
  ok = case0_trivia_sticky_threads(path, true) && ok;
  ok = case1_trivia_NO_sticky_threads(path, true) && ok;
  ok = case1_trivia_NO_sticky_threads(path, false) && ok;
  ok = case2_concurrent_read_and_abort(path, false) && ok;
  /* no-sticky slot management is an order of magnitude costlier per op,
   * so keep the same stress but with fewer iterations */
  ok = case2_concurrent_read_and_abort(path, true, 100000 / RELIEF_FACTOR) && ok;
  ok = case3_fresh_reads(path, false) && ok;
  ok = case3_fresh_reads(path, true) && ok;
  ok = case4_clone(path, false) && ok;
  ok = case4_clone(path, true) && ok;

  std::cout << (ok ? "OK\n" : "FAIL\n");
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static char log_buffer[1024];

static void logger_nofmt(MDBX_log_level_t loglevel, const char *function, int line, const char *msg,
                         unsigned length) noexcept {
  (void)length;
  (void)loglevel;
  std::cout.flush();
  if (function)
    fprintf(stdout, "%s:%u %s", function, line, msg);
  else
    fputs(msg, stdout);
  fflush(stdout);
}

TEST(ut_txn, all) {
  const env_files_guard guard({"test-txn"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx_setup_debug_nofmt(MDBX_LOG_VERBOSE, MDBX_DBG_ASSERT, logger_nofmt, log_buffer, sizeof(log_buffer));
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}

#endif /* __cpp_lib_latch */

} // namespace
