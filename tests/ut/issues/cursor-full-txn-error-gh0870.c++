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
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#include "mdbx.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace {

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/870
// Every MDBX_CURSOR_FULL exit of the engine and the compacting copy's own
// MDBX_CORRUPTED exits mark the operation's transaction as broken, for the
// code is a corruption indicator (per mdbx.h: "usually indicates corruption,
// i.e branch-pages loop") and/or the error may be returned after the
// operation's own change, which a caller that ignores the error must not keep
// committable. The copy's marking lives at one point: every corruption-
// indicator exit of the compacting copy funnels unchanged to the single store
// in copy2fd(), right after the copy's code returns (the
// "cursor-full-marks-transaction" lemma of
// docs/engineering/libmdbx-invariants/verification-catalog.md). Three legs pin three such exits -
// two on crafted copies of the same tall thin nested tree, the third on a
// separate file whose GC record is corrupted:
//
// - The fix_parent leg of cursor_put() returns MDBX_CURSOR_FULL when pushing
//   the enrooted leftmost-path pages back overflows the cursor stack. By then
//   the operation's own change has been applied already (the dupfix overwrite
//   was done in place and the leftmost-path key propagation, if any, has
//   completed), so a caller that ignores the returned error would keep the
//   applied change committable.
// - The compaction walk (mdbx_txn_copy2fd()/mdbx_txn_copy2pathname()) returns
//   MDBX_CURSOR_FULL when its "proceed all the way down" descent to a side
//   branch's first leaf goes below the walk's deepened left edge. Without
//   MDBX_CP_DISPOSE_TXN the walk runs on the caller's own read-only
//   transaction, which cursor_push() - the neighboring exit of the same walk -
//   had been marking all along.
// - The copy's GC validation (gc_check_rowdata()) returns MDBX_CORRUPTED when
//   a GC record's slot-count is beyond the record's length; the copy runs on
//   the transaction passed to it (no MDBX_CP_DISPOSE_TXN). This leg's file
//   has no tall tree: the rejection fires before the walk starts.
//
// A well-formed tree cannot reach the depth these exits need, for reasons of
// its own shape rather than of a growth bound:
// - the fix_parent leg's body is entered only at a cursor stack depth above
//   the root of an inner cursor (the enrooted leftmost path), and its in-place
//   overwrite is reachable only through the outer put's MDBX_CURRENT shortcut
//   whose precondition is a single value of the same size (the CURRENT leg's
//   fall-through of cursor_put());
//   a well-formed tree with one item is one page, so the inner cursor is at
//   the root, top == 0, and the leg is not entered;
// - the walk leg's stack-limit check `mc->top >= deep_limit` compares against
//   the deepened left edge's depth plus one; a well-formed tree is uniform in
//   its leaves' depth, so no descent of the walk reaches below the left edge.
//
// The crafted file breaks the uniformity instead of stacking up depth: with L
// the leftmost leaf's top, L = CSS - 3 where CSS is the cursor stack limit
// (the testing API's mdbx_tst_cursor_stack_size(), so the crafting is symbolic
// in the limit and one source covers both word-width legs), the last branch of
// the left edge hangs a deeper side branch at the same level L, with its first
// leaf at L + 1:
// - the fix_parent leg's condition, top_initial + shift >= CURSOR_STACK_SIZE
//   with both equal to the leftmost leaf's top L, holds on both word-width
//   legs: (CSS-3) + (CSS-3) >= CSS for CSS >= 6, i.e. 29 + 29 = 58 >= 32 for
//   MDBX_WORDBITS=64 and 21 + 21 = 42 >= 24 for 32; the tree's height
//   CSS - 1 stays below the open-time "height < CURSOR_STACK_SIZE" bound;
// - the walk leg's descent to the deeper side branch's first leaf reaches
//   top = L + 1 = CSS - 2 = deep_limit (the deepening edge stops at L, one
//   page short of the side branch's first leaf, at L + 1) and fires the
//   walk's stack-limit exit.

