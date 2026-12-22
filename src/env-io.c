/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026

/// \file env-io.c — the env-level I/O orchestration (the io-dispatch.md
/// design record): the dispatch table's configuration `env_io_configure()`
/// (the staging, the flavour's fill, the capability probes and the
/// flush-policy resolution `osal_io_flush_select()`), the provisioning's
/// env-level decisions with the open path's single `dxb_read_header()` (the
/// handle work itself is osal's narrow entry
/// `osal_io_provision_handles()`), and the differential debug crosscheck of
/// the MDBX_DEBUG_IO_DISPATCH knob (the legacy engine logic it recomputes is
/// engine knowledge, so the machinery lives here beside it). The osal layer
/// keeps the platform entry points, the handles and the narrow inputs and
/// calls no engine function at all.

#include "internals.h"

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
     * the corresponding durable modes - no flush is skipped by the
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

#if MDBX_DEBUG_IO_DISPATCH
/* The data-flush point's identity in the crosscheck's argument: the
 * grade/extent legs belong to that point alone (the comparison below). */
static const char io_crosscheck_data_point_name[] = "flush_after_data";
#endif /* MDBX_DEBUG_IO_DISPATCH */

/* The differential crosscheck of the MDBX_DEBUG_IO_DISPATCH knob (the
 * MDBX_DEBUG_SEARCH_BRANCHLESS pattern), debug builds only: recompute the
 * legacy logic from the metas and compare against what the dispatch uses -
 * (a) the pending-grew bit of the commit context against master's
 * pending-local comparison, (b) the derived data grade against the legacy
 * mode assembly (the documented deviation: the Windows IODQ presence for
 * the steady-signing commits is the #1073 п.1 fix), (c) the flush skip
 * against the snapshot (a resolved NEVER without a confident answer, or
 * without the user's explicit position, is a bug). The same
 * never-execute-the-I/O-twice discipline as the search: a divergence
 * panics, never silently passes. Release builds keep the natural order,
 * the check compiles out. The legacy recomputation reads the metas through
 * the engine's own taps - that engine knowledge is why the machinery lives
 * in this env-level module and not in the osal one. */
MDBX_INTERNAL void osal_io_dispatch_crosscheck(const MDBX_env *env, const char *point, bool skipped) {
#if MDBX_DEBUG_IO_DISPATCH
  if (skipped && env->osal_io.flush_policy != FLUSH_POLICY_DEFINITELY_NO && !env->osal_io.caps.ram_backed)
    panic_fmt(env, "osal_io-%s: the request skipped without the stage-1 scope (policy %u, ram %d)", point,
              env->osal_io.flush_policy, (int)env->osal_io.caps.ram_backed);
  if (point != io_crosscheck_data_point_name)
    return; /* the grade/extent legs are the data-flush point's own */
  const troika_t troika = meta_tap(env);
  const pgno_t legacy_fua =
      env->txn ? env->txn->geo.first_unallocated : meta_recent(env, &troika).ptr_v->geometry.first_unallocated;
  const bool legacy_grew = legacy_fua > meta_prefer_steady(env, &troika).ptr_c->geometry.now;
  /* the commit context's pending extent is the legacy comparison's own
     input (master's pending-local first_unallocated) */
  if (env->io_pending_extent != legacy_fua)
    panic_fmt(env, "osal_io-%s: the commit context's pending extent (%u) diverges from the legacy logic (%u)", point,
              env->io_pending_extent, legacy_fua);
  if (legacy_grew != env->io_pending_grew)
    panic_fmt(env, "osal_io-%s: the commit context's pending-grew (%d) diverges from the legacy logic (%d)", point,
              env->io_pending_grew, legacy_grew);
#if !IS_WINDOWS
  /* POSIX serves the derived shapes by its own syscalls (DATA and DATA|SIZE
   * land on fdatasync/fsync exactly as the legacy assembly), so the grades
   * are compared literally; the Windows storage sync is the flavour's own
   * shape and stays outside this literal compare */
  unsigned legacy_bits = OSAL_IO_GRADE_DATA;
  if (legacy_grew)
    legacy_bits |= OSAL_IO_GRADE_SIZE;
  const unsigned derived_bits = osal_io_derive_data_grade(env);
  if (derived_bits != legacy_bits)
    panic_fmt(env, "osal_io-%s: the derived grade %u diverges from the legacy assembly %u", point, derived_bits,
              legacy_bits);
#endif /* !Windows */
#else
  (void)env;
  (void)point;
  (void)skipped;
#endif /* MDBX_DEBUG_IO_DISPATCH */
}

