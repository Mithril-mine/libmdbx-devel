# AGENTS.md — Agent Guidelines

> **Dev-only** guidance for AI agents and developers; part of the development
> tree, **not** included in `make dist` artifacts. `GIGACODE.md` is a symlink
> to this file, loaded by the harnesses named in the loading section of
> [skynet/AGENTS-swarm.md](skynet/AGENTS-swarm.md); the swarm's own rules
> live in that file.

This is the **libmdbx-devel** development tree of _libmdbx_, an embedded
transactional key-value database. The `make dist` artifacts in the root
(`dist/`, `libmdbx-sources-*.tar.gz`) are
generated and git-ignored — never edit or commit them. See also
[CONTRIBUTING.md](CONTRIBUTING.md), the
[documentation index](docs/engineering/README.md) and the
[project knowledge base](skynet/knowledge-map.md).

## Direction: test coverage → refactoring → C++ → MithrilDB

Correctness and performance are what the project lives on. When rules or
habits conflict: correctness and reliability > performance > clarity and
simplicity, while concision and reuse hold always (§8). The order of work:

1. **Test coverage and test infrastructure — the current stage.** Engine
   refactoring (C11) waits until coverage is high enough; the suite moves
   to C++ (GoogleTest) and the testing API (`tests/api.{h,c}`).
2. **Refactoring** of the engine, under characterisation tests.
3. **C++**: the core is ported while the C API ABI holds — the reverse of
   today's dependency, where `mdbx.h++` wraps the C core
   ([abi-boundary.md](docs/engineering/libmdbx-invariants/abi-boundary.md)).
4. **MithrilDB**: the next generation, a new format and a C++20 API
   ([README.md](README.md), "MithrilDB and Future").

Hence, for every change:

- **Tests lead**: a library change ships with a C++ test pinning the touched
  behaviour, against the public or the testing API.
- **Engine-wide refactoring, porting and architecture work are not
  self-started**: until that stage opens, an engine change is a fix or a
  targeted optimization adding the least new code (code style codex §8.5).
- **Decisions are the owner's**: features, options, API, ABI, on-disk
  format, architecture, a new stage — proposed by an agent, never decided.
- **The rules learn**: every costly deviation leaves behind what prevents
  its repeat — a missing record or a rule (§15).

A swarm session opens the swarm file first (its "How this file is loaded"
says how); on ZCode the rules reach a subagent through its task.

## 1. Repository layout pointers

The structure descriptions are maintained elsewhere — do not duplicate them:

- `src/` — the library sources; `mdbx++/` — the C++ API layer;
  [structure.md](docs/engineering/structure.md),
  [cxx-api.md](docs/engineering/cxx-api.md).
- `tests/` — the test suite; guidelines in [tests/AGENTS.md](tests/AGENTS.md).
- `docs/engineering/` — engineering documentation, the codexes.
- `skynet/` — agent infrastructure (see the map below).
- `skills/` — canonical skill sources; the active copies are generated (§12).
- Before changing the engine, read
  [libmdbx-invariants/](docs/engineering/libmdbx-invariants/),
  [subsystem-map.md](docs/engineering/subsystem-map.md),
  [module-interfaces.md](docs/engineering/module-interfaces.md) and
  [module-lock-matrix.md](docs/engineering/module-lock-matrix.md).

## 2. File naming

- `-` (not `_`) in C/C++ source file and directory names; `.c++` / `.h++`
  extensions for C++ sources; `_` (not `-`) in Python script names.
- No stale or duplicating documentation files: outdated content is merged
  into the canonical file and the duplicate removed.
- Test-file naming, structure and the test-suite guidelines live in
  [tests/AGENTS.md](tests/AGENTS.md).

## 3. Git history

Canonical policy: [skynet/git-history-policy.md](skynet/git-history-policy.md).

- Every commit is working and CI-green, so `git bisect` never follows false
  paths: no temporary commits, drafts or WIP snapshots — only final, working
  code.