static uint16_t read_u16_le(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
static uint32_t read_u32_le(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
static void write_u16_le(uint8_t *p, uint16_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
}
static void write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
  p[3] = uint8_t(v >> 24);
}
static void write_u64_le(uint8_t *p, uint64_t v) {
  for (int i = 0; i < 8; ++i)
    p[i] = uint8_t(v >> (8 * i));
}

constexpr uint32_t pagesize = 256;
constexpr uint32_t dup_size = 60;
constexpr size_t PAGEHDRSZ = 20;
constexpr uint16_t P_BRANCH = 0x01;
constexpr uint16_t P_LEAF = 0x02;
constexpr uint16_t P_DUPFIX = 0x20;
constexpr uint16_t P_META = 0x08;
constexpr uint8_t N_TREE = 0x02;
constexpr uint8_t N_DUP = 0x04;

static bool create_base_db(const char *testdb, bool freeing_tail) {
  mdbx::env::remove(testdb); /* answers MDBX_RESULT_TRUE for a missing file, never throws */
  try {
    mdbx::env_managed env(
        testdb,
        mdbx::create_parameters().set_geometry(mdbx::env::geometry{}.set_pagesize(pagesize)).set_file_mode_bits(0644),
        mdbx::operate_parameters().lazy_weak_tail());
    auto txn = env.start_write();
    auto map = txn.create_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);
    /* The key under test with two fixed-size values: the second value does not
     * fit a sub-page together with the first one, so the engine converts the
     * pair into a real nested tree (an N_DUP|N_TREE node with a P_DUPFIX
     * root), which the crafting below replaces by a tall thin chain. */
    uint8_t dupbuf[dup_size];
    char keybuf[] = "K";
    mdbx::slice key(keybuf, 1);
    for (int i = 0; i < 2; ++i) {
      std::memset(dupbuf, i ? 0xFF : 0x01, sizeof dupbuf);
      txn.put(map, key, mdbx::slice(dupbuf, dup_size), mdbx::upsert);
    }
    /* Filler keys extend the file: the crafting needs enough page numbers
     * below first_unallocated to host the crafted chain. Their values avoid
     * any byte pattern of small page numbers, so the scans of the crafting
     * step cannot confuse them with the pointers they look for. */
    char namebuf[8];
    for (int i = 0; i < 250; ++i) {
      std::snprintf(namebuf, sizeof namebuf, "f%03d", i);
      std::memset(dupbuf, 0xAA, sizeof dupbuf);
      txn.put(map, mdbx::slice(namebuf, std::strlen(namebuf)), mdbx::slice(dupbuf, dup_size), mdbx::upsert);
    }
    txn.commit();
    if (freeing_tail) {
      /* A second write transaction deletes half of the fillers: its commit
       * writes the freed pages' retired list into the GC tree, so the copy's
       * gc_check_rowdata() has a GC record to validate. */
      auto txn2 = env.start_write();
      for (int i = 0; i < 50; ++i) {
        std::snprintf(namebuf, sizeof namebuf, "f%03d", i);
        txn2.erase(map, mdbx::slice(namebuf, std::strlen(namebuf)));
      }
      txn2.commit();
    }
    return true;
  } catch (const mdbx::exception &) {
    return false;
  }
}

/* Replace the nested tree of the key under test by a hand-built chain:
 * leftmost_leaf_top branch pages whose left nodes continue the chain (the
 * last one carries the leftmost one-item dupfix leaf), each right node
 * pointing to a side dupfix leaf - except the last branch's right node,
 * which hangs a deeper side branch at the leftmost leaf's own level, with
 * both its nodes pointing to the side leaf. The nested tree header is
 * patched in place: root := the chain's top, height := the tree's height,
 * items := 1. The chain lives on filler pages' numbers, all below
 * first_unallocated and outside the metas, the main tree's leaf and the
 * nested tree's former root. The probe transactions never free or allocate
 * over them: their allocations only extend the file. */
