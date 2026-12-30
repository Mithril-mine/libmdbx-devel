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

/* The dump/load tool-output text helpers shared by the issue units that
 * drive mdbx_dump/mdbx_load through their text format: the reader of a
 * tool's text output and the bytevalue form of a record's bytes. */

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

namespace dump_text {

/* The text of a tool's output file: the tool opens it by
 * `freopen(outname, "w", stdout)` - the text mode translates LF to CRLF
 * on Windows (the "LF, or CRLF on Windows" leg of
 * dump-truncation-gh0070) - so the LF-shaped matches of the callers strip
 * the CR bytes first. */
inline std::string read(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
  return text;
}

/* A record's bytes in the dump's bytevalue form: two lowercase hex digits
 * per byte, without the line's leading space. */
inline std::string bytevalue_hex(const void *bytes, size_t size) {
  static const char digits[] = "0123456789abcdef";
  const unsigned char *p = static_cast<const unsigned char *>(bytes);
  std::string hex;
  hex.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    hex.push_back(digits[(p[i] >> 4) & 15]);
    hex.push_back(digits[p[i] & 15]);
  }
  return hex;
}

} // namespace dump_text
