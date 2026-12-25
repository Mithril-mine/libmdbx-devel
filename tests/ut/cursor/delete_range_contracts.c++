/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "cut-model.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* Deterministic contract corners of mdbx_cursor_delete_range() and
 * mdbx_cursor_bunch_delete() on DUPSORT tables - the verified-green
 * behaviors, complementary to the randomized model of bunches_removal and
 * the simple cases of defrag-cursors:
 *
 *  - a range inside one dup bush cuts exactly the covered duplicates
 *    (end_including honored);
 *  - a range across keys removes full bushes in the middle and the covered
 *    parts at the edges; NULL begin/end mean the first/last item;
 *  - the argument contract: both-NULL is EINVAL, a cursor with no record to
 *    act on is ENODATA (both for delete_range and bunch_delete; since the
 *    issue https://github.com/Mithril-mine/libmdbx-devel/issues/670 change the refusal of bunch_delete
 *    runs before any clone work, where the up-front test of the issue
 *    https://github.com/Mithril-mine/libmdbx-devel/issues/503 fix stood), cursors of different tables are EINVAL;
 *  - a neighbor cursor positioned inside/near the deleted range survives
 *    the cutoff and stays iterable to the exact remaining model
 *    (the SAFE-A restore of the internal clone list);
 *  - the admission of the edge states
 *    (<https://github.com/Mithril-mine/libmdbx-devel/issues/670>): each action
 *    acts on the record of its own scope, and is refused with MDBX_ENODATA
 *    before any deletion when the cursor has none. DELETE_CURRENT_VALUE and
 *    DELETE_CURRENT_MULTIVAL_ALL are the plain delete of mdbx_cursor_del(),
 *    which answers the edge states itself; the *_CURRENT_MULTIVAL_BEFORE/AFTER_*
 *    need a value of the key under the cursor; the *_BEFORE/AFTER_* and each
 *    positioned endpoint of delete_range act on the record MDBX_GET_CURRENT
 *    answers, consuming the readable deferred states (z_after_delete, the
 *    tail mark with a following record, eof-soft) and refusing the rest
 *    (fresh, hollow after a failed exact seek, past the end, the DUPSORT tail
 *    without a following record); a refused cut changes no state; DELETE_WHOLE
 *    stays position-independent
 *    (<https://github.com/Mithril-mine/libmdbx-devel/issues/503>);
 *  - an *_AFTER_EXCLUDING action with nothing after the current record
 *    leaves the cursor on it, usable: MDBX_PREV answers the record before
 *    it and the plain delete removes it, from a seek and from
 *    MDBX_LAST / MDBX_LAST_DUP alike;
 *  - the state matrix cut_state_matrix runs every action and every form of
 *    the range from every state the public API leaves a cursor in.
 *
 * the seek encoding of a past-end miss is unified since the issue-689 normalization (every
 * search path parks ki == numkeys); the known gap delete-range-tokey-equal-cursor-fill
 * (a TO_KEY_EQUAL miss fills the cursor on the neighbor record) remains: the
 * hand-picked cells position their
 * range endpoints on real pairs via SET_KEY/GET_BOTH, or bring one to a
 * state of the admission through a delete; the path-dependent follow-ups of
 * that gap are deliberately not asserted.
 *
 * The unit owns its environment, transactions and cursors through the managed classes of the C++ API
 * (tests/AGENTS.md, "Hygiene and handles"). The operations are C calls on the handles: the exact
 * code of every step is the scenario, and the C++ wrappers of the cut APIs return number_of_affected of
 * a successful cut alone.
 *
 * The environments answer a commit without a flush (`MDBX_SAFE_NOSYNC`), the lightest mode for a test
 * that does not test durability (docs/engineering/test-durability-strategy.md, §1): the units commit
 * a transaction per scenario, and a durable commit costs from tens to hundreds of milliseconds on the
 * Windows runners of CI. */

namespace {

constexpr unsigned kKeys = 10, kDups = 5;
/* "k"/"v" + the digits of the largest unsigned + NUL = 12 bytes; 16 is the
 * cut_model.h++ key_of() bound: any unsigned argument fits whole, which the
 * GCC -m32 range analysis (k up to 536870910 from nvals.size(), the m32
 * build break of the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1137) proves possible */
constexpr unsigned kTextBuf = 16;
const char *kDb = "delete-range.mdbx";

MDBX_val key_of(char *buf, unsigned k) {
  std::snprintf(buf, kTextBuf, "k%02u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

MDBX_val dup_of(char *buf, unsigned v) {
  std::snprintf(buf, kTextBuf, "v%u", v);
  return MDBX_val{buf, std::strlen(buf)};
}

/* positions the cursor exactly on (key, dup) via GET_BOTH */
void must_position(MDBX_cursor *mc, unsigned k, unsigned v) {
  char kb[kTextBuf], vb[kTextBuf];
  MDBX_val key = key_of(kb, k), dup = dup_of(vb, v);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &key, &dup, MDBX_GET_BOTH));
}

void fill_table(MDBX_txn *txn, MDBX_dbi dbi) {
  for (unsigned k = 0; k < kKeys; ++k) {
    char kb[kTextBuf];
    const MDBX_val key = key_of(kb, k);
    for (unsigned v = 0; v < kDups; ++v) {
      char vb[kTextBuf];
      MDBX_val dup = dup_of(vb, v);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, const_cast<MDBX_val *>(&key), &dup, MDBX_APPENDDUP));
    }
  }
}

/* the expected remaining content as "k,v" strings */
using model_t = std::vector<std::pair<unsigned, unsigned>>;

model_t model_all() {
  model_t m;
  for (unsigned k = 0; k < kKeys; ++k)
    for (unsigned v = 0; v < kDups; ++v)
      m.emplace_back(k, v);
  return m;
}

void expect_content(const mdbx::txn &txn, MDBX_dbi dbi, const model_t &model) {
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, model.size());
    char kb[kTextBuf], vb[kTextBuf];
    const MDBX_val want_key = key_of(kb, model[i].first);
    const MDBX_val want_dup = dup_of(vb, model[i].second);
    EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len));
    EXPECT_EQ(want_key.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want_dup.iov_base, data.iov_base, data.iov_len));
    EXPECT_EQ(want_dup.iov_len, data.iov_len);
    ++i;
    rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT);
  }
  ASSERT_EQ(MDBX_NOTFOUND, rc);
  EXPECT_EQ(model.size(), i);
}

model_t model_drop_range(model_t m, unsigned k1, unsigned v1, unsigned k2, unsigned v2, bool end_including) {
  model_t out;
  for (const auto &kv : m) {
    const auto row = [](std::pair<unsigned, unsigned> p) { return std::pair<uint64_t, uint64_t>(p.first, p.second); };
    const auto begin = row({k1, v1});
    const auto end = row({k2, v2});
    const auto cur = row(kv);
    const bool in_range = end_including ? (cur >= begin && cur <= end) : (cur >= begin && cur < end);
    if (!in_range)
      out.push_back(kv);
  }
  return out;
}

} // namespace

