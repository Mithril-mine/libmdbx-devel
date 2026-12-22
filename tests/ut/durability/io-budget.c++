/// \copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.
///
/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free
/// Test Suite Proprietary License: the full license text is in the `tests/LICENCE` file of this repository.
/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.
///
/// The software is provided "AS IS", without warranty of any kind, express or implied, including but not
/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.
/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,
/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the
/// software or the use or other dealings in the software.
///
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2026
///
/// The I/O-budget test: per durability mode, the unit pins the engine's
/// sync-class syscall counts (fdatasync/fsync/F_FULLFSYNC, msync legs, size
/// changes) and the flush-related page-operation deltas against the
/// reference workload R of docs/engineering/io-durability.md
/// (`@anchor:io-budget-workload`), the methodology of
/// https://github.com/Mithril-mine/libmdbx-devel/issues/1015 (Andrea's
/// flush-count measurements) and the recipe `@anchor:io-budget-recipe`.
///
/// Scenarios = leg {explicit-write fd, MDBX_WRITEMAP} x mode {DURABLE,
/// NOMETASYNC, SAFE_NOSYNC, UTTERLY_NOSYNC}, each with a fresh database file
/// (a fresh lck session, so the page-operation statistics start clean - the
/// lck write-count preset of lck_setup_locked() (src/lck.c) is part of the
/// open phase's budget). Every scenario runs workload R: 50 small write
/// transactions (one put each, no extension), one growing transaction that
/// pushes first_unallocated beyond geometry.now, one forced
/// mdbx_env_sync_ex(force=true), then close; it repeats and the sync-class
/// counts must be identical across the repeats (the recipe's repeat rule).
///
/// The expectations live in one constexpr table (io_budget_rows) - changing
/// a value never touches any other code. Most rows transcribe the
/// master-tree columns of `@anchor:io-budget-posix-fd` and
/// `@anchor:io-budget-posix-writemap`. The rows the engine of this tree
/// deterministically deviates at are pinned to the engine and marked
/// "deviates:" in their comments, each citing the code path; the deviations
/// from the doc's tables are:
/// - the POSIX write-through routing of the explicit-write durable leg:
///   the doc's premise that POSIX has no dsync_fd is false for the
///   dsync-descriptor platforms of this tree - the provisioning (the env
///   level's io_provision(), src/env-io.c) opens the dsync handle for
///   every non-RDONLY/non-SAFE_NOSYNC open, and the fd choice of
///   txn_basal_commit() (src/txn-basal.c) routes small data batches through
///   it without growing unsynced_pages - so a durable small commit pays ~0
///   fdatasync, not the doc's 2. On the pwritev2() platforms (the owner's
///   directive: one descriptor, the RWF flags carry the batch's
///   durability) the routing is the RWF_DSYNC flag of the data-path write
///   itself, with the same ~0 outcome;
/// - the growing-commit resize kick cannot fire on the explicit-write leg at
///   all and does not fire for WRITEMAP DURABLE/NOMETASYNC: the kick block
///   of dxb_resize() (src/dxb-resize.c) is gated on unsynced_pages != 0,
///   and WRITEMAP accounts unsynced pages commit-time, in the WRITEMAP
///   accounting branch of txn_basal_commit() (src/txn-basal.c);
/// - the NOMETASYNC per-commit op is the writeback push from offset zero
///   (the owner's concept of 22.12): the deliberate stream change re-pins
///   the NOMETASYNC Linux rows from the blocking sync to the
///   sync_file_range() hint, each re-pinned row carries the
///   deficiency-fix-proof catalogue in its comment; the NOMETASYNC
///   scenarios skip with the reason where the libc gate compiles the push
///   out (bionic lacks the declaration);
/// - the mid-transaction steady checkpoints of src/gc-get.c (gc-make-steady
///   at the growth edge, gc-wipe-steady of UTTERLY_NOSYNC) pay durable sync
///   calls the doc's request-site map has no rows for; the checkpoint's
///   tail is the durable shape for every mode now (the weak modes'
///   conversion, the owner's concept) - the SAFE growing rows re-pinned
///   from one sync to the order + the commit durability pair;
/// - the NOMETASYNC WRITEMAP forced sync is 1 x msync via meta_sync() (src/meta.c):
///   the head is already signed steady in-mapping, nothing unsynced - not
///   the doc's 2;
/// - not a sync-class deviation, but a strace-tier one: the close of the
///   last process truncates the lock file with a direct ftruncate(lck, 0)
///   once its pages are synced - the close-time lck ftruncate of
///   lck_destroy() (src/lck-posix.c), a size syscall the sync-class budget
///   does not count and the doc does not name.
/// This list catalogues the Linux-table deviations and the Apple fd
/// defects; the Windows table's deviations (the growing NO_SYNC branch,
/// the SAFE SIZE-bit shape, the close row) are catalogued in the Windows
/// table's own comment block. The doc corrections are a separate
/// owner-held change.
///
/// Channels (the recipe's strictness order):
/// - the page-operation statistics (mi_pgop_stat deltas of
///   mdbx_env_info_ex) - skipped with a reason where the build carries
///   MDBX_ENABLE_PGOP_STAT=0, detected POSITIVELY from the loaded
///   library's build options (mdbx_build.options carries "PGOP_STAT=1" or
///   "PGOP_STAT=0", exactly as src/global.c emits it; the
///   meta-alias-skip.h++ precedent): since the lck preset follows the
///   option (lck_setup_locked() (src/lck.c) presets wops from
///   MDBX_ENABLE_PGOP_STAT), a PGOP=0
///   build's counters are structurally inert - movement-vs-nothing still
///   cannot prove liveness, hence the positive token detection; the unit
///   is additionally unregistered on PGOP=0 cells (the CMake gate), whose
///   coverage hole is by design - the PGOP=ON cells of the nightly option
///   matrix carry it;
/// - the probe-bus COLLECT sites of src/osal/posix/{osal-file,osal-mmap}.c
///   (the sync-class syscall counts) - hard where the bus is built in
///   (MDBX_PROBES) and activated (MDBX_PROBES=1 in the environment), skipped
///   with a reason otherwise (coverage honesty); the parse follows the
///   probe-ctl pattern of tests/ut/issues/oldest-reader-scan-gh0325.c++ and
///   tests/ut/probe-ctl.h++, through the runtime mdbx_tst_probe_ctl() of the
///   testing API so one binary serves both build shapes;
/// - the Apple F_FULLFSYNC legs (the __APPLE__ branch of
///   src/osal/posix/osal-file.c) - registered and strict on the Apple
///   cells (the macos fast-scope cells judge the pins), with a runtime
///   skip for the speed build (MDBX_APPLE_SPEED_INSTEADOF_DURABILITY
///   compiles the IODQ branch out) and the fd-DURABLE fullfsync row
///   report-only below 16 KiB pages (the threshold-outlier page sizes);
/// - the level-2 device channel (Linux, runtime-detected): the backing
///   device's /proc/diskstats flush deltas and the filesystem type, reported
///   per scenario; the inequality 1 <= flushes per durable window is
///   asserted only with the opt-in MDBX_IOBUDGET_DEVICE_ASSERT=1 on a quiet
///   machine (`@anchor:io-budget-media`: the kernel merges flush requests,
///   so a test asserts the inequality over the window, never per-call);
/// - the cost tables: per-commit MDBX_commit_latency samples per scenario
///   (avg/rms/min/max into the unit's record file) and the Linux
///   cycles/instructions sideband (perf_event_open, n/a where the kernel
///   refuses). Disabled by MDBX_IOBUDGET_COSTS=0 - the external strace
///   observer (tests/ut/tools/io_budget_strace.py) sets it, for strace
///   distorts timing.
///
/// Platform coverage (stage 2), gated on MDBX_ENABLE_PGOP_STAT (a PGOP=0
/// build leaves the pgop channel dead, so the PGOP=OFF cells do not
/// register the unit, whose coverage is the PGOP=ON cells of the nightly
/// option matrix):
/// - Linux/Android run the Linux table (the same kernel paths, jolt=0;
///   the Android CI cells are build-only except the
///   android-r30-x86-64-emu pilot, which runs smoke scopes - the Android
///   compile is proven by the build-only cells, the pins await a runnable
///   cell);
/// - macOS runs the Apple table (strict; judged by the
///   macos-latest-release / macos-xcode27-relwithdebinfo cells of the
///   fast scope);
/// - Windows runs the Windows leg (registered on WIN32; judged by the
///   win cells; EXCLUSIVE-fastpath deferred to stage 3);
/// - other platforms (BSD): the legs skip with the reason.
/// Every OS-level channel degrades at runtime to n/a off its platform,
/// never fails to compile. On AVOID_MSYNC=1 builds the writemap leg skips
/// at runtime (the mapped transport is rerouted through explicit writes;
/// the mapped rows are covered by the default AVOID_MSYNC=0 cells), the
/// fd leg keeps running. The counts are page-size independent
/// unconditionally: geometry.now derives from the runtime page size
/// (mdbx_default_pagesize(), the library's own choice, times the
/// workload's page budget), and the growing transaction's volume derives
/// from it too (tests/AGENTS.md, "Cross-platform correctness").

#include "mdbx.h++"
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../support/env-guard.h++"
#include "../../support/log-file.h++"
#include "../../support/stats.h++"

#if defined(__linux__)
#include <limits.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__has_include)
#if __has_include(<linux/perf_event.h>)
#include <linux/perf_event.h>
#define IO_BUDGET_HAVE_PERF_EVENT_H 1
#endif
#endif /* __has_include */
#endif /* __linux__ */

