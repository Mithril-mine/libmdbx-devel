/* The del-park - the end-of-data park a deletion of the last record (or of the last key's dupset)
 * leaves, z_eof_soft | z_eof_hard, physically on the now-last record - refuses the whole CRUD of
 * the eof zone (issue gh-691): GET_CURRENT answers MDBX_NOTFOUND, put(MDBX_CURRENT) MDBX_NOTFOUND,
 * del MDBX_ENODATA, and the cut-API endpoints (mdbx_cursor_bunch_delete(),
 * mdbx_cursor_delete_range()) MDBX_ENODATA instead of acting on the record the park stands on.
 * The table and the park are unchanged by the refusals, MDBX_PREV re-enters the record, and the
 * readable eof-soft park (MDBX_LAST + MDBX_NEXT) keeps working as the control.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0691";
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

/* the del-park probes: read, replace, delete and both cut endpoints refuse, nothing changes */
void park_probes(MDBX_cursor *mc, MDBX_dbi dbi, MDBX_txn *txn, const char *table) {
  char what[72];
  MDBX_val k = {}, v = {};
  std::snprintf(what, sizeof what, "%s: GET_CURRENT refuses from the del-park", table);
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_NOTFOUND, what);
  std::snprintf(what, sizeof what, "%s: put(CURRENT) refuses from the del-park", table);
  ck_rc(put_cur(mc, "zzz", "injected", MDBX_CURRENT), MDBX_NOTFOUND, what);
  std::snprintf(what, sizeof what, "%s: del refuses from the del-park", table);
  ck_rc(mdbx_cursor_del(mc, (MDBX_put_flags_t)0), MDBX_ENODATA, what);
  std::snprintf(what, sizeof what, "%s: bunch_delete refuses from the del-park", table);
  uint64_t affected = 777;
  ck_rc(mdbx_cursor_bunch_delete(mc, MDBX_DELETE_CURRENT_VALUE, &affected), MDBX_ENODATA, what);
  ck(affected == 777, "bunch_delete refusal does not touch the counter");
  std::snprintf(what, sizeof what, "%s: delete_range(begin) refuses from the del-park", table);
  ck_rc(mdbx_cursor_delete_range(mc, nullptr, true, &affected), MDBX_ENODATA, what);
  std::snprintf(what, sizeof what, "%s: delete_range(end) refuses from the del-park", table);
  ck_rc(mdbx_cursor_delete_range(nullptr, mc, true, &affected), MDBX_ENODATA, what);
  std::snprintf(what, sizeof what, "%s: the park stays unchanged", table);
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_NOTFOUND, what);
  (void)dbi;
  (void)txn;
}

