# Backlog

> The operational plan complementing [roadmap.md](roadmap.md). State as of
> **2026-11-30**; issue and PR states were re-checked against the tracker on
> that date. Decisions belong to the owner; agent recommendations below are
> proposals. First edition, 2026-11-29; refreshed 2026-11-30.

## 1. How to read

- **Ready** — an agent may take the item within the standing rules
  ([AGENTS.md](../../AGENTS.md), [tests/AGENTS.md](../../tests/AGENTS.md)).
- **Needs owner decision** — the owner rules on a gate first.
- **Awaits design** — an open design choice defines the shape of the work.
- **In progress** — taken by an agent; the pull request is named.
- **Done** — landed on `master`.
- **Owner's project** — planned and driven by the owner personally.

Every item names its roadmap stage and the condition that makes it ready.

## 2. Now: the hot items before the test-environment transition

The owner's nearest plan (2026-11-29), close to the owner's wording: do some tests
refactoring (§2.1); finish the preparation of the v0.15.1 release and the
works and issues that do not require the new test environment (§2.2, §2.3);
then update the test environment — install a hypervisor and move the current
host into a virtualized environment, which makes development safe and allows
local testing on Windows, FreeBSD, possibly macOS, and so on (§3). After
that, return to the stage-one plan: coverage and test infrastructure (§4).
The key point is the hypervisor installation and the host migration: a very
large and long job that opens new capabilities — therefore the hot items that
do not require this transition are done first, and the work continues with
the new resources afterwards.

### 2.1 Tests refactoring — stage 1; the owner's first item

