# CI Orchestrator — Requirements & Design

> Part of the [Skynet project index](README.md).
> Status: **authoritative specification** for `tests/ci/orchestrate.py` (the ci-dispatch
> orchestrator). Reconstructed from the documented goals (ci-dispatch.yml header, the
> orchestrator docstring, [workflows.md §4a](workflows.md), [testing-codex.md](testing-codex.md)
> C1–C4, [testing-infra-v3.md](testing-infra-v3.md), issue [#224](https://github.com/Mithril-mine/libmdbx-devel/issues/224)) and from the codified
> behavior of `tests/ci/test_orchestrate.py`. This document supersedes the phantom
> `.skynet/plans/testing-infra-v3-plan.md` pointer and resolves the contradictions listed
> in §8.
>
> Reader's note (2026-12-16): the repository no longer has the `devel` branch —
> the development line is `master` ([#916](https://github.com/Mithril-mine/libmdbx-devel/issues/916)).
> The `devel` mentions in the §8 audit rows are history, kept as written.

## 1. Purpose

ORCH-1. **Eliminate duplicate and pointless workflow runs and never lose coverage.**
The orchestrator mirrors "git describe over successful runs": the last successful
ci-dispatch run on the base branch is the diff anchor for cell selection; superseded or
history-rewritten runs on the current branch are cancelled; same-SHA duplicates keep
exactly one gate. *(orchestrate.py docstring; ci-dispatch.yml header)*

ORCH-2. **Sole ownership of cancellation.** The orchestrator is the only component that
cancels runs; ci-dispatch deliberately has no native `concurrency` group, because a
native cancel-in-progress group would blindly cancel queued/just-started runs on every
event — including runs the orchestrator intended to keep or skip. *(`ci-dispatch.yml`, the `# No native concurrency group` comment above `permissions:`;
workflows.md §4a; testing-infra-v3.md §1)*

ORCH-3. **Change addressing.** "Do not run what has not changed": the changed-path set
selects the cells (testing-codex C1). The orchestrator delegates the path→cells math to
`tests/ci/select-cells.py` and never duplicates its policy.

## 2. Inputs

ORCH-4. Invocation contract (stable; consumed by ci-dispatch.yml resolve steps):
`orchestrate.py --repo R --workflow-id W --token T --head-ref B --head-sha S
--base-ref BR --event {pull_request|push|schedule|workflow_dispatch|repository_dispatch}
--run-id N [--dry-run]`.

ORCH-5. The caller passes bare branch names in `--head-ref` (the workflow normalizes
`github.head_ref || github.ref_name`); the orchestrator strips a `refs/heads/` prefix
defensively, because the Actions API `branch=` filter silently matches nothing with the
prefix.

ORCH-6. `--run-id` identifies this run's own entry (`github.run_id`, a string) and must
be exempt from dedup and cancellation. Ids are compared as strings: the API returns int
ids, and a mixed comparison once disabled the exemption entirely (the run deduplicated
and cancelled against itself).

ORCH-7. An empty `--run-id` disables the own-run exemption; an empty `--head-ref`
(bare `repository_dispatch`) disables supersede/dedup entirely — an unfiltered run
listing would see other branches and could cancel or skip on foreign runs.

## 3. Coverage guarantees (invariants)

INV-1. **Never green with an empty matrix.** `skip=true` is emitted only when coverage
is provably provided elsewhere: a live or successful same-SHA duplicate, a stale self-skip
(the current-tip run owns the gate), or the push leg's deferral to an open pull request
(ORCH-25). A preserved-only run is not a skip: `skip=false` with the literal `[]` and
non-empty `preserved` (INV-4). `cells == ""` is emitted with `skip=true`, or — as the one
exception (INV-3) — with `skip=false` when the fail-safe selection itself failed;
`resolve-cells.py` refuses an empty selection, so the workflow fails its `resolve` job
instead of running no cell.

INV-2. **No anchor → the fail-safe.** With no successful base run in the ancestry of HEAD
(within the anchor window), the selection is the fail-safe: the change-addressed gate
plus the `full` profile (`select-cells.py --profile fail-safe`), so the run checks at
least what an ordinary push checks
([#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722)).

INV-3. **Fail-safe.** Any internal error degrades to: `skip=false`, no cancellations,
the cells of the fail-safe (INV-2) — coverage is never silently reduced. When that
selection fails too, `cells` is empty with `skip=false`, and the `resolve` job of the
workflow fails on it (INV-1). The orchestrator always exits 0
after emitting its JSON (argparse usage errors exit 2); the docstring's historical
"exit 1 = fatal" is retired (contradiction C5).

INV-4. **Preservation coverage.** Preserved in-flight cells plus the spawned complement
cover the new selection: `spawn ∪ preserved_cells ⊇ selection` for chains of preserved
runs. When nothing new is spawned, `cells` is the literal `[]` (the run job is skipped,
`dist` still runs) — an empty string stays reserved for the skip signal and, as the one
exception of INV-3, for a fail-safe selection that failed.

## 4. Anchoring & selection

ORCH-8. The diff anchor is the nearest successful base run: successful runs of the base
branch are tagged `ci-ok-<run_number>` (temporary, local, always cleaned up in
`finally`), and the tag whose SHA is an ancestor of HEAD with the minimal
`rev-list --count` distance wins.

ORCH-9. Anchor search window: successful runs are queried with a `created` window of
the last 30 days (`ANCHOR_MAX_AGE_DAYS`) — older SHAs are routinely rewritten away on
this repository and cannot be tagged; a SHA missing from the checkout is skipped with a
single summary line, not a per-SHA error dump.

ORCH-10. Base candidates: the requested base first, then `origin/master` — the repository's
default branch (the `DEFAULT_BASE` constant of `tests/ci/select-cells.py`) — as fallback
(only the main lines receive push runs, ORCH-26, so a base outside them has no anchor of
its own). The first candidate yielding an ancestor anchor wins.

ORCH-11. Selection delegates to `tests/ci/select-cells.py` (`--base <anchor>`; on no
anchor `--profile fail-safe`). Any non-zero exit is a fatal signal handled by INV-3.
An inert diff — every changed path `docs/**` or a repository-root `*.md` — is the
selector's only empty answer: exit 0 with empty stdout, the explicit marker of the
inert-docs tier (docs/engineering/workflows.md, `@anchor:ci-inert-docs-tier`); the
gate skips with the `inert-docs` reason in the JSON. The answer carries a second
attribute, dist-relevant: only a diff entirely under `docs/**` may skip the dist
proof with the gate — a diff carrying a repository-root `*.md` (the archive's cargo
built by literal make rules) answers `dist_relevant` and the dist job runs despite
the skipped gate. A detection failure inside the selector fails open to the prefix
policy (push-quick for a docs-only diff): an error may only add CI, never subtract
it.

ORCH-12. Tests-changed escalation: a diff touching `tests/` extends the scope to
`fast+hygiene` (the hygiene check guards against leftover database files). Implemented
in the workflow resolve step, not in the orchestrator.

## 5. Same-SHA dedup — the PR-wins matrix

ORCH-13. For each listed run of the head branch with `head_sha == this head_sha` and
`id != this run id`:

| this event | twin event | twin state | verdict |
|---|---|---|---|
| pull_request | push | alive | **cancel the push run, proceed** (PR wins) |
| pull_request | push | success | skip (coverage provided) |
| pull_request | push | failure/other | proceed (the gate left empty; provide the signal) |
| push | pull_request | alive or success | skip (the PR gate is authoritative) |
| push | pull_request | failure/other | proceed |
| same event | — | alive or success | skip (conservative) |
| same event | — | failure/other | proceed (a failed twin produced no result; ORCH-14) |
| any | any | cancelled | neutral — proceed (a cancelled run produced no result) |

ORCH-14. A cancelled same-SHA run must never cause a skip: it produced no result, and
skipping on top of it would leave the gate empty.

ORCH-15. Historical note: the pre-rewrite dedup skipped *each* run as a duplicate of
the other, so simultaneous push+PR start degenerated into a mutual-skip deadlock — a
green PR with the matrix never running (observed: the MSVC C7757 failure of the gh0452
fix reached master through it). The PR-wins matrix above replaces that behavior.

## 6. Supersession & preservation

ORCH-16. An unfinished run whose head is an ancestor of this run's head is **superseded**
by linear history → cancel (`kind = superseded`).

ORCH-17. An unfinished run whose head is **not** an ancestor (a force-push invalidated
its lineage) → cancel (`kind = rewritten-history`).

ORCH-18. **Preserve-unaffected supersede (issue [#224](https://github.com/Mithril-mine/libmdbx-devel/issues/224), coarse model).** A superseded run
whose follow-up diff (`run_sha...head_sha`, three-dot) touches **no** `common_prefixes`
file stays alive: its in-flight cells are provably unaffected. The new run spawns only
the complement of the preserved selection, estimated with the two-tier trigger model
(`cells_for_paths` over `git diff base...run_sha`; the selector's inert tier is
deliberately not applied here — the runs priced by the estimate are already in flight).
Requirements: the run has a base anchor. The coverage invariant INV-4 holds for chains
of preserved runs.

ORCH-19. Per-cell dependency modeling is a deliberate non-goal until the registry gains
a cell→paths map (the coarse two-tier model is a conservative superset).

ORCH-20. Only unfinished runs (`in_progress`, `queued`, `pending`, `waiting`) are
cancellable. This run's own entry is never a cancel candidate. Cancellation failures are
logged and non-fatal; `cancel_ids` records **confirmed** cancellations only.

ORCH-28. **Explicit dispatches are proofs of a chosen ref, not branch lineage.** The
orchestrator is never invoked for the dispatch events themselves: the dispatch legs of
ci-dispatch.yml select their cells directly and do not call it, so the exemption
concerns the runs listed for a push or a pull_request gate. A run whose event is
`repository_dispatch` or `workflow_dispatch` takes part in neither role: it is never
cancelled as superseded or rewritten history, and it is never a same-SHA dedup twin.
A `repository_dispatch` run is created on the default branch (`head_branch` is master,
`head_sha` is master's tip at the trigger whatever `client_payload.ref` names), so a
push gate would otherwise read it as an old lineage run and cancel it mid-build; a
`workflow_dispatch` run on a pull request branch carries the PR's head SHA and would
otherwise make the PR's own gate defer to it as a duplicate (the observed runs and the
mechanism: [#979](https://github.com/Mithril-mine/libmdbx-devel/issues/979)).

ORCH-29. **A `schedule` run is a proof of a calendar, not of branch lineage.** The
orchestrator is never invoked for the `schedule` event itself (the schedule leg of
ci-dispatch.yml selects its cells directly and does not call it), so the exemption
concerns the runs listed for a push or a pull_request gate: a run whose event is
`schedule` is never cancelled as superseded or rewritten history and never preserved
(ORCH-18) — the weekly coverage export is created on the default branch (`head_sha`
is master's tip at the trigger) and runs for hours, so the next master push inside
its window would otherwise read it as an old lineage run and cancel it mid-build,
and the master push almost always touches a `common_prefixes` file, so the ORCH-18
carve-out does not rescue it. The gate itself proceeds — the export neither cancels
nor blocks it. Unlike the explicit dispatches (ORCH-28), the exemption covers the
supersession role only: a `schedule` run at the same SHA still acts as a same-SHA
dedup twin (ORCH-13, the conservative row). (The observed cancellation of the weekly
export: [#1037](https://github.com/Mithril-mine/libmdbx-devel/issues/1037).)

## 7. Staleness

ORCH-21. Before touching anything, the orchestrator reads the branch tip
(`GET branches/<head_ref>`). When the tip differs from this run's head SHA, the run is
**stale** (it sat queued while the branch moved on): it skips itself — the current-tip
run owns supersede/dedup — and cancels nothing. A stale run that would classify the
current tip as "rewritten history" must not kill the authoritative gate.

ORCH-22. If the branch-tip lookup fails, no verdict is possible and the previous
behavior is kept ("assuming this run is current").

ORCH-26. **The ci-dispatch push trigger is restricted to the main line
(master).** A feature branch with an open PR is covered by its
pull_request run; firing both for the same branch made the runs supersede
each other, and the cancelled duplicate surfaced as red cancelled checks on
the PR. A branch without a PR can be gated on demand via
workflow_dispatch/repository_dispatch (the orchestrator's push leg and its
ORCH-25 deferral remain in force for the main-line pushes and as a second
line of defense during PR creation).

ORCH-25. **The push leg defers to an open pull request for its branch.** A
branch push with an open PR fires both gates at the same moment; under the
PR-wins priority the PR run would cancel the push run, surfacing red
cancelled checks on the PR. Instead, the push run checks for an open PR on
its branch and skips itself green — the PR gate covers the same SHA. A
failed open-PR lookup keeps the previous behavior. (INV-1: the coverage is
provided by the PR gate.)

ORCH-27. **The pull_request leg is unfiltered.** Only the push leg is
restricted to the main line (ORCH-26); the pull_request trigger carries no
`branches` filter. A filtered pull_request leg silently disabled the whole
gate when a PR was temporarily retargeted to a non-main base (a stacked
integration): the sibling unfiltered workflows kept running, the base's
later automatic return fired no event, and the PR head stayed without any
dispatch run or matrix (observed on PR [#492](https://github.com/Mithril-mine/libmdbx-devel/pull/492)). The gate must follow the PR
whatever its current base is; a stacked base gets gated the same way.

## 8. Contradictions resolved (from the source inventory)

| # | Contradiction | Resolution |
|---|---|---|
| C1 | ci-dispatch header mentions `CI_PUSH_CAP`, which exists nowhere | header comment corrected (the cap is `select-cells --cap N`, currently unused on push) |
| C2 | header said push = "diff vs previous commit, branches devel/master"; actual = any branch, orchestrated diff vs the nearest successful base | header rewritten to the shipped semantics |
| C3 | cell counts differ across docs (5/7, 148/24, 186/190/192) | counts are stated nowhere — the registry answers them (its length, `tests/ci/select-cells.py --profile <name>`); a stated count that the registry does not have fails the `validate-config` structure check |
| C4 | v2 design doc describes merge-base diff and a dispatcher-owned schedule | v2 doc is explicitly labeled background; this document defines the shipped semantics |
| C5 | docstring "exit 1 = fatal" vs always-exit-0 fail-safe | exit contract redefined: always 0 after JSON; argparse usage errors exit 2 |
| C6 | skynet `fact:testing:ci-state` describes v2 | knowledge record to be updated separately (memory-codex procedure, not this document) |

## 9. Decision flow (normative)

1. Token gate: empty token → INV-3 fail-safe.
2. Base anchor loop over candidates (ORCH-8..10): tag successful runs → nearest
   ancestor → break on first hit.
3. Branch normalization (ORCH-5); empty head_ref → skip steps 4–5.
4. Run-level self-skip gates: staleness (ORCH-21..22) and the push leg's
   open-PR deferral (ORCH-25) → `skip=true`, no listing, no cancellations.
5. Head-branch run listing (paginated; no event/status filter): classify every run —
   same-SHA dedup (ORCH-13), finished runs are not cancellable, own entry exempt, dispatch
   runs exempt from both roles (ORCH-28), schedule runs exempt from the supersede role
   (ORCH-29), supersede/rewritten/preserve per §6.
6. Cell selection: skip → `""`; preserved → spawn complement (or literal `[]`);
   anchor → `--base`; no anchor → `--profile fail-safe`.
7. Fail-safe wrap (INV-3); `finally` cleanup of `ci-ok-*` tags; one JSON line on
   stdout; exit 0.

## 10. Observability

ORCH-23. All decisions go to stderr with the `orchestrate: ` prefix (anchor verdict,
stale skip, duplicates, supersessions, preservations, preserve/spawn/duplicated
metrics, selection counts, dead-SHA summary, fatal). The workflow echoes stdout only;
stderr is for humans and the CI log.

ORCH-24. `--dry-run` prints the would-be plan (tags, cancellations, cleanup) without
touching anything.

## 11. Requirements → tests traceability

Every behavioral requirement carries a test in `tests/ci/` — `test_orchestrate.py` for the
orchestrator (fake Actions-API harness over real git objects, per
[testing-infra-v3.md](testing-infra-v3.md) §"Extending"), `test_resolve_cells.py` for the
matrix resolver; the `validate-config` job of every dispatch and `make test-ci-config` run
them. The rewrite keeps a 1:1 mapping of the pre-existing tests and adds
coverage for the previously untested policies: cancelled-twin neutrality, failed-twin
rerun, fail-safe path, empty-token gate, base-candidate fallback, `cleanup_tags`
placement, `--dry-run`, partial-cancel accounting, branch-tip lookup failure, multiple
preserved runs, `cells_for_paths` tiers, `select_cells` failure → the fail-safe, three-dot
diff semantics, empty run-id edge, stale output shape, listing pagination. The
combination matrix (event × twin status × twin conclusion × stale × anchor) asserts
INV-1 exhaustively.

The tests of the fail-safe record what the orchestrator asks for and assert it afterwards —
an assertion inside the stub would be swallowed by the fail-safe itself, which asks a second
time. The fail-safe is checked against the registry to contain the gate
([#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722)), and the refusal of an
empty selection — the half of INV-1 that lives in the matrix resolver — is tested in
`tests/ci/test_resolve_cells.py`.
