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
/// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/325
///
/// mvcc_snapshot_oldest_rw() rescanned the whole reader table until one full
/// pass completed with no reader starting or ending a transaction. Under
/// heavy reader churn every pass was invalidated, so the writer retried
/// unboundedly: the oldest-reader scan took milliseconds per call (up to
/// tens of milliseconds) and writer throughput collapsed.
///
/// Now the hot path (txn_gc_detent()) bounds the scan: after a few unstable
/// passes it returns the previous oldest (a safe lower bound, only not the
/// newest one), leaves the cache and the refresh flag untouched, and the
/// next call scans again. The exact-scan callers (kick-laggards, gc-info,
/// the forced rescan before the file grows) are unchanged.
///
/// The invariant is asserted only after the churn is observed to run: until a
/// reader registers its slot txn_info() skips the oldest scan at all
/// (rdt_count == 0), the watch site stays silent, and a fixed startup sleep
/// turned a slow loaded runner into a false "the scan must run at least one
/// pass" failure. The startup wait scales with the test-timeout scale.
///
/// Requires a probes-enabled build: the test counts the scan passes of a
/// single call via the mvcc_oldest_scan_pass watch site, asserting that
/// every measured call performs at least one pass and no more than the
/// bound of the fix — a reader event of the test's own makes the scan
/// deterministic.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

#include "../../support/env-guard.h++"
#include "../../support/thread-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

namespace {

/* читает из reply "query" число срабатываний WATCH с последнего reset
 * (hits - они равны числу проходов этого вызова) и последнее записанное
 * значение WATCH (value - порядковый номер последнего исполненного
 * прохода; reset его не очищает) */
struct probe_passes {
  int hits;
  int value;
};

probe_passes probe_parse(const char *reply) {
  const char *line = std::strstr(reply, "site mvcc_oldest_scan_pass ");
  if (!line)
    return {-1, -1};
  /* site <name> <kind> <armed> <seen> <hits> <suppressed> <value> <file:line> */
  int fields[6] = {0, 0, 0, 0, 0, 0};
  const char *p = line + strlen("site mvcc_oldest_scan_pass ");
  for (int i = 0; i < 6; ++i) {
    char *end = nullptr;
    fields[i] = (int)std::strtol(p, &end, 10);
    if (end == p)
      return {-1, -1};
    p = end;
  }
  return {fields[3], fields[5]};
}

TEST(oldest_reader_scan_gh0325, oldest_reader_scan_is_bounded_under_reader_churn) {
  MDBX_TST_TIMEOUT_SKIP();
  const std::string db = "issue0325.mdbx";
  const env_files_guard guard({db.c_str()});
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_readers(64).write_file_io().lazy_weak_tail(), false);

