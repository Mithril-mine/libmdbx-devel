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

#include <cstddef>

/* The ABI pins of the cache entry layout: the atomic-capable union types of
 * the trunk_txnid/offset/length fields keep the size, the offsets and the
 * alignment of the former plain ones (the seqlock publication rework), on
 * both the 64-bit and the 32-bit legs. The 8-byte alignment of
 * MDBX_atomic_uint64_t is a part of the contract: the library's atomic
 * operations on 64-bit words require it on the 32-bit platforms too. */
static_assert(sizeof(MDBX_atomic_uint32_t) == sizeof(uint32_t));
static_assert(sizeof(MDBX_atomic_uint64_t) == sizeof(uint64_t));
static_assert(sizeof(MDBX_atomic_size_t) == sizeof(size_t));
static_assert(alignof(MDBX_atomic_uint64_t) == 8);
static_assert(offsetof(MDBX_cache_entry_t, trunk_txnid) == 0);
static_assert(offsetof(MDBX_cache_entry_t, last_confirmed_txnid) == sizeof(uint64_t));
static_assert(offsetof(MDBX_cache_entry_t, offset) == 2 * sizeof(uint64_t));
static_assert(offsetof(MDBX_cache_entry_t, length) == 2 * sizeof(uint64_t) + sizeof(size_t));
static_assert(sizeof(MDBX_cache_entry_t) == (sizeof(size_t) == 8 ? 32 : 24));
static_assert(alignof(MDBX_cache_entry_t) == 8);

bool case0_trivia(mdbx::env env, get_cached_t get_cached) {
  auto txn = env.start_write();
  txn.drop_map("case0");
  txn.checkpoint();
  auto table = txn.create_map("case0", mdbx::key_mode::usual, mdbx::value_mode::single);

  MDBX_cache_entry_t entry;
  mdbx_cache_init(&entry);
  MDBX_val data;
  MDBX_cache_result_t r;

  bool ok = true;
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state(r, MDBX_NOTFOUND, MDBX_CACHE_DIRTY, __LINE__) && ok;

  txn.commit_embark_read();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state(r, MDBX_NOTFOUND, MDBX_CACHE_REFRESHED, __LINE__) && ok;

  // drops the table as if it were done by another process
  {
    auto params = mdbx::env::operate_parameters(42).lazy_weak_tail();
    params.options.no_sticky_threads = true;
    mdbx::env_managed env2(env.get_path(), params);
    auto txn2 = env2.start_write();
    txn2.drop_map("case0");
    txn2.commit();
  }
  txn.renew_reading();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state(r, MDBX_NOTFOUND, MDBX_CACHE_CONFIRMED, __LINE__) && ok;

  txn.abort();
  txn = env.start_write();
  table = txn.create_map("case0", mdbx::key_mode::usual, mdbx::value_mode::single);
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state(r, MDBX_NOTFOUND, MDBX_CACHE_DIRTY, __LINE__) && ok;

  txn.commit_embark_read();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state(r, MDBX_NOTFOUND, MDBX_CACHE_CONFIRMED, __LINE__) && ok;

  txn.abort();
  txn = env.start_write();
  txn.insert(table, "key", "value");
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_DIRTY, "value", __LINE__) && ok;

  txn.commit_embark_read();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_REFRESHED, "value", __LINE__) && ok;

  txn.abort();
  txn = env.start_write();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_HIT, "value", __LINE__) && ok;
  txn.update(table, "key", "42");
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_DIRTY, "42", __LINE__) && ok;

  txn.commit_embark_read();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_REFRESHED, "42", __LINE__) && ok;

  MDBX_cache_entry_t entry2;
  mdbx_cache_init(&entry2);
  txn.abort();
  txn = env.start_write();
  txn.insert(table, "key2", "value2");
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_DIRTY, "42", __LINE__) && ok;
  r = get_cached(txn, table, mdbx::slice("key2"), &data, &entry2);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_DIRTY, "value2", __LINE__) && ok;

  txn.commit_embark_read();
  r = get_cached(txn, table, mdbx::slice("key"), &data, &entry);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_REFRESHED, "42", __LINE__) && ok;
  r = get_cached(txn, table, mdbx::slice("key2"), &data, &entry2);
  ok = check_state_and_value(r, data, MDBX_SUCCESS, MDBX_CACHE_REFRESHED, "value2", __LINE__) && ok;

  return ok;
}

//--------------------------------------------------------------------------------------------

using buffer = mdbx::default_buffer;
using checking_map = std::map<buffer, buffer>;
