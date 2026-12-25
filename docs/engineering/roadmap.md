# Roadmap

This document states the long-term direction of the project and the sequence of the nearest work. The direction is the owner's decision; an agent proposes
changes to it through a pull request, never decides. The operational plan — the currently actionable items — lives in `backlog.md`. State as of 2026-12-08.

## 1. Why this document exists

The [Direction](../../AGENTS.md) section of `AGENTS.md` names the four stages of the work in a single paragraph. This document carries their content: what each
stage means, why it stands where it stands, and what is planned before and between the stages. Tasks, issues and debt are classified against these stages; the
day-to-day breakdown lives in `backlog.md`.

## 2. The four stages

The stages run in this order; the next one waits until the previous one has delivered what it needs — the engine refactoring waits until the test
coverage is high enough (`AGENTS.md`, Direction). The nearer-term engine features named in the owner's presentation — cached search,
bunches removal, read-transaction cloning, explicit defragmentation, non-linear GC processing, the change-subscription API — form a separate presentation-level
plan and are not assigned to a stage in this edition; where they belong is for the owner to say.

### Stage 1 — Test infrastructure and extra-full test coverage

**Goal**: development of the test infrastructure and extra-full test coverage of the whole functionality. Two kinds of tests: end-to-end tests for complex
specific scenarios, with fault injection and/or behaviour changes through the probes (`MPROBES`); and narrow per-component tests for every internal subsystem,
module and complex function — to make the later refactoring effective, seeing any regression immediately.

*Why* (the presentation, the "Obstacles" slide): operations depend not only on the program context yet on the b-tree structure — its height, page fill, the
placement of values — determined by the entire history of modifying operations, so the state space of the system is huge and irregular. Performance rests on
separate handling of many special cases — generalizing the algorithms at the cost of speed would devalue the engine ("slow ≈ useless") — so static scenarios
cannot cover it; stochastic tests and generating algorithms stand beside them.

*State (2026-12-08)*:

