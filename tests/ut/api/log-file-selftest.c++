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

/* The self-test of the per-operation logging owners (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`):
 * unit_log_file's failure latch and the truncate-once/append-per-process
 * semantics, the record-name derivation from the registration export (the
 * fixed-input legs and the end-to-end default-construction wiring), and
 * the engine-record routing and row shape of unit_engine_logger. The
 * explicit-path constructions run through the record_path_token defined
 * in this file - the only translation unit where the token type is
 * complete. */

#include "../../support/log-file.h++"
#include "mdbx.h++"

#include <chrono>
#include <vector>

#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/env-var-guard.h++"

#include "../../support/engine-log-file.h++"

#include "../test-env.h++"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

/* removes a file when the scope ends (the records are read before) */
struct file_remover {
  const char *path;
  explicit file_remover(const char *p) : path(p) { remove(path); }
  ~file_remover() { remove(path); }
};

std::string read_all(const char *path) {
  std::string text;
  FILE *file = fopen(path, "r");
  if (file) {
    char chunk[4096];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
      text.append(chunk, got);
    fclose(file);
  }
  return text;
}

} // namespace

/* The token of the explicit-path constructors (record_path_token declared
 * by tests/support/log-file.h++): defined here and nowhere else, at the
 * global scope where it was declared - so the explicit-path constructors
 * do not compile outside this translation unit, and the compiler enforces
 * the record-naming rule (tests/AGENTS.md, "Per-operation logging goes to
 * a file") - there is no textual record-owner lint; check-testing-api.py
 * checks only the export. */
struct record_path_token {};

/* A path inside a non-existent directory: the first open fails and latches -
 * the owner reports "cannot open" once to stderr, the writes become no-ops,
 * operator bool() goes false, and no re-open is attempted. */
TEST(log_file_selftest, open_failure_latches) {
  unit_log_file record("log-file-selftest-nodir/x.log", {});
  record.line("must not be written");
  EXPECT_FALSE(static_cast<bool>(record));
}

/* A write that fails latches too: the buffered tail is reported at close,
 * the file is closed (never re-opened), operator bool() goes false. The
 * /dev/full device exists on Linux only - the fopen probe is the gate. */
TEST(log_file_selftest, write_failure_latches) {
  FILE *const probe = fopen("/dev/full", "wb");
  if (!probe) {
    GTEST_SKIP() << "no /dev/full on this system";
  } else {
    fclose(probe);
  }
  unit_log_file record("/dev/full", {});
  /* a short row stays in the 1 MB buffer: the owner is intact so far */
  record.line("a short row");
  EXPECT_TRUE(static_cast<bool>(record));
  /* the flush hits ENOSPC and the failure latches */
  record.flush();
  EXPECT_FALSE(static_cast<bool>(record));
  /* the latch: the later writes are no-ops, the owner stays failed */
  record.line("a row after the latch");
  EXPECT_FALSE(static_cast<bool>(record));
}

/* The first open of a path in the process truncates the stale record of a
 * previous run, the later instances append: the stale row is gone, both
 * writers' rows survive, and both instances are closed (an open file cannot
 * be deleted on Windows) before the file is removed. */
TEST(log_file_selftest, truncate_once_append_within_process) {
  /* a unique path per invocation: --gtest_repeat must re-pin the
   * truncate-once semantics on every iteration */
  const std::string path =
      "log-file-selftest-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".log";
  /* the stale record of a "previous run" */
  {
    FILE *file = fopen(path.c_str(), "w");
    ASSERT_NE(file, nullptr);
    fprintf(file, "the stale row of a previous run\n");
    fclose(file);
  }
  {
    unit_log_file first(path.c_str(), {});
    ASSERT_TRUE(static_cast<bool>(first));
    first.line("the first writer's row");
    first.flush();
    {
      unit_log_file second(path.c_str(), {});
      second.line("the second writer's row");
      second.flush();
    }
  }
  const std::string text = read_all(path.c_str());
  EXPECT_EQ(text.find("the stale row of a previous run"), std::string::npos)
      << "the first open of the run must truncate the stale record";
  EXPECT_NE(text.find("the first writer's row"), std::string::npos);
  EXPECT_NE(text.find("the second writer's row"), std::string::npos);
  EXPECT_EQ(0, remove(path.c_str()));
}

