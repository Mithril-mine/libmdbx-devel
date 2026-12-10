# Superpowers — integrated agent methodology

> Part of the [skills index](../README.md).
> Adapted from [`obra/superpowers`](https://github.com/obra/superpowers) (MIT License,
> © Jesse Vincent / Prime Radiant) — an agentic skills framework and software-development
> methodology. This directory contains **project-adapted** skill files (SKILL.md) tuned for
> libmdbx development on the SourceCraft platform.

---

## 1. What was integrated and why (review & rationale)

| Tier | Skill | Verdict | Rationale |
| --- | --- | --- | --- |
| 1 (core workflow) | `brainstorming` | ✅ take | Design refinement before coding; matches the Architect-mode loop; complex engine features benefit from Socratic questioning and design docs |
| 1 | `writing-plans` | ✅ take | Bite-sized actionable tasks (exact files, verification steps) — the backbone of the whole workflow |
| 1 | `executing-plans` | ✅ take | Batch execution with human checkpoints; maps cleanly onto this platform's task/todo flow |
| 1 | `test-driven-development` | ✅ take | RED-GREEN-REFACTOR is mandatory here: heavy test culture (ut/, issues/, stochastic), any fix must be proven by a failing test first |
| 1 | `systematic-debugging` | ✅ take | The repo ships exploits/ and issue regressions; root-cause discipline fits ASAN/UBSAN/gdb work |
| 1 | `verification-before-completion` | ✅ take | Pairs with debugging: "prove it's fixed" via mdbx_chk, sanitizers, stochastic runs |
| 2 (collaboration) | `requesting-code-review` | ✅ take | SourceCraft has full PR-review tooling (SetDecision, comments) |
| 2 | `receiving-code-review` | ✅ take | Completes the review loop |
| 2 | `using-git-worktrees` | ✅ take | Parallel branches without context switches; standard for multiple in-flight tasks |
| 2 | `finishing-a-development-branch` | ✅ take | Merge/PR decision workflow — maps to SourceCraft PublishPullRequest/MergePullRequest |
| 3 (deferred) | `subagent-driven-development` | ⏸ defer | Not taken: subagents are dispatched by the owner's cycle, [`skynet/fix-review-cycle.md`](../../skynet/fix-review-cycle.md) |
| 3 | `dispatching-parallel-agents` | ⏸ defer | Parallel subagents on a single-writer C engine risk interference; low near-term value |
| 3 | `writing-skills` | ⏸ defer | Meta-skill for authoring new skills; load it when we need to write our own SKILL.md files |
| — | `using-superpowers` (bootstrap) | ♻️ replaced | Original relies on Claude Code hooks/CLAUDE.md; its essence (when each skill triggers) is captured here and in `../AGENTS.md` |

## 2. How skills trigger

The methodology forms a pipeline; agents should consult the relevant skill **before** acting:

```mermaid
flowchart LR
    A[Task arrives] --> B[brainstorming - refine design]
    B --> C[writing-plans - task breakdown]
    C --> D[using-git-worktrees - isolated branch]
    D --> E[test-driven-development - RED GREEN REFACTOR]
    E --> F[executing-plans - batch with checkpoints]
    F --> G[requesting-code-review / receiving-code-review]
    G --> H[finishing-a-development-branch - merge or PR]
    E -.bug found.-> I[systematic-debugging + verification-before-completion]
```

## 3. Adaptation notes

- **Frontmatter**: kept `name` + `description` (Roo Code / SourceCraft compatible).
- **Platform**: Claude-specific tool names replaced by platform-neutral wording; PR/CI steps
  reference SourceCraft MCP tools (see [`docs/engineering/README.md`](../../docs/engineering/README.md)).
- **Project**: each skill has a "libmdbx project notes" section with concrete commands
  (`make smoke`, `ctest`, `make test-asan/ubsan/memcheck`, `tests/stochastic.sh`, `mdbx_chk`,
  `tests/ut/` + `tests/ut/issues/` placement).
- **Language**: skills are written in English; they may contain Russian annotations where the
  codebase itself uses Russian comments.

## 4. Upstream & license

- Upstream: <https://github.com/obra/superpowers>, MIT License (see `LICENSE` there).
- These files are adapted summaries; the authoritative methodology lives upstream.
- Local adaptations © 2026 project contributors; keep the MIT notice when redistributing.

## 5. Skipped skills — revisit triggers

- `subagent-driven-development` — the platform has a subagent dispatch, and the owner's cycle
  ([`skynet/fix-review-cycle.md`](../../skynet/fix-review-cycle.md)) is its local form; taking this
  upstream skill is the owner's decision.
- `dispatching-parallel-agents` — revisit for independent, file-disjoint tasks (e.g., doc work).
- `writing-skills` — load from upstream when authoring a new project skill.