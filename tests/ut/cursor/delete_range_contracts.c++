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

#include "mdbx.h"
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/scoped-env.h++"
#include "../../support/timeout-skip.h++"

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
 *  - the argument contract: both-NULL is EINVAL, an unpositioned cursor is
 *    ENODATA (both for delete_range and bunch_delete - the latter refused
 *    up front since the issue https://github.com/Mithril-mine/libmdbx-devel/issues/503 fix), cursors of different
 * tables are EINVAL;
 *  - a neighbor cursor positioned inside/near the deleted range survives
 *    the cutoff and stays iterable to the exact remaining model
 *    (the SAFE-A restore of the internal clone list);
 *  - the edge-state admission
 *    (<https://github.com/Mithril-mine/libmdbx-devel/issues/670>): every
 *    non-WHOLE bunch action
 *    and each positioned delete_range endpoint acts on the record
 *    MDBX_GET_CURRENT would return, is refused with MDBX_ENODATA when
 *    there is none (fresh, hollow after a failed exact seek, past the
 *    end, the DUPSORT tail without a following record), and acts on the
 *    effective current record for the readable deferred states
 *    (z_after_delete, the tail mark with a following record, eof-soft);
 *    DELETE_WHOLE stays position-independent
 *    (<https://github.com/Mithril-mine/libmdbx-devel/issues/503>).
 *
 * known contract gap set-range-past-end-dual-encoding (SET_RANGE past-end leaves two encodings of the
 * same logical state) and delete-range-tokey-equal-cursor-fill (a TO_KEY_EQUAL miss fills
 * the cursor on the neighbor record): range endpoints here are always positioned on real
 * pairs via SET_KEY/GET_BOTH, so the path-dependent follow-ups of those
 * states are deliberately not asserted. */

namespace {

constexpr unsigned kKeys = 10, kDups = 5;
const char *kDb = "delete-range.mdbx";

struct txn_ptr {
  MDBX_txn *txn = nullptr;
  ~txn_ptr() {
    if (txn)
      mdbx_txn_abort(txn);
  }
  MDBX_txn **operator&() { return &txn; }
  MDBX_txn *release() {
    MDBX_txn *t = txn;
    txn = nullptr;
    return t;
  }
};

struct cursor_ptr {
  MDBX_cursor *mc = nullptr;
  ~cursor_ptr() {
    if (mc)
      mdbx_cursor_close(mc);
  }
  MDBX_cursor **operator&() { return &mc; }
};

MDBX_val key_of(char *buf, unsigned k) {
  std::snprintf(buf, 8, "k%02u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

MDBX_val dup_of(char *buf, unsigned v) {
  std::snprintf(buf, 8, "v%u", v);
  return MDBX_val{buf, std::strlen(buf)};
}

/* positions the cursor exactly on (key, dup) via GET_BOTH */
void must_position(MDBX_cursor *mc, unsigned k, unsigned v) {
  char kb[8], vb[8];
  MDBX_val key = key_of(kb, k), dup = dup_of(vb, v);
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc, &key, &dup, MDBX_GET_BOTH));
}

void fill_table(MDBX_txn *txn, MDBX_dbi dbi) {
  for (unsigned k = 0; k < kKeys; ++k) {
    char kb[8];
    const MDBX_val key = key_of(kb, k);
    for (unsigned v = 0; v < kDups; ++v) {
      char vb[8];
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

void expect_content(MDBX_txn *txn, MDBX_dbi dbi, const model_t &model) {
  MDBX_cursor *mc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc));
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, model.size());
    char kb[8], vb[8];
    const MDBX_val want_key = key_of(kb, model[i].first);
    const MDBX_val want_dup = dup_of(vb, model[i].second);
    EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len));
    EXPECT_EQ(want_key.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want_dup.iov_base, data.iov_base, data.iov_len));
    EXPECT_EQ(want_dup.iov_len, data.iov_len);
    ++i;
    rc = mdbx_cursor_get(mc, &key, &data, MDBX_NEXT);
  }
  mdbx_cursor_close(mc);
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
  MDBX_TST_TIMEOUT_SKIP();
  /* DUPSORT = 0x04, DUPSORT|DUPFIXED = 0x14: one database file per axis */
  const env_files_guard guard({kDb, "dr-00000004.mdbx", "dr-00000014.mdbx"});
  const MDBX_db_flags_t axes[] = {MDBX_DUPSORT, static_cast<MDBX_db_flags_t>(MDBX_DUPSORT | MDBX_DUPFIXED)};

  for (const MDBX_db_flags_t flags : axes) {
    /* a fresh database per axis; every sub-case re-fills it so the counts
     * stay independent */
    char dbname[16];
    std::snprintf(dbname, sizeof dbname, "dr-%08x", static_cast<unsigned>(flags));
    const std::string dbpath = std::string(dbname) + ".mdbx";
    mdbx_env_delete(dbpath.c_str(), MDBX_ENV_JUST_DELETE);

    mdbx_tst::scoped_env env;
    env.create_and_open(dbpath.c_str(), MDBX_NOSUBDIR, 0644, 4);

    auto refill = [&](MDBX_dbi *dbi) {
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", static_cast<MDBX_db_flags_t>(flags | MDBX_CREATE), dbi));
      /* sub-cases share the axis database: purge the previous content,
       * since re-appending an exact duplicate is MDBX_EKEYMISMATCH */
      ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.txn, *dbi, false));
      fill_table(txn.txn, *dbi);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    };

    /* --- an inner-bush range, inclusive end ---------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr begin, end;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
      must_position(begin.mc, 3, 1);
      must_position(end.mc, 3, 3);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected));
      EXPECT_EQ(3u, affected);
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 3, 1, 3, 3, true));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }

    /* --- the same range with an exclusive end -------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr begin, end;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
      must_position(begin.mc, 3, 1);
      must_position(end.mc, 3, 3);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, end.mc, false, &affected));
      EXPECT_EQ(2u, affected) << "the end cursor's item must survive an exclusive end";
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 3, 1, 3, 3, false));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }

    /* --- a range across keys with partial bushes at the edges ---------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr begin, end;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
      must_position(begin.mc, 2, 3);
      must_position(end.mc, 5, 1);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected));
      EXPECT_EQ(2u + 2 * kDups + 2u, affected);
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 2, 3, 5, 1, true));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }

    /* --- the NULL-sided forms ------------------------------------------ */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr end;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
      must_position(end.mc, 1, 1);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(nullptr, end.mc, true, &affected));
      EXPECT_EQ(kDups + 2u, affected) << "NULL begin = the first item";
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 0, 0, 1, 1, true));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr begin;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
      must_position(begin.mc, 8, 2);
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, nullptr, true, &affected));
      EXPECT_EQ(3u + kDups, affected) << "NULL end = the last item";
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 8, 2, kKeys - 1, kDups - 1, true));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }

    /* --- the refusal contract ------------------------------------------ */
    {
      MDBX_dbi dbi, other;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "other", MDBX_DUPSORT | MDBX_CREATE, &other));
      uint64_t affected = 12345;
      EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_delete_range(nullptr, nullptr, true, &affected))
          << "both sides NULL is refused";
      cursor_ptr fresh, positioned, foreign;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &fresh.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &positioned.mc));
      must_position(positioned.mc, 4, 2);
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(fresh.mc, positioned.mc, true, &affected))
          << "an unpositioned cursor is refused";
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, other, &foreign.mc));
      { /* position the foreign cursor: the unpositioned check (ENODATA)
         * runs before the same-table check, so only a pointed cursor of a
         * different table reaches the EINVAL branch */
        MDBX_val k = {(void *)"z", 1}, v = {(void *)"z", 1};
        ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.txn, other, &k, &v, MDBX_UPSERT));
        ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(foreign.mc, &k, &v, MDBX_SET_KEY));
      }
      EXPECT_EQ(MDBX_EINVAL, mdbx_cursor_delete_range(foreign.mc, positioned.mc, true, &affected))
          << "cursors of different tables are refused";
      /* a bunch action on an unpositioned cursor is refused up front, with
       * no clone/registration work (issue https://github.com/Mithril-mine/libmdbx-devel/issues/503: the refusal used to
       * reach tree_cutoff_range() with a mismatched axe stack and abort the assert-enabled builds) */
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(fresh.mc, MDBX_DELETE_AFTER_INCLUDING, &affected))
          << "a bunch action on an unpositioned cursor is refused";
      /* and the refusal leaves the cursor list consistent: a subsequent
       * range operation on the same table still works */
      cursor_ptr begin2, end2;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin2.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end2.mc));
      must_position(begin2.mc, 6, 0);
      must_position(end2.mc, 6, 2);
      uint64_t affected2 = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin2.mc, end2.mc, true, &affected2));
      EXPECT_EQ(3u, affected2);
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 6, 0, 6, 2, true));
    }

    /* --- a neighbor cursor survives the cutoff ------------------------- */
    {
      MDBX_dbi dbi;
      refill(&dbi);
      txn_ptr txn;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "t", flags, &dbi));
      cursor_ptr begin, end, neighbor;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &neighbor.mc));
      must_position(begin.mc, 1, 4);
      must_position(end.mc, 4, 0);
      must_position(neighbor.mc, 3, 2); /* inside the doomed range */
      uint64_t affected = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected));
      EXPECT_EQ(1u + 2 * kDups + 1u, affected);
      /* the neighbor cursor stays iterable: every visited pair belongs to
       * the remaining content (the fully-deleted keys never reappear) and
       * the scan deterministically reaches the end */
      MDBX_val key, data;
      int rc = mdbx_cursor_get(neighbor.mc, &key, &data, MDBX_GET_CURRENT);
      EXPECT_TRUE(rc == MDBX_SUCCESS || rc == MDBX_NOTFOUND || rc == MDBX_ENODATA)
          << "the neighbor cursor must stay usable, got " << rc;
      unsigned visited = 0;
      rc = mdbx_cursor_get(neighbor.mc, &key, &data, MDBX_NEXT);
      while (rc == MDBX_SUCCESS) {
        ++visited;
        const std::string k(static_cast<const char *>(key.iov_base), key.iov_len);
        EXPECT_NE("k02", k);
        EXPECT_NE("k03", k) << "deleted keys must not resurface";
        rc = mdbx_cursor_get(neighbor.mc, &key, &data, MDBX_NEXT);
      }
      EXPECT_EQ(MDBX_NOTFOUND, rc);
      EXPECT_LE(visited, 6u * kDups) << "the scan cannot exceed the remaining items";
      expect_content(txn.txn, dbi, model_drop_range(model_all(), 1, 4, 4, 0, true));
      ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
    }
  }
}

