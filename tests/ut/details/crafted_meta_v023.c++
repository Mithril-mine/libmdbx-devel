/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/* Regression for the defect geometry-from-db-32bit-wrap of the verification campaign
 * (https://github.com/Mithril-mine/libmdbx-devel/issues/485):
 * the geometry-from-db byte values (page-count x pagesize) were formed in
 * size_t and wrap modulo 2^32 on 32-bit hosts, because meta_validate()
 * bounds the page counts only by MAX_PAGENO. A crafted meta whose grow_pv
 * carries the historical quantized 65792 pages (0x8101) at a 65536-byte
 * page size carries the byte value 4.01GB: on a 32-bit host the unfixed
 * geometry-from-db arithmetic silently wrapped it to non-zero garbage (a
 * 16MB growth step) and opened such a database, the fixed code refuses it
 * cleanly with MDBX_INCOMPATIBLE (issue https://github.com/Mithril-mine/libmdbx-devel/issues/636).
 *
 * The test runs only where the defect is expressible: on a 32-bit host
 * (a runtime sizeof gate, no preprocessor cut). The android armeabi-v7a and
 * win32 MSVC CI cells are 32-bit and exercise it; on 64-bit hosts it skips.
 * The crafted meta page is built through the testing API's layout accessors
 * (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 5): the field crafting and the on-disk-format
 * knowledge stay inside the testing API.
 *
 * The crafted meta is written to the winner slot only, with the txnid
 * bumped so the slot wins the troika latch (writing the same meta to all
 * three slots would clash the troika). */

#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "mdbx.h++"
#include <gtest/gtest.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The constant word-size conditional of the 32-bit gate below trips the
 * MSVC C4127 under /W4 /WX - suppressed inside the library by
 * src/preface.h, and mirrored here for this standalone unit. */
#if defined(_MSC_VER)
#pragma warning(disable : 4127)
#endif /* _MSC_VER */

/*-----------------------------------------------------------------------------*/

namespace {

constexpr const char kDbPath[] = "crafted-v023.mdbx";

/* The union grants the 8-byte alignment (a plain static uint8_t array may
 * sit at any byte address), which the unaligned u64 field access requires. */
union align8_u {
  uint64_t force_align;
  uint8_t bytes[MDBX_MAX_PAGESIZE];
};
align8_u baseline_buf, work_buf;
uint8_t *const baseline = baseline_buf.bytes;
uint8_t *const work = work_buf.bytes;

} /* namespace */

