/* A cursor over a table dropped and deleted behind its transaction answers MDBX_BAD_DBI instead
 * of aborting (issue gh-976), by the two ways the env dbi-slot is released: the foreign commit
 * behind a reader and the nested commit behind the outer write transaction.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

const mdbx::path kDb = "issue0976";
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

/* creates the only named table of the environment with one record and commits */
void create_sole_table(mdbx::env_managed &env, const char *name) {
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "create txn");
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, name, MDBX_CREATE, &dbi), MDBX_SUCCESS, "create dbi_open");
  ck_rc(put_kv(txn, dbi, "k", "v", MDBX_UPSERT), MDBX_SUCCESS, "create put");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "create commit");
}

/* the cursor over the sole named table answers its record while the table is alive */
void probe_alive(MDBX_cursor *mc) {
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_FIRST), MDBX_SUCCESS, "the alive cursor reads the table");
  ck(v.iov_len == 1 && std::memcmp(v.iov_base, "v", 1) == 0, "the alive cursor answers v");
}

int run(const mdbx::path &db) {
  /* the plain file-io mode, for the nested leg's transaction requires the non-writemap mode */
  const mdbx::env::operate_parameters params(8, 0, mdbx::env::mode::write_file_io);
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), params);
  create_sole_table(env, "t");
  MDBX_txn *reader = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &reader, nullptr), MDBX_SUCCESS, "reader txn");
  MDBX_dbi dbi_t = 0;
  ck_rc(mdbx_dbi_open(reader, "t", MDBX_DB_DEFAULTS, &dbi_t), MDBX_SUCCESS, "reader dbi_open");
  MDBX_cursor *mc = nullptr;
  ck_rc(mdbx_cursor_open(reader, dbi_t, &mc), MDBX_SUCCESS, "reader cursor");
  probe_alive(mc);

  /* the foreign leg: a write transaction of another thread commits the drop behind the reader.
   * It must be the same environment handle, since the dbi-slot release at the commit shrinks this
   * env's handle space - the drowning the cursor answers with MDBX_BAD_DBI. The writer runs in
   * another thread, for the engine refuses the overlapping read and write transactions of one
   * thread */
  int rc_foreign_txn = 0, rc_foreign_open = 0, rc_foreign_drop = 0, rc_foreign_commit = 0;
  std::thread foreign_thread([&]() {
    MDBX_txn *txn = nullptr;
    rc_foreign_txn = mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr);
    if (rc_foreign_txn == MDBX_SUCCESS) {
      MDBX_dbi dbi = 0;
      rc_foreign_open = mdbx_dbi_open(txn, "t", MDBX_DB_DEFAULTS, &dbi);
      if (rc_foreign_open == MDBX_SUCCESS)
        rc_foreign_drop = mdbx_drop(txn, dbi, true);
      rc_foreign_commit = mdbx_txn_commit(txn);
    }
  });
  foreign_thread.join();
  ck_rc(rc_foreign_txn, MDBX_SUCCESS, "foreign txn");
  ck_rc(rc_foreign_open, MDBX_SUCCESS, "foreign dbi_open");
  ck_rc(rc_foreign_drop, MDBX_SUCCESS, "foreign drop");
  ck_rc(rc_foreign_commit, MDBX_SUCCESS, "foreign commit");

  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(mc, &k, &v, MDBX_FIRST), MDBX_BAD_DBI, "the foreign drop answers MDBX_BAD_DBI");
  mdbx_cursor_close(mc);
  mdbx_txn_abort(reader);

  /* the nested leg: the nested commit releases the slot behind the outer write transaction */
  create_sole_table(env, "u");
  MDBX_txn *outer = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &outer, nullptr), MDBX_SUCCESS, "outer txn");
  MDBX_dbi dbi_u = 0;
  ck_rc(mdbx_dbi_open(outer, "u", MDBX_DB_DEFAULTS, &dbi_u), MDBX_SUCCESS, "outer dbi_open");
  MDBX_cursor *outer_cursor = nullptr;
  ck_rc(mdbx_cursor_open(outer, dbi_u, &outer_cursor), MDBX_SUCCESS, "outer cursor");
  probe_alive(outer_cursor);

  MDBX_txn *nested = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), outer, MDBX_TXN_READWRITE, &nested, nullptr), MDBX_SUCCESS, "nested txn");
  MDBX_dbi dbi_n = 0;
  ck_rc(mdbx_dbi_open(nested, "u", MDBX_DB_DEFAULTS, &dbi_n), MDBX_SUCCESS, "nested dbi_open");
  ck_rc(mdbx_drop(nested, dbi_n, true), MDBX_SUCCESS, "nested drop");
  ck_rc(mdbx_txn_commit(nested), MDBX_SUCCESS, "nested commit");

  ck_rc(mdbx_cursor_get(outer_cursor, &k, &v, MDBX_FIRST), MDBX_BAD_DBI,
        "the nested drop answers MDBX_BAD_DBI");
  mdbx_cursor_close(outer_cursor);
  mdbx_txn_abort(outer);

  return g_fail ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  const mdbx::path db = (argc > 1) ? mdbx::path(argv[1]) : kDb;
  mdbx::env::remove(db);
  const int rc = run(db);
  mdbx::env::remove(db);
  if (rc)
    std::printf("issue_gh0976: FAILED\n");
  return rc;
}
