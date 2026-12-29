/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#pragma once

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

/* Shared shapes and helpers of the tool-based round-trip tests (the
 * mdbx_dump/mdbx_load units of tests/ut/issues): one copy per predicate,
 * never hand-copies - the tools' own classifier drifted between its
 * hand-copies and caused #1235 and #1280. */
namespace tool_shapes {

/* The tool opens its output by `freopen(outname, "w", stdout)` - the text
 * mode translates LF to CRLF on Windows (the "LF, or CRLF on Windows" leg
 * of dump-truncation-gh0070) - so the LF-shaped matches strip the CR bytes
 * first. */
inline std::string read_text(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
  return text;
}

/* A record's bytes in the dump's bytevalue form: two lowercase hex digits
 * per byte, the line prefixed with a space. */
inline std::string bytevalue_hex(const char *bytes, size_t size) {
  static const char digits[] = "0123456789abcdef";
  std::string hex;
  hex.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    hex.push_back(digits[(bytes[i] >> 4) & 15]);
    hex.push_back(digits[bytes[i] & 15]);
  }
  return hex;
}

/* The shape under test opens with a modest 16 MiB upper bound (the
 * overwrite_live_dest_gh0058/59/71/72 idiom): the default ~8 GiB geometry
 * cannot be mapped by the spawned tools in the ASan cells (the sanitizer's
 * shadow accounting), and every shape here holds tiny records. */
inline mdbx::env_managed open_shape_env(const char *path) {
  return mdbx::env_managed(
      path,
      mdbx::env_managed::create_parameters().set_geometry(mdbx::geometry(-1, -1, 16 << 20)).set_file_mode_bits(0644),
      mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
}

/* MAIN raw records whose keys exceed the engine's table-name bound
 * (dbi_open() rejects such a name with MDBX_EINVAL before looking at the
 * record) - one with a NUL at offset 1, one NUL-free - insertable into
 * MAIN itself. The length is derived from the opened env's own geometry,
 * never hard-coded (the page-size independence rule of tests/AGENTS.md):
 * the public mdbx_env_get_maxkeysize_ex(_, MDBX_DUPSORT) is computed by
 * the engine as the very `leaf_nodemax - NODESIZE - sizeof(tree_t)`
 * expression that dbi_open() bounds a table name with (the TABLE_NAME_MAX
 * note in src/cogs.h), so it tracks the page size; the margin is the half
 * of the gap to MAIN's own key limit - the
 * mdbx_env_get_maxkeysize_ex(_, MDBX_DB_DEFAULTS) flavour, the bound a
 * plain record key must stay within to be insertable - so the derived key
 * rides strictly above the name bound with the other half of the window
 * in reserve. Both ends of the window are asserted, making the shape's
 * premise checked, not assumed. */
inline void create_long_raw_keys_db(const char *path, std::vector<char> &long_nul_key,
                                    std::vector<char> &long_free_key) {
  mdbx::env_managed env = open_shape_env(path);

  const int name_bound = mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DUPSORT);
  const int put_bound = mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DB_DEFAULTS);
  ASSERT_GT(name_bound, 0) << "the public table-name bound must be available";
  ASSERT_GE(put_bound, name_bound) << "MAIN's own key limit must leave room above the name bound";
  const size_t long_key_size = (size_t)name_bound + ((size_t)(put_bound - name_bound) + 2) / 2;
  ASSERT_GT(long_key_size, (size_t)name_bound) << "the derived key must exceed the table-name bound";
  ASSERT_LE(long_key_size, (size_t)put_bound) << "the derived key must stay insertable into MAIN";

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_CREATE, &named));
  MDBX_val k = {(void *)"nk", 2}, v = {(void *)"nv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), named, &k, &v, MDBX_UPSERT));
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  long_nul_key.assign(long_key_size, 'a');
  long_nul_key[1] = '\0';
  long_free_key.assign(long_key_size, 'b');
  {
    MDBX_val rk = {long_nul_key.data(), long_nul_key.size()}, rv = {(void *)"lv", 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &rk, &rv, MDBX_UPSERT));
  }
  {
    MDBX_val rk = {long_free_key.data(), long_free_key.size()}, rv = {(void *)"fv", 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &rk, &rv, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

/* The restored database must hold exactly what the source's dump restores
 * for the create_long_raw_keys_db() shape: the named table with its
 * record, and MAIN holding the named-table registry record plus both raw
 * ones with their values. */
inline void verify_over_long_keys_env(const char *path, const std::vector<char> &long_nul_key,
                                      const std::vector<char> &long_free_key) {
  mdbx::env_managed env = open_shape_env(path);
  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
  MDBX_val value = {nullptr, 0};
  MDBX_val rk = {(void *)long_nul_key.data(), long_nul_key.size()};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &rk, &value));
  ASSERT_EQ(2u, value.iov_len);
  ASSERT_EQ(0, memcmp(value.iov_base, "lv", 2)) << "the over-long NUL-keyed record must be restored with its value";
  MDBX_val fk = {(void *)long_free_key.data(), long_free_key.size()};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &fk, &value));
  ASSERT_EQ(2u, value.iov_len);
  ASSERT_EQ(0, memcmp(value.iov_base, "fv", 2)) << "the over-long NUL-free record must be restored with its value";
  MDBX_stat st;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)));
  ASSERT_EQ(3u, st.ms_entries)
      << "MAIN must hold exactly the named-table registry record and the two restored raw ones";
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_DB_ACCEDE, &named));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named, &st, sizeof(st)));
  ASSERT_EQ(1u, st.ms_entries) << "the named table must keep its record";
}

} // namespace tool_shapes
