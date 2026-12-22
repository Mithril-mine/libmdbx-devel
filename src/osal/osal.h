/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
///
/// https://en.wikipedia.org/wiki/Operating_system_abstraction_layer

#pragma once

#include "../essentials.h"

#if IS_WINDOWS
#include "windows/public.h"
#else
#include "posix/public.h"
#endif /* IS_WINDOWS */

/*----------------------------------------------------------------------------*/
/* Memory/Compiler barriers, cache coherence */

#if __has_include(<sys/cachectl.h>)
#include <sys/cachectl.h>
#elif defined(__mips) || defined(__mips__) || defined(__mips64) || defined(__mips64__) || defined(_M_MRX000) ||        \
    defined(_MIPS_) || defined(__MWERKS__) || defined(__sgi)
/* MIPS should have explicit cache control */
#include <sys/cachectl.h>
#endif

MDBX_MAYBE_UNUSED static inline void osal_fence_full(void) {
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_thread_fence(memory_order_seq_cst);
#elif defined(__ATOMIC_SEQ_CST)
#ifdef __clang__
  __c11_atomic_thread_fence(__ATOMIC_SEQ_CST);
#else
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
#elif defined(__clang__) || defined(__GNUC__)
  __sync_synchronize();
#elif IS_WINDOWS
  MemoryBarrier();
#elif defined(__INTEL_COMPILER) /* LY: Intel Compiler may mimic GCC and MSC */
#if defined(__ia32__)
  _mm_mfence();
#else
  __mf();
#endif
#elif defined(__SUNPRO_C) || defined(__sun) || defined(sun)
  __machine_rw_barrier();
#elif (defined(_HPUX_SOURCE) || defined(__hpux) || defined(__HP_aCC)) && (defined(HP_IA64) || defined(__ia64))
  _Asm_mf();
#elif defined(_AIX) || defined(__ppc__) || defined(__powerpc__) || defined(__ppc64__) || defined(__powerpc64__)
  __lwsync();
#else
#error "Could not guess the kind of compiler, please report to us."
#endif
}

/* A consumer (acquire-side) fence: no later load/store may be reordered
 * before the prior reads. Must be applied after the access being ordered. */
MDBX_MAYBE_UNUSED static inline void osal_fence_consumer(void) {
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_thread_fence(memory_order_acquire);
#elif defined(__ATOMIC_ACQUIRE) && (defined(__clang__) || defined(__GNUC__))
#ifdef __clang__
  __c11_atomic_thread_fence(__ATOMIC_ACQUIRE);
#else
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
#elif defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
  /* TSO: acquire ordering only requires the compiler barrier */
  _ReadWriteBarrier();
#else
  osal_fence_full();
#endif
}

/* A producer (release-side) fence: no earlier load/store may be reordered
 * after the subsequent writes. Must be applied before the access being
 * ordered. */
MDBX_MAYBE_UNUSED static inline void osal_fence_producer(void) {
#ifdef MDBX_HAVE_C11ATOMICS
  atomic_thread_fence(memory_order_release);
#elif defined(__ATOMIC_RELEASE) && (defined(__clang__) || defined(__GNUC__))
#ifdef __clang__
  __c11_atomic_thread_fence(__ATOMIC_RELEASE);
#else
  __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
#elif defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
  /* TSO: release ordering only requires the compiler barrier */
  _ReadWriteBarrier();
#else
  osal_fence_full();
#endif
}

/*----------------------------------------------------------------------------*/
/* system-depended definitions */

#if __GLIBC_PREREQ(2, 12) || defined(__FreeBSD__) || defined(malloc_usable_size)
#define osal_malloc_usable_size(ptr) malloc_usable_size(ptr)
#elif defined(__APPLE__)
#define osal_malloc_usable_size(ptr) malloc_size(ptr)
#elif defined(_MSC_VER) && !MDBX_WITHOUT_MSVC_CRT
#define osal_malloc_usable_size(ptr) _msize(ptr)
#endif /* osal_malloc_usable_size */

/*> dist-cutoff-begin */
#if defined(MDBX_PROBES)
/* --- probe-bus allocation interception (dev-only) ---------------------------
 * Redirect allocations through the probe-bus so tests can deterministically
 * inject ENOMEM/allocation failures. The *_raw aliases defined above are the
 * concrete platform allocators used by the probe-bus itself to avoid infinite
 * recursion. See docs/engineering/probe-bus.md and the mprobe block in
 * logging_and_debug.h. */
#ifndef MDBX_MPROBE_CAT_
#define MDBX_MPROBE_CAT_(a, b) a##b
#endif
#ifndef MDBX_MPROBE_CAT
#define MDBX_MPROBE_CAT(a, b) MDBX_MPROBE_CAT_(a, b)
#endif
#ifndef MDBX_MPROBE_STR_
#define MDBX_MPROBE_STR_(x) #x
#endif
#ifndef MDBX_MPROBE_STR
#define MDBX_MPROBE_STR(x) MDBX_MPROBE_STR_(x)
#endif
#ifndef MDBX_MPROBE_VAR
#define MDBX_MPROBE_VAR(base) MDBX_MPROBE_CAT(base, __LINE__)
#endif
#ifndef MDBX_MPROBE_AT
#define MDBX_MPROBE_AT __FILE__ ":" MDBX_MPROBE_STR(__LINE__)
#endif
LIBMDBX_API void *mprobe_alloc(size_t bytes, const char *site);
LIBMDBX_API void *mprobe_realloc(void *ptr, size_t bytes, const char *site);
LIBMDBX_API void *mprobe_calloc(size_t nelem, size_t size, const char *site);
#undef osal_malloc
#undef osal_realloc
#undef osal_calloc
#define osal_malloc(bytes) mprobe_alloc((bytes), MDBX_MPROBE_AT)
#define osal_realloc(ptr, bytes) mprobe_realloc((ptr), (bytes), MDBX_MPROBE_AT)
#define osal_calloc(nelem, size) mprobe_calloc((nelem), (size), MDBX_MPROBE_AT)
#endif /* defined(MDBX_PROBES) */
/*< dist-cutoff-end */

#ifndef osal_strdup
LIBMDBX_API char *osal_strdup(const char *str);
#endif

#ifndef osal_alloca
#define osal_alloca(size) alloca(size)
#endif /* osal_alloca */

/*----------------------------------------------------------------------------*/
/* OS abstraction layer stuff */

MDBX_MAYBE_UNUSED static inline bool osal_yield(void) {
#if IS_WINDOWS
  return SleepEx(0, true) == WAIT_IO_COMPLETION;
#else
  return sched_yield() != 0;
#endif
}

typedef struct osal_mmap {
  union {
    void *base;
    struct shared_lck *lck;
  };
  mdbx_filehandle_t fd;
  size_t limit;   /* mapping length, but NOT a size of file nor DB */
  size_t current; /* mapped region size, i.e. the size of file and DB */
  uint64_t filesize /* in-process cache of a file size */;
#if IS_WINDOWS
  HANDLE section; /* memory-mapped section handle */
#endif
} osal_mmap_t;

#ifndef MDBX_HAVE_PWRITEV
#if IS_WINDOWS

#define MDBX_HAVE_PWRITEV 0

#elif defined(__ANDROID_API__)

#if __ANDROID_API__ < 24
/* https://android-developers.googleblog.com/2017/09/introducing-android-native-development.html
 * https://android.googlesource.com/platform/bionic/+/master/docs/32-bit-abi.md */
#define MDBX_HAVE_PWRITEV 0
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS != MDBX_WORDBITS
#error "_FILE_OFFSET_BITS != MDBX_WORDBITS and __ANDROID_API__ < 24"
#elif defined(__FILE_OFFSET_BITS) && __FILE_OFFSET_BITS != MDBX_WORDBITS
#error "__FILE_OFFSET_BITS != MDBX_WORDBITS and __ANDROID_API__ < 24"
#endif
#else
#define MDBX_HAVE_PWRITEV 1
#endif

#elif defined(__APPLE__) || defined(__MACH__) || defined(_DARWIN_C_SOURCE)

#if defined(MAC_OS_X_VERSION_MIN_REQUIRED) && defined(MAC_OS_VERSION_11_0) &&                                          \
    MAC_OS_X_VERSION_MIN_REQUIRED >= MAC_OS_VERSION_11_0
/* FIXME: add checks for IOS versions, etc */
#define MDBX_HAVE_PWRITEV 1
#else
#define MDBX_HAVE_PWRITEV 0
#endif

