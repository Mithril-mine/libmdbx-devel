/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

/* Mints a fresh non-zero 64-bit value for the lock region's wipe-guard
 * (lck_t::wipe_guard, src/layout-lck.h; the lemma
 * `@anchor:lck-region-wipe-guard` of docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md):
 * the OS entropy of osal_guid() - a fresh UUID where the OS provides one,
 * its salted-hash fallback otherwise - folded to one word. Zero is remapped,
 * for it is the "no guard yet" shape of a region created by a pre-guard
 * build. Runs at the exclusive seize alone, inside the cold open path. */
__cold static uint64_t lck_wipe_guard_mint(MDBX_env *env) {
  const bin128_t guid = osal_guid(env);
  uint64_t guard = guid.l ^ guid.h;
  if (unlikely(guard == 0))
    guard = 1;
  return guard;
}

__cold static int lck_setup_locked(MDBX_env *env, int lck_seize_rc) {
  /* The seize is done by the caller (lck_setup) before this rthc-locked section:
   * the seize may wait for the lck, which must not happen with rthc_lock() held. */

  if (env->lck_mmap.fd == INVALID_HANDLE_VALUE) {
    env->lck = lckless_stub(env);
    lck_options_init_defaults(env, env->lck);
    env->max_readers = UINT_MAX;
    DEBUG("lck-setup:%s%s%s", " lck-less", (env->flags & MDBX_RDONLY) ? " readonly" : "",
          (lck_seize_rc == MDBX_RESULT_TRUE) ? " exclusive" : " cooperative");
    return lck_seize_rc;
  }

  DEBUG("lck-setup:%s%s%s", " with-lck", (env->flags & MDBX_RDONLY) ? " readonly" : "",
        (lck_seize_rc == MDBX_RESULT_TRUE) ? " exclusive" : " cooperative");

  /* the lck-fileid has been captured early by the pathname stat in env_open() and re-verified
   * by the opened descriptor in lck_setup() */
  MDBX_env *inprocess_neighbor = nullptr;
  int err = rthc_neighbor_check(env, &inprocess_neighbor);
  if (unlikely(err != MDBX_SUCCESS))
    return err;
  if (inprocess_neighbor) {
    if ((globals.runtime_flags & MDBX_DBG_LEGACY_MULTIOPEN) == 0 || (inprocess_neighbor->flags & MDBX_EXCLUSIVE) != 0)
      return MDBX_BUSY;
    if (lck_seize_rc == MDBX_RESULT_TRUE) {
      err = lck_downgrade(env);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      lck_seize_rc = MDBX_RESULT_FALSE;
    }
  }

  uint64_t size = 0;
  err = osal_filesize(env->lck_mmap.fd, &size);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  if (lck_seize_rc == MDBX_RESULT_TRUE) {
    /* As many readers as the slots alone would fill the pages with: an application
     * may rely on this rounding up, i.e. ask for less readers than it has. */
    const size_t slots_bytes =
        ceil_powerof2(env->max_readers * sizeof(reader_slot_t) + sizeof(lck_t), globals.sys_pagesize) - sizeof(lck_t);
    size = ceil_powerof2(slots_bytes / sizeof(reader_slot_t) * MDBX_READER_BYTES + sizeof(lck_t), globals.sys_pagesize);
    jitter4testing(false);
  } else {
    if (env->flags & MDBX_EXCLUSIVE)
      return MDBX_BUSY;
    if (size > INT_MAX || (size & (globals.sys_pagesize - 1)) != 0 || size < globals.sys_pagesize) {
      ERROR("lck-file has invalid size %" PRIu64 " bytes", size);
      return MDBX_PROBLEM;
    }
  }

  const size_t maxreaders = ((size_t)size - sizeof(lck_t)) / MDBX_READER_BYTES;
  if (maxreaders < 4) {
    ERROR("lck-size too small (up to %" PRIuPTR " readers)", maxreaders);
    return MDBX_PROBLEM;
  }
  env->max_readers = (maxreaders <= MDBX_READERS_LIMIT) ? (unsigned)maxreaders : (unsigned)MDBX_READERS_LIMIT;

  err = osal_mmap((env->flags & MDBX_EXCLUSIVE) | MDBX_WRITEMAP, &env->lck_mmap, (size_t)size, (size_t)size,
                  lck_seize_rc ? MMAP_OPTION_SETLENGTH | MMAP_OPTION_SEMAPHORE : MMAP_OPTION_SEMAPHORE,
                  env->pathname.lck);
  if (unlikely(err != MDBX_SUCCESS))
    return err;

#ifdef MADV_DODUMP
  err = madvise(env->lck_mmap.lck, size, MADV_DODUMP) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
  if (unlikely(MDBX_IS_ERROR(err)))
    return err;
#endif /* MADV_DODUMP */

#ifdef MADV_WILLNEED
  err = madvise(env->lck_mmap.lck, size, MADV_WILLNEED) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
  if (unlikely(MDBX_IS_ERROR(err)))
    return err;
#elif defined(POSIX_MADV_WILLNEED)
  err = ignore_enosys(posix_madvise(env->lck_mmap.lck, size, POSIX_MADV_WILLNEED));
  if (unlikely(MDBX_IS_ERROR(err)))
    return err;
#endif /* MADV_WILLNEED */

  lck_t *lck = env->lck_mmap.lck;
  if (lck_seize_rc == MDBX_RESULT_TRUE) {
    /* If we succeed got exclusive lock, then nobody is using the lock region and we should initialize LCK-file. */
    /* @anchor: lck-setup-locked-memset-wipe */
    memset(lck, 0, (size_t)size);
    jitter4testing(false);
    /* The wipe births a new incarnation of the region: a fresh guard is minted
     * immediately and published to the region beside the magic, while this
     * environment's copy takes the same value - so this environment never
     * holds a copy other than its region's current one. Any scan whose copy
     * differs from the region's value belongs to an environment of another
     * incarnation, i.e. it observes the second initialization - the state the
     * guard exists to catch (issue
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1117). The mint and
     * the cooperative attach's adopt (below) are unconditional at every
     * MDBX_CHECKING level - the guard's region semantics and layout cost these
     * couple of stores/loads alone - while the scan-side verification
     * (mdbx_reader_list(), src/api-extra.c) is compiled in at
     * MDBX_CHECKING >= 1 only. */
    /* @anchor: lck-region-wipe-guard-mint */
    env->lck_wipe_guard = lck_wipe_guard_mint(env);
    lck->magic_and_version = MDBX_LOCK_MAGIC;
    atomic_store64(&lck->wipe_guard, env->lck_wipe_guard, mo_Relaxed);
  } else {
    if (lck->magic_and_version != MDBX_LOCK_MAGIC) {
      const bool invalid = (lck->magic_and_version >> 8) != MDBX_MAGIC;
      ERROR("lock region has %s", invalid ? "invalid magic"
                                          : "incompatible version (only applications with nearly or the "
                                            "same versions of libmdbx can share the same database)");
      return invalid ? MDBX_INVALID : MDBX_VERSION_MISMATCH;
    }
    if (lck->os_and_format != MDBX_LOCK_FORMAT) {
      ERROR("lock region has os/format signature 0x%" PRIx32 ", expected 0x%" PRIx32
            " (it was made by a libmdbx built for another OS, word width or locking flavor)",
            lck->os_and_format, MDBX_LOCK_FORMAT);
      return MDBX_VERSION_MISMATCH;
    }
    /* A cooperative attach adopts the region's guard as is, zero including
     * (a region created by a pre-guard build), see the `wipe_guard` comment
     * in src/layout-lck.h and the lemma `@anchor:lck-region-wipe-guard`. */
    /* @anchor: lck-region-wipe-guard-adopt */
    env->lck_wipe_guard = atomic_load64(&lck->wipe_guard, mo_Relaxed);
  }

  err = lck_init(env, inprocess_neighbor, lck_seize_rc);
  if (unlikely(err != MDBX_SUCCESS)) {
    eASSERT0(env, MDBX_IS_ERROR(err));
    return err;
  }

  if (lck_seize_rc == MDBX_RESULT_TRUE) {
    /* finalyze LCK-file initialization */
    lck->os_and_format = MDBX_LOCK_FORMAT;
    lck_options_init_defaults(env, lck);
    /* The write-count preset follows the PGOP_STAT option: with the statistics
     * disabled the whole pgops structure is inert and the preset stays zero. */
    lck->pgops.wops.weak = MDBX_ENABLE_PGOP_STAT;
    err = osal_msync(&env->lck_mmap, (size_t)size, MDBX_SYNC_DATA | MDBX_SYNC_SIZE);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("initial-%s for lck-file failed, err %d", "msync/fsync", err);
      eASSERT0(env, MDBX_IS_ERROR(err));
      return err;
    }
  }

  env->lck = lck;
  eASSERT0(env, !MDBX_IS_ERROR(lck_seize_rc));
  return lck_seize_rc;
}

