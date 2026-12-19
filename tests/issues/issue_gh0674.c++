/* A MDBX_GET_BOTH_RANGE value miss on a key holding exactly one value hollows the cursor like
 * every other exact miss (issue gh-674): the answer is MDBX_NOTFOUND from any pre-state, and the
 * follow-up MDBX_GET_CURRENT answers MDBX_ENODATA - the record the cursor stood on before the
 * miss is neither readable nor writable through it. The multi-value key leg and the hit are the
 * controls.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0674";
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

/* the miss from the given pre-state hollows the cursor: GET_CURRENT answers MDBX_ENODATA */
void miss_hollows(MDBX_cursor *mc, const char *key, const char *value, const char *prestate) {
  char what[80];
  MDBX_val seek_key = kv(key), seek_value = kv(value);
  std::snprintf(what, sizeof what, "%s: GET_BOTH_RANGE miss", prestate);
  ck_rc(mdbx_cursor_get(mc, &seek_key, &seek_value, MDBX_GET_BOTH_RANGE), MDBX_NOTFOUND, what);
  std::snprintf(what, sizeof what, "%s: GET_CURRENT answers ENODATA after the miss", prestate);
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_ENODATA, what);
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin");
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, "d", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_CREATE), &dbi), MDBX_SUCCESS, "dbi_open");
  ck_rc(put_kv(txn, dbi, "a", "x1", MDBX_UPSERT), MDBX_SUCCESS, "seed a/x1 (single value)");
  ck_rc(put_kv(txn, dbi, "b", "x1", MDBX_UPSERT), MDBX_SUCCESS, "seed b/x1");
  ck_rc(put_kv(txn, dbi, "b", "x2", MDBX_UPSERT), MDBX_SUCCESS, "seed b/x2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit seed");

  /* the positioned pre-state: standing on a/x1 the single-value miss leaves nothing readable */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, dbi, &mc), MDBX_SUCCESS, "cursor_open");
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_FIRST), MDBX_SUCCESS, "FIRST");
  ck((k.iov_len == 1 && std::memcmp(k.iov_base, "a", 1) == 0), "FIRST answers a/x1");
  miss_hollows(mc, "a", "zzz", "positioned");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the fresh pre-state */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  ck_rc(mdbx_cursor_open(txn, dbi, &mc), MDBX_SUCCESS, "cursor_open fresh");
  miss_hollows(mc, "a", "zzz", "fresh");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the control: the multi-value key leg and the hit */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  ck_rc(mdbx_cursor_open(txn, dbi, &mc), MDBX_SUCCESS, "cursor_open control");
  miss_hollows(mc, "b", "zzz", "multi-value key");
  k = MDBX_val{}, v = MDBX_val{};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_ENODATA, "the hollow keeps after the control miss");
  MDBX_val hit_key = kv("b"), hit_value = kv("x1");
  ck_rc(mdbx_cursor_get(mc, &hit_key, &hit_value, MDBX_GET_BOTH_RANGE), MDBX_SUCCESS, "the hit control");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "GET_CURRENT after the hit");
  ck((v.iov_len == 2 && std::memcmp(v.iov_base, "x1", 2) == 0), "the hit answers x1");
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
    std::printf("issue_gh0674: FAILED\n");
  return rc;
}
