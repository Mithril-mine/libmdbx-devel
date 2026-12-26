/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

#include <cstring>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/940 "docs/bug: mdbx_cursor_get()
// promises the key for every operation except MDBX_SET".
//
// The mdbx_cursor_get() documentation promised the key for every operation but MDBX_SET, and the MDBX_SET
// entry promised "the key/data arguments receive the found pair", while the engine leaves the key argument
// unchanged for exactly four operations: cursor_seek() writes the key only for the operations from
// MDBX_SET_KEY upward (so MDBX_SET, MDBX_GET_BOTH and MDBX_GET_BOTH_RANGE numerically below it are skipped),
// and the MDBX_PREV_MULTIPLE leg fills the data alone (fetch_multiple). The documentation was wrong here,
// the code was and stays right - so this pin is not red-before-green: it is green before and after the
// documentation fix and holds the contract against drift in either direction. The four operations must
// return success while the caller's key argument (the MDBX_val fields and the bytes behind it) stays as
// passed; the control operation MDBX_SET_RANGE must return the found key pointing into the database.
// The C++ layer carries the same contract: the move_result of a key-leaving operation holds the very
// key passed to the operation, which the cursor-API leg pins.

namespace {

const char *const kDb = "issue940.mdbx";

/* The seek key and the bytes a successful call must leave in the caller's buffer. */
const char kSeekKey[] = "k1";

/* The sentinel's reference bytes: the MDBX_PREV_MULTIPLE block copies them into a
 * local buffer and checks the call left that buffer as passed, so the byte check
 * compares the buffer against this independent object, not against itself. */
const char kSentinel[8] = {'S', 'e', 'n', 't', 'i', 'n', 'e', 'l'};

/* All the values are 4-byte long, as MDBX_DUPFIXED requires. */
MDBX_val val4(const void *text) { return MDBX_val{const_cast<void *>(text), 4}; }

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *k, MDBX_val data) {
  MDBX_val key{const_cast<char *>(k), strlen(k)};
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

MDBX_dbi open_table(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  EXPECT_EQ(mdbx_dbi_open(txn, "fixed", MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi), MDBX_SUCCESS);
  return dbi;
}

/* ASSERT_* inside a helper returns from the helper alone, so the contract checks are EXPECT_*
 * and every check reports even after another one failed. */
void expect_key_arg_untouched(const MDBX_val &after, const void *buffer, const void *content, size_t len) {
  EXPECT_EQ(after.iov_base, buffer);
  EXPECT_EQ(after.iov_len, len);
  EXPECT_EQ(memcmp(buffer, content, len), 0);
}

TEST(cursor_get_key_untouched_gh0940, four_ops_keep_key_arg) {
  const env_files_guard guard({kDb});
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = open_table(txn.handle());
  /* Enough 4-byte duplicates under "k1" to span several dupfix pages at any page
   * size up to MDBX_MAX_PAGESIZE: MDBX_NEXT_MULTIPLE then steps page by page and
   * MDBX_PREV_MULTIPLE has a previous page to come back to. The first duplicate
   * (i == 0) is the smallest and so is the one MDBX_SET/MDBX_FIRST answer. */
  const unsigned dups = 40000;
  const char first_dup[4] = {'A', 0, 0, 0};
  for (unsigned i = 0; i < dups; ++i) {
    char value[4] = {'A', static_cast<char>(i & 0xFF), static_cast<char>((i >> 8) & 0xFF), 0};
    must_put(txn.handle(), dbi, kSeekKey, val4(value));
  }
  must_put(txn.handle(), dbi, "k2", val4("B001"));
  ASSERT_NO_THROW(txn.commit());

  txn = env.start_read();
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));

  char key_buffer[] = "k1";
  MDBX_val data;

  /* MDBX_SET: the data receives the first duplicate, the key argument stays. */
  {
    MDBX_val key{key_buffer, sizeof(key_buffer) - 1};
    data = MDBX_val{nullptr, 0};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET), MDBX_SUCCESS);
    expect_key_arg_untouched(key, key_buffer, kSeekKey, sizeof(kSeekKey) - 1);
    EXPECT_EQ(data.iov_len, 4u);
    EXPECT_EQ(memcmp(data.iov_base, first_dup, 4), 0);
  }

  /* MDBX_GET_BOTH: both arguments are the sought pair, the key argument stays. */
  {
    char sought[4] = {'A', 0, 0, 0};
    MDBX_val key{key_buffer, sizeof(key_buffer) - 1};
    data = MDBX_val{sought, 4};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_BOTH), MDBX_SUCCESS);
    expect_key_arg_untouched(key, key_buffer, kSeekKey, sizeof(kSeekKey) - 1);
    EXPECT_EQ(memcmp(data.iov_base, first_dup, 4), 0);
  }

  /* MDBX_GET_BOTH_RANGE: the data is updated with the value found, the key argument stays. */
  {
    char sought[4] = {'A', 0, 0, 0};
    MDBX_val key{key_buffer, sizeof(key_buffer) - 1};
    data = MDBX_val{sought, 4};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_BOTH_RANGE), MDBX_SUCCESS);
    expect_key_arg_untouched(key, key_buffer, kSeekKey, sizeof(kSeekKey) - 1);
    EXPECT_EQ(memcmp(data.iov_base, first_dup, 4), 0);
  }

  /* MDBX_PREV_MULTIPLE: two forward steps land the inner cursor on the second
   * dupfix page, the backward step fetches the previous page's batch - and
   * the key argument stays as passed, although the cursor carries "k1". The
   * key is not read here, so the sentinel differs from the real key in both
   * length and bytes, and all three checks (address, length, bytes) tell. */
  {
    char sentinel[8];
    memcpy(sentinel, kSentinel, sizeof(sentinel));
    MDBX_val key{sentinel, sizeof(sentinel)};
    data = MDBX_val{nullptr, 0};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS);
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_NEXT_MULTIPLE), MDBX_SUCCESS);
    key = MDBX_val{sentinel, sizeof(sentinel)};
    data = MDBX_val{nullptr, 0};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_PREV_MULTIPLE), MDBX_SUCCESS);
    expect_key_arg_untouched(key, sentinel, kSentinel, sizeof(sentinel));
    EXPECT_GT(data.iov_len, 4u);
    EXPECT_EQ(data.iov_len % 4, 0u);
  }

  /* The same contract through the C++ API: the move_result of a key-leaving
   * operation holds the very key passed to the operation, and the value
   * carries the fetched batch. */
  {
    char passed[8];
    memcpy(passed, kSentinel, sizeof(passed));
    const mdbx::slice passed_key(passed, sizeof(passed));
    EXPECT_EQ(cursor.next_multiple_samelength(false).done, true);
    const mdbx::cursor::move_result result =
        cursor.move(mdbx::cursor::move_operation::batch_samelength_previous, passed_key, true);
    EXPECT_EQ(result.key, passed_key);
    EXPECT_GT(result.value.length(), 4u);
    EXPECT_EQ(result.value.length() % 4, 0u);
  }

  /* The control: MDBX_SET_RANGE updates the key argument with the key found,
   * pointing into the database, and the caller's buffer stays intact. */
  {
    char control_buffer[] = "j";
    MDBX_val key{control_buffer, sizeof(control_buffer) - 1};
    data = MDBX_val{nullptr, 0};
    ASSERT_EQ(mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET_RANGE), MDBX_SUCCESS);
    EXPECT_NE(key.iov_base, reinterpret_cast<void *>(control_buffer));
    EXPECT_EQ(key.iov_len, sizeof(kSeekKey) - 1);
    EXPECT_EQ(memcmp(key.iov_base, kSeekKey, sizeof(kSeekKey) - 1), 0);
    EXPECT_EQ(memcmp(control_buffer, "j", 1), 0);
  }

  cursor.close();
  ASSERT_NO_THROW(txn.abort());
}

} // namespace