namespace {

/* The reference workload's shape (docs/engineering/io-durability.md,
 * `@anchor:io-budget-workload`): the geometry's now is small against upper,
 * and it derives from the RUNTIME page size - mdbx_default_pagesize(), the
 * library's own choice, times the workload's page budget - so the
 * page-size independence is unconditional (the geometry pins the same
 * page size, and the strict counts stay page-size independent). */
constexpr unsigned small_commits = 50;
/* The workload repeats: the recipe requires identical sync-class counts
 * across at least two runs (`@anchor:io-budget-recipe`, the repeat rule). */
constexpr unsigned workload_repeats = 2;
constexpr unsigned extra_grow_entries = 64;
/* The now-size budget: four pages per small commit (the leaf plus the
 * occasional split/gc page) plus the creation's own pages (the metas, the
 * gc roots, the head splits) - nothing in the 50 small commits reaches the
 * growth edge, whatever the page size. */
constexpr unsigned small_commit_page_budget = 4;
constexpr unsigned creation_page_margin = 64;

size_t geometry_now_bytes(size_t psize) {
  return size_t(psize) * (small_commits * small_commit_page_budget + creation_page_margin);
}
/* The growth step derives from the same page-size arithmetic: three times
 * the now size. The growing transaction's footprint is its own pages plus
 * one new leaf page per entry (the entry size is 3/4 page) plus the
 * split/gc overhead - measured ~2.25 x now - so 3 x now bounds it under
 * one step, and gc_alloc_ex() rounds the new end up to a multiple of the
 * step (src/gc-get.c, the no_gc branch): one allocation overflow = one
 * dxb_resize = one osal_fsetsize, at EVERY page size, because the step's
 * page count is the same derived number everywhere. */
size_t geometry_grow_bytes(size_t psize) { return 3 * geometry_now_bytes(psize); }
constexpr size_t geometry_upper_bytes = size_t(64) << 20;

/* ---------------------------------------------------------------- channels */

/* The sync-class probe sites (src/osal/posix/osal-file.c, osal-mmap.c): one
 * COLLECT per primitive leg actually invoked; the names are the registry's
 * keys (docs/engineering/probe-bus.md). */
struct probe_site {
  const char *name;
};

constexpr probe_site site_fdatasync{"osal_fsync_fdatasync"};
constexpr probe_site site_fsync{"osal_fsync_fsync"};
constexpr probe_site site_fullfsync{"osal_fsync_fullfsync"};
constexpr probe_site site_ms_sync{"osal_msync_ms_sync"};
constexpr probe_site site_ms_async{"osal_msync_ms_async"};
constexpr probe_site site_msync_size_fsync{"osal_msync_size_fsync"};
constexpr probe_site site_fsetsize{"osal_fsetsize"};
constexpr probe_site site_pwrite{"osal_pwrite_bytes"};
constexpr probe_site site_pwritev{"osal_pwritev_bytes"};
/* the sync_file_range() writeback push of the NOMETASYNC commit's one-op
 * shape (src/osal/posix/osal-io.c); compiled in only where the libc gate
 * allows (bionic lacks the declaration) */
constexpr probe_site site_sfr{"osal_sfr_write"};
#if defined(_WIN32)
/* the Windows classifier probe sites (windows/osal-file.c) */
constexpr probe_site site_win_data_only{"msync_fsync_data_only"};
constexpr probe_site site_win_no_sync{"msync_fsync_no_sync"};
constexpr probe_site site_win_data_sync_only{"msync_fsync_data_sync_only"};
constexpr probe_site site_win_full{"msync_fsync_full"};
#endif /* _WIN32 */

/* The counted events; the unit's per-phase record and the control table
 * both speak this vocabulary. */
enum class event_id : uint8_t {
  fdatasync,
  fsync,
  fullfsync,
  ms_sync,
  ms_async,
  msync_size_fsync,
  fsetsize,
  pwrite,
  pwritev,
  sfr,
  /* the Windows classifier grades of windows/osal-file.c
   * (`@anchor:windows-msync-fsync-granularity`): rows reference them only
   * in the Windows table */
  win_data_only,
  win_no_sync,
  win_data_sync_only,
  win_full,
  pgop_wops,
  pgop_msync,
  pgop_fsync,
  channels_end
};

constexpr const char *event_name(event_id id) {
  switch (id) {
  default:
    return "?";
  case event_id::fdatasync:
    return "fdatasync";
  case event_id::fsync:
    return "fsync";
  case event_id::fullfsync:
    return "F_FULLFSYNC";
  case event_id::ms_sync:
    return "msync-sync";
  case event_id::ms_async:
    return "msync-async";
  case event_id::msync_size_fsync:
    return "msync-size-fsync";
  case event_id::fsetsize:
    return "fsetsize";
  case event_id::pwrite:
    return "pwrite";
  case event_id::pwritev:
    return "pwritev";
  case event_id::sfr:
    return "sync_file_range";
  case event_id::win_data_only:
    return "win-DATA_ONLY";
  case event_id::win_no_sync:
    return "win-NO_SYNC";
  case event_id::win_data_sync_only:
    return "win-DATA_SYNC_ONLY";
  case event_id::win_full:
    return "win-full";
  case event_id::pgop_wops:
    return "pgop-wops";
  case event_id::pgop_msync:
    return "pgop-msync";
  case event_id::pgop_fsync:
    return "pgop-fsync";
  }
}

constexpr bool event_is_pgop(event_id id) { return id >= event_id::pgop_wops; }

constexpr const probe_site *event_site(event_id id) {
  switch (id) {
  default:
    return nullptr;
  case event_id::fdatasync:
    return &site_fdatasync;
  case event_id::fsync:
    return &site_fsync;
  case event_id::fullfsync:
    return &site_fullfsync;
  case event_id::ms_sync:
    return &site_ms_sync;
  case event_id::ms_async:
    return &site_ms_async;
  case event_id::msync_size_fsync:
    return &site_msync_size_fsync;
  case event_id::fsetsize:
    return &site_fsetsize;
  case event_id::pwrite:
    return &site_pwrite;
  case event_id::pwritev:
    return &site_pwritev;
  case event_id::sfr:
    return &site_sfr;
#if defined(_WIN32)
  case event_id::win_data_only:
    return &site_win_data_only;
  case event_id::win_no_sync:
    return &site_win_no_sync;
  case event_id::win_data_sync_only:
    return &site_win_data_sync_only;
  case event_id::win_full:
    return &site_win_full;
#endif /* _WIN32 */
  }
}

/* The counted phases of workload R, plus the open and close flanks of a
 * scenario; the doc's per-event tables answer these rows. */
enum class phase_id : uint8_t { open, smalls, growing, forced, close };

constexpr const char *phase_name(phase_id id) {
  switch (id) {
  default:
    return "?";
  case phase_id::open:
    return "open";
  case phase_id::smalls:
    return "small-commits";
  case phase_id::growing:
    return "growing-commit";
  case phase_id::forced:
    return "forced-sync";
  case phase_id::close:
    return "close";
  }
}

/* ------------------------------------------------------------ scenarios */

enum class leg_id : uint8_t { file_io, writemap };
constexpr const char *leg_name(leg_id leg) { return (leg == leg_id::file_io) ? "file-io" : "writemap"; }

enum class mode_id : uint8_t { durable, nometasync, safe_nosync, utterly_nosync };
constexpr const char *mode_name(mode_id mode) {
  switch (mode) {
  default:
    return "?";
  case mode_id::durable:
    return "durable";
  case mode_id::nometasync:
    return "nometasync";
  case mode_id::safe_nosync:
    return "safe-nosync";
  case mode_id::utterly_nosync:
    return "utterly-nosync";
  }
}

/* --------------------------------------------------------- control table */

struct budget_row {
  leg_id leg;
  mode_id mode;
  phase_id phase;
  event_id event;
  uint32_t expected;
  /* strict = the checker fails the TEST on a mismatch; report = the row is
   * printed into the record file only (the Apple legs at this stage, the
   * write-call counts where the doc itself budgets a range). */
  bool strict;
};

/* The control expectation table: the single place holding the budget. A
 * value change never touches any other code. Every row cites the doc table
 * it corresponds to (`@anchor:io-budget-posix-fd` /
 * `@anchor:io-budget-posix-writemap`) or the engine path it pins; the rows
 * where the engine deviates from the doc's master-tree table say
 * "deviates:" with the reason.
 *
 * Common context the rows rely on (the DEFAULT Linux build: AVOID_MSYNC=0,
 * jolt=0, PGOP_STAT=1 - non-default Linux builds skip or unregister per
 * the gates above): the osal io-ring is a
 * stub over pwrite/pwritev (src/osal/posix/osal-ioring.c, kernel io_uring
 * never engages); MDBX_AVOID_MSYNC = 0 and MDBX_MMAP_NEEDS_JOLT = 0 on
 * Linux (src/options.h, the platform ladder - the BSDs carry jolt=1); the
 * engine forces MDBX_NOMETASYNC whenever
 * SAFE_NOSYNC/UTTERLY_NOSYNC is set (combine_durability_flags() (src/cogs.c)); the fd choice of the
 * explicit-write leg depends on MDBX_opt_writethrough_threshold (default 2,
 * MDBX_WRITETHROUGH_THRESHOLD_DEFAULT of src/page-iov.h) and unsynced_pages - this unit pins the DEFAULT
 * configuration and does not set that option; raising the threshold or
 * opening the same modes through a tree whose write-through shape is
 * unavailable (no dsync_fd on the dsync platforms, no pwritev2() leg on
 * the flag ones) moves the fd-leg DURABLE rows. All counts are
 * page-size independent. */
#if defined(__linux__)
constexpr budget_row io_budget_rows[] = {
    /* ---- open: lck init on every open - 1 x msync(MS_SYNC) + the size
     * leg's internal fsync (the lck-init osal_msync of lck_setup_locked()
     * (src/lck.c); the doc's "open (once): lck init" row), the creation's
     * single meta-image pwrite
     * (dxb_setup's initial meta write), and 3 osal_fsetsize calls: the lck
     * region sizing (osal_mmap's SETLENGTH leg, src/osal/posix/osal-mmap.c),
     * the datafile sizing to geometry.now (the same SETLENGTH leg) and
     * dxb_setup's filesize-vs-geometry reconcile (src/dxb.c), which on a
     * fresh file finds the size already in place and issues no syscall -
     * the strace tier sees exactly the two sizing syscall pairs. Identical
     * for both legs and every mode. */
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::ms_sync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::msync_size_fsync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::fsetsize, 3, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::pwrite, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::fsetsize, 3, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::pwrite, 1, true},

