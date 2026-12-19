/* mdbx_txn_amend() starts the environment's basal write transaction and must leave it usable
 * (issue gh-696): on an environment handle whose first write transaction is the amendment - the
 * normal case for a process that begins with a read - the basal transaction was returned with the
 * zeroed signature, so mdbx_put()/mdbx_txn_commit() answered MDBX_EBADSIGN and the write lock
 * stayed held. The amendment is followed by a commit and by an abort, mdbx_txn_flags() never
 * answers MDBX_TXN_INVALID for it, the write lock is released once the amended transaction is
 * terminated (a MDBX_TXN_TRY write begins), and the control amendment after a regular write
 * transaction keeps working.
 *
 * Re-derived for the stable test suite: plain main() over the public C API, the oracles are the
 * API answers. The database files are removed on every exit path: run()'s locals close the
 * handles, main() removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0696";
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

/* seeds the database file with the single record and closes the handle */
bool make_db(const mdbx::path &db) {
  try {
    mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
    MDBX_txn *txn = nullptr;
    if (mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr) != MDBX_SUCCESS)
      return false;
    MDBX_dbi dbi = 0;
    if (mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi) != MDBX_SUCCESS)
      return false;
    if (put_kv(txn, dbi, "k0", "v0", MDBX_UPSERT) != MDBX_SUCCESS)
      return false;
    if (mdbx_txn_commit(txn) != MDBX_SUCCESS)
      return false;
    return true;
  } catch (...) {
    return false;
  }
}

/* the terminated amendment must not leak the write lock: a MDBX_TXN_TRY write transaction starts */
void must_unlock(MDBX_env *env) {
  MDBX_txn *probe = nullptr;
  ck_rc(mdbx_txn_begin_ex(env, nullptr, MDBX_TXN_TRY, &probe, nullptr), MDBX_SUCCESS,
        "the write lock is released after the amendment");
  if (probe)
    mdbx_txn_abort(probe);
}

/* the amendment leg: read, upgrade the snapshot by the amendment, use and terminate the write */
void amend_leg(mdbx::env_managed &env, bool commit, const char *what) {
  MDBX_txn *reader = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &reader, nullptr), MDBX_SUCCESS, what);
  ck_rc(mdbx_txn_amend(reader, &reader, MDBX_TXN_READWRITE, nullptr), MDBX_SUCCESS,
        "the amendment starts the write transaction");
  ck((mdbx_txn_flags(reader) & MDBX_TXN_INVALID) != MDBX_TXN_INVALID, "the amended handle is not invalid");

  MDBX_dbi dbi = 0;
  ck_rc(mdbx_dbi_open(reader, nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS, "dbi_open on the amended txn");
  ck_rc(put_kv(reader, dbi, "k1", "amended", MDBX_UPSERT), MDBX_SUCCESS, "put on the amended txn");
  if (commit)
    ck_rc(mdbx_txn_commit(reader), MDBX_SUCCESS, "commit of the amended txn");
  else
    ck_rc(mdbx_txn_abort(reader), MDBX_SUCCESS, "abort of the amended txn");
  must_unlock(env.handle());

  /* the committed amendment is readable back; the aborted one leaves no trace of its write */
  MDBX_txn *verify = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &verify, nullptr), MDBX_SUCCESS, "verify txn");
  MDBX_dbi vdbi = 0;
  ck_rc(mdbx_dbi_open(verify, nullptr, MDBX_DB_DEFAULTS, &vdbi), MDBX_SUCCESS, "verify dbi_open");
  MDBX_val key = kv("k1"), got = {};
  const int rc = mdbx_get(verify, vdbi, &key, &got);
  if (commit) {
    ck_rc(rc, MDBX_SUCCESS, "the committed amendment is readable");
    ck(got.iov_len == 7 && std::memcmp(got.iov_base, "amended", 7) == 0, "the amended value is read back");
  } else {
    ck_rc(rc, MDBX_NOTFOUND, "the aborted amendment's write is absent");
    MDBX_val seed_key = kv("k0"), seed_got = {};
    ck_rc(mdbx_get(verify, vdbi, &seed_key, &seed_got), MDBX_SUCCESS, "the seed record survives the abort");
    ck(seed_got.iov_len == 2 && std::memcmp(seed_got.iov_base, "v0", 2) == 0, "the seed record is intact");
  }
  mdbx_txn_abort(verify);
}

int run(const mdbx::path &db) {
  ck(make_db(db), "the seed database is made");

  /* leg 1: the first write transaction of the handle is the amendment, committed */
  {
    mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
    amend_leg(env, true, "the first-write amendment (commit)");
  }
  /* each leg starts from the pure seed: the committed write of the previous leg must not answer
   * the abort leg's verification */
  mdbx::env::remove(db);
  ck(make_db(db), "the seed database is re-made for the abort leg");
  /* leg 2: the same, aborted */
  {
    mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
    amend_leg(env, false, "the first-write amendment (abort)");
  }
  mdbx::env::remove(db);
  ck(make_db(db), "the seed database is re-made for the control");
  /* the control: an amendment after a write transaction mdbx_txn_begin_ex() started */
  {
    mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), mdbx::env::operate_parameters(8));
    MDBX_txn *txn = nullptr;
    ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "control write txn");
    mdbx_txn_abort(txn);
    amend_leg(env, true, "the control amendment");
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
    std::printf("issue_gh0696: FAILED\n");
  return rc;
}
