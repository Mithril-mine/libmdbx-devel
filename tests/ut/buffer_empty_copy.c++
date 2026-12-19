/* A copy of an empty or null buffer is a freestanding empty buffer, not a reference into the
 * source's storage (issue gh-990); the deliberately invalid marker keeps flowing by reference.
 *
 * Re-derived for the stable test suite: plain main() over the public C++ API, the oracles are the
 * API answers. No files are created. */
#include "mdbx.h++"
#include <cstdio>

using buffer_t = mdbx::buffer<mdbx::legacy_allocator, mdbx::default_capacity_policy>;

namespace {

unsigned g_fail = 0;

void ck(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++g_fail;
  }
}

int run() {
  /* the copy of an empty source is a freestanding empty buffer */
  buffer_t empty{mdbx::slice(nullptr, size_t(0))};
  ck(empty.empty(), "the empty source is empty");
  buffer_t copy{empty};
  ck(copy.is_freestanding(), "the copy of an empty buffer is freestanding");
  ck(copy.empty(), "the copy of an empty buffer is empty");

  /* the copy of a null (nullptr with zero bytes) source is freestanding too */
  buffer_t nullsrc{mdbx::slice(nullptr, size_t(0))};
  buffer_t ncopy{nullsrc};
  ck(ncopy.is_freestanding(), "the copy of a null buffer is freestanding");
  ck(ncopy.empty(), "the copy of a null buffer is empty");

  /* the copies are independent of the source's storage: an append to the copy changes nothing of
   * the source and vice versa */
  copy.append("abc", 3);
  ck(copy.length() == 3 && empty.length() == 0, "the append to the copy leaves the source empty");

  /* the control: the deliberately invalid marker keeps flowing by reference */
  buffer_t invalid{mdbx::slice::invalid()};
  buffer_t icopy{invalid};
  ck(!icopy.is_freestanding(), "the invalid marker keeps flowing by reference");

  /* the assignment follows the same rule */
  buffer_t assigned;
  assigned = nullsrc;
  ck(assigned.is_freestanding() && assigned.empty(), "the assignment of a null buffer is freestanding");

  return g_fail ? 1 : 0;
}

} // namespace

int main() {
  const int rc = run();
  if (rc)
    std::printf("buffer_empty_copy: FAILED\n");
  return rc;
}