#elif defined(_SC_IOV_MAX) || (defined(IOV_MAX) && IOV_MAX > 1)
#define MDBX_HAVE_PWRITEV 1
#else
#define MDBX_HAVE_PWRITEV 0
#endif
#endif /* MDBX_HAVE_PWRITEV */

/* The pwritev2() availability (the owner's directive for the data path:
 * on Linux every data-path write goes through pwritev2() when available,
 * the RWF flags carrying the batch's durability per the mode, a single
 * runtime latch on EOPNOTSUPP/ENOSYS falling back to the plain write plus
 * the explicit flush). The libc wrapper exists since glibc 2.26 (the same
 * feature-test shape as the copy_file_range ladder of options.h; preface.h
 * defines _GNU_SOURCE on Linux unless it is disabled), on bionic since
 * API 28. The platforms without it keep the write-through dsync descriptor
 * of the master shape. The __GLIBC_PREREQ() token is probed only inside a
 * __GLIBC__-nested group: an undefined function-like macro inside #if is
 * a parse error, not a zero. */
#ifndef MDBX_HAVE_PWRITEV2
#if defined(__ANDROID_API__)
#if __ANDROID_API__ >= 28
#define MDBX_HAVE_PWRITEV2 1
#else
#define MDBX_HAVE_PWRITEV2 0
#endif /* __ANDROID_API__ >= 28 */
#elif defined(__linux__) || defined(__gnu_linux__)
/* the wrapper is declared only under __USE_GNU (preface.h defines _GNU_SOURCE
 * unless the MDBX_DISABLE_GNU_SOURCE option disabled it) */
#if defined(_GNU_SOURCE) && defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 26)
#define MDBX_HAVE_PWRITEV2 1
#else
#define MDBX_HAVE_PWRITEV2 0
#endif /* __GLIBC_PREREQ(2, 26) */
#else
#define MDBX_HAVE_PWRITEV2 0
#endif /* _GNU_SOURCE && __GLIBC__ */
#else
#define MDBX_HAVE_PWRITEV2 0
#endif /* Linux/bionic */
#endif /* MDBX_HAVE_PWRITEV2 */

/* The sync_file_range() availability (the owner's concept for the
 * NOMETASYNC mode, 22.12: one operation per commit - the writeback hint
 * from offset zero covering the data pages and the meta pages, the
 * temporal separation carrying the order behind the STEADY sign). The
 * libc wrapper exists in glibc (2.6+) under _GNU_SOURCE; bionic lacks the
 * declaration even with _GNU_SOURCE (the Android legs' lesson), so the
 * gate is the glibc-prereq shape of the pwritev2() ladder above. The
 * platforms without it serve the shape by the blocking sync legs (master's
 * shapes, the fallback the refusal swaps to). */
#ifndef MDBX_HAVE_SYNC_FILE_RANGE
#if defined(__linux__) || defined(__gnu_linux__)
#if defined(_GNU_SOURCE) && defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 6)
#define MDBX_HAVE_SYNC_FILE_RANGE 1
#else
#define MDBX_HAVE_SYNC_FILE_RANGE 0
#endif /* __GLIBC_PREREQ(2, 6) */
#else
#define MDBX_HAVE_SYNC_FILE_RANGE 0
#endif /* _GNU_SOURCE && __GLIBC__ */
#else
#define MDBX_HAVE_SYNC_FILE_RANGE 0
#endif /* Linux */
#endif /* MDBX_HAVE_SYNC_FILE_RANGE */

typedef struct ior_item {
#if IS_WINDOWS
  OVERLAPPED ov;
#define ior_sgv_gap4terminator 1
#define ior_sgv_element FILE_SEGMENT_ELEMENT
#else
  size_t offset;
#if MDBX_HAVE_PWRITEV
  size_t sgvcnt;
#define ior_sgv_gap4terminator 0
#define ior_sgv_element struct iovec
#endif /* MDBX_HAVE_PWRITEV */
#endif /* !Windows */
  union {
    MDBX_val single;
#if defined(ior_sgv_element)
    ior_sgv_element sgv[1 + ior_sgv_gap4terminator];
#endif /* ior_sgv_element */
  };
} ior_item_t;

typedef struct osal_ioring {
  unsigned slots_left;
  unsigned allocated;
#if IS_WINDOWS
#define IOR_STATE_LOCKED 1
  HANDLE overlapped_fd;
  unsigned pagesize;
  unsigned last_sgvcnt;
  size_t last_bytes;
  uint8_t direct, state, pagesize_ln2;
  unsigned event_stack;
  HANDLE *event_pool;
  volatile LONG async_waiting;
  volatile LONG async_completed;
  HANDLE async_done;

#define ior_last_sgvcnt(ior, item) (ior)->last_sgvcnt
#define ior_last_bytes(ior, item) (ior)->last_bytes
#elif MDBX_HAVE_PWRITEV
  unsigned last_bytes;
#define ior_last_sgvcnt(ior, item) (item)->sgvcnt
#define ior_last_bytes(ior, item) (ior)->last_bytes
#else
#define ior_last_sgvcnt(ior, item) (1)
#define ior_last_bytes(ior, item) (item)->single.iov_len
#endif /* !Windows */
  ior_item_t *last;
  ior_item_t *pool;
  char *boundary;
} osal_ioring_t;

MDBX_MAYBE_UNUSED static inline mdbx_pid_t osal_getpid(void) {
  STATIC_ASSERT(sizeof(mdbx_pid_t) <= sizeof(uint32_t));
#if IS_WINDOWS
  return GetCurrentProcessId();
#else
  STATIC_ASSERT(sizeof(pid_t) <= sizeof(uint32_t));
  return getpid();
#endif
}

MDBX_MAYBE_UNUSED static inline uintptr_t osal_thread_self(void) {
  mdbx_tid_t thunk;
  STATIC_ASSERT(sizeof(uintptr_t) >= sizeof(thunk));
#if IS_WINDOWS
  thunk = GetCurrentThreadId();
#else
  thunk = pthread_self();
#endif
  return (uintptr_t)thunk;
}

/*----------------------------------------------------------------------------*/
/* Futex-like wait-on-address primitives for the MDBX_LOCKING_FUTEX flavor.
 * The generic robust-mutex mechanics live in src/lck-futex.c; these are the
 * per-OS bindings, implemented in src/osal/posix/osal-futex.c (macOS 14.4+
 * via os_sync_wait_on_address, other OSes are the future arms).
 * The declarations follow the definitions: on Windows the binding file is
 * not compiled at all, and no C++ TU defines these (in the amalgamated/alloy
 * builds MDBX_INTERNAL is static, so a declaration without a definition is
 * a -Werror). */
#if !IS_WINDOWS && !defined(__cplusplus)

/** \brief Whether the wait-on-address binding is usable on this host.
 * The primitives may be weak-imported (macOS), so the resolved flavor could
 * run on a host without the kernel support: then the environment creation
 * fails with MDBX_ENOSYS instead of hanging. */
MDBX_INTERNAL bool osal_futex_usable(void);

/** \brief Blocks the calling thread until the 64-bit value at `addr` differs
 * from `value`, or another thread/process wakes the address, or the timeout
 * expires. The timeout must be at least one nanosecond. volatile marks the
 * word the kernel may change behind our back.
 * \param shared  whether the word is shared between the processes (the
 *   mapping of the lck-file) or is private to this process (the lck-less
 *   stub): the binding picks the matching mode, and every wait and wake of
 *   one address must agree on it.
 * \return 0 when the wait has been left before the timeout (woken, or the
 *   value differs already - the caller must re-read the word in any case),
 *   ETIMEDOUT at the expiry, otherwise an errno-like code (EINTR for spurious
 *   wakeups, ENOMEM/EFAULT for the transient early returns of a low-memory
 *   host, ENOSYS when unavailable). */
MDBX_INTERNAL int osal_futex_wait(volatile void *addr, uint64_t value, uint64_t timeout_ns, bool shared);

/** \brief Wakes all threads/processes waiting on the 8-byte word at `addr`
 * (the wake must match the wait's address, size and `shared` mode).
 * Silently does nothing when nobody is waiting. */
MDBX_INTERNAL void osal_futex_wake_all(volatile void *addr, bool shared);

#endif /* !IS_WINDOWS && !__cplusplus */

