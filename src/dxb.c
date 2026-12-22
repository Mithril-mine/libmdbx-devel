/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026
/// \file dxb.c — datafile I/O, header reading, env setup and sync;
///               the resize/readahead path lives in dxb-resize.c.

#include "internals.h"

/* the alias machinery is defined below; in an option-on build (MDBX_META_RW_ALIAS) dxb_setup()
 * creates it before any other meta write, and the pre-held slot comes from dxb_setup() itself,
 * reserved before the main mmap */
__cold static int meta_rw_alias_setup(MDBX_env *env, void *preheld_span);
__cold static size_t meta_rw_prehold_bytes(const MDBX_env *env);
__cold static uintptr_t meta_rw_secret_mint(const MDBX_env *env);

/* The data path's durability and write requests go through the dispatch
 * table (env->osal_io, the io-dispatch.md design record): the flush points
 * for the order/durability moments, msync_range for the mapped transports,
 * kick for the no-lock flushes, write_meta for the meta-region writes.
 * The pgops accounting lives in the implementations. */

__cold int dxb_pwrite(MDBX_env *env, const void *buf, uint64_t offset) {
  const mdbx_filehandle_t fd = osal_io_write_handle(env, true, 0);
#if IS_WINDOWS
  if (fd != env->dxb_mmap.fd)
    return osal_pwrite_ev(fd, env->ioring.async_done, buf, env->ps, offset);
#endif
  return osal_pwrite(fd, buf, env->ps, offset);
}

__cold int dxb_pread(MDBX_env *env, void *buf, uint64_t offset) {
  const mdbx_filehandle_t fd = osal_io_write_handle(env, true, 0);
#if IS_WINDOWS
  if (fd != env->dxb_mmap.fd)
    return osal_pread_ev(fd, env->ioring.async_done, buf, env->ps, offset);
#endif
  return osal_pread(fd, buf, env->ps, offset);
}

__cold int dxb_read_header(MDBX_env *env, meta_t *dest, const int lck_exclusive, const mdbx_mode_t mode_bits,
                           const int preopen_mode) {
  memset(dest, 0, sizeof(meta_t));
  int rc = osal_filesize(env->lazy_fd, &env->dxb_mmap.filesize);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  unaligned_poke_u64(4, dest->sign, DATASIGN_WEAK);
  rc = MDBX_CORRUPTED;

  /* Read twice all meta pages so we can find the latest one. */
  unsigned loop_limit = NUM_METAS * 2;
  /* We don't know the page size on first time. So, just guess it. */
  unsigned guess_pagesize = 0;
  for (unsigned loop_count = 0; loop_count < loop_limit; ++loop_count) {
    if (!guess_pagesize && loop_count == NUM_METAS) {
      /* The first pass failed to latch a pagesize: with a damaged meta-0
       * and a DB pagesize other than the system one, every offset probed
       * above landed mid-page, so the intact meta-1/meta-2 were never
       * really read. Probe the alternative layouts before re-reading:
       * meta-1 always sits exactly one page past the file start, so
       * validating a page read at each power-of-2 candidate offset
       * either latches the true pagesize or leaves the CORRUPTED verdict
       * of the plain schedule unchanged. */
      for (unsigned candidate = MDBX_MIN_PAGESIZE; candidate <= MDBX_MAX_PAGESIZE; candidate <<= 1) {
        if (candidate == globals.sys_pagesize || candidate == env->ps)
          continue; /* such a layout was already probed above */
        /* MDBX_ALIGNAS: casting a plain char array to a page relies on the
         * compiler's goodwill for the meta_validate() peeks, which the
         * stack-packing Clang on macOS/arm64 did not grant (the buffer
         * landed 4-misaligned and tripped the unaligned_peek assertion). */
        MDBX_ALIGNAS(8) char probe[MDBX_MIN_PAGESIZE];
        if (osal_pread(env->lazy_fd, probe, MDBX_MIN_PAGESIZE, candidate) != MDBX_SUCCESS)
          continue; /* beyond the file, such a layout cannot exist */
        page_t *const probe_page = (page_t *)probe;
        const int err = meta_validate(env, page_meta(probe_page), probe_page, 1, &guess_pagesize);
        if (err == MDBX_SUCCESS || guess_pagesize) {
          NOTICE("meta-pages layout discovered, pagesize %u", guess_pagesize);
          break;
        }
      }
    }
    const unsigned meta_number = loop_count % NUM_METAS;
    const unsigned offset = (guess_pagesize             ? guess_pagesize
                             : (loop_count > NUM_METAS) ? env->ps
                                                        : globals.sys_pagesize) *
                            meta_number;

    /* MDBX_ALIGNAS: see the probe above, the same page-cast below. */
    MDBX_ALIGNAS(8) char buffer[MDBX_MIN_PAGESIZE];
    unsigned retryleft = 42;
    while (1) {
      TRACE("reading meta[%d]: offset %u, bytes %u, retry-left %u", meta_number, offset, MDBX_MIN_PAGESIZE, retryleft);
      int err = osal_pread(env->lazy_fd, buffer, MDBX_MIN_PAGESIZE, offset);
      if (err == MDBX_ENODATA && offset == 0 && loop_count == 0 && env->dxb_mmap.filesize == 0) {
        if (mode_bits /* non-zero for DB creation */ != 0)
          VERBOSE("%sexpected empty file (%d, %s)", "", err, mdbx_strerror(err));
        else
          NOTICE("%sexpected empty file (%d, %s)", "un", err, mdbx_strerror(err));
        return err;
      }
#if IS_WINDOWS
      if (err == ERROR_LOCK_VIOLATION) {
        SleepEx(0, true);
        err = osal_pread(env->lazy_fd, buffer, MDBX_MIN_PAGESIZE, offset);
        if (err == ERROR_LOCK_VIOLATION && --retryleft) {
          WARNING("read meta[%u,%u]: %i, %s", offset, MDBX_MIN_PAGESIZE, err, mdbx_strerror(err));
          continue;
        }
        /* A persistent lock violation while opening exclusively means the data
         * file is held by another exclusive env — possibly one reached through
         * a different hard-link, hence with its own lock file, so lck_setup()
         * could not detect the contention. Report the documented MDBX_BUSY
         * rather than the raw winerror. */
        if (err == ERROR_LOCK_VIOLATION && env_exclusive_fastpath(env))
          return MDBX_BUSY;
      }
#endif /* Windows */
      if (err != MDBX_SUCCESS) {
        ERROR("read meta[%u,%u]: %i, %s", offset, MDBX_MIN_PAGESIZE, err, mdbx_strerror(err));
        return err;
      }

      /* MDBX_ALIGNAS: see the probe above, the same page-cast below. */
      MDBX_ALIGNAS(8) char again[MDBX_MIN_PAGESIZE];
      err = osal_pread(env->lazy_fd, again, MDBX_MIN_PAGESIZE, offset);
#if IS_WINDOWS
      if (err == ERROR_LOCK_VIOLATION) {
        SleepEx(0, true);
        err = osal_pread(env->lazy_fd, again, MDBX_MIN_PAGESIZE, offset);
        if (err == ERROR_LOCK_VIOLATION && --retryleft) {
          WARNING("read meta[%u,%u]: %i, %s", offset, MDBX_MIN_PAGESIZE, err, mdbx_strerror(err));
          continue;
        }
        if (err == ERROR_LOCK_VIOLATION && env_exclusive_fastpath(env))
          return MDBX_BUSY; /* see the note above */
      }
#endif /* Windows */
      if (err != MDBX_SUCCESS) {
        ERROR("read meta[%u,%u]: %i, %s", offset, MDBX_MIN_PAGESIZE, err, mdbx_strerror(err));
        return err;
      }

      if (memcmp(buffer, again, MDBX_MIN_PAGESIZE) == 0 || --retryleft == 0)
        break;

      VERBOSE("meta[%u] was updated, re-read it", meta_number);
    }

    if (!retryleft) {
      ERROR("meta[%u] is too volatile, skip it", meta_number);
      continue;
    }

    page_t *const page = (page_t *)buffer;
    meta_t *const meta = page_meta(page);
    rc = meta_validate(env, meta, page, meta_number, &guess_pagesize);
    if (rc != MDBX_SUCCESS)
      continue;

    bool latch;
    if (env->stuck_meta >= 0)
      latch = (meta_number == (unsigned)env->stuck_meta);
    else if (preopen_mode == MDBX_PREOPEN_NONE)
      /* Regular open: prefer a weak checkpoint of the current boot. Whether
       * it is usable is decided below by the lock mode (meta_weak_acceptable):
       * a boot-id match means the data is live, a writable open can
       * steady-sync/promote it, a read-only one requires recovery. The
       * presence of a lock file must not steer this choice: lckless and
       * with-lck opens behave identically here. */
      latch = meta_bootid_match(meta) ? meta_choice_recent(meta->unsafe_txnid, SIGN_IS_STEADY(meta->unsafe_sign),
                                                           dest->unsafe_txnid, SIGN_IS_STEADY(dest->unsafe_sign))
                                      : meta_choice_steady(meta->unsafe_txnid, SIGN_IS_STEADY(meta->unsafe_sign),
                                                           dest->unsafe_txnid, SIGN_IS_STEADY(dest->unsafe_sign));
    else
      switch (preopen_mode) {
      case MDBX_PREOPEN_LEGACY:
      case MDBX_PREOPEN_PROPERLY:
        /* The newest meta-page regardless of its nature/sign, i.e. a raw
         * "most recent" choice: a weak checkpoint on top leads to
         * MDBX_CORRUPTED (legacy) or MDBX_WANNA_RECOVERY (properly) below. */
        latch = meta_choice_recent(meta->unsafe_txnid, SIGN_IS_STEADY(meta->unsafe_sign), dest->unsafe_txnid,
                                   SIGN_IS_STEADY(dest->unsafe_sign));
        break;
      case MDBX_PREOPEN_PESSIMISTIC:
        /* The newest steady checkpoint regardless of the boot-id. */
        latch = meta_choice_steady(meta->unsafe_txnid, SIGN_IS_STEADY(meta->unsafe_sign), dest->unsafe_txnid,
                                   SIGN_IS_STEADY(dest->unsafe_sign));
        break;
      case MDBX_PREOPEN_OPTIMISTIC: {
        /* A weak checkpoint with a matching boot-id is treated as if it was
         * steady, so the newest usable meta-page wins (usable dominates, then
         * the larger txnid). */
        const bool a_usable = SIGN_IS_STEADY(meta->unsafe_sign) || meta_bootid_match(meta);
        const bool b_usable = SIGN_IS_STEADY(dest->unsafe_sign) || meta_bootid_match(dest);
        latch = meta_choice_steady(meta->unsafe_txnid, a_usable, dest->unsafe_txnid, b_usable);
        break;
      }
      default:
        latch = false;
      }
    if (latch) {
      *dest = *meta;
      if (!lck_exclusive && !meta_is_steady(dest))
        loop_limit += 1; /* LY: should re-read to hush race with update */
      VERBOSE("latch meta[%u]", meta_number);
    }
  }

  if (dest->pagesize == 0) {
    ERROR("%s", "no meta-pages, database is corrupted");
    if (!MDBX_IS_ERROR(rc)) {
      /* TODO: try to restore the database by fully checking b-tree structure
       * for the each meta page, if the corresponding option was given */
      return MDBX_CORRUPTED;
    }
    return rc;
  }

  if (preopen_mode == MDBX_PREOPEN_PROPERLY && !meta_is_steady(dest)) {
    ERROR("%s", "the newest checkpoint is not steady, recovery is required");
    return MDBX_WANNA_RECOVERY;
  }

  if (env->stuck_meta < 0 && !(meta_is_steady(dest) || meta_weak_acceptable(env, dest, lck_exclusive) ||
                               (preopen_mode == MDBX_PREOPEN_OPTIMISTIC && meta_bootid_match(dest)))) {
    ERROR("%s", "no usable meta-pages, database is corrupted");
    if (!MDBX_IS_ERROR(rc)) {
      /* TODO: try to restore the database by fully checking b-tree structure
       * for the each meta page, if the corresponding option was given */
      return MDBX_CORRUPTED;
    }
    return rc;
  }

  return MDBX_SUCCESS;
}

#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
void dxb_sanitize_head(MDBX_env *env, pgno_t used) {
  if (!RUNNING_ON_ASAN && !mdbx_running_on_Valgrind())
    return;
  if (env->poison_edge < used)
    env->poison_edge = used;
  VALGRIND_MAKE_MEM_DEFINED(env->dxb_mmap.base, pgno2bytes(env, used));
  MDBX_ASAN_UNPOISON_MEMORY_REGION(env->dxb_mmap.base, pgno2bytes(env, used));
  /* don't touch more, it should be already poisoned */
}

void dxb_sanitize_tail(MDBX_env *env, MDBX_txn *txn) {
  if (!RUNNING_ON_ASAN && !mdbx_running_on_Valgrind())
    return;
  if (txn) { /* transaction start */
    dxb_sanitize_head(env, txn->geo.first_unallocated);
  } else { /* transaction end */
    bool should_unlock = false;
    pgno_t last = MAX_PAGENO + 1;
    if (env->pid != osal_getpid()) {
      /* resurrect after fork */
      return;
    } else if ((env->flags & MDBX_RDONLY) != 0) {
      /* read-only mode, no write-txn, no wlock mutex */
      last = NUM_METAS;
    } else if (env->basal_txn && env->basal_txn->owner == osal_thread_self()) {
      /* this thread owns the write lock (its own write txn or a manual
       * mdbx_txn_lock()), so no writer can be mid-commit concurrently: a
       * fresh tap is race-free here and current even when no txn is live and
       * the stored troika is stale (mdbx_txn_lock() pins the write lock
       * outside any txn, so basal_txn->wr.troika may date the last begin) */
      const troika_t tap = meta_tap(env);
      last = meta_recent(env, &tap).ptr_v->geometry.first_unallocated;
    } else if (lck_txn_lock(env, true) == MDBX_SUCCESS) {
      /* the write lock is free, so no write txn is live: the readers' edges
       * bound every live snapshot and NUM_METAS is the safe poison bound */
      last = NUM_METAS;
      should_unlock = true;
    } else {
      /* a write txn is live on another thread: its snapshot pages above the
       * readers' edges are already unpoisoned by its begin and will be
       * re-poisoned at its own end (same-thread), so there is nothing to do.
       * The liveness could not be decided here without the lock: both
       * env->basal_txn and the troika are mutated by the writer concurrently,
       * and poisoning by a stale foreign-thread view covers the writer's
       * snapshot pages (the bogus "unknown-crash" wild-pointer reads, see
       * https://github.com/Mithril-mine/libmdbx/issues/380) */
      return;
    }

    last = mvcc_largest_this(env, last);
    const pgno_t edge = env->poison_edge;
    if (edge > last) {
      eASSERT0(env, last >= NUM_METAS);
      env->poison_edge = last;
      VALGRIND_MAKE_MEM_NOACCESS(ptr_disp(env->dxb_mmap.base, pgno2bytes(env, last)), pgno2bytes(env, edge - last));
      MDBX_ASAN_POISON_MEMORY_REGION(ptr_disp(env->dxb_mmap.base, pgno2bytes(env, last)), pgno2bytes(env, edge - last));
    }
    if (should_unlock)
      lck_txn_unlock(env);
  }
}
#endif /* ENABLE_MEMCHECK || __SANITIZE_ADDRESS__ */

