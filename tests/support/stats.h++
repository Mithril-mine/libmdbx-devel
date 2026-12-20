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

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mdbx_tst {

/// \brief The running accumulator over uint64 samples: count, avg, rms, min,
/// max. Header-only, no allocation, no dependencies beyond the standard
/// headers - the shared machinery for the units that print per-scenario cost
/// tables (avg/rms/min/max over per-commit latencies, bytes and counters)
/// instead of each hand-rolling its own bookkeeping (tests/AGENTS.md,
/// "The test machinery: use the ready-made primitives, and grow it").
///
/// The sums are kept in long double: the count of uint64 samples whose
/// square sum overflows long double is far beyond any test's scale, and
/// the arithmetic (the accumulation, the square accumulation and the
/// divisions) never narrows through uint64 - no intermediate loses the
/// integral samples' precision.
class samples {
  uint64_t count_ = 0;
  uint64_t min_ = 0;
  uint64_t max_ = 0;
  long double sum_ = 0.0L;
  long double sum_squares_ = 0.0L;

public:
  /// \brief Adds one sample.
  void add(uint64_t value) {
    if (count_ == 0)
      min_ = max_ = value;
    else {
      if (value < min_)
        min_ = value;
      if (value > max_)
        max_ = value;
    }
    count_ += 1;
    sum_ += static_cast<long double>(value);
    sum_squares_ += static_cast<long double>(value) * static_cast<long double>(value);
  }

  /// \brief How many samples were added.
  size_t count() const { return static_cast<size_t>(count_); }
  /// \brief The smallest sample, 0 for an empty accumulator.
  uint64_t min() const { return min_; }
  /// \brief The largest sample, 0 for an empty accumulator.
  uint64_t max() const { return max_; }
  /// \brief The arithmetic mean, 0 for an empty accumulator.
  double avg() const { return (count_ == 0) ? 0.0 : static_cast<double>(sum_ / count_); }
  /// \brief The root mean square, 0 for an empty accumulator.
  double rms() const { return (count_ == 0) ? 0.0 : static_cast<double>(std::sqrt(sum_squares_ / count_)); }
};

} // namespace mdbx_tst