/* The identity of a file: on POSIX the dev+inode pair from fstat()/stat(), on Windows the volume
 * serial number with the file index from BY_HANDLE_FILE_INFORMATION. A zeroed structure denotes
 * "not set/unknown". Note: this is a system-level identity of the given file, but NOT a content
 * identity: a copy/backup of a database has another fileid, and a hardlink shares it. */
typedef struct osal_fileid {
  uint64_t a, b;
} osal_fileid_t;

MDBX_NOTHROW_PURE_FUNCTION MDBX_MAYBE_UNUSED static inline bool osal_fileid_eq(const osal_fileid_t *a,
                                                                               const osal_fileid_t *b) {
  return a->a == b->a && a->b == b->b;
}
MDBX_NOTHROW_PURE_FUNCTION MDBX_MAYBE_UNUSED static inline bool osal_fileid_is_set(const osal_fileid_t *id) {
  return id->a || id->b;
}

/*----------------------------------------------------------------------------*/
/* The I/O dispatch: the `osal_io_t` table between the engine's data path and
 * the platform primitives. See the io-dispatch.md design record (the
 * engineering documentation of the I/O dispatch rework, issue 1015) for
 * the design, and docs/engineering/libmdbx-invariants.md for the dispatch
 * lemma. */

/* The flush-policy positions of the runtime option (the values 0..4 the
 * `MDBX_opt_flush_policy` option takes). The explicit positions are honoured
 * verbatim, `auto` resolves from the capability snapshot by the first-match
 * order of io-dispatch.md. */
enum osal_flush_policy {
  FLUSH_POLICY_DEFINITELY_NO = 0, /* the user's verdict: flushes unneeded, honoured verbatim */
  FLUSH_POLICY_PROBABLY_NO = 1,   /* engine-tilted against flushing */
  FLUSH_POLICY_AUTO = 2,          /* detect from the storage/power probes */
  FLUSH_POLICY_PROBABLY_YES = 3,  /* engine-tilted towards flushing */
  FLUSH_POLICY_DEFINITELY_YES = 4 /* force the durable modes' flush usage, probes ignored */
};

/* Tristate answers of the stage-1 probes: a failure, a missing file or an
 * unknown answer is OSAL_TRIT_UNKNOWN, which never changes behaviour. */
enum osal_trit { OSAL_TRIT_NO = 0, OSAL_TRIT_YES = 1, OSAL_TRIT_UNKNOWN = 2 };

/* The capability snapshot of the storage target and the power source, as the
 * stage-1 probe set produces it (io-dispatch.md design record, the staged
 * plan). `distrust` marks the transports whose optimistic cache answers must
 * not be trusted (USB bridges, RAID/DM stacks, VM backends). */
typedef struct osal_io_caps {
  uint8_t volatile_cache;  /* trit: the device's volatile write cache present */
  uint8_t flush_effective; /* trit: a flush persists beyond the write itself */
  bool ram_backed;         /* the target holds no data beyond the RAM's lifetime */
  bool on_battery;         /* the power source is a discharging battery now */
  bool ups;                /* the power source is an UPS ("AC may vanish") */
  bool distrust;           /* optimistic cache answers must not be trusted */
  bool media_rotational;   /* advisory: rotational media detected */
  bool probed;             /* the snapshot was actually taken */
} osal_io_caps_t;

/* The resolution of select(policy, snapshot): how the flush points treat the
 * durability-mode flush requests. The MAYBE outcome is the `probably-no`
 * resolution (the battery rule) - stage 1 serves it exactly as AS_MODE, the
 * leaning is a later stage's business. */
enum osal_flush_resolution {
  OSAL_FLUSH_RESOLVED_NEVER = 0,  /* flush requests are served as no-ops */
  OSAL_FLUSH_RESOLVED_MAYBE = 1,  /* the engine leans against flushing */
  OSAL_FLUSH_RESOLVED_AS_MODE = 2 /* flush per the durability mode, as today */
};

/* The merged commit-tail point (the io-dispatch.md design record, the
 * PR B.1 rework): the commit's three tail actions - the order of the data
 * before the meta, the meta write, the post-meta durability - served by
 * ONE dispatch call. The engine names the moment and passes the narrow
 * inputs; the meta-write mechanics (the sign application, the WRITEMAP
 * stores, the alias, the pwrite pair, the undo) belong to the engine and
 * come back as the callbacks below; the implementation serves the shapes
 * by the platform's syscalls directly, with the fault sites of every
 * internal step preserved (the injection granularity is the tests'
 * oracle). The ordering of the data before the meta write is this point's
 * structural property (the invariant I1): the point calls the meta-write
 * callback between its order and durability steps, so no caller shape can
 * sign or write a meta over unordered data. */
struct meta;
struct troika;
typedef struct osal_io_commit {
  unsigned flags;       /* the commit's durability mode (dxb_sync_locked()'s argument) */
  struct meta *pending; /* the image to sign and write */
  struct meta *target;  /* the destination meta page */
  /* the saved old image for the failure undo, nullptr when the transport
   * has nothing to undo (the WRITEMAP stores) */
  const struct meta *undo;
  struct meta *alias; /* the decoded rw-alias of the target, or nullptr */
  /* The sign action of the commit (decided before the point, applied by
   * the meta_write callback between the point's order and durability
   * steps). The sign follows the order guarantee - the owner's concept of
   * 22.12: with the write order preserved the reader either does not see
   * the new meta, or sees it with its data intact; without the guarantee
   * the meta signs WEAK, never steady. STEADY: the guarantee holds - the
   * dispatch's barrier for the durable shape, the write-through natural
   * order when nothing is unsynced, the NOMETASYNC push's temporal
   * separation - and the durability accounting resets. KEEP: the
   * single-page NOMETASYNC shortcut rides the pending's own sign (no op,
   * no accounting change). WEAK: no guarantee (the weak-tail modes, or the
   * user's definitely-no verdict having taken the order step away) - the
   * unsynced accounting keeps growing. The survey's RAM-backed proof never
   * changes the sign: persistence is impossible there, the order question
   * is vacuous and the steady sign stays (the crash-unroll covers). */
#define OSAL_SIGN_STEADY 0
#define OSAL_SIGN_KEEP 1
#define OSAL_SIGN_WEAK 2
  unsigned sign_action;
  bool order;       /* the order step is required (the data must reach storage first) */
  bool head_target; /* the destination is the head meta (the re-commit shape) */
  /* the already-steady skip (a re-commit of the head's own txnid that
   * needs no write): the point still pays the order step and the callback
   * still signs the image (with the steady accounting reset), and the
   * write plus the post-meta durability are skipped - exactly the master's
   * order, whose step-1 flush preceded the skip notice */
  bool skip_write;
  /* the bytes of the data extent the order step flushes (the mapped
     transport's range); zero when order is false */
  size_t order_bytes;
  /* Whether the commit's shape owes the post-meta durability op (the
     durable shape over the lazy meta handle): the per-commit product of
     the auto-sync upgrade (the mode bits are the preparation's, the
     implementation consumes the decision, not the mode flags). */
  bool meta_durability;
  /* The engine's completion of the commit: the coherency check of the
   * written meta, the meta_sync_txnid store, the troika tap with the
   * writing-txn chain's refresh and the shrink's resize (the preparation's
   * `shrink_pages` decision) - everything of dxb_sync_locked() that is
   * logically unrelated to I/O, consumed by the implementation after its
   * durability step succeeds (never on the skip, never on a failure). */
  int (*done)(MDBX_env *env, const struct osal_io_commit *req);
  /* the commit's destination troika (the completion's writer-chain
     refresh writes it back), and the preparation's shrink decision */
  struct troika *troika;
  size_t shrink_pages;
  /* The engine's meta-write mechanics: the sign application and the
   * transport of the meta image, with its own fault sites and the
   * write-failure undo. Called back by the point between its order and
   * durability steps. */
  int (*meta_write)(MDBX_env *env, const struct osal_io_commit *req);
  /* The engine's undo of an already-written meta: the durability step's
   * failure path of the fd transports. Best-effort, as the write-failure
   * undo inside the callback. */
  void (*meta_undo)(MDBX_env *env, const struct osal_io_commit *req);
} osal_io_commit_t;

/* The dispatch table: one entry per semantic I/O moment of the data path,
 * filled by env_io_configure(), read by the engine. Grade-free by
 * contract: the engine names the MOMENT and passes narrow parameters, the
 * implementation derives its own request shape from the environment state
 * - the mode flags, the file's growth against the steady checkpoint - and
 * serves it by the platform's syscalls directly; the primitive choice, the
 * handles, the capability branches and the flush-policy skip decision are the
 * implementation's own business. */
