/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

typedef struct rthc_entry {
  MDBX_env *env;
} rthc_entry_t;

#if MDBX_DEBUG > 0
#define RTHC_INITIAL_LIMIT 1
#else
#define RTHC_INITIAL_LIMIT 16
#endif

static unsigned rthc_count, rthc_limit = RTHC_INITIAL_LIMIT;
static rthc_entry_t rthc_table_static[RTHC_INITIAL_LIMIT];
static rthc_entry_t *rthc_table = rthc_table_static;

/* The in-process sibling search by the file identities (dev+inode on POSIX, volume-serial+file-index
 * on Windows) of the lck-files. Returns the neighbor that still uses the same lck-file,
 * or nullptr. Must be called with rthc_lock() held. */
__cold MDBX_env *rthc_sibling_find(const MDBX_env *const env) {
  eASSERT0(env, osal_fileid_is_set(&env->lck_fileid));
  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const scan = rthc_table[i].env;
    if (scan == env || scan->lck_mmap.fd == INVALID_HANDLE_VALUE)
      continue;
    /* The consumer fence of the lck-file publication this search reads: it
     * stands after the descriptor guard load above, ordering the guard
     * against the fileid reads below - the fileid is published before the
     * descriptor (the producer side is lck_setup()'s fence between the
     * fileid write and the plain descriptor store), and without the fence a
     * weakly-ordered leg may service the fileid loads before the guard and
     * read a stale/torn fileid of an already published descriptor. On POSIX
     * such a read is observable only where the pending identity is unset (a
     * just-created lck-file) or differs from the opened file's one (the
     * replaced-lck WARNING of lck_setup()); on Windows there is no early
     * pathname stat and the window is every concurrent open: the
     * pre-publication fileid is unset for a fresh env, while a reused one
     * (env_close() does not clear lck_fileid, a re-open is allowed) carries
     * its previous identity - reuse only strengthens the fence. The lemma
     * `@anchor:lck-fileid-publication-ordering`
     * (docs/engineering/libmdbx-invariants/lemma-lck-fileid-publication-ordering.md) states the rule */
    /* @anchor: rthc-sibling-find-lck-publication-fence */
    osal_fence_consumer();
    eASSERT0(env, osal_fileid_is_set(&scan->lck_fileid));
    if (osal_fileid_eq(&scan->lck_fileid, &env->lck_fileid))
      return scan;
  }
  return nullptr;
}

/* The in-process sibling search by the file identity of the data (dxb) file,
 * the twin of the lck-keyed search above, as an iterator: a without-lck
 * neighbor has no lck-file identity at all (see lck_setup() for the
 * without-lck entry) and a still-opening one has not published its lck
 * descriptor yet, so the lck-keyed search does not see them in principle -
 * while the classic (non-OFD) locks of both on this very file are what a
 * close of any descriptor of it drops. Returns the neighbor following
 * `after` (nullptr starts the scan), or nullptr when there is no more of
 * them; the scan resumes after `after`'s table slot, which is stable while
 * no registration/deregistration runs between the calls (the callers hold
 * the rthc_lock() over their whole iteration). */
/* @anchor: rthc-sibling-find-by-dxb */
__cold MDBX_env *rthc_sibling_find_by_dxb(const MDBX_env *const env, const MDBX_env *const after) {
  eASSERT0(env, osal_fileid_is_set(&env->dxb_fileid));
  /* No fence pairs with anything here: the dxb-fileid has no unsynchronized
   * writer - it is formed in env_open() strictly before lck_setup() registers
   * the environment, and both the registration and this search's table reads
   * hold the rthc_lock(), whose acquire/release alone carries the visibility. */
  size_t i = 0;
  if (after) {
    eASSERT0(env, after != env);
    /* the resume position, found once per call by identity: the slot numbers
     * move with the swap-with-last removal, the entries do not while the
     * iteration is under the rthc_lock() */
    while (i < rthc_count && rthc_table[i].env != after)
      ++i;
    if (i == rthc_count)
      return nullptr /* nothing to resume from: the caller's `after` is gone */;
    ++i /* resume after `after`'s own slot */;
  }
  for (; i < rthc_count; ++i) {
    MDBX_env *const scan = rthc_table[i].env;
    if (scan == env)
      continue;
    /* the dxb-fileid is formed before the rthc-registration */
    eASSERT0(env, osal_fileid_is_set(&scan->dxb_fileid));
    if (osal_fileid_eq(&scan->dxb_fileid, &env->dxb_fileid))
      return scan;
  }
  return nullptr;
}

//------------------------------------------------------------------------------

#if IS_WINDOWS
static CRITICAL_SECTION rthc_critical_section;
#else

static pthread_mutex_t rthc_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rthc_cond = PTHREAD_COND_INITIALIZER;
static osal_thread_key_t rthc_key;
static mdbx_atomic_uint32_t rthc_pending;

static inline uint64_t rthc_signature(const void *addr, uint8_t kind) {
  uint64_t salt = osal_thread_self() * UINT64_C(0xA2F0EEC059629A17) ^ UINT64_C(0x01E07C6FDB596497) * (uintptr_t)(addr);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  return salt << 8 | kind;
#elif __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  return (uint64_t)kind << 56 | salt >> 8;
#else
#error "FIXME: Unsupported byte order"
#endif /* __BYTE_ORDER__ */
}

