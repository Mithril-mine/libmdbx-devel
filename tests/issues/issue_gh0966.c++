/* MDBX_PREV from the eof-soft park steps the inner dupset of a DUPSORT table (issue gh-966): from
 * the park left by MDBX_LAST + MDBX_NEXT the cursor is on the last couple b/b2, so the first
 * MDBX_PREV answers the inner's previous value b/b1 - it steps the dupset before turning to the
 * previous key - and the walk continues to the beginning.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0966";
unsigned g_fail = 0;

void ck(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++g_fail;
  }
}

void ck_rc(int rc, int expect, const char *what) {
  if (rc != expect) {
    std::printf("FAIL: %s answered %d, expected %d\n", what, rc, expect);
    ++g_fail;
  }
}

MDBX_val kv(const char *s) {
  MDBX_val v;
  v.iov_base = const_cast<char *>(s);
  v.iov_len = std::strlen(s);
  return v;
}

int put_kv(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const char *value, MDBX_put_flags_t flags) {
  MDBX_val k = kv(key), v = kv(value);
  return mdbx_put(txn, dbi, &k, &v, flags);
}

bool pair_is(const MDBX_val &k, const MDBX_val &v, const char *key, const char *value) {
  return (v.iov_len == std::strlen(value)) && (k.iov_len == std::strlen(key)) &&
         std::memcmp(k.iov_base, key, k.iov_len) == 0 && std::memcmp(v.iov_base, value, v.iov_len) == 0;
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin");
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, "d", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_CREATE), &dbi), MDBX_SUCCESS, "dbi_open");
  ck_rc(put_kv(txn, dbi, "a", "a1", MDBX_UPSERT), MDBX_SUCCESS, "seed a/a1");
  ck_rc(put_kv(txn, dbi, "a", "a2", MDBX_UPSERT), MDBX_SUCCESS, "seed a/a2");
  ck_rc(put_kv(txn, dbi, "b", "b1", MDBX_UPSERT), MDBX_SUCCESS, "seed b/b1");
  ck_rc(put_kv(txn, dbi, "b", "b2", MDBX_UPSERT), MDBX_SUCCESS, "seed b/b2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit seed");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, dbi, &mc), MDBX_SUCCESS, "cursor_open");

  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "LAST");
  ck(pair_is(k, v, "b", "b2"), "LAST answers b/b2");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT past the end parks the cursor");

  /* the PREV_DUP twin, per the master test: from the park it answers the previous value of the
   * parked key, and NEXT_DUP steps back to the delivered one */
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV_DUP), MDBX_SUCCESS, "PREV_DUP from the park");
  ck(pair_is(k, v, "b", "b1"), "PREV_DUP from the park answers the previous value b/b1");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT_DUP), MDBX_SUCCESS, "NEXT_DUP returns to the delivered couple");
  ck(pair_is(k, v, "b", "b2"), "NEXT_DUP re-answers the delivered b/b2");

  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "PREV from the park");
  ck(pair_is(k, v, "b", "b1"), "PREV from the park steps to the previous value of the parked couple b/b1");
  ck(mdbx_cursor_eof(mc) == MDBX_RESULT_FALSE, "the previous value is a plain readable position");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_SUCCESS, "NEXT returns to the delivered couple");
  ck(pair_is(k, v, "b", "b2"), "NEXT re-answers the delivered b/b2");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "PREV steps back again");
  ck(pair_is(k, v, "b", "b1"), "PREV answers b/b1 again");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "second PREV");
  ck(pair_is(k, v, "a", "a2"), "the walk reaches the previous key a/a2");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "third PREV");
  ck(pair_is(k, v, "a", "a1"), "the walk reaches a/a1");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_NOTFOUND, "the walk is exhausted");

  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);
  return g_fail ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  const mdbx::path db = (argc > 1) ? mdbx::path(argv[1]) : kDb;
  mdbx::env::remove(db);
  const int rc = run(db);
  mdbx::env::remove(db);
  if (rc)
    std::printf("issue_gh0966: FAILED\n");
  return rc;
}