- A fix is folded into its originating commit (amend, fixup + autosquash),
  never stacked as a separate "fix" commit; test additions extend existing
  tests, corrections are squashed.
- Never rewrite across git tags; ask the owner before rewriting deeper than a
  few recent commits.

## 4. General workflow

- Method: [superpowers](skills/superpowers/README.md) — brainstorm → plan → worktree → TDD → review → finish.
- Fix-and-review cycle: coordinator → coder subagent → two reviewers in
  turn, remarks back until none is left → CI and the first reviewer once
  more → ready for review (§5); the brief and the cycle of the roles:
  [skynet/fix-review-cycle.md](skynet/fix-review-cycle.md). The coordinator
  is a dedicated agent — its role, the brief/report contract, the
  registry/HANDOFF rules and the peak-hours regulation are the
  [coordinator profile](skills/profiles/coordinator/SKILL.md).
- Knowledge: before a task the coordinator hands the knowledge card; the
  knowledge-process rules: [skynet/knowledge-codex.md](skynet/knowledge-codex.md).
- Work by git-flow: branch → PR → review/CI. Before merging: history clean
  (fix commits folded), **all** reviewer and bot comments resolved.
- Merging: rebase/fast-forward preferred; a merge commit only for several
  independent, non-trivial changes.
- A PR references every related item/issue and carries a closing signature
  (`Closes <the issue's full URL>`) when it fully fixes one.

## 5. Work organization — worktrees, session scope, PR lifecycle (MANDATORY)

- Work only inside your own worktree/workset; never modify anything outside
  it — other agents' worktrees, foreign session directories, the main
  checkout's working files. Repository-wide maintenance (`git gc`,
  `git prune`, reflog expiry) reaches every agent's objects: an agent does
  not run it.
- A worktree/workset you create lives **inside the session's main directory**.
- When finished, clean up everything: the temporary worktree, its branches,
  every temporary file it produced.
- Every pull request is opened as a **draft** and moves to
  **ready-for-review** only when the work is complete and its CI is green.
- A `ready-for-review` PR that violates any rule of this file may be deleted
  by the bot together with its branch.
- The coordinating agent keeps the registry of its objects and the HANDOFF
  file (`<worktree>/.zcode/plans/<slug>/HANDOFF.md`), updating it after every
  stage; after a context compaction or a restart the registry is reconciled
  against reality first (see "Object ownership" in
  [skynet/AGENTS-swarm.md](skynet/AGENTS-swarm.md)).

<!-- @anchor: agents-md-issues -->
## 6. Issues workflow

- Taking an issue: assign it to yourself; never one assigned to another
  developer/user without an explicit instruction (owner or assignee);
  in a multi-agent collaboration pick unassigned or handed issues only.
- Test first: an issue with a reproduction scenario gets a test modeled on
  `tests/ut/issues/**` — failing before the fix, passing after (red before
  green: [tests/AGENTS.md](tests/AGENTS.md), "Coverage honesty"); the
  test-suite specifics live there.
- The fix includes an adequate ChangeLog entry where the ChangeLog section
  admits it — see §7.
- External communications rules:
  [docs/engineering/issues-pr-codex.md](docs/engineering/issues-pr-codex.md).

<!-- @anchor: agents-md-changelog -->
## 7. ChangeLog rules

