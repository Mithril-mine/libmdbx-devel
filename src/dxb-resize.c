/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file dxb-resize.c — datafile/mapping resize and readahead control.

#include "internals.h"

/* The remap state of the alias, shared by both platform arms of the helpers below. */
typedef struct dxb_alias_remap {
  void *base;    /* the alias address to reattach at */
  bool held;     /* the freed range is held (reserved) while the view is unmapped */
  bool unmapped; /* the alias view has been unmapped */
} dxb_alias_remap_t;

#if IS_WINDOWS
/* Acquire the exclusive remap-lock for a resize that requires un-mapping the
 * mapping (a shrink, or a grow beyond the current mapping limit, or any other
 * request that permits re-creating the mapping) on Windows.
 *
 * A reader may hold the lock shared for an unbounded time, so we must not wait
 * indefinitely — that is exactly the https://github.com/Mithril-mine/libmdbx-devel/issues/154 deadlock. A few bounded
 * attempts with a time-slice yield in between let a reader that is about to finish release the lock, while a long-lived
 * reader still defers the operation promptly. This is a plain static inline so it can later be turned into a
 * user-overridable callback.
 *
 * Note: remap_lock is a process-local SRWL (a field of MDBX_env, not of the
 * shared lock file), so failing to acquire it is by itself the precise test
 * for "an in-process reader holds it shared" — no separate reader-table scan
 * is needed to decide whether to defer.
 *
 * On failure the resize is deferred and the return code is chosen per the
 * requested flags:
 *  - a shrink request without the un-map/move permission → MDBX_EPERM, i.e.
 *    "deferred": the commit still succeeds and the shrink is re-attempted
 *    later by a subsequent commit, since the shrink predicate is based on the
 *    real file size (see dxb_shrink_maybe() and dxb_shrink_bottom());
 *  - any other request that needs the mapping to be un-mapped and re-created
 *    (a shrink with the un-map/move permission, a grow beyond this process's
 *    mapping limit when the file was grown by another process, and so on) →
 *    MDBX_UNABLE_EXTEND_MAPSIZE, the documented code for "the requested
 *    mapping size could not be applied right now"; it is returned to the
 *    caller without poisoning the env, and the operation may be retried once
 *    the readers are gone (or the environment is reopened).
 * The message is a WARNING, not an ERROR: this is an expected, recoverable
 * condition while a read transaction is open.
 *
 * The meta-alias detach/reattach around the un-map/remap (the helpers below) adds one recoverable
 * degradation: a failed reattach retires the alias - the caller logs an ERROR and the environment
 * falls back to the master's two-write pwrite() transport, which the dispatcher takes on its own
 * (the detach has zeroed the scrambled reference). */
static int windows_remap_lock_exclusive(MDBX_env *env, const unsigned mresize_flags) {
  for (int attempt = 0; attempt < 5; ++attempt) {
    if (imports.srwl_TryAcquireExclusive(&env->remap_lock))
      return MDBX_SUCCESS;
    if (attempt + 1 < 5)
      osal_yield(); /* give a finishing reader a chance to release the lock */
  }
  WARNING("%s", "unable to acquire the exclusive remap-lock for a database shrink/remap: "
                "another reader holds it shared, cannot unmap and remap safely");
  /* a shrink that is not allowed to un-map is deferred silently by the commit
   * path, everything else is reported as "the mapping size could not be
   * applied right now" */
  const int rc = (mresize_flags & txn_shrink_allowed) && !(mresize_flags & txn_unmap_or_move_allowed)
                     ? MDBX_EPERM
                     : MDBX_UNABLE_EXTEND_MAPSIZE;
  MPROBE_WATCH(dxb_resize_remap_lock_deferred, (intptr_t)rc);
  return rc;
}

/* The read-write meta alias must not keep a view of the section while osal_mresize() unmaps and
 * re-creates it: a mapped section cannot be truncated, ALL its views must be unmapped first. The
 * state carries the address across the window: the WriteTxnOwner thread is frozen by the
 * suspension mechanism (osal_suspend_threads_before_remap()), so a writer may stand between two
 * protocol stores with the decoded alias address in a register - the reattach maps the view again
 * AT THE SAME ADDRESS and such a register value stays valid. A failed reattach is not fatal: the
 * caller logs an ERROR and the environment falls back to the master's two-write pwrite()
 * transport, whose
 * dispatcher the absence of the alias selects on its own (the detach zeroed the scrambled
 * reference); the re-held range stays reserved for the process lifetime, so any stray decoded
 * reference keeps faulting instead of waking into foreign memory. See
 * the meta-rw-alias lemma of docs/engineering/libmdbx-invariants/verification-catalog.md. The decoded address is
 * never logged (the meta-rw-alias secrecy rule), only "detached"/"failed" facts are. */
/* Windows only: the alias needs the remap when osal_mresize() will unmap the section, i.e. the
 * MAY_UNMAP permission is set and the in-place NtExtendSection grow (which keeps the section and
 * all its views alive) does not apply. POSIX: never - the alias is an independent VMA and the
 * main mapping's mremap does not move it. */
static bool dxb_alias_remap_needed(const MDBX_env *env, const unsigned mresize_flags, const size_t limit_bytes,
                                   const size_t size_bytes) {
  const bool in_place_grow = limit_bytes == env->dxb_mmap.limit && size_bytes > env->dxb_mmap.current &&
                             imports.NtExtendSection != nullptr && (env->flags & MDBX_RDONLY) == 0;
  return meta_rw_alias_present(env) && (mresize_flags & MDBX_MRESIZE_MAY_UNMAP) != 0 && !in_place_grow;
}

