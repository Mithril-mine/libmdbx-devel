# Commit fixation mechanics: build parameters, work modes, crash windows, recovery duties

<!-- @anchor: commit-durability-overview -->
> Engineering reference for how libmdbx fixes a committed transaction on the
> storage — the commit fixation (also called durability or robustness)
> mechanics: the build parameters that shape the fixation path, the work
> modes that reach it, the API path with its code points, the registry of the
> crash windows the durability tests pin, and what the recovery owes after
> each. Every statement carries its code point (function and file); what
> could not be confirmed from the code is collected in
> [Known gaps](#known-gaps) instead of being stated as fact.

- Build parameters that change the path: [Build parameters affecting fixation](#build-parameters-affecting-fixation)
- How a commit, a checkpoint and a close reach it: [Work modes](#work-modes)
- The fixation path with its code points and probe sites: [The API fixation path](#the-api-fixation-path)
- The registry of the crash windows: [The crash-window registry](#the-crash-window-registry)
- What recovery owes per mode: [Recovery responsibilities per durability configuration](#recovery-responsibilities-per-durability-configuration)
- What is not confirmed here: [Known gaps](#known-gaps)

Related documents that are not duplicated here: the user-facing durability
contract in [durability-modes.md](../en/getting-started/durability-modes.md),
the flush primitives and the device level in
[io-durability.md](io-durability.md), the functional overview of the commit
path in [the internals deep dive](../en/deep-dive/internals.md) (the
transaction-commit sections), the test-side durability matrix in
[test-durability-strategy.md](test-durability-strategy.md), and the pinning
tests in [crash-windows.c++](../../tests/ut/durability/crash-windows.c++).

Terms used throughout: a **steady** meta page is a meta page whose signature
proves that the transaction it names is durable; a **weak** meta page names a
transaction whose data reached the OS but whose durability the engine has not
proven; the **head** is the meta page the troika selection currently reads
(the troika is the three-meta rotation that lets readers pick a valid page
while a commit updates the next one); a **crash window** is a point of the
fixation path at which a writer's death leaves the storage in a defined
state, pinned by a test.

<!-- @anchor: commit-durability-build-parameters -->
## Build parameters affecting fixation

### The write transports

The engine writes pages and meta pages through one of three transports; a
commit's fixation cost and its failure shape follow from this choice:

- **Explicit-write (no `MDBX_WRITEMAP`)** — dirty pages go through
  `pwrite`/`pwritev` batches (`txn_write()`, src/txn-basal.c) on a file
  descriptor, the meta page through the two-phase update of
  `dxb_sync_locked()` (src/dxb.c) in one of its arms below.
- **`MDBX_WRITEMAP`** — the engine writes directly into the shared mapping,
  and the commit fixes the result with `msync` (`dxb_msync()`); no explicit
  data writes exist. `MDBX_AVOID_MSYNC` (1 on Windows, 0 elsewhere —
  src/options.h) routes even this transport through explicit meta writes and
  `fsync`, because the mapping flush is expensive there and a whole-mapping
  flush on every accumulating commit would be worse.
- **The meta RW alias (`MDBX_META_RW_ALIAS`, default ON — src/options.h)** —
  on the explicit-write transport the tail meta page's two-phase update runs
  through a second mapping view of the meta page (`meta_rw_alias()`), so the
  reader-visible publication is made by ordered stores (the L6 protocol
  below) instead of the two-write `pwrite` protocol, and a single idempotent
  parity `pwrite` carries the durability. The alias is an internal build
  option, not a runtime flag.

### The durability modes

The runtime mode bits (mdbx.h) decide what each commit proves before it
returns. `ENV_DURABILITY_FLAGS = MDBX_SAFE_NOSYNC | MDBX_UTTERLY_NOSYNC |
MDBX_NOMETASYNC` (src/internals.h), and `ENV_UNSYNC = MDBX_SAFE_NOSYNC`
marks "any accumulating mode".

- **`MDBX_SYNC_DURABLE` (0)** — the default. Every non-pure commit carries a
  data sync and a meta sync, and returns with the head **steady**.
- **`MDBX_NOMETASYNC`** — the meta sync is dropped from the commit: the
  step-1 data sync loses its device-queue bit (the `SYNC_IODQ` mode bit —
  see the step-1 description below), and the meta page is not flushed by its
  own step; the commit returns with the meta's durability deferred to the
  write-through handle or to a later sync.
- **`MDBX_SAFE_NOSYNC`** — the data sync is dropped (step 1 becomes a
  no-op), so the commit returns with the head **weak**; the meta page itself
  is still flushed by its step, which is what makes the next open accept the
  weak head of the same boot.
- **`MDBX_UTTERLY_NOSYNC`** — defined as
  `MDBX_SAFE_NOSYNC | UINT32_C(0x100000)` (mdbx.h): the accumulating
  behavior of `MDBX_SAFE_NOSYNC` plus its own effects (among them the
  steady-point wipe on the first allocation — `meta_wipe_steady()` of
  src/meta.c), so nothing at all is promised between commits.

The mode of a transaction overrides the mode of the environment when its
bits are set: `txn_basal_commit()` calls
`dxb_sync_locked(env, (env->flags & ~ENV_DURABILITY_FLAGS) | txn->flags, ...)`
(src/txn-basal.c), and the public txn-level spellings are
`MDBX_TXN_NOSYNC == MDBX_SAFE_NOSYNC` and
`MDBX_TXN_NOMETASYNC == MDBX_NOMETASYNC` (mdbx.h).

### The write-through data handle

On POSIX and Windows (`FILE_FLAG_WRITE_THROUGH`), a durable-mode open of a
writable environment creates a second, write-through `dsync_fd` (the
`O_DSYNC` handle on POSIX) alongside the buffered `lazy_fd`; the creation
gate sits in `env_open()` (src/env.c), with the Windows
`MDBX_EXCLUSIVE`/no-fast-path exception. A commit whose dirty-page batch fits
`MDBX_opt_writethrough_threshold` (default 2 dirty pages —
`MDBX_WRITETHROUGH_THRESHOLD_DEFAULT`, src/page-iov.h) and which finds no
accumulated unsynced pages writes its data through the `dsync_fd`
(`txn_basal_commit()`, the fd choice), the meta goes through it too
(`fd4meta == dsync_fd`), and the durable modes then need no separate meta
sync step — the meta `pwrite` is durable on return. Commits that outgrow the
threshold, or that follow unsynced pages, write through the buffered
`lazy_fd` and pay the sync steps of the fixation path below.

<!-- @anchor: commit-durability-work-modes -->
## Work modes

Three work modes reach the fixation path, plus the weak-commit state that
two of them leave behind.

**Auto-commit** — `mdbx_txn_commit_ex()` (src/api-txn.c) commits a read-write
transaction; the full path is the next section. A read-only or a pure
(no dirty pages, no spills) transaction with nothing to prove completes
without touching a meta page: the pure-commit fast path of
`txn_basal_commit()` returns when the head is already steady, or when the
mode carries no durability promise (`MDBX_SAFE_NOSYNC`/`MDBX_NOMETASYNC`).

**Checkpoint** — `mdbx_env_sync_ex()` (src/api-env.c) drives `env_sync()`
(src/env.c): a checkpoint lifts everything the accumulating modes have left
weak up to a steady head. It bails out when there is nothing to do
(`unsynced_pages == 0`, the head steady and its meta already synced),
otherwise it clears the mode bits
to the durable shape (`flags &= MDBX_WRITEMAP`) at the top of each pass,
pre-syncs the data above the `MDBX_opt_presync_threshold` (default 256 KiB —
`default_presync_threshold_bytes()`, src/api-opts.c; settable to any value
once the environment is open), takes the writer lock, re-reads the
unsynced-pages counters under the lock (a pass that finds them grown
restarts), and runs `dxb_sync_locked()` — the same fixation path as a
commit, forced to carry the sync steps and to end with a steady head. The
same path fires automatically when the auto-sync conditions are met (the
`autosync_threshold`/`autosync_period` check inside `dxb_sync_locked()` and
`env_sync()`).

**Close** — `mdbx_env_close_ex()` (src/api-env.c) syncs by default: it calls
`env_sync(force=true)` — on POSIX after checking `st_nlink` so a deleted
file is not synced, on Windows always — which lifts the head to steady
before the environment is torn down. `dont_sync=true`, a fatal-error
environment, or a deleted file skip it. A close is therefore a checkpoint
with the writer lock taken non-blockingly on POSIX and blocking on Windows
— an owner-died lock is not detectable there without waiting (the in-code
comment).

**The weak commit** — a commit returns weak when its mode (or the auto-sync
deferral) skipped the data sync: the meta page update has completed and
carries `DATASIGN_WEAK` (`DATASIGN_NONE = 0`, `DATASIGN_WEAK = 1`, steady
iff `sign > DATASIGN_WEAK` — src/layout-dxb.h), so the transaction is
visible to every process on this machine boot, but the engine has not
proven the data durable. The next open decides whether to accept such a
head by the boot-id contract of the recovery section.

<!-- @anchor: commit-durability-fixation-path -->
## The API fixation path

This section walks a non-pure read-write commit end to end and names, at
each step, the probe sites the durability tests kill or fault on (the
probe-bus of [probe-bus.md](probe-bus.md); the sites are compiled only in
`MDBX_PROBES` builds and cost nothing otherwise).

```
mdbx_txn_commit_ex()   (src/api-txn.c)
  txn_commit()         (src/txn.c)
    txn_basal_commit() (src/txn-basal.c)
      txn_write()      (src/txn-basal.c)      -- dirty pages, the write transport
      dxb_sync_locked()(src/dxb.c)            -- step 1: data sync
                                               -- step 2: the two-phase meta update
```

**The write step.** `txn_basal_commit()` may first lift a lazily left
prev-meta (`need_flush_for_nometasync`), then runs the GC maintenance
(`gc_update()`), collects the dirty-page list, and hands it to
`txn_write()`: the pages go in iovec batches (`iov_page()`/`iov_write()`,
src/page-iov.c) through the fd chosen by the writethrough gate above. The
probe sites `commit_write_pages_begin` and `commit_write_pages_done` bracket
the batch, `commit_write_page` evaluates per dirty-page entry — these are
the kill sites of the write-phase crash windows.

**The pending meta image.** The commit builds the new meta image (trees,
geometry, canary, retired pages, the commit txnid) from the transaction
state plus the head's immutable fields.

**Step 1 — the data sync.** `dxb_sync_locked()` (src/dxb.c) asks the OS
layer for the mode's data sync: `SYNC_DATA` always, `SYNC_SIZE` when the
commit grew the file, `SYNC_IODQ` unless `MDBX_NOMETASYNC`; an accumulating
mode (`ENV_UNSYNC`) asks for nothing and skips to the weak decision, an
in-core environment skips the whole step. Under `MDBX_WRITEMAP` without
`MDBX_AVOID_MSYNC` the request is an `msync` of the written extent
(`dxb_msync()`), otherwise an `fsync` (`dxb_fsync()`).

**The steady/weak decision.** If the sync carried, the pending image is
stamped steady (`meta_sign_as_steady()`, src/meta.h) and the unsynced-pages
and end-of-sync counters reset; otherwise the pending image carries
`DATASIGN_WEAK`. This decision is the whole difference between the durable
and the accumulating modes on the fix side.

**The target selection.** If the head already carries the same txnid with
the same trees/canary/geometry, the commit is a **weak-to-steady upgrade**
of the head page and only its sign needs rewriting (the sign-only leg
below); otherwise the target is the troika's tail — the oldest, currently
unselected meta page, which no reader can sample mid-update.

**Step 2 — the two-phase meta update.** The tail commit erases the page's
identity, writes the complete image, then publishes the new identity; the
invariants and the reader-side contract are the L6 protocol
([verification-catalog.md](libmdbx-invariants/verification-catalog.md), the
L6 lemma). Three transport legs, then the common tail:

- The **WRITEMAP leg** (in-place stores through the mapping):
  `meta_update_begin()` (src/meta.h) erases the identity pair with ordered
  stores, the weak sign is poked, the erase-to-image producer fence is taken
  (`@anchor:meta-commit-erase-image-fence`), the image fields are stored,
  `meta_update_end()` stamps the boot-id and release-stores the identity —
  the page is now a valid weak (or steady) meta page; the final sign of the
  pending image is copied last. The probe sites `commit_meta_update_begin`
  and `commit_meta_update_done` bracket the whole leg.
- The **alias leg** (`MDBX_META_RW_ALIAS` builds): the same L6 stores run
  through the alias view (`meta_alias_update_begin()`/`meta_alias_update_end()`,
  src/meta.h) so the readers of the main mapping see the publication at
  once, the immutable header fields are stored while the page is
  unselectable, and the durability write below becomes a single idempotent
  parity `pwrite` of the already-complete image.
- The **two-write `pwrite` leg** (the option-off builds): the lemma
  `@anchor:meta-two-pwrite-update`
  ([lemma-meta-two-pwrite-update.md](libmdbx-invariants/lemma-meta-two-pwrite-update.md)) —
  a kernel-side copy is not ordered inside, so a draft of the image with the
  identity pair zeroed goes through the scratch descriptor first (every
  mid-copy state reads invalid or unselectable), and the complete identity
  write goes through the write-through `fd4meta` second; the syscall boundary
  alone orders the two copies, no fence is required. The fault sites
  `meta_commit_draft_fault` and `meta_commit_write_fault` let tests place a
  failure at each write.
- The common tail: under `MDBX_WRITEMAP` the meta pages are flushed —
  `dxb_msync(NUM_METAS)` with the mode bits (`SYNC_NONE` under
  `MDBX_NOMETASYNC`), or under `MDBX_AVOID_MSYNC` an explicit meta `pwrite`
  plus the conditional `fsync`; on the explicit-write transport the
  incoherent-mapping flush is taken, and the meta sync follows — skipped
  entirely when the meta went through the write-through `dsync_fd` (the
  durable default), accounted as one unsynced page under `MDBX_NOMETASYNC`,
  otherwise an `fsync` of the data descriptor. The probe sites
  `commit_meta_sync_begin`/`commit_meta_sync_done` bracket the meta flush
  and the fault site `meta_sync_fsync_fault` sits on it. This is why the
  durable non-WRITEMAP default evaluates no `commit_meta_sync_*` sites at
  all — the NOTE in
  [crash-windows.c++](../../tests/ut/durability/crash-windows.c++).

**The sign-only leg** (the weak-to-steady upgrade target): the head image is
complete and both its signs are legitimate, so a single write of the sign —
the in-place store under `MDBX_WRITEMAP`, the sign `pwrite` (through the
alias when present) otherwise — promotes the weak head to steady. The fault
site `meta_commit_sign_fault` sits on it.

**The failure model.** Every fallible step (the syncs, the durability
writes) sits outside the reader-visible L6 block, and a failure performs no
undo: the page rests in whatever state the writes left — the new meta, the
old one, or the unselectable draft — and the environment goes
`ENV_FATAL_ERROR`; per the accepted practice a meta page is either written
or stays old, rolling back would only open an invalidation window on a
selectable meta. A failed pre-sync or meta sync must not let a retry sign a
steady meta over pages the OS may have dropped — both `env_sync()` and
`dxb_sync_locked()` set the fatal error in exactly those cases.

**The checkpoint path** reuses the same machinery from the other side:
`env_sync()` (src/env.c) clears the mode bits to the durable shape at the
top of each pass, pre-syncs the data above the presync threshold (the
fault site `presync_data_flush_err` sits after that call returns — a failed
pre-sync sets the fatal error for the same dropped-pages reason), takes the
writer lock, re-reads the counters under the lock (a pass that finds them
grown restarts) and calls `dxb_sync_locked()` — the commit path above,
forced steady;
then `meta_sync()` (src/meta.c) flushes the meta pages if the previous sync
left them behind (the fault site `meta_sync_flush_err` sits at its entry).

**The close path** is `mdbx_env_close_ex()` (src/api-env.c) calling
`env_sync(force=true)` unless `dont_sync` — the checkpoint with the force
bit set, its writer lock non-blocking on POSIX and blocking on Windows (an
owner-died lock is not detectable there without waiting — the in-code
comment); a read-only environment, a fatal error, or a deleted file (the
POSIX `st_nlink` check) skip it.

<!-- @anchor: commit-durability-crash-registry -->
## The crash-window registry

The matrix rows below come from this document and are pinned by the
fork-victim scenarios of
[crash-windows.c++](../../tests/ut/durability/crash-windows.c++): a forked
victim commits with the probe-bus kill-rule armed and dies by SIGKILL at the
named site, the parent reopens and verifies. The contract every row asserts:
the recovery succeeds; every transaction committed before the crash is fully
present; the transaction that was mid-commit is present iff its meta-page
update had completed before the kill (a written-but-uncommitted meta update
is accepted as weak by the boot-id check); transactions committed after it
are absent; the recovered tree stays usable for further writes.

| Window | Crash point (probe site) | What the next open sees | Recovery duty | Pinning test |
|---|---|---|---|---|
| before-any-data-write | `commit_write_pages_begin`, before the write step | the head untouched | nothing to recover | `crash_windows.kill_before_write_pages` |
| at-first-dirty-page | `commit_write_page`, mid-batch | partial data pages, the old head | discard the partial write; the old head stays selected | `crash_windows.kill_at_first_dirty_page` |
| after-data-write | `commit_write_pages_done`, before step 1 | data pages on disk, the old head | orphan pages are reclaimable; the old head stays selected | `crash_windows.kill_after_write_pages` |
| meta-update-erase | `commit_meta_update_begin`, before the identity erase | the kill lands before the erase: the tail page is still intact-old | select the previous head; the victim txn absent | `crash_windows.kill_at_meta_update_begin`, `crash_windows.writemap_kill_at_meta_update_begin` |
| meta-update-complete | `commit_meta_update_done`, identity published, weak sign | the WRITEMAP twin: a weak head of the crashed boot — the boot-id acceptance is exercised; the explicit-write/alias twin (the durable default): the head is published steady and already durable through the write-through `dsync_fd` — no boot-id acceptance at play | the victim txn present; under WRITEMAP accepted iff the boot-id matches | `crash_windows.writemap_kill_after_meta_update` (the WRITEMAP weak-sign case), `crash_windows.kill_after_meta_update` (the explicit-write steady-durable case) |
| before-meta-flush (WRITEMAP) | `commit_meta_sync_begin`, meta not yet flushed | the head in the (shared) mapping, unsynced | the process-death model keeps the page cache: the victim txn present | `crash_windows.writemap_kill_before_meta_sync` |
| after-meta-flush (WRITEMAP) | `commit_meta_sync_done` | a flushed (durable) head | the victim txn present | `crash_windows.writemap_kill_after_meta_sync` |
| checkpoint-presync | `presync_data_flush_err`, inside a checkpoint of an accumulating mode — the second stage of the [issue 564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) program | a weak head, the checkpoint dead before its sync | clean reopen; committed txns present | `crash_windows.checkpoint_kill_at_presync`, `crash_windows.checkpoint_kill_at_presync_writemap` |
| checkpoint-metasync | `meta_sync_flush_err`, inside a checkpoint under `MDBX_WRITEMAP \| MDBX_NOMETASYNC` — the second stage of the [issue 564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) program | a steady head whose meta flush died | clean reopen; committed txns present | `crash_windows.checkpoint_kill_at_metasync` |
| close-presync | `presync_data_flush_err`, inside the syncing close of an accumulating mode — the second stage of the [issue 564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) program | a weak head, the close dead before its sync | clean reopen; committed txns present | `crash_windows.close_kill_at_presync`, `crash_windows.close_kill_at_presync_writemap` |

The non-WRITEMAP durable default has no separate meta-flush step (the meta
goes through the write-through `dsync_fd` and is durable on return), which
is why the meta-flush windows above exist only under `MDBX_WRITEMAP` — the
exact scope the tests cover. The fork-based victim is POSIX-only; the
multi-actor Windows coverage stays with the mdbx_test framework's
`--inject-writefault` smoke scenarios. The registered skip ladder of the
scenarios (the dead-owner recovery unavailability with the POSIX-1988 /
POSIX-2001 locking modes — the documented limitation of
[issue 565](https://github.com/Mithril-mine/libmdbx-devel/issues/565) — and
the WRITEMAP fork-kill wedge under Valgrind) lives in the test file.

<!-- @anchor: commit-durability-recovery-duties -->
## Recovery responsibilities per durability configuration

**What the next open accepts.** The meta selection at open
(`dxb_read_header()`, src/dxb.c) prefers, on a regular open, a weak
checkpoint of the current boot over an older steady one; whether a weak
head is usable is decided by `meta_weak_acceptable()` (src/meta.h): under
the exclusive open lock the boot-id must match (`meta_bootid_match()`); for
an already-opened database the lck-mode record must not be read-only. The
boot-id is a per-machine-boot identity (`osal_bootid()`,
src/osal/posix/osal-bootid.c — the Linux `boot_id`), stamped into the meta
at publication, so a weak head of this boot is accepted — its data is live
in the page cache — while the same page after a reboot is not; a zero
boot-id (identity unavailable) matches nothing.

**Per durable mode.** The deterministic iff-meta-done contract of the
registry: a commit is visible after the crash iff its meta update had
completed. The weak head the crash left is upgraded to steady by the first
durable commit that follows (the sign-only leg) or by a checkpoint; the
recovery open itself only decides the acceptance — the steady sync
completes later. Under the exclusive seize the boot-id match accepts the
weak head as the head and charges its whole extent to the unsynced-pages
counter (`env->lck->unsynced_pages.weak`, the boot-id branch of the
validate/rollback loop in `dxb_setup()`, src/dxb.c), so the first
following durable commit, checkpoint (`env_sync()`, src/env.c) or syncing
close sees the charged counter and carries the fixation path's sync
steps — the steady sync completes there, not at the open. A read-only
open reports that recovery is required (`MDBX_WANNA_RECOVERY`) and does
not promote.

**Per accumulating mode (`MDBX_SAFE_NOSYNC`, `MDBX_NOMETASYNC`,
`MDBX_UTTERLY_NOSYNC`, with or without `MDBX_WRITEMAP`).** Commits return
weak; the committed transactions are visible to every process of this boot
(the page cache survives the writer's death), but their durability is not
proven until something lifts the head: the next durable-mode commit, a
checkpoint (`mdbx_env_sync_ex()` or the auto-sync conditions — threshold,
period), or the syncing close. The recovery duties per window are the
registry's rows: an accumulating-mode crash before a checkpoint leaves a
weak head whose acceptance is the boot-id contract above; under
`MDBX_SAFE_NOSYNC`/`MDBX_UTTERLY_NOSYNC` the checkpoint-metasync window is
the one place these modes can die with a steady head already published —
under `MDBX_NOMETASYNC` every commit signs steady (the issue-1015 behavior
the Known gaps below cite).

**What recovery never does.** The recovery selects a meta page and runs the
usual environment initialization; it never rewrites data pages, never
silently drops a completed meta update of the current boot, and never
accepts a weak head whose boot-id does not match — the rollback-to-steady
instead: `meta_override()` (src/meta.c) rewrites the head slot with the
erased meta, its txnid below `MIN_TXNID` and the sign stamped steady, the
trees/geometry taken from the valid head or, when the head itself is
invalid, from the older steady page. The write goes in the master's
one-shot shape without the two-phase update, which the exclusive seize of
the rollback loop licenses (no ordinary reader exists — the precondition
comment of `meta_override()`), and the erased slot drops out of the
troika's txnid ordering, so an older steady page is selected instead. A
failed sync at the pre-sync or meta-sync step that a retry could paper over
sets `ENV_FATAL_ERROR` instead — the dropped-pages hazard of the failure
model.

<!-- @anchor: recovery-ownership-gate -->
### The seize ownership gate

The recovery duties above are gated by the outcome of the lck seize
(`lck_seize()` — src/lck-posix.c, src/lck-windows.c; called from
`lck_setup()`, src/lck.c): `MDBX_RESULT_TRUE` means the exclusive ownership
of the database, any other success means the cooperative attach — or, in
the without-lck mode, the lck-less refusal path below.

The automatic recovery — the validate/rollback loop of `dxb_setup()`
(src/dxb.c) — runs under the exclusive seize only. On a cooperative attach
whose head is not steady (`troika.recent != troika.prefer_steady`) the
engine takes the meta pages as validated by the first process that opened
the database (the in-code comment) and assumes "a collision with a running
process, or an online weak checkpoint" — no rollback: the owner is expected
to recover or to carry the weak head to steady itself. The read-only
refusals sit on the same gate: a lck-less read-only open facing such a head
has no owner to expect it from and refuses with `MDBX_WANNA_RECOVERY`
("without-lck, unable recovery/rollback"); a
read-only open that did seize the lck exclusively refuses with
`MDBX_WANNA_RECOVERY` too — both when the boot-id match needs only the
steady sync and when a rollback is needed ("unable in read-only mode").

The rigorous mode check is owned by the same outcome.
`env_rigorous_envmode_diff()` (src/env.c) — the refusal of a recorded
durability-mode mix — is consulted on the cooperative non-read-only attach
alone: the gate is
`lck && lck_rc != MDBX_RESULT_TRUE && (env->flags & MDBX_RDONLY) == 0`, so
the `MDBX_INCOMPATIBLE` refusal and the `MDBX_ACCEDE` pickup around it are
skipped for read-only openers entirely. Under the exclusive seize a
recorded mode never gets to conflict: the region wipe
(`@anchor:lck-setup-locked-memset-wipe`, src/lck.c) erases the recorded
envmode with the rest of the region before anything reads it, and the
exclusive opener re-records its own mode afterwards
(`env->lck->envmode.weak`, src/env.c) — durability-mode differences are not
accounted under exclusive ownership.

<!-- @anchor: cooperative-stale-mode-refusal -->
### The cooperative stale-mode refusal

The refusal of a recorded durability-mode mix is the documented
mode-mixing contract (the `MDBX_ACCEDE` description in mdbx.h): a
difference in `MDBX_NOMETASYNC`, `MDBX_SAFE_NOSYNC` or
`MDBX_UTTERLY_NOSYNC` returns `MDBX_INCOMPATIBLE` unless the opener passes
`MDBX_ACCEDE` — and the engine's mask is narrower than that list:
`env_rigorous_envmode_diff()` compares only `MDBX_SAFE_NOSYNC |
MDBX_UTTERLY_NOSYNC`, with `MDBX_WRITEMAP` pulled in when the recorded mode
carries any `ENV_DURABILITY_FLAGS` bit (src/env.c), so a
`MDBX_NOMETASYNC`-only difference never refuses by itself — in the
incident's log the refusal was carried by the `MDBX_SAFE_NOSYNC` bit alone
(rigorous diff 0x10000). The contract's dependence on the seize outcome,
however, is not part of its documented statement — before this section it
lived only in a test comment and the closed issue. The cooperative fallback
of the seize
(`@anchor:lck-seize-shared-return-false`, src/lck-posix.c) is
contention-driven, not liveness-proven: it fires whenever the exclusive
byte-0 try of the lck file answers with a lock conflict, and the code
cannot distinguish a live opener from a destruction in progress — the
"another live process" reading is an inference (the in-code comment names
two indistinguishable causes). On that path the region is not wiped
(`@anchor:lck-setup-locked-memset-wipe`), so a dead writer's recorded
durability mode survives the attach, and the rigorous check of the
cooperative attach refuses a durable opener — while the same open through
the exclusive seize wipes the stale record and recovers.

The incident that pinned this: the crash-window recovery of the
checkpoint/close matrix — the
[issue 564](https://github.com/Mithril-mine/libmdbx-devel/issues/564)
program, [PR 1241](https://github.com/Mithril-mine/libmdbx-devel/pull/1241)
— hit the refusal on a stale recorded mode: a reopen after a
`MDBX_SAFE_NOSYNC` writer's death failed with `MDBX_INCOMPATIBLE` whenever
the lck attached cooperatively
([issue 1255](https://github.com/Mithril-mine/libmdbx-devel/issues/1255),
closed). The landed fix is test-side: the accumulating legs reopen with
`MDBX_ACCEDE` (`expect_recovery_state()` of
[crash-windows.c++](../../tests/ut/durability/crash-windows.c++)), so the
recovery never mixes modes; the refusal itself stands as documented
behavior of the contract above.

## Known gaps

- `MDBX_NOMETASYNC` can leave a meta page signed steady without a storage
  flush — the subject of the open
  [issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015)
  and its flush-mode rework; the durable-shape semantics at the meta-sync
  steps described above is what that issue revises.
- The [issue 1078](https://github.com/Mithril-mine/libmdbx-devel/issues/1078)
  rework of `dxb_sync_locked()` will move the code points this document
  cites; re-pin the document when it lands.
- The auto-sync path (the `MDBX_opt_sync_bytes`/`MDBX_opt_sync_period`
  conditions) is mentioned as a trigger but not walked step by step.
- The steady sign value comes from `meta_sign_calculate()` (src/meta.h),
  which is currently a stub returning the bit-inverted `DATASIGN_NONE`
  (all-ones) — the
  checksum it is meant to compute is unimplemented, so "steady" today means
  "the specific non-weak constant", not an integrity-checked signature.