TEST(delete_range_contracts, dupsort_axes) {
  /* DUPSORT = 0x04, DUPSORT|DUPFIXED = 0x14: one database file per axis */
  const env_files_guard guard({kDb, "dr-00000004.mdbx", "dr-00000014.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const MDBX_db_flags_t axes[] = {MDBX_DUPSORT, static_cast<MDBX_db_flags_t>(MDBX_DUPSORT | MDBX_DUPFIXED)};

  for (const MDBX_db_flags_t flags : axes) {
    /* a fresh database per axis; every sub-case re-fills it so the counts
     * stay independent */
    char dbname[16];
    std::snprintf(dbname, sizeof dbname, "dr-%08x", static_cast<unsigned>(flags));
    const std::string dbpath = std::string(dbname) + ".mdbx";
    mdbx_env_delete(dbpath.c_str(), MDBX_ENV_JUST_DELETE);

    mdbx::env_managed env(dbpath.c_str(), mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

    auto refill = [&](MDBX_dbi *dbi) {
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", static_cast<MDBX_db_flags_t>(flags | MDBX_CREATE), dbi));
      /* sub-cases share the axis database: purge the previous content,
       * since re-appending an exact duplicate is MDBX_EKEYMISMATCH */
      ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), *dbi, false));
      fill_table(txn.handle(), *dbi);
      ASSERT_NO_THROW(txn.commit());
    };

    /* --- an inner-bush range, inclusive end ---------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
      must_position(begin.handle(), 3, 1);
      must_position(end.handle(), 3, 3);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
      EXPECT_EQ(3u, affected);
      expect_content(txn, dbi, model_drop_range(model_all(), 3, 1, 3, 3, true));
      ASSERT_NO_THROW(txn.commit());
    }

    /* --- the same range with an exclusive end -------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
      must_position(begin.handle(), 3, 1);
      must_position(end.handle(), 3, 3);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), false, &affected));
      EXPECT_EQ(2u, affected) << "the end cursor's item must survive an exclusive end";
      expect_content(txn, dbi, model_drop_range(model_all(), 3, 1, 3, 3, false));
      ASSERT_NO_THROW(txn.commit());
    }

    /* --- a range across keys with partial bushes at the edges ---------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
      must_position(begin.handle(), 2, 3);
      must_position(end.handle(), 5, 1);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
      EXPECT_EQ(2u + 2 * kDups + 2u, affected);
      expect_content(txn, dbi, model_drop_range(model_all(), 2, 3, 5, 1, true));
      ASSERT_NO_THROW(txn.commit());
    }

    /* --- the NULL-sided forms ------------------------------------------ */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed end = txn.open_cursor(dbi);
      must_position(end.handle(), 1, 1);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(nullptr, end.handle(), true, &affected));
      EXPECT_EQ(kDups + 2u, affected) << "NULL begin = the first item";
      expect_content(txn, dbi, model_drop_range(model_all(), 0, 0, 1, 1, true));
      ASSERT_NO_THROW(txn.commit());
    }
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed begin = txn.open_cursor(dbi);
      must_position(begin.handle(), 8, 2);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), nullptr, true, &affected));
      EXPECT_EQ(3u + kDups, affected) << "NULL end = the last item";
      expect_content(txn, dbi, model_drop_range(model_all(), 8, 2, kKeys - 1, kDups - 1, true));
      ASSERT_NO_THROW(txn.commit());
    }

    /* --- the refusal contract ------------------------------------------ */
    {
      MDBX_dbi dbi, other;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "other", MDBX_DUPSORT | MDBX_CREATE, &other));
      uint64_t affected = 12345;
      EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_delete_range(nullptr, nullptr, true, &affected))
          << "both sides NULL is refused";
      mdbx::cursor_managed fresh = txn.open_cursor(dbi), positioned = txn.open_cursor(dbi);
      must_position(positioned.handle(), 4, 2);
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(fresh.handle(), positioned.handle(), true, &affected))
          << "an unpositioned cursor is refused";
      mdbx::cursor_managed foreign = txn.open_cursor(other);
      { /* position the foreign cursor: the unpositioned check (ENODATA)
         * runs before the same-table check, so only a pointed cursor of a
         * different table reaches the EINVAL branch */
        MDBX_val k = {(void *)"z", 1}, v = {(void *)"z", 1};
        ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), other, &k, &v, MDBX_UPSERT));
        ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(foreign.handle(), &k, &v, MDBX_SET_KEY));
      }
      EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_delete_range(foreign.handle(), positioned.handle(), true, &affected))
          << "cursors of different tables are refused";
      /* a bunch action on an unpositioned cursor is refused up front, with
       * no clone/registration work (issue https://github.com/Mithril-mine/libmdbx-devel/issues/503: the refusal used to
       * reach tree_cutoff_range() with a mismatched axe stack and abort the assert-enabled builds) */
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(fresh.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected))
          << "a bunch action on an unpositioned cursor is refused";
      /* and the refusal leaves the cursor list consistent: a subsequent
       * range operation on the same table still works */
      mdbx::cursor_managed begin2 = txn.open_cursor(dbi), end2 = txn.open_cursor(dbi);
      must_position(begin2.handle(), 6, 0);
      must_position(end2.handle(), 6, 2);
      uint64_t affected2 = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin2.handle(), end2.handle(), true, &affected2));
      EXPECT_EQ(3u, affected2);
      expect_content(txn, dbi, model_drop_range(model_all(), 6, 0, 6, 2, true));
    }

    /* --- a neighbor cursor survives the cutoff ------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      mdbx::txn_managed txn = env.start_write();
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "t", flags, &dbi));
      mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi), neighbor = txn.open_cursor(dbi);
      must_position(begin.handle(), 1, 4);
      must_position(end.handle(), 4, 0);
      must_position(neighbor.handle(), 3, 2); /* inside the doomed range */
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
      EXPECT_EQ(1u + 2 * kDups + 1u, affected);
      /* the neighbor cursor stays iterable: every visited pair belongs to
       * the remaining content (the fully-deleted keys never reappear) and
       * the scan deterministically reaches the end */
      MDBX_val key, data;
      int rc = mdbx_cursor_get(neighbor.handle(), &key, &data, MDBX_GET_CURRENT);
      EXPECT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_NOTFOUND || rc == MDBX_ENODATA)
          << "the neighbor cursor must stay usable, got " << rc;
      unsigned visited = 0;
      rc = mdbx_cursor_get(neighbor.handle(), &key, &data, MDBX_NEXT);
      while (rc == MDBX_SUCCESS) {
        ++visited;
        const std::string k(static_cast<const char *>(key.iov_base), key.iov_len);
        EXPECT_NE("k02", k);
        EXPECT_NE("k03", k) << "deleted keys must not resurface";
        rc = mdbx_cursor_get(neighbor.handle(), &key, &data, MDBX_NEXT);
      }
      EXPECT_EQ(MDBX_NOTFOUND, rc);
      EXPECT_LE(visited, 6u * kDups) << "the scan cannot exceed the remaining items";
      expect_content(txn, dbi, model_drop_range(model_all(), 1, 4, 4, 0, true));
      ASSERT_NO_THROW(txn.commit());
    }
  }
}

