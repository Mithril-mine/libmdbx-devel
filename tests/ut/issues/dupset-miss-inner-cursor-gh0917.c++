/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++" /* the C++ layer of the legs; pulls mdbx.h in */
#include <gtest/gtest.h>

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/917
//
// On a DUPSORT|DUPFIXED table a MDBX_GET_BOTH/MDBX_GET_BOTH_RANGE whose key is
// present and whose value length is outside the dupfixed lmin..lmax is refused
// with MDBX_BAD_VALSIZE by check_key() of the inner (dupset) seek. The refusal
// happens after cursor_dupsort_setup() has positioned the inner cursor (on a
// sub-page dupset), while a fresh outer cursor keeps its untouched z_fresh_mark
// - a byte pattern that classifies as hollow (flags < 0). The N_DUP leg
// hollow-normalized only the MDBX_NOTFOUND misses, so the couple was left
// "hollow outer + positioned inner", which violates the is_hollow() precondition
// (src/cursor.h): the next MDBX_GET_CURRENT aborted a checking build on the
// assertion, instead of answering a defined code.
//
// The normalization's exit contract, by the result:
//  - MDBX_BAD_VALSIZE keeps the wrong-size refusal contract (issue
//    https://github.com/Mithril-mine/libmdbx-devel/issues/690): the outer
//    stays at the sought key - the value position is not preserved (the
//    setup repositions a sub-page dupset's inner to the dupset's first
//    value; a nested-tree one stays fresh, MDBX_GET_CURRENT answers
//    MDBX_ENODATA) - and only a hollow outer drops its inner position;
//  - every other error of the two N_DUP-leg exits (and of the same
//    cursor_dupsort_setup() + inner_first()/inner_last() contour in
//    cursor_bring()) leaves the whole couple poor: the next MDBX_GET_CURRENT
//    answers MDBX_ENODATA instead of touching a half-positioned pair.
//
// The legs pin:
//  - the fresh pre-state (read-only and write transactions): the
//    red-before-green legs - on the unfixed code the first MDBX_GET_CURRENT
//    after the refused seek aborts a checking build with the is_hollow()
//    assertion; after the fix the refused seeks answer MDBX_BAD_VALSIZE and
//    the follow-up MDBX_GET_CURRENT answers MDBX_ENODATA, the contract of a
//    cursor without a position (mdbx.h, MDBX_GET_CURRENT);
//  - the fresh pre-state, the release-build behavioral pin: the poisoned
//    cursor compared by mdbx_cursor_compare() against a normally positioned
//    cursor of the same table - the fixed code answers "incomparable"
//    (-incomparable * 2, the poisoned cursor's inner is not positioned), while
//    on the unfixed code the setup-positioned inner made the positions compare
//    equal; this leg fails in a release (no-asserts) build on the unfixed code;
//  - the positioned pre-states (read-only and write transactions): the
//    contract control - the refusal must keep the couple readable at the
//    sought key: from the same key's first value, from the same key's late
//    value (the inner is repositioned to the dupset's first value) and from
//    another key (the outer moves to the sought key), MDBX_GET_CURRENT keeps
//    answering the sought key with its first value;
//  - the nested-tree dupset (N_DUP|N_TREE, grown naturally): the fresh and the
//    positioned legs with the fresh inner left by the setup - MDBX_GET_CURRENT
//    answers MDBX_ENODATA from every pre-state;
//  - the crafted nested tree: cursor_dupsort_setup() validates only the
//    nested tree_t header (the record size, the height, the mod_txnid) and
//    skips the root page, so a crafted root makes the inner navigation fail in
//    check_leaf_type() with MDBX_CORRUPTED - on the unfixed code the
//    positioned outer tripped the `is_poor(mc) && !is_filled(mc)` assertion of
//    cursor_ops() (a checking build), after the fix the couple is left poor
//    and the follow-up MDBX_GET_CURRENT answers MDBX_ENODATA;
//  - the seek's exit-2 corruption branch: MDBX_GET_BOTH with a right-length
//    value drives the nested seek itself, whose descent is rejected by
//    tree_search()'s own check_leaf_type() after the descent loop, through
//    the bailout that be_poors the inner - the positioned outer tripped the
//    cursor_ops() poor postcondition on the unfixed code;
//  - the cursor_bring() contour: MDBX_FIRST fails in the nested navigation of
//    the bring the same way, and the follow-up MDBX_NEXT is the leg that
//    distinguishes the fix: the refused FIRST leaves the poor couple with its
//    z_fresh mark after the fix, so the step degrades to FIRST again and
//    answers MDBX_CORRUPTED, while the unfixed code keeps the couple
//    positioned and hollow-classified and answers MDBX_ENODATA from the
//    hollow branch of cursor_step() (the refused FIRST itself and its
//    MDBX_GET_CURRENT answer the same MDBX_CORRUPTED/MDBX_ENODATA pair on
//    both sides); the MDBX_LAST/inner_last() exit is pinned by symmetry,
//    distinguished by the follow-up MDBX_PREV;
//  - the crafted tree's write-transaction legs: an exact match reported with
//    an error must not steer the callers into the insert/step paths behind a
//    stale exact flag - a put with exact set walks cursor_put()'s insert path
//    on the poor couple (the top == -1 stack, i.e. the pg[-1]/ki[-1] reads),
//    and the doubtless seek MDBX_TO_KEY_LESSER_THAN must report the corruption
//    instead of stepping from the poor cursor; the put leg is the
//    AddressSanitizer red of this unit (a release build without asserts) on
//    the unfixed code.