    /* ---- small commits (x50), explicit-write leg.
     * DURABLE deviates: the doc's `@anchor:io-budget-posix-fd` budgets 2 x
     * fdatasync per commit ("steps 1+2"), on the premise that POSIX has no
     * dsync_fd; this tree writes the small data batches write-through when
     * unsynced_pages==0 and the batch fits writethrough_threshold
     * (the transport shape of txn_basal_commit() (src/txn-basal.c), threshold 2 of MDBX_WRITETHROUGH_THRESHOLD_DEFAULT
     * of src/page-iov.h) - by the dsync descriptor on the dsync platforms, by the RWF_DSYNC flag of the data-path write
     * on the pwritev2() ones - so step 1 has nothing to sync. The commits whose dirtylist outgrew the threshold paid
     * the doc's step-1 fdatasync: the deterministic count for this fixed workload is 2. */
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::fdatasync, 2, true},
    /* NOMETASYNC: one operation per commit - the writeback push from offset
     * zero (the owner's concept of 22.12, the deliberate stream change).
     * Re-pinned deliberately (master paid step 1's fdatasync here): the
     * deficiency one-blocking-fdatasync-per-nometasync-commit - the mode's
     * minimum needs a push, not a wait; the fix is the per-commit
     * sync_file_range(fd, 0, end) hint covering the data pages AND the meta
     * pages written before it (SYNC_FILE_RANGE_WRITE, asynchronous),
     * src/osal/posix/osal-io.c (`@anchor:posix-nometasync-push`) - data(N)
     * is pushed by commit N's op, meta(N) by commit N+1's one, the temporal
     * separation is the order guarantee behind the STEADY sign. The proof
     * is this very count pair (fdatasync 0 / sync_file_range 49 - the old
     * expectation reads 0 against the new stream on both rows). The count:
     * the first commit is free - it writes through the write-through shape
     * with unsynced_pages == 0 (no +1 accounting, the transport shape of
     * txn_basal_commit() (src/txn-basal.c)), so its step sees snap == 0 and
     * pushes nothing, and step 2 accounts the first lazy meta page. Commits
     * 2..50 then pay the push each (their snap is the +1 residue plus their
     * own pages): 49. (The mapped leg's single skip is the
     * skip_lastmeta_sync mechanism - a different route to the same per-leg
     * count.) */
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::sfr, 49, true},
    /* SAFE_NOSYNC/UTTERLY_NOSYNC: 0 - step 1's request is SYNC_NONE
     * (ENV_UNSYNC) and the engine forces MDBX_NOMETASYNC for every NOSYNC
     * mode (combine_durability_flags() (src/cogs.c)), so step 2 is a no-op too (the doc's "0" row). */
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::fdatasync, 0, true},
    /* UTTERLY deviates (adds): +1 x fdatasync - the gc-wipe-steady of
     * the gc-wipe-steady branch of gc_alloc_ex() (src/gc-get.c) (meta_wipe_steady, SYNC_DATA|IODQ, explicit-write
     * transport) erasing the creation's steady checkpoint at the first
     * allocation; deterministic (after the wipe no steady meta exists). The
     * doc's request-site map has no row for the wipe. */
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::fdatasync, 1, true},

    /* ---- small commits (x50), WRITEMAP leg.
     * DURABLE: 2 x msync(MS_SYNC) per commit (steps 1+2, both DATA|IODQ) -
     * the doc's WRITEMAP DURABLE row verbatim. */
    {leg_id::writemap, mode_id::durable, phase_id::smalls, event_id::ms_sync, 100, true},
    /* NOMETASYNC: one operation per commit - the writeback push from offset
     * zero, the mapped transport included (the mapping's dirty pages share
     * the page cache the hint covers). Re-pinned deliberately (master paid
     * step 1's msync(MS_SYNC) here): the same deficiency as the fd leg's
     * row above - the mode's minimum needs a push, not a wait; the proof is
     * this very count pair (msync-sync 0 / sync_file_range 49). The mapped
     * leg's step 2 is a SYNC_NONE no-op and dxb_sync_locked()'s steady pay
     * resets unsynced_pages to zero, so the push always sees exactly the
     * commit's own dirty-page count. The skip_lastmeta_sync shortcut
     * (snap == 1 && NOMETASYNC, dxb_sync_locked() (src/dxb.c)) fires for a commit
     * whose dirty-page count is exactly 1 - the workload deterministically
     * produces one such commit (the first small commit's single fresh leaf
     * page; verified per-commit with unsynced_pages snapshots, 10/10 stable
     * runs): 49. */
    {leg_id::writemap, mode_id::nometasync, phase_id::smalls, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::smalls, event_id::sfr, 49, true},
    /* SAFE_NOSYNC/UTTERLY_NOSYNC: 0 (the doc's "0" row; combine_durability_flags() (src/cogs.c)
     * makes step 2 a SYNC_NONE request). */
    {leg_id::writemap, mode_id::safe_nosync, phase_id::smalls, event_id::ms_sync, 0, true},
    /* UTTERLY deviates (adds): +1 x msync(MS_SYNC) - the same gc-wipe-steady
     * as the fd leg's row above, here through the mapped transport. */
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::smalls, event_id::ms_sync, 1, true},

    /* ---- growing commit: the file-size change. fsetsize: exactly one
     * osal_fsetsize per growing commit in every mode and leg (one growth
     * step covers the whole transaction's need, src/gc-get.c no_gc branch;
     * the doc's "growing commit: file size" row). Identical for all 8
     * scenarios. */
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::fsetsize, 1, true},

    /* growing, explicit-write leg:
     * DURABLE: step 1 = DATA|SIZE|IODQ -> 1 x fsync (the doc's row); step 2
     * deviates: the meta goes write-through (the meta handle is the dsync
     * descriptor, O_DSYNC, on the dsync platforms), so the meta-is-lazy
     * gate (the osal_io_meta_is_lazy() gate of the commit finale, src/osal/{posix,windows}/osal-io.c)
     * skips the step-2 fdatasync the doc budgets. The resize kick deviates: it cannot fire on this leg at all - the
     * kick is WRITEMAP-gated (the kick block of dxb_resize() (src/dxb-resize.c)), the doc's fd-table kick row budgets a
     * msync(MS_ASYNC) that cannot happen. */
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::fsync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::ms_async, 0, true},
    /* NOMETASYNC: step 1 = DATA|SIZE -> 1 x fsync (the doc's row); step 2
     * accounts +1 unsynced without a sync; no kick (WRITEMAP-gated). */
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::fsync, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::ms_async, 0, true},
    /* SAFE_NOSYNC deviates (adds): the gc-make-steady checkpoint of
     * the gc-make-steady block of gc_alloc_ex() (src/gc-get.c) - it fires when an allocation hits the growth
     * edge ("num == 0 || newnext >= geo.end_pgno") with no autosync
     * threshold/period. Re-pinned deliberately (master's checkpoint paid
     * one fdatasync): the deficiency gc-make-steady-weak-conversion-tail -
     * the checkpoint carried the forced NOMETASYNC, so its "steady" went
     * to disk with the meta deferred (the sign claiming more than the
     * tail delivered); the fix is the durable-shaped conversion tail (the
     * owner's concept of 22.12: the weak->steady conversion is the
     * growth-edge checkpoint re-plumbed through the commit finale
     * point as the durable shape) - the checkpoint's flags drop the
     * forced NOMETASYNC and the tail pays the order step plus the commit
     * durability: 2 x fdatasync for this fixed workload (the meta handle
     * of a SAFE environment is the buffered one, the meta-is-lazy gate of
     * the commit finale). */
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::fdatasync, 2, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::fsync, 0, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::ms_async, 0, true},
    /* UTTERLY_NOSYNC: the steady checkpoint was wiped in the smalls phase,
     * so no gc-make-steady fires at the growth edge; 0 sync calls. */
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::growing, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::growing, event_id::ms_async, 0, true},

    /* growing, WRITEMAP leg:
     * DURABLE: step 1 = DATA|SIZE|IODQ via osal_msync -> 1 x msync(MS_SYNC)
     * + the size leg's internal fsync (the doc's "+ 1 x fsync" row, counted
     * by the msync_size_fsync site), step 2 = 1 x msync(MS_SYNC): 2 msyncs
     * total. The resize kick deviates: it cannot fire - unsynced_pages is
     * commit-time-accounted (the WRITEMAP accounting branch of txn_basal_commit() (src/txn-basal.c)) and 0 mid-txn, and
     * the kick requires it non-zero (the kick block of dxb_resize() (src/dxb-resize.c)); the doc budgets 1 x
     * msync(MS_ASYNC) here. */
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::ms_async, 0, true},
    /* NOMETASYNC: step 1 = DATA|SIZE -> 1 x msync + the size fsync; step 2
     * = SYNC_NONE. The kick deviates as above. */
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::ms_async, 0, true},
    /* SAFE_NOSYNC deviates (adds): the gc-make-steady checkpoint
     * (the gc-make-steady block of gc_alloc_ex() (src/gc-get.c), the same growth-edge condition).
     * Re-pinned deliberately (master's checkpoint paid one msync): the
     * same gc-make-steady-weak-conversion-tail deficiency as the fd leg's
     * row above - the conversion tail is the durable shape now, the
     * checkpoint's order step and commit durability both ride the mapped
     * transport's point: 2 x msync(MS_SYNC); the checkpoint
     * is durable-shaped, so it also clears unsynced_pages - and with both
     * the kick's preconditions broken (unsynced_pages == 0 after it, and no
     * MAY_UNMAP/MAY_MOVE permissions on the allocation-time growth request,
     * the kick block of dxb_resize() (src/dxb-resize.c)) the doc's "+ 1 x msync(MS_ASYNC)" row does
     * not materialize here either. */
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::msync_size_fsync, 0, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::ms_async, 0, true},
    /* UTTERLY_NOSYNC: the steady checkpoint was already wiped in the smalls
     * phase, so no gc-make-steady fires at the growth edge; and the kick
     * deviates away for the same permission gate (see the SAFE row). */
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::msync_size_fsync, 0, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::ms_async, 0, true},

    /* ---- forced mdbx_env_sync_ex(force=true):
     * DURABLE both legs: 0 - unsynced_pages == 0 and the head meta is
     * steady, env_sync() bails out (the doc's row; mdbx answers
     * MDBX_RESULT_TRUE). */
    {leg_id::file_io, mode_id::durable, phase_id::forced, event_id::fdatasync, 0, true},
    {leg_id::writemap, mode_id::durable, phase_id::forced, event_id::ms_sync, 0, true},
    /* NOMETASYNC explicit-write: 2 x fdatasync - the leftover +1 unsynced
     * page clears at step 1 of the cleared durable shape and step 2 syncs
     * the meta (the doc's row). */
    {leg_id::file_io, mode_id::nometasync, phase_id::forced, event_id::fdatasync, 2, true},
    /* NOMETASYNC WRITEMAP deviates: the head is already signed steady
     * in-mapping with nothing unsynced, so dxb_sync_locked is skipped and
     * only meta_sync() flushes the metas (the meta_sync tail of env_sync() (src/env.c), meta_sync() (src/meta.c)) -
     * 1 x msync(MS_SYNC), not the doc's 2. */
    {leg_id::writemap, mode_id::nometasync, phase_id::forced, event_id::ms_sync, 1, true},
    /* SAFE_NOSYNC: the forced sync clears the flags to the durable shape;
     * the accumulated unsynced pages flush at both steps. The explicit-write
     * leg pays 1 x fsync + 1 x fdatasync - deviates: the SIZE bit is set
     * (the gc-make-steady checkpoint kept the old geometry.now, so
     * first_unallocated > steady.now at the SIZE-bit condition of dxb_sync_locked() (src/dxb.c)), the doc's "2 x
     * fdatasync" row assumes the DATA case at both steps. The WRITEMAP leg
     * pays 2 x msync(MS_SYNC) + the size leg's fsync. */
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::fdatasync, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::fsync, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::forced, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::forced, event_id::msync_size_fsync, 1, true},
    /* UTTERLY_NOSYNC: the steady checkpoint was wiped, so no SIZE bit (the
     * prefer-steady meta carries the extended now) - the doc's "2 x
     * fdatasync / 2 x msync" rows hold. */
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::fdatasync, 2, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::fsync, 0, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::forced, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::forced, event_id::msync_size_fsync, 0, true},

    /* ---- close of the last process: master issues no flush (the doc's
     * "close (last process)" row, 0 for every mode; the flushmode tree's
     * close-time flush_full is a different tree state). */
    {leg_id::file_io, mode_id::durable, phase_id::close, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::close, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::close, event_id::fdatasync, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::close, event_id::fdatasync, 0, true},
    {leg_id::writemap, mode_id::durable, phase_id::close, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::close, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::close, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::close, event_id::ms_sync, 0, true},

    /* ---- page-operation statistics (mi_pgop_stat deltas; the channel
     * mirrors dxb_msync/dxb_fsync calls whose mode_bits exceed SYNC_NONE -
     * dxb_msync()/dxb_fsync() (src/dxb.c) - so every value below follows from the event rows
     * above plus the transport; the lck init is a direct osal_msync and is
     * NOT counted, nor is osal_msync's internal size fsync). wops counts
     * the explicit-write step-2 meta writes (the step-2 wops accounting of dxb_sync_locked() (src/dxb.c)), +1 per
     * commit. The open phase's pgop budget is the lck write-count preset
     * of lck_setup_locked() (src/lck.c); the creation's meta write is not
     * pgop-accounted.
     * pgop-wops itself counts EVERY write call of the commit - the data
     * batches included (the write-call accounting of txn_write() (src/txn-basal.c), the txn_write accounting), not
     * just the meta write - so the wops rows below carry the doc's
     * write-call tier ("data writes per commit: 1..dirty_pages x pwritev",
     * a range, exact only for the meta writes): they are report-only here,
     * the deterministic counts of this fixed workload. */
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::pgop_wops, 1, true},
    /* the write-call counts of the fixed workload (data batches + the meta
     * write per commit), report-only - see the wops note above */
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::pgop_wops, 125, false},
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::pgop_fsync, 2, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::pgop_wops, 125, false},
    /* the NOMETASYNC per-commit op is the push now (the deliberate stream
     * change above): a writeback hint is neither an fsync nor an msync, so
     * the durability-and-wait counters see none of it - re-pinned from 49
     * (master's step-1 fdatasync count) to 0 with the same catalogue */
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::pgop_fsync, 0, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::pgop_wops, 100, false},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::pgop_fsync, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::pgop_wops, 126, false},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::pgop_fsync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::pgop_wops, 4, false},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::pgop_wops, 4, false},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::pgop_wops, 5, false},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::growing, event_id::pgop_wops, 4, false},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::pgop_wops, 1, false},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::pgop_wops, 1, false},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::pgop_wops, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::smalls, event_id::pgop_msync, 100, true},
    /* re-pinned from 49 with the stream change above (the deliberate one):
       the NOMETASYNC per-commit op is the push now - a writeback hint is
       neither an fsync nor an msync call, and the durability-and-wait
       counters see none of it (the pgop docs name the primitives, and the
       MS_ASYNC accounting precedent does not stretch to another syscall) */
    {leg_id::writemap, mode_id::nometasync, phase_id::smalls, event_id::pgop_msync, 0, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::smalls, event_id::pgop_msync, 0, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::smalls, event_id::pgop_msync, 1, true},

    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::pgop_fsync, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::pgop_fsync, 1, true},
    /* the conversion tail is the durable shape now (the growing-commit
       re-pin above): the checkpoint pays the order step plus the commit
       durability - 2, the same catalogue */
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::pgop_fsync, 2, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::pgop_msync, 2, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::pgop_msync, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::pgop_msync, 2, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::pgop_msync, 0, true},

    {leg_id::file_io, mode_id::nometasync, phase_id::forced, event_id::pgop_fsync, 2, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::pgop_fsync, 2, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::pgop_fsync, 2, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::forced, event_id::pgop_msync, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::forced, event_id::pgop_msync, 2, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::forced, event_id::pgop_msync, 2, true},
};
#elif defined(__APPLE__)
/* ---- The Apple table (macos arm64, 16 KiB pages, the DEFAULT Apple
 * build: AVOID_MSYNC=0, JOLT=1, the Apple option undefined - which counts
 * as the durability position (== MDBX_OSX_WANNA_DURABILITY in the
 * preprocessor's arithmetic), so every IODQ-carrying request takes
 * fcntl(F_FULLFSYNC) - the Apple branch of osal_flush_granularity()
 * (src/osal/posix/osal-io.c) - and every SYNC_NONE that reaches
 * osal_msync() issues msync(MS_ASYNC), because the jolt defeats the
 * SYNC_NONE early-return (src/osal/posix/osal-mmap.c)). Derived from the
 * code paths with per-row citations; the macos CI cells
 * (macos-latest-release, macos-xcode27-relwithdebinfo) judge the pins.
 * Most rows pin syscall COUNTS, not page volumes: the skip-commit,
 * jolt, checkpoint and bailout arithmetic holds for any page size. The
 * fd-DURABLE row keys instead on no commit exceeding
 * MDBX_opt_writethrough_threshold (2 dirty pages) - page-size dependent
 * in principle, held by this workload's 64-byte puts (1 page each at
 * every observed page size). 16 KiB is the darwin-arm64 CI cells'
 * observed page size, and the runtime-page-size geometry derivation
 * covers any size. The pgop-wops write-volume rows are report-only
 * here: the 16 KiB page layout's write counts are not measurable on
 * this side of CI. */
