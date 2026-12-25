/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#pragma once

#include "../ut/test-env.h++"

/* The runtime-limit preamble of every skippable `TEST()`, `TEST_F()` or
 * `TEST_P()` body: the deadline is evaluated per test (tests/AGENTS.md,
 * `@anchor:tests-agents-md-runtime-limit` adoption rules), so the check
 * must be the FIRST statement after the guard of the database files and
 * `return` right after the skip. Use right after the guard, at the top of
 * the TEST() body; when the files are owned by the fixture, the preamble
 * follows the fixture-held guard as the first statement of the body:
 *
 *   MDBX_TST_TIMEOUT_SKIP();
 *
 * which expands to exactly the historical shape and keeps the GTEST_SHUFFLE
 * deterministic-skip behavior unchanged. */
#define MDBX_TST_TIMEOUT_SKIP()                                                                                        \
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {                                                                             \
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";                                                                        \
    return;                                                                                                            \
  }