typedef struct osal_io {
  /* the commit's data batch: the iov is engine-built, osal writes it through
   * the handle of its choice and accounts the pgops writes itself */
  int (*write_pages)(MDBX_env *env, iov_ctx_t *ctx);
  /* one write into the meta region of the environment's datafile (a whole
   * meta image, a sign, or the identity erasure); the write-through handle
   * is osal's choice */
  int (*write_meta)(MDBX_env *env, const void *buf, size_t bytes, uint64_t offset);
  /* the order point of the presync (env_sync()'s presync rides it; the
   * commit's own order step lives inside the commit finale below) */
  int (*flush_after_data)(MDBX_env *env);
  /* the commit finale: the step before the meta update (the order of the
   * data), the meta update itself (through the engine's callback) and the
   * step after it (the post-meta durability, then the engine's completion
   * callback) - ONE entry, see osal_io_commit_t above. A set of
   * implementations per durability-mode x platform capabilities, selected
   * by the configure (the transport legs, the build's mapped/writeout
   * capability) and swappable per the fallback pattern. */
  int (*commit)(MDBX_env *env, const osal_io_commit_t *req);
  /* the no-lock kicks of the mapped transport: the spill's and the
   * resize's writeback begins */
  int (*kick)(MDBX_env *env, size_t length_pages);
  /* The NOMETASYNC commit's one operation (the owner's concept of 22.12):
   * the writeback push from offset zero covering the data pages AND the
   * meta pages written before it - data(N) is pushed by commit N's op,
   * meta(N) by commit N+1's one, the temporal separation is the order
   * guarantee behind the STEADY sign. The push is a hint, not a flush
   * request: the durability modes' flush positions leave it in place, and
   * the survey's RAM-backed proof turns it into a no-op (the order
   * question is vacuous there, the steady sign stays). Null when the
   * platform has no flush-free push for the shape - the standard order
   * legs serve it then (master's shapes); on a refusal the entry swaps to
   * the blocking implementation (the pointer-swap fallback pattern, no
   * capability flags). */
  int (*commit_push)(MDBX_env *env, size_t bytes);
  /* the checkpoint-class whole-file durability flush (the recovery meta
   * sync, the wipe, the override) */
  int (*flush_whole)(MDBX_env *env);
  /* growth/truncation of the environment's datafile */
  int (*set_size)(MDBX_env *env, uint64_t bytes);
  /* the WRITEMAP leg's mapping flush of a range */
  int (*msync_range)(MDBX_env *env, size_t bytes);
  /* The environment's flush server (the ioapi traits' consumption, the
   * pointer-swap fallback pattern): the implementation that serves the
   * env's own flush requests by the platform's primitives - the granular
   * one where the platform has it (Windows' NtFlushBuffersFileEx), the
   * blocking classifier elsewhere. The first refusal of the granular call
   * swaps the entry to the full-flush implementation (the dispatch tables
   * latch the per-volume capability by the entry's identity, issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1004 - a
   * known-rejected request is not repeated, no capability flags); the
   * foreign-fd flushes (the copies) bypass the entry and consult nothing.
   * Carried across the re-selections as the environment's own evidence. */
  int (*flush_leg)(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade);
  /* The environment's data-path write (the same fallback pattern): the
   * pwritev2() leg where the libc provides it (the RWF_DSYNC flag carries
   * the write-through shape), the plain write elsewhere; a refusal
   * (EOPNOTSUPP/ENOSYS) swaps the entry to the plain-write implementation
   * that keeps the batch's durability by its own explicit flush. Carried
   * across the re-selections likewise. */
  int (*dxb_write)(MDBX_env *env, mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt, uint64_t offset,
                   bool writethrough);
  /* The provisioned handles of the open-mode boundary (osal-owned, filled
   * by the provisioning at the open - the env level's decisions, the osal
   * handle work): the write-through (dsync) descriptor, the handle the
   * meta-region writes go through, and whether the overlapped descriptor
   * was opened for the direct gather-writes. The lifecycle is osal's -
   * osal_io_shutdown() retracts any prefix of the provisioning sequence
   * (the gh0317 lesson). */
  mdbx_filehandle_t dsync_fd, fd4meta;
  bool overlapped_direct;
  /* the settled file position the provisioning parks every handle at */
  uint64_t parking_offset;
  /* the open request's parameter: whether the open may create the datafile
     (the open call's `mode` argument is non-zero) - the provisioning
     consults it where the legacy code did */
  bool creatable;
  /* osal state: the capability snapshot, the policy and its resolution */
  osal_io_caps_t caps;
  uint8_t flush_policy;   /* the option's position, see enum osal_flush_policy */
  uint8_t flush_resolved; /* select()'s outcome, see enum osal_flush_resolution */
} osal_io_t;

/* The re-selection entries of the dispatch table, see io-dispatch.md: at
 * the open (after the handles are provisioned) and on a flush-option
 * change. The evidence-driven re-selection (a refused capability's
 * fallback) is the stage-2 producer's entry - no stage-1 caller passes it.
 * The configure's orchestration is the env level's (env_io_configure(),
 * src/env-io.c, declared in src/proto.h); the reasons stay here beside the
 * type. */
#define OSAL_IO_CONFIGURE_OPEN 1
#define OSAL_IO_CONFIGURE_POLICY 2

/* The provisioning's narrow request (the env level's decisions, the osal
 * entry's handle work): which handles the open-mode boundary wants. The
 * platform-flavoured fields (the overlapped descriptor and its direct
 * gather-writes decision, the EXCLUSIVE skip) are computed by the env
 * level's mode-flag math and applied by the osal entry where they mean
 * anything - no platform cut crosses this boundary. */
typedef struct osal_io_provision {
  /* the open may create the datafile (the open call's `mode` is non-zero) */
  bool creatable;
  bool durable_iopath;       /* the overlapped write-through descriptor is wanted */
  bool overlapped_direct;    /* its direct gather-writes flavour (the env read the header) */
  bool want_dsync;           /* open the write-through (dsync) descriptor */
  bool dsync4meta;           /* the meta-region writes go through the dsync descriptor */
  bool dsync_skip_exclusive; /* EXCLUSIVE without the fast path skips the dsync one */
} osal_io_provision_t;

/* The stage-1 probes' whole-set budget at the open (io-dispatch.md, the
 * staged plan): every individual probe is a non-blocking read, syscall or
 * documented property query. */
#define OSAL_IO_PROBE_BUDGET_MS 50

#ifndef __cplusplus
MDBX_INTERNAL int osal_fileid_by_path(const pathchar_t *pathname, osal_fileid_t *id);
MDBX_INTERNAL int osal_fileid_by_fd(mdbx_filehandle_t fd, osal_fileid_t *id);

/* Actually this is not ioring for now, but on the way. */
MDBX_INTERNAL int osal_ioring_create(osal_ioring_t *
#if IS_WINDOWS
                                     ,
                                     bool enable_direct, mdbx_filehandle_t overlapped_fd
#endif /* Windows */
);
MDBX_INTERNAL int osal_ioring_resize(osal_ioring_t *, size_t items);
MDBX_INTERNAL void osal_ioring_destroy(osal_ioring_t *);
MDBX_INTERNAL void osal_ioring_reset(osal_ioring_t *);
MDBX_INTERNAL int osal_ioring_add(osal_ioring_t *ctx, const size_t offset, void *data, const size_t bytes);
typedef struct osal_ioring_write_result {
  int err;
  unsigned wops;
} osal_ioring_write_result_t;
MDBX_INTERNAL osal_ioring_write_result_t osal_ioring_write(MDBX_env *env, osal_ioring_t *ior, mdbx_filehandle_t fd,
                                                           bool writethrough);

MDBX_INTERNAL void osal_ioring_walk(osal_ioring_t *ior, iov_ctx_t *ctx,
                                    void (*callback)(iov_ctx_t *ctx, size_t offset, void *data, size_t bytes));

MDBX_MAYBE_UNUSED static inline unsigned osal_ioring_left(const osal_ioring_t *ior) { return ior->slots_left; }

MDBX_MAYBE_UNUSED static inline unsigned osal_ioring_used(const osal_ioring_t *ior) {
  return ior->allocated - ior->slots_left;
}

