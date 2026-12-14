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
#include "../../../support/env-guard.h++"
#include "../../probe-ctl.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../test-env.h++"
#include "common.h++"

#include <cstdlib>
#include <iostream>

inline void logger_nofmt(MDBX_log_level_t loglevel, const char *function, int line, const char *msg,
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

static char log_buffer[1024];

int doit() {
#if 1
  std::random_device random;
  std::seed_seq seed({random(), random(), random(), random(), random()});
#else
  std::seed_seq seed({42});
#endif

  std::cout << "seed ";
  seed.param(std::ostream_iterator<size_t>(std::cout, ", "));
  std::cout << std::endl;
  prng rnd(seed);

  const char *db_name = mdbx_tst_getenv("MDBX_GET_CACHED_DBNAME");
  mdbx::path db_filename = db_name && *db_name ? db_name : "test-get-cached";
  mdbx::env::remove(db_filename);

  mdbx::env::operate_options options;
  options.no_sticky_threads = true;
  mdbx::env_managed::create_parameters create_parameters;
  create_parameters.geometry.pagesize = mdbx::env::geometry::minimal_value;
  mdbx::env_managed env(db_filename, create_parameters,
                        mdbx::env::operate_parameters(42, 0, mdbx::env::mode::nested_transactions,
                                                      mdbx::env::durability::whole_fragile,
                                                      mdbx::env::reclaiming_options(), options));
  if (env.get_info().mi_dxb_pagesize != 256)
    unexpected(__LINE__);

  bool ok = true;
  std::cout << ">> trivia " << "SingleThreaded" << std::endl;
  ok = case0_trivia(env, mdbx_cache_get_SingleThreaded) && ok;
  std::cout << ">> trivia " << "cache_get" << std::endl;
  ok = case0_trivia(env, cache_get_multithreaded) && ok;
  std::cout << ">> trivia " << "SingleThreaded_withMutex" << std::endl;
  ok = case0_trivia(env, cache_get_SingleThreaded_withMutex) && ok;

  std::cout << ">> stairway " << "SingleThreaded" << std::endl;
  ok = case1_stairway(env, rnd, mdbx_cache_get_SingleThreaded) && ok;
  std::cout << ">> stairway " << "cache_get" << std::endl;
  ok = case1_stairway(env, rnd, cache_get_multithreaded) && ok;

  std::cout << ">> multithread " << "SingleThreaded_withMutex" << std::endl;
  ok = case2_multithread(env, rnd, cache_get_SingleThreaded_withMutex) && ok;
  std::cout << ">> multithread " << "cache_get" << std::endl;
  ok = case2_multithread(env, rnd, cache_get_multithreaded) && ok;

  std::cout << ">> error-paths " << "SingleThreaded" << std::endl;
  ok = case3_error_paths(env, mdbx_cache_get_SingleThreaded) && ok;
  std::cout << ">> error-paths " << "cache_get" << std::endl;
  ok = case3_error_paths(env, cache_get_multithreaded) && ok;

  if (ok) {
    std::cout << "OK\n";
    return EXIT_SUCCESS;
  } else {
    std::cout << "FAIL!\n";
    return EXIT_FAILURE;
  }
}

/* The same database-name override that doit() uses, for the file cleanup. */
static std::string cached_db_name() {
  const char *name = mdbx_tst_getenv("MDBX_GET_CACHED_DBNAME");
  return (name && *name) ? std::string(name) : std::string("test-get-cached");
}

TEST(get_cached, all) {
  const env_files_guard guard({cached_db_name().c_str()});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  mdbx_setup_debug_nofmt(MDBX_LOG_VERBOSE, MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN | MDBX_DBG_LEGACY_OVERLAP,
                         logger_nofmt, log_buffer, sizeof(log_buffer));
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}