/* Closes the given descriptor of a lck-file and takes an in-process sibling's
 * classic locks back, see lck.h for the contract. */
__cold void lck_closefile_restoring_sibling(MDBX_env *const key_holder, const mdbx_filehandle_t fd) {
  rthc_lock();
  MDBX_env *const sibling = osal_fileid_is_set(&key_holder->lck_fileid) ? rthc_sibling_find(key_holder) : nullptr;
  const int close_rc = osal_closefile(fd);
  if (unlikely(close_rc != MDBX_SUCCESS))
    ERROR("%s, err %u", "close of a lck-file descriptor", close_rc);
  /* The restore follows a failed close as well: whether that close dropped the
   * bytes is what a failed close leaves unknown, and taking back locks the
   * process still holds changes nothing. The code is dropped on purpose: the
   * failure is logged and the sibling is failed by lck_sibling_restore()
   * itself, while the result of the caller's own operation (an open failing
   * for its own reason, a removal done or refused) is not the restore's to
   * change. */
  if (sibling)
    (void)lck_sibling_restore(sibling);
  rthc_unlock();
}

__cold bool lck_inprocess_sibling(const MDBX_env *const key_holder) {
  if (!osal_fileid_is_set(&key_holder->lck_fileid))
    return false;
  rthc_lock();
  const bool found = rthc_sibling_find(key_holder) != nullptr;
  rthc_unlock();
  return found;
}

