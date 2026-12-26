# I/O dispatch: the `osal_io_t` table and the flush-policy option

> Engineering design record of the I/O dispatch rework — a dispatch table
> (`osal_io_t`) between the engine's data path and the OS abstraction layer —
> and of the flush-policy option, a runtime switch with five positions and an
> `auto` resolution driven by storage/power probes. This is the approved
> direction of the owner (December 2026), tracked in
> [issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015);
> it absorbs the pending "flush policy transfer" plan. The design is **not
> merged code**: the rework lands as a new pull request from `master`, and
> until then the engine behaves exactly as
> [io-durability.md](io-durability.md) describes. Storage and power sources
> below were opened during the capability research that accompanies this
> design (2026-12-21) and while writing this document — the split is stated
> in [Sources](#sources); what could not be confirmed is collected in
> [Known gaps](#known-gaps) instead of being stated as fact.
> The owner's rationale for the flush policy is his engineering judgment,
> marked as such where it appears — never as sourced fact.

<!-- @anchor: io-dispatch-overview -->
## Overview

Today the engine's data path reaches through the OS abstraction layer into
the platform kitchen: the commit sites assemble mode bits
(`enum osal_syncmode_bits`, see the flush-model section of
[io-durability.md](io-durability.md)), choose raw descriptors
(`lazy_fd`, `dsync_fd`, `overlapped_fd`) themselves, and the OS layer answers
each request with per-call capability checks and per-call fail-and-retry
logic. The incident of
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015) — a
`MDBX_NOMETASYNC` commit on Windows signing a steady meta while its data
pages sit in the device's volatile write cache — is the visible symptom: the
mode-bit vocabulary mixes write ordering with durability, and some call sites
cannot express what they actually need.

The dispatch rework separates the two halves:

- **The engine keeps the semantics.** Its commit shape is fixed in terms of
  semantic I/O moments (write the pages, order before the meta, write the
  meta, make the commit durable —
  [the commit shape](#the-fixed-commit-shape)). It neither knows
  which primitive serves a moment on this platform nor checks any capability
  per call.
- **osal owns the mechanisms.** One dispatch table of function pointers,
  `osal_io_t`, held as an `MDBX_env` field and filled by osal, maps every
  semantic moment to a platform implementation. Selection, capability
  latching and re-selection on evidence are osal's business
  ([selection and re-selection](#selection-and-re-selection)).

Two further goals shape the design. First, **ship promptly**: the upcoming
release carries the simplest useful form, and the probing of storage and
power grows in stages behind it
([the staged plan](#the-staged-plan)). Second, the rework is
a step toward the dispatch-by-indirect-calls concept of the roadmap — the
PIMPL-like stage where whole subsystems become replaceable through internal
interfaces ([roadmap.md](roadmap.md)); the cursor side of that movement is
already in the tree and serves as the in-house precedent
([the tree-search precedent](#selection-and-re-selection)).

Related work this design grows from: the Windows flush-incident analysis of
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015), the
dispatch-table direction for the Windows flush path of
[issue 1004](https://github.com/Mithril-mine/libmdbx-devel/issues/1004)
(the per-volume capability latch seed), and the granular Windows flush of
[issue 847](https://github.com/Mithril-mine/libmdbx-devel/issues/847) whose
lessons the mode vocabulary carries.

<!-- @anchor: io-dispatch-mechanism -->
## The dispatch

<!-- @anchor: io-dispatch-mechanism-table -->
### The `osal_io_t` table

`osal_io_t` is a struct of function pointers — one entry per semantic I/O
moment of the data path — held as a field of `MDBX_env`. osal fills it
(`osal_io_configure()`, below); the engine only reads it. The approved
sketch (the implementation pull request owns the final signatures; the names
and the field decision are the owner's):

```c
/* osal_io_t — filled by osal (osal_io_configure), the engine only reads it.
 * Field of MDBX_env. */
typedef struct osal_io {
  /* semantic points of the data path; signatures: env + narrow parameters */
  int (*write_pages)(MDBX_env *env, iov_ctx_t *ctx);      /* batch of data pages */
  int (*write_meta)(MDBX_env *env, const void *buf, uint64_t offset);
  int (*flush_after_data)(MDBX_env *env);                 /* order point before the meta */
  int (*flush_after_meta)(MDBX_env *env);                 /* commit durability (+periodic full) */
  int (*kick)(MDBX_env *env, size_t length_pages);        /* presync/spill/resize */
  int (*flush_whole)(MDBX_env *env);                      /* close, copy, forced sync */
  int (*set_size)(MDBX_env *env, uint64_t bytes);         /* growth/truncation */
  int (*msync_range)(MDBX_env *env, size_t length);       /* the WRITEMAP leg */
  /* reserve slots (the clc_t precedent): per-write durability, io_uring, policy */
  void *reserve[2];
  /* osal state: capabilities latched by configure; the flush policy */
  struct {
    bool granular_flush, pw2_dsync, ram_like;
    /* flush policy: definitely-no/probably-no/auto/probably-yes/definitely-yes */
    uint8_t flush_policy;
  } caps;
} osal_io_t;
```

Decisions the sketch carries:

- **The field is named `osal_io`** (the owner's decision of December 2026;
  the earlier `osal_ops` name was set aside as too large a step for one
  release).
- **Implementations take `env`, and use it minimally.** The pointer gives an
  implementation the full picture of modes and statistics, but the hot-path
  discipline holds: a call site passes narrow parameters, and an
  implementation must not grow extra interrelations or leak abstractions
  through the `env` argument (the owner's decision).
- **The reserve slots are a precedent, not speculation.** `clc_t` in
  `src/internals.h` — the cursor's comparator/limit structure — already
  carries `reserve_node_add`/`reserve_node_del` fields for exactly this
  purpose: fields the current code does not dereference yet, so a future
  capability slots in without changing the layout.
- **The flush-mode enum dissolves into the points.** The `enum
  osal_flushmode` vocabulary of the draft rework (see
  [Interrelations](#interrelations)) remains only as the
  internal dictionary of raw osal primitives (`osal_fsync()` and friends);
  it disappears from the engine's interface — the dispatch point encodes the
  grade.

<!-- @anchor: io-dispatch-mechanism-commit-shape -->
### The fixed commit shape

The engine's commit is fixed as

```
write_pages → flush_after_data → write_meta → flush_after_meta
```

and this shape no longer depends on the platform, the mode or the
capabilities: the *implementation* is what makes an individual point do
nothing. On the `pwritev2(RWF_DSYNC)` leg of Linux, for example, the data
write itself carries the durability — `RWF_DSYNC` is documented as a "per-write
equivalent of the `O_DSYNC` `open(2)` flag"
([pwritev(2)](https://man7.org/linux/man-pages/man2/pwritev.2.html)) — so
`flush_after_data` is a no-op there: both the ordering and the durability are
achieved by the write call. A kernel or filesystem that refuses the flag
answers `EOPNOTSUPP` ("An unknown flag is specified in flags", same man
page; the flags themselves exist since Linux 4.7, the two-vector calls since
Linux 4.6 with glibc 2.26), and that evidence triggers the conservative
fallback ([selection and re-selection](#selection-and-re-selection)).
The reserve slots above are where per-write durability grades and io_uring
backends land later, without reshaping the engine.

The same per-write direction exists further out: the same man page documents
`RWF_ATOMIC` (since Linux 6.11) as torn-write protection for `O_DIRECT`
block-based filesystems — a future per-write durability primitive, noted
here only as the reason the reserve slots exist, not as a plan.

<!-- @anchor: io-dispatch-mechanism-configure -->
### Selection and re-selection

`osal_io_configure(env, reason)` fills and re-fills the table. It runs:

1. at **open** — after the descriptors are provisioned and the filesystem
   checks are done ([the open-mode boundary](#the-open-mode-boundary));
2. on a **flush-option change** — the policy option forces re-selection of
   the implementations ([the flush policy](#the-flush-policy-option));
3. as **fallback on evidence** — an implementation that meets
   `EOPNOTSUPP`/`ENOSYS`/`EINVAL` on its first attempt hands the evidence to
   configure, which re-selects.

The conservative-until-evidence rule governs every selection: initialization
checks may be incomplete (a file is absent, a condition is not reproducible
— the owner's decision that partial checks are acceptable), so until
evidence says otherwise an implementation behaves exactly as the code behaves
today. "Unknown" never changes behaviour; it only postpones it. The probing
that feeds the policy must not block the open, must not require privileges
and must not spam the log — the requirement every stage of the probe plan
carries ([the staged plan](#the-staged-plan)).

The in-house precedent is the branch-search dispatch of the b-tree cursor:
`tree_search_branch_configure()` in `src/tree-search.c` identifies the
comparator pair and latches the chosen implementation
(`cursor_to_search_branch()`) into `mc->clc->k.search_branch`; the hot path
then calls the remembered pointer with no identification work per key. The
debug knobs around it are the pattern for the I/O dispatcher as well:
`MDBX_DEBUG_SEARCH_DISPATCHING` turns a NOTICE on every selection, and the
`MDBX_DEBUG_SEARCH_BRANCHLESS` differential run — both implementations
executed with a panic on divergence — transfers to the selection level as a
debug build comparing the dispatch's choice against the legacy mode-bit
logic. A divergence there warns or panics but never executes the I/O twice:
double execution has side effects, unlike a pure search.

<!-- @anchor: io-dispatch-mechanism-cost -->
### Cost, instrumentation, testing

- **Predicted cost per commit: about 4–6 indirect calls** (a page batch is
  one call; the inner loop stays direct inside the implementation). What
  disappears: the switches over mode bits at the call sites, the per-call
  capability branches, and the per-call fail-and-retry paths — the
  ReFS-and-non-NTFS extra system call of
  [issue 1004](https://github.com/Mithril-mine/libmdbx-devel/issues/1004)
  becomes a per-volume latched capability decided once at configure time.
  This is a design estimate, not a measurement; per
  [AGENTS.md](../../AGENTS.md) the implementing change states its hot-path
  cost in its commit.
- **The probe-bus sites survive.** The `flush_mode` wrapper probe and the
  fault-injection sites move into the implementations; the `gh0847`/`gh1015`
  regression oracles (`tests/ut/issues/ntflush-granularity-gh0847.c++`,
  `tests/ut/issues/issue_gh1015.c++`) keep pinning the flush traffic per
  commit. The raw osal layer and its testing-API hooks do not change.
- **A testing hook forces a leg.** The testing API gains the ability to
  force an implementation or disable a latched capability — the legs a CI
  host does not have (no `pwritev2` refusal, no ReFS rejection) become
  testable by injection instead of by hardware.

<!-- @anchor: io-dispatch-open-modes -->
## The open-mode boundary

<!-- @anchor: io-dispatch-open-modes-classes -->
### Three classes of the boundary

The dispatch of *requests* (the section above) is half of the rework; the
other half is the dispatch of *open modes* — who decides which file handles
exist and with which caching behaviour. The boundary has three classes:

1. **osal-owned handle provisioning.** Which handles the environment opens,
   with which purpose (`enum osal_openfile_purpose` of `src/osal/osal.h`:
   the data-file purposes `MDBX_OPEN_DXB_READ`, `MDBX_OPEN_DXB_LAZY`,
   `MDBX_OPEN_DXB_DSYNC`, and the Windows-only `MDBX_OPEN_DXB_OVERLAPPED`
   and `MDBX_OPEN_DXB_OVERLAPPED_DIRECT`), whether the io-ring gets a direct
   descriptor, and the write-through (`dsync`) logic — these decisions move
   into osal. Today they live in the engine: the `durable_iopath` block of
   `src/env.c` computes `ior_direct`, opens the overlapped and the
   write-through handles, and `src/api-env.c` resets the fields when the
   path is not taken. After the rework the engine asks osal for a provisioned
   I/O environment and reads back what it got.
2. **The shared accessor for the data-lock handle.** The Windows byte-range
   lock protocol takes its locks on a *data* handle, chosen today inside the
   lock code as `env->ioring.overlapped_fd ? env->ioring.overlapped_fd :
   env->lazy_fd` (`src/lck-windows.c`: three `fd4data` bindings plus two
   inline `funlock()` call sites — five raw sites in total). The rework gives both
   sides one accessor — `data_lock_handle` in the design's naming — so the
   lock protocol no longer reaches into osal-owned fields, and osal may
   change which handle serves the locks without touching the protocol.
3. **What the engine keeps.** `lazy_fd` remains the primary handle identity
   of the environment (`src/internals.h`, `#define lazy_fd dxb_mmap.fd`);
   the mapped access and the meta-write alias machinery
   (`MDBX_META_RW_ALIAS`) stay engine-side; and the cross-process lock
   protocol — the lock-file format constants (`MDBX_LOCK_VERSION`,
   `MDBX_LOCK_MAGIC` in `src/layout-lck.h`) and the protocol structures of
   `src/lck.h` — is a contract, not osal kitchen. Nothing in this class
   moves.

<!-- @anchor: io-dispatch-open-modes-criterion -->
### The mechanical criterion

The boundary is checkable mechanically: the occurrences of the raw
descriptor fields `fd4meta`, `dsync_fd` and `overlapped_fd` outside
`src/osal` must shrink to the `data_lock_handle` accessor and to the handle
lifecycle (provision, configure, close). Today the grep across `src/`
matches twelve files outside `src/osal` — `src/api-env.c`, `src/dxb.c`,
`src/env.c`, `src/internals.h`, `src/lck.h`, `src/lck-posix.c`,
`src/lck-windows.c`, `src/meta.c`, `src/meta.h`, `src/options.h`,
`src/spill.c`, `src/txn-basal.c` (counted on this tree, December 2026). The
implementation pull request states the after-number; the shrinkage is part
of its acceptance, so the boundary cannot erode silently.

<!-- @anchor: io-dispatch-open-modes-shutdown -->
### Shutdown tolerates a failed open

The handle lifecycle that moves into osal keeps one hard rule learned from
[issue 317](https://github.com/Mithril-mine/libmdbx-devel/issues/317): a
failed `mdbx_env_open()` still runs the shutdown path, and that path must
tolerate any *prefix* of the provisioning sequence — a subset of handles
opened, the lock file taken and the data file not, the io-ring created
without descriptors. The defects of that issue lived exactly at this
boundary: an open that failed partway left the process holding the lock file
under the global thread-registration lock, so a second thread's open
deadlocked against the first one's `env_close()`. Provisioning that is
interrupted at any point must leave nothing behind that shutdown cannot
retract.

<!-- @anchor: io-dispatch-flush-policy -->
## The flush-policy option

<!-- @anchor: io-dispatch-flush-policy-positions -->
### The five positions

A runtime option with five positions governs whether the engine asks the
storage device for flushes at all (the owner's direction, the comment of
2026-12-20 in
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015)):
`definitely-no`, `probably-no`, `auto`, `probably-yes`, `definitely-yes`.

- `definitely-no` / `definitely-yes` are honoured verbatim and
  unconditionally (the owner's decision): `definitely-yes` forces the flush
  usage of the corresponding durable modes — no flush is elided, not even a
  provably no-op one; `definitely-no` suppresses the flush usage outright.
  Their purpose is the user's explicit decision — a need of testing, or a
  workaround for a defect in the `auto` support code — not an intent the
  engine may refine; the probes are ignored.
- `probably-no` / `probably-yes` are engine-tilted positions: they change
  how the engine argues for or against flushing and where it leans — which
  flushes are kept under pressure and which are dropped first. Their exact
  behaviour is the implementing pull request's business.
- `auto` is the detecting position: the engine determines the storage and
  power characteristics itself
  ([the resolution](#the-auto-resolution)). Unknown capability
  means today's behaviour — flush per the durability mode.

**Status of the rationale.** The motivation below is the *engineering
judgment of the owner*, corroborated in part by the storage-trace
measurements in the issue (the reporter's comments of 2026-12-19 and the
issue body's flush-cost tables: on the measured Windows host about 500 of
the ~560 µs a `FlushFileBuffers()` costs is the storage flush). It is not
confirmed by a primary source — the owner states the industry context from
memory and names no sources ("I can't remember the original sources
anymore"); his comment lists it under the gaps
([Known gaps](#known-gaps)):

- durability support on consumer-grade equipment is poor (expensive, slow,
  unreliable — two of the three suffice), and manufacturers of laptop-class
  SSD/NVMe promote treating a power failure as an extremely unlikely event;
- flush operations are becoming hidden and very slow — exceptional
  operations rather than regular ones — so per-commit flushing pays a
  growing penalty in latency and in flash wear, and frequent flushing may
  reduce the device's own reliability;
- write-ordering barriers at the file level are de facto unsupported: at the
  device level zone semantics did not spread, and inside the OS filesystem
  the heterogeneous activity makes efficient barriers unavailable — raw
  partitions or io_uring are the suggested escape;
- the consequence the option encodes: whether to flush is a property of the
  concrete host — its storage class and its power source — not a static
  property of a durability mode.

<!-- @anchor: io-dispatch-flush-policy-auto -->
### The `auto` resolution

In `auto` the engine decides from a capability snapshot of the storage
target and the power source. The probes produce a small snapshot per target
— volatile write cache present / flush effective (each a trit: yes, no,
unknown), media class (rotational, RAM-backed), transport (native NVMe,
SATA, SCSI, USB, virtual, unknown), power (AC, battery, UPS, unknown) — and
the dispatch re-selection is a pure function `select(policy, snapshot)` over
it: synchronous, a table lookup, with in-flight work completing under the
previously selected dispatch. Snapshots are cached per target identity and
re-probing bumps a generation counter.

The resolution order (first match wins):

1. **RAM-backed target** — tmpfs/ramfs on Linux (`fstatfs()` magic
   [statfs(2)](https://man7.org/linux/man-pages/man2/statfs.2.html),
   `TMPFS_MAGIC`/`RAMFS_MAGIC` of the kernel's
   [magic.h](https://raw.githubusercontent.com/torvalds/linux/master/include/uapi/linux/magic.h)),
   a `DRIVE_RAMDISK` volume on Windows, where the RAM-disk driver reports it
   ([GetDriveTypeW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getdrivetypew)),
   a `tmpfs` or memory-backed `md` disk on FreeBSD
   ([statfs(2)](https://man.freebsd.org/cgi/man.cgi?query=statfs&sektion=2),
   [mdconfig(8)](https://man.freebsd.org/cgi/man.cgi?query=mdconfig&manpath=FreeBSD+15.2-RELEASE))
   → `definitely-no`. A flush cannot persist anything the RAM does not
   already hold; skipping it is a cost-only optimisation.
2. **Flush is provably a no-op on the device** — an NVMe controller without
   a volatile write cache (`VWC.Present = 0`: "Flush commands complete
   successfully and have no effect",
   [NVME_IDENTIFY_CONTROLLER_DATA](https://learn.microsoft.com/en-us/windows/win32/api/nvme/ns-nvme-nvme_identify_controller_data);
   the kernel propagates the answer into the queue attributes
   [nvme core.c](https://raw.githubusercontent.com/torvalds/linux/master/drivers/nvme/host/core.c)),
   a write-through cache state on Linux
   ([blk-sysfs.c](https://raw.githubusercontent.com/torvalds/linux/master/block/blk-sysfs.c)),
   `FlushCacheSupported = FALSE` on Windows
   ([STORAGE_WRITE_CACHE_PROPERTY](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntddstor/ns-ntddstor-_storage_write_cache_property))
   → `definitely-no`. The data is at persistent media once the write
   completes; this is the one standard, spec-defined signal of the kind.
3. **On battery power** — `Discharging` in
   [`/sys/class/power_supply`](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/ABI/testing/sysfs-class-power)
   on Linux, `ACLineStatus = 0` from
   [GetSystemPowerStatus](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-getsystempowerstatus)
   on Windows, a battery power source in the IOKit snapshot on macOS
   ([IOPowerSources.h](https://raw.githubusercontent.com/apple-oss-distributions/IOKitUser/main/ps.subproj/IOPowerSources.h)),
   the discharging state of
   [acpi_battery(4)](https://man.freebsd.org/cgi/man.cgi?query=acpi_battery&sektion=4)
   on FreeBSD → `probably-no`: periodic flushes drop, checkpoint-class
   persistence stays — the "battery laptop" rule of the owner's rationale.
4. **Anything else, every `unknown`** → today's behaviour: flush per the
   durability mode.

Two standing restrictions keep the optimistic answers honest:

- **Transport distrust.** On a USB transport (the kernel's own quirk tables
  document bridges that *"lie about caching"*
  [usb_usual.h](https://raw.githubusercontent.com/torvalds/linux/master/include/linux/usb_usual.h)),
  behind RAID or device-mapper
  ([md admin guide](https://docs.kernel.org/admin-guide/md.html)), or inside
  a VM (the guest never sees the real backend), `auto` never resolves below
  today's behaviour regardless of what the cache attributes claim. This
  distrust is an isolated weakness of `auto` alone — a user who knows their
  stack overrides it at runtime with the explicit positions.
- **UPS is not AC.** An UPS power source (Windows
  [`PoHot`](https://learn.microsoft.com/en-us/windows/win32/power/power-setting-guids),
  a `UPS`-typed supply in the Linux sysfs class) means "AC may vanish" —
  `auto` keeps flushing.

Changing the policy option at runtime re-runs the (cheap) snapshot refresh
and the selection synchronously — re-selection is a first-class reason of
`osal_io_configure()`.

<!-- @anchor: io-dispatch-flush-policy-stages -->
### The staged plan

The probing ships in stages, from simple to comprehensive; every stage keeps
the resolution conservative (any failure, missing file, `Unknown` answer or
timeout ⇒ `unknown` ⇒ today's behaviour) and respects the configure-time
requirements: no blocking of the open, no privileges, no log spam.

**Stage 1 — the next release: zero-dependency, unprivileged, bounded cost.**
The whole probe set runs once at env-open inside a bounded window (about
50 ms budget); every individual probe is a non-blocking read, syscall or
documented property query, so no helper thread is required.

| Probe | Linux | Windows | macOS | FreeBSD |
|---|---|---|---|---|
| flush-effective / no volatile cache | `queue/write_cache` sysfs attr ([blk-sysfs.c](https://raw.githubusercontent.com/torvalds/linux/master/block/blk-sysfs.c)) | one `IOCTL_STORAGE_QUERY_PROPERTY` write-cache query ([IOCTL](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-ioctl_storage_query_property), [property](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntddstor/ns-ntddstor-_storage_write_cache_property)) | — (unknown ⇒ today) | — (unknown ⇒ today) |
| RAM-backed | `fstatfs()` magic, tmpfs/ramfs ([magic.h](https://raw.githubusercontent.com/torvalds/linux/master/include/uapi/linux/magic.h)) | `GetDriveTypeW() == DRIVE_RAMDISK` ([GetDriveTypeW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getdrivetypew)) | — (unknown, see gaps) | `statfs()` `fstypename` tmpfs ([statfs(2)](https://man.freebsd.org/cgi/man.cgi?query=statfs&sektion=2)); `mdconfig` malloc/swap type ([mdconfig(8)](https://man.freebsd.org/cgi/man.cgi?query=mdconfig&manpath=FreeBSD+15.2-RELEASE)) |
| on battery | scan of `power_supply/*/status` ([sysfs-class-power](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/ABI/testing/sysfs-class-power)) | [GetSystemPowerStatus](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-getsystempowerstatus) ([struct](https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-system_power_status)) | `IOPSCopyPowerSourcesInfo` snapshot ([IOPowerSources.h](https://raw.githubusercontent.com/apple-oss-distributions/IOKitUser/main/ps.subproj/IOPowerSources.h), [IOPSKeys.h](https://raw.githubusercontent.com/apple-oss-distributions/IOKitUser/main/ps.subproj/IOPSKeys.h)) | `hw.acpi.acline` + `hw.acpi.battery.*` sysctls ([acpi_acad.c](https://raw.githubusercontent.com/freebsd/freebsd-src/main/sys/dev/acpica/acpi_acad.c), [acpi_battery(4)](https://man.freebsd.org/cgi/man.cgi?query=acpi_battery&sektion=4)) |
| advisory media class | `queue/rotational` sysfs attr | seek-penalty and trim descriptors ([STORAGE_PROPERTY_ID](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntddstor/ne-ntddstor-storage_property_id)) | — | — |
| laptop inference | battery present, or DMI `chassis_type` as tie-breaker only ([dmi-id.c](https://raw.githubusercontent.com/torvalds/linux/master/drivers/firmware/dmi/id/dmi-id.c); vendor firmware is "unreliable enough" per the mapping's own consumers — [systemd hostnamed](https://raw.githubusercontent.com/systemd/systemd/main/src/hostname/hostnamed.c)) | battery present, or `PowerDeterminePlatformRole() == Mobile` ([PowerDeterminePlatformRole](https://learn.microsoft.com/en-us/windows/win32/api/powrprof/nf-powrprof-powerdetermineplatformrole)) | battery power source present | battery units > 0 |

On Android the same Linux sysfs machinery is framework-managed; an
app-level build reads the charging state through `BatteryManager`
([BatteryManager](https://developer.android.com/reference/android/os/BatteryManager))
and treats raw block-device sysfs as unavailable.

**Stage 2 — richer probes, still unprivileged by default, plus runtime
notifications.** NVMe Identify from user mode (`VWC.Present`, `AWUPF`:
Windows protocol-specific property query —
[working with NVMe devices](https://raw.githubusercontent.com/MicrosoftDocs/win32/docs/desktop-src/FileIO/working-with-nvme-devices.md);
Linux `/dev/ng*` passthrough where node permissions allow; FreeBSD
[nvmecontrol(8)](https://man.freebsd.org/cgi/man.cgi?query=nvmecontrol&sektion=8))
promotes more drives to resolution rule 2; ATA IDENTIFY via SG_IO and
`camcontrol` cross-checks the sysfs cache attribute (word 217 rotation rate
— [systemd ata_id.c](https://raw.githubusercontent.com/systemd/systemd/main/src/udev/ata_id/ata_id.c)).
Event-driven re-probe replaces polling:
[RegisterPowerSettingNotification](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerpowersettingnotification)
(`GUID_ACDC_POWER_SOURCE`, including the UPS `PoHot` value) on Windows, the
uevent netlink monitor on Linux, the macOS run-loop source of
[IOPowerSources.h](https://raw.githubusercontent.com/apple-oss-distributions/IOKitUser/main/ps.subproj/IOPowerSources.h);
FreeBSD keeps polling (its devd events are root-side). Power transitions
re-run the selection: AC→battery demotes `auto` to `probably-no`,
battery→AC restores it. Handle-based probes gain a helper thread with
per-probe timeouts; negative results are cached for the environment
lifetime.

**Stage 3 — comprehensive.** Chassis/platform-role heuristics refined with
the SMBIOS mapping and the FADT role (tie-breakers only); UPS classified as
"AC may vanish"; measured flush-cost sampling at open (timing probe to
detect effectively free flushes — experimental, opt-in, never overrides an
`unknown` into a skip on its own); a device quirk table for USB
bridges refreshed with the kernel's classes; periodic re-probe and hotplug
reaction through the stage-2 monitors.

<!-- @anchor: io-dispatch-interrelations -->
## Interrelations

- **Issues.** The dispatch rework and the flush policy close
  [issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015)
  (the Windows volatile-cache incident and the owner's five-position
  direction); the per-volume capability latch seed of
  [issue 1004](https://github.com/Mithril-mine/libmdbx-devel/issues/1004)
  becomes the general configure/re-selection mechanism; the granular-flush
  background is
  [issue 847](https://github.com/Mithril-mine/libmdbx-devel/issues/847);
  the shutdown lesson is
  [issue 317](https://github.com/Mithril-mine/libmdbx-devel/issues/317).
- **The draft rework.** The `enum osal_flushmode` vocabulary exists today
  only on the parked branch of [the draft rework pull request](https://github.com/Mithril-mine/libmdbx-devel/pull/1027)
  — parked as it is, by the owner's decision; the new design is implemented
  by a new pull request from current `master`, selectively carrying the
  parked branch's fixes when it lands. Under this design the flush-mode
  enum remains only the internal dictionary of raw osal primitives
  ([the table](#the-osal_io_t-table)); the parked branch's
  `datafile-flush-model` lemma lives only in its branch and is re-stated in
  the implementing PR's documentation.
- **io-durability.md.** The flush-model section of
  [io-durability.md](io-durability.md)
  (`@anchor:io-engine-flush-model-planned`) and the budget section
  (`@anchor:io-budget`) each promise to re-pin their tables to the code when
  the rework lands — those promises stay in force and are discharged by the
  implementing pull request, which re-pins the mapping and budget tables to
  the dispatched engine.
- **Pinning tests.** The `gh0847`/`gh1015` oracles
  (`tests/ut/issues/ntflush-granularity-gh0847.c++`,
  `tests/ut/issues/issue_gh1015.c++`) survive inside the implementations
  ([cost and testing](#cost-instrumentation-testing)); the probe-bus sites and
  the raw osal hooks do not change.
- **Documentation.** This document absorbs the pending "flush policy
  transfer" plan (the rationale section above is that transfer, in the
  strict wording agreed with the owner); the cross-platform durability
  reference remains the place for primitive guarantees and measurement
  recipes — nothing here duplicates it.

<!-- @anchor: io-dispatch-known-gaps -->
## Known gaps

What this design could not confirm against a primary source, carried from
the capability research and from the owner's own marking:

- **The owner's rationale is unsourced.** The industry context of
  [the five positions](#the-five-positions) — the cost and
  wear of flushes on consumer equipment, hidden and increasingly slow flush
  operations, the absence of file-level reorder barriers — is the owner's
  engineering judgment; his comment states he can no longer remember the
  original sources. Only the flush-cost measurements of the issue
  corroborate parts of it.
- **macOS.** The in-box tmpfs/RAM-disk story (only blog-grade sources);
  the IOKit key behind `diskutil`'s "Solid State"; the per-model
  availability of the NVMe SMART user client.
- **Windows.** `CallNtPowerInformation` (the page was unreachable during
  the research); the volume→physical-drive helper chain for mapping the
  database file to a device handle; the `BusType` values of
  `STORAGE_DEVICE_DESCRIPTOR` (that page was not opened — transport is
  taken from `StorageStackProperty` instead); RAM disks by filesystem
  name are unreliable (there is no in-box tmpfs; `DRIVE_RAMDISK` only
  works when the RAM-disk driver reports it).
- **Linux.** The uevent netlink socket constants (indirect via the libudev
  source); the exact file→whole-disk sysfs walk (the mechanism set is
  sourced, the walk is code and is an implementation-time validation item);
  no DMI ABI document found on the kernel master (the attribute is sourced
  from `dmi-id.c` instead).
- **NVMe specifications.** The base-specification PDFs were not opened
  during the research; the spec-level semantics cited here come from the
  opened Microsoft struct page and the kernel sources.
- **FreeBSD.** Privileges for `/dev/xpt0` and `/dev/nvme*` (the man pages
  are silent; node permissions decide in practice).

<!-- @anchor: io-dispatch-sources -->
## Sources

All GitHub issue and pull-request URLs were fetched via the GitHub API
while writing this document (2026-12-21): the body and comments of
[issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015)
(including the owner's comment of 2026-12-20 and the reporter's trace
comments of 2026-12-19), the bodies of
[issue 1004](https://github.com/Mithril-mine/libmdbx-devel/issues/1004) and
[issue 317](https://github.com/Mithril-mine/libmdbx-devel/issues/317), and
the title/state of the parked [draft rework](https://github.com/Mithril-mine/libmdbx-devel/pull/1027).
The [pwritev(2)](https://man7.org/linux/man-pages/man2/pwritev.2.html) man
page was opened while writing.

The storage/power URLs of [the staged plan](#the-staged-plan)
and [the resolution](#the-auto-resolution) were opened during the
capability research of 2026-12-21 that accompanies this design, and are
reproduced here as cited there; nothing else is quoted from memory. The
code facts (files, functions, the twelve-file grep count, the `clc_t`
reserve slots, the debug knobs, the `durable_iopath` block) were read and
checked against this tree at `master`, December 2026.