TEST(delete_range_contracts, bunch_actions) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  auto refill = [&](MDBX_dbi *dbi) {
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT | MDBX_CREATE, dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), *dbi, false));
    fill_table(txn.handle(), *dbi);
    ASSERT_NO_THROW(txn.commit());
  };

  /* AFTER_INCLUDING: from the current pair through the end of the table */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT, &dbi));
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 5, 0);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(5 * kDups, affected);
    expect_content(txn, dbi, model_drop_range(model_all(), 5, 0, kKeys - 1, kDups - 1, true));
    ASSERT_NO_THROW(txn.commit());
  }

  /* BEFORE_EXCLUDING: everything strictly before the current pair */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT, &dbi));
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 5, 2);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(5 * kDups + 2u, affected);
    expect_content(txn, dbi, model_drop_range(model_all(), 0, 0, 5, 1, true));
    ASSERT_NO_THROW(txn.commit());
  }

  /* CURRENT_MULTIVAL_ALL on a mid bush removes the whole key */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    mdbx::txn_managed txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DUPSORT, &dbi));
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 2);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_ALL, &affected));
    EXPECT_EQ(kDups, affected);
    expect_content(txn, dbi, model_drop_range(model_all(), 3, 0, 3, kDups - 1, true));
    ASSERT_NO_THROW(txn.commit());
  }
}

/*----------------------------------------------------------------------------*
 * The admission of the cut APIs from the edge states
 * (<https://github.com/Mithril-mine/libmdbx-devel/issues/670>): each action
 * acts on the record of its own scope.
 *
 *  - DELETE_CURRENT_VALUE and DELETE_CURRENT_MULTIVAL_ALL are the plain
 *    delete of mdbx_cursor_del(): they answer every state as it does, and
 *    admit nothing. A cut that first moved such a cursor with MDBX_GET_CURRENT
 *    deleted from the states where the plain delete refuses - the end of the
 *    table, the eof class of an inner cursor, the tail of a dupset - and
 *    MULTIVAL_ALL reached the key that follows the one whose tail was
 *    consumed, instead of the rest of that one.
 *  - the four *_CURRENT_MULTIVAL_BEFORE/AFTER_* act on a value of the key
 *    under the cursor. From the tail of the values of a key, MDBX_GET_CURRENT
 *    answers a record of the next key: the actions refuse with MDBX_ENODATA
 *    there, rather than reach that key.
 *  - the four *_BEFORE/AFTER_* and each positioned endpoint of
 *    mdbx_cursor_delete_range() act on the record MDBX_GET_CURRENT answers. A
 *    cursor without such a record (fresh, hollow after a failed exact seek,
 *    past the end, the DUPSORT tail without a following record) is refused
 *    with MDBX_ENODATA before any deletion, and a readable deferred state
 *    (z_after_delete, the tail-deleted mark with a following record,
 *    z_eof_soft) is consumed, so the cutoff machinery never receives
 *    non-canonical cursors. Without the admission the checking builds hit the
 *    cutoff asserts, and a Release build returns MDBX_SUCCESS from a cut that
 *    deletes records the contract excludes.
 *  - a refused cut changes no state of the cursor: the next operation answers
 *    from it as if the cut had not been called.
 *----------------------------------------------------------------------------*/

namespace {

MDBX_val val_of(char *buf, unsigned k) {
  std::snprintf(buf, kTextBuf, "v%02u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

/* fills a plain table with `count` records "kNN" -> "vNN" */
void fill_plain(MDBX_txn *txn, MDBX_dbi dbi, unsigned count) {
  for (unsigned k = 0; k < count; ++k) {
    char kb[kTextBuf], vb[kTextBuf];
    MDBX_val key = key_of(kb, k), data = val_of(vb, k);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, const_cast<MDBX_val *>(&key), &data, MDBX_UPSERT));
  }
}

/* the expected plain-table content as "kNN=vNN" strings */
void expect_plain(const mdbx::txn &txn, MDBX_dbi dbi, const std::vector<unsigned> &keys) {
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, keys.size());
    char kb[kTextBuf];
    const MDBX_val want = key_of(kb, keys[i]);
    EXPECT_EQ(want.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want.iov_base, key.iov_base, key.iov_len));
    ++i;
    rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT);
  }
  ASSERT_EQ(MDBX_NOTFOUND, rc);
  ASSERT_EQ(keys.size(), i);
}

/* fills a DUPSORT table: key "kNN" carries dups "v0".."v<n-1>" per nvals[] */
void fill_bushes(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<unsigned> &nvals) {
  for (unsigned k = 0; k < nvals.size(); ++k) {
    char kb[kTextBuf];
    const MDBX_val key = key_of(kb, k);
    for (unsigned v = 0; v < nvals[k]; ++v) {
      char vb[kTextBuf];
      std::snprintf(vb, sizeof vb, "v%u", v);
      MDBX_val dup = MDBX_val{vb, std::strlen(vb)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, const_cast<MDBX_val *>(&key), &dup, MDBX_APPENDDUP));
    }
  }
}

/* the expected DUPSORT content: (key-index, dup-value-index) pairs, exact order */
void expect_bushes(const mdbx::txn &txn, MDBX_dbi dbi, const std::vector<std::pair<unsigned, unsigned>> &model) {
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, model.size());
    char kb[kTextBuf], vb[kTextBuf];
    const MDBX_val want_key = key_of(kb, model[i].first);
    std::snprintf(vb, sizeof vb, "v%u", model[i].second);
    const MDBX_val want_dup = MDBX_val{vb, std::strlen(vb)};
    EXPECT_EQ(want_key.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len));
    EXPECT_EQ(want_dup.iov_len, data.iov_len);
    EXPECT_EQ(0, std::memcmp(want_dup.iov_base, data.iov_base, data.iov_len));
    ++i;
    rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT);
  }
  ASSERT_EQ(MDBX_NOTFOUND, rc);
  ASSERT_EQ(model.size(), i);
}

} // namespace

