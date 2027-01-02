---
name: writing-plans
description: Use after design approval, to turn a design into a detailed implementation plan with small, verifiable tasks
when_to_use: Use after a design is approved — turn it into an implementation plan of small, verifiable tasks with exact file paths and verification steps.
---

<!-- generated from skills/superpowers/writing-plans/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Writing Plans

*Adapted from obra/superpowers (MIT). Turns an approved design into a checklist of
bite-sized engineering tasks, each with exact file paths, expected changes and verification
steps — clear enough for a fresh agent to execute without design decisions.*

## Purpose

Produce the plan that `executing-plans` (or the platform's todo list) will drive. The plan is
the contract between design and implementation.

## Rules

1. **Small tasks**: each task = 2–5 minutes of focused change (one file, one concern).
2. **Exact locations**: every task names concrete files and, where useful, functions/line areas
   (use [`structure.md`](../../../docs/engineering/structure.md) module map and `src/proto.h`).
3. **Verification per task**: each task lists how to prove it works (build, specific test,
   sanitizer, `mdbx_chk`).
4. **Order matters**: dependencies first (foundation → feature → tests → docs → cleanup).
5. **No design drift**: the plan implements the brainstormed design; note deviations explicitly.

## Plan structure

```markdown
# Plan: <title>

## Context
(1-3 sentences: goal, link to design doc)

## Tasks
- [ ] 1. <title> — <file(s)> — <what changes> — <verify by>
- [ ] 2. ...
...

## Verification (whole)
- <commands proving the complete change: make smoke, ctest, test-asan, stochastic.sh ...>
```

## Task granularity examples (libmdbx)

| Task type | Example |
| --- | --- |
| Add a test | `tests/ut/issues/<unit-slug>-ghNNNN.c++` reproducing the bug, named after the unit's ctest name → `ctest -R <unit-slug>-ghNNNN` |
| Fix a function | `src/page-ops.c` `page_split()` edge case → `make test-asan && ctest` |
| Add an option | `src/options.h` + `CMakeLists.txt` + `conanfile.py` + `GNUmakefile` → build + `mdbx_chk -V` shows it |
| Test infra | new `tests/ut/<area>/<name>.c++` + registration in `tests/CMakeLists.txt` (inside `add_ut`) → `ctest -R` the kebab-case name given to `add_ut()` |

## Common pitfalls

- Planning a refactor that touches the **disk format** — prohibited (`MDBX_DATA_VERSION` is
  frozen; see architecture invariants).
- Forgetting amalgamation: build-file changes obey the `make dist` rules
  ([`build.md`](../../../docs/engineering/build.md), "Amalgamation (`make dist`)" —
  `dist-cutoff` markers, `DIST_SRC`/`DIST_EXTRA`).
- Tasks without verification: every task must end with a runnable check.

## Project notes (libmdbx)

- Baseline checks for any engine change: `make smoke`, `make test-asan`, `make test-ubsan`,
  `ctest --output-on-failure`, and for stochastic coverage `make test-stochastic`
  (see [`build.md`](../../../docs/engineering/build.md) §6).
- Keep tests in the right bucket: deterministic regressions → `tests/ut/` or `tests/ut/issues/`;
  behavior sweeps → `mdbx_test` scenarios (via `stochastic.sh` caseset).
- The plan file itself may live in `docs/engineering/` or be tracked via the platform todo list.