MDBX_MAYBE_UNUSED static inline int osal_ioring_prepare(osal_ioring_t *ior, size_t items, size_t bytes) {
  items = (items > 32) ? items : 32;
#if IS_WINDOWS
  if (ior->direct) {
    const size_t npages = bytes >> ior->pagesize_ln2;
    items = (items > npages) ? items : npages;
  }
#else
  (void)bytes;
#endif
  items = (items < 65536) ? items : 65536;
  if (likely(ior->allocated >= items))
    return MDBX_SUCCESS;
  return osal_ioring_resize(ior, items);
}

#if IS_WINDOWS
MDBX_INTERNAL HANDLE ior_get_event(osal_ioring_t *ior);
MDBX_INTERNAL void ior_put_event(osal_ioring_t *ior, HANDLE event);
#endif

/*----------------------------------------------------------------------------*/
/* libc compatibility stuff */

#if (defined(__GLIBC__) && __GLIBC_PREREQ(2, 1)) && (defined(_GNU_SOURCE) || defined(_BSD_SOURCE))
#define osal_asprintf asprintf
#define osal_vasprintf vasprintf
MDBX_MAYBE_UNUSED extern int asprintf(char **strp, const char *fmt, ...);
MDBX_MAYBE_UNUSED extern int vasprintf(char **strp, const char *fmt, va_list ap);
#else
MDBX_MAYBE_UNUSED MDBX_INTERNAL MDBX_PRINTF_ARGS(2, 3) int osal_asprintf(char **strp, const char *fmt, ...);
MDBX_INTERNAL int osal_vasprintf(char **strp, const char *fmt, va_list ap);
#endif

#if !defined(MADV_DODUMP) && defined(MADV_CORE)
#define MADV_DODUMP MADV_CORE
#endif /* MADV_CORE -> MADV_DODUMP */

#if !defined(MADV_DONTDUMP) && defined(MADV_NOCORE)
#define MADV_DONTDUMP MADV_NOCORE
#endif /* MADV_NOCORE -> MADV_DONTDUMP */

/* No MDBX_INTERNAL here, deliberately: the header-inlined jitter4testing()
 * references osal_jitter() in every TU compiled with MDBX_DEBUG > 0,
 * including the foreign TUs (the white-box tests), so the definition must
 * stay externally linkable although the alloyed build makes the other
 * internals static. */
MDBX_MAYBE_UNUSED void osal_jitter(bool tiny);

/* max bytes to write in one call */
#if defined(_WIN64)
#define MAX_IO_BYTES UINT32_C(0x10000000)
#elif defined(_WIN32)
#define MAX_IO_BYTES UINT32_C(0x04000000)
#else
#define MAX_IO_BYTES UINT32_C(0x3f000000)

#if defined(F_GETLK64) && defined(F_SETLK64) && defined(F_SETLKW64) && !defined(__ANDROID_API__)
#define MDBX_F_SETLK F_SETLK64
#define MDBX_F_SETLKW F_SETLKW64
#define MDBX_F_GETLK F_GETLK64
#if (__GLIBC_PREREQ(2, 28) && (defined(__USE_LARGEFILE64) || defined(__LARGEFILE64_SOURCE) ||                          \
                               defined(_USE_LARGEFILE64) || defined(_LARGEFILE64_SOURCE))) ||                          \
    defined(fcntl64)
#define MDBX_FCNTL fcntl64
#else
#define MDBX_FCNTL fcntl
#endif
#define MDBX_STRUCT_FLOCK struct flock64
#ifndef OFF_T_MAX
#define OFF_T_MAX UINT64_C(0x7fffFFFFfff00000)
#endif /* OFF_T_MAX */
#else
#define MDBX_F_SETLK F_SETLK
#define MDBX_F_SETLKW F_SETLKW
#define MDBX_F_GETLK F_GETLK
#define MDBX_FCNTL fcntl
#define MDBX_STRUCT_FLOCK struct flock
#endif /* MDBX_F_SETLK, MDBX_F_SETLKW, MDBX_F_GETLK */

#if defined(F_OFD_SETLK64) && defined(F_OFD_SETLKW64) && defined(F_OFD_GETLK64) && !defined(__ANDROID_API__)
#define MDBX_F_OFD_SETLK F_OFD_SETLK64
#define MDBX_F_OFD_SETLKW F_OFD_SETLKW64
#define MDBX_F_OFD_GETLK F_OFD_GETLK64
#else
#define MDBX_F_OFD_SETLK F_OFD_SETLK
#define MDBX_F_OFD_SETLKW F_OFD_SETLKW
#define MDBX_F_OFD_GETLK F_OFD_GETLK
#ifndef OFF_T_MAX
#define OFF_T_MAX (((sizeof(off_t) > 4) ? INT64_MAX : INT32_MAX) & ~(size_t)0xFffff)
#endif /* OFF_T_MAX */
#endif /* MDBX_F_OFD_SETLK64, MDBX_F_OFD_SETLKW64, MDBX_F_OFD_GETLK64 */

#endif /* !Windows */

MDBX_MAYBE_UNUSED static inline int osal_get_errno(void) {
#if IS_WINDOWS
  DWORD rc = GetLastError();
#else
  int rc = errno;
#endif
  return rc;
}

MDBX_MAYBE_UNUSED static inline void osal_set_errno(int err) {
#if IS_WINDOWS
  SetLastError(err);
#else
  errno = err;
#endif
}

#ifndef osal_memalign_alloc
MDBX_INTERNAL int osal_memalign_alloc(size_t alignment, size_t bytes, void **result);
#endif
#ifndef osal_memalign_free
MDBX_INTERNAL void osal_memalign_free(void *ptr);
#endif

MDBX_INTERNAL int osal_condpair_init(osal_condpair_t *condpair);
MDBX_INTERNAL int osal_condpair_lock(osal_condpair_t *condpair);
MDBX_INTERNAL int osal_condpair_unlock(osal_condpair_t *condpair);
MDBX_INTERNAL int osal_condpair_signal(osal_condpair_t *condpair, bool part);
MDBX_INTERNAL int osal_condpair_wait(osal_condpair_t *condpair, bool part);
MDBX_INTERNAL int osal_condpair_destroy(osal_condpair_t *condpair);

MDBX_INTERNAL int osal_fastmutex_init(osal_fastmutex_t *fastmutex);
MDBX_INTERNAL int osal_fastmutex_acquire(osal_fastmutex_t *fastmutex);
MDBX_INTERNAL int osal_fastmutex_release(osal_fastmutex_t *fastmutex);
MDBX_INTERNAL int osal_fastmutex_destroy(osal_fastmutex_t *fastmutex);

MDBX_INTERNAL int osal_pwritev(mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt, uint64_t offset);
MDBX_INTERNAL int osal_pread(mdbx_filehandle_t fd, void *buf, size_t bytes, uint64_t offset);
MDBX_INTERNAL int osal_pwrite(mdbx_filehandle_t fd, const void *buf, size_t bytes, uint64_t offset);
MDBX_INTERNAL int osal_write(mdbx_filehandle_t fd, const void *buf, size_t bytes);
/* Auxiliary (stub) writes routed through the handle that owns the per-txn body
 * lock; see the comment at the definitions in osal.c. */
MDBX_INTERNAL int osal_dxb_write_stub(const MDBX_env *env, const void *buf, size_t bytes, uint64_t offset);
MDBX_INTERNAL int osal_dxb_write_stubv(const MDBX_env *env, struct iovec *iov, size_t sgvcnt, uint64_t offset);

/* --- the I/O dispatch (see the osal_io_t table above) ---------------------- */

int osal_io_flush_select(uint8_t policy, const osal_io_caps_t *caps);

/* Fills and re-fills the environment's dispatch table (the entries, the
 * capability snapshot and the policy's resolution), see the io-dispatch.md
 * design record: OSAL_IO_CONFIGURE_OPEN at the open - provisions the osal
 * owned handles (the write-through descriptor, the meta handle, the
 * overlapped/direct decision) and selects the implementations;
 * OSAL_IO_CONFIGURE_POLICY on a flush-option change re-selects the
 * implementations, never re-provisioning the handles. The orchestration is
 * the env level's (the osal layer calls no engine function): the definition
 * lives in src/env-io.c, the declaration in src/proto.h. */

/* The osal half of the provisioning: the handle work (the opens, the
 * position parking, the meta-handle wiring) over the env level's narrow
 * request - the decisions are made in src/env-io.c. */
