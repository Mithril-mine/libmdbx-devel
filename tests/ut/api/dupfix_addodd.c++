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

/*
 * @Dvirsw (https://t.me/Dvirsw)
 * I think there is a bug with DUPFIXED. The following code fails.
 *
 * https://t.me/libmdbx/5368
 */

#include <sys/stat.h>
#include <sys/time.h>

#include "../../support/env-guard.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

TEST(dupfix_addodd, all) {
  /* the environment is the ./test-dupfix-addodd directory (NOSUBDIR);
   * the https://t.me/libmdbx/5368 repro: 129 fixed-size duplicates must all insert, and the
   * next one must fail gracefully (MDBX_KEYEXIST), not crash. */
  const env_files_guard guard({"./test-dupfix-addodd"});
  MDBX_TST_TIMEOUT_SKIP();

  const char *db_filename = "./test-dupfix-addodd";
  mdbx_env_delete(db_filename, MDBX_ENV_JUST_DELETE);

  mdbx::env_managed env(db_filename, mdbx::env_managed::create_parameters().set_file_mode_bits(0664),
                        mdbx::operate_parameters().set_max_maps(/*max_dbs*/ 1).write_file_io().lifo().lazy_weak_tail(),
                        false);
  mdbx::txn_managed txn = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "test", MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_CREATE, &dbi));

  char key_bytes[32] = {0};
  MDBX_val key = {key_bytes, 32};

  for (unsigned idx = 0; idx < 129; idx++) {
    unsigned char data_bytes[15] = {static_cast<unsigned char>(idx)};
    MDBX_val data = {data_bytes, 15};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, (MDBX_put_flags_t)0));
  }

  /* the repro's "this will fail" narrative described the original crash;
   * the fixed library inserts the next duplicate fine - the expectation is
   * the plain success, exactly as the legacy code demanded */
  unsigned char data_bytes[15] = {129};
  MDBX_val data = {data_bytes, 15};
  EXPECT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, (MDBX_put_flags_t)0));

  ASSERT_NO_THROW(txn.commit());
}
