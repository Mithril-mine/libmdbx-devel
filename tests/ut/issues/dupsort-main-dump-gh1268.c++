/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "dump-text.h++"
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

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/1268:
 * in the `mdbx_dump -a` (and `-r -a`) enumeration of MAIN a database whose
 * main table is DUPSORT lost all of its data silently with exit 0. A
 * DUPSORT main table cannot carry named tables (the engine's own mixing
 * rule - `dbi_open_locked()` refuses such opens), so every MAIN record is
 * raw data; but the scan classified the records by the ACCEDE probe's
 * error code alone, and the probe's answer depended on the
 * MDBX_ENABLE_DBI_LOCKFREE build option: the fastpath goes through
 * `tbl_fetch()` and answers MDBX_INCOMPATIBLE for a raw record, while the
 * slowpath's DUPSORT-mixing refusal answers MDBX_NOTFOUND for every key -
 * which was classified as nothing: the walk found count=0/have_raw=false,
 * reported "does not contain multiple databases" and exited 0 with a dump
 * carrying no table sections at all. The cure is the engine's own rule,
 * by the main table's persisted flags (the same on every build): with a
 * DUPSORT main table the scan probes nothing at all - no key is tried as
 * a table name, so no record can ride a named-table section however
 * crafted its value looks like a table descriptor - and the trailing
 * main-table section carries all the records; the dump format takes them
 * (the `dupsort=1` header line and the duplicate pairs - `mdbx_load`
 * restores a DUPSORT main table from it, pinned by the round-trip legs
 * below). Without DUPSORT the probe walk stays as it was.
 *
 * The silent loss was reachable in the MDBX_ENABLE_DBI_LOCKFREE=OFF build
 * alone: with the fastpath on, the classification answered
 * MDBX_INCOMPATIBLE for the very same records, so the first two legs stay
 * green there before the fix - they pin the contract across the build
 * option (an option changes cost, never semantics). The option-off leg is
 * carried by CI: the push-quick gate cell
 * `linux-gcc-ubuntu-latest-relwithdebinfo-cxx-on-alt-options` runs this
 * unit with MDBX_ENABLE_DBI_LOCKFREE=OFF (the win-nightly
 * `win-msvc-v145-x64-release-shared-off-mscrt-on-alt-options` and the
 * `win-cxx-v143-win2022-arm64-debug-std17-nodbifr` cells carry the option
 * too), where these legs went red on the unfixed tree (the red leg was
 * proven on a local LOCKFREE=OFF build of it: the dump exited 0 with an
 * empty output and `mdbx_load` refused the dump). The lookalike leg
 * below is the owner-decided uniformity pin: a raw record whose value is
 * shaped like a table descriptor rides the trailing section as key-value
 * data on every build. */

static const std::string dump_tool = tool_runner::tool_path("mdbx_dump");
static const std::string load_tool = tool_runner::tool_path("mdbx_load");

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

/* The issue's reproduction shape: a main table opened DUPSORT, holding raw
 * records only - `alpha` with the two duplicates `av`/`aw` (the N_DUP
 * storage, the flag that makes MAIN a DUPSORT one) and the NUL-keyed
 * `na`+NUL+`me` with `nv`. No named table can exist beside them. */