/* geometry-from-db-32bit-wrap: meta_validate() bounds the page counts only
 * by MAX_PAGENO, so the page-count-by-pagesize products may exceed the
 * address space of a 32-bit host and would silently wrap in the size_t
 * arithmetic, distorting the geometry or disabling the growth. Form the
 * byte values here in 64 bits and check them against the host envelope;
 * the over-envelope geometry is refused cleanly with MDBX_INCOMPATIBLE -
 * the same way an EINVAL from mdbx_env_set_geometry() is reported for the
 * other geometry incompatibilities. Both geometry-from-db branches of
 * dxb_setup() share this formation and these limits (issue https://github.com/Mithril-mine/libmdbx-devel/issues/636).
 */
static int geometry_from_db_bytes(const meta_t *meta, uint64_t geo_bytes[5]) {
  const uint64_t pagesize64 = meta->pagesize;
  const uint64_t geo_pgno[] = {
      meta->geometry.lower,
      meta->geometry.now,
      meta->geometry.upper,
      pv2pages(meta->geometry.grow_pv),
      pv2pages(meta->geometry.shrink_pv),
  };
  for (size_t i = 0; i < ARRAY_LENGTH(geo_pgno); ++i) {
    geo_bytes[i] = geo_pgno[i] * pagesize64;
    if (unlikely(geo_bytes[i] > (uint64_t)INTPTR_MAX)) {
      ERROR("geometry-from-db: %" PRIu64 " bytes does not fit the address space (part %u)", geo_bytes[i], (unsigned)i);
      return MDBX_INCOMPATIBLE;
    }
  }
  return MDBX_SUCCESS;
}

__cold int dxb_setup(MDBX_env *env, const int lck_rc, const mdbx_mode_t mode_bits) {
  meta_t header;
  eASSERT0(env, !(env->flags & ENV_ACTIVE));
  int rc = MDBX_RESULT_FALSE;
  int err = dxb_read_header(env, &header, lck_rc, mode_bits, MDBX_PREOPEN_NONE);
  if (unlikely(err != MDBX_SUCCESS)) {
    if (lck_rc != /* lck exclusive */ MDBX_RESULT_TRUE || err != MDBX_ENODATA || (env->flags & MDBX_RDONLY) != 0 ||
        /* recovery mode */ env->stuck_meta >= 0)
      return LOG_IFERR(err);

    DEBUG("%s", "create new database");
    rc = /* new database */ MDBX_RESULT_TRUE;

    if (!env->geo_in_bytes.now) {
      /* set defaults if not configured */
      err = mdbx_env_set_geometry(env, 0, -1, -1, -1, -1, -1);
      if (unlikely(err != MDBX_SUCCESS))
        return LOG_IFERR(err);
    }

    err = env_page_auxbuffer(env);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);

    header = *meta_init_triplet(env, env->page_auxbuf);
    err = osal_pwrite(env->lazy_fd, env->page_auxbuf, env->ps * (size_t)NUM_METAS, 0);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);

    err = env->osal_io.set_size(env, env->dxb_mmap.filesize = env->dxb_mmap.current = env->geo_in_bytes.now);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);

#if MDBX_CHECKING > 0 || MDBX_DEBUG > 0
    err = dxb_read_header(env, &header, lck_rc, mode_bits, MDBX_PREOPEN_NONE);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);
#endif /* MDBX_CHECKING > 0 || MDBX_DEBUG > 0 */
  }

  VERBOSE("header: root %" PRIaPGNO "/%" PRIaPGNO ", geo %" PRIaPGNO "/%" PRIaPGNO "-%" PRIaPGNO "/%" PRIaPGNO
          " +%u -%u, txn_id %" PRIaTXN ", %s",
          header.trees.main.root, header.trees.gc.root, header.geometry.lower, header.geometry.first_unallocated,
          header.geometry.now, header.geometry.upper, pv2pages(header.geometry.grow_pv),
          pv2pages(header.geometry.shrink_pv), unaligned_peek_u64(4, header.txnid_a), durable_caption(&header));

  if (unlikely((header.trees.gc.flags & DB_PERSISTENT_FLAGS) != MDBX_INTEGERKEY)) {
    ERROR("unexpected/invalid db-flags 0x%x for %s", header.trees.gc.flags, "GC/FreeDB");
    return MDBX_INCOMPATIBLE;
  }
  env->dbs_flags[FREE_DBI] = DB_VALID | MDBX_INTEGERKEY;
  env->kvs[FREE_DBI].clc.k.cmp = ncmp_uint_align4; /* aligned MDBX_INTEGERKEY */
  env->kvs[FREE_DBI].clc.k.lmax = env->kvs[FREE_DBI].clc.k.lmin = 8;
  env->kvs[FREE_DBI].clc.v.cmp = ncmp_lenfast;
  env->kvs[FREE_DBI].clc.v.lmin = 4;
  env->kvs[FREE_DBI].clc.v.lmax = mdbx_env_get_maxvalsize_ex(env, MDBX_INTEGERKEY);
  clc_reset_methods(&env->kvs[FREE_DBI].clc.k);
  clc_reset_methods(&env->kvs[FREE_DBI].clc.v);

  if (env->ps != header.pagesize)
    env_setup_pagesize(env, header.pagesize);
  if ((env->flags & MDBX_RDONLY) == 0) {
    err = env_page_auxbuffer(env);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);
  }

  /* With the exclusive fast i/o path the data file is shareable, so exclusivity
   * must be established by the constant meta/body byte-range locks before this
   * function mutates an *existing* database: the geometry application below and
   * the resize/mmap (osal_fsetsize + osal_mmap SETLENGTH) at the end. env->ps is
   * known only after the non-mutating header read (and env_setup_pagesize just
   * above), which is why the locks are taken here rather than earlier.
   *
   * The new-database branch above does write the meta triplet and set the file
   * size before this point, but that path is only reached for an empty file
   * (dxb_read_header returned ENODATA), which cannot have a concurrent
   * without-lck reader holding a shared data-file lock, and a competing creator
   * is already rejected at the lock-file level (lck_seize + the MDBX_EXCLUSIVE
   * check in lck_setup). So no mutation of a database visible to another env
   * can happen before the locks are taken.
   *
   * A conflicting lock (another exclusive env — including one reached through a
   * different hard-link with its own lock file — or a without-lck reader) makes
   * this fail with MDBX_BUSY before the existing database is resized/remapped.
   * No-op unless env_exclusive_fastpath(). */
  err = windows_seize_exclusive(env);
  if (unlikely(MDBX_IS_ERROR(err)))
    return LOG_IFERR(err);

  size_t expected_filesize = 0;
  const size_t allocated_bytes = pgno2bytes(env, header.geometry.first_unallocated);
  const size_t allocated_aligned2os_bytes = ceil_powerof2(allocated_bytes, globals.sys_allocation_granularity);
  if ((env->flags & MDBX_RDONLY)    /* readonly */
      || lck_rc != MDBX_RESULT_TRUE /* not exclusive */
      || /* recovery mode */ env->stuck_meta >= 0) {
    /* use present params from db: the byte values are formed in 64 bits
     * and the over-envelope geometry is refused - see
     * geometry_from_db_bytes() (geometry-from-db-32bit-wrap). */
    uint64_t geo_bytes[5];
    err = geometry_from_db_bytes(&header, geo_bytes);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);
    err = mdbx_env_set_geometry(env, (intptr_t)geo_bytes[0], (intptr_t)geo_bytes[1], (intptr_t)geo_bytes[2],
                                (intptr_t)geo_bytes[3], (intptr_t)geo_bytes[4], header.pagesize);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("%s: err %d", "could not apply geometry from db", err);
      return (err == MDBX_EINVAL) ? MDBX_INCOMPATIBLE : err;
    }
  } else if (env->geo_in_bytes.now) {
    /* silently growth to last used page */
    if (env->geo_in_bytes.now < allocated_aligned2os_bytes)
      env->geo_in_bytes.now = allocated_aligned2os_bytes;
    if (env->geo_in_bytes.upper < allocated_aligned2os_bytes)
      env->geo_in_bytes.upper = allocated_aligned2os_bytes;

    /* apply preconfigured params, but only if substantial changes:
     *  - upper or lower limit changes
     *  - shrink threshold or growth step
     * But ignore change just a 'now/current' size. */
    if (bytes_ceil2os_bytes(env, env->geo_in_bytes.upper) != pgno2bytes(env, header.geometry.upper) ||
        bytes_ceil2os_bytes(env, env->geo_in_bytes.lower) != pgno2bytes(env, header.geometry.lower) ||
        bytes_ceil2os_bytes(env, env->geo_in_bytes.shrink) != pgno2bytes(env, pv2pages(header.geometry.shrink_pv)) ||
        bytes_ceil2os_bytes(env, env->geo_in_bytes.grow) != pgno2bytes(env, pv2pages(header.geometry.grow_pv))) {

      if (env->geo_in_bytes.shrink && env->geo_in_bytes.now > allocated_bytes)
        /* pre-shrink if enabled */
        env->geo_in_bytes.now = allocated_bytes + env->geo_in_bytes.shrink - allocated_bytes % env->geo_in_bytes.shrink;

      /* сейчас БД еще не открыта, поэтому этот вызов не изменит геометрию, но проверит и скорректирует параметры
       * с учетом реального размера страницы. */
      err = mdbx_env_set_geometry(env, env->geo_in_bytes.lower, env->geo_in_bytes.now, env->geo_in_bytes.upper,
                                  env->geo_in_bytes.grow, env->geo_in_bytes.shrink, header.pagesize);
      if (unlikely(err != MDBX_SUCCESS)) {
        ERROR("%s: err %d", "could not apply preconfigured db-geometry", err);
        return (err == MDBX_EINVAL) ? MDBX_INCOMPATIBLE : err;
      }

      /* altering fields to match geometry given from user */
      expected_filesize = pgno_ceil2os_bytes(env, header.geometry.now);
      header.geometry.now = (pgno_t)bytes_ceil2os_pgno(env, env->geo_in_bytes.now);
      header.geometry.lower = (pgno_t)bytes_ceil2os_pgno(env, env->geo_in_bytes.lower);
      header.geometry.upper = (pgno_t)bytes_ceil2os_pgno(env, env->geo_in_bytes.upper);
      header.geometry.grow_pv = pages2pv(bytes_ceil2os_pgno(env, env->geo_in_bytes.grow));
      header.geometry.shrink_pv = pages2pv(bytes_ceil2os_pgno(env, env->geo_in_bytes.shrink));

      VERBOSE("amending: root %" PRIaPGNO "/%" PRIaPGNO ", geo %" PRIaPGNO "/%" PRIaPGNO "-%" PRIaPGNO "/%" PRIaPGNO
              " +%u -%u, txn_id %" PRIaTXN ", %s",
              header.trees.main.root, header.trees.gc.root, header.geometry.lower, header.geometry.first_unallocated,
              header.geometry.now, header.geometry.upper, pv2pages(header.geometry.grow_pv),
              pv2pages(header.geometry.shrink_pv), unaligned_peek_u64(4, header.txnid_a), durable_caption(&header));
    } else {
      /* fetch back 'now/current' size, since it was ignored during comparison and may differ. */
      env->geo_in_bytes.now = pgno_ceil2os_bytes(env, header.geometry.now);
    }
    ENSURE_OBJ(env, header.geometry.now >= header.geometry.first_unallocated);
  } else {
    /* geo-params are not pre-configured by user, get current values from
     * the meta: the same 64-bit formation and the host-envelope check as
     * the first branch (geometry_from_db_bytes(), issue https://github.com/Mithril-mine/libmdbx-devel/issues/636), then
     * the OS granularity ceil through the pgno_ceil2os_bytes64() twin of pgno_ceil2os_bytes(), whose size_t arithmetic
     * would wrap exactly the over-envelope products being refused. */
    uint64_t geo_bytes[5];
    err = geometry_from_db_bytes(&header, geo_bytes);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);
    env->geo_in_bytes.now = (size_t)pgno_ceil2os_bytes64(geo_bytes[1]);
    env->geo_in_bytes.lower = (size_t)pgno_ceil2os_bytes64(geo_bytes[0]);
    env->geo_in_bytes.upper = (size_t)pgno_ceil2os_bytes64(geo_bytes[2]);
    env->geo_in_bytes.grow = (size_t)pgno_ceil2os_bytes64(geo_bytes[3]);
    env->geo_in_bytes.shrink = (size_t)pgno_ceil2os_bytes64(geo_bytes[4]);
  }

  ENSURE_OBJ(env, env->geo_in_bytes.now >= allocated_bytes);
  if (!expected_filesize)
    expected_filesize = env->geo_in_bytes.now;
  const uint64_t filesize_before = env->dxb_mmap.filesize;
  if (unlikely(filesize_before != env->geo_in_bytes.now)) {
    /* Two directions are possible and must not be conflated:
     *  - `filesize > geo.now`: another process has grown the file, OR our own
     *    earlier commit deferred a shrink (on Windows the mapping cannot be
     *    un-mapped while readers exist, so the meta was written with the
     *    reduced `now` while the file kept its size);
     *  - `filesize < geo.now`: the file is genuinely smaller than the meta
     *    claims and must be grown to match. */
    const char *const direction = (filesize_before > env->geo_in_bytes.now) ? "larger" : "smaller";
    if (lck_rc != /* lck exclusive */ MDBX_RESULT_TRUE) {
      VERBOSE("filesize mismatch (expect %" PRIuPTR "b/%" PRIaPGNO "p, have %" PRIu64 "b/%" PRIu64
              "p, %s), assume other process working or a deferred shrink",
              env->geo_in_bytes.now, bytes2pgno(env, env->geo_in_bytes.now), filesize_before,
              filesize_before >> env->ps2ln, direction);
    } else {
      if (filesize_before != expected_filesize)
        WARNING("filesize mismatch (expect %" PRIuSIZE "b/%" PRIaPGNO "p, have %" PRIu64 "b/%" PRIu64 "p, %s)",
                expected_filesize, bytes2pgno(env, expected_filesize), filesize_before, filesize_before >> env->ps2ln,
                direction);
      if (filesize_before < allocated_bytes) {
        ERROR("last-page beyond end-of-file (last %" PRIaPGNO ", have %" PRIaPGNO ")",
              header.geometry.first_unallocated, bytes2pgno(env, (size_t)filesize_before));
        return MDBX_CORRUPTED;
      }

      if (env->flags & MDBX_RDONLY) {
        if (filesize_before & (globals.sys_pagesize - 1)) {
          ERROR("filesize should be rounded-up to system page size %u", globals.sys_pagesize);
          return MDBX_WANNA_RECOVERY;
        }
        WARNING("%s", "ignore filesize mismatch in readonly-mode");
      } else {
        VERBOSE("will resize datafile to %" PRIuSIZE " bytes, %" PRIaPGNO " pages", env->geo_in_bytes.now,
                bytes2pgno(env, env->geo_in_bytes.now));
      }
    }
  }

  VERBOSE("current boot-id %" PRIx64 "-%" PRIx64 " (%savailable)", globals.bootid.x, globals.bootid.y,
          (globals.bootid.x | globals.bootid.y) ? "" : "not-");

  /* calculate readahead hint before mmap with zero redundant pages */
  const bool readahead =
      !(env->flags & MDBX_NORDAHEAD) && mdbx_is_readahead_reasonable(allocated_bytes, 0) == MDBX_RESULT_TRUE;

  /* The alias machinery below (the secret's mint, the pre-held slot, the alias itself) exists
   * under the MDBX_META_RW_ALIAS build option alone: with the option off (the default) nothing
   * of it is created, meta_rw.scrambled stays zero and the meta commits run the master's
   * two-write pwrite protocol (dxb_pwrite_meta_draft_then_commit()). The option is a compile-time
   * constant, so the gate folds away and costs nothing in the option-off builds. env->flags is
   * final here (the ACCEDE pickup and the mode-flags setup precede dxb_setup()), so one local
   * serves all three gates below. */
  const bool alias_option_applies = MDBX_META_RW_ALIAS && (env->flags & (MDBX_RDONLY | MDBX_WRITEMAP)) == 0;
  /* The alias's secret is minted BEFORE the main mmap, for the OS entropy sources leave mapped
   * regions behind: on Windows the CoCreateGuid/the CryptoAPI calls map their backing sections,
   * and the CI dump of a refused geometry raise shows exactly such regions (COMMIT PAGE_READONLY
   * MEM_MAPPED at +0x1000000..+0x133a000 past the base) occupying the raise-probe zone above the
   * main mapping - a raise into them refuses MDBX_UNABLE_EXTEND_MAPSIZE when the move is not
   * permitted (or is vetoed), and relocates the mapping otherwise. Minted here, before
   * the main osal_mmap(), the leftovers are expected to end up below the later main mapping (the
   * same bottom-up order the pre-held slot relies on) instead of in its growth room. */
  if (alias_option_applies)
    env->meta_rw.secret = meta_rw_secret_mint(env);

  /* The pre-held slot for the alias (see meta_rw_alias_setup()): reserved BEFORE the main mmap,
   * expecting a free region below the later main mapping - the OSes document no placement for a
   * base-less reservation, so meta_rw_alias_setup() verifies where the slot landed and rejects
   * it unless it is below. This reservation is how a below-the-main-mapping VMA is obtained on
   * Windows, where the hint-based candidates alone fail on the crowded layouts. */
  void *alias_span_slot = nullptr;
  if (alias_option_applies && osal_address_hold(0, meta_rw_prehold_bytes(env), &alias_span_slot) != MDBX_SUCCESS)
    alias_span_slot = nullptr /* the slot is the expected-below fallback, the hints remain */;

  err = osal_mmap(env->flags, &env->dxb_mmap, env->geo_in_bytes.now, env->geo_in_bytes.upper,
                  (lck_rc && env->stuck_meta < 0) ? MMAP_OPTION_SETLENGTH : 0, env->pathname.dxb);
  if (unlikely(err != MDBX_SUCCESS)) {
    if (alias_span_slot)
      /* a leaked slot would sit reserved for the process lifetime, but the open must not
       * fail for that - the release failure is reported and the open error is returned */
      LOG_IFERR(osal_address_release(alias_span_slot, meta_rw_prehold_bytes(env)));
    return LOG_IFERR(err);
  }

  /* The read-write alias of the meta pages: created right after the main mmap and before the
   * internal dxb_sync_locked() calls below, so every meta commit of the setup and of the later
   * transactions can go through it (the recovery meta_override() writes keep the master's
   * one-shot shape under the lock-file exclusivity, see its comment in src/meta.c). The in-core
   * mode creates it as well (its datafile is mapped as usual), the read-only and WRITEMAP ones
   * do not (their commits need no meta write through an alias). See meta_rw_alias_setup() above
   * for why the mapped writes bypass the byte-range locks, and the meta-rw-alias lemma of
   * docs/engineering/libmdbx-invariants.md. */
  if (alias_option_applies) {
    err = meta_rw_alias_setup(env, alias_span_slot);
    if (unlikely(err != MDBX_SUCCESS))
      return LOG_IFERR(err);
  }

