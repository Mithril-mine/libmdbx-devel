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

/* File-IPC round-trip for the probe-bus (mdbx-probes): the test acts as the
 * external driver, writing requests to <dir>/cmd and reading replies from
 * <dir>/rep, while the library drains them lazily on the next mdbx_probe_ctl()
 * call ("sync" is the deterministic barrier). A GoogleTest unit per
 * tests/AGENTS.md, `@anchor:tests-agents-md-legacy-conversion` (issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/519 stage 6): the IPC directory is created and removed by the
 * test itself (tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`). */

#include "../../support/timeout-skip.h++"
#include "../test-env.h++"

#include "mdbx.h"
#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif /* _WIN32 */

/*-----------------------------------------------------------------------------*/

namespace {
namespace fs = std::filesystem;

constexpr const char kDir[] = "probes-ipc";
constexpr const char kCtl[] = "MDBX_PROBE_CTL";

void set_ctl_env(const char *dir) {
  /* The helper puts the variable into the environment block the engine
   * reads (GetEnvironmentVariableA on Windows), on both platforms. */
  mdbx_tst_setenv(kCtl, dir);
}

} /* namespace */

TEST(probes_ipc, file_round_trip) {
  MDBX_TST_TIMEOUT_SKIP();

  std::error_code ec;
  fs::remove_all(kDir, ec);
  ASSERT_TRUE(fs::create_directories(kDir));
  const std::string dir = fs::absolute(kDir).string();

  /* The driver must set MDBX_PROBE_CTL before any probe fires; the helper
   * delivers it into the environment block the engine reads on both
   * platforms (on Windows the Win32 block behind GetEnvironmentVariableA,
   * not the CRT table). */
  set_ctl_env(dir.c_str());

  char path[1024];
  /* Requests: append two commands, each on its own line. */
  snprintf(path, sizeof(path), "%s/cmd", dir.c_str());
  FILE *cmd = fopen(path, "wb");
  ASSERT_NE(nullptr, cmd);
  fputs("mode count\n", cmd);
  fputs("alloc-fault 0\n", cmd);
  fclose(cmd);

  /* Barrier: the library drains <dir>/cmd on this call and appends replies. */
  char reply[256];
  reply[0] = 0;
  ASSERT_EQ(0, mdbx_tst_probe_ctl("sync", reply, sizeof(reply)));
  EXPECT_NE(strstr(reply, "ok"), nullptr);

  /* The IPC directory is latched into the registry once per process (the
   * mprobe_lazy_init() latch reads MDBX_PROBE_CTL at the registry's first
   * touch). A whole-binary sibling that touched the registry before this
   * unit - any unit of the merged binary running ahead of this one under
   * --gtest_shuffle - latched it without the directory, and the env above
   * cannot re-arm the latch: the run's drain stays inert and the rep file
   * will never appear. The filtered entry (the unit's own process) always
   * latches the directory itself and carries the coverage; here the
   * unavailable instrument degrades to a skip with the reason
   * (tests/AGENTS.md, "Merged clusters run each unit in its own process"). */
  if (!mdbx_tst_probe_ipc_active()) {
    fs::remove_all(kDir, ec);
    GTEST_SKIP() << "the probe registry latched without the IPC directory "
                    "(a sibling unit of the whole-binary run consumed the "
                    "once-per-process latch)";
  }

  /* Wait for the lazy drain to have produced replies. */
  snprintf(path, sizeof(path), "%s/rep", dir.c_str());
  FILE *rep = fopen(path, "rb");
  ASSERT_NE(nullptr, rep);
  char buf[512];
  const size_t n = fread(buf, 1, sizeof(buf) - 1, rep);
  fclose(rep);
  buf[n] = 0;
  EXPECT_NE(strstr(buf, "ok"), nullptr);
  /* Two drained commands -> at least two "ok" lines. */
  size_t oks = 0;
  for (const char *p = buf; (p = strstr(p, "ok\n")) != NULL; p += 3)
    ++oks;
  EXPECT_GE(oks, 2u);

  fs::remove_all(kDir, ec);
}
