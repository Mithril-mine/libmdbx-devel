/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but
/// not limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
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
/// instance path from the process id plus a steady-clock stamp ("<base>.<pid>.<stamp>"), so
/// the name is unique among the live and the dead copies alike (a recycled pid reuses
/// neither a dead copy's instance files nor its claim marker), and claims it with a
/// claim-marker environment opened in the exclusive mode and held for the guard's lifetime,
/// so the claim exists before any instance file does. On construction it sweeps the
/// instances of the same base whose claim markers can be opened exclusively (their owners
/// are gone) and deletes the orphans; markers that cannot be opened mean a live copy and
/// are not touched. The sweep also picks up the orphan markers - "<base>.<token>.claim"
/// entries whose instance files may be long gone (a hard kill between the teardown's two
/// deletions, a deletion refused with the files left, a pre-cure crash) - and removes them
/// the same claim-verified way. Every deletion goes through
/// mdbx_env_delete(MDBX_ENV_ENSURE_UNUSED), whose refusal gates take the whole-file locks
/// of the data and the lock file before the removal: a live holder the marker verdict
/// missed answers MDBX_BUSY and the files are left in place - for the holder's own
/// teardown, or for the next constructor sweep - instead of being unlinked under a live
/// environment (the bare unlink of MDBX_ENV_JUST_DELETE was the substrate of the
/// parallel-copies storm, issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117:
/// a swept lck file turns its live copy's region anonymous and lets the next opener of the
/// path seize and re-initialize it - the lock-region wipe the mdbx_reader_list() scan then
/// observes). The destructor deletes the own instance while the claim still holds the
/// marker's exclusive locks, closes the claim, and deletes the marker last: a foreign
/// sweep cannot see the marker free until the claim closes, and by that moment the
/// instance is already gone, so the snapshot-not-barrier verdicts have nothing left to
/// misread. The instance names keep the base as their prefix, so the leftovers of this
/// unit carry a predictable shape.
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

#include <chrono>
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

  /* The deletion with the engine's refusal gates: MDBX_ENV_ENSURE_UNUSED takes the
   * whole-file locks of the lock and the data files before the removal, so a live holder
   * the caller's claim verdict missed (the verdicts are snapshots, not barriers) answers
   * MDBX_BUSY and nothing is unlinked. Returns false when the files were left in place.
   * The sweep phase reports any failure through stderr (a foreign holder is not this
   * test's defect, and the files stay covered by the holder's own teardown or by the next
   * constructor sweep); the teardown of the own files fails the TEST - with the one
   * `busy_is_success` exception of the own marker after the claim closed. */
  static bool delete_env_files(const std::string &path, bool in_teardown, bool busy_is_success = false) {
    const int rc = mdbx_env_delete(path.c_str(), MDBX_ENV_ENSURE_UNUSED);
    if (rc == MDBX_SUCCESS || rc == MDBX_RESULT_TRUE || (busy_is_success && rc == MDBX_BUSY))
      return true;
    if (!in_teardown)
      fprintf(stderr, "isolated_db_guard: `%s` is left in place, delete failed %d %s\n", path.c_str(), rc,
              mdbx_strerror(rc));
    else
      ADD_FAILURE() << "isolated_db_guard: unable delete `" << path << "`, error " << rc << " " << mdbx_strerror(rc);
    return false;
  }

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
    /* no marker at all: the instance was never claimed or its marker is already swept;
     * the deletion's own ENSURE_UNUSED gates make this verdict safe - a copy claiming
     * right now holds no locks yet, but holds nothing deletable either, and the moment
     * it locks its claim the deletion's whole-file locks answer BUSY */
    if (rc == MDBX_ENOFILE)
      return true;
    ADD_FAILURE() << "isolated_db_guard: mdbx_env_open(probe) " << mdbx_strerror(rc);
    return false;
  }

  /* The instance-name token: only digits and dots, with no leading or trailing dot - this
   * factory's "<pid>.<stamp>" and its historical "<pid>"-only shape alike. The check is
   * deliberately shape-blind inside those rules: a name it lets through that no factory
   * instance carries is harmless, the claim probe and the deletion's ENSURE gates decide
   * what the files behind the name actually are. The -lck and .claim companions carry
   * other characters and never pass the check. */
  static bool instance_token_p(const std::string &token) {
    if (token.empty() || token.front() == '.' || token.back() == '.')
      return false;
    bool digits = false;
    for (const char c : token) {
      if (c >= '0' && c <= '9')
        digits = true;
      else if (c != '.')
        return false;
    }
    return digits;
  }

  /* The instances of this base in the working directory, excluding our own. Each instance
   * contributes exactly one conforming name, so no dedup is due. */
  std::vector<std::string> sibling_instances() const {
    std::vector<std::string> found;
    const std::string prefix = base + ".";
    const std::string self_token = instance.substr(prefix.length());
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
      const std::string token = name.substr(prefix.length());
      if (!instance_token_p(token) || token == self_token)
        continue; /* not an instance of this factory, or our own one */
      found.push_back(prefix + token);
    }
    return found;
  }

  /* The orphan markers of this base: "<base>.<token>.claim" entries, own one excluded.
   * Their instance files are not required to exist - the marker alone remains after a
   * hard kill between the teardown's two deletions, after a deletion the ENSURE gates
   * refused with the files left, or from a pre-cure crash - and it still speaks for the
   * leftover, so the sweep verifies it the same claim-verified way. */
  std::vector<std::string> orphan_markers() const {
    std::vector<std::string> found;
    const std::string prefix = base + ".";
    const std::string suffix = ".claim";
    std::filesystem::path dir = std::filesystem::path(instance).parent_path();
    if (dir.empty())
      dir = ".";
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
      if (ec)
        break;
      const std::string name = it->path().filename().string();
      if (name.length() <= prefix.length() + suffix.length() || name.compare(0, prefix.length(), prefix) != 0 ||
          name.compare(name.length() - suffix.length(), suffix.length(), suffix) != 0)
        continue;
      const std::string token = name.substr(prefix.length(), name.length() - prefix.length() - suffix.length());
      if (!instance_token_p(token) || prefix + token == instance)
        continue; /* not a marker of this factory, or our own one */
      found.push_back(prefix + token + suffix);
    }
    return found;
  }

