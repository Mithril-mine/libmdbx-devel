/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include "tool_runner.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/1280:
 * the `mdbx_load -p` purge walk of MAIN classified only MDBX_INCOMPATIBLE as
 * the raw-record answer of its ACCEDE probe and failed on MDBX_EINVAL, while
 * `mdbx_dump -a` (since the #1235 fix) classifies both as raw: a dump may
 * carry raw MAIN records whose keys exceed the engine's per-page table-name
 * bound (dbi_open() rejects such a name with MDBX_EINVAL before it looks at
 * the record at all), which a plain `mdbx_load -f` restores but a `-p` purge
 * refused - the walk broke with the probe's EINVAL on the destination's own
 * raw records and the load exited 1 with nothing committed. The fix takes
 * the purge walk the dump probe's answer set: both answers name a key the
 * engine refuses to name a table with, so the record is a raw one - deleted
 * by the purge, then restored by the trailing MAIN section exactly as the
 * plain load restores it (one classifier per the round-trip contract). */

static const std::string dump_tool = tool_runner::tool_path("mdbx_dump");
static const std::string load_tool = tool_runner::tool_path("mdbx_load");

std::string read_text(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  /* The tool opens its output by `freopen(outname, "w", stdout)` - the text
   * mode translates LF to CRLF on Windows (the "LF, or CRLF on Windows" leg
   * of dump-truncation-gh0070) - so the LF-shaped matches below strip the
   * CR bytes first. */
  text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
  return text;
}

/* A record's bytes in the dump's bytevalue form: two lowercase hex digits
 * per byte, the line prefixed with a space. */
static std::string bytevalue_hex(const char *bytes, size_t size) {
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
mdbx::env_managed open_shape_env(const char *path) {
  return mdbx::env_managed(
      path,
      mdbx::env_managed::create_parameters().set_geometry(mdbx::geometry(-1, -1, 16 << 20)).set_file_mode_bits(0644),
      mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
}

/* The issue's reproduction shape: a named table plus two MAIN raw records
 * whose keys exceed the engine's table-name bound - one NUL-bearing, one
 * NUL-free. The length is derived from the opened env's own geometry, never
 * hard-coded (the page-size independence rule of tests/AGENTS.md), the
 * dump-a-nul-raw-keys-gh1235 derivation: the public
 * mdbx_env_get_maxkeysize_ex(_, MDBX_DUPSORT) is computed by the engine as
 * the very `leaf_nodemax - NODESIZE - sizeof(tree_t)` expression that
 * dbi_open() bounds a table name with, so it tracks the page size, and the
 * key rides strictly above the name bound while staying within MAIN's own
 * insertable-key limit, with both ends of the window asserted. */
void create_long_raw_keys_db(const char *path, std::vector<char> &long_nul_key, std::vector<char> &long_free_key) {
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

/* The restored database must hold exactly what the source's dump restores:
 * the named table with its record, and MAIN holding the named-table
 * registry record plus both raw ones with their values. */
void verify_restored_env(const char *path, const std::vector<char> &long_nul_key,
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

TEST(load_purge_longkey_gh1280, load_p_purges_over_long_keyed_raw_records) {
  const env_files_guard guard({"issue1280.mdbx", "issue1280.dump", "issue1280-restored.mdbx", "issue1280-redump.dump"});
  const char *const dbname = "issue1280.mdbx";
  const char *const dumpname = "issue1280.dump";
  const char *const restored = "issue1280-restored.mdbx";
  const char *const redumpname = "issue1280-redump.dump";
  std::vector<char> long_nul_key, long_free_key;
  create_long_raw_keys_db(dbname, long_nul_key, long_free_key);

  /* the dump must carry the over-long-keyed raw records (the #1235
   * behaviour the purge walk refused to accept): both ride the trailing
   * MAIN section, the named table keeps its own section */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = read_text(dumpname);
  ASSERT_NE(std::string::npos, text.find("database=named")) << "the named table must keep its own section";
  EXPECT_NE(std::string::npos, text.find(" " + bytevalue_hex(long_nul_key.data(), long_nul_key.size()) + "\n 6c76\n"))
      << "the over-long NUL-keyed raw record must ride the trailing section";
  EXPECT_NE(std::string::npos, text.find(" " + bytevalue_hex(long_free_key.data(), long_free_key.size()) + "\n 6676\n"))
      << "the over-long NUL-free raw record must ride the trailing section";

  /* the plain load restores them - into a fresh database and again over the
   * existing one (the legs the refusal contrast is drawn against: the same
   * dump and the same destination the `-p` run below gets) */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}))
      << "a plain load must restore the dump with the over-long-keyed raw records";
  verify_restored_env(restored, long_nul_key, long_free_key);
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}))
      << "a plain load over the existing database must accept the same dump";

  /* the purge load onto that now-existing destination (the walk runs over
   * its MAIN holding the over-long-keyed raw records, deletes them as raw,
   * and the trailing MAIN section restores them): was - the walk broke with
   * the probe's MDBX_EINVAL and the load exited 1 */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-p", "-f", dumpname, restored}))
      << "`mdbx_load -p` must purge the over-long-keyed raw records the dump emits and the plain load restores";

  /* the purge must leave exactly what the plain load leaves */
  verify_restored_env(restored, long_nul_key, long_free_key);
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", redumpname, restored}));
  EXPECT_EQ(text, read_text(redumpname)) << "the purged load must reproduce the source dump";
}

