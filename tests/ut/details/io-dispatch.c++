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
///
/// The I/O dispatch's stage-1 units (docs/engineering/io-dispatch.md, the
/// flush-policy option): the resolution table and the capability probes,
/// both exercised through the live linked library functions via the testing
/// API (no local copies - tests/AGENTS.md, "no simulacra").
///
/// - The FlushSelect suite drives the pure `select(policy, snapshot)` over
///   the whole matrix: the five policy positions against the snapshots of
///   the resolution order (RAM-backed, flush-provably-no-op, distrusted
///   transport, battery, UPS, unknown). The expectations are the approved
///   first-match order; the honest-red proof of this suite is the link
///   failure on the dispatch-less tree (no mdbx_tst_io_flush_select there).
/// - The IoProbe suite runs the real stage-1 probe set: a database on tmpfs
///   is RAM-backed and auto resolves it to the flush-less outcome; a plain
///   disk-backed path never resolves below the mode's flush stream without
///   a confident snapshot; the probe set is repeatable. The statfs legs are
///   Linux-shaped (the tmpfs story of the other platforms is the design's
///   known gap), the Windows cells carry none - named here per the
///   coverage-honesty rules.

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "../support/env-guard.h++"

#if defined(__linux__) || defined(__gnu_linux__)
#include <sys/statfs.h>
#endif /* Linux: the tmpfs magics below are the Linux UAPI */

/* The tmpfs/ramfs magics of the kernel's UAPI (include/uapi/linux/magic.h),
 * spelled here for the toolchains whose headers lack them. */
#ifndef IO_TST_TMPFS_MAGIC
#define IO_TST_TMPFS_MAGIC 0x01021994U
#endif
#ifndef IO_TST_RAMFS_MAGIC
#define IO_TST_RAMFS_MAGIC 0x858458f6U
#endif

namespace {

/* A snapshot builder: the fields left at their defaults read as the
 * tristate/flag values given here - the tests spell the interesting ones
 * and keep the rest unknown, which is the conservative default. */
MDBX_tst_io_caps_t caps(uint8_t volatile_cache = MDBX_TST_IO_UNKNOWN, uint8_t flush_effective = MDBX_TST_IO_UNKNOWN,
                        uint8_t ram_backed = 0, uint8_t on_battery = 0, uint8_t ups = 0, uint8_t distrust = 0,
                        uint8_t media_rotational = 0, uint8_t probed = 0) {
  MDBX_tst_io_caps_t c;
  c.volatile_cache = volatile_cache;
  c.flush_effective = flush_effective;
  c.ram_backed = ram_backed;
  c.on_battery = on_battery;
  c.ups = ups;
  c.distrust = distrust;
  c.media_rotational = media_rotational;
  c.probed = probed;
  return c;
}

bool fs_is_tmpfs(const char *path) {
#if defined(__linux__) || defined(__gnu_linux__)
  struct statfs sfs;
  if (statfs(path, &sfs) != 0)
    return false;
  const uint64_t ftype = (uint64_t)sfs.f_type;
  return ftype == IO_TST_TMPFS_MAGIC || ftype == IO_TST_RAMFS_MAGIC;
#else
  /* the magic numbers are the Linux UAPI: the other POSIX flavours (macOS
     and FreeBSD included) have no in-shape tmpfs answer here and skip - the
     file's header names the coverage shape */
  (void)path;
  return false;
#endif /* Linux */
}

} /* namespace */

/* The resolution table: five positions x the snapshots of the resolution
 * order. The explicit positions are honoured verbatim regardless of the
 * snapshot; auto resolves by the first-match order. The RESOLUTION is the
 * option's reporting: the stage-1 flush elision at the dispatch points
 * serves the RAM-backed rule alone (the owner's scope decision) - the
 * rule-2 outcome is reported here and its elision lands with the per-write
 * durability grades in a later stage. */
