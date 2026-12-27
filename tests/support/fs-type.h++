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

/// The filesystem type of a path, best effort, for the units that need to
/// know what their working directory sits on (the disk-backed-cwd skips,
/// the I/O-cost samplers). Safe to include anywhere: nothing is declared
/// on Windows, the Linux arm answers through the statfs magic, the BSD/
/// macOS arm through the f_fstypename, the other POSIX targets and a
/// failed query answer an empty string.

#pragma once

#if !defined(_WIN32)

#include <cstdint>
#include <cstdio>
#include <string>

/* the statfs with the f_type magic or the f_fstypename name - the engine's
 * own platform ladder of src/osal/posix/osal-fs.c */
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__BSD__) ||   \
    defined(__bsdi__) || defined(__DragonFly__) || defined(__APPLE__) || defined(__MACH__) || defined(MFSNAMELEN) ||   \
    defined(MFSTYPENAMELEN) || defined(VFS_NAMELEN)
#define MDBX_TST_HAVE_STATFS 1
#endif

#if defined(MDBX_TST_HAVE_STATFS)
#if defined(__linux__)
#include <sys/statfs.h>
#else
#include <sys/mount.h> /* the BSD/macOS statfs */
#endif
#endif /* MDBX_TST_HAVE_STATFS */

namespace mdbx_tst {

/// \brief The filesystem type of \p path (the cwd answers for a test's
///   working directory): a name on the known magics, "magic 0x..." for an
///   unmapped Linux one, the f_fstypename on the BSD/macOS statfs, an empty
///   string when unanswerable or on the other POSIX targets. The magic set
///   mirrors the engine's in-core classification (osal_check_fs_incore(),
///   src/osal/posix/osal-fs.c) and adds overlayfs; the consumers classify
///   the names the way the engine's name rule does (case-insensitive
///   tmpfs/mfs/ramfs/romfs), the mapped-magic names are fixed lowercase.
inline std::string filesystem_type_of(const char *path) {
#if defined(MDBX_TST_HAVE_STATFS)
  struct statfs sfs;
  if (statfs(path, &sfs) != 0 && statfs(".", &sfs) != 0)
    return std::string();
#if defined(__linux__)
  switch (static_cast<uint32_t>(sfs.f_type)) {
  case UINT32_C(0x01021994) /* TMPFS_MAGIC */:
    return "tmpfs";
  case UINT32_C(0x858458f6) /* RAMFS_MAGIC */:
    return "ramfs";
  case UINT32_C(0x28cd3d45) /* CRAMFS_MAGIC */:
    return "cramfs";
  case UINT32_C(0x73717368) /* SQUASHFS_MAGIC */:
    return "squashfs";
  case UINT32_C(0x7275) /* ROMFS_MAGIC */:
    return "romfs";
  case UINT32_C(0x794c7630) /* OVERLAYFS_SUPER_MAGIC */:
    return "overlayfs";
  case UINT32_C(0xef53) /* EXT4_SUPER_MAGIC, the ext family shares it */:
    return "ext2/3/4";
  case UINT32_C(0x58465342) /* XFS_SUPER_MAGIC */:
    return "xfs";
  case UINT32_C(0x9123683e) /* BTRFS_SUPER_MAGIC */:
    return "btrfs";
  case UINT32_C(0x52654973) /* REISERFS_SUPER_MAGIC */:
    return "reiserfs";
  case UINT32_C(0x2fc12fc1) /* MSDOS_SUPER_MAGIC */:
    return "vfat";
  default: {
    char buf[32];
    std::snprintf(buf, sizeof buf, "magic 0x%lx", static_cast<unsigned long>(sfs.f_type));
    return std::string(buf);
  }
  }
#else  /* the BSD/macOS statfs carries the name */
  return std::string(sfs.f_fstypename);
#endif /* __linux__ */
#else  /* the other POSIX targets: no statfs to ask */
  (void)path;
  return std::string();
#endif /* MDBX_TST_HAVE_STATFS */
}

} // namespace mdbx_tst

#endif /* !_WIN32 */
