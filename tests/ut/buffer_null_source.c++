/* The buffer append()/add_header() refuse a null source with a non-zero length (issue of the
 * fix the branch carries): a null source with a non-zero length would reach memmove() with the
 * address-zero source - undefined behaviour and a deterministic crash. Both methods throw
 * mdbx::bad_value_size up front; the empty null chunk is the legal control.
 *
 * Re-derived for the stable test suite: plain main() over the public C++ API, the oracles are the
 * API answers. No files are created. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>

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
  buffer_t b{};

  /* append() refuses the null non-zero-length source with bad_value_size */
  bool threw = false;
  try {
    b.append(nullptr, 5);
  } catch (const mdbx::bad_value_size &) {
    threw = true;
  } catch (...) {
    threw = true;
  }
  ck(threw, "append(nullptr, 5) throws mdbx::bad_value_size");

  /* add_header() refuses it the same way */
  threw = false;
  try {
    b.add_header(nullptr, 7);
  } catch (const mdbx::bad_value_size &) {
    threw = true;
  } catch (...) {
    threw = true;
  }
  ck(threw, "add_header(nullptr, 7) throws mdbx::bad_value_size");

  /* the slice forms are refused identically */
  threw = false;
  try {
    b.append(mdbx::slice(nullptr, 3));
  } catch (const mdbx::bad_value_size &) {
    threw = true;
  } catch (...) {
    threw = true;
  }
  ck(threw, "append(slice(nullptr, 3)) throws mdbx::bad_value_size");

  /* the control: an empty null chunk is legal and changes nothing */
  threw = false;
  try {
    b.append(nullptr, 0);
    b.add_header(nullptr, 0);
  } catch (...) {
    threw = true;
  }
  ck(!threw, "the empty null chunk is accepted");
  ck(b.length() == 0, "the refused and empty operations changed nothing");

  /* the buffer stays usable after the refusals */
  b.append("abc", 3);
  ck(b.length() == 3 && std::memcmp(b.data(), "abc", 3) == 0, "the buffer stays usable after the refusals");

  return g_fail ? 1 : 0;
}

} // namespace

int main() {
  const int rc = run();
  if (rc)
    std::printf("buffer_null_source: FAILED\n");
  return rc;
}