constexpr budget_row io_budget_rows[] = {
    /* ---- open: the same posix path as Linux (the lck-init osal_msync of
     * lck_setup_locked() (src/lck.c): DATA|SIZE without IODQ -> the
     * regular switch, no F_FULLFSYNC), 3 osal_fsetsize calls, the
     * creation's single meta-image pwrite. */
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::ms_sync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::msync_size_fsync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::fullfsync, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::fsetsize, 3, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::pwrite, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::fullfsync, 0, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::fsetsize, 3, true},
    {leg_id::writemap, mode_id::durable, phase_id::open, event_id::pwrite, 1, true},

    /* ---- small commits (x50), fd leg: DURABLE commits ride the
     * write-through dsync_fd (step 1 skipped, step 2 via
     * fd4meta == dsync_fd) - the write-through absorbs ALL of them when no
     * small commit's dirtylist exceeds the writethrough threshold (2
     * entries): guaranteed at the darwin-arm64 CI cells' 16 KiB pages (a
     * leaf holds the whole 50-entry run), page-size dependent below
     * (at 4 KiB the split-driven batches outgrow it - the Linux 4 KiB run
     * measured 2 threshold outliers paying step 1's IODQ ->
     * F_FULLFSYNC). check_budget_table() downgrades this row to
     * report-only when ms_psize < 16 KiB, pinning 0 only where the
     * absorption is guaranteed.
     * NOMETASYNC: no IODQ -> the regular switch, and WITHOUT
     * _POSIX_SYNCHRONIZED_IO (darwin does not define it - the fdatasync
     * case of osal_fsync() is compiled out) the DATA grade lands on the
     * fsync leg: every commit routes lazy_fd and pays (the need_flush tag
     * protocol of txn_basal_commit() (the fd choice conditions are
     * platform-neutral code, identical on darwin): commit 1 is free -
     * need_flush_for_nometasync is false at its start and its data rides
     * the O_DSYNC dsync_fd; write-through writes are unaccounted, so
     * step 1 sees snap == 0 and the whole step-1 block is skipped by
     * `if (snap_unsynced_pages)` (src/dxb.c) - skip_lastmeta_sync is
     * unreachable on the fd leg. Commits 2..50 ride the lazy chain
     * (meta_sync_txnid == head.txnid - MDBX_NOMETASYNC_LAZY_FD ->
     * need_flush true -> lazy_fd), snap = the +1 residue + the commit's
     * own pages >= 2 -> each pays step 1's DATA grade, which lands on the
     * fsync leg on darwin (no _POSIX_SYNCHRONIZED_IO - the fdatasync case
     * of osal_fsync() is compiled out): 49 x fsync. SAFE: 0. UTTERLY: the
     * gc-wipe-steady checkpoint (meta_wipe_steady(), DATA|IODQ) -> IODQ
     * -> 1 x F_FULLFSYNC. */
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::fullfsync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::fsync, 49, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::fsync, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::fullfsync, 1, true},

    /* ---- small commits (x50), WRITEMAP leg: the jolt makes every
     * SYNC_NONE that reaches osal_msync() cost one msync(MS_ASYNC).
     * DURABLE: 2 x msync(MS_SYNC) per commit; NOMETASYNC: 49 ms_sync +
     * 50 ms_async; SAFE/UTTERLY: SAFE carries the forced NOMETASYNC
     * (combine_durability_flags(), src/cogs.c), so the snap==1 shortcut
     * of skip_lastmeta_sync (dxb_sync_locked()) applies: commit 1's
     * single fresh leaf page makes unsynced_pages == 1 at its step 1 ->
     * the commit skips step 1 and pays only step 2's msync(MS_ASYNC);
     * commits 2..50 pay step 1 + step 2 -> 2 x ms_async each (98), plus
     * commit 1's single step-2 msync(MS_ASYNC): 99 x ms_async total;
     * UTTERLY: the gc-wipe-steady checkpoint -> 1 x msync(MS_SYNC) + the
     * same 99 x ms_async. */
    {leg_id::writemap, mode_id::durable, phase_id::smalls, event_id::ms_sync, 100, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::smalls, event_id::ms_sync, 49, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::smalls, event_id::ms_async, 50, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::smalls, event_id::ms_async, 99, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::smalls, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::smalls, event_id::ms_async, 99, true},

    /* ---- growing commit: one osal_fsetsize per growing commit, every
     * mode/leg (the same growth-step derivation as the Linux rows). */
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::fsetsize, 1, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::fsetsize, 1, true},

    /* growing, fd leg: step 1 carries the SIZE bit. DURABLE: DATA|SIZE|IODQ
     * -> 1 x F_FULLFSYNC (step 2 via fd4meta == dsync_fd -> skip);
     * NOMETASYNC and SAFE (the gc-make-steady checkpoint of gc_alloc_ex(),
     * src/gc-get.c, pays DATA): both DATA grades land on the fsync leg on
     * darwin (no _POSIX_SYNCHRONIZED_IO - the fdatasync case is compiled
     * out) -> 1 x fsync each. */
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::fullfsync, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::fsync, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::fsync, 1, true},

    /* growing, WRITEMAP leg: DURABLE step 1 DATA|SIZE|IODQ -> 1 x
     * msync(MS_SYNC) + the size leg's fsync, step 2 -> 1 x msync(MS_SYNC);
     * NOMETASYNC step 1 DATA|SIZE -> 1 x msync(MS_SYNC) + the size fsync,
     * step 2 SYNC_NONE -> 1 x msync(MS_ASYNC); SAFE: the checkpoint's
     * durable step 1 -> 1 x msync(MS_SYNC), its SYNC_NONE step 2 + the
     * commit's SYNC_NONE step 1 + step 2 -> 3 x msync(MS_ASYNC); UTTERLY:
     * the checkpoint was wiped, the commit's SYNC_NONE step 1 + step 2 ->
     * 2 x msync(MS_ASYNC). No resize kick (the Linux-row citation holds). */
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::durable, phase_id::growing, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::growing, event_id::ms_async, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::growing, event_id::ms_async, 3, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::growing, event_id::ms_async, 2, true},

    /* ---- forced: DURABLE 0 (bail); NOMETASYNC fd 2 x F_FULLFSYNC
     * (forced durable shape: step 1 + the step-2 meta sync, both
     * IODQ-carrying), WRITEMAP 1 x msync(MS_SYNC) (meta_sync()); SAFE:
     * the forced durable shape with the SIZE bit -> fd 2 x F_FULLFSYNC /
     * WRITEMAP 2 x msync(MS_SYNC) (+ the SAFE size fsync); UTTERLY: no
     * SIZE bit -> fd 2 x F_FULLFSYNC / WRITEMAP 2 x msync(MS_SYNC). */
    {leg_id::file_io, mode_id::durable, phase_id::forced, event_id::fullfsync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::forced, event_id::fullfsync, 2, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::fullfsync, 2, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::fullfsync, 2, true},
    {leg_id::writemap, mode_id::durable, phase_id::forced, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::forced, event_id::ms_sync, 1, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::forced, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::safe_nosync, phase_id::forced, event_id::msync_size_fsync, 1, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::forced, event_id::ms_sync, 2, true},
    {leg_id::writemap, mode_id::utterly_nosync, phase_id::forced, event_id::msync_size_fsync, 0, true},

    /* ---- close: master issues no flush. */
    {leg_id::file_io, mode_id::durable, phase_id::close, event_id::fullfsync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::close, event_id::fdatasync, 0, true},
    {leg_id::writemap, mode_id::durable, phase_id::close, event_id::ms_sync, 0, true},
    {leg_id::writemap, mode_id::nometasync, phase_id::close, event_id::ms_async, 0, true},
};
#elif defined(_WIN32)
/* ---- The Windows table (master; the default Windows build -
 * AVOID_MSYNC=1 per src/options.h; the file_io rows are independent of
 * MDBX_AVOID_MSYNC, the leg carries no WRITEMAP scenario - the
 * write-through iopath for DURABLE and no iopath for
 * NOMETASYNC/SAFE/UTTERLY, the iopath gate of env_open() (src/env.c)
 * excludes SAFE_NOSYNC|NOMETASYNC). Channels: the Windows classifier
 * grades (the granularity anchor
 * `@anchor:windows-msync-fsync-granularity`: IODQ -> DATA_SYNC_ONLY,
 * SIZE-without-IODQ -> NO_SYNC, DATA alone -> DATA_ONLY, the
 * FlushFileBuffers() fallback -> full) + the pgop counters (the
 * increments of dxb_sync_locked()/txn_write() are platform-neutral).
 * The resize (osal_fsetsize()) carries no probe - uncountable here.
 * The rows assume the granular NtFlushBuffersFileEx API is available
 * (Vista+; Wine pre-8.0 and Windows 7 fall back to FlushFileBuffers ->
 * the open rows would judge win_full instead of win_no_sync on such
 * hosts). EXCLUSIVE-fastpath column: deferred (stage 3). */
