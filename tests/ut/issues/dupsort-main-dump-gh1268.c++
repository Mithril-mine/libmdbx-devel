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

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/1268:
 * in the `mdbx_dump -a` (and `-r -a`) enumeration of MAIN a database whose
 * main table is DUPSORT lost all of its data silently with exit 0. A
 * DUPSORT main table cannot carry named tables (the engine's own mixing
 * rule - `dbi_open_locked()` refuses such opens), so every MAIN record is
 * raw data; but the scan's probe-every-key classification depended on
 * which refusal leg the engine took: the ACCEDE probe of a raw record
 * answers MDBX_INCOMPATIBLE (classified as raw) unless the
 * MDBX_ENABLE_DBI_LOCKFREE fastpath is compiled out - then the slowpath's
 * DUPSORT-mixing refusal answers MDBX_NOTFOUND for every key, which was
 * classified as nothing: the walk found count=0/have_raw=false, reported
 * "does not contain multiple databases" and exited 0 with a dump carrying
 * no table sections at all. The fix classifies the answer by the engine's
 * own rule instead of by the error code alone: with a DUPSORT main table
 * every "cannot open as a named table" answer (MDBX_NOTFOUND included)
 * means a raw record, so the trailing main-table section carries all the
 * records and the dump format takes them (the `dupsort=1` header line and
 * the duplicate pairs - `mdbx_load` restores a DUPSORT main table from it,
 * pinned by the round-trip legs below).
 *
 * The defect is reachable in the MDBX_ENABLE_DBI_LOCKFREE=OFF build alone:
 * with the fastpath on, the classification goes through `tbl_fetch()` and
 * answers MDBX_INCOMPATIBLE for the very same records, so these legs stay
 * green there both before and after the fix - they pin the contract across
 * the build option (an option changes cost, never semantics), and the red
 * leg of the proof is taken on a LOCKFREE=OFF build of the same tree (the
 * configuration named per the coverage-honesty rule of tests/AGENTS.md,
 * which no CI cell carries today). */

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
  expect_dump_carries_all(read_text(dumpname));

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
  expect_dump_carries_all(read_text(dumpname));

  /* the rescue leg must not lose what the plain leg dumps: the two texts
   * of the same healthy database match byte for byte */
  ASSERT_EQ(0, tool_runner::run({dump_tool, "-q", "-a", "-f", redump, dbname}));
  EXPECT_EQ(read_text(redump), read_text(dumpname)) << "the rescue and plain dumps of a healthy database must match";

  /* the round-trip of the rescue dump */
  ASSERT_EQ(0, tool_runner::run({load_tool, "-q", "-f", dumpname, restored}));
  expect_restored_matches(restored);
}

} // namespace