namespace {

constexpr int kValueLength = 4;
constexpr int kNestedValueLength = 64;
constexpr unsigned kNestedValueCount = 3000;
constexpr const char *const kDbPath = "dupset_miss_inner_gh0917.mdbx";
constexpr const char *const kTableName = "dups";
constexpr const char *const kKey = "key1";
constexpr const char *const kOtherKey = "key2";
constexpr const char *const kValues[] = {"1111", "2222", "3333"};
constexpr const char *const kNeedle = "0"; /* 1 byte: outside the dupfixed lmin..lmax */

/* The pair MDBX_GET_CURRENT must report after the positioning (and keep
 * reporting through the refused seek): the key and the first value. */
constexpr const char *const kFirstValue = "1111";

void check_pair(MDBX_val key, MDBX_val data, const std::string &where) {
  ASSERT_EQ(strlen(kKey), key.iov_len) << where;
  EXPECT_EQ(0, memcmp(kKey, key.iov_base, strlen(kKey))) << where << ": wrong key";
  ASSERT_EQ(kValueLength, data.iov_len) << where;
  EXPECT_EQ(0, memcmp(kFirstValue, data.iov_base, kValueLength)) << where << ": wrong value";
}

/* The refused seek of one operation, with the follow-up MDBX_GET_CURRENT
 * checked: `pair` names the expected couple (the sought key and its first
 * value) for a MDBX_SUCCESS answer, `nullptr` for MDBX_ENODATA. */
void expect_refused_current(MDBX_cursor *mc, MDBX_cursor_op op, const char *pair, const std::string &where) {
  MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
  MDBX_val data = {const_cast<char *>(kNeedle), strlen(kNeedle)};
  EXPECT_EQ(MDBX_BAD_VALSIZE, mdbx_cursor_get(mc, &key, &data, op)) << where;
  MDBX_val ck, cv;
  const int rc = mdbx_cursor_get(mc, &ck, &cv, MDBX_GET_CURRENT);
  if (pair) {
    EXPECT_EQ(MDBX_SUCCESS, rc) << where << ": the follow-up GET_CURRENT";
    if (rc == MDBX_SUCCESS) {
      ASSERT_NO_FATAL_FAILURE(check_pair(ck, cv, where + ": the couple altered by the refused seek"));
    }
  } else {
    EXPECT_EQ(MDBX_ENODATA, rc) << where << ": the follow-up GET_CURRENT";
  }
}

/* The fresh-cursor legs of one table: the poisoning is fully contained in the
 * refused seek, the follow-up MDBX_GET_CURRENT is the trip point of the issue;
 * the release-build behavioral pin compares the poisoned cursor with a
 * normally positioned cursor of the same table by mdbx_cursor_compare(). */
void fresh_legs(mdbx::txn_managed &txn, MDBX_dbi dbi, const char *table, bool write) {
  const char *const state = write ? "fresh write" : "fresh read";
  const std::string leg = std::string(table) + " " + state;
  mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
  expect_refused_current(cursor.handle(), MDBX_GET_BOTH, nullptr, leg);
  expect_refused_current(cursor.handle(), MDBX_GET_BOTH_RANGE, nullptr, leg);

  /* The release-build behavioral pin: on the fixed code the poisoned cursor's
   * inner is not positioned, so the multi-value halves compare as
   * "incomparable" (-incomparable * 2); on the unfixed code the inner stood at
   * the first value from the setup and the positions compared equal. */
  mdbx::cursor_managed reference = txn.open_cursor(mdbx::map_handle(dbi));
  MDBX_val fk, fv;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(reference.handle(), &fk, &fv, MDBX_FIRST)) << leg;
  ASSERT_NO_FATAL_FAILURE(check_pair(fk, fv, leg));
  /* The sign-only oracle: the poisoned cursor (its multi-value half is not
   * positioned) must compare less than the normally positioned reference.
   * The magnitude is a private "incomparable" multiple - mdbx.h promises
   * nothing for the exact values ("undefined" cursors) - so only the sign is
   * pinned. */
  EXPECT_LT(mdbx_cursor_compare(cursor.handle(), reference.handle(), false), 0)
      << leg << ": the poisoned cursor's inner must be unpositioned";
  cursor.close();
  reference.close();
}