#define MDBX_THREAD_RTHC_REGISTERED(addr) rthc_signature(addr, 0x0D)
#define MDBX_THREAD_RTHC_COUNTED(addr) rthc_signature(addr, 0xC0)
static __thread uint64_t rthc_thread_state
#if __has_attribute(tls_model) && (defined(__PIC__) || defined(__pic__) || MDBX_BUILD_SHARED_LIBRARY)
    __attribute__((tls_model("local-dynamic")))
#endif
    ;

#if defined(__APPLE__)
/* Avoid ASAN-trap due the target TLS-variable feed by Darwin's tlv_free() */
#define RTHC_ATTRIBUTE_NO_SANITIZE_ADDRESS MDBX_ATTRIBUTE_NO_SANITIZE_ADDRESS(inline)
#else
#define RTHC_ATTRIBUTE_NO_SANITIZE_ADDRESS inline
#endif

RTHC_ATTRIBUTE_NO_SANITIZE_ADDRESS static uint64_t rthc_read(const void *rthc) { return *(volatile uint64_t *)rthc; }

RTHC_ATTRIBUTE_NO_SANITIZE_ADDRESS static uint64_t rthc_compare_and_clean(const void *rthc, const uint64_t signature) {
#if MDBX_64BIT_CAS
  return atomic_cas64((mdbx_atomic_uint64_t *)rthc, signature, 0);
#elif __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  return atomic_cas32((mdbx_atomic_uint32_t *)rthc, (uint32_t)signature, 0);
#elif __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  return atomic_cas32((mdbx_atomic_uint32_t *)rthc, (uint32_t)(signature >> 32), 0);
#else
#error "FIXME: Unsupported byte order"
#endif
}

static inline int rthc_atexit(void (*dtor)(void *), void *obj, void *dso_symbol) {
#ifndef MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL
#if defined(LIBCXXABI_HAS_CXA_THREAD_ATEXIT_IMPL) || defined(HAVE___CXA_THREAD_ATEXIT_IMPL) ||                         \
    __GLIBC_PREREQ(2, 18) || defined(BIONIC)
#define MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL 1
#else
#define MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL 0
#endif
#endif /* MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL */

#ifndef MDBX_HAVE_CXA_THREAD_ATEXIT
#if defined(LIBCXXABI_HAS_CXA_THREAD_ATEXIT) || defined(HAVE___CXA_THREAD_ATEXIT)
#define MDBX_HAVE_CXA_THREAD_ATEXIT 1
#elif !MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL && (defined(__linux__) || defined(__gnu_linux__))
#define MDBX_HAVE_CXA_THREAD_ATEXIT 1
#else
#define MDBX_HAVE_CXA_THREAD_ATEXIT 0
#endif
#endif /* MDBX_HAVE_CXA_THREAD_ATEXIT */

  int rc = MDBX_ENOSYS;
  /* testing: the C library has no such function */
  int absent = 0;
  MPROBE_FAULT(rthc_atexit_absent, absent);
  if (unlikely(absent))
    return rc;
#if MDBX_HAVE_CXA_THREAD_ATEXIT_IMPL && !MDBX_HAVE_CXA_THREAD_ATEXIT
#define __cxa_thread_atexit __cxa_thread_atexit_impl
#endif
#if MDBX_HAVE_CXA_THREAD_ATEXIT || defined(__cxa_thread_atexit)
  extern int __cxa_thread_atexit(void (*dtor)(void *), void *obj, void *dso_symbol) MDBX_WEAK_IMPORT_ATTRIBUTE;
  if (&__cxa_thread_atexit)
    rc = __cxa_thread_atexit(dtor, obj, dso_symbol);
#elif defined(__APPLE__) || defined(_DARWIN_C_SOURCE)
  extern void _tlv_atexit(void (*termfunc)(void *objAddr), void *objAddr) MDBX_WEAK_IMPORT_ATTRIBUTE;
  if (&_tlv_atexit) {
    (void)dso_symbol;
    _tlv_atexit(dtor, obj);
    rc = 0;
  }
#else
  (void)dtor;
  (void)obj;
  (void)dso_symbol;
#endif
  return rc;
}

__cold void workaround_glibc_bug21031(void) {
  /* Workaround for https://sourceware.org/bugzilla/show_bug.cgi?id=21031
   *
   * Due race between pthread_key_delete() and __nptl_deallocate_tsd()
   * The destructor(s) of thread-local-storage object(s) may be running
   * in another thread(s) and be blocked or not finished yet.
   * In such case we get a SEGFAULT after unload this library DSO.
   *
   * So just by yielding a few timeslices we give a chance
   * to such destructor(s) for completion and avoids segfault. */
  sched_yield();
  sched_yield();
  sched_yield();
}
#endif /* !Windows */

void rthc_lock(void) {
#if IS_WINDOWS
  EnterCriticalSection(&rthc_critical_section);
#else
  ENSURE(osal_pthread_mutex_lock(&rthc_mutex) == 0);
#endif
}