Canonical style guide:
[docs/engineering/changelog-codex.md](docs/engineering/changelog-codex.md) —
[Keep a Changelog 2.0.0](https://keepachangelog.com/en/2.0.0/) with the four
house deviations, the selection and entry rules, the agent checklist.
Core: only user-affecting changes are curated into `ChangeLog.md` — a summary for readers, not a record of commits; one cause —
one entry; every entry begins with the verb of its type and is one sentence
of up to 100 characters, user-facing, without internal identifiers; a bare
`#N` must not appear anywhere, commits and code included.

<!-- @anchor: agents-md-code-style -->
## 8. Code style, correctness and performance

Four rules hold for all code at all times:

- **Minimize the number of operations and conditional branches** — always,
  most of all in the hot paths and in the functions marked `__hot`.
- **Strive for concise and reusable code** — always, refactoring to extract
  common fragments into functions.
- **Strive for clear and simple code** — as long as it costs nothing in
  performance and reliability.
- **Apply the obvious optimization tactics and the known efficient
  algorithms** — always, replacing inefficient code.

The hot paths are hand-tuned (`__hot`/`__cold`, thousands of
`likely()`/`unlikely()`): performance rests on deliberate micro-optimizations.

### 8.1 Formatting and warnings

- **Style**: LLVM code style, **2-space indent**, `ColumnLimit: 120`
  ([.clang-format](.clang-format)); run `tests/ci/check-clang-format.sh`
  before publishing.
- **Warnings**: the build stays clean under `-Wall -Wextra -Werror` (CI
  enables it) — a new warning is a defect, not noise. Do not paper over a
  warning with a cast, a pragma or a widened type when the construct is
  wrong; a suppression needs a comment proving it a false positive at that
  exact place.

Sections 8.2–8.6 live, numbering kept, in
[docs/engineering/code-style-codex.md](docs/engineering/code-style-codex.md).

<!-- @anchor: agents-md-interrelations -->
### 8.7 Interrelations: enumerate, respect, record

Every change runs one cycle, proportionate to its scope:
**enumerate** before designing (each list item closed in the PR body),
**respect** what is enumerated (a twin changed with its twin, a contract
restated where it is stated, a test re-pinned — or left alone with the
reason in the PR body), **record** what was discovered, the day it is
discovered, at the three levels. The kinds — Callers, Twins, Stated
contracts, Shared state, Units and layouts, Pinning tests, Build structure,
Recorded knowledge — and the details (enumeration scope, code-graph
limits, anchor grammar) live in
[docs/engineering/interrelations-codex.md](docs/engineering/interrelations-codex.md);
a place is cited by an explicit `@anchor:` tag, never by a line or section
number (`tools/scan_anchors.py --check` is the CI gate).

<!-- @anchor: agents-md-build-ci -->
## 9. Build & CI hygiene

- Build and test on **at least Linux and Windows**; with `ninja` and
  `ccache`; tests in parallel (`-j 4`).
- Do not trigger unnecessary CI iterations; do not wait for red runs — go
  fix them; cancel obsolete runs after merges and all runs of a PR before
  reworking it (owner, 2026-12-28).
- One revision answers a review round: fixes are batched and pushed together
  before the gate runs; the PR body changes in the same push or amend that
  changes what it describes.
- Temporary directories and debris are removed promptly; disk space is
  watched around test runs; tests clean up their own database files
  ([tests/AGENTS.md](tests/AGENTS.md), `@anchor:tests-agents-md-hygiene`);
  the test build tree stays off tmpfs.
- `make dist` stays green: dev-only material lives inside `dist-cutoff`
  markers; a shipping file is listed in `DIST_SRC`/`DIST_EXTRA`
  ([docs/engineering/build.md](docs/engineering/build.md) §7).
- After a rename, move or registration change, `git grep` the old name
  before pushing — stale references are bugs
  ([docs/engineering/code-style-codex.md](docs/engineering/code-style-codex.md),
  "Compactness and clarity").
- A red cell is diagnosed from its log, not re-run; a green-but-skipped unit
  is not evidence — a check passed only if it ran, an unrun platform or level
  is named; the PR body carries the verification evidence (§8.6).
- A flaky failure is a blocker: diagnosed, fixed or made deterministic,
  never waved off; a ready-for-review PR carries no red leg of its own — the
  only exception, a cancelled macOS-runner run under the known overload, is
  named in the PR body (owner, 2026-12-28; cmp-acquire-edge-gh1132).
- A CI-pipeline change the PR's gate does not execute (a coverage export,
  nightly-only cells) carries, before ready-for-review, a green
  workflow_dispatch of that pipeline on the PR head or an explicit PR-body
  statement that the change is unconfirmed until the next scheduled run.

