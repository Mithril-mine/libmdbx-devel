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
  void report(const char *what, const char *reason = nullptr) {
    if (!reported) {
      fprintf(stderr, "unit_log_file: %s `%s`%s%s\n", what, path.c_str(), reason ? ": " : "", reason ? reason : "");
      fflush(stderr);
      reported = true;
    }
  }
  void report_errno(const char *what) { report(what, strerror(errno)); }

public:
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
   * when operator bool() goes false. The file assumes a single writer per
   * unit: name it after the unit, and do not run a whole-binary writer and
   * a per-unit writer of the same unit concurrently. */
  explicit unit_log_file(const char *path_arg) : path(path_arg) {}
  unit_log_file(const unit_log_file &) = delete;
  unit_log_file &operator=(const unit_log_file &) = delete;
  ~unit_log_file() {
    /* the tail report: an fclose failure means the buffered tail is lost */
    if (file && fclose(file) != 0)
      report("close error on");
  }

  /* The record is intact: no failure has latched (an unopened file that
   * has not attempted a write is intact so far). */
  explicit operator bool() const { return !failed; }

  void line(const std::string &text) {
    if (failed)
      return;
    if (!file) {
      file = fopen(path.c_str(), "w");
      if (!file) {
        failed = true;
        report_errno("cannot open");
        return;
      }
      /* setvbuf does not set errno: report without it */
      if (setvbuf(file, nullptr, _IOFBF, 1 << 20) != 0)
        report("cannot enlarge the buffer of");
    }
    fwrite(text.data(), 1, text.size(), file);
    fputc('\n', file);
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