/* The positioned-cursor legs of one table: the refusal must keep the couple
 * readable at the sought key. The pre-states: the same key's first value, the
 * same key's late value (the setup repositions the inner to the dupset's
 * first value) and another key (the outer moves to the sought key). */
void positioned_legs(mdbx::txn_managed &txn, MDBX_dbi dbi, const char *table, bool write) {
  const char *const state = write ? "positioned write" : "positioned read";
  const std::string leg = std::string(table) + " " + state;
  const char *const pair = kKey;

  /* the same key, the first value */
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val fk, fv;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &fk, &fv, MDBX_FIRST)) << leg;
    ASSERT_NO_FATAL_FAILURE(check_pair(fk, fv, leg));
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH, pair, leg);
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH_RANGE, pair, leg);
    cursor.close();
  }

  /* the same key, a late value: the setup repositions the inner to the
   * dupset's first value, so MDBX_GET_CURRENT answers the first value */
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
    MDBX_val data = {const_cast<char *>(kValues[2]), strlen(kValues[2])};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_GET_BOTH)) << leg;
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH, pair, leg);
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH_RANGE, pair, leg);
    cursor.close();
  }

  /* another key: the seek moves the outer to the sought key */
  {
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val key = {const_cast<char *>(kOtherKey), strlen(kOtherKey)};
    MDBX_val data;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET)) << leg;
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH, pair, leg);
    expect_refused_current(cursor.handle(), MDBX_GET_BOTH_RANGE, pair, leg);
    cursor.close();
  }
}

/* The four legs of one table: the fresh and the positioned pre-state, each in
 * a read-only and in a write transaction. Every leg owns its cursor and
 * transaction; the refused seeks write nothing. */
