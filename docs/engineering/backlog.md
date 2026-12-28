# Backlog

> The operational plan complementing [roadmap.md](roadmap.md). State as of **2026-12-17**: the issue and pull request states were
> re-checked against the tracker on that date; the branch heads and the nightlies were last checked on 2026-12-08.
> Decisions belong to the owner; agent recommendations below are proposals. First edition, 2026-11-29; refreshed 2026-11-30,
> 2026-12-08, 2026-12-14 and 2026-12-17. **Written for agents**: the owner does not read this document (the owner's word of 2026-12-08), so a
> decision the work waits for is put to the owner in a report or in an issue - never left here alone.

## 1. How to read

- **Ready** — an agent may take the item within the standing rules
  ([AGENTS.md](../../AGENTS.md), [tests/AGENTS.md](../../tests/AGENTS.md)).
- **Needs owner decision** — the work waits for a gate the owner rules on: the question is put in a report or in an
  issue, and §5 lists it with the recommendation.
- **Awaits design** — an open design choice defines the shape of the work.
- **In progress** — taken by an agent; the pull request is named.
- **Done** — landed on `master`.
- **Owner's project** — planned and driven by the owner personally.

Every item names its roadmap stage and the condition that makes it ready. The pointers inside an item — the cause, the callers, the twins, the
contract, the tests — are what a task handed to another agent carries ([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-interrelations`); they name files and functions, not lines.

## 2. Now: v0.15.1 — every significant defect and simple shortcoming fixed, then the release

The owner's order of 2026-12-08, close to the owner's wording: the nearest task is to fix all the significant defects and all the simple
shortcomings — those that require only light, simple, obvious edits — and then to release v0.15.1. Every issue labelled `bug` is mandatory to fix.

The order of the sections is the agent's proposal of the work order: the pull requests the other sessions had in flight (§2.1), the mandatory fixes (§2.2), the significant
defects that carry no label (§2.3), the simple shortcomings (§2.4), what the release itself needs (§2.5) and what landed since the previous
state (§2.6). The first item of the owner's previous order, the refactoring of the tests, is done and stands in §2.6.

### 2.1 The pull requests of the other agent sessions, open on 2026-12-08 — landed or closed

| Pull request | For | The change, by its title | State |
| --- | --- | --- | --- |
| [#736](https://github.com/Mithril-mine/libmdbx-devel/pull/736) | [#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670) | the cut APIs act on the record `MDBX_GET_CURRENT` returns, or refuse with `MDBX_ENODATA` | closed without a merge; superseded by [#812](https://github.com/Mithril-mine/libmdbx-devel/pull/812) (merged 2026-12-11) |
| [#741](https://github.com/Mithril-mine/libmdbx-devel/pull/741) | [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687) | `MDBX_NEXT_MULTIPLE` from a fresh cursor returns `MDBX_NOTFOUND` on a single-value first key | merged 2026-12-08 |
| [#810](https://github.com/Mithril-mine/libmdbx-devel/pull/810) | [#809](https://github.com/Mithril-mine/libmdbx-devel/issues/809), [#743](https://github.com/Mithril-mine/libmdbx-devel/issues/743) | the issue-regression units own their resources through the C++ API; `oldest-reader-scan-gh0325` gates on the churn actually running | merged 2026-12-09 |
| [#748](https://github.com/Mithril-mine/libmdbx-devel/pull/748) | [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694) | `mdbx_txn_amend()` refuses a read-only environment with `MDBX_EACCESS` | merged 2026-12-08 |
| [#756](https://github.com/Mithril-mine/libmdbx-devel/pull/756) | [#750](https://github.com/Mithril-mine/libmdbx-devel/issues/750), [#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722) | the Python tests of `tests/ci` run in the `validate-config` job and by `make test-ci-config` | merged 2026-12-08 |

Of the five, four merged and one ([#736](https://github.com/Mithril-mine/libmdbx-devel/pull/736)) closed without a merge.

On GitHub every agent signs with one account, so the assignee of an issue does not tell the sessions apart; the open pull request does.
The open pull request is the hold of its session; an agent takes an issue that has neither ([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-issues`).

[#743](https://github.com/Mithril-mine/libmdbx-devel/issues/743) is a flake of the corpus and not a defect of the library; [#810](https://github.com/Mithril-mine/libmdbx-devel/pull/810) closed it together with
[#809](https://github.com/Mithril-mine/libmdbx-devel/issues/809), the defect the row stays for.

### 2.2 Mandatory: the issues labelled `bug` — seven open on 2026-12-08

The order below is the agent's proposal: first the two that were free, diagnosed and small ([#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688), [#696](https://github.com/Mithril-mine/libmdbx-devel/issues/696)); then the
cursor-state family — one analysis for [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) done, §2.6), with the decision of [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) — after the in-flight pull
requests that edit the same files land; those in flight on 2026-12-08 have landed since (§2.1).

For every item: a C++ test that fails before the fix and passes after it, on both host widths; two independent reviews, as for any change
in cursor, transaction or error-path state; a `ChangeLog.md` entry ([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-changelog`) — on 2026-12-08 the section of v0.15.1 has none for the
three issues below that are not in flight; and the backports (§2.5).

**Ready — diagnosed and small**

- [#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688) — **Done** — the pull request [#763](https://github.com/Mithril-mine/libmdbx-devel/pull/763), merged 2026-12-10 (`66a93b67`). `mdbx_cursor_put()` and `mdbx_put()` with `MDBX_ALLDUPS`
  (without `MDBX_CURRENT`) on a `MDBX_DUPSORT` table replace all the
  values of a key that has several and add a value to a key that has one; no error is returned. Measured by the reporter on Windows and
  Linux, in release and checking builds.
  - *Cause*: in `cursor_put()` (`src/cursor-mut.c`) the `MDBX_ALLDUPS` branch ran only when the inner cursor had a position — a key with
    several values; a single value sat in a plain node, so the other branch compared the data and inserted the new value next to the old one.
  - *Direction*, as the pull request does it: one path for both shapes of an existing key — the node is deleted with all its values, the key is sought
    again and the new value is inserted at the slot the seek gives. The seek is the part this entry did not know: an insert right after the deletion
    misplaced a key that was the last of its leaf, on the several-values leg as well.
  - *Callers*: `mdbx_cursor_put()` and `mdbx_put()` reach it through `cursor_put_checklen()`; `mdbx_put()` handles `MDBX_ALLDUPS` itself
    only together with `MDBX_CURRENT` (`src/api-txn-data.c`); the C++ layer wraps both.
  - *Twins*: the same condition is on `stable` and `lts/0.13`, where the reporter measured the same result.
  - *Contract*: `mdbx.h` — "replace all values, single or multi, for given key with a new one"; §5.12 of [cursor-mechanics.md](cursor-mechanics.md), whose ALLDUPS row [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) found
    wrong.
  - *Pins*: the `alldups-single-value-gh0688` unit — the three calls of the issue on every edge of a leaf, and the flags and tables the change touches.
- [#696](https://github.com/Mithril-mine/libmdbx-devel/issues/696) — when `mdbx_txn_amend()` starts the first write transaction of an environment handle, every later call on the returned
  transaction, `mdbx_txn_commit()` and `mdbx_txn_abort()` included, answers `MDBX_EBADSIGN`; the changes are lost and the write lock stays
  held until `mdbx_env_close()`. Measured by the reporter on Windows and Linux. **Done** — [#856](https://github.com/Mithril-mine/libmdbx-devel/pull/856), merged 2026-12-12
  (`81911e67a`).
  - *Cause*: the basal transaction is allocated zeroed (`txn_basal_create()`, `src/txn-basal.c`) and only `mdbx_txn_begin_ex()`
    (`src/api-txn.c`) and `mdbx_gc_defrag()` (`src/api-gc.c`) set its signature; `mdbx_txn_amend()` starts the same transaction and returns
    it without doing so.
  - *Direction*: the signature is set in `mdbx_txn_amend()` after the successful start — the variant the reporter validated on both platforms.
  - *Twins*: `stable` has the same code; `lts/0.13` has no `mdbx_txn_amend()`. The function is the one [#748](https://github.com/Mithril-mine/libmdbx-devel/pull/748) changes for [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694):
    one lands, the other is rebased on it.
  - *Pins*: the existing `amend_read_to_write` (`tests/ut/txn/txn-dataops.c++`) starts a write transaction on the same handle first and
    does not catch the defect; the issue gives two cases that do.

**Needs the per-operation analysis first**

- [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) — an exact-match seek that finds nothing — `MDBX_TO_KEY_EQUAL`, `MDBX_TO_PAIR_EQUAL`, `MDBX_GET_BOTH_RANGE` on a single-value
  key — answers `MDBX_NOTFOUND` and leaves the cursor in one of three states, by the start position and the number of values: readable on
  the greater record, readable on the same key, or not readable. A readable record is writable with `MDBX_CURRENT` ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689)).
  - *The owner's direction (2026-12-07)*: a cursor that stays positioned after a failed seek is no problem by itself — the user got an error
    code; what must not happen is a state the user cannot predict, who knows neither the content of the table nor the structure of the tree;
    resetting on every `MDBX_NOTFOUND` is only partly justified, since it makes the user seek several times where one would do; a more
    precise and deeper analysis is required per operation.
  - *The work*: a table operation × start position × value count → state, measured with the harness of [cursor-mechanics.md](cursor-mechanics.md), as [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) asks; then one rule
    per operation for the owner's decision (§5); then the fix and its pins.
  - *Relations*: [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) (done, §2.6), [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669), [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691); the rows `GET_BOTH_RANGE` and `TO_PAIR_EQUAL` of the invariants table.

**Done**.

- [#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670) ([#736](https://github.com/Mithril-mine/libmdbx-devel/pull/736) closed without a merge; superseded by [#812](https://github.com/Mithril-mine/libmdbx-devel/pull/812)), [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687) ([#741](https://github.com/Mithril-mine/libmdbx-devel/pull/741)), [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694) ([#748](https://github.com/Mithril-mine/libmdbx-devel/pull/748)) — **Done**, landed on `master`; [#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688) — **Done** as well ([#763](https://github.com/Mithril-mine/libmdbx-devel/pull/763)). Beyond the
  merge, the `ChangeLog.md` entries are in place; the backports remain: [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687) exists on `stable` and `lts/0.13`, [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694) on `stable` — measured by the reporter.

### 2.3 Significant defects that carry no `bug` label

Three open issues describe a defect of the library and carry no label; the label makes an issue mandatory for the release, so each of the
three needs the owner's word — fix before v0.15.1, or ship with it open.

- [#692](https://github.com/Mithril-mine/libmdbx-devel/issues/692) — *the classic per-process locks drop a sibling's locks when a descriptor closes.* The two closes of a descriptor of the lock
  file without restoring the locks of an in-process sibling environment — the failure branch of the identity query in `lck_setup()`
  (`src/lck.c`) and `mdbx_env_delete()` — are fixed by [#865](https://github.com/Mithril-mine/libmdbx-devel/pull/865), merged 2026-12-13: both restore through the shared
  `lck_sibling_restore()`, and the deletion answers `MDBX_BUSY` while an environment of this process is open on the database. A concurrent
  first open of one database by two threads reaches these paths without the debug option that otherwise forbids two environments for one
  database in a process. From that moment a live process reads as dead for the others — its reader slots are reclaimable, a lock it holds
  is taken over. Preconditions: the classic locks (`fcntl(F_SETLK)`) — a build or a file system without the per-descriptor ones — and
  two environments, or two first opens, in one process. The comments of the issue add more facts — a window inside the restore that
  `lck_destroy()` performs today among them — and propose a structural cure: hand the descriptor over to the sibling and close it with
  the last environment. The refusal does not see an environment that runs without-lck (its lock file could not be opened); the dxb-close
  windows of the delete and of the failed-open cleanup are recorded in https://github.com/Mithril-mine/libmdbx-devel/issues/869.
  **Done** — the owner closed the issue with the merged [#865](https://github.com/Mithril-mine/libmdbx-devel/pull/865) on 2026-12-13.
- [#657](https://github.com/Mithril-mine/libmdbx-devel/issues/657) — *an unexpected `MDBX_KEYEXIST` from `mdbx_replace()` with `MDBX_CURRENT | MDBX_NODUPDATA | MDBX_NOOVERWRITE`* on a table
  with fixed-size duplicates, caught once in about 8.5 hours of the stochastic battery at storm scale; about 1,100 replays of the same
  configuration in quiet conditions never failed. The caller gets the error and the update is lost; the checker found the preserved
  file structurally consistent, which is an observation, not a proof that the committed state always stays so.
  Not diagnosed. The leading hypothesis is a stale cursor or page state after `cursor_del()` inside one call; the issue holds the
  hypothesis list and a resume protocol that starts with probes, not with another run. **Needs owner decision** (§5).
- [#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562) — *the writer-crash smoke scenario aborts by assertions in the POSIX-2001 locking* — the unlock of the writer lock answering
  `EPERM`, the commit-sync invariant — and the abort leaves a torn tree, which the checker that follows the scenario detected. Seen once
  in a Debug nightly, not reproduced locally; the locking auto-selection no longer picks this mode, except on Android ([#566](https://github.com/Mithril-mine/libmdbx-devel/pull/566)). Not diagnosed.
  **Needs owner decision** (§5).
- [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549) — *two Windows-only findings around the growth of a read-only mapping*, "major if confirmed": a reader may fail to begin
  after the writer grows the file, and a restored copy of the lock file combined with a two-opener race may admit a second coordination
  world. The confirmation instruments landed ([#574](https://github.com/Mithril-mine/libmdbx-devel/pull/574)); the issue waits for the runtime confirmation on a Windows host.
  **Needs owner decision** (§5).

The second repository — the amalgamated mirror, where users report — has one defect of the same kind:
[a data race in `mdbx_env_set_option()`](https://github.com/Mithril-mine/libmdbx/issues/379) on the three flags that mark an option as
set by the user (a ThreadSanitizer reproduction; a mitigation of one hunk is proposed there). The owner's answer of 2026-12-01: known, to
be fixed properly in v0.15.2. Not a v0.15.1 item by that decision; listed so that it is not lost between the two trackers.

### 2.4 Simple shortcomings — light, obvious edits

*The library*

- [#728](https://github.com/Mithril-mine/libmdbx-devel/issues/728) — two comments of `mdbx.h` promise what the code does not do: `mdbx_txn_renew()` and the reader lock; the recursive acquisition
  of the write-transaction lock. Documentation only. **Done** — [#759](https://github.com/Mithril-mine/libmdbx-devel/pull/759), merged 2026-12-08: the three places of the header are corrected; the
  sentences of `mdbx++/` repeat neither claim.
- [#729](https://github.com/Mithril-mine/libmdbx-devel/issues/729) — the `MDBX_BUSY` of the `FUTEX` locking: one description of the behavior and its reasons at the build option, short references
  at the functions — the owner's direction of 2026-12-07. Documentation only. **Done** — [#872](https://github.com/Mithril-mine/libmdbx-devel/pull/872), merged 2026-12-12.
- [#697](https://github.com/Mithril-mine/libmdbx-devel/issues/697) — `mdbx_env_defrag()` does not name the reached time limit when its last cycle crosses it; the unit that holds the library to
  its own comment failed in three CI cells. Evaluate the limit after the last cycle as well (`src/defrag.c`), or make the check independent
  of the speed of the host. **Done** — [#880](https://github.com/Mithril-mine/libmdbx-devel/pull/880), merged 2026-12-14 (`cb565f3371`).
- The fix of [#713](https://github.com/Mithril-mine/libmdbx-devel/issues/713) ([#725](https://github.com/Mithril-mine/libmdbx-devel/pull/725)) has no `ChangeLog.md` entry: `MDBX_FIRST_DUP`/`MDBX_LAST_DUP` after a delete kept the pending-delete
  state. One line under `Fixed`. **Done** — [#758](https://github.com/Mithril-mine/libmdbx-devel/pull/758), merged 2026-12-08.
- [#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551) — two leftovers of the C++ API: the length estimate of the Base64 encoder for a source of about 2 Gb wrapped at one character
  per line, and the ASCII mode of `slice::is_printable()` still counting the always-invalid lead bytes C0/C1 printable. **In progress** — the first
  is [#980](https://github.com/Mithril-mine/libmdbx-devel/pull/980), the second is [#984](https://github.com/Mithril-mine/libmdbx-devel/pull/984).
- [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) — the corrections of [cursor-mechanics.md](cursor-mechanics.md) and of the invariants table — three wrong rows, one wrong law, about forty statements, nine defects
  of the measuring harness — checked against the code and measured by the reporter, who offers a pull request. Mechanical but large;
  several rows change again when [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) and [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) are fixed. **Ready after those.**
- [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630) — "the table is absent in this transaction's snapshot": `mdbx_dbi_stat()` and `mdbx_get()` answer `MDBX_NOTFOUND`, the
  cursor and the table operations `MDBX_BAD_DBI`. Light to document once the owner says the split is intended. **Needs owner decision** (§5).

*The tests and CI*

- [#749](https://github.com/Mithril-mine/libmdbx-devel/issues/749) — `mechanics-measure` is killed by its 120 s limit in the `full` cells of the Windows nightly, which is red on six of the
  last eight nights; the same test takes from 0.34 s to 89 s between the cells that ran it on 2026-12-08. The first step is a timing per
  phase on a Windows runner. **Done** — [#888](https://github.com/Mithril-mine/libmdbx-devel/pull/888), merged 2026-12-12; it gated the release (§2.5).
- [#747](https://github.com/Mithril-mine/libmdbx-devel/issues/747) — the limit of the same test in the manifest is not calibrated. It cannot be lowered from the Linux measurement while [#749](https://github.com/Mithril-mine/libmdbx-devel/issues/749)
  stands. **Done** — closed by [#888](https://github.com/Mithril-mine/libmdbx-devel/pull/888), merged 2026-12-12 ([#857](https://github.com/Mithril-mine/libmdbx-devel/pull/857) closed without a merge).
- [#746](https://github.com/Mithril-mine/libmdbx-devel/issues/746) — no cell is guaranteed to run the complete golden contract of the cursor mechanics. **Ready.**
- [#730](https://github.com/Mithril-mine/libmdbx-devel/issues/730) — the soft runtime limit that the rules require at a heavy registration is exported by none; the CMake half is missing. The
  issue lists four traps of its implementation. **Ready.**
- [#607](https://github.com/Mithril-mine/libmdbx-devel/issues/607) — `ut_tools_load` compares the default size limit of two databases, which under AddressSanitizer depends on the RAM available
  when each `mdbx_load` starts; drop the `geometry=` and `mapsize=` lines from both sides of the comparison. **Done** — closed with its fix (`196737b1`).
- [#658](https://github.com/Mithril-mine/libmdbx-devel/issues/658) — the per-actor seed defect of the stochastic harness, taken apart on this tree: the seed an actor applies must be derived
  from its own space id into the stored config and applied at the actor's start (both halves were broken, and the per-actor stream
  changes as a result — deliberately, not as a ride-along); the `checkpoint()` "leak" premise does not hold here (the failed
  transaction is ended inside `mdbx_txn_checkpoint()`); the `serial_base()` stub is implemented with the cli-settable
  `--keygen.base`, so the serial space of the generated pairs is offset by the run's configuration. **Done** —
  [#874](https://github.com/Mithril-mine/libmdbx-devel/pull/874), merged 2026-12-14 (`ef19e03b4d`).
- [#731](https://github.com/Mithril-mine/libmdbx-devel/issues/731) — `create_and_open()` returns nothing, so a failed open leaves the test running. The owner's direction of 2026-12-07 gives the
  criterion — the variant with which the tests become simpler and more reliable; the issue recommends a returned result with `[[nodiscard]]`
  and 28 call sites rewritten. **Done** — closed as superseded: the owning-handles rework of [#813](https://github.com/Mithril-mine/libmdbx-devel/issues/813) rewrote those call sites across its
  commits, and `67037b7f` removed the primitive itself.
- [#732](https://github.com/Mithril-mine/libmdbx-devel/issues/732) — ten units carry their own child, pipe and `EINTR` handling; stand them on `tests/support/` — the owner's direction of
  2026-12-07: to be fixed. Mechanical, ten units. **In progress** — [#879](https://github.com/Mithril-mine/libmdbx-devel/pull/879), a draft.
- [#733](https://github.com/Mithril-mine/libmdbx-devel/issues/733), [#734](https://github.com/Mithril-mine/libmdbx-devel/issues/734) — the testing API cannot make a liveness probe or a wait fail, and two of its hooks exist for one locking flavor
  only. [#733](https://github.com/Mithril-mine/libmdbx-devel/issues/733) — **Done** — [#873](https://github.com/Mithril-mine/libmdbx-devel/pull/873), merged 2026-12-14 (`e0a54f8cd7`); [#734](https://github.com/Mithril-mine/libmdbx-devel/issues/734) — **Awaits design.**
- [#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722) — without an anchor, or on an error inside the orchestrator, the gate is a fixed list of cells that leaves out the two
  sanitizer cells and five Windows configurations. **Done** — [#807](https://github.com/Mithril-mine/libmdbx-devel/pull/807), merged 2026-12-08 (`90a191aa8`): the gate is the
  change-addressed gate plus `full`, the union of the profiles.
- [#750](https://github.com/Mithril-mine/libmdbx-devel/issues/750) — the 41 unit tests of the orchestrator are executed by no CI job and by no make target: a change of the orchestrator is checked
  by reading. **Done** — [#756](https://github.com/Mithril-mine/libmdbx-devel/pull/756), merged 2026-12-08; the `validate-config` job and `make test-ci-config` run the file. The fix landed
  before v0.15.1.
- [#693](https://github.com/Mithril-mine/libmdbx-devel/issues/693) — the leak of the System V semaphore sets: the guard names the leaked set and the actors close what they opened ([#726](https://github.com/Mithril-mine/libmdbx-devel/pull/726),
  [#727](https://github.com/Mithril-mine/libmdbx-devel/pull/727)); the issue waits for its owner to close it. **Owner's project.**
- [#561](https://github.com/Mithril-mine/libmdbx-devel/issues/561), [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613) — the boot flake of the Android emulator and the hang of the POSIX-1988 smoke scenario; the mitigations landed
  ([#571](https://github.com/Mithril-mine/libmdbx-devel/pull/571), [#616](https://github.com/Mithril-mine/libmdbx-devel/pull/616)). **Needs owner decision** (§5): close on a green streak.

*The documentation and the rules* — not release blockers

- [#717](https://github.com/Mithril-mine/libmdbx-devel/issues/717) — nothing checks the references of the engineering documentation: 13 dead links in `docs/engineering/README.md` and 7 dead
  pointers from the code. The links are a light edit once the owner picks the targets (§5); the check is a decision.
- [#715](https://github.com/Mithril-mine/libmdbx-devel/issues/715), [#718](https://github.com/Mithril-mine/libmdbx-devel/issues/718) — the size of `AGENTS.md`; the input of the first background round. **Needs owner decision.**
- [#684](https://github.com/Mithril-mine/libmdbx-devel/issues/684) — remove the `macos-xcode27` leg of the gate when the `macos-latest` label moves to macOS 27. Awaits the event.

### 2.5 The release of v0.15.1 — owner's project

The steps are those of [workflows.md](workflows.md) §6; the tracker adds what follows.

1. *A green line.* On 2026-12-08 the Linux, macOS, Android and code-graph nightlies of `master` are green for the five nights
   2026-12-04 … 12-08; the Windows nightly is red on six of the last eight — five times by [#749](https://github.com/Mithril-mine/libmdbx-devel/issues/749), once by [#697](https://github.com/Mithril-mine/libmdbx-devel/issues/697).
2. *Every `bug` issue* closed, or left open by the owner's word with the reason recorded (§2.2).
3. *The ChangeLog.* The section `v0.15.1 at a deep development stage` is in place and names the fixes of [#690](https://github.com/Mithril-mine/libmdbx-devel/issues/690), [#695](https://github.com/Mithril-mine/libmdbx-devel/issues/695), [#707](https://github.com/Mithril-mine/libmdbx-devel/issues/707) and
   [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710); on 2026-12-08 it lacked the entry for the landed fix of [#713](https://github.com/Mithril-mine/libmdbx-devel/issues/713) — landed since by [#758](https://github.com/Mithril-mine/libmdbx-devel/pull/758) — and for every open item of §2.2. At the release the date
   placeholder becomes the date and the summary sentence is read once more.
4. *The backports*, by the rule of 2026-11-04 — `stable` gets a fix when the bug exists in 0.14; `lts/0.13` only for data loss,
   corruption or security, and only where the code exists there. The reporters measured [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687), [#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688) and [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) on `stable` and
   `lts/0.13`, [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694) and [#696](https://github.com/Mithril-mine/libmdbx-devel/issues/696) on `stable`. The heads on 2026-12-08: `stable` `db7e798d` (v0.14.4-254), `lts/0.13` `44594eec`
   (v0.13.12-317). Since 2026-11-30 `stable` received one backport, a ChangeLog mark, and `lts/0.13` none; the fixes of December that
   are on `master` ([#690](https://github.com/Mithril-mine/libmdbx-devel/issues/690), [#695](https://github.com/Mithril-mine/libmdbx-devel/issues/695), [#707](https://github.com/Mithril-mine/libmdbx-devel/issues/707), [#713](https://github.com/Mithril-mine/libmdbx-devel/issues/713), [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710)) are on neither. The gaps of the backport audit of 2026-11-29 —
   `lts/0.13` without the fixes of [#301](https://github.com/Mithril-mine/libmdbx-devel/issues/301), [#304](https://github.com/Mithril-mine/libmdbx-devel/issues/304), [#305](https://github.com/Mithril-mine/libmdbx-devel/issues/305), [#326](https://github.com/Mithril-mine/libmdbx-devel/issues/326) and [#327](https://github.com/Mithril-mine/libmdbx-devel/issues/327); `stable` without those of [#80](https://github.com/Mithril-mine/libmdbx-devel/issues/80) and [#159](https://github.com/Mithril-mine/libmdbx-devel/issues/159) —
   are named by no commit of `lts/0.13` since 2026-11-27 and of `stable` since 2026-11-28.
5. *Tag, `make dist`, `make release-assets`, publish* — the owner's, per [workflows.md](workflows.md) §6.

### 2.6 Done since the previous state of 2026-11-30

So that nothing is done twice; all on `master`.

- *The refactoring of the tests*, completed — the primitives of `tests/support/` and the multi-unit binaries: [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656) closed with [#664](https://github.com/Mithril-mine/libmdbx-devel/pull/664)
  (merged 2026-11-30) and [#673](https://github.com/Mithril-mine/libmdbx-devel/pull/673), [#676](https://github.com/Mithril-mine/libmdbx-devel/pull/676), [#678](https://github.com/Mithril-mine/libmdbx-devel/pull/678), [#679](https://github.com/Mithril-mine/libmdbx-devel/pull/679), [#680](https://github.com/Mithril-mine/libmdbx-devel/pull/680), [#681](https://github.com/Mithril-mine/libmdbx-devel/pull/681); the uniform names of the test units ([#655](https://github.com/Mithril-mine/libmdbx-devel/issues/655), [#663](https://github.com/Mithril-mine/libmdbx-devel/pull/663))
  had landed on 2026-11-29.
- *The coverage pipeline* — [#660](https://github.com/Mithril-mine/libmdbx-devel/issues/660), [#661](https://github.com/Mithril-mine/libmdbx-devel/issues/661) and [#662](https://github.com/Mithril-mine/libmdbx-devel/issues/662) ([#686](https://github.com/Mithril-mine/libmdbx-devel/pull/686)): the Windows coverage export is a real measurement.
- *The cursor mechanics* — the measurement, the states and the laws ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665)), and the fixes it led to: [#690](https://github.com/Mithril-mine/libmdbx-devel/issues/690) ([#712](https://github.com/Mithril-mine/libmdbx-devel/pull/712)), [#695](https://github.com/Mithril-mine/libmdbx-devel/issues/695)
  ([#704](https://github.com/Mithril-mine/libmdbx-devel/pull/704)), [#707](https://github.com/Mithril-mine/libmdbx-devel/issues/707) ([#708](https://github.com/Mithril-mine/libmdbx-devel/pull/708)), [#713](https://github.com/Mithril-mine/libmdbx-devel/issues/713) ([#725](https://github.com/Mithril-mine/libmdbx-devel/pull/725)), [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710) ([#720](https://github.com/Mithril-mine/libmdbx-devel/pull/720)),
  and the past-the-end seek normalization of [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) ([#859](https://github.com/Mithril-mine/libmdbx-devel/pull/859)): a fresh cursor's `MDBX_SET_RANGE` miss past the end parked the last record readable and writable, while the positioned one's fast path parked the unreadable past-the-end slot; the seek now ends in that slot on every search path, pinned by the issue's unit. The estimate-layer answers shifted with it to the positioned ones' (−1/−2/ENODATA), and the known `estimate-past-end-dual-response` gap stays — the sign/magnitude contract of the distance/estimate answers past the end is recorded nowhere. The backports to `stable` and `lts/0.13` remain.
- *The locking* — the `FUTEX` flavor for macOS 14.4+ ([#675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)), the process-liveness byte ([#682](https://github.com/Mithril-mine/libmdbx-devel/pull/682)), the reclamation of the System V
  semaphore sets on a failed open and of the leaked ones ([#666](https://github.com/Mithril-mine/libmdbx-devel/pull/666), [#667](https://github.com/Mithril-mine/libmdbx-devel/pull/667), [#726](https://github.com/Mithril-mine/libmdbx-devel/pull/726), [#727](https://github.com/Mithril-mine/libmdbx-devel/pull/727)).
- *The texts and the rules* — the interrelations cycle and the background round ([#714](https://github.com/Mithril-mine/libmdbx-devel/pull/714)), the full links to issues everywhere ([#716](https://github.com/Mithril-mine/libmdbx-devel/pull/716),
  [#737](https://github.com/Mithril-mine/libmdbx-devel/pull/737), [#738](https://github.com/Mithril-mine/libmdbx-devel/pull/738)), the wording of `mdbx.h` for [#671](https://github.com/Mithril-mine/libmdbx-devel/issues/671), [#672](https://github.com/Mithril-mine/libmdbx-devel/issues/672) and [#677](https://github.com/Mithril-mine/libmdbx-devel/issues/677) ([#740](https://github.com/Mithril-mine/libmdbx-devel/pull/740), [#742](https://github.com/Mithril-mine/libmdbx-devel/pull/742), [#745](https://github.com/Mithril-mine/libmdbx-devel/pull/745)), the rules of the test
  suite ([#706](https://github.com/Mithril-mine/libmdbx-devel/pull/706)).

## 3. Next: the test environment — owner's project

Install a hypervisor and move the current host into a virtualized environment. This makes development safe — risky and destructive testing
stops touching the working host — and opens local testing on Windows, FreeBSD, possibly macOS, and other platforms; it also unblocks the
verification tails that need real-platform confirmation (§4). The step plan is the owner's.

## 4. After v0.15.1: stage 1 continues

- **Component tests for the modules without a dedicated test** — test-only work against the public and testing APIs; by the owner's order it
  starts after the transition, though it does not depend on it: audit, coherency, dpl, gc-get, histogram, node, page-get, page-ops, refund,
  rthc, spill, tree-ops, tree-search, txn-ro, dml, cursor-setup, api-cold, api-extra, api-misc, chk-report; partially covered today:
  mvcc-readers, utils.
- **Line-coverage gaps** (Linux cell, run of 2026-11-29; the Windows reports became usable on 2026-12-02 and their per-module numbers were
  not read for this edition): engine C modules at 81.1% of lines overall, 40 of the 62 modules below 85% (by the exact rate; four of them
  sit at 84.5–84.9%) — `audit.c` 0%, `utils.c` 51%,
  `coherency.c` 53%, `logging_and_debug.c` 58%, `api-range-estimate.c` 61%, `page-get.c` 66%, `api-opts.c` 68%; osal at 67%. Proposed
  orientation: every engine C module at ≥85% lines on the Linux cell — a proposal; the numbers are the owner's to set.
- **Verification tails that become locally reproducible** — today only a Windows CI cell can run them; after the transition a local VM makes
  them routine: [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549) (the Windows read-only mapping findings, pending their runtime confirmation) and [#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552) (the Windows read-only
  test coverage; its tools round-trip-fuzz half has landed).
- The remaining leg of [#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) (the commit-durability and crash-recovery test program) — **Awaits design**: its lck-less single-gate leg
  waits for the [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401) design.
- [#610](https://github.com/Mithril-mine/libmdbx-devel/issues/610) — a `CreateProcess`-driven driver for the multi-actor crash corpora on Windows. **Ready** — a large unit of test-only work.
- [#733](https://github.com/Mithril-mine/libmdbx-devel/issues/733), [#734](https://github.com/Mithril-mine/libmdbx-devel/issues/734) — the hooks of the testing API for every locking flavor. [#733](https://github.com/Mithril-mine/libmdbx-devel/issues/733) — **Done** — [#873](https://github.com/Mithril-mine/libmdbx-devel/pull/873), merged 2026-12-14 (`e0a54f8cd7`);
  [#734](https://github.com/Mithril-mine/libmdbx-devel/issues/734) — **Awaits design.**
- [#751](https://github.com/Mithril-mine/libmdbx-devel/issues/751) — the counts of the cells are written by hand in five places and checked nowhere; one place, or a check in `check-structure`. **Ready.**
- [#752](https://github.com/Mithril-mine/libmdbx-devel/issues/752) — the policy of the checking builds is stated and not checked: the exceptions become a field of a cell and `check-structure`
  fails a test-running cell that neither carries the option nor has the field. **Ready.**
- [#753](https://github.com/Mithril-mine/libmdbx-devel/issues/753) — no Linux cell of the gate builds the engine per source: a `static` definition behind an `MDBX_INTERNAL` declaration reaches
  `master` with a green gate and shows at the weekly run at the earliest. **Needs owner decision** (§5).
- [#755](https://github.com/Mithril-mine/libmdbx-devel/issues/755) — no check of the license header of the files of the test suite; the wrong line of thirteen files was caught by the owner. **Ready**
  for its first two points; the third is the owner's word (§5).
- [#195](https://github.com/Mithril-mine/libmdbx-devel/issues/195) (an internal PCH for `src/internals.h` consumers) — **Awaits design** at the stage-3 C++ porting, which defines the interfaces
  such a PCH would wrap.
- **The probe-bus hits readers** — the shared `mdbx_tst::site_hits()` lives in `tests/ut/probe-ctl.h++`
  ([#865](https://github.com/Mithril-mine/libmdbx-devel/pull/865)); `mapsize-fail-remap-gh0334.c++`, `dupfix_multiple.c++` and the fallocate special
  build `fallocate-copy-gh0320.c++` are migrated. The local
  parsers of the same query reply remain in `copy-create-direct-gh0331.c++`,
  `copy-range-fallback-gh0327.c++`, `copy-renew-ousted-gh0337.c++`, `stub-write-errors-gh0203.c++` (the `t_issues-probes` merged cluster carries the per-target
  `MDBX_PROBES` define since the nested-loose-count-gh0067 registration
  ([#1062](https://github.com/Mithril-mine/libmdbx-devel/pull/1062)) - its members migrate without a registration change) and in `reader-lock-failure-gh0332.c++`, `remap-suspend-failure-gh0333.c++`,
  `meta-undo-fault-injection-gh0882.c++` - each migrates where its target carries the define. **Ready.**

## 5. Owner's decision queue

The queue is the agents' ledger: the owner does not read this document, so every question here reaches the owner
through its issue or a report, and a row records what was asked and where.

States re-checked on 2026-12-14; the recommendations are the agent's proposals. Resolved since the previous state: [#55](https://github.com/Mithril-mine/libmdbx-devel/issues/55) closed on
2026-12-07; the owner answered the questions of [#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722) on 2026-12-07; [#750](https://github.com/Mithril-mine/libmdbx-devel/issues/750) closed after the merged [#756](https://github.com/Mithril-mine/libmdbx-devel/pull/756), and
[#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722) with the merged [#807](https://github.com/Mithril-mine/libmdbx-devel/pull/807) — the union of the profiles (`90a191aa8`); [#696](https://github.com/Mithril-mine/libmdbx-devel/issues/696) closed with the merged [#856](https://github.com/Mithril-mine/libmdbx-devel/pull/856) (`81911e67a`);
[#692](https://github.com/Mithril-mine/libmdbx-devel/issues/692) closed by the owner with the merged [#865](https://github.com/Mithril-mine/libmdbx-devel/pull/865) on 2026-12-13; [#754](https://github.com/Mithril-mine/libmdbx-devel/issues/754) closed with the gitignore commit (`9d051346`);
[#731](https://github.com/Mithril-mine/libmdbx-devel/issues/731) closed as superseded — the owning-handles rework of [#813](https://github.com/Mithril-mine/libmdbx-devel/issues/813) rewrote the call sites across its commits and removed the primitive with `67037b7f`;
[#607](https://github.com/Mithril-mine/libmdbx-devel/issues/607) closed with its fix (`196737b1`); [#697](https://github.com/Mithril-mine/libmdbx-devel/issues/697) closed with the merged
[#880](https://github.com/Mithril-mine/libmdbx-devel/pull/880) — the limit is evaluated after the last cycle (`cb565f3371`).

| Item | Question for the owner | Agent's recommendation (a proposal) |
| --- | --- | --- |
| [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674), [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689), [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) | Which state follows a failed exact-match seek, per operation; one past-the-end state or three? | The per-operation analysis first, on the measuring harness. One rule to hold in every row: after a failed seek `MDBX_GET_CURRENT` and `mdbx_cursor_put(MDBX_CURRENT)` agree — a record is readable and writable, or neither. For [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689): the seek-miss encoding landed unified in [#859](https://github.com/Mithril-mine/libmdbx-devel/pull/859) — one past-the-end slot for the seek paths; the number of the past-end states (the raw-step `Xb`/`Xv` exceptions remain) waits for the owner's verdict. |
| [#657](https://github.com/Mithril-mine/libmdbx-devel/issues/657) | A hunt with probes before the release, or ship with it open? | Ship with it open and say so in the release notes; hunt after the checks of `stable` and `lts/0.13` end — the storm loads the host. |
| [#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562) | Does the non-robust POSIX-1988/2001 family block the release? | No: state it as a limitation of the two modes, which the auto-selection avoids, except 2001 on Android and 1988 on Solaris/SVR4 and Haiku. |
| [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549) | Did the Windows confirmation of the two findings run? | Run the reproducer on a Windows host before the release; "major if confirmed" should not be shipped unconfirmed. |
| The backports (§2.5) | Who backports the fixes of §2.2 to `stable` and `lts/0.13`, and are the gaps of the audit of 2026-11-29 still to be closed? | One agent per line, after the fixes land on `master`; the gaps of the audit first — they are of the data-loss class on `lts/0.13`. |
| [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630) | Is the two-code split for an absent table intended? | Document it in `mdbx.h` now; a normalization waits for stage 2. |
| [#753](https://github.com/Mithril-mine/libmdbx-devel/issues/753) | The engine built per source by a Linux cell of the gate (A), a lint over `src/` (B), or both? | A, as the issue recommends: it closes the hole itself, not one class of it. |
| [#755](https://github.com/Mithril-mine/libmdbx-devel/issues/755) | Must the sources of the test suite that carry no license sentence today get it? | Yes, in one mechanical change, once the check of the first two points exists. |
| [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617) | May the logging rework start before stage 2 opens? | Split it: the multi-actor per-actor sinks are stage-1 test infrastructure; the library DEBUG path waits for stage 2. |
| [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613), [#561](https://github.com/Mithril-mine/libmdbx-devel/issues/561) | Close the two on their mitigations? | Close on a green streak of the nightlies. |
| [#717](https://github.com/Mithril-mine/libmdbx-devel/issues/717) | The targets of the dead links, and a CI check for the references? | Drop the rows of the deleted documents, point the rest at the living ones, and add a link check of `docs/engineering` to CI. |
| [#715](https://github.com/Mithril-mine/libmdbx-devel/issues/715), [#718](https://github.com/Mithril-mine/libmdbx-devel/issues/718) | As filed: the size of `AGENTS.md`; the input of the first background round. | As filed. |
| [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221) | Detect network shares, document the boot-id semantics, or add an option? | Document first; a detection option needs a reproduction that CI cannot provide. |
| [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53) | Which API form releases the page cache on close — a flags-carrying close variant or an option? | Defer to the options and API design of stage 3; no form is chosen before that. |
| [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54) | Memory-limit awareness: an opt-in ex-function or default-on with opt-out? | The explicit opt-in form: a default-on change would alter existing behavior. |
| [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401) | Which lck-less scheme — start-gating or commit-time drain? | Decide first; the remaining leg of [#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) depends on it. |
| [#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424) | Scope confirmation: the per-transaction mapped-base pointer and the cursor-stack correction. | Confirm the scope at stage-2 opening; the cursor-stack part may grow the estimate. |
| [#397](https://github.com/Mithril-mine/libmdbx-devel/issues/397) | Stage assignment: the batch API or the stage-3 cursor dispatching? | Assign at the stage-3 design; the dispatch point decides the shape. |
| [#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135) | The RAII/lifetime and safe-close design for the C++ wrappers. | Design together with the stage-3 PIMPL/internal-API work. |
| The cursor contract | The keep / change / ask marks on the measured tables ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665)). | Decide on the tables of [cursor-mechanics.md](cursor-mechanics.md); the fixes of [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674), [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) and [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) settle the rows of the exact-match and past-the-end states first. |
| The review rule of 2026-11-04 | A fuzz or stress run for a CRITICAL fix or a change in cursor, transaction or error-path state — a standing rule? The two reviews: the owner's direction of 2026-12-10 gives two reviewer subagents in turn ([`skynet/fix-review-cycle.md`](../../skynet/fix-review-cycle.md)); the scope of the cycle and the independence of the second review are put to the owner in the pull request that adds that document, [#825](https://github.com/Mithril-mine/libmdbx-devel/pull/825). | Adopt the fuzz or stress run; the condition that asks for it is also a workable definition of the engine's core functionality for the two reviews of the cycle. Until then the agents apply it on their own. |
| [#398](https://github.com/Mithril-mine/libmdbx-devel/issues/398) | Interruptible lock waits and lock-event notifications: the design and a stage slot. | No slot in the current stage; revisit at stage 4. |

## 6. Later stages

Open issues relating to roadmap stages 2–4, to open design questions, and to items outside the numbered stages (all open on 2026-12-08):

- [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617) (stage 2) — logging rework: non-blocking logging with per-actor sinks for the library DEBUG path and the multi-actor test framework.
- [#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424) (stage 2) — initialize the per-transaction mapped-base pointer for all transaction types and form page addresses through it.
- [#735](https://github.com/Mithril-mine/libmdbx-devel/issues/735) (stage 2, after v0.15.1 by its title) — the locking-flavor conditionals of the engine: the inventory and the target (osal, `options.h`,
  atomics, the degenerate cases).
- [#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135) (stage 3) — C++ wrappers lifetime and RAII: object interlinks and safe close semantics.
- [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54) (stage 3) — make `mdbx_get_sysraminfo()` aware of the process's memory limit (Linux cgroups, Windows job objects).
- [#397](https://github.com/Mithril-mine/libmdbx-devel/issues/397) (stage 4) — a dedicated multi-value batch API for get/put, with batches starting at the current inner-cursor position.
- [#698](https://github.com/Mithril-mine/libmdbx-devel/issues/698) (not assigned to a stage in this edition; the owner named 0.16.x) — polling in a helper thread or the application's own event loop,
  with reactor/proactor integration.
- [#719](https://github.com/Mithril-mine/libmdbx-devel/issues/719) (not assigned to a stage in this edition) — compute and verify a signature of the significant part of the meta page.
- [#402](https://github.com/Mithril-mine/libmdbx-devel/issues/402) (not assigned to a stage in this edition) — actualize the locking auto-selection: a matrix of what the current releases of the target
  platforms provide; the fallback to System V instead of POSIX-2001 landed ([#566](https://github.com/Mithril-mine/libmdbx-devel/pull/566)), the systematic re-validation remains.
- [#398](https://github.com/Mithril-mine/libmdbx-devel/issues/398) (design; outside the numbered stages) — lock waits cannot be interrupted on any locking mechanism; interruption support and
  lock-event notifications are wanted.
- [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401) (design) — enabling rw transactions in the lck-less mode requires the single-gate discipline and the MVCC pre-commit-readers drain
  principle.
- [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221) (outside the stages) — whether to ignore the boot-id semantics for databases on remote/network shares.
- [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53) (outside the stages) — opt-in release of the data file's page cache when the last user closes the environment.
- [#45](https://github.com/Mithril-mine/libmdbx-devel/issues/45) (outside the stages, help wanted) — support for Haiku OS.

## 7. Tracker hygiene

As of 2026-12-08 (states via the GitHub API):

- **Labels**: 61 open issues at the end of 2026-12-08 — 7 `bug`, 14 `enhancement`, 1 `help wanted`, 40 without a label. The owner's rule of 2026-12-08 makes the `bug`
  label the list of the mandatory fixes, and four open defects of the library carry none ([#692](https://github.com/Mithril-mine/libmdbx-devel/issues/692), [#657](https://github.com/Mithril-mine/libmdbx-devel/issues/657), [#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562), [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549)); a small
  stable label set would let the tracker itself answer "what is a defect".
- **Campaign-era identifiers in titles**: [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549), [#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551) and [#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552) carry verification-campaign identifiers in their titles instead of
  expressive slugs. [AGENTS.md](../../AGENTS.md), `@anchor:agents-md-campaign-findings` permits session-scoped identifiers inside GitHub issues; the observation is about form — titles read better as slugs.
- **Assigned, without movement**: `erthink` holds [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53) and [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54) — the owner's own questions, awaiting the owner's call on the API
  shape. `skynetdqdkfa` holds twelve issues, the account of every agent session; several of them wait on owner input (§5) rather than on
  work ([#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617), [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221), [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613), [#693](https://github.com/Mithril-mine/libmdbx-devel/issues/693), [#657](https://github.com/Mithril-mine/libmdbx-devel/issues/657)), and [#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670), [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687) and [#694](https://github.com/Mithril-mine/libmdbx-devel/issues/694) are held by the sessions of their pull
  requests. An
  issue filed during the day may be missing from this edition: the tracker gained nine issues on 2026-12-08, seven of them while these
  documents were being written.
- **Two repositories, overlapping numbers**: the development repository and the amalgamated mirror ([`Mithril-mine/libmdbx`](https://github.com/Mithril-mine/libmdbx))
  number their issues independently; the mirror has four open issues, one of them a defect without a label (§2.3). An issue is therefore
  named by its full link, never by its number alone.

First edition, 2026-11-29; refreshed 2026-11-30, 2026-12-08 and 2026-12-14.
