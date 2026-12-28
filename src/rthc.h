/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

#include "essentials.h"

MDBX_INTERNAL void rthc_ctor(void);
MDBX_INTERNAL void rthc_dtor(const mdbx_pid_t current_pid);
MDBX_INTERNAL void rthc_lock(void);
MDBX_INTERNAL void rthc_unlock(void);
#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
/* The rthc_lock() for the one who must not wait for it: false when it is held,
 * by the calling thread as well. See lck_rescue_begin(). */
MDBX_INTERNAL bool rthc_trylock(void);
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

/* The neighbors-check by the file identities, see the definition
 * in rthc.c for the refusal semantics. Must be called with rthc_lock() held. */
MDBX_INTERNAL int rthc_neighbor_check(MDBX_env *env, MDBX_env **out_neighbor);

/* The in-process sibling search by the file identities of the lck-files: the
 * neighbor that still uses the same lck-file as the given env, or nullptr.
 * Must be called with rthc_lock() held, with the env's lck-fileid set. */
MDBX_INTERNAL MDBX_env *rthc_sibling_find(const MDBX_env *const env);

/* The in-process sibling search by the file identity of the data (dxb) file,
 * as an iterator: the next neighbor registered on the same dxb-file as the
 * given env, or nullptr when there is no more of them; `after == nullptr`
 * starts the scan, otherwise the neighbor following the given one is
 * returned. Unlike the lck-keyed search above it also reaches the neighbors
 * without a published lck descriptor - a without-lck environment has no lck
 * identity at all, a still-opening one has not published its descriptor yet -
 * whose classic (non-OFD) locks of that very file are what a close of any
 * descriptor of it drops. Must be called with rthc_lock() held, with the
 * env's dxb-fileid set. */
MDBX_INTERNAL MDBX_env *rthc_sibling_find_by_dxb(const MDBX_env *const env, const MDBX_env *const after);

MDBX_INTERNAL int rthc_register(MDBX_env *const env);
MDBX_INTERNAL int rthc_remove(MDBX_env *const env);

/* dtor called for thread, i.e. for all mdbx's environment objects */
MDBX_INTERNAL void rthc_thread_dtor(void *rthc);

static inline void *thread_rthc_get(osal_thread_key_t key) {
#if IS_WINDOWS
  return TlsGetValue(key);
#else
  return pthread_getspecific(key);
#endif
}

MDBX_INTERNAL void thread_rthc_set(osal_thread_key_t key, const void *value);

#if !defined(_WIN32) && !defined(_WIN64)
MDBX_INTERNAL void rthc_afterfork(void);
MDBX_INTERNAL void workaround_glibc_bug21031(void);
#endif /* !Windows */

static inline void thread_key_delete(osal_thread_key_t key) {
  TRACE("key = %" PRIuPTR, (uintptr_t)key);
#if IS_WINDOWS
  ENSURE(TlsFree(key));
#else
  ENSURE(pthread_key_delete(key) == 0);
  workaround_glibc_bug21031();
#endif
}
