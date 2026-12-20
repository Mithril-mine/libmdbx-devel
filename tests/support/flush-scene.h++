/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// \file Shared helpers of the flush-scenario issue units: the env/put-commit
/// primitives, the scenario geometry and the probe-bus readers.

#pragma once

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <string>

/* Shared helpers of the flush-scenario issue units (gh0847, gh1015): the
 * one-shot open of the unnamed table, the put-commit, the small two-leg
 * scenario geometry and the probe-bus readers. Extracted from the verbatim
 * duplicates of the two units. */
namespace flush_scene {

/* Opens the unnamed table through a one-shot write transaction; the
 * bool-returning form for the helpers - it reports the failure and returns
 * false, and the caller's assertion propagates it. A throwing commit
 * propagates to the TEST by itself. */
inline bool open_main_dbi(mdbx::env_managed &env, MDBX_dbi &dbi) {
  mdbx::txn_managed txn = env.start_write();
  const int rc = mdbx_dbi_open(txn.handle(), nullptr, MDBX_DB_DEFAULTS, &dbi);
  if (rc != MDBX_SUCCESS) {
    EXPECT_EQ(MDBX_SUCCESS, rc) << "mdbx_dbi_open";
    return false;
  }
  EXPECT_NO_THROW(txn.commit());
  return true;
}

/* The one put-commit through the C API codes; the caller owns the key, the
 * value is copied into the call. */
inline bool commit_put(mdbx::env_managed &env, MDBX_dbi dbi, const char *key, const std::string &value) {
  MDBX_txn *txn = nullptr;
  if (mdbx_txn_begin(env.handle(), nullptr, MDBX_TXN_READWRITE, &txn) != MDBX_SUCCESS)
    return false;
  MDBX_val k = {const_cast<char *>(key), std::strlen(key)}, v = {const_cast<char *>(value.data()), value.size()};
  if (mdbx_put(txn, dbi, &k, &v, MDBX_UPSERT) != MDBX_SUCCESS) {
    mdbx_txn_abort(txn);
    return false;
  }
  return mdbx_txn_commit(txn) == MDBX_SUCCESS;
}

/* The small two-leg geometry of the flush scenarios: a fresh file starts at
 * the lower bound, so a commit whose data exceed it carries the flush_size
 * bit, small ones do not. */
inline mdbx::geometry scenario_geometry() { return mdbx::geometry(64 << 10, -1, 32 << 20, 4 << 10, 4 << 10, -1); }

/* ------------------------------------------------------------------------ */
/* The probe-bus readers: the query op reply format (src/logging_and_debug.c)
 * is `site <name> <kind> <armed> <seen> <hits> <suppressed> <value> <file>:<line>`,
 * so a site carries its fire count and the last collected value; 0 for a
 * site that has not fired yet (the query answers `ok` even for a name with
 * no registry record), negative when the operation itself fails. */

inline bool ctl(const char *request) {
  char reply[256];
  return mdbx_tst_probe_ctl(request, reply, sizeof reply) == 0;
}

inline bool ready() {
  char reply[256];
  return mdbx_tst_probes_active() == 1 && mdbx_tst_probe_ctl("sync", reply, sizeof reply) == 0;
}

struct probe_state {
  long seen = 0;
  long value = 0;
};

inline probe_state query(const char *tag) {
  char request[128], reply[1024];
  std::snprintf(request, sizeof request, "query %s", tag);
  probe_state st;
  if (mdbx_tst_probe_ctl(request, reply, sizeof reply) != 0) {
    ADD_FAILURE() << "probe_ctl query failed for " << tag;
    st.seen = -1;
    return st;
  }
  const char *const site = std::strstr(reply, "site ");
  if (!site)
    return st /* ok without a record: the site has not fired yet */;
  unsigned seen = 0;
  long long value = 0;
  if (std::sscanf(site, "site %*s %*u %*u %u %*u %*u %lld", &seen, &value) != 2) {
    ADD_FAILURE() << "probe_ctl query reply unparsable: " << reply;
    st.seen = -1;
    return st;
  }
  st.seen = (long)seen;
  st.value = (long)value;
  return st;
}

inline bool reset(const char *tag) { return ctl((std::string("reset ") + tag).c_str()); }

/* The fault-rule arm/disarm over the same request channel: `code` is the
 * raw injected value (e.g. EIO(5)); `none` disarms. */
inline bool arm_fault(const char *tag, long code) {
  return ctl((std::string("fault ") + tag + " " + std::to_string(code)).c_str());
}
inline bool disarm_fault(const char *tag) { return ctl((std::string("fault ") + tag + " none").c_str()); }

} // namespace flush_scene
