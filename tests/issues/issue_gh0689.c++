/* A failed MDBX_SET_RANGE past the end parks a fresh cursor in the same unified past-the-end slot
 * the fast path does (issue gh-689): from any history MDBX_GET_CURRENT answers MDBX_NOTFOUND and
 * mdbx_cursor_put(MDBX_CURRENT) refuses, so the last record is neither read nor overwritten
 * through the miss; the positioned control keeps its answers, and MDBX_PREV from the park
 * re-enters the last record.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0689";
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

bool val_is(const MDBX_val &v, const char *s) {
  return v.iov_len == std::strlen(s) && std::memcmp(v.iov_base, s, v.iov_len) == 0;
}

void seed(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const char *value) {
  ck_rc(put_kv(txn, dbi, key, value, MDBX_UPSERT), MDBX_SUCCESS, "seed put");
}

/* the fresh-cursor miss probes over one table type: miss, GET_CURRENT, the write attempt - all
 * before any movement, in the order that keeps each probe's state intact */
void miss_probes(MDBX_cursor *mc, const char *table) {
  char what[64];
  MDBX_val seek = kv("zzz");
  std::snprintf(what, sizeof what, "%s: SET_RANGE miss", table);
  ck_rc(mdbx_cursor_get(mc, &seek, nullptr, MDBX_SET_RANGE), MDBX_NOTFOUND, what);
  std::snprintf(what, sizeof what, "%s: GET_CURRENT refuses from the miss", table);
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_NOTFOUND, what);
  std::snprintf(what, sizeof what, "%s: put(CURRENT) refuses from the miss", table);
  /* the value is two bytes long, so the DUPFIXED size validation passes and the oracle is the
   * park's refusal, not the value size */
  ck_rc(put_cur(mc, "zzz", "zz", MDBX_CURRENT), MDBX_NOTFOUND, what);
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));

  /* the plain table: k1 -> v1, k2 -> v2. The table is named, for the unnamed one also holds the
   * names of the tables created below, and the control must walk the data records only */
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin plain");
  MDBX_dbi plain = 0;
  ck_rc(mdbx_dbi_open(txn, "p", MDBX_CREATE, &plain), MDBX_SUCCESS, "dbi_open plain");
  seed(txn, plain, "k1", "v1");
  seed(txn, plain, "k2", "v2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit plain");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn plain");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open plain");
  miss_probes(mc, "plain");

  /* the last record is neither overwritten nor readable through the miss */
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "PREV re-enters the last record");
  ck(val_is(k, "k2") && val_is(v, "v2"), "PREV answers the last record");
  MDBX_val probe = kv("k2"), got = {};
  ck_rc(mdbx_get(txn, plain, &probe, &got), MDBX_SUCCESS, "get k2");
  ck(val_is(got, "v2"), "the last record is intact after the refused put");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the DUPSORT table: the last key keeps a dupset */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin dupsort");
  MDBX_dbi dupsort = 0;
  ck_rc(mdbx_dbi_open(txn, "d", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_CREATE), &dupsort), MDBX_SUCCESS, "dbi_open dupsort");
  seed(txn, dupsort, "a", "x1");
  seed(txn, dupsort, "b", "y1");
  seed(txn, dupsort, "b", "y2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit dupsort");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn dupsort");
  ck_rc(mdbx_cursor_open(txn, dupsort, &mc), MDBX_SUCCESS, "cursor_open dupsort");
  miss_probes(mc, "dupsort");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the DUPFIXED table: the dupfix read of the inner page */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin dupfixed");
  MDBX_dbi dupfixed = 0;
  ck_rc(mdbx_dbi_open(txn, "f", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_CREATE), &dupfixed),
        MDBX_SUCCESS, "dbi_open dupfixed");
  seed(txn, dupfixed, "a", "x1");
  seed(txn, dupfixed, "b", "y1");
  seed(txn, dupfixed, "b", "y2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit dupfixed");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn dupfixed");
  ck_rc(mdbx_cursor_open(txn, dupfixed, &mc), MDBX_SUCCESS, "cursor_open dupfixed");
  miss_probes(mc, "dupfixed");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the positioned control: standing on a record the read answers it and the write replaces it */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn control");
  ck_rc(mdbx_dbi_open(txn, "p", MDBX_DB_DEFAULTS, &plain), MDBX_SUCCESS, "dbi_open control");
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open control");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_FIRST), MDBX_SUCCESS, "control FIRST");
  ck(val_is(k, "k1") && val_is(v, "v1"), "control FIRST answers k1/v1");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "control GET_CURRENT");
  ck(val_is(k, "k1"), "control GET_CURRENT answers the record");
  ck_rc(put_cur(mc, "k1", "v9", MDBX_CURRENT), MDBX_SUCCESS, "control put(CURRENT)");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "control GET_CURRENT after put");
  ck(val_is(v, "v9"), "control put(CURRENT) replaced the value");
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
    std::printf("issue_gh0689: FAILED\n");
  return rc;
}
