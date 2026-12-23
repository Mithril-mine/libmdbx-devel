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
///
/// \file Two modes for the test-suite hygiene.
///
/// Default mode: deletes the listed paths through mdbx_env_delete(), for the
/// CTest FIXTURES_CLEANUP tests of the chained smoke scenarios: each chain
/// keeps its database files on purpose (--dont-cleanup-after) for the later
/// tests of the chain, and the cleanup test removes them at the end —
/// including when an intermediate test failed. Nothing to delete is not an
/// error: every listed path is deleted when present, with its `-lck`
/// companion and the directory environment form.
///
/// `--scan` mode (enforcement, item 4 of https://github.com/Mithril-mine/libmdbx-devel/issues/343): recursively walks
/// the given directories and reports/fails on ANY leftover database file (`*.mdbx`,
/// `*.mdbx-lck`, `*.db`, `*.db-lck`, `*.db-copy`, `*.db-copy-lck`,
/// `mdbx.dat`, `mdbx.lck`). Intended to run as a separate `ctest -L hygiene`
/// invocation after the whole corpus, when no test is running in parallel.
/// Symbolic-directory links are not followed to avoid scan cycles.
///
/// The claim markers of the isolated_db_guard factory
/// (tests/support/isolated-db-guard.h++, "<instance>.claim" over a
/// "<base>.<pid>.<stamp>" instance) are the pivot for the families a killed
/// copy leaves behind: the scan probes the claim - a dead owner's family is
/// swept (the factory's own ENSURE-refused deletion, the instance first, the
/// marker last), a live claim (a process still holding the files after the
/// corpus) and an unprovable verdict are flagged like any leftover, and a
/// "<anything>.claim" name that does not carry the factory's instance token
/// is not the factory's and stays invisible.

#include "mdbx.h"

#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif /* !_WIN32 */

static int delete_mode(int argc, const char *const argv[]) {
  int failures = 0;
  for (int i = 1; i < argc; ++i) {
    const int rc = mdbx_env_delete(argv[i], MDBX_ENV_JUST_DELETE);
    if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE) {
      fprintf(stderr, "cleanup-tool: unable delete `%s`, error %d (%s)\n", argv[i], rc, mdbx_strerror(rc));
      ++failures;
    }
  }
  return failures ? 1 : 0;
}

static int scan_failures = 0;

/* The instance-token shape of the isolated_db_guard factory
 * ("<base>.<pid>.<stamp>"): the trailing run of digits and dots with at least
 * one digit, bounded by a character that is neither. The named twin of
 * instance_token_p() in tests/support/isolated-db-guard.h++ - that header
 * pulls gtest and cannot be included in this tool; the check is deliberately
 * shape-blind inside those rules for the same reason the twin states: a name
 * it lets through that no factory instance carries is harmless, the claim
 * probe and the deletions' ENSURE gates decide what the files actually are. */
static bool instance_name_token_p(const char *name, size_t length) {
  size_t begin = length;
  while (begin > 0 && ((name[begin - 1] >= '0' && name[begin - 1] <= '9') || name[begin - 1] == '.'))
    --begin;
  /* the dot joining the base and the token is the base's, not the token's own */
  if (begin < length && name[begin] == '.')
    ++begin;
  if (begin >= length || name[begin] == '.' || name[length - 1] == '.')
    return false;
  bool digits = false;
  for (size_t i = begin; i < length; ++i) {
    if (name[i] >= '0' && name[i] <= '9')
      digits = true;
    else if (name[i] != '.')
      return false;
  }
  return digits;
}

/* The verdict for the family a claim marker speaks for ("<instance>.claim"
 * beside "<instance>" and "<instance>-lck"): the marker is probed the
 * factory's own way (an exclusive read-only open). MDBX_BUSY - a live copy
 * holds the files after the corpus: exactly what the scan exists to catch,
 * the family is flagged. MDBX_SUCCESS or MDBX_ENOFILE (already swept between
 * the readdir and the probe) - the owner is gone and the family is swept the
 * factory's own way: the instance first, the marker last, every deletion
 * through MDBX_ENV_ENSURE_UNUSED, so a holder the probe's snapshot missed
 * answers BUSY and stays for the next scan's flag; the swept families are
 * reported on the stdout. Any other probe code - no provable verdict, the
 * family is flagged (the scan passes only what it has proven clean or
 * reclaimed). A "<anything>.claim" name whose instance part does not carry
 * the factory's token shape is not the factory's and is left invisible. */
