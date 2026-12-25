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

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <set>
#include <unordered_set>
#include <vector>

namespace {

mdbx::path db_filename = "test-revins";

int doit() {
  /* The per-iteration trace costs ~1 ms per line on some CI runner fleets
   * (73k lines made the unit eat minutes of a cell there): it stays available
   * behind the switch and is silent by default. The engine logger stays
   * installed in every mode: unlike the per-iteration trace it emits only on
   * the rare slow-path events, a handful of lines per run. */
  const bool verbose = getenv("MDBX_REVERSE_VERBOSE") != nullptr;
  auto trace = [&](const auto &kv) {
    if (verbose)
      std::cout << "+" << kv << "\n";
  };
  mdbx::env::remove(db_filename);

  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::write_mapped_io,
                                                  mdbx::env::durability::lazy_weak_tail);
  mdbx::env_managed::create_parameters createParameters;
  createParameters.geometry.pagesize = mdbx::env::limits::pagesize_min();

  mdbx::env_managed env(db_filename, createParameters, operateParameters);
  auto txn = env.start_write();
  auto map1 = txn.create_map("map1", mdbx::key_mode::usual, mdbx::value_mode::single);
  auto map2 = txn.create_map("map2", mdbx::key_mode::usual, mdbx::value_mode::single);
  auto map3 = txn.create_map("map3", mdbx::key_mode::usual, mdbx::value_mode::multi_ordinal);
  auto map4 = txn.create_map("map4", mdbx::key_mode::usual, mdbx::value_mode::multi_ordinal);
  txn.commit();

  env.set_extra_option(mdbx::env::extra_runtime_option::split_reserve, 4242);

  bool ok = true;
  txn = env.start_write();
  unsigned prev_height = 0;
  for (uint64_t order = INT16_MAX; order > 0; --order) {
    char buf[32];
    size_t kl = snprintf(buf, sizeof(buf), "%04x", unsigned(order));
    const auto kv = mdbx::default_buffer_pair(mdbx::slice(buf, kl), mdbx::slice(""));
    trace(kv);
    txn.insert(map1, kv);
    const auto stat = txn.get_map_stat(map1);
    if (prev_height != stat.ms_depth) {
      printf("tree-height %u -> %u, %zu items\n\n", prev_height, stat.ms_depth, (size_t)stat.ms_entries);
      prev_height = stat.ms_depth;
      fflush(nullptr);
    }
    if (stat.ms_depth > 3)
      break;
  }
  txn.commit();

  txn = env.start_write();
  prev_height = 0;
  for (uint64_t order = 0; order < INT16_MAX; ++order) {
    char buf[32];
    size_t kl = snprintf(buf, sizeof(buf), "%04x", unsigned(order));
    const auto kv = mdbx::default_buffer_pair(mdbx::slice(buf, kl), mdbx::slice(""));
    trace(kv);
    txn.insert(map2, kv);
    const auto stat = txn.get_map_stat(map2);
    if (prev_height != stat.ms_depth) {
      printf("tree-height %u -> %u, %zu items\n\n", prev_height, stat.ms_depth, (size_t)stat.ms_entries);
      prev_height = stat.ms_depth;
      fflush(nullptr);
    }
    if (stat.ms_depth > 3)
      break;
  }
  txn.commit();

  txn = env.start_write();
  prev_height = 0;
  for (uint64_t order = 0; order < INT16_MAX; ++order) {
    const auto kv = mdbx::default_buffer_pair(mdbx::slice("key"), mdbx::slice::wrap(order));
    trace(kv);
    txn.upsert(map3, kv);
    const auto stat = txn.get_map_stat(map3);
    if (prev_height != stat.ms_depth) {
      printf("tree-height %u -> %u, %zu items\n\n", prev_height, stat.ms_depth, (size_t)stat.ms_entries);
      prev_height = stat.ms_depth;
      fflush(nullptr);
    }
    if (stat.ms_depth > 3)
      break;
  }
  txn.commit();

  txn = env.start_write();
  prev_height = 0;
  for (uint64_t order = INT16_MAX; order > 0; --order) {
    const auto kv = mdbx::default_buffer_pair(mdbx::slice("key"), mdbx::slice::wrap(order));
    trace(kv);
    txn.upsert(map4, kv);
    const auto stat = txn.get_map_stat(map4);
    if (prev_height != stat.ms_depth) {
      printf("tree-height %u -> %u, %zu items\n\n", prev_height, stat.ms_depth, (size_t)stat.ms_entries);
      prev_height = stat.ms_depth;
      fflush(nullptr);
    }
    if (stat.ms_depth > 3)
      break;
  }
  txn.commit();

  if (ok) {
    std::cout << "OK\n";
    return EXIT_SUCCESS;
  } else {
    std::cerr << "FAIL\n";
    return EXIT_FAILURE;
  }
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

TEST(reverse_insertions, all) {
  const env_files_guard guard({"test-revins"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx_setup_debug_nofmt(MDBX_LOG_NOTICE, MDBX_DBG_ASSERT, logger_nofmt, log_buffer, sizeof(log_buffer));
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}

} // namespace
