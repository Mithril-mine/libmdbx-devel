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

//
//  libmdbx/test/extra/upsert_alldups.c
//
//  Created by Masatoshi Fukunaga <https://gitflic.ru/user/mah0x211>
//  on 2023-01-31.
//

#include "mdbx.h"
#include <gtest/gtest.h>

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

TEST(upsert_alldups, all) {
  /* the environment is a directory one at "." (./mdbx.dat + ./mdbx.lck),
   * mdbx_env_delete(".") removes exactly those two files */
  const env_files_guard guard({"."});
  if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) {
    GTEST_SKIP() << "SKIPPED by RUNTIME_LIMIT";
    return;
  }
  const char *errmsg = NULL;
  MDBX_env *env = NULL;
  MDBX_txn *txn = NULL;
  MDBX_cursor *cur = NULL;
  MDBX_dbi dbi = 0;

  unlink("." MDBX_DATANAME);
  unlink("." MDBX_LOCKNAME);

  int rc = 0;
  if ((rc = mdbx_env_create(&env))) {
    errmsg = "failed to mdbx_env_create: %s\n";
    goto Fail;
  }
  if ((rc = mdbx_env_open(env, ".", MDBX_NOSUBDIR | MDBX_LIFORECLAIM, 0644))) {
    errmsg = "failed to mdbx_env_open: %s\n";
    goto Fail;
  }
  if ((rc = mdbx_txn_begin(env, NULL, (MDBX_txn_flags_t)0, &txn))) {
    errmsg = "failed to mdbx_txn_begin: %s\n";
    goto Fail;
  }
  if ((rc = mdbx_dbi_open(txn, NULL, MDBX_DUPSORT | MDBX_CREATE, &dbi))) {
    errmsg = "failed to mdbx_dbi_open: %s\n";
    goto Fail;
  }
  if ((rc = mdbx_cursor_open(txn, dbi, &cur))) {
    errmsg = "failed to mdbx_cursor_open: %s\n";
    goto Fail;
  }

#define DUMP()                                                                                                         \
  do {                                                                                                                 \
    if ((rc = dump(cur)) && rc != MDBX_NOTFOUND) {                                                                     \
      errmsg = "failed to mdbx_cursor_get(FIRST): %s\n";                                                               \
      goto Fail;                                                                                                       \
    }                                                                                                                  \
    puts("");                                                                                                          \
  } while (0)

#define PUTVAL(k, v, flags)                                                                                            \
  do {                                                                                                                 \
    if ((rc = put(txn, dbi, k, v, flags))) {                                                                           \
      errmsg = "failed to mdbx_put: %s\n";                                                                             \
      goto Fail;                                                                                                       \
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
  if ((rc = clear(cur))) {
    errmsg = "failed to clear: %s\n";
    goto Fail;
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

  if ((rc = mdbx_txn_commit(txn))) {
    errmsg = "failed to mdbx_txn_commit: %s\n";
    goto Fail;
  }
  mdbx_cursor_close(cur);
  if ((rc = mdbx_env_close(env))) {
    errmsg = "failed to mdbx_env_close: %s\n";
    goto Fail;
  }
  return;

Fail:
  printf(errmsg, mdbx_strerror(rc));
  FAIL();
}