TEST(FlushSelect, TableDriven) {
  const struct {
    const char *caption;
    MDBX_tst_io_caps_t snapshot;
    int expected;
  } cases[] = {
      /* rule 1: the RAM-backed target */
      {"auto/ram", caps(MDBX_TST_IO_YES, MDBX_TST_IO_YES, 1), MDBX_TST_IO_RESOLVED_NEVER},
      /* rule 2: the flush provably a no-op, the transport trusted */
      {"auto/flush-noop", caps(MDBX_TST_IO_NO, MDBX_TST_IO_NO), MDBX_TST_IO_RESOLVED_NEVER},
      /* rule 2 blocked by the transport distrust */
      {"auto/flush-noop-distrusted", caps(MDBX_TST_IO_NO, MDBX_TST_IO_NO, 0, 0, 0, 1), MDBX_TST_IO_RESOLVED_AS_MODE},
      /* rule 3: on battery */
      {"auto/battery", caps(MDBX_TST_IO_YES, MDBX_TST_IO_YES, 0, 1), MDBX_TST_IO_RESOLVED_MAYBE},
      /* an UPS is not AC: the battery rule stays off */
      {"auto/battery-ups", caps(MDBX_TST_IO_YES, MDBX_TST_IO_YES, 0, 1, 1), MDBX_TST_IO_RESOLVED_AS_MODE},
      /* rule 4: every unknown answer - today's behaviour */
      {"auto/unknown", caps(), MDBX_TST_IO_RESOLVED_AS_MODE},
      /* the cache answers unknown: no rule fires */
      {"auto/cache-unknown", caps(MDBX_TST_IO_UNKNOWN, MDBX_TST_IO_UNKNOWN), MDBX_TST_IO_RESOLVED_AS_MODE},
      /* the power answer unknown: no rule fires */
      {"auto/power-unknown", caps(MDBX_TST_IO_YES, MDBX_TST_IO_YES, 0, 0, 0, 0, 0, 1), MDBX_TST_IO_RESOLVED_AS_MODE},
  };
  for (const auto &cs : cases)
    EXPECT_EQ(cs.expected, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_AUTO, &cs.snapshot)) << cs.caption;

  /* the explicit positions: honoured verbatim, the snapshot ignored */
  const MDBX_tst_io_caps_t any = caps(MDBX_TST_IO_YES, MDBX_TST_IO_YES, 1, 1, 1, 1, 1, 1);
  EXPECT_EQ(MDBX_TST_IO_RESOLVED_NEVER, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_DEFINITELY_NO, &any));
  EXPECT_EQ(MDBX_TST_IO_RESOLVED_AS_MODE, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_DEFINITELY_YES, &any));
  EXPECT_EQ(MDBX_TST_IO_RESOLVED_AS_MODE, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_PROBABLY_NO, &any));
  EXPECT_EQ(MDBX_TST_IO_RESOLVED_AS_MODE, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_PROBABLY_YES, &any));

  /* the null snapshot is refused, not dereferenced */
  EXPECT_EQ(MDBX_EINVAL, mdbx_tst_io_flush_select(MDBX_TST_IO_POLICY_AUTO, nullptr));
}

/* The stage-1 probes run for real: the same path probed twice yields the
 * same snapshot (the probes are repeatable - the option's change refreshes
 * the snapshot and the selection synchronously). */
TEST(IoProbe, Repeatable) {
  const env_files_guard guard({"io-dispatch-probe.db"});
  mdbx::env_managed env("io-dispatch-probe.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  MDBX_tst_io_caps_t first = {}, second = {};
  uint8_t resolved_first = 0, resolved_second = 0;
  ASSERT_EQ(MDBX_SUCCESS,
            mdbx_tst_io_probe_path("io-dispatch-probe.db", MDBX_TST_IO_POLICY_AUTO, &first, &resolved_first));
  ASSERT_EQ(MDBX_SUCCESS,
            mdbx_tst_io_probe_path("io-dispatch-probe.db", MDBX_TST_IO_POLICY_AUTO, &second, &resolved_second));
  EXPECT_EQ(0, memcmp(&first, &second, sizeof(first)));
  EXPECT_EQ(resolved_first, resolved_second);
}

/* The tmpfs leg of the resolution: a database on tmpfs is RAM-backed, and
 * the auto policy resolves it to the flush-less outcome. Skips where the
 * host offers no tmpfs (coverage honesty: the condition is named; the
 * Windows story - no in-box tmpfs, the DRIVE_RAMDISK leg - has no carrier
 * in this suite by design, see the file's header). */
TEST(IoProbe, TmpfsIsRamBacked) {
  if (!fs_is_tmpfs("/dev/shm"))
    GTEST_SKIP() << "no tmpfs available (/dev/shm is not a tmpfs mount)";
  const env_files_guard guard({"/dev/shm/io-dispatch-tmpfs.db"});
  mdbx::env_managed env("/dev/shm/io-dispatch-tmpfs.db",
                        mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  MDBX_tst_io_caps_t snapshot = {};
  uint8_t resolved = 0;
  ASSERT_EQ(MDBX_SUCCESS,
            mdbx_tst_io_probe_path("/dev/shm/io-dispatch-tmpfs.db", MDBX_TST_IO_POLICY_AUTO, &snapshot, &resolved));
  EXPECT_EQ(1, snapshot.ram_backed);
  EXPECT_EQ(MDBX_TST_IO_RESOLVED_NEVER, resolved);
}

/* The disk leg: on a plain disk-backed path without a confident snapshot
 * the auto policy never resolves below the mode's flush stream - the
 * resolved NEVER may come only from the RAM-backed or the trusted
 * flush-no-op answers. Skips on a tmpfs build tree (the leg above covers
 * that shape; the AGENTS.md rule keeps the test trees disk-backed anyway). */
TEST(IoProbe, DiskStaysAsMode) {
  if (fs_is_tmpfs("."))
    GTEST_SKIP() << "the build tree itself is a tmpfs, see the TmpfsIsRamBacked leg";
  const env_files_guard guard({"io-dispatch-disk.db"});
  mdbx::env_managed env("io-dispatch-disk.db", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().write_file_io(), false);
  MDBX_tst_io_caps_t snapshot = {};
  uint8_t resolved = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_tst_io_probe_path("io-dispatch-disk.db", MDBX_TST_IO_POLICY_AUTO, &snapshot, &resolved));
  /* the resolved NEVER must trace to a confident answer, never to a guess */
  EXPECT_TRUE(resolved != MDBX_TST_IO_RESOLVED_NEVER || snapshot.ram_backed ||
              (snapshot.flush_effective == MDBX_TST_IO_NO && !snapshot.distrust))
      << "resolved " << resolved << ", ram " << snapshot.ram_backed << ", flush " << snapshot.flush_effective
      << ", distrust " << snapshot.distrust;
}