#if defined(MADV_DONTDUMP)
  err =
      madvise(env->dxb_mmap.base, env->dxb_mmap.limit, MADV_DONTDUMP) ? ignore_enosys_and_eagain(errno) : MDBX_SUCCESS;
  if (unlikely(MDBX_IS_ERROR(err)))
    return LOG_IFERR(err);
#endif /* MADV_DONTDUMP */
#if defined(MADV_DODUMP)
  if (globals.runtime_flags & MDBX_DBG_DUMP) {
    const size_t meta_length_aligned2os = pgno_ceil2os_bytes(env, NUM_METAS);
    err = madvise(env->dxb_mmap.base, meta_length_aligned2os, MADV_DODUMP) ? ignore_enosys_and_eagain(errno)
                                                                           : MDBX_SUCCESS;
    if (unlikely(MDBX_IS_ERROR(err)))
      return LOG_IFERR(err);
  }
#endif /* MADV_DODUMP */

#ifdef ENABLE_MEMCHECK
  env->valgrind_handle = VALGRIND_CREATE_BLOCK(env->dxb_mmap.base, env->dxb_mmap.limit, "mdbx");
#endif /* ENABLE_MEMCHECK */

  eASSERT0(env, allocated_bytes >= pgno2bytes(env, NUM_METAS) && allocated_bytes <= env->dxb_mmap.limit);
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
  if (env->dxb_mmap.filesize > allocated_bytes && env->dxb_mmap.filesize < env->dxb_mmap.limit) {
    VALGRIND_MAKE_MEM_NOACCESS(ptr_disp(env->dxb_mmap.base, allocated_bytes), env->dxb_mmap.filesize - allocated_bytes);
    MDBX_ASAN_POISON_MEMORY_REGION(ptr_disp(env->dxb_mmap.base, allocated_bytes),
                                   env->dxb_mmap.filesize - allocated_bytes);
  }
  env->poison_edge =
      bytes2pgno(env, (env->dxb_mmap.filesize < env->dxb_mmap.limit) ? env->dxb_mmap.filesize : env->dxb_mmap.limit);
#endif /* ENABLE_MEMCHECK || __SANITIZE_ADDRESS__ */

  troika_t troika = meta_tap(env);
#if MDBX_DEBUG > 0
  meta_troika_dump(env, &troika);