constexpr budget_row io_budget_rows[] = {
    /* ---- open: the lck init (Windows osal_msync() -> FlushViewOfFile +
     * osal_fsync(DATA|SIZE without IODQ -> NO_SYNC grade,
     * lck_setup_locked() (src/lck.c))): 1 x NO_SYNC; the lck write-count
     * preset of lck_setup_locked() (src/lck.c). The Windows
     * osal_fsetsize()/osal_pwrite() carry no probe - uncountable. */
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::win_no_sync, 1, true},
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::pgop_wops, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::open, event_id::win_no_sync, 1, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::open, event_id::pgop_wops, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::open, event_id::win_no_sync, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::open, event_id::pgop_wops, 1, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::open, event_id::win_no_sync, 1, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::open, event_id::pgop_wops, 1, true},

    /* ---- small commits (x50): DURABLE rides the write-through iopath
     * (the overlapped_fd choice of txn_basal_commit() (src/txn-basal.c):
     * no unsynced accounting -> both sync steps skip -> 0 flush calls,
     * the doc's `@anchor:io-budget-windows` row verbatim); NOMETASYNC
     * rides lazy_fd (the durable_iopath gate of env_open() (src/env.c)
     * excludes NOMETASYNC, so no dsync_fd exists in this mode at all) -
     * commit 1's single fresh leaf page makes unsynced_pages == 1 at its
     * step 1 -> the snap==1 && NOMETASYNC shortcut of skip_lastmeta_sync
     * (dxb_sync_locked() (src/dxb.c)) skips step 1, and step 2's
     * osal_pwrite() carries no probe: 0 probes for commit 1; commits
     * 2..50 pay step 1's DATA -> 1 x DATA_ONLY each: 49 (RUNTIME-
     * CONFIRMED on the win-mingw-64 cell); SAFE: step 1
     * SYNC_NONE -> below the NtFlushBuffersFileEx gate: 0; UTTERLY: the
     * gc-wipe-steady checkpoint (meta_wipe_steady() via
     * dxb_fsync(DATA|IODQ) through fd4meta == lazy_fd) -> 1 x
     * DATA_SYNC_ONLY. */
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::win_data_only, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::win_no_sync, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::win_full, 0, true},
    /* re-pinned (#1073 п.1, windows-nometasync-steady-meta-ahead-of-its-data):
     * the commits sign steady and their step 1 carries the storage sync -
     * master served DATA without the queue sync (DATA_ONLY 49) */
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::win_data_sync_only, 49, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::win_data_sync_only, 1, true},

    /* ---- growing commit: the resize (osal_fsetsize()) carries no probe
     * on Windows - uncountable, stated in the header; the growing commit
     * itself flushes per its mode: DURABLE 0 (write-through);
     * NOMETASYNC step 1 DATA|SIZE without IODQ -> the SIZE branch ->
     * 1 x NO_SYNC (deviates from the doc's "still 1 DATA_ONLY" - the
     * classifier's SIZE branch); SAFE: the gc-make-steady checkpoint
     * (src/gc-get.c, DATA) -> 1 x DATA_ONLY; UTTERLY: the checkpoint was
     * wiped -> 0. */
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::win_data_only, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::win_no_sync, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::growing, event_id::win_full, 0, true},
    /* re-pinned (#1073 п.1): the growing commit signs steady - the derived
     * DATA|SIZE|IODQ is the classifier's full set -> FlushFileBuffers
     * (master's DATA|SIZE -> 1 x NO_SYNC) */
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::win_no_sync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::growing, event_id::win_full, 1, true},
    /* re-pinned (#1073 п.1): the gc-make-steady checkpoint signs steady ->
     * the storage sync (master's DATA -> 1 x DATA_ONLY) */
    {leg_id::file_io, mode_id::safe_nosync, phase_id::growing, event_id::win_data_sync_only, 1, true},

    /* ---- forced: DURABLE 0 (bail). The forced durable shape pays step 1
     * + the step-2 meta sync (fd4meta == lazy_fd). NOMETASYNC/UTTERLY: no
     * SIZE bit (NOMETASYNC's committed meta carries the grown geometry;
     * UTTERLY's steady was wiped) -> step 1 DATA|IODQ -> DATA_SYNC_ONLY,
     * step 2 -> DATA_SYNC_ONLY: 2 x DSO each. SAFE: the gc-make-steady
     * checkpoint (gc_alloc_ex(), src/gc-get.c) committed the OLD geometry
     * (its pending is the pre-growth recent meta), so at forced time
     * first_unallocated > prefer_steady.now -> step 1 adds SYNC_SIZE
     * (src/dxb.c) -> the classifier's full-set gate fails ->
     * FlushFileBuffers + 1 x full, then step 2 -> 1 x DSO. RUNTIME-
     * CONFIRMED on the win-mingw-64 cell. */
    {leg_id::file_io, mode_id::durable, phase_id::forced, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::forced, event_id::win_data_sync_only, 2, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::win_full, 1, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::win_data_sync_only, 1, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::win_data_sync_only, 2, true},

    /* ---- close (last process): the IS_WINDOWS close runs
     * env_sync(force=true) (mdbx_env_close_ex(), src/api-env.c) - and
     * BAILS OUT for every mode: the workload's forced sync (step 4)
     * already left head steady, unsynced_pages == 0 and meta_sync_txnid
     * == head.txnid, so env_sync() takes the bailout at its entry
     * (the unsynced == 0 + meta_sync_txnid == head.txnid + steady
     * shortcut) - 0 flush calls per mode. RUNTIME-CONFIRMED on the
     * win-mingw-64 cell (all close rows observed 0); the doc's
     * "1 x FlushFileBuffers()" close row is not this master's code. */
    {leg_id::file_io, mode_id::durable, phase_id::close, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::close, event_id::win_full, 0, true},
    {leg_id::file_io, mode_id::durable, phase_id::close, event_id::win_no_sync, 0, true},
    {leg_id::file_io, mode_id::nometasync, phase_id::close, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::close, event_id::win_data_sync_only, 0, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::close, event_id::win_data_sync_only, 0, true},

    /* ---- page-operation statistics: pgop-wops counts the explicit-write
     * step-2 meta writes (+1 per commit; the AVOID_MSYNC step-2 branch of
     * dxb_sync_locked() (src/dxb.c)) plus every data write of the commit
     * (the txn_write() accounting) - report-only, exact value not pinned
     * (the counter rides the write volume); pgop-fsync mirrors the
     * dxb_fsync() calls with mode > SYNC_NONE. */
    {leg_id::file_io, mode_id::durable, phase_id::smalls, event_id::pgop_wops, 0, false},
    {leg_id::file_io, mode_id::nometasync, phase_id::smalls, event_id::pgop_wops, 0, false},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::smalls, event_id::pgop_wops, 0, false},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::smalls, event_id::pgop_wops, 0, false},
    {leg_id::file_io, mode_id::nometasync, phase_id::forced, event_id::pgop_fsync, 2, true},
    {leg_id::file_io, mode_id::safe_nosync, phase_id::forced, event_id::pgop_fsync, 2, true},
    {leg_id::file_io, mode_id::utterly_nosync, phase_id::forced, event_id::pgop_fsync, 2, true},
    /* the close-time env_sync() bails (see the close rows): no pgop
     * accounting at close */
};
#else
/* Unsupported platform: no strict rows - the TEST bodies skip with the
 * reason before any table walk; the sentinel row keeps the array
 * non-empty (a zero-size array is non-standard and an MSVC
 * empty-initializer hazard) and report-only if a future caller ever
 * walks it. */
constexpr budget_row io_budget_rows[] = {
    {leg_id::file_io, mode_id::durable, phase_id::open, event_id::pgop_wops, 0, false},
};
#endif

constexpr size_t io_budget_rows_count = sizeof(io_budget_rows) / sizeof(io_budget_rows[0]);

#if defined(_WIN32)
/* the Windows classifier probes of windows/osal-file.c (the granularity
 * anchor `@anchor:windows-msync-fsync-granularity`) */
constexpr char kProbeResetPattern[] = "reset msync_fsync_*";
constexpr char kProbeQueryPattern[] = "query msync_fsync_*";
#else
constexpr char kProbeResetPattern[] = "reset osal_*";
constexpr char kProbeQueryPattern[] = "query osal_*";
#endif

size_t probe_hits(const probe_site &site, bool &probes_ok) {
  char reply[512];
  char request[128];
  snprintf(request, sizeof request, "query %s", site.name);
  if (mdbx_tst_probe_ctl(request, reply, sizeof reply) != 0) {
    probes_ok = false;
    return 0;
  }
  char line_key[160];
  snprintf(line_key, sizeof line_key, "site %s ", site.name);
  const char *line = strstr(reply, line_key);
  if (!line)
    return 0 /* no record: the site has not fired */;
  /* site <name> <kind> <armed> <seen> <hits> ... */
  unsigned kind = 0, armed = 0;
  unsigned long long seen = 0, hits = 0;
  if (sscanf(line + strlen(line_key), "%u %u %llu %llu", &kind, &armed, &seen, &hits) != 4) {
    probes_ok = false;
    return 0;
  }
  return static_cast<size_t>(hits);
}

void probe_reset_all(bool &probes_ok) {
  if (!probes_ok)
    return /* the bus is not built in - the legitimate skip shape */;
  char reply[64];
  if (mdbx_tst_probe_ctl(kProbeResetPattern, reply, sizeof reply) != 0) {
    if (std::strstr(reply, "not enabled")) {
      /* the probes build without the runtime activation (no MDBX_PROBES=1
       * in the environment): the honest channel-skip shape - latch it,
       * the strict rows skip with the reason */
      probes_ok = false;
      return;
    }
    /* a refused reset would leave the previous phase's counts in the
     * registry - the following per-phase deltas would be garbage, never a
     * "channel inactive" masquerade */
    ADD_FAILURE() << "probe_reset_all: the bus refused the reset: " << reply;
    probes_ok = false;
  }
}

struct pgop_snapshot {
  uint64_t wops;
  uint64_t msync;
  uint64_t fsync;
};

pgop_snapshot pgop_read(MDBX_env *handle) {
  MDBX_envinfo info;
  memset(&info, 0, sizeof info);
  /* a failed read must not masquerade as a dead/deactivated channel */
  EXPECT_EQ(MDBX_SUCCESS, mdbx_env_info_ex(handle, nullptr, &info, sizeof info));
  return pgop_snapshot{info.mi_pgop_stat.wops, info.mi_pgop_stat.msync, info.mi_pgop_stat.fsync};
}

/* ------------------------------------------------------- perf sideband */

/* The Linux cycles/instructions sideband of the cost tables: one small
 * helper, thread-scoped hardware counters, n/a where the kernel refuses
 * (EACCES of a locked-down perf_event_paranoid, ENOSYS). The only
 * compile-time __linux__ section of this unit. */
#if defined(__linux__) && defined(IO_BUDGET_HAVE_PERF_EVENT_H)
struct perf_sideband {
  int fd_cycles = -1;
  int fd_instructions = -1;
  bool valid() const { return fd_cycles >= 0; }

  bool open_counters() {
    perf_event_attr attr;
    memset(&attr, 0, sizeof attr);
    attr.size = sizeof attr;
    attr.type = PERF_TYPE_HARDWARE;
    attr.disabled = 1;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    attr.config = PERF_COUNT_HW_CPU_CYCLES;
    fd_cycles = static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0));
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    fd_instructions = static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0));
    if (fd_cycles < 0 || fd_instructions < 0) {
      close_counters();
      return false;
    }
    ioctl(fd_cycles, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd_instructions, PERF_EVENT_IOC_RESET, 0);
    return true;
  }
  void enable() {
    if (valid()) {
      ioctl(fd_cycles, PERF_EVENT_IOC_ENABLE, 0);
      ioctl(fd_instructions, PERF_EVENT_IOC_ENABLE, 0);
    }
  }
  void read_and_close(unsigned long long &cycles, unsigned long long &instructions) {
    if (!valid()) {
      cycles = instructions = 0;
      return;
    }
    ioctl(fd_cycles, PERF_EVENT_IOC_DISABLE, 0);
    ioctl(fd_instructions, PERF_EVENT_IOC_DISABLE, 0);
    (void)!::read(fd_cycles, &cycles, sizeof cycles);
    (void)!::read(fd_instructions, &instructions, sizeof instructions);
    close_counters();
  }
  void close_counters() {
    if (fd_cycles >= 0) {
      close(fd_cycles);
      fd_cycles = -1;
    }
    if (fd_instructions >= 0) {
      close(fd_instructions);
      fd_instructions = -1;
    }
  }
};
#else
struct perf_sideband {
  bool open_counters() { return false; }
  void enable() {}
  void read_and_close(unsigned long long &cycles, unsigned long long &instructions) { cycles = instructions = 0; }
};
#endif /* __linux__ && perf_event.h */

/* --------------------------------------------------------- device channel */

/* The level-2 device channel (Linux only, runtime-detected; every absence
 * degrades to n/a): the backing block device of the scenario's file, the
 * filesystem type, and the /proc/diskstats flush DELTAS around a scenario
 * (a before/after sample pair - the counters are cumulative, the deltas
 * bracket the scenario's window; `@anchor:io-budget-media`,
 * `@anchor:io-budget-tools`). */
/* The device-channel sample of one scenario: the backing device, the
 * filesystem type and one /proc/diskstats snapshot; the report diffs the
 * pair into per-scenario deltas. Platform-neutral data: only the samplers
 * are Linux-gated, so the unconditional declarations and the
 * run_scenario() calls compile everywhere (the header promises the
 * channels degrade, never fail to compile). */
struct diskstats_sample {
  bool valid = false;
  unsigned long long flush_reqs = 0;
  unsigned long long flush_ms = 0;
  unsigned long long write_ios = 0;
  char reason[96] = {0};
};

struct device_sample {
  std::string dev;
  std::string fstype;
  diskstats_sample stats;
};

#if defined(__linux__)
/* The modern 20-field /proc/diskstats layout ONLY (fields 19-20 are the
 * flush pair - flush requests completed, time spent flushing;
 * Documentation/ABI/testing/procfs-diskstats): exactly 17 numeric fields
 * follow the major/minor/name triple, parsed by one sscanf with the
 * three leading tokens skipped. An older kernel layout (pre-4.19 kernels
 * carry no flush pair at all; a discard-carrying 18-field shape would
 * mislabel its fields) is reported as n/a with the reason, never guessed. */
