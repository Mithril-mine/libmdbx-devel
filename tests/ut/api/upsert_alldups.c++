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

//
//  libmdbx/test/extra/upsert_alldups.c
//
//  Created by Masatoshi Fukunaga <https://gitflic.ru/user/mah0x211>
//  on 2023-01-31.
//

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../test-env.h++"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int dump(MDBX_cursor *cur) {
  MDBX_val key = {NULL, 0};
  MDBX_val data = {NULL, 0};
  int rc = mdbx_cursor_get(cur, &key, &data, MDBX_FIRST);

  while (rc == 0) {
    printf("(%.*s) = (%.*s)\n", (int)key.iov_len, (const char *)key.iov_base, (int)data.iov_len,
           (const char *)data.iov_base);
    rc = mdbx_cursor_get(cur, &key, &data, MDBX_NEXT);
  }
  return rc;
}

static int clear(MDBX_cursor *cur) {
  MDBX_val key = {NULL, 0};
  MDBX_val data = {NULL, 0};
  int rc = mdbx_cursor_get(cur, &key, &data, MDBX_FIRST);

  while (rc == 0) {
    rc = mdbx_cursor_del(cur, MDBX_ALLDUPS);
    if (rc)
      return rc;
    rc = mdbx_cursor_get(cur, &key, &data, MDBX_NEXT);
  }
  return (rc == MDBX_NOTFOUND) ? 0 : rc;
}

static int put(MDBX_txn *txn, MDBX_dbi dbi, const char *k, const char *v, MDBX_put_flags_t flags) {
  MDBX_val key = {(void *)k, strlen(k)};
  MDBX_val data = {(void *)v, strlen(v)};
  return mdbx_put(txn, dbi, &key, &data, flags);
}

/* The scenario of the original in its original order; the former goto-ladder
 * reports each step and returns false (a goto cannot cross the C++ objects'
 * scope, tests/AGENTS.md, "Hygiene and handles"). The data operations stay
 * the C calls on the handles. */
static bool scenario(mdbx::txn_managed &txn, MDBX_dbi dbi) {
  mdbx::cursor_managed cur;
  int rc = mdbx_tst_rc_of([&] { cur = txn.open_cursor(dbi); });
  if (rc != MDBX_SUCCESS) {
    ADD_FAILURE() << "failed to open the cursor: " << rc << " " << mdbx_strerror(rc);
    return false;
  }

#define DUMP()                                                                                                         \
  do {                                                                                                                 \
    if ((rc = dump(cur.handle())) && rc != MDBX_NOTFOUND) {                                                            \
      ADD_FAILURE() << "failed to mdbx_cursor_get(FIRST): " << rc << " " << mdbx_strerror(rc);                         \
      return false;                                                                                                    \
    }                                                                                                                  \
    puts("");                                                                                                          \
  } while (0)

#define PUTVAL(k, v, flags)                                                                                            \
  do {                                                                                                                 \
    if ((rc = put(txn.handle(), dbi, k, v, flags))) {                                                                  \
      ADD_FAILURE() << "failed to mdbx_put: " << rc << " " << mdbx_strerror(rc);                                       \
      return false;                                                                                                    \
    }                                                                                                                  \
  } while (0)

  puts("TEST WITH MULTIPLE KEYS ====================");
  // UPSERTING
  // MDBX_UPSERT:
  //   Key is absent → Insertion (Insertion)
  //   Key exist → Wanna to add new values (Overwrite by single new value)
  puts("insert multiple keys and values {");
  puts("  foo = bar, baz, qux");
  puts("  hello = world");
  puts("}");
  PUTVAL("foo", "bar", MDBX_UPSERT);
  PUTVAL("foo", "baz", MDBX_UPSERT);
  PUTVAL("foo", "qux", MDBX_UPSERT);
  PUTVAL("hello", "world", MDBX_UPSERT);
  DUMP();
  //
  // above code will output the fllowing;
  //
  //   insert multiple values {
  //     foo = bar, baz, qux
  //     hello = world
  //   }
  //   (foo) = (bar)
  //   (foo) = (baz)
  //   (foo) = (qux)
  //   (hello) = (world)
  //

  // UPSERTING
  // MDBX_UPSERT + MDBX_ALLDUPS:
  //   Key exist → Replace all values with a new one (Overwrite by single new
  //   value)
  puts("overwrite by single new value: MDBX_UPSERT + MDBX_ALLDUPS {");
  puts("  foo = baa");
  puts("}");
  PUTVAL("foo", "baa", MDBX_UPSERT | MDBX_ALLDUPS);
  DUMP();
  // above code will output the fllowing;
  //   overwrite by single new value {
  //     foo = baa
  //   }
  //   (foo) = (baa)
  //   (hello) = (world)
  //
  if ((rc = clear(cur.handle()))) {
    ADD_FAILURE() << "failed to clear: " << rc << " " << mdbx_strerror(rc);
    return false;
  }
  DUMP();

  puts("TEST WITH A SINGLE KEY ====================");
  // UPSERTING
  // MDBX_UPSERT:
  //   Key is absent → Insertion (Insertion)
  //   Key exist → Wanna to add new values (Overwrite by single new value)
  puts("insert single key and multiple values {");
  puts("  foo = bar, baz, qux");
  puts("}");
  PUTVAL("foo", "bar", MDBX_UPSERT);
  PUTVAL("foo", "baz", MDBX_UPSERT);
  PUTVAL("foo", "qux", MDBX_UPSERT);
  DUMP();
  //
  // above code will output the fllowing;
  //
  //   insert: foo = bar, baz, qux
  //   foo = bar
  //   foo = baz
  //   foo = qux

  // UPSERTING
  // MDBX_UPSERT + MDBX_ALLDUPS:
  //   Key exist → Replace all values with a new one (Overwrite by single new
  //   value)
  puts("overwrite by single new value: MDBX_UPSERT + MDBX_ALLDUPS {");
  puts("  foo = baa");
  puts("}");
  PUTVAL("foo", "baa", MDBX_UPSERT | MDBX_ALLDUPS);
  DUMP();
  // The above outputs one row, "(foo) = (baa)": MDBX_ALLDUPS replaces all the
  // values of the key with the new one, as it does for a key that holds a
  // single value (https://github.com/Mithril-mine/libmdbx-devel/issues/688).

#undef DUMP
#undef PUTVAL
  return true;
}

TEST(upsert_alldups, all) {
  /* the environment is a directory one at "." (./mdbx.dat + ./mdbx.lck),
   * mdbx_env_delete(".") removes exactly those two files */
  const env_files_guard guard({"."});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }

  unlink("." MDBX_DATANAME);
  unlink("." MDBX_LOCKNAME);

  mdbx::env_managed env(".", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io().lazy_weak_tail().lifo(), false);
  mdbx::txn_managed txn;
  ASSERT_NO_THROW(txn = env.start_write());
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), NULL, MDBX_DUPSORT | MDBX_CREATE, &dbi));
  ASSERT_TRUE(scenario(txn, dbi));
  ASSERT_NO_THROW(txn.commit());
  ASSERT_NO_THROW(env.close());
}
