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

#include "../../support/engine-log-file.h++"
#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include "../../support/timeout-skip.h++"

#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <vector>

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

/* The per-map key count: 512/RELIEF gives 64 keys per map in the CI release
 * cells. Every class of the coverage map is kept (the key/value length
 * classes, the dupset sizes up to 2^10, the multi-page trees, the ordinal
 * maps, multi vs multi_samelength), only the number of same-class repeats
 * shrinks - with it the run time, which on the windows-latest runners was
 * the point of issue 887. */
#define NN (512 / RELIEF_FACTOR)

std::string format_va(const char *fmt, va_list ap) {
  va_list ones;
  va_copy(ones, ap);
#ifdef _MSC_VER
  int needed = _vscprintf(fmt, ap);
#else
  int needed = vsnprintf(nullptr, 0, fmt, ap);
#endif
  assert(needed >= 0);
  std::string result;
  result.reserve(size_t(needed + 1));
  result.resize(size_t(needed), '\0');
  assert(int(result.capacity()) > needed);
  int actual = vsnprintf(const_cast<char *>(result.data()), result.capacity(), fmt, ones);
  assert(actual == needed);
  (void)actual;
  va_end(ones);
  return result;
}

std::string format(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::string result = format_va(fmt, ap);
  va_end(ap);
  return result;
}

struct acase {
  unsigned klen_min, klen_max;
  unsigned vlen_min, vlen_max;
  unsigned dupmax_log2;

  acase(unsigned klen_min, unsigned klen_max, unsigned vlen_min, unsigned vlen_max, unsigned dupmax_log2)
      : klen_min(klen_min), klen_max(klen_max), vlen_min(vlen_min), vlen_max(vlen_max), dupmax_log2(dupmax_log2) {}
};

// std::random_device rd;
std::mt19937_64 rnd;

static unsigned prng_fast(uint32_t &seed) {
  seed = seed * 1103515245 + 12345;
  return seed >> 17;
}

static mdbx::slice mk(mdbx::default_buffer &buf, unsigned min, unsigned max) {
  uint32_t seed = rnd() % (NN + NN);
  unsigned len = (min < max) ? min + prng_fast(seed) % (max - min) : min;
  buf.clear_and_reserve(len);
  for (unsigned i = 0; i < len; ++i)
    buf.append_byte(mdbx::byte(prng_fast(seed)));
  return buf.slice();
}

static mdbx::slice mk_key(mdbx::default_buffer &buf, const acase &thecase) {
  return mk(buf, thecase.klen_min, thecase.klen_max);
}

static mdbx::slice mk_val(mdbx::default_buffer &buf, const acase &thecase) {
  return mk(buf, thecase.vlen_min, thecase.vlen_max);
}

static std::string name(unsigned n) { return format("Commitment_%05u", n); }

static mdbx::map_handle create_and_fill(mdbx::txn &txn, const acase &thecase, const unsigned n) {
  auto map = txn.create_map(name(n),
                            (thecase.klen_min == thecase.klen_max && (thecase.klen_min == 4 || thecase.klen_max == 8))
                                ? mdbx::key_mode::ordinal
                                : mdbx::key_mode::usual,
                            (thecase.vlen_min == thecase.vlen_max) ? mdbx::value_mode::multi_samelength
                                                                   : mdbx::value_mode::multi);

  if (txn.get_map_stat(map).ms_entries < NN) {
    mdbx::default_buffer k, v;
    try {
      for (auto i = 0u; i < NN; i++) {
        mk_key(k, thecase);
        for (auto ii = thecase.dupmax_log2 ? 1u + (rnd() & ((2u << thecase.dupmax_log2) - 1u)) : 1u; ii > 0; --ii) {
          txn.upsert(map, k, mk_val(v, thecase));
          const auto info = txn.get_info();
          if (info.txn_space_limit_hard - info.txn_space_used < 1024 * 1024)
            return map;
        }
      }
    } catch (const mdbx::db_full &) {
      /* nope */
    }
  }
  return map;
}