TEST(delete_range_contracts, bunch_actions) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 2);

  auto refill = [&](MDBX_dbi *dbi) {
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, nullptr, MDBX_DUPSORT | MDBX_CREATE, dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.txn, *dbi, false));
    fill_table(txn.txn, *dbi);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  };

  /* AFTER_INCLUDING: from the current pair through the end of the table */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, nullptr, MDBX_DUPSORT, &dbi));
    cursor_ptr mc;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &mc.mc));
    must_position(mc.mc, 5, 0);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(5 * kDups, affected);
    expect_content(txn.txn, dbi, model_drop_range(model_all(), 5, 0, kKeys - 1, kDups - 1, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* BEFORE_EXCLUDING: everything strictly before the current pair */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, nullptr, MDBX_DUPSORT, &dbi));
    cursor_ptr mc;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &mc.mc));
    must_position(mc.mc, 5, 2);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(5 * kDups + 2u, affected);
    expect_content(txn.txn, dbi, model_drop_range(model_all(), 0, 0, 5, 1, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* CURRENT_MULTIVAL_ALL on a mid bush removes the whole key */
  {
    MDBX_dbi dbi;
    refill(&dbi);
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, nullptr, MDBX_DUPSORT, &dbi));
    cursor_ptr mc;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &mc.mc));
    must_position(mc.mc, 3, 2);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_ALL, &affected));
    EXPECT_EQ(kDups, affected);
    expect_content(txn.txn, dbi, model_drop_range(model_all(), 3, 0, 3, kDups - 1, true));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }
}