MDBX_INTERNAL int osal_io_provision_handles(MDBX_env *env, const osal_io_provision_t *req);

/* The engine-agnostic points (no sync shape decision inside): the data
 * batches' write, the meta region's write and the file size change. Their
 * definitions live here (osal-io.c), the env-level configure takes their
 * addresses into the dispatch table - non-static definitions are the plan's
 * own lint note (the table's fill needs the addresses,
 * check-internal-static passes without calls). */
MDBX_INTERNAL int io_write_pages(MDBX_env *env, iov_ctx_t *ctx);
MDBX_INTERNAL int io_write_meta(MDBX_env *env, const void *buf, size_t bytes, uint64_t offset);
MDBX_INTERNAL int io_set_size(MDBX_env *env, uint64_t bytes);

/* Retracts the provisioning and resets the dispatch state: tolerates any
 * prefix of the provisioning sequence (a subset of the handles opened, the
 * lock file taken and the data file not, the io-ring created without
 * descriptors) - a failed mdbx_env_open() still runs the shutdown path
 * (the gh0317 lesson, the io-dispatch.md design record). */
MDBX_INTERNAL void osal_io_shutdown(MDBX_env *env);

/* The flavour's sync points (osal/posix/osal-io.c or
 * osal/windows/osal-io.c, only the target platform's one is compiled):
 * fills the dispatch table's sync-class entries with the flavour's own
 * implementations, which serve the derived shapes by the platform's
 * syscalls directly. The engine-agnostic points (write_pages, write_meta,
 * set_size) are filled by the env-level configure (src/env-io.c). */
MDBX_INTERNAL void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env);

/* Whether the environment's NOMETASYNC commit-push entry serves the shape
 * flush-free: the asynchronous writeback hint (sync_file_range() on Linux)
 * is not a flush request, so the durability modes' flush positions leave
 * it in place and the temporal separation keeps the order guarantee behind
 * the STEADY sign. False when the entry is absent (the standard order legs
 * serve the shape - they are flush requests, the positions' subjects) or
 * was swapped to the blocking fallback. Consumed by the commit's
 * steady-sign rule (dxb_commit_prepare(), src/dxb.c). */
MDBX_INTERNAL bool osal_io_push_flush_free(const MDBX_env *env);

/* The stage-1 capability probes (the osal-sysinfo module, all __cold):
 * fills the tristate answers into `caps` for the environment's datafile -
 * any failure leaves them UNKNOWN, which never changes behaviour. Called
 * only from the configure flow. */
MDBX_INTERNAL void osal_io_probe_target(MDBX_env *env, osal_io_caps_t *caps);

/* The handle read-backs of the open-mode boundary (the io-dispatch.md
 * design record): the engine asks osal for a provisioned I/O environment
 * and reads back what it got. The meta handle serves the meta-region
 * writes, the write handle the data batches; the data-lock handle serves
 * the Windows byte-range lock protocol (its only consumer) and is
 * Windows-only, like the durable-iopath read-back below. */
MDBX_INTERNAL mdbx_filehandle_t osal_io_meta_handle(const MDBX_env *env);
MDBX_INTERNAL bool osal_io_meta_is_lazy(const MDBX_env *env);
/* The negation of meta_is_lazy above: whether the meta-region writes carry
 * their durability by themselves (the write-through descriptor, or the
 * RWF_DSYNC flag of the data-path write where the descriptor is gone). */
MDBX_INTERNAL bool osal_io_meta_write_through(const MDBX_env *env);
MDBX_INTERNAL mdbx_filehandle_t osal_io_write_handle(const MDBX_env *env, bool force_lazy, size_t entries);
/* The data batches' transport shape (the accounting's input): whether the
 * batch the write_handle choice serves is self-syncing - the write-through
 * descriptor, or the RWF_DSYNC flag of the data-path write. The negation
 * of it is exactly what the engine accounts into unsynced_pages (the
 * legacy `ctx->fd == lazy_fd` check, which the one-descriptor leg cannot
 * tell the shape by anymore). */
MDBX_INTERNAL bool osal_io_write_through(const MDBX_env *env, bool force_lazy, size_t entries);

#if IS_WINDOWS
MDBX_INTERNAL mdbx_filehandle_t osal_io_data_lock_handle(const MDBX_env *env);
/* Whether the durable i/o path was provisioned (the overlapped
 * write-through descriptor): the engine's commit consults it where the
 * legacy code branched on the raw descriptor's presence. */
MDBX_INTERNAL bool osal_io_durable_iopath(const MDBX_env *env);
#endif /* Windows */

/* The internal grade vocabulary of the dispatch (the osal module's own
 * dictionary - the raw osal syncmodes are gone, the points serve their
 * derived shapes by the platform's syscalls directly). The data-flush
 * grade of the order point: DATA always, the file's metadata writeback
 * (SIZE) when the file grew past the steady checkpoint's extent, and on
 * Windows the storage sync (IODQ) for every steady-signing commit (#1073
 * п.1 fix). The meta-class durability is the IODQ-carrying shape - POSIX
 * serves it by fsync (F_FULLFSYNC per the Apple durability option),
 * Windows by DATA_SYNC_ONLY. No shape here is ever suppressed by the
 * weak-tail mode: the checkpoint-class persistence stays in every mode
 * (io-dispatch.md), the weak-tail commit's no-flush is the engine's own
 * mode gate (#1073 п.2 fix). */
enum osal_io_grade_bits { OSAL_IO_GRADE_DATA = 1, OSAL_IO_GRADE_SIZE = 2, OSAL_IO_GRADE_IODQ = 4 };

/* The meta-class durability shape (the checkpoint-class flushes, the copy's
 * meta flush): the data and the I/O-queues/storage-cache sync. POSIX serves
 * it by fsync (F_FULLFSYNC per the Apple durability option), Windows by
 * DATA_SYNC_ONLY. */
#define OSAL_IO_GRADE_FULL (OSAL_IO_GRADE_DATA | OSAL_IO_GRADE_IODQ)

/* The dispatch's shared machinery (osal-io.c), consumed by the flavours'
 * point implementations: the per-request probe stamp - exists only under
 * the probe bus (the zero-cost rule: the field, the counter and the
 * stamping compile away together, no #if appears at the call sites) - and
 * the stage-1 flush-skip scope of the flush points. */
MDBX_INTERNAL uint32_t osal_io_stamp(MDBX_env *env);
MDBX_INTERNAL bool osal_io_elided(const MDBX_env *env, const char *point);

/* The shapes-to-syscalls mapping of the raw layer (per flavour, the
 * syscalls are issued directly): the file durability of a grade shape and
 * the mapped range's flush. The raw classifier serves the foreign-fd
 * consumers (the copies) and the flavours' flush-leg entries; the mapped
 * range's flush serves the lck init and the mapped dispatch point through
 * the environment's flush server. No capability flags cross these
 * boundaries - the granular-choice state is the dispatch table's swapped
 * entry, not a parameter. */
MDBX_INTERNAL int osal_flush_granularity(mdbx_filehandle_t fd, const unsigned grade);
MDBX_INTERNAL int osal_msync_granularity(MDBX_env *env, osal_mmap_t *map, size_t length, const unsigned grade);

/* The dispatch table's flush-leg and data-write entries (the pointer-swap
 * fallback pattern, the ioapi traits' consumption): the flavours fill the
 * implementations at the configure, a refusal swaps the entry in place.
 * The ioapi traits beside them: what each served shape's primitive reaches
 * and orders - the bits the configure resolves the durability modes' needs
 * against, choosing the implementations so the barriers and the fixation
 * come at the minimal cost and the minimal number of flush operations (the
 * owner's concept of 22.12). The per-filesystem refinements (the ext4
 * journal modes through /proc/mounts) are stage 2 - the known gap of the
 * traits, not this stage's code. */
enum osal_ioapi_trait_bits {
  OSAL_IOAPI_REACHES_DEVICE = 1, /* the completion puts the data beyond the volatile caches */
  OSAL_IOAPI_ORDERS_WRITES = 2   /* the request orders the prior writes against the ones after it */
};
enum osal_ioapi_shape {
  OSAL_IOAPI_SHAPE_PUSH = 0, /* the per-commit writeback push (the NOMETASYNC one op) */
  OSAL_IOAPI_SHAPE_BARRIER,  /* the write-ordering barrier before the meta */
  OSAL_IOAPI_SHAPE_FIXATE,   /* the device flush (the commit's durability) */
  OSAL_IOAPI_SHAPES
};
/* The traits of a served shape, the flavour's own table (1-2 bits per
 * shape; the accessor exists per flavour beside its implementations). */