void check_legs(mdbx::env_managed &env, MDBX_dbi dbi, const char *table) {
  for (bool write : {false, true}) {
    mdbx::txn_managed txn = write ? env.start_write() : env.start_read();
    fresh_legs(txn, dbi, table, write);
    positioned_legs(txn, dbi, table, write);
    ASSERT_NO_THROW(txn.abort());
  }
}

/* Fills two keys with the dupfixed values; the INTEGERDUP table takes the same
 * byte patterns as aligned 4-byte integers. */
void make_table(mdbx::env_managed &env, MDBX_db_flags_t flags, MDBX_dbi &dbi) {
  mdbx::txn_managed txn = env.start_write();
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), kTableName, MDBX_CREATE | flags, &dbi));
  const char *const keys[] = {kKey, kOtherKey};
  for (const char *k : keys) {
    for (const char *v : kValues) {
      MDBX_val key = {const_cast<char *>(k), strlen(k)};
      uint32_t aligned;
      memcpy(&aligned, v, kValueLength);
      MDBX_val data = {&aligned, kValueLength};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT));
    }
  }
  EXPECT_NO_THROW(txn.commit());
}

uint16_t read_u16(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }

/* The j-th dupfixed value of the nested-tree table: distinct, ascending, of
 * the fixed 64-byte length. */
void nested_tree_value(unsigned j, uint8_t value[kNestedValueLength]) {
  value[0] = (uint8_t)(j >> 8);
  value[1] = (uint8_t)j;
  std::memset(value + 2, (uint8_t)('a' + (j % 26)), kNestedValueLength - 2);
}

/* Patches the dupset node's nested tree_t root to the outer leaf page that
 * holds the node itself (a P_LEAF page): cursor_dupsort_setup() validates only
 * the nested tree header (the record size, the height and the mod_txnid), so
 * the crafted root passes the setup and the inner navigation fails in
 * check_leaf_type() with MDBX_CORRUPTED - the inner cursor of a dupfixed
 * dupset expects a P_DUPFIX page. Returns true when the node was found and
 * patched. */
bool craft_nested_root(const char *path, uint32_t pagesize) {
  FILE *f = std::fopen(path, "r+b");
  if (!f)
    return false;
  if (std::fseek(f, 0, SEEK_END) != 0) {
    std::fclose(f);
    return false;
  }
  const long size = std::ftell(f);
  if (size < 0) {
    std::fclose(f);
    return false;
  }
  if (std::fseek(f, 0, SEEK_SET) != 0) {
    std::fclose(f);
    return false;
  }
  std::vector<uint8_t> buf((size_t)size);
  if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) {
    std::fclose(f);
    return false;
  }
  bool patched = false;
  const size_t ps = pagesize;
  for (size_t off = 2 * ps; off + ps <= buf.size() && !patched; off += ps) {
    const uint16_t flags = read_u16(&buf[off + 10]);
    /* A plain leaf (P_LEAF = 0x02) only: the sole page kind whose nodes carry
     * the entries[] array scanned below. The dupfix leaves (0x22: P_LEAF |
     * P_DUPFIX) have no entries[] - this exact match spares them, so the scan
     * does not read their body as an entries[] array (they only pass a loose
     * "leaf" test by accident, and safety must not rest on their current
     * `lower` value). */
    if (flags != 0x02)
      continue;
    const uint16_t lower = read_u16(&buf[off + 12]);
    const size_t nkeys = lower / 2;
    for (size_t i = 0; i < nkeys && !patched; ++i) {
      const uint16_t entry = read_u16(&buf[off + 20 + 2 * i]);
      uint8_t *node = buf.data() + off + entry + 20;
      if (node[4] == 0x06 /* N_DUP | N_TREE */ && node[6] == 4 /* ksize of "key1" */ &&
          std::memcmp(node + 8, kKey, 4) == 0) {
        uint8_t *tree = node + 8 + 4; /* the payload: key then tree_t */
        const uint32_t outer_pgno = (uint32_t)(off / ps);
        tree[8] = (uint8_t)outer_pgno; /* tree_t.root */
        tree[9] = (uint8_t)(outer_pgno >> 8);
        tree[10] = (uint8_t)(outer_pgno >> 16);
        tree[11] = (uint8_t)(outer_pgno >> 24);
        if (std::fseek(f, (long)off, SEEK_SET) != 0) {
          std::fclose(f);
          return false;
        }
        if (std::fwrite(buf.data() + off, 1, ps, f) != ps) {
          std::fclose(f);
          return false;
        }
        patched = true;
      }
    }
  }
  std::fclose(f);
  return patched;
}

} /* namespace */