void rthc_unlock(void) {
#if IS_WINDOWS
  LeaveCriticalSection(&rthc_critical_section);
#else
  ENSURE(pthread_mutex_unlock(&rthc_mutex) == 0);
#endif
}

static bool rthc_slot_within(const MDBX_env *env, const reader_slot_t *slot, const mdbx_pid_t current_pid) {
  if (env->pid != current_pid || !env->lck_mmap.lck || !(env->flags & ENV_TXKEY))
    return false;
  const reader_slot_t *const begin = &env->lck_mmap.lck->rdt[0];
  const reader_slot_t *const end = &env->lck_mmap.lck->rdt[env->max_readers];
  TRACE("== thread 0x%" PRIxPTR ", rthc %p, %p ... %p (%+i), current-pid %zi", osal_thread_self(),
        __Wpedantic_format_voidptr(slot), __Wpedantic_format_voidptr(begin), __Wpedantic_format_voidptr(end),
        (int)(slot - begin), (size_t)current_pid);
  return slot >= begin && slot < end;
}

/* Gives back the slot of the finishing thread. */
static void rthc_slot_release(MDBX_env *env, reader_slot_t *slot, const mdbx_pid_t current_pid) {
  if (atomic_load_pid(&slot->pid, mo_Relaxed) == current_pid) {
    TRACE("==== thread 0x%" PRIxPTR ", rthc %p, cleanup", osal_thread_self(), __Wpedantic_format_voidptr(slot));
    (void)atomic_cas32(&slot->pid, current_pid, 0);
    atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
  }
}

#if !IS_WINDOWS
/* The destructor of the keys of the environments. Mostly there is nothing left for it, since rthc_thread_dtor() goes
 * first. But where the C++ runtime calls the latter by a key of its own (musl), the C library may come to the key of an
 * environment before that: it clears the value then, and rthc_thread_dtor() does not see the slot. */
__cold static void rthc_slot_dtor(void *value) {
  reader_slot_t *const slot = value;
  rthc_lock();
  const mdbx_pid_t current_pid = osal_getpid();
  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const env = rthc_table[i].env;
    if (rthc_slot_within(env, slot, current_pid)) {
      /* The value was taken without the lock: the environment might have been closed since then, and the same place
       * given to another thread by the next one. If the thread has left a parked transaction behind, its slot stays
       * taken: there is a mark in place of the tid, so it is not known whose the slot is. */
      if (atomic_load64(&slot->tid, mo_Relaxed) == osal_thread_self())
        rthc_slot_release(env, slot, current_pid);
      break;
    }
  }
  /* the tail call, see rthc_thread_dtor() */
  pthread_mutex_unlock(&rthc_mutex);
}
#endif /* !Windows */

static inline int thread_key_create(osal_thread_key_t *key) {
  int rc;
#if IS_WINDOWS
  *key = TlsAlloc();
  rc = (*key != TLS_OUT_OF_INDEXES) ? MDBX_SUCCESS : GetLastError();
#else
  rc = pthread_key_create(key, rthc_slot_dtor);
#endif
  TRACE("&key = %p, value %" PRIuPTR ", rc %d", __Wpedantic_format_voidptr(key), (uintptr_t)*key, rc);
  return rc;
}

void thread_rthc_set(osal_thread_key_t key, const void *value) {
#if IS_WINDOWS
  ENSURE(TlsSetValue(key, (void *)value));
#else
  const uint64_t sign_registered = MDBX_THREAD_RTHC_REGISTERED(&rthc_thread_state);
  const uint64_t sign_counted = MDBX_THREAD_RTHC_COUNTED(&rthc_thread_state);
  if (value && unlikely(rthc_thread_state != sign_registered && rthc_thread_state != sign_counted)) {
    rthc_thread_state = sign_registered;
    TRACE("thread registered 0x%" PRIxPTR, osal_thread_self());
    /* A fork waits for this lock, see rthc_beforefork(). Otherwise it could catch the C or the C++ library in the
     * middle of the request, and there would be nobody in the child to finish it: e.g. the pthread_once() of libstdc++
     * on musl, which the child then waits for at its first read. */
    rthc_lock();
    const int rc = rthc_atexit(rthc_thread_dtor, &rthc_thread_state, (void *)&mdbx_version /* dso_anchor */);
    rthc_unlock();
    if (rc) {
      ENSURE(pthread_setspecific(rthc_key, &rthc_thread_state) == 0);
      rthc_thread_state = sign_counted;
      const unsigned count_before = atomic_add32(&rthc_pending, 1);
      ENSURE(count_before < INT_MAX);
      NOTICE("fallback to pthreads' tsd, key %" PRIuPTR ", count %u", (uintptr_t)rthc_key, count_before);
      (void)count_before;
    }
  }
  ENSURE(pthread_setspecific(key, value) == 0);
#endif
}