/* Holds the freed alias range for the remap window, best-effort, as osal_mresize() holds the
 * main mapping's base after its own unmap: the hold must return the exact range (the reattach
 * maps the view at st->base, and a writer frozen between the protocol stores may hold the
 * decoded address in a register), while a failure only degrades the window - the reattach may
 * find the range taken, and a frozen writer may wake into memory given to someone else. The
 * tiny unmap-to-hold gap is the same one osal_mresize() accepts, so a hold failure is not fatal
 * by itself. */
static void dxb_alias_hold_window(MDBX_env *env, dxb_alias_remap_t *st) {
  void *held = nullptr;
  if (likely(osal_address_hold((uintptr_t)st->base, env->meta_rw.length, &held) == MDBX_SUCCESS)) {
    eASSERT0(env, held == st->base);
    st->held = true;
  } else {
    WARNING("%s", "unable to hold the freed alias range for the remap window, "
                  "the reattach may fail or a frozen writer may hit a foreign page");
  }
}

static int dxb_alias_detach_for_remap(MDBX_env *env, dxb_alias_remap_t *st) {
  st->base = meta_rw_alias(env, env->dxb_mmap.base);
  st->held = false;
  st->unmapped = false;
  /* the view goes FIRST: a range reservation over the still-mapped view would always fail with
   * the conflicting-address status */
  int rc = osal_alias_unmap(st->base, env->meta_rw.length, env->meta_rw.slot_span, env->meta_rw.guarded);
  if (unlikely(rc != MDBX_SUCCESS)) {
    /* the view may be still alive: keep the scrambled reference, the resize fails and the
     * commit paths keep working with the intact alias - and the slot bookkeeping stays as is,
     * for it still describes the live placement */
    return rc;
  }
  /* the slot's whole reservation went with the unmap above: the alias is no longer a slot
   * placement (the reattach restores the view alone) */
  env->meta_rw.slot_span = 0;
  st->unmapped = true;
  env->meta_rw.scrambled = 0;
  dxb_alias_hold_window(env, st);
  return MDBX_SUCCESS;
}

static int dxb_alias_reattach_after_remap(MDBX_env *env, dxb_alias_remap_t *st) {
  if (likely(!st->unmapped))
    return MDBX_SUCCESS;
  /* a section view cannot map inside a reservation, so the hold is released before the view;
   * every failure below re-holds the range (best-effort) before the caller falls back to the
   * pwrite transport: the re-held reservation is never released again, it keeps the decoded
   * address inaccessible for the rest of the process lifetime, so a writer frozen between the
   * protocol stores does not wake into memory given to someone else (a failed re-hold leaves
   * that risk, the WARNING names it) */
  if (st->held) {
    /* the release failure must not be discarded: a surviving reservation would make the map
     * below fail and the "failed reattach" message would blame the alias for the release's own
     * error - report the release error as the fatal exit directly */
    const int release_rc = osal_address_release(st->base, env->meta_rw.length);
    st->held = false;
    if (unlikely(release_rc != MDBX_SUCCESS))
      return LOG_IFERR(release_rc);
  }
  if (!env->dxb_mmap.base || !env->dxb_mmap.section) {
    /* the mapping itself is gone: the reattach has nothing to restore the alias against, the
     * caller falls back to the pwrite transport */
    dxb_alias_hold_window(env, st);
    return MDBX_UNABLE_EXTEND_MAPSIZE;
  }
  /* the re-clamp of every re-place, through the one helper meta_rw_view_bytes(): the section
   * osal_mresize() has just re-created may be smaller than the open-time length (a view may
   * not exceed a section on Windows), and the section may sit below the file itself - when a
   * shrink's osal_fsetsize() fails against the file another process still maps, the file
   * keeps its old larger size while the section is re-created at the requested one, so the
   * filesize-only clamp would leave the view longer than its section and fail the reattach
   * fatally. The hold's release above used the old length, which is harmless: a MEM_RELEASE
   * frees the whole allocation regardless of the size it is called with. */
  env->meta_rw.length = meta_rw_view_bytes(env, env->meta_rw.length);
  /* the view is restored PLAIN at the same address: the detach has already freed the guard
   * flanks together with the view (each range is released exactly once), so the environment
   * continues unguarded - the next detach/destroy unmaps the view alone. This includes the
   * vetoed-raise path, where the detach proved unnecessary (the refusal came before the unmap). */
  void *base = nullptr;
  int rc = osal_alias_map(&env->dxb_mmap, env->meta_rw.length, st->base, &base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    dxb_alias_hold_window(env, st);
    return rc;
  }
  if (unlikely(base != st->base)) {
    /* the freed range was taken meanwhile (the hold is released before the view, for a section
     * view cannot map inside a reservation) and the hint came out elsewhere - a writer frozen
     * between the protocol stores holds the old address in a register, so an alias at any other
     * address is unusable, like any other reattach refusal: the caller falls back to the pwrite
     * transport */
    LOG_IFERR(osal_alias_unmap(base, env->meta_rw.length, 0, false));
    dxb_alias_hold_window(env, st);
    return MDBX_UNABLE_EXTEND_MAPSIZE;
  }
  rc = meta_rw_alias_coherence(env, base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    (void)osal_alias_unmap(base, env->meta_rw.length, 0, false);
    dxb_alias_hold_window(env, st);
    return rc;
  }
  env->meta_rw.guarded = false;
  meta_rw_alias_ref_set(env, base);
  return MDBX_SUCCESS;
}
#else  /* Windows */
/* POSIX: the alias is an independent VMA of the same file, the main mapping's mremap (MAYMOVE
 * included) does not move it, and no detach/reattach is needed around osal_mresize(); the stubs
 * keep the call sites in dxb_resize() platform-uniform. A moved base instead re-places the alias
 * relative to the new base, see meta_rw_alias_relocate_after_move() and its call site below. */