/* bunch_delete on a plain table from every edge state */
TEST(delete_range_contracts, bunch_edge_states_plain) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  /* A write transaction with the table "plain" opened and, on request, refilled
   * with its five records; the cursor is the caller's to open. */
  auto fresh_txn = [&](mdbx::txn_managed &txn, MDBX_dbi &dbi, bool refill) {
    txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "plain", MDBX_CREATE, &dbi));
    if (refill) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
      fill_plain(txn.handle(), dbi, 5);
    }
  };

  /* state H, from a fresh cursor: a failed exact seek leaves the cursor
   * pointed-but-hollow with the stale search stack; MDBX_GET_CURRENT
   * refuses it => the bunch action must refuse too, deleting nothing.
   * Unfixed, the stale stack reached the cut and this action was refused
   * by cursor_del() inside it, without any loss */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the same hollow state after a positioning */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* past the end (since the issue-689 seek normalization every search
   * path lands with ki == numkeys and unreadable eof flags): the same
   * refusal, nothing is deleted. Unfixed,
   * the cut ran from the first record up to this end: an assert abort in a
   * checking build, the whole table deleted in a Release one */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* past the end, the fresh-cursor path: the unified encoding parks the
   * same past-the-end slot as the anchored path, so the action is refused
   * with MDBX_ENODATA and nothing is deleted (unfixed, the fresh-cursor
   * encoding was readable and in a Release build the last record went
   * with the rest) */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* state D (after cursor_del): the record MDBX_GET_CURRENT answers is the
   * next one, the actions act from it */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 2);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(2u, affected) << "k02 was deleted by cursor_del, the action cuts k03..k04";
    expect_plain(txn, dbi, {0, 1});
    ASSERT_NO_THROW(txn.commit());
  }

  /* and the EXCLUDING variants exclude the record MDBX_GET_CURRENT answers:
   * k03 survives, only k04 is cut (used to cut k03..k04) */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 2);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_EXCLUDING, &affected));
    EXPECT_EQ(1u, affected) << "k03, the record GET_CURRENT answers, is excluded; only k04 is cut";
    expect_plain(txn, dbi, {0, 1, 3});
    ASSERT_NO_THROW(txn.commit());
  }

  /* BEFORE_INCLUDING from the pending-delete state cuts the effective
   * current record too */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_BEFORE_INCLUDING, &affected));
    EXPECT_EQ(4u, affected) << "k00..k02 plus k04, the record GET_CURRENT answers and the last remaining one";
    expect_plain(txn, dbi, {});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the eof-soft state (after LAST) is readable: the action acts on the
   * last record, as GET_CURRENT does */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    MDBX_val key, data;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_LAST));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(1u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3});
    ASSERT_NO_THROW(txn.commit());
  }

  /* CURRENT_VALUE is the plain delete: after the del of k01 it deletes
   * k02, the record mdbx_cursor_del() deletes from the same state, not k01
   * again */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_VALUE, &affected));
    EXPECT_EQ(1u, affected) << "the record the plain delete reaches, k02, not the deleted k01 again";
    expect_plain(txn, dbi, {0, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the last record deleted: the cursor is past the end on the former last
   * one, which MDBX_GET_CURRENT refuses with MDBX_NOTFOUND since the issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/691 (before it, the
   * park answered the record and the admission went through it). The plain
   * delete refuses from there, and CURRENT_VALUE is that delete - so the cut
   * refuses with MDBX_ENODATA and removes nothing, where the admission used
   * to make the action delete the former last record and a loop of it walked
   * back through the whole table */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 4);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    MDBX_val data;
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_GET_CURRENT));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_VALUE, &affected));
    EXPECT_EQ(0u, affected);
    /* the cut legs refuse the same way: no record GET_CURRENT answers, so an
     * admission would cut the last record under the park instead */
    affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    EXPECT_EQ(mdbx_cursor_eof(mc.handle()), MDBX_RESULT_TRUE);
    affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    EXPECT_EQ(mdbx_cursor_eof(mc.handle()), MDBX_RESULT_TRUE);
    expect_plain(txn, dbi, {0, 1, 2, 3});
    ASSERT_NO_THROW(txn.commit());
  }

  /* DELETE_WHOLE stays position-independent (issue
   * <https://github.com/Mithril-mine/libmdbx-devel/issues/503>): legal from any
   * state, including fresh and hollow */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_WHOLE, &affected));
    EXPECT_EQ(5u, affected);
    expect_plain(txn, dbi, {});
    ASSERT_NO_THROW(txn.commit());
  }
}

/* bunch_delete on a DUPSORT table from the dupset edge states */
TEST(delete_range_contracts, bunch_edge_states_dupsort) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  /* k01={v0} k02={v0..v3} k03={v0} k04={v0..v3} [k05={v0} - optional] */
  const std::vector<unsigned> bush_no_next = {1, 4, 1, 4};
  const std::vector<unsigned> bush_with_next = {1, 4, 1, 4, 1};
  /* the content after cursor_del consumed the last value (v3) of k03: the
   * tail-deleted state keeps the rest of the table intact */
  const std::vector<std::pair<unsigned, unsigned>> after_tail_del_no_next = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3},
                                                                             {2, 0}, {3, 0}, {3, 1}, {3, 2}};
  const std::vector<std::pair<unsigned, unsigned>> after_tail_del_with_next = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3},
                                                                               {2, 0}, {3, 0}, {3, 1}, {3, 2}, {4, 0}};

  /* The same with the table "bush", refilled with or without the key that
   * follows the last bush of four values. */
  auto fresh_txn = [&](mdbx::txn_managed &txn, MDBX_dbi &dbi, bool with_next) {
    txn = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "bush", MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
    fill_bushes(txn.handle(), dbi, with_next ? bush_with_next : bush_no_next);
  };

  /* state D of the inner cursor (a middle value deleted): the actions act
   * from the value MDBX_GET_CURRENT answers */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 1, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS,
              mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING, &affected));
    EXPECT_EQ(2u, affected) << "v2..v3 of k01: v2 is the value GET_CURRENT answers";
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {3, 3}, {4, 0}});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the same for the EXCLUDING variant: v2 survives (used to be cut) */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 1, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS,
              mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING, &affected));
    EXPECT_EQ(1u, affected) << "only v3: v2, the value GET_CURRENT answers, is excluded";
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {1, 2}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {3, 3}, {4, 0}});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the tail-deleted state after consuming the last value of k03 with no
   * following key: GET_CURRENT refuses => the action must refuse too and
   * change nothing (unfixed, in a Release build: MDBX_SUCCESS and two
   * values gone) */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, false);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA,
              mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_bushes(txn, dbi, after_tail_del_no_next);
    ASSERT_NO_THROW(txn.commit());
  }

  /* the same tail-deleted state with a following key: MDBX_GET_CURRENT
   * answers k04, a record of another key. The multival actions refuse with
   * MDBX_ENODATA instead of reaching that key: the two INCLUDING ones used to
   * delete it, the two EXCLUDING ones answered MDBX_SUCCESS from it */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    for (const MDBX_bunch_action_t action :
         {MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING, MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_INCLUDING,
          MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING}) {
      SCOPED_TRACE(cut_model::name(action));
      uint64_t affected = 777;
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.handle(), action, &affected));
      EXPECT_EQ(0u, affected);
    }
    expect_bushes(txn, dbi, after_tail_del_with_next);
    ASSERT_NO_THROW(txn.commit());
  }

  /* the same state, the action on the records of the table: it acts on the
   * record MDBX_GET_CURRENT answers, k04 */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(1u, affected) << "k04, the record MDBX_GET_CURRENT answers";
    expect_bushes(txn, dbi, after_tail_del_no_next);
    ASSERT_NO_THROW(txn.commit());
  }

  /* MULTIVAL_ALL is the plain delete with MDBX_ALLDUPS: from the same state
   * it removes the rest of the key under the cursor, the three values k03
   * keeps, and not the following k04 (which it used to remove) */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, true);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 777;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_MULTIVAL_ALL, &affected));
    EXPECT_EQ(3u, affected) << "v0..v2 of k03";
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3}, {2, 0}, {4, 0}});
    ASSERT_NO_THROW(txn.commit());
  }

  /* a repeated delete after the tail is a no-op the plain delete answers
   * with MDBX_SUCCESS; CURRENT_VALUE is that delete and answers the same */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, false);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_CURRENT_VALUE, &affected));
    EXPECT_EQ(0u, affected);
    expect_bushes(txn, dbi, after_tail_del_no_next);
    ASSERT_NO_THROW(txn.commit());
  }

  /* DELETE_WHOLE stays legal from the tail-deleted state */
  {
    mdbx::txn_managed txn;
    MDBX_dbi dbi = 0;
    fresh_txn(txn, dbi, false);
    mdbx::cursor_managed mc = txn.open_cursor(dbi);
    must_position(mc.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), MDBX_DELETE_WHOLE, &affected));
    EXPECT_EQ(9u, affected) << "the whole table minus the v3 deleted by cursor_del";
    expect_bushes(txn, dbi, {});
    ASSERT_NO_THROW(txn.commit());
  }
}

