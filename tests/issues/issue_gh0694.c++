/* mdbx_txn_amend() on a read-only environment refuses with MDBX_EACCESS (issue gh-694): it used
 * to take the write lock and then dereference the absent basal transaction, crashing the process
 * instead of answering an error. The refusal precedes the park and the lock, so a refused call
 * leaves the read-only transaction as it was and takes no lock: the retried call answers the same
 * refusal and the read-only transaction stays usable. This is the locked-form leg of the master
 * test (the lck-less induction needs the master-only support infrastructure).
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0694";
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

bool make_db(const mdbx::path &db) {
  try {
    mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::env::operate_parameters(8));
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr) != MDBX_SUCCESS)
      return false;
    MDBX_dbi dbi = 0;
    if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
      return false;
    for (unsigned n = 0; n < 3; ++n) {
      char kb[8], vb[8];
      std::snprintf(kb, sizeof kb, "k%u", n);
      std::snprintf(vb, sizeof vb, "v%u", n);
      MDBX_val key = kv(kb), data = kv(vb);
      if (mdbx_put(txn, dbi, &key, &data, MDBX_UPSERT) != MDBX_SUCCESS)
        return false;
    }
    return mdbx_txn_commit(txn) == MDBX_SUCCESS;
  } catch (...) {
    return false;
  }
}

/* the read-only transaction stays usable after the refused amendment: a cursor walks exactly the
 * three seeded records */
bool must_be_usable(MDBX_txn *txn) {
  MDBX_dbi dbi = 0;
  if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
    return false;
  MDBX_cursor *mc = nullptr;
  if (mdbx_cursor_open(txn, dbi, &mc) != MDBX_SUCCESS)
    return false;
  MDBX_val key = {}, data = {};
  unsigned visited = 0;
  int rc = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST);
  for (; rc == MDBX_SUCCESS; ++visited)
    rc = mdbx_cursor_get(mc, &key, &data, MDBX_NEXT);
  mdbx_cursor_close(mc);
  ck(rc == MDBX_NOTFOUND, "the cursor walk ended with MDBX_NOTFOUND");
  ck(visited == 3, "exactly the three seeded records are walked");
  return rc == MDBX_NOTFOUND && visited == 3;
}

/* the retry answers the same refusal, and the *ptxn contract holds: the refused call left the
 * transaction usable and the environment unchanged */
void must_refuse_again(MDBX_txn *txn, MDBX_txn_flags_t flags) {
  MDBX_txn *wtxn = nullptr;
  ck_rc(mdbx_txn_amend(txn, &wtxn, flags, nullptr), MDBX_EACCESS, "the retried amendment refuses");
  ck(wtxn == nullptr, "the refused amendment writes no handle");
}

int run(const mdbx::path &db) {
  ck(make_db(db), "the seed database is made");

  /* the read-only environment with a lock file: the plain form of the call. The mode must be
   * named explicitly, for the operate_parameters default is a read-write mode and the #694
   * refusal guards the read-only *environment*, not the read-only transaction. */
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters().set_file_mode_bits(0),
                        mdbx::env::operate_parameters(8, 0, mdbx::env::mode::readonly));
  /* the locked environment has a reader table: the engagement of this leg (a lck-less environment
   * has no reader table and mdbx_env_info_ex() answers INT32_MAX) */
  MDBX_envinfo info = {};
  ck_rc(mdbx_env_info_ex(env.handle(), nullptr, &info, sizeof(info)), MDBX_SUCCESS, "env_info_ex");
  ck(info.mi_numreaders != INT32_MAX, "the locked mode was reached");

  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &txn, nullptr), MDBX_SUCCESS,
        "the read transaction of the read-only environment");

  /* the amendment refuses before the park and the lock: the read handle stays the transaction's
   * own, so the raw call on the managed handle is safe here */
  MDBX_txn *wtxn = nullptr;
  ck_rc(mdbx_txn_amend(txn, &wtxn, (MDBX_txn_flags_t)0, nullptr), MDBX_EACCESS, "the amendment refuses");
  ck(wtxn == nullptr, "the refused amendment writes no handle");
  must_refuse_again(txn, (MDBX_txn_flags_t)0);
  ck(must_be_usable(txn), "the read-only transaction stays usable");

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
    std::printf("issue_gh0694: FAILED\n");
  return rc;
}
