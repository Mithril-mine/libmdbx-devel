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
/// record. A zero code arms the site without injecting: its fires count as
/// hits, the site's own answer stands. A refused request fails the test.
inline void arm_fault(const char *site, int code) {
  char reply[512];
  const std::string request = "fault " + std::string(site) + " " + std::to_string(code);
  EXPECT_EQ(0, mdbx_probe_ctl(request.c_str(), reply, sizeof reply)) << request << ": " << reply;
}

/// \brief How many times the site fired with the bus holding its record: the
///   hits of its record. A FAULT site armed with a non-zero code counts a hit
///   per injection; one armed with zero - or after a `none` command, which only
///   zeroes the code - keeps counting its fires without injecting. The hits
///   prove the site was reached, the injection itself is proven by the
///   injected answer. The counters stay readable after faults_guard. A refused
///   query, a reply without the site's line and a line that does not parse
///   fail the test and answer 0: the bus answered ok without recording the
///   site - the failure must stand here, at the cause, not as the caller's
///   hits comparison.
inline size_t site_hits(const char *site) {
  char reply[512];
  const std::string request = "query " + std::string(site);
  if (mdbx_probe_ctl(request.c_str(), reply, sizeof reply) != 0) {
    ADD_FAILURE() << request << ": " << reply;
    return 0;
  }
  /* The reply is "ok" and then a "site <name> <kind> <armed> <seen> <hits> ..."
   * line per matching record; the query matches by the exact name, so the
   * first line is the site's own. Every caller reads the hits after the site
   * has been armed or has run, so its record - and the line - must be there:
   * their absence is the bus having answered ok without the site's record,
   * failed below at the cause. */
  const char *const line = strstr(reply, "site ");
  unsigned kind, armed;
  size_t seen, hits;
  if (!line || sscanf(line, "site %*s %u %u %zu %zu", &kind, &armed, &seen, &hits) != 4) {
    ADD_FAILURE() << request << ": the reply has no parsable site's line: " << reply;
    return 0;
  }
  return hits;
}

/// \brief The site's last collected value: the per-hit value the COLLECT
/// site fired with (the probe-bus stores the last one). The dispatch units
/// read the sequence stamps through it to prove the requests' order. A
/// refused query or an unparsable line fails the test and answers 0.
inline size_t site_value(const char *site) {
  char reply[512];
  const std::string request = "query " + std::string(site);
  if (mdbx_probe_ctl(request.c_str(), reply, sizeof reply) != 0) {
    ADD_FAILURE() << request << ": " << reply;
    return 0;
  }
  const char *const line = strstr(reply, "site ");
  unsigned kind, armed;
  size_t seen, hits, suppressed, value;
  if (!line || sscanf(line, "site %*s %u %u %zu %zu %zu %zu", &kind, &armed, &seen, &hits, &suppressed, &value) != 6) {
    ADD_FAILURE() << request << ": the reply has no parsable site's line: " << reply;
    return 0;
  }
  return value;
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

} // namespace mdbx_tst
#endif /* MDBX_PROBES */
