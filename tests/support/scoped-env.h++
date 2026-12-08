/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#pragma once

#include "mdbx.h"
#include <gtest/gtest.h>

/* The C-API RAII owner of a test environment: the create/maxdbs/geometry/
 * open sequence that ~115 test units repeat by hand, with the close
 * guaranteed by the destructor. The setup ASSERTions live here (they are
 * legal in these void methods: a failure returns from the method and marks
 * the test failed), so the units lose their hand-rolled teardown while the
 * checks themselves stay in place.
 *
 * Public-header-only: the mode is the plain int the C API takes, and the
 * geometry is the support's own POD translated to the six set_geometry
 * arguments (a pass-through, -1 = leave to the library).
 *
 * The caller-owned-storage rule (tests/AGENTS.md §11, the https://github.com/Mithril-mine/libmdbx/issues/378 lesson)
 * applies: the pathname passed here belongs to the caller, the class
 * neither forms an MDBX_val from a temporary nor retains pointers to
 * caller-held buffers beyond the call. */

namespace mdbx_tst {

struct geometry {
  /* the fields match the C API's own intptr_t parameter width, so the
   * pass-through does not narrow on the 32-bit targets */
  intptr_t size_lower = -1, size_now = -1, size_upper = -1, growth_step = -1, shrink_threshold = -1;
  int pagesize = -1;
};

class scoped_env {
  MDBX_env *env_ = nullptr;
  scoped_env(const scoped_env &) = delete;
  scoped_env &operator=(const scoped_env &) = delete;

public:
  scoped_env() = default;
  ~scoped_env() {
    if (env_)
      mdbx_env_close(env_);
  }

  /* Creates and opens with the caller's flags and file mode; max_dbs and
   * the geometry are optional (0/defaults = not set), applied before the
   * open. The mode_value is the file mode bits (0644 and friends). */
  void create_and_open(const char *pathname, MDBX_env_flags_t flags, mdbx_mode_t mode_value, unsigned max_dbs = 0,
                       const geometry &geo = {}) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_create(&env_));
    if (max_dbs) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_maxdbs(env_, max_dbs));
    }
    /* The guard names every argument the call would set: a growth-only
     * geometry (just the step and/or the threshold, the sizes left to the
     * library) is a meaningful request and must not no-op silently. */
    if (geo.size_lower >= 0 || geo.size_now >= 0 || geo.size_upper >= 0 || geo.growth_step >= 0 ||
        geo.shrink_threshold >= 0 || geo.pagesize > 0) {
      ASSERT_EQ(MDBX_SUCCESS, mdbx_env_set_geometry(env_, geo.size_lower, geo.size_now, geo.size_upper, geo.growth_step,
                                                    geo.shrink_threshold, geo.pagesize));
    }
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_open(env_, pathname, flags, mode_value));
  }

  /* Explicitly closes and disarms the destructor; the returned rc is the
   * caller's to check - the twin of scoped_txn::commit(), for a close that is
   * part of the test's own assertions or must precede the release of another
   * resource. A close of nothing answers an error, as the library's own close
   * of a null handle does. */
  int close() {
    MDBX_env *env = env_;
    env_ = nullptr;
    return mdbx_env_close(env);
  }

  /* Disarms the destructor and leaves the environment open, as release() of
   * the handle guards does: for a path on which the close itself would do
   * harm, as for a holder robbed of its lock. */
  void release() { env_ = nullptr; }

  MDBX_env *get() const { return env_; }
  operator MDBX_env *() const { return env_; }
};

class scoped_txn {
  MDBX_txn *txn_ = nullptr;
  scoped_txn(const scoped_txn &) = delete;
  scoped_txn &operator=(const scoped_txn &) = delete;

public:
  scoped_txn() = default;
  ~scoped_txn() {
    if (txn_)
      mdbx_txn_abort(txn_);
  }

  void begin(MDBX_env *env, MDBX_txn_flags_t flags = MDBX_TXN_READWRITE) {
    ASSERT_EQ(MDBX_SUCCESS, mdbx_txn_begin(env, nullptr, flags, &txn_));
  }

  /* Explicitly commits and disarms the destructor; the returned rc is the
   * caller's to check (a commit failure is usually the scenario itself). */
  int commit() {
    MDBX_txn *txn = txn_;
    txn_ = nullptr;
    return mdbx_txn_commit(txn);
  }
  int abort() {
    MDBX_txn *txn = txn_;
    txn_ = nullptr;
    return mdbx_txn_abort(txn);
  }

  MDBX_txn *get() const { return txn_; }
  operator MDBX_txn *() const { return txn_; }
};

/* The C-API RAII owner of a cursor, for the checking walks a unit opens by
 * hand: the close is guaranteed on every exit path of the helper that owns
 * it, an early ASSERT_* return included - a cursor must be closed explicitly
 * always (mdbx.h, mdbx_cursor_close()). The open is not asserted here, since
 * a constructor cannot host an ASSERT_*: the caller asserts open_rc(), or
 * returns early through is_open(). */
class scoped_cursor {
  MDBX_cursor *cursor_ = nullptr;
  const int open_rc_;
  scoped_cursor(const scoped_cursor &) = delete;
  scoped_cursor &operator=(const scoped_cursor &) = delete;

public:
  scoped_cursor(MDBX_txn *txn, MDBX_dbi dbi) : open_rc_(mdbx_cursor_open(txn, dbi, &cursor_)) {}
  ~scoped_cursor() {
    if (cursor_)
      mdbx_cursor_close(cursor_);
  }

  int open_rc() const { return open_rc_; }
  bool is_open() const { return cursor_ != nullptr; }
  MDBX_cursor *get() const { return cursor_; }
  operator MDBX_cursor *() const { return cursor_; }
};

} // namespace mdbx_tst