/* The record-name derivation, pinned with fixed inputs: the unit's own
 * name plus the `.log` suffix when the registration exported one, the
 * executable's own name otherwise - both legs of
 * unit_log_file::derive_record_name(), independent of the environment and
 * of the open path. The CI leg: a registered run carries the unit's own
 * name - the same ENVIRONMENT chain exports the timeout scale for every
 * entry it registers, so its presence marks one, and a dropped cmake
 * APPEND turns this pin red on the CI cells; a direct local run exports
 * neither and skips the leg. The whole-binary `<cluster>-full` entries of
 * the merged clusters (the add_gtest_full() helper, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/798) are the
 * second registered shape: they run every unit of the cluster in the one
 * process and export the entry's own name - the run's shared record file -
 * so the run-shape leg admits it (the export's presence, the catch of a
 * misspelled literal, holds for both shapes). */
TEST(log_file_selftest, derive_record_name_legs_and_ci_export) {
  EXPECT_EQ(unit_log_file::derive_record_name("log-file-selftest", {"/path/t_x"}), "log-file-selftest.log");
  EXPECT_EQ(unit_log_file::derive_record_name(nullptr, {"/path/t_x"}), "t_x.log");
  EXPECT_EQ(unit_log_file::derive_record_name("", {"/path/t_x"}), "t_x.log")
      << "an empty variable falls back with the unset one, as in the header";
  EXPECT_EQ(unit_log_file::derive_record_name(nullptr, {}), "")
      << "an unresolvable name stays empty: the open fails loudly - the failure contract";
  EXPECT_EQ(unit_log_file::derive_record_name(nullptr, {"/path\\t_x.exe"}), "t_x.exe.log")
      << "the basename is taken after the backslash separators too";
  EXPECT_EQ(unit_log_file::derive_record_name(nullptr, {"t_x"}), "t_x.log")
      << "a bare executable name has no separator to cut (find_last_of npos)";
  EXPECT_EQ(unit_log_file::derive_record_name(nullptr, {""}), "")
      << "an empty argv[0] stays empty: the open fails loudly - the failure contract";
  /* the CI leg: the registration's ENVIRONMENT chain exports the scale
   * for every entry it registers - its presence marks a registered run.
   * The canary reads the variable through the header's own constant: a
   * misspelled literal turns this pin red on the CI cells. */
  if (mdbx_tst_getenv("MDBX_TEST_TIMEOUT_SCALE")) {
    ASSERT_NE(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), nullptr)
        << "the ctest registration must export " << unit_log_file::kUnitNameEnv;
    const testing::UnitTest *const run = testing::UnitTest::GetInstance();
    if (run->test_to_run_count() == run->total_test_count()) {
      /* the whole-binary (unfiltered) shape: the export names the entry,
       * not this unit - it must still be present and non-empty. The counts'
       * equality is the unfiltered shape's signature only while the cluster
       * carries no gtest-level DISABLED_ test (total_test_count() counts
       * one, test_to_run_count() does not): a cluster that grows one flips
       * this leg back to the strict branch and reddens the entry - revisit
       * the check then. */
      EXPECT_STRNE(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), "")
          << "the whole-binary entry must export its own record name";
    } else {
      EXPECT_STREQ(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), "log-file-selftest");
    }
  }
}

/* The end-to-end pin of the default-construction naming: the registration
 * export is set in-process to a unique name, a default-constructed owner
 * writes a row, and the file named by the export holds it - the WIRING
 * (the default constructor -> derive_record_name() from
 * MDBX_TST_UNIT_NAME -> open) that the fixed-input pins above do not
 * reach. The saved export is restored on every exit path: the neighbor
 * pins of this suite read the variable as the registration left it. */
