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

#include <map>
#include <unordered_map>

namespace {

struct generator {
  enum keys_order { shocastic, begin = shocastic, increasing, decreasing, zigzag, zagzig, end };

  keys_order order;
  int serial;
  uint64_t salt;

  generator(keys_order order, prng &rnd) : order(order), serial(0), salt(rnd()) {}

  void seed(prng &rnd) { salt ^= rnd(); }

  void rolldice(bool black_either_red = false) {
    /* just the linear congruential PRNG */
    salt = salt * UINT64_C(6364136223846793005) + (black_either_red ? 1 : UINT64_C(1442695040888963407));
  }

  void turn() {
    rolldice(true);
    serial += 1;
  }

  static buffer make_value(uint32_t salt) { return buffer::hex(salt) /*.append('\0')*/; }
  buffer make_value() { return make_value(uint32_t(salt)); }

  static buffer make_key(uint32_t salt) { return buffer::base58(salt) /*.append('\0')*/; }

  bool coin() const { return intptr_t(salt) < 0; }

  buffer make_key() {
    uint32_t base = 0;
    switch (order) {
    default:
      base = uint32_t((salt >> 32) + (salt ^ serial * UINT64_C(36207372675342559)) % UINT64_C(14635046041047337));
      debug(__LINE__, "%s(%i) key-base %0x08u", "rnd", serial, base);
      break;
    case increasing:
      base = uint32_t(serial);
      debug(__LINE__, "%s(%i) key-base %0x08u", "inc", serial, base);
      break;
    case decreasing:
      base = uint32_t(INT_MAX - serial);
      debug(__LINE__, "%s(%i) key-base %0x08u", "dec", serial, base);
      break;
    case zigzag:
      base = uint32_t(serial);
      base = base << 5 | base >> 5;
      debug(__LINE__, "%s(%i) key-base %0x08u", "zig", serial, base);
      break;
    case zagzig:
      base = uint32_t(-serial);
      base = (base & 63) | ((base ^ (base >> 1)) & ~63);
      debug(__LINE__, "%s(%i) key-base %0x08u", "zag", serial, base);
      break;
    }
    turn();
    return make_key(base);
  }
};

struct track_point {
  mdbx::txnid changed_or_dirtied;
  buffer value;
  track_point(mdbx::txnid changed_or_dirtied, const buffer &value)
      : changed_or_dirtied(changed_or_dirtied), value(value) {}
  track_point(mdbx::txnid changed_or_dirtied, buffer &&value)
      : changed_or_dirtied(changed_or_dirtied), value(std::move(value)) {}
  track_point(const track_point &) = default;
  track_point(track_point &&) = default;
  track_point &operator=(const track_point &) = default;
  track_point &operator=(track_point &&) = default;

  bool is_erased() const noexcept { return value.is_null(); }
  static buffer erased_value() { return buffer::null(); }
};

struct history {
  std::map<buffer, std::vector<track_point>> dataset;

  void erase_all(mdbx::txnid mvcc) {
    for (auto &pair : dataset) {
      auto &track = pair.second;
      if (track.empty())
        unexpected(__LINE__);
      if (!track.back().is_erased())
        track.emplace_back(mvcc, track_point::erased_value());
    }
  }

  void erase(mdbx::txnid mvcc, const mdbx::slice &key) {
    auto &track = dataset.at(buffer(key, true));
    if (track.empty())
      unexpected(__LINE__);
    if (track.back().changed_or_dirtied > mvcc)
      unexpected(__LINE__);
    track.emplace_back(mvcc, track_point::erased_value());
  }

  void dirtied_by_neighbour(mdbx::txnid mvcc, const mdbx::slice &key) {
    auto &track = dataset.at(buffer(key, true));
    if (track.empty())
      unexpected(__LINE__);
    auto &last = track.back();
    if (last.changed_or_dirtied > mvcc)
      unexpected(__LINE__);
    assert(!last.is_erased());
    // assert(last.value.is_inplace());
    track.emplace_back(mvcc, last.value.make_inplace_or_reference());
  }

  void insert(mdbx::txnid mvcc, buffer &&key, buffer &&value) {
    auto &track = dataset[key];
    track.emplace_back(mvcc, std::move(value));
  }