/*----------------------------------------------------------------------------*
 * The edge-state admission of the cut APIs: every bunch action
 * except DELETE_WHOLE - and each positioned endpoint of delete_range - acts
 * on the record that MDBX_GET_CURRENT would return. A cursor without such
 * a record (fresh, hollow after a failed exact seek, past the end) must be
 * refused with MDBX_ENODATA before any deletion, and a readable deferred
 * state (z_after_delete, the tail-deleted mark, z_eof_soft) must be consumed,
 * so the cutoff machinery never receives non-canonical cursors. Without the
 * admission check the checking builds hit the cutoff asserts, and a Release
 * build returns MDBX_SUCCESS from a cut that deletes records the contract
 * excludes (the scenarios that failed on the unfixed code name what each of
 * them lost) (<https://github.com/Mithril-mine/libmdbx-devel/issues/670>).   *
 *----------------------------------------------------------------------------*/

namespace {

MDBX_val val_of(char *buf, unsigned k) {
  std::snprintf(buf, 8, "v%02u", k);
  return MDBX_val{buf, std::strlen(buf)};
}

/* fills a plain table with `count` records "kNN" -> "vNN" */
void fill_plain(MDBX_txn *txn, MDBX_dbi dbi, unsigned count) {
  for (unsigned k = 0; k < count; ++k) {
    char kb[8], vb[8];
    MDBX_val key = key_of(kb, k), data = val_of(vb, k);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, const_cast<MDBX_val *>(&key), &data, MDBX_UPSERT));
  }
}

