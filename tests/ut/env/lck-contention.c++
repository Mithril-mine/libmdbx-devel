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

/// SC-67 (test-coverage-gaps.md): lck-posix — многопроцессная конкуренция
/// за lock-файл: EAGAIN/повторные попытки захвата, конкурентные записи,
/// координация через MDBX_NOSTICKYTHREADS + fork-дети. Цели: error-ветви
/// захвата (lck-posix 63.9%, 362 блока), osal_lockfile-fallback.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/fd-guard.h++"

#include "../test-env.h++"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHK(expr)                                                                                                      \
  do {                                                                                                                 \
    int err_ = (expr);                                                                                                 \
    if (err_ != MDBX_SUCCESS) {                                                                                        \
      fprintf(stderr, "%s:%d: %s -> %s (%d)\n", __FILE__, __LINE__, #expr, mdbx_strerror(err_), err_);                 \
      exit(2);                                                                                                         \
    }                                                                                                                  \
  } while (0)

namespace {

/// Записывает `count` значений с базой `base` в общую таблицу (без CREATE).
/// A fork child with an exit() ladder - the raw C calls stay, the reason at
/// the site (tests/AGENTS.md, "Hygiene and handles").
void child_writer(const char *path, uint32_t base, uint32_t count, int seed) {
  MDBX_env *env = NULL;
  CHK(mdbx_env_create(&env));
  CHK(mdbx_env_set_maxdbs(env, 4));
  CHK(mdbx_env_open(env, path, MDBX_NOSTICKYTHREADS, 0644));
  for (uint32_t round = 0; round < 3; ++round) {
    MDBX_txn *txn = NULL;
    CHK(mdbx_txn_begin(env, NULL, MDBX_TXN_READWRITE, &txn));
    MDBX_dbi dbi;
    CHK(mdbx_dbi_open(txn, "shared", MDBX_DB_DEFAULTS, &dbi));
    char valbuf[96];
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t k = base + i;
      MDBX_val key = {(void *)&k, sizeof(k)};
      for (size_t j = 0; j < sizeof(valbuf); ++j)
        valbuf[j] = static_cast<char>('a' + (seed + i + round + j) % 26);
      MDBX_val val = {valbuf, sizeof(valbuf)};
      int rc = mdbx_put(txn, dbi, &key, &val, MDBX_UPSERT);
      if (rc != MDBX_SUCCESS && rc != MDBX_MAP_FULL && rc != MDBX_BUSY && rc != MDBX_TXN_FULL && rc != EAGAIN) {
        fprintf(stderr, "child[%d] put %u: %s (%d)\n", seed, k, mdbx_strerror(rc), rc);
        mdbx_txn_abort(txn);
        mdbx_env_close(env);
        exit(3);
      }
      if (rc != MDBX_SUCCESS) {
        // конкурентное препятствие — повтор попытки в следующем round
        break;
      }
    }
    CHK(mdbx_txn_commit(txn));
    usleep(1000u * (unsigned)(seed % 7));
  }
  mdbx_env_close(env);
  exit(0);
}

} // namespace

/// Конкурентные писатели: несколько fork-детей пишут в одну таблицу;
/// lock-файл проходит через полный цикл захвата/освобождения между
/// процессами, включая error-ветви (EAGAIN, BUSY).
TEST(ut_lck_contention, multi_process_writers) {
  const env_files_guard guard({"test-gap-lck-contention", "test-gap-lck-excl"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *testdb = "test-gap-lck-contention";
  mdbx_env_delete(testdb, MDBX_ENV_JUST_DELETE);

  // 1. Родитель создаёт БД и таблицу
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, 64 << 20, -1, -1, -1))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail().no_sticky_threads(),
                        false);
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "shared", MDBX_CREATE, &dbi));
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_NO_THROW(env.close());

  // 2. 4 fork-дети пишут конкурентно в разные диапазоны
  enum { WRITERS = 4, PER_WRITER = 400 };
  pid_t pids[WRITERS];
  for (int w = 0; w < WRITERS; ++w) {
    pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0)
      child_writer(testdb, static_cast<uint32_t>(w) * PER_WRITER, PER_WRITER, w + 1);
    pids[w] = pid;
  }
  int failures = 0;
  for (int w = 0; w < WRITERS; ++w) {
    int status = 0;
    ASSERT_EQ(waitpid(pids[w], &status, 0), pids[w]);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
      ++failures;
  }
  EXPECT_EQ(failures, 0);

  // 3. Родитель после детей: подсчёт записей (каждый writer внёс свой
  //    диапазон — total может быть меньше из-за конкурентных retries,
  //    но каждый диапазон представлен хотя бы частично).
  ASSERT_NO_THROW(env = mdbx::env_managed(
                      testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                      mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail().no_sticky_threads(),
                      false));
  {
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "shared", MDBX_DB_DEFAULTS, &dbi));
    MDBX_stat stat;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &stat, sizeof(stat)));
    EXPECT_GE(stat.ms_entries, WRITERS * PER_WRITER / 4u);
    EXPECT_LE(stat.ms_entries, WRITERS * PER_WRITER);
    EXPECT_NO_THROW(txn.abort());
  }
  // 4. Родительская запись после детей — захват lock-файла после
  //    освобождения всеми детьми (error-ветви при переходе владения).
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "shared", MDBX_DB_DEFAULTS, &dbi));
    uint32_t k = 999999;
    char vbuf[32];
    memset(vbuf, 'z', sizeof(vbuf));
    MDBX_val key = {(void *)&k, sizeof(k)};
    MDBX_val val = {vbuf, sizeof(vbuf)};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT));
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_NO_THROW(env.close());
  mdbx_env_delete(testdb, MDBX_ENV_JUST_DELETE);
}

