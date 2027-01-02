# Engineering Documentation — Project Index for libmdbx (devel)

> **RU:** Это индекс и отправная точка по документации разработки `libmdbx-devel`.
> Здесь собрано: карта репозитория, системы сборки, внутренняя архитектура, рабочие
> процессы, тестирование и агентные практики — роевые правила и процесс знания
> живут в `skynet/`, методология навыков — в `skills/`.

This directory is the **starting point and index** for agents working in the
[`libmdbx-devel`](https://github.com/Mithril-mine/libmdbx-devel) repository.
It is maintained as the codebase evolves.

- Engineering documentation (architecture, build, tests, workflows): this directory, `docs/engineering/*`
- Agent-infrastructure material (the swarm rules, the knowledge process, MCP tools): `skynet/*`
- Integrated agent methodology (adapted from [`obra/superpowers`](https://github.com/obra/superpowers), MIT): `skills/superpowers/*` — canonical sources, with generated active copies in `.agents/skills/` and `.opencode/skills/`

---

## 1. What this project is

**libmdbx** (aka MDBX) is an extremely fast, compact, powerful, embedded, transactional
key-value database, Apache-2.0 licensed, written in C11 with an optional C++ API layer.
It is a deeply revised and extended descendant of LMDB, focused on creating unique lightweight
solutions: ACID, MVCC + copy-on-write, memory-mapped, B+tree, no WAL and no crash recovery,
wait-free parallel readers, single writer serialization.

This repository contains the **non-amalgamated development source code** (permanently in
development, not for embedding). The amalgamated, easy-to-embed source is distributed separately
via [SourceCraft](https://sourcecraft.dev/dqdkfa/libmdbx) / GitHub mirror
([Mithril-mine/libmdbx](https://github.com/Mithril-mine/libmdbx)).

Author: Leonid Yuriev \<leo@yuriev.ru\>. Home site: <https://libmdbx.dqdkfa.ru>.

## 2. Quick facts

| Aspect | Value |
| --- | --- |
| License | Apache-2.0 (since v0.13, May 2024; see `COPYRIGHT` for history) |
| Languages | C11 (`-std=gnu11`), C++17..23 for the C++ API, bash for tooling |
| Primary build | CMake (>= 3.12); legacy GNU Make (`GNUmakefile`, via `Makefile` thunk) |
| Packaging | Conan recipe (`conanfile.py`) |
| Tests | CTest-based; unit tests in `tests/ut/`, regression in `tests/ut/issues/`, framework in `tests/framework/` |
| CI | SourceCraft `.sourcecraft/ci.yaml` (Linux gcc/clang) + GitHub Actions `.github/workflows/` (cross-platform) |
| Code style | LLVM (`clang-format`, `.clang-format` at repo root) |
| Platforms | Linux, Windows (MSVC/MinGW), macOS, Android, iOS, FreeBSD, DragonFly, Solaris, NetBSD, OpenBSD, HarmonyOS, POSIX.1-2008 |
| Origin | forked from LMDB in 2015; since 2022 canonical origin on SourceCraft |

## 3. Repository map (top level)

| Path | Purpose |
| --- | --- |
| [`src/`](../../src) | Core engine, split into ~60 focused modules (public API, transactions, B-tree, GC, OS abstraction, tools, man-pages) |
| [`mdbx.h`](../../mdbx.h) | Public C API (single header) |
| [`mdbx.h++`](../../mdbx.h++) | Public C++ API (single header) |
| [`mdbx++/`](../../mdbx++) | C++ API implementation/declaration headers included by `mdbx.h++` |
| [`src/mdbx.c++`](../../src/mdbx.c++) | Non-inline part of the C++ API |
| [`tests/`](../../tests) | Test framework (`framework/`), unit tests (`ut/`), issue regressions (`issues/`), stochastic/battery scripts |
| [`examples/`](../../examples) | C and C++ usage examples, PCRF simulator |
| [`docs/`](../../docs) | Doxygen configuration and custom HTML/CSS for generated docs |
| [`cmake/`](../../cmake) | CMake helper modules (`compiler.cmake`, `profile.cmake`, `utils.cmake`) |
| [`CMakeLists.txt`](../../CMakeLists.txt) | Main CMake build; detects amalgamated vs non-amalgamated layout |
| [`GNUmakefile`](../../GNUmakefile) | Legacy GNU Make build with many targets (`check`, `smoke`, `dist`, `doxygen`, ...) |
| [`Makefile`](../../Makefile) | Thin thunk that forwards to `GNUmakefile` |
| [`conanfile.py`](../../conanfile.py) | Conan recipe with dozens of `mdbx.*` options |
| `.sourcecraft/` | SourceCraft CI config (`ci.yaml`) |
| `.github/workflows/` | GitHub Actions CI (`.github/workflows/ci-*.yml`: per-platform and per-area cells) |
| [`AGENTS.md`](../../AGENTS.md) | Agent rules: CMake+CTest for build/test, Linux+Windows required, LLVM style |
| `ChangeLog*.md` | Versioned changelogs (0.09 .. 0.13, Old) |
| `COPYRIGHT`, `LICENSE`, `NOTICE` | Legal files |

## 4. Navigation

| Document | Contents |
| --- | --- |
| [`roadmap.md`](roadmap.md) | Development roadmap: the four stages of the work, the near-term sequence, and what the roadmap does not decide (as of 2026-12-08) |
| [`backlog.md`](backlog.md) | Operational backlog to the roadmap: the work toward v0.15.1 (the fixes in flight, the mandatory and the simple ones, the release checklist); then the test-environment transition, the stage-1 continuation, what the agents wait for from the owner, tracker hygiene (as of 2026-12-08) |
| [`structure.md`](structure.md) | Full file-by-file map of the repository, classification of `src/` modules into subsystems |
| [`../ru/deep-dive/internals.md`](../ru/deep-dive/internals.md) | **How libmdbx works** (RU, published): functional architecture — subsystems, mechanisms, API entities and their interplay, top-down, without file/module binding; includes a reader Q&A section (big values vs GC, long readers vs DB growth, lazy-search cache, WAF) and a deep-dive part (LIFO, BigFoot, dupsort, DBI handles, bunch delete, range estimation, cursor tracking, nested txns, parking, on-the-fly resize, auto-compaction, defrag; LCK layout/versions, RLT slots, HSR protocol, fork(), WRITEMAP/auto-sync and recovery modes) |
| [`../en/deep-dive/internals.md`](../en/deep-dive/internals.md) | The same document in English (EN translation of the RU original) |
| [`../ru/deep-dive/improvements.md`](../ru/deep-dive/improvements.md) | Catalog of libmdbx improvements over LMDB (RU): features, API extensions, engine mechanisms, bug fixes and optimizations down to micro-details (SIMD, branchless search, atomics), with version timeline — compiled from README history and ChangeLog 0.09–0.14 |
| [`../en/deep-dive/improvements.md`](../en/deep-dive/improvements.md) | The same catalog in English (fresh EN text based on the RU original, 16 sections) |
| [`test-scenarios.md`](test-scenarios.md) | Test scenario specifications (RU) with SystemTap/DTrace probe injection points: what and how to test per subsystem, expected outcomes, and "pain points" for embedding USDT probes — a spec for the test-writing agent |
| [`module-interfaces.md`](module-interfaces.md) | Cross-module interface map: exports per module (proto.h), include backbone, verified call sites, dependency cycles |
| [`cxx-api.md`](cxx-api.md) | C++ API layer in depth: header topology, class inventory, decl/impl split, C↔C++ bridge, build/amalgamation, compiler matrix |
| [`build.md`](build.md) | Build systems (CMake, GNU Make, Conan), key options, CI matrix, testing commands |
| [`io-durability.md`](io-durability.md) | **Cross-platform I/O durability reference**: flush primitives per platform (Linux/Windows/macOS/BSD/Wine) with primary-source quotes, the device-command level (NVMe Flush/FUA/VWC, ATA FLUSH CACHE EXT, SCSI SYNCHRONIZE CACHE), volatile write cache and power loss, monitoring per level (strace/blktrace/ETW/WinDbg), repeatable measurement recipes from [issue 1015](https://github.com/Mithril-mine/libmdbx-devel/issues/1015), flush-mode→primitive mapping tables, syscall/device-command budget per durability mode and I/O leg for end-to-end tests (master vs `osal_flushmode` rework), known gaps |
| [`commit-durability-mechanics.md`](commit-durability-mechanics.md) | **Commit fixation mechanics** ([issue 564](https://github.com/Mithril-mine/libmdbx-devel/issues/564)): build parameters (write transports, durability modes, the write-through handle), work modes (commit/checkpoint/close, the weak commit), the API fixation path with its code points and probe sites, the crash-window registry and the recovery responsibilities per durability configuration, known gaps |
| [`../ru/deep-dive/architecture.md`](../ru/deep-dive/architecture.md) | Internal architecture (RU, published): layers, module relationships, data flow, amalgamation; compact cross-mechanism overview for external experts: MVCC, durability/flush path, GC, file growth/geometry, mmap/memory, single-writer |
| [`debugging-methodology.md`](debugging-methodology.md) | Debugging methodology: tools (`mdbx_chk`, PROFGC, `commit_latency`, sanitizers), step-by-step scenarios (growth, slow commit, MAP_FULL, corruption, long readers, fork, Windows, containers), internal debugging |
| [`glossary-compact.md`](glossary-compact.md) | Compact glossary of terms used in discussions/reformulations (writemap, WAF, overflow, subpage, stragglers, presync, etc.) |
| [`libmdbx-invariants/`](libmdbx-invariants/) | **Invariants checklist (RU)**: subsystems S1–S14, 7 critical invariants incl. cursor positioning determinism, C/C++ ABI boundary, module-risk matrix, the verification-proven catalog and its lemmas — used in every review/test |
| [`cursor-mechanics.md`](cursor-mechanics.md) (RU, canonical) / [`cursor-mechanics.en.md`](cursor-mechanics.en.md) | **Cursor mechanics (RU+EN)**: state carriers, the 9 laws, exhaustive per-family transition tables verified by the `mechanics-measure` harness (22k scenarios), cross-cursor tracking at split/merge/rebalance, the user contract — the basis for cursor verification tests |
| [`verification-state.md`](verification-state.md) | **Verification state (RU)**: what the 2026-11 verification campaign proved good per subsystem, and the follow-up watch-list with the issue links — the compact entry point for the campaign knowledge |
| [`subsystem-map.md`](subsystem-map.md) | Subsystem map S1–S14 with key `src/*` modules and refactoring risk levels (🔴🟠🟡) |
| [`module-lock-matrix.md`](module-lock-matrix.md) | Pairwise subsystem conflict matrix (HIGH/MED/LOW) + high-risk `src/*` zones for parallel work planning |
| [`test-durability-strategy.md`](test-durability-strategy.md) | Test durability strategy: `MDBX_SYNC_*` modes, speed-up transports (`/dev/shm`, RAM-disk), Quick/Full matrix |
| `test-coverage.md` (deleted 2026-11-15, no successor) | Tests → modules coverage map: which test guards which module/feature, coverage gaps |
| [`../../skynet/MCP-shared-graph-memory/docs/CODEGRAPH.md`](../../skynet/MCP-shared-graph-memory/docs/CODEGRAPH.md) | Structural refactoring map: clang-AST symbols/blocks/edges, `#if`-regions, multi-config merge (linux+win32+macos), uncovered islands, coverage/traces/probes; оркестратор `scan_all.py` (см. секцию «Многоплатформенное сканирование») |
| [`testing-methodology.md`](testing-methodology.md) | Managed/controlled testing methodology: three instrumentation channels (COLLECT/WATCH/FAULT), coverage axes, tool taxonomy, Kaizen iterations, concrete macro implementation (probe-bus) |
| [`testing-codex.md`](testing-codex.md) | **Operational codex C0–C6**: double-loop/Kaizen, test addressing (diff→labels/cells), tiering & budgets (P0–heavy), flake management, metrics/SLA, local/CI parity, corpus hygiene, temp-cleanup |
| [`test-scenarios-codex.md`](test-scenarios-codex.md) | Quality standard for `test-scenarios.md` (SC-*): mandatory fields, review checklist, verdicts, process |
| [`probe-bus.md`](probe-bus.md) | Probe-инструментарий: probe-bus (mdbx-probes) — in-process registry, `MPROBE_COLLECT/WATCH/FAULT` macros, `mdbx_probe_ctl()`, file-IPC transport, fault injection, self-tests; и каталог USDT/DTrace-маркеров (naming, enable, per-marker table, SystemTap fault injection, platform validation status) |
| [`systemtap-reference.md`](systemtap-reference.md) | SystemTap reference: user-space/kernel domains, session architecture, statement-probe syntax, target variables, observation vs injection, examples, error checklist |
| `coverage-pilot-inventory.md` (deleted 2026-10-23, no successor) | Coverage-pilot inventory: per-test → module/function mapping, reachable-target accounting, success metric |
| [`testing-infra-v3.md`](testing-infra-v3.md) | Testing Infrastructure v3 (implemented): three-tier change addressing (an inert docs-only diff selects no build cell), orchestrator supersede/preservation, runner, profiles, validation gates |
| `techdebt.md` (deleted 2026-11-02, no successor) | Tech-debt inventory from source scan: TODO/FIXME/workaround markers by category |
| [`workflows.md`](workflows.md) | Git branching, PR/review flow, CI triggers, release & amalgamation process |
| [`code-style-codex.md`](code-style-codex.md) | Code style codex: the style, correctness and performance rules in one place (AGENTS.md cites it, does not restate it) |
| [`interrelations-codex.md`](interrelations-codex.md) | Interrelations codex: enumerate before designing, respect what is enumerated, record what was discovered |
| [`pre-publish-checklist.md`](pre-publish-checklist.md) | Pre-publish self-review checklist: correctness, tests and process items to run before requesting review |
| [`skills/README.md`](../../skills/README.md) | Skills catalog (canonical sources): profiles per task type, shared skills, superpowers methodology; generated active copies live in `.agents/skills/` and `.opencode/skills/` |
| [`skills/superpowers/README.md`](../../skills/superpowers/README.md) | Integrated agent methodology (Superpowers): what was taken, why, and how to use it |
| [`skills/refactor/`](../../skills/refactor/SKILL.md) | Agent skill: safe, behavior-preserving refactoring (Fowler catalog, smells, safety, test-gated steps); adapted from [`MuhiminOsim/code-refactoring-skill`](https://github.com/MuhiminOsim/code-refactoring-skill) (MIT) |
| [`skills/cpp/modern-cpp-en/`](../../skills/cpp/modern-cpp-en/SKILL.md) | Agent skill: Modern C++ (C++20/23/26) engineering guide (API design, error handling, concurrency, build acceleration, clang-tidy); adapted from [`huxint/cpp-standing-skill`](https://github.com/huxint/cpp-standing-skill) (MIT) |
| [`../../skynet/AGENTS-swarm.md`](../../skynet/AGENTS-swarm.md) | The swarm's own rules: how the file is loaded, object ownership and the registry, the MCP servers and the store's write policy, skills mapping and update |
| [`../../skynet/knowledge-codex.md`](../../skynet/knowledge-codex.md) | The knowledge process codex: what knowledge is, its layers and lifecycle, the delivery card, the two loops, the metrics — the single source of those rules |
| [`../../skynet/knowledge-gate.md`](../../skynet/knowledge-gate.md) | The knowledge gate: the consult-before-first-edit hook, its journal and counters, the experiment's term and rollback trigger |
| [`../../skynet/fix-review-cycle.md`](../../skynet/fix-review-cycle.md) | The fix-and-review cycle of subagents: the roles, the steps, the reviewer's brief, the knowledge card and the task trail |
| [`../../skynet/background-round-task.md`](../../skynet/background-round-task.md) | The background round — the task the `skynet-schedule` automation executes (the start prompt: [`../../skynet/background-round-start-prompt.md`](../../skynet/background-round-start-prompt.md)) |
| [`../../skynet/background-round.md`](../../skynet/background-round.md) | The background round rules: the order, bounds and rights of the scheduled maintenance round |
| [`../../skynet/self-improvement.md`](../../skynet/self-improvement.md) | Self-improvement: how the rules learn from the work — the two loops, rule changes with their incidents, the metrics |
| [`../../skynet/git-history-policy.md`](../../skynet/git-history-policy.md) | Git history policy: folding, rewriting bounds, publication |
| `../../skynet/tools/peak_hours.py` | Agent-infrastructure tool of the swarm (usage in the script's docstring) |

## 5. Agent quick start

Depending on the task, start from:

- **Build / configure / test commands** → [`build.md`](build.md)
- **Where is module X / what does file Y do** → [`structure.md`](structure.md)
- **Who calls what / module interfaces** → [`module-interfaces.md`](module-interfaces.md)
- **How the engine works internally, invariants** → [`../en/deep-dive/architecture.md`](../en/deep-dive/architecture.md)
- **Debugging a slow/corrupt/growing DB, tools and scenarios** → [`debugging-methodology.md`](debugging-methodology.md)
- **How libmdbx works (functional view, RU, reader Q&A + deep dives)** → [`../ru/deep-dive/internals.md`](../ru/deep-dive/internals.md)
- **C++ API / classes / wrappers** → [`cxx-api.md`](cxx-api.md)
- **How to write tests / achieve full coverage (channels, axes)** → [`testing-methodology.md`](testing-methodology.md)
- **Operational test rules & CI budgets (tiers, flaky, SLA)** → [`testing-codex.md`](testing-codex.md)
- **Test scenarios as specs for test writers** → [`test-scenarios.md`](test-scenarios.md)
- **Managed fault injection / probing in tests** → [`probe-bus.md`](probe-bus.md)
- **Critical invariants to check in reviews/tests** → [`libmdbx-invariants/review-checklist.md`](libmdbx-invariants/review-checklist.md), [`subsystem-map.md`](subsystem-map.md)
- **What the verification proved / what to watch next** → [`verification-state.md`](verification-state.md), campaign [#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485)
- **Subsystem conflict zones for parallel work** → [`module-lock-matrix.md`](module-lock-matrix.md)
- **Test durability modes / speed-up transports** → [`test-durability-strategy.md`](test-durability-strategy.md)
- **What each flush primitive guarantees per platform / what reaches the medium** → [`io-durability.md`](io-durability.md)
- **What to refactor first / known debt** → the `TODO`/`FIXME`/`workaround` markers of `src/`
- **Refactoring / smells / cleanup workflow** → [`skills/refactor/`](../../skills/refactor/SKILL.md)
- **Writing or reviewing C++ (API layer)** → [`skills/cpp/modern-cpp-en/`](../../skills/cpp/modern-cpp-en/SKILL.md)
- **How to contribute / open PR / run CI** → [`workflows.md`](workflows.md)
- **Feature design, planning, TDD, debugging** → [`skills/superpowers/README.md`](../../skills/superpowers/README.md)
- **The knowledge process: what to consult and record** → [`../../skynet/knowledge-codex.md`](../../skynet/knowledge-codex.md)
- **The fix-and-review cycle, the reviewer's brief, the task trail** → [`../../skynet/fix-review-cycle.md`](../../skynet/fix-review-cycle.md)
- **Code style / correctness / performance rules** → [`code-style-codex.md`](code-style-codex.md)
- **What to enumerate before a change (interrelations)** → [`interrelations-codex.md`](interrelations-codex.md)
- **Self-check before requesting review** → [`pre-publish-checklist.md`](pre-publish-checklist.md)
- **How the rules learn (self-improvement)** → [`../../skynet/self-improvement.md`](../../skynet/self-improvement.md)
- **The background round (scheduled maintenance)** → [`../../skynet/background-round-task.md`](../../skynet/background-round-task.md), [`../../skynet/background-round.md`](../../skynet/background-round.md)

Common entry points in the code:

- Public C API surface: [`mdbx.h`](../../mdbx.h)
- Public C++ API surface: [`mdbx.h++`](../../mdbx.h++)
- Engine internals umbrella headers: [`src/internals.h`](../../src/internals.h), [`src/essentials.h`](../../src/essentials.h), [`src/preface.h`](../../src/preface.h), [`src/options.h`](../../src/options.h)
- Build options reference: [`src/options.h`](../../src/options.h) and `make options`
- Test registration: [`tests/CMakeLists.txt`](../../tests/CMakeLists.txt)

## 6. Maintenance of this index

When the repository changes significantly (new modules, moved subsystems, changed build
targets), update the corresponding document. Keep the top-level map and the `src/`
classification in [`structure.md`](structure.md) in sync with the actual tree.

Each mandatory-context document also lists its *known gaps*
([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-doc-map`): a gap is closed
by the work that met it (AGENTS.md, `@anchor:agents-md-interrelations`) and
by the background round
([skynet/background-round.md](../../skynet/background-round.md)),
which follows the `documentation` profile
([skills/profiles/documentation/SKILL.md](../../skills/profiles/documentation/SKILL.md)).
