/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx engine sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// The availability preamble of the units that exercise the read-write meta alias of the meta-pages
/// region: the alias exists only under the `MDBX_META_RW_ALIAS` build option, which is ON by default
/// (an option-off build runs the master's two-write pwrite protocol instead). The units pinned to the
/// alias itself skip in the option-off cells (tests/AGENTS.md, "Coverage honesty"); the preamble reads
/// the option's
/// value from `mdbx_build.options`, the only seam a prebuilt library exposes for its compile-time
/// constants. Use at the top of the TEST() body, right after MDBX_TST_TIMEOUT_SKIP():
///
///   MDBX_TST_META_ALIAS_OPTION_SKIP();
///
/// which skips with a `return`, the MDBX_TST_TIMEOUT_SKIP() shape keeping the GTEST_SHUFFLE
/// deterministic-skip behavior unchanged. For a unit that must run in both transports and pins only
/// some of its assertions to the alias, gate those assertions with
/// MDBX_TST_META_ALIAS_OPTION_PRESENT() instead of skipping the whole body - skipping a child
/// process that its parent relies on (a grown database, a raised geometry) leaves the parent's
/// own assertions unmet.
///
/// The needle is the FULL option token `META_RW_ALIAS=1`, exactly as src/global.c emits it
/// into `mdbx_build.options` (the build-options tokens carry no MDBX_ prefix, like the
/// neighboring WITHOUT_MSVC_CRT=/AVOID_MSYNC= ones) - deliberate, do not shorten it to a
/// prefix form (another option's value could share the prefix). An unknown (NULL) options
/// string means "not present" - the honest default, since mdbx.h documents the build-info
/// strings as possibly NULL.

#pragma once

#include "mdbx.h"
#include <gtest/gtest.h>

#include <cstring>

#define MDBX_TST_META_ALIAS_OPTION_PRESENT()                                                                           \
  (mdbx_build.options && std::strstr(mdbx_build.options, "META_RW_ALIAS=1") != nullptr)

#define MDBX_TST_META_ALIAS_OPTION_SKIP()                                                                              \
  if (!MDBX_TST_META_ALIAS_OPTION_PRESENT()) {                                                                         \
    GTEST_SKIP() << "the MDBX_META_RW_ALIAS build option is off: no read-write meta alias in this build";              \
    return;                                                                                                            \
  }