/* dtor called for thread, i.e. for all mdbx's environment objects */
__cold void rthc_thread_dtor(void *rthc) {
  rthc_lock();
  const mdbx_pid_t current_pid = osal_getpid();
#if IS_WINDOWS
  TRACE(">> pid %zd, thread 0x%" PRIxPTR ", module %p", (size_t)current_pid, osal_thread_self(), rthc);
#else
  TRACE(">> pid %zd, thread 0x%" PRIxPTR ", rthc %p", (size_t)current_pid, osal_thread_self(), rthc);
#endif

  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const env = rthc_table[i].env;
    if (!(env->flags & ENV_TXKEY))
      continue;
    reader_slot_t *const slot = thread_rthc_get(env->me_txkey);
    if (!slot || !rthc_slot_within(env, slot, current_pid))
      continue;
    /* testing: the C library has cleared the value already */
    int cleared = 0;
    MPROBE_FAULT(rthc_value_cleared, cleared);
    if (unlikely(cleared))
      continue;
#if !defined(_WIN32) && !defined(_WIN64)
    if (pthread_setspecific(env->me_txkey, nullptr) != 0) {
      TRACE("== thread 0x%" PRIxPTR ", rthc %p: ignore race with tsd-key deletion", osal_thread_self(),
            __Wpedantic_format_voidptr(slot));
      continue /* ignore race with tsd-key deletion by mdbx_env_close() */;
    }
#endif
    rthc_slot_release(env, slot, current_pid);
  }

#if IS_WINDOWS
  TRACE("<< thread 0x%" PRIxPTR ", module %p", osal_thread_self(), rthc);
  rthc_unlock();
#else
  const uint64_t sign_registered = MDBX_THREAD_RTHC_REGISTERED(rthc);
  const uint64_t sign_counted = MDBX_THREAD_RTHC_COUNTED(rthc);
  const uint64_t state = rthc_read(rthc);
  if (state == sign_registered && rthc_compare_and_clean(rthc, sign_registered)) {
    TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(), rthc,
          (size_t)osal_getpid(), "registered", state);
  } else if (state == sign_counted && rthc_compare_and_clean(rthc, sign_counted)) {
    TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(), rthc,
          (size_t)osal_getpid(), "counted", state);
    ENSURE(atomic_sub32(&rthc_pending, 1) > 0);
  } else {
    WARNING("thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(), rthc,
            (size_t)osal_getpid(), "wrong", state);
  }

  if (atomic_load32(&rthc_pending, mo_AcquireRelease) == 0) {
    TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, wake", osal_thread_self(), rthc, (size_t)osal_getpid());
    ENSURE(pthread_cond_broadcast(&rthc_cond) == 0);
  }

  TRACE("<< thread 0x%" PRIxPTR ", rthc %p", osal_thread_self(), rthc);
  /* Allow tail call optimization, i.e. gcc should generate the jmp instruction
   * instead of a call for pthread_mutex_unlock() and therefore CPU could not
   * return to current DSO's code section, which may be unloaded immediately
   * after the mutex got released. */
  pthread_mutex_unlock(&rthc_mutex);
#endif
}

/* The neighbors-check by the file identities (dev+inode on POSIX, volume-serial+file-index on
 * Windows) of the lck/dxb files:
 *  - a registered neighbor with the same lck-file is an in-process sibling and must be refused
 *    (MDBX_BUSY) by the caller unless the legacy multi-open is enabled or the neighbor is in
 *    the exclusive mode;
 *  - a registered neighbor with the same dxb-file but another/absent lck-file means the same
 *    database is opened through another pathname, i.e. without any mutual exclusion between
 *    these openings, and is refused unconditionally.
 * Must be called with rthc_lock() held. Note: the check is performed both before
 * the lck-file is opened/locked (by its pathname stat, with pending_lck_id zeroed/unknown) and
 * after the seize, since closing any descriptor of the lck-file releases all classic
 * (non-OFD) fcntl-locks of the whole process, thus a refused open must not open the lck at all. */
__cold int rthc_neighbor_check(MDBX_env *const env, MDBX_env **const out_neighbor) {
  *out_neighbor = nullptr;
  eASSERT0(env, osal_fileid_is_set(&env->dxb_fileid));
  /* The neighbors' dxb-fileids are formed before their rthc-registration, so
   * their visibility is ordered by the rthc_lock() of this check; the lck-fileid
   * is written after the registration, outside the mutex, and its visibility is
   * carried by the producer-fence/consumer-fence pair of its publication - the
   * consumer fence stands after the descriptor guard load in the loop below,
   * see the comment there and the lemma
   * `@anchor:lck-fileid-publication-ordering`
   * (docs/engineering/libmdbx-invariants/lemma-lck-fileid-publication-ordering.md). */
  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const scan = rthc_table[i].env;
    if (scan == env)
      continue;
    /* the dxb-fileid is formed before the rthc-registration */
    eASSERT0(env, osal_fileid_is_set(&scan->dxb_fileid));
    if (!osal_fileid_eq(&scan->dxb_fileid, &env->dxb_fileid))
      continue;
    const bool scan_has_lck = scan->lck_mmap.fd != INVALID_HANDLE_VALUE;
    /* The consumer fence of the lck-file publication: it stands after the
     * descriptor guard load above, ordering the guard against the lck-fileid
     * reads below - the fileid is published before the descriptor (the
     * producer side is lck_setup()'s fence between the fileid write and the
     * plain descriptor store), and without the fence a weakly-ordered leg may
     * service the fileid loads before the guard and read a stale/torn fileid
     * of an already published descriptor. On POSIX such a read is observable
     * only where the pending identity is unset (a just-created lck-file) or
     * differs from the opened file's one (the replaced-lck WARNING of
     * lck_setup()); on Windows there is no early pathname stat and the
     * window is every concurrent open: the pre-publication fileid is unset
     * for a fresh env, while a reused one (env_close() does not clear
     * lck_fileid, a re-open is allowed) carries its previous identity -
     * reuse only strengthens the fence. The lemma
     * `@anchor:lck-fileid-publication-ordering`
     * (docs/engineering/libmdbx-invariants/lemma-lck-fileid-publication-ordering.md) states the rule */
    /* @anchor: rthc-neighbor-check-lck-publication-fence */
    osal_fence_consumer();
    eASSERT0(env, !scan_has_lck || osal_fileid_is_set(&scan->lck_fileid));
    if (scan_has_lck && osal_fileid_is_set(&env->lck_fileid)) {
      /* both use lck-files: siblings iff the same lck-file, otherwise (one dxb-file with
       * different lck-files) there is no mutual exclusion between them */
      if (!osal_fileid_eq(&scan->lck_fileid, &env->lck_fileid))
        return MDBX_BUSY;
      *out_neighbor = scan;
    } else if (scan_has_lck || (env->flags & MDBX_EXCLUSIVE) != 0) {
      /* the neighbor holds an lck-file while ours is not formed yet (an opening via another
         pathname), or the exclusive opener must be alone instead of a second lck-less env */
      return MDBX_BUSY;
    }
    /* otherwise both are lck-less and conflict with nobody */
  }
  return MDBX_SUCCESS;
}

