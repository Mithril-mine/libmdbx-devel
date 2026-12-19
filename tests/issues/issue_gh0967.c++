/* Every backward move from the eof-soft park cancels the park (issue gh-967), so the following
 * MDBX_NEXT finds the item after the one the backward move landed on instead of being refused by
 * the kept eof mark. The DUPSORT twins MDBX_PREV_DUP/MDBX_NEXT_DUP are pinned the same way.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0967";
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
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin plain");
  MDBX_dbi plain = 0;
  /* the table is named, for the unnamed one also holds the names of the tables created below */
  ck_rc(mdbx_dbi_open(txn, "p", MDBX_CREATE, &plain), MDBX_SUCCESS, "dbi_open plain");
  ck_rc(put_kv(txn, plain, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "seed k1");
  ck_rc(put_kv(txn, plain, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS, "seed k2");
  ck_rc(put_kv(txn, plain, "k3", "v3", MDBX_UPSERT), MDBX_SUCCESS, "seed k3");
  /* the one-key table for the miss-twin leg, committed before the reader begins */
  MDBX_dbi one = 0;
  ck_rc(mdbx_dbi_open(txn, "one", MDBX_CREATE, &one), MDBX_SUCCESS, "dbi_open one");
  ck_rc(put_kv(txn, one, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "seed the one-key table");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit plain");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open");

  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "LAST");
  ck(pair_is(k, v, "k3", "v3"), "LAST answers k3/v3");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT past the end parks the cursor");

  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "PREV from the park");
  ck(pair_is(k, v, "k2", "v2"), "PREV from the park lands on the previous item k2/v2, cancelling the park");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_SUCCESS, "NEXT after the backward move");
  ck(pair_is(k, v, "k3", "v3"), "NEXT finds the item after the landed-on k3/v3");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT is exhausted at the end");

  /* the master's miss-twin on a one-key table: the backward move that misses (PREV at the table's
   * first record) cancels the park - the position stays readable without the eof mark, and the
   * following NEXT refuses right by accident, for no next record exists */
  ck_rc(mdbx_dbi_open(txn, "one", MDBX_DB_DEFAULTS, &one), MDBX_SUCCESS, "dbi_open one");
  MDBX_cursor *mc_one = nullptr;
  ck_rc(mdbx_cursor_open(txn, one, &mc_one), MDBX_SUCCESS, "cursor_open one");
  ck_rc(mdbx_cursor_get(mc_one, &k, &v, MDBX_LAST), MDBX_SUCCESS, "the one-key LAST");
  ck_rc(mdbx_cursor_get(mc_one, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT parks the one-key cursor");
  ck_rc(mdbx_cursor_get(mc_one, &k, &v, MDBX_PREV), MDBX_NOTFOUND, "PREV misses at the table's first record");
  ck_rc(mdbx_cursor_get(mc_one, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "GET_CURRENT after the cancelled park");
  ck(pair_is(k, v, "k1", "v1"), "GET_CURRENT answers the delivered couple");
  ck(mdbx_cursor_eof(mc_one) == MDBX_SUCCESS, "the cancelled park leaves the position readable");
  ck_rc(mdbx_cursor_get(mc_one, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT refuses right by accident");
  mdbx_cursor_close(mc_one);
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the DUPSORT twin: MDBX_PREV_DUP from the park cancels it, the following MDBX_NEXT_DUP walks */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin dupsort");
  MDBX_dbi dupsort = 0;
  ck_rc(mdbx_dbi_open(txn, "d", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_CREATE), &dupsort), MDBX_SUCCESS, "dbi_open dupsort");
  ck_rc(put_kv(txn, dupsort, "a", "x1", MDBX_UPSERT), MDBX_SUCCESS, "seed a/x1");
  ck_rc(put_kv(txn, dupsort, "b", "y1", MDBX_UPSERT), MDBX_SUCCESS, "seed b/y1");
  ck_rc(put_kv(txn, dupsort, "b", "y2", MDBX_UPSERT), MDBX_SUCCESS, "seed b/y2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit dupsort");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn dupsort");
  ck_rc(mdbx_cursor_open(txn, dupsort, &mc), MDBX_SUCCESS, "cursor_open dupsort");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "dupsort LAST");
  ck(pair_is(k, v, "b", "y2"), "dupsort LAST answers b/y2");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "dupsort NEXT parks the cursor");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV_DUP), MDBX_SUCCESS, "dupsort PREV_DUP from the park");
  ck(pair_is(k, v, "b", "y1"), "PREV_DUP from the park lands on the previous duplicate b/y1");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT_DUP), MDBX_SUCCESS, "NEXT_DUP after the backward move");
  ck(pair_is(k, v, "b", "y2"), "NEXT_DUP finds y2 again");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT_DUP), MDBX_NOTFOUND, "dupsort NEXT_DUP is exhausted");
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
    std::printf("issue_gh0967: FAILED\n");
  return rc;
}
