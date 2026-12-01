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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/116
// debug_log_va() passed the vsnprintf() return value to the nofmt logger as
// the message length without checking the buffer size: on POSIX a message
// longer than the buffer made the callback read past the end of the
// application's memory; on Windows it was silently dropped. The truncated
// message is now terminated and delivered with the length of what fits.

static size_t received_length;
static char received_msg[32];

static void nofmt_logger(MDBX_log_level_t log_level, const char *function, int line, const char *msg,
                         unsigned int length) noexcept {
  (void)log_level;
  (void)function;
  (void)line;
  received_length = length;
  if (length < sizeof(received_msg))
    memcpy(received_msg, msg, length);
}

/* Uninstalls the nofmt logger on every exit path (ASSERT failures included,
 * the guard unwinds with them): the installed buffer lives on the TEST
 * body's stack, and in a merged binary the next logging call would write
 * through the dangling pointer. The previous log-level and debug-flags are
 * restored from the setup's return value; the logger itself has no getter,
 * so it is cleared - the default logger is what this cluster's other tests
 * expect. */
struct nofmt_logger_guard {
  int previous;
  nofmt_logger_guard(char *buffer, unsigned size)
      : previous(::mdbx_setup_debug_nofmt(MDBX_LOG_DEBUG, MDBX_DBG_DONTCHANGE, nofmt_logger, buffer, size)) {}
  ~nofmt_logger_guard() {
    /* restore the previous log-level (16-31) and debug-flags (0-15), clear
     * the logger and its buffer. The fmt variant with a NULL logger does
     * the clearing: the nofmt variant treats NULL as "don't change". */
    ::mdbx_setup_debug(static_cast<MDBX_log_level_t>(previous >> 16),
                       static_cast<MDBX_debug_flags_t>(previous & 0xffff), nullptr);
  }
};

TEST(nofmt_log_truncation_gh0116, nofmt_logger_receives_truncated_bounded_message) {
  const env_files_guard guard({"issue116-notadb.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  char buffer[16];
  received_length = 0;
  memset(received_msg, 0, sizeof(received_msg));

  /* Install the nofmt logger with a 16-byte application buffer; the guard
   * uninstalls it (and restores the level/flags) on every exit path. */
  nofmt_logger_guard logger_guard(buffer, sizeof(buffer));

  /* The library formats the message through the same path the issue reports:
   * a message that does not fit the user buffer. Force it by probing a plain
   * non-database file: an existing empty file hits the ENODATA path, which
   * logs a long message at a level that reaches the logger in every build
   * configuration. Relying on a routine open/creation message would be
   * fragile, since VERBOSE and DEBUG levels are compiled out of release
   * builds entirely. */
  FILE *junk = fopen("issue116-notadb.mdbx", "wb");
  ASSERT_NE(junk, nullptr);
  ASSERT_EQ(0, fclose(junk));
  MDBX_envinfo info;
  memset(&info, 0, sizeof(info));
  (void)mdbx_preopen_snapinfo("issue116-notadb.mdbx", &info, sizeof(info));

  /* The message must actually reach the nofmt logger: on Windows the old code
   * dropped an over-long message, leaving length 0 and passing every check. */
  ASSERT_GT(received_length, 0u) << "the logger must receive the (truncated) message";
  EXPECT_LE(received_length, sizeof(buffer) - 1)
      << "the delivered length must fit the application buffer, not the full message size";
  EXPECT_EQ(0, buffer[received_length]) << "the delivered message must be terminated";
}

} // namespace
