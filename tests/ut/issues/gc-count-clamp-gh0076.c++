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
#include "tool_runner.h++"
#include <gtest/gtest.h>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* unreachable code */
#endif

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/76
// mdbx_chk reads out of bounds on a crafted GC record whose leading page-count
// word pnl[0] exceeds PAGELIST_LIMIT: chk_handle_gc() reported "wrong idl
// length" but did not clamp the count (the size clamp lived in an else-if), so
// the accounting and the per-entry walk indexed far past the record. The tool
// meant to diagnose damaged files crashed on it. The over-limit count must be
// clamped to what the record can actually hold, so mdbx_chk completes (with a
// non-zero exit) instead of crashing.
// The test crafts a database by patching the first page-count word of a GC
// record to 0xFFFFFFFF, then runs mdbx_chk and expects it to finish normally
// with an error, not to die by a signal.

static uint16_t read_u16_le(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
static uint32_t read_u32_le(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
static void write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
  p[3] = uint8_t(v >> 24);
}

static bool create_gc_db(const std::string &testdb) {
  try {
    mdbx::env::remove(testdb);
  } catch (const mdbx::error &) {
    /* the test database is not required to exist beforehand */
  }

  /* The test crafts a 4096-byte-page file and hardcodes that page size while
   * locating pages, so pin the geometry to 4096-byte pages instead of relying
   * on the (platform-dependent) system page size. */
  mdbx::env_managed env(testdb,
                        mdbx::env_managed::create_parameters()
                            .set_geometry(mdbx::geometry(-1, -1, -1, -1, -1, 4096))
                            .set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(8).write_file_io().lazy_weak_tail(), false);
  MDBX_dbi dbi = 0;
  /* Insert in one write transaction, delete in a separate one, so that the
   * discarded pages are tracked by the GC tree. */
  mdbx::txn_managed txn;
  bool ok = mdbx_tst_rc_of([&] { txn = env.start_write(); }) == MDBX_SUCCESS;
  if (ok)
    ok = mdbx_dbi_open(txn.handle(), "main", MDBX_CREATE, &dbi) == MDBX_SUCCESS;
  for (int i = 0; ok && i < 20000; ++i) {
    char kb[24], vb[24];
    const int kn = snprintf(kb, sizeof kb, "key%08d", i);
    const int vn = snprintf(vb, sizeof vb, "val%08d", i);
    MDBX_val key = {kb, (size_t)kn};
    MDBX_val val = {vb, (size_t)vn};
    ok = mdbx_put(txn.handle(), dbi, &key, &val, MDBX_UPSERT) == MDBX_SUCCESS;
  }
  if (ok)
    ok = mdbx_tst_rc_of([&] { txn.commit(); }) == MDBX_SUCCESS;
  else
    EXPECT_NO_THROW(txn.abort());

  if (ok) {
    ok = mdbx_tst_rc_of([&] { txn = env.start_write(); }) == MDBX_SUCCESS;
    mdbx::cursor_managed mc;
    MDBX_val key = {}, data = {};
    ok = mdbx_tst_rc_of([&] { mc = txn.open_cursor(dbi); }) == MDBX_SUCCESS;
    while (ok && mdbx_cursor_get(mc.handle(), &key, &data, MDBX_NEXT) == MDBX_SUCCESS)
      ok = mdbx_cursor_del(mc.handle(), MDBX_put_flags_t(0)) == MDBX_SUCCESS;
    if (mc)
      mc.close();
    if (ok)
      ok = mdbx_tst_rc_of([&] { txn.commit(); }) == MDBX_SUCCESS;
    else
      EXPECT_NO_THROW(txn.abort());
  }
  EXPECT_NO_THROW(env.close());
  return ok;
}

static bool patch_first_gc_record(std::vector<uint8_t> &buf, size_t pagesize, uint32_t pgno, bool &patched) {
  const size_t off = (size_t)pgno * pagesize;
  if (off + pagesize > buf.size())
    return false;
  const uint16_t flags = read_u16_le(&buf[off + 10]);
  const uint16_t lower = read_u16_le(&buf[off + 12]);
  const size_t nkeys = lower / 2;
  for (size_t i = 0; i < nkeys; ++i) {
    const uint16_t entry = read_u16_le(&buf[off + 20 + 2 * i]);
    const size_t node_off = off + entry + 20; /* node_t starts here */
    if (flags & 0x01 /* P_BRANCH */) {
      const uint32_t child = read_u32_le(&buf[node_off]); /* node->dsize == child_pgno */
      if (!patch_first_gc_record(buf, pagesize, child, patched))
        return false;
      if (patched)
        return true;
    } else if (flags & 0x02 /* P_LEAF */) {
      const uint16_t ksize = read_u16_le(&buf[node_off + 6]);
      const uint32_t dsize = read_u32_le(&buf[node_off]);
      /* A GC record: an 8-byte txnid key and a page list of at least one
       * entry; patch the leading count word to exceed PAGELIST_LIMIT. */
      if (ksize == 8 && dsize >= 16 && node_off + 8 + 8 + sizeof(uint32_t) <= off + pagesize) {
        write_u32_le(&buf[node_off + 8 + 8], 0xFFFFFFFFu); /* pnl[0] = count */
        patched = true;
        return true;
      }
    }
  }
  return true;
}

TEST(gc_count_clamp_gh0076, chk_survives_over_limit_gc_count) {
  const env_files_guard guard({"issue76.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  const std::string testdb = "issue76.mdbx";
  ASSERT_TRUE(create_gc_db(testdb));

  std::fstream f(testdb, std::ios::in | std::ios::out | std::ios::binary);
  ASSERT_TRUE(f.is_open());
  f.seekg(0, std::ios::end);
  const std::streamoff end = f.tellg();
  ASSERT_GT(end, 0);
  f.seekg(0, std::ios::beg);
  std::vector<uint8_t> buf(size_t(end), 0);
  f.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()));
  ASSERT_EQ(f.gcount(), std::streamsize(buf.size()));

  constexpr size_t PAGEHDRSZ = 20;
  /* find the valid meta page: its GC tree must have a real (non-P_INVALID)
   * root; the older/other meta slots may still be empty */
  uint32_t pagesize = 0, gc_root = 0xFFFFFFFFu;
  for (uint32_t pg = 0; pg < 3 && gc_root == 0xFFFFFFFFu; ++pg) {
    const size_t off = (size_t)pg * 4096;
    if (off + 4096 > buf.size())
      break;
    const uint16_t flags = read_u16_le(&buf[off + 10]);
    if (flags != 0x08 /* P_META */)
      continue;
    pagesize = read_u32_le(&buf[off + PAGEHDRSZ + 44]);
    gc_root = read_u32_le(&buf[off + PAGEHDRSZ + 48]); /* meta_t.gc.root */
  }
  ASSERT_EQ(4096u, pagesize);
  ASSERT_NE(gc_root, 0xFFFFFFFFu) << "the GC tree must have a valid root";

  bool patched = false;
  ASSERT_TRUE(patch_first_gc_record(buf, pagesize, gc_root, patched));
  ASSERT_TRUE(patched) << "no GC record found to patch";

  f.seekp(0, std::ios::beg);
  f.write(reinterpret_cast<const char *>(buf.data()), std::streamsize(buf.size()));
  ASSERT_TRUE(f.good());
  f.close();

  /* Run mdbx_chk on the crafted file: it must detect the wrong idl length and
   * exit with a small non-zero status, not die by a signal (crash). */
  const std::string chk_tool = tool_runner::tool_path("mdbx_chk");
  const int rc = tool_runner::run({chk_tool, testdb});
  EXPECT_GT(rc, 0) << "mdbx_chk must report the crafted GC record (rc=" << rc << ")";
  EXPECT_LT(rc, 128) << "mdbx_chk must not crash on the crafted GC record (rc=" << rc << ")";

  mdbx::env::remove(testdb);
}

} // namespace