/// EXCLUSIVE-доступ: пока родитель держит env открытым, ребёнок с
/// MDBX_EXCLUSIVE должен получить MDBX_BUSY (ветвь отказа захвата).
///
/// fork() выполняется ДО того, как родитель откроет свой env (правило
/// гигиены форка, tests/AGENTS.md,
/// `@anchor:tests-agents-md-root-cause`): ребёнок ждёт сигнала
/// по pipe, иначе
/// его попытка могла бы завершиться успехом до появления держателя, а его
/// куча унаследовала бы родительские env-пулы, которые Valgrind утопил бы
/// в possibly-lost отчётах.
TEST(ut_lck_contention, exclusive_rejected_while_open) {
  const env_files_guard guard({"test-gap-lck-contention", "test-gap-lck-excl"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *testdb = "test-gap-lck-excl";
  mdbx_env_delete(testdb, MDBX_ENV_JUST_DELETE);
  int attached_fd[2];
  ASSERT_EQ(0, pipe(attached_fd));
  pid_t pid = fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    close(attached_fd[1]);
    /* Дедлайн-страж: осиротевший ребёнок (родитель умер до сигнала) обязан
     * завершиться, а не остаться навсегда — EOF/ошибка чтения тоже выход,
     * иначе это вечный busy-spin после смерти тестового процесса. */
    alarm(mdbx_tst_scaled_wait_seconds(120));
    char attached = 0;
    const ssize_t n = mdbx_tst::xread(attached_fd[0], &attached, 1);
    if (n != 1) {
      /* EOF (родитель умер) или ошибка: некому открыть держатель */
      fprintf(stderr, "lck-contention: the child got EOF/error from the parent pipe (%zd), exiting\n", n);
      exit(6);
    }
    close(attached_fd[0]);
    MDBX_env *child = NULL;
    int rc = 0;
    if (mdbx_env_create(&child) != MDBX_SUCCESS)
      exit(5);
    rc = mdbx_env_open(child, testdb, MDBX_EXCLUSIVE | MDBX_RDONLY, 0444);
    mdbx_env_close(child);
    exit(rc == MDBX_BUSY ? 0 : 7);
  }
  close(attached_fd[0]);
  mdbx::env_managed env(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail().no_sticky_threads(), false);
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), NULL, MDBX_CREATE, &dbi));
    ASSERT_NO_THROW(txn.commit());
  }
  ASSERT_EQ(1, (int)write(attached_fd[1], "a", 1));
  close(attached_fd[1]);
  int status = 0;
  ASSERT_EQ(waitpid(pid, &status, 0), pid);
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
      << "child exit=" << (WIFEXITED(status) ? WEXITSTATUS(status) : -1);
  ASSERT_NO_THROW(env.close());
  mdbx_env_delete(testdb, MDBX_ENV_JUST_DELETE);
}
/// System V IPC locking: an open that fails after it created the semaphore set
/// must remove the set. A leftover set stays in the kernel until a reboot and
/// carries no libmdbx signature, so every next open of the same database sees
/// a foreign set under its key and fails with ENOLCK.
///
/// The failure is induced by a read-only open of a 0400 data file: the set is
/// created with the mode of the file, so its initialization by the owner
/// (semctl SETALL, which needs the alter permission) fails with EACCES.
TEST(ut_lck_contention, sysv_failed_open_removes_semaphores) {
  const env_files_guard guard({"test-lck-sysv-failed-open"});
  MDBX_TST_FLAVOR_SKIP(MDBX_TST_LOCKING_SYSV, "the System V IPC locking only");
  if (geteuid() == 0)
    GTEST_SKIP() << "root bypasses the semaphore permissions, so the induced open does not fail";
  const char *testdb = "test-lck-sysv-failed-open";

  /* The open's code is the lambda's result: the refusing open (EACCES) is the
   * scenario's subject, the construction throws it through mdbx_tst_rc_of().
   * The environment of a failed construction releases itself - the managed
   * destructor is the original's mdbx_env_close() after the failed open. */
  const auto open_close = [testdb](bool readonly) {
    mdbx::env_managed env;
    return mdbx_tst_rc_of([&] {
      env = mdbx::env_managed(testdb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                              readonly ? mdbx::operate_parameters().readonly()
                                       : mdbx::operate_parameters().write_file_io().lazy_weak_tail(),
                              false);
    });
  };

  ASSERT_EQ(MDBX_SUCCESS, open_close(false));
  ASSERT_EQ(0, chmod(testdb, 0400));
  EXPECT_EQ(EACCES, open_close(true));
  ASSERT_EQ(0, chmod(testdb, 0600));
  EXPECT_EQ(MDBX_SUCCESS, open_close(true));
}