/* the expected plain-table content as "kNN=vNN" strings */
void expect_plain(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<unsigned> &keys) {
  MDBX_cursor *mc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc));
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, keys.size());
    char kb[8];
    const MDBX_val want = key_of(kb, keys[i]);
    EXPECT_EQ(want.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want.iov_base, key.iov_base, key.iov_len));
    ++i;
    rc = mdbx_cursor_get(mc, &key, &data, MDBX_NEXT);
  }
  mdbx_cursor_close(mc);
  ASSERT_EQ(MDBX_NOTFOUND, rc);
  ASSERT_EQ(keys.size(), i);
}

/* fills a DUPSORT table: key "kNN" carries dups "v0".."v<n-1>" per nvals[] */
void fill_bushes(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<unsigned> &nvals) {
  for (unsigned k = 0; k < nvals.size(); ++k) {
    char kb[8];
    const MDBX_val key = key_of(kb, k);
    for (unsigned v = 0; v < nvals[k]; ++v) {
      char vb[16];
      std::snprintf(vb, sizeof vb, "v%u", v);
      MDBX_val dup = MDBX_val{vb, std::strlen(vb)};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, const_cast<MDBX_val *>(&key), &dup, MDBX_APPENDDUP));
    }
  }
}

/* the expected DUPSORT content: (key-index, dup-value-index) pairs, exact order */
void expect_bushes(MDBX_txn *txn, MDBX_dbi dbi, const std::vector<std::pair<unsigned, unsigned>> &model) {
  MDBX_cursor *mc = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn, dbi, &mc));
  MDBX_val key, data;
  size_t i = 0;
  int rc = mdbx_cursor_get(mc, &key, &data, MDBX_FIRST);
  while (rc == MDBX_SUCCESS) {
    ASSERT_LT(i, model.size());
    char kb[8], vb[16];
    const MDBX_val want_key = key_of(kb, model[i].first);
    std::snprintf(vb, sizeof vb, "v%u", model[i].second);
    const MDBX_val want_dup = MDBX_val{vb, std::strlen(vb)};
    EXPECT_EQ(want_key.iov_len, key.iov_len);
    EXPECT_EQ(0, std::memcmp(want_key.iov_base, key.iov_base, key.iov_len));
    EXPECT_EQ(want_dup.iov_len, data.iov_len);
    EXPECT_EQ(0, std::memcmp(want_dup.iov_base, data.iov_base, data.iov_len));
    ++i;
    rc = mdbx_cursor_get(mc, &key, &data, MDBX_NEXT);
  }
  mdbx_cursor_close(mc);
  ASSERT_EQ(MDBX_NOTFOUND, rc);
  ASSERT_EQ(model.size(), i);
}

} // namespace

