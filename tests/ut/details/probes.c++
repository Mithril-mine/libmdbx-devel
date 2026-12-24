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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2025-2026

/* Probe-bus self-test: exercises the mdbx-probes mechanism end-to-end without
 * relying on the engine internals - sites placed in this very test through
 * the MDBX_TST_MPROBE_* fire macros (tests/api.h), driven via the exported
 * mdbx_probe_ctl() control API through the testing API seam. Requires
 * MDBX_PROBES=ON at configure time; the probe machinery itself is activated
 * by setting MDBX_PROBES=1 in the environment before the first probe fires
 * (a GoogleTest unit per tests/AGENTS.md, `@anchor:tests-agents-md-legacy-conversion`, issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 6).
 */

#include "../../support/timeout-skip.h++"
#include "../probe-ctl.h++"
#include "../test-env.h++"

#include "mdbx.h"
#include <gtest/gtest.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*-----------------------------------------------------------------------------*/

namespace {

void do_ctl(const char *request, char *reply, size_t size) { EXPECT_EQ(0, mdbx_tst_probe_ctl(request, reply, size)); }

void do_ctl_reject(const char *request, char *reply, size_t size) {
  EXPECT_NE(0, mdbx_tst_probe_ctl(request, reply, size));
}

void fire_sites(void) {
  MDBX_TST_MPROBE_COLLECT(test_counter, 42);
  MDBX_TST_MPROBE_WATCH(test_event, 7);
  int err = MDBX_SUCCESS;
  MDBX_TST_MPROBE_FAULT(test_fault, err);
}

} /* namespace */

TEST(probes, bus_end_to_end) {
  MDBX_TST_TIMEOUT_SKIP();
  /* Activation is env-driven; the CI cell sets MDBX_PROBES=1. */
  const char *activated = getenv("MDBX_PROBES");
  ASSERT_NE(nullptr, activated) << "the probe-bus requires MDBX_PROBES=1 in the environment";
  ASSERT_EQ('1', activated[0]) << "the probe-bus requires MDBX_PROBES=1 in the environment";

  char reply[1024];

  /* 1. Firing before any control: sites register lazily, counters accumulate. */
  fire_sites();
  fire_sites();

  do_ctl("list", reply, sizeof(reply));
  EXPECT_NE(strstr(reply, "test_counter"), nullptr);
  EXPECT_NE(strstr(reply, "test_event"), nullptr);
  EXPECT_NE(strstr(reply, "test_fault"), nullptr);

  /* 2. query reports seen/hits/suppressed/armed. */
  do_ctl("query test_*", reply, sizeof(reply));
  EXPECT_NE(strstr(reply, "site test_counter"), nullptr);
  EXPECT_NE(strstr(reply, " 2 "), nullptr); /* kind=collect */

  /* 3. reset zeroes counters, then re-fire. */
  do_ctl("reset test_*", reply, sizeof(reply));
  do_ctl("query test_counter", reply, sizeof(reply));
  fire_sites();
  do_ctl("query test_counter", reply, sizeof(reply));
  /* format: site <name> <kind> <armed> <seen> <hits> <suppressed> <value> <file>:<line> */

  /* 4. disarm suppresses assert/fault behavior but keeps observation. */
  do_ctl("disarm test_event", reply, sizeof(reply));
  fire_sites();
  do_ctl("query test_event", reply, sizeof(reply));

  /* 5. fault injection: arm a return-code mutation at the FAULT site. */
  do_ctl("fault test_fault -30798", reply, sizeof(reply));
  int injected = MDBX_SUCCESS;
  {
    MDBX_tst_mprobe_site_t site = {"test_fault", __FILE__, __LINE__, MDBX_TST_MPROBE_KIND_FAULT, 0};
    mdbx_tst_probe_fault(&site, &injected);
  }
  EXPECT_EQ(-30798, injected);

  /* 6. allocation fault: force next N allocations to fail. */
  do_ctl("alloc-fault 1", reply, sizeof(reply));
  {
    void *p = mdbx_tst_mprobe_alloc(64, "test");
    EXPECT_EQ(nullptr, p);
    p = mdbx_tst_mprobe_alloc(64, "test");
    EXPECT_NE(nullptr, p);
    free(p);
  }

  /* 6b. The alloc-fault count is decimal digits only: the parser refuses a
   * leading whitespace, a sign and trailing garbage, where the former CRT
   * strtoull() accepted the whitespace and the sign forms; an overflow
   * saturates to the maximum, so an absurd count still arms and the next
   * allocation fails
   * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/924). */
  do_ctl_reject("alloc-fault  1", reply, sizeof(reply));
  do_ctl_reject("alloc-fault +1", reply, sizeof(reply));
  do_ctl_reject("alloc-fault -1", reply, sizeof(reply));
  do_ctl_reject("alloc-fault 1x", reply, sizeof(reply));
  do_ctl("alloc-fault 18446744073709551616", reply, sizeof(reply));
  EXPECT_EQ(nullptr, mdbx_tst_mprobe_alloc(64, "test"));
  do_ctl("alloc-fault none", reply, sizeof(reply));
  {
    void *p = mdbx_tst_mprobe_alloc(64, "test");
    EXPECT_NE(nullptr, p);
    free(p);
  }

  /* 6c. A count beyond the counter's width on a 32-bit host (2^32) arms as
   * well: the parse saturates to SIZE_MAX instead of narrowing to zero
   * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/924). */
  do_ctl("alloc-fault 4294967296", reply, sizeof(reply));
  EXPECT_EQ(nullptr, mdbx_tst_mprobe_alloc(64, "test"));
  do_ctl("alloc-fault none", reply, sizeof(reply));

  /* 7. mode count: a failing DEV_ASSERT records but does not abort. */
  do_ctl("mode count", reply, sizeof(reply));
  {
    MDBX_tst_mprobe_site_t site = {"test_assert_site", __FILE__, __LINE__, MDBX_TST_MPROBE_KIND_ASSERT, 0};
    mdbx_tst_probe_assert_failed(&site, "deliberate");
  }
  do_ctl("mode panic", reply, sizeof(reply));
  do_ctl("query test_assert_site", reply, sizeof(reply));
  EXPECT_NE(strstr(reply, "site test_assert_site"), nullptr);
}

