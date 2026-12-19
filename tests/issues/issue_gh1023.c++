/* The basal commit skips the slain dbi slots (issue gh-1023): when the outer
 * write transaction made a table's slot dirty and a committed nested
 * transaction dropped that table, the outer commit used to hit the
 * !(dbi_state[i] & DBI_SLAIN) assertion in Debug and resurrect the dropped
 * table with an empty record in Release. Now the slain slot is skipped
 * entirely: the commit succeeds and the table stays dropped. The aborted
 * nested drop restores the table with its committed content and the control
 * nested abort keeps the parent's writes.
 *
 * Re-derived for the stable test suite: plain main() over the public C API,
 * the oracles are the API answers. The database files are removed on every
 * exit path: run()'s locals close the handles, main() removes the files
 * after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue1023";
const char kTable[] = "t";
const char kControl[] = "u";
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
int get_kv(MDBX_txn *txn, MDBX_dbi dbi, const char *key, MDBX_val *value) {
  MDBX_val k = kv(key);
  return mdbx_get(txn, dbi, &k, value);
}

/* A committed environment state: the table "t" (default flags) holding k1->v1
 * and the control "u" holding ku->vu. The env stays open, so the writer's open
 * imports the registered handles - the precondition of the deferred-close
 * (DBI_SLAIN) drop path. */
void setup_two_tables(mdbx::env_managed &env) {
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "setup txn");
  MDBX_dbi ht = 0, hu = 0;
  ck_rc(mdbx_dbi_open(txn, kTable, MDBX_CREATE, &ht), MDBX_SUCCESS, "setup open t");
  ck_rc(mdbx_dbi_open(txn, kControl, MDBX_CREATE, &hu), MDBX_SUCCESS, "setup open u");
  ck_rc(put_kv(txn, ht, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "setup put t");
  ck_rc(put_kv(txn, hu, "ku", "vu", MDBX_UPSERT), MDBX_SUCCESS, "setup put u");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "setup commit");
}

/* Whether the named-tables enumeration lists the given name. The enumeration
 * walks the transaction's own MAIN_DBI tree, so a resurrected record of a
 * dropped table is seen here. */