TEST(dupset_miss_inner_cursor_gh0917, dupfixed) {
  const env_files_guard guard({kDbPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0; /* initialized: MSVC cannot see through ASSERT_NO_FATAL_FAILURE (C4701) */
  ASSERT_NO_FATAL_FAILURE(make_table(env, MDBX_DUPSORT | MDBX_DUPFIXED, dbi));
  ASSERT_NO_FATAL_FAILURE(check_legs(env, dbi, "dupfixed"));
  EXPECT_NO_THROW(env.close());
}

TEST(dupset_miss_inner_cursor_gh0917, integerdup) {
  const env_files_guard guard({kDbPath});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0; /* initialized: MSVC cannot see through ASSERT_NO_FATAL_FAILURE (C4701) */
  ASSERT_NO_FATAL_FAILURE(make_table(env, MDBX_DUPSORT | MDBX_DUPFIXED | MDBX_INTEGERDUP, dbi));
  ASSERT_NO_FATAL_FAILURE(check_legs(env, dbi, "integerdup"));
  EXPECT_NO_THROW(env.close());
}

TEST(dupset_miss_inner_cursor_gh0917, nested_tree) {
  const env_files_guard guard({kDbPath});
  MDBX_TST_TIMEOUT_SKIP();
  {
    mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
    MDBX_dbi dbi = 0; /* initialized: MSVC cannot see through ASSERT_NO_FATAL_FAILURE (C4701) */
    mdbx::txn_managed creation = env.start_write();
    ASSERT_EQ(MDBX_SUCCESS,
              mdbx_dbi_open(creation.handle(), kTableName, MDBX_CREATE | MDBX_DUPSORT | MDBX_DUPFIXED, &dbi));
    mdbx::cursor_managed filler = creation.open_cursor(mdbx::map_handle(dbi));
    /* 3000 dupfixed values of 64 bytes exceed any sub-page limit, so the
     * dupset is stored as a nested sub-DB (N_TREE) regardless of the
     * platform's page size */
    for (unsigned j = 0; j < kNestedValueCount; ++j) {
      MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
      uint8_t value[kNestedValueLength];
      nested_tree_value(j, value);
      MDBX_val data = {value, kNestedValueLength};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_put(filler.handle(), &key, &data, MDBX_APPENDDUP));
    }
    filler.close();
    EXPECT_NO_THROW(creation.commit());

    /* the natural nested-tree legs: the setup leaves the inner fresh, so the
     * follow-up MDBX_GET_CURRENT answers MDBX_ENODATA after the refused
     * seeks - from the fresh, the first-value and the late-value pre-states
     * alike */
    for (bool write : {false, true}) {
      mdbx::txn_managed txn = write ? env.start_write() : env.start_read();
      const std::string leg = std::string("nested_tree ") + (write ? "fresh write" : "fresh read");
      mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
      expect_refused_current(cursor.handle(), MDBX_GET_BOTH, nullptr, leg);
      expect_refused_current(cursor.handle(), MDBX_GET_BOTH_RANGE, nullptr, leg);
      cursor.close();

      /* positioned at the key's first value */
      const std::string pleg = std::string("nested_tree ") + (write ? "positioned write" : "positioned read");
      mdbx::cursor_managed positioned = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val fk, fv;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(positioned.handle(), &fk, &fv, MDBX_FIRST)) << pleg;
      ASSERT_EQ(kNestedValueLength, fv.iov_len) << pleg;
      expect_refused_current(positioned.handle(), MDBX_GET_BOTH, nullptr, pleg);
      expect_refused_current(positioned.handle(), MDBX_GET_BOTH_RANGE, nullptr, pleg);
      positioned.close();

      /* positioned at the key's late value */
      mdbx::cursor_managed late = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
      uint8_t value[kNestedValueLength];
      nested_tree_value(kNestedValueCount - 1, value);
      MDBX_val data = {value, kNestedValueLength};
      ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(late.handle(), &key, &data, MDBX_GET_BOTH)) << pleg;
      expect_refused_current(late.handle(), MDBX_GET_BOTH, nullptr, pleg);
      expect_refused_current(late.handle(), MDBX_GET_BOTH_RANGE, nullptr, pleg);
      late.close();

      ASSERT_NO_THROW(txn.abort());
    }
    EXPECT_NO_THROW(env.close());
  }

  /* probe the actual page size from the created database */
  uint32_t pagesize = 0;
  {
    mdbx::env_managed probe(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                            mdbx::operate_parameters().readonly(), false);
    MDBX_envinfo info;
    std::memset(&info, 0, sizeof info);
    ASSERT_EQ(mdbx_env_info_ex(probe.handle(), nullptr, &info, sizeof info), MDBX_SUCCESS);
    pagesize = info.mi_dxb_pagesize;
    ASSERT_GE(pagesize, MDBX_MIN_PAGESIZE);
  }

  ASSERT_TRUE(craft_nested_root(kDbPath, pagesize)) << "the nested dupset tree node must be found and patched";

  /* the crafted-root leg: the navigation's MDBX_CORRUPTED must leave the
   * couple poor (not half-positioned), so the follow-up MDBX_GET_CURRENT
   * answers MDBX_ENODATA instead of tripping the cursor_ops() postcondition
   * assertion */
  {
    mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_read();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), kTableName, MDBX_DUPSORT | MDBX_DUPFIXED, &dbi));
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
    MDBX_val data = {nullptr, 0};
    EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_SET))
        << "the crafted nested tree root must be rejected with MDBX_CORRUPTED";
    MDBX_val ck, cv;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(cursor.handle(), &ck, &cv, MDBX_GET_CURRENT))
        << "the couple must be left poor by the corrupted navigation";
    cursor.close();

    /* the seek's exit-2 corruption branch: MDBX_GET_BOTH with a right-length
     * value drives the nested seek itself, whose descent is rejected by
     * tree_search()'s own check_leaf_type() after the descent loop, through
     * the bailout that be_poors the inner - on the unfixed code the
     * positioned outer tripped the cursor_ops() poor postcondition (a
     * checking build) */
    {
      mdbx::cursor_managed both = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val bkey = {const_cast<char *>(kKey), strlen(kKey)};
      uint8_t value[kNestedValueLength];
      nested_tree_value(0, value);
      MDBX_val bdata = {value, kNestedValueLength};
      EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(both.handle(), &bkey, &bdata, MDBX_GET_BOTH))
          << "the nested seek's own rejection must be reported as MDBX_CORRUPTED";
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(both.handle(), &ck, &cv, MDBX_GET_CURRENT))
          << "the couple must be left poor by the corrupted nested seek";
      both.close();
    }

    /* the cursor_bring() contour: MDBX_FIRST fails in the nested navigation
     * of the bring - the tree_deepen_edge() rejection of the Z_FIRST
     * descent, through the same bailout that be_poors the inner. The
     * refused FIRST itself and its MDBX_GET_CURRENT answer the
     * same codes on the unfixed code (the positioned hollow couple passes
     * the is_hollow() precondition - the inner is poor), so the follow-up
     * MDBX_NEXT is what distinguishes the fix: after it the poor couple
     * keeps its z_fresh mark and the step degrades to FIRST again, answering
     * the corruption, while the unfixed code answers MDBX_ENODATA from the
     * hollow branch of cursor_step(). */
    {
      mdbx::cursor_managed first = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val fkey, fdata;
      EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(first.handle(), &fkey, &fdata, MDBX_FIRST))
          << "the bring's nested navigation failure must be reported as MDBX_CORRUPTED";
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(first.handle(), &ck, &cv, MDBX_GET_CURRENT))
          << "the couple must be left poor by the failed bring";
      EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(first.handle(), &ck, &cv, MDBX_NEXT))
          << "the step must degrade to FIRST over the poor fresh couple and report the corruption";
      first.close();
    }

    /* the inner_last() exit of the same contour, by symmetry with the FIRST
     * leg: MDBX_LAST fails in the nested navigation, and the follow-up
     * MDBX_PREV distinguishes the fix the same way - the degraded-to-LAST
     * step answers the corruption after the fix, the unfixed positioned
     * hollow couple answers MDBX_ENODATA from the hollow branch of
     * cursor_step(). */
    {
      mdbx::cursor_managed last = txn.open_cursor(mdbx::map_handle(dbi));
      MDBX_val lkey, ldata;
      EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(last.handle(), &lkey, &ldata, MDBX_LAST))
          << "the bring's nested inner_last() failure must be reported as MDBX_CORRUPTED";
      EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(last.handle(), &ck, &cv, MDBX_GET_CURRENT))
          << "the couple must be left poor by the failed LAST";
      EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(last.handle(), &ck, &cv, MDBX_PREV))
          << "the step must degrade to LAST over the poor fresh couple and report the corruption";
      last.close();
    }
    ASSERT_NO_THROW(txn.abort());
    EXPECT_NO_THROW(env.close());
  }

  /* the crafted tree's write-transaction legs: an exact match reported with
   * an error must not steer the callers into the insert/step paths behind a
   * stale exact flag. On the unfixed code the put leg walks cursor_put()'s
   * insert path on the poor couple (the top == -1 stack, i.e. the pg[-1]/
   * ki[-1] reads) and is the AddressSanitizer red of this unit (a release
   * build without asserts); the doubtless seek leg steps from the poor cursor
   * instead of reporting the corruption. */
  {
    mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), kTableName, MDBX_DUPSORT | MDBX_DUPFIXED, &dbi));
    MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
    uint8_t value[kNestedValueLength];
    nested_tree_value(kNestedValueCount, value);
    MDBX_val data = {value, kNestedValueLength};
    EXPECT_EQ(MDBX_CORRUPTED, mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT))
        << "the failed put must report the corruption, not enter the insert path";
    ASSERT_NO_THROW(txn.abort());
    EXPECT_NO_THROW(env.close());
  }
  {
    mdbx::env_managed env(kDbPath, mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                          mdbx::operate_parameters().set_max_maps(1).write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi = 0;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), kTableName, MDBX_DUPSORT | MDBX_DUPFIXED, &dbi));
    mdbx::cursor_managed cursor = txn.open_cursor(mdbx::map_handle(dbi));
    MDBX_val key = {const_cast<char *>(kKey), strlen(kKey)};
    MDBX_val data = {nullptr, 0};
    EXPECT_EQ(MDBX_CORRUPTED, mdbx_cursor_get(cursor.handle(), &key, &data, MDBX_TO_KEY_LESSER_THAN))
        << "the doubtless seek must report the corrupted exact match, not step from the poor cursor";
    MDBX_val ck, cv;
    EXPECT_EQ(MDBX_ENODATA, mdbx_cursor_get(cursor.handle(), &ck, &cv, MDBX_GET_CURRENT))
        << "the couple must be left poor by the refused doubtless seek";
    cursor.close();
    ASSERT_NO_THROW(txn.abort());
    EXPECT_NO_THROW(env.close());
  }
}
