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

#include <iostream>

namespace {

mdbx::path db_filename = "test-dbi";

bool case1() {
  mdbx::env::remove(db_filename);

  mdbx::env::operate_parameters operateParameters(100, 10, mdbx::env::mode::nested_transactions,
                                                  mdbx::env::durability::lazy_weak_tail);
  mdbx::env_managed::create_parameters createParameters;
  {
    mdbx::env_managed env(db_filename, createParameters, operateParameters);
    mdbx::txn_managed txn = env.start_write();
    /* mdbx::map_handle dbi = */ txn.create_map("fap1", mdbx::key_mode::reverse, mdbx::value_mode::single);
    txn.commit();
  }

  mdbx::env_managed env(db_filename, createParameters, operateParameters);
  {
    // проверяем доступность в родительской транзакции хендла открытого в дочерней транзакции после коммита
    mdbx::txn_managed txn = env.start_write();
    mdbx::txn_managed nested = txn.start_nested();
    mdbx::map_handle dbi = nested.open_map_accede("fap1");
    nested.commit();
    MDBX_MAYBE_UNUSED auto stat = txn.get_map_stat(dbi);
    txn.commit();
    env.close_map(dbi);
  }

  {
    // проверяем НЕ доступность в родительской транзакции хендла открытого в дочерней транзакции после прерывания
    mdbx::txn_managed txn = env.start_write();
    mdbx::txn_managed nested = txn.start_nested();
    mdbx::map_handle dbi = nested.open_map_accede("fap1");
    nested.abort();
    MDBX_stat stat;
    int err = mdbx_dbi_stat(txn, dbi, &stat, sizeof(stat));
    if (err != MDBX_BAD_DBI) {
      std::cerr << "Unexpected err " << err << " (wanna MDBX_BAD_DBI/-30780)\n";
      return false;
    }
    txn.commit();
  }

  {
    // снова проверяем что таблица открывается и хендл доступень в родительской транзакции,
    // после коммита открывшей его дочерней
    mdbx::txn_managed txn = env.start_write();
    mdbx::txn_managed nested = txn.start_nested();
    mdbx::map_handle dbi = nested.open_map_accede("fap1");
    nested.commit();
    MDBX_MAYBE_UNUSED auto stat = txn.get_map_stat(dbi);
    txn.commit();
    env.close_map(dbi);
  }

  return true;
}

bool case2() {
  bool ok = true;
  mdbx::env_managed::create_parameters createParameters;
  mdbx::env::remove(db_filename);
  {
    mdbx::env::operate_parameters operateParameters(0, 10, mdbx::env::mode::nested_transactions,
                                                    mdbx::env::durability::lazy_weak_tail);
    mdbx::env_managed env(db_filename, createParameters, operateParameters);
    {
      mdbx::txn_managed txn = env.start_write();
      MDBX_dbi dbi = 0;
      int err = mdbx_dbi_open(txn, "test", MDBX_CREATE, &dbi);
      if (err != MDBX_DBS_FULL) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_DBS_FULL/-30791)\n";
        ok = false;
      }
    }
    {
      mdbx::txn_managed txn = env.start_write();
      MDBX_dbi dbi = 0;
      int err = mdbx_dbi_open(txn, "test", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi);
      if (err != MDBX_DBS_FULL) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_DBS_FULL/-30791)\n";
        ok = false;
      }
    }
  }

  {
    mdbx::env::operate_parameters operateParameters(1, 10, mdbx::env::mode::nested_transactions,
                                                    mdbx::env::durability::lazy_weak_tail);
    mdbx::env_managed env(db_filename, createParameters, operateParameters);
    {
      mdbx::txn_managed txn = env.start_write();
      mdbx::map_handle dbi = txn.create_map("dup", mdbx::key_mode::ordinal, mdbx::value_mode::multi_ordinal);
      txn.commit();
      env.close_map(dbi);
    }
    {
      mdbx::txn_managed txn = env.start_write();
      mdbx::map_handle dbi = txn.create_map("uni", mdbx::key_mode::reverse, mdbx::value_mode::single);
      txn.commit();
      env.close_map(dbi);
    }
  }

  {
    mdbx::env::operate_parameters operateParameters(0, 10, mdbx::env::mode::nested_transactions,
                                                    mdbx::env::durability::lazy_weak_tail);
    mdbx::env_managed env(db_filename, createParameters, operateParameters);
    {
      mdbx::txn_managed txn = env.start_read();
      MDBX_dbi dbi = 0;
      int err = mdbx_dbi_open(txn, "uni", MDBX_DB_ACCEDE, &dbi);
      if (err != MDBX_DBS_FULL) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_DBS_FULL/-30791)\n";
        ok = false;
      }
      if (dbi)
        env.close_map(dbi);
    }

    {
      mdbx::txn_managed txn = env.start_read();
      MDBX_dbi dbi = 0;
      int err = mdbx_dbi_open(txn, "dup", MDBX_DB_ACCEDE, &dbi);
      if (err != MDBX_DBS_FULL) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_DBS_FULL/-30791)\n";
        ok = false;
      }
      if (dbi)
        env.close_map(dbi);
    }
  }

  {
    {
      mdbx::env::operate_parameters operateParameters(1, 10, mdbx::env::mode::nested_transactions,
                                                      mdbx::env::durability::lazy_weak_tail);
      mdbx::env_managed env(db_filename, createParameters, operateParameters);
      {
        mdbx::txn_managed txn = env.start_read();
        MDBX_dbi dbi = 0;
        int err = mdbx_dbi_open(txn, "uni", MDBX_DB_ACCEDE, &dbi);
        if (err != MDBX_SUCCESS) {
          std::cerr << "Unexpected err " << err << "\n";
          ok = false;
        }
        if (dbi)
          env.close_map(dbi);
      }
      {
        mdbx::txn_managed txn = env.start_read();
        MDBX_dbi dbi = 0;
        int err = mdbx_dbi_open(txn, "dup", MDBX_DB_ACCEDE, &dbi);
        if (err != MDBX_SUCCESS) {
          std::cerr << "Unexpected err " << err << "\n";
          ok = false;
        }
        if (dbi)
          env.close_map(dbi);
      }
    }
  }

  return ok;
}