  void update(mdbx::txnid mvcc, buffer &&key, buffer &&value) {
    auto &track = dataset.at(key);
    if (track.empty())
      unexpected(__LINE__);
    if (track.back().changed_or_dirtied > mvcc)
      unexpected(__LINE__);
    track.emplace_back(mvcc, std::move(value));
  }
};

struct track_context : public timeout_context {
  std::map<mdbx::txnid, mdbx::txn_managed> rx;
  std::map<mdbx::map_handle, history> tables;
  using table_ref = decltype(tables)::value_type;
  std::vector<table_ref *> tables_vector;
  const get_cached_t impl;

  track_context(get_cached_t get_cached) : impl(get_cached) {}

  struct entry {
    table_ref *ref;
    buffer key;
    mdbx::slice value;
    mdbx::cache_entry cache;

    entry(table_ref *ref, const buffer &key, const mdbx::slice &value, const mdbx::cache_entry &cache)
        : ref(ref), key(key), value(value), cache(cache) {}
    entry(table_ref *ref, buffer &&key, const mdbx::slice &value, const mdbx::cache_entry &cache)
        : ref(ref), key(std::move(key)), value(value), cache(cache) {}
    entry(const entry &) = default;
    entry(entry &&) = default;
    entry &operator=(const entry &) = default;
    entry &operator=(entry &&) = default;
  };

  using pool = std::vector<entry>;

  void create_tables(const std::string &prefix, mdbx::txn &txn, size_t n_tables) {
    for (size_t i = 0; i < n_tables; ++i)
      tables.emplace(std::make_pair(
          txn.create_map(prefix + std::to_string(i), mdbx::key_mode::usual, mdbx::value_mode::single), history()));

    tables_vector.reserve(tables.size());
    for (auto &pair : tables)
      tables_vector.push_back(&pair);
  }

  void turn(mdbx::txn &txn, generator &gen, table_ref &table, size_t wanna_deep) {
    const auto mvcc = txn.id();
    auto cursor = txn.open_cursor(table.first);
    buffer value, key;
    if (wanna_deep == 0) {
      debug(__LINE__, "mvcc %zu, dbi %u, zero-deep (erase-all)", (size_t)mvcc, table.first.dbi);
      txn.clear_map(table.first);
      table.second.erase_all(mvcc);
    } else {
      mdbx::txn::map_stat stat;
      size_t changes = 0;
      do {
        stat = txn.get_map_stat(table.first);
        key = gen.make_key();
        if (stat.ms_depth < wanna_deep || (wanna_deep == 1 && stat.ms_entries < 5)) {
          // growth/insert
          while (!txn.try_insert(table.first, key, value = gen.make_value()).done)
            key = gen.make_key();
          debug(__LINE__, "mvcc %zu, dbi %u, insert %.*s-%.*s", (size_t)mvcc, table.first.dbi, key.length(), key.data(),
                value.length(), value.data());
          table.second.insert(mvcc, std::move(key), std::move(value));
        } else {
          cursor.to_key_lesser_or_equal(key, false);
          if (stat.ms_depth > wanna_deep || gen.coin()) {
            // shrink/delete
            const auto kv = cursor.current();
            debug(__LINE__, "mvcc %zu, dbi %u, delete %.*s-%.*s", (size_t)mvcc, table.first.dbi, kv.key.length(),
                  kv.key.data(), kv.value.length(), kv.value.data());
            table.second.erase(mvcc, kv.key);
            cursor.erase();
          } else {
            // update/change
            key = cursor.current().key;
            cursor.update(key, value = gen.make_value());
            debug(__LINE__, "mvcc %zu, dbi %u, update %.*s-%.*s", (size_t)mvcc, table.first.dbi, key.length(),
                  key.data(), value.length(), value.data());
            table.second.update(mvcc, std::move(key), std::move(value));
          }
        }
        stat = txn.get_map_stat(table.first);
      } while (changes++ < (stat.ms_entries + 3) / 4 || wanna_deep != stat.ms_depth);

      for (auto &entry : table.second.dataset)
        if (entry.second.empty() || entry.second.back().changed_or_dirtied < mvcc) {
          auto const found = cursor.find(entry.first, false);
          if (found && txn.is_dirty(found.key)) {
            debug(__LINE__, "mvcc %zu, dbi %u, dirtied %.*s-%.*s", (size_t)mvcc, table.first.dbi, found.key.length(),
                  found.key.data(), found.value.length(), found.value.data());
            table.second.dirtied_by_neighbour(mvcc, found.key);
          }
        }
    }
  }