/* An *_AFTER_EXCLUDING action with nothing after the current record removes
 * nothing and leaves the cursor on that record, as a failed MDBX_NEXT leaves
 * it: MDBX_PREV answers the record before it, and the plain delete removes
 * the record. The failed step of the action leaves the internal eof mark on
 * the cursor; exposed, MDBX_PREV answered the same record again and the
 * delete refused with MDBX_ENODATA (the class of
 * <https://github.com/Mithril-mine/libmdbx-devel/issues/707>, see
 * <https://github.com/Mithril-mine/libmdbx-devel/issues/814>). Two ways to
 * reach the record: by a seek, with no eof mark (the engine exposed the mark
 * there), and by MDBX_LAST / MDBX_LAST_DUP, whose readable mark the admission
 * consumes. */
TEST(delete_range_contracts, nothing_after_keeps_cursor_usable) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  /* the plain table holds k00..k04, the DUPSORT one three keys of v0..v2;
   * the cursor stands on the last record of the table */
  struct flavor {
    const char *table;
    bool dup;
    MDBX_bunch_action_t action;
  };
  const flavor flavors[] = {{"plain", false, MDBX_DELETE_AFTER_EXCLUDING},
                            {"bush", true, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING}};
  const std::vector<std::pair<unsigned, unsigned>> bush = {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1},
                                                           {1, 2}, {2, 0}, {2, 1}, {2, 2}};
  for (const flavor &f : flavors)
    for (const bool by_last : {false, true})
      for (const bool erase : {false, true}) {
        SCOPED_TRACE(std::string(f.table) + (by_last ? " by MDBX_LAST" : " by a seek") +
                     (erase ? ", the delete" : ", MDBX_PREV"));
        mdbx::txn_managed txn = env.start_write();
        MDBX_dbi dbi = 0;
        const MDBX_db_flags_t flags = static_cast<MDBX_db_flags_t>(MDBX_CREATE | (f.dup ? MDBX_DUPSORT : 0));
        ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), f.table, flags, &dbi));
        ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
        if (f.dup)
          fill_bushes(txn.handle(), dbi, {3, 3, 3});
        else
          fill_plain(txn.handle(), dbi, 5);
        mdbx::cursor_managed mc = txn.open_cursor(dbi);
        MDBX_val key, data;
        char kb[kTextBuf];
        if (by_last) {
          if (f.dup) {
            key = key_of(kb, 2);
            ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_SET));
          }
          ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, f.dup ? MDBX_LAST_DUP : MDBX_LAST));
        } else if (f.dup) {
          must_position(mc.handle(), 2, 2);
        } else {
          key = key_of(kb, 4);
          ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_SET));
        }
        uint64_t affected = 777;
        ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.handle(), f.action, &affected));
        EXPECT_EQ(0u, affected) << "nothing follows the current record";
        if (erase) {
          EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.handle(), MDBX_CURRENT)) << "the record under the cursor";
          if (f.dup)
            expect_bushes(txn, dbi, {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 2}, {2, 0}, {2, 1}});
          else
            expect_plain(txn, dbi, {0, 1, 2, 3});
        } else {
          ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.handle(), &key, &data, MDBX_PREV));
          const MDBX_val want_key = key_of(kb, f.dup ? 2 : 3);
          EXPECT_EQ(want_key.iov_len, key.iov_len);
          EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len));
          if (f.dup) {
            char vb[kTextBuf];
            std::snprintf(vb, sizeof vb, "v%u", 1);
            EXPECT_EQ(std::strlen(vb), data.iov_len);
            EXPECT_EQ(0, std::memcmp(vb, data.iov_base, data.iov_len));
            expect_bushes(txn, dbi, bush);
          } else {
            expect_plain(txn, dbi, {0, 1, 2, 3, 4});
          }
        }
        ASSERT_NO_THROW(txn.commit());
      }
}

/* mdbx_cursor_delete_range() endpoints from the edge states: the same
 * admission contract as the bunch actions */
TEST(delete_range_contracts, delete_range_edge_states) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(2).write_file_io().lazy_weak_tail(), false);

  /* the begin endpoint in the pending-delete state: the range starts at
   * the record MDBX_GET_CURRENT answers */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "dr-edge", MDBX_CREATE, &dbi));
    fill_plain(txn.handle(), dbi, 5);
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.handle(), &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(begin.handle(), MDBX_CURRENT));
    key = key_of(kb, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.handle(), &key, nullptr, MDBX_SET));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
    EXPECT_EQ(2u, affected) << "k02, the record GET_CURRENT answers, and k03";
    expect_plain(txn, dbi, {0, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* the end endpoint past the end: no record to act on => refusal (unfixed,
   * in a Release build: MDBX_SUCCESS, affected = 5, the table deleted) */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "dr-edge", MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
    fill_plain(txn.handle(), dbi, 5);
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.handle(), &key, nullptr, MDBX_SET));
    key = key_of(kb, 4);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.handle(), &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(end.handle(), &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_NO_THROW(txn.commit());
  }

  /* A refused range consumes no endpoint. The begin is at the tail of the
   * values of k03, which keeps v0..v2, and k04 follows: a record is found for
   * it, the hollow end refuses the cut. The begin must stay where it was -
   * the plain delete from it stays the no-op it is from that tail - while an
   * admission that consumed the begin first left it on k04, and the delete
   * removed that key */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "dr-refused", MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
    fill_bushes(txn.handle(), dbi, {1, 4, 1, 4, 1});
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    must_position(begin.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(begin.handle(), MDBX_CURRENT));
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(end.handle(), &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
    EXPECT_EQ(0u, affected);
    /* the plain delete from the begin: the no-op of a repeated delete at the tail */
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(begin.handle(), MDBX_CURRENT));
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {4, 0}});
    ASSERT_NO_THROW(txn.commit());
  }

  /* The mirrored refusal: the hollow begin refuses the cut, and the end at
   * the tail of the values of k03 stays the no-op of the plain delete */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "dr-refused", MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
    fill_bushes(txn.handle(), dbi, {1, 4, 1, 4, 1});
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    must_position(end.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(end.handle(), MDBX_CURRENT));
    char kb[kTextBuf];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(begin.handle(), &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
    EXPECT_EQ(0u, affected);
    EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_del(end.handle(), MDBX_CURRENT));
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {4, 0}});
    ASSERT_NO_THROW(txn.commit());
  }

  /* Both endpoints are consumed when both have a record: the begin at the
   * tail of the values of k03 is the record MDBX_GET_CURRENT answers, k04 */
  {
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), "dr-refused", MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.handle(), dbi, false));
    fill_bushes(txn.handle(), dbi, {1, 4, 1, 4, 1});
    mdbx::cursor_managed begin = txn.open_cursor(dbi), end = txn.open_cursor(dbi);
    must_position(begin.handle(), 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(begin.handle(), MDBX_CURRENT));
    must_position(end.handle(), 4, 0);
    uint64_t affected = 777;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.handle(), end.handle(), true, &affected));
    EXPECT_EQ(1u, affected) << "k04, the record the begin is admitted to";
    expect_bushes(txn, dbi, {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3}, {2, 0}, {3, 0}, {3, 1}, {3, 2}});
    ASSERT_NO_THROW(txn.commit());
  }
}