- the suite runs on GoogleTest: 642 `TEST*` cases in 231 files under `tests/ut` on `master` `75ed2339` (a count of the `TEST*(` macros; the parameterized suites
  add their instantiations); the rework of every direct-inclusion test onto the testing API (`tests/api.{h,c}`) was declared complete on 2026-11-28
  ([#519](https://github.com/Mithril-mine/libmdbx-devel/issues/519)); the test units are merged into multi-unit binaries and the copied test patterns went
  into the primitives of `tests/support/` ([#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656), landed 2026-11-30);
- line coverage on Linux from the weekly CI coverage run of 2026-12-06 (`master` `a7523093`, gcov): 20,867 of 26,317 lines (79.3%) — the level of the run of
  2026-11-29, whose per-module report the next bullet quotes; the Windows coverage export became a real measurement on 2026-12-02
  ([#686](https://github.com/Mithril-mine/libmdbx-devel/pull/686)), and its reports were real for the first time in the weekly run of 2026-12-06;
- per module (Linux, the run of 2026-11-29): engine C modules 81.1% of lines, 40 of the 62 modules below 85% by the exact rate — the lowest `audit.c` 0%, `utils.c` 51%,
  `coherency.c` 53%, `logging_and_debug.c` 58%; `src/osal` 67%, `src/mdbx.c++` 66%;
- the cursor contract is measured and documented ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665), landed 2026-12-01), and the
  measurement, with the checks of the reporter that followed it ([#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) among
  them), found the cursor defects of the v0.15.1 work (`backlog.md`, §2.2);
- open items include: the durability proof-test program ([#564](https://github.com/Mithril-mine/libmdbx-devel/issues/564)), the Windows multi-actor coverage
  of the crash corpora ([#610](https://github.com/Mithril-mine/libmdbx-devel/issues/610)), the test-infrastructure items filed after the locking work of
  December ([#730](https://github.com/Mithril-mine/libmdbx-devel/issues/730)–[#734](https://github.com/Mithril-mine/libmdbx-devel/issues/734),
  [#746](https://github.com/Mithril-mine/libmdbx-devel/issues/746), [#747](https://github.com/Mithril-mine/libmdbx-devel/issues/747),
  [#749](https://github.com/Mithril-mine/libmdbx-devel/issues/749), [#750](https://github.com/Mithril-mine/libmdbx-devel/issues/750),
  [#751](https://github.com/Mithril-mine/libmdbx-devel/issues/751)–[#755](https://github.com/Mithril-mine/libmdbx-devel/issues/755)), per-component tests for the modules without a dedicated test today (`audit.c`,
  `coherency.c`, `dpl.c`, `gc-get.c`, `histogram.c`, `node.c`, `page-get.c`, `page-ops.c`, `refund.c`, `rthc.c`, `spill.c`, `tree-ops.c`, `tree-search.c`,
  `txn-ro.c`, `dml.c`, `cursor-setup.c`, `api-cold.c`, `api-extra.c`, `api-misc.c`, `chk-report.c` and others), and the internal PCH for `src/internals.h`
  consumers ([#195](https://github.com/Mithril-mine/libmdbx-devel/issues/195)).

*Contracts*: a contract states, for every operation and every outcome, what the user can observe afterwards and which calls are allowed from there —
written next to the operation in `mdbx.h` and enforced by a regression test. Three are named: the cursor position, the failure model (which errors end a
transaction or an environment) and the API; the C++ wrappers need their own. The method was proposed on 2026-11-13 and serves all of them: today's behaviour
is measured at run time, each case is marked keep / change / ask, the owner decides the change and ask cases, then the table becomes documentation and the
measuring programs become tests. The pointer-lifetime contract ([#388](https://github.com/Mithril-mine/libmdbx-devel/issues/388)) already follows this
pattern. The cursor contract is the largest: a draft of 438 case lines stands on the `contract/cursor` branch, and the full operation matrix — 37 cursor operations
against 30 starting states — is measured, with the mechanics described as states, nine laws and transition tables in
[cursor-mechanics.md](cursor-mechanics.md) ([#665](https://github.com/Mithril-mine/libmdbx-devel/pull/665)). The keep / change / ask marks on the measured
tables are still the owner's (`backlog.md`, §5). The contracts are the specification that the engine refactoring of stage 2 must preserve and the source of
the internal interfaces of stage 3.

### Stage 2 — Refactoring and putting the house in order

**Goal**: refactoring and putting the house in order, across the board — a very large volume of work with many sub-items. The owner is not ready to name them
all at once and will extend this list as the work proceeds. Some of the named ones:

- moving and isolating all platform dependencies into `src/osal/*` and clearing the main engine code of `#if`/`#else`/`#endif`;
- moving, isolating and reworking the atomic functions the way the OSAL functionality is isolated;
- splitting the large modules and subsystems into smaller parts and restructuring the existing ones;
- minimizing the use of macros;
- moving to a new logging system (the current one has known problems);
- preparing the code for compilation by a C++ compiler.

*Why*: the presentation gives this stage no slide of its own; the rationale is the Direction rule — the engine is refactored under characterisation tests, so the
stage waits until stage 1 delivers the coverage, and until then an engine change is a fix or a targeted optimization adding the least new code (`AGENTS.md`, Direction).

*Baseline (2026-11-29, commit `c8153fa1`; counted in the `.c` and `.h` files under `src/`, a line beginning with the directive)*: 1,186 `#if`/`#ifdef`/`#ifndef` lines (247 in `src/osal`, 939 elsewhere); 933 macro definitions beyond include guards (193 / 740), of them 332 function-like; `src` is 92 `.c` and 47 `.h` files, about 56,800 lines (`src/osal` 6,144). The call-site counts of the atomic and the logging macros of the first edition are dropped here: their macro lists were not recorded.

*Open items*: the logging rework ([#617](https://github.com/Mithril-mine/libmdbx-devel/issues/617)), the per-transaction mapped-base pointer
([#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424)), and the inventory of the locking-flavor conditionals of the engine with their target —
named by its author for the time after v0.15.1 ([#735](https://github.com/Mithril-mine/libmdbx-devel/issues/735)); whether the logging rework may start
before the stage opens is the owner's call.

### Stage 3 — Further refactoring toward C++ and the internal interfaces

**Goal**: further refactoring with the move to C++ and the formation of the internal interfaces/APIs. The main goal is the isolation of individual subsystems
through a PIMPL-like approach. On the same technological basis the user gets the ability to modify the engine behaviour through callbacks at the key points,
including the replacement of whole subsystems — logging and tracing, for example. Sub-tasks:

- PIMPL dispatching of cursors: depending on the target/bound table, cursor methods are called without extra branching — different methods for dupsort and
  non-dupsort tables, for example;
- support of several page formats and database formats, that is, several implementations.

*Why* (the presentation): the development possibilities of the current engine are nearly exhausted and rest on the need to change the database format
substantially; such a change cannot happen at once, and the current format must keep full support for a long time. The new era therefore starts with the
internal rework that supports several formats and their implementations side by side — the less noticeable the change of the internals to the users, the higher
the result is valued. This is the first step of the seamless strategy: an iterative movement from libmdbx to MithrilDB instead of a clean-slate project — keep
the new and the old side by side, add the new, retire the old as it dies out.

In the terms of `AGENTS.md`: the core is ported while the C API ABI holds — the reverse of today's dependency, where `mdbx.h++` wraps the C core
([libmdbx-invariants/abi-boundary.md](libmdbx-invariants/abi-boundary.md)).

*State*: not opened; opens after stage 2. Provisionally assigned by the 2026-11-29 state survey: the C++ wrapper lifetime and RAII
([#135](https://github.com/Mithril-mine/libmdbx-devel/issues/135)), the process-memory-limit awareness of `mdbx_get_sysraminfo()`
([#54](https://github.com/Mithril-mine/libmdbx-devel/issues/54)).

### Stage 4 — C++ and the new capabilities

**Goal**: the move to C++ and the implementation of several new capabilities: support of an own page cache; a new database format; WAL support; and so on.

*Why / shape* (the presentation):

- the new format is added once the multi-implementation infrastructure of stage 3 is ready; it stays experimental, and several experimental formats will
  succeed one another until the result is close to the authors' understanding of ideal;
- the Mithril format: an improved prefix tree laid over the Merkle tree formed by the base B+tree, built of "vertical" and "horizontal" chains of fixed-size
  key/value fragments; page flags for integrity primitives and encryption; optional mmap — first a local per-process page cache, then a shared lockfree cache;
  prefix compression, long keys, streaming data; a new API with SWIG bindings is named as the direction;
- replication inspired by ReOpenLDAP and RFC 4533: without a change journal, a separate independent process per node, multi-master; no timelines are named;
- the destination is MithrilDB — the next generation, a new format and a C++20 API ([README.md](../../README.md), "MithrilDB and Future").

*Note*: WAL is named a new capability in the owner's roadmap of 2026-11-29; the presentation does not mention it and describes the current engine as
"MVCC without WAL".

*State*: not opened. Provisionally assigned by the 2026-11-29 state survey: the dedicated multi-value batch API
([#397](https://github.com/Mithril-mine/libmdbx-devel/issues/397)).

## 3. The near-term sequence

The owner's order of 2026-12-08, close to the owner's wording:

1. **Fix everything significant and simple, then release v0.15.1.** The nearest task is to fix all the significant defects and all the simple shortcomings
   — those that require only light, simple, obvious edits — and then to release v0.15.1. Every issue labelled `bug` is mandatory to fix. The itemized list,
   the state of every item and the agent's proposed order of the fixes are in `backlog.md`, §2.
2. Update the test environment: install a hypervisor and move the current host into a virtual environment. This makes development safe and also enables local
   testing on Windows, FreeBSD, possibly macOS and so on.

The first item of the previous order (2026-11-29) — some refactoring of the tests ([#655](https://github.com/Mithril-mine/libmdbx-devel/issues/655),
[#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)) — is done: both landed, on 2026-11-29 and on 2026-11-30.

The hypervisor move is the key point: a very large and long job that opens new capabilities. The v0.15.1 work does not require the transition and is done
first, and afterwards the work — the stage-1 plan of coverage and test infrastructure — continues with the new resources.

The API contracts of stage 1 continue as a direction of their own (the owner, 2026-11-29). Where that work sits relative to the two steps is the owner's
call; its state and the agent's proposal are in `backlog.md`. The exact-match and past-the-end states of the cursor, which the v0.15.1 work must settle
([#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674), [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669);
[#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689) landed in [#859](https://github.com/Mithril-mine/libmdbx-devel/pull/859)),
are decided on the measured tables of the cursor contract.

## 4. What the roadmap does not decide

What gets built — features, options, the API, the ABI, the on-disk format, the architecture, a new stage — is proposed by an agent, never decided (`AGENTS.md`,
Direction). The API, the ABI and the on-disk format are contracts: none of them changes without the owner's decision ([libmdbx-invariants/abi-boundary.md](libmdbx-invariants/abi-boundary.md)).

## 5. Sources

- The owner's roadmap statement of 2026-11-29 — the four stages and the near-term sequence, close to the owner's wording.
- The owner's order of 2026-12-08 — fix all the significant defects and all the simple shortcomings, every issue labelled `bug` included, and then release
  v0.15.1.
- The owner's presentation «libmdbx — успехи, препятствия, цели и план развития» (HNY2026), revision 1.0.6 of 2026-09-26:
  <https://libmdbx.dqdkfa.ru/release/libmdbx-roadmap-HNY2026-russian.pdf> — the rationale above comes from its 26 footnote comments (dated 2025-12-25…29),
  which the owner marked for reading on 2026-11-29.
- The project state survey of 2026-11-29 — the issue and PR inventory, the test inventory, the stage-2 baseline metrics — and the issue, pull request and
  nightly inventory of 2026-12-08.
- The per-module line coverage on Linux from the weekly CI coverage run of 2026-11-29; the line total of the run of 2026-12-06.
- The contract proposals of a project contributor: the cursor contract method (2026-11-13) and the open-issue triage with its fixing, review and backport
  rules (2026-11-04). The bug list of the latter is closed since; its rules stand.

## 6. How this document changes

- The document changes through a pull request; the owner decides.
- The stage numbering and order are permanent — other documents reference the stages by number and name.
- A change of direction — reordering, adding or replacing a stage — is the owner's decision; an agent proposes it through a pull request.

First edition, 2026-11-29; refreshed 2026-11-30 and 2026-12-08.
