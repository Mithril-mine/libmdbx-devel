/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// https://en.wikipedia.org/wiki/Operating_system_abstraction_layer
/// \file osal-futex.c (POSIX part) — the per-OS bindings of the futex-like
/// wait-on-address primitives used by the MDBX_LOCKING_FUTEX flavor. The
/// generic robust-mutex mechanics are OS-agnostic and live in src/lck-futex.c;
/// this file only knows how to sleep until a 64-bit word changes and how to
/// wake such sleepers, across the processes over a shared mapping.
///
/// Currently bound: macOS 14.4+ via the public os_sync_wait_on_address()
/// (libplatform, <os/os_sync_wait_on_address.h>) in the SHARED mode, which
/// matches the waiters by the shared memory rather than by the process.
/// The future arms of the same POSIX file: OpenBSD futex(2), Haiku and the
/// rest of the Unix-like futex kernels (the Windows WaitOnAddress() would
/// be a binding of its own, OSAL-Windows side).

/* > dist-cutoff-begin */
#include "../platform-gate.h"
#if !IS_WINDOWS
/* < dist-cutoff-end */

#include "../../internals.h"
#include "../details.h"
#include "../posix/private.h"

/* The binding is compiled for every POSIX flavor (not gated by the flavor:
 * the alloy build turns MDBX_INTERNAL into static, and a flavor-gated
 * definition would leave the osal.h declarations without bodies). Only the
 * MDBX_LOCKING_FUTEX flavor calls these, hence MDBX_MAYBE_UNUSED. */

#if defined(__APPLE__)
/* The prototypes are declared here instead of including the SDK header, so
 * any SDK version builds: the symbols are weak-imported, resolved by dyld at
 * load time and probed at runtime. On a host older than macOS 14.4 they stay
 * unresolved and osal_futex_usable() returns false, turning the open into
 * MDBX_ENOSYS (there is no runtime fallback between the locking flavors).
 * The C ABI is stable and published by Apple's libplatform; the flag and
 * clockid values below are copied from <os/os_sync_wait_on_address.h> and
 * <os/clock.h> of the same distribution. */
extern int os_sync_wait_on_address(void *addr, uint64_t value, size_t size, uint32_t flags) MDBX_WEAK_IMPORT_ATTRIBUTE;
extern int os_sync_wait_on_address_with_timeout(void *addr, uint64_t value, size_t size, uint32_t flags,
                                                uint32_t clockid, uint64_t timeout_ns) MDBX_WEAK_IMPORT_ATTRIBUTE;
extern int os_sync_wake_by_address_all(void *addr, size_t size, uint32_t flags) MDBX_WEAK_IMPORT_ATTRIBUTE;

/* os_sync_wait_on_address_flags_t / os_sync_wake_on_address_flags_t: the
 * SHARED mode is required here, for the lck-file's mapping is shared between
 * the processes; the wake must pass the matching flag for the same address. */
#define OSAL_SYNC_WAIT_ON_ADDRESS_SHARED UINT32_C(0x00000001)
#define OSAL_SYNC_WAKE_BY_ADDRESS_SHARED UINT32_C(0x00000001)

/* os_clockid_t: the only value published by <os/clock.h>. The timeout is
 * documented in nanoseconds; on the current Apple's hardware the mach
 * absolute time ticks are nanoseconds, matching the documented unit. */
#define OSAL_OS_CLOCK_MACH_ABSOLUTE_TIME UINT32_C(32)
#endif /* __APPLE__ */

MDBX_MAYBE_UNUSED bool osal_futex_usable(void) {
#if defined(__APPLE__)
  return &os_sync_wait_on_address_with_timeout && &os_sync_wake_by_address_all;
#else
  /* Not bound yet: OpenBSD futex(2), Haiku, ... are the future arms above. */
  return false;
#endif /* __APPLE__ */
}

MDBX_MAYBE_UNUSED int osal_futex_wait(volatile void *addr, uint64_t value, uint64_t timeout_ns) {
#if defined(__APPLE__)
  if (unlikely(!&os_sync_wait_on_address_with_timeout))
    return ENOSYS;
  /* A negative return means an errno-like failure, including ETIMEDOUT at
   * the expiry and EINTR for an interrupt/spurious wakeup; a non-negative
   * return means the wait has been left and the word must be re-read. The
   * volatile qualifier is dropped explicitly: the kernel accesses the word
   * through its own mapping, and our atomic accesses are volatile anyway. */
  const int rc = os_sync_wait_on_address_with_timeout((void *)(uintptr_t)addr, value, sizeof(uint64_t),
                                                      OSAL_SYNC_WAIT_ON_ADDRESS_SHARED,
                                                      OSAL_OS_CLOCK_MACH_ABSOLUTE_TIME, timeout_ns);
  /* A failed syscall with a stale (zero) errno is reported as EAGAIN: the
   * caller treats any non-timeout outcome as "re-read the word and wait
   * again", and the zero would be indistinguishable from the success. */
  return (rc < 0) ? (errno ? errno : EAGAIN) : 0;
#else
  (void)addr;
  (void)value;
  (void)timeout_ns;
  return ENOSYS;
#endif /* __APPLE__ */
}

MDBX_MAYBE_UNUSED void osal_futex_wake_all(volatile void *addr) {
#if defined(__APPLE__)
  if (unlikely(!&os_sync_wake_by_address_all))
    return;
  /* ENOENT (nobody waiting) and any other outcome are silently ignored
   * without consequences: a waiter always re-reads the word and retries by
   * itself (and the probe schedule is independent of the wait outcomes).
   * The size matches the flavor's 8-byte owner word, which is what the
   * waiters of src/lck-futex.c register with. */
  (void)os_sync_wake_by_address_all((void *)(uintptr_t)addr, sizeof(uint64_t), OSAL_SYNC_WAKE_BY_ADDRESS_SHARED);
#else
  (void)addr;
#endif /* __APPLE__ */
}

/* > dist-cutoff-begin */
#endif /* IS_WINDOWS/platform-gate */
/* < dist-cutoff-end */