MDBX_MAYBE_UNUSED static bool dxb_alias_remap_needed(const MDBX_env *env, const unsigned mresize_flags,
                                                     const size_t limit_bytes, const size_t size_bytes) {
  (void)env;
  (void)mresize_flags;
  (void)limit_bytes;
  (void)size_bytes;
  return false;
}
MDBX_MAYBE_UNUSED static int dxb_alias_detach_for_remap(MDBX_env *env, dxb_alias_remap_t *st) {
  (void)env;
  (void)st;
  return MDBX_SUCCESS;
}
MDBX_MAYBE_UNUSED static int dxb_alias_reattach_after_remap(MDBX_env *env, dxb_alias_remap_t *st) {
  (void)env;
  (void)st;
  return MDBX_SUCCESS;
}
#endif /* Windows */

/* Resizes the datafile mapping per the request. A grow within the current limit extends in place
 * (NtExtendSection on Windows) and never moves anything. A grow of the limit re-creates the mapping
 * and RELOCATES its base when the move is permitted and no live transaction of this process holds
 * pointers into the mapping (the reader-slot scan and the NOSTICKYTHREADS case below), refusing
 * MDBX_UNABLE_EXTEND_MAPSIZE otherwise. The read-write meta alias is detached before and reattached
 * after the un-map/remap at the same address (the meta-rw-alias lemma of
 * docs/engineering/libmdbx-invariants/verification-catalog.md); on POSIX, where the alias is an independent VMA that
 * never moves with the base, a moved base instead triggers the relocation of the alias below the
 * new base, for the old address would cap every further raise (see meta_rw_alias_relocate_after_move()). */