__cold int rthc_register(MDBX_env *const env) {
  TRACE(">> env %p, rthc_count %u, rthc_limit %u", __Wpedantic_format_voidptr(env), rthc_count, rthc_limit);

  int rc = MDBX_SUCCESS;
  for (size_t i = 0; i < rthc_count; ++i)
    if (unlikely(rthc_table[i].env == env)) {
      rc = MDBX_PANIC;
      goto bailout;
    }

  env->me_txkey = 0;
  if (unlikely(rthc_count == rthc_limit)) {
    rthc_entry_t *new_table =
        osal_realloc((rthc_table == rthc_table_static) ? nullptr : rthc_table, sizeof(rthc_entry_t) * rthc_limit * 2);
    if (unlikely(new_table == nullptr)) {
      rc = MDBX_ENOMEM;
      goto bailout;
    }
    if (rthc_table == rthc_table_static)
      memcpy(new_table, rthc_table, sizeof(rthc_entry_t) * rthc_limit);
    rthc_table = new_table;
    rthc_limit *= 2;
  }

  if ((env->flags & MDBX_NOSTICKYTHREADS) == 0) {
    rc = thread_key_create(&env->me_txkey);
    if (unlikely(rc != MDBX_SUCCESS))
      goto bailout;
    env->flags |= ENV_TXKEY;
  }

  rthc_table[rthc_count].env = env;
  TRACE("== [%i] = env %p, key %" PRIuPTR, rthc_count, __Wpedantic_format_voidptr(env), (uintptr_t)env->me_txkey);
  ++rthc_count;

bailout:
  TRACE("<< env %p, key %" PRIuPTR ", rthc_count %u, rthc_limit %u, rc %d", __Wpedantic_format_voidptr(env),
        (uintptr_t)env->me_txkey, rthc_count, rthc_limit, rc);
  return rc;
}

