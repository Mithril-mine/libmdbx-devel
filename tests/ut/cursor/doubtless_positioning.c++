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
#include <array>
#include <functional>
#include <gtest/gtest.h>

#include "../test-env.h++"

#include <iostream>
#include <random>

namespace {

static ::std::ostream &operator<<(::std::ostream &out, const mdbx::cursor::move_operation op) {
  static const char *const str[] = {"FIRST",
                                    "FIRST_DUP",
                                    "GET_BOTH",
                                    "GET_BOTH_RANGE",
                                    "GET_CURRENT",
                                    "GET_MULTIPLE",
                                    "LAST",
                                    "LAST_DUP",
                                    "NEXT",
                                    "NEXT_DUP",
                                    "NEXT_MULTIPLE",
                                    "NEXT_NODUP",
                                    "PREV",
                                    "PREV_DUP",
                                    "PREV_NODUP",
                                    "SET",
                                    "SET_KEY",
                                    "SET_RANGE",
                                    "PREV_MULTIPLE",
                                    "SET_LOWERBOUND",
                                    "SET_UPPERBOUND",
                                    "TO_KEY_LESSER_THAN",
                                    "TO_KEY_LESSER_OR_EQUAL",
                                    "TO_KEY_EQUAL",
                                    "TO_KEY_GREATER_OR_EQUAL",
                                    "TO_KEY_GREATER_THAN",
                                    "TO_EXACT_KEY_VALUE_LESSER_THAN",
                                    "TO_EXACT_KEY_VALUE_LESSER_OR_EQUAL",
                                    "TO_EXACT_KEY_VALUE_EQUAL",
                                    "TO_EXACT_KEY_VALUE_GREATER_OR_EQUAL",
                                    "TO_EXACT_KEY_VALUE_GREATER_THAN",
                                    "TO_PAIR_LESSER_THAN",
                                    "TO_PAIR_LESSER_OR_EQUAL",
                                    "TO_PAIR_EQUAL",
                                    "TO_PAIR_GREATER_OR_EQUAL",
                                    "TO_PAIR_GREATER_THAN"};
  return out << str[op];
}

using buffer = mdbx::default_buffer;
using buffer_pair = mdbx::buffer_pair<buffer>;

std::default_random_engine prng(42);

static buffer random(const unsigned &value) {
  switch (prng() % 3) {
  default:
    return buffer::hex(value);
  case 1:
    return buffer::base64(value);
  case 2:
    return buffer::base58(value);
  }
}

static buffer random_key() { return random(prng() % 10007); }

static buffer random_value() { return random(prng() % 47); }

using predicate = std::function<bool(const mdbx::pair &, const mdbx::pair &)>;

static bool probe(mdbx::txn txn, mdbx::map_handle dbi, mdbx::cursor::move_operation op, predicate cmp,
                  const buffer_pair &pair) {
  auto seeker = txn.open_cursor(dbi);
  auto scanner = seeker.clone();

  const bool scan_backward = op == mdbx::cursor::key_lesser_than || op == mdbx::cursor::key_lesser_or_equal ||
                             op == mdbx::cursor::multi_exactkey_value_lesser_than ||
                             op == mdbx::cursor::multi_exactkey_value_lesser_or_equal ||
                             op == mdbx::cursor::pair_lesser_than || op == mdbx::cursor::pair_lesser_or_equal;

  const bool is_multi = mdbx::is_multi(txn.get_map_flags(dbi).value_mode());

  auto seek_result = seeker.move(op, pair.key, pair.value, false);
  auto scan_result =
      scanner.fullscan([cmp, &pair](const mdbx::pair &scan) -> bool { return cmp(scan, pair); }, scan_backward);
  /* The found/not-found verdicts must agree, and on a match the returned
   * pair must be the matched record itself, not just a cursor parked at the
   * same position: the reported https://github.com/Mithril-mine/libmdbx/issues/378 has the exact same
   * position with a stale first-multi-value in the returned data of the
   * ..._GREATER_* operations. */
  const bool same_done = (seek_result.done == scan_result);
  /* The returned pair must satisfy the operation's predicate (checking the
   * byte-equality with the scanner's record would over-constrain the
   * KEY_* operations, whose value at the matched key is not pinned by the
   * contract), and the position must be the matched one: the reported
   * https://github.com/Mithril-mine/libmdbx/issues/378 has the exact same position with a returned
   * pair that violates the relation - a stale first-multi-value in the
   * returned data of the ..._GREATER_* operations. */
  const bool returned_satisfies = scan_result && cmp(mdbx::pair(seek_result.key, seek_result.value), pair);
  const bool same_position =
      scan_result && seeker.is_same_position(scanner, op < mdbx::cursor::multi_exactkey_value_lesser_than && is_multi);
  if (same_done && (!scan_result || (returned_satisfies && same_position)))
    return true;

  std::cerr << std::endl;
  std::cerr << "bug:";
  std::cerr << std::endl;
  std::cerr << std::string(is_multi ? "multi" : "single") << "-map, op " << op << ", key " << pair.key << ", value "
            << pair.value;
  std::cerr << std::endl;
  std::cerr << "\tscanner: ";
  if (scan_result)
    std::cerr << "     done, key " << scanner.current(false).key << ", value " << scanner.current(false).value;
  else
    std::cerr << "not-found";
  std::cerr << std::endl;
  std::cerr << "\t seeker: " << (seek_result.done ? "     done" : "not-found") << ", key " << seek_result.key
            << ", value " << seek_result.value;
  std::cerr << std::endl;
  return false;
}

static bool probe(mdbx::txn txn, mdbx::map_handle dbi, mdbx::cursor::move_operation op, predicate cmp) {
  const auto pair = buffer_pair(random_key(), random_value());
  const bool ok = probe(txn, dbi, op, cmp, pair);
#if MDBX_DEBUG > 0
  if (!ok)
    // повтор для отладки и поиска причин
    probe(txn, dbi, op, cmp, pair);
#endif /* MDBX_DEBUG */
  return ok;
}

static bool test(mdbx::txn &txn, mdbx::map_handle dbi) {
  bool ok = true;

  ok = probe(txn, dbi, mdbx::cursor::key_lesser_than,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) < 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::key_lesser_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) <= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::key_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::key_greater_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) >= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::key_greater_than,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) > 0;
             }) &&
       ok;

  ok = probe(txn, dbi, mdbx::cursor::multi_exactkey_value_lesser_than,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0 && mdbx_dcmp(txn, dbi, l.value, r.value) < 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::multi_exactkey_value_lesser_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0 && mdbx_dcmp(txn, dbi, l.value, r.value) <= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::multi_exactkey_value_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0 && mdbx_dcmp(txn, dbi, l.value, r.value) == 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::multi_exactkey_value_greater_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0 && mdbx_dcmp(txn, dbi, l.value, r.value) >= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::multi_exactkey_value_greater,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               return mdbx_cmp(txn, dbi, l.key, r.key) == 0 && mdbx_dcmp(txn, dbi, l.value, r.value) > 0;
             }) &&
       ok;

  ok = probe(txn, dbi, mdbx::cursor::pair_lesser_than,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               auto cmp = mdbx_cmp(txn, dbi, l.key, r.key);
               if (cmp == 0)
                 cmp = mdbx_dcmp(txn, dbi, l.value, r.value);
               return cmp < 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::pair_lesser_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               auto cmp = mdbx_cmp(txn, dbi, l.key, r.key);
               if (cmp == 0)
                 cmp = mdbx_dcmp(txn, dbi, l.value, r.value);
               return cmp <= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::pair_equal,
             [](const mdbx::pair &l, const mdbx::pair &r) -> bool { return l == r; }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::pair_greater_or_equal,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               auto cmp = mdbx_cmp(txn, dbi, l.key, r.key);
               if (cmp == 0)
                 cmp = mdbx_dcmp(txn, dbi, l.value, r.value);
               return cmp >= 0;
             }) &&
       ok;
  ok = probe(txn, dbi, mdbx::cursor::pair_greater_than,
             [txn, dbi](const mdbx::pair &l, const mdbx::pair &r) -> bool {
               auto cmp = mdbx_cmp(txn, dbi, l.key, r.key);
               if (cmp == 0)
                 cmp = mdbx_dcmp(txn, dbi, l.value, r.value);
               return cmp > 0;
             }) &&
       ok;
  return ok;
}

