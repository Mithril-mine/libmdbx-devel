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
#include "common.h++"

#include <memory>
#include <thread>
#if defined(__cpp_lib_latch) && __cpp_lib_latch >= 201907L
#include <latch>
using buffer_pair = mdbx::buffer_pair<mdbx::default_buffer>;

namespace {

struct case2_context : public timeout_context {
  struct {
    std::atomic<unsigned> behind = 0, unable = 0, race = 0, hit = 0, confirmed = 0, refreshed = 0, unexpected = 0;
  } counters;
  const get_cached_t impl;
  const mdbx::map_handle dbi;

  case2_context(mdbx::map_handle dbi, get_cached_t impl)
      : timeout_context(std::chrono::steady_clock::now() +
                        std::chrono::seconds(std::max(1u, getenv_uint("MDBX_GET_CACHED_CASE2_TIMEOUT_SEC", 15)))),
        impl(impl), dbi(dbi) {}
};

struct case2_entry {
  mdbx::cache_entry cache;
  const buffer key;
  case2_entry(buffer &&key) : key(std::move(key)) {}
};

void case2_thread(std::unique_ptr<prng> ptr_rnd, case2_context &ctx, std::latch &latch, mdbx::txn_managed txn,
                  case2_entry &entry) {
  try {
    assert(entry.key.is_valid() && entry.key.length());
    latch.arrive_and_wait();
    auto prev_counter = &ctx.counters.unexpected;
    unsigned thesame = 0;
    bool enought = false;
    do {
      mdbx::slice value;
      while ((*ptr_rnd.get())() % 42 < 11)
        std::this_thread::yield();
#ifndef NDEBUG
      auto cache_copy = entry.cache;
#endif /* NDEBUG */
      auto proba = ctx.impl(txn, ctx.dbi, entry.key, &value, &entry.cache);

      auto counter = &ctx.counters.unexpected;
      switch (proba.status) {
      default:
        failed(__LINE__);
        enought = true;
        break;
      case MDBX_CACHE_BEHIND:
        counter = &ctx.counters.behind;
        enought = true;
        break;
      case MDBX_CACHE_UNABLE:
        counter = &ctx.counters.unable;
        enought = true;
        break;
      case MDBX_CACHE_ERROR:
        failed(__LINE__, "MDBX_CACHE_ERROR");
        enought = true;
        break;
      case MDBX_CACHE_DIRTY:
        failed(__LINE__, "MDBX_CACHE_DIRTY");
        enought = true;
        break;
      case MDBX_CACHE_RACE:
        counter = &ctx.counters.race;
        break;
      case MDBX_CACHE_HIT:
        counter = &ctx.counters.hit;
        break;
      case MDBX_CACHE_CONFIRMED:
        counter = &ctx.counters.confirmed;
        break;
      case MDBX_CACHE_REFRESHED:
        counter = &ctx.counters.refreshed;
        break;
      }
      counter->fetch_add(1);
      if (proba.status != MDBX_CACHE_ERROR) {
        assert(entry.key.is_valid() && entry.key.length());
        const auto expected_value = txn.get(ctx.dbi, entry.key, mdbx::slice::null());
        assert(entry.key.is_valid() && entry.key.length());
        if (value != expected_value) {
          ctx.counters.unexpected.fetch_add(1);
          failed(__LINE__, "value mismatch");
          std::cerr << "status " << proba.status << ", expected " << expected_value << ", got " << value << std::endl;
#ifndef NDEBUG
          static std::mutex lock;
          lock.lock();
          mdbx::slice value2;
          const auto expected_value2 = txn.get(ctx.dbi, entry.key, mdbx::slice::null());
          auto proba2 = ctx.impl(txn, ctx.dbi, entry.key, &value2, &cache_copy);
          assert(proba2.errcode == proba.errcode);
          assert(proba2.status == proba.status);
          assert(value2 == value);
          assert(expected_value2 == expected_value);
          lock.unlock();
#endif /* NDEBUG */
        }
      }
      thesame += prev_counter == counter;
      prev_counter = counter;
    } while (!enought && thesame < 11 && !ctx.is_timeouted());
  } catch (const std::exception &e) {
    std::cerr << "exception: " << e.what() << std::endl;
  }
}

} // namespace