/* the count of the records the table holds */
size_t count_records(MDBX_txn *txn, MDBX_dbi dbi) {
  MDBX_cursor *mc = nullptr;
  if (mdbx_cursor_open(txn, dbi, &mc) != MDBX_SUCCESS)
    return size_t(-1);
  size_t count = 0;
  MDBX_val k = {}, v = {};
  int rc = mdbx_cursor_get(mc, &k, &v, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ++count;
    rc = mdbx_cursor_get(mc, &k, &v, MDBX_NEXT);
  }
  mdbx_cursor_close(mc);
  return (rc == MDBX_NOTFOUND) ? count : size_t(-1);
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));

  /* the plain table: k1 -> v1, k2 -> v2; the deletion of the last record parks the cursor */
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin plain");
  MDBX_dbi plain = 0;
  ck_rc(mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &plain), MDBX_SUCCESS, "dbi_open plain");
  ck_rc(put_kv(txn, plain, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "seed k1");
  ck_rc(put_kv(txn, plain, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS, "seed k2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit plain");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn plain");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open plain");
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "LAST");
  ck(val_is(k, "k2"), "LAST answers k2");
  ck_rc(mdbx_cursor_del(mc, (MDBX_put_flags_t)0), MDBX_SUCCESS, "the deletion of the last record");
  park_probes(mc, plain, txn, "plain");

  /* the previous record is intact, and PREV re-enters it */
  ck(count_records(txn, plain) == 1, "exactly one record survives the refusals");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_PREV), MDBX_SUCCESS, "PREV re-enters the record");
  ck(val_is(k, "k1") && val_is(v, "v1"), "PREV answers k1/v1");
  mdbx_cursor_close(mc);
  /* the control below reads the eof-soft park on the surviving record: the deletion of k2 must
   * persist, for the aborted transaction would leave k2 in place and the park would stand on it */
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit the k1-only state for the control");

  /* the control: the readable eof-soft park (MDBX_LAST + MDBX_NEXT) keeps working, and the cut
   * entries consume it - they act on the record the park stands on instead of tripping the
   * cutoff walk */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn control");
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open control");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "control LAST");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "control NEXT past the end");
  ck(mdbx_cursor_eof(mc) == MDBX_RESULT_TRUE, "control the eof-soft park reports the eof");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "control GET_CURRENT in the soft park");
  ck(val_is(k, "k1") && val_is(v, "v1"), "control GET_CURRENT answers the record");

  ck_rc(put_kv(txn, plain, "j0", "j0", MDBX_UPSERT), MDBX_SUCCESS, "seed j0 before the park");
  uint64_t affected = 777;
  ck_rc(mdbx_cursor_bunch_delete(mc, MDBX_DELETE_BEFORE_EXCLUDING, &affected), MDBX_SUCCESS,
        "bunch_delete BEFORE_EXCLUDING from the readable park");
  ck(affected == 1, "the bunch cut removed exactly the record before the park's");
  ck(count_records(txn, plain) == 1, "exactly k1 remains after the bunch cut");

  ck_rc(put_kv(txn, plain, "j0", "j0", MDBX_UPSERT), MDBX_SUCCESS, "re-seed j0 for the range cut");
  MDBX_cursor *mc_end = nullptr;
  ck_rc(mdbx_cursor_open(txn, plain, &mc_end), MDBX_SUCCESS, "cursor_open for the range cut");
  ck_rc(mdbx_cursor_get(mc_end, &k, &v, MDBX_LAST), MDBX_SUCCESS, "the end cursor LAST");
  ck_rc(mdbx_cursor_get(mc_end, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "the end cursor parks");
  ck_rc(mdbx_cursor_delete_range(nullptr, mc_end, false, &affected), MDBX_SUCCESS,
        "delete_range with the parked end consumes the park and cuts");
  ck(affected == 1, "the range cut removed exactly j0");
  ck(count_records(txn, plain) == 1, "exactly k1 remains after the range cut");
  mdbx_cursor_close(mc_end);
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the master control leg: the eof-soft park on the last record stays CRUD-capable - the
   * GET_CURRENT answers the record, a writing put leaves the park and del removes it */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn crud control");
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open crud control");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "crud control LAST");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "crud control NEXT parks");
  ck(mdbx_cursor_eof(mc) == MDBX_RESULT_TRUE, "crud control the park reports the eof");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "crud control GET_CURRENT");
  ck(val_is(k, "k1") && val_is(v, "v1"), "crud control GET_CURRENT answers the record");
  ck_rc(put_cur(mc, "k1", "zz", MDBX_CURRENT), MDBX_SUCCESS, "crud control put(CURRENT) writes");
  ck(mdbx_cursor_eof(mc) == MDBX_SUCCESS, "crud control a writing put leaves the park");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_GET_CURRENT), MDBX_SUCCESS, "crud control GET_CURRENT after the put");
  ck(val_is(v, "zz"), "crud control GET_CURRENT answers the written value");
  ck_rc(mdbx_cursor_del(mc, (MDBX_put_flags_t)0), MDBX_SUCCESS, "crud control del removes the record");
  ck(count_records(txn, plain) == 0, "crud control exactly nothing remains");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the DUPSORT table: the deletion of the last key's dupset parks the cursor too */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin dupsort");
  MDBX_dbi dupsort = 0;
  ck_rc(mdbx_dbi_open(txn, "d", (MDBX_db_flags_t)(MDBX_DUPSORT | MDBX_CREATE), &dupsort), MDBX_SUCCESS, "dbi_open dupsort");
  ck_rc(put_kv(txn, dupsort, "a", "x1", MDBX_UPSERT), MDBX_SUCCESS, "seed a/x1");
  ck_rc(put_kv(txn, dupsort, "b", "y1", MDBX_UPSERT), MDBX_SUCCESS, "seed b/y1");
  ck_rc(put_kv(txn, dupsort, "b", "y2", MDBX_UPSERT), MDBX_SUCCESS, "seed b/y2");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit dupsort");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn dupsort");
  ck_rc(mdbx_cursor_open(txn, dupsort, &mc), MDBX_SUCCESS, "cursor_open dupsort");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "dupsort LAST");
  ck(val_is(k, "b"), "dupsort LAST answers b");
  ck_rc(mdbx_cursor_del(mc, MDBX_ALLDUPS), MDBX_SUCCESS, "the deletion of the last key's dupset");
  park_probes(mc, dupsort, txn, "dupsort");
  ck(count_records(txn, dupsort) == 1, "exactly one key survives the dupsort refusals");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(txn);

  /* the DELETE_WHOLE purge is position-independent: the admission and the
   * park consumption do not apply to it, from a fresh cursor (the fresh mark
   * carries the eof bit) and from the del-park alike */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn purge legs");
  ck_rc(mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &plain), MDBX_SUCCESS, "dbi_open purge legs");
  k = MDBX_val{}, v = MDBX_val{};
  affected = 0;
  ck_rc(mdbx_cursor_open(txn, plain, &mc), MDBX_SUCCESS, "cursor_open fresh");
  ck_rc(mdbx_cursor_bunch_delete(mc, MDBX_DELETE_WHOLE, &affected), MDBX_SUCCESS,
        "the fresh cursor purges by DELETE_WHOLE");
  ck(count_records(txn, plain) == 0, "the fresh-cursor purge emptied the table");
  ck_rc(put_kv(txn, plain, "r1", "r1", MDBX_UPSERT), MDBX_SUCCESS, "re-seed r1");
  ck_rc(put_kv(txn, plain, "r2", "r2", MDBX_UPSERT), MDBX_SUCCESS, "re-seed r2");
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_LAST), MDBX_SUCCESS, "re-position LAST on r2");
  ck_rc(mdbx_cursor_del(mc, (MDBX_put_flags_t)0), MDBX_SUCCESS, "the deletion parks the cursor");
  ck_rc(mdbx_cursor_bunch_delete(mc, MDBX_DELETE_WHOLE, &affected), MDBX_SUCCESS,
        "the del-park purges by DELETE_WHOLE");
  ck(count_records(txn, plain) == 0, "the del-park purge emptied the table");
  mdbx_cursor_close(mc);

  /* a refused cut changes no position or state of the caller's cursors:
   * begin in the readable eof-soft park, end in the del-park - the end
   * refuses and the begin's park stays */
  ck_rc(put_kv(txn, plain, "r1", "r1", MDBX_UPSERT), MDBX_SUCCESS, "re-seed r1");
  ck_rc(put_kv(txn, plain, "r2", "r2", MDBX_UPSERT), MDBX_SUCCESS, "re-seed r2");
  MDBX_cursor *mc_begin = nullptr;
  mc_end = nullptr;
  ck_rc(mdbx_cursor_open(txn, plain, &mc_begin), MDBX_SUCCESS, "cursor_open begin");
  ck_rc(mdbx_cursor_open(txn, plain, &mc_end), MDBX_SUCCESS, "cursor_open end");
  ck_rc(mdbx_cursor_get(mc_begin, &k, &v, MDBX_LAST), MDBX_SUCCESS, "begin LAST");
  ck_rc(mdbx_cursor_get(mc_begin, &k, &v, MDBX_NEXT), MDBX_NOTFOUND, "begin parks (readable eof-soft)");
  ck_rc(mdbx_cursor_get(mc_end, &k, &v, MDBX_LAST), MDBX_SUCCESS, "end LAST");
  ck_rc(mdbx_cursor_del(mc_end, (MDBX_put_flags_t)0), MDBX_SUCCESS, "the end deletes the last record");
  ck(mdbx_cursor_eof(mc_begin) == MDBX_RESULT_TRUE, "the begin cursor is in the readable park before the cut");
  ck_rc(mdbx_cursor_delete_range(mc_begin, mc_end, false, &affected), MDBX_ENODATA,
        "the cut refuses: the end is in the del-park");
  ck(mdbx_cursor_eof(mc_begin) == MDBX_RESULT_TRUE, "the refused cut leaves the begin's park unchanged");
  /* the count reflects the end's own deletion above: the refusal changed nothing beyond it */
  ck(count_records(txn, plain) == 1, "the refused cut changed nothing beyond the end's own deletion");
  mdbx_cursor_close(mc_begin);
  mdbx_cursor_close(mc_end);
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
    std::printf("issue_gh0691: FAILED\n");
  return rc;
}