void create_dupsort_main_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT | MDBX_CREATE, &main_dbi));
  MDBX_val k = {(void *)"alpha", 5}, v = {(void *)"av", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &k, &v, MDBX_UPSERT));
  MDBX_val w = {(void *)"aw", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &k, &w, MDBX_UPSERT));
  static const char nul_key[] = {'n', 'a', '\0', 'm', 'e'};
  MDBX_val nk = {(void *)nul_key, sizeof(nul_key)}, nv = {(void *)"nv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &nk, &nv, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

/* The fullness witness shared by the legs: every record must be in the
 * dump's trailing main-table section, duplicates included - a dump missing
 * any of them is the issue's silent loss. The DUPSORT property rides the
 * section's own header (`dupsort=1`), as the dump format carries it. */
static void expect_dump_carries_all(const std::string &text) {
  EXPECT_NE(std::string::npos, text.find("dupsort=1\n"))
      << "the main-table section must carry the DUPSORT property: " << text;
  EXPECT_NE(std::string::npos, text.find(" 616c706861\n 6176\n"))
      << "the first duplicate of `alpha` must be dumped: " << text;
  EXPECT_NE(std::string::npos, text.find(" 616c706861\n 6177\n"))
      << "the second duplicate of `alpha` must be dumped: " << text;
  EXPECT_NE(std::string::npos, text.find(" 6e61006d65\n 6e76\n")) << "the NUL-keyed record must be dumped: " << text;
  EXPECT_NE(std::string::npos, text.find("HEADER=END\n")) << "a dump with no sections is the issue's silent loss";
}

/* The restored database's content witness: the round-trip through
 * `mdbx_load` must rebuild the DUPSORT main table with the same records. */
static void expect_restored_matches(const char *path) {
  mdbx::env_managed env = open_shape_env(path);
  mdbx::txn_managed txn = env.start_read();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
  unsigned flags = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_flags(txn.handle(), dbi, &flags));
  ASSERT_NE(0u, flags & MDBX_DUPSORT) << "the main table must be restored as DUPSORT";
  MDBX_val k = {(void *)"alpha", 5}, value = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k, &value));
  ASSERT_EQ(2u, value.iov_len);
  ASSERT_EQ(0, memcmp(value.iov_base, "av", 2)) << "the first duplicate must be restored with its value";
  MDBX_cursor *cursor = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.handle(), dbi, &cursor));
  MDBX_val ck = k, cv = {nullptr, 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &ck, &cv, MDBX_SET_KEY));
  size_t dups = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_count(cursor, &dups));
  ASSERT_EQ(2u, dups) << "`alpha` must be restored with both of its duplicates";
  ASSERT_EQ(2u, cv.iov_len);
  ASSERT_EQ(0, memcmp(cv.iov_base, "av", 2)) << "the first duplicate must be the sorted-first one";
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &ck, &cv, MDBX_NEXT_DUP));
  ASSERT_EQ(2u, cv.iov_len);
  ASSERT_EQ(0, memcmp(cv.iov_base, "aw", 2)) << "the second duplicate must follow";
  mdbx_cursor_close(cursor);
  static const char nul_key[] = {'n', 'a', '\0', 'm', 'e'};
  MDBX_val nk = {(void *)nul_key, sizeof(nul_key)};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &nk, &value));
  ASSERT_EQ(2u, value.iov_len);
  ASSERT_EQ(0, memcmp(value.iov_base, "nv", 2)) << "the NUL-keyed record must be restored with its value";
  MDBX_stat st;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)));
  /* ms_entries counts the rows: the two `alpha` duplicates and the
   * NUL-keyed record */
  ASSERT_EQ(3u, st.ms_entries) << "MAIN must hold exactly the rows it held";
}

TEST(dupsort_main_dump_gh1268, dump_a_carries_dupsort_main_records) {
  const env_files_guard guard({"issue1268.mdbx", "issue1268.dump", "issue1268-restored.mdbx"});
  const char *const dbname = "issue1268.mdbx";
  const char *const dumpname = "issue1268.dump";
  const char *const restored = "issue1268-restored.mdbx";
  create_dupsort_main_db(dbname);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}))
      << "the dump of a healthy DUPSORT-MAIN database must not fail";
  expect_dump_carries_all(dump_text::read(dumpname));

  /* the round-trip: `mdbx_load` of the dump restores the DUPSORT main
   * table with all its records */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  expect_restored_matches(restored);
}

TEST(dupsort_main_dump_gh1268, dump_r_a_carries_dupsort_main_records) {
  const env_files_guard guard(
      {"issue1268-r.mdbx", "issue1268-r.dump", "issue1268-r-restored.mdbx", "issue1268-r-redump.dump"});
  const char *const dbname = "issue1268-r.mdbx";
  const char *const dumpname = "issue1268-r.dump";
  const char *const restored = "issue1268-r-restored.mdbx";
  const char *const redump = "issue1268-r-redump.dump";
  create_dupsort_main_db(dbname);

  /* the issue's exact reproduction: the rescue leg of `-a` */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-r", "-a", "-f", dumpname, dbname}))
      << "the rescue dump of a healthy DUPSORT-MAIN database must not fail";
  expect_dump_carries_all(dump_text::read(dumpname));

  /* the rescue leg must not lose what the plain leg dumps: the two texts
   * of the same healthy database match byte for byte */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", redump, dbname}));
  EXPECT_EQ(dump_text::read(redump), dump_text::read(dumpname))
      << "the rescue and plain dumps of a healthy database must match";

  /* the round-trip of the rescue dump */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  expect_restored_matches(restored);
}

/* The lookalike shape (the owner-decided uniformity pin): a raw record
 * whose value is shaped like a table descriptor - 48 bytes, the layout a
 * tree_t registry entry carries - beside a plain record. No named-table
 * section may exist for it on any build: a DUPSORT main table's records
 * are key-value data, however much a value looks like a descriptor. */
