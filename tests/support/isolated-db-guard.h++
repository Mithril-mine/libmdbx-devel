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

/// \file RAII guard that gives the test a per-process instance of a database path, immune
/// to the collisions of concurrent copies.
///
/// Concurrent copies of a test that owns its database exclusively (parallel ctest workers,
/// multi-copy audit runs sharing one working directory) collide on a fixed db path: the
/// copies' constructor-side cleanups race each other's just-created files, and one copy's
/// slots and commit sequence leak into another copy's observations. The guard derives the
/// instance path from the process id ("<base>.<pid>") and claims it with a claim-marker
/// environment opened in the exclusive mode and held for the guard's lifetime, so the claim
/// exists before any instance file does. On construction it sweeps the instances of the same
/// base whose claim markers can be opened exclusively (their owners are gone) and deletes
/// the orphans; markers that cannot be opened mean a live copy and are not touched. The
/// destructor unclaims and deletes the own instance (and the marker) through
/// mdbx_env_delete(), so every exit path of the test leaves nothing behind; an instance
/// orphaned by a hard kill is swept by the next run's constructor. The instance names keep
/// the base as their prefix, so the hygiene scans see them as this unit's leftovers of a
/// predictable shape.
///
/// The holder must close its environment before the destruction (on Windows a mapped file
/// cannot be deleted), as with env_files_guard.
///
/// Include it after "mdbx.h"/"mdbx.h++" in the tests, then construct the guard in place of
/// env_files_guard and open the environment on path():
///
///     isolated_db_guard guard("issue1048.mdbx");
///     mdbx::env_managed env(guard.path(), ...);

#pragma once

/* The Windows-header hygiene is the canonical preamble of env-guard.h++ (the same
 * post-mdbx.h support-header use case): it is included below, before this header's own
 * mdbx.h pull would reach <windows.h> in a NO_PCH build. */
#include "env-guard.h++"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#if defined(_WIN32)
#else
#include <unistd.h>
#endif

namespace mdbx_tst {
#if defined(_WIN32)
/* windows.h is pulled by mdbx.h with the hygiene defines of env-guard.h++ */
inline mdbx_pid_t process_id() { return static_cast<mdbx_pid_t>(GetCurrentProcessId()); }
#else
inline mdbx_pid_t process_id() { return static_cast<mdbx_pid_t>(getpid()); }
#endif
} /* namespace mdbx_tst */

/// \brief A per-process instance of a database path with the claim marker and the orphan
/// sweep (see the file comment).
class isolated_db_guard {
  std::string base, instance, marker;
  MDBX_env *claim = nullptr;

  /* JUST_DELETE: neither the sweep targets nor the own instance are mapped at this point,
   * and the -lck companions are removed along with the databases */
  static void delete_env_files(const std::string &path) { mdbx_env_delete(path.c_str(), MDBX_ENV_JUST_DELETE); }

  /* The exclusive-mode probe of a claim marker: MDBX_SUCCESS = the owner is gone,
   * MDBX_BUSY = a live copy, other codes = decide conservatively (alive). */
  static bool claim_is_free(const std::string &marker_path) {
    MDBX_env *probe = nullptr;
    int rc = mdbx_env_create(&probe);
    if (rc != MDBX_SUCCESS) {
      ADD_FAILURE() << "isolated_db_guard: mdbx_env_create " << mdbx_strerror(rc);
      return false;
    }
    rc = mdbx_env_open(probe, marker_path.c_str(), MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0);
    if (rc == MDBX_SUCCESS) {
      mdbx_env_close(probe);
      return true;
    }
    mdbx_env_close(probe);
    if (rc == MDBX_BUSY)
      return false;
    /* no marker at all: the instance was never claimed or its marker is already swept */
    if (rc == MDBX_ENOFILE)
      return true;
    ADD_FAILURE() << "isolated_db_guard: mdbx_env_open(probe) " << mdbx_strerror(rc);
    return false;
  }

  /* The instances of this base in the working directory: "<base>.<pid>" with an all-digits
   * pid token, excluding our own. The -lck and .claim companions share the prefix. */
  std::vector<std::string> sibling_instances() const {
    std::vector<std::string> found;
    const std::string prefix = base + ".";
    const std::string self_token = std::to_string(mdbx_tst::process_id());
    std::filesystem::path dir = std::filesystem::path(instance).parent_path();
    if (dir.empty())
      dir = ".";
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
      if (ec)
        break;
      const std::string name = it->path().filename().string();
      if (name.length() <= prefix.length() || name.compare(0, prefix.length(), prefix) != 0)
        continue;
      const std::string rest = name.substr(prefix.length());
      const size_t digits = rest.find_first_not_of("0123456789");
      if (digits == 0)
        continue; /* not a pid-named instance of this base */
      const std::string pid_token = (digits == std::string::npos) ? rest : rest.substr(0, digits);
      if (pid_token == self_token)
        continue; /* our own instance */
      const std::string candidate = prefix + pid_token;
      if (std::find(found.begin(), found.end(), candidate) == found.end())
        found.push_back(candidate);
    }
    return found;
  }

public:
  isolated_db_guard(const isolated_db_guard &) = delete;
  isolated_db_guard &operator=(const isolated_db_guard &) = delete;

  explicit isolated_db_guard(const std::string &base_name) : base(base_name) {
    instance = base + "." + std::to_string(mdbx_tst::process_id());
    marker = instance + ".claim";
    /* the claim goes first: the marker exists and is locked before any instance file, so
     * the other copies' sweeps cannot mistake this instance for an orphan */
    int rc = mdbx_env_create(&claim);
    if (rc == MDBX_SUCCESS)
      rc = mdbx_env_open(claim, marker.c_str(), MDBX_NOSUBDIR | MDBX_EXCLUSIVE, 0644);
    if (rc != MDBX_SUCCESS) {
      mdbx_env_close(claim);
      claim = nullptr;
      ADD_FAILURE() << "isolated_db_guard: the claim marker " << marker << " " << mdbx_strerror(rc);
      return;
    }
    for (const auto &orphan : sibling_instances()) {
      const std::string orphan_marker = orphan + ".claim";
      if (!claim_is_free(orphan_marker))
        continue;
      delete_env_files(orphan);
      delete_env_files(orphan_marker);
    }
  }

  ~isolated_db_guard() {
    if (claim)
      mdbx_env_close(claim);
    delete_env_files(instance);
    delete_env_files(marker);
  }

  /// \brief The instance path for this process: open the test's environment on it.
  const std::string &path() const { return instance; }
};