/* @anchor: hygiene-scan-claim-marker-pivot */
static void scan_claim_marker(const char *marker_full) {
  static const char suffix[] = ".claim";
  const size_t suffix_length = sizeof(suffix) - 1;
  const size_t marker_length = strlen(marker_full);
  char instance_full[4096];
  if (marker_length <= suffix_length || marker_length >= sizeof(instance_full) ||
      memcmp(marker_full + marker_length - suffix_length, suffix, suffix_length) != 0 ||
      !instance_name_token_p(marker_full, marker_length - suffix_length))
    return; /* not the factory's marker shape */
  memcpy(instance_full, marker_full, marker_length - suffix_length);
  instance_full[marker_length - suffix_length] = 0;

  MDBX_env *probe = nullptr;
  int rc = mdbx_env_create(&probe);
  if (rc == MDBX_SUCCESS)
    rc = mdbx_env_open(probe, marker_full, MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_EXCLUSIVE, 0);
  if (probe)
    mdbx_env_close(probe);

  if (rc == MDBX_BUSY) {
    fprintf(stderr, "cleanup-tool: leftover database files of a live claim `%s` (instance `%s`)\n", marker_full,
            instance_full);
    ++scan_failures;
    return;
  }
  if (rc != MDBX_SUCCESS && rc != MDBX_ENOFILE) {
    fprintf(stderr, "cleanup-tool: leftover database files behind `%s`, the claim verdict %d (%s)\n", marker_full, rc,
            mdbx_strerror(rc));
    ++scan_failures;
    return;
  }
  rc = mdbx_env_delete(instance_full, MDBX_ENV_ENSURE_UNUSED);
  if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE && rc != MDBX_ENOFILE) {
    fprintf(stderr, "cleanup-tool: unable sweep the dead instance `%s`, error %d (%s)\n", instance_full, rc,
            mdbx_strerror(rc));
    ++scan_failures;
  }
  rc = mdbx_env_delete(marker_full, MDBX_ENV_ENSURE_UNUSED);
  if (rc != MDBX_SUCCESS && rc != MDBX_RESULT_TRUE && rc != MDBX_ENOFILE) {
    fprintf(stderr, "cleanup-tool: unable sweep the dead claim `%s`, error %d (%s)\n", marker_full, rc,
            mdbx_strerror(rc));
    ++scan_failures;
  }
  printf("cleanup-tool: swept the dead instance family of `%s`\n", instance_full);
}

#ifdef _WIN32

static bool is_database_leftover_w(const wchar_t *name) {
  static const wchar_t *const suffixes[] = {L".mdbx", L".mdbx-lck", L".db", L".db-lck", L".db-copy", L".db-copy-lck"};
  for (const wchar_t *suffix : suffixes) {
    const size_t suffix_length = wcslen(suffix);
    if (wcslen(name) >= suffix_length && wcscmp(name + wcslen(name) - suffix_length, suffix) == 0)
      return true;
  }
  return wcscmp(name, L"mdbx.dat") == 0 || wcscmp(name, L"mdbx.lck") == 0;
}

static bool is_skipped_dir_w(const wchar_t *name) {
  static const wchar_t *const scan_skip_dirs[] = {L"Testing", L"googletest-src", L"googletest-build", L"_deps"};
  for (const wchar_t *skip : scan_skip_dirs)
    if (wcscmp(name, skip) == 0)
      return true;
  return false;
}

