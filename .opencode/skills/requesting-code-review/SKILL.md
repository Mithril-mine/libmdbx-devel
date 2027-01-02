---
name: requesting-code-review
description: Use after implementing a change, before submitting it for review, to self-check the work and prepare a reviewable PR
when_to_use: Use after implementing a change — self-check against the pre-publish checklist and prepare a reviewable draft PR.
---

<!-- generated from skills/superpowers/requesting-code-review/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Requesting Code Review

*Adapted from obra/superpowers (MIT). A good review starts with a self-review and a clear,
reviewable PR.*

## Before asking for review (self-check)

1. **Run the appropriate verification levels** (`verification-before-completion`).
2. **Run the pre-publish self-review checklist** — the root
   [AGENTS.md](../../../AGENTS.md), "Pre-publish self-review checklist"; it subsumes the
   diff re-read (meaningful names, minimal change, no dead code or leftover debug, comments
   explain *why*) and the project rules (LLVM style, the frozen disk format, `dist-cutoff`,
   Windows + Linux, fast deterministic test coverage).

## Writing the PR

On SourceCraft (see [`SourceCraft platform notes`](../../../docs/engineering/README.md)):

- Title: imperative, concise; describe what and why.
- Description: problem → approach → tests/verification (with commands) → any trade-offs; the
  body carries the verification evidence and the interrelations enumeration
  ([code-style-codex.md](../../../docs/engineering/code-style-codex.md),
  "Change discipline"; the root `AGENTS.md`,
  `@anchor:agents-md-interrelations`).
- Link the issue(s): `AddLinkedPRs`; a PR that fully fixes an issue says
  `Closes <the issue's full URL>` (the root `AGENTS.md`, "General workflow").
- Start as a draft (`CreatePullRequest`, publish=false) and go ready-for-review only when the
  work is complete and CI is green (the root `AGENTS.md`, "Work organization"); then
  `PublishPullRequest` — CI runs on the three Linux workflows.
- Add a review checklist in the description if the change is non-trivial.

## Review request etiquette

- Ask reviewers to focus on specific risky areas (e.g., "please scrutinize page-state logic").
- Do not rush; reviews of engine changes need time.
- Be prepared to answer "why not alternative X" — the brainstormed design doc helps here.

## Project notes (libmdbx)

- Review comments on SourceCraft are anchored to file+position and iterations
  (`CreatePullRequestComment`); resolve threads via `resolution_state`.
- Decision tool `SetDecision`: `approve` / `block` / `trust` / `abstain` — `block` signals
  must-fix issues.
- Typical review focus: `src/proto.h`-declared interfaces, `MDBX_txn`-layout touches, GC/MVCC
  invariants ([`architecture.md`](../../../docs/en/deep-dive/architecture.md), `@anchor:architecture-refactoring-invariants`), test quality and
  placement (`tests/ut/` vs `tests/ut/issues/`).
