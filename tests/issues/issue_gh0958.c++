/* Every put that writes leaves the cursor on the new item, without the end-of-data flags (issue
 * gh-958): after the MDBX_APPEND insert, the further append and the in-place MDBX_CURRENT update
 * mdbx_cursor_eof() does not report the eof, MDBX_GET_CURRENT answers the new item, MDBX_PREV
 * re-enters the record before it and MDBX_NEXT walks forward from it.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0958";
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

int put_cur(MDBX_cursor *mc, const char *key, const char *value, MDBX_put_flags_t flags) {
  MDBX_val k = kv(key), v = kv(value);
  return mdbx_cursor_put(mc, &k, &v, flags);
}

bool pair_is(const MDBX_val &k, const MDBX_val &v, const char *key, const char *value) {
  return (v.iov_len == std::strlen(value)) && (k.iov_len == std::strlen(key)) &&
         std::memcmp(k.iov_base, key, k.iov_len) == 0 && std::memcmp(v.iov_base, value, v.iov_len) == 0;
}

/* after a writing put the cursor stands on the new item: the eof is not reported, GET_CURRENT
 * answers it and PREV re-enters the record before it */
void post_put_probes(MDBX_cursor *mc, const char *key, const char *value, const char *prev_key,
                     const char *prev_value) {
  char what[80];
  std::snprintf(what, sizeof what, "%s/%s: the eof is not reported after the put", key, value);
  ck(mdbx_cursor_eof(mc) == MDBX_RESULT_FALSE, what);
  MDBX_val k = {}, v = {};
  std::snprintf(what, sizeof what, "%s/%s: GET_CURRENT answers the new item", key, value);
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, what);
  ck(pair_is(k, v, key, value), what);
  std::snprintf(what, sizeof what, "%s/%s: PREV re-enters the previous record", key, value);
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, what);
  ck(pair_is(k, v, prev_key, prev_value), what);
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_SUCCESS, "NEXT returns to the new item");
  ck(pair_is(k, v, key, value), "NEXT answers the new item again");
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin");
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS, "dbi_open");
  ck_rc(put_kv(txn, dbi, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "seed k1");
  ck_rc(put_kv(txn, dbi, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS, "seed k2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit seed");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, dbi, &mc), MDBX_SUCCESS, "cursor_open");

  /* the append from a fresh cursor: the cursor lands on the appended item */
  ck_rc(put_cur(mc, "k3", "v3", MDBX_APPEND), MDBX_SUCCESS, "append k3/v3");
  post_put_probes(mc, "k3", "v3", "k2", "v2");

  /* the further append follows the cursor's position */
  ck_rc(put_cur(mc, "k4", "v4", MDBX_APPEND), MDBX_SUCCESS, "append k4/v4");
  post_put_probes(mc, "k4", "v4", "k3", "v3");

  /* the in-place update by MDBX_CURRENT keeps the cursor on the item */
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "move to k3");
  ck_rc(put_cur(mc, "k3", "v33", MDBX_CURRENT), MDBX_SUCCESS, "update k3 by CURRENT");
  post_put_probes(mc, "k3", "v33", "k2", "v2");

  /* the no-seek MDBX_CURRENT leg: the writing put arrives with the eof marks set (the cursor is
   * parked by MDBX_LAST + MDBX_NEXT) and only the write clears them, leaving the cursor on the
   * written item */
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "LAST for the parked put");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "NEXT parks the cursor");
  ck_rc(put_cur(mc, "k4", "w4", MDBX_CURRENT), MDBX_SUCCESS, "put(CURRENT) from the park");
  post_put_probes(mc, "k4", "w4", "k3", "v33");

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
    std::printf("issue_gh0958: FAILED\n");
  return rc;
}
