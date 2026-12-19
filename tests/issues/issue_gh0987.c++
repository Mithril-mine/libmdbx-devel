/* A failed mdbx_dbi_open() by name leaves the found handle to its owners (issue gh-987): the
 * incompatible re-open of an already-open table answers MDBX_INCOMPATIBLE without touching the
 * opened-before handle - it keeps serving reads and writes - and a compatible re-open succeeds.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0987";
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
  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(txn, "t", MDBX_CREATE, &dbi), MDBX_SUCCESS, "seed dbi_open");
  ck_rc(put_kv(txn, dbi, "k", "v", MDBX_UPSERT), MDBX_SUCCESS, "seed put");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "commit seed");

  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "txn");
  MDBX_dbi first = 0;
  ck_rc(mdbx_dbi_open(txn, "t", MDBX_DB_DEFAULTS, &first), MDBX_SUCCESS, "the first open by name");

  /* the incompatible re-open of the same name fails with MDBX_INCOMPATIBLE */
  {
    MDBX_dbi conflicting = 0;
    ck_rc(mdbx_dbi_open(txn, "t", MDBX_DUPSORT, &conflicting), MDBX_INCOMPATIBLE,
          "the incompatible re-open answers MDBX_INCOMPATIBLE");
  }

  /* the opened-before handle is untouched: it keeps serving reads and writes */
  MDBX_val key = kv("k"), got = {};
  ck_rc(mdbx_get(txn, first, &key, &got), MDBX_SUCCESS, "the first handle keeps serving reads");
  ck(got.iov_len == 1 && std::memcmp(got.iov_base, "v", 1) == 0, "the read answers the seed value");
  ck_rc(put_kv(txn, first, "k2", "v2", MDBX_UPSERT), MDBX_SUCCESS,
        "the first handle keeps serving writes");

  /* a compatible re-open succeeds and answers the same table */
  MDBX_dbi second = 0;
  ck_rc(mdbx_dbi_open(txn, "t", MDBX_DB_DEFAULTS, &second), MDBX_SUCCESS, "the compatible re-open succeeds");
  MDBX_val k2 = kv("k2"), got2 = {};
  ck_rc(mdbx_get(txn, second, &k2, &got2), MDBX_SUCCESS, "the re-opened handle reads the written record");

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
    std::printf("issue_gh0987: FAILED\n");
  return rc;
}
