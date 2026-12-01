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
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

/// The sibling-close restore of the process-liveness byte: a sibling env's
/// close drops ALL the process's classic locks on the lck-file (the POSIX
/// per-process rule), so lck_destroy() must restore the live sibling's
/// operational lock and its byte, otherwise the live sibling would read as
/// dead and be stealable/reclaimable. The restore acts only under the
/// classic per-process F_SETLK, which MDBX_DBG_LEGACY_MULTIOPEN forces -
/// and the choice_fcntl() selection is one-shot per process, made at the
/// process' first open. Hence this unit is a standalone binary (its own
/// process), enabling the flag before any open. On the pre-change
/// code the byte belonged to the reader registration: a sibling without a
/// read transaction had registered no reader pid, held no byte at all,
/// and the case below is unrepresentable rather than passing.

#include "../../support/env-guard.h++"
#include "mdbx.h"
#include <gtest/gtest.h>

#include "lck-livepid-probe.h++"

#include <unistd.h>

namespace {

constexpr const char kDb[] = "test-lck-livepid-legacy.db";
constexpr const char kLck[] = "test-lck-livepid-legacy.db-lck";

/// The RAII restore of the process-wide debug flags a test has changed (§4:
/// nothing global leaks past the test, on any exit path).
struct debug_flags_guard {
  const int saved;
  explicit debug_flags_guard(MDBX_debug_flags_t flags)
      : saved(mdbx_setup_debug(MDBX_LOG_DONTCHANGE, flags, MDBX_LOGGER_DONTCHANGE)) {}
  ~debug_flags_guard() {
    if (saved >= 0)
      mdbx_setup_debug((MDBX_log_level_t)(saved >> 16), (MDBX_debug_flags_t)(saved & 0xffff), MDBX_LOGGER_DONTCHANGE);
  }
};

} // namespace

TEST(ut_lck_livepid_legacy, byte_survives_sibling_close) {
  const env_files_guard guard({kDb});
  const debug_flags_guard flags_guard(MDBX_DBG_ASSERT | MDBX_DBG_LEGACY_MULTIOPEN);
  ASSERT_GE(flags_guard.saved, 0) << "mdbx_setup_debug failed";

  MDBX_env *env_a = nullptr;
  env_handle_guard a_guard(&env_a); /* non-const: release() before the own close */
  ASSERT_EQ(mdbx_env_create(&env_a), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_a, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  MDBX_env *env_b = nullptr;
  const env_handle_guard b_guard(&env_b);
  ASSERT_EQ(mdbx_env_create(&env_b), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_open(env_b, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);

  /* Both are open, no read transaction anywhere: the bytes are held by the
   * opens alone, the second hold being an idempotent self-replace under
   * the classic F_SETLK. */

  a_guard.release();
  ASSERT_EQ(mdbx_env_close(env_a), MDBX_SUCCESS);
  env_a = nullptr;

  const pid_t self = getpid();
  const pid_t child = fork();
  ASSERT_GE(child, 0) << "fork() failed";
  if (child == 0) {
    mdbx_env_close(env_b); /* the inherited (atfork-drowned) handle: free it */
    _exit(probe_child(kLck, self));
  }

  EXPECT_EQ(waited_exit_code(child), 0)
      << "the live sibling's byte did not survive the sibling-env close (the restore in lck_destroy())";
}