/*----------------------------------------------------------------------------*
 * The state matrix of the cut APIs. The hand-picked cells above pin the
 * scenarios the issue reports; this one is complete by construction: every
 * bunch action and every form of mdbx_cursor_delete_range() run from every
 * state the navigation and the delete of the public API leave a cursor in, on
 * a plain and on a DUPSORT table, of one page and of several.
 *
 * The actions differ by the record each one acts on, and so does the oracle:
 *
 *  - DELETE_CURRENT_VALUE and DELETE_CURRENT_MULTIVAL_ALL are the plain
 *    delete: the twin cursor, put through the same operations, is given to
 *    mdbx_cursor_del() with its MDBX_CURRENT or MDBX_ALLDUPS flag, and the
 *    action must answer and leave the same - the code, number_of_affected and
 *    the records - in every state included;
 *  - the four *_CURRENT_MULTIVAL_BEFORE/AFTER_* act on a value of the key
 *    under the cursor, the four *_BEFORE/AFTER_* and both endpoints of
 *    mdbx_cursor_delete_range() on the record of the table. That record is
 *    read from a cursor of a third table with MDBX_GET_CURRENT, and the cut
 *    refuses with MDBX_ENODATA when there is none. The multival actions
 *    refuse as well when the tail of the values of the key was consumed by a
 *    delete: the key keeps its earlier values, while MDBX_GET_CURRENT answers
 *    a record of the next key;
 *  - DELETE_WHOLE needs no record.
 *
 * The records removed are answered by cut-model.h++ from the definition of the
 * action in mdbx.h. Each cell pins the return code, number_of_affected, the
 * records left and the count of the table against them. A refused cut is
 * followed by the plain delete on the subject and on a cursor of the second
 * table, which no cut and no MDBX_GET_CURRENT touched: the two must answer
 * and leave the same, since the refusal changed no state the next operation
 * can see.
 *----------------------------------------------------------------------------*/

namespace {

using cut_model::range_form;
using cut_model::record_t;
using cut_model::shape;

/* The states a cursor is left in by the public API. Each one is built on a
 * fresh cursor by the operations of its name, from the record it is anchored
 * at where a position is needed. */
enum class state {
  positioned, /* an exact seek of the anchored record */
  after_del,  /* mdbx_cursor_del() of the anchored record */
  after_first,
  after_last,
  after_next_past_end, /* MDBX_NEXT from the last record, which answers MDBX_NOTFOUND */
  hollow_fresh,
  hollow, /* a failed exact seek of an absent key: from a fresh cursor, from a positioned one */
  past_end_fresh,
  past_end, /* MDBX_SET_RANGE above the last key: from a fresh cursor, from a positioned one */
  fresh     /* never positioned */
};

constexpr state kStates[] = {
    state::positioned,   state::after_del, state::after_first,    state::after_last, state::after_next_past_end,
    state::hollow_fresh, state::hollow,    state::past_end_fresh, state::past_end,   state::fresh};

const char *name(state st) {
  switch (st) {
  case state::positioned:
    return "positioned";
  case state::after_del:
    return "after mdbx_cursor_del";
  case state::after_first:
    return "after MDBX_FIRST";
  case state::after_last:
    return "after MDBX_LAST";
  case state::after_next_past_end:
    return "after MDBX_NEXT past the end";
  case state::hollow_fresh:
    return "hollow from a fresh cursor";
  case state::hollow:
    return "hollow from a positioned cursor";
  case state::past_end_fresh:
    return "past the end from a fresh cursor";
  case state::past_end:
    return "past the end from a positioned cursor";
  case state::fresh:
    return "fresh";
  }
  return "a state outside the matrix";
}

/* Puts the cursor into the state. False when an operation of the state did
 * not answer what the public API promises for it. */
bool reach(MDBX_cursor *mc, state st, const record_t &at, const shape &s) {
  MDBX_val key, data;
  char kb[16];
  std::string vb;
  /* the key every record of the shape is below: what a failed seek looks for */
  const unsigned absent = static_cast<unsigned>(s.values_per_key.size()) + 1;
  const auto seek = [&](MDBX_cursor_op op, unsigned k, const record_t *pair) {
    key = cut_model::key_of(kb, k);
    if (pair)
      data = cut_model::value_of(vb, pair->second, s);
    return mdbx_cursor_get(mc, &key, pair ? &data : nullptr, op);
  };
  const MDBX_cursor_op exact = s.dupsort ? MDBX_GET_BOTH : MDBX_SET_KEY;
  bool ok;
  switch (st) {
  case state::positioned:
    ok = seek(exact, at.first, &at) == MDBX_SUCCESS;
    break;
  case state::after_del:
    ok = seek(exact, at.first, &at) == MDBX_SUCCESS && mdbx_cursor_del(mc, MDBX_CURRENT) == MDBX_SUCCESS;
    break;
  case state::after_first:
    ok = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST) == MDBX_SUCCESS;
    break;
  case state::after_last:
    ok = mdbx_cursor_get(mc, &key, &data, MDBX_LAST) == MDBX_SUCCESS;
    break;
  case state::after_next_past_end:
    ok = mdbx_cursor_get(mc, &key, &data, MDBX_LAST) == MDBX_SUCCESS &&
         mdbx_cursor_get(mc, &key, &data, MDBX_NEXT) == MDBX_NOTFOUND;
    break;
  case state::hollow_fresh:
    ok = seek(MDBX_SET, absent, nullptr) == MDBX_NOTFOUND;
    break;
  case state::hollow:
    ok = seek(exact, at.first, &at) == MDBX_SUCCESS && seek(MDBX_SET, absent, nullptr) == MDBX_NOTFOUND;
    break;
  case state::past_end_fresh:
    ok = seek(MDBX_SET_RANGE, absent, nullptr) == MDBX_NOTFOUND;
    break;
  case state::past_end:
    ok = seek(exact, at.first, &at) == MDBX_SUCCESS && seek(MDBX_SET_RANGE, absent, nullptr) == MDBX_NOTFOUND;
    break;
  default:
    ok = true;
    break;
  }
  if (!ok)
    ADD_FAILURE() << "the state is not reached";
  return ok;
}