  pool fetch(mdbx::txn &txn, const mdbx::txnid mvcc, prng &rnd) {
    pool result;
    for (auto &pair : tables) {
      auto cursor = txn.open_cursor(pair.first);
      auto item = cursor.to_first(false);
      while (item.done) {
        debug(__LINE__, "dbi %zu, mvcc %zu, create-pool-entry: %.*s->%.*s", pair.first, size_t(mvcc), item.key.length(),
              item.key.data(), item.value.length(), item.value.data());
        result.emplace_back(&pair, item.key, mdbx::slice::invalid(), mdbx::cache_entry());
        item = cursor.to_next(false);
      }
    }
    std::shuffle(result.begin(), result.end(), rnd);

    for (auto &entry : result) {
      const auto check_value = txn.get(entry.ref->first, entry.key, mdbx::slice::invalid());
      const auto cache_result = impl(txn, entry.ref->first, &entry.key.slice(), entry.value, &entry.cache);
      if (check_value.is_valid()) {
        if (cache_result.errcode != MDBX_SUCCESS)
          unexpected(__LINE__);
        if (check_value != entry.value)
          unexpected(__LINE__);
        debug(__LINE__, "dbi %zu, mvcc %zu, fetch-cache-entry: %.*s->%.*s", entry.ref->first, size_t(mvcc),
              entry.key.length(), entry.key.data(), entry.value.length(), entry.value.data());
      } else {
        if (cache_result.errcode != MDBX_NOTFOUND)
          unexpected(__LINE__);
        debug(__LINE__, "dbi %zu, mvcc %zu, fetch-cache-entry: %.*s->notfound", entry.ref->first, size_t(mvcc),
              entry.key.length(), entry.key.data());
      }
      if (cache_result.status != MDBX_CACHE_REFRESHED &&
          !(cache_result.status == MDBX_CACHE_DIRTY && txn.is_readwrite()))
        unexpected(__LINE__);
    }
    std::shuffle(result.begin(), result.end(), rnd);

    return result;
  }