/* The deliberate eof-zone/boundary probes (issue 691's zones): per testset,
 * the first `probe_budget` refusals of each class are made through the
 * throwing mdbx++ calls, pinning the no_data contract of cursor::move() and
 * cursor::erase() at the dup boundaries and the eof zones; the bulk of the
 * same situations then goes through the C API codes, without the exception
 * machinery - the bulk's throw/catch tax was ~50% of this unit's wall, and
 * the per-throw cost is far larger on the Windows runners. Only MDBX_ENODATA
 * is a refusal there (MDBX_NOTFOUND ends the walk as the suppressed
 * throw_notfound=false did, exactly as in the old all-throwing shape); any
 * other code is an engine error, not a boundary situation, and fails the
 * test immediately with the operation's name and the code.
 *
 * The budget adapts to the testset's size: the CI-debug/memcheck shapes run
 * NN=32 (512/RELIEF at RELIEF=16), where a small testset meets fewer
 * refusals - the counts do not scale linearly with the map size (measured,
 * issue 887: testset #0 yields ~2.2k erase-class refusals at NN=256 but
 * only 59 at NN=32, since the whole erase loop of a small map is a couple
 * of hundred iterations). The budget is the smaller of probe_budget and
 * the half of the testset's initial entries, floored at probe_budget_floor.
 * A class that meets fewer refusals than its budget spends all of them as
 * throwing probes - nothing is left for the bulk and the coverage is
 * complete. doit() accepts both, and requires each class to have met at
 * least probe_class_floor refusals - a class that stopped refusing at the
 * end of the data at all is a lost contract. */
static constexpr unsigned probe_budget = 1000;
static constexpr unsigned probe_budget_floor = 100;
/* The fewest refusals one class meets in the smallest CI shape is 59. */
static constexpr unsigned probe_class_floor = 20;

/* The per-case tally of the dup-boundary/eof-zone refusals (the engine's
 * MDBX_ENODATA refusals, see issue 691's eof zones): reported by one digest
 * line per case instead of a line per hit - a line to the captured stdout
 * costs milliseconds on the windows-latest runners (tests/AGENTS.md,
 * `@anchor:tests-agents-md-hygiene`), and the unit hits the boundaries
 * hundreds of thousands of times per run. */
struct del_stats {
  unsigned multi_refusals = 0;
  unsigned erase_refusals = 0;
  unsigned multi_probes = 0;
  unsigned erase_probes = 0;
  unsigned multi_budget = 0;
  unsigned erase_budget = 0;
};