TEST(crafted_meta_v023, geometry_from_db_32bit_wrap) {
  env_files_guard guard({kDbPath});
  if (sizeof(size_t) > 4) {
    GTEST_SKIP() << "SKIPPED on a " << sizeof(void *) * 8 << "-bit host (the wrap needs a 32-bit size_t)";
    return;
  }
  MDBX_TST_TIMEOUT_SKIP();

  /* a real database at the 65536-byte page size, with an explicit generous
   * geometry (the platform defaults at this page size are tight) */
  {
    mdbx::env_managed env(kDbPath,
                          mdbx::env_managed::create_parameters()
                              .set_geometry(mdbx::geometry(0, 32 * 1024 * 1024, 512 * 1024 * 1024, 0, 0, 65536))
                              .set_file_mode_bits(0644),
                          mdbx::operate_parameters().write_file_io().lazy_weak_tail(), false);
    mdbx::txn_managed txn = env.start_write();
    MDBX_dbi dbi;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi));
    MDBX_val key = {(void *)"k", 1}, value = {(void *)"v", 1};
    ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &value, (MDBX_put_flags_t)0));
    ASSERT_NO_THROW(txn.commit());
  }

  /* snapshot a valid meta page (the corpus pattern) */
  unsigned baseline_pgno = MDBX_TST_NUM_METAS;
  size_t ps = 0;
  bool found = false;
  {
    mdbx::env_managed env(kDbPath,
                          mdbx::env_managed::create_parameters()
                              .set_geometry(mdbx::geometry(0, 32 * 1024 * 1024, 512 * 1024 * 1024, 0, 0, 65536))
                              .set_file_mode_bits(0444),
                          mdbx::operate_parameters().readonly(), false);
    ps = mdbx_tst_env_pagesize(env.handle());
    for (unsigned n = 0; n < MDBX_TST_NUM_METAS && !found; ++n) {
      if (mdbx_tst_env_read_page(env.handle(), n, baseline, ps) != MDBX_SUCCESS)
        break;
      if (mdbx_tst_meta_validate(env.handle(), baseline, n, nullptr) == MDBX_SUCCESS) {
        found = true;
        baseline_pgno = n;
      }
    }
  }
  ASSERT_TRUE(found) << "no valid meta page in the fresh database";

  /* craft the winner meta slot only (writing the same meta to all three
   * slots would clash the troika): small in-range lower/now/upper/
   * first_unallocated plus the over-range grow_pv; the txnid is bumped so
   * the crafted slot wins the latch; re-signed so the checksum branch
   * passes and the geometry conversion decides the verdict */
  memcpy(work, baseline, ps);
  mdbx_tst_page_set_pgno(work, baseline_pgno);
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_LOWER, 3);
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_UPPER, 1000); /* x pagesize fits the 32-bit intptr_t */
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_NOW, 4);
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_FIRST_UNALLOCATED, 4);
  /* the grow step just above the 32-bit byte envelope: the next pv-encoded
   * value above 65536 pages (the pv quantization at the exponent zero goes
   * in 256-page increments, so 65536 + 256 = 65792 pages x 65536 bytes =
   * 4.01GB). Taken through the live encoder - pages2pv(65792) is the same
   * 0x8101 the pre-rework test hard-coded, so an encoding drift is
   * impossible; note pv2pages(0x8101) is 65792 pages, not 65536. */
  const uint16_t crafted_grow_pv = mdbx_tst_pages2pv(65792);
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_GROW_PV, crafted_grow_pv);
  mdbx_tst_meta_geo_set(work, MDBX_TST_META_GEO_SHRINK_PV, 0);
  const uint64_t next_txnid = mdbx_tst_meta_field_get(work, MDBX_TST_META_TXNID_A) + 1;
  mdbx_tst_meta_field_set(work, MDBX_TST_META_TXNID_A, next_txnid);
  mdbx_tst_meta_field_set(work, MDBX_TST_META_TXNID_B, next_txnid);
  mdbx_tst_meta_sign_as_steady(work);

  /* the file I/O at the slot's offset: meta slot n lives at n x pagesize */
  {
    FILE *f = fopen(kDbPath, "r+b");
    ASSERT_NE(nullptr, f);
    fseek(f, (long)baseline_pgno * (long)ps, SEEK_SET);
    ASSERT_EQ(ps, fwrite(work, 1, ps, f));
    fclose(f);
  }

  /* the reopen must refuse the database cleanly: the 4.01GB grow step is
   * over the 32-bit address-space envelope, and the fixed geometry-from-db
   * formation reports it with MDBX_INCOMPATIBLE (the same way an EINVAL
   * from mdbx_env_set_geometry() is reported for the other geometry
   * incompatibilities). The pre-fix expectation of a successful open with
   * a non-zero (wrapped-to-garbage) step was exactly the masking this
   * regression exposes (issue https://github.com/Mithril-mine/libmdbx-devel/issues/636). */
  {
    /* the crafted meta's geometry is not the geometry the unit's own create
     * call preconfigures, so this read-write open stays on the C calls on a
     * raw handle: the C++ create-constructor always preconfigures a geometry
     * and a read-write open applies it when it differs from the database's
     * own, while this open must see the crafted geometry alone */
    MDBX_env *probe = nullptr;
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&probe));
    int rc = mdbx_env_open(probe, kDbPath, MDBX_NOSUBDIR, 0644);
    mdbx_env_close(probe);
    if (rc == MDBX_SUCCESS) {
      FAIL() << "the 4.01GB grow step silently wrapped and the database opened";
      return;
    }
    EXPECT_EQ(MDBX_INCOMPATIBLE, rc) << "the over-envelope geometry must be refused cleanly, not with some other error";
  }
}