static bool craft_deep_subtree(const char *testdb, unsigned leftmost_leaf_top) {
  std::fstream f(testdb, std::ios::in | std::ios::out | std::ios::binary);
  if (!f.is_open())
    return false;
  f.seekg(0, std::ios::end);
  const std::streamoff end = f.tellg();
  if (end <= 0)
    return false;
  f.seekg(0, std::ios::beg);
  std::vector<uint8_t> buf(size_t(end), 0);
  f.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()));
  if (f.gcount() != std::streamsize(buf.size()))
    return false;

  /* Pick a populated meta (as cyclic-branch-drop-gh0074 does): meta_t starts at
   * PAGEHDRSZ within the page; the pagesize field of the trees union is at
   * meta+44, the main tree's root at meta+96 and the geometry's
   * first_unallocated at meta+36. */
  uint32_t file_pagesize = 0;
  uint32_t main_root = 0;
  uint32_t first_unallocated = 0;
  for (size_t off = 0; off + pagesize <= buf.size(); off += pagesize) {
    if (read_u16_le(&buf[off + 10]) != P_META)
      continue;
    file_pagesize = read_u32_le(&buf[off + PAGEHDRSZ + 44]);
    main_root = read_u32_le(&buf[off + PAGEHDRSZ + 96]);
    first_unallocated = read_u32_le(&buf[off + PAGEHDRSZ + 36]);
    if (file_pagesize == pagesize && main_root >= 3 && main_root < first_unallocated)
      break;
  }
  if (file_pagesize != pagesize || main_root < 3 || first_unallocated <= main_root ||
      size_t(first_unallocated) * pagesize > buf.size())
    return false;

  /* The nested tree's former root: the only dupfix leaf in the file. */
  uint32_t old_subtree_root = 0;
  for (uint32_t pgno = 3; pgno < first_unallocated; ++pgno) {
    const size_t poff = size_t(pgno) * pagesize;
    if ((read_u16_le(&buf[poff + 10]) & (P_LEAF | P_DUPFIX)) == (P_LEAF | P_DUPFIX)) {
      if (old_subtree_root)
        return false; /* more than one dupfix page: the scan is not trustworthy */
      old_subtree_root = pgno;
    }
  }
  if (!old_subtree_root)
    return false;

  /* The main tree's leaf carrying the key under test: its N_DUP|N_TREE node
   * holds the nested tree header after the key byte. The scan pattern is the
   * node's flags/extra/ksize fields, the key 'K' and the header's leading
   * fields (flags = MDBX_DUPFIXED, height = 1, dupfix_size = dup_size): the
   * fillers' plain nodes and their uniform values cannot produce it. */
  char keybuf[] = "K";
  uint8_t pattern[13] = {N_DUP | N_TREE, 0,    0x01, 0x00, uint8_t(keybuf[0]), 0x10, 0x00, 0x01, 0x00,
                         0x3c,           0x00, 0x00, 0x00};
  pattern[9] = uint8_t(dup_size);
  size_t header_off = 0;
  uint32_t main_leaf_pgno = 0;
  for (uint32_t pgno = 3; pgno < first_unallocated && !header_off; ++pgno) {
    const size_t poff = size_t(pgno) * pagesize;
    if ((read_u16_le(&buf[poff + 10]) & P_LEAF) == 0 || pgno == old_subtree_root)
      continue;
    for (size_t off = poff; off + sizeof pattern + 4 <= poff + pagesize; ++off) {
      if (std::memcmp(&buf[off], pattern, sizeof pattern) == 0) {
        header_off = off + sizeof pattern /* the tree header's root field */;
        main_leaf_pgno = pgno;
        break;
      }
    }
  }
  if (!header_off || main_leaf_pgno == old_subtree_root)
    return false;

  /* Free page numbers: the filler leaves, i.e. everything below
   * first_unallocated that is a non-dupfix leaf other than the main tree's
   * leaf. The main tree's branch pages stay live (the search descends them),
   * the metas are below the scan, and the former subtree root is a dupfix
   * page. */
  std::vector<uint32_t> free_pgnos;
  for (uint32_t pgno = 3; pgno < first_unallocated; ++pgno) {
    const uint16_t flags = read_u16_le(&buf[size_t(pgno) * pagesize + 10]);
    if ((flags & (P_LEAF | P_DUPFIX)) == P_LEAF && pgno != main_leaf_pgno)
      free_pgnos.push_back(pgno);
  }
  const size_t chain_pages = size_t(leftmost_leaf_top) + 3 /* the deeper side branch and the two leaves */;
  if (free_pgnos.size() < chain_pages)
    return false;
  free_pgnos.resize(chain_pages);

  const size_t root_poff = size_t(main_root) * pagesize;
  const uint64_t committed_txnid = read_u32_le(&buf[root_poff]) | (uint64_t(read_u32_le(&buf[root_poff + 4])) << 32);

  std::vector<uint32_t> branch_pgnos(free_pgnos.begin(), free_pgnos.end() - 3);
  const uint32_t left_leaf_pgno = free_pgnos[free_pgnos.size() - 3];
  /* The side leaf, the target of the right nodes: its value sorts above any
   * search that must descend to the left. The deeper side branch's both nodes
   * point to it as well - the walk fires on the descent to its first leaf. */
  const uint32_t side_leaf_pgno = free_pgnos[free_pgnos.size() - 2];
  const uint32_t deep_branch_pgno = free_pgnos.back();

  auto stamp_page_header = [&](uint8_t *p, uint32_t pgno, uint16_t flags, uint16_t numkeys, uint16_t upper) {
    write_u64_le(p, committed_txnid);
    write_u16_le(p + 8, 0 /* dupfix_ksize, set by the dupfix writer below */);
    write_u16_le(p + 10, flags);
    write_u16_le(p + 12, uint16_t(numkeys * 2));
    write_u16_le(p + 14, upper);
    write_u32_le(p + 16, pgno);
  };
  auto write_dupfix_leaf = [&](uint32_t pgno, uint8_t fill) {
    const size_t poff = size_t(pgno) * pagesize;
    stamp_page_header(&buf[poff], pgno, P_LEAF | P_DUPFIX, 1, dup_size);
    write_u16_le(&buf[poff + 8], uint16_t(dup_size));
    std::memset(&buf[poff + PAGEHDRSZ], fill, dup_size);
  };
  write_dupfix_leaf(left_leaf_pgno, 0x01);
  write_dupfix_leaf(side_leaf_pgno, 0xFF);

  /* The branch pages: two nodes each, the node array grows from the page's
   * end, so node 0 (the left child, an empty key) sits above node 1 (the
   * separator 0xFF*dup_size pointing to the side leaf). The last branch of
   * the left edge points its right node to the deeper side branch. */
  for (size_t i = 0; i < branch_pgnos.size(); ++i) {
    const uint32_t pgno = branch_pgnos[i];
    const size_t poff = size_t(pgno) * pagesize;
    const uint16_t node1_disp = uint16_t(pagesize - PAGEHDRSZ - 8 /* node 0 */ - (8 + dup_size));
    const size_t node1_off = poff + PAGEHDRSZ + node1_disp;
    const size_t node0_off = poff + pagesize - 8;
    stamp_page_header(&buf[poff], pgno, P_BRANCH, 2, node1_disp);
    write_u16_le(&buf[poff + PAGEHDRSZ], uint16_t(node0_off - PAGEHDRSZ - poff));
    write_u16_le(&buf[poff + PAGEHDRSZ + 2], node1_disp);
    write_u32_le(&buf[node0_off], (i + 1 < branch_pgnos.size()) ? branch_pgnos[i + 1] : left_leaf_pgno);
    std::memset(&buf[node0_off + 4], 0, 4 /* flags, extra, ksize: an empty key */);
    const uint32_t right_child = (i + 1 < branch_pgnos.size()) ? side_leaf_pgno : deep_branch_pgno;
    write_u32_le(&buf[node1_off], right_child);
    std::memset(&buf[node1_off + 4], 0, 2 /* flags, extra */);
    write_u16_le(&buf[node1_off + 6], uint16_t(dup_size));
    std::memset(&buf[node1_off + 8], 0xFF, dup_size);
  }
  /* The deeper side branch: one level below the leftmost leaf, both nodes
   * point to the side leaf. */
  {
    const size_t poff = size_t(deep_branch_pgno) * pagesize;
    const uint16_t node1_disp = uint16_t(pagesize - PAGEHDRSZ - 8 - (8 + dup_size));
    const size_t node1_off = poff + PAGEHDRSZ + node1_disp;
    const size_t node0_off = poff + pagesize - 8;
    stamp_page_header(&buf[poff], deep_branch_pgno, P_BRANCH, 2, node1_disp);
    write_u16_le(&buf[poff + PAGEHDRSZ], uint16_t(node0_off - PAGEHDRSZ - poff));
    write_u16_le(&buf[poff + PAGEHDRSZ + 2], node1_disp);
    write_u32_le(&buf[node0_off], side_leaf_pgno);
    std::memset(&buf[node0_off + 4], 0, 4 /* flags, extra, ksize: an empty key */);
    write_u32_le(&buf[node1_off], side_leaf_pgno);
    std::memset(&buf[node1_off + 4], 0, 2 /* flags, extra */);
    write_u16_le(&buf[node1_off + 6], uint16_t(dup_size));
    std::memset(&buf[node1_off + 8], 0xFF, dup_size);
  }

  /* Patch the nested tree header in the node payload: root := the chain's top,
   * height := the tree's height (the leftmost leaf's top plus two), items :=
   * 1 (the CURRENT leg of the following put takes its in-place shortcut only
   * for a single-item nested tree). The offsets are from the header's start:
   * root at +8, height at +2, items at +32 of tree_t. */
  write_u32_le(&buf[header_off], branch_pgnos.front());
  write_u16_le(&buf[header_off - 8 + 2], uint16_t(leftmost_leaf_top + 2));
  write_u64_le(&buf[header_off - 8 + 32], 1 /* items */);

  f.seekp(0, std::ios::beg);
  f.write(reinterpret_cast<const char *>(buf.data()), std::streamsize(buf.size()));
  f.close();
  return true;
}