static void chunched_delete(mdbx::txn &txn, const acase &thecase, const unsigned n, del_stats &stats) {
  mdbx::default_buffer k, v;
  auto map = txn.open_map_accede(name(n));
  const auto entries0 = txn.get_map_stat(map).ms_entries;
  stats.multi_budget = stats.erase_budget = std::min(probe_budget, unsigned(entries0 / 2));
  if (stats.multi_budget < probe_budget_floor)
    stats.multi_budget = stats.erase_budget = probe_budget_floor;
  unsigned multi_probes_left = stats.multi_budget;
  unsigned erase_probes_left = stats.erase_budget;

  {
    auto cursor = txn.open_cursor(map);
    while (true) {
      const auto all = cursor.txn().get_map_stat(cursor.map()).ms_entries;

      if (true == cursor.find_multivalue(mk_key(k, thecase), mk_val(v, thecase), false) || rnd() % 3 == 0 ||
          true == cursor.lower_bound(mk_key(k, thecase), false)) {
        int i = int(rnd() % 7) - 3;
        /* The +/-dup walk: the throwing mdbx++ leg until the probe budget
         * is spent, then the same refusals as the C API codes; a refusal
         * skips the erase-chunk, exactly as the thrown no_data did. */
        bool refused = false;
        if (multi_probes_left) {
          try {
            while (i < 0 && true == cursor.to_current_prev_multi(false))
              ++i;
            while (i > 0 && true == cursor.to_current_next_multi(false))
              --i;
          } catch (const mdbx::no_data &) {
            ++stats.multi_refusals;
            ++stats.multi_probes;
            --multi_probes_left;
            continue;
          }
        } else {
          while (i < 0) {
            const int rc = mdbx_cursor_get(cursor, nullptr, nullptr, MDBX_PREV_DUP);
            if (rc == MDBX_SUCCESS) {
              ++i;
              continue;
            }
            if (rc == MDBX_ENODATA) {
              ++stats.multi_refusals;
              refused = true;
              break;
            }
            if (rc == MDBX_NOTFOUND)
              break;
            fprintf(stderr, "crunched_delete: unexpected %s code %d (%s)\n", "MDBX_PREV_DUP", rc,
                    mdbx::error(MDBX_error_t(rc)).what());
            FAIL() << "unexpected code " << rc << " (" << mdbx::error(MDBX_error_t(rc)).what()
                   << ") from MDBX_PREV_DUP";
            return;
          }
          while (!refused && i > 0) {
            const int rc = mdbx_cursor_get(cursor, nullptr, nullptr, MDBX_NEXT_DUP);
            if (rc == MDBX_SUCCESS) {
              --i;
              continue;
            }
            if (rc == MDBX_ENODATA) {
              ++stats.multi_refusals;
              refused = true;
              break;
            }
            if (rc == MDBX_NOTFOUND)
              break;
            fprintf(stderr, "crunched_delete: unexpected %s code %d (%s)\n", "MDBX_NEXT_DUP", rc,
                    mdbx::error(MDBX_error_t(rc)).what());
            FAIL() << "unexpected code " << rc << " (" << mdbx::error(MDBX_error_t(rc)).what()
                   << ") from MDBX_NEXT_DUP";
            return;
          }
          if (refused)
            continue;
        }
      }

      if (all < 42)
        break;
      auto i = all % 17 + 1;
      if (erase_probes_left) {
        try {
          cursor.erase();
          do {
          } while (cursor.to_next(false) && --i > 0);
        } catch (const mdbx::no_data &) {
          ++stats.erase_refusals;
          ++stats.erase_probes;
          --erase_probes_left;
        }
      } else {
        /* the erase-chunk: the first to_next ran unconditionally in the
         * throwing shape, so it does here */
        const int del_rc = mdbx_cursor_del(cursor, MDBX_CURRENT);
        if (del_rc == MDBX_ENODATA)
          ++stats.erase_refusals;
        else if (del_rc != MDBX_SUCCESS && del_rc != MDBX_NOTFOUND) {
          fprintf(stderr, "crunched_delete: unexpected %s code %d (%s)\n", "MDBX_CURRENT", del_rc,
                  mdbx::error(MDBX_error_t(del_rc)).what());
          FAIL() << "unexpected code " << del_rc << " (" << mdbx::error(MDBX_error_t(del_rc)).what()
                 << ") from MDBX_CURRENT erase";
          return;
        } else
          while (true) {
            const int rc = mdbx_cursor_get(cursor, nullptr, nullptr, MDBX_NEXT);
            if (rc == MDBX_SUCCESS) {
              if (--i <= 0)
                break;
              continue;
            }
            if (rc == MDBX_ENODATA) {
              ++stats.erase_refusals;
              break;
            }
            if (rc == MDBX_NOTFOUND)
              break;
            fprintf(stderr, "crunched_delete: unexpected %s code %d (%s)\n", "MDBX_NEXT", rc,
                    mdbx::error(MDBX_error_t(rc)).what());
            FAIL() << "unexpected code " << rc << " (" << mdbx::error(MDBX_error_t(rc)).what() << ") from MDBX_NEXT";
            return;
          }
      }
    }

    if (cursor.to_first(false))
      do
        cursor.erase();
      while (cursor.to_next(false));
  }

  printf(
      "== crunched_delete case #%u: dup-boundary refusals %u (probes %u of %u), erase-chunk refusals %u (probes %u of "
      "%u)\n",
      n, stats.multi_refusals, stats.multi_probes, stats.multi_budget, stats.erase_refusals, stats.erase_probes,
      stats.erase_budget);
}

