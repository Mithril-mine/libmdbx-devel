#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "../../support/check.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

namespace {

void must_put(MDBX_txn *txn, MDBX_dbi dbi, const char *key, const char *value) {
  MDBX_val k = {const_cast<void *>(static_cast<const void *>(key)), strlen(key)};
  MDBX_val v = {const_cast<void *>(static_cast<const void *>(value)), strlen(value)};
  ASSERT_EQ(mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT), MDBX_SUCCESS);
}

/* Returns the hits of the probe site, or SIZE_MAX when unavailable. */
/* Returns how many times the probe site has been evaluated ("seen"), or
 * SIZE_MAX when the probe-bus is unavailable. A site that was never
 * evaluated is absent from the reply, i.e. zero. */
size_t site_seen(const char *site) {
  char request[128];
  std::snprintf(request, sizeof request, "query %s", site);
  char reply[512];
  if (mdbx_probe_ctl(request, reply, sizeof reply) != 0)
    return SIZE_MAX;
  const char *const found = strstr(reply, site);
  if (!found)
    return 0;
  unsigned kind, armed;
  size_t seen, hits;
  return (sscanf(found, "%*s %u %u %zu %zu", &kind, &armed, &seen, &hits) == 4) ? seen : SIZE_MAX;
}

} // namespace

/* Regression for https://github.com/Mithril-mine/libmdbx-devel/issues/448:
 * when a nested transaction's begin fails at its first allocation, the
 * never-started nested's undo used to run the geo-undo branch against a
 * zeroed nested->geo (the parent's geometry was snapshotted after the
 * allocation): a spurious dxb_resize() was issued and, when refused with
 * EPERM (regular for Windows with an active reader), the zeroed geometry
 * was promoted into the parent, corrupting it. Now the snapshot happens
 * before the allocation, so the undo branch is not entered at all — which
 * is asserted via the txn_nested_geo_undo probe site, deterministically on
 * every platform. Requires the probe-bus (MDBX_PROBES=ON build and
 * MDBX_PROBES=1 at run time). */
TEST(nested_begin_geo_undo_gh0448, failed_nested_begin_keeps_parent_geometry) {
  const env_files_guard files({"issue448.mdbx"});
  MDBX_TST_TIMEOUT_SKIP();
  mdbx::env_managed env("issue448.mdbx", mdbx::env_managed::create_parameters().set_file_mode_bits(0644),
                        mdbx::operate_parameters().set_max_maps(4).write_file_io().lazy_weak_tail(), false);

  mdbx::txn_managed parent = env.start_write();
  MDBX_dbi dbi = 0;
  ASSERT_EQ(mdbx_dbi_open(parent.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi), MDBX_SUCCESS);

  MDBX_envinfo info_before;
  std::memset(&info_before, 0, sizeof info_before);
  ASSERT_EQ(mdbx_env_info_ex(env.handle(), nullptr, &info_before, sizeof info_before), MDBX_SUCCESS);

  /* Fail the nested begin exactly at its first allocation, where nothing
   * has been mutated yet */
  char reply[256];
  ASSERT_EQ(0, mdbx_probe_ctl("reset txn_nested_start_enomem", reply, sizeof reply));
  /* the seen-counter of the observed site is cumulative per process: zero
   * it for this scenario's window, or a whole-binary sibling's fires
   * (--gtest_shuffle of the <cluster>-full entries, tests/AGENTS.md
   * "Merged clusters run each unit in its own process") land in the
   * assertion below */
  ASSERT_EQ(0, mdbx_probe_ctl("reset txn_nested_geo_undo", reply, sizeof reply));
  char fault_cmd[128];
  std::snprintf(fault_cmd, sizeof fault_cmd, "fault txn_nested_start_enomem %d", (int)MDBX_ENOMEM);
  ASSERT_EQ(0, mdbx_probe_ctl(fault_cmd, reply, sizeof reply));
  mdbx::txn_managed nested;
  const int begin_rc = mdbx_tst_rc_of([&] { nested = parent.start_nested(); });
  ASSERT_EQ(0, mdbx_probe_ctl("fault txn_nested_start_enomem none", reply, sizeof reply));
  ASSERT_EQ(MDBX_ENOMEM, begin_rc) << "the injected failure must fail the nested begin";

  /* the core assertion: the undo must not consider the never-started
   * nested transaction as having resized anything */
  EXPECT_EQ(size_t(0), site_seen("txn_nested_geo_undo"))
      << "the geo-undo branch must not run for a failed nested begin";

  /* the parent must remain fully usable */
  must_put(parent.handle(), dbi, "after-failure", "value");
  ASSERT_NO_THROW(parent.commit());

  /* the parent's geometry must be intact */
  MDBX_envinfo info_after;
  std::memset(&info_after, 0, sizeof info_after);
  ASSERT_EQ(mdbx_env_info_ex(env.handle(), nullptr, &info_after, sizeof info_after), MDBX_SUCCESS);
  EXPECT_EQ(info_before.mi_geo.upper, info_after.mi_geo.upper);
  EXPECT_EQ(info_before.mi_geo.current, info_after.mi_geo.current);
}
