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
/// software or the use or dealing in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
#pragma once

/* The reference model of the contract of the cut APIs - mdbx_cursor_bunch_delete() and
 * mdbx_cursor_delete_range() (issue https://github.com/Mithril-mine/libmdbx-devel/issues/670) - shared by the
 * contract unit and by the probe unit that fails a cut after a deletion.
 *
 * A table shape is the list of its records, a record being a (key index, value index) pair: a plain table has
 * one value per key, a DUPSORT table as many as its shape lists. The model answers, from the definition of the
 * action in mdbx.h, the records a cut must remove - the unit compares the table and number_of_affected with
 * that answer. It is an independent re-implementation from the specification (tests/AGENTS.md,
 * `@anchor:tests-agents-md-real-code`): nothing here mirrors the engine, so the engine's order of deletion inside the
 * cut is not what is asserted.
 *
 * The values are told apart by their number alone, so one model serves a table of short values and one padded
 * to grow by pages.
 *
 * The functions take the raw handles of the environment, the transactions and the cursors that a unit owns
 * through the managed classes of the C++ API (tests/AGENTS.md, "Hygiene and handles"): the model opens a
 * cursor of its own only to walk a table. */

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace cut_model {

using record_t = std::pair<unsigned, unsigned>;

struct shape {
  const char *name;
  /* false: a plain table, one value per key; true: a DUPSORT table */
  const bool dupsort;
  /* the number of values of every key, in the key order */
  const std::vector<unsigned> values_per_key;
  /* the length of every value: the number alone when 0, otherwise padded up to this many bytes */
  const size_t value_bytes;
  /* true when the padding makes the table span pages: a tree of a height above one, and a dupset of a
   * DUPSORT table stored as a tree of its own */
  const bool multipage;
};

/* The key `k` in `buf`, which holds its formatted form. */
inline MDBX_val key_of(char *buf, unsigned k) {
  std::snprintf(buf, 16, "k%04u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

/* The value `v` of the shape in `buf`: the zero-padded number alone, or padded with 'v' up to
 * `value_bytes`. The numbers ascend as byte strings in their own order, so an ordered load is possible. */
inline MDBX_val value_of(std::string &buf, unsigned v, const shape &s) {
  char number[16];
  const int len = std::snprintf(number, sizeof number, "v%03u", v);
  buf.assign(number, static_cast<size_t>(len));
  if (s.value_bytes > buf.size())
    buf.append(s.value_bytes - buf.size(), 'v');
  return MDBX_val{buf.data(), buf.size()};
}

/* Every record of the shape, in the key and value order. */
inline std::vector<record_t> records(const shape &s) {
  std::vector<record_t> all;
  for (unsigned k = 0; k < s.values_per_key.size(); ++k)
    for (unsigned v = 0; v < s.values_per_key[k]; ++v)
      all.emplace_back(k, v);
  return all;
}

/* Appends the record to the table; the records of a shape are appended in their order. */
inline bool put(MDBX_txn *txn, MDBX_dbi dbi, const shape &s, const record_t &record) {
  char kb[16], what[64];
  std::string vb;
  std::snprintf(what, sizeof what, "the record (%u, %u) is not appended", record.first, record.second);
  MDBX_val key = key_of(kb, record.first), value = value_of(vb, record.second, s);
  return mdbx_tst_expect_ok(mdbx_put(txn, dbi, &key, &value, s.dupsort ? MDBX_APPENDDUP : MDBX_APPEND), what);
}

/* Loads an empty table with the first `count` records of the shape; false when a record is refused. */
inline bool fill(MDBX_txn *txn, MDBX_dbi dbi, const shape &s, size_t count) {
  const std::vector<record_t> all = records(s);
  for (size_t i = 0; i < count && i < all.size(); ++i)
    if (!put(txn, dbi, s, all[i]))
      return false;
  return true;
}

inline bool fill(MDBX_txn *txn, MDBX_dbi dbi, const shape &s) { return fill(txn, dbi, s, records(s).size()); }

/* Positions the cursor on the record: an exact seek of the key and, on a DUPSORT table, of the value. */
inline bool seek(MDBX_cursor *mc, const shape &s, const record_t &record) {
  char kb[16], what[64];
  std::string vb;
  std::snprintf(what, sizeof what, "the record (%u, %u) is not found", record.first, record.second);
  MDBX_val key = key_of(kb, record.first), value = value_of(vb, record.second, s);
  return mdbx_tst_expect_ok(mdbx_cursor_get(mc, &key, &value, s.dupsort ? MDBX_GET_BOTH : MDBX_SET_KEY), what);
}

/* The records the matrices start from: every record of a table of one page; of a table of several pages the
 * first, the middle and the last record, and the first and the last value of every key of a DUPSORT one. */
inline std::vector<record_t> anchors(const shape &s) {
  const std::vector<record_t> all = records(s);
  if (!s.multipage)
    return all;
  if (!s.dupsort)
    return {all.front(), all[all.size() / 2], all.back()};
  std::vector<record_t> chosen;
  for (unsigned k = 0; k < s.values_per_key.size(); ++k) {
    chosen.emplace_back(k, 0);
    if (s.values_per_key[k] > 1)
      chosen.emplace_back(k, s.values_per_key[k] - 1);
  }
  return chosen;
}

inline const char *name(MDBX_bunch_action_t action) {
  switch (action) {
  case MDBX_DELETE_CURRENT_VALUE:
    return "MDBX_DELETE_CURRENT_VALUE";
  case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING:
    return "MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING";
  case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING:
    return "MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING";
  case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING:
    return "MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING";
  case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING:
    return "MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING";
  case MDBX_DELETE_CURRENT_MULTIVAL_ALL:
    return "MDBX_DELETE_CURRENT_MULTIVAL_ALL";
  case MDBX_DELETE_BEFORE_EXCLUDING:
    return "MDBX_DELETE_BEFORE_EXCLUDING";
  case MDBX_DELETE_BEFORE_INCLUDING:
    return "MDBX_DELETE_BEFORE_INCLUDING";
  case MDBX_DELETE_AFTER_INCLUDING:
    return "MDBX_DELETE_AFTER_INCLUDING";
  case MDBX_DELETE_AFTER_EXCLUDING:
    return "MDBX_DELETE_AFTER_EXCLUDING";
  case MDBX_DELETE_WHOLE:
    return "MDBX_DELETE_WHOLE";
  default:
    return "an action outside MDBX_bunch_action_t";
  }
}

/* The records the bunch action removes when the cursor stands on `current` (an index into `all`). */
inline std::vector<record_t> bunch_cut(const std::vector<record_t> &all, size_t current, MDBX_bunch_action_t action) {
  std::vector<record_t> removed;
  const record_t cur = all[current];
  for (size_t i = 0; i < all.size(); ++i) {
    /* on a plain table a record is the only value of its key, so the multival actions turn on it alone */
    const bool same_key = all[i].first == cur.first;
    const bool before = all[i].second < cur.second;
    const bool after = all[i].second > cur.second;
    bool remove;
    switch (action) {
    default:
      ADD_FAILURE() << "the action " << static_cast<unsigned>(action) << " is not one of MDBX_bunch_action_t";
      remove = false;
      break;
    case MDBX_DELETE_CURRENT_VALUE:
      remove = i == current;
      break;
    case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING:
      remove = same_key && before;
      break;
    case MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING:
      remove = same_key && !after;
      break;
    case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING:
      remove = same_key && !before;
      break;
    case MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING:
      remove = same_key && after;
      break;
    case MDBX_DELETE_CURRENT_MULTIVAL_ALL:
      remove = same_key;
      break;
    case MDBX_DELETE_BEFORE_EXCLUDING:
      remove = i < current;
      break;
    case MDBX_DELETE_BEFORE_INCLUDING:
      remove = i <= current;
      break;
    case MDBX_DELETE_AFTER_INCLUDING:
      remove = i >= current;
      break;
    case MDBX_DELETE_AFTER_EXCLUDING:
      remove = i > current;
      break;
    case MDBX_DELETE_WHOLE:
      remove = true;
      break;
    }
    if (remove)
      removed.push_back(all[i]);
  }
  return removed;
}

/* The records the range cut removes between two endpoints (indices into `all`; no index is the NULL cursor:
 * the first record for the begin, the last one for the end). False when the begin stands after the end, the
 * documented MDBX_ENODATA of the API. */
inline bool range_cut(const std::vector<record_t> &all, const size_t *begin, const size_t *end, bool end_including,
                      std::vector<record_t> &removed) {
  const size_t first = begin ? *begin : 0, last = end ? *end : all.size() - 1;
  if (first > last)
    return false;
  removed.assign(all.begin() + static_cast<ptrdiff_t>(first),
                 all.begin() + static_cast<ptrdiff_t>(end_including ? last + 1 : last));
  return true;
}

/* The forms of mdbx_cursor_delete_range() the matrices run: one endpoint is the
 * cursor under test, the other one is a record of the table or the NULL of the
 * API, which is the first record for the begin and the last one for the end. */
enum class range_form {
  to_last_including,
  to_last_excluding,
  from_first_including,
  from_first_excluding,
  from_start_including,
  from_start_excluding,
  to_end
};

constexpr range_form kRangeForms[] = {range_form::to_last_including,
                                      range_form::to_last_excluding,
                                      range_form::from_first_including,
                                      range_form::from_first_excluding,
                                      range_form::from_start_including,
                                      range_form::from_start_excluding,
                                      range_form::to_end};

/* False for the forms whose cursor of the test is the begin of the range. */
constexpr bool begin_is_tested(range_form range) {
  return range == range_form::to_last_including || range == range_form::to_last_excluding ||
         range == range_form::to_end;
}

constexpr bool begin_is_null(range_form range) {
  return range == range_form::from_start_including || range == range_form::from_start_excluding;
}

constexpr bool end_is_null(range_form range) { return range == range_form::to_end; }

constexpr bool end_including(range_form range) {
  return range == range_form::to_last_including || range == range_form::to_last_excluding ||
         range == range_form::from_first_including || range == range_form::from_start_including ||
         range == range_form::to_end;
}

/* True for the five actions on the values of the current key. On a plain table
 * a record is the only value of its key, and they turn on that record. */
constexpr bool multival(MDBX_bunch_action_t action) {
  return action >= MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING && action <= MDBX_DELETE_CURRENT_MULTIVAL_ALL;
}

inline const char *name(range_form range) {
  switch (range) {
  case range_form::to_last_including:
    return "the range to the last record, including";
  case range_form::to_last_excluding:
    return "the range to the last record, excluding";
  case range_form::from_first_including:
    return "the range from the first record, including";
  case range_form::from_first_excluding:
    return "the range from the first record, excluding";
  case range_form::from_start_including:
    return "the range from the first record of the table, including";
  case range_form::from_start_excluding:
    return "the range from the first record of the table, excluding";
  case range_form::to_end:
    return "the range to the end of the table";
  }
  return "a form outside the matrix";
}

/* The shapes of the matrices. A table of one page keeps every dupset in a
 * sub-page; the padding of the other two is a part of the page size the
 * environment has, so they span pages on every platform: eight pages of
 * records, and two dupsets of six pages each - more than a sub-page holds, so
 * each of them is a tree of its own. */
inline std::vector<shape> shapes_of(const mdbx::env &env) {
  const size_t page = env.get_pagesize();
  return {{"plain", false, {1, 1, 1, 1, 1}, 0, false},
          {"dupsort", true, {1, 2, 2, 1}, 0, false},
          {"plain", false, std::vector<unsigned>(64, 1), page / 8, true},
          {"dupsort", true, {1, 24, 24}, page / 4, true}};
}

/* `all` without `removed`, which is a part of it in its order. */
inline std::vector<record_t> without(std::vector<record_t> all, const std::vector<record_t> &removed) {
  size_t next = 0;
  std::vector<record_t> left;
  for (const record_t &record : all)
    if (next < removed.size() && record == removed[next])
      ++next;
    else
      left.push_back(record);
  return left;
}

/* The index of the record in `all`. */
inline size_t index_of(const std::vector<record_t> &all, const record_t &record) {
  for (size_t i = 0; i < all.size(); ++i)
    if (all[i] == record)
      return i;
  ADD_FAILURE() << "the record (" << record.first << ", " << record.second << ") is not one of the shape";
  return 0;
}

/* The number of records the table reports for itself. */
inline uint64_t entries(const MDBX_txn *txn, MDBX_dbi dbi) {
  MDBX_stat stat;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn, dbi, &stat, sizeof stat));
  return stat.ms_entries;
}

/* Walks the table and compares it with the records, in their order. */
inline void expect_records(const mdbx::txn &txn, MDBX_dbi dbi, const std::vector<record_t> &expected, const shape &s) {
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  char kb[16];
  std::string vb;
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST);
  for (; rc == MDBX_SUCCESS && i < expected.size(); rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT), ++i) {
    const MDBX_val want_key = key_of(kb, expected[i].first), want_data = value_of(vb, expected[i].second, s);
    EXPECT_EQ(want_key.iov_len, key.iov_len) << "the key at the position " << i;
    if (want_key.iov_len == key.iov_len) {
      EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len)) << "the key at the position " << i;
    }
    EXPECT_EQ(want_data.iov_len, data.iov_len) << "the value at the position " << i;
    if (want_data.iov_len == data.iov_len) {
      EXPECT_EQ(0, std::memcmp(want_data.iov_base, data.iov_base, data.iov_len)) << "the value at the position " << i;
    }
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << "the records after the position " << i;
  EXPECT_EQ(expected.size(), i) << "the number of the records left";
}

} // namespace cut_model
