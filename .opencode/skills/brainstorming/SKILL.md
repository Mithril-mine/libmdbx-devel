---
name: brainstorming
description: Use before writing code or making design decisions, to refine rough ideas into a validated design through questions and incremental presentation
when_to_use: Use when a task is vague, large, or has design trade-offs — before writing any code, to reach a validated design document.
---

<!-- generated from skills/superpowers/brainstorming/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Brainstorming

*Adapted from obra/superpowers (MIT). Use when a task is vague, large, or has design trade-offs —
especially for engine internals, API changes, or test-infrastructure work in libmdbx.*

## Purpose

Turn a rough idea into a **design document** that a plan can be built from — before any code is
written. Exploration happens here, in conversation, not in the codebase.

## When to use

- New features or behavior changes (API, build/test infrastructure, engine internals).
- Bug fixes where the *right* fix is unclear.
- Any task with meaningful alternatives or risk.

## Process

### 0. Divergent seed (Vision)

Перед сходимостью к «стандартному» решению — обязательный дивергентный шаг.
Сгенерировать веер из 5–7 РАЗНЫХ подходов (включая «странные»), **не оценивая их
на этом шаге**. В режиме нескольких агентов дивергенцию может обеспечить отдельный
эпизодический агент (одноразовый prompt, без почтового ящика). Сверять кандидатов с
[`approach-bank`](../../../skills/shared/references/approach-bank.md) (A1–A13) как с семенами
вторых путей: другой сетевой путь (A5), dogfooding технологии проекта (A6),
устранение поглощающего состояния (A7). Если интерактивный Q&A-цикл невозможен —
зафиксировать кандидатов в дизайн-документе и перейти к конвергенции;
пропускать дивергенцию нельзя.

### 1. Understand the real goal

Ask questions until the underlying problem is clear. Do not accept the first framing.
Useful prompts:

- "What is the user-visible outcome we need?"
- "What constraints exist (performance, memory, disk format, portability, amalgamation)?"
- "Who consumes this (public C/C++ API, mdbx_chk, tests, build system)?"
- "What could go wrong, and what does failure look like?"

For libmdbx, always consider the hard constraints first — see
[`architecture.md`](../../../docs/en/deep-dive/architecture.md) invariants (`@anchor:architecture-refactoring-invariants`; disk format is frozen, readers must
stay wait-free, TLS destructor contract, page-state machine).

### 2. Explore alternatives

Present 2–4 options with trade-offs (feed on the Step 0 candidates from Vision).
Do not hide the ugly ones. For example, when changing tests: extend `mdbx_test`
framework vs add standalone CTest tests vs integrate GoogleTest — each has
cost/benefit for the stochastic vs deterministic split.

### 3. Present the design in digestible sections

Show the design incrementally (overview → data structures → flow → edge cases → testing), and
pause after each part for validation. If the user pushes back, adapt — do not defend blindly.

### 4. Record the outcome

Save the agreed design as a short markdown document (e.g. under `docs/engineering/` or a design notes
file) so the subsequent `writing-plans` skill can reference it. The document should contain:
goal, non-goals, chosen approach, key trade-offs, affected modules/files, testing strategy.

## Output

A concise design document + agreement on scope. **No implementation code yet.**

## Project notes (libmdbx)

- Reference materials: [`docs/engineering/README.md`](../../../docs/engineering/README.md) index (structure/architecture/build/workflows),
  `docs/`, `ChangeLog*.md`, upstream <https://libmdbx.dqdkfa.ru>.
- Design docs touching build files obey the **dist-cutoff / amalgamation** rules
  ([`build.md`](../../../docs/engineering/build.md), "Amalgamation (`make dist`)") and the LLVM
  code style ([AGENTS.md](../../../AGENTS.md), "Formatting and warnings").
- New public API surface requires updating `mdbx.h`/`mdbx.h++` docs and usually an
  issue regression in `tests/ut/issues/<unit-slug>-ghNNNN.c++` — the source file
  carries its unit's ctest name (`tests/AGENTS.md`, "Naming and structure").