TEST(log_file_selftest, default_ctor_names_by_registration_end_to_end) {
  const std::string name =
      "log-file-selftest-e2e-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const std::string path = name + ".log";
  /* every exit path removes the record (tests/AGENTS.md,
   * `@anchor:tests-agents-md-hygiene`) */
  file_remover e2e_remover(path.c_str());
  /* the export is restored on every exit path - a failed ASSERT_* inside
   * the window must not leak the variable into the neighbor pins (the
   * tests/AGENTS.md support list, `@anchor:tests-agents-md-layout`,
   * names the guard) */
  const env_var_guard export_guard(unit_log_file::kUnitNameEnv);
  mdbx_tst_setenv(unit_log_file::kUnitNameEnv, name.c_str());
  {
    unit_log_file record;
    record.line("the end-to-end default-construction row");
    record.flush();
    EXPECT_TRUE(static_cast<bool>(record));
  }
  const std::string text = read_all(path.c_str());
  EXPECT_NE(text.find("the end-to-end default-construction row"), std::string::npos)
      << "the default owner must open the file named by the registration export";
}

/* The engine logger routes the engine's records into the file, one row per
 * record: the row begins with the function prefix and carries the message.
 * The "in-core database" NOTICE of a tmpfs-hosted database is deterministic
 * (osal_check_fs_incore(), the same trigger tests/AGENTS.md,
 * `@anchor:tests-agents-md-layout` documents);
 * there is no tmpfs on Windows and macOS, so the routing is pinned here and
 * on the Linux cells only. */
TEST(log_file_selftest, engine_logger_routing) {
  const std::string path = "/dev/shm/log-file-selftest-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db";
  /* removes the database, its `-lck` companion and any stale leftovers
   * (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`) */
  const env_files_guard guard({path.c_str()});
  file_remover probe_remover("/dev/shm/log-file-selftest-probe");
  FILE *const probe = fopen("/dev/shm/log-file-selftest-probe", "wb");
  if (!probe) {
    GTEST_SKIP() << "no tmpfs mount to trigger the in-core database NOTICE";
  } else {
    fclose(probe);
  }
  file_remover engine_log_remover("log-file-selftest-engine.log");
  {
    unit_engine_logger engine_record("log-file-selftest-engine.log", {});
    ASSERT_TRUE(static_cast<bool>(engine_record));
    mdbx::env_managed env(path, mdbx::env_managed::create_parameters(),
                          mdbx::env::operate_parameters().lazy_weak_tail());
    engine_record.flush();
  }
  const std::string text = read_all("log-file-selftest-engine.log");
  /* one row per record: the prefix and the message share the same line */
  const size_t message_at = text.find("in-core database");
  ASSERT_NE(message_at, std::string::npos) << "the engine record must be routed into the unit's log file";
  const size_t row_start = text.rfind('\n', message_at);
  const size_t row_start_fixed = (row_start == std::string::npos) ? 0 : row_start + 1;
  const size_t row_end = text.find('\n', message_at);
  ASSERT_NE(row_end, std::string::npos);
  const std::string row = text.substr(row_start_fixed, row_end - row_start_fixed);
  EXPECT_NE(row.find("env_open:"), std::string::npos) << "the prefix and the message must share one row: " << row;
}

/* The record-file exclusive-create primitive of the journals
 * (mdbx_tst_fopen_exclusive(), tests/support/tst-getenv.h++): a free name is
 * created and writable, an existing one is refused with EEXIST and left
 * untouched - the record contract of the slot-journal section of
 * tests/AGENTS.md, on every CRT (the classic msvcrt of the mingw cells
 * carries no C11 'x' mode in its fopen(), issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1336). */
TEST(log_file_selftest, fopen_exclusive_create_contract) {
  /* a unique path per invocation: --gtest_repeat must re-pin the contract on
   * every iteration (the same idiom as truncate_once_append_within_process) */
  const std::string path = "log-file-selftest-exclusive-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".log";
  const file_remover remover(path.c_str());
  FILE *const first = mdbx_tst_fopen_exclusive(path.c_str());
  ASSERT_NE(first, nullptr) << "a free name must be created: " << std::strerror(errno);
  EXPECT_EQ(4u, fwrite("abc\n", 1, 4, first));
  EXPECT_EQ(0, fclose(first));
  errno = 0;
  EXPECT_EQ(mdbx_tst_fopen_exclusive(path.c_str()), nullptr) << "an existing name must be refused";
  EXPECT_EQ(EEXIST, errno);
  /* the refusal is not a rewrite: the first record survives whole */
  EXPECT_EQ(read_all(path.c_str()), "abc\n");
}