/* True for the two actions that are the plain delete of mdbx_cursor_del(). */
constexpr bool plain_delete(MDBX_bunch_action_t action) {
  return action == MDBX_DELETE_CURRENT_VALUE || action == MDBX_DELETE_CURRENT_MULTIVAL_ALL;
}

/* True when the state leaves the tail of the values of the anchored key
 * consumed: its last value was deleted, and the key keeps its other ones. */
bool tail_consumed(state st, const record_t &at, const shape &s) {
  return st == state::after_del && at.second + 1 == s.values_per_key[at.first] && s.values_per_key[at.first] > 1;
}

/* One record of a table as the test reads it back: a key and a value of the
 * shape. */
bool read_record(const MDBX_val &key, const MDBX_val &data, record_t &record) {
  /* the key and the value are not terminated inside the page: the copies are */
  char kb[16] = {0}, vb[5] = {0};
  bool ok = key.iov_len < sizeof kb && data.iov_len >= 4;
  if (ok) {
    std::memcpy(kb, key.iov_base, key.iov_len);
    std::memcpy(vb, data.iov_base, 4);
    unsigned k, v;
    ok = std::sscanf(kb, "k%u", &k) == 1 && std::sscanf(vb, "v%u", &v) == 1;
    record = record_t(k, v);
  }
  if (!ok)
    ADD_FAILURE() << "a record that is not one of the shape is read back";
  return ok;
}

/* The records MDBX_GET_CURRENT answers from a cursor put through the
 * operations of the cell: the one the cut acts on. False when there is none. */
bool current_record(MDBX_cursor *probe, record_t &current) {
  MDBX_val key, data;
  const int rc = mdbx_cursor_get(probe, &key, &data, MDBX_GET_CURRENT);
  if (rc != MDBX_SUCCESS) {
    EXPECT_TRUE(rc == MDBX_NOTFOUND || rc == MDBX_ENODATA) << "MDBX_GET_CURRENT answers " << mdbx_strerror(rc);
    return false;
  }
  return read_record(key, data, current);
}

/* The records of a table, in their order. */
std::vector<record_t> records_of(const mdbx::txn &txn, MDBX_dbi dbi) {
  mdbx::cursor_managed mc = txn.open_cursor(dbi);
  std::vector<record_t> records;
  MDBX_val key, data;
  int rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_FIRST);
  for (; rc == MDBX_SUCCESS; rc = mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT)) {
    record_t record;
    if (!read_record(key, data, record))
      break;
    records.push_back(record);
  }
  EXPECT_EQ(MDBX_NOTFOUND, rc) << mdbx_strerror(rc);
  return records;
}

/* The environment of the matrix and the three tables of a shape, loaded with
 * the same records: the cut runs on the first one; a cursor of the second one
 * is asked with MDBX_GET_CURRENT, which moves it in a deferred state; a cursor
 * of the third one stays as the operations of the cell left it, to tell what
 * the next operation answers from a cursor no cut has touched. */
struct matrix {
  mdbx::env_managed &env;
  MDBX_dbi subject, oracle, twin;

  /* Loads the three tables with the shape. False when the fixture itself fails. */
  bool refill(const shape &s) const {
    mdbx::txn_managed txn = env.start_write();
    if (!mdbx_tst_expect_ok(mdbx_drop(txn.handle(), subject, false), "the subject table is not dropped") ||
        !mdbx_tst_expect_ok(mdbx_drop(txn.handle(), oracle, false), "the oracle table is not dropped") ||
        !mdbx_tst_expect_ok(mdbx_drop(txn.handle(), twin, false), "the twin table is not dropped") ||
        !cut_model::fill(txn.handle(), subject, s) || !cut_model::fill(txn.handle(), oracle, s) ||
        !cut_model::fill(txn.handle(), twin, s))
      return false;
    EXPECT_NO_THROW(txn.commit());
    return true;
  }

  /* The subject against the records it must hold: the records themselves and
   * the count of the table against them. */
  void expect_subject(const shape &s, const std::vector<record_t> &expected, const mdbx::txn &txn) const {
    cut_model::expect_records(txn, subject, expected, s);
    EXPECT_EQ(expected.size(), cut_model::entries(txn.handle(), subject))
        << "the count of the table against its records";
  }

  /* The code, number_of_affected, the records left and the count of the table
   * after a cut that removed `removed`. The anchored record, when there was
   * one, pins the count of its key as a fresh cursor sees it: the header of
   * a nested tree is written back into the node by the outer cursor_del()
   * of the cut's tail, from the copies the reconciliation refreshes. */
  void expect_left(const shape &s, const std::vector<record_t> &all, const std::vector<record_t> &removed,
                   const mdbx::txn &txn, int rc, int want, uint64_t affected, const record_t *anchor) const {
    EXPECT_EQ(want, rc) << mdbx_strerror(rc);
    EXPECT_EQ(removed.size(), affected);
    const std::vector<record_t> left = cut_model::without(all, removed);
    expect_subject(s, left, txn);
    if (!anchor || !s.dupsort)
      return;
    size_t values = 0;
    const record_t *first = nullptr;
    for (const record_t &r : left)
      if (r.first == anchor->first) {
        if (!first)
          first = &r;
        ++values;
      }
    if (!first)
      /* every value of the anchored key is among the removed ones */
      return;
    mdbx::cursor_managed fresh = txn.open_cursor(subject);
    if (cut_model::seek(fresh.handle(), s, *first)) {
      size_t counted = 0;
      const int counted_rc = mdbx_cursor_count(fresh.handle(), &counted);
      EXPECT_EQ(MDBX_SUCCESS, counted_rc) << mdbx_strerror(counted_rc);
      EXPECT_EQ(values, counted) << "the values of the anchored key (" << anchor->first
                                 << ") as a fresh cursor counts them";
    }
  }

  /* The subject holds what the twin holds. */
  void expect_same(const shape &s, const mdbx::txn &txn) const { expect_subject(s, records_of(txn, twin), txn); }

  /* The plain delete answers and leaves from `subject_cursor` what it answers
   * and leaves from `twin_cursor`: so a cut refused by the subject changed no
   * state the next operation can see, the twin being untouched by any cut. */
  void expect_delete_same(const shape &s, MDBX_cursor *subject_cursor, MDBX_cursor *twin_cursor,
                          const mdbx::txn &txn) const {
    const int want = mdbx_cursor_del(twin_cursor, MDBX_CURRENT);
    const int rc = mdbx_cursor_del(subject_cursor, MDBX_CURRENT);
    EXPECT_EQ(want, rc) << "mdbx_cursor_del() answers " << mdbx_strerror(rc);
    expect_same(s, txn);
  }
};

/* One cell of the bunch actions: the state is built on the cursors of the
 * three tables, the action runs on the subject. False when the fixture itself
 * fails. */
