/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file osal-io.c — the platform-neutral core of the I/O dispatch (the
/// io-dispatch.md design record): the flush-policy resolution
/// `osal_io_flush_select()`, the table's re-selection and handle
/// provisioning `osal_io_configure()`, the prefix-tolerant
/// `osal_io_shutdown()`, and the handle read-backs of the open-mode
/// boundary. The per-platform entries and the capability probes live in
/// osal/posix/osal-io.c and osal/windows/osal-io.c, each behind its
/// platform-gate.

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
  /* The auto resolution, the first-match order of the design. */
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
/* the differential debug knob: the dispatch's choice against the legacy
 * logic (the MDBX_DEBUG_SEARCH_BRANCHLESS pattern) */

/* The differential crosscheck of the MDBX_DEBUG_IO_DISPATCH knob (the
 * MDBX_DEBUG_SEARCH_BRANCHLESS pattern), debug builds only: recompute the
 * legacy logic from the metas and compare against what the dispatch uses -
 * (a) the pending-grew bit of the commit context against master's
 * pending-local comparison, (b) the derived data grade against the legacy
 * mode assembly (the documented deviation: the Windows IODQ presence for
 * the steady-signing commits is the #1073 п.1 fix), (c) the elision
 * against the snapshot (a resolved NEVER without a confident answer, or
 * without the user's explicit position, is a bug). The same
 * never-execute-the-I/O-twice discipline as the search: a divergence
 * panics, never silently passes. Release builds keep the natural order,
 * the check compiles out. */
MDBX_INTERNAL void osal_io_dispatch_crosscheck(const MDBX_env *env, const char *point, bool elided) {
#if MDBX_DEBUG_IO_DISPATCH
  if (elided && env->osal_io.flush_policy != FLUSH_POLICY_DEFINITELY_NO && !env->osal_io.caps.ram_backed)
    panic_fmt(env, "osal_io-%s: the request elided without the stage-1 scope (policy %u, ram %d)", point,
              env->osal_io.flush_policy, (int)env->osal_io.caps.ram_backed);
  if (point != io_crosscheck_data_point_name)
    return; /* the grade/extent legs are the data-flush point's own */
  const troika_t troika = meta_tap(env);
  const pgno_t legacy_fua =
      env->txn ? env->txn->geo.first_unallocated : meta_recent(env, &troika).ptr_v->geometry.first_unallocated;
  const bool legacy_grew = legacy_fua > meta_prefer_steady(env, &troika).ptr_c->geometry.now;
  if (legacy_grew != env->io_pending_grew)
    panic_fmt(env, "osal_io-%s: the commit context's pending-grew (%d) diverges from the legacy logic (%d)", point,
              env->io_pending_grew, legacy_grew);
#if !IS_WINDOWS
  /* POSIX serves the derived shapes by master's own primitives (DATA and
   * DATA|SIZE land on fdatasync/fsync exactly as the legacy assembly), so
   * the grades are compared literally */
  unsigned legacy_bits = MDBX_SYNC_DATA;
  if (legacy_grew)
    legacy_bits |= MDBX_SYNC_SIZE;
  if ((env->flags & MDBX_NOMETASYNC) == 0)
    legacy_bits |= MDBX_SYNC_IODQ;
  unsigned derived_bits = MDBX_SYNC_DATA;
  if (env->io_pending_grew)
    derived_bits |= MDBX_SYNC_SIZE;
  if (derived_bits != legacy_bits)
    panic_fmt(env, "osal_io-%s: the derived grade %u diverges from the legacy assembly %u", point, derived_bits,
              legacy_bits);
#endif /* !Windows */
#else
  (void)env;
  (void)point;
  (void)elided;
#endif /* MDBX_DEBUG_IO_DISPATCH */
}

/*----------------------------------------------------------------------------*/
/* the grades' derivation from the environment state */

/* The data-flush grade of the order point: the DATA grade always, the
 * file's metadata writeback when the file grew past the steady
 * checkpoint's extent (master's SIZE-bit condition of step 1), and on
 * Windows the storage sync for every steady-signing commit - the
 * windows-nometasync deficiency fix (#1073 п.1): master served the
 * NOMETASYNC legs a DATA-only request, the meta could be ordered ahead of
 * the data's storage sync; POSIX needs no extra bit there, its
 * fdatasync is the barrier (the mapping of the raw layer). The engine
 * passes no grade - the commit context (io_pending_extent/io_pending_grew,
 * src/internals.h) is the derivation's input; no meta taps here. */
MDBX_INTERNAL unsigned osal_io_derive_data_grade(MDBX_env *env) {
  unsigned bits = MDBX_SYNC_DATA;
  if (env->io_pending_grew)
    bits |= MDBX_SYNC_SIZE;
#if IS_WINDOWS
  bits |= MDBX_SYNC_IODQ;
#endif /* Windows */
  return bits;
}

/*----------------------------------------------------------------------------*/
/* the dispatch table's re-selection and the handle provisioning */

/* Provisions the osal-owned handles of the open-mode boundary (the
 * io-dispatch.md design record): the file positions are parked outside of
 * the data, the write-through (dsync) descriptor is opened per the
 * durability mode and becomes the meta handle for the modes that need the
 * meta to persist immediately, and on Windows the overlapped
 * (write-through, optionally direct) descriptor of the durable i/o path is
 * opened. The engine asks osal for a provisioned I/O environment and reads
 * back what it got. */
static int io_provision(MDBX_env *env) {
  osal_io_t *const io = &env->osal_io;
  /* Set the position in files outside of the data to avoid corruption
   * due to erroneous use of file descriptors in the application code. */
  uint64_t safe_parking_lot_offset = UINT64_C(0x7fffFFFF80000000);
  int rc = osal_fseek_shut(env->dxb_mmap.fd, &safe_parking_lot_offset);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  io->parking_offset = safe_parking_lot_offset;
  io->fd4meta = env->dxb_mmap.fd;

#if IS_WINDOWS
  eASSERT0(env, env->ioring.overlapped_fd == 0);
  /* The overlapped write-through handle is required for the normal durable
   * i/o path. It is skipped for read-only and non-durable modes, as well as
   * for MDBX_EXCLUSIVE unless the fast i/o path is enabled — with
   * env_exclusive_fastpath() the data file was opened shareable (see
   * osal_openfile()), so the handle can be created and exclusivity is
   * enforced later by windows_seize_exclusive() with constant byte-range locks. */
  const bool durable_iopath = !(env->flags & (MDBX_RDONLY | MDBX_SAFE_NOSYNC | MDBX_NOMETASYNC)) &&
                              ((env->flags & MDBX_EXCLUSIVE) == 0 || env_exclusive_fastpath(env));
  if (durable_iopath) {
    if (MDBX_AVOID_MSYNC && (env->flags & MDBX_WRITEMAP)) {
      /* Запрошен режим MDBX_SYNC_DURABLE | MDBX_WRITEMAP при активной опции
       * MDBX_AVOID_MSYNC.
       *
       * 1) В этой комбинации наиболее выгодно использовать WriteFileGather(),
       * но для этого необходимо открыть файл с флагом FILE_FLAG_NO_BUFFERING и
       * после обеспечивать выравнивание адресов и размера данных на границу
       * системной страницы, что в свою очередь возможно если размер страницы БД
       * не меньше размера системной страницы ОЗУ. Поэтому для открытия файла в
       * нужном режиме требуется знать размер страницы БД.
       *
       * 2) Кроме этого, в Windows запись в заблокированный регион файла
       * возможно только через тот-же дескриптор. Поэтому изначальный захват
       * блокировок посредством lck_seize(), захват/освобождение блокировок
       * во время пишущих транзакций и запись данных должны выполнятся через
       * один дескриптор.
       *
       * Таким образом, требуется прочитать волатильный заголовок БД, чтобы
       * узнать размер страницы, чтобы открыть дескриптор файла в режиме нужном
       * для записи данных, чтобы использовать именно этот дескриптор для
       * изначального захвата блокировок. */
      meta_t header;
      uint64_t dxb_filesize;
      int err = dxb_read_header(env, &header, MDBX_SUCCESS, true, MDBX_PREOPEN_NONE);
      if ((err == MDBX_SUCCESS && header.pagesize >= globals.sys_pagesize) ||
          (err == MDBX_ENODATA && io->creatable && env->ps >= globals.sys_pagesize &&
           osal_filesize(env->dxb_mmap.fd, &dxb_filesize) == MDBX_SUCCESS && dxb_filesize == 0))
        /* Может быть коллизия, если два процесса пытаются одновременно создать
         * БД с разным размером страницы, который у одного меньше системной
         * страницы, а у другого НЕ меньше. Эта допустимая, но очень странная
         * ситуация. Поэтому считаем её ошибочной и не пытаемся разрешить. */
        io->overlapped_direct = true;
    }

    rc = osal_openfile(io->overlapped_direct ? MDBX_OPEN_DXB_OVERLAPPED_DIRECT : MDBX_OPEN_DXB_OVERLAPPED, env,
                       env->pathname.dxb, &env->ioring.overlapped_fd, 0);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
    rc = osal_fseek(env->ioring.overlapped_fd, io->parking_offset);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }
#endif /* Windows */

  /* Same reasoning as for the overlapped handle above: on Windows the dsync
   * handle used to be skipped in MDBX_EXCLUSIVE, unless the fast i/o path is
   * enabled. On other platforms MDBX_EXCLUSIVE never affected this handle. */
  const bool skip_dsync_exclusive = IS_WINDOWS && (env->flags & MDBX_EXCLUSIVE) != 0 && !env_exclusive_fastpath(env);
  if (!(env->flags & (MDBX_RDONLY | MDBX_SAFE_NOSYNC | DEPRECATED_MAPASYNC)) && !skip_dsync_exclusive) {
    rc = osal_openfile(MDBX_OPEN_DXB_DSYNC, env, env->pathname.dxb, &io->dsync_fd, 0);
    if (unlikely(MDBX_IS_ERROR(rc)))
      return rc;
    if (io->dsync_fd != INVALID_HANDLE_VALUE) {
      if ((env->flags & MDBX_NOMETASYNC) == 0)
        io->fd4meta = io->dsync_fd;
      rc = osal_fseek(io->dsync_fd, io->parking_offset);
      if (unlikely(rc != MDBX_SUCCESS))
        return rc;
    }
  }
  return MDBX_SUCCESS;
}

int osal_io_configure(MDBX_env *env, unsigned reason) {
  osal_io_t *const io = &env->osal_io;
  /* The re-selection stages the new table aside and copies it in place.
   * The copy is a plain struct assignment, NOT atomic: a concurrent
   * request can observe a mixture of the old and new entries. Stage 1 is
   * safe by the entries' identity - every re-selection fills the SAME
   * implementations (the choice depends on the probes/policy only through
   * the resolved elision, which a mixed reader takes from either side
   * coherently); the handle/context fields are copied unchanged. If a
   * stage ever fills DIFFERENT implementations (per-write durability,
   * io_uring), the re-selection must serialize against the in-flight
   * requests (the write lock) - the design's "in-flight work completes
   * under the previously selected dispatch" becomes an invariant to
   * enforce, not an observation. */
  osal_io_t staged;
  memset(&staged, 0, sizeof(staged));
  staged.flush_policy = io->flush_policy;
  staged.dsync_fd = io->dsync_fd;
  staged.fd4meta = io->fd4meta;
  staged.overlapped_direct = io->overlapped_direct;
  staged.parking_offset = io->parking_offset;
  staged.creatable = io->creatable;
  staged.caps.volatile_cache = OSAL_TRIT_UNKNOWN;
  staged.caps.flush_effective = OSAL_TRIT_UNKNOWN;

  int rc = MDBX_SUCCESS;
  if (reason == OSAL_IO_CONFIGURE_OPEN) {
    /* the provisioning runs once at the open, before the lock file is
     * taken and before any meta write; a failure leaves the environment to
     * its shutdown path, which retracts the prefix (osal_io_shutdown) */
    rc = io_provision(env);
    staged.dsync_fd = io->dsync_fd;
    staged.fd4meta = io->fd4meta;
    staged.overlapped_direct = io->overlapped_direct;
    staged.parking_offset = io->parking_offset;
  } else
    staged.creatable = io->creatable;
  osal_io_flavor_setup(&staged, env);
  staged.flush_resolved = (uint8_t)osal_io_flush_select(staged.flush_policy, &staged.caps);
  VERBOSE("osal_io-%s: policy %u, resolved %u, caps ram %d battery %d ups %d distrust %d cache %d flush %d probed %d",
          (reason == OSAL_IO_CONFIGURE_OPEN)     ? "open"
          : (reason == OSAL_IO_CONFIGURE_POLICY) ? "policy"
                                                 : "fallback",
          staged.flush_policy, staged.flush_resolved, staged.caps.ram_backed, staged.caps.on_battery, staged.caps.ups,
          staged.caps.distrust, staged.caps.volatile_cache, staged.caps.flush_effective, staged.caps.probed);
  *io = staged;
  return rc;
}

/* @anchor: osal-io-shutdown */
void osal_io_shutdown(MDBX_env *env) {
  osal_io_t *const io = &env->osal_io;
  /* the prefix tolerance: every provisioned handle is closed only when it
   * was opened, in the reverse order of the provisioning; the overlapped
   * descriptor is the io-ring's (osal_ioring_destroy() closes it), the
   * meta handle only ever aliases the lazy or the dsync one and owns
   * nothing. A failed open runs this path with any prefix of the sequence,
   * so nothing here may assert on what is missing. */
  int rc = MDBX_SUCCESS;
  if (io->dsync_fd != INVALID_HANDLE_VALUE) {
    rc = osal_closefile(io->dsync_fd);
    io->dsync_fd = INVALID_HANDLE_VALUE;
  }
  io->fd4meta = INVALID_HANDLE_VALUE;
  io->overlapped_direct = false;
  io->parking_offset = 0;
  io->creatable = false;
  LOG_IFERR(rc);
}

/*----------------------------------------------------------------------------*/
/* the dispatch table's implementations: platform-neutral (the primitives
 * behind the points are the same osal calls on every platform), so they
 * live here once and the flavours contribute only the stage-1 probes */

/* The per-request probe stamp: every dispatch request bumps the sequence
 * (relaxed atomic - the presync runs without the write lock, so concurrent
 * stamps may interleave; the numbering stays unique, which is all the
 * tests' order proofs consume) and fires its COLLECT site with it, so the
 * tests read the per-site last values to prove the requests' order. */
static uint32_t io_seq_stamp(MDBX_env *env) { return atomic_add32(&env->io_probe_seq, 1) + 1; }

/* The stage-1 elision scope (the owner's QUESTIONS-4 decision): the
 * RAM-backed rule alone (plus the user's explicit definitely-no) - the
 * rule-2 resolution (the trusted no-op-flush devices) is reported through
 * the caps and the option, but its flush elision lands with the per-write
 * durability grades in stage 2: the buffered writes' data lives in the
 * page cache, and eliding the flush over it would sign a steady meta
 * without the data through the default auto on such devices. */
static bool io_flush_elided(const MDBX_env *env, const char *point) {
  const bool elided = env->osal_io.flush_policy == FLUSH_POLICY_DEFINITELY_NO || env->osal_io.caps.ram_backed;
  osal_io_dispatch_crosscheck(env, point, elided);
  return elided;
}

static int io_write_pages(MDBX_env *env, iov_ctx_t *ctx) {
  MPROBE_COLLECT(osal_io_write_pages, io_seq_stamp(env));
  const osal_ioring_write_result_t r = osal_ioring_write(ctx->ior, ctx->fd);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += r.wops;
  int rc = r.err;
  MPROBE_FAULT(osal_io_write_pages_err, rc);
  return rc;
}

static int io_write_meta(MDBX_env *env, const void *buf, size_t bytes, uint64_t offset) {
  MPROBE_COLLECT(osal_io_write_meta, io_seq_stamp(env));
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.wops.weak += 1;
  int rc = osal_pwrite(env->osal_io.fd4meta, buf, bytes, offset);
  MPROBE_FAULT(osal_io_write_meta_err, rc);
  return rc;
}

/* The order point: the grade is derived (the DATA grade, the metadata
 * writeback when the file grew, the Windows storage sync of the
 * steady-signing commits) - POSIX serves the DATA shape by fdatasync, whose
 * barrier is inherent (the #1073 п.1 fix changes no POSIX primitive). */
static int io_flush_after_data(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_after_data, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_data_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (io_flush_elided(env, "flush_after_data"))
    return MDBX_SUCCESS;
  const unsigned mode_bits = osal_io_derive_data_grade(env);
  /* the differential legs (a)/(b) are this point's own: the context's
     pending-grew and the derived grade against the legacy recomputation */
  osal_io_dispatch_crosscheck(env, "flush_after_data", false);
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += (mode_bits > MDBX_SYNC_NONE);
  return osal_fsync(env->dxb_mmap.fd, mode_bits);
}

/* The commit durability after the meta write: the full grade. The
 * weak-tail commits never reach the point - the engine's own mode gate
 * carries the #1073 п.2 fix (the weak tail's meta stays deferred, the
 * unsynced accounting unchanged). */
static int io_flush_after_meta(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_after_meta, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_meta_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (io_flush_elided(env, "flush_after_meta"))
    return MDBX_SUCCESS;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += 1;
  return osal_fsync(env->dxb_mmap.fd, OSAL_IO_FULL_GRADE);
}

/* The checkpoint-class whole-file durability flush (the recovery meta
 * sync, the wipe, the override): the full grade in every mode - the
 * checkpoint-class persistence stays. */
static int io_flush_whole(MDBX_env *env) {
  MPROBE_COLLECT(osal_io_flush_whole, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_flush_whole_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (io_flush_elided(env, "flush_whole"))
    return MDBX_SUCCESS;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += 1;
  return osal_fsync(env->dxb_mmap.fd, OSAL_IO_FULL_GRADE);
}

/* The spill's and the resize's writeback begins: the KICK grade of the
 * raw layer (the legacy requests verbatim, the no-lock flushes). */
static int io_kick(MDBX_env *env, size_t length_pages) {
  MPROBE_COLLECT(osal_io_kick, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_kick_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  if (env->flags & MDBX_WRITEMAP) {
    if (MDBX_ENABLE_PGOP_STAT)
      env->lck->pgops.msync.weak += (MDBX_MMAP_NEEDS_JOLT || true);
    return osal_msync(&env->dxb_mmap, pgno_ceil2sp_bytes(env, length_pages), MDBX_SYNC_KICK);
  }
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.fsync.weak += false;
  return osal_fsync(env->dxb_mmap.fd, MDBX_SYNC_KICK /* nothing to do, the callers are WRITEMAP-gated */);
}

static int io_set_size(MDBX_env *env, uint64_t bytes) {
  MPROBE_COLLECT(osal_io_set_size, io_seq_stamp(env));
  int rc = osal_fsetsize(env->dxb_mmap.fd, bytes);
  MPROBE_FAULT(osal_io_set_size_err, rc);
  return rc;
}

/* The WRITEMAP leg's mapping flush: the DATA|IODQ grade (POSIX: MS_SYNC;
 * the IODQ matters on Windows), plus the metadata writeback when the range
 * covers data beyond the meta region and the pending extent grew (master's
 * SIZE-bit shape of the mapped step 1: the internal size fsync of
 * osal_msync()). */
static int io_msync_range(MDBX_env *env, size_t bytes) {
  MPROBE_COLLECT(osal_io_msync_range, io_seq_stamp(env));
  int injected = MDBX_SUCCESS;
  MPROBE_FAULT(osal_io_msync_range_err, injected);
  if (unlikely(injected != MDBX_SUCCESS))
    return injected;
  unsigned mode_bits = (bytes > pgno_ceil2sp_bytes(env, NUM_METAS) && env->io_pending_grew)
                           ? (OSAL_IO_FULL_GRADE | MDBX_SYNC_SIZE)
                           : MDBX_SYNC_DATA /* the meta-region flush never carries the size writeback */;
  if (MDBX_ENABLE_PGOP_STAT)
    env->lck->pgops.msync.weak += (MDBX_MMAP_NEEDS_JOLT || mode_bits > MDBX_SYNC_NONE);
  return osal_msync(&env->dxb_mmap, bytes, mode_bits);
}

void osal_io_flavor_setup(osal_io_t *io, MDBX_env *env) {
  /* the dispatch table's entries: the platform-neutral implementations
     below, then the flavour's probes */
  io->write_pages = io_write_pages;
  io->write_meta = io_write_meta;
  io->flush_after_data = io_flush_after_data;
  io->flush_after_meta = io_flush_after_meta;
  io->kick = io_kick;
  io->flush_whole = io_flush_whole;
  io->set_size = io_set_size;
  io->msync_range = io_msync_range;
  osal_io_probe_target(env, &io->caps);
}

/*----------------------------------------------------------------------------*/
/*----------------------------------------------------------------------------*/
/* the handle read-backs of the open-mode boundary: the POSIX-consuming
 * ones (the data-lock handle and the durable-iopath read-back are
 * Windows-only, they live in src/osal/windows/osal-io.c) */

mdbx_filehandle_t osal_io_meta_handle(const MDBX_env *env) { return env->osal_io.fd4meta; }

bool osal_io_meta_is_lazy(const MDBX_env *env) { return env->osal_io.fd4meta == env->dxb_mmap.fd; }

uint64_t osal_io_parking_offset(const MDBX_env *env) { return env->osal_io.parking_offset; }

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
  return env->ioring.overlapped_fd ? env->ioring.overlapped_fd : env->dxb_mmap.fd;
#else
  if (force_lazy || env->osal_io.dsync_fd == INVALID_HANDLE_VALUE || entries > env->options.writethrough_threshold ||
      atomic_load64(&env->lck->unsynced_pages, mo_Relaxed))
    return env->dxb_mmap.fd;
  return env->osal_io.dsync_fd;
#endif /* Windows */
}

int osal_io_lck_init_flush(MDBX_env *env, size_t bytes) {
  return osal_msync(&env->lck_mmap, bytes, MDBX_SYNC_DATA | MDBX_SYNC_SIZE);
}

int osal_copy_sync_data_fd(mdbx_filehandle_t fd) {
  int rc = osal_fsync(fd, MDBX_SYNC_DATA | MDBX_SYNC_SIZE);
  MPROBE_FAULT(osal_copy_sync_data_err, rc);
  return rc;
}

int osal_copy_sync_meta_fd(mdbx_filehandle_t fd) {
  int rc = osal_fsync(fd, OSAL_IO_FULL_GRADE);
  MPROBE_FAULT(osal_copy_sync_meta_err, rc);
  return rc;
}

int osal_copy_set_size_fd(mdbx_filehandle_t fd, uint64_t bytes) {
  int rc = osal_fsetsize(fd, bytes);
  MPROBE_FAULT(osal_copy_set_size_err, rc);
  return rc;
}

int osal_io_ioring_create(MDBX_env *env) {
  return osal_ioring_create(&env->ioring
#if IS_WINDOWS
                            ,
                            env->osal_io.overlapped_direct, env->ioring.overlapped_fd
#endif /* Windows */
  );
}
