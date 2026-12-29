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

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/1235:
 * in the `mdbx_dump -a` enumeration of MAIN a record whose key contains an
 * embedded NUL was skipped before the ACCEDE probe that sets the `have_raw`
 * flag, so a MAIN holding only such raw records never emitted the trailing
 * MAIN section - the records were lost silently with the successful exit,
 * and `mdbx_load` of such a dump restored a database without them. The fix
 * probes every MAIN key as a table name (the `mdbx_dbi_open_ex2()` ACCEDE
 * probe, as the `mdbx_load` purge walk does), so such a record is always
 * classified by the engine's own answer: a raw MAIN record answers
 * MDBX_INCOMPATIBLE - or MDBX_EINVAL for a key longer than the engine's
 * table-name bound, which `dbi_open()` rejects before looking at the
 * record at all - and rides the trailing MAIN section. The named tables'
 * sections are emitted only after the whole scan, so the file's format is
 * uniform from its first line. A table whose NAME carries an embedded NUL
 * is accepted by the engine (`mdbx_dbi_open2()` takes the name as a
 * slice); the dump format represents such names since the VERSION=4
 * grammar of https://github.com/Mithril-mine/libmdbx-devel/issues/1291
 * (the `database-len=` + hex `database=` pair, which superseded the
 * former NUL-named refusal - the old tools refuse a VERSION=4 dump
 * loudly at their VERSION check): the legs below pin the representation
 * and the byte-exact round-trip. The dump format and the load side carry
 * NUL-keyed records fine (the load-side sibling was fixed by the
 * load-nul-byte-silent-truncation of
 * https://github.com/Mithril-mine/libmdbx-devel/issues/485). */

static const std::string dump_tool = tool_runner::tool_path("mdbx_dump");
static const std::string load_tool = tool_runner::tool_path("mdbx_load");

/* The MAIN raw record under test: the key embeds a NUL, the bytevalue dump
 * renders it as "72006b". */
static const char raw_main_key[] = {'r', '\0', 'k'};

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

/* The issue's reproduction shape: a named table plus one MAIN raw record
 * whose key embeds a NUL - no NUL-free raw record in MAIN. */
void create_shape_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);

  mdbx::txn_managed txn = env.start_write();
  /* the named table with one record */
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_CREATE, &named));
  MDBX_val k = {(void *)"nk", 2}, v = {(void *)"nv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), named, &k, &v, MDBX_UPSERT));
  /* the MAIN raw record whose key embeds a NUL */
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  MDBX_val rk = {(void *)raw_main_key, sizeof(raw_main_key)}, rv = {(void *)"rv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &rk, &rv, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dump_a_nul_raw_keys_gh1235, dump_a_emits_and_reloads_nul_keyed_main_records) {
  const env_files_guard guard({"issue1235.mdbx", "issue1235.dump", "issue1235-restored.mdbx"});
  const char *const dbname = "issue1235.mdbx";
  const char *const dumpname = "issue1235.dump";
  const char *const restored = "issue1235-restored.mdbx";
  create_shape_db(dbname);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));

  /* the named table's own section is present */
  const std::string text = read_text(dumpname);
  ASSERT_NE(std::string::npos, text.find("database=named")) << "the named table must keep its own section";

  /* the trailing MAIN section must carry the NUL-keyed raw record: the key
   * and the value in the bytevalue hex form, the section's header carries no
   * `database=` line (it names the main table, see mdbx_load) */
  EXPECT_NE(std::string::npos, text.find(" 72006b\n 7276\n"))
      << "the trailing MAIN section must carry the NUL-keyed raw record";

  /* the round-trip: `mdbx_load` of the dump restores the record into MAIN */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
    MDBX_val rk = {(void *)raw_main_key, sizeof(raw_main_key)}, value = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &rk, &value));
    ASSERT_EQ(2u, value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, "rv", 2)) << "the NUL-keyed record must be restored with its value";
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)));
    /* MAIN holds exactly what the source's MAIN held: the named table's own
     * registry record (a named table is a MAIN record) and the restored
     * NUL-keyed raw record - nothing more, nothing less. */
    ASSERT_EQ(2u, st.ms_entries) << "MAIN must hold exactly the named-table registry record and the restored raw one";
    MDBX_dbi named = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "named", MDBX_DB_ACCEDE, &named));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "the named table must be restored in its own section";
  }
}