MDBX_INTERNAL uint8_t osal_ioapi_traits(unsigned shape);
#if IS_WINDOWS
/* The Windows flush-leg entries: the granular attempt (with the swap on a
 * refusal) and the full-flush serving. */
MDBX_INTERNAL int io_flush_granular(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade);
MDBX_INTERNAL int io_flush_full(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade);
/* The Windows data-write entry: the plain scatter-gather write (the
 * write-through shape is the provisioned descriptors' own). */
MDBX_INTERNAL int io_dxb_write_win(MDBX_env *env, mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt,
                                   uint64_t offset, bool writethrough);
#else
/* The POSIX flush-leg entry: the classifier wrapper (no granular
 * primitive on these platforms, the entry never swaps). */
MDBX_INTERNAL int io_flush_classifier(MDBX_env *env, mdbx_filehandle_t fd, unsigned grade);
/* The POSIX data-write entries: the pwritev2() leg (with the swap on a
 * refusal) and the plain write (its fallback, and the whole shape where
 * pwritev2() is not available). */
MDBX_INTERNAL int io_dxb_write_pw2(MDBX_env *env, mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt,
                                   uint64_t offset, bool writethrough);
MDBX_INTERNAL int io_dxb_write_plain(MDBX_env *env, mdbx_filehandle_t fd, struct iovec *iov, size_t sgvcnt,
                                     uint64_t offset, bool writethrough);
#endif /* Windows */

/* The data-flush grade of the order point, derived from the commit
 * context (io_pending_extent/io_pending_grew, src/internals.h): no meta
 * taps on the flush path. */
MDBX_INTERNAL unsigned osal_io_derive_data_grade(const MDBX_env *env);

/* The flavor's stage-1 capability probes (osal/posix/osal-io.c or
 * osal/windows/osal-io.c): fills the tristate answers into `caps` - any
 * failure leaves them UNKNOWN, which never changes behaviour. */
/* The lck-file's initialization flush (the mapped range, the sync shape is
 * osal's own choice). */
MDBX_INTERNAL int osal_io_lck_init_flush(MDBX_env *env, size_t bytes);

/* The copy-destination file's durability flushes and size change (the
 * destination is not the environment's data path, so these are plain osal
 * entries, not dispatch points; the FAULT sites let the tests fail them):
 * the data/size flush after the body, the full flush after the metas, the
 * whole-file size. */
MDBX_INTERNAL int osal_copy_sync_data_fd(mdbx_filehandle_t fd);
MDBX_INTERNAL int osal_copy_sync_meta_fd(mdbx_filehandle_t fd);
MDBX_INTERNAL int osal_copy_set_size_fd(mdbx_filehandle_t fd, uint64_t bytes);

/* The settled file position the provisioning parked the handles at (the
 * lck-file's position setup reads it back). */
MDBX_INTERNAL uint64_t osal_io_parking_offset(const MDBX_env *env);

/* The differential knob's crosscheck of a flush skip against the legacy
 * always-flush logic (the MDBX_DEBUG_SEARCH_BRANCHLESS pattern): a silently
 * unexplained divergence is a bug, the knob's builds panic on it. The
 * legacy recomputation reads the metas through the engine's taps, so the
 * definition lives in the env-level src/env-io.c; the osal points call it
 * by this declaration. */
MDBX_INTERNAL void osal_io_dispatch_crosscheck(const MDBX_env *env, const char *point, bool skipped);

/* Creates the io-ring over the provisioned state (the platform's arity of
 * osal_ioring_create() included). */
MDBX_INTERNAL int osal_io_ioring_create(MDBX_env *env);

#if IS_WINDOWS
MDBX_INTERNAL int osal_pwrite_ev(mdbx_filehandle_t fd, HANDLE ev, const void *buf, size_t bytes, uint64_t offset);
MDBX_INTERNAL int osal_pread_ev(mdbx_filehandle_t fd, HANDLE ev, void *buf, size_t bytes, uint64_t offset);
#endif

MDBX_INTERNAL int osal_thread_create(osal_thread_t *thread, THREAD_RESULT(THREAD_CALL *start_routine)(void *),
                                     void *arg);
MDBX_INTERNAL int osal_thread_join(osal_thread_t thread);

MDBX_INTERNAL int osal_fsetsize(mdbx_filehandle_t fd, const uint64_t length);
MDBX_INTERNAL int osal_fseek(mdbx_filehandle_t fd, uint64_t pos);
MDBX_INTERNAL int osal_fseek_shut(mdbx_filehandle_t fd, uint64_t *safe_parking_lot_offset);
MDBX_INTERNAL int osal_filesize(mdbx_filehandle_t fd, uint64_t *length);

enum osal_openfile_purpose {
  MDBX_OPEN_DXB_READ,
  MDBX_OPEN_DXB_LAZY,
  MDBX_OPEN_DXB_DSYNC,
#if IS_WINDOWS
  MDBX_OPEN_DXB_OVERLAPPED,
  MDBX_OPEN_DXB_OVERLAPPED_DIRECT,
#endif /* Windows */
  MDBX_OPEN_LCK,
  MDBX_OPEN_DELETE,
  MDBX_OPEN_COPY_EXCL,
  MDBX_OPEN_COPY_OVERWRITE,
};

MDBX_MAYBE_UNUSED static inline bool osal_isdirsep(pathchar_t c) {
  return
#if IS_WINDOWS
      c == '\\' ||
#endif
      c == '/';
}

MDBX_INTERNAL const char *osal_getenv_singlethreaded(const char *name, bool secure);
MDBX_INTERNAL bool osal_pathequal(const pathchar_t *l, const pathchar_t *r, size_t len);
MDBX_INTERNAL pathchar_t *osal_fileext(const pathchar_t *pathname, size_t len);
MDBX_INTERNAL int osal_fileexists(const pathchar_t *pathname);
MDBX_INTERNAL int osal_openfile(const enum osal_openfile_purpose purpose, const MDBX_env *env,
                                const pathchar_t *pathname, mdbx_filehandle_t *fd, mdbx_mode_t unix_mode_bits);
MDBX_INTERNAL int osal_closefile(mdbx_filehandle_t fd);
MDBX_INTERNAL int osal_removefile(const pathchar_t *pathname);
MDBX_INTERNAL int osal_removedirectory(const pathchar_t *pathname);
MDBX_NOTHROW_CONST_FUNCTION static inline bool osal_is_pathname_absent_error(int err);
MDBX_NOTHROW_CONST_FUNCTION static inline bool osal_is_sharing_violation_error(int err);
MDBX_INTERNAL int osal_is_pipe(mdbx_filehandle_t fd);
MDBX_INTERNAL int osal_lockfile(mdbx_filehandle_t fd, bool wait);

#define MMAP_OPTION_SETLENGTH 1
#define MMAP_OPTION_SEMAPHORE 2
MDBX_INTERNAL int osal_mmap(const int flags, osal_mmap_t *map, size_t size, const size_t limit, const unsigned options,
                            const pathchar_t *pathname4logging);
MDBX_INTERNAL void osal_munmap(osal_mmap_t *map);
/* The read-write alias view: a second view of the same file mapping object (the same section on
 * Windows, the same file on POSIX), covering the first `view_bytes`. On Windows `fixed_base` is
 * the exact address the view is mapped at (the reattach after an un-map/remap, which must keep
 * the address for a writer frozen mid-store); on POSIX it is a pure hint (nothing reattaches
 * there, and the hint keeps the view out of the main mapping's growth room - the POSIX mremap
 * in place requires the range above the main mapping free). The views of one file mapping object
 * backed by the same file are coherent (MS Learn, CreateFileMapping), so the stores through the
 * alias are immediately visible to the readers of the main mapping. */
MDBX_INTERNAL int osal_alias_map(const osal_mmap_t *map, size_t view_bytes, void *fixed_base, void **result_base);
/* Releases a read-write alias view: `view_length` is the view's ACTUAL mapped length (the
 * caller's truth, not the environment's - the unmap must work before any length is stored),
 * `span_bytes` is the whole reservation to release when the view lives in a pre-held slot
 * (0 = the shape's own span around the view, see osal_alias_span_bytes(); on POSIX a slot's
 * bare reservation beyond the view goes with it, on Windows the slot's MEM_RESERVE was already
 * released before the view was placed and is not touched here). */
