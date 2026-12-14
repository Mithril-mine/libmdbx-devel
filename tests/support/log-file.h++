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
#include <vector>

#include "tst-getenv.h++"

#include <gtest/gtest.h>

/* Per-operation logging of a unit (tests/AGENTS.md, "Per-operation logging
 * goes to a file, never to the captured stdout - MANDATORY"): a line written
 * through the stdout that ctest captures costs ~1 ms on some runner fleets,
 * so the record goes to a buffered file instead - one file per unit, named
 * after the unit (a merged-binary cluster runs unit processes in parallel).
 * The file survives the run: the harness collects the unit log files into
 * the `cell-failure` artifact of a red cell.
 *
 * The record's name is the unit's, and it comes from the registration, not
 * from a hand-written path: the ctest entry exports MDBX_TST_UNIT_NAME
 * (cmake/testing.cmake) and the default constructor derives the name from it
 * at the first open. A local run outside ctest has no such variable and
 * falls back to the executable's own name from GoogleTest's argv - that
 * fallback exists for local debugging; the CI cells export the variable,
 * all but the hand-written rkl-full and get-cached-full entries, which
 * bypass the chain and have no record owner today. The derivation is lazy
 * (at the first write): the file-scope owners are constructed during static
 * initialization, where getenv already works but an eagerly-truncating
 * constructor would wipe a merged neighbor's log, and the argv leg needs
 * InitGoogleTest() anyway. The explicit-path constructor stays for the
 * failure-path selftest and does not compile anywhere else: it takes a
 * trailing token parameter whose type is defined only in that selftest's
 * translation unit (the runtime_limiter::for_testing pattern of
 * tests/ut/test-env.h++ - its public tag is constructible by anyone, this
 * token is defined in one TU) - the compiler enforces the rule (there is
 * no textual record-owner lint; check-testing-api.py checks only the
 * export). A boundary, not an absolute: a
 * translation unit that completes the token type itself can bypass this -
 * one visible line, which the rule forbids. */

/* The token of the explicit-path constructors (unit_log_file's and
 * unit_engine_logger's): declared here, defined only in the failure-path
 * selftest's translation unit (tests/ut/api/log-file-selftest.c++). Outside
 * that unit the type is incomplete and no argument of it can be made, so an
 * explicit path is a compile error everywhere else - no textual lint is
 * needed for it. The constructors only bind the token reference, so the type
 * never needs to be complete in the other units; only the selftest's call
 * sites make the argument. A boundary, not an absolute: a translation unit
 * that completes the token type itself can bypass this - one visible line,
 * which the rule forbids. */
struct record_path_token;

class unit_log_file {
  std::string path;
  FILE *file = nullptr;
  bool failed = false;
  bool reported = false;

  /* The argv is valid after InitGoogleTest(), which every test main calls;
   * the resolution is lazy and runs inside a TEST body. The internal
   * spelling of GetArgvs() is the one GoogleTest carries: the public
   * namespace has no GetArgvs in the versions the CI pins (they keep it in
   * testing::internal, exported with GTEST_API_). */
  static std::string default_record_path() {
    return derive_record_name(mdbx_tst_getenv(kUnitNameEnv), ::testing::internal::GetArgvs());
  }

  /* `errno` is only meaningful for the failing syscall sites; the caller
   * picks the variant. */
public:
  /* The variable the registration exports the unit's name through: the
   * derivation reads it and the selftest's canary pins the literal - a
   * misspelling here turns the canary red on the CI cells. */
  static constexpr char kUnitNameEnv[] = "MDBX_TST_UNIT_NAME";
  /* The record-name derivation, pure for the selftest's fixed-input pins:
   * the unit's own name plus the `.log` suffix when the registration
   * exported one (a non-empty MDBX_TST_UNIT_NAME), otherwise - outside
   * ctest, for the local debugging - the executable's own name from
   * GoogleTest's argv. An unresolvable name yields an empty path, whose
   * open fails loudly - the failure contract
   * (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`) - instead of
   * inventing a name. */
  static std::string derive_record_name(const char *unit_env, const std::vector<std::string> &argvs) {
    if (unit_env && *unit_env)
      return std::string(unit_env) + ".log";
    if (!argvs.empty() && !argvs[0].empty()) {
      const size_t slash = argvs[0].find_last_of("/\\");
      return argvs[0].substr(slash + 1) + ".log";
    }
    return std::string();
  }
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
   * log of a concurrently running neighbor - and the derivation is
   * deferred anyway, for its argv leg needs InitGoogleTest()
   * (see derive_record_name()). The 1 MB buffer: the default 4 KB
   * turns tens of thousands of lines into hundreds of flush syscalls, and
   * a single write syscall costs milliseconds on some runner VMs. The
   * first failure - an unopenable file, a write or a flush error - is
   * reported once to stderr and latches: the writes become no-ops, the
   * file is never re-opened (a re-open would truncate the record already
   * written), and the captured stdout is never substituted - that is the
   * whole point of the rule. The consumer is expected to fail the test
   * when operator bool() goes false (see close()). The file assumes a
   * single writer per unit - do not run a whole-binary writer and a
   * per-unit writer of the same unit concurrently. */
  unit_log_file() = default;
  /* the failure-path selftest's tool: the token type is defined only in
   * that selftest's translation unit (record_path_token above), so this
   * constructor does not compile anywhere else - a translation unit that
   * completes the token type itself can bypass this - one visible line,
   * which the rule forbids */
  explicit unit_log_file(const char *path_arg, const record_path_token &) : path(path_arg) {}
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
        /* the default constructor leaves the name empty: the derivation is
         * deferred to the first open - a file-scope owner is constructed
         * during static initialization, where the argv leg of the
         * derivation is not valid yet (see derive_record_name()) */
        if (path.empty())
          path = default_record_path();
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