__cold int dxb_resize(MDBX_env *const env, const pgno_t allocated_pgno, pgno_t size_pgno, pgno_t limit_pgno,
                      unsigned mresize_flags) {
  /* the request as passed by the caller, before the platform-specific
   * escalation below may add or clear bits */
  const unsigned requested = mresize_flags;
  /* whether the request permits to un-map and re-create the mapping (possibly
   * moving it): this defines the limit-clamping below, the reader-scan/veto
   * path and the exact-size expectations */
  const bool remap_requested = (requested & txn_unmap_or_move_allowed) != 0;
  /* The meta-alias remap state across the un-map/remap window (Windows; the POSIX stubs are
   * no-ops, the alias is an independent VMA there and never moves). Initialized at the
   * declaration, for the gotos below jump over nothing. */
  dxb_alias_remap_t alias_remap = {nullptr, false, false};
  bool alias_detached = false;
  /* Acquire guard to avoid collision between read and write txns
   * around geo_in_bytes and dxb_mmap */
#if IS_WINDOWS
  /* resize_mutex (a leaf) serializes resizers among themselves. Since a plain
   * grow now holds only the SHARED remap-lock, two concurrent growers — a read
   * txn noticing the file grew by another process, and the writer growing it —
   * would otherwise race on the env->dxb_mmap bookkeeping and call
   * NtExtendSection() on the same section simultaneously. Readers never take
   * resize_mutex and the exclusive remap-lock is only ever try-acquired while
   * holding it, so the shared acquire below cannot block behind another
   * resizer: no deadlock cycle exists. Lock order is always
   * resize_mutex → remap_lock, released in reverse. */
  int rc = osal_fastmutex_acquire(&env->resize_mutex);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  /* Whether the mapping can be extended in place (NtExtendSection: no unmap,
   * no address change): only a plain grow whose new size still fits the
   * current mapping limit AND the platform supports section extending (not
   * under Wine, where NtExtendSection is unavailable and every resize needs
   * unmap+remap). Such a grow needs no exclusive remap-lock and no thread
   * suspension, so it cannot deadlock with long-lived readers.
   * Everything else — a grow beyond the limit, a shrink, or any request that
   * permits un-mapping/remapping — needs the mapping to be unmapped and
   * remapped, hence the exclusive remap-lock. */
  const bool no_remap_needed = (requested & txn_mresize_flags) == 0 && imports.NtExtendSection &&
                               pgno_ceil2os_bytes(env, size_pgno) <= env->dxb_mmap.limit;
  VERBOSE("in-place grow decision: requested-flags 0x%x, NtExtendSection %d, size %" PRIaPGNO
          " pgno vs the mapping limit %" PRIuPTR " bytes -> %s",
          requested, imports.NtExtendSection != nullptr, size_pgno, (uintptr_t)env->dxb_mmap.limit,
          no_remap_needed ? "no-remap/shared-lock" : "exclusive-lock/un-map path");
  MPROBE_WATCH_IF(!no_remap_needed, dxb_resize_remap_path, (intptr_t)requested);
  bool have_exclusive = false;
  if (no_remap_needed) {
    imports.srwl_AcquireShared(&env->remap_lock);
  } else {
    /* NOTE: deliberately no fallback to the blocking srwl_AcquireExclusive()
     * here — that is exactly the https://github.com/Mithril-mine/libmdbx-devel/issues/154 deadlock, since a reader may
     * hold the lock shared for an unbounded time. Deferring is always safe. */
    rc = windows_remap_lock_exclusive(env, mresize_flags);
    if (unlikely(rc != MDBX_SUCCESS)) {
      osal_fastmutex_release(&env->resize_mutex);
      return rc;
    }
    have_exclusive = true;
  }
  mdbx_handle_array_t *suspended = nullptr;
  mdbx_handle_array_t array_onstack;
#else
  bool should_unlock_rdt = false;
  int rc = osal_fastmutex_acquire(&env->remap_lock);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
#endif

  const size_t prev_size = env->dxb_mmap.current;
  const size_t prev_limit = env->dxb_mmap.limit;
  const pgno_t prev_limit_pgno = bytes2pgno(env, prev_limit);
  eASSERT0(env, limit_pgno >= size_pgno);
  eASSERT0(env, size_pgno >= allocated_pgno);
  if (!remap_requested && size_pgno <= prev_limit_pgno) {
    /* The actual mapsize may be less since the geo.upper may be changed
     * by other process. Avoids remapping until it necessary. */
    limit_pgno = prev_limit_pgno;
  }
  /* The requested limit above the current mapping keeps limit_pgno at the
   * caller's geo.upper: osal_mresize() then sees a raise of the LIMIT, not an
   * in-place growth, and the RDONLY bump leg (its `limit == map->limit` term)
   * is unreachable when the mapping's own limit is below the requested size -
   * the collapsed-extent shape of the windows-readonly-mmap-extent issue. */
  MPROBE_WATCH_IF(!remap_requested && size_pgno > prev_limit_pgno, dxb_resize_limit_above_mapping, (intptr_t)size_pgno);
  if ((requested & txn_shrink_allowed) == 0) {
    /* A grow request must never reduce the mapping. Such a request may be decided by a check made before acquiring the
     * remap-lock, e.g. in txn_setup_primal() at the start of a read txn whose snapshot is larger than the mapping it
     * saw. Meanwhile another thread of this process may grow the mapping even further: a write txn that allocates pages
     * at the end of the datafile. Shrinking the mapping back to the size requested by the reader leaves the pages of
     * that write txn beyond dxb_mmap.current, which breaks the invariant all the write paths rely on, e.g.
     * mincore_fetch() then gets a negative length and alloca() overflows. */
    size_pgno = (pgno_t)max_unsigned(size_pgno, bytes2pgno(env, prev_size));
  }
  const size_t limit_bytes = pgno_ceil2os_bytes(env, limit_pgno);
  const size_t size_bytes = pgno_ceil2os_bytes(env, size_pgno);
  const void *const prev_map = env->dxb_mmap.base;
  VERBOSE("resize request: size %" PRIaPGNO " pgno, limit %" PRIaPGNO
          " pgno, remap-requested %d, the current mapping %" PRIuPTR "..%" PRIuPTR " bytes",
          size_pgno, limit_pgno, remap_requested, (uintptr_t)prev_size, (uintptr_t)prev_limit);

  VERBOSE("resize(env-flags 0x%x, request 0x%x) datafile/mapping: "
          "present %" PRIuPTR " -> %" PRIuPTR ", "
          "limit %" PRIuPTR " -> %" PRIuPTR,
          env->flags, requested, prev_size, size_bytes, prev_limit, limit_bytes);

  eASSERT0(env, limit_bytes >= size_bytes);
  eASSERT0(env, bytes2pgno(env, size_bytes) >= size_pgno);
  eASSERT0(env, bytes2pgno(env, limit_bytes) >= limit_pgno);

  mresize_flags |= env->flags & (MDBX_RDONLY | MDBX_WRITEMAP | MDBX_UTTERLY_NOSYNC);

  if (limit_bytes == env->dxb_mmap.limit && size_bytes == env->dxb_mmap.current && size_bytes == env->dxb_mmap.filesize)
    goto bailout;

  /* Under MDBX_NOSTICKYTHREADS any thread of this process may work with the database and none of
   * them can be frozen or vetted, so a base move is refused on both platforms: osal_mresize()
   * takes its probe/refusal arms without the move and relocates nothing. The strip only needs to
   * sit above the first consumer of mresize_flags - the Windows probe fallthrough and the POSIX
   * mremap() flags both read it, while the Windows exclusive-lock takeover above is unaffected,
   * for it decides by the requested flags. On POSIX the veto below additionally strips MAY_UNMAP
   * for a raise, so no same-address un-map/remap of a larger extent runs under the flag there. */
  if ((env->flags & MDBX_NOSTICKYTHREADS) != 0)
    mresize_flags &= ~MDBX_MRESIZE_MAY_MOVE;

#if IS_WINDOWS
  /* При использовании MDBX_NOSTICKYTHREADS с транзакциями могут работать любые
   * потоки и у нас нет информации о том, какие именно. Поэтому нет возможности
   * выполнить remap-действия требующие приостановки работающих с БД потоков. */
  if ((env->flags & MDBX_NOSTICKYTHREADS) == 0) {
    /* The Windows twin of the POSIX reader-scan veto (see the POSIX arm below): a base move
     * invalidates every pointer of this process's live transactions — the suspension freezes their
     * threads, but on resume the snapshots and cursor stacks point at the old mapping. So a raise
     * with the move permission strips it when the caller's own write transaction holds the
     * mapping, or when a reader slot of this process is live (the caller's own slot counts when
     * its transaction is live, like in the POSIX scan); the same-address un-map/remap keeps all
     * these pointers valid. The exclusive remap-lock held here bars slot binding/unbinding, for
     * lck_rdt_lock() takes it shared first. */
    if (remap_requested && limit_bytes != env->dxb_mmap.limit) {
      if (env->txn)
        /* the base address of the mapping can't be changed since
         * the write transaction of the caller holds pointers into it */
        mresize_flags &= ~MDBX_MRESIZE_MAY_MOVE;
      else if (env->lck_mmap.lck) {
        const reader_slot_t *const own = thread_rthc_get(env->me_txkey);
        const size_t snap_nreaders = rdt_count(env, env->lck_mmap.lck);
        for (size_t i = 0; i < snap_nreaders; ++i) {
          if (env->lck_mmap.lck->rdt[i].pid.weak == (size_t)env->registered_livepid &&
              (&env->lck_mmap.lck->rdt[i] != own ||
               safe64_read(&env->lck_mmap.lck->rdt[i].txnid) < SAFE64_INVALID_THRESHOLD)) {
            /* the base address of the mapping can't be changed since the other
             * reader thread from this process may start reading at any time,
             * or the reader of this thread holds a snapshot (a parked one too) */
            mresize_flags &= ~MDBX_MRESIZE_MAY_MOVE;
            break;
          }
        }
      }
    }

    /* A shrink is platform-specific: on POSIX the datafile is just truncated in place (ftruncate) with the
     * mapping kept at the same base address, but on Windows the OS kernel is unable to shrink a file while it
     * is mapped (a mapped section cannot be truncated), so there a shrink needs the un-map/remap, which must
     * be deferred while readers pin the remap-lock. See also
     * https://libmdbx.dqdkfa.ru/dead-github/issues/170 and https://libmdbx.dqdkfa.ru/dead-github/issues/154. */
    const bool unmap_remap_arm = (size_bytes < env->dxb_mmap.current && (mresize_flags & txn_shrink_allowed)) ||
                                 (limit_bytes != env->dxb_mmap.limit && (mresize_flags & txn_unmap_or_move_allowed));
    VERBOSE("un-map/remap arm gate: have-exclusive %d, size-below-current %d, shrink-allowed %d, "
            "limit-above-mapping %d, un-map-or-move %d",
            have_exclusive, size_bytes < env->dxb_mmap.current, (mresize_flags & txn_shrink_allowed) != 0,
            limit_bytes != env->dxb_mmap.limit, (mresize_flags & txn_unmap_or_move_allowed) != 0);
    MPROBE_WATCH_IF(have_exclusive && unmap_remap_arm, dxb_resize_unmap_remap_arm, (intptr_t)mresize_flags);
    if (have_exclusive && unmap_remap_arm) {
      /* Local threads must be suspended whenever the mapping is UNMAPPED and
       * re-created (a shrink, or a grow past the mapping limit), because the
       * base address may change and any thread touching the old view would
       * fault. Windows allows extending a read-write section in place, but NOT
       * a corresponding mapped view, so a remap is the only way to grow past the
       * limit or to shrink.
       *
       * NOTE: a PLAIN in-place grow (NtExtendSection within the
       * current limit) deliberately does NOT come here and does NOT suspend
       * threads — it takes the remap-lock only SHARED so it cannot deadlock
       * with a long-lived reader. It keeps the base address and the existing
       * view valid, so concurrent readers of this process may stay active while
       * the section is extended.
       *
       * REMINDER / WARNING (keep as bread crumbs): at least on Windows 10 1803
       * the whole mapped section was reportedly unavailable for a short time
       * during NtExtendSection()/VirtualAlloc(), and under Wine a section
       * extending is not supported at all (hence `no_remap_needed` requires
       * imports.NtExtendSection). The in-place grow without suspension was
       * validated on the Windows CI cells and native multi-reader runs; if a
       * crash ever appears while extending, this historical caveat is the first
       * thing to re-examine. */
      array_onstack.limit = ARRAY_LENGTH(array_onstack.handles);
      array_onstack.count = 0;
      suspended = &array_onstack;
      rc = osal_suspend_threads_before_remap(env, &suspended);
      if (rc != MDBX_SUCCESS) {
        ERROR("failed suspend-for-remap: errcode %d", rc);
        goto bailout;
      }
      /* the OS kernel is unable to shrink a mapped file, so the un-map/remap is required here; a move stays
       * allowed only when it was requested */
      mresize_flags |= txn_unmap_allowed;
    }
  }
#else  /* POSIX */
  lck_t *const lck = env->lck_mmap.lck;
  /* The base of the mapping can't be changed when a transaction or a reader of this process holds
   * pointers into it, and under MDBX_NOSTICKYTHREADS no thread can be frozen or vetted at all -
   * a raise then refuses instead of re-mapping (the MAP_FIXED leg of the same-address remap would
   * map the larger extent over whatever occupies the room on the platforms without
   * MAP_FIXED_NOREPLACE), while the in-place shrink and the same-base growth stay as they are. */
  if (remap_requested && limit_bytes != env->dxb_mmap.limit) {
    if ((env->flags & MDBX_NOSTICKYTHREADS) != 0)
      mresize_flags &= ~(MDBX_MRESIZE_MAY_UNMAP | MDBX_MRESIZE_MAY_MOVE);
    else if (env->txn)
      /* the base address of the mapping can't be changed since
       * the write transaction of the caller holds pointers into it.
       *
       * NOTE: this veto is a temporary workaround treating the symptom;
       * it must be removed during the refactoring per
       * https://github.com/Mithril-mine/libmdbx-devel/issues/424, when
       * dxb_resize() will check the base address change after resizing
       * and adjust the cursor stacks (including the on-stack cursors)
       * instead of prohibiting the move. */
      mresize_flags &= ~(MDBX_MRESIZE_MAY_UNMAP | MDBX_MRESIZE_MAY_MOVE);
    else if (lck) {
      int err = lck_rdt_lock(env) /* lock readers table until remap done */;
      if (unlikely(MDBX_IS_ERROR(err))) {
        rc = err;
        goto bailout;
      }
      should_unlock_rdt = true;

      /* looking for readers from this process */
      const reader_slot_t *const own = thread_rthc_get(env->me_txkey);
      const size_t snap_nreaders = rdt_count(env, lck);
      for (size_t i = 0; i < snap_nreaders; ++i) {
        if (lck->rdt[i].pid.weak == (size_t)env->registered_livepid &&
            (&lck->rdt[i] != own || safe64_read(&lck->rdt[i].txnid) < SAFE64_INVALID_THRESHOLD)) {
          /* the base address of the mapping can't be changed since the other
           * reader thread from this process may start reading at any time,
           * or the reader of this thread holds a snapshot (a parked one too). */
          lck_rdt_unlock(env);
          should_unlock_rdt = false;
          mresize_flags &= ~(MDBX_MRESIZE_MAY_UNMAP | MDBX_MRESIZE_MAY_MOVE);
          break;
        }
      }
    }
  }
#endif /* ! Windows */

  const pgno_t aligned_munlock_pgno =
      (mresize_flags & (MDBX_MRESIZE_MAY_UNMAP | MDBX_MRESIZE_MAY_MOVE)) ? 0 : bytes2pgno(env, size_bytes);
  if (mresize_flags & (MDBX_MRESIZE_MAY_UNMAP | MDBX_MRESIZE_MAY_MOVE)) {
    env_clear_incore_cache(env);
    if ((env->flags & MDBX_WRITEMAP) && env->lck->unsynced_pages.weak) {
      rc = dxb_msync(env, allocated_pgno, MDBX_SYNC_KICK);
      if (unlikely(rc != MDBX_SUCCESS))
        goto bailout;
    }
  }
  munlock_after(env, aligned_munlock_pgno, size_bytes);

  if (size_bytes < prev_size && (mresize_flags & txn_shrink_allowed)) {
    NOTICE("resize-MADV_%s %u..%u", (env->flags & MDBX_WRITEMAP) ? "REMOVE" : "DONTNEED", size_pgno,
           bytes2pgno(env, prev_size));
    const uint32_t munlocks_before = atomic_load32(&env->lck->mlcnt[1], mo_Relaxed);
    rc = MDBX_RESULT_TRUE;
#if defined(MADV_REMOVE)
    if (env->flags & MDBX_WRITEMAP)
      rc = madvise(ptr_disp(env->dxb_mmap.base, size_bytes), prev_size - size_bytes, MADV_REMOVE)
               ? ignore_enosys_and_eagain(errno)
               : MDBX_SUCCESS;
#endif /* MADV_REMOVE */
#if defined(MADV_DONTNEED)
    if (rc == MDBX_RESULT_TRUE)
      rc = madvise(ptr_disp(env->dxb_mmap.base, size_bytes), prev_size - size_bytes, MADV_DONTNEED)
               ? ignore_enosys_and_eagain(errno)
               : MDBX_SUCCESS;
#elif defined(POSIX_MADV_DONTNEED)
    if (rc == MDBX_RESULT_TRUE)
      rc = ignore_enosys(
          posix_madvise(ptr_disp(env->dxb_mmap.base, size_bytes), prev_size - size_bytes, POSIX_MADV_DONTNEED));
#elif defined(POSIX_FADV_DONTNEED)
    if (rc == MDBX_RESULT_TRUE)
      rc = ignore_enosys(posix_fadvise(env->lazy_fd, size_bytes, prev_size - size_bytes, POSIX_FADV_DONTNEED));
#endif /* MADV_DONTNEED */
    if (unlikely(MDBX_IS_ERROR(rc))) {
      const uint32_t mlocks_after = atomic_load32(&env->lck->mlcnt[0], mo_Relaxed);
      if (rc == MDBX_EINVAL) {
        const int severity = (mlocks_after - munlocks_before) ? MDBX_LOG_NOTICE : MDBX_LOG_WARN;
        if (LOG_ENABLED(severity))
          debug_log(severity, __func__, __LINE__,
                    "%s-madvise: ignore EINVAL (%d) since some pages maybe "
                    "locked (%u/%u mlcnt-processes)",
                    "resize", rc, mlocks_after, munlocks_before);
      } else {
        ERROR("%s-madvise(%s, %zu, +%zu), %u/%u mlcnt-processes, err %d", "mresize", "DONTNEED", size_bytes,
              prev_size - size_bytes, mlocks_after, munlocks_before, rc);
        goto bailout;
      }
    } else
      env->lck->discarded_tail.weak = size_pgno;
  }

  /* Detach the alias when the resize MAY un-map and re-create the section (what
   * dxb_alias_remap_needed() decides). Everything that reaches the unmap holds the exclusive
   * remap-lock with the writer thread frozen or being the current thread, so no concurrent store
   * can use the alias meanwhile. A raise refused before the un-map (osal_mresize()'s probe, with
   * the move stripped above) costs one needless detach/reattach here and the guard flanks - see
   * the reattach below. */
  if (dxb_alias_remap_needed(env, mresize_flags, limit_bytes, size_bytes)) {
    const int alias_rc = dxb_alias_detach_for_remap(env, &alias_remap);
    if (unlikely(alias_rc != MDBX_SUCCESS)) {
      rc = alias_rc;
      goto bailout;
    }
    alias_detached = true;
  }

  VERBOSE("osal_mresize: flags 0x%x, size %" PRIuPTR " (current %" PRIuPTR "), limit %" PRIuPTR
          " (mapping limit %" PRIuPTR "), filesize %" PRIu64,
          mresize_flags, (uintptr_t)size_bytes, (uintptr_t)env->dxb_mmap.current, (uintptr_t)limit_bytes,
          (uintptr_t)env->dxb_mmap.limit, (uint64_t)env->dxb_mmap.filesize);
  rc = osal_mresize(mresize_flags, &env->dxb_mmap, size_bytes, limit_bytes);
  MPROBE_COLLECT(dxb_resize_mresize_rc, (intptr_t)rc);
  eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);

  if (rc == MDBX_SUCCESS && env->dxb_mmap.base != prev_map) {
    /* The base moved away from under the meta alias (the POSIX mremap(MAYMOVE) or the un-map/remap
     * leg): re-place the alias relative to the new base, for on a top-down move its old address is
     * now above the base - the place that must stay free for the geometry changes, so the next
     * raise (a foreign one at the start of a transaction included) would refuse
     * MDBX_UNABLE_EXTEND_MAPSIZE because of the process's OWN alias (the relocate itself skips an
     * alias already below the moved base, i.e. a base moved up). On Windows the alias is detached
     * across the remap window and reattached at its old address (the frozen-writer protocol), so
     * the relocation is a no-op there. The gate is the success of the resize itself: a base that
     * moved with a failing code leaves the alias unrelocated at its old address - valid, only the
     * raises stay capped until a next successful raise, which heals the capping itself: on POSIX
     * its relocation re-places the alias below the moved base, on Windows the next raise detaches
     * the alias, freeing the room, and proceeds. A failure after the relocation's own unmap
     * retires the alias: the caller falls back to the pwrite transport, mirroring the
     * failed-reattach bailout below. */
    const int alias_rc = meta_rw_alias_relocate_after_move(env);
    if (unlikely(alias_rc != MDBX_SUCCESS)) {
      /* the fallback policy: the failed re-place has already zeroed the scrambled reference, so
       * the dispatcher takes the master's two-write pwrite protocol from now on; the resize's
       * own outcome is
       * kept - an alias loss only degrades the transport, never the outcome of this resize */
      ERROR("the meta rw alias relocation failed, errcode %d - falling back to the pwrite meta commit", alias_rc);
    }
  }

  if (rc == MDBX_SUCCESS) {
    eASSERT0(env, limit_bytes == env->dxb_mmap.limit);
    eASSERT0(env, size_bytes <= env->dxb_mmap.filesize);
    if (remap_requested)
      eASSERT0(env, size_bytes == env->dxb_mmap.current);
    else
      eASSERT0(env, size_bytes <= env->dxb_mmap.current);
    env->lck->discarded_tail.weak = size_pgno;
    const bool readahead =
        !(env->flags & MDBX_NORDAHEAD) && mdbx_is_readahead_reasonable(size_bytes, -(intptr_t)prev_size);
    const bool force = limit_bytes != prev_limit || env->dxb_mmap.base != prev_map
#if IS_WINDOWS
                       || prev_size > size_bytes
#endif /* Windows */
        ;
    rc = dxb_set_readahead(env, size_pgno, readahead, force);
  }

