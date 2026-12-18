/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

/// \file private.h (Windows part) — system include isolation for the OSAL
/// implementations. Included ONLY by the osal/windows/*.c sources, never by
/// the rest of the project.
///
/// Все системно-зависимые #include, типы и макросы Windows-платформ, которые
/// нужны реализациям OSAL, но не нужны остальному коду библиотеки.

#pragma once

#include "../../internals.h"

/*----------------------------------------------------------------------------*/

#include <windows.h>

#include <winnt.h>

#include <excpt.h>
#include <io.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <winioctl.h>
#include <winternl.h>
#if !MDBX_WITHOUT_MSVC_CRT && defined(_DEBUG)
#include <crtdbg.h>
#endif /* CRT debug */

/*----------------------------------------------------------------------------*/
/* WOF/compressed-volume and NTSTATUS declarations used by osal-mmap.c and
 * osal-fs.c (not present in the MinGW-w64 headers). */

#ifndef WOF_CURRENT_VERSION
typedef struct _WOF_EXTERNAL_INFO {
  DWORD Version;
  DWORD Provider;
} WOF_EXTERNAL_INFO, *PWOF_EXTERNAL_INFO;
#endif /* WOF_CURRENT_VERSION */

/* WOF/WIM/FILE_PROVIDER structures for osal-fs.c (some MinGW-w64 versions
 * don't declare them in winioctl.h). */
#if defined(__MINGW__) || defined(__MINGW32__) || defined(__MINGW64__)
#ifndef WIM_PROVIDER_EXTERNAL_INFO
#define WIM_PROVIDER_HASH_SIZE 20
typedef struct _WIM_PROVIDER_EXTERNAL_INFO {
  DWORD Version;
  DWORD Flags;
  LARGE_INTEGER DataSourceId;
  BYTE ResourceHash[WIM_PROVIDER_HASH_SIZE];
} WIM_PROVIDER_EXTERNAL_INFO, *PWIM_PROVIDER_EXTERNAL_INFO;
#endif /* WIM_PROVIDER_EXTERNAL_INFO */
#endif /* MinGW only */

#ifndef STATUS_OBJECT_NOT_EXTERNALLY_BACKED
#define STATUS_OBJECT_NOT_EXTERNALLY_BACKED ((NTSTATUS)0xC000046DL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif

#ifndef FILE_DEVICE_FILE_SYSTEM
#define FILE_DEVICE_FILE_SYSTEM 0x00000009
#endif

#ifndef FSCTL_GET_EXTERNAL_BACKING
#define FSCTL_GET_EXTERNAL_BACKING CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 196, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif

#ifndef ERROR_NOT_CAPABLE
#define ERROR_NOT_CAPABLE 775L
#endif

/* clock-related state initialized by osal_ctor(), used by osal-misc (monotime) */
extern LARGE_INTEGER performance_frequency;

/* Map a result from an NTAPI call to WIN32 error code. */
MDBX_INTERNAL int osal_ntstatus2errcode(NTSTATUS status);

/* NtFlushBuffersFileEx() and its Flags values are delivered by the WDK's <ntifs.h>
 * only, not by the user-mode headers: the values are from the WDK header (wdm/ntifs,
 * see MS Learn "NtFlushBuffersFileEx" and the phnt ntioapi.h). The granular flush
 * levels of osal_fsync() correspond to them (see its comment). */
#ifndef NT_SUCCESS
#define NT_SUCCESS(status) (((NTSTATUS)(status)) >= 0)
#endif /* NT_SUCCESS */
#ifndef FLUSH_FLAGS_FILE_DATA_ONLY
#define FLUSH_FLAGS_FILE_DATA_ONLY 0x00000001 /* NTDDI_WIN8, not ReFS */
#endif                                        /* FLUSH_FLAGS_FILE_DATA_ONLY */
#ifndef FLUSH_FLAGS_NO_SYNC
#define FLUSH_FLAGS_NO_SYNC 0x00000002 /* NTDDI_WIN8, not ReFS */
#endif                                 /* FLUSH_FLAGS_NO_SYNC */
#ifndef FLUSH_FLAGS_FILE_DATA_SYNC_ONLY
#define FLUSH_FLAGS_FILE_DATA_SYNC_ONLY 0x00000004 /* NTDDI_REDSTONE1, NTFS only */
#endif                                             /* FLUSH_FLAGS_FILE_DATA_SYNC_ONLY */
