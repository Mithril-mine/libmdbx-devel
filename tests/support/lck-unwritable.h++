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
/// software or the use or dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

#pragma once

#include "mdbx.h"

#include <sys/stat.h>

#include <string>

/* The portable chmod inductions for the test suite: on Windows the ISO
 * conformant _stat/_chmod names, POSIX stat/chmod elsewhere; the mode is
 * held in an unsigned int (the 07777 bits fit both). */

namespace mdbx_tst {

inline unsigned lck_file_mode(const char *path) {
#if defined(_WIN32)
  struct _stat st;
  if (::_stat(path, &st) != 0)
    return 0;
#else
  struct stat st;
  if (::stat(path, &st) != 0)
    return 0;
#endif
  return st.st_mode & 07777u;
}

inline int lck_set_mode(const char *path, unsigned mode) {
#if defined(_WIN32)
  return ::_chmod(path, (int)mode);
#else
  return ::chmod(path, (int)mode);
#endif
}

/// \brief RAII for the chmod-induction of the lck-less mode (the
/// lck_setup() fallback on the unwritable lock file): makes the lck file
/// unwritable (0444) and restores the saved mode on every exit path. A
/// leaked unwritable lck would poison the subsequent tests and their
/// cleanup (on Windows such a file cannot be deleted at all). Note the
/// files-cleanup itself (env_files_guard via mdbx_env_delete) does not
/// need the file's write permission - unlink() depends on the directory's -
/// the restoration keeps the leftovers harmless anyway. Root bypasses the
/// file permissions: pair the induction with the behavioral engagement
/// check (`mdbx_env_info_ex().mi_numreaders == INT32_MAX` answers only for
/// a lck-less environment) or gate the leg on geteuid(), see
/// tests/AGENTS.md "SourceCraft CI cubes run their steps as root".
class lck_unwritable {
  std::string path;
  unsigned saved = 0;

public:
  explicit lck_unwritable(const std::string &lck_path) : path(lck_path) {
    saved = lck_file_mode(lck_path.c_str());
    if (lck_set_mode(lck_path.c_str(), 0444) != 0)
      saved = 0 /* nothing was induced, nothing to restore */;
  }
  ~lck_unwritable() {
    if (saved)
      lck_set_mode(path.c_str(), saved);
  }
  lck_unwritable(const lck_unwritable &) = delete;
  lck_unwritable &operator=(const lck_unwritable &) = delete;
};

} // namespace mdbx_tst
