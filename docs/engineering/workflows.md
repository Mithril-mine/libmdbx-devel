# Development Workflows

> Part of the [Skynet project index](README.md).
> How work flows through this repository: branches, PRs/reviews, CI gates, release and
> amalgamation, plus practical pre-merge checklists.

---

## 1. Repository & branches

- Canonical origin: **SourceCraft** (`dqdkfa/libmdbx-devel`); GitHub is only a mirror
  ([Mithril-mine/libmdbx](https://github.com/Mithril-mine/libmdbx)) and is explicitly not used
  as the origin (history: repo was deleted by GitHub administration in 2022).
- Branch policy (from README): `stable` for production/staging, `master` for development of
  derivative projects. This dev repository tracks the development line.
- Versioning is git-tag driven: `v<major>.<minor>.<patch>` annotated tags; `GNUmakefile`
  computes `MDBX_GIT_DESCRIBE`, `MDBX_VERSION_PURE`, etc. from tags (`make dist`/`release-assets`
  require fetched tags; tarball builds without `.git` are refused).

## 2. Contribution flow (typical)

```mermaid
flowchart LR
    A[Issue / idea] --> B[Brainstorm design - superpowers brainstorming]
    B --> C[Create branch or git worktree]
    C --> D[Implement with TDD - tests first]
    D --> E[Run local checks]
    E --> F[Push + create PR draft]
    F --> G[Publish PR - CI runs on SourceCraft]
    G --> H[Code review + fixes]
    H --> I[Merge via SourceCraft]
    I --> J[CI daily regression continues]
```

- Issues: created/updated via SourceCraft MCP (`CreateIssue`, `UpdateIssue`, labels,
  linked PRs).
- Knowledge: the coordinator hands the knowledge card with the task brief; the
  knowledge process — what knowledge is, the lifecycle, the delivery, the two
  loops, the metrics — is
  [`skynet/knowledge-codex.md`](../../skynet/knowledge-codex.md).
- Worktrees: the repo supports parallel worktrees; the Superpowers `using-git-worktrees`
  skill describes the discipline (see [`skills/superpowers/`](../../skills/superpowers/README.md)).
<!-- @anchor: push-verified-ls-remote-never-piped -->
- Pushes: a push is never piped through a command chain that can mask its exit code
  (`push | tail &&` masked two phantom heads, PR [#681](https://github.com/Mithril-mine/libmdbx-devel/pull/681));
  after a history rewrite the local HEAD is checked to sit on the branch; every push is
  verified with `git ls-remote <remote> <branch>` showing the intended head
  (issue [#781](https://github.com/Mithril-mine/libmdbx-devel/issues/781)).

## 3. Local validation before pushing (checklist)

Escalate per the **verification levels** defined in
[`skills/superpowers/verification-before-completion/SKILL.md`](../../skills/superpowers/verification-before-completion/SKILL.md)
(L1 specific test → L1-x sanitizer rebuild → L2 all `ctest` → L3 `make check` →
L4 sanitizer sweeps → L5 memcheck → L6 `stochastic.sh` → L7 human-controlled soak).

| Level | Command | Purpose |
| --- | --- | --- |
| L1 | `ctest -R <name>` (or run binary) | the specific test for your change |
| L1-x | sanitizer build dir + `ctest -R <name>` | same test under ASAN/UBSAN/MEMCHECK |
| L2 | `ctest --output-on-failure` (or `make ctest`) | all deterministic tests: `ut/` + `ut/issues/` + few `mdbx_test` scenarios |
| L3 | `make check` | smoke + install + amalgamation (`dist/`) validation |
| L4 | `make test-asan` / `test-ubsan` | sanitizer sweeps (`MDBX_CHECKING=2`) |
| L5 | `make test-memcheck` | valgrind sweep |
| L6 | `make test-stochastic` or targeted `tests/stochastic.sh` | stochastic parameter sweep, bounded iterations |
| L7 | `tests/battery-tmux.sh`, `make test-long` | human-supervised extended soak (hours/days) |
| +style | `make reformat` | `clang-format` (LLVM, `.clang-format`); must be idempotent |
| +anchors | `python3 skynet/MCP-shared-graph-memory/tools/scan_anchors.py --check . --no-out` | explicit code anchors: tags well-formed and unique, document and source-comment references resolve, new line-number references are rejected (E_LINE_REF); a bare number in a code span (`:N`), which takes the file from the previous reference, is rejected as well (E_LINE_REF); documents carry the tags too - an HTML comment right above the heading - and a numbered reference to a section of a document is rejected (E_SECTION_REF), the exclusion list exempts a file from references to other documents only, the generated exports of the store stay excluded; the exclusion list only shrinks (AGENTS.md, `@anchor:agents-md-interrelations`) |
| +locking | `make check-posix-locking` | SYSV/1988/2001/2008 variants |
| +doxygen | `make doxygen` | **always run when changing doxygen comments**; keep fixable warnings at zero (parity with master). Config-option warnings of a non-latest doxygen are not "fixes" — do NOT touch `docs/Doxyfile` |

Note: sanitizer targets rebuild with their own `CFLAGS_EXTRA`/`CMAKE_OPT` and `MDBX_CHECKING`
(see [`build.md`](build.md) §6.4) — always run them after touching `src/`. A local-only
CI check for fixable doxygen warnings is welcome; it must NOT be added to GitHub/SourceCraft CI.

## 4. CI gates

- **SourceCraft** (primary): `ci-linux-gcc-fast` (gcc, Devel, no C++, fast ctest scope),
  `ci-linux-clang-fast` (clang, MinSizeRel, C++ ON, fast ctest scope),
  `ci-linux-nightly-full` (clang, MinSizeRel, C++ ON + gcov). Runs on push and daily at
  03:42 UTC. Cube limit 60m — keep smoke/test within budget.
- **GitHub Actions**: the testing-infra-v3 gates — the change-addressed gate
  (`ci-dispatch` → `ci-run`) on push/PR, the per-platform nightly full-scope profiles,
  plus the dedicated `ci-probes`/`ci-special-builds`/`ci-docs`/`ci-codegraph` workflows
  and the swarm-PR body gate `ci-task-trail` (an explicit `pull_request` types
  list — `opened`, `edited`, `synchronize`, `reopened`, `ready_for_review`:
  without the list GitHub runs only its default three, so a body edit or a
  draft turning ready would not re-judge the PR; the trail of the task —
  [skynet/fix-review-cycle.md](../../skynet/fix-review-cycle.md)).
<!-- @anchor: ci-workflow-files-merge-gate-confirmed -->
- **A workflow-files merge**: `.github/workflows/` is a common prefix, so the
  merge's push run selects the change-addressed gate; when that run is skipped
  or red for infrastructure, the merged head is proven by a `workflow_dispatch`
  of the gate — or of the affected cells (the push run of the
  [#683](https://github.com/Mithril-mine/libmdbx-devel/pull/683) merge lagged 2h51m behind,
  and its red signals were attributed to the macos infrastructure — the RCA of
  [#685](https://github.com/Mithril-mine/libmdbx-devel/pull/685);
  issue [#790](https://github.com/Mithril-mine/libmdbx-devel/issues/790); the pre-ready dispatch of a
  flavor outside the gate is `@anchor:ci-flavor-dispatch-before-ready`).
- Required locally per `AGENTS.md`: Linux **and** Windows builds/tests (CMake + CTest).

## 4a. Testing-infra-v3 (addressable cells, orchestrator)

Implemented on `master` (design: [testing-infra-v3.md](testing-infra-v3.md); the v2
background: [testing-infra-design.md](testing-infra-design.md)). `tests/ci/ci.sh`
remains only as the SourceCraft cube runner.

- **Registry** — `tests/ci/config.json`: single source of truth for every build configuration
  ("cell"). Cell fields: `id`, `runs-on`, `env` (toolchain: `CC`/`CXX`/`PATH`/coverage
  transport; MDBX build options must be `cmake[]` args — an `MDBX_*` env key is forbidden,
  CMake never reads env), `cmake[]` (args, `flag|value` form),
  `ctest` (`regex`/`exclude`/null), `build_only` (the Android build-only matrix and the version-duplicate compile checks — testing-infra-v3.md,
  `@anchor:testing-infra-one-test-run-per-build-options-combination`), `ndk` (Android NDK version, consumed
  by `setup-ndk` in ci-run.yml), `emulator` (B5 pilot: `{api-level, arch}` — the cell is built
  and its tests are replayed on a booted Android emulator via adb instead of ctest), `install`
  (optional argv lists run in-process by `run-cell.py` before the configure — e.g. the MSYS2
  `pacman` step of the mingw-32 cells; any failure, including the executable not being found,
  fails the cell, and the cells without the field pay nothing), `note`.
  The historical ARM64 Windows
  `ctest.exclude=smoke_sp_` quarantine was removed in 2026-10 after the smoke-framework
  fixes. Generator pinning: a cell that passes `-G`/`-A`/`-T`
  is never overridden with Ninja; cells without them default to Ninja when available.
 - **Local runner** — `tests/ci/run-cell.py <cell-id> [--scope fast|full] [--build-dir <dir>]`: pure CMake/CTest,
  no `ci.sh`; rc 0 = ok, 1 = build/install/test fail, 2 = unknown id/usage. Reproduces a failing cell
  locally on Linux-capable cells. Exports `GTEST_RUNTIME_LIMIT` (default `CI_CTEST_TIMEOUT − 60`,
  i.e. 540s) for the in-test soft deadline and passes through `GTEST_RUNTIME_DEADLINE` (an absolute
  UTC-epoch deadline so a whole parallel run stops at one shared instant; the earliest of the two
  wins) — see `tests/ut/test-env.h++` and testing-codex C2.1. On a nightly run
  (`CI_NIGHTLY=1`, the platform schedules pass it via the ci-run.yml `nightly` input;
  `@anchor:run-cell-nightly-no-runtime-limits`) neither budget is exported — external values
  included — and the per-unit CMake exports are pinned off via
  `-DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF` (`@anchor:gtest-runtime-limits-cmake-gate`), so the units
  run to completion; `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` is exported instead, and a residual
  firing limiter fails the TEST (`@anchor:runtime-limiter-no-skip-enforcement`) — the SKIP-mechanics
  policy of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1160. `GTEST_SHUFFLE=1` stays
  nightly-only; on Windows CI the env `CI`/`MDBX_TEST_NO_CRT_POPUP` additionally silences
  CRT assert popups in the test binaries.
- **Orchestrator** — `.github/workflows/ci-dispatch.yml`: `push` (master) → the
  orchestrated change-addressed gate (diff vs the nearest successful base run anchored by
  temporary `ci-ok-*` tags; no successful anchor in ancestry → the fail-safe, the gate
  plus `full`); `pull_request`
  (unfiltered: the gate follows the PR whatever its current base,
  [#492](https://github.com/Mithril-mine/libmdbx-devel/issues/492)) → the orchestrated gate
  on the PR head; `workflow_dispatch` → `profile`|`cell` (the trigger declares no `ref`
  input — the run executes the branch the workflow was fired from); `repository_dispatch`
  (`profile`/`cell` + `ref`; bare event falls back to `push-quick`) → addressed runs for
  agents. A feature branch without a PR gets no automatic gate — gate it on demand via
  `repository_dispatch`. Nightly `full` runs belong to the
  per-platform workflows (`ci-linux`/`ci-windows`/`ci-macos`/`ci-android`), not to the
  dispatcher.
  The `resolve` job reads the registry of its own checkout — the two-ref dispatch contract
  (`@anchor:ci-two-ref-dispatch-contract`) names the checkout per event and the ref the cell
  jobs execute on — and fails fast on ids unknown to that registry and on an empty selection.
  **Supersede & preservation** — `tests/ci/orchestrate.py` is the sole owner of run
  cancellation (there is deliberately no native `concurrency` group, which would blindly
  cancel on every event); the full requirement list lives in
  [ci-orchestrator-requirements.md](ci-orchestrator-requirements.md). A new run on a branch cancels in-progress runs superseded by
  linear history and runs invalidated by a force-push, and deduplicates same-SHA push/PR
  runs (PR wins; explicit dispatch runs excepted). Explicit dispatch runs
  (`repository_dispatch`/`workflow_dispatch`) are exempt from both roles: never cancelled
  as superseded or as rewritten history, never a same-SHA dedup twin. A dispatch is a
  deliberate proof of a chosen ref, not branch lineage
  ([#979](https://github.com/Mithril-mine/libmdbx-devel/issues/979)). A `schedule` run (the
  weekly coverage export) is not branch lineage either: it is never cancelled as superseded
  or rewritten history and never preserved, so a master push inside its window leaves it in
  flight ([#1037](https://github.com/Mithril-mine/libmdbx-devel/issues/1037)). A follow-up commit that touches no common-prefix file keeps the superseded
  run alive — its in-flight cells are provably unaffected — and spawns only the complement
  of the preserved selection; any common-code change still cancels-and-reruns. Branch names
  are normalized (`refs/heads/` stripped) before the Actions API call, so supersede works
  for pushes too, not only for PRs.
<!-- @anchor: ci-inert-docs-tier -->
- **The inert-docs tier** — the first tier of the change selection
  (`tests/ci/select-cells.py`): a diff whose every changed path is `docs/**`
  or a repository-root `*.md` carries nothing any build cell compiles or
  runs, so the dispatcher selects no build cell at all — the orchestrator
  answers `skip` with the `inert-docs` reason (the same skip mechanic as the
  same-SHA dedup), the `run` matrix stays skipped, and the cheap always-on
  checks still run (`validate-config`, clang-format, the anchor scan, the
  tests/ci pytest suite). The `dist` proof splits off the gate by the diff's
  second attribute: a diff entirely under `docs/**` reaches none of the
  archive's literal make rules (docs/ru and docs/en enter `DIST_EXTRA`
  dynamically), so its dist skips with the gate; a diff carrying a
  repository-root `*.md` — README.md, ChangeLog.md, SECURITY.md, the
  AGENTS/CONTRIBUTING-for-amalgama sources — is the archive's cargo built by
  literal rule names, and its `dist_relevant` answer keeps the dist job
  running (a rename or a removal of one of them is exactly the failure dist
  exists to catch). Nothing else shrinks: a mixed docs+code diff hits a
  common prefix and selects the whole change-addressed gate; anything
  non-common — `skynet/**` and `examples/**` included, they hold live code —
  selects `push-quick` as before; a missing base anchor still selects the
  fail-safe. The detection lives in the selector alone and fails open to
  the prefix policy, an empty selection is its only empty answer (a
  selection failure raises and reaches the fail-safe instead), so every
  error path adds CI, none removes it. The side workflows carry `paths:`
  filters of the same shape (`ci-probes`, `ci-special-builds` — the
  build-input prefixes of the gate plus their own file;
  `ci-mcp-shared-graph-memory` — the same plus
  `skynet/MCP-shared-graph-memory/**`), so a docs-only change spawns none of
  them; `ci-docs` (cheap and doc-sensitive) and `ci-codegraph` (already
  filtered) stay untouched.
- **Runner** — `.github/workflows/ci-run.yml` (`workflow_call`): checkout ref (fetch-depth 0 +
  tags), optional `setup-ndk` (Android `ndk` field) with NDK_PATH/ANDROID_NDK_HOME export,
  toolchain env (a registry `PATH` entry is prepended to the runner PATH in-process by
  `run-cell.py`), the registry install steps (`install` argv lists, in-process by
  `run-cell.py`, before the configure — any failure, including the executable not being
  found, fails the cell), configure+build (with `--config` for multi-config generators; Ninja only when the cell does
  not pin `-G`/`-A`/`-T`), ctest per-cell regex/exclude and `-C` config (skipped for
  `build_only`), artifacts on failure. Emulator cells (`emulator` field) run the whole build +
  test replay after the emulator boot step (`tests/ci/android-emulator-boot.sh`: two bounded
  boot attempts, the emulator log tail on failure) instead of the plain build step.
- **Profile table** (the roles; the sizes are the registry's own —
  `tests/ci/select-cells.py --profile <name>` answers one, and a stated count that
  the registry does not have fails the `validate-config` structure check):

  | Profile | Use |
  |---|---|
  | `push-quick` | every push (master) / PR gate baseline |
  | `win-gate` | added on common-code changes (Windows axis matrix, full scope nightly) |
  | `full` | with the change-addressed gate, the fail-safe of the orchestrator; on-demand dispatch |
  | `coverage` | coverage-export cells |
  | `linux-locking` | MDBX_LOCKING flavors (SYSV/1988/2001/2008 x gcc/clang, Linux-only — fixed on Windows) |
  | `win-arm64` | ARM64-Windows cells |
  | `android-emulator` | android emulator pilot |
  | `linux-nightly` | `ci-linux` schedule (+ the classic `make check` gate) |
  | `mac-nightly` | `ci-macos` schedule (incl. the three `macos-lock-futex*` cells) |
  | `android-nightly` | `ci-android` schedule (the r26d/r27d build-only matrix + the r29 arm64 gate + the emulator pilot) |
  | `win-nightly` | `ci-windows` schedule (the settled option-deviation cells + the static/CRT/toolset/target legs) |
  | `compat-audit-windows` | `ci-windows` schedule, the Thursday compat-audit night two hours before the nightly (the profile-less win-cxx standard-matrix mass) |
  | `compat-audit-android` | `ci-android` schedule, the Thursday compat-audit night two hours before the nightly (the profile-less build-only android compile checks) |

  The compat-audit night — the registry's on-demand compatibility capacity
  (the cells of no other profile) run as a periodic gate, its reds triaging
  like any red — is stated canonically in
  [tests/AGENTS.md](../../tests/AGENTS.md),
  `@anchor:tests-agents-md-coverage-honesty`.

  The nightly control cell is not a profile: `ci-linux-control.yml` (schedule cron `42 0 * * *` + `workflow_dispatch`) runs `make check`, `test-ubsan`, `test-asan` and the C++11 `test-assertion` in one strictly-sequential run with its own concurrency group.

- **master-config rule**: GitHub `repository_dispatch`/`schedule` fire only if the workflow file
  exists on the default branch and run against its HEAD; SourceCraft reads CI config from
  `master`. Requested refs are passed explicitly and checked out inside the runner.
<!-- @anchor: ci-two-ref-dispatch-contract -->
- **Two-ref dispatch contract**: a dispatch that names a ref selects and executes on different
  refs. Every `resolve` job (`ci-dispatch.yml`, the platform workflows) checks out the
  repository without `ref:` — the pushed commit for `push`, the PR merge commit for
  `pull_request`, the default branch's HEAD for `repository_dispatch` and `schedule`, the
  fired-from branch for a `workflow_dispatch` — and the selection (which cells and profiles
  the run executes) resolves from the registry of that checkout (`tests/ci/config.json`); for
  a dispatch that checkout is the default branch's HEAD. The dispatch executes on the ref it
  names: `client_payload.ref` (the `EVENT_REF` environment of the resolve step) travels
  through the `ref` output of the `resolve` job into the `ref` input of `ci-run.yml`, whose
  `checkout` step reads it — the dispatched checkout supplies the sources, `tests/ci/config.json`
  and the scripts the steps invoke (`tests/ci/run-cell.py` and friends), not the step
  definitions: a reusable `uses: ./.github/workflows/ci-run.yml` is loaded from the same
  commit as the caller workflow
  ([Reusing workflows](https://docs.github.com/en/actions/using-workflows/reusing-workflows)),
  and `repository_dispatch` runs the caller from the default branch. A bare dispatch of
  `ci-dispatch.yml` selects and executes on the same commit: its `ref` output is empty and
  `ci-run.yml` checks out `inputs.ref || github.sha`. The default branch's
  registry must therefore cover the ids of every branch: a cell id that exists only on a
  branch is not dispatchable until it reaches the default branch; a dispatch names an id the
  default branch knows, at a ref that carries its definition too; a branch that renames or
  removes a cell cannot be dispatched under the new name before the default branch has it.
  An id the default branch's registry knows but the dispatched ref's registry lacks is refused
  by name at the ref — the `detect emulator cell` step of `.github/workflows/ci-run.yml` reads
  the checked-out ref's registry and fails the cell with a named error
  ([PR 948](https://github.com/Mithril-mine/libmdbx-devel/pull/948)); an id unknown to the
  default branch's registry is refused by `tests/ci/resolve-cells.py` in the `resolve` job
  itself. On `push` and `schedule` — and a bare dispatch of the platform workflows, which hand
  the cell jobs `${GITHUB_REF_NAME:-master}` — the resolve job hands the cell jobs a branch
  name, not a SHA: a commit landing between the resolve job and the cell jobs moves the
  execution past the registry that was read. The
  `pull_request` gate carries a milder split of the same kind: the `resolve` job selects from
  the registry of the PR merge commit, while the cell jobs check out the PR head SHA
  (`PR_HEAD_SHA` travels through the same `ref` output). Why the selection reads the default
  branch's registry: the master-config rule above.
<!-- @anchor: ci-smoke-writemap-hang-diag-workflow -->
- **Diagnostic dispatch workflow** — `.github/workflows/ci-smoke-writemap-hang.yml`, the
  dedicated runner of the smoke-writemap hang investigation
  ([#1162](https://github.com/Mithril-mine/libmdbx-devel/issues/1162)): `repository_dispatch`
  only (the shared `dispatch-event` action and `{cell, ref}` payload), gated on a hard-coded
  allow-list of the diagnostic cell ids — the `SMOKE_EXTRA` carriers of the instrument
  branch `smoke-writemap-hang-instrument`'s registry (the start-handshake journals), which is
  also the `ref` every dispatch of the investigation must name. One cell per dispatch, no
  profiles and no matrix: the selection (`runs-on`, scope, coverage, ndk) resolves from the
  default branch's registry like every `resolve` job (the two-ref dispatch contract,
  `@anchor:ci-two-ref-dispatch-contract`), and the cell itself is the usual `ci-run.yml` leg —
  a hang dies at the ctest timeout and the journals land in the `cell-failure-<cell>` artifact
  ci-run.yml uploads on failure. Its concurrency group is per cell
  (`smoke-writemap-hang-diag-<cell>`, cancel-in-progress) and deliberately not the platform
  workflows' whole-workflow group: a diagnostic re-dispatch cancels only its own stale run,
  and a nightly gate is neither cancelled nor cancelling. Bootstrap: `repository_dispatch`
  executes the default branch's version of a workflow (the master-config rule above), so the
  workflow activates when this file merges to `master`, and the first dispatch must come after
  that merge.

## 5. Code review & merge (SourceCraft)

- PRs start as drafts (`CreatePullRequest`, `publish: false`), then `PublishPullRequest` →
  CI triggers. Link issues via `AddLinkedPRs`.
<!-- @anchor: ci-flavor-dispatch-before-ready -->
- **The flavor-dispatch rule**: an engine change that touches files of a locking flavor — or of
  any other flavor/feature whose cells are not part of the PR-time gate — proves that flavor on
  the pull-request head before leaving draft: the session's coordinator (the role that fires
  the CI runs and makes the PR ready,
  [fix-review-cycle.md](../../skynet/fix-review-cycle.md)) dispatches the flavor's cells on the
  PR head through the cell dispatch (`repository_dispatch`, `client_payload {cell, ref}`). The
  attribution is stated honestly: the check-runs attach to the default branch's commit, the
  cell jobs check out the dispatched `ref` (the two-ref dispatch contract,
  `@anchor:ci-two-ref-dispatch-contract`) — the PR's own checks list does not show them, so
  the proof is named in the PR body. Precedent:
  [PR 1042](https://github.com/Mithril-mine/libmdbx-devel/pull/1042) moved engine bodies into
  `src/lck-futex.c` — a flavor no PR-time cell compiles (its body builds only where
  `MDBX_LOCKING` selects the flavor, and `src/options.h` refuses that selection off Apple; the
  three `macos-lock-futex*` cells live in the `mac-nightly` profile only) — and left draft
  only after the three cells ran green on the PR head.
- Review: inline comments (`CreatePullRequestComment` with `anchor.path/position`, iteration),
  resolve threads (`resolution_state`), set decision `approve`/`block`/`trust`/`abstain`
  (`SetDecision`); `GetMergeChecks` shows approval/CI/conflict status.
<!-- @anchor: review-reads-frozen-tree-names-commit -->
- A review reads a frozen tree and names the commit it read; a finding about a later head
  belongs to the next round — a rebase or a force-push voids the earlier per-round deltas
  and line citations, so the rebased head is re-read, not only re-diffed
  (issue [#792](https://github.com/Mithril-mine/libmdbx-devel/issues/792), the practice of PR [#675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)).
<!-- @anchor: post-rebase-mandatory-sections-reread -->
- After a rebase, each mandatory section of the rules is re-read against the PR's own
  files, not only where a review has quoted it — the moved base may bind rules the PR has
  not been read against, and conformance precedes the merge
  (issue [#799](https://github.com/Mithril-mine/libmdbx-devel/issues/799), the incident of PR [#675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)).
- Merge: `MergePullRequest` (squash/rebase options, `delete_branch`).

### 5a. Порядок merge/rebase при переписанной базе (Kaizen, 2026-09-22)

**Класс операции:** перенос готовых веток на изменённую/переписанную базу
(напр. rebase `devel` на переписанный `master` при старте новой минорной
линии `v0.15.x`).

**Правило (рассмотреть два пути, взвесить):**

- **Путь A — «сначала влить, потом rebase» (обычно оптимальный):** все
  одобренные и готовые feature-ветки сначала `git merge` в `devel` (решая
  конфликты один раз на текущей базе), а затем **один** rebase всего `devel`
  на новую базу. Итог: один rebase покрывает сразу всё; нет дублей коммитов
  в истории; не рвётся связь с версионными тэгами (describe от новой базы,
  а не перескок через старый тэг).
- **Путь B — «сначала rebase, потом вливать по одной»:** уместен только когда
  веток мало (1–2), они независимы и готовы rebase самостоятельно, либо база
  ещё не стабилизирована и конфликты повторяются. Иначе каждая ветка требует
  отдельного rebase → копии коммитов и риск потери связи с новым тэгом.

**Когда выбирать:** если есть ≥2 готовых веток И база будет переписана —
по умолчанию путь A; путь B только по явному соображению (независимость,
нестабильность базы). После rebase обязательно проверить
`git merge-base <devel> <new-master> == <new-master>` (т.е. devel = master +
наши коммиты) и отсутствие дублированных пар `(hash, message)`.

## 6. Release process

1. Ensure `master`/dev line is green (full `test-ci-extra` + daily CI).
2. `git fetch --tags --force`; confirm a clean tree at the release tag
   (`release-assets` enforces: `git describe` must equal the clean annotated `v*` tag).
3. `make dist` → generates `dist/` (amalgamated flat sources) + verifies standalone
   `@dist-check` build (`make all check ninja-assertions` inside the copy).
4. `make release-assets` → tarballs (`libmdbx-amalgamated-<ver>.tar.{gz,xz,bz2}`,
   `.zip`, `.zpaq`).
5. Update changelogs (`ChangeLog*.md` per version file) and the version tag; publish via
   SourceCraft. The amalgamated distribution is what downstream embeds — see
   [`build.md`](build.md) §7 for what exactly ships (and the `dist-cutoff` rules that keep
   tests/dev-only code out).

## 7. Testing culture (important for contributions)

- The project relies on a **stochastic framework** (`mdbx_test`) plus deterministic regressions;
  bug fixes must first reproduce the bug (TDD red), then verify with the appropriate scenario
  (see [`build.md`](build.md) §6 and the `test-driven-development` skill).
- Issue regressions live in `tests/ut/issues/` as `<slug>-ghNNNN.c++` files named after
  their units, the `-ghNNNN` tail is the SourceCraft/GitHub issue number; new bug reports
  should add a regression there.
- `MDBX_CHECKING=2` (as CI does) surfaces internal invariant
  violations (`ENSURE`, `CHECKS0/1/2`, panic points) early.
- The `mdbx_chk -vvn[w]` step after every stochastic probe validates on-disk integrity —
  never skip it when developing engine changes.

## 8. Style & format

- LLVM code style; `clang-format` via `make reformat` (clang-format-19 preferred).
- CMake files formatted per `.cmake-format.yaml`.
- Internal API: module functions `MDBX_INTERNAL`, cross-module exports declared in
  `src/proto.h` (see [`structure.md`](structure.md) §2.0).
- Comments in this codebase are bilingual (Russian + English); match the surrounding language
  when editing.