/* The NUL-named table: a table literally named `na` + NUL + `me` (5 bytes,
 * no terminator - the slice name mdbx_dbi_open2() carries verbatim), with
 * one record. */
static const char nul_table_name[] = {'n', 'a', '\0', 'm', 'e'};

void create_nul_named_table_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);

  mdbx::txn_managed txn = env.start_write();
  MDBX_val name = {(void *)nul_table_name, sizeof(nul_table_name)};
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_CREATE, &named));
  MDBX_val k = {(void *)"nk", 2}, v = {(void *)"nv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), named, &k, &v, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dump_a_nul_raw_keys_gh1235, dump_a_represents_nul_named_table_as_v4) {
  const env_files_guard guard({"issue1235-nulname.mdbx", "issue1235-nulname.dump", "issue1235-nulname-restored.mdbx",
                               "issue1235-nulname-redump.dump"});
  const char *const dbname = "issue1235-nulname.mdbx";
  const char *const dumpname = "issue1235-nulname.dump";
  const char *const restored = "issue1235-nulname-restored.mdbx";
  const char *const redump = "issue1235-nulname-redump.dump";
  create_nul_named_table_db(dbname);

  /* The VERSION=4 grammar (the dump-v4-name-safe-set anchor of
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1291) supersedes
   * the former refusal: the dump must succeed and represent the NUL-named
   * table by the marked pair (`database-len=` + the name's bytes as
   * lowercase hex), never exit 0 with the table silently lost (the
   * unfixed tool's behaviour) and never refuse (the interim behaviour).
   * `na` + NUL + `me` is 5 bytes: 6e61006d65. */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = read_text(dumpname);
  EXPECT_NE(std::string::npos, text.find("VERSION=4\n")) << "an unrepresentable name makes the file a VERSION=4 one";
  EXPECT_NE(std::string::npos, text.find("database-len=5\ndatabase=6e61006d65\n"))
      << "the marked pair must carry the NUL-named table: " << text;

  /* the round-trip: `mdbx_load` of the v4 dump restores the table under
   * its exact NUL-bearing name, and the re-dump is byte-identical */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_val name = {(void *)nul_table_name, sizeof(nul_table_name)};
    MDBX_dbi named = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_DB_ACCEDE, &named));
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "the NUL-named table must be restored with its record";
    MDBX_val k = {(void *)"nk", 2}, value = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), named, &k, &value));
    ASSERT_EQ(2u, value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, "nv", 2)) << "the record must be restored with its value";
  }
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", redump, restored}));
  {
    const std::string again = read_text(redump);
    ASSERT_EQ(text, again) << "the re-dump of the restored database must be the same v4 text";
  }
}

/* The over-long raw keys: MAIN records whose keys exceed the engine's
 * table-name bound (dbi_open() rejects such a name with MDBX_EINVAL before
 * looking at the record) - one with a NUL at offset 1, one NUL-free - plus
 * the named table. Both raw records must ride the trailing section, not
 * break the dump: the base lost the NUL-keyed one silently and failed the
 * dump with a spurious EINVAL on the NUL-free one.
 *
 * The length is derived from the opened env's own geometry, never
 * hard-coded (the page-size independence rule of tests/AGENTS.md): the
 * public mdbx_env_get_maxkeysize_ex(_, MDBX_DUPSORT) is computed by
 * the engine as the very `leaf_nodemax - NODESIZE - sizeof(tree_t)`
 * expression that dbi_open() bounds a table name with (the TABLE_NAME_MAX
 * note in src/cogs.h), so it tracks the page size: a 1990-byte key was
 * over-long only for the 4 KiB pages, on the 16 KiB ones (macOS arm64) the
 * bound is ~8 KiB and the MDBX_EINVAL leg was never exercised. The margin
 * is the half of the gap to MAIN's own key limit - the
 * mdbx_env_get_maxkeysize_ex(_, MDBX_DB_DEFAULTS) flavour, the bound a
 * plain record key must stay within to be insertable - so the derived key
 * rides strictly above the name bound with the other half of the window in
 * reserve. Both ends of the window are asserted, making the leg's premise
 * checked, not assumed; no numeric floor is applied, as it could only fire
 * where it would break the insertability premise (a sub-4KiB default page
 * size, which no supported host has). */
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
  /* The premise in situ: the derived keys are refused as table names -
   * the `name->iov_len > leaf_nodemax - NODESIZE - sizeof(tree_t)` gate
   * of dbi_open() answers MDBX_EINVAL before any lookup - not merely
   * above the public bound. The MDBX_EINVAL classification leg of the
   * dump's probe (the over-long-key disjunct of the scan in `dump.c`) is
   * thereby observed to fire for the very keys this shape derives, and
   * the check goes red the day the public bound and the engine's actual
   * gate diverge (the follow-up of
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1289). */
  MDBX_val probe_key = {long_nul_key.data(), long_nul_key.size()};
  MDBX_dbi probed = 0;
  ASSERT_EQ(MDBX_EINVAL, mdbx_dbi_open2(txn.handle(), &probe_key, MDBX_DB_ACCEDE, &probed))
      << "the derived NUL-keyed key must be refused as a table name in situ";
  probe_key.iov_base = long_free_key.data();
  ASSERT_EQ(MDBX_EINVAL, mdbx_dbi_open2(txn.handle(), &probe_key, MDBX_DB_ACCEDE, &probed))
      << "the derived NUL-free key must be refused as a table name in situ";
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

TEST(dump_a_nul_raw_keys_gh1235, dump_a_emits_over_long_raw_keys) {
  const env_files_guard guard({"issue1235-long.mdbx", "issue1235-long.dump", "issue1235-long-restored.mdbx"});
  const char *const dbname = "issue1235-long.mdbx";
  const char *const dumpname = "issue1235-long.dump";
  const char *const restored = "issue1235-long-restored.mdbx";
  std::vector<char> long_nul_key, long_free_key;
  create_long_raw_keys_db(dbname, long_nul_key, long_free_key);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = read_text(dumpname);
  ASSERT_NE(std::string::npos, text.find("database=named")) << "the named table must keep its own section";
  EXPECT_NE(std::string::npos, text.find(" " + bytevalue_hex(long_nul_key.data(), long_nul_key.size()) + "\n 6c76\n"))
      << "the over-long NUL-keyed raw record must ride the trailing section";
  EXPECT_NE(std::string::npos, text.find(" " + bytevalue_hex(long_free_key.data(), long_free_key.size()) + "\n 6676\n"))
      << "the over-long NUL-free raw record must ride the trailing section";

  /* and mdbx_load restores both raw records */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
    MDBX_val rk = {long_nul_key.data(), long_nul_key.size()}, value = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &rk, &value));
    ASSERT_EQ(2u, value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, "lv", 2)) << "the over-long NUL-keyed record must be restored with its value";
    MDBX_val fk = {long_free_key.data(), long_free_key.size()};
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
    ASSERT_EQ(1u, st.ms_entries) << "the named table must be restored in its own section";
  }
}

/* The atomic refusal shape: the dumpable named table `alpha` (its section
 * would be written first) plus the NUL-named `z` + NUL + `me` table. */