diskstats_sample read_diskstats(const char *devname) {
  diskstats_sample sample;
  FILE *f = fopen("/proc/diskstats", "r");
  if (!f) {
    snprintf(sample.reason, sizeof sample.reason, "no /proc/diskstats");
    return sample;
  }
  char line[512];
  while (fgets(line, sizeof line, f)) {
    unsigned major = 0, minor = 0;
    char name[128] = {0};
    if (sscanf(line, "%u %u %127s", &major, &minor, name) != 3 || strcmp(name, devname) != 0)
      continue;
    unsigned long long fields[17] = {0};
    int tail = -1;
    const int count = sscanf(
        line, "%*u %*u %*s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %n",
        &fields[0], &fields[1], &fields[2], &fields[3], &fields[4], &fields[5], &fields[6], &fields[7], &fields[8],
        &fields[9], &fields[10], &fields[11], &fields[12], &fields[13], &fields[14], &fields[15], &fields[16], &tail);
    /* the line must END after field 17: sscanf answers 17 even for an
     * 18+-field line, and an extra discard-era field breaks the layout
     * contract - reject anything but trailing blanks past the consumed
     * length, an 18-field line is n/a with the reason */
    const char *rest = (tail > 0) ? line + tail : nullptr;
    while (rest && (*rest == ' ' || *rest == '\t' || *rest == '\n' || *rest == '\r'))
      ++rest;
    if (count == 17 && rest && *rest == '\0') {
      sample.flush_reqs = fields[15];
      sample.flush_ms = fields[16];
      sample.write_ios = fields[4] /* writes completed */;
      sample.valid = true;
    } else if (count == 17 && rest) {
      /* an 18+-field line: trailing field(s) after the 17 known fields */
      snprintf(sample.reason, sizeof sample.reason,
               "extended kernel layout: trailing field(s) after the 17 known fields");
    } else
      snprintf(sample.reason, sizeof sample.reason, "short kernel layout: %d numeric fields (no flush pair)", count);
    break;
  }
  fclose(f);
  return sample;
}

/* The whole-disk name behind a file: st_dev -> /sys/dev/block/maj:min -> the
 * '..' sysfs symlink to the containing disk (a partition's directory holds a
 * "partition" attribute); unresolvable (overlayfs, network) -> empty = n/a. */
std::string backing_device_name(const char *path) {
  struct stat st;
  /* the sample may bracket a window where the file does not exist yet
   * (the scenario's first snapshot precedes the env open) - the cwd is
   * the same filesystem, so it answers for the file */
  if (stat(path, &st) != 0 && stat(".", &st) != 0)
    return std::string();
  char link[256];
  const int n = snprintf(link, sizeof link, "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
  if (n <= 0 || n >= (int)sizeof link)
    return std::string();
  char probe[600];
  snprintf(probe, sizeof probe, "%s/partition", link);
  const bool is_partition = access(probe, F_OK) == 0;
  /* realpath() requires a PATH_MAX-sized buffer - and _FORTIFY_SOURCE
   * enforces exactly that (a smaller one is a runtime abort), so no
   * smaller stack window here. */
  char resolved[PATH_MAX];
  if (!realpath(link, resolved))
    return std::string();
  if (is_partition) {
    snprintf(probe, sizeof probe, "%s/..", link);
    if (!realpath(probe, resolved))
      return std::string();
  }
  const char *slash = strrchr(resolved, '/');
  return slash ? slash + 1 : std::string(resolved);
}

std::string filesystem_type_of(const char *path) {
  struct statfs sfs;
  if (statfs(path, &sfs) != 0 && statfs(".", &sfs) != 0)
    return std::string();
  char buf[32];
  snprintf(buf, sizeof buf, "magic 0x%lx", (unsigned long)sfs.f_type);
  switch (sfs.f_type) {
  case 0xEF53 /* EXT4_SUPER_MAGIC, the ext family shares it */:
    return "ext2/3/4";
  case 0x58465342 /* XFS_SUPER_MAGIC */:
    return "xfs";
  case 0x9123683E /* BTRFS_SUPER_MAGIC */:
    return "btrfs";
  case 0x01021994 /* TMPFS_MAGIC */:
    return "tmpfs";
  case 0x52654973 /* REISERFS_SUPER_MAGIC */:
    return "reiserfs";
  case 0x2FC12FC1 /* MSDOS_SUPER_MAGIC */:
    return "vfat";
  default:
    return std::string(buf);
  }
}
#endif /* __linux__ */

/* ------------------------------------------------------- scenario runner */

/* The per-phase event deltas of one workload run. */
struct phase_counts {
  unsigned events[unsigned(event_id::channels_end)];
  unsigned &operator[](event_id id) { return events[unsigned(id)]; }
  const unsigned &operator[](event_id id) const { return events[unsigned(id)]; }
};

struct scenario_result {
  leg_id leg;
  mode_id mode;
  /* per-phase event deltas, [repeat][phase][event] */
  phase_counts counts[workload_repeats][unsigned(phase_id::close) + 1];
  bool probes_channel_ok;
  mdbx_tst::samples latency_sync, latency_write, latency_whole;
};

/* The operating parameters of one scenario's environment. */
mdbx::env::operate_parameters make_operate(leg_id leg, mode_id mode) {
  mdbx::env::operate_parameters op;
  op.mode = (leg == leg_id::writemap) ? mdbx::env::mode::write_mapped_io : mdbx::env::mode::write_file_io;
  switch (mode) {
  default:
  case mode_id::durable:
    op.durability = mdbx::env::durability::robust_synchronous;
    break;
  case mode_id::nometasync:
    op.durability = mdbx::env::durability::half_synchronous_weak_last;
    break;
  case mode_id::safe_nosync:
    op.durability = mdbx::env::durability::lazy_weak_tail;
    break;
  case mode_id::utterly_nosync:
    op.durability = mdbx::env::durability::whole_fragile;
    break;
  }
  return op;
}

std::string scenario_filename(leg_id leg, mode_id mode) {
  std::string name = "io-budget-";
  name += leg_name(leg);
  name += "-";
  name += mode_name(mode);
  name += ".mdbx";
  return name;
}

std::string counts_line(const char *tag, const phase_counts &counts, const pgop_snapshot &pgop_delta) {
  char buf[384];
  snprintf(buf, sizeof buf,
           "    %s events: fdatasync=%u fsync=%u fullfsync=%u ms_sync=%u ms_async=%u msync_size_fsync=%u "
           "fsetsize=%u pwrite=%u pwritev=%u | pgop: wops+%llu msync+%llu fsync+%llu",
           tag, counts[event_id::fdatasync], counts[event_id::fsync], counts[event_id::fullfsync],
           counts[event_id::ms_sync], counts[event_id::ms_async], counts[event_id::msync_size_fsync],
           counts[event_id::fsetsize], counts[event_id::pwrite], counts[event_id::pwritev],
           (unsigned long long)pgop_delta.wops, (unsigned long long)pgop_delta.msync,
           (unsigned long long)pgop_delta.fsync);
  return std::string(buf);
}

/* Runs workload R once against a fresh environment, phase by phase, with the
 * probe counters reset at every phase boundary. */
void run_workload_once(unit_log_file &log, leg_id leg, mode_id mode, unsigned repeat, phase_counts *out_phases,
                       const size_t psize, bool &probes_ok, mdbx_tst::samples &latency_sync,
                       mdbx_tst::samples &latency_write, mdbx_tst::samples &latency_whole, const bool costs_enabled,
                       unsigned long long &cycles, unsigned long long &instructions) {
  const std::string dbname = scenario_filename(leg, mode);

  auto read_events = [&](phase_counts &into) {
    for (unsigned e = 0; e < unsigned(event_id::channels_end); ++e) {
      const event_id id = event_id(e);
      if (event_is_pgop(id))
        continue /* the pgop columns fill from the snapshots */;
      const probe_site *site = event_site(id);
      if (!site)
        continue /* another platform's probe - no site here */;
      into[id] = static_cast<unsigned>(probe_hits(*site, probes_ok));
    }
  };
  auto pgop_delta_of = [&](const pgop_snapshot &started, const pgop_snapshot &ended) {
    return pgop_snapshot{ended.wops - started.wops, ended.msync - started.msync, ended.fsync - started.fsync};
  };
  auto fill_pgop = [&](phase_counts &into, const pgop_snapshot &delta) {
    into[event_id::pgop_wops] = static_cast<unsigned>(delta.wops);
    into[event_id::pgop_msync] = static_cast<unsigned>(delta.msync);
    into[event_id::pgop_fsync] = static_cast<unsigned>(delta.fsync);
  };
  auto commit_one = [&](mdbx::txn_managed &txn) {
    MDBX_commit_latency latency;
    memset(&latency, 0, sizeof latency);
    if (costs_enabled)
      EXPECT_NO_THROW(txn.commit(&latency));
    else
      EXPECT_NO_THROW(txn.commit());
    if (costs_enabled) {
      latency_sync.add(latency.sync);
      latency_write.add(latency.write);
      latency_whole.add(latency.whole);
    }
  };

  perf_sideband perf;
  cycles = instructions = 0;
  if (costs_enabled && perf.open_counters())
    perf.enable();

  /* The recipe's capture window runs over a FRESH environment
   * (`@anchor:io-budget-recipe`, step 1) - and the repeat rule compares
   * identical workloads: a leftover database would turn the repeated puts
   * into no-op pure commits and the repeats would not match. This is the
   * scenario's own setup (the exit-path cleanup stays the guard's job, the
   * tests/AGENTS.md hygiene rule is about exit paths). */
  const int deleted = mdbx_env_delete(dbname.c_str(), MDBX_ENV_JUST_DELETE);
  ASSERT_TRUE(deleted == MDBX_SUCCESS || deleted == MDBX_RESULT_TRUE) << "mdbx_env_delete rc=" << deleted;

  /* --- open phase: creation + lck init (a fresh lck session per scenario
   * and repeat; the pgop baseline starts at the lck write-count preset of
   * lck_setup_locked() (src/lck.c)). */
  mdbx::env_managed::create_parameters create;
  create
      .set_geometry(mdbx::geometry(-1, static_cast<intptr_t>(geometry_now_bytes(psize)), geometry_upper_bytes,
                                   static_cast<intptr_t>(geometry_grow_bytes(psize)), 0, static_cast<intptr_t>(psize)))
      .set_file_mode_bits(0644);
  probe_reset_all(probes_ok);
  phase_counts &open_counts = out_phases[unsigned(phase_id::open)];
  {
    mdbx::env_managed env(dbname, create, make_operate(leg, mode), false);
    const pgop_snapshot opened = pgop_read(env.handle());
    fill_pgop(open_counts, pgop_snapshot{opened.wops, opened.msync, opened.fsync} /* the absolute after open */);
    read_events(open_counts);
    /* the determinism preamble of the budget's assumptions
     * (`@anchor:io-budget-workload`, the assumptions list): no autosync
     * threshold/period and no presync flush may fire inside the workload.
     * The fdsync routing knob MDBX_opt_writethrough_threshold stays at its
     * default - the configuration the doc budgets (see the control table's
     * preamble). */
    ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::sync_bytes, 0));
    ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::sync_period, 0));
    ASSERT_NO_THROW(env.set_extra_option(mdbx::env::extra_runtime_option::presync_threshold, uint64_t(0x7F000000)));
    log.line(std::string("  [") + mode_name(mode) + " #" + std::to_string(repeat) + " open]" +
             counts_line("", open_counts, pgop_snapshot{opened.wops, opened.msync, opened.fsync}));

    MDBX_stat stat;
    memset(&stat, 0, sizeof stat);
    ASSERT_EQ(MDBX_SUCCESS, mdbx_env_stat_ex(env.handle(), nullptr, &stat, sizeof stat));
    ASSERT_EQ(psize, stat.ms_psize) << "the geometry's page size pin did not hold";

    /* --- 50 small write transactions (workload R step 2) */
    probe_reset_all(probes_ok);
    const pgop_snapshot smalls_started = pgop_read(env.handle());
    char keybuf[32], valbuf[64];
    for (unsigned i = 0; i < small_commits; ++i) {
      /* the managed transaction: its destructor aborts on every failing
       * path between begin and commit (tests/AGENTS.md, the machinery
       * rule; MDBX_ENABLE_SUBPAGE-db tables make a leaked raw handle worse
       * than an abort) */
      mdbx::txn_managed txn = env.start_write();
      MDBX_dbi dbi = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
      MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "k%08u", i))};
      MDBX_val data = {valbuf, sizeof valbuf};
      memset(valbuf, static_cast<int>(i & 0xFF), sizeof valbuf);
      ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT));
      ASSERT_NO_FATAL_FAILURE(commit_one(txn));
    }
    phase_counts &smalls_counts = out_phases[unsigned(phase_id::smalls)];
    read_events(smalls_counts);
    fill_pgop(smalls_counts, pgop_delta_of(smalls_started, pgop_read(env.handle())));
    log.line(std::string("  [") + mode_name(mode) + " #" + std::to_string(repeat) + " smalls]" +
             counts_line("", smalls_counts,
                         pgop_snapshot{smalls_counts[event_id::pgop_wops], smalls_counts[event_id::pgop_msync],
                                       smalls_counts[event_id::pgop_fsync]}));

    /* --- one growing transaction (workload R step 3): enough entries to
     * push first_unallocated beyond geometry.now, whatever the page size */
    probe_reset_all(probes_ok);
    const pgop_snapshot grow_started = pgop_read(env.handle());
    const std::vector<char> big_value(psize - psize / 4, char(0x55));
    const unsigned grow_entries = unsigned(geometry_now_bytes(psize) / psize) + extra_grow_entries;
    {
      mdbx::txn_managed txn = env.start_write();
      MDBX_dbi dbi = 0;
      ASSERT_EQ(MDBX_SUCCESS, mdbx_dbi_open(txn.handle(), nullptr, MDBX_db_flags_t(0), &dbi));
      for (unsigned i = 0; i < grow_entries; ++i) {
        MDBX_val key = {keybuf, size_t(snprintf(keybuf, sizeof keybuf, "g%08u", i))};
        MDBX_val data = {const_cast<char *>(big_value.data()), big_value.size()};
        ASSERT_EQ(MDBX_SUCCESS, mdbx_put(txn.handle(), dbi, &key, &data, MDBX_UPSERT));
      }
      ASSERT_NO_FATAL_FAILURE(commit_one(txn));
    }
    phase_counts &grow_counts = out_phases[unsigned(phase_id::growing)];
    read_events(grow_counts);
    fill_pgop(grow_counts, pgop_delta_of(grow_started, pgop_read(env.handle())));
    log.line(std::string("  [") + mode_name(mode) + " #" + std::to_string(repeat) + " growing]" +
             counts_line("", grow_counts,
                         pgop_snapshot{grow_counts[event_id::pgop_wops], grow_counts[event_id::pgop_msync],
                                       grow_counts[event_id::pgop_fsync]}));

    /* --- one forced sync (workload R step 4) */
    probe_reset_all(probes_ok);
    const pgop_snapshot forced_started = pgop_read(env.handle());
    const int sync_rc = mdbx_env_sync_ex(env.handle(), true, false);
    EXPECT_TRUE(sync_rc == MDBX_SUCCESS || sync_rc == MDBX_RESULT_TRUE) << "forced sync rc=" << sync_rc;
    phase_counts &forced_counts = out_phases[unsigned(phase_id::forced)];
    read_events(forced_counts);
    fill_pgop(forced_counts, pgop_delta_of(forced_started, pgop_read(env.handle())));
    log.line(std::string("  [") + mode_name(mode) + " #" + std::to_string(repeat) + " forced]" +
             counts_line("", forced_counts,
                         pgop_snapshot{forced_counts[event_id::pgop_wops], forced_counts[event_id::pgop_msync],
                                       forced_counts[event_id::pgop_fsync]}));

    /* --- close by the last process (workload R step 5): the pgop channel
     * cannot observe past the close, the probe channel does. */
    probe_reset_all(probes_ok);
    ASSERT_NO_THROW(env.close());
    phase_counts &close_counts = out_phases[unsigned(phase_id::close)];
    read_events(close_counts);
    log.line(std::string("  [") + mode_name(mode) + " #" + std::to_string(repeat) + " close]" +
             counts_line("", close_counts, pgop_snapshot{0, 0, 0}));
  }
  perf.read_and_close(cycles, instructions);
}