bool outofrange_prev(mdbx::env env) {
  mdbx::cursor_managed cursor;
  const std::array<mdbx::pair, 4> items = {{{"k1", "v1"}, {"k1", "v2"}, {"k2", "v1"}, {"k2", "v2"}}};

  auto txn = env.start_write();
  auto multi = txn.create_map("multi", mdbx::key_mode::usual, mdbx::value_mode::multi);
  auto simple = txn.create_map("simple");
  txn.clear_map(multi);
  txn.clear_map(simple);

  txn.insert(simple, items[0]);
  txn.insert(simple, items[3]);
  cursor.bind(txn, simple);
  const auto simple_oor = cursor.lower_bound("k3");
  if (simple_oor) {
    std::cerr << "simple-outofrange " << simple_oor << "\n";
    return false;
  }
  const auto simple_oor_prevdup = cursor.to_current_prev_multi(false);
  if (simple_oor_prevdup) {
    std::cerr << "simple-outofrange-prevdup " << simple_oor_prevdup << "\n";
    return false;
  }
  const auto simple_oor_prev = cursor.to_previous(false);
  if (!simple_oor_prev || simple_oor_prev != items[3]) {
    std::cerr << "simple-outofrange-prev " << simple_oor_prev << "\n";
    return false;
  }

  txn.append(multi, items[0]);
  txn.append(multi, items[1]);
  txn.append(multi, items[2]);
  txn.append(multi, items[3]);
  cursor.bind(txn, multi);
  const auto multi_oor = cursor.lower_bound("k3");
  if (multi_oor) {
    std::cerr << "multi-outofrange " << multi_oor << "\n";
    return false;
  }
  const auto multi_oor_prevdup = cursor.to_current_prev_multi(false);
  if (multi_oor_prevdup) {
    std::cerr << "multi-outofrange-prevdup " << multi_oor_prevdup << "\n";
    return false;
  }
  const auto multi_oor_prev = cursor.to_previous(false);
  if (!multi_oor_prev || multi_oor_prev != items[3]) {
    std::cerr << "multi-outofrange-prev " << multi_oor_prev << "\n";
    return false;
  }

  txn.commit();
  return true;
}

bool next_prev_current(mdbx::env env) {
  const std::array<mdbx::pair, 4> items = {{{"k1", "v1"}, {"k1", "v2"}, {"k2", "v1"}, {"k2", "v2"}}};

  auto txn = env.start_write();
  auto map = txn.create_map("multi", mdbx::key_mode::usual, mdbx::value_mode::multi);
  txn.clear_map(map);
  for (const auto &i : items)
    txn.upsert(map, i);

  auto cursor = txn.open_cursor(map);
  const auto first = cursor.to_first(false);
  if (!first || first != items[0]) {
    std::cerr << "bad-first " << first << "\n";
    return false;
  }
  const auto next1 = cursor.to_next(false);
  if (!next1 || next1 != items[1]) {
    std::cerr << "bad-next-1 " << next1 << "\n";
    return false;
  }
  const auto next2 = cursor.to_next(false);
  if (!next2 || next2 != items[2]) {
    std::cerr << "bad-next-2 " << next2 << "\n";
    return false;
  }
  const auto prev1 = cursor.to_previous(false);
  if (!prev1 || prev1 != items[1]) {
    std::cerr << "bad-prev-1 " << prev1 << "\n";
    return false;
  }
  const auto prev2 = cursor.to_previous(false);
  if (!prev2 || prev2 != items[0]) {
    std::cerr << "bad-prev-2 " << prev2 << "\n";
    return false;
  }

  if (!cursor.erase(false)) {
    std::cerr << "bad-erase\n";
    return false;
  }

  const auto after_del = cursor.current(false);
  if (!after_del || after_del != items[1]) {
    std::cerr << "bad-after-del, current " << after_del << "\n";
    return false;
  }
  const auto next_after_del1 = cursor.to_next(false);
  if (!next_after_del1 || next_after_del1 != items[2]) {
    std::cerr << "bad-next_after_del1 " << next_after_del1;
    return false;
  }
  const auto next_after_del2 = cursor.to_next(false);
  if (!next_after_del2 || next_after_del2 != items[3]) {
    std::cerr << "bad-next_after_del2 " << next_after_del2;
    return false;
  }
  const auto next_after_del3 = cursor.to_next(false);
  if (next_after_del3) {
    std::cerr << "bad-next_after_del3 " << next_after_del3;
    return false;
  }
  txn.commit();
  return true;
}

bool simple(mdbx::env env) {
  const std::array<mdbx::pair, 3> items = {{{"k0", "v0"}, {"k1", "v1"}, {"k2", "v2"}}};

  auto txn = env.start_write();
  auto map = txn.create_map("simple");
  txn.clear_map(map);
  for (const auto &i : items)
    txn.insert(map, i);

  auto cursor = txn.open_cursor(map);
  cursor.seek(items[1].key);

  const auto seek = cursor.current(false);
  if (seek != items[1]) {
    std::cerr << "bad-seek, current " << seek << "\n";
    return false;
  }
  if (!cursor.erase()) {
    std::cerr << "bad-erase\n";
    return false;
  }

  const auto next = cursor.to_next(false);
  if (!next || next != items[2]) {
    std::cerr << "bad-next " << next;
    return false;
  }

  const auto after_del = cursor.current(false);
  if (!after_del || after_del != items[2]) {
    std::cerr << "bad-after-del, current " << after_del << "\n";
    return false;
  }
  txn.commit();

  txn = env.start_read();
  cursor.bind(txn, map);

#define BAD_CODE 1
#if BAD_CODE
  const auto first = cursor.to_next(false);
#else
  const auto first = cursor.to_first(false);
#endif
  const auto second = cursor.to_next(false);
  const auto eof = cursor.to_next(false);

  if (!first || first != items[0]) {
    std::cerr << "bad-first " << first << "\n";
    return false;
  }
  if (!second || second != items[2]) {
    std::cerr << "bad-second " << second << "\n";
    return false;
  }
  if (eof) {
    std::cerr << "bad-eof " << eof << "\n";
    return false;
  }

  return true;
}

