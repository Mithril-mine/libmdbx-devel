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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include "tool_runner.h++"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/72
// A table name may contain any byte except NUL, so a name containing a newline
// made `mdbx_dump` emit a second `database=` header line (routing the restore
// into a different table) and leaked control/escape sequences into the
// terminal through `mdbx_dump -l` and `mdbx_stat -a`. Listing/stat print a
// sanitized name, and `mdbx_load` rejects a `database=` header value that
// contains control characters. The dump side first refused such tables; since
// the VERSION=4 grammar of https://github.com/Mithril-mine/libmdbx-devel/issues/1291
// it represents them (the `database-len=` + hex `database=` marked pair), and
// an older mdbx_load refuses such a dump loudly at its VERSION check.

static const std::string dump_tool = tool_runner::tool_path("mdbx_dump");
static const std::string load_tool = tool_runner::tool_path("mdbx_load");
static const std::string stat_tool = tool_runner::tool_path("mdbx_stat");

static void remove_env(const char *path) {
  try {
    mdbx::env::remove(path);
  } catch (const mdbx::error &) {
  }
  remove(path);
}

/* Creates a database whose named table contains a newline byte. */
static void create_hostile_db(const char *path) {
  /* A modest 16 MiB upper bound (the overwrite_live_dest_gh0058/59/71 idiom): the default
   * ~8 GiB geometry cannot be mapped by the spawned tools in the ASan cells
   * (the sanitizer's shadow accounting), and the table-name sanitization
   * under test does not depend on the size. */
  mdbx::env_managed env(
      path,
      mdbx::env_managed::create_parameters().set_geometry(mdbx::geometry(-1, -1, 16 << 20)).set_file_mode_bits(0644),
      mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
  MDBX_dbi sub = 0;
  const char hostile_name[] = {'x', '\n', 'y', 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), hostile_name, MDBX_CREATE, &sub));
  MDBX_val key = {(void *)"k1", 2}, data = {(void *)"v1", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), sub, &key, &data, MDBX_UPSERT));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}

static int run_tool(const std::vector<std::string> &args, const char *stdout_file = nullptr) {
  return tool_runner::run(args, nullptr, stdout_file);
}

TEST(control_char_names_gh0072, dump_represents_control_char_table_name_as_v4) {
  const env_files_guard guard({"issue72.mdbx", "issue72-v4.dump", "issue72-v4-restored.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const dbname = "issue72.mdbx";
  const char *const dumpname = "issue72-v4.dump";
  const char *const restored = "issue72-v4-restored.mdbx";
  remove_env(dbname);
  create_hostile_db(dbname);

  /* Superseded by the VERSION=4 grammar of
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1291 (the
   * dump-v4-name-safe-set anchor): a name with a newline (or any other
   * control byte) can no longer break the header format - the dump
   * represents it by the marked pair `database-len=` + the lowercase hex
   * of the name's bytes, and an older mdbx_load refuses such a file
   * loudly at its VERSION check. `x` + LF + `y` is 3 bytes: 780a79. */
  ASSERT_EQ(0, run_tool({dump_tool, "-q", "-a", "-f", dumpname, dbname}))
      << "dumping a table with a control-character name must represent it, not fail";
  {
    std::ifstream in(dumpname, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    EXPECT_NE(std::string::npos, text.find("VERSION=4\n")) << "an unrepresentable name makes the file a VERSION=4 one";
    EXPECT_NE(std::string::npos, text.find("database-len=3\ndatabase=780a79\n"))
        << "the marked pair must carry the newline-named table: " << text;
  }
  /* the round-trip: the restored table answers under its exact name */
  ASSERT_EQ(0, run_tool({load_tool, "-q", "-f", dumpname, restored}));
  {
    /* the idiom of create_hostile_db above: an explicit modest upper
     * bound, since the dump carries the geometry to mdbx_load anyway */
    mdbx::env_managed env(
        restored,
        mdbx::env_managed::create_parameters().set_geometry(mdbx::geometry(-1, -1, 16 << 20)).set_file_mode_bits(0644),
        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_read();
    const char newline_name[] = {'x', '\n', 'y'};
    MDBX_val name = {(void *)newline_name, sizeof(newline_name)};
    MDBX_dbi sub = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open2(txn.handle(), &name, MDBX_DB_ACCEDE, &sub));
    MDBX_stat st;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_stat(txn.handle(), sub, &st, sizeof(st)));
    ASSERT_EQ(1u, st.ms_entries) << "the newline-named table must be restored with its record";
    ASSERT_NO_THROW(txn.abort());
    ASSERT_NO_THROW(env.close());
  }

  remove(dumpname);
  remove_env(restored);
  remove_env(dbname);
}

TEST(control_char_names_gh0072, dump_list_sanitizes_control_chars) {
  const env_files_guard guard({"issue72.mdbx", "issue72-list.mdbx", "issue72-stat.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const dbname = "issue72-list.mdbx";
  const char *const outname = "issue72-list.txt";
  remove_env(dbname);
  remove(outname);
  create_hostile_db(dbname);

  ASSERT_EQ(run_tool({dump_tool, "-l", "-f", outname, dbname}), 0);

  {
    std::ifstream in(outname);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(std::string::npos, text.find("x?y")) << "the control characters must be sanitized";
  }

  remove(outname);
  remove_env(dbname);
}

TEST(control_char_names_gh0072, stat_sanitizes_control_chars) {
  const env_files_guard guard({"issue72.mdbx", "issue72-list.mdbx", "issue72-stat.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const dbname = "issue72-stat.mdbx";
  const char *const outname = "issue72-stat.txt";
  remove_env(dbname);
  remove(outname);
  create_hostile_db(dbname);

  ASSERT_EQ(run_tool({stat_tool, "-a", dbname}, outname), 0);

  {
    std::ifstream in(outname);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(std::string::npos, text.find("Status of x?y")) << "the control characters must be sanitized";
  }

  remove(outname);
  remove_env(dbname);
}

TEST(control_char_names_gh0072, load_rejects_control_char_name) {
  const env_files_guard guard({"issue72.mdbx", "issue72-list.mdbx", "issue72-stat.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const char *const dumpname = "issue72.dump";
  const char *const loadname = "issue72.load";
  remove_env(loadname);
  remove(dumpname);

  /* A `database=` header value containing a control character (a tab here)
   * must be rejected instead of being used to select the target table. */
  const char *const dump_text = "VERSION=3\n"
                                "format=print\n"
                                "type=btree\n"
                                "duplicates=0\n"
                                "database=evil\tb\n"
                                "HEADER=END\n"
                                " k1\n"
                                " v1\n"
                                "DATA=END\n";
  {
    std::ofstream out(dumpname, std::ios::binary);
    const size_t len = strlen(dump_text);
    out.write(dump_text, (std::streamsize)len);
  }

  EXPECT_NE(run_tool({load_tool, "-f", dumpname, loadname}), 0)
      << "a header with a control-character name must be rejected";

  remove(dumpname);
  remove_env(loadname);
}

} // namespace