- [#655](https://github.com/Mithril-mine/libmdbx-devel/issues/655) — one
  uniform, self-describing slug per test unit across the three accounting
  surfaces: the ctest name, the GoogleTest suite and the CMake target. **Done**:
  the rename landed on 2026-11-29
  ([#663](https://github.com/Mithril-mine/libmdbx-devel/pull/663)) and the issue is closed.
- [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656) — a
  `tests/support/` library of test primitives and fixtures, deduplication of
  the copied patterns (≈18% of the test corpus by the issue's own audit), and
  fewer test binaries; source files are renamed once, here, to the slug
  scheme above. **In progress**: the `api` pilot is open as a draft
  ([#664](https://github.com/Mithril-mine/libmdbx-devel/pull/664)); the plan carries a fidelity gate per pull request.

### 2.2 v0.15.1 release preparation — owner's project

[ChangeLog.md](../../ChangeLog.md) already carries the `v0.15.1 at a deep
development stage` section: a hardening and refinement release — data-safety
and corruption-resistance fixes throughout the engine, faster and safer
commits on Windows, a cleaner C++ API, and a new documentation site with a
textbook. The remaining steps before the release are not itemized in the
tracker yet: no open issue mentions 0.15.1 (tracker search, 2026-11-29).

### 2.3 Work that does not need the new environment — stage 1

Coverage-pipeline defects (filed 2026-11-29; **Ready** — tooling under `skynet/` and the CI workflows):

- [#660](https://github.com/Mithril-mine/libmdbx-devel/issues660) — the Windows report converter writes only the executed lines and never
  emits the `DA:<line>,0` records, so every downstream consumer reads the Windows
  report as fully covered — the last one reached codecov.io with a green
  upload step;
- [#661](https://github.com/Mithril-mine/libmdbx-devel/issues661) — the coverage map is taken from a single test executable: 33 of the
  82 engine modules are missing from the map, so the Windows numbers are partial;
- [#662](https://github.com/Mithril-mine/libmdbx-devel/issues662) — the mingw coverage cell produces an empty report while running 48
  tests; only the "codecov guard" step stopped an empty upload.

Documentation debts:

- [workflows.md](workflows.md) prescribes `make doxygen`, but the target does
  not exist; the real check is `make test-doxygen`. **Ready.**
- `tests/ci/check-clang-format.sh` cites AGENTS.md §7 for the formatting
  rule; the rule lives in §8.1. **Ready.**
- `tests/select-tests.sh` defaults to the `origin/devel` base (often absent)
  and does not search the `@cmake-ninja-build` tree, which AGENTS.md §9.1
  names canonical. **Ready.**
- 22 broken relative links in this directory (2026-11-29): 13 in the index
  [README.md](README.md) and 9 in [workflows.md](workflows.md),
  [build.md](build.md), [debugging-methodology.md](debugging-methodology.md)
  and [test-scenarios.md](test-scenarios.md). The targets are deleted documents
  (the former coverage and tech-debt inventories) or documents present only in
  a side branch. **Needs owner decision** — retarget or delete; then a
  mechanical fix.
- **Backport audit for `stable` and `lts/0.13`** — done on 2026-11-29 over the
  82 closed issues of the triage, by three signals (a commit naming the issue,
  a ChangeLog link, a regression test file) and by the code of the fixes.
  `lts/0.13` lacks the fix of three CRITICAL cursor defects
  ([#301](https://github.com/Mithril-mine/libmdbx-devel/issues/301), [#304](https://github.com/Mithril-mine/libmdbx-devel/issues/304), [#305](https://github.com/Mithril-mine/libmdbx-devel/issues/305): 7 of 56 distinctive lines
  present), of [#327](https://github.com/Mithril-mine/libmdbx-devel/issues/327) and of [#326](https://github.com/Mithril-mine/libmdbx-devel/issues/326), and carries no
  issue-named regression test. `stable` lacks the October fixes of the System V
  key collisions ([#80](https://github.com/Mithril-mine/libmdbx-devel/issues/80), [#159](https://github.com/Mithril-mine/libmdbx-devel/issues/159)). **Owner's project** — both
  lines are being verified (2026-11-29/30). The rule of 2026-11-04: `stable`
  gets a fix when the bug exists in 0.14; `lts/0.13` only for data loss,
  corruption or security, and only where the code exists there.
- [CONTRIBUTING.md](../../CONTRIBUTING.md) prescribes Conventional Commits
  (`feat:`/`fix:`/…), while the actual history uses `area: full sentence.`
  subjects and types beyond that list. Aligning the document with the real
  style is the owner's call. **Needs owner decision.**

### 2.4 API contracts — stage 1; a continuing direction

- **Cursor contract** — the `contract/cursor` branch (2026-11-14) holds the
  first draft with all 438 cases and the `MDBX_SET` family measured: 20 keep,
  11 change, 9 ask, and eleven disagreements between `mdbx.h` and the code
  listed (relative moves after a reset, the meaning of `mdbx_cursor_eof()`, the
  state after a delete, the `MDBX_APPEND` error code, the parent's cursors
  during a nested transaction, the "after, excluding" actions of a new cursor,
  among others). A follow-up measures the full operation matrix on current
  `master` — all 37 cursor operations against 30 starting states — and
  describes the mechanics as eight laws with transition tables
  ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665), draft). **Needs owner decision** — the keep / change / ask
  marks and the disagreements, on the measured tables. **Ready after the
  decisions** — documentation in `mdbx.h` and regression tests that enforce
  the approved rules.
- **Failure-model contract** — which errors end a transaction or an environment. Not started. **Awaits design.**
- **API contract** — the fifteen minor deviations were fixed ([#319](https://github.com/Mithril-mine/libmdbx-devel/issues/319)); the rest follows the cursor method.
  **Ready** once the cursor contract has settled the method.
- **The C++ wrappers contract** — with the internal interfaces of stage 3 ([#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135)). **Awaits design.**
- **Review rule (proposal of 2026-11-04)** — a CRITICAL fix, or any fix in cursor, transaction or error-path
  state, gets two independent reviews and a fuzz or stress run before merge. **Needs owner decision** — whether it
  becomes the standing rule.

## 3. Next: the test environment — owner's project

Install a hypervisor and move the current host into a virtualized
environment. This makes development safe — risky and destructive testing
stops touching the working host — and opens local testing on Windows,
FreeBSD, possibly macOS, and other platforms; it also unblocks the
verification tails that need real-platform confirmation (§4). The step plan
is the owner's.

## 4. After the transition: stage 1 continues

- **Component tests for the modules without a dedicated test** — test-only
  work against the public and testing APIs; by the owner's order it starts
  after the transition, though it does not depend on it: audit, coherency,
  dpl, gc-get, histogram, node, page-get, page-ops, refund, rthc, spill,
  tree-ops, tree-search, txn-ro, dml, cursor-setup, api-cold, api-extra,
  api-misc, chk-report; partially covered today: mvcc-readers, utils.
- **Line-coverage gaps** (Linux cell, run of 2026-11-29; the Windows reports
  are unusable until §2.3 is fixed): engine C modules at 81.1% lines overall,
  36 of 62 modules below 85% — `audit.c` 0%, `utils.c` 51%, `coherency.c`
  53%, `logging_and_debug.c` 58%, `api-range-estimate.c` 61%, `page-get.c`
  66%, `api-opts.c` 68%; osal at 67%. Proposed orientation: every engine C
  module at ≥85% lines on the Linux cell — a proposal; the numbers are the
  owner's to set.
- **Verification tails that become locally reproducible** — today only a
  Windows CI cell can run them; after the transition a local VM makes them
  routine: [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549)
  (Windows RDONLY mapping-growth findings need runtime confirmation on a real
  Windows host) and [#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552)
  (the Windows RDONLY test coverage; its tools round-trip-fuzz half has
  landed).
- The remaining leg of [#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564)
  (the commit-durability and crash-recovery test program) — **Awaits
  design**: its lck-less single-gate leg waits for the
  [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401) design.
- [#195](https://github.com/Mithril-mine/libmdbx-devel/issues/195) (an
  internal PCH for `src/internals.h` consumers) — **Awaits design** at the
  stage-3 C++ porting, which defines the interfaces such a PCH would wrap.

## 5. Owner's decision queue

States re-checked on 2026-11-29; recommendations are the agent's proposals.
Resolved since the survey: [#519](https://github.com/Mithril-mine/libmdbx-devel/issues/519)
closed, and PRs [#648](https://github.com/Mithril-mine/libmdbx-devel/pull/648)
and [#649](https://github.com/Mithril-mine/libmdbx-devel/pull/649) merged, on
2026-11-29.

| Item | Question for the owner | Agent's recommendation (a proposal) |
| --- | --- | --- |
| [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630), cross-cutting | Is the `MDBX_NOTFOUND` vs `MDBX_BAD_DBI` split per function intentional, and which way to resolve it? | Document the current behavior now; any normalization rides the stage-2 refactoring. |
| [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617), stage 2 (test side stage 1) | May the logging rework start before stage 2 opens? | Split it: the multi-actor per-actor sinks are stage-1 test infrastructure; the library DEBUG path waits for stage 2. |
| [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613), stage 1 | Close once the nightlies confirm the interim fix, or keep until the logging rework? | Close on a green nightly streak; the structural remainder lives in [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617). |
| [#607](https://github.com/Mithril-mine/libmdbx-devel/issues/607), stage 1 | Does commit 45ef080e, landed without referencing the issue, close it? | Re-verify on the ASan scope and close with the commit referenced. |
| [#561](https://github.com/Mithril-mine/libmdbx-devel/issues/561), stage 1 | The emulator boot flake has been quiet since the retry path; keep the issue open? | Keep under nightly observation and close after a green streak. |
| [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221), outside the stages | Detect network shares, document the boot-id semantics, or add an option? | Document first; a detection option needs a reproduction that CI cannot provide. |
| [#55](https://github.com/Mithril-mine/libmdbx-devel/issues/55), outside the stages | The defrag use-case question is unanswered; the tactical part already landed. | Close as answered: the reporter has not replied for seven weeks and the tactical part has landed; the defrag direction is a separate decision. |
| [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53), outside the stages | Which API form releases the page cache on close — a flags-carrying close variant or an option? | Defer to the options and API design of stage 3; no form is chosen before that. |
| [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54), stage 3 | Memory-limit awareness: an opt-in ex-function or default-on with opt-out? | The explicit opt-in form: a default-on change would alter existing behavior. |
| [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401), design | Which lck-less scheme — start-gating or commit-time drain? | Decide first; the remaining leg of [#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564) depends on it. |
| [#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424), stage 2 | Scope confirmation: the per-transaction mapped-base pointer and the cursor-stack correction. | Confirm the scope at stage-2 opening; the cursor-stack part may grow the estimate. |
| [#397](https://github.com/Mithril-mine/libmdbx-devel/issues/397), stage 4 or 3 | Stage assignment: the batch API or the stage-3 cursor dispatching? | Assign at the stage-3 design; the dispatch point decides the shape. |
| [#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135), stage 3 | The RAII/lifetime and safe-close design for the C++ wrappers. | Design together with the stage-3 PIMPL/internal-API work. |
| The cursor contract | The keep / change / ask marks and the disagreements between `mdbx.h` and the code, on the measured tables. | Decide on the tables of the full measurement ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665)); for the change rows of the `MDBX_SET` family one rule: when nothing is found at or after the key, the cursor is past the end. |
| The review rule of 2026-11-04 | Two independent reviews and a fuzz or stress run for a CRITICAL fix or a change in cursor, transaction or error-path state — a standing rule? | Adopt it; it is also a workable definition of the engine's core functionality for the two-reviewer rule. |
| [#398](https://github.com/Mithril-mine/libmdbx-devel/issues/398), design, outside the stages | Interruptible lock waits and lock-event notifications: the design and a stage slot. | No slot in the current stage; revisit at stage 4. |

## 6. Later stages

Open issues relating to roadmap stages 2–4, to open design questions, and to
items outside the numbered stages (all OPEN as of 2026-11-29):

- [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617) (stage 2) — logging rework: non-blocking logging with per-actor sinks for the library DEBUG path and the multi-actor test framework.
- [#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424) (stage 2) — initialize the per-transaction mapped-base pointer for all transaction types and form page addresses through it.
- [#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135) (stage 3) — C++ wrappers lifetime and RAII: object interlinks and safe close semantics.
- [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54) (stage 3) — make `mdbx_get_sysraminfo()` aware of the process's memory limit (Linux cgroups, Windows job objects).
- [#397](https://github.com/Mithril-mine/libmdbx-devel/issues/397) (stage 4) — a dedicated multi-value batch API for get/put, with batches starting at the current inner-cursor position.
- [#398](https://github.com/Mithril-mine/libmdbx-devel/issues/398) (design; outside the numbered stages) — lock waits cannot be interrupted on any locking mechanism; interruption support and lock-event notifications are wanted.
- [#401](https://github.com/Mithril-mine/libmdbx-devel/issues/401) (design) — enabling rw transactions in the lck-less mode requires the single-gate discipline and the MVCC pre-commit-readers drain principle.
- [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221) (outside the stages) — whether to ignore the boot-id semantics for databases on remote/network shares.
- [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53) (outside the stages) — opt-in release of the data file's page cache when the last user closes the environment.
- [#55](https://github.com/Mithril-mine/libmdbx-devel/issues/55) (outside the stages) — `mdbx_env_defrag` use-cases; the strategic direction is unanswered.
- [#45](https://github.com/Mithril-mine/libmdbx-devel/issues/45) (outside the stages, help wanted) — support for Haiku OS.

## 7. Tracker hygiene

As of 2026-11-29 (states via gh; observations from the 2026-11-29 survey):

- **Unlabeled**: 14 open issues carry no labels —
  [#655](https://github.com/Mithril-mine/libmdbx-devel/issues/655), [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656), [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630),
  [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617), [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613), [#610](https://github.com/Mithril-mine/libmdbx-devel/issues/610),
  [#607](https://github.com/Mithril-mine/libmdbx-devel/issues/607), [#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564), [#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562),
  [#561](https://github.com/Mithril-mine/libmdbx-devel/issues/561), [#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552), [#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551),
  [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549), [#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424).
  A small stable label set would make stage filtering possible in the tracker itself.
- **Campaign-era identifiers in titles**: [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549), [#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551) and [#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552) carry verification-campaign identifiers in their titles instead of expressive slugs. AGENTS.md §13 permits session-scoped identifiers inside GitHub issues; the observation is about form — titles read better as slugs.
- **Assigned, without movement**: `erthink` holds [#53](https://github.com/Mithril-mine/libmdbx-devel/issues/53) and [#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54) — the owner's own questions, awaiting the owner's call on the API shape — and [#55](https://github.com/Mithril-mine/libmdbx-devel/issues/55), opened by the external reporter AskAlexSharov, who has not answered the request for the defrag use-case scenario; `skynetdqdkfa` holds [#195](https://github.com/Mithril-mine/libmdbx-devel/issues/195), [#221](https://github.com/Mithril-mine/libmdbx-devel/issues/221), [#607](https://github.com/Mithril-mine/libmdbx-devel/issues/607), [#610](https://github.com/Mithril-mine/libmdbx-devel/issues/610), [#613](https://github.com/Mithril-mine/libmdbx-devel/issues/613) and [#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617) — several of these wait on owner input (§5) rather than on work. Per AGENTS.md §6 agents take only unassigned issues.