/* @anchor: lck-setup-entry-conditions */
__cold int lck_setup(MDBX_env *env, mdbx_mode_t mode) {
  eASSERT0(env, env->lazy_fd != INVALID_HANDLE_VALUE);
  eASSERT0(env, env->lck_mmap.fd == INVALID_HANDLE_VALUE);

  /* The rthc-registration is performed first; on POSIX also the neighbors-check by the lck-file's
   * pathname stat, still BEFORE the lck-file is opened: closing any descriptor of the lck-file
   * releases all classic (non-OFD) fcntl-locks of the whole process, thus a refused duplicate-open
   * must not open/close the lck-file at all. On Windows the check is performed after
   * the files are opened (there is no classic-lock loss on descriptor close). The neighbors are
   * detected by the file identities, see rthc_neighbor_check(). */
  rthc_lock();
  int err = rthc_register(env);
#if !IS_WINDOWS
  if (likely(err == MDBX_SUCCESS)) {
    /* the pending lck-fileid has been formed early by the pathname stat in env_open() */
    MDBX_env *inprocess_neighbor = nullptr;
    err = rthc_neighbor_check(env, &inprocess_neighbor);
    if (err == MDBX_SUCCESS && inprocess_neighbor && (globals.runtime_flags & MDBX_DBG_LEGACY_MULTIOPEN) == 0)
      err = MDBX_BUSY;
  }
#endif /* !Windows */
  rthc_unlock();
  if (unlikely(err != MDBX_SUCCESS))
    return err;

  mdbx_filehandle_t lck_fd = INVALID_HANDLE_VALUE;
  err = osal_openfile(MDBX_OPEN_LCK, env, env->pathname.lck, &lck_fd, mode);
  /* Test-only fault site: deterministically force the lck-open to fail with
   * EACCES, turning the environment into lckless mode regardless of the
   * filesystem/permissions (instead of relying on a read-only lock file or a
   * chmod side-effect). Necessary to verify that the meta-pages verdict does
   * not depend on the lock file being present. */
  MPROBE_FAULT(lck_setup_eacces, err);
  if (err != MDBX_SUCCESS) {
    switch (err) {
    /* @anchor: lck-setup-eaccess-exclusive-branch */
    case MDBX_EACCESS:
    case MDBX_EPERM:
      if (F_ISSET(env->flags, MDBX_RDONLY | MDBX_EXCLUSIVE))
        break;
      __fallthrough /* fall through */;
    /* @anchor: lck-setup-rofs-verdict */
    case MDBX_ENOFILE:
    case MDBX_EROFS:
      if (env->flags & MDBX_RDONLY) {
        /* ENSURE the file system is read-only */
        /* @anchor: lck-setup-rofs-check-call */
        int err_rofs = osal_check_fs_rdonly(env->lazy_fd, env->pathname.lck, err);
        if (err_rofs == MDBX_SUCCESS ||
            /* ignore ERROR_NOT_SUPPORTED for exclusive mode */
            (err_rofs == MDBX_ENOSYS && (env->flags & MDBX_EXCLUSIVE)))
          break;
        if (err_rofs != MDBX_ENOSYS)
          err = err_rofs;
      }
      __fallthrough /* fall through */;
    /* @anchor: lck-setup-clean-failure-default */
    default:
      ERROR("unable to open lck-file %" MDBX_PRIsPATH ", env-flags 0x%X, err %d", env->pathname.lck, env->flags, err);
      return err;
    }

    /* LY: without-lck mode (e.g. exclusive or on read-only filesystem) */
    /* @anchor: lck-setup-without-lck-entry */
    env->lck_mmap.fd = INVALID_HANDLE_VALUE;
    /* and there is nothing to match the neighbors by */
    env->lck_fileid.a = env->lck_fileid.b = 0;
    NOTICE("continue %" MDBX_PRIsPATH " within without-lck mode, env-flags 0x%X, lck-error %d", env->pathname.dxb,
           env->flags, err);
  } else {
    /* @anchor: lck-setup-locked-normal-path */
    bool should_check_neighbors = IS_WINDOWS;
    const osal_fileid_t previous = env->lck_fileid;
    err = osal_fileid_by_fd(lck_fd, &env->lck_fileid);
    /* Test-only fault site: inject the failure of the identity query of the
     * just-opened lck descriptor, reaching the failure branch below. */
    MPROBE_FAULT(lck_setup_fileid_err, err);
    /* @anchor: lck-setup-fileid-failure-restore */
    if (unlikely(err != MDBX_SUCCESS)) {
      /* The failed query's result is discarded, not saved over the pending
       * lck-fileid: the restore looks the sibling up by the pending identity,
       * the one formed early by the pathname stat in env_open(). The lookup
       * may miss for two reasons, and they are not the same. The pending
       * identity was never set (the pathname stat's failure is ignored in
       * env_open(), e.g. for a just-created lck-file): there is nothing to
       * look up, the restore is skipped. The identity is stale (the lck-file
       * has been replaced between the stat and the open, which the success
       * path re-verifies below): the lookup can find a sibling registered
       * with that stale identity - of the replaced file, whose locks this
       * close of the new file did not drop - and the restore then acts on
       * that sibling without the drop that justifies it. */
      env->lck_fileid = previous;
      lck_closefile_restoring_sibling(env, lck_fd);
      return err;
    }
    /* Re-verify the actuality of the lck-fileid captured early by the pathname stat
     * (a concurrent rename/replace could swap the file in-between), and publish the fileid
     * before the descriptor, separated by the producer fence. The consumer side is the
     * neighbors-check's and the sibling-search's consumer fence, which stands after the
     * descriptor guard load and orders the guard against the fileid reads (see rthc.c).
     * On POSIX the unordered read is observable only where the pending identity is unset
     * (a just-created lck-file) or differs from the opened file's one, as in the WARNING
     * branch below (the replaced lck-file); on Windows there is no early pathname stat and
     * the window is every concurrent open: the pre-publication fileid is unset for a fresh
     * env, while a reused one (env_close() does not clear lck_fileid, a re-open is allowed)
     * carries its previous identity - reuse only strengthens the fence. The lemma
     * `@anchor:lck-fileid-publication-ordering`
     * (docs/engineering/libmdbx-invariants/lemma-lck-fileid-publication-ordering.md) states the rule. */
    /* @anchor: lck-fileid-reverify-posix-only */
    if (osal_fileid_is_set(&previous) && !IS_WINDOWS && !osal_fileid_eq(&env->lck_fileid, &previous)) {
      WARNING("%s", "the lck-file has been replaced after its identity was captured, using the opened one");
      should_check_neighbors = true;
    }
    osal_fence_producer();
    env->lck_mmap.fd = lck_fd;

    if (should_check_neighbors) {
      /* re-check the neighbors with the updated identity */
      MDBX_env *inprocess_neighbor = nullptr;
      rthc_lock();
      err = rthc_neighbor_check(env, &inprocess_neighbor);
      if (err == MDBX_SUCCESS && inprocess_neighbor &&
          ((globals.runtime_flags & MDBX_DBG_LEGACY_MULTIOPEN) == 0 ||
           (inprocess_neighbor->flags & MDBX_EXCLUSIVE) != 0))
        err = MDBX_BUSY;
      rthc_unlock();
      if (unlikely(err != MDBX_SUCCESS))
        return err;
    }
  }

  /* The seize is performed with rthc_lock() released: it may wait for the lck
   * exclusively held by a sibling thread, which cannot complete its failing open and release
   * the lck until rthc_lock() is released. */
  const int lck_seize_rc = lck_seize(env);
  if (unlikely(MDBX_IS_ERROR(lck_seize_rc)))
    return lck_seize_rc;

  rthc_lock();
  err = lck_setup_locked(env, lck_seize_rc);
  rthc_unlock();
  return err;
}

