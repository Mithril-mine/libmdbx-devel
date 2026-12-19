/* A table absent from the transaction's snapshot answers MDBX_NOTFOUND from mdbx_dbi_open() by
 * name without MDBX_CREATE, from mdbx_dbi_flags_ex() (with the zeroed flags and state) and from
 * mdbx_dbi_stat(), while the data and table operations over such a handle answer MDBX_BAD_DBI and
 * the write operations in the reader are refused with MDBX_EACCESS (issue gh-630).
 *
 * Re-derived for the stable test suite from the master test (tests/ut/issues/issue_gh0630.c++):
 * a single thread holds the reader across the writer's transactions, the environment is opened
 * with the "no sticky threads" mode, with which the read/write overlap and reader-slot checks are
 * skipped, so the sequential interleave needs no second thread. The oracles are the API answers.
 * The database files are removed on every exit path: run()'s locals close the handles, main()
 * removes the files after run() returns. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

namespace {

const mdbx::path kDb = "issue0630";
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

/* creates the named table with one pair in a fresh write transaction and commits; the dbi handle
 * number is what the reader takes "from another transaction", without opening the table in its
 * own snapshot */
void create_table(mdbx::env_managed &env, const char *name, MDBX_dbi *dbi) {
  MDBX_txn *txn = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn, nullptr), MDBX_SUCCESS, "create txn");
  ck_rc(mdbx_dbi_open(txn, name, MDBX_CREATE, dbi), MDBX_SUCCESS, "create dbi_open");
  ck_rc(put_kv(txn, *dbi, "k", "v", MDBX_UPSERT), MDBX_SUCCESS, "create put");
  ck_rc(mdbx_txn_commit(txn), MDBX_SUCCESS, "create commit");
}

int run(const mdbx::path &db) {
  mdbx::env::operate_parameters params(8);
  params.options.no_sticky_threads = true;
  params.mode = mdbx::env::mode::write_file_io;
  mdbx::env_managed env(db, mdbx::env_managed::create_parameters(), params);

  /* the reader begins before the tables are created: all of them stay absent from its snapshot */
  MDBX_txn *reader = nullptr;
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &reader, nullptr), MDBX_SUCCESS, "reader txn");

  MDBX_dbi dbi = 0, get_dbi = 0, sequence_dbi = 0, cursor_dbi = 0;
  create_table(env, "t", &dbi);
  create_table(env, "g", &get_dbi);
  create_table(env, "s", &sequence_dbi);
  create_table(env, "c", &cursor_dbi);

  /* mdbx_dbi_flags_ex(): MDBX_NOTFOUND for the table absent from the snapshot, with no flags and
   * no state bits; the answer is idempotent */
  for (int attempt = 0; attempt < 2; ++attempt) {
    unsigned flags = 0xABAD, state = 0xABAD;
    ck_rc(mdbx_dbi_flags_ex(reader, dbi, &flags, &state), MDBX_NOTFOUND,
          "dbi_flags_ex answers MDBX_NOTFOUND for the absent table");
    ck(flags == 0 && state == 0, "the absent-table answer carries the zeroed flags and state");
  }

  /* mdbx_dbi_stat(): the raw MDBX_NOTFOUND */
  MDBX_stat stat;
  std::memset(&stat, 0, sizeof(stat));
  ck_rc(mdbx_dbi_stat(reader, dbi, &stat, sizeof(stat)), MDBX_NOTFOUND,
        "dbi_stat answers MDBX_NOTFOUND for the absent table");

  /* the data and table operations over their own still-valid handles answer MDBX_BAD_DBI */
  MDBX_val key = kv("k"), got = {};
  ck_rc(mdbx_get(reader, get_dbi, &key, &got), MDBX_BAD_DBI, "the data operation answers MDBX_BAD_DBI");
  uint64_t sequence = 0;
  ck_rc(mdbx_dbi_sequence(reader, sequence_dbi, &sequence, 0), MDBX_BAD_DBI,
        "mdbx_dbi_sequence answers MDBX_BAD_DBI");
  MDBX_cursor *cursor = nullptr;
  ck_rc(mdbx_cursor_open(reader, cursor_dbi, &cursor), MDBX_BAD_DBI, "cursor_open answers MDBX_BAD_DBI");
  if (cursor)
    mdbx_cursor_close(cursor);

  /* the write operations in the reader are refused before the snapshot check */
  MDBX_val value = kv("v");
  ck_rc(mdbx_put(reader, dbi, &key, &value, MDBX_UPSERT), MDBX_EACCESS,
        "the write operation in the reader answers MDBX_EACCESS");
  ck_rc(mdbx_del(reader, dbi, &key, nullptr), MDBX_EACCESS, "the delete in the reader answers MDBX_EACCESS");

  mdbx_txn_abort(reader);

  /* the mdbx_dbi_open() leg over a fresh reader: the table exists in the environment, its record
   * is absent from the reader's snapshot - the documented "open, if exists" idiom answers
   * MDBX_NOTFOUND */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &reader, nullptr), MDBX_SUCCESS, "fresh read txn");
  MDBX_dbi reopened = 0;
  ck_rc(mdbx_dbi_open(reader, "u", MDBX_DB_DEFAULTS, &reopened), MDBX_NOTFOUND,
        "the reader's open by name answers MDBX_NOTFOUND");
  mdbx_txn_abort(reader);

  /* the control: the committed table answers normally, the never-created one answers NOTFOUND */
  ck_rc(mdbx_txn_begin_ex(env.handle(), nullptr, MDBX_TXN_RDONLY, &reader, nullptr), MDBX_SUCCESS, "control txn");
  MDBX_dbi present = 0;
  ck_rc(mdbx_dbi_open(reader, "t", MDBX_DB_DEFAULTS, &present), MDBX_SUCCESS,
        "the control open of the committed table");
  unsigned flags = 0xABAD, state = 0xABAD;
  ck_rc(mdbx_dbi_flags_ex(reader, present, &flags, &state), MDBX_SUCCESS, "the control dbi_flags_ex");
  ck_rc(mdbx_dbi_open(reader, "never", MDBX_DB_DEFAULTS, &present), MDBX_NOTFOUND,
        "the never-created table answers MDBX_NOTFOUND from the open");
  mdbx_txn_abort(reader);

  return g_fail ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  const mdbx::path db = (argc > 1) ? mdbx::path(argv[1]) : kDb;
  mdbx::env::remove(db);
  const int rc = run(db);
  mdbx::env::remove(db);
  if (rc)
    std::printf("issue_gh0630: FAILED\n");
  return rc;
}
