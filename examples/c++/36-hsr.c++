// EN: HSR: Handle-Slow-Readers callback
// EN: Textbook section: Volume V, chapter 29, "HSR", §29.3 "Implementations", §29.4 "HSR+SAFE_NOSYNC".
// EN: What it demonstrates: registering the HSR callback (mdbx_env_set_hsr) — when
// EN:   the database overflows due to a "slow" reader, the callback is invoked with
// EN:   information about the reader; here the callback asks the reader to release its snapshot,
// EN:   after which the writer continues.
// EN: Build: g++ -std=c++17 -I<libmdbx-include> -I../common 36-hsr.c++ -lmdbx -pthread
// EN: Run: ./36-hsr
// EN: Expected output:
// RU: HSR: колбэк Handle-Slow-Readers
// RU: Раздел учебника: Том V, глава 29, «HSR», §29.3 «Реализации», §29.4 «HSR+SAFE_NOSYNC».
// RU: Что демонстрирует: регистрацию HSR-колбэка (mdbx_env_set_hsr) — при
// RU:   переполнении БД из-за «медленного» читателя колбэк вызывается с
// RU:   информацией о читателе; здесь колбэк просит читателя освободить снапшот,
// RU:   после чего писатель продолжает работу.
// RU: Сборка: g++ -std=c++17 -I<libmdbx-include> -I../common 36-hsr.c++ -lmdbx -pthread
// RU: Запуск: ./36-hsr
// RU: Ожидаемый вывод:
//   hsr invoked: reader pid=<P> tid=<T> snapshot=<N> lag=<L> space=<S> retry=0
//   the writer has made <C> commits
//   ok: HSR callback handled slow reader
// EN: On failure — message to stderr and exit 1.
// RU: При сбое — сообщение в stderr и exit 1.
//
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <iostream>
#include <string>
#include <thread>

#include "common.h++"
#include <mdbx.h++>

namespace {
std::atomic<bool> hsr_release_reader{false};
std::atomic<bool> reader_released{false};
std::atomic<bool> hsr_called{false};
std::atomic<bool> stop_reader{false};

// EN: The callback is invoked when the database hits its limit because of readers
// EN: holding old snapshots. Here: we report the event, ask the reader to
// EN: release its snapshot and wait for it, then return MDBX_SUCCESS, i.e. zero:
// EN: the library looks at the readers once again, and the writer continues.
// RU: Колбэк вызывается, когда БД «упирается» в предел из-за читателей,
// RU: удерживающих старые снапшоты. Здесь: сообщаем о событии, просим читателя
// RU: освободить снапшот и ждём его, после чего возвращаем MDBX_SUCCESS, то есть
// RU: ноль: библиотека проверит читателей ещё раз, и писатель продолжит.
int hsr_callback(const MDBX_env *, const MDBX_txn *, mdbx_pid_t pid, mdbx_tid_t tid, uint64_t laggard, unsigned gap,
                 size_t space, int retry) noexcept {
  // EN: By a negative number the library tells that the waiting is over.
  // RU: Отрицательным номером библиотека сообщает, что ожидание закончено.
  if (retry < 0)
    return MDBX_SUCCESS;
  std::cout << "hsr invoked: reader pid=" << pid << " tid=" << tid << " snapshot=" << laggard << " lag=" << gap
            << " space=" << space << " retry=" << retry << "\n";
  hsr_called = true;
  hsr_release_reader = true;
  while (!reader_released.load())
    // EN: wait for the actual release
    // RU: дождаться фактического освобождения
    std::this_thread::yield();
  return MDBX_SUCCESS;
}
} // namespace

int main() {
  try {
    const std::string path = std::string(example::tmpdir()) + "/mdbx-36-hsr.mdbx";
    mdbx::env::remove(path);

    // EN: Compact geometry + SAFE_NOSYNC (the variant from §29.4).
    // RU: Компактная геометрия + SAFE_NOSYNC (вариант из §29.4).
    mdbx::env::geometry geo;
    geo.size_lower = geo.size_now = geo.size_upper = 1024 * 1024;
    mdbx::env_managed env(path, mdbx::env_managed::create_parameters().set_geometry(geo),
                          mdbx::env::operate_parameters().lazy_weak_tail());

    env.set_HandleSlowReaders(hsr_callback);

    // EN: Initial fill: the records which the writer will update.
    // RU: Начальное наполнение: записи, которые писатель будет обновлять.
    {
      auto txn = env.start_write();
      auto table = txn.open_map(nullptr);
      for (int i = 0; i < 200; ++i)
        txn.insert(table, mdbx::slice("k" + std::to_string(i)), mdbx::slice("v"));
      txn.commit();
    }

    // EN: A long-lived reader: a snapshot from the point after the initial fill.
    // RU: Долгоживущий читатель: снапшот с момента после начального наполнения.
    std::atomic<bool> reader_ready{false};
    std::thread holder([&] {
      auto rtxn = env.start_read();
      auto table = rtxn.open_map(nullptr);
      (void)rtxn.get(table, mdbx::slice("k0"));
      reader_ready = true;
      while (!hsr_release_reader.load() && !stop_reader.load())
        std::this_thread::yield();
      rtxn.abort();
      reader_released = true;
    });
    while (!reader_ready.load())
      std::this_thread::yield();

    // EN: The writer updates the records again and again. Each commit leaves the
    // EN: old versions of the pages, which cannot be reused while the reader holds
    // EN: its snapshot. When the free pages run out, HSR triggers, and all the
    // EN: writer notices is a delay.
    // RU: Писатель снова и снова обновляет записи. Каждый коммит оставляет старые
    // RU: версии страниц, и пока читатель держит свой снапшот, переиспользовать их
    // RU: нельзя. Когда свободные страницы кончаются, срабатывает HSR, а писатель
    // RU: замечает только задержку.
    int commits = 0;
    while (!hsr_called.load() && commits < 10000) {
      auto txn = env.start_write();
      auto table = txn.open_map(nullptr);
      txn.upsert(table, mdbx::slice("k" + std::to_string(commits % 200)), mdbx::slice("v" + std::to_string(commits)));
      txn.commit();
      ++commits;
    }
    stop_reader = true;
    holder.join();

    if (!hsr_called.load()) {
      std::cerr << "FAIL: the HSR callback was not invoked\n";
      return EXIT_FAILURE;
    }
    std::cout << "the writer has made " << commits << " commits\n";
    std::cout << "ok: HSR callback handled slow reader\n";
    return EXIT_SUCCESS;
  } catch (const std::exception &ex) {
    std::cerr << "error: " << ex.what() << "\n";
    return EXIT_FAILURE;
  }
}