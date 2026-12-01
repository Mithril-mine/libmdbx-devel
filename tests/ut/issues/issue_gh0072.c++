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

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include "tool_runner.h"
#include <gtest/gtest.h>

#include "../test-env.h++"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/72
// A table name may contain any byte except NUL, so a name containing a newline
// made `mdbx_dump` emit a second `database=` header line (routing the restore
// into a different table) and leaked control/escape sequences into the
// terminal through `mdbx_dump -l` and `mdbx_stat -a`. Dumping such a table is
// now refused, listing/stat print a sanitized name, and `mdbx_load` rejects a
// `database=` header value that contains control characters.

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
  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_maxdbs(env, 8));
  /* A modest 16 MiB upper bound (the overwrite_live_dest_gh0058/59/71 idiom): the default
   * ~8 GiB geometry cannot be mapped by the spawned tools in the ASan cells
   * (the sanitizer's shadow accounting), and the table-name sanitization
   * under test does not depend on the size. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env, -1, -1, 16 << 20, -1, -1, -1));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, path, MDBX_NOSUBDIR, 0644));

  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_db_flags_t(0), &dbi));
  MDBX_dbi sub = 0;
  const char hostile_name[] = {'x', '\n', 'y', 0};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, hostile_name, MDBX_CREATE, &sub));
  MDBX_val key = {(void *)"k1", 2}, data = {(void *)"v1", 2};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, sub, &key, &data, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
  mdbx_env_close(env);
}

static int run_tool(const std::vector<std::string> &args, const char *stdout_file = nullptr) {
  return tool_runner::run(args, nullptr, stdout_file);
}

TEST(control_char_names_gh0072, dump_refuses_control_char_table_name) {
  const env_files_guard guard({"issue72.mdbx", "issue72-list.mdbx", "issue72-stat.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *const dbname = "issue72.mdbx";
  remove_env(dbname);
  create_hostile_db(dbname);

  EXPECT_NE(run_tool({dump_tool, "-a", dbname}), 0) << "dumping a table whose name breaks the header format must fail";

  remove_env(dbname);
}

TEST(control_char_names_gh0072, dump_list_sanitizes_control_chars) {
  const env_files_guard guard({"issue72.mdbx", "issue72-list.mdbx", "issue72-stat.mdbx"});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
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
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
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
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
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