/* Spoil the GC record's slot-count field (the first pgno of the record's
 * payload), so the copy's gc_check_rowdata() answers "trimmed GC-record" and
 * fires its MDBX_CORRUPTED exit. The field lives inside the record's payload
 * (page_check does not look at the contents), so the page stays
 * layout-consistent. */
static bool corrupt_gc_record(const char *testdb) {
  std::fstream f(testdb, std::ios::in | std::ios::out | std::ios::binary);
  if (!f.is_open())
    return false;
  f.seekg(0, std::ios::end);
  const std::streamoff end = f.tellg();
  if (end <= 0)
    return false;
  f.seekg(0, std::ios::beg);
  std::vector<uint8_t> buf(size_t(end), 0);
  f.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()));
  if (f.gcount() != std::streamsize(buf.size()))
    return false;

  /* The GC tree's leaf: a plain leaf page whose first node carries an
   * 8-byte transaction-id key (the fillers' keys are 4 bytes and the key
   * under test is one byte with an N_TREE node, so a ks of 8 is unique). */
  size_t gc_slots_off = 0;
  for (size_t poff = 3 * pagesize; poff + pagesize <= buf.size() && !gc_slots_off; poff += pagesize) {
    if ((read_u16_le(&buf[poff + 10]) & (P_LEAF | P_DUPFIX)) != P_LEAF)
      continue;
    const size_t nkeys = size_t(read_u16_le(&buf[poff + 12]) >> 1);
    if (nkeys < 1)
      continue;
    const size_t node0_off = poff + PAGEHDRSZ + read_u16_le(&buf[poff + PAGEHDRSZ]);
    if (read_u16_le(&buf[node0_off + 6]) != 8 /* ks */)
      continue;
    const size_t slots_off = node0_off + 8 /* node header */ + 8 /* the txnid key */;
    const uint32_t slots = read_u32_le(&buf[slots_off]);
    if (slots == 0 || slots > 0x10000)
      continue;
    gc_slots_off = slots_off;
    break;
  }
  if (!gc_slots_off)
    return false;
  write_u32_le(&buf[gc_slots_off], read_u32_le(&buf[gc_slots_off]) + 0x10000 /* far beyond the record */);

  f.seekp(0, std::ios::beg);
  f.write(reinterpret_cast<const char *>(buf.data()), std::streamsize(buf.size()));
  f.close();
  return true;
}

