/* mdbx_dbi_open() of an already-open table, taken by a fresh transaction, answers a usable handle
 * instead of a stale one (issue gh-995): dbi_flags_ex() answers MDBX_SUCCESS with the zeroed
 * state (no MDBX_DBI_STALE bit) and the handle binds a cursor. The registry slot the writer's
 * open took is re-filled by the reader's open by name.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0995";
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

int run(const mdbx::path &db) {
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn_begin seed");
  MDBX_dbi writer_dbi = 0;
  ck_rc(mdbx_dbi_open(txn, "t", MDBX_CREATE, &writer_dbi), MDBX_SUCCESS, "seed dbi_open");
  ck_rc(put_kv(txn, writer_dbi, "k", "v", MDBX_UPSERT), MDBX_SUCCESS, "seed put");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit seed");

  /* the reader's open by name takes the already-open leg (the fetch of the named record) */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS, "read txn");
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, "t", MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS, "the reader's open by name");
  ck(dbi != 0, "the open answered a non-zero handle");

  unsigned flags = 0xABAD, state = 0xABAD;
  ck_rc(mdbx_dbi_flags_ex(txn, dbi, &flags, &state), MDBX_SUCCESS, "dbi_flags_ex of the re-opened handle");
  ck(flags == 0, "the flags are the zeroed defaults");
  ck(state == 0, "the state carries no MDBX_DBI_STALE bit");

  MDBX_cursor *cursor = mdbx_cursor_create(nullptr);
  ck(cursor != nullptr, "the cursor is created");
  ck_rc(mdbx_cursor_bind(txn, cursor, dbi), MDBX_SUCCESS, "the handle binds a cursor");
  MDBX_val k = {}, v = {};
  ck_rc(mdbx_cursor_get(cursor, &k, &v, MDBX_FIRST), MDBX_SUCCESS, "the bound cursor reads the table");
  ck(v.iov_len == 1 && std::memcmp(v.iov_base, "v", 1) == 0, "the bound cursor answers the seed value");
  mdbx_cursor_close(cursor);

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
    std::printf("issue_gh0995: FAILED\n");
  return rc;
}