__cold static int rthc_drown(MDBX_env *const env) {
  const mdbx_pid_t current_pid = osal_getpid();
  int rc = MDBX_SUCCESS;
  MDBX_env *inprocess_neighbor = nullptr;
  if (likely(env->lck_mmap.fd != INVALID_HANDLE_VALUE && current_pid == env->pid)) {
    inprocess_neighbor = rthc_sibling_find(env);
    if (!inprocess_neighbor && env->lck_mmap.lck) {
      reader_slot_t *const begin = &env->lck_mmap.lck->rdt[0];
      reader_slot_t *const end = &env->lck_mmap.lck->rdt[env->max_readers];
      TRACE("== %s env %p pid %zd, readers %p ...%p, current-pid %zd", (current_pid == env->pid) ? "cleanup" : "skip",
            __Wpedantic_format_voidptr(env), (size_t)env->pid, __Wpedantic_format_voidptr(begin),
            __Wpedantic_format_voidptr(end), (size_t)current_pid);
      bool cleaned = false;
      for (reader_slot_t *slot = begin; slot < end; ++slot) {
        if (atomic_load_pid(&slot->pid, mo_Relaxed) == current_pid) {
          (void)atomic_cas32(&slot->pid, current_pid, 0);
          TRACE("== cleanup %p", __Wpedantic_format_voidptr(slot));
          cleaned = true;
        }
      }
      if (cleaned)
        atomic_store32(&env->lck_mmap.lck->rdt_refresh_flag, true, mo_Relaxed);
      if (env->registered_livepid && env->lck_mmap.fd != INVALID_HANDLE_VALUE) {
        int err = lck_livepid_clear(env);
        rc = rc ? rc : err;
      }
    }
    if (!inprocess_neighbor && lck_classic_chosen() && osal_fileid_is_set(&env->dxb_fileid)) {
      /* The lck-keyed search above sees only the neighbors with a published
       * lck descriptor, but the drop below is not keyed that way: under the
       * legacy multi-open a holder with its lck descriptor published
       * coexists with a without-lck sibling on the same data file (the
       * sibling's lck open genuinely failed - EACCES, a read-only
       * filesystem), and the close of this environment's dxb descriptor
       * drops the siblings' whole-file data-file locks the same way it drops
       * a with-lck neighbor's. Every neighbor is found by the dxb identity
       * - the restore of each one's form runs in lck_destroy() over the same
       * search - and this single-neighbor answer keys the ipc-drown skip and
       * the lck-restore; the sibling holds no locks of the lck-file (it has
       * no descriptor of it), so only the dxb restore applies - the
       * lck-restore there is gated by the neighbor's published descriptor.
       * The kind gates the search (lck_classic_chosen(), the plain read of
       * the one-shot word, no choice made): under the per-descriptor locks
       * and on Windows a close drops nothing of the siblings' locks, so the
       * search has nothing to repair there - and its non-null answer would
       * only skip the ipc-drown and the lck-file truncation the lck-keyed
       * search above keys, so those stay keyed on it alone. Before the
       * choice no lck_op() of the process has run, and there is nothing the
       * close could have dropped either. */
      /* @anchor: rthc-drown-lckless-neighbor-fallback */
      inprocess_neighbor = rthc_sibling_find_by_dxb(env, nullptr);
    }
  } else if (current_pid == env->pid && lck_classic_chosen() && osal_fileid_is_set(&env->dxb_fileid)) {
    /* The neighbor search above is gated by the lck-mmap, but the drop it
     * repairs is not: closing ANY descriptor of a file drops all the classic
     * (non-OFD) per-process locks of the process on that file, and both ways
     * here with no published lck descriptor - the cleanup of an open that
     * failed in lck_setup() after the dxb descriptor was opened, and the
     * close of a without-lck environment - close the lazy_fd below, dropping
     * the data-file locks of the in-process siblings with it. The cleanup of
     * the readers needs the lck-mmap, the neighbor search does not: the
     * neighbors are found by the dxb identity, which reaches those the
     * lck-keyed search cannot see, and lck_destroy() then restores every
     * found neighbor's data-file lock of the same shape the with-lck path
     * restores. A dying environment whose dxb identity never formed has
     * nothing to key the search on. The kind gates the search as at the
     * first branch (lck_classic_chosen()): without the classic locks in
     * force the close below drops nothing of the siblings', and there is
     * nothing for the search to hand to the restore. The search stays keyed
     * to the owner's process: after a fork the child drowns the inherited
     * registrations with current_pid != env->pid, and there are no
     * in-process neighbors of them in the child. */
    /* @anchor: rthc-drown-lckless-dxb-neighbor */
    inprocess_neighbor = rthc_sibling_find_by_dxb(env, nullptr);
  }
  int err = lck_destroy(env, inprocess_neighbor, current_pid);
  env->pid = 0;
  return rc ? rc : err;
}

__cold int rthc_remove(MDBX_env *const env) {
  TRACE(">>> env %p, key %zu, rthc_count %u, rthc_limit %u", __Wpedantic_format_voidptr(env), (uintptr_t)env->me_txkey,
        rthc_count, rthc_limit);

  int rc = MDBX_SUCCESS;
  if (likely(env->pid))
    rc = rthc_drown(env);

  for (size_t i = 0; i < rthc_count; ++i) {
    if (rthc_table[i].env == env) {
      if (--rthc_count > 0)
        rthc_table[i] = rthc_table[rthc_count];
      else if (rthc_table != rthc_table_static) {
        void *tmp = rthc_table;
        rthc_table = rthc_table_static;
        rthc_limit = RTHC_INITIAL_LIMIT;
        osal_free(tmp);
      }
      break;
    }
  }

  TRACE("<<< %p, key %zu, rthc_count %u, rthc_limit %u", __Wpedantic_format_voidptr(env), (uintptr_t)env->me_txkey,
        rthc_count, rthc_limit);
  return rc;
}

#if !defined(_WIN32) && !defined(_WIN64)
/* The list of the mutexes held by the forking thread, see osal_held_mutexes(). */
static void **rthc_fork_held;

/* Hold the mutexes over fork(), so that the child neither sees a half-updated
 * rthc table nor inherits a mutex locked by a thread that does not exist there. */
static bool rthc_fork_trylock(pthread_mutex_t *mutex) {
  const int rc = pthread_mutex_trylock(mutex);
  ENSURE(rc == 0 || rc == EBUSY);
  return rc == 0;
}

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
bool rthc_trylock(void) { return rthc_fork_trylock(&rthc_mutex); }
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