#endif
  //-------------------------------- validate/rollback head & steady meta-pages
  if (unlikely(env->stuck_meta >= 0)) {
    /* recovery mode */
    meta_t clone;
    meta_t const *const target = METAPAGE(env, env->stuck_meta);
    err = meta_validate_copy(env, target, &clone);
    if (unlikely(err != MDBX_SUCCESS)) {
      ERROR("target meta[%u] is corrupted", bytes2pgno(env, ptr_dist(payload2page(target), env->dxb_mmap.base)));
      meta_troika_dump(env, &troika);
      return MDBX_CORRUPTED;
    }
  } else /* not recovery mode */
    while (1) {
      const unsigned meta_clash_mask = meta_eq_mask(&troika);
      if (unlikely(meta_clash_mask)) {
        ERROR("meta-pages are clashed: mask 0x%d", meta_clash_mask);
        meta_troika_dump(env, &troika);
        return MDBX_CORRUPTED;
      }

      if (lck_rc != /* lck exclusive */ MDBX_RESULT_TRUE) {
        /* non-exclusive mode,
         * meta-pages should be validated by a first process opened the DB */
        if (troika.recent == troika.prefer_steady)
          break;

        if (!env->lck_mmap.lck) {
          /* LY: without-lck (read-only) mode, so it is impossible that other
           * process made weak checkpoint. */
          ERROR("%s", "without-lck, unable recovery/rollback");
          meta_troika_dump(env, &troika);
          return MDBX_WANNA_RECOVERY;
        }

        /* LY: assume just have a collision with other running process,
         *     or someone make a weak checkpoint */
        VERBOSE("%s", "assume collision or online weak checkpoint");
        break;
      }
      eASSERT0(env, lck_rc == MDBX_RESULT_TRUE);
      /* exclusive mode */

      const meta_ptr_t recent = meta_recent(env, &troika);
      const meta_ptr_t prefer_steady = meta_prefer_steady(env, &troika);
      meta_t clone;
      if (prefer_steady.is_steady) {
        err = meta_validate_copy(env, prefer_steady.ptr_c, &clone);
        if (unlikely(err != MDBX_SUCCESS)) {
          ERROR("meta[%u] with %s txnid %" PRIaTXN " is corrupted, %s needed",
                bytes2pgno(env, ptr_dist(prefer_steady.ptr_c, env->dxb_mmap.base)), "steady", prefer_steady.txnid,
                "manual recovery");
          meta_troika_dump(env, &troika);
          return MDBX_CORRUPTED;
        }
        if (prefer_steady.ptr_c == recent.ptr_c)
          break;
      }

      const pgno_t pgno = bytes2pgno(env, ptr_dist(recent.ptr_c, env->dxb_mmap.base));
      const bool last_valid = meta_validate_copy(env, recent.ptr_c, &clone) == MDBX_SUCCESS;
      eASSERT0(env, !prefer_steady.is_steady || recent.txnid != prefer_steady.txnid);
      if (unlikely(!last_valid)) {
        if (unlikely(!prefer_steady.is_steady)) {
          ERROR("%s for open or automatic rollback, %s", "there are no suitable meta-pages",
                "manual recovery is required");
          meta_troika_dump(env, &troika);
          return MDBX_CORRUPTED;
        }
        WARNING("meta[%u] with last txnid %" PRIaTXN " is corrupted, rollback needed", pgno, recent.txnid);
        meta_troika_dump(env, &troika);
        goto purge_meta_head;
      }

      if (meta_bootid_match(recent.ptr_c)) {
        if (env->flags & MDBX_RDONLY) {
          ERROR("%s, but boot-id(%016" PRIx64 "-%016" PRIx64 ") is MATCH: "
                "rollback NOT needed, steady-sync NEEDED%s",
                "opening after an unclean shutdown", globals.bootid.x, globals.bootid.y,
                ", but unable in read-only mode");
          meta_troika_dump(env, &troika);
          return MDBX_WANNA_RECOVERY;
        }
        WARNING("%s, but boot-id(%016" PRIx64 "-%016" PRIx64 ") is MATCH: "
                "rollback NOT needed, steady-sync NEEDED%s",
                "opening after an unclean shutdown", globals.bootid.x, globals.bootid.y, "");
        header = clone;
        env->lck->unsynced_pages.weak = header.geometry.first_unallocated;
        if (!env->lck->eoos_timestamp.weak)
          env->lck->eoos_timestamp.weak = osal_monotime();
        break;
      }
      if (unlikely(!prefer_steady.is_steady)) {
        ERROR("%s, but %s for automatic rollback: %s", "opening after an unclean shutdown",
              "there are no suitable meta-pages", "manual recovery is required");
        meta_troika_dump(env, &troika);
        return MDBX_CORRUPTED;
      }

    purge_meta_head:
      if (env->flags & MDBX_RDONLY) {
        ERROR("%s and rollback needed: (from head %" PRIaTXN " to steady %" PRIaTXN ")%s",
              "opening after an unclean shutdown", recent.txnid, prefer_steady.txnid, ", but unable in read-only mode");
        meta_troika_dump(env, &troika);
        return MDBX_WANNA_RECOVERY;
      }
      NOTICE("%s and doing automatic rollback: "
             "purge%s meta[%u] with%s txnid %" PRIaTXN,
             "opening after an unclean shutdown", last_valid ? "" : " invalid", pgno, last_valid ? " weak" : "",
             recent.txnid);
      meta_troika_dump(env, &troika);
      ENSURE_OBJ(env, prefer_steady.is_steady);
      err = meta_override(env, pgno, 0, last_valid ? recent.ptr_c : prefer_steady.ptr_c);
      if (err) {
        ERROR("rollback: overwrite meta[%u] with txnid %" PRIaTXN ", error %d", pgno, recent.txnid, err);
        return err;
      }
      troika = meta_tap(env);
      ENSURE_OBJ(env, 0 == meta_txnid(recent.ptr_v));
      ENSURE_OBJ(env, 0 == meta_eq_mask(&troika));
    }

  if (lck_rc == /* lck exclusive */ MDBX_RESULT_TRUE) {
    //-------------------------------------------------- shrink DB & update geo
    /* re-check size after mmap */
    if (floor_powerof2(env->dxb_mmap.current, globals.sys_pagesize) < allocated_bytes) {
      ERROR("unacceptable/unexpected datafile size %" PRIuPTR, env->dxb_mmap.current);
      return MDBX_PROBLEM;
    }
    if (env->dxb_mmap.current != env->geo_in_bytes.now) {
      header.geometry.now = bytes2pgno(env, env->geo_in_bytes.now);
      NOTICE("need update meta-geo to filesize %" PRIuPTR " bytes, aligned %" PRIaPGNO " pages", env->geo_in_bytes.now,
             header.geometry.now);
    }

    const meta_ptr_t recent = meta_recent(env, &troika);
    if (/* не учитываем различия в geo.first_unallocated */
        header.geometry.grow_pv != recent.ptr_c->geometry.grow_pv ||
        header.geometry.shrink_pv != recent.ptr_c->geometry.shrink_pv ||
        header.geometry.lower != recent.ptr_c->geometry.lower ||
        header.geometry.upper != recent.ptr_c->geometry.upper || header.geometry.now != recent.ptr_c->geometry.now) {
      if ((env->flags & MDBX_RDONLY) != 0 ||
          /* recovery mode */ env->stuck_meta >= 0) {
        WARNING("skipped update meta.geo in %s mode: from l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO
                "/s%u-g%u, to l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO "/s%u-g%u",
                (env->stuck_meta < 0) ? "read-only" : "recovery", recent.ptr_c->geometry.lower,
                recent.ptr_c->geometry.now, recent.ptr_c->geometry.upper, pv2pages(recent.ptr_c->geometry.shrink_pv),
                pv2pages(recent.ptr_c->geometry.grow_pv), header.geometry.lower, header.geometry.now,
                header.geometry.upper, pv2pages(header.geometry.shrink_pv), pv2pages(header.geometry.grow_pv));
      } else {
        const txnid_t next_txnid = safe64_txnid_next(recent.txnid);
        if (unlikely(next_txnid > MAX_TXNID)) {
          ERROR("txnid overflow, raise %d", MDBX_TXN_FULL);
          return MDBX_TXN_FULL;
        }
        NOTICE("updating meta.geo: "
               "from l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO "/s%u-g%u (txn#%" PRIaTXN "), "
               "to l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO "/s%u-g%u (txn#%" PRIaTXN ")",
               recent.ptr_c->geometry.lower, recent.ptr_c->geometry.now, recent.ptr_c->geometry.upper,
               pv2pages(recent.ptr_c->geometry.shrink_pv), pv2pages(recent.ptr_c->geometry.grow_pv), recent.txnid,
               header.geometry.lower, header.geometry.now, header.geometry.upper, pv2pages(header.geometry.shrink_pv),
               pv2pages(header.geometry.grow_pv), next_txnid);

        if (unlikely(header.unsafe_txnid != recent.txnid)) {
          const pgno_t recent_pgno = bytes2pgno(env, ptr_dist(recent.ptr_c, env->dxb_mmap.base));
          ERROR("meta[%u] recent steady txnid %" PRIaTXN " != header txnid %" PRIaTXN
                ", this is too unexpected and requires manual analysis.",
                recent_pgno, recent.txnid, header.unsafe_txnid);
          return MDBX_PROBLEM;
        }
        meta_set_txnid(env, &header, next_txnid);
        err = dxb_sync_locked(env, env->flags | txn_shrink_allowed, &header, &troika);
        if (err) {
          ERROR("error %d, while updating meta.geo: "
                "from l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO "/s%u-g%u (txn#%" PRIaTXN "), "
                "to l%" PRIaPGNO "-n%" PRIaPGNO "-u%" PRIaPGNO "/s%u-g%u (txn#%" PRIaTXN ")",
                err, recent.ptr_c->geometry.lower, recent.ptr_c->geometry.now, recent.ptr_c->geometry.upper,
                pv2pages(recent.ptr_c->geometry.shrink_pv), pv2pages(recent.ptr_c->geometry.grow_pv), recent.txnid,
                header.geometry.lower, header.geometry.now, header.geometry.upper, pv2pages(header.geometry.shrink_pv),
                pv2pages(header.geometry.grow_pv), header.unsafe_txnid);
          return err;
        }
      }
    }

    atomic_store32(&env->lck->discarded_tail, bytes2pgno(env, allocated_aligned2os_bytes), mo_Relaxed);

    if ((env->flags & MDBX_RDONLY) == 0 && env->stuck_meta < 0 &&
        (globals.runtime_flags & MDBX_DBG_DONT_UPGRADE) == 0) {
      for (unsigned n = 0; n < NUM_METAS; ++n) {
        meta_t *const meta = METAPAGE(env, n);
        if (unlikely(unaligned_peek_u64(4, &meta->magic_and_version) != MDBX_DATA_MAGIC) ||
            (meta->dxbid.x | meta->dxbid.y) == 0 || (meta->gc_flags & ~DB_PERSISTENT_FLAGS)) {
          const txnid_t txnid = meta_is_used(&troika, n) ? constmeta_txnid(meta) : 0;
          NOTICE("%s %s"
                 "meta[%u], txnid %" PRIaTXN,
                 "updating db-format/guid signature for", meta_is_steady(meta) ? "stead-" : "weak-", n, txnid);
          err = meta_override(env, n, txnid, meta);
          if (unlikely(err != MDBX_SUCCESS) &&
              /* Just ignore the MDBX_PROBLEM error, since here it is
               * returned only in case of the attempt to upgrade an obsolete
               * meta-page that is invalid for current state of a DB,
               * e.g. after shrinking DB file */
              err != MDBX_PROBLEM) {
            ERROR("%s meta[%u], txnid %" PRIaTXN ", error %d", "updating db-format signature for", n, txnid, err);
            return err;
          }
          troika = meta_tap(env);
        }
      }
    }
  } /* lck exclusive, lck_rc == MDBX_RESULT_TRUE */

  //---------------------------------------------------- setup madvise/readahead
  if (allocated_aligned2os_bytes < env->dxb_mmap.current) {
#if defined(MADV_REMOVE)
    if (lck_rc && (env->flags & MDBX_WRITEMAP) != 0 &&
        /* not recovery mode */ env->stuck_meta < 0) {
      VERBOSE("open-MADV_%s %u..%u", "REMOVE (deallocate file space)", env->lck->discarded_tail.weak,
              bytes2pgno(env, env->dxb_mmap.current));
      err = madvise(ptr_disp(env->dxb_mmap.base, allocated_aligned2os_bytes),
                    env->dxb_mmap.current - allocated_aligned2os_bytes, MADV_REMOVE)
                ? ignore_enosys_and_eagain(errno)
                : MDBX_SUCCESS;
      if (unlikely(MDBX_IS_ERROR(err)))
        return LOG_IFERR(err);
    }
#endif /* MADV_REMOVE */
#if defined(MADV_DONTNEED)
    VERBOSE("open-MADV_%s %u..%u", "DONTNEED", env->lck->discarded_tail.weak, bytes2pgno(env, env->dxb_mmap.current));
    err = madvise(ptr_disp(env->dxb_mmap.base, allocated_aligned2os_bytes),
                  env->dxb_mmap.current - allocated_aligned2os_bytes, MADV_DONTNEED)
              ? ignore_enosys_and_eagain(errno)
              : MDBX_SUCCESS;
    if (unlikely(MDBX_IS_ERROR(err)))
      return LOG_IFERR(err);
#elif defined(POSIX_MADV_DONTNEED)
    err = ignore_enosys(posix_madvise(ptr_disp(env->dxb_mmap.base, allocated_aligned2os_bytes),
                                      env->dxb_mmap.current - allocated_aligned2os_bytes, POSIX_MADV_DONTNEED));
    if (unlikely(MDBX_IS_ERROR(err)))
      return LOG_IFERR(err);
#elif defined(POSIX_FADV_DONTNEED)
    err = ignore_enosys(posix_fadvise(env->lazy_fd, allocated_aligned2os_bytes,
                                      env->dxb_mmap.current - allocated_aligned2os_bytes, POSIX_FADV_DONTNEED));
    if (unlikely(MDBX_IS_ERROR(err)))
      return LOG_IFERR(err);
#endif /* MADV_DONTNEED */
  }

  err = dxb_set_readahead(env, bytes2pgno(env, allocated_bytes), readahead, true);
  if (unlikely(err != MDBX_SUCCESS))
    return LOG_IFERR(err);

  return rc;
}

/* Decide whether and how far the datafile can be shrunk.
 *
 * Two-phase: Phase A (`dxb_shrink_maybe`) is pure arithmetic and needs no
 * reader-table scan, so the common "nothing to shrink" case skips the
 * O(readers) `mvcc_snapshot_largest()` entirely. Phase B (`dxb_shrink_bottom`)
 * computes the exact bottom from the largest live snapshot.
 *
 * Both phases are based on the REAL file size (`dxb_mmap.filesize`), not on
 * `geometry.now`. This upholds the invariant "the logical geometry is lowered
 * only together with a successful un-map/fsetsize, and a deferred shrink keeps
 * the predicate true": when a shrink is deferred on Windows (a reader holds the
 * remap-lock shared, so the mapping cannot be unmapped right now), the file
 * keeps its size and the shrink is re-attempted by a later commit.
 *
 * This predicate is intentionally decoupled from the madvise `discarded_tail`
 * gate: `discarded_tail` tracks only the POSIX MADV_DONTNEED machinery and may
 * lag far behind or run ahead of the shrink threshold, so gating the datafile
 * shrink on it is incorrect.
 */
bool dxb_shrink_wanted(const geo_t *const geo, const pgno_t gc_height, const size_t filesize_pgno) {
  if (!geo->shrink_pv)
    return false;
  const pgno_t stockpile_gap = 3 + gc_height * 3;
  const pgno_t shrink_step = pv2pages(geo->shrink_pv);
  return filesize_pgno > geo->first_unallocated && filesize_pgno - geo->first_unallocated > shrink_step + stockpile_gap;
}

static bool dxb_shrink_maybe(const meta_t *const pending, const size_t filesize_pgno) {
  return dxb_shrink_wanted(&pending->geometry, pending->trees.gc.height, filesize_pgno);
}

/* Phase B: the exact shrink target ("bottom") given the largest live snapshot.
 * Returns the new `geometry.now`, or zero as the "nothing to shrink" sentinel —
 * zero is not a usable page number here (a datafile bottom is never below
 * `geometry.lower` >= NUM_METAS), so it cannot collide with a real result. */
static pgno_t dxb_shrink_bottom(const MDBX_env *env, const meta_t *const pending, const pgno_t largest_pgno,
                                const size_t filesize_pgno) {
  const pgno_t stockpile_gap = 3 + pending->trees.gc.height * 3;
  const pgno_t shrink_step = pv2pages(pending->geometry.shrink_pv);
  if (filesize_pgno <= largest_pgno || filesize_pgno - largest_pgno <= shrink_step + stockpile_gap)
    return 0;

  const pgno_t aligner = pending->geometry.grow_pv ? /* grow_step */ pv2pages(pending->geometry.grow_pv) : shrink_step;
  const pgno_t with_stockpile_gap = largest_pgno + stockpile_gap;
  const pgno_t aligned = pgno_ceil2os_pgno(env, (size_t)with_stockpile_gap + aligner - with_stockpile_gap % aligner);
  const pgno_t bottom = (aligned > pending->geometry.lower) ? aligned : pending->geometry.lower;
  return (bottom < filesize_pgno) ? bottom : 0;
}

/* ------------------------------------------------------- the read-write meta alias */
/* The read-write ALIAS view of the datafile's meta-pages region, through which the commit
 * without MDBX_WRITEMAP writes the metas with direct ordered stores (issue
 * https://github.com/Mithril-mine/libmdbx/issues/380). See the meta-rw-alias lemma of
 * docs/engineering/libmdbx-invariants.md; the decoders and the alias-shaped L6 stores live
 * in src/meta.h. The alias is an independent VMA/view of the same file: the POSIX mremap MAYMOVE
 * and the Windows unmap+re-map move (or re-create) the main mapping's view, never the alias, so
 * the stored reference must be absolute (the XOR-scrambled base address) and not an offset. */

/* The coherence check the owner approved: the views of one file mapping object backed by the same
 * file are coherent (MS Learn, CreateFileMapping), and this memcmp proves it at the open and after
 * every Windows reattach - a mismatch fails the open/resize. */
__cold int meta_rw_alias_coherence(const MDBX_env *env, const void *alias_base) {
  /* The two views are the same physical pages, so a mismatch is one of two things: a foreign
   * commit landed between the loads of the two addresses - a transient mixture of the old and
   * new images (the troika double-read pattern) - or the freshly re-created section of a Windows
   * reattach, whose view is briefly not yet the same pages as the main mapping's while the remap
   * settles. The retries give such transient states time to converge, hence the fixed budget of
   * 17 takes with osal_yield() between them - a scheduler-handoff allowance, not a count tied to
   * a single event, for both transient cases above reach here (the open and the reattach). A
   * STABLE mismatch is a genuinely different page under one of the two addresses - our own
   * placement bug or the OS coherence break the owner-approved check exists to catch. */
  for (unsigned attempt = 0;; ++attempt) {
    if (likely(memcmp(alias_base, env->dxb_mmap.base, pgno2bytes(env, NUM_METAS)) == 0))
      return MDBX_SUCCESS;
    if (attempt > 16) {
      ERROR("%s", "the alias view's meta-pages mismatch the main mapping stably");
      return MDBX_CORRUPTED;
    }
    osal_yield();
  }
}

/* The alias view's ACTUAL mapped length for the requested span: clamped to the file/section
 * sizes - a view may not exceed a section on Windows (the tiny zero-geometry databases'
 * sections are smaller than the granularity-rounded span), and only the meta region inside is
 * ever accessed, which is always within the file and the mapping (the geometry lower bound is
 * NUM_METAS pages). Decided at the open, stored in the environment, and RE-CLAMPED by every
 * re-place (the Windows reattach, the relocation after a base move) through this one helper
 * against the CURRENT sizes: a shrink may have moved both below the open-time value, and the
 * section may sit below the file itself - osal_mresize() re-creates the section at the
 * requested size while osal_fsetsize() may fail to truncate a file that another process still
 * maps, leaving the file larger than the section, so clamping by the filesize alone would
 * leave a view longer than its section and fail the (re)place. The stored length must never
 * exceed the section a view is mapped from. */
__cold size_t meta_rw_view_bytes(const MDBX_env *env, const uint64_t requested) {
  uint64_t view = requested;
  if (view > env->dxb_mmap.filesize)
    view = env->dxb_mmap.filesize;
  if (view > (uint64_t)env->dxb_mmap.current)
    view = env->dxb_mmap.current;
  return (size_t)view;
}

/* The bytes of the pre-held slot: the guarded span under the option, the view's span otherwise
 * - exactly, never larger, for the slot must not leave a below-itself gap wide enough for the
 * main view's own reservation to fit in (that would put the main mapping below the slot and
 * void the below-base guarantee). Reserved before the main mmap, see meta_rw_alias_setup(). */
__cold static size_t meta_rw_prehold_bytes(const MDBX_env *env) {
  return (MDBX_META_RW_GUARD != 0) ? 2 * META_RW_ALIAS_GUARD_BYTES + meta_rw_alias_bytes(env)
                                   : meta_rw_alias_bytes(env);
}

/* The candidate for the alias span placed below the main mapping's base: the whole span (the
 * guards included, when the option places them) descends from base by (attempt+1) spans, aligned
 * down to the allocation granularity. Zero when the host address space has no room below. */
__cold static uintptr_t meta_rw_below_hint(const uint64_t base64, const uint64_t span, const unsigned attempt) {
  const uint64_t room = span * (attempt + 1);
  if (base64 <= room || span == 0)
    return 0;
  const uint64_t want = base64 - room;
  return (uintptr_t)(want & ~(uint64_t)(globals.sys_allocation_granularity - 1));
}

/* Places the alias at the given hint: the guarded span under the option, the plain view
 * otherwise (the option is a compile-time constant, the branch folds). */
__cold static int meta_rw_place(const MDBX_env *env, const size_t view, const uintptr_t hint, const bool guarded,
                                void **result_base) {
  if (guarded)
    return osal_alias_guard_map(&env->dxb_mmap, view, hint, result_base);
  return osal_alias_map(&env->dxb_mmap, view, (void *)hint, result_base);
}

/* Places the alias span below the given base: the four descending candidates with the below-check
 * (a hint the system ignored comes out at or above the base - the place that must stay free for
 * the geometry changes - and is rejected and unmapped), then, unless declined, the system choice
 * as the last resort. Returns MDBX_SUCCESS with *placed set and *result_base carrying the view's
 * address, otherwise the last placement error (MDBX_SUCCESS when no candidate was attempted, e.g.
 * no room below the base). A candidate's win sets env->meta_rw.guarded and env->meta_rw.length;
 * the system choice maps the plain view and leaves both as the caller keeps them. The callers'
 * specifics stay around this helper: the setup declines the last resort here and interposes its
 * pre-held-slot fallback before its own system-choice arm; the relocate accepts it and appends
 * its post-steps. */
__cold static int meta_rw_place_below(MDBX_env *env, const uint64_t base64, const size_t view, const bool guarded,
                                      const bool with_system_choice, bool *placed, void **result_base) {
  /* the candidates' step: the whole REQUESTED span (never the clamped length, whose
   * sub-granularity value would collapse the four hints onto fewer distinct addresses) */
  const uint64_t span = guarded ? 2 * (uint64_t)META_RW_ALIAS_GUARD_BYTES + (uint64_t)meta_rw_alias_bytes(env)
                                : (uint64_t)meta_rw_alias_bytes(env);
  int rc = MDBX_SUCCESS;
  /* four descending candidates, stepped by the whole requested span (never less than the OS
   * allocation granularity, so a small file's steps cannot collapse onto one address) */
  for (unsigned attempt = 0; attempt < 4 && !*placed; ++attempt) {
    const uintptr_t hint = meta_rw_below_hint(base64, span, attempt);
    if (hint == 0)
      break;
    rc = meta_rw_place(env, view, hint, guarded, result_base);
    if (unlikely(rc != MDBX_SUCCESS)) {
      VERBOSE("the alias candidate %u failed, errcode %d", attempt, rc);
      continue;
    }
    if (likely((uintptr_t)*result_base < base64)) {
      *placed = true;
      env->meta_rw.guarded = guarded;
      env->meta_rw.length = view;
      VERBOSE("the alias placed below the base at the candidate %u", attempt);
    } else {
      /* the system ignored the hint - the view came out at or above the base */
      VERBOSE("the alias candidate %u came out at or above the base, rejecting", attempt);
      LOG_IFERR(osal_alias_unmap(*result_base, view, 0, guarded));
    }
  }
  if (unlikely(!*placed && with_system_choice)) {
    /* the last resort: let the system choose (the POSIX mremap(MAYMOVE) tolerates a neighbor
     * above the mapping by relocating the main one; a system-chosen alias caps a further raise,
     * what the next relocation heals) */
    VERBOSE("%s", "placing the alias view at the system-chosen address");
    rc = osal_alias_map(&env->dxb_mmap, view, nullptr, result_base);
    *placed = (rc == MDBX_SUCCESS);
  }
  return rc;
}

/* Mints the secret of the XOR-scrambling from osal_guid(): a fresh random value per environment,
 * never logged, never printed. Called by dxb_setup() BEFORE the main mmap - the osal_guid() call
 * takes the entropy through OS calls that leave mapped regions behind (the CoCreateGuid/the
 * CryptoAPI sections on Windows), and any mapping created above the main view sits in the growth
 * room where the geometry-raise probe reserves. */
__cold static uintptr_t meta_rw_secret_mint(const MDBX_env *env) {
  const bin128_t guid = osal_guid(env);
  const uintptr_t secret = (uintptr_t)guid.x ^ (uintptr_t)guid.y ^ (uintptr_t)(ptrdiff_t)env;
  /* a zero secret would make the XOR-scramble transparent (meta_rw_alias_ref_set() repairs a
   * zero SCRAMBLED value only, so the stored reference would be the alias base in clear) */
  return secret ? secret : 1;
}

/* Creates the alias right after the main mmap of dxb_setup() and before the internal
 * dxb_sync_locked() calls of the setup. Only a writable non-WRITEMAP environment
 * creates it, and only under the MDBX_META_RW_ALIAS build option (the dxb_setup()'s gates, with
 * the option off this is never called and no alias exists); the in-core mode creates it as well,
 * for its datafile is mapped as usual. The stores through the
 * alias bypass the byte-range locks: "Locking a region of a file does not prevent reading or
 * writing from a mapped file view" and "If the locking process opens the file a second time, it
 * cannot access the specified region through this second handle until it unlocks the region"
 * (MS Learn, LockFileEx) - the mapped alias is exactly such a second access, which is why the
 * persistent meta-region locks of the Windows exclusive-fastpath (lck-windows.c) cannot stop it.
 *
 * The preheld_span is the address slot that dxb_setup() reserved BEFORE the main mmap, to
 * obtain a below-the-main-mapping VMA there: the region adjacent below an existing mapping is
 * typically occupied by the earlier allocations (the lock file's view, the previous
 * environment's mappings), so the hint-based candidates alone fail on the crowded layouts and
 * a system-chosen view lands above the main mapping - into the very zone the geometry-raise
 * probe reserves (the MDBX_UNABLE_EXTEND_MAPSIZE of the gh0315/gh0334 class). No placement is
 * documented for a base-less reservation (MS Learn documents none for the NULL-base
 * NtAllocateVirtualMemory), so the below-the-main-mapping landing is the design assumption the
 * slot leg verifies: where the placement comes out at or above the main mapping's base, it is
 * rejected and the system choice follows. On POSIX the below-base hint candidates are the
 * working leg and usually win; the slot is not a second chance there - on Linux the top-down
 * allocator places the base-less reservation above the main mapping's base (the later main
 * mmap descends below it), so the slot leg is rejected by its landed-below re-check and the
 * system choice follows. The slot earns its keep on Windows, whose bottom-up allocator lands a
 * base-less reservation below the later mappings - exactly the crowded-layout rescue above. */
__cold static int meta_rw_alias_setup(MDBX_env *env, void *preheld_span) {
  eASSERT0(env, env->meta_rw.scrambled == 0);
  eASSERT0(env, (env->flags & (MDBX_RDONLY | MDBX_WRITEMAP)) == 0 && env->dxb_mmap.base != nullptr);
  /* The alias view is placed BELOW the main mapping's base, on every platform: every geometry
   * change (lower/now/upper, any limit raise) extends the datafile's address usage upward only.
   * The POSIX growth is the mremap in place (needs free space above), the adjacent-extension
   * attempt at base+limit, or the same-base un-map/remap; the Windows one probes free space
   * directly above the main view's reservation (the osal_mresize() NtAllocateVirtualMemory
   * check, whose conflict refuses MDBX_UNABLE_EXTEND_MAPSIZE only without the move permission
   * or under the NOSTICKYTHREADS/live-reader veto, and proceeds to the relocating un-map/remap
   * otherwise) or extends the section within the already-reserved view - NtExtendSection
   * extends the section, never the address space. An alias placed above the mapping would cap
   * the raise, so it goes below the base: four descending candidates are tried, and the pre-held
   * slot (reserved before the main mmap, see above) is the second chance, rejected unless it
   * lands below; the system choice is the last resort. */
  const uint64_t base64 = (uint64_t)(uintptr_t)env->dxb_mmap.base;
  /* the actual mapped length: the NUM_METAS-pages span clamped to the file/section size (a view
   * may not exceed a section on Windows), decided here once and reused for every unmap; the
   * pre-held slot path overwrites it with the slot's own placed length, which the clamp has
   * bounded to this one */
  size_t view = meta_rw_view_bytes(env, meta_rw_alias_bytes(env));
  /* the guarded placement is the option's shape: the guarded span for the candidates and the
   * slot, the plain view otherwise (a compile-time constant - the branches fold) */
  const bool guarded_wanted = MDBX_META_RW_GUARD != 0;
  void *base = nullptr;
  env->meta_rw.guarded = false;
  bool placed = false;
  /* the four descending candidates below the main mapping, via the shared placement; the helper's
   * system-choice last resort is declined here, for the pre-held slot (below) is the second
   * chance and the last resort follows it */
  int rc = meta_rw_place_below(env, base64, view, guarded_wanted, false, &placed, &base);
  /* the pre-held slot: reserved before the main mmap, expected to land below the main mapping
   * (the OSes document no placement for a base-less reservation) - verified below, and
   * rejected when it comes out at or above the main mapping's base, for an alias there would
   * cap the geometry raise exactly like a system-chosen one. POSIX maps into the held
   * reservation with MAP_FIXED (no release-remap, no race - the own-reservation pattern);
   * Windows releases the MEM_RESERVE span first (a section view cannot map inside a
   * reservation). The callee releases the whole slot on its failures and zeroes its
   * out-parameters, so the slot is either consumed or gone after this call. */
  if (unlikely(placed && preheld_span)) {
    /* a candidate won: the pre-held slot stays unused, and an unconsumed slot would sit
     * reserved for the process lifetime - on Linux right above the main mapping */
    LOG_IFERR(osal_address_release(preheld_span, meta_rw_prehold_bytes(env)));
  }
  if (unlikely(!placed) && preheld_span) {
    /* the pre-held slot, see the comment above: reserved before the main mmap, mapped into on
     * POSIX (MAP_FIXED, the own-reservation pattern), release-then-place on Windows. The callee
     * releases the whole slot on its failures and zeroes its out-parameters, so the slot is
     * either consumed or gone after this call. */
    size_t placed_view = 0;
    rc = osal_alias_place_preheld(&env->dxb_mmap, view, meta_rw_prehold_bytes(env), preheld_span, guarded_wanted, &base,
                                  &placed_view);
    if (likely(rc == MDBX_SUCCESS)) {
      if (likely((uintptr_t)base < base64)) {
        VERBOSE("%s", "the alias placed into the pre-held slot, below the main mapping");
        placed = true;
        env->meta_rw.guarded = guarded_wanted;
        env->meta_rw.length = placed_view;
        env->meta_rw.slot_span = meta_rw_prehold_bytes(env);
        /* the placed length is the unmap's view truth from here on (the POSIX guarded slot maps
         * the caller's clamp; any slot tail beyond it stays a bare reservation) */
        view = placed_view;
      } else {
        /* the design assumption failed: the slot did not land below the main mapping, the
         * place that must stay free for the geometry changes - the placement is rejected and
         * the slot is released whole (the POSIX unmap frees the bare reservation beyond the
         * view, the Windows one frees the flanks and the view), the system choice follows */
        VERBOSE("%s", "the pre-held slot came out at or above the main mapping, rejecting");
        LOG_IFERR(osal_alias_unmap(base, placed_view, meta_rw_prehold_bytes(env), guarded_wanted));
      }
    } else {
      VERBOSE("the pre-held slot placement failed, errcode %d", rc);
    }
  }
  if (unlikely(!placed)) {
    /* the last resort: let the system choose (the POSIX mremap(MAYMOVE) tolerates a neighbor
     * above the mapping by relocating the main one) */
    VERBOSE("%s", "placing the alias view at the system-chosen address");
    rc = osal_alias_map(&env->dxb_mmap, view, nullptr, &base);
    placed = (rc == MDBX_SUCCESS);
  }
  if (unlikely(!placed)) {
    env->meta_rw.length = 0;
    env->meta_rw.guarded = false;
    return LOG_IFERR(rc);
  }
  rc = meta_rw_alias_coherence(env, base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    LOG_IFERR(osal_alias_unmap(base, view, env->meta_rw.slot_span, env->meta_rw.guarded));
    env->meta_rw.length = 0;
    env->meta_rw.slot_span = 0;
    return LOG_IFERR(rc);
  }
  env->meta_rw.length = view;
  /* the secret was minted by dxb_setup() before the main mmap (see meta_rw_secret_mint()) */
  meta_rw_alias_ref_set(env, base);
  return MDBX_SUCCESS;
}

/* Re-places the alias relative to the NEW base after a resize has moved that base away (the POSIX
 * mremap(MAYMOVE) or the un-map/remap leg). Without this the alias stays at its old address, which
 * on a top-down move lands above the moved base - the place that must stay free for the geometry
 * changes: the next raise then refuses MDBX_UNABLE_EXTEND_MAPSIZE because of the process's OWN
 * alias, including the acceptance of a foreign raise at the start of a transaction (src/txn.c),
 * against the contract stated in mdbx.h. A base that moved UP leaves the alias already below it:
 * the span-end check below returns at once, nothing is unmapped and no no-alias window opens.
 * The length and the span principle are the setup's ones, so are the four descending candidates
 * below the new base (meta_rw_place_below()); the system choice is the last resort, whose capping
 * of a further raise is healed by the next relocation. On Windows this is a no-op by design:
 * across the remap window the alias is detached (the scrambled reference is zero) and reattached
 * at its old address for the frozen-writer protocol (see dxb-resize.c), so the relocation is not
 * applied there. Called with no live write transaction of this process (a base move is vetoed
 * otherwise, see dxb_resize()), so no thread can hold the alias address in a register.
 * A failure after the old view was unmapped leaves the environment without the alias - the
 * caller falls back to the pwrite transport (an ERROR is logged, the scrambled reference is
 * already zeroed); a failed unmap of the old view keeps the alias alive and serving, only the
 * raises stay capped until the next relocation attempt. */
__cold int meta_rw_alias_relocate_after_move(MDBX_env *env) {
  if (unlikely(!meta_rw_alias_present(env)))
    return MDBX_SUCCESS;
  void *const old_base = (void *)meta_rw_scramble(env, env->meta_rw.scrambled);
  const bool guarded = env->meta_rw.guarded;
  /* The span the relocation would free - the unmap below's own arithmetic: a base moved UP (e.g.
   * by a bottom-up allocator) leaves this span ending at or below the new base, where the alias
   * caps no raise and no re-place is needed. */
  const uintptr_t span_begin = (uintptr_t)ptr_disp(old_base, guarded ? -(ptrdiff_t)META_RW_ALIAS_GUARD_BYTES : 0);
  const size_t span_bytes =
      env->meta_rw.slot_span ? env->meta_rw.slot_span : osal_alias_span_bytes(env->meta_rw.length, guarded);
  if (span_begin + span_bytes <= (uintptr_t)env->dxb_mmap.base)
    return MDBX_SUCCESS;
  int rc = osal_alias_unmap(old_base, env->meta_rw.length, env->meta_rw.slot_span, guarded);
  if (unlikely(rc != MDBX_SUCCESS)) {
    /* the alias is likely still alive at its old, now-raised-over address: keep the scrambled
     * reference and the slot bookkeeping, everything keeps working until the next attempt */
    WARNING("unable unmap the alias for the relocation, errcode %d - raises stay capped", rc);
    return MDBX_SUCCESS;
  }
  env->meta_rw.slot_span = 0;
  env->meta_rw.scrambled = 0;
  env->meta_rw.guarded = false;
  /* the re-clamp of every re-place, the open-time decision refreshed against the CURRENT
   * file/section sizes (the stored length may exceed a shrunk file or a re-created smaller
   * section, see meta_rw_view_bytes()); the unmap above kept the old length, for that is what
   * the old view was mapped with */
  const size_t view = meta_rw_view_bytes(env, env->meta_rw.length);
  env->meta_rw.length = view;
  const uint64_t base64 = (uint64_t)(uintptr_t)env->dxb_mmap.base;
  void *base = nullptr;
  bool placed = false;
  rc = meta_rw_place_below(env, base64, view, guarded, true, &placed, &base);
  if (unlikely(!placed)) {
    env->meta_rw.length = 0;
    return LOG_IFERR(rc);
  }
  rc = meta_rw_alias_coherence(env, base);
  if (unlikely(rc != MDBX_SUCCESS)) {
    LOG_IFERR(osal_alias_unmap(base, view, 0, env->meta_rw.guarded));
    env->meta_rw.guarded = false;
    env->meta_rw.length = 0;
    return LOG_IFERR(rc);
  }
  meta_rw_alias_ref_set(env, base);
  return MDBX_SUCCESS;
}

__cold void meta_rw_alias_destroy(MDBX_env *env) {
  if (likely(!meta_rw_alias_present(env)))
    return;
  void *const base = (void *)meta_rw_scramble(env, env->meta_rw.scrambled);
  const bool guarded = env->meta_rw.guarded;
  env->meta_rw.scrambled = 0;
  env->meta_rw.secret = 0;
  env->meta_rw.guarded = false;
  /* the lengths are read before they are zeroed: the POSIX leg frees the whole slot span, the
   * Windows one the view with its flanks - a failed unmap is reported, nothing else can be
   * done at the teardown */
  LOG_IFERR(osal_alias_unmap(base, env->meta_rw.length, env->meta_rw.slot_span, guarded));
  env->meta_rw.length = 0;
  env->meta_rw.slot_span = 0;
}

/* The commit protocol without MDBX_WRITEMAP (the L6 stores of meta_update_begin/-end, through the
 * alias): the readers consume the main mapping, whose views of the same file are coherent with the
 * alias, so the ordered stores make every intermediate state unselectable - the identity is erased
 * first (a reader sees a zero or half-zeroed txnid pair), the complete image follows, and the
 * release-store of txnid_b commits it atomically for them. This replaces the draft-then-commit
 * pwrite() pair, whose page-cache copies were NOT ordered (the kernel copies with fast-string
 * operations whose stores may become visible out of address order, TSO included; issues
 * https://github.com/Mithril-mine/libmdbx-devel/issues/710 and
 * https://github.com/Mithril-mine/libmdbx/issues/380); the alias transport requires the
 * MDBX_META_RW_ALIAS build option, the pwrite pair of dxb_pwrite_meta_draft_then_commit() below
 * serves the option-off builds. The single idempotent pwrite of the same
 * complete meta through the meta handle carries only the durability (write parity with the master
 * branch) - it rewrites the bytes the alias has already stored. Called only for the troika's tail;
 * the head's sign-only re-commit is handled by the caller. Single writer under the writer lock,
 * no CAS. The stores cannot fail: the errors come only from the durability pwrite below (and the
 * meta-sync after it) - see the failure-model note at the L6 stores of src/meta.h. */
static int dxb_alias_meta_commit(MDBX_env *env, meta_t *const alias, const meta_t *const target,
                                 const meta_t *const pending) {
  meta_alias_update_begin(env, alias, pending->unsafe_txnid);
  /* the immutable header fields, which the L6 stores don't carry: copied in the begin phase,
   * while the meta is unselectable, so the view holds the complete image and the idempotent
   * pwrite below carries no correction, only the write parity (meta_alias_header_stores()) */
  meta_alias_header_stores(alias, pending);
  alias->geometry = pending->geometry;
  alias->trees.gc = pending->trees.gc;
  alias->trees.main = pending->trees.main;
  eASSERT0(env, alias->trees.gc.flags == MDBX_INTEGERKEY);
  eASSERT0(env, check_table_flags(alias->trees.main.flags));
  alias->canary = pending->canary;
  memcpy(alias->pages_retired, pending->pages_retired, 8);
  memcpy(alias->sign, pending->sign, 8);
  meta_alias_update_end(env, alias, unaligned_peek_u64(4, pending->txnid_b));
  osal_fence_producer();
  return env->osal_io.write_meta(env, pending, sizeof(meta_t), ptr_dist(target, env->dxb_mmap.base));
}

/* Rewrites a meta on the failure path of dxb_sync_locked() by the same stores with the saved old
 * image. Unlike the commit path above, the undo may start from the target holding the PENDING
 * identity - the greatest valid txnid, one a reader can select - for the commit may have failed
 * after the identity landed, or the meta-sync after the whole write succeeded. So the undo erases
 * the identity FIRST by the release-store zeroing txnid_b: the meta then reads invalid whatever
 * the rest of the copy holds, the complete old image follows under this invalidity, and the
 * release-store of the old txnid_b restores the troika's oldest pair, unselectable again, onto the
 * already-complete old image. The single idempotent pwrite through the meta handle carries the
 * durability and the disk's parity, as above. */
__cold static int dxb_alias_meta_undo(MDBX_env *env, meta_t *const alias, const meta_t *const target,
                                      const meta_t *const src) {
  meta_rw_alias_assert(env, alias);
  /* the same L6 shape as the commit, with the saved old image: the identity is erased (both
   * halves - the pending one included, so no begin-shape ordering assert applies), the complete
   * old image follows under the invalidity, and the release-store of the old txnid_b restores
   * the troika's oldest pair, unselectable again, onto the already-complete old image */
  meta_update_erase_stores(alias);
  osal_fence_producer();
  alias->geometry = src->geometry;
  alias->trees.gc = src->trees.gc;
  alias->trees.main = src->trees.main;
  alias->canary = src->canary;
  memcpy(alias->pages_retired, src->pages_retired, 8);
  memcpy(alias->sign, src->sign, 8);
  /* the saved image whole: its immutable header and bootid, not the current process's stamps
   * (meta_alias_header_stores(), and the commit-stores split of meta_update_end_stores()) */
  meta_alias_header_stores(alias, src);
  unaligned_poke_u64(4, alias->txnid_a, unaligned_peek_u64(4, src->txnid_a));
  jitter4testing(true);
  memcpy(&alias->bootid, &src->bootid, 16);
  meta_update_commit_stores(alias, unaligned_peek_u64(4, src->txnid_b));
  osal_fence_producer();
  return env->osal_io.write_meta(env, src, sizeof(meta_t), ptr_dist(target, env->dxb_mmap.base));
}

/* The two undo shapes of the alias commit's failure paths, called from both failure sites of
 * dxb_sync_locked() (the commit's write failure and the fsync failure after it) so that the
 * shapes stay beside their kin instead of a backward jump into another branch's block. Both are
 * best-effort: their own failures are logged and the commit's original rc keeps propagating. */
__cold static void dxb_alias_undo_head(MDBX_env *env, meta_t *const alias, const meta_t *const target,
                                       const meta_t *const undo_meta) {
  /* The head target's undo: the only way here is a failed fsync after a successful sign-only
   * write, so the head holds the complete steady image - the newest, selectable meta. Erasing
   * its identity, as the tail's undo does, would transiently invalidate the newest meta and make
   * a reader miss the data this thread has just committed (the effect measured and reported on
   * the issue's thread). The old and new images differ by the sign alone and both signs of a
   * complete image are legitimate, so the head's undo is a single write of the old weak sign -
   * no identity erasure, no invalidation window. */
  memcpy(alias->sign, undo_meta->sign, 8);
  osal_fence_producer();
  LOG_IFERR(env->osal_io.write_meta(env, undo_meta->sign, sizeof(undo_meta->sign),
                                    ptr_dist(target->sign, env->dxb_mmap.base)));
}
__cold static void dxb_alias_undo_tail(MDBX_env *env, meta_t *const alias, const meta_t *const target,
                                       const meta_t *const undo_meta) {
  /* On a failure, the pagecache still contains the new data: write some old data back, to
   * prevent it from being used - the undo stores through the alias plus the idempotent write,
   * whose pre-zeroing of txnid_b handles the case of the pending identity already landed. */
  LOG_IFERR(dxb_alias_meta_undo(env, alias, target, undo_meta));
}

/* ----------------------------------------------------------------------------- */
/* The master's two-write pwrite() commit protocol: the transport of the meta commit without
 * MDBX_WRITEMAP when no alias exists, i.e. in every build with the MDBX_META_RW_ALIAS option
 * off (the default, master parity). Restored from the history (the pre-alias state of this
 * file), for the alias replaced it entirely when it became the only transport. */

/* Writes a meta to the disk in two steps: the draft with the identity erased, then the complete
 * image with the actual identity. The readers see the meta-page through the mapping while pwrite()
 * copies it, and the copy is NOT
 * ordered: the kernel copies with fast-string operations (rep movsb on the CPUs with ERMS), whose
 * stores may become visible out of address order on any architecture, TSO included (Intel SDM Vol. 3A,
 * "Fast-String Operation and Out-of-Order Stores"; issues https://github.com/Mithril-mine/libmdbx-devel/issues/710
 * and https://github.com/Mithril-mine/libmdbx/issues/380). A reader consumes a meta only through the
 * troika selection, which takes the greatest valid txnid, and the page being updated here is the
 * troika's tail - the oldest one - so while its txnid pair reads the previous values, no reader can
 * select it, whatever mixture of the old and new fields is visible mid-copy. Therefore the draft write
 * erases the identity (both txnid_a and txnid_b zeroed, the weak sign) and puts all the other fields,
 * so no transition state is selectable; the commit write then puts the identity (the actual txnid pair
 * and the sign) onto the already-complete image, whose other fields it rewrites with the same values
 * the draft has put - any state visible during it is the complete new meta. The draft goes through
 * the lazy descriptor, for it is scratch not to be pushed through the write-through handle; except
 * the Windows exclusive-fastpath, where the persistent per-handle byte-range lock of the meta region
 * is held through the meta handle and a locked region may be written only through the lock owner
 * (lck-windows.c). The identity write always goes through the meta handle, which is the write-through
 * dsync descriptor when the durability requires the meta to persist immediately. Called only for
 * the troika's tail; the head's sign-only re-commit is handled by the caller. The two copies are
 * ordered for the readers by the syscall boundary itself - the first write's bytes are complete in
 * the page cache before the second write issues its stores - so the fence between them is
 * belt-and-suspenders for the thread-local aspect of the two buffered writes. */
static int dxb_pwrite_meta_draft_then_commit(MDBX_env *env, const meta_t *const target, const meta_t *const src) {
  meta_t draft = *src;
  memset(draft.txnid_a, 0, sizeof(draft.txnid_a));
  memset(draft.txnid_b, 0, sizeof(draft.txnid_b));
  unaligned_poke_u64(4, draft.sign, DATASIGN_WEAK);
  /* the draft is scratch not to be pushed through the write-through handle,
     except the Windows exclusive-fastpath, where the persistent per-handle
     byte-range lock of the meta region is held through the meta handle and a
     locked region may be written only through the lock owner (lck-windows.c) */
  int rc = osal_pwrite(env_exclusive_fastpath(env) ? osal_io_meta_handle(env) : env->lazy_fd, &draft, sizeof(draft),
                       ptr_dist(target, env->dxb_mmap.base));
  if (likely(rc == MDBX_SUCCESS)) {
    /* The fence orders the draft's stores before the commit write: between the two writes every
     * observable state has either the zeroed txnid pair (the meta reads an invalid/zero txnid) or the
     * original oldest one (unselectable), so no reader can take an inconsistent meta. */
    osal_fence_producer();
    rc = env->osal_io.write_meta(env, src, sizeof(meta_t), ptr_dist(target, env->dxb_mmap.base));
  }
  return rc;
}

/* Rewrites a meta to the disk on the failure path of dxb_sync_locked(). Unlike the commit path above,
 * the undo may start from the target holding the PENDING identity - the greatest valid txnid, one a
 * reader can select - for the commit write may have failed after the identity landed, or the meta-sync
 * may fail after the whole write succeeded. So the undo erases the identity FIRST by zeroing txnid_b
 * alone: the meta then reads invalid (a half-zeroed pair, or the zero txnid below MIN_TXNID) whatever
 * the rest of the copy holds, the draft with the old fields follows under this invalidity, and the
 * final write restores the original identity - the troika's oldest pair, unselectable again - onto the
 * already-complete old image. The handles are those of the commit path: the lazy descriptor except
 * the Windows exclusive-fastpath, as above. */
static int dxb_pwrite_meta_undo(MDBX_env *env, const meta_t *const target, const meta_t *const src) {
  const uint64_t zero_txnid = 0;
  /* the handle choice is the draft's one, see dxb_pwrite_meta_draft_then_commit() */
  int rc = osal_pwrite(env_exclusive_fastpath(env) ? osal_io_meta_handle(env) : env->lazy_fd, &zero_txnid,
                       sizeof(zero_txnid), ptr_dist(target->txnid_b, env->dxb_mmap.base));
  if (likely(rc == MDBX_SUCCESS)) {
    osal_fence_producer();
    rc = dxb_pwrite_meta_draft_then_commit(env, target, src);
  }
  return rc;
}

/* The two undo shapes of the pwrite commit's failure paths, the pwrite counterparts of
 * dxb_alias_undo_head()/dxb_alias_undo_tail() above with the same head/tail semantics: called
 * from both failure sites of dxb_sync_locked() (the commit's write failure and the fsync failure
 * after it) so that the shapes stay beside their kin. Both are best-effort: their own failures
 * are logged and the commit's original rc keeps propagating. */
__cold static void dxb_pwrite_meta_undo_head(MDBX_env *env, const meta_t *const target, const meta_t *const undo_meta) {
  /* The head target's undo: the rationale is stated at dxb_alias_undo_head() above and applies
   * here verbatim (the same head/tail undo semantics, the same single sign write) - this pwrite
   * shape only lacks the alias store, for it has no alias view to store through. */
  LOG_IFERR(env->osal_io.write_meta(env, undo_meta->sign, sizeof(undo_meta->sign),
                                    ptr_dist(target->sign, env->dxb_mmap.base)));
}
__cold static void dxb_pwrite_meta_undo_tail(MDBX_env *env, const meta_t *const target, const meta_t *const undo_meta) {
  /* On a failure, the pagecache still contains the new data: write some old data back, to
   * prevent it from being used - the undo's pre-zeroing of txnid_b handles the case of the
   * pending identity already landed. */
  LOG_IFERR(dxb_pwrite_meta_undo(env, target, undo_meta));
}

/* The meta-write mechanics of the merged commit-tail point (the
 * io-dispatch.md design record, the PR B.1 rework): the engine's own part
 * of the tail, called back by the point between its order and durability
 * steps. Applies the commit's sign (the point's order step has gated the
 * steady one - the I1 order is the point's structure now, no flag assert
 * is needed), then transports the image: the WRITEMAP stores (the
 * mapping's own, the AVOID_MSYNC write through the write_meta point), the
 * alias's ordered stores, or the master's draft-then-commit pwrite pair -
 * with the write-failure undo of the fd transports. The already-steady
 * skip returns after the sign: the order step has run, the accounting is
 * reset, and there is nothing to write nor to flush. */
MDBX_INTERNAL int dxb_meta_write(MDBX_env *env, const osal_io_commit_t *req) {
  meta_t *const pending = req->pending;
  meta_t *const target = req->target;
  /* the commit-sign site: the sign action of this commit (OSAL_SIGN_*) -
   * the steady-sign rule's direct witness (the tests read the last value
   * against the expected sign per mode and flush position) */
  MPROBE_COLLECT(osal_io_commit_sign, req->sign_action);
  switch (req->sign_action) {
  case OSAL_SIGN_STEADY:
    /* the meta is signed steady only over the order step's success (the
       point's structure); the commit's durability accounting follows */
    meta_sign_as_steady(pending);
    atomic_store64(&env->lck->eoos_timestamp, 0, mo_Relaxed);
    atomic_store64(&env->lck->unsynced_pages, 0, mo_Relaxed);
    break;
  case OSAL_SIGN_KEEP:
    /* the single-page NOMETASYNC shortcut (master's skip_lastmeta_sync):
     * the pending's own sign rides as is, the accounting stays */
    break;
  default:
    eASSERT0(env, env->lck->unsynced_pages.weak > 0);
    /* Может быть нулевым если unsynced_pages > 0 в результате спиллинга.
     * eASSERT0(env, env->lck->eoos_timestamp.weak != 0); */
    unaligned_poke_u64(4, pending->sign, DATASIGN_WEAK);
    break;
  }
  if (req->skip_write)
    return MDBX_SUCCESS;

  if (req->flags & MDBX_WRITEMAP) {
    jitter4testing(true);
    if (likely(!req->head_target)) {
      /* LY: 'invalidate' the meta. */
      MPROBE_COLLECT(commit_meta_update_begin, 0);
      meta_update_begin(env, target, pending->unsafe_txnid);
      unaligned_poke_u64(4, target->sign, DATASIGN_WEAK);
#if MDBX_CHECKING > 0 || MDBX_DEBUG > 0
      /* debug: provoke failure to catch a violators, but don't touch pagesize
       * to allow readers catch actual pagesize. */
      void *provoke_begin = &target->trees.gc.root;
      void *provoke_end = &target->sign;
      memset(provoke_begin, 0xCC, ptr_dist(provoke_end, provoke_begin));
      jitter4testing(false);
#endif /* MDBX_CHECKING > 0 || MDBX_DEBUG > 0 */

      /* LY: update info */
      target->geometry = pending->geometry;
      target->trees.gc = pending->trees.gc;
      target->trees.main = pending->trees.main;
      eASSERT0(env, target->trees.gc.flags == MDBX_INTEGERKEY);
      eASSERT0(env, check_table_flags(target->trees.main.flags));
      target->canary = pending->canary;
      memcpy(target->pages_retired, pending->pages_retired, 8);
      jitter4testing(true);

      /* LY: 'commit' the meta */
      meta_update_end(env, target, unaligned_peek_u64(4, pending->txnid_b));
      jitter4testing(true);
      eASSERT1(env, coherency_check_meta(env, target, true));
      MPROBE_COLLECT(commit_meta_update_done, 0);
    } else {
      /* dangerous case (target == head), only sign could
       * me updated, check assertions once again */
      eASSERT0(env, !meta_is_steady(target) && meta_is_steady(pending));
      MPROBE_COLLECT(commit_meta_update_begin, 0);
    }
    memcpy(target->sign, pending->sign, 8);
    osal_fence_producer();
    MPROBE_COLLECT(commit_meta_update_done, 0);
    jitter4testing(true);
    if (!env->incore && MDBX_AVOID_MSYNC) {
      /* the write transport of the mapped leg: the meta page goes through
       * the write_meta point, its durability is the point's next step */
      const page_t *page = payload2page(target);
      MPROBE_COLLECT(commit_meta_sync_begin, 0);
      int rc = env->osal_io.write_meta(env, page, env->ps, ptr_dist(page, env->dxb_mmap.base));
      if (likely(rc == MDBX_SUCCESS))
        osal_flush_incoherent_mmap(target, sizeof(meta_t), globals.sys_pagesize);
      return rc;
    }
    return MDBX_SUCCESS;
  }

  eASSERT0(env, pending->trees.gc.flags == MDBX_INTEGERKEY);
  eASSERT0(env, check_table_flags(pending->trees.main.flags));
  /* The commit branches on the alias's presence (never on the MDBX_META_RW_ALIAS option
   * directly): with the alias the metas go by the direct ordered stores through it
   * (dxb_alias_meta_commit()), without it - by the master's draft-then-commit pwrite() pair
   * (dxb_pwrite_meta_draft_then_commit()). Both transports share the durability write of the
   * complete image and the failure handling below, whose undo shapes differ by the target
   * (head/tail) and by the transport. The decoded alias pointer exists only as this frame's
   * local: it never outlives the commit, nothing stores it, and it stays valid across a
   * Windows remap only because the reattach maps the alias view again at the same address. */
  MPROBE_COLLECT(commit_meta_update_begin, 0);
  int rc;
  if (req->head_target) {
    /* The sign-only re-commit of the head meta (the weak-to-steady upgrade): `legal4overwrite`
     * proved the image differs from the target by the 8-byte sign alone, and both signs of
     * this complete image are legitimate for the readers, so a single write of the sign suffices -
     * the in-place store the WRITEMAP branch makes here (meta_sign_as_steady()). Both commit
     * protocols below are for the troika's tail; this page is the head. With the alias, the
     * sign is first stored through it, so the mapping's readers see it at once. A failed write
     * leaves the old weak sign of a complete meta on the disk (the steady sign of the fsynced
     * data reads as the steady-sync-needed state), there is nothing to undo. */
    if (req->alias) {
      memcpy(req->alias->sign, pending->sign, 8);
      osal_fence_producer();
    }
    rc = env->osal_io.write_meta(env, pending->sign, sizeof(pending->sign), ptr_dist(target->sign, env->dxb_mmap.base));
    MPROBE_FAULT(meta_commit_sign_fault, rc);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc; /* the old weak sign of this complete meta is still on the disk, nothing to undo */
  } else {
    /* the commit by the transport of this build: the alias's stores when the alias exists,
     * the draft-then-commit pwrite() pair otherwise. The fault site mutates the returned code
     * after the stores and the durability write - the undo below then starts with the pending
     * identity already landed, the case its pre-zeroing of txnid_b handles. */
    rc = req->alias ? dxb_alias_meta_commit(env, req->alias, target, pending)
                    : dxb_pwrite_meta_draft_then_commit(env, target, pending);
    MPROBE_FAULT(meta_commit_write_fault, rc);
    if (unlikely(rc != MDBX_SUCCESS)) {
      /* this is the tail target's commit, so the tail's undo shape alone applies here */
      DEBUG("%s", "write failed, disk error?");
      req->meta_undo(env, req);
      return rc;
    }
  }
  osal_flush_incoherent_mmap(target, sizeof(meta_t), globals.sys_pagesize);
  MPROBE_COLLECT(commit_meta_update_done, 0);
  return MDBX_SUCCESS;
}

/* The undo of an already-written meta on the durability step's failure: the
 * shapes differ by the target (head/tail) and by the transport, see the
 * dxb_alias_undo_head()/dxb_alias_undo_tail()/dxb_pwrite_meta_undo_head()/
 * dxb_pwrite_meta_undo_tail() kin above. Best-effort, as the write-failure
 * undo inside dxb_meta_write(). */
MDBX_INTERNAL void dxb_meta_undo(MDBX_env *env, const osal_io_commit_t *req) {
  if (req->head_target) {
    if (req->alias)
      dxb_alias_undo_head(env, req->alias, req->target, req->undo);
    else
      dxb_pwrite_meta_undo_head(env, req->target, req->undo);
  } else {
    if (req->alias)
      dxb_alias_undo_tail(env, req->alias, req->target, req->undo);
    else
      dxb_pwrite_meta_undo_tail(env, req->target, req->undo);
  }
}

/* The engine's completion of the commit (the io-dispatch.md design record,
 * the PR B.3 rework): everything of dxb_sync_locked() that follows the
 * commit's I/O and is logically unrelated to it - the coherency check of
 * the written meta, the meta_sync_txnid store, the troika tap with the
 * writing-txn chain's refresh (lemma sync-tap-writer-chain of
 * docs/engineering/module-interfaces.md), the shrink's resize and the
 * oldest-refresh toggle. Consumed by the commit implementations
 * (req->done) after their durability step succeeds - never on the
 * already-steady skip, never on a failure. */
static int dxb_commit_done(MDBX_env *env, const osal_io_commit_t *req) {
  meta_t *const pending = req->pending;
  meta_t *const target = req->target;
  int rc;

  uint64_t timestamp = 0;
  /* coverity[array_null] */
  while ("workaround for https://libmdbx.dqdkfa.ru/dead-github/issues/269") {
    rc = coherency_check_written(env, pending->unsafe_txnid, target,
                                 bytes2pgno(env, ptr_dist(target, env->dxb_mmap.base)), &timestamp);
    if (likely(rc == MDBX_SUCCESS))
      break;
    if (unlikely(rc != MDBX_RESULT_TRUE))
      return rc;
  }

  const uint32_t sync_txnid_dist = ((req->flags & MDBX_NOMETASYNC) == 0) ? 0
                                   : ((req->flags & MDBX_WRITEMAP) == 0 || MDBX_AVOID_MSYNC)
                                       ? MDBX_NOMETASYNC_LAZY_FD
                                       : MDBX_NOMETASYNC_LAZY_WRITEMAP;
  env->lck->meta_sync_txnid.weak = pending->txnid_a[__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__].weak - sync_txnid_dist;

  /* The deliberate whole-troika_t store through the pointer argument, followed by the refresh of
   * the writing-txn chain's troika below (lemma sync-tap-writer-chain of
   * docs/engineering/module-interfaces.md). A false positive: every caller passes a full-size
   * troika_t - &env->basal_txn->wr.troika (env_sync(), mdbx_env_set_geometry()), &txn->wr.troika
   * (txn_basal_commit(), gc_alloc_ex(), defrag_load_gc()) or a local (dxb_setup()); the full
   * enumeration lives in the lemma. GCC 15, having inlined mdbx_env_close_ex() => env_sync() =>
   * dxb_sync_locked(), models the destination as its first member `fsm` (1 byte) and reports the
   * whole-struct store as -Wstringop-overflow. The intermediate local gives the return value a
   * full-size object that the analysis sizes correctly.
   * Workaround for https://github.com/Mithril-mine/libmdbx-devel/issues/937 */
  const troika_t tap = meta_tap(env);
  troika_t *const tap_dest = req->troika;
  *tap_dest = tap;
  for (MDBX_txn *txn = env->basal_txn; txn; txn = txn->nested)
    if (tap_dest != &txn->wr.troika)
      txn->wr.troika = tap;

  /* LY: shrink datafile if needed */
  if (unlikely(req->shrink_pages)) {
    VERBOSE("shrink to %" PRIaPGNO " pages (-%zu)", pending->geometry.now, req->shrink_pages);
    rc = dxb_resize(env, pending->geometry.first_unallocated, pending->geometry.now, pending->geometry.upper,
                    txn_shrink_allowed);
    if (rc != MDBX_SUCCESS && rc != MDBX_EPERM && rc != MDBX_UNABLE_EXTEND_MAPSIZE)
      return rc;
    if (rc == MDBX_SUCCESS) {
      /* The shrink actually succeeded: clear the rate-limit timestamp, so a
       * FOLLOW-UP shrink-warranted commit is not throttled just because it
       * falls inside the MDBX_opt_shrink_retry_period window.
       * The throttle is meant for DOOMED attempts (a foreign process keeps the
       * file mapped, or the remap-lock was not obtainable); one that succeeded
       * proves there is no obstacle, so the very next warranted commit must be
       * free to shrink again immediately. The field exists only on Windows,
       * where shrink-through-un-map is the costly path the throttle protects. */
#if IS_WINDOWS
      env->shrink_last_attempt = 0;
#endif /* IS_WINDOWS */
    }
    if (rc != MDBX_SUCCESS) {
      /* The shrink was DEFERRED: on Windows an in-process reader
       * holds the remap-lock shared, so the mapping cannot be un-mapped and the
       * file keeps its larger size for now. The meta-page above was written with
       * the reduced `geometry.now` (the logical size), while the physical file
       * size is tracked separately by `dxb_mmap.filesize`.
       *
       * Keep the runtime geometry in sync with the meta (`geo_in_bytes.now`
       * mirrors `meta.geometry.now`, the logical size), so that
       * `mdbx_env_info_ex().mi_geo.current` matches a freshly started txn's
       * `geo.now` and `mdbx_env_chk()`'s `txn->geo.now == mi_geo.current /
       * pagesize` assertion holds. The physical file (`dxb_mmap.filesize` /
       * `dxb_mmap.current`) legitimately stays larger until the shrink succeeds
       * — that transient "logical < physical" state IS the deferred shrink.
       *
       * The shrink is re-attempted by a later commit because dxb_shrink_maybe()
       * / dxb_shrink_bottom() are based on the real file size, and dxb_setup()
       * reconciles the geometry on reopen. There is no way to roll the file back
       * while readers exist, so this deferral is the regular outcome, not an
       * error. */
      env->geo_in_bytes.now = pgno2bytes(env, pending->geometry.now);
    }
    eASSERT1(env, coherency_check_meta(env, target, true));
  }

  lck_t *const lck = env->lck_mmap.lck;
  if (likely(lck))
    /* toggle oldest refresh */
    atomic_store32(&lck->rdt_refresh_flag, false, mo_Relaxed);

  return MDBX_SUCCESS;
}

/* The commit's preparation (the io-dispatch.md design record, the PR B.3
 * rework): the engine's decisions ahead of the commit finale's ONE dispatch
 * call - the commit's I/O context (the pending extent and its growth
 * against the steady checkpoint - the implementations' grade derivation's
 * inputs), the steady-sign decision, the target selection, the saved undo
 * image of the fd transports - everything logically unrelated to I/O,
 * extracted from dxb_sync_locked()'s former inline orchestration into this
 * dxb function. The request is filled completely: the shape fields, the
 * callbacks (the meta-write mechanics, the undo, the completion) and the
 * preparation's products (the troika destination, the shrink decision). */
static int dxb_commit_prepare(MDBX_env *env, unsigned flags, meta_t *const pending, troika_t *const troika,
                              size_t shrink_pages, meta_t *const undo_image, osal_io_commit_t *req) {
  const meta_t *const meta0 = METAPAGE(env, 0);
  const meta_t *const meta1 = METAPAGE(env, 1);
  const meta_t *const meta2 = METAPAGE(env, 2);
  const meta_ptr_t head = meta_recent(env, troika);

  /* the commit's I/O context for the implementations' grade derivation
   * (the pending extent and its growth against the steady checkpoint -
   * master's SIZE-bit inputs): the points derive their shapes from it, no
   * meta taps on the flush path */
  const uint64_t snap_unsynced_pages = atomic_load64(&env->lck->unsynced_pages, mo_Relaxed);
  env->io_pending_extent = pending->geometry.first_unallocated;
  env->io_pending_grew = pending->geometry.first_unallocated > meta_prefer_steady(env, troika).ptr_c->geometry.now;

  /* The steady-sign rule (the owner's concept of 22.12): the sign follows
   * the order guarantee of this commit's flush path - with the write order
   * preserved the reader either does not see the new meta, or sees it with
   * its data intact; without the guarantee the meta signs WEAK, never
   * steady. The guarantee holds when nothing is unsynced (the data stands
   * self-synced by the write-through shape's natural order), on the mapped
   * MS_SYNC leg (it runs per mode, the flush positions are not its
   * subjects), for the NOMETASYNC push-served shape (the writeback hint is
   * not a flush request, the temporal separation keeps the order), where
   * the survey's RAM-backed proof makes the order question vacuous, and -
   * of course - wherever no explicit verdict removes the order step. The
   * user's definitely-no verdict is honoured verbatim: the flush request
   * of the order step is not issued, no order guarantee remains for a
   * commit whose data sits in the page cache - such metas sign WEAK and
   * the unsynced accounting keeps growing (the responsibility is the
   * user's, documented; no flush is sneaked back). */
  /* @anchor:osal-io-commit-sign-rule */
  const bool mapped_direct = (flags & MDBX_WRITEMAP) != 0 && !MDBX_AVOID_MSYNC;
  const bool order_guaranteed = snap_unsynced_pages == 0 || mapped_direct ||
                                ((flags & MDBX_NOMETASYNC) != 0 && osal_io_push_flush_free(env)) ||
                                env->osal_io.caps.ram_backed || env->osal_io.flush_policy != FLUSH_POLICY_DEFINITELY_NO;
  const bool shortcut = order_guaranteed && snap_unsynced_pages == 1 && (flags & MDBX_NOMETASYNC) != 0;
  const unsigned sign_action = shortcut ? OSAL_SIGN_KEEP
                               : ((flags & ENV_UNSYNC) != 0 && snap_unsynced_pages != 0) || !order_guaranteed
                                   ? OSAL_SIGN_WEAK
                                   : OSAL_SIGN_STEADY;
  const bool weak = sign_action == OSAL_SIGN_WEAK;
  /* the order step is required when the steady shape commits over
   * unsynced pages, except the single-page shortcut above */
  const bool order_required = snap_unsynced_pages != 0 && !weak && !shortcut;

  eASSERT1(env, coherency_check_meta(env, pending, true));

  /* the target selection: the head's re-commit (the weak-to-steady
   * upgrade, or the already-steady skip) or the troika's tail */
  const bool legal4overwrite = head.txnid == pending->unsafe_txnid &&
                               !memcmp(&head.ptr_c->trees, &pending->trees, sizeof(pending->trees)) &&
                               !memcmp(&head.ptr_c->canary, &pending->canary, sizeof(pending->canary)) &&
                               !memcmp(&head.ptr_c->geometry, &pending->geometry, sizeof(pending->geometry));
  meta_t *target;
  bool skip_write = false;
  if (head.txnid == pending->unsafe_txnid) {
    ENSURE_OBJ(env, legal4overwrite);
    if (!head.is_steady && !weak)
      target = (meta_t *)head.ptr_c;
    else {
      NOTICE("skip update meta%" PRIaPGNO " for txn#%" PRIaTXN ", since it is already steady",
             payload2page(head.ptr_c)->pgno, head.txnid);
      /* the skip still runs the point's order step and the callback's sign
       * (the steady head's data must reach storage, the accounting must be
       * reset) - the write and the durability are what is skipped */
      skip_write = true;
      target = (meta_t *)head.ptr_c;
    }
  } else {
    const unsigned troika_tail = troika->tail_and_flags & 3;
    ENSURE_OBJ(env, troika_tail < NUM_METAS && troika_tail != troika->recent && troika_tail != troika->prefer_steady);
    target = (meta_t *)meta_tail(env, troika).ptr_c;
  }

  DEBUG("writing meta%" PRIaPGNO " = root %" PRIaPGNO "/%" PRIaPGNO ", geo %" PRIaPGNO "/%" PRIaPGNO "-%" PRIaPGNO
        "/%" PRIaPGNO " +%u -%u, txn_id %" PRIaTXN ", %s",
        payload2page(target)->pgno, pending->trees.main.root, pending->trees.gc.root, pending->geometry.lower,
        pending->geometry.first_unallocated, pending->geometry.now, pending->geometry.upper,
        pv2pages(pending->geometry.grow_pv), pv2pages(pending->geometry.shrink_pv), pending->unsafe_txnid,
        durable_caption(pending));

  DEBUG("meta0: %s, %s, txn_id %" PRIaTXN ", root %" PRIaPGNO "/%" PRIaPGNO,
        (meta0 == head.ptr_c) ? "head"
        : (meta0 == target)   ? "tail"
                              : "stay",
        durable_caption(meta0), constmeta_txnid(meta0), meta0->trees.main.root, meta0->trees.gc.root);
  DEBUG("meta1: %s, %s, txn_id %" PRIaTXN ", root %" PRIaPGNO "/%" PRIaPGNO,
        (meta1 == head.ptr_c) ? "head"
        : (meta1 == target)   ? "tail"
                              : "stay",
        durable_caption(meta1), constmeta_txnid(meta1), meta1->trees.main.root, meta1->trees.gc.root);
  DEBUG("meta2: %s, %s, txn_id %" PRIaTXN ", root %" PRIaPGNO "/%" PRIaPGNO,
        (meta2 == head.ptr_c) ? "head"
        : (meta2 == target)   ? "tail"
                              : "stay",
        durable_caption(meta2), constmeta_txnid(meta2), meta2->trees.main.root, meta2->trees.gc.root);

  /* the pending's sign is the callback's own first act (between the point's
     order and durability steps), so the pre-sign state is asserted here by
     the decision itself; the already-steady skip is master's early return
     before these asserts, so they are evaluated on the writing path only */
  if (!skip_write) {
    eASSERT1(env, pending->unsafe_txnid != constmeta_txnid(meta0) || (!weak && !meta_is_steady(meta0)));
    eASSERT1(env, pending->unsafe_txnid != constmeta_txnid(meta1) || (!weak && !meta_is_steady(meta1)));
    eASSERT1(env, pending->unsafe_txnid != constmeta_txnid(meta2) || (!weak && !meta_is_steady(meta2)));
  }

  eASSERT0(env, ((env->flags ^ flags) & MDBX_WRITEMAP) == 0);
  ENSURE_OBJ(env, target == head.ptr_c || constmeta_txnid(target) < pending->unsafe_txnid);

  const bool fd_transports = (flags & MDBX_WRITEMAP) == 0;
  if (fd_transports)
    /* the saved old image of the target: the fd transports' undo shapes
     * rewrite it on a failure - the write-failure undo inside the
     * callback, the durability one through meta_undo. The WRITEMAP stores
     * have no undo (the master's own shape). The image lives in the
     * caller's frame (dxb_sync_locked()) - the request's undo pointer must
     * stay valid across the dispatch call it is consumed in. */
    *undo_image = *target;

  req->flags = flags;
  req->pending = pending;
  req->target = target;
  req->undo = fd_transports ? undo_image : nullptr;
  req->alias = fd_transports ? (meta_rw_alias_present(env) ? meta_rw_alias(env, target) : nullptr) : nullptr;
  req->sign_action = sign_action;
  req->order = order_required;
  req->head_target = target == (meta_t *)head.ptr_c;
  req->skip_write = skip_write;
  req->meta_durability = (flags & (MDBX_NOMETASYNC | ENV_UNSYNC)) == 0;
  req->order_bytes = pgno_ceil2sp_bytes(env, pending->geometry.first_unallocated);
  req->done = dxb_commit_done;
  req->troika = troika;
  req->shrink_pages = shrink_pages;
  req->meta_write = dxb_meta_write;
  req->meta_undo = dxb_meta_undo;
  return MDBX_SUCCESS;
}

/* The preparation's shrink scan (the io-dispatch.md design record, the PR
 * B.3 rework): the madvise-discard and the datafile-shrink conditions of
 * dxb_sync_locked() - everything logically unrelated to the commit's I/O,
 * extracted into this dxb function. May force the steady shape (the
 * shrink-guarantee argument), may forward the pending's txnid; the
 * returned count is the completion's resize decision (req->shrink_pages). */
static int dxb_sync_shrink_scan(MDBX_env *env, unsigned *flags, meta_t *const pending, const meta_ptr_t head,
                                const troika_t *const troika, size_t *shrink_out) {
  const size_t filesize_pgno = (size_t)(env->dxb_mmap.filesize >> env->ps2ln);

  /* LY: check conditions to discard unused pages via MADV_DONTNEED (POSIX
   * only). Gated by `discarded_tail`, a property of this madvise machinery
   * alone and deliberately NOT used to gate the datafile shrink below. */
  const size_t prev_discarded_pgno = atomic_load32(&env->lck->discarded_tail, mo_Relaxed);
  const bool need_discard_scan = prev_discarded_pgno >= pending->geometry.first_unallocated + env->madv_threshold;
  if (prev_discarded_pgno < pending->geometry.first_unallocated)
    env->lck->discarded_tail.weak = pending->geometry.first_unallocated;

  /* LY: check conditions to shrink the datafile; see dxb_shrink_maybe()/
   * dxb_shrink_bottom() for the rationale (real filesize, decoupled from
   * `discarded_tail`, two-phase). A deferred shrink (a reader holds the
   * remap-lock, so the mapping cannot be unmapped right now) is re-attempted
   * by a later commit because the predicate reads the real file size.
   *
   * On Windows the OS kernel is unable to shrink a mapped file (a mapped
   * section cannot be truncated), so the shrink has to un-map/remap and thus
   * needs the exclusive remap-lock, which an in-process reader may hold
   * shared for an unbounded time, so
   * the attempt can be deferred in dxb_resize(). To keep such a deferral
   * cheap, the `force steady` below is additionally gated on the steady
   * checkpoint's allocated pages being beyond the new end of the file: once a
   * shrink has been attempted (whether or not it succeeded) that checkpoint
   * is no longer beyond `bottom`, so a repeated attempt neither clears
   * MDBX_NOMETASYNC/ENV_UNSYNC again nor pays another full durable sync. */
  const bool shrink_maybe = dxb_shrink_maybe(pending, filesize_pgno);

  /* Issue https://github.com/Mithril-mine/libmdbx-devel/issues/170: on Windows a shrink-through-un-map is expensive
   * and doomed while readers exist (in-process ones hold the remap-lock shared, other processes keep the file
   * mapped). Skip such an attempt entirely when it is not allowed right now — the throttle/exclusivity check is cheap
   * and platform-specific: on POSIX it is a no-op that always allows. Deferring here leaves the meta untouched, and
   * since the shrink predicate above reads the real file size, a later commit re-attempts it naturally. */
  const bool shrink_now = shrink_maybe && dxb_shrink_attempt_allowed(env);

  /* Both the shrink (Phase B) and the madvise discard need the largest live
   * snapshot; compute it at most once and share it between the two (issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/154). In the common case neither is needed and the
   * O(readers) scan is skipped entirely. */
  pgno_t largest_pgno = 0;
  if (shrink_now || need_discard_scan) {
    largest_pgno =
        mvcc_snapshot_largest(env, (head.ptr_c->geometry.first_unallocated > pending->geometry.first_unallocated)
                                       ? head.ptr_c->geometry.first_unallocated
                                       : pending->geometry.first_unallocated);
    eASSERT0(env, largest_pgno >= NUM_METAS);
  }

  if (shrink_now) {
    const pgno_t bottom = dxb_shrink_bottom(env, pending, largest_pgno, filesize_pgno);
    if (bottom) {
      if (TROIKA_HAVE_STEADY(troika) && meta_prefer_steady(env, troika).ptr_c->geometry.first_unallocated > bottom)
        /* LY: force steady/sync-meta, but only if steady-checkpoint is present and its allocated pages are beyond the
         * new end of DXB after shrink. By doing this, we guarantee that at any outcome in the database, either the
         * former/an old/large MVCC snapshot, or a new one.
         *
         * However, if the file cannot be shrinked (for instance, due to Windows limitations), then a second attempt
         * will not require a new fsync(), since `prev_steady->geometry.first_unallocated > bottom` will be false. */
        *flags &= MDBX_WRITEMAP | txn_mresize_flags;
      *shrink_out = filesize_pgno - bottom;
      pending->geometry.now = bottom;
      if (unlikely(head.txnid == pending->unsafe_txnid)) {
        const txnid_t txnid = safe64_txnid_next(pending->unsafe_txnid);
        NOTICE("force-forward pending-txn %" PRIaTXN " -> %" PRIaTXN, pending->unsafe_txnid, txnid);
        ENSURE_OBJ(env, !env->basal_txn || !env->txn);
        if (unlikely(txnid > MAX_TXNID)) {
          const int rc = MDBX_TXN_FULL;
          ERROR("txnid overflow, raise %d", rc);
          return rc;
        }
        meta_set_txnid(env, pending, txnid);
        eASSERT1(env, coherency_check_meta(env, pending, true));
      }
    }
  }

  if (need_discard_scan) {
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
    const pgno_t edge = env->poison_edge;
    if (edge > largest_pgno) {
      env->poison_edge = largest_pgno;
      VALGRIND_MAKE_MEM_NOACCESS(ptr_disp(env->dxb_mmap.base, pgno2bytes(env, largest_pgno)),
                                 pgno2bytes(env, edge - largest_pgno));
      MDBX_ASAN_POISON_MEMORY_REGION(ptr_disp(env->dxb_mmap.base, pgno2bytes(env, largest_pgno)),
                                     pgno2bytes(env, edge - largest_pgno));
    }
#endif /* ENABLE_MEMCHECK || __SANITIZE_ADDRESS__ */

#if defined(MADV_DONTNEED) || defined(POSIX_MADV_DONTNEED)
    const size_t discard_edge_pgno = pgno_ceil2os_pgno(env, largest_pgno);
    if (prev_discarded_pgno >= discard_edge_pgno + env->madv_threshold) {
      const size_t prev_discarded_bytes = pgno_ceil2os_bytes(env, prev_discarded_pgno);
      const size_t discard_edge_bytes = pgno2bytes(env, discard_edge_pgno);
      /* из-за выравнивания prev_discarded_bytes и discard_edge_bytes могут быть равны */
      if (prev_discarded_bytes > discard_edge_bytes) {
        NOTICE("shrink-MADV_%s %zu..%zu", "DONTNEED", discard_edge_pgno, prev_discarded_pgno);
        munlock_after(env, discard_edge_pgno, bytes_ceil2os_bytes(env, env->dxb_mmap.current));
        const uint32_t munlocks_before = atomic_load32(&env->lck->mlcnt[1], mo_Relaxed);
#if defined(MADV_DONTNEED)
        int advise = MADV_DONTNEED;
#if defined(MADV_FREE) && 0 /* MADV_FREE works for only anonymous vma at the moment */
        if ((env->flags & MDBX_WRITEMAP) && global.linux_kernel_version > 0x04050000)
          advise = MADV_FREE;
#endif /* MADV_FREE */
        int err =
            madvise(ptr_disp(env->dxb_mmap.base, discard_edge_bytes), prev_discarded_bytes - discard_edge_bytes, advise)
                ? ignore_enosys_and_eagain(errno)
                : MDBX_SUCCESS;
#else
        int err = ignore_enosys(posix_madvise(ptr_disp(env->dxb_mmap.base, discard_edge_bytes),
                                              prev_discarded_bytes - discard_edge_bytes, POSIX_MADV_DONTNEED));
#endif
        if (unlikely(MDBX_IS_ERROR(err))) {
          const uint32_t mlocks_after = atomic_load32(&env->lck->mlcnt[0], mo_Relaxed);
          /* @anchor: dxb-sync-locked-madvise-einval-ignore */
          if (err == MDBX_EINVAL) {
            const int severity = (mlocks_after - munlocks_before) ? MDBX_LOG_NOTICE : MDBX_LOG_WARN;
            if (LOG_ENABLED(severity))
              debug_log(severity, __func__, __LINE__,
                        "%s-madvise: ignore EINVAL (%d) since some pages maybe "
                        "locked (%u/%u mlcnt-processes)",
                        "shrink", err, mlocks_after, munlocks_before);
          } else {
            ERROR("%s-madvise(%s, %zu, +%zu), %u/%u mlcnt-processes, err %d", "shrink", "DONTNEED", discard_edge_bytes,
                  prev_discarded_bytes - discard_edge_bytes, mlocks_after, munlocks_before, err);
            return err;
          }
        } else
          env->lck->discarded_tail.weak = discard_edge_pgno;
      }
    }
#endif /* MADV_DONTNEED || POSIX_MADV_DONTNEED */
  }
  return MDBX_SUCCESS;
}

int dxb_sync_locked(MDBX_env *env, unsigned flags, meta_t *const pending, troika_t *const troika) {
  eASSERT0(env, ((env->flags ^ flags) & MDBX_WRITEMAP) == 0);
  eASSERT0(env, pending->trees.gc.flags == MDBX_INTEGERKEY);
  eASSERT0(env, check_table_flags(pending->trees.main.flags));
  const meta_ptr_t head = meta_recent(env, troika);
  int rc;

  eASSERT0(env, pending < METAPAGE(env, 0) || pending > METAPAGE(env, NUM_METAS));
  eASSERT0(env, (env->flags & (MDBX_RDONLY | ENV_FATAL_ERROR)) == 0);
  eASSERT0(env, pending->geometry.first_unallocated <= pending->geometry.now);

  if (flags & ENV_UNSYNC) {
    /* Check auto-sync conditions (the periodic full of the weak-tail modes:
     * the upgrade clears the durability bits, so the commit carries the
     * steady shape - the implementation of the finale consumes the shape
     * through the request, not the mode flags) */
    const pgno_t autosync_threshold = atomic_load32(&env->lck->autosync_threshold, mo_Relaxed);
    const uint64_t autosync_period = atomic_load64(&env->lck->autosync_period, mo_Relaxed);
    uint64_t eoos_timestamp;
    if ((autosync_threshold && atomic_load64(&env->lck->unsynced_pages, mo_Relaxed) >= autosync_threshold) ||
        (autosync_period && (eoos_timestamp = atomic_load64(&env->lck->eoos_timestamp, mo_Relaxed)) &&
         osal_monotime() - eoos_timestamp >= autosync_period))
      flags &= MDBX_WRITEMAP | txn_mresize_flags; /* force steady */
  }

  /* the preparation: the shrink/discard scan (may force the steady shape
   * again, may forward the pending's txnid), then the commit's decisions
   * (the sign, the target, the undo image) - everything logically unrelated
   * to I/O, each in its own dxb function (the io-dispatch.md design record,
   * the PR B.3 rework) */
  size_t shrink = 0;
  meta_t undo_image;
  if (flags & txn_shrink_allowed) {
    rc = dxb_sync_shrink_scan(env, &flags, pending, head, troika, &shrink);
    if (unlikely(rc != MDBX_SUCCESS))
      goto fail;
  }

  osal_io_commit_t req;
  rc = dxb_commit_prepare(env, flags, pending, troika, shrink, &undo_image, &req);
  if (unlikely(rc != MDBX_SUCCESS))
    goto fail;

  /* LY: the commit's finale - the step before the meta update (the order of
   * the data), the meta update itself (the engine's meta_write callback),
   * the step after it (the post-meta durability, then the engine's
   * completion callback) - ONE dispatch call (env->osal_io.commit, the
   * io-dispatch.md design record). A set of implementations per
   * durability-mode x platform capabilities, selected by the configure; the
   * I1 order (the meta is signed steady only over the order step's success)
   * is the point's structural property, the intermediate engine actions of
   * the former body are the callbacks the implementations consume. The
   * failure of any internal step is the commit's failure (the fatal-error
   * path below), the fault sites of every step are the tests' oracle. */
  rc = env->osal_io.commit(env, &req);
  if (unlikely(rc != MDBX_SUCCESS))
    goto fail;
  return MDBX_SUCCESS;

fail:
  env->flags |= ENV_FATAL_ERROR;
  return rc;
}