public:
  isolated_db_guard(const isolated_db_guard &) = delete;
  isolated_db_guard &operator=(const isolated_db_guard &) = delete;

  explicit isolated_db_guard(const std::string &base_name) : base(base_name) {
    /* the stamp makes the name unique beyond the process id: a recycled pid of a dead
     * copy (a timeout kill, an abort) shares neither the dead copy's instance files nor
     * its claim marker, so nothing of a previous run is opened or claimed by accident */
    instance = base + "." + std::to_string(mdbx_tst::process_id()) + "." +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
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
      /* the instance first, its marker last: if the marker's deletion is refused or lost,
       * the next sweep re-verifies and deletes the (already absent) instance safely */
      if (delete_env_files(orphan, false))
        delete_env_files(orphan_marker, false);
    }
    for (const auto &orphan_marker : orphan_markers()) {
      if (!claim_is_free(orphan_marker))
        continue;
      /* the instance may be long gone (the marker alone remains) - or its owner may be
       * alive, mid-open in the claim window with the marker created but not locked yet:
       * the probe wins up to byte-0 there, and the ENSURE gates answer BUSY to whatever
       * the owner already locks, so a live copy's files stay protected either way; a
       * true orphan's marker is removed with its .claim-lck companion */
      delete_env_files(orphan_marker, false);
    }
  }

  ~isolated_db_guard() {
    /* The order is the barrier: the instance is deleted while the claim still holds the
     * marker's exclusive locks, so a foreign sweep's probe of the marker answers BUSY
     * during the whole time the instance is deletable - and once the claim closes, the
     * instance is already gone and the snapshot-not-barrier verdicts have nothing left to
     * misread. (The marker is deleted after the claim closes: with the claim live, the
     * ENSURE whole-file locks of the marker's own deletion would answer BUSY to us.) */
    const bool instance_gone = delete_env_files(instance, true);
    if (claim)
      mdbx_env_close(claim);
    /* With the instance still held (its deletion refused), the marker stays: it keeps the
     * leftover visible to the next constructor sweep, whose claim probe and ENSURE gates
     * decide once the holder is gone.
     *
     * BUSY on the own marker is success (issue
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1136): here the claim is
     * closed and the instance is gone, so the only possible holder of the marker's
     * whole-file locks is a foreign constructor sweep - it probed the marker free (only
     * possible since the claim closed) and is deleting it right now, mid-probe with the
     * exclusive locks of its claim_is_free env, or mid-deletion with the ENSURE locks.
     * Either way the peer completes the removal - it is doing our work, and a marker
     * already swept answers MDBX_RESULT_TRUE as "nothing there". */
    if (instance_gone)
      delete_env_files(marker, true, true);
  }

  /// \brief The instance path for this process: open the test's environment on it.
  const std::string &path() const { return instance; }
};