bool main_has(MDBX_txn *txn, const char *name) {
  struct ctx_t {
    const char *name;
    bool found;
  } ctx = {name, false};
  const auto cb = [](void *ctx, const MDBX_txn *, const MDBX_val *name, MDBX_db_flags_t, const MDBX_stat *,
                     MDBX_dbi) noexcept -> int {
    auto *e = (ctx_t *)ctx;
    if (name->iov_len == std::strlen(e->name) && std::memcmp(name->iov_base, e->name, name->iov_len) == 0)
      e->found = true;
    return 0; /* continue */
  };
  ck_rc(mdbx_enumerate_tables(txn, cb, &ctx), MDBX_SUCCESS, "enumerate_tables");
  return ctx.found;
}

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8, 0, mdbx::env::mode::write_file_io));
  setup_two_tables(env);
  MDBX_val v = {};

  /* the issue's scenario: the outer write txn made the table's slot dirty,
   * the nested txn dropped the table and committed, the outer commits without
   * re-opening the name. The commit must succeed and the dropped table must
   * stay dropped. */
  {
    MDBX_txn *w = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &w, nullptr), MDBX_SUCCESS, "leg1 outer");
    MDBX_dbi h1 = 0;
    ck_rc(mdbx_dbi_open(w, kTable, MDBX_DB_DEFAULTS, &h1), MDBX_SUCCESS, "leg1 open t");
    ck_rc(put_kv(w, h1, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS, "leg1 the parent's own write");
    MDBX_txn *n = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), w, MDBX_TXN_READWRITE, &n, nullptr), MDBX_SUCCESS, "leg1 nested begin");
    ck_rc(mdbx_drop(n, h1, true), MDBX_SUCCESS, "leg1 nested drop");
    ck_rc(mdbx_txn_commit(n), MDBX_SUCCESS, "leg1 nested commit");
    /* the committed nested drop slewed the parent's own view */
    {
      MDBX_val probe = {};
      ck_rc(get_kv(w, h1, "k2", &probe), MDBX_BAD_DBI, "leg1 the parent's view is slain");
    }
    /* before the fix a Debug build died in txn_basal_update_tbl_roots()'s
     * !(dbi_state[i] & DBI_SLAIN) assertion, and a Release build wrote the
     * dropped table's record back into the named-tables tree */
    ck_rc(mdbx_txn_commit(w), MDBX_SUCCESS, "leg1 the outer commit");

    /* the dropped table stays dropped: no record, no name to open */
    MDBX_txn *r = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &r, nullptr), MDBX_SUCCESS, "leg1 verify txn");
    ck(!main_has(r, kTable), "the dropped table is not resurrected by the commit");
    MDBX_dbi hr = 0;
    ck_rc(mdbx_dbi_open(r, kTable, MDBX_DB_DEFAULTS, &hr), MDBX_NOTFOUND, "the dropped name opens as NOTFOUND");
    /* the control table is untouched and serves its data; its handle was
     * closed correctly (the slot is re-openable by the name) */
    ck(main_has(r, kControl), "the control table stays in the registry");
    MDBX_dbi hc = 0;
    ck_rc(mdbx_dbi_open(r, kControl, MDBX_DB_DEFAULTS, &hc), MDBX_SUCCESS, "the control table re-opens");
    ck_rc(get_kv(r, hc, "ku", &v), MDBX_SUCCESS, "the control table serves its data");
    ck(v.iov_len == 2 && std::memcmp(v.iov_base, "vu", 2) == 0, "the control data is intact");
    mdbx_txn_abort(r);
  }

  /* the control leg: the nested abort undoes the drop, the parent's slot
   * never carries DBI_SLAIN and its pre-drop write survives the outer commit */
  {
    /* leg1's committed drop removed the table: re-create and re-seed it, for
     * the control needs the table to exist before its nested drop */
    MDBX_txn *w = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &w, nullptr), MDBX_SUCCESS, "leg3 outer");
    MDBX_dbi h1 = 0;
    ck_rc(mdbx_dbi_open(w, kTable, MDBX_CREATE, &h1), MDBX_SUCCESS, "leg3 open t");
    ck_rc(put_kv(w, h1, "k1", "v1", MDBX_UPSERT), MDBX_SUCCESS, "leg3 re-seed k1");
    ck_rc(put_kv(w, h1, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS, "leg3 the parent's own write");
    MDBX_txn *n = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), w, MDBX_TXN_READWRITE, &n, nullptr), MDBX_SUCCESS, "leg3 nested begin");
    ck_rc(mdbx_drop(n, h1, true), MDBX_SUCCESS, "leg3 nested drop");
    ck_rc(mdbx_txn_abort(n), MDBX_SUCCESS, "leg3 nested abort");

    /* the parent's own view is untouched by the nested abort */
    ck_rc(get_kv(w, h1, "k1", &v), MDBX_SUCCESS, "leg3 the committed data serves");
    ck(v.iov_len == 2 && std::memcmp(v.iov_base, "v1", 2) == 0, "leg3 the committed data is v1");
    ck_rc(get_kv(w, h1, "k2", &v), MDBX_SUCCESS, "leg3 the parent's write serves");
    ck(v.iov_len == 2 && std::memcmp(v.iov_base, "v2", 2) == 0, "leg3 the parent's write is v2");
    ck_rc(mdbx_txn_commit(w), MDBX_SUCCESS, "leg3 the outer commit");

    MDBX_txn *r = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &r, nullptr), MDBX_SUCCESS, "leg3 verify txn");
    ck(main_has(r, kTable), "leg3 the table stays in the registry");
    MDBX_dbi hr = 0;
    ck_rc(mdbx_dbi_open(r, kTable, MDBX_DB_DEFAULTS, &hr), MDBX_SUCCESS, "leg3 the table re-opens");
    ck_rc(get_kv(r, hr, "k1", &v), MDBX_SUCCESS, "leg3 v1 survives the commit");
    ck_rc(get_kv(r, hr, "k2", &v), MDBX_SUCCESS, "leg3 v2 survives the commit");
    mdbx_txn_abort(r);
  }

  return g_fail ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  const mdbx::path db = (argc > 1) ? mdbx::path(argv[1]) : kDb;
  mdbx::env::remove(db);
  const int rc = run(db);
  mdbx::env::remove(db);
  if (rc)
    std::printf("issue_gh1023: FAILED\n");
  return rc;
}