### 9.1 Testing instructions

**Working with the tests - adding, changing or fixing them, or reworking or
extending their infrastructure or machinery - requires studying
[tests/AGENTS.md](tests/AGENTS.md) first and following its rules
throughout**: the ready-made machinery is used, not hand-rolled logic; its
visible improvements are part of the same work.

**Verification levels** — escalate as far as the change warrants (the L1–L7
ladder: [docs/engineering/workflows.md](docs/engineering/workflows.md) §3):
the specific test → under a sanitizer → all `ctest` → `make check` →
`make test-asan` / `make test-ubsan` → `make test-memcheck` →
`tests/stochastic.sh` → a human-supervised soak. After touching `src/` reach
at least L4; after a Doxygen-comment change run `make test-doxygen`; for a
locking change add `make check-posix-locking`; `@cmake-ninja-build` is the
tree that `make ninja`, `make ctest` and the smoke scenarios reuse. Options,
targets, amalgamation, gotchas, the working commands (configure, segmented
`ctest` scopes, the standing checks):
[docs/engineering/build.md](docs/engineering/build.md), "Per AGENTS.md rules".

<!-- @anchor: agents-md-doc-map -->
## 10. Documentation map

- [docs/engineering/README.md](docs/engineering/README.md) — the doc index.
- [docs/engineering/workflows.md](docs/engineering/workflows.md) —
  branching, PR/review flow, local validation, CI triggers.
- [docs/engineering/build.md](docs/engineering/build.md) — options,
  targets, testing in depth, amalgamation, gotchas.
- [changelog-codex.md](docs/engineering/changelog-codex.md),
  [code-style-codex.md](docs/engineering/code-style-codex.md),
  [interrelations-codex.md](docs/engineering/interrelations-codex.md),
  [pre-publish-checklist.md](docs/engineering/pre-publish-checklist.md),
  [skynet/knowledge-codex.md](skynet/knowledge-codex.md) (the knowledge
  process), [skynet/knowledge-map.md](skynet/knowledge-map.md) (the
  knowledge index) — the codexes the sections point to.
- Testing documentation lives in [tests/AGENTS.md](tests/AGENTS.md),
  "Documentation map (testing)".

Each mandatory-context document (§1) lists its *known gaps* — an absence is
a fact, not a freedom; a gap met is closed by the work that met it (§8.7),
the rest by the background round (§15).

## 10.5. MCP servers

The two MCP servers, the store's write policy and its export into git:
[skynet/AGENTS-swarm.md](skynet/AGENTS-swarm.md), sections
"The MCP servers" and "The store's export into git".

<!-- @anchor: agents-md-project-language -->
## 10.6. Язык документации и артефактов агентов

Основной язык проекта — русский: документация (`docs/engineering/`, `skynet/`,
руководства для разработчиков и агентов) и артефакты агентов (создаваемые
issues, ревью, леджер `QUESTIONS.md`) ведутся по-русски. Английский текст там,
где он нужен, получается машинным переводом русского оригинала и не ведётся
как самостоятельный оригинал. Существующие английские оригиналы остаются до
перевода; правка переводимого текста сначала вносится в русский оригинал.
Документы вне этого перечисления (`README.md`, `CONTRIBUTING.md`, прочие
не-engineering документы `docs/`) правилом не охватываются.

Исключения:

- документация по API (Doxygen-комментарии публичных заголовков) ведётся на
  английском — `OUTPUT_LANGUAGE = English` в `docs/Doxyfile.in` и
  англоязычная дист-аудитория публичных заголовков (`make test-doxygen`);