/* The crafted files are shared by the three legs: they are built once for the
 * test suite and removed once after all legs ran, for each leg opens its own
 * environment on its file and a per-TEST env_files_guard would delete the
 * other legs' inputs. The function-local static guard in SetUpTestSuite()
 * removes the leftovers of an earlier crashed run on construction (before any
 * environment is created) and deletes the files in its destructor at the
 * process exit, when every leg's environments are long closed. */
class cursor_full_txn_error_gh0870 : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    static const env_files_guard guard({kTestDb, kCopyDb, kGcDb, kGcCopyDb});
    EXPECT_TRUE(create_base_db(kTestDb, false));
    EXPECT_TRUE(craft_deep_subtree(kTestDb, unsigned(mdbx_tst_cursor_stack_size()) - 3));
    EXPECT_TRUE(create_base_db(kGcDb, true));
    EXPECT_TRUE(corrupt_gc_record(kGcDb));
  }
  static constexpr const char *kTestDb = "issue870.mdbx";
  static constexpr const char *kCopyDb = "issue870-copy.mdbx";
  static constexpr const char *kGcDb = "issue870-gc.mdbx";
  static constexpr const char *kGcCopyDb = "issue870-gc-copy.mdbx";
};

TEST_F(cursor_full_txn_error_gh0870, put_current_after_inplace_change_marks_transaction) {
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(
      kTestDb,
      mdbx::create_parameters().set_geometry(mdbx::env::geometry{}.set_pagesize(pagesize)).set_file_mode_bits(0644),
      mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_write();
  mdbx::map_handle map = txn.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);
  mdbx::cursor_managed cursor = txn.open_cursor(map);

  uint8_t dupbuf[dup_size];
  char keybuf[] = "K";
  MDBX_val key = {keybuf, 1};
  std::memset(dupbuf, 0x01, sizeof dupbuf);
  MDBX_val data = {dupbuf, dup_size};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(cursor, &key, &data, MDBX_GET_BOTH))
      << "the crafted chain must be traversable down to the leftmost dup";
  ASSERT_EQ(dup_size, data.iov_len);
  ASSERT_EQ(0x01, reinterpret_cast<const uint8_t *>(data.iov_base)[0])
      << "the search must land on the crafted leftmost dup, not on the side leaf";

  std::memset(dupbuf, 0x02, sizeof dupbuf);
  data = {dupbuf, dup_size};
  const int put_rc = mdbx_cursor_put(cursor, &key, &data, MDBX_CURRENT);
  EXPECT_EQ(MDBX_CURSOR_FULL, put_rc) << "the stack-limit exit of the leftmost-path enroot must fire";

  /* The change was applied already (the dupfix overwrite and the leftmost-path
   * propagation), so the transaction must be marked broken. */
  const unsigned txn_flags = unsigned(mdbx_txn_flags(txn));
  EXPECT_NE(0u, txn_flags & MDBX_TXN_ERROR)
      << "a MDBX_CURSOR_FULL returned after the put's own change must mark the transaction";
  if (!(txn_flags & MDBX_TXN_ERROR)) {
    /* the red leg of the unfixed code: the walk leg is a separate TEST_F and
     * reports on its own */
    return;
  }

  /* A broken transaction refuses its follow-ups and its commit. */
  std::memset(dupbuf, 0x03, sizeof dupbuf);
  data = {dupbuf, dup_size};
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_cursor_put(cursor, &key, &data, MDBX_CURRENT));
  EXPECT_EQ(MDBX_RESULT_TRUE, mdbx_txn_commit(txn)) << "the commit must refuse the marked transaction";

  /* The failed put must leave the data unchanged. */
  mdbx::txn_managed ro_txn = env.start_read();
  mdbx::map_handle ro_map = ro_txn.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);
  mdbx::cursor_managed ro_cursor = ro_txn.open_cursor(ro_map);
  std::memset(dupbuf, 0x01, sizeof dupbuf);
  data = {dupbuf, dup_size};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_cursor_get(ro_cursor, &key, &data, MDBX_GET_BOTH));
  ASSERT_EQ(dup_size, data.iov_len);
  EXPECT_EQ(0x01, reinterpret_cast<const uint8_t *>(data.iov_base)[0])
      << "the failed put must not leave its overwritten value behind";
  size_t dups = 0;
  EXPECT_EQ(MDBX_SUCCESS, mdbx_cursor_count(ro_cursor, &dups));
  EXPECT_EQ(size_t(1), dups);
}