bailout:
  /* the reattach runs on every exit past the detach, the error exits included; a failure is not
   * fatal - the fallback policy: the detach has already zeroed the scrambled reference, so the
   * dispatcher takes the master's two-write pwrite protocol, and both this commit and the whole
   * environment
   * continue with it until the close. The re-held reservation stays for the process lifetime (a
   * writer frozen between the protocol stores never wakes into foreign memory) and no further
   * detach ever happens (no alias, no remap need). The remap's own rc is kept as is: an alias
   * loss only degrades the transport, never the outcome of this resize. */
  if (alias_detached) {
    const int alias_rc = dxb_alias_reattach_after_remap(env, &alias_remap);
    if (unlikely(alias_rc != MDBX_SUCCESS))
      ERROR("the meta rw alias reattach failed, errcode %d - falling back to the pwrite meta commit", alias_rc);
  }
  if (rc == MDBX_SUCCESS) {
    eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);
    eASSERT0(env, limit_bytes == env->dxb_mmap.limit);
    eASSERT0(env, size_bytes <= env->dxb_mmap.filesize);
    if (remap_requested)
      eASSERT0(env, size_bytes == env->dxb_mmap.current);
    else
      eASSERT0(env, size_bytes <= env->dxb_mmap.current);
    /* a request without the shrink permission never reduces the mapping below the pages it had */
    eASSERT0(env,
             (requested & txn_shrink_allowed) || env->dxb_mmap.current >= pgno2bytes(env, bytes2pgno(env, prev_size)));
    /* update env-geo to avoid influences */
    env->geo_in_bytes.now = env->dxb_mmap.current;
    env->geo_in_bytes.upper = env->dxb_mmap.limit;
    env_options_adjust_defaults(env);