/* The control-table checker: walks io_budget_rows against the measured
 * per-phase deltas of the checked run (repeat 0), printing expected/actual
 * per row into the record file and failing the TEST on a strict row's
 * mismatch. */
void check_budget_table(unit_log_file &log, leg_id leg, mode_id mode, const scenario_result &result,
                        const bool probes_channel, const bool pgop_channel, const size_t psize) {
  (void)psize /* the Apple fd-DURABLE fullfsync gate is the only user */;

  for (size_t i = 0; i < io_budget_rows_count; ++i) {
    const budget_row &row = io_budget_rows[i];
    if (row.leg != leg || row.mode != mode)
      continue;
    const bool row_is_pgop = event_is_pgop(row.event);
    if (row_is_pgop ? !pgop_channel : !probes_channel) {
      log.line(std::string("  [") + mode_name(mode) + " " + phase_name(row.phase) + " " + event_name(row.event) +
               "] SKIP: the " + (row_is_pgop ? "pgop" : "probe") + " channel is not active");
      continue;
    }
    unsigned expected = row.expected;
#if defined(__APPLE__)
    /* the fd-DURABLE write-through absorption is guaranteed only where no
     * small commit exceeds the writethrough threshold (2 entries): at the
     * darwin CI cells' 16 KiB pages a leaf holds the whole 50-entry run
     * (expected 0); at smaller pages the split-driven batches outgrow it
     * and the outliers pay step 1's IODQ -> F_FULLFSYNC (the Linux 4 KiB
     * run measured 2) - those page sizes downgrade the row to report-only
     * (the value there is measured, not pinned) */
    if (leg == leg_id::file_io && mode == mode_id::durable && row.phase == phase_id::smalls &&
        row.event == event_id::fullfsync && psize < 16384) {
      log.line(std::string("  [") + mode_name(mode) + " " + phase_name(row.phase) + " " + event_name(row.event) +
               "] report-only on this page size (" + std::to_string(psize) +
               " B): the threshold-outlier count is measured, not pinned");
      continue;
    }
#endif /* __APPLE__ */
    const unsigned actual = result.counts[0][unsigned(row.phase)][row.event];
    log.line(std::string("  [") + mode_name(mode) + " " + phase_name(row.phase) + " " + event_name(row.event) +
             "] expected=" + std::to_string(expected) + " actual=" + std::to_string(actual) +
             (row.strict ? " [strict]" : " [report]"));
    if (row.strict) {
      EXPECT_EQ(row.expected, actual) << leg_name(leg) << "/" << mode_name(mode) << " " << phase_name(row.phase) << " "
                                      << event_name(row.event);
    }
  }
}

void report_costs(unit_log_file &log, const scenario_result &result, unsigned long long cycles,
                  unsigned long long instructions) {
  auto line4 = [&](const char *what, const mdbx_tst::samples &s) {
    /* MDBX_commit_latency's fields tick in 1/65536 s - convert to the
     * microseconds the label names (the units rule: a unit belongs to the
     * name) */
    auto to_us = [](double ticks) { return ticks * 1000000.0 / 65536.0; };
    char buf[192];
    snprintf(buf, sizeof buf, "    %-6s n=%zu avg=%.1f rms=%.1f min=%llu max=%llu", what, s.count(), to_us(s.avg()),
             to_us(s.rms()), (unsigned long long)to_us(double(s.min())), (unsigned long long)to_us(double(s.max())));
    log.line(buf);
  };
  log.line(std::string("  cost table [") + mode_name(result.mode) + "]: commit latency (us)");
  line4("write", result.latency_write);
  line4("sync", result.latency_sync);
  line4("whole", result.latency_whole);
#if defined(__linux__) && defined(IO_BUDGET_HAVE_PERF_EVENT_H)
  char buf[128];
  if (cycles || instructions)
    snprintf(buf, sizeof buf, "    perf   cycles=%llu instructions=%llu", cycles, instructions);
  else
    snprintf(buf, sizeof buf, "    perf   n/a (the kernel refused the hardware counters)");
  log.line(buf);
#else
  (void)cycles;
  (void)instructions;
#endif
}

/* One full scenario: workload_repeats runs of workload R, the repeat
 * equality rule, the control table, the channels' reports, and the one
 * stdout summary line. */
device_sample sample_device_channel(const char *dbname);
void report_device_channel(unit_log_file &log, leg_id leg, mode_id mode, const device_sample &before,
                           const device_sample &after);

/* The positive build-option detection of the meta-alias-skip.h++ pattern:
 * the FULL option token as src/global.c emits it into mdbx_build.options
 * (" PGOP_STAT=1" / " PGOP_STAT=0" - deliberate, no prefix form). An
 * unknown (NULL) options string means "not configured" - the honest
 * default, since mdbx.h documents the build-info strings as possibly
 * NULL. Since the lck preset follows the option (lck_setup_locked()
 * (src/lck.c) presets wops from MDBX_ENABLE_PGOP_STAT), a PGOP=0
 * build's counters are structurally
 * inert - movement-vs-nothing still cannot prove liveness. */
bool pgop_stat_configured() { return mdbx_build.options && std::strstr(mdbx_build.options, " PGOP_STAT=1") != nullptr; }

/* The sync_file_range() push leg's presence, detected POSITIVELY from the
 * loaded library's build options (the token
 * src/global.c emits into mdbx_build.options, the PGOP_STAT precedent):
 * the NOMETASYNC rows are derived for the push shape, and the libc gate
 * (bionic lacks the declaration even with _GNU_SOURCE) compiles the push
 * out on the other Linux libcs - there the rows' premises do not hold and
 * the scenario is skipped with the reason (coverage honesty). */
bool push_leg_build() { return mdbx_build.options && std::strstr(mdbx_build.options, " SYNC_FILE_RANGE=1") != nullptr; }

#if defined(__APPLE__)
/* The non-default Apple build (MDBX_APPLE_SPEED_INSTEADOF_DURABILITY opts
 * into speed) compiles the IODQ branch of osal_fsync() out - the Apple
 * strict rows would fail there; detected by the FULL option token as
 * src/global.c emits it. */
bool apple_speed_build() {
  return mdbx_build.options && std::strstr(mdbx_build.options, "APPLE_SPEED_INSTEADOF_DURABILITY=1") != nullptr;
}
#endif /* __APPLE__ */