TEST_F(cursor_full_txn_error_gh0870, copy_walk_marks_callers_read_only_transaction) {
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kTestDb, mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_read();
  mdbx::map_handle map = txn.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);

  /* mdbx_txn_copy2pathname() with MDBX_CP_COMPACT runs the same
   * compacting_walk() as mdbx_txn_copy2fd() does, on this very read-only
   * transaction (no MDBX_CP_DISPOSE_TXN): the walk's descent to the deeper
   * side branch's first leaf goes past its deepened left edge and must
   * return MDBX_CURSOR_FULL with the caller's transaction marked broken. */
  const int copy_rc = mdbx_tst_rc_of([&] { txn.copy(kCopyDb, true); });
  EXPECT_EQ(MDBX_CURSOR_FULL, copy_rc) << "the compaction walk's stack-limit exit must fire";
  const unsigned copy_txn_flags = unsigned(mdbx_txn_flags(txn));
  EXPECT_NE(0u, copy_txn_flags & MDBX_TXN_ERROR) << "the walk's MDBX_CURSOR_FULL must mark the caller's transaction";
  if (!(copy_txn_flags & MDBX_TXN_ERROR)) {
    /* the red leg of the unfixed code */
    return;
  }
  uint8_t dupbuf[dup_size];
  char keybuf[] = "K";
  MDBX_val key = {keybuf, 1};
  std::memset(dupbuf, 0x01, sizeof dupbuf);
  MDBX_val data = {dupbuf, dup_size};
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_get(txn, map, &key, &data));

  /* The declared reuse path of a read-only transaction: reset, then renew,
   * gives a fresh snapshot and answers by the data again - the mark did not
   * leak into the renewed transaction's reads. */
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_reset(txn));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_renew(txn));
  EXPECT_EQ(MDBX_SUCCESS, mdbx_get(txn, map, &key, &data));
  ASSERT_EQ(dup_size, data.iov_len);
  EXPECT_EQ(0x01, reinterpret_cast<const uint8_t *>(data.iov_base)[0])
      << "the renewed transaction must read the unchanged data";
}