/* The classification boundary at the API's table-name limit
 * (mdbx_env_get_maxkeysize_ex(_, MDBX_DUPSORT) - the public expression of
 * leaf_nodemax - NODESIZE - sizeof(tree_t) that dbi_open() bounds a name
 * with): a name of exactly the limit's length can name a table - created,
 * opened, carried by its own dump section and kept by the purge walk's
 * probe (the probe answers MDBX_SUCCESS for it) - while a key above the
 * limit cannot name one, rides the trailing section as a raw record and
 * is deleted and restored by the purge. The shape: a table named at the
 * very limit plus one raw record above it, in one database, so a single
 * `-p` walk exercises both legs of the boundary. */
void create_at_limit_named_table_db(const char *path, std::vector<char> &limit_name, std::vector<char> &over_key) {
  mdbx::env_managed env = open_shape_env(path);

  const int name_bound = mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DUPSORT);
  const int put_bound = mdbx_env_get_maxkeysize_ex(env.handle(), MDBX_DB_DEFAULTS);
  ASSERT_GT(name_bound, 0) << "the public table-name limit must be available";
  ASSERT_GE(put_bound, name_bound) << "MAIN's own key limit must leave room above the name limit";
  limit_name.assign((size_t)name_bound, 'r');
  const size_t over_key_size = (size_t)name_bound + ((size_t)(put_bound - name_bound) + 2) / 2;
  ASSERT_GT(over_key_size, (size_t)name_bound) << "the derived key must exceed the table-name limit";
  ASSERT_LE(over_key_size, (size_t)put_bound) << "the derived key must stay insertable into MAIN";
  over_key.assign(over_key_size, 'b');

  mdbx::txn_managed txn = env.start_write();
  MDBX_val name = {limit_name.data(), limit_name.size()};
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_CREATE, &named))
      << "a name of exactly the API limit's length must be creatable";
  MDBX_val k = {(void *)"nk", 2}, v = {(void *)"nv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), named, &k, &v, MDBX_UPSERT));
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  MDBX_val rk = {over_key.data(), over_key.size()}, rv = {(void *)"fv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &rk, &rv, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(load_purge_longkey_gh1280, load_p_keeps_table_named_at_the_api_limit) {
  const env_files_guard guard(
      {"issue1280-limit.mdbx", "issue1280-limit.dump", "issue1280-limit-dest.mdbx", "issue1280-limit-redump.dump"});
  const char *const dbname = "issue1280-limit.mdbx";
  const char *const dumpname = "issue1280-limit.dump";
  const char *const dstname = "issue1280-limit-dest.mdbx";
  const char *const redumpname = "issue1280-limit-redump.dump";
  std::vector<char> limit_name, over_key;
  create_at_limit_named_table_db(dbname, limit_name, over_key);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = read_text(dumpname);

  /* the purge onto a destination holding the same shape: the at-limit
   * table is purged and re-loaded by its own section, the over-limit raw
   * record is deleted and restored by the trailing MAIN section */
  create_at_limit_named_table_db(dstname, limit_name, over_key);
  ASSERT_EQ(0, tool_runner::run({load_tool, "-p", "-f", dumpname, dstname}));

  { /* the boundary held: the at-limit table kept with its record, the
     * over-limit raw record restored, nothing more */
    mdbx::env_managed env = open_shape_env(dstname);
    mdbx::txn_managed txn = env.start_read();
    MDBX_val name = {limit_name.data(), limit_name.size()};
    MDBX_dbi named = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_DB_ACCEDE, &named))
        << "the table named at the very API limit must survive the purge";
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "the at-limit table must keep its record";
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
    MDBX_val value = {nullptr, 0};
    MDBX_val rk = {over_key.data(), over_key.size()};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &rk, &value));
    ASSERT_EQ(2u, value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, "fv", 2)) << "the over-limit raw record must be restored with its value";
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)));
    ASSERT_EQ(2u, st.ms_entries) << "MAIN must hold exactly the at-limit table's registry record and the raw one";
  }
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", redumpname, dstname}));
  EXPECT_EQ(text, read_text(redumpname)) << "the purged load must reproduce the source dump";
}