void create_alpha_and_nul_named_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi alpha = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "alpha", MDBX_CREATE, &alpha));
  MDBX_val k = {(void *)"ak", 2}, v = {(void *)"av", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), alpha, &k, &v, MDBX_UPSERT));
  static const char z_nul_me[] = {'z', '\0', 'm', 'e'};
  MDBX_val name = {(void *)z_nul_me, sizeof(z_nul_me)};
  MDBX_dbi named = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_CREATE, &named));
  MDBX_val zk = {(void *)"zk", 2}, zv = {(void *)"zv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), named, &zk, &zv, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dump_a_nul_raw_keys_gh1235, dump_a_v4_covers_every_table_completely) {
  const env_files_guard guard({"issue1235-atomic.mdbx", "issue1235-atomic.dump", "issue1235-atomic-restored.mdbx"});
  const char *const dbname = "issue1235-atomic.mdbx";
  const char *const dumpname = "issue1235-atomic.dump";
  const char *const restored = "issue1235-atomic-restored.mdbx";
  create_alpha_and_nul_named_db(dbname);

  /* the representation must be complete: with the NUL-named table present
   * every section is a VERSION=4 one carrying the marked pair (no mixing
   * of plain and marked names inside one file), and `mdbx_load` restores
   * both tables - neither is lost (the interim refusal's concern, now
   * moot, was a partial dump that silently dropped one table) */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = read_text(dumpname);
  EXPECT_EQ(std::string::npos, text.find("VERSION=3\n")) << "a v4 file must not mix v3 sections: " << text;
  EXPECT_NE(std::string::npos, text.find("database-len=5\ndatabase=616c706861\n"))
      << "alpha must carry the marked pair too (uniform v4): " << text;
  EXPECT_NE(std::string::npos, text.find("database-len=4\ndatabase=7a006d65\n"))
      << "the NUL-named table must carry the marked pair: " << text;

  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi alpha = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "alpha", MDBX_DB_ACCEDE, &alpha));
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), alpha, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "alpha must be restored";
    static const char z_nul_me[] = {'z', '\0', 'm', 'e'};
    MDBX_val name = {(void *)z_nul_me, sizeof(z_nul_me)};
    MDBX_dbi named = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_DB_ACCEDE, &named));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), named, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "the NUL-named table must be restored";
  }
}

/* The raw-heavy shape: a MAIN holding 2000 NUL-free raw records, every one
 * of which the scan's probe used to log an engine NOTICE for. */
void create_raw_heavy_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &main_dbi));
  char key[16];
  for (unsigned i = 0; i < 2000; ++i) {
    std::snprintf(key, sizeof(key), "raw%06u", i);
    MDBX_val k = {key, strlen(key)}, v = {(void *)"vv", 2};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &k, &v, MDBX_UPSERT));
  }
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dump_a_nul_raw_keys_gh1235, dump_a_q_keeps_stderr_quiet) {
  const env_files_guard guard({"issue1235-heavy.mdbx", "issue1235-heavy.dump", "issue1235-heavy.err"});
  const char *const dbname = "issue1235-heavy.mdbx";
  const char *const dumpname = "issue1235-heavy.dump";
  const char *const errname = "issue1235-heavy.err";
  create_raw_heavy_db(dbname);

  /* `-q` must keep the engine's per-raw-key NOTICEs out of stderr: the
   * scan raises the logging threshold around the probe walk (the
   * mdbx_load purge walk's guard), so a raw-heavy MAIN dumps silently even
   * in a DEBUG build */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}, nullptr, nullptr, errname));
  const std::string err = read_text(errname);
  EXPECT_EQ(std::string::npos, err.find("tbl_fetch")) << "-q must keep the engine notices out of stderr: " << err;
  /* sanity: the trailing MAIN section carries the records */
  const std::string text = read_text(dumpname);
  EXPECT_NE(std::string::npos, text.find(" 726177303030303030\n 7676\n")) << "the first raw record must be dumped";
}

} // namespace