void create_lookalike_db(const char *path, std::vector<unsigned char> &lookalike_value) {
  mdbx::env_managed env = open_shape_env(path);
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT | MDBX_CREATE, &main_dbi));
  lookalike_value.assign(48, 0);
  const unsigned root = 7; /* a plausible tree_t root */
  memcpy(lookalike_value.data() + 8, &root, sizeof root);
  MDBX_val k = {(void *)"lookalike", 9}, v = {lookalike_value.data(), lookalike_value.size()};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &k, &v, MDBX_UPSERT));
  MDBX_val k2 = {(void *)"plain", 5}, v2 = {(void *)"pv", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), main_dbi, &k2, &v2, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dupsort_main_dump_gh1268, dump_a_dumps_lookalike_value_as_raw) {
  const env_files_guard guard({"issue1268-look.mdbx", "issue1268-look.dump", "issue1268-look-restored.mdbx"});
  const char *const dbname = "issue1268-look.mdbx";
  const char *const dumpname = "issue1268-look.dump";
  const char *const restored = "issue1268-look-restored.mdbx";
  std::vector<unsigned char> lookalike_value;
  create_lookalike_db(dbname, lookalike_value);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", dumpname, dbname}));
  const std::string text = dump_text::read(dumpname);
  /* no named-table section: a DUPSORT main table's records are raw
   * key-value data, however much a value looks like a descriptor - the
   * same on every MDBX_ENABLE_DBI_LOCKFREE build (the fastpath would
   * have opened a crafted N_TREE node as a section, the slowpath
   * classified it raw; the scan probes nothing now) */
  EXPECT_EQ(std::string::npos, text.find("database=")) << "a DUPSORT main table must carry no named sections: " << text;
  EXPECT_NE(std::string::npos, text.find("dupsort=1\n")) << "the section must carry the DUPSORT property: " << text;
  EXPECT_NE(std::string::npos,
            text.find(" 6c6f6f6b616c696b65\n " +
                      dump_text::bytevalue_hex(lookalike_value.data(), lookalike_value.size()) + "\n"))
      << "the lookalike record must ride the trailing section with its whole value: " << text;
  EXPECT_NE(std::string::npos, text.find(" 706c61696e\n 7076\n")) << "the plain record must ride there too: " << text;

  /* the round-trip: the lookalike value is restored byte-exact into the
   * DUPSORT main table */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
    unsigned flags = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_flags(txn.handle(), dbi, &flags));
    ASSERT_NE(0u, flags & MDBX_DUPSORT) << "the main table must be restored as DUPSORT";
    MDBX_val k = {(void *)"lookalike", 9}, value = {nullptr, 0};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k, &value));
    ASSERT_EQ(lookalike_value.size(), value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, lookalike_value.data(), lookalike_value.size()))
        << "the lookalike value must be restored byte-exact";
    MDBX_val k2 = {(void *)"plain", 5};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_get(txn.handle(), dbi, &k2, &value));
    ASSERT_EQ(2u, value.iov_len);
    ASSERT_EQ(0, memcmp(value.iov_base, "pv", 2)) << "the plain record must be restored with its value";
  }
}

/* The empty DUPSORT main table: no records at all, yet the section must
 * be emitted - the `dupsort=1` header is the main table's shape, and a
 * dump that prints nothing loses it in the dump→load round-trip (the
 * unfixed walk only set `have_raw` per record, so an empty main table
 * printed "does not contain multiple databases" and dropped the flag;
 * the speed point of the external review made the walk itself
 * unnecessary). */
void create_empty_dupsort_db(const char *path) {
  mdbx::env_managed env = open_shape_env(path);
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi main_dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT | MDBX_CREATE, &main_dbi));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

TEST(dupsort_main_dump_gh1268, dump_a_carries_empty_dupsort_main) {
  const env_files_guard guard(
      {"issue1268-empty.mdbx", "issue1268-empty.dump", "issue1268-empty-restored.mdbx", "issue1268-empty.err"});
  const char *const dbname = "issue1268-empty.mdbx";
  const char *const dumpname = "issue1268-empty.dump";
  const char *const restored = "issue1268-empty-restored.mdbx";
  const char *const errname = "issue1268-empty.err";
  create_empty_dupsort_db(dbname);

  ASSERT_EQ(0, tool_runner::run({dump_tool, "-a", "-f", dumpname, dbname}, nullptr, nullptr, errname));
  const std::string text = dump_text::read(dumpname);
  EXPECT_NE(std::string::npos, text.find("dupsort=1\n"))
      << "the empty DUPSORT main table must keep its section and flag: " << text;
  EXPECT_NE(std::string::npos, text.find("DATA=END\n")) << "the section must be complete: " << text;
  EXPECT_EQ(std::string::npos, dump_text::read(errname).find("does not contain multiple databases"))
      << "a DUPSORT main table is not the no-tables shape: the flag must not be dropped";

  /* the round-trip: the restored main table is DUPSORT again */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  {
    mdbx::env_managed env = open_shape_env(restored);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_ACCEDE, &dbi));
    unsigned flags = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_flags(txn.handle(), dbi, &flags));
    ASSERT_NE(0u, flags & MDBX_DUPSORT) << "the main table must be restored as DUPSORT";
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), dbi, &st, sizeof(st)));
    ASSERT_EQ(0u, st.ms_entries) << "the restored main table must be empty";
  }
}

} // namespace