bool case2_multithread(mdbx::env env, prng &rnd, get_cached_t get_cached) {
  const auto auto_threads = std::min(env.max_readers() - 1, std::thread::hardware_concurrency() * 3 + 3);
  const unsigned n_threads = [&]() {
    const unsigned cap = getenv_uint("MDBX_GET_CACHED_THREADS", 0);
    return cap ? std::min(cap, (unsigned)auto_threads) : (unsigned)auto_threads;
  }();
  const unsigned wanna_repeat = 3;

  std::vector<case2_entry> entries;
  for (size_t i = 1; i < n_threads / 2; ++i)
    entries.emplace_back(buffer::hex(rnd.max() / (n_threads / 2 + 1) * i));

  auto txn = env.start_write();
  const auto table = txn.create_map("case2");
  while (txn.get_map_stat(table).ms_depth < 4)
    txn.upsert(table, buffer::hex(rnd()), buffer::base64(rnd()));
  txn.commit();
  std::vector<std::thread> threads;
  threads.reserve(n_threads);

  struct case2_context context(table, get_cached);
  for (unsigned loop = 0; loop < 10 * 1000 && !context.is_timeouted(); ++loop) {
    std::latch latch(n_threads + 1);
    try {
      for (auto &entry : entries) {
        entry.cache.reset();
        assert(entry.key.is_valid() && entry.key.length());
      }

      while (threads.size() < n_threads) {
        txn = env.start_write();
        auto &entry = entries[rnd() % entries.size()];
        if (rnd() % 7 < 3) {
          txn.erase(table, entry.key);
        } else {
          txn.upsert(table, entry.key, buffer::base64(rnd()));
        }
        txn.commit_embark_read();
        threads.push_back(std::thread(case2_thread, std::unique_ptr<prng>(new prng(rnd())), std::ref(context),
                                      std::ref(latch), std::move(txn), std::ref(entry)));
        if (threads.size() < n_threads) {
          txn = env.start_read();
          threads.push_back(std::thread(case2_thread, std::unique_ptr<prng>(new prng(rnd())), std::ref(context),
                                        std::ref(latch), std::move(txn), std::ref(entries[rnd() % entries.size()])));
        }
      }
    } catch (const std::exception &e) {
      std::cerr << "exception: " << e.what() << std::endl;
      while (!latch.try_wait())
        latch.count_down();
      for (auto &t : threads)
        t.join();
      threads.clear();
      throw;
    }

    latch.arrive_and_wait();
    for (auto &t : threads)
      t.join();
    threads.clear();

    if (context.counters.unexpected)
      return false;

    if (context.counters.behind >= wanna_repeat && context.counters.confirmed >= wanna_repeat &&
        context.counters.unable >= wanna_repeat && context.counters.hit >= wanna_repeat && context.counters.race &&
        context.counters.refreshed >= wanna_repeat)
      return true;
  }

  if (!context.counters.behind)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_BEHIND" << std::endl;
  if (!context.counters.unable)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_UNABLE" << std::endl;
  if (!context.counters.race)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_RACE" << std::endl;
  if (!context.counters.hit)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_HIT" << std::endl;
  if (!context.counters.confirmed)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_CONFIRMED" << std::endl;
  if (!context.counters.refreshed)
    std::cout << __FUNCTION__ << ": unable reproduce " << "MDBX_CACHE_REFRESHED" << std::endl;

  return true;
}
#else

bool case2_multithread(mdbx::env, prng &, get_cached_t) {
  std::cout << "skip " << __FUNCTION__ << " since no std::latch or std::thread" << std::endl;
  return true;
}

#endif /* __cpp_lib_latch */
