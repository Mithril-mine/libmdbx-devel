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

#include "../../support/env-guard.h++"
#include "../../support/meta-alias-skip.h++"
#include "../../support/timeout-skip.h++"

#include <cstdint>
#include <string>

// The read-write meta alias for https://github.com/Mithril-mine/libmdbx/issues/380
// reserves address ranges beyond the view itself: the pre-held slot (an anonymous PROT_NONE
// reservation on POSIX), the guarded spans' flanks, the slot's own span. Every one of them must
// be released when the environment closes - a slot left reserved when a below-hint candidate
// wins sat as an orphan reservation for the process lifetime and, on Linux, right above the main
// mapping. The alias exists only under the MDBX_META_RW_ALIAS build option (off by default), so
// the unit self-skips without it.
//
// This unit pins the no-orphans contract on Linux: the process's /proc/self/maps is scanned
// before and after each open/commit/close cycle, and the anonymous PROT_NONE reservations' count
// must return to its before-value, while the database-named mappings must be gone entirely
// (zero after the close). The small-file (zero-geometry) cycle exercises the CLAMPED alias
// view inside the granularity-rounded slot span (on POSIX the below-hint candidates win there,
// so the pre-held-slot placement leg is diagnosed by the Windows alias units, printed but not
// asserted there - a stated gap of this unit's POSIX legs).
// The guarded-shape build (the one registry cell carrying MDBX_META_RW_GUARD=ON, which
// carries the alias option as well) runs the same code against the guarded spans.
//
// The count is a sound oracle only where the anonymous PROT_NONE lines of the process are the
// application's own: the AddressSanitizer runtime splits its own PROT_NONE regions (the
// size-class regions of its allocator, gigabytes each) as it commits memory, and the count moves
// with no reservation of this feature involved. The unit self-skips there; the registry carries
// the option in two cells, and the check itself stays Linux-only: the option-carrying Linux cell
// (the push-quick avoid-msync one, built without a sanitizer) runs the oracle, while in the
// option-carrying Windows cell (win-cxx-v143-win2022-arm64-debug-std17) the unit registers and
// explicitly skips - the Windows alias coverage belongs to the other alias units there.
#if defined(__linux__) &&                                                                                              \
    !(defined(__SANITIZE_ADDRESS__) || (defined(__has_feature) && __has_feature(address_sanitizer)))
#define ALIAS_ORPHAN_RESERVATIONS_CHECK 1
#else
#define ALIAS_ORPHAN_RESERVATIONS_CHECK 0
#endif

#if ALIAS_ORPHAN_RESERVATIONS_CHECK

#include <fstream>

namespace {
constexpr const char *kDbPath = "alias_orphan_reservations.mdbx";

struct maps_snapshot {
  int anon_prot_none = 0;
  int db_named = 0;
};

maps_snapshot scan_maps(const char *db_path) {
  std::ifstream maps("/proc/self/maps");
  std::string line;
  const std::string marker = db_path;
  maps_snapshot snap;
  while (std::getline(maps, line)) {
    if (line.find("---p") != std::string::npos && line.find("00:00") != std::string::npos)
      snap.anon_prot_none++;
    if (line.find(marker) != std::string::npos)
      snap.db_named++;
  }
  return snap;
}

void run_cycle(const char *path, bool zero_geometry) {
  remove(path);
  /* the managed classes own the env/txn on every exit path (tests/AGENTS.md, "Hygiene and
   * handles"): an ASSERT_* failure unwinds through their destructors and closes/cleans up */
  mdbx::env_managed env(
      path,
      mdbx::env_managed::create_parameters()
          .set_geometry(zero_geometry ? mdbx::geometry(0, 0, 0, 0, 0, 0) : mdbx::geometry(-1, -1, -1, -1, -1, -1))
          .set_file_mode_bits(0644),
      mdbx::operate_parameters().write_file_io(), false);
  MDBX_txn *txn = nullptr;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn));
  MDBX_dbi dbi = 0;
  ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn, nullptr, MDBX_DB_DEFAULTS, &dbi));
  const uint64_t key = 1;
  const uint64_t value = 2;
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(&key)), sizeof(key)};
  MDBX_val v = {const_cast<void *>(static_cast<const void *>(&value)), sizeof(value)};
  ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT));
  ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_commit(txn));
}

} /* namespace */
#endif /* ALIAS_ORPHAN_RESERVATIONS_CHECK */

TEST(alias_orphan_reservations, close_releases_all_alias_reservations) {
  MDBX_TST_TIMEOUT_SKIP();
  MDBX_TST_META_ALIAS_OPTION_SKIP();
#if ALIAS_ORPHAN_RESERVATIONS_CHECK
  const env_files_guard guard({kDbPath});

  const maps_snapshot before = scan_maps(kDbPath);

  run_cycle(kDbPath, /* zero_geometry */ true);
  {
    const maps_snapshot after = scan_maps(kDbPath);
    EXPECT_EQ(before.anon_prot_none, after.anon_prot_none)
        << "the small-file cycle leaked an anonymous reservation (the pre-held slot or a guard flank)";
    EXPECT_EQ(0, after.db_named) << "the small-file cycle leaked a database mapping";
  }

  run_cycle(kDbPath, /* zero_geometry */ false);
  {
    const maps_snapshot after = scan_maps(kDbPath);
    EXPECT_EQ(before.anon_prot_none, after.anon_prot_none)
        << "the default-geometry cycle leaked an anonymous reservation";
    EXPECT_EQ(0, after.db_named) << "the default-geometry cycle leaked a database mapping";
  }
#else
  GTEST_SKIP() << "the orphan check reads /proc/self/maps and needs the anonymous PROT_NONE mappings of the "
                  "process to be the application's own: neither holds outside Linux nor under AddressSanitizer";
#endif /* ALIAS_ORPHAN_RESERVATIONS_CHECK */
}