/*----------------------------------------------------------------------------*/
/* the provisioning's env-level decisions */

/* The provisioning's mode-flag math and the volatile-header read (the
 * io-dispatch.md design record): which handles the open-mode boundary
 * wants is the environment's knowledge - the durability modes, the
 * exclusivity, whether the datafile may be created, and for the Windows
 * direct gather-writes the datafile's page size against the system page
 * (read through the provisioning's own dxb_read_header(), the env-level
 * one - the osal layer reads no headers). The handle work itself - the
 * opens, the position parking, the meta-handle wiring - is the osal
 * entry's (osal_io_provision_handles(), the narrow request below). */
static int io_provision(MDBX_env *env) {
  osal_io_provision_t req;
  memset(&req, 0, sizeof(req));
  req.creatable = env->osal_io.creatable;
  req.durable_iopath = !(env->flags & (MDBX_RDONLY | MDBX_SAFE_NOSYNC | MDBX_NOMETASYNC)) &&
                       ((env->flags & MDBX_EXCLUSIVE) == 0 || env_exclusive_fastpath(env));
  req.want_dsync = !(env->flags & (MDBX_RDONLY | MDBX_SAFE_NOSYNC | DEPRECATED_MAPASYNC));
  req.dsync4meta = (env->flags & MDBX_NOMETASYNC) == 0;
  req.dsync_skip_exclusive = (env->flags & MDBX_EXCLUSIVE) != 0 && !env_exclusive_fastpath(env);

#if IS_WINDOWS
  eASSERT0(env, env->ioring.overlapped_fd == 0);
  if (MDBX_AVOID_MSYNC && (env->flags & MDBX_WRITEMAP) && req.durable_iopath) {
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
        (err == MDBX_ENODATA && req.creatable && env->ps >= globals.sys_pagesize &&
         osal_filesize(env->dxb_mmap.fd, &dxb_filesize) == MDBX_SUCCESS && dxb_filesize == 0))
      /* Может быть коллизия, если два процесса пытаются одновременно создать
       * БД с разным размером страницы, который у одного меньше системной
       * страницы, а у другого НЕ меньше. Эта допустимая, но очень странная
       * ситуация. Поэтому считаем её ошибочной и не пытаемся разрешить. */
      req.overlapped_direct = true;
  }
#endif /* Windows */

  return osal_io_provision_handles(env, &req);
}

/*----------------------------------------------------------------------------*/
/* the dispatch table's configuration */

/* The ioapi traits' consumption at the configure (the owner's concept of
 * 22.12): what each durability mode needs of the path per commit, resolved
 * against the served shapes' bits - the record the entry choices and the
 * steady-sign rule follow, so the barriers and the fixation come at the
 * minimal cost and the minimal number of flush operations. The assertions
 * pin the flavour's traits tables against the code's reliance: the
 * fixation reaches the device (the commit durability means something), the
 * barrier orders writes, and the flush-free push - where the environment's
 * table has one - carries neither bit (the cheap hint the temporal
 * separation builds on). */