void env_clear_incore_cache(const MDBX_env *const env) {
  memset(env->lck->mincore_cache.begin, -1, sizeof(env->lck->mincore_cache.begin));
}

/*----------------------------------------------------------------------------*/
/* The dead-owner recovery of the POSIX locking flavors whose lock a dead owner
 * leaves taken. The outcome funnels of the lock and the unlock that every
 * flavor shares are the inline helpers of src/lck.h. */

#if !IS_WINDOWS
__cold int lck_ipclock_ownerdead_hosed(MDBX_env *env, const osal_ipclock_t *ipc) {
  /* We own the mutex. The env is hosed if the dead thread was ours. */
  const bool rlocked = ipc == &env->lck->rdt_lock;
  int rc = MDBX_SUCCESS;
  if (!rlocked && unlikely(env->txn)) {
    env_set_fatal_error(env);
    env->txn = nullptr;
    rc = MDBX_PANIC;
  }
  WARNING("%clock owner died, %s", (rlocked ? 'r' : 'w'), (rc ? "this process' env is hosed" : "recovering"));
  return rc;
}
#endif /* !IS_WINDOWS */

#if !IS_WINDOWS && MDBX_LOCKING != MDBX_LOCKING_POSIX1988 && MDBX_LOCKING != MDBX_LOCKING_POSIX2008
__cold int lck_ipclock_ownerdead_recover(MDBX_env *env, osal_ipclock_t *ipc) {
  const int rc = lck_ipclock_ownerdead_hosed(env, ipc);
  const int check_rc = mvcc_cleanup_dead(env, ipc == &env->lck->rdt_lock, nullptr);
  return (rc == MDBX_SUCCESS) ? ((check_rc == MDBX_SUCCESS) ? MDBX_RESULT_TRUE : check_rc) : rc;
}
#endif /* !IS_WINDOWS && !POSIX1988 && !POSIX2008 */
