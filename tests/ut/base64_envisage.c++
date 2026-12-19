/* The to_base64::envisage_result_length() estimator no longer overflows on huge sources (issue
 * gh-551): the math is done in 64 bits and saturated to SIZE_MAX when the demand does not fit the
 * host word - the formerly wrapped estimate was silently smaller than the plain one, so an
 * undersized allocation was made for the dump. The write_bytes() guard refuses the undersized
 * target, and the null source with a non-zero length is refused by the slice constructor.
 *
 * Re-derived for the stable test suite: plain main() over the public C++ API, the oracles are the
 * API answers. No files are created. */
#include "mdbx.h++"
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

unsigned g_fail = 0;

void ck(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++g_fail;
  }
}

int run() {
  /* the exact small estimate: the base64 expansion of 3000 bytes is 4000 */
  static const char stub = 0;
  mdbx::slice small_probe(&stub, 3000);
  mdbx::to_base64 exact{small_probe};
  ck(exact.envisage_result_length() == 4000, "the small-source base64 estimate is exact");

  /* the maximal-source estimate is exact: the demand is computed in the 64-bit domain, so the
   * formerly 32-bit-wrapped estimate cannot be silently smaller than the plain one (issue
   * gh-551). MDBX_MAXDATASIZE is the largest length the checked slice paths accept */
  const size_t max_len = MDBX_MAXDATASIZE;
  mdbx::slice max_source(&stub, max_len);
  mdbx::to_base64 big{max_source};
  const uint64_t demand = (uint64_t(max_len) + 2) / 3 * 4;
  ck(demand <= SIZE_MAX && big.envisage_result_length() == (size_t)demand,
     "the maximal-source base64 estimate is exact");

  /* the write_bytes() guard refuses the target below the demand, so an undersized allocation
   * fails instead of overflowing */
  std::vector<char> short_target(3999);
  bool refused = false;
  try {
    exact.write_bytes(short_target.data(), short_target.size());
  } catch (...) {
    refused = true;
  }
  ck(refused, "write_bytes() refuses the undersized target");

  /* the null source with a non-zero length is rejected by the slice constructor */
  bool nullptr_refused = false;
  try {
    mdbx::slice broken(nullptr, 3000);
    (void)broken;
  } catch (const mdbx::bad_value_size &) {
    nullptr_refused = true;
  } catch (...) {
    nullptr_refused = true;
  }
  ck(nullptr_refused, "the null source with a non-zero length is refused");

  /* the control: the real-size path still works end-to-end */
  const char payload[] = "abcdef";
  mdbx::slice data(payload, 6);
  mdbx::to_base64 good{data};
  const size_t need = good.envisage_result_length();
  ck(need >= 8, "the control estimate covers the payload");
  bool encoded = false;
  try {
    auto buffer = good.as_buffer();
    encoded = buffer.length() == need;
  } catch (...) {
    encoded = false;
  }
  ck(encoded, "the control path encodes without a throw");

  return g_fail ? 1 : 0;
}

} // namespace

int main() {
  const int rc = run();
  if (rc)
    std::printf("base64_envisage: FAILED\n");
  return rc;
}