MDBX_INTERNAL int osal_alias_unmap(void *base, size_t view_length, size_t span_bytes, bool guarded);
/* Places the alias view into a span pre-reserved by osal_address_hold() (the caller sized it
 * the guarded or the plain shape, see osal_alias_span_bytes()): POSIX maps the view into the held
 * reservation with MAP_FIXED (no release-remap, no race - the own-reservation pattern; the
 * guarded shape keeps its PROT_NONE flanks); Windows releases the MEM_RESERVE span first (a
 * section view cannot map inside a reservation) and then places the view (and the flanks, when
 * guarded) at that address. A base-less reservation carries no documented placement (the
 * below-the-main-mapping landing is the caller's design assumption), so the caller re-checks
 * where the view landed and rejects a placement at or above the main mapping's base.
 * view_bytes is the UPPER bound of the placed view: POSIX maps it as-is and relies on the
 * caller's clamp to the file/section size, while Windows clamps it against the section
 * internally; the ACTUAL placed length comes back through placed_bytes. slot_span_bytes is the
 * whole pre-held reservation (the caller's sizing, the guarded or the plain shape), which the
 * callee cannot derive from the clamped view_bytes and so takes explicitly - on POSIX the clamp
 * may leave a bare-reservation tail inside the slot, and it is the whole slot that every failure
 * path must release. The callee releases the whole slot on every failure and zeroes
 * result_base/placed_bytes. */
MDBX_INTERNAL int osal_alias_place_preheld(const osal_mmap_t *map, size_t view_bytes, size_t slot_span_bytes,
                                           void *preheld, bool guarded, void **result_base, size_t *placed_bytes);
/* The guarded span `[guard | view | guard]` placed at the hint's address: on POSIX one anonymous
 * PROT_NONE reservation with the file view MAP_FIXED inside it, on Windows two flanking
 * PAGE_NOACCESS reservations with the view mapped exactly between them (a section view cannot
 * map inside a MEM_RESERVE range). Exists in every build: the MDBX_META_RW_GUARD option only
 * decides whether it is used (a compile-time constant, an off build never calls it); a failed
 * placement is reported and the caller may retry another hint or fall back to the plain
 * osal_alias_map(). */
MDBX_INTERNAL int osal_alias_guard_map(const osal_mmap_t *map, size_t view_bytes, uintptr_t hint, void **result_base);
/* The guard span's flanks: inaccessible pages placed around the alias view by the
 * MDBX_META_RW_GUARD builds, to trap a stray write beyond the view. */
#define META_RW_ALIAS_GUARD_BYTES (256 * 1024)
/* The whole span a guarded shape occupies around its view: the two flanks plus the view. */
MDBX_MAYBE_UNUSED static inline size_t osal_alias_span_bytes(size_t view_bytes, bool guarded) {
  return guarded ? 2 * (size_t)META_RW_ALIAS_GUARD_BYTES + view_bytes : view_bytes;
}
/* Reserves an address range of inaccessible pages: a non-zero `hint` requests the exact
 * placement (reported through `held_base`), zero lets the system choose a free region. No
 * placement is documented for a base-less reservation; the below-the-main-mapping landing of
 * dxb_setup()'s slot is the caller's design assumption, which the caller verifies after the
 * place. osal_address_release() frees it. */
MDBX_INTERNAL int osal_address_hold(uintptr_t hint, size_t bytes, void **held_base);
MDBX_INTERNAL int osal_address_release(void *base, size_t bytes);
#define MDBX_MRESIZE_MAY_MOVE txn_mapmove_allowed
#define MDBX_MRESIZE_MAY_UNMAP txn_unmap_allowed
#define MDBX_MRESIZE_MAY_SHRINK txn_shrink_allowed
MDBX_INTERNAL int osal_mresize(const int flags, osal_mmap_t *map, size_t size, size_t limit);
#if IS_WINDOWS
typedef struct {
  unsigned limit, count;
  HANDLE handles[31];
} mdbx_handle_array_t;
MDBX_INTERNAL int osal_suspend_threads_before_remap(MDBX_env *env, mdbx_handle_array_t **array);
MDBX_INTERNAL int osal_resume_threads_after_remap(mdbx_handle_array_t *array);
MDBX_INTERNAL int osal_waitstatus2errcode(DWORD result);
#endif /* Windows */
MDBX_INTERNAL int osal_check_fs_rdonly(mdbx_filehandle_t handle, const pathchar_t *pathname, int err);
MDBX_INTERNAL int osal_check_fs_incore(mdbx_filehandle_t handle);
MDBX_INTERNAL int osal_check_fs_local(mdbx_filehandle_t handle, int flags);

#if !defined(_WIN32) && !defined(_WIN64)
#if defined(__ANDROID_API__) || defined(ANDROID) || defined(BIONIC)
MDBX_INTERNAL int osal_check_tid4bionic(void);
#else
static inline int osal_check_tid4bionic(void) { return 0; }
#endif /* __ANDROID_API__ || ANDROID) || BIONIC */

MDBX_MAYBE_UNUSED static inline int osal_pthread_mutex_lock(pthread_mutex_t *mutex) {
  int err = osal_check_tid4bionic();
  return unlikely(err) ? err : pthread_mutex_lock(mutex);
}
#endif /* !Windows */

MDBX_INTERNAL uint64_t osal_monotime(void);
MDBX_INTERNAL uint64_t osal_cputime(size_t *optional_page_faults);
MDBX_INTERNAL uint64_t osal_16dot16_to_monotime(uint32_t seconds_16dot16);
MDBX_INTERNAL uint32_t osal_monotime_to_16dot16(uint64_t monotime);

MDBX_MAYBE_UNUSED static inline uint32_t osal_monotime_to_16dot16_noUnderflow(uint64_t monotime) {
  uint32_t seconds_16dot16 = osal_monotime_to_16dot16(monotime);
  return seconds_16dot16 ? seconds_16dot16 : /* fix underflow */ (monotime > 0);
}

MDBX_NORETURN MDBX_INTERNAL void osal_panic(const char *msg, const char *func, unsigned line);

/*----------------------------------------------------------------------------*/

MDBX_INTERNAL void osal_ctor(void);
MDBX_INTERNAL void osal_dtor(void);

MDBX_INTERNAL bin128_t osal_bootid(void);
MDBX_INTERNAL bin128_t osal_guid(const MDBX_env *);

MDBX_INTERNAL bool osal_safe_peek_int32(const void *ptr, int32_t *dest);

/*----------------------------------------------------------------------------*/

MDBX_MAYBE_UNUSED MDBX_NOTHROW_PURE_FUNCTION static inline uint64_t osal_bswap64(uint64_t v) {
#if __GNUC_PREREQ(4, 4) || __CLANG_PREREQ(4, 0) || __has_builtin(__builtin_bswap64)
  return __builtin_bswap64(v);
#elif defined(_MSC_VER) && !defined(__clang__)
  return _byteswap_uint64(v);
#elif defined(__bswap_64)
  return __bswap_64(v);
#elif defined(bswap_64)
  return bswap_64(v);
#else
  return v << 56 | v >> 56 | ((v << 40) & UINT64_C(0x00ff000000000000)) | ((v << 24) & UINT64_C(0x0000ff0000000000)) |
         ((v << 8) & UINT64_C(0x000000ff00000000)) | ((v >> 8) & UINT64_C(0x00000000ff000000)) |
         ((v >> 24) & UINT64_C(0x0000000000ff0000)) | ((v >> 40) & UINT64_C(0x000000000000ff00));
#endif
}

MDBX_MAYBE_UNUSED MDBX_NOTHROW_PURE_FUNCTION static inline uint32_t osal_bswap32(uint32_t v) {
#if __GNUC_PREREQ(4, 4) || __CLANG_PREREQ(4, 0) || __has_builtin(__builtin_bswap32)
  return __builtin_bswap32(v);
#elif defined(_MSC_VER) && !defined(__clang__)
  return _byteswap_ulong(v);
#elif defined(__bswap_32)
  return __bswap_32(v);
#elif defined(bswap_32)
  return bswap_32(v);
#else
  return v << 24 | v >> 24 | ((v << 8) & UINT32_C(0x00ff0000)) | ((v >> 8) & UINT32_C(0x0000ff00));
#endif
}

#endif /* !__cplusplus */