- ChangeLog.md ведётся на английском — внешне-релизный артефакт экосистемы
  Keep a Changelog, читается международными пользователями; русский
  оригинал для него не ведётся — каноническое правило:
  [changelog-codex.md](docs/engineering/changelog-codex.md);
- ответы в пользовательских тредах — строго на языке адресата
  ([issues-pr-codex.md](docs/engineering/issues-pr-codex.md), принцип
  «Язык пользователя»; если язык определить нельзя — по-русски).

Правило леджера вопросов:
[skynet/fix-review-cycle.md](skynet/fix-review-cycle.md), подраздел
«Леджер QUESTIONS.md».

## 11. Agent skills profiles

Every profile's mandatory context references `docs/engineering/*`
(`libmdbx-invariants/` in every profile; `module-lock-matrix.md`,
`module-interfaces.md`, `test-durability-strategy.md`, `build.md` by area)
and carries the knowledge codex
([skynet/knowledge-codex.md](skynet/knowledge-codex.md)) and memory hygiene
([skills/shared/memory-hygiene/SKILL.md](skills/shared/memory-hygiene/SKILL.md));
read by link, do not duplicate. Where the profiles live, how to pick one:
[skynet/AGENTS-swarm.md](skynet/AGENTS-swarm.md), "Agent skills profiles".

## 12. Skills update & session restart

`skills/` holds the canonical sources; the active copies are generated from
them — `.agents/skills/` for ZCode, `.opencode/skills/` for opencode — by
`python3 tests/ci/sync_skills.py` (`--check` verifies without writing). A
change of the canonical skills carries the regenerated copies in the same
commit or PR, marked `SKILLS-UPDATED` with "restart sessions required"
(swarm details: [AGENTS-swarm.md](skynet/AGENTS-swarm.md)).

<!-- @anchor: agents-md-campaign-findings -->
## 13. Campaign findings: expressive slugs, no session-scoped identifiers in tracked files

Findings, lemmas, work-items and tests introduced by a verification/audit
campaign or an agent session are session-scoped: meaningful only within
that session's materials, they turn the docs into a puzzle as campaigns
accumulate.

- Repository-tracked files MUST NOT use such identifiers: name a finding by
  an expressive slug (e.g. `windows-readonly-mmap-extent-fixed-at-open`)
  with a self-contained description at the place of use — the reader must
  understand it without the campaign materials or GitHub issues.
- The session-scoped identifiers may live in the campaign's working artifacts
  and in GitHub issues/discussions; an issue that survives the campaign is
  self-contained in the same way.
- A proven invariant or contract enters `libmdbx-invariants/` /
  `module-interfaces.md` under its own descriptive lemma name, never under a
  campaign id.

## 14. Pre-publish self-review checklist

Run before requesting review:
[docs/engineering/pre-publish-checklist.md](docs/engineering/pre-publish-checklist.md)
— the correctness and quality items (§8), the test items
([tests/AGENTS.md](tests/AGENTS.md), "Pre-publish checklist (tests)") and the
process items.

<!-- @anchor: agents-md-self-improvement -->
## 15. Self-improvement: the rules learn from the work

Every deviation — a defect, a failed review, a red cell, rework, a wrong
assumption, a rule that was missing, ambiguous, wrong or ignored — is
handled at two levels:

- **Single loop**: fix this instance within the existing rules.
- **Double loop**: name the rule that allowed it, or its absence, and change
  the rule.

Facts first (Gemba); nothing is learned twice — the knowledge base is
consulted before a task and refilled after it (§8.7); a rule is the last
resort — what a check can enforce is enforced by a check; one canonical
source per rule; every rule cites its incident. The full rules live in
[skynet/self-improvement.md](skynet/self-improvement.md); until the owner
ends the mode, every task ends with an analysis whose deviations, lesson
and rules verdict travel in the `Analysis:` and `Rules:` lines of the PR
body.

### The background round

The background round of the self-improvement loop:
[skynet/background-round.md](skynet/background-round.md).