TEST_F(cursor_full_txn_error_gh0870, copy_gc_record_corrupted_marks_callers_read_only_transaction) {
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env(kGcDb, mdbx::operate_parameters().lazy_weak_tail());
  mdbx::txn_managed txn = env.start_read();
  mdbx::map_handle map = txn.open_map(nullptr, mdbx::key_mode::usual, mdbx::value_mode::multi_samelength);

  /* The copy validates every GC record by gc_check_rowdata(): the crafted
   * slot-count of the GC record (far beyond the record's length) makes it
   * answer "trimmed GC-record" and fire the copy's MDBX_CORRUPTED exit on
   * this very read-only transaction (no MDBX_CP_DISPOSE_TXN) - the
   * transaction must be marked broken. */
  const int copy_rc = mdbx_tst_rc_of([&] { txn.copy(kGcCopyDb, true); });
  EXPECT_EQ(MDBX_CORRUPTED, copy_rc) << "the GC record validation must fire";
  const unsigned copy_txn_flags = unsigned(mdbx_txn_flags(txn));
  EXPECT_NE(0u, copy_txn_flags & MDBX_TXN_ERROR) << "the copy's MDBX_CORRUPTED must mark the caller's transaction";
  if (!(copy_txn_flags & MDBX_TXN_ERROR)) {
    /* the red leg of the unfixed code */
    return;
  }
  uint8_t dupbuf[dup_size];
  char keybuf[] = "K";
  MDBX_val key = {keybuf, 1};
  std::memset(dupbuf, 0x01, sizeof dupbuf);
  MDBX_val data = {dupbuf, dup_size};
  EXPECT_EQ(MDBX_BAD_TXN, mdbx_get(txn, map, &key, &data));
}

} // namespace
