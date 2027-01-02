---
name: using-git-worktrees
description: Use when starting implementation work, to isolate changes in a separate worktree/branch and keep the main checkout clean
when_to_use: Use when starting implementation work — isolate it in a worktree/branch inside the session's main directory.
---

<!-- generated from skills/superpowers/using-git-worktrees/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Using Git Worktrees

*Adapted from obra/superpowers (MIT). Isolate each piece of work in its own worktree/branch so
experiments and multiple tasks never pollute each other.*

## Why

- Keep `master`/main checkout clean and always buildable.
- Run several independent tasks in parallel without context switching cost.
- Trivial to discard a failed experiment (`git worktree remove --force`).

## Setup

```bash
# from the session's main checkout — the worktree lives inside it
# (the root AGENTS.md, "Work organization")
git worktree add .skynet/wt/<task> -b <branch>
cd .skynet/wt/<task>
```

Then establish the green baseline in the worktree:

```bash
make smoke && ctest --output-on-failure   # level 1-2 pulse
```

## Discipline

1. One task per worktree; branch name = task name.
2. Commit small, verifiable steps — one cause per commit, every commit working and green
   (the root `AGENTS.md`, "Git history";
   [code-style-codex.md](../../../docs/engineering/code-style-codex.md),
   "Change discipline"); see `writing-plans` /
   `executing-plans`; the commit message references the plan/issue.
3. Keep the worktree synced with `master` (`git fetch && git rebase` — merging prefers
   rebase/fast-forward, the root `AGENTS.md`, "General workflow") to avoid stale-base
   surprises, especially before publishing a PR.
4. Never build the stochastic suite in more than one worktree at once — tests use
   `/dev/shm/mdbx-test.*` / `tmp.db` paths and heavy CPU; serialize heavy runs.
5. Sanitizer builds write into the worktree build dirs — keep them out of shared paths.

## Finishing

- Push the branch, open a draft PR (SourceCraft: `CreatePullRequest`), iterate, then
  `finishing-a-development-branch` decides merge vs keep vs discard.
- After merge: `git worktree remove <wt>`, delete the branch and remove every temporary file
  the worktree produced — clean up everything (the root `AGENTS.md`, "Work organization").

## Project notes (libmdbx)

- `GNUmakefile` targets use `TEST_DB`/`TEST_LOG` under `/dev/shm` (or `/tmp`) — two concurrent
  `make smoke`/`test-stochastic` runs in different worktrees can collide on those paths;
  override with `TEST_DB=... TEST_LOG=...` when needed.
- `@buildflags.tag`, `config-gnumake.h`, `src/version.c` are generated in the worktree tree —
  they are gitignored build artifacts; do not commit them.
- `make check` builds `dist/` and `@check-install` inside the worktree — safe, but takes time
  (level 3).