/* The ctl "arm-once" op
 * (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1134): the
 * single-shot FAULT_ONCE arming of a FAULT site. The leg runs on this test's
 * own tag - the residue of bus_end_to_end (its test_fault rule stays armed)
 * cannot interfere - and the counters read below are this test's own. */
TEST(probes, fault_once_arm_once) {
  MDBX_TST_TIMEOUT_SKIP();
  char reply[1024];
  /* The exit-path guard zeroes the pending code when the test ends or dies
   * on an assertion; the site is left disarmed by its last single-shot
   * injection itself. */
  mdbx_tst::faults_guard once_guard({"test_once_fault"});
  MDBX_tst_mprobe_site_t site = {"test_once_fault", __FILE__, __LINE__, MDBX_TST_MPROBE_KIND_FAULT, 0};
  int injected = MDBX_SUCCESS;

  /* 1. arm-once with a pending code: the fire injects it exactly once and the
   * site auto-disarms - the second fire is observed, but injects nothing. */
  do_ctl("fault test_once_fault 12345", reply, sizeof(reply));
  do_ctl("arm-once test_once_fault", reply, sizeof(reply));
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(12345, injected);
  injected = MDBX_SUCCESS;
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(MDBX_SUCCESS, injected) << "the second fire must not inject: the site auto-disarmed";

  /* The first fire counted as a hit (the injection), the second one - as a
   * suppression of the disarmed site; ARMED stands cleared. */
  do_ctl("query test_once_fault", reply, sizeof(reply));
  {
    unsigned kind = 0, armed = 1;
    size_t seen = 0, hits = 0, suppressed = 0;
    const char *line = strstr(reply, "site test_once_fault");
    ASSERT_NE(nullptr, line) << reply;
    EXPECT_EQ(5, sscanf(line, "site %*s %u %u %zu %zu %zu", &kind, &armed, &seen, &hits, &suppressed));
    EXPECT_EQ(0u, armed);
    EXPECT_EQ(2u, seen);
    EXPECT_EQ(1u, hits);
    EXPECT_EQ(1u, suppressed);
  }

  /* 2. Re-arming with the plain arm: the consumed pending code stays zero, so
   * the armed fire is a plain hit without an injection. */
  do_ctl("arm test_once_fault", reply, sizeof(reply));
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(MDBX_SUCCESS, injected);

  /* A fresh pending code now injects on EVERY fire and the site stays armed:
   * the plain arm has cleared the ONCE bit, so the mode is multi-shot - with
   * the bit inherited, the first injection would have disarmed the site and
   * consumed the code, and this second fire would answer MDBX_SUCCESS. */
  do_ctl("fault test_once_fault 111", reply, sizeof(reply));
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(111, injected);
  injected = MDBX_SUCCESS;
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(111, injected) << "the multi-shot rule repeats the injection: the plain arm cleared the ONCE bit";

  /* 3. Re-arming the single-shot: the cycle repeats deterministically. */
  do_ctl("fault test_once_fault 54321", reply, sizeof(reply));
  do_ctl("arm-once test_once_fault", reply, sizeof(reply));
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(54321, injected);
  injected = MDBX_SUCCESS;
  mdbx_tst_probe_fault(&site, &injected);
  EXPECT_EQ(MDBX_SUCCESS, injected);

  /* The ledger of the seven fires above: seen 2 + 1 + 2 + 2, hits 1 + 1 + 2 + 1
   * (the injections and the plain hit), suppressed 1 + 1 (the auto-disarmed
   * sites' fires); the site stands disarmed after the last injection. */
  do_ctl("query test_once_fault", reply, sizeof(reply));
  {
    unsigned kind = 0, armed = 1;
    size_t seen = 0, hits = 0, suppressed = 0;
    const char *line = strstr(reply, "site test_once_fault");
    ASSERT_NE(nullptr, line) << reply;
    EXPECT_EQ(5, sscanf(line, "site %*s %u %u %zu %zu %zu", &kind, &armed, &seen, &hits, &suppressed));
    EXPECT_EQ(0u, armed);
    EXPECT_EQ(7u, seen);
    EXPECT_EQ(5u, hits);
    EXPECT_EQ(2u, suppressed);
  }
}