bool case3() {
  bool ok = true;
  mdbx::env_managed::create_parameters createParameters;
  mdbx::env::remove(db_filename);
  {
    mdbx::env::operate_parameters operateParameters(1, 10, mdbx::env::mode::nested_transactions,
                                                    mdbx::env::durability::lazy_weak_tail);
    mdbx::env_managed env(db_filename, createParameters, operateParameters);
    {
      mdbx::txn_managed txn = env.start_write();
      MDBX_dbi notexists_dbi = 0;
      int err = mdbx_dbi_open(txn, "test", MDBX_DB_DEFAULTS, &notexists_dbi);
      if (err != MDBX_NOTFOUND) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_NOTFOUND/-30798)\n";
        ok = false;
      }
      mdbx::map_handle dbi = txn.create_map("test", mdbx::key_mode::ordinal, mdbx::value_mode::single);
      dbi = txn.open_map("test", mdbx::key_mode::ordinal, mdbx::value_mode::single);
      err = mdbx_dbi_close(env, dbi);
      if (err != MDBX_DANGLING_DBI) {
        std::cerr << "Unexpected err " << err << " (wanna MDBX_DANGLING_DBI/-30412)\n";
        ok = false;
      }
      txn.commit();
      env.close_map(dbi);
    }
  }
  return ok;
}

int doit() {

  bool ok = true;
  ok = case1() && ok;
  ok = case2() && ok;
  ok = case3() && ok;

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

TEST(ut_dbi, all) {
  const env_files_guard guard({"test-dbi"});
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
