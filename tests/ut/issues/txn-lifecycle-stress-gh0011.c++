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

/* transaction-lifecycle stress: multi-level nested write txns with
 * mixed commit/abort at each level, plus RO reset/renew/park/unpark cycles.
 * Non-writemap so nested txns are allowed. */
#include "mdbx.h++"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <gtest/gtest.h>

#include "../../support/engine-log-file.h++"
#include "../../support/env-guard.h++"
#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

namespace {

static MDBX_dbi dbi;
static unsigned r;
#define NEXT() (r = r * 1103515245u + 12345u)

static void wr_ops(mdbx::txn &t, int n, char *vbuf) {
  char kbuf[32];
  for (int i = 0; i < n; ++i) {
    unsigned k = NEXT() % 4000;
    int klen = snprintf(kbuf, sizeof kbuf, "k%08u", k);
    mdbx::slice key(kbuf, klen);
    if ((NEXT() % 4) == 0) {
      t.erase(dbi, key);
    } else {
      size_t vlen = 8 + (NEXT() % 3000);
      mdbx::slice val(vbuf, vlen);
      t.upsert(dbi, key, val);
    }
  }
}

/* recursive nested writer: depth levels, random commit/abort at each */
static void nest(mdbx::txn &parent, int depth, char *vbuf) {
  auto child = parent.start_nested();
  wr_ops(child, 40, vbuf);
  if (depth > 0 && (NEXT() & 1))
    nest(child, depth - 1, vbuf);
  if ((NEXT() % 3) == 0)
    child.abort();
  else
    child.commit();
}

TEST(txn_lifecycle_stress_gh0011, all) {
  const env_files_guard guard({"issue11"});
  MDBX_TST_TIMEOUT_SKIP();
  /* the engine's spill records go to the unit's log file, not to the
   * captured stderr (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`):
   * the name comes from the unit registration - the ctest entry exports
   * MDBX_TST_UNIT_NAME */
  unit_engine_logger engine_record;
  const mdbx::path testdb = "issue11";
  mdbx::env::remove(testdb);
  size_t seed = size_t(std::chrono::high_resolution_clock::now().time_since_epoch().count());
  r = (unsigned)seed * 2654435761u + 1;

  bool ok = true;
  try {
    mdbx::env_managed::create_parameters cp;
    cp.geometry = mdbx::env::geometry(mdbx::env::geometry::minimal_value, mdbx::env::geometry::default_value,
                                      mdbx::env::geometry::default_value, mdbx::env::geometry::default_value,
                                      mdbx::env::geometry::default_value, mdbx::env::geometry::minimal_value);
    mdbx::env_managed::operate_parameters op;
    op.mode = mdbx::env_managed::mode::nested_transactions;
    op.options.no_sticky_threads = true;
    op.reclaiming.lifo = true;
    op.max_maps = 42;
    op.durability = mdbx::env::durability::lazy_weak_tail;
    mdbx::env_managed env(testdb, cp, op);
    env.set_extra_option(mdbx::env::extra_runtime_option::dp_limit, 128 * 3) /* must be >= CURSOR_STACK_SIZE*4 */;

    auto t = env.start_write();
    dbi = t.create_map("d");
    t.commit();

    char vbuf[4096];
    memset(vbuf, 0x3C, sizeof(vbuf));

    /* one long-lived reader we keep reset/renew/park/unpark-ing */
    auto ro = env.start_read();

    const int ROUNDS = 200;
    for (int round = 0; round < ROUNDS; ++round) {
      /* top-level writer, sometimes nested, sometimes aborted */
      t = env.start_write();
      wr_ops(t, 60, vbuf);
      if ((NEXT() & 1))
        nest(t, 2, vbuf); /* up to 3 levels deep */
      if ((NEXT() % 8) == 0)
        t.abort();
      else
        t.commit();

      /* exercise RO lifecycle */
      unsigned a = NEXT() % 5;
      if (a == 0) {
        ro.reset_reading();
        ro.renew_reading();
      } else if (a == 1) {
        ro.park_reading(false);
        ro.unpark_reading(false);
      } else if (a == 2) {
        ro.park_reading(true);
        mdbx::slice k("k00000001");
        [[maybe_unused]] auto v = ro.get(dbi, k, mdbx::slice::invalid());
      } else if (a == 3) {
        ro.renew_reading();
      }
      /* else leave reader as-is to hold an old snapshot (creates GC lag) */
    }

    ro.abort();
    env.close();
  } catch (const std::exception &e) {
    fprintf(stderr, "Exception %s\n", e.what());
    ok = false;
  }

  fprintf(stderr, "%s seed=%zu\n", ok ? "Succeded" : "Failed", seed);

  EXPECT_TRUE(ok);
}

} // namespace
