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
/// Minimal probe-bus control accessor for C++ unit-tests (coverage-pilot,
/// B68-P3). Declares only the exported mdbx_probe_ctl() entry point; the full
/// control protocol (arm/disarm/fault/alloc-fault/query) is textual - and the
/// one guard a unit arming a FAULT site needs: an armed site that outlives its
/// TEST() would fire in the next unit of the merged binary.
/// Guarded by MDBX_PROBES so non-probe builds stay untouched.

#pragma once

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(MDBX_PROBES)
extern "C" int mdbx_probe_ctl(const char *request, char *reply, size_t reply_size);

namespace mdbx_tst {

/// \brief Makes the FAULT site return `code` at its every following hit, until
/// it is disarmed; the site may not have run yet, the request creates its
/// record. A refused request fails the test.
inline void arm_fault(const char *site, int code) {
  char reply[512];
  const std::string request = "fault " + std::string(site) + " " + std::to_string(code);
  EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
}

/// \brief Disarms the FAULT sites when the scope ends, a failed assertion
/// included. The sites are disarmed, not reset: their seen and hits counters
/// stay readable.
struct faults_guard {
  const std::vector<std::string> sites;
  explicit faults_guard(std::initializer_list<const char *> site_names) : sites(site_names.begin(), site_names.end()) {}
  template <size_t N> explicit faults_guard(const char *const (&site_names)[N]) : sites(site_names, site_names + N) {}
  faults_guard(const faults_guard &) = delete;
  ~faults_guard() {
    char reply[64];
    for (const std::string &site : sites) {
      const std::string request = "fault " + site + " none";
      EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
    }
  }
};

/// \brief Zeroes the site's seen/hits counters: the residue of an earlier
/// unit of the same process must not leak into this one's hits assertion.
/// A failed request fails the test.
inline void reset_counters(const char *site) {
  char reply[64];
  const std::string request = "reset " + std::string(site);
  EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
}

/// \brief The number of the site's hits - its evaluations while an armed rule
/// (a fault code, or an armed rule with no code) was in force; the suppressed
/// evaluations of a disarmed site do not count. The request queries the exact
/// tag; a site that has never run reports 0. A failed request fails the test
/// and reports 0.
inline size_t probe_hits(const char *site) {
  char reply[512];
  const std::string request = "query " + std::string(site);
  EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
  const char *line = strstr(reply, "\nsite ");
  if (!line)
    return 0 /* the site has not run (or its record is gone) */;
  /* The query reply's line is "site <name> <kind> <armed> <seen> <hits>
   * <suppressed> <value> <file>:<line>": the hits are its fifth field. */
  size_t hits = 0;
  if (sscanf(line + 1, "site %*s %*u %*u %*u %zu", &hits) != 1)
    ADD_FAILURE() << request << ": unparseable reply: " << reply;
  return hits;
}

} // namespace mdbx_tst
#endif /* MDBX_PROBES */