void run_scenario(unit_log_file &log, leg_id leg, mode_id mode, bool probes_active, bool pgop_configured) {
  scenario_result result{};
  result.leg = leg;
  result.mode = mode;
  result.probes_channel_ok = probes_active;
  const size_t psize = mdbx_default_pagesize() /* pure: the same value run_workload_once derives */;
  /* the pgop channel gate is the build option alone (the positive
   * PGOP_STAT=1 detection): a configured-but-silent channel FAILS the
   * strict rows with actual=0 - that is correct behavior, the rows assert
   * the deltas and a silent channel on a configured build is the bug the
   * rows exist to catch */

  const bool costs_enabled = []() {
    const char *knob = getenv("MDBX_IOBUDGET_COSTS");
    return !(knob && strcmp(knob, "0") == 0);
  }();

  const device_sample device_before = sample_device_channel(scenario_filename(leg, mode).c_str());
  unsigned long long cycles = 0, instructions = 0;
  for (unsigned repeat = 0; repeat < workload_repeats; ++repeat) {
    unsigned long long repeat_cycles = 0, repeat_instructions = 0;
    ASSERT_NO_FATAL_FAILURE(run_workload_once(log, leg, mode, repeat + 1, result.counts[repeat], psize,
                                              result.probes_channel_ok, result.latency_sync, result.latency_write,
                                              result.latency_whole, costs_enabled, repeat_cycles, repeat_instructions));
    cycles += repeat_cycles;
    instructions += repeat_instructions;
    if (costs_enabled && repeat == 0) {
      report_costs(log, result, cycles, instructions);
    }
    /* The recipe's repeat rule: the sync-class counts are deterministic by
     * construction - a mismatch is a regression or an unaccounted flush
     * path (`@anchor:io-budget-recipe`, the repeat rule). The pgop columns
     * ride along (they mirror the same calls). */
    for (unsigned p = 0; p <= unsigned(phase_id::close); ++p) {
      for (unsigned e = 0; e < unsigned(event_id::channels_end); ++e) {
        const event_id id = event_id(e);
        if (repeat > 0) {
          EXPECT_EQ(result.counts[0][p][id], result.counts[repeat][p][id])
              << mode_name(mode) << " repeat " << repeat + 1 << " " << phase_name(phase_id(p)) << " " << event_name(id)
              << " differs";
        }
      }
    }
  }

  const bool probes_channel = probes_active && result.probes_channel_ok;
  check_budget_table(log, leg, mode, result, probes_channel, pgop_configured, psize);
  const device_sample device_after = sample_device_channel(scenario_filename(leg, mode).c_str());
  report_device_channel(log, leg, mode, device_before, device_after);
  if (!probes_channel)
    log.line(std::string("  [") + mode_name(mode) +
             "] probe channel skipped: the MDBX_PROBES build/activation is absent");
  if (!pgop_configured)
    log.line(std::string("  [") + mode_name(mode) +
             "] pgop channel skipped: PGOP_STAT=0 in the loaded library's build options");

  /* the totals over the whole scenario (all phases of the checked run) */
  phase_counts total{};
  for (unsigned p = 0; p <= unsigned(phase_id::close); ++p)
    for (unsigned e = 0; e < unsigned(event_id::channels_end); ++e)
      total[event_id(e)] += result.counts[0][p][event_id(e)];

  /* one summary line per scenario - stdout carries nothing else */
  printf("[io-budget] %s/%s: fdatasync=%u fsync=%u ms_sync=%u ms_async=%u msync_size_fsync=%u fsetsize=%u "
         "pwrite=%u pwritev=%u%s%s\n",
         leg_name(leg), mode_name(mode), total[event_id::fdatasync], total[event_id::fsync], total[event_id::ms_sync],
         total[event_id::ms_async], total[event_id::msync_size_fsync], total[event_id::fsetsize],
         total[event_id::pwrite], total[event_id::pwritev], probes_channel ? "" : " (probes-skip)",
         pgop_configured ? "" : " (pgop-skip)");
  fflush(stdout);
}

#if defined(__linux__)
device_sample sample_device_channel(const char *dbname) {
  device_sample sample;
  sample.dev = backing_device_name(dbname);
  sample.fstype = filesystem_type_of(dbname);
  if (!sample.dev.empty())
    sample.stats = read_diskstats(sample.dev.c_str());
  return sample;
}
#else
/* The non-Linux stub: the device channel is honestly n/a. The sample
 * structs are platform-neutral (above); the sampler answers empty samples
 * so the unconditional declarations and the run_scenario() calls compile
 * - the header promises the channels degrade, never fail to compile - and
 * report_device_channel()'s #else branch names it. */
device_sample sample_device_channel(const char * /*dbname*/) {
  return device_sample{} /* every member default: n/a with no device */;
}
#endif /* __linux__ */

/* The device-channel report of one scenario: the before/after snapshot
 * pair around the scenario's window, the deltas, and the opt-in flush
 * inequality (`@anchor:io-budget-media`: 1 <= flush commands per
 * storage-sync window - the opt-in knob keeps the assertion off the CI's
 * noisy shared machines). */
void report_device_channel(unit_log_file &log, leg_id leg, mode_id mode, const device_sample &before,
                           const device_sample &after) {
#if defined(__linux__)
  const diskstats_sample &s0 = before.stats;
  const diskstats_sample &s1 = after.stats;
  char buf[360];
  if (s0.valid && s1.valid) {
    snprintf(buf, sizeof buf,
             "  [device %s/%s] backing=%s fs=%s flush_delta=%llu flush_ms_delta=%llu writes_delta=%llu", leg_name(leg),
             mode_name(mode), before.dev.c_str(), before.fstype.empty() ? "n/a" : before.fstype.c_str(),
             s1.flush_reqs - s0.flush_reqs, s1.flush_ms - s0.flush_ms, s1.write_ios - s0.write_ios);
  } else {
    snprintf(buf, sizeof buf, "  [device %s/%s] backing=%s fs=%s diskstats n/a (%s)", leg_name(leg), mode_name(mode),
             before.dev.c_str(), before.fstype.empty() ? "n/a" : before.fstype.c_str(),
             s0.reason[0] ? s0.reason : (s1.reason[0] ? s1.reason : "no device"));
  }
  log.line(buf);
  const char *assert_knob = getenv("MDBX_IOBUDGET_DEVICE_ASSERT");
  if (assert_knob && strcmp(assert_knob, "1") == 0 && s0.valid && s1.valid && !before.dev.empty() &&
      mode == mode_id::durable) {
    EXPECT_GE(s1.flush_reqs - s0.flush_reqs, 1ULL) << "a durable scenario issued no device flush on " << before.dev;
  }
#else
  /* the n/a path has no device samples to report - the parameters exist
   * for call-site uniformity with the Linux report */
  (void)before;
  (void)after;
  log.line(std::string("  [device ") + leg_name(leg) + "/" + mode_name(mode) +
           "] diskstats n/a (the device channel is Linux-only)");
#endif /* __linux__ */
}

} // namespace

/* Each TEST carries its leg's four scenarios; the guards list every file the
 * scenarios create (tests/AGENTS.md, "Test hygiene & cleanup"). The two
 * tests share no state: every scenario opens a fresh environment with a
 * unique filename, every phase resets the counters it reads, so the suite
 * is order-independent (tests/AGENTS.md, "Determinism, ordering and signal robustness"). */
TEST(io_budget, writemap_leg) {
#if defined(__linux__) || defined(__APPLE__)
#if defined(__APPLE__)
  if (apple_speed_build())
    GTEST_SKIP() << "MDBX_APPLE_SPEED_INSTEADOF_DURABILITY opts into "
                    "speed: the IODQ branch of osal_fsync() is compiled out "
                    "and the Apple strict rows do not hold (the default "
                    "durability build is covered by the macos cells)";
#endif
  const env_files_guard guard({"io-budget-writemap-durable.mdbx", "io-budget-writemap-nometasync.mdbx",
                               "io-budget-writemap-safe-nosync.mdbx", "io-budget-writemap-utterly-nosync.mdbx"});
  if (mdbx_tst_config_avoid_msync() != 0)
    GTEST_SKIP() << "MDBX_AVOID_MSYNC=1 reroutes the mapped transport "
                    "through explicit writes (dxb_sync_locked() takes the fd "
                    "leg), so the WRITEMAP rows of the strict table do not "
                    "hold; the mapped transport is covered by the default "
                    "(AVOID_MSYNC=0) cells - the same accessor "
                    "writemap-nosync-flush-gh0065 branches on";
  unit_log_file log;
  const bool probes_active = mdbx_tst_probes_active() != 0;
  const bool pgop_configured = pgop_stat_configured();
#if defined(__linux__)
  const bool push_leg = push_leg_build();
#else
  const bool push_leg = true; /* the Apple NOMETASYNC rows are the blocking-sync shape */
#endif /* __linux__ */
  for (const mode_id mode : {mode_id::durable, mode_id::nometasync, mode_id::safe_nosync, mode_id::utterly_nosync}) {
    if (mode == mode_id::nometasync && !push_leg) {
      log.line("  [nometasync] SKIP: the sync_file_range() push is compiled out "
               "(the libc gate - bionic lacks the declaration even with "
               "_GNU_SOURCE) - the NOMETASYNC rows are derived for the push "
               "shape, the coverage hole is named here");
      continue;
    }
    ASSERT_NO_FATAL_FAILURE(run_scenario(log, leg_id::writemap, mode, probes_active, pgop_configured));
    ASSERT_TRUE(log.operator bool()) << "the unit's record file failed";
  }
  if (probes_active) {
    char reply[16384];
    if (mdbx_tst_probe_ctl(kProbeQueryPattern, reply, sizeof reply) == 0)
      log.line(std::string("final probe state:\n") + reply);
  }
  log.close();
  ASSERT_TRUE(log.operator bool()) << "the unit's record was lost at close";
#else
  GTEST_SKIP() << "the WRITEMAP budget rows are derived for the "
                  "Linux/Android and Apple platforms; the Windows leg is "
                  "io-budget.windows_leg";
#endif
}

TEST(io_budget, file_io_leg) {
#if defined(__linux__) || defined(__APPLE__)
#if defined(__APPLE__)
  if (apple_speed_build())
    GTEST_SKIP() << "MDBX_APPLE_SPEED_INSTEADOF_DURABILITY opts into "
                    "speed: the IODQ branch of osal_fsync() is compiled out "
                    "and the Apple strict rows do not hold (the default "
                    "durability build is covered by the macos cells)";
#endif
  const env_files_guard guard({"io-budget-file-io-durable.mdbx", "io-budget-file-io-nometasync.mdbx",
                               "io-budget-file-io-safe-nosync.mdbx", "io-budget-file-io-utterly-nosync.mdbx"});
  unit_log_file log;
  const bool probes_active = mdbx_tst_probes_active() != 0;
  const bool pgop_configured = pgop_stat_configured();
#if defined(__linux__)
  const bool push_leg = push_leg_build();
#else
  const bool push_leg = true; /* the Apple NOMETASYNC rows are the blocking-sync shape */
#endif /* __linux__ */
  for (const mode_id mode : {mode_id::durable, mode_id::nometasync, mode_id::safe_nosync, mode_id::utterly_nosync}) {
    if (mode == mode_id::nometasync && !push_leg) {
      log.line("  [nometasync] SKIP: the sync_file_range() push is compiled out "
               "(the libc gate - bionic lacks the declaration even with "
               "_GNU_SOURCE) - the NOMETASYNC rows are derived for the push "
               "shape, the coverage hole is named here");
      continue;
    }
    ASSERT_NO_FATAL_FAILURE(run_scenario(log, leg_id::file_io, mode, probes_active, pgop_configured));
    ASSERT_TRUE(log.operator bool()) << "the unit's record file failed";
  }
  log.close();
  ASSERT_TRUE(log.operator bool()) << "the unit's record was lost at close";
#else
  GTEST_SKIP() << "the POSIX fd budget rows are derived for the "
                  "Linux/Android and Apple platforms; the Windows leg is "
                  "io-budget.windows_leg";
#endif
}

/* The Windows leg (registered on WIN32): the strict rows of the Windows
 * table - the write-through iopath for DURABLE, lazy_fd for the other
 * modes (the iopath gate of env_open() (src/env.c)), the classifier
 * grade probes + pgop channels. The strace/diskstats/perf channels are
 * absent on Windows - the unit's Linux-only sections degrade at compile
 * time, the honest n/a. The write_volume (pgop-wops) rows are
 * report-only; the rest assert. EXCLUSIVE-fastpath: stage 3. */
#if defined(_WIN32)
TEST(io_budget, windows_leg) {
  const env_files_guard guard({"io-budget-file-io-durable.mdbx", "io-budget-file-io-nometasync.mdbx",
                               "io-budget-file-io-safe-nosync.mdbx", "io-budget-file-io-utterly-nosync.mdbx"});
  unit_log_file log;
  const bool probes_active = mdbx_tst_probes_active() != 0;
  const bool pgop_configured = pgop_stat_configured();
  for (const mode_id mode : {mode_id::durable, mode_id::nometasync, mode_id::safe_nosync, mode_id::utterly_nosync}) {
    ASSERT_NO_FATAL_FAILURE(run_scenario(log, leg_id::file_io, mode, probes_active, pgop_configured));
    ASSERT_TRUE(log.operator bool()) << "the unit's record file failed";
  }
  if (probes_active) {
    char reply[16384];
    if (mdbx_tst_probe_ctl(kProbeQueryPattern, reply, sizeof reply) == 0)
      log.line(std::string("final probe state:\n") + reply);
  }
  log.close();
  ASSERT_TRUE(log.operator bool()) << "the unit's record was lost at close";
}
#else
TEST(io_budget, windows_leg) {
  GTEST_SKIP() << "the Windows budget rows are derived for the WIN32 "
                  "platform (the write-through iopath + the classifier "
                  "grade probes); this is not a Windows build";
}
#endif /* _WIN32 */