__cold static void rthc_beforefork(void) {
  /* Also each registered environment's own mutexes, so that the child does not inherit the table-handle registry or
   * the mapping half-updated by another thread. Order: rthc_mutex, then per environment dbi_lock before remap_lock
   * (a table creation under dbi_lock may grow the map), then debug_lock (any of them may log).
   * The locks are only tried, in this order, and on contention everything is released and tried again: nothing is
   * waited for while another of them is held. Waiting while holding rthc_mutex could deadlock, e.g. with a logger
   * (under debug_lock) or a slow-readers callback (under dbi_lock) that joins a thread whose exit (rthc_thread_dtor)
   * needs rthc_mutex. */
  for (unsigned attempt = 0;; ++attempt) {
    ENSURE(pthread_mutex_lock(&rthc_mutex) == 0);
    size_t locked = 0;
    while (locked < rthc_count) {
      MDBX_env *const env = rthc_table[locked].env;
      if (!rthc_fork_trylock(&env->dbi_lock))
        break;
      if (!rthc_fork_trylock(&env->remap_lock)) {
        ENSURE(pthread_mutex_unlock(&env->dbi_lock) == 0);
        break;
      }
      ++locked;
    }
    bool debug_lock_busy = false;
    if (locked == rthc_count) {
      if (rthc_fork_trylock(&globals.debug_lock)) {
        rthc_fork_held = osal_held_mutexes();
        return;
      }
      debug_lock_busy = true;
    }
    while (locked > 0) {
      MDBX_env *const env = rthc_table[--locked].env;
      ENSURE(pthread_mutex_unlock(&env->remap_lock) == 0);
      ENSURE(pthread_mutex_unlock(&env->dbi_lock) == 0);
    }
    ENSURE(pthread_mutex_unlock(&rthc_mutex) == 0);
    if (debug_lock_busy) {
      /* debug_lock lives as long as the library: wait for it while holding nothing */
      ENSURE(pthread_mutex_lock(&globals.debug_lock) == 0);
      ENSURE(pthread_mutex_unlock(&globals.debug_lock) == 0);
    } else if (attempt < 8)
      osal_yield();
    else {
      /* an environment's mutex is held for long (e.g. a sync or a resize): back off, up to 1 ms. The environment may
       * be closed meanwhile, so its mutex cannot be waited for without rthc_mutex. */
      const struct timespec pause = {0, (attempt < 18) ? 1000L << (attempt - 8) : 1000000L};
      nanosleep(&pause, nullptr);
    }
  }
}

__cold static void rthc_afterfork_parent(void) {
  ENSURE(pthread_mutex_unlock(&globals.debug_lock) == 0);
  for (size_t i = rthc_count; i > 0; --i) {
    MDBX_env *const env = rthc_table[i - 1].env;
    ENSURE(pthread_mutex_unlock(&env->remap_lock) == 0);
    ENSURE(pthread_mutex_unlock(&env->dbi_lock) == 0);
  }
  ENSURE(pthread_mutex_unlock(&rthc_mutex) == 0);
}

__cold void rthc_afterfork(void) {
  /* The child holds none of the mutexes of the forking thread: they are recorded under the parent's thread id. But musl
   * lets it inherit the list of them, and the next lock would go by the list to where they were: the ones below are
   * reinitialized, and the write lock is unmapped. */
  if (rthc_fork_held)
    *rthc_fork_held = rthc_fork_held /* an empty list refers to itself */;
  /* The child is a new process for the locking flavor as well: what it keeps
   * per process (the FUTEX flavor's stamp) is dropped here, before any
   * environment of the child can run. */
  lck_futex_afterfork();
  /* The child's only thread holds both mutexes, but they may be recorded under
   * the parent's thread id, so an error-checking mutex cannot be unlocked here:
   * reinitialize them, and the condition variable a parent's thread may wait on. */
  ENSURE(osal_fastmutex_init(&globals.debug_lock) == 0);
  ENSURE(pthread_mutex_init(&rthc_mutex, nullptr) == 0);
  ENSURE(pthread_cond_init(&rthc_cond, nullptr) == 0);
  VERBOSE("drown %d rthc entries", rthc_count);
  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const env = rthc_table[i].env;
    NOTICE("drown env %p", __Wpedantic_format_voidptr(env));
    /* The child's only thread holds the environment's own mutexes (see rthc_beforefork()), possibly recorded under
     * the parent's thread id: reinitialize them, as above. The write-lock owner recorded by another thread is stale:
     * a write txn of another thread is handed to this thread, so that mdbx_env_resurrect_after_fork() can abort it. */
    ENSURE(osal_fastmutex_init(&env->dbi_lock) == 0);
    ENSURE(osal_fastmutex_init(&env->remap_lock) == 0);
    if (env->basal_txn)
      env->basal_txn->owner = env->txn ? osal_thread_self() : 0;
    if (env->lck_mmap.lck)
      osal_munmap(&env->lck_mmap);
    /* the alias view, as the main mapping below: on the MADV_DONTFORK platforms it is already
     * absent in the child, so the destroy's munmap is a no-op there and what actually happens
     * is the bookkeeping's reset (the child must not hold a stale scrambled reference) */
    meta_rw_alias_destroy(env);
    if (env->dxb_mmap.base)
      dxb_munmap(env);
    env->lck = lckless_stub(env);
    rthc_drown(env);
  }
  if (rthc_table != rthc_table_static)
    osal_free(rthc_table);
  rthc_count = 0;
  rthc_table = rthc_table_static;
  rthc_limit = RTHC_INITIAL_LIMIT;
  /* the only thread of the child is still counted, if it was */
  rthc_pending.weak = rthc_thread_state == MDBX_THREAD_RTHC_COUNTED(&rthc_thread_state);
}
#endif /* ! Windows */