#ifdef ENABLE_MEMCHECK
    if (prev_limit != env->dxb_mmap.limit || prev_map != env->dxb_mmap.base) {
      VALGRIND_DISCARD(env->valgrind_handle);
      env->valgrind_handle = 0;
      if (env->dxb_mmap.limit)
        env->valgrind_handle = VALGRIND_CREATE_BLOCK(env->dxb_mmap.base, env->dxb_mmap.limit, "mdbx");
    }
#endif /* ENABLE_MEMCHECK */
  } else {
    if (rc != MDBX_UNABLE_EXTEND_MAPSIZE && rc != MDBX_EPERM) {
      ERROR("failed resize datafile/mapping: "
            "present %" PRIuPTR " -> %" PRIuPTR ", "
            "limit %" PRIuPTR " -> %" PRIuPTR ", errcode %d",
            prev_size, size_bytes, prev_limit, limit_bytes, rc);
    } else {
      WARNING("unable resize datafile/mapping: "
              "present %" PRIuPTR " -> %" PRIuPTR ", "
              "limit %" PRIuPTR " -> %" PRIuPTR ", errcode %d",
              prev_size, size_bytes, prev_limit, limit_bytes, rc);
      eASSERT0(env, env->dxb_mmap.limit >= env->dxb_mmap.current);
    }
    if (!env->dxb_mmap.base) {
      env_set_fatal_error(env);
      if (env->txn)
        env->txn->flags |= MDBX_TXN_ERROR;
      rc = MDBX_PANIC;
    }
  }

