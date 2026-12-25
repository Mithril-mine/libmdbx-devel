/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> All Rights Reserved.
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

/* The gtest harness of the publication-gh0361 unit; the seqlock publication
 * pattern through the library's emulated atomic helpers lives in
 * publication-gh0361.c, which stays C because src/atomics-ops.h provides
 * them in C only (see the header comment there). This harness owns the
 * verdict: see tests/AGENTS.md, "Converting a legacy unit to the gtest
 * family". */

#include <gtest/gtest.h>

#include <stdint.h>

extern "C" int publication_gh0361_run(const char **what, uint64_t *seq, uint64_t *got, uint64_t *want);

TEST(publication_gh0361, all) {
  const char *what = nullptr;
  uint64_t seq = 0, got = 0, want = 0;
  const int rc = publication_gh0361_run(&what, &seq, &got, &want);
  ASSERT_NE(2, rc) << "pthread_create() failed";
  ASSERT_EQ(0, rc) << "torn publication of " << (what ? what : "?") << " at seq " << seq << ": got " << got << ", want "
                   << want;
}
