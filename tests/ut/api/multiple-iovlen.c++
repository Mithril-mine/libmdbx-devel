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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

/* REGRESSION REPRODUCER (the gtest unit of the former standalone diagnostic,
 * registered as the multiple-iovlen ctest entry).
 *
 * Reproducer of the fixed MDBX_MULTIPLE batch-insert defect: when
 * mdbx_put(MDBX_NOOVERWRITE | MDBX_MULTIPLE) hits an already existing key it
 * returns MDBX_KEYEXIST and MUST report zero written items in
 * `data[1].iov_len`.
 *
 * Fixed by initializing the MULTIPLE batch bookkeeping before ALL early-exit
 * paths of cursor_put() (the previous `return MDBX_KEYEXIST` on a duplicate
 * key preceded `*batch_dupfix_done = 0`, leaving the input count behind).
 *
 * Expected: rc == MDBX_KEYEXIST and done == 0.
 * Regression: run with the fixed tree -> both hold; the buggy tree reports
 * done == input count (e.g. 3).
 *
 * The unit calls the public C API only, and therefore is registered above
 * the MDBX_BUILD_CXX gate (tests/AGENTS.md, "Converting a legacy unit to the
 * gtest family"): it builds and links in the cxx-off cells as before, while
 * the old-standard cells register the gtest stub instead of running it
 * (tests/AGENTS.md, "Coverage honesty"). */

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../test-env.h++"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

namespace {

/* The put of one MULTIPLE batch: `data[0]` is the single-element pattern,
 * `data[1].iov_len` carries the item count on input and the written count on
 * return. Returns the operation's code and the written count. */
int put_batch(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const uint32_t *data, size_t count, MDBX_put_flags_t flags,
              size_t &done) {
  MDBX_val args[2] = {{(void *)data, sizeof(uint32_t)}, {NULL, count}};
  MDBX_val k = {(void *)key, strlen(key)};
  int rc = mdbx_put(txn, dbi, &k, args, (MDBX_put_flags_t)(flags | MDBX_MULTIPLE));
  done = (size_t)args[1].iov_len;
  printf("put %-3s {", key);
  for (size_t i = 0; i < count; i++)
    printf("%s%" PRIu32, i ? "," : "", data[i]);
  printf("} flags=0x%04x -> rc=%s done=%zu\n", (unsigned)flags, mdbx_strerror(rc), done);
  return rc;
}

} // namespace

TEST(multiple_iovlen, all) {
  const env_files_guard guard({"multiple-iovlen"});
  /* The raw C API stays: the unit is registered above the MDBX_BUILD_CXX gate
   * (see the header comment) and builds/links in the cxx-off cells - a
   * mdbx.h++ conversion would trade that coverage away (tests/AGENTS.md,
   * "Hygiene and handles", "Coverage honesty"). */
  MDBX_env *env = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_maxdbs(env, 8));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env, "multiple-iovlen", MDBX_NOSUBDIR, 0664));
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, NULL, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS,
            mdbx_dbi_open(txn, "table", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_CREATE), &dbi));

  const uint32_t base[4] = {11, 12, 13, 14};
  const uint32_t extra[3] = {15, 16, 17};
  size_t done = 0;

  ASSERT_EQ(MDBX_SUCCESS, put_batch(txn, dbi, "k1", base, 4, MDBX_NOOVERWRITE, done));
  ASSERT_EQ(4u, done);
  ASSERT_EQ(MDBX_SUCCESS, put_batch(txn, dbi, "k2", base, 4, MDBX_UPSERT, done));
  ASSERT_EQ(4u, done);
  ASSERT_EQ(MDBX_SUCCESS, put_batch(txn, dbi, "k2", base + 3, 1, MDBX_CURRENT, done));
  ASSERT_EQ(1u, done);

  /* k1 already exists: NOOVERWRITE|MULTIPLE must be KEYEXIST with done==0 */
  const int rc = put_batch(txn, dbi, "k1", extra, 3, MDBX_NOOVERWRITE, done);
  ASSERT_EQ(MDBX_KEYEXIST, rc) << "unexpected rc: " << mdbx_strerror(rc);
  ASSERT_EQ(0u, done) << "the KEYEXIST early-exit must report zero written items, got " << done;

  /* Close before exit: otherwise the memcheck sweeps drown the still-open
   * environment's pools into possibly-lost reports. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_env_close(env));
}