__cold void rthc_ctor(void) {
#if IS_WINDOWS
  InitializeCriticalSection(&rthc_critical_section);
#else
  ENSURE(pthread_atfork(rthc_beforefork, rthc_afterfork_parent, rthc_afterfork) == 0);
  ENSURE(pthread_key_create(&rthc_key, rthc_thread_dtor) == 0);
  TRACE("pid %d, &mdbx_rthc_key = %p, value 0x%x", osal_getpid(), __Wpedantic_format_voidptr(&rthc_key),
        (unsigned)rthc_key);
#endif
}

__cold void rthc_dtor(const mdbx_pid_t current_pid) {
  rthc_lock();
#if !defined(_WIN32) && !defined(_WIN64)
  uint64_t *rthc = pthread_getspecific(rthc_key);
  TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status 0x%08" PRIx64 ", left %d", osal_thread_self(),
        __Wpedantic_format_voidptr(rthc), (size_t)current_pid, rthc ? rthc_read(rthc) : ~UINT64_C(0),
        atomic_load32(&rthc_pending, mo_Relaxed));
  if (rthc) {
    const uint64_t sign_registered = MDBX_THREAD_RTHC_REGISTERED(rthc);
    const uint64_t sign_counted = MDBX_THREAD_RTHC_COUNTED(rthc);
    const uint64_t state = rthc_read(rthc);
    if (state == sign_registered && rthc_compare_and_clean(rthc, sign_registered)) {
      TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(),
            __Wpedantic_format_voidptr(rthc), (size_t)current_pid, "registered", state);
    } else if (state == sign_counted && rthc_compare_and_clean(rthc, sign_counted)) {
      TRACE("== thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(),
            __Wpedantic_format_voidptr(rthc), (size_t)current_pid, "counted", state);
      ENSURE(atomic_sub32(&rthc_pending, 1) > 0);
    } else {
      WARNING("thread 0x%" PRIxPTR ", rthc %p, pid %zd, self-status %s (0x%08" PRIx64 ")", osal_thread_self(),
              __Wpedantic_format_voidptr(rthc), (size_t)current_pid, "wrong", state);
    }
  }

  struct timespec abstime;
  ENSURE(clock_gettime(CLOCK_REALTIME, &abstime) == 0);
  abstime.tv_nsec += 1000000000l / 10;
  if (abstime.tv_nsec >= 1000000000l) {
    abstime.tv_nsec -= 1000000000l;
    abstime.tv_sec += 1;
  }
#if MDBX_DEBUG > 0
  abstime.tv_sec += 600;
#endif

  for (unsigned left; (left = atomic_load32(&rthc_pending, mo_AcquireRelease)) > 0;) {
    NOTICE("cleanup thread-local-dtors: pid %zd, pending %u, wait for...", (size_t)current_pid, left);
    const int rc = pthread_cond_timedwait(&rthc_cond, &rthc_mutex, &abstime);
    if (rc && rc != EINTR)
      break;
  }
  thread_key_delete(rthc_key);
#endif

  for (size_t i = 0; i < rthc_count; ++i) {
    MDBX_env *const env = rthc_table[i].env;
    if (env->pid != current_pid)
      continue;
    if (!env->lck_mmap.lck || env->lck_mmap.base == MAP_FAILED)
      continue;
    if (!(env->flags & ENV_TXKEY) || !env->lck_mmap.lck)
      continue;
    env->flags -= ENV_TXKEY;
    reader_slot_t *const begin = &env->lck_mmap.lck->rdt[0];
    reader_slot_t *const end = &env->lck_mmap.lck->rdt[env->max_readers];
    thread_key_delete(env->me_txkey);
    bool cleaned = false;
    for (reader_slot_t *slot = begin; slot < end; ++slot) {
      TRACE("== [%zi] = key %" PRIuPTR ", %p ... %p, rthc %p (%+i), "
            "rthc-pid %zi, current-pid %zi",
            i, (uintptr_t)env->me_txkey, __Wpedantic_format_voidptr(begin), __Wpedantic_format_voidptr(end),
            __Wpedantic_format_voidptr(slot), (int)(slot - begin), (size_t)slot->pid.weak, (size_t)current_pid);
      if (atomic_load_pid(&slot->pid, mo_Relaxed) == current_pid) {
        (void)atomic_cas32(&slot->pid, current_pid, 0);
        TRACE("== cleanup %p", __Wpedantic_format_voidptr(slot));
        cleaned = true;
      }
    }
    if (cleaned)
      atomic_store32(&env->lck->rdt_refresh_flag, true, mo_Relaxed);
  }

  rthc_limit = rthc_count = 0;
  if (rthc_table != rthc_table_static)
    osal_free(rthc_table);
  rthc_table = nullptr;
  rthc_unlock();

#if IS_WINDOWS
  DeleteCriticalSection(&rthc_critical_section);
#else
  /* LY: yielding a few timeslices to give a more chance
   * to racing destructor(s) for completion. */
  workaround_glibc_bug21031();
#endif
}