int doit() {
  mdbx::path db_filename = "test-posi";
  mdbx::env_managed::remove(db_filename);
  mdbx::env_managed env(db_filename, mdbx::env_managed::create_parameters(),
                        mdbx::env::operate_parameters(3).lazy_weak_tail());

  auto txn = env.start_write();
  auto single = txn.create_map("single", mdbx::key_mode::usual, mdbx::value_mode::single);
  auto multi = txn.create_map("multi", mdbx::key_mode::usual, mdbx::value_mode::multi);
  for (size_t i = 0; i < 1000; ++i) {
    auto key = random_key();
    txn.upsert(single, key, random_value());
    for (auto n = prng() % 5 + 1; n > 0; --n)
      txn.upsert(multi, key, random_value());
  }
  txn.commit_embark_read();

  bool ok = true;
  for (size_t i = 0; ok && i < 3333; ++i) {
    ok = test(txn, single) && ok;
    ok = test(txn, multi) && ok;
  }

  if (!ok) {
    std::cerr << "Fail\n";
    return EXIT_FAILURE;
  }
  std::cout << "OK\n";
  return EXIT_SUCCESS;
}

TEST(doubtless_positioning, all) {
  const env_files_guard guard({"test-posi"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  try {
    ASSERT_EQ(EXIT_SUCCESS, doit());
  } catch (const std::exception &ex) {
    std::cerr << "Exception: " << ex.what() << "\n";
    FAIL();
  }
}

} // namespace
