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
/// \file RAII owner of a forced answer of a FAULT site of the probe bus.
///
/// The bus is reached through the testing API, so the unit needs no compile
/// definition of its own. It has to be built in (`MDBX_PROBES`) and switched on
/// by the environment of the CTest entry (`MDBX_PROBES=1`): a case asks
/// available() first, and skips with the reason. Include after "mdbx.h" and
/// <gtest/gtest.h>.

#pragma once

#include "mdbx.h"
#include "tst-getenv.h++"

#include <gtest/gtest.h>

#include <string>

namespace mdbx_tst {

/// \brief Forces the code of the site while the scope lasts.
class forced_fault {
  const std::string request_;

public:
  static bool available() { return mdbx_tst_probes_active() && mdbx_tst_getenv("MDBX_PROBES"); }
  forced_fault(const char *const site, const int code) : request_(std::string("fault ").append(site)) {
    char reply[256];
    const std::string arm = std::string(request_).append(" ").append(std::to_string(code));
    EXPECT_EQ(mdbx_tst_probe_ctl(arm.c_str(), reply, sizeof(reply)), 0) << reply;
  }
  forced_fault(const forced_fault &) = delete;
  forced_fault &operator=(const forced_fault &) = delete;
  ~forced_fault() {
    char reply[256];
    const std::string disarm = std::string(request_).append(" none");
    EXPECT_EQ(mdbx_tst_probe_ctl(disarm.c_str(), reply, sizeof(reply)), 0) << reply;
  }
};

} /* namespace mdbx_tst */
