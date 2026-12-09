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

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <new>          /* for std::bad_alloc */
#include <stdexcept>    /* for std::invalid_argument */
#include <system_error> /* for std::system_error */

/* The bool-returning form of the same idiom for HELPER functions: reports
 * the failure with the operation context (ADD_FAILURE works in a helper,
 * an ASSERT would only leave it) and returns false - the caller decides
 * how to unwind. */
inline bool mdbx_tst_expect_ok(int rc, const char *op) {
  if (rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE)
    return true;
  ADD_FAILURE() << op << ": " << rc << ": " << mdbx_strerror(rc);
  return false;
}

/* The code of a call that reports through exceptions: the code of the
 * thrown error, MDBX_SUCCESS when nothing was thrown. The C++ layer maps
 * MDBX_ENOMEM to std::bad_alloc, MDBX_EINVAL to std::invalid_argument and
 * the errno-range failures to std::system_error. */
template <typename Op> int mdbx_tst_rc_of(Op &&op) {
  try {
    op();
    return MDBX_SUCCESS;
  } catch (const mdbx::exception &err) {
    return err.error().code();
  } catch (const std::invalid_argument &) {
    return MDBX_EINVAL;
  } catch (const std::bad_alloc &) {
    return MDBX_ENOMEM;
  } catch (const std::system_error &err) {
    return err.code().value();
  }
}

/* The gtest form of the former exit()-idiom check(expr, op): expanding
 * into the TEST body makes the assertion abort it (an ASSERT in a helper
 * function would only leave the helper), and a failed mdbx call must not
 * kill the whole merged binary the way exit() did. The success predicate
 * matches the idiom: MDBX_SUCCESS or MDBX_RESULT_TRUE. */
#define MDBX_TST_CHECK(expr, op_name)                                                                                  \
  do {                                                                                                                 \
    int mdbx_tst_rc_ = (expr);                                                                                         \
    ASSERT_TRUE(mdbx_tst_rc_ == MDBX_SUCCESS || mdbx_tst_rc_ == MDBX_RESULT_TRUE)                                      \
        << (op_name) << ": " << mdbx_tst_rc_ << ": " << mdbx_strerror(mdbx_tst_rc_);                                   \
  } while (0)