static void scan_dir_w(const wchar_t *path) {
  const std::wstring pattern = std::wstring(path) + L"\\*";
  WIN32_FIND_DATAW ffd;
  const HANDLE handle = FindFirstFileW(pattern.c_str(), &ffd);
  if (handle == INVALID_HANDLE_VALUE) {
    fwprintf(stderr, L"cleanup-tool: unable scan `%ls`\n", path);
    ++scan_failures;
    return;
  }
  do {
    if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0)
      continue;
    const std::wstring full = std::wstring(path) + L"\\" + ffd.cFileName;
    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (!is_skipped_dir_w(ffd.cFileName))
        scan_dir_w(full.c_str());
    } else if (is_database_leftover_w(ffd.cFileName)) {
      fwprintf(stderr, L"cleanup-tool: leftover database file `%ls`\n", full.c_str());
      ++scan_failures;
    } else {
      const size_t name_length = wcslen(ffd.cFileName);
      if (name_length > (sizeof(".claim") - 1) &&
          wcsncmp(ffd.cFileName + name_length - (sizeof(".claim") - 1), L".claim", sizeof(".claim") - 1) == 0) {
        /* the mdbx calls take the narrow UTF-8 path (env_guard.h++'s preamble
         * hygiene does not reach this tool, the conversion is explicit) */
        char narrow[4096];
        if (WideCharToMultiByte(CP_UTF8, 0, full.c_str(), -1, narrow, sizeof(narrow), NULL, NULL) == 0) {
          fwprintf(stderr, L"cleanup-tool: unable convert `%ls` to the narrow path\n", full.c_str());
          ++scan_failures;
        } else
          scan_claim_marker(narrow);
      }
    }
  } while (FindNextFileW(handle, &ffd) != 0);
  FindClose(handle);
}

static int scan_mode(int argc, const char *const argv[]) {
  for (int i = 2; i < argc; ++i) { /* argv[1] is the --scan flag itself */
    wchar_t path_wide[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, path_wide, sizeof(path_wide) / sizeof(path_wide[0])) == 0) {
      fprintf(stderr, "cleanup-tool: unable convert `%s` to the wide path\n", argv[i]);
      ++scan_failures;
      continue;
    }
    scan_dir_w(path_wide);
  }
  if (scan_failures) {
    fprintf(stderr, "cleanup-tool: %d leftover database file(s), see above\n", scan_failures);
    return 1;
  }
  printf("cleanup-tool: no leftover database files\n");
  return 0;
}

#else /* POSIX */

static bool is_database_leftover(const char *name, size_t length) {
  static const char *const suffixes[] = {".mdbx", ".mdbx-lck", ".db", ".db-lck", ".db-copy", ".db-copy-lck"};
  for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
    const size_t suffix_length = strlen(suffixes[i]);
    if (length >= suffix_length && strcmp(name + length - suffix_length, suffixes[i]) == 0)
      return true;
  }
  return strcmp(name, "mdbx.dat") == 0 || strcmp(name, "mdbx.lck") == 0;
}

static const char *const scan_skip_dirs[] = {"Testing", "googletest-src", "googletest-build", "_deps"};

static void scan_dir(const char *path, unsigned depth) {
  if (depth > 8)
    return;
  DIR *dir = opendir(path);
  if (!dir) {
    fprintf(stderr, "cleanup-tool: unable scan `%s`\n", path);
    ++scan_failures;
    return;
  }
  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL) {
    if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
      continue;
    char full[4096];
    if (snprintf(full, sizeof(full), "%s/%s", path, entry->d_name) >= (int)sizeof(full))
      continue;
    struct stat st;
    if (stat(full, &st) != 0)
      continue;
    if (S_ISDIR(st.st_mode)) {
      bool skip = false;
      for (size_t i = 0; i < sizeof(scan_skip_dirs) / sizeof(scan_skip_dirs[0]); ++i)
        if (strcmp(entry->d_name, scan_skip_dirs[i]) == 0) {
          skip = true;
          break;
        }
      if (!skip)
        scan_dir(full, depth + 1);
    } else if (is_database_leftover(entry->d_name, strlen(entry->d_name))) {
      fprintf(stderr, "cleanup-tool: leftover database file `%s`\n", full);
      ++scan_failures;
    } else {
      const size_t name_length = strlen(entry->d_name);
      if (name_length > sizeof(".claim") - 1 &&
          strcmp(entry->d_name + name_length - (sizeof(".claim") - 1), ".claim") == 0)
        scan_claim_marker(full);
    }
  }
  closedir(dir);
}

static int scan_mode(int argc, const char *const argv[]) {
  for (int i = 2; i < argc; ++i) /* argv[1] is the --scan flag itself */
    scan_dir(argv[i], 0);
  if (scan_failures) {
    fprintf(stderr, "cleanup-tool: %d leftover database file(s), see above\n", scan_failures);
    return 1;
  }
  printf("cleanup-tool: no leftover database files\n");
  return 0;
}

#endif /* _WIN32 */
int main(int argc, const char *const argv[]) {
  if (argc > 1 && strcmp(argv[1], "--scan") == 0)
    return scan_mode(argc, argv);
  return delete_mode(argc, argv);
}