  bool verify(pool &pool, const mdbx::txnid from_mvcc, const mdbx::txn &to, const mdbx::txnid to_mvcc) {
    const bool is_write = to.is_readwrite();
    assert(from_mvcc < to_mvcc && to_mvcc <= to.id());
    for (auto &entry : pool) {
      if (from_mvcc > entry.cache.last_confirmed_txnid)
        return failed(__LINE__);
      if (entry.cache.trunk_txnid.weak > entry.cache.last_confirmed_txnid)
        return failed(__LINE__);
      const track_point *from_point = nullptr, *to_point = nullptr;
      const auto &track = entry.ref->second.dataset[entry.key];
      for (const auto &point : track) {
        if (point.changed_or_dirtied <= from_mvcc)
          from_point = &point;
        if (point.changed_or_dirtied <= to_mvcc)
          to_point = &point;
      }

      if (!from_point || !to_point)
        unexpected(__LINE__);
      if (from_point->changed_or_dirtied > to_point->changed_or_dirtied)
        unexpected(__LINE__);

      if (from_point) {
        if (!entry.value.is_valid())
          return failed(__LINE__);
        if (from_point->value != entry.value)
          return failed(__LINE__);
      } else {
        if (entry.value.is_valid())
          return failed(__LINE__);
      }

      const auto check_value = to.get(entry.ref->first, entry.key, mdbx::slice::invalid());
      auto copy = entry.cache;
      const auto cache_result = impl(to, entry.ref->first, &entry.key.slice(), &entry.value, &entry.cache);
      if (check_value.is_valid()) {
        if (cache_result.errcode != MDBX_SUCCESS) {
          // debug
          impl(to, entry.ref->first, &entry.key.slice(), &entry.value, &copy);
          to.get(entry.ref->first, entry.key, mdbx::slice::invalid());
          return failed(__LINE__);
        }
        if (check_value != entry.value)
          return failed(__LINE__);
        if (to_point) {
          if (to_point->is_erased())
            return failed(__LINE__);
          if (to_point->value != entry.value)
            return failed(__LINE__);
        } else if (from_point) {
          if (from_point->is_erased())
            return failed(__LINE__);
          if (from_point->value != entry.value)
            return failed(__LINE__);
          to_point = from_point;
        } else
          unexpected(__LINE__);
      } else {
        if (cache_result.errcode != MDBX_NOTFOUND) {
          // debug
          impl(to, entry.ref->first, &entry.key.slice(), &entry.value, &copy);
          to.get(entry.ref->first, entry.key, mdbx::slice::invalid());
          return failed(__LINE__);
        }
        if (to_point && !to_point->is_erased())
          return failed(__LINE__);
      }

      switch (cache_result.status) {
      default:
        unexpected(__LINE__);
      case MDBX_CACHE_ERROR:
        unexpected(__LINE__);
      case MDBX_CACHE_BEHIND:
        unexpected(__LINE__);
      case MDBX_CACHE_RACE:
        unexpected(__LINE__);
      case MDBX_CACHE_DIRTY:
        if (!is_write)
          return failed(__LINE__);
        if (!to.is_dirty(check_value))
          return failed(__LINE__);
        if (!to_point || to_point->changed_or_dirtied != to_mvcc)
          return failed(__LINE__);
        if (entry.cache.trunk_txnid.weak > entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        break;
      case MDBX_CACHE_HIT:
        if (from_point != to_point)
          return failed(__LINE__);
        if (to_point && to_point->changed_or_dirtied != entry.cache.trunk_txnid.weak)
          return failed(__LINE__);
        if (to_mvcc > entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        if (to_mvcc < entry.cache.trunk_txnid.weak)
          return failed(__LINE__);
        if (entry.cache.trunk_txnid.weak > entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        break;
      case MDBX_CACHE_CONFIRMED:
        if (from_point != to_point)
          return failed(__LINE__);
        if (from_mvcc != entry.cache.trunk_txnid.weak &&
            from_point->changed_or_dirtied != entry.cache.trunk_txnid.weak) {
          // debug
          impl(to, entry.ref->first, &entry.key.slice(), &entry.value, &copy);
          return failed(__LINE__);
        }
        if (to_mvcc != entry.cache.last_confirmed_txnid && to.id() != entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        if (to_mvcc < entry.cache.trunk_txnid.weak)
          return failed(__LINE__);
        if (entry.cache.trunk_txnid.weak > entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        break;
      case MDBX_CACHE_REFRESHED:
        if (from_point == to_point)
          return failed(__LINE__);
        if (to_point && to_point->changed_or_dirtied < entry.cache.trunk_txnid.weak && !to_point->is_erased())
          return failed(__LINE__);
        if (from_point && from_point->changed_or_dirtied >= entry.cache.trunk_txnid.weak)
          return failed(__LINE__);
        if (to_mvcc != entry.cache.last_confirmed_txnid && to.id() != entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        if (entry.cache.trunk_txnid.weak > entry.cache.last_confirmed_txnid)
          return failed(__LINE__);
        break;
      }
    }
    return true;
  }
};

template <size_t DEEP> struct deepwalk_path_generator {
  prng &rnd;
  using path_type = std::array<uint8_t, DEEP *(DEEP - 1)>;
  using mask_type = uint_fast64_t;
  path_type path;

  deepwalk_path_generator(prng &rnd) : rnd(rnd) { *path.rbegin() = 0; }

  static inline mask_type transition_bit(size_t from, size_t to) {
    static_assert(DEEP > 2 && DEEP * DEEP <= 64, "WTF?");
    assert(from < DEEP && to < DEEP);
    return mask_type(1) << (from * DEEP + to);
  }

  static inline mask_type transition_lane(size_t from) {
    assert(from < DEEP);
    const auto lane_bits = (mask_type(1) << DEEP) - 1 /* - transition_bit(0, from) */;
    return lane_bits << from * DEEP;
  }

  static mask_type transition_mask() {
    mask_type mask = 0;
    for (size_t from = 0; from < DEEP; ++from)
      for (size_t to = 0; to < DEEP; ++to)
        if (from != to)
          mask |= transition_bit(from, to);
    return mask;
  }

  bool turn(const size_t step, const size_t from, const mask_type left_mask) {
    const auto lane_mask = transition_lane(from);
    if (left_mask & lane_mask) {
      assert(step < path.size());
      const auto salt = size_t(rnd());
      for (size_t i = 0; i < DEEP; ++i) {
        const auto to = (i + salt) % DEEP;
        const auto turn_mask = transition_bit(from, to);
        if (left_mask & turn_mask) {
          path.at(step) = uint8_t((from << 4) | to);
          if (left_mask == turn_mask) {
            assert(step == path.size() - 1);
            return true;
          }
          if (turn(step + 1, to, left_mask - turn_mask))
            return true;
        }
      }
    }
    return false;
  }

  bool make() { return turn(0, 0, transition_mask()); }
};

template <size_t DEEP>

bool case1_stairway_pass(track_context &ctx, mdbx::env env, prng &rnd, generator::keys_order order) {
  bool ok = true;
  ctx.rx.clear();

  deepwalk_path_generator<DEEP> walker(rnd);
  std::vector<typename decltype(walker)::path_type> deep_paths;
  std::vector<typename decltype(walker)::mask_type> deep_check_masks;
  for (size_t n = 0; n < ctx.tables_vector.size(); ++n) {
    if (!walker.make())
      unexpected(__LINE__);
    deep_paths.push_back(walker.path);
    deep_check_masks.push_back(0);
  }

  /* загружаем начальные данные (пока должно быть пусто) */
  auto txn = env.start_read();
  auto mvcc = txn.id();
  ctx.rx.insert(std::make_pair(mvcc, std::move(txn)));
  auto pool = ctx.fetch(ctx.rx.rbegin()->second, mvcc, rnd);

  size_t max_pool = 0, number_checks = 0, number_passes = 0;
  generator gen(order, rnd);
  /* проходим путь обхода матрицы глубины b-tree по всем таблицам параллельно,
   * но начиная с разой стартовой позиции */
  for (size_t pos = 0; pos < walker.path.size(); ++pos) {
    std::shuffle(ctx.tables_vector.begin(), ctx.tables_vector.end(), rnd);
    txn = env.start_write();
    gen.seed(rnd);
    mvcc = txn.id();
    for (size_t n = 0; n < ctx.tables_vector.size(); ++n) {
      const size_t from_deep = deep_paths[n][pos] >> 4;
      const size_t to_deep = deep_paths[n][pos] & 0x0F;
      const auto step = walker.transition_bit(from_deep, to_deep);
      if (deep_check_masks[n] & step)
        unexpected(__LINE__);
      deep_check_masks[n] += step;

      /* обеспечиваем целевую высоту b-tree для выбранной таблице */
      ctx.turn(txn, gen, *ctx.tables_vector[n], to_deep);
    }

    ok = ctx.verify(pool, ctx.rx.rbegin()->first, txn, mvcc) && ok;
    txn.commit_embark_read();
    ctx.rx.insert(std::make_pair(mvcc, std::move(txn)));
    max_pool = std::max(max_pool, pool.size());
    number_checks += pool.size();
    number_passes += 1;
  }

  for (size_t n = 0; n < ctx.tables_vector.size(); ++n)
    if (deep_check_masks[n] != walker.transition_mask())
      unexpected(__LINE__);

  /* --------------------------------------------------------------------------------
   * Теперь есть набор MVCC-снимком и читающих их транзакций, а также история изменений в контексте.
   *
   * Проверяем работу кэша стохастически выбирая транзакции в истории. */
  struct coverage_step {
    mdbx::txnid from_mvcc;
    mdbx::txnid to_mvcc;
    mdbx::txn from_txn;
    mdbx::txn to_txn;
    coverage_step(mdbx::txnid from_mvcc, mdbx::txnid to_mvcc, mdbx::txn from_txn, mdbx::txn to_txn)
        : from_mvcc(from_mvcc), to_mvcc(to_mvcc), from_txn(from_txn), to_txn(to_txn) {}
    coverage_step(const coverage_step &) = default;
    coverage_step(coverage_step &&) = default;
    coverage_step &operator=(const coverage_step &) = default;
    coverage_step &operator=(coverage_step &&) = default;
  };

  std::vector<coverage_step> coverage;
  const size_t coverage_max = getenv_uint("MDBX_GET_CACHED_MAX_COVERAGE", 0);
  const size_t coverage_total_log = ([](const auto &rx) {
    size_t n = 0;
    for (const auto &from : rx)
      for (const auto &to : rx)
        if (to.first > from.first)
          ++n;
    return n;
  })(ctx.rx);
  size_t coverage_built = 0, coverage_skipped = 0;
  for (const auto &from : ctx.rx)
    for (const auto &to : ctx.rx)
      if (to.first > from.first) {
        if (coverage_max && coverage_built >= coverage_max) {
          ++coverage_skipped;
          continue;
        }
        coverage.emplace_back(from.first, to.first, static_cast<const mdbx::txn &>(from.second),
                              static_cast<const mdbx::txn &>(to.second));
        ++coverage_built;
      }
  std::shuffle(coverage.begin(), coverage.end(), rnd);
  /* Пул записей зависит только от from_mvcc, а не от пары: один и тот же
   * from участвует во множестве пар, поэтому кэшируем СВЕЖИЙ pool (fetch не
   * мутирует его), а для каждой verify берём персональную копию, поскольку
   * verify мутирует entry.cache/entry.value — общий pool ломал бы
   * семантику честного кэширования. Сводим число полных обходов таблиц к
   * ~rx вместо ~rx^2. */
  std::unordered_map<mdbx::txnid, typename track_context::pool> pools_by_from;
  pools_by_from.reserve(ctx.rx.size());
  for (auto &step : coverage) {
    auto cached = pools_by_from.find(step.from_mvcc);
    if (cached == pools_by_from.end())
      cached = pools_by_from.emplace(step.from_mvcc, ctx.fetch(step.from_txn, step.from_mvcc, rnd)).first;
    typename track_context::pool verify_copy = cached->second;
    ok = ctx.verify(verify_copy, step.from_mvcc, step.to_txn, step.to_mvcc) && ok;
    max_pool = std::max(max_pool, verify_copy.size());
    number_checks += verify_copy.size();
    number_passes += 1;
    if (ctx.is_timeouted()) {
      std::cout << "timeout, bailout\n";
      std::cerr << "timeout, bailout\n";
      break;
    }
  }
  std::cout << "coverage: total-pairs " << coverage_total_log << ", built " << coverage_built << ", skipped "
            << coverage_skipped << std::endl;

  txn = env.start_write();
  for (auto &pair : ctx.tables)
    txn.clear_map(pair.first);
  txn.commit();

  std::cout << "order " << order << ", passes " << number_passes << ", checks " << number_checks << ", max-pool "
            << max_pool << std::endl;
  return ok;
}

template <size_t DEEP> bool case1_stairway_run(track_context &ctx, mdbx::env env, prng &rnd) {
  bool ok = true;
  const auto n_orders = std::min<unsigned>(getenv_uint("MDBX_GET_CACHED_ORDERS", 5),
                                           generator::keys_order::end - generator::keys_order::begin);
  for (auto order = generator::keys_order::begin;
       order < generator::keys_order(generator::keys_order::begin + n_orders) && !ctx.is_timeouted();
       order = generator::keys_order(order + 1))
    ok = case1_stairway_pass<DEEP>(ctx, env, rnd, order) && ok;
  return ok;
}

} // namespace

bool case1_stairway(mdbx::env env, prng &rnd, get_cached_t get_cached) {
  bool ok = true;

  auto txn = env.start_write();
  track_context ctx(get_cached);
  ctx.create_tables("case1_", txn, std::clamp(getenv_uint("MDBX_GET_CACHED_TABLES", 2), 1u, 8u));
  txn.commit();

  switch (getenv_uint("MDBX_GET_CACHED_DEEP", 4)) {
  default:
  case 3:
    ok = case1_stairway_run<3>(ctx, env, rnd) && ok;
    break;
  case 4:
    ok = case1_stairway_run<4>(ctx, env, rnd) && ok;
    break;
  case 5:
    ok = case1_stairway_run<5>(ctx, env, rnd) && ok;
    break;
  case 6:
    ok = case1_stairway_run<6>(ctx, env, rnd) && ok;
    break;
  }
  return ok;
}

//--------------------------------------------------------------------------------------------