bool bunch_cell(const matrix &m, const shape &s, const std::vector<record_t> &all, const record_t &at, state st,
                MDBX_bunch_action_t action) {
  if (!m.refill(s))
    return false;
  mdbx::txn_managed txn = m.env.start_write();
  {
    mdbx::cursor_managed mc = txn.open_cursor(m.subject), probe = txn.open_cursor(m.oracle),
                         twin = txn.open_cursor(m.twin);
    if (!reach(mc.handle(), st, at, s) || !reach(probe.handle(), st, at, s) || !reach(twin.handle(), st, at, s))
      return true;
    uint64_t affected = 777;
    if (plain_delete(action)) {
      /* The plain delete from the twin is the oracle: the action is that delete. */
      const auto flags = action == MDBX_DELETE_CURRENT_VALUE ? MDBX_CURRENT : MDBX_ALLDUPS;
      const uint64_t before = cut_model::entries(txn.handle(), m.twin);
      const int want = mdbx_cursor_del(twin.handle(), flags);
      const int rc = mdbx_cursor_bunch_delete(mc.handle(), action, &affected);
      const std::vector<record_t> left = records_of(txn, m.twin);
      EXPECT_EQ(want, rc) << mdbx_strerror(rc);
      EXPECT_EQ(want == MDBX_SUCCESS ? before - left.size() : 0u, affected);
      m.expect_subject(s, left, txn);
    } else {
      /* DELETE_WHOLE is the one action that needs no record to act on */
      bool refused = false;
      std::vector<record_t> removed = all;
      record_t current;
      const bool has_current = action != MDBX_DELETE_WHOLE && current_record(probe.handle(), current);
      if (action != MDBX_DELETE_WHOLE) {
        /* The multival actions refuse the tail of the values of the key
         * consumed by a delete: MDBX_GET_CURRENT would answer a record of the
         * next key. The actions on the records of the table act on it. */
        refused = !has_current || (cut_model::multival(action) && tail_consumed(st, at, s));
        removed.clear();
        if (!refused)
          removed = cut_model::bunch_cut(all, cut_model::index_of(all, current), action);
      }
      const int rc = mdbx_cursor_bunch_delete(mc.handle(), action, &affected);
      m.expect_left(s, all, removed, txn, rc, refused ? MDBX_ENODATA : MDBX_SUCCESS, affected,
                    has_current ? &current : nullptr);
      if (refused)
        m.expect_delete_same(s, mc.handle(), twin.handle(), txn);
    }
  }
  EXPECT_NO_THROW(txn.commit());
  return true;
}

/* One cell of the range cut, the same way: one endpoint is the cursor of the
 * state, the other one is a record of the table or the NULL of the form. */
bool range_cell(const matrix &m, const shape &s, const std::vector<record_t> &all, const record_t &at, state st,
                range_form range) {
  if (!m.refill(s))
    return false;
  mdbx::txn_managed txn = m.env.start_write();
  const bool begin_is_state = cut_model::begin_is_tested(range);
  const bool null_begin = cut_model::begin_is_null(range);
  const bool null_end = cut_model::end_is_null(range);
  const bool including = cut_model::end_including(range);

  /* no record to act on, or the begin after the end: the documented MDBX_ENODATA */
  bool acts = false;
  std::vector<record_t> removed;
  uint64_t affected = 777;
  int rc = MDBX_ENODATA;
  {
    mdbx::cursor_managed begin = txn.open_cursor(m.subject), end = txn.open_cursor(m.subject),
                         probe = txn.open_cursor(m.oracle), twin = txn.open_cursor(m.twin);
    /* The endpoint of the state on each of the three tables; the other one is
     * the last record when the state is the begin, the first one when it is
     * the end. */
    bool reached = reach(twin.handle(), st, at, s) && reach(probe.handle(), st, at, s);
    if (begin_is_state)
      reached = reach(begin.handle(), st, at, s) && reached;
    else if (!null_begin)
      reached = cut_model::seek(begin.handle(), s, all.front()) && reached;
    if (!begin_is_state)
      reached = reach(end.handle(), st, at, s) && reached;
    else if (!null_end)
      reached = cut_model::seek(end.handle(), s, all.back()) && reached;
    if (!reached)
      return true;

    record_t current;
    const bool has_current = current_record(probe.handle(), current);
    if (has_current) {
      const size_t current_index = cut_model::index_of(all, current);
      /* no index is the NULL cursor of the API: the first record, the last one */
      const size_t first = begin_is_state ? current_index : 0, last = begin_is_state ? all.size() - 1 : current_index;
      acts = cut_model::range_cut(all, null_begin ? nullptr : &first, null_end ? nullptr : &last, including, removed);
    }
    rc = mdbx_cursor_delete_range(null_begin ? nullptr : begin.handle(), null_end ? nullptr : end.handle(), including,
                                  &affected);
    m.expect_left(s, all, removed, txn, rc, acts ? MDBX_SUCCESS : MDBX_ENODATA, affected,
                  has_current ? &current : nullptr);
    if (!acts)
      m.expect_delete_same(s, begin_is_state ? begin.handle() : end.handle(), twin.handle(), txn);
  }
  EXPECT_NO_THROW(txn.commit());
  return true;
}

} // namespace

TEST(delete_range_contracts, cut_state_matrix) {
  const env_files_guard guard({kDb});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDb, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  const std::vector<shape> shapes = cut_model::shapes_of(env);

  for (const shape &s : shapes) {
    SCOPED_TRACE(::testing::Message() << s.name << (s.multipage ? " table of several pages" : " table of one page"));
    matrix m{env, 0, 0, 0};
    {
      mdbx::txn_managed txn = env.start_write();
      const std::string table = std::string("cut-") + s.name;
      const MDBX_db_flags_t flags = static_cast<MDBX_db_flags_t>((s.dupsort ? MDBX_DUPSORT : 0) | MDBX_CREATE);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), (table + "-subject").c_str(), flags, &m.subject));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), (table + "-oracle").c_str(), flags, &m.oracle));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), (table + "-twin").c_str(), flags, &m.twin));
      EXPECT_NO_THROW(txn.commit());
    }
    const std::vector<record_t> loaded = cut_model::records(s);
    for (const record_t &at : cut_model::anchors(s)) {
      SCOPED_TRACE(::testing::Message() << "anchored at the record (" << at.first << ", " << at.second << ")");
      for (state st : kStates) {
        SCOPED_TRACE(name(st));
        /* the state made of a delete has removed its record already */
        const std::vector<record_t> all = st == state::after_del ? cut_model::without(loaded, {at}) : loaded;
        /* On a plain table a record is the only value of its key, and the
         * actions on the values of a key turn on that record. */
        for (int action = 0; action <= MDBX_DELETE_WHOLE; ++action) {
          const auto bunch = static_cast<MDBX_bunch_action_t>(action);
          SCOPED_TRACE(cut_model::name(bunch));
          if (!bunch_cell(m, s, all, at, st, bunch))
            return;
        }
        for (range_form range : cut_model::kRangeForms) {
          SCOPED_TRACE(cut_model::name(range));
          if (!range_cell(m, s, all, at, st, range))
            return;
        }
      }
    }
  }
}
