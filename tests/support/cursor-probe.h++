/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// \file Shared helpers of the issue units that drive a cursor through the readable end-of-data park.

#pragma once

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>

/* Shared helpers of the issue units that drive a cursor through the readable end-of-data park (the
 * state `E` of docs/engineering/cursor-mechanics.md): the MDBX_val/string bridges, a checked put,
 * the local-env opener and the park's premises helper. Extracted from the verbatim duplicates of
 * prev-after-next-miss-gh0966/missed-backward-keeps-eof-gh0967. */

namespace cursor_probe {

inline MDBX_val val_of(const char *text) { return MDBX_val{const_cast<char *>(text), strlen(text)}; }
inline MDBX_val val_of(const std::string &s) { return MDBX_val{const_cast<char *>(s.data()), s.size()}; }
/* An MDBX_val borrows its buffer: an rvalue std::string would dangle by the following call. */
inline MDBX_val val_of(const std::string &&) = delete;

inline std::string text_of(const MDBX_val &v) { return std::string((const char *)v.iov_base, v.iov_len); }

/* The caller owns the key and value buffers for the whole call: named strings, not temporaries. */
inline void must_put(MDBX_txn *txn, MDBX_dbi dbi, const std::string &k, const std::string &v) {
  MDBX_val key = val_of(k), data = val_of(v);
  ASSERT_EQ(mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT), MDBX_SUCCESS);
}

/* The issues' local environment: a file-mode-0640 env with enough maps for the units' tables. */
inline mdbx::env_managed open_env(const char *name) {
  return mdbx::env_managed(name, mdbx::env_managed::create_parameters().set_file_mode_bits(0640),
                           mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);
}

/* Positions the cursor exactly on the pair, then makes the forward miss and checks the park's premises:
 * the miss answers MDBX_NOTFOUND with mdbx_cursor_eof() true and the parked position kept readable on the
 * same pair - the state the contract speaks about. */
inline void park_by_miss(MDBX_cursor *mc, const std::string &key, const std::string &value, MDBX_cursor_op miss_op) {
  MDBX_val k = val_of(key), d = val_of(value);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_BOTH), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS);
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), value);
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, miss_op), MDBX_NOTFOUND) << "the forward step misses past the end";
  EXPECT_TRUE(mdbx_cursor_eof(mc)) << "the cursor is logically at the end of data";
  k.iov_len = d.iov_len = 0;
  ASSERT_EQ(mdbx_cursor_get(mc, &k, &d, MDBX_GET_CURRENT), MDBX_SUCCESS)
      << "the eof-soft park keeps the position readable";
  EXPECT_EQ(text_of(k), key);
  EXPECT_EQ(text_of(d), value);
}

} // namespace cursor_probe
