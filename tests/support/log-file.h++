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

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>

#include <gtest/gtest.h>

/* Per-operation logging of a unit (tests/AGENTS.md, "Per-operation logging
 * goes to a file, never to the captured stdout - MANDATORY"): a line written
 * through the stdout that ctest captures costs ~1 ms on some runner fleets,
 * so the record goes to a buffered file instead - one file per unit, named
 * after the unit (a merged-binary cluster runs unit processes in parallel).
 * The file survives the run: the harness collects the unit log files into
 * the `cell-failure` artifact of a red cell. */

class unit_log_file {
  const std::string path;
  FILE *file = nullptr;
  bool failed = false;
  bool reported = false;

  /* `errno` is only meaningful for the failing syscall sites; the caller
   * picks the variant. */
public:
  /* the one-shot failure report to stderr; the consumers assert the state
   * with operator bool() */
  void report(const char *what, const char *reason = nullptr, bool latches = true) {
    if (latches ? !reported : true) {
      fprintf(stderr, "unit_log_file: %s `%s`%s%s\n", what, path.c_str(), reason ? ": " : "", reason ? reason : "");
      fflush(stderr);
      if (latches)
        reported = true;
    }
  }
  void report_errno(const char *what) { report(what, strerror(errno)); }

  /* Opens on the first write, not on construction: in a merged-binary
   * cluster every unit process runs the static initialization of every
   * translation unit, so an eagerly-truncating constructor would wipe the
   * log of a concurrently running neighbor. 1 MB buffer: the default 4 KB
   * turns tens of thousands of lines into hundreds of flush syscalls, and
   * a single write syscall costs milliseconds on some runner VMs. The
   * first failure - an unopenable file, a write or a flush error - is
   * reported once to stderr and latches: the writes become no-ops, the
   * file is never re-opened (a re-open would truncate the record already
   * written), and the captured stdout is never substituted - that is the
   * whole point of the rule. The consumer is expected to fail the test
   * when operator bool() goes false (see close()). The file assumes a
   * single writer per
   * unit: name it after the unit, and do not run a whole-binary writer and
   * a per-unit writer of the same unit concurrently. */
  explicit unit_log_file(const char *path_arg) : path(path_arg) {}
  unit_log_file(const unit_log_file &) = delete;
  unit_log_file &operator=(const unit_log_file &) = delete;
  ~unit_log_file() {
    /* the failure contract (tests/AGENTS.md,
     * `@anchor:tests-agents-md-hygiene`): a unit does not pass with a lost
     * record */
    if (file) {
      const int flush_rc = fflush(file);
      const bool close_failed = fclose(file) != 0 || flush_rc != 0;
      file = nullptr;
      if (close_failed) {
        report_errno("close error on");
        ADD_FAILURE() << "unit_log_file: the record was lost at close";
      }
    }
  }

  /* Flushes the buffered tail and closes the file, latching either error:
   * the consumer checks operator bool() after this call and fails the
   * test - the record must not be lost silently at close. */
  void close() {
    if (file) {
      const int flush_rc = fflush(file);
      failed = failed || fclose(file) != 0 || flush_rc != 0;
      file = nullptr;
      if (failed)
        report_errno("close error on");
    }
  }

  /* The record is intact: no failure has latched (an unopened file that
   * has not attempted a write is intact so far). */
  explicit operator bool() const { return !failed; }

  /* The paths opened in this process: the first open of a path truncates
   * the stale record of a previous run, the rest of the writers (the other
   * TEST bodies of a multi-TEST unit) append. */
  static std::unordered_set<std::string> &opened_paths() {
    static std::unordered_set<std::string> opened;
    return opened;
  }

  void line(const std::string &text) { raw_line(text.data(), text.size(), "\n"); }

  /* appends the bytes as-is; the caller owns the row terminator */
  void raw_line(const char *data, size_t size, const char *terminator = "") {
    if (failed)
      return;
    if (!file) {
      try {
        /* the first open of the path in this process truncates, the rest
         * append: the record is bounded by the run
         * (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`) */
        const bool first = opened_paths().insert(path).second;
        file = fopen(path.c_str(), first ? "w" : "a");
        if (!file) {
          failed = true;
          if (first)
            /* the truncating open failed: retry it on the next attempt
             * (an append open failed - the written record stays, keep the
             * path appended) */
            opened_paths().erase(path);
          report_errno("cannot open");
          return;
        }
      } catch (const std::exception &e) {
        /* the set insert allocates: a failure here must not escape the
         * logging path (the callers are noexcept) */
        failed = true;
        report("cannot register the record file", e.what());
        return;
      }
      /* setvbuf does not set errno, and a failed enlargement is cosmetic:
       * report without consuming the one-shot latch */
      if (setvbuf(file, nullptr, _IOFBF, 1 << 20) != 0)
        report("cannot enlarge the buffer of", nullptr, false);
    }
    fwrite(data, 1, size, file);
    if (terminator[0])
      fwrite(terminator, 1, strlen(terminator), file);
    if (ferror(file)) {
      failed = true;
      report_errno("write error on");
      fclose(file);
      file = nullptr;
      return;
    }
  }

  void flush() {
    if (file && fflush(file) != 0) {
      failed = true;
      report_errno("flush error on");
    }
  }
};