/* bunch_delete on a plain table from every edge state */
TEST(delete_range_contracts, bunch_edge_states_plain) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 2);

  auto fresh_txn_and_cursor = [&](txn_ptr &txn, cursor_ptr &mc, MDBX_dbi &dbi, bool refill) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "plain", MDBX_CREATE, &dbi));
    if (refill) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.txn, dbi, false));
      fill_plain(txn.txn, dbi, 5);
    }
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &mc.mc));
  };

  /* state H, from a fresh cursor: a failed exact seek leaves the cursor
   * pointed-but-hollow with the stale search stack; MDBX_GET_CURRENT
   * refuses it => the bunch action must refuse too, deleting nothing.
   * Unfixed, the stale stack reached the cut and this action was refused
   * by cursor_del() inside it, without any loss */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn.txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the same hollow state after a positioning */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn.txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* past the end, positioned encoding (the set-range-past-end-dual-encoding
   * known gap: only a previously positioned cursor lands with ki == numkeys
   * and unreadable eof flags): the same refusal, nothing is deleted. Unfixed,
   * the cut ran from the first record up to this end: an assert abort in a
   * checking build, the whole table deleted in a Release one */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn.txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* past the end, fresh-cursor encoding: the cursor is physically on the
   * last record and readable (GET_CURRENT returns it, mdbx_cursor_eof()
   * is true), so the action acts on that record, as GET_CURRENT does
   * (unfixed, in a Release build the last record went with the rest) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(4u, affected) << "everything before the last record";
    expect_plain(txn.txn, dbi, {4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* state D (after cursor_del): the effective current record is the next
   * one, the actions act from it */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 2);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(2u, affected) << "k02 was deleted by cursor_del, the action cuts k03..k04";
    expect_plain(txn.txn, dbi, {0, 1});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* and the EXCLUDING variants exclude the effective current record:
   * k03 survives, only k04 is cut (used to cut k03..k04) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 2);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_EXCLUDING, &affected));
    EXPECT_EQ(1u, affected) << "the effective current k03 is excluded, only k04 is cut";
    expect_plain(txn.txn, dbi, {0, 1, 3});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* BEFORE_INCLUDING from the pending-delete state cuts the effective
   * current record too */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_BEFORE_INCLUDING, &affected));
    EXPECT_EQ(4u, affected) << "k00..k02 plus the effective current k04, the last remaining record";
    expect_plain(txn.txn, dbi, {});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the eof-soft state (after LAST) is readable: the action acts on the
   * last record, as GET_CURRENT does */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    MDBX_val key, data;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, &data, MDBX_LAST));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_AFTER_INCLUDING, &affected));
    EXPECT_EQ(1u, affected);
    expect_plain(txn.txn, dbi, {0, 1, 2, 3});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* CURRENT_VALUE acts on the effective current record: after the del of
   * k01 it deletes k02, not k01 again */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    char kb[8];
    MDBX_val key = key_of(kb, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(mc.mc, &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_VALUE, &affected));
    EXPECT_EQ(1u, affected) << "the effective current k02, not the deleted k01 again";
    expect_plain(txn.txn, dbi, {0, 3, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* DELETE_WHOLE stays position-independent (issue
   * <https://github.com/Mithril-mine/libmdbx-devel/issues/503>): legal from any
   * state, including fresh and hollow */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_WHOLE, &affected));
    EXPECT_EQ(5u, affected);
    expect_plain(txn.txn, dbi, {});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }
}