static void io_resolve_mode_needs(const MDBX_env *env, const osal_io_t *io) {
  const uint8_t push = osal_ioapi_traits(OSAL_IOAPI_SHAPE_PUSH);
  const uint8_t barrier = osal_ioapi_traits(OSAL_IOAPI_SHAPE_BARRIER);
  const uint8_t fixate = osal_ioapi_traits(OSAL_IOAPI_SHAPE_FIXATE);
  eASSERT0(env, (fixate & OSAL_IOAPI_REACHES_DEVICE) != 0);
  eASSERT0(env, (barrier & OSAL_IOAPI_ORDERS_WRITES) != 0);
  if (io->commit_push)
    eASSERT0(env, (push & (OSAL_IOAPI_REACHES_DEVICE | OSAL_IOAPI_ORDERS_WRITES)) == 0);
  VERBOSE("osal_io-ioapi: push %s%s barrier %s%s fixate %s%s -> durable barrier+fixate, nometasync push%s, "
          "weak-mode none (the conversion is the growth-edge checkpoint's durable-shaped tail)",
          (push & OSAL_IOAPI_REACHES_DEVICE) ? "R" : "-", (push & OSAL_IOAPI_ORDERS_WRITES) ? "O" : "-",
          (barrier & OSAL_IOAPI_REACHES_DEVICE) ? "R" : "-", (barrier & OSAL_IOAPI_ORDERS_WRITES) ? "O" : "-",
          (fixate & OSAL_IOAPI_REACHES_DEVICE) ? "R" : "-", (fixate & OSAL_IOAPI_ORDERS_WRITES) ? "O" : "-",
          io->commit_push ? " (flush-free)" : " (the barrier serves)");
}

/* Fills and re-fills the environment's dispatch table (the entries, the
 * capability snapshot and the policy's resolution), see the io-dispatch.md
 * design record: OSAL_IO_CONFIGURE_OPEN at the open - provisions the osal
 * owned handles (the write-through descriptor, the meta handle, the
 * overlapped/direct decision) and selects the implementations;
 * OSAL_IO_CONFIGURE_POLICY on a flush-option change re-selects the
 * implementations, never re-provisioning the handles. */
MDBX_INTERNAL int env_io_configure(MDBX_env *env, unsigned reason) {
  osal_io_t *const io = &env->osal_io;
  /* The re-selection stages the new table aside and copies it in place.
   * The copy is a plain struct assignment, NOT atomic: a concurrent
   * request can observe a mixture of the old and new entries. Stage 1 is
   * safe by the entries' identity - every re-selection fills the SAME
   * implementations (the choice depends on the probes/policy only through
   * the resolved skip, which a mixed reader takes from either side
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
  /* the table: the engine-agnostic points here, the flavour's sync points
     by the flavour's filler, then the stage-1 probes (the sysinfo module,
     called only from this configure flow) */
  staged.write_pages = io_write_pages;
  staged.write_meta = io_write_meta;
  staged.set_size = io_set_size;
  osal_io_flavor_setup(&staged, env);
  if (reason != OSAL_IO_CONFIGURE_OPEN) {
    /* the runtime-evidence entries carried across a re-selection: the
       pointer-swap fallbacks (the push's blocking implementation after a
       sync_file_range() refusal, the full flush after a granular
       NtFlushBuffersFileEx() refusal, the plain write after a pwritev2()
       refusal) are the environment's own evidence - the re-selection keeps
       them instead of re-attempting the refused calls */
    staged.commit_push = io->commit_push;
    staged.flush_leg = io->flush_leg;
    staged.dxb_write = io->dxb_write;
  }
  osal_io_probe_target(env, &staged.caps);
  staged.flush_resolved = (uint8_t)osal_io_flush_select(staged.flush_policy, &staged.caps);
  VERBOSE("osal_io-%s: policy %u, resolved %u, caps ram %d battery %d ups %d distrust %d cache %d flush %d probed %d",
          (reason == OSAL_IO_CONFIGURE_OPEN)     ? "open"
          : (reason == OSAL_IO_CONFIGURE_POLICY) ? "policy"
                                                 : "fallback",
          staged.flush_policy, staged.flush_resolved, staged.caps.ram_backed, staged.caps.on_battery, staged.caps.ups,
          staged.caps.distrust, staged.caps.volatile_cache, staged.caps.flush_effective, staged.caps.probed);
  io_resolve_mode_needs(env, &staged);
  *io = staged;
  return rc;
}
