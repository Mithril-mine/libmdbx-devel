/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c — the platform-neutral core of the I/O dispatch
/// (io-dispatch.md design record): the flush-policy resolution
/// `osal_io_flush_select()`, the table's re-selection `osal_io_configure()`
/// and the handle read-backs of the open-mode boundary. The per-platform
/// entries and the capability probes live in osal/posix/osal-io.c and
/// osal/windows/osal-io.c, each behind its platform-gate.

#include "../internals.h"

/*----------------------------------------------------------------------------*/
/* the flush-policy resolution */

/* @anchor: osal-io-flush-select */
int osal_io_flush_select(uint8_t policy, const osal_io_caps_t *caps) {
  switch (policy) {
  case FLUSH_POLICY_DEFINITELY_NO:
    /* honoured verbatim and unconditionally: the user's explicit decision
     * (a need of testing, or a workaround for a defect in the auto support
     * code), the probes are ignored */
    return OSAL_FLUSH_RESOLVED_NEVER;
  case FLUSH_POLICY_PROBABLY_NO:
  case FLUSH_POLICY_PROBABLY_YES:
  case FLUSH_POLICY_DEFINITELY_YES:
    /* the engine-tilted positions lean where the engine argues; stage 1
     * serves them exactly as the mode's flush stream, the leaning is a
     * later stage's business; `definitely-yes` forces the flush usage of
     * the corresponding durable modes - no flush is elided by the
     * capability-based reasoning below */
    return OSAL_FLUSH_RESOLVED_AS_MODE;
  default: /* FLUSH_POLICY_AUTO */
    break;
  }
  /* The auto resolution, the first-match order of io-dispatch.md. */
  if (caps->ram_backed)
    /* rule 1, RAM-backed target: a flush cannot persist anything the RAM
     * does not already hold, skipping it is a cost-only optimisation */
    return OSAL_FLUSH_RESOLVED_NEVER;
  if (caps->flush_effective == OSAL_TRIT_NO && !caps->distrust)
    /* rule 2, flush provably a no-op on the device (no volatile write
     * cache / write-through state): the one standard, spec-defined signal
     * of the kind; the distrusted transports never resolve below the
     * mode's flush stream */
    return OSAL_FLUSH_RESOLVED_NEVER;
  if (caps->on_battery && !caps->ups)
    /* rule 3, on battery power (an UPS is not AC): the "battery laptop"
     * rule - the engine leans against flushing; stage 1 serves the lean
     * exactly as the mode's flush stream */
    return OSAL_FLUSH_RESOLVED_MAYBE;
  /* rule 4: anything else, every UNKNOWN answer - today's behaviour,
   * flush per the durability mode */
  return OSAL_FLUSH_RESOLVED_AS_MODE;
}

/*----------------------------------------------------------------------------*/
/* the dispatch table's re-selection */

int osal_io_configure(MDBX_env *env, unsigned reason) {
  osal_io_t *const io = &env->osal_io;
  /* The re-selection stages the new table aside and copies it in place: every
   * entry and every cap is seen old-or-new, never a NULL or a mixture - an
   * in-flight request completes under the previously selected dispatch, the
   * implementations themselves are stateless (io-dispatch.md, the selection
   * and re-selection). */
  osal_io_t staged;
  memset(&staged, 0, sizeof(staged));
  staged.flush_policy = io->flush_policy;
  staged.caps.volatile_cache = OSAL_TRIT_UNKNOWN;
  staged.caps.flush_effective = OSAL_TRIT_UNKNOWN;
  osal_io_flavor_setup(&staged, env);
  staged.flush_resolved = (uint8_t)osal_io_flush_select(staged.flush_policy, &staged.caps);
  VERBOSE("osal_io-%s: policy %u, resolved %u, caps ram %d battery %d ups %d distrust %d cache %d flush %d probed %d",
          (reason == OSAL_IO_CONFIGURE_OPEN) ? "open"
          : (reason == OSAL_IO_CONFIGURE_POLICY) ? "policy"
                                                 : "fallback",
          staged.flush_policy, staged.flush_resolved, staged.caps.ram_backed, staged.caps.on_battery, staged.caps.ups,
          staged.caps.distrust, staged.caps.volatile_cache, staged.caps.flush_effective, staged.caps.probed);
  *io = staged;
  return MDBX_SUCCESS;
}

/*----------------------------------------------------------------------------*/
/* the handle read-backs of the open-mode boundary */

mdbx_filehandle_t osal_io_data_lock_handle(const MDBX_env *env) {
#if IS_WINDOWS
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd;
#else
  (void)env;
  return INVALID_HANDLE_VALUE /* the byte-range lock protocol is Windows-only */;
#endif /* Windows */
}

mdbx_filehandle_t osal_io_meta_handle(const MDBX_env *env) { return env->fd4meta; }

bool osal_io_meta_is_lazy(const MDBX_env *env) { return env->fd4meta == env->lazy_fd; }

/* The data batches' handle: the overlapped write-through descriptor when the
 * durable i/o path provisioned it (Windows), otherwise the memory-mapped
 * (lazy) one; on POSIX the write-through (dsync) descriptor serves the small
 * durable batches, and `force_lazy` selects the buffered one whenever the
 * legacy conditions say so (a pending nometasync flush, no dsync handle, a
 * batch above the write-through threshold, unsynced pages accumulated). */
mdbx_filehandle_t osal_io_write_handle(const MDBX_env *env, bool force_lazy, size_t entries) {
#if IS_WINDOWS
  (void)force_lazy;
  (void)entries;
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->lazy_fd;
#else
  if (force_lazy || env->dsync_fd == INVALID_HANDLE_VALUE ||
      entries > env->options.writethrough_threshold || atomic_load64(&env->lck->unsynced_pages, mo_Relaxed))
    return env->lazy_fd;
  return env->dsync_fd;
#endif /* Windows */
}