/* bunch_delete on a DUPSORT table from the dupset edge states */
TEST(delete_range_contracts, bunch_edge_states_dupsort) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 2);

  /* k01={v0} k02={v0..v3} k03={v0} k04={v0..v3} [k05={v0} - optional] */
  const std::vector<unsigned> bush_no_next = {1, 4, 1, 4};
  const std::vector<unsigned> bush_with_next = {1, 4, 1, 4, 1};
  /* the content after cursor_del consumed the last value (v3) of k03: the
   * tail-deleted state keeps the rest of the table intact */
  const std::vector<std::pair<unsigned, unsigned>> after_tail_del_no_next = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3},
                                                                             {2, 0}, {3, 0}, {3, 1}, {3, 2}};
  const std::vector<std::pair<unsigned, unsigned>> after_tail_del_with_next = {{0, 0}, {1, 0}, {1, 1}, {1, 2}, {1, 3},
                                                                               {2, 0}, {3, 0}, {3, 1}, {3, 2}, {4, 0}};

  auto fresh_txn_and_cursor = [&](txn_ptr &txn, cursor_ptr &mc, MDBX_dbi &dbi, bool with_next) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "bush", MDBX_DUPSORT | MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.txn, dbi, false));
    fill_bushes(txn.txn, dbi, with_next ? bush_with_next : bush_no_next);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &mc.mc));
  };

  /* state D of the inner cursor (a middle value deleted): the actions act
   * from the effective current value */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    must_position(mc.mc, 1, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_INCLUDING, &affected));
    EXPECT_EQ(2u, affected) << "v2..v3 of k01, the effective current is v2";
    expect_bushes(txn.txn, dbi, {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {3, 3}, {4, 0}});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the same for the EXCLUDING variant: v2 survives (used to be cut) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    must_position(mc.mc, 1, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_AFTER_EXCLUDING, &affected));
    EXPECT_EQ(1u, affected) << "only v3, the effective current v2 must be excluded";
    expect_bushes(txn.txn, dbi, {{0, 0}, {1, 0}, {1, 2}, {2, 0}, {3, 0}, {3, 1}, {3, 2}, {3, 3}, {4, 0}});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the tail-deleted state after consuming the last value of k03 with no
   * following key: GET_CURRENT refuses => the action must refuse too and
   * change nothing (unfixed, in a Release build: MDBX_SUCCESS and two
   * values gone) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, false);
    must_position(mc.mc, 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_bushes(txn.txn, dbi, after_tail_del_no_next);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the same tail-deleted state with a following key: the action acts on
   * the effective current record (k04), i.e. deletes nothing here
   * (unfixed, in a Release build two values of k03 were deleted) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, true);
    must_position(mc.mc, 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 777;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_MULTIVAL_BEFORE_EXCLUDING, &affected));
    EXPECT_EQ(0u, affected);
    expect_bushes(txn.txn, dbi, after_tail_del_with_next);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* a repeated delete after the tail is a no-op; the bunch actions must
   * not turn it into a deletion (unfixed, in a Release build:
   * MDBX_SUCCESS) */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, false);
    must_position(mc.mc, 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_CURRENT_VALUE, &affected));
    EXPECT_EQ(0u, affected);
    expect_bushes(txn.txn, dbi, after_tail_del_no_next);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* DELETE_WHOLE stays legal from the tail-deleted state */
  {
    txn_ptr txn;
    cursor_ptr mc;
    MDBX_dbi dbi;
    fresh_txn_and_cursor(txn, mc, dbi, false);
    must_position(mc.mc, 3, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(mc.mc, MDBX_CURRENT));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_bunch_delete(mc.mc, MDBX_DELETE_WHOLE, &affected));
    EXPECT_EQ(9u, affected) << "the whole table minus the v3 deleted by cursor_del";
    expect_bushes(txn.txn, dbi, {});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }
}

/* mdbx_cursor_delete_range() endpoints from the edge states: the same
 * admission contract as the bunch actions */
TEST(delete_range_contracts, delete_range_edge_states) {
  MDBX_TST_TIMEOUT_SKIP();
  const env_files_guard guard({kDb});
  mdbx_tst::scoped_env env;
  env.create_and_open(kDb, MDBX_NOSUBDIR, 0644, 2);

  /* the begin endpoint in the pending-delete state: the range starts at
   * the effective current record */
  {
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "dr-edge", MDBX_CREATE, &dbi));
    fill_plain(txn.txn, dbi, 5);
    cursor_ptr begin, end;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
    char kb[8];
    MDBX_val key = key_of(kb, 1);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.mc, &key, nullptr, MDBX_SET));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_del(begin.mc, MDBX_CURRENT));
    key = key_of(kb, 3);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.mc, &key, nullptr, MDBX_SET));
    uint64_t affected = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected));
    EXPECT_EQ(2u, affected) << "k02 (effective current) and k03";
    expect_plain(txn.txn, dbi, {0, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }

  /* the end endpoint past the end: no record to act on => refusal (unfixed,
   * in a Release build: MDBX_SUCCESS, affected = 5, the table deleted) */
  {
    txn_ptr txn;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.get(), nullptr, MDBX_TXN_READWRITE, &txn));
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.txn, "dr-edge", MDBX_CREATE, &dbi));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_drop(txn.txn, dbi, false));
    fill_plain(txn.txn, dbi, 5);
    cursor_ptr begin, end;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &begin.mc));
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_open(txn.txn, dbi, &end.mc));
    char kb[8];
    MDBX_val key = key_of(kb, 0);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(begin.mc, &key, nullptr, MDBX_SET));
    key = key_of(kb, 4);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(end.mc, &key, nullptr, MDBX_SET));
    key = key_of(kb, 99);
    ASSERT_EQ(MDBX_NOTFOUND, mdbx_cursor_get(end.mc, &key, nullptr, MDBX_SET_RANGE));
    uint64_t affected = 777;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_delete_range(begin.mc, end.mc, true, &affected));
    EXPECT_EQ(0u, affected);
    expect_plain(txn.txn, dbi, {0, 1, 2, 3, 4});
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn.release()));
  }
}