/* The append mode (`-a`, MDBX_APPEND) passes the lenient ordering
 * comparator (equal_or_greater) through the section's open: MAIN is bound
 * with the builtin comparator, so its section - the trailing one of every
 * multi-table dump - refused the open with mdbx_dbi_open_ex2() error 22,
 * and `mdbx_load -a` failed on any dump carrying a main-table section,
 * even into a fresh database. The cure passes the comparator for named
 * sections only: MAIN carries no custom comparator, so its append-mode
 * puts check the ordering with the builtin one, which the dump's sorted
 * section satisfies. */
TEST(load_purge_longkey_gh1280, load_append_mode_keeps_main_section) {
  const env_files_guard guard({"issue1280-append.mdbx", "issue1280-append.dump", "issue1280-append-restored.mdbx",
                               "issue1280-append-purged.mdbx"});
  const char *const dbname = "issue1280-append.mdbx";
  const char *const dumpname = "issue1280-append.dump";
  const char *const restored = "issue1280-append-restored.mdbx";
  const char *const purged = "issue1280-append-purged.mdbx";
  std::vector<char> long_nul_key, long_free_key;
  create_long_raw_keys_db(dbname, long_nul_key, long_free_key);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));

  /* the append load of the multi-table dump into a fresh database: was -
   * exit 1 with mdbx_dbi_open_ex2() error 22 at the trailing MAIN section */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-a", "-f", dumpname, restored}))
      << "`mdbx_load -a` must load a dump carrying a main-table section";
  verify_restored_env(restored, long_nul_key, long_free_key);

  /* re-append over the existing destination: the named section reopens and
   * the MAIN section's records append over their existing copies */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-a", "-f", dumpname, restored}))
      << "`mdbx_load -a` over the existing destination must re-append the same records";
  verify_restored_env(restored, long_nul_key, long_free_key);

  /* the purge load in the append mode: the walk purges the destination's
   * over-long raw records and the sections load with the append puts */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-p", "-a", "-f", dumpname, purged}))
      << "`mdbx_load -p -a` must load a dump carrying a main-table section";
  verify_restored_env(purged, long_nul_key, long_free_key);
}

} // namespace
