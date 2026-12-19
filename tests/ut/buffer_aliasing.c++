/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.
/// UNAUTHORIZED COPYING, TRANSFERRING OR REPRODUCTION OF THE CONTENTS OF THIS PROJECT,
/// VIA ANY MEDIUM IS STRICTLY PROHIBITED.
///
/// The receipt or possession of the source code and/or any parts thereof does not convey or imply any right to use them
/// for any purpose other than the purpose for which they were provided to you.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not limited to
/// the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the software
/// or the use or other dealings in the software.
///
/* The buffer predicates and the address arithmetic avoid the unrelated-pointers undefined
 * behaviour (issues gh-1009 and gh-1005): appending a chunk aliasing the buffer's own storage is
 * well-defined and exact, a moved inplace buffer relocates its storage without breaking the
 * content, and a container's growth moving the buffers keeps every element intact.
 *
 * Re-derived for the stable test suite: plain main() over the public C++ API, the oracles are the
 * API answers and the content. No files are created. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>
#include <vector>

using buffer_t = mdbx::buffer<mdbx::legacy_allocator, mdbx::default_capacity_policy>;

namespace {

unsigned g_fail = 0;

void ck(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++g_fail;
  }
}

bool content_is(const buffer_t &b, const char *expect, size_t length) {
  return b.length() == length && std::memcmp(b.data(), expect, length) == 0;
}

int run() {
  /* the aliased append: the source range lies inside the destination's own storage, the result is
   * the exact concatenation */
  buffer_t b{mdbx::slice("0123456789", 10)};
  ck(b.is_freestanding(), "the copied buffer is freestanding");
  b.append(mdbx::slice(b.data(), 4));
  ck(content_is(b, "01234567890123", 14), "the aliased append is exact");

  /* the moved inplace buffer relocates its storage and keeps appending correctly */
  buffer_t source{mdbx::slice("abcdefghij", 10)};
  buffer_t moved{std::move(source)};
  moved.append("XY", 2);
  ck(content_is(moved, "abcdefghijXY", 12), "the moved inplace buffer appends correctly");

  /* the copy of an empty or null buffer is a freestanding empty buffer, not a reference to the
   * source (issue gh-990): the append to the copy must not write through to the source */
  buffer_t empty_source{};
  buffer_t empty_copy{empty_source};
  ck(empty_copy.is_freestanding(), "the copy of an empty buffer is freestanding");
  empty_copy.append("added", 5);
  ck(empty_copy.length() == 5, "the copy of an empty buffer appends");
  ck(empty_source.length() == 0, "the append to the copy does not write through to the source");

  buffer_t null_source(mdbx::slice(nullptr, size_t(0)));
  buffer_t null_copy{null_source};
  ck(null_copy.is_freestanding(), "the copy of a null buffer is freestanding");
  null_copy.append("added", 5);
  ck(null_copy.length() == 5, "the copy of a null buffer appends");
  ck(null_source.length() == 0, "the append to the null copy does not write through to the source");

  /* a container's growth moves the buffers: every element keeps its content and stays
   * freestanding (the clone silo's relocation) */
  std::vector<buffer_t> vec;
  for (int i = 0; i < 32; ++i) {
    char text[8];
    std::snprintf(text, sizeof text, "p%02d!", i);
    buffer_t item{mdbx::slice(text, 5)};
    vec.push_back(std::move(item));
  }
  for (int i = 0; i < 32; ++i) {
    char text[8];
    std::snprintf(text, sizeof text, "p%02d!", i);
    char what[64];
    std::snprintf(what, sizeof what, "the element %d keeps its content across the growth", i);
    ck(content_is(vec[i], text, 5), what);
    char what2[64];
    std::snprintf(what2, sizeof what2, "the element %d is freestanding across the growth", i);
    ck(vec[i].is_freestanding(), what2);
  }

  return g_fail ? 1 : 0;
}

} // namespace

int main() {
  const int rc = run();
  if (rc)
    std::printf("buffer_aliasing: FAILED\n");
  return rc;
}
