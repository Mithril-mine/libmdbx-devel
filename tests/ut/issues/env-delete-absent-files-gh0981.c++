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

#include <cstdio>
#include <string>

// Regression test for https://github.com/Mithril-mine/libmdbx-devel/issues/981
// "src: mdbx_env_delete() - the dxb_absent/lck_absent flags are never set, two
// guards are constant": inside mdbx_env_delete() two locals were declared and
// never assigned, and the two deletion guards keyed on them were always true.
// The issue's fix removes that dead state. The removal is behaviour-preserving
// by construction: the absence of either file is answered at the removal
// itself, where the pathname-absent error is swallowed, so this unit cannot go
// red on the unfixed code - the green run over the base (recorded in the PR
// materials) is the proof that the dead state carried no behaviour, and the
// unit pins that contract against future changes (the suite's litmus: a
// swallowed error turned into a failure, or an absent file left behind, breaks
// it).
//
// The legs are the file-presence matrix of a MDBX_NOSUBDIR environment: both
// files absent ("nothing found"), only the data file absent, only the lock
// file absent, both present - over the deletion modes the neighbours
// (env-delete-orphan-gh0345.c++, env-delete-unused-gh0336.c++) do not carry these absence states for.
// The calls go through the public C++ wrapper mdbx::env::remove(), whose
// answer follows the mdbx.h contract of mdbx_env_delete(): true when something
// was deleted (MDBX_SUCCESS), false when nothing was found
// (MDBX_RESULT_TRUE), an error thrown otherwise.

namespace {

const char *const kDb = "issue0981.mdbx";
const std::string kLck = std::string(kDb) + MDBX_LOCK_SUFFIX;

bool exists(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f)
    fclose(f);
  return f != nullptr;
}

bool dxb_exists() { return exists(kDb); }
bool lck_exists() { return exists(kLck.c_str()); }

void make_db() {
  MDBX_env *env = nullptr;
  ASSERT_EQ(mdbx_env_create(&env), MDBX_SUCCESS);
  ASSERT_NE(env, nullptr);
  ASSERT_EQ(mdbx_env_open(env, kDb, MDBX_NOSUBDIR, 0644), MDBX_SUCCESS);
  ASSERT_EQ(mdbx_env_close(env), MDBX_SUCCESS);
}

/* Removes both files, silently tolerating their absence. */
void remove_both() {
  std::remove(kDb);
  std::remove(kLck.c_str());
}

/* Calls mdbx::env::remove() and maps the throwing wrapper onto a fatal
 * assertion carrying the actual answer: the fatal form stops the TEST before
 * the existence checks below read a state the call did not produce. */
bool must_remove(const char *what, mdbx::env::remove_mode mode, bool expected) {
  bool removed = false;
  EXPECT_NO_THROW(removed = mdbx::env::remove(kDb, mode)) << what;
  EXPECT_EQ(removed, expected) << what;
  return !testing::Test::HasFatalFailure();
}

} // namespace

/* The orphan data file: only the lock file is gone. The delete removes the
 * data file and answers success - a non-zero answer or a surviving file is
 * the defect. env-delete-orphan-gh0345.c++ carries the twin with the roles swapped
 * (the data file gone, the lock file left). */
TEST(env_delete_absent_files_gh0981, just_delete_without_lck) {
  const env_files_guard guard({kDb});
  make_db();
  ASSERT_EQ(std::remove(kLck.c_str()), 0);
  ASSERT_TRUE(dxb_exists());
  ASSERT_FALSE(lck_exists());
  if (must_remove("just_delete with the lock file absent", mdbx::env::just_remove, true)) {
    EXPECT_FALSE(dxb_exists());
    EXPECT_FALSE(lck_exists());
  }
}

/* The same absence under MDBX_ENV_ENSURE_UNUSED: the mode that opens and
 * locks the descriptors before the removal, where the never-set flags of the
 * issue would have been assigned. The absent lock file holds no descriptor:
 * the deletion goes on with the data file alone. */
TEST(env_delete_absent_files_gh0981, ensure_unused_without_lck) {
  const env_files_guard guard({kDb});
  make_db();
  ASSERT_EQ(std::remove(kLck.c_str()), 0);
  ASSERT_TRUE(dxb_exists());
  ASSERT_FALSE(lck_exists());
  if (must_remove("ensure_unused with the lock file absent", mdbx::env::ensure_unused, true)) {
    EXPECT_FALSE(dxb_exists());
    EXPECT_FALSE(lck_exists());
  }
}

/* The orphan lock file under MDBX_ENV_WAIT_FOR_UNUSED: the data file is gone,
 * the wait has nobody to wait for, and the lock file is deleted. The
 * neighbours carry the ENSURE_UNUSED leg of this absence only. */
TEST(env_delete_absent_files_gh0981, wait_for_unused_without_dxb) {
  const env_files_guard guard({kDb});
  make_db();
  ASSERT_EQ(std::remove(kDb), 0);
  ASSERT_FALSE(dxb_exists());
  ASSERT_TRUE(lck_exists());
  if (must_remove("wait_for_unused with the data file absent", mdbx::env::wait_for_unused, true)) {
    EXPECT_FALSE(dxb_exists());
    EXPECT_FALSE(lck_exists());
  }
}

/* Nothing at all: the contract's "No corresponding files or directories were
 * found" answer - MDBX_RESULT_TRUE, which the wrapper maps to false - and no
 * file created as a side effect. The JUST_DELETE twin is
 * env-delete-orphan-gh0345.c++/just_delete_nothing. */
TEST(env_delete_absent_files_gh0981, ensure_unused_nothing) {
  const env_files_guard guard({kDb});
  remove_both();
  ASSERT_FALSE(dxb_exists());
  ASSERT_FALSE(lck_exists());
  if (must_remove("ensure_unused with both files absent", mdbx::env::ensure_unused, false)) {
    EXPECT_FALSE(dxb_exists());
    EXPECT_FALSE(lck_exists());
  }
}

/* The control: both files present, the whole open-lock-delete machinery
 * answers success and leaves nothing. env-delete-orphan-gh0345.c++ carries the
 * JUST_DELETE control; this is the ENSURE_UNUSED one, both files deleted
 * through their descriptors. */
TEST(env_delete_absent_files_gh0981, ensure_unused_both_present) {
  const env_files_guard guard({kDb});
  make_db();
  ASSERT_TRUE(dxb_exists());
  ASSERT_TRUE(lck_exists());
  if (must_remove("ensure_unused with both files present", mdbx::env::ensure_unused, true)) {
    EXPECT_FALSE(dxb_exists());
    EXPECT_FALSE(lck_exists());
  }
}