#if IS_WINDOWS
  if (have_exclusive) {
    imports.srwl_ReleaseExclusive(&env->remap_lock);
  } else {
    imports.srwl_ReleaseShared(&env->remap_lock);
  }
  int err = MDBX_SUCCESS;
  if (suspended) {
    err = osal_resume_threads_after_remap(suspended);
    if (suspended != &array_onstack)
      osal_free(suspended);
  }
  /* release the resizer leaf lock LAST (it was acquired first, reverse order) */
  osal_fastmutex_release(&env->resize_mutex);
#else
  if (should_unlock_rdt)
    lck_rdt_unlock(env);
  int err = osal_fastmutex_release(&env->remap_lock);
#endif /* Windows */
  if (err != MDBX_SUCCESS) {
    FATAL("failed resume-after-remap: errcode %d", err);
    return MDBX_PANIC;
  }
  return rc;
}

/* Turn on/off readahead. It's harmful when the DB is larger than RAM. */
__cold int dxb_set_readahead(const MDBX_env *env, const pgno_t edge, const bool enable, const bool force_whole) {
  eASSERT0(env, edge >= NUM_METAS && edge <= MAX_PAGENO + 1);
  eASSERT0(env, (enable & 1) == (enable != 0));
  const bool toggle = force_whole || ((enable ^ env->lck->readahead_anchor) & 1) || !env->lck->readahead_anchor;
  const pgno_t prev_edge = env->lck->readahead_anchor >> 1;
  const size_t limit = env->dxb_mmap.limit;
  size_t offset = toggle ? 0 : pgno_ceil2os_bytes(env, (prev_edge < edge) ? prev_edge : edge);
  offset = (offset < limit) ? offset : limit;

  size_t length = pgno_ceil2os_bytes(env, (prev_edge < edge) ? edge : prev_edge);
  length = (length < limit) ? length : limit;
  length -= offset;

  eASSERT0(env, 0 <= (intptr_t)length);
  if (length == 0)
    return MDBX_SUCCESS;

  VERBOSE("readahead %s %u..%u", enable ? "ON" : "OFF", bytes2pgno(env, offset), bytes2pgno(env, offset + length));

#if defined(F_RDAHEAD)
  if (toggle && unlikely(fcntl(env->lazy_fd, F_RDAHEAD, enable) == -1))
    return errno;
#endif /* F_RDAHEAD */

  int err;
  void *const ptr = ptr_disp(env->dxb_mmap.base, offset);
  if (enable) {
#if defined(MADV_NORMAL)
    err = madvise(ptr, length, MADV_NORMAL) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif defined(POSIX_MADV_NORMAL)
    err = ignore_enosys(posix_madvise(ptr, length, POSIX_MADV_NORMAL));
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif defined(POSIX_FADV_NORMAL) && defined(POSIX_FADV_WILLNEED)
    err = ignore_enosys(posix_fadvise(env->lazy_fd, offset, length, POSIX_FADV_NORMAL));
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif IS_WINDOWS
    /* no madvise on Windows */
#else
#warning "FIXME"
#endif
    if (toggle) {
      /* NOTE: Seems there is a bug in the Mach/Darwin/OSX kernel,
       * because MADV_WILLNEED with offset != 0 may cause SIGBUS
       * on following access to the hinted region.
       * 19.6.0 Darwin Kernel Version 19.6.0: Tue Jan 12 22:13:05 PST 2021;
       * root:xnu-6153.141.16~1/RELEASE_X86_64 x86_64 */
#if defined(F_RDADVISE)
      struct radvisory hint;
      hint.ra_offset = offset;
      hint.ra_count = unlikely(length > INT_MAX && sizeof(length) > sizeof(hint.ra_count)) ? INT_MAX : (int)length;
      (void)/* Ignore ENOTTY for DB on the ram-disk and so on */ fcntl(env->lazy_fd, F_RDADVISE, &hint);
#elif defined(MADV_WILLNEED)
      err = madvise(ptr, length, MADV_WILLNEED) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
      if (unlikely(MDBX_IS_ERROR(err)))
        return err;
#elif defined(POSIX_MADV_WILLNEED)
      err = ignore_enosys(posix_madvise(ptr, length, POSIX_MADV_WILLNEED));
      if (unlikely(MDBX_IS_ERROR(err)))
        return err;
#elif IS_WINDOWS
      if (imports.PrefetchVirtualMemory) {
        WIN32_MEMORY_RANGE_ENTRY hint;
        hint.VirtualAddress = ptr;
        hint.NumberOfBytes = length;
        (void)imports.PrefetchVirtualMemory(GetCurrentProcess(), 1, &hint, 0);
      }
#elif defined(POSIX_FADV_WILLNEED)
      err = ignore_enosys(posix_fadvise(env->lazy_fd, offset, length, POSIX_FADV_WILLNEED));
      if (unlikely(MDBX_IS_ERROR(err)))
        return err;
#else
#warning "FIXME"
#endif
    }
  } else {
    env_clear_incore_cache(env);
#if defined(MADV_RANDOM)
    err = madvise(ptr, length, MADV_RANDOM) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif defined(POSIX_MADV_RANDOM)
    err = ignore_enosys(posix_madvise(ptr, length, POSIX_MADV_RANDOM));
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif defined(POSIX_FADV_RANDOM)
    err = ignore_enosys(posix_fadvise(env->lazy_fd, offset, length, POSIX_FADV_RANDOM));
    if (unlikely(MDBX_IS_ERROR(err)))
      return err;
#elif IS_WINDOWS
    /* no madvise on Windows */
#else
#warning "FIXME"
#endif /* MADV_RANDOM */
  }

  env->lck->readahead_anchor = (enable & 1) + (edge << 1);
  err = MDBX_SUCCESS;
  return err;
}
