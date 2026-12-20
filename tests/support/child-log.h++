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

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "log-file.h++"

namespace mdbx_tst {

/* The diagnostics bundle of a unit that spawns a child process through
 * tool_runner::run() and waits for it within a budget (the tool_runner.h++
 * header states the budget contract): the child's captured output - its
 * name, the read-back for a failure message, and the removal on the paths
 * that complete. Whatever the child flushed before a budget kill survives
 * in the file - the kill drops the unflushed remainder and the captured
 * stdout both, so without the file a hang stays undiagnosable. The file is
 * a log, not a database: the hygiene scan does not flag it, and the
 * cell-failure artifact of a red cell collects every *.log of the tests
 * tree (tests/AGENTS.md, "Test hygiene & cleanup"). */

/* The whole file's bytes - the read-back of a captured output for a failure
 * message. Empty when the file is absent or empty. */
inline std::string slurp(const char *path) {
  std::string out;
  FILE *f = std::fopen(path, "rb");
  if (!f)
    return out;
  char chunk[512];
  size_t n;
  while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0)
    out.append(chunk, n);
  std::fclose(f);
  return out;
}

/* The window of the head and the tail that child_log_excerpt() carries. */
constexpr size_t child_log_excerpt_window = 4096;

/* One bounded pass of child_log_excerpt(): reads up to `limit` bytes from
 * the current position of `f`, appending them to `out`, and answers how many
 * bytes were appended. Shared by the excerpt's head, remainder and tail. */
inline size_t child_log_append_bounded(std::string &out, FILE *f, size_t limit) {
  char chunk[512];
  size_t total = 0;
  while (total < limit) {
    const size_t want = limit - total;
    const size_t n = std::fread(chunk, 1, sizeof(chunk) < want ? sizeof(chunk) : want, f);
    if (n == 0)
      break;
    out.append(chunk, n);
    total += n;
  }
  return total;
}

/* The bounded form of the same read-back for a failure message: a file of up
 * to two windows (2 * child_log_excerpt_window bytes) is carried whole, a
 * larger one is carried as the head and the tail of child_log_excerpt_window
 * bytes each, the middle replaced by one line naming the skipped byte count.
 * Whatever the child flushed before a budget kill survives in the file, and a
 * flood can leave gigabytes there: a message that carries the capture whole
 * floods the cell log and risks bad_alloc on a narrow (32-bit) leg. The file
 * is read in bounded passes - the head, then the remainder or the tail from a
 * seek - so no pass holds more than the window and a larger file is never
 * loaded whole; a capture beyond the host long range yields the head alone. */
inline std::string child_log_excerpt(const char *path) {
  std::string out;
  FILE *f = std::fopen(path, "rb");
  if (!f)
    return out;
  if (child_log_append_bounded(out, f, child_log_excerpt_window) == child_log_excerpt_window &&
      std::fseek(f, 0, SEEK_END) == 0) {
    const long end = std::ftell(f);
    if (end > 0 && static_cast<uint64_t>(end) > child_log_excerpt_window) {
      if (static_cast<uint64_t>(end) <= 2 * child_log_excerpt_window) {
        /* The head left at most a window behind: the remainder completes the
         * file whole, without a skip marker. */
        if (std::fseek(f, static_cast<long>(child_log_excerpt_window), SEEK_SET) == 0)
          child_log_append_bounded(out, f, child_log_excerpt_window);
      } else {
        out += "... ";
        out += std::to_string(static_cast<uint64_t>(end) - 2 * child_log_excerpt_window);
        out += " bytes skipped ...\n";
        if (std::fseek(f, end - static_cast<long>(child_log_excerpt_window), SEEK_SET) == 0)
          child_log_append_bounded(out, f, child_log_excerpt_window);
      }
    }
  }
  std::fclose(f);
  return out;
}

/* The path of the child's captured output: the unit's record-name derivation
 * (MDBX_TST_UNIT_NAME plus the `.log` suffix, tests/support/log-file.h++, the
 * executable's own name outside ctest) with `-child` in place of the `.log`
 * one. The file lands in the unit's working directory. A unit that spawns
 * several children may serve them from one file as long as every reachable
 * failure reads it before the next run starts (the next run's open truncates
 * the previous capture). */
inline std::string child_log_path() {
  std::string base =
      unit_log_file::derive_record_name(mdbx_tst_getenv(unit_log_file::kUnitNameEnv), ::testing::internal::GetArgvs());
  if (base.size() > 4 && base.compare(base.size() - 4, 4, ".log") == 0)
    base.resize(base.size() - 4);
  return base + "-child.log";
}

/* Removes one captured-output file - or another auxiliary file of the same
 * handshake kind (shrink-throttle-scope-gh0217.c++'s release-file marker) - when the scope
 * that owns it is destroyed, the fatal assertions included; a timeout kill
 * runs no destructors and leaves the file for the cell-failure artifact on
 * purpose. This is not env_files_guard's contract (mdbx_env_delete, teardown
 * failure reporting): on Windows a polling child may hold a removed file
 * open up to a scheduling instant, so a reporting removal would be a
 * spurious red. A unit with several such files declares one guard per file -
 * a namespace-scope class with an explicit constructor, brace-initialized at
 * the use site: `guard{path}`. */
class child_log_guard {
  const std::string path;

public:
  explicit child_log_guard(const std::string &p) : path(p) {}
  child_log_guard(const child_log_guard &) = delete;
  child_log_guard &operator=(const child_log_guard &) = delete;
  ~child_log_guard() { std::remove(path.c_str()); }
};

} // namespace mdbx_tst
