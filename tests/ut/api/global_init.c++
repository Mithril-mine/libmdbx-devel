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

#include "../test-env.h++"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

TEST(global_init, all) {
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  /* The unit's subject is the global initialization by the handle creation
   * itself: the environment is created but never opened, and the C++ layer
   * has no constructor for a created-but-not-opened handle (the default
   * env_managed() is empty) - the raw C calls stay, the reason at the site
   * (tests/AGENTS.md, "Hygiene and handles"). The unit is registered above
   * the MDBX_BUILD_CXX gate, so mdbx.h++ is not available to it either. */
  MDBX_env *env = NULL;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));

  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close_ex(env, false));
}