  MDBX_dbi dbi = 0;
  {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);
    ASSERT_NO_THROW(txn.commit());
  }

  /* the churn: threads restarting a read transaction in a tight loop. The
   * reset/renew loop checks the codes to bail out, so it stays on the C API
   * of the shared environment's handle (a thread lambda must not throw). */
  constexpr int churn_threads = 3;
  std::atomic<bool> stop{false};
  std::atomic<int> churn_ops{0};   /* completed reset+renew cycles, all threads in total */
  std::atomic<int> churn_begun{0}; /* threads whose read transaction began */
  std::atomic<int> churn_rc{0};    /* a failing begin/reset/renew code, the last observation, 0 = none */
  auto churner = [&]() {
    MDBX_txn *txn = nullptr;
    int rc = mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn);
    if (rc != MDBX_SUCCESS) {
      churn_rc.store(rc, std::memory_order_relaxed);
      return;
    }
    churn_begun.fetch_add(1, std::memory_order_relaxed);
    while (!stop.load(std::memory_order_relaxed)) {
      rc = mdbx_txn_reset(txn);
      if (rc == MDBX_SUCCESS)
        rc = mdbx_txn_renew(txn);
      if (rc != MDBX_SUCCESS) {
        churn_rc.store(rc, std::memory_order_relaxed);
        break;
      }
      churn_ops.fetch_add(1, std::memory_order_relaxed);
    }
    mdbx_txn_abort(txn);
  };
  std::thread threads[churn_threads];
  /* страж объявлен до создания потоков: бросок создания (EAGAIN на
   * перегруженном раннере) раскручивается через него, и joinable-потоки
   * не остаются позади - их деструктор зовёт std::terminate и превращает
   * аккуратный отказ gtest в крах процесса. */
  mdbx_tst::thread_releaser releaser(threads, stop);
  for (int i = 0; i < churn_threads; ++i)
    threads[i] = std::thread(churner);

  /* ждём фактического запуска churn, а не истечения фиксированной паузы: пока
   * ни один читатель не зарегистрировал слот, txn_info() вовсе пропускает
   * скан oldest (rdt_count == 0), watch-сайт молчит и проверка ниже
   * вырождалась в ложный отказ "the scan must run at least one pass" на
   * загруженном раннере, где старт потоков превышает фиксированную паузу -
   * воспроизведено на самой клетке win-cxx-v143-win2022-arm64. Порог ops —
   * churn_threads циклов в сумме (нижняя граница «churn крутит»), не «по
   * циклу на поток». Счётчики несут только свои значения, без публикации
   * данных, - поэтому relaxed, порядок финальному чтению даёт join. Провал
   * begin/reset/renew фиксируется в churn_rc и завершает ожидание сразу. */
  const auto churn_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(mdbx_tst_scaled_wait_seconds(10));
  while (churn_rc.load(std::memory_order_relaxed) == 0 &&
         (churn_begun.load(std::memory_order_relaxed) < churn_threads ||
          churn_ops.load(std::memory_order_relaxed) < churn_threads)) {
    ASSERT_LT(std::chrono::steady_clock::now(), churn_deadline)
        << "the churn has not started within the deadline: begun " << churn_begun.load() << " of " << churn_threads
        << ", ops " << churn_ops.load() << ", begin/reset/renew rc " << churn_rc.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_EQ(churn_rc.load(), 0) << "a churner's begin/reset/renew failed: rc " << churn_rc.load();

  /* прогрев: несколько циклов writer'а устанавливают cached_oldest */
  for (int i = 0; i < 16; ++i) {
    mdbx::txn_managed txn = env.start_write();
    MDBX_txn_info info;
    memset(&info, 0, sizeof(info));
    ASSERT_EQ(mdbx_txn_info(txn.handle(), &info, true), MDBX_SUCCESS);
    ASSERT_NO_THROW(txn.commit());
  }

  /* инвариант: один вызов txn_info() при активном churn делает не более
   * четырёх проходов по таблице читателей */
  char reply[512];
  for (int i = 0; i < 16; ++i) {
    /* A reader event of the test's own: the scan runs only when the table
     * changed since the previous pass, and the churners need not act
     * between two calls. */
    {
      const mdbx::txn_managed reader = env.start_read();
    }
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(0, mdbx_probe_ctl("reset mvcc_oldest_scan_pass", reply, sizeof reply));
    MDBX_txn_info info;
    memset(&info, 0, sizeof(info));
    ASSERT_EQ(mdbx_txn_info(txn.handle(), &info, true), MDBX_SUCCESS);
    ASSERT_EQ(0, mdbx_probe_ctl("query mvcc_oldest_scan_pass", reply, sizeof reply));
    const probe_passes passes = probe_parse(reply);
    /* С событием читателя выше скан этого вызова исполняется детерминированно:
     * hits - число его проходов, value - порядковый номер последнего. Верхний
     * борт - граница исправления; голодание churn-потоков меняет лишь число
     * проходов внутри борта, но не сам факт скана. */
    ASSERT_GE(passes.hits, 1) << "the scan must run at least one pass in this call"
                              << ", churn_rc " << churn_rc.load();
    ASSERT_LE(passes.hits, 4) << "the scan must bail out after a few unstable passes, reply: " << reply;
    ASSERT_EQ(passes.value, passes.hits) << "the recorded ordinal must match this call's pass count";
    /* отставание читателей не больше номера транзакции: самый старый снимок
     * не новее писателя, разность не могла переполниться */
    ASSERT_LE(info.txn_reader_lag, info.txn_id);
    ASSERT_NO_THROW(txn.commit());
  }

  /* churn довёл цикл до конца: код ошибки хранится, пока его не перезапишет
   * следующая попытка. Требовать роста ops за окно измеряемого цикла нельзя —
   * планировщик может не дать churn-потокам ни такта за миллисекундное окно
   * цикла (наблюдалось на CI-клетках gcc/ubsan), и такая проверка сама стала
   * бы гонкой. Явный release_and_join() делает показание churn_rc
   * окончательным к моменту проверки; деструктор стража остаётся страховкой
   * abort-путей. */
  releaser.release_and_join();
  EXPECT_EQ(churn_rc.load(), 0) << "a churner's begin/reset/renew failed";
}

} /* namespace */
