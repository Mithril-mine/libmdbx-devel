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

#include "log-file.h++"

#include "mdbx.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>

/* The engine's records of a unit (tests/AGENTS.md,
 * `@anchor:tests-agents-md-hygiene`, "Per-operation logging
 * goes to a file, never to the captured stdout - MANDATORY"): without an
 * installed logger every engine NOTICE line hits the default sink - a
 * per-line write to the captured stderr with a per-line flush, the same
 * ~1 ms-per-line tax on some runner fleets as the captured stdout. The
 * owner installs the global engine logger through mdbx_setup_debug_nofmt()
 * with the DONTCHANGE sentinels for the level and the debug flags (only the
 * sink changes, the unit's logging semantics are untouched) and routes the
 * records into a buffered per-unit file, which survives the run and is
 * collected by the `cell-failure` artifact of a red cell. One engine record
 * becomes one file row (the prefix and the message assembled before the
 * write); a record longer than the logger buffer is truncated by the engine
 * at the buffer size - the default sink printed it whole, so this is the
 * one deviation from "only the sink changes".
 *
 * Install in the TEST body (not at the static initialization): in a
 * merged-binary cluster a unit process must install only its own logger,
 * not a neighbor's. The destructor restores the default sink and FAILS the
 * test when the record is not intact - a unit does not pass with a lost or
 * never-opened record (tests/AGENTS.md,
 * `@anchor:tests-agents-md-hygiene`, the failure contract). */

class unit_engine_logger {
  unit_log_file record;
  bool install_failed = false;
  char buffer[1024];
  static inline unit_engine_logger *installed = nullptr;

  /* warnings, errors and fatals flush the buffered tail: the record must
   * survive the abort that often follows them (the NOTICE tail still rides
   * in the buffer and is lost on a hard kill - the accepted trade-off) */
  static void thunk(MDBX_log_level_t level, const char *function, int line, const char *msg, unsigned length) noexcept {
    if (installed)
      installed->row(level, function, line, msg, length);
  }

  void row(MDBX_log_level_t level, const char *function, int line, const char *msg, unsigned length) noexcept {
    /* the default sink's prefix forms: func:line, func:, or line-only;
     * clamped, for snprintf returns the untruncated length */
    char prefix[96];
    int prefix_length = 0;
    if (function && line > 0)
      prefix_length = snprintf(prefix, sizeof(prefix), "%s:%d ", function, line);
    else if (function)
      prefix_length = snprintf(prefix, sizeof(prefix), "%s: ", function);
    else if (line > 0)
      prefix_length = snprintf(prefix, sizeof(prefix), "%d: ", line);
    if (prefix_length > (int)sizeof(prefix) - 1)
      prefix_length = (int)sizeof(prefix) - 1;
    else if (prefix_length < 0)
      prefix_length = 0;
    /* the message carries its own trailing newline: one append per record */
    record.raw_line(prefix, size_t(prefix_length));
    record.raw_line(msg, length);
    /* DEBUG_EXTRA* records carry no newline and a buffer-truncated record
     * loses it: complete the row when the message does not end with one */
    if (length == 0 || msg[length - 1] != '\n')
      record.raw_line("\n", 1);
    if (level <= MDBX_LOG_WARN)
      record.flush();
  }

  /* Installs the global engine logger; shared by the default and the
   * explicit-path constructors. */
  void install() {
    installed = this;
    const int rc = mdbx_setup_debug_nofmt(MDBX_LOG_DONTCHANGE, MDBX_DBG_DONTCHANGE, thunk, buffer, sizeof(buffer));
    if (rc < 0) {
      install_failed = true;
      record.report("cannot install the engine logger");
    }
  }

public:
  /* the default construction: the record name is derived from the unit
   * registration at the first open (unit_log_file's default constructor) */
  unit_engine_logger() { install(); }
  /* the failure-path selftest's tool: the token type is defined only in
   * that selftest's translation unit (record_path_token, log-file.h++),
   * so this constructor does not compile anywhere else - a translation
   * unit that completes the token type itself can bypass this - one
   * visible line, which the rule forbids */
  explicit unit_engine_logger(const char *path, const record_path_token &token) : record(path, token) { install(); }
  unit_engine_logger(const unit_engine_logger &) = delete;
  unit_engine_logger &operator=(const unit_engine_logger &) = delete;
  void flush() { record.flush(); }

  /* the record is intact: the consumer is expected to fail the test when
   * this goes false */
  explicit operator bool() const { return !install_failed && static_cast<bool>(record); }

  ~unit_engine_logger() {
    /* the failure contract lives here: one ADD_FAILURE per owner covers
     * every TEST of the unit, phase-less units included; close() first, so
     * a failed flush or close is part of the check */
    record.close();
    if (static_cast<bool>(record) == false || install_failed)
      ADD_FAILURE() << "unit_engine_logger: the record is not intact"
                    << (install_failed ? " (the logger was not installed)" : "");
    /* restore the default sink; the records live in the file */
    mdbx_setup_debug(MDBX_LOG_DONTCHANGE, MDBX_DBG_DONTCHANGE, nullptr);
    if (installed == this)
      installed = nullptr;
  }
};