int doit() {
  mdbx::path db_filename = "test-crunched-del";
  mdbx::env::remove(db_filename);

  mdbx::env_managed env(db_filename, mdbx::env_managed::create_parameters(),
                        mdbx::env::operate_parameters(42).lazy_weak_tail());
  if (!simple(env) || !next_prev_current(env) || !outofrange_prev(env))
    return EXIT_FAILURE;

  std::vector<acase> testset;
  // Там ключи разной длины - от 1 до 64 байт.
  // Значения разной длины от 100 до 1000 байт.
  testset.emplace_back(/* keylen_min */ 1, /* keylen_max */ 64,
                       /* datalen_min */ 100, /* datalen_max */
                       mdbx_env_get_valsize4page_max(env, MDBX_db_flags_t(mdbx::value_mode::multi)),
                       /* dups_log2 */ 6);
  // В одной таблице DupSort: path -> version_u64+data
  // path - это префикс в дереве. Самые частые длины: 1-5 байт и 32-36 байт.
  testset.emplace_back(1, 5, 100, 1000, 8);
  testset.emplace_back(32, 36, 100, 1000, 7);
  // В другой DupSort: timestamp_u64 -> path
  testset.emplace_back(8, 8, 1, 5, 10);
  testset.emplace_back(8, 8, 32, 36, 9);

  auto txn = env.start_write();
  for (unsigned i = 0; i < testset.size(); ++i)
    create_and_fill(txn, testset[i], i);
  txn.checkpoint();

  del_stats total;
  for (unsigned i = 0; i < testset.size(); ++i) {
    del_stats stats;
    chunched_delete(txn, testset[i], i, stats);
    if (testing::Test::HasFailure())
      return EXIT_FAILURE;
    /* every refusal of a class is a throwing probe until its budget is
     * spent (the budget floor is probe_budget_floor); a class with fewer
     * refusals than probe_class_floor lost its end-of-data zone */
    if (stats.multi_probes < std::min(stats.multi_budget, probe_class_floor) ||
        stats.erase_probes < std::min(stats.erase_budget, probe_class_floor)) {
      fprintf(stderr, "crunched_delete case #%u: eof-zone probes %u+%u of budgets %u/%u (refusals %u/%u)\n", i,
              stats.multi_probes, stats.erase_probes, stats.multi_budget, stats.erase_budget, stats.multi_refusals,
              stats.erase_refusals);
      return EXIT_FAILURE;
    }
    total.multi_refusals += stats.multi_refusals;
    total.erase_refusals += stats.erase_refusals;
    total.multi_probes += stats.multi_probes;
    total.erase_probes += stats.erase_probes;
  }
  txn.commit();

  printf(
      "== crunched_delete total: %u cases, dup-boundary refusals %u (probes %u), erase-chunk refusals %u (probes %u)\n",
      unsigned(testset.size()), total.multi_refusals, total.multi_probes, total.erase_refusals, total.erase_probes);
  std::cout << "OK\n";
  return EXIT_SUCCESS;
}

TEST(crunched_delete, all) {
  const env_files_guard guard({"test-crunched-del"});
  MDBX_TST_TIMEOUT_SKIP();
  /* The NOTICE level and the assert-flag are the unit's own choice, kept as
   * they were; only the sink is handed over to the owner, so the engine's
   * records go to the unit's log file instead of the captured stdout/stderr
   * (tests/AGENTS.md, "Per-operation logging goes to a file, never to the
   * captured stdout"). */
  mdbx_setup_debug_nofmt(MDBX_LOG_NOTICE, MDBX_DBG_ASSERT, nullptr, nullptr, 0);
  unit_engine_logger engine_record;
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}

} // namespace
