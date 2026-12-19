# AGENTS.md — Agent Guidelines

> **Dev-only** guidance for AI agents and developers; part of the development
> tree, **not** included in `make dist` artifacts.

This is the **libmdbx-devel** development tree of _libmdbx_, an embedded
transactional key-value database. The `make dist` artifacts in the root
(`dist/`, `@dist-check/`, `@dist-check.log`, `libmdbx-sources-*.tar.gz`) are
generated and git-ignored — never edit or commit them.

## Direction: test coverage → refactoring → C++ → MithrilDB

Correctness and performance are what the project lives on; its performance
rests on deliberate micro-optimizations (§8). When rules or habits conflict:
correctness and reliability > performance > clarity and simplicity, while
concision and reuse hold always (§8). The order of work is fixed:

1. **Test coverage and test infrastructure — the current stage.** The
   refactoring of the engine (C11) as a whole waits until coverage is high
   enough.
2. **Refactoring** of the engine, under characterisation tests.
3. **C++**: the core is ported while the C API ABI holds — the reverse of
   today's dependency, where `mdbx.h++` wraps the C core.
4. **MithrilDB**: the next generation, a new format and a C++20 API
   ([README.md](README.md), "MithrilDB and Future").

Hence, for every change:

- **Tests lead**: a change to the library ships with a test pinning the
  behaviour it touches, written against the public API.
- **Engine-wide refactoring, porting and architecture work are not
  self-started**: until that stage opens, an engine change is a fix or a
  targeted optimization that adds the least new code, reusing and extracting
  what already exists (§8.5).
- **Decisions are the owner's**: what gets built — features, options, API,
  ABI, on-disk format, architecture, a new stage — is proposed by an agent,
  never decided.
- **The rules learn**: every deviation that cost work leaves behind what
  prevents its repeat — a missing record or a rule (§13).

## 1. Repository layout pointers

The structure is small and is best learned from the tree itself:

- `src/` — the library sources; the module headers (`src/proto.h`,
  `src/options.h`, `src/osal.h` and their siblings) state the module
  interfaces and the build-time options.
- `mdbx++/` — the C++ API layer (`decl_*.h++` / `impl_*.h++` between the
  `begin.h++` and `end.h++` markers), included by the amalgamated
  `mdbx.h++`.
- `tests/` — the test suite; the tests are registered in
  [tests/CMakeLists.txt](tests/CMakeLists.txt) and run by `ctest`.
- `docs/` — the Doxygen documentation sources (`Doxyfile.in`, the `.md`
  pages it includes, the styles and the templates).

The API, ABI and on-disk-format contracts are stated in the Doxygen comments
of `mdbx.h` and `mdbx.h++`, in `src/proto.h` and in the module headers —
read them before changing the engine.

## 2. File naming

- `-` (not `_`) in the names of NEW C/C++ source files and directories;
  `.c++` / `.h++` extensions for C++ sources. The existing names with
  underscores — the `mdbx++/` `decl_*.h++`/`impl_*.h++` headers, the
  `src/` logging/debug files (`logging_and_debug.c` and its siblings), the
  `tests/ut/` units (e.g. `hex_base64_base58.c++`) and the
  `tests/issues/issue_ghNNNN` files — are historical and are not renamed.
- `_` (not `-`) in Python script names.
- No stale or duplicating documentation files: outdated content is merged
  into the canonical file and the duplicate removed.

## 3. Git history

- Every commit is working and CI-green, so `git bisect` never follows
  false paths: no temporary commits, drafts or work-in-progress snapshots —
  only final, working code.
- A fix is folded into its originating commit (amend, fixup + autosquash),
  never stacked on top as a separate "fix" commit. Test additions only
  extend existing tests; corrections are squashed.
- Never rewrite across git tags; ask the owner before rewriting deeper than
  a few recent commits. Before a force-push: create a backup branch, verify
  every rewritten point locally, and push with `--force-with-lease`.

## 4. General workflow

- Method: brainstorm → plan → worktree → TDD → review → finish.
- Fix-and-review cycle: the coordinator plans a change and hands it to a
  coder subagent; two reviewer subagents review it in turn, the remarks
  going back to the coder until none is left; then CI and the first reviewer
  once more, and the pull request is made ready for review (§5).
- Work by git-flow: branch → PR → review/CI. Before merging: the history is
  clean (fix commits folded into their sources) and **all** reviewer and bot
  comments are resolved.
- Merging: prefer rebase/fast-forward; a merge commit is acceptable only
  when the PR carries several independent, non-trivial changes.
- A PR references every related item/issue and carries a GitHub-recognized
  closing signature (e.g. `Closes <the issue's full URL>`) when it fully
  fixes one.

## 5. Work organization — worktrees, session scope, PR lifecycle (MANDATORY)

- Work only inside your own worktree/workset; never modify anything outside
  it — other agents' worktrees, foreign session directories, or the main
  checkout's working files. Repository-wide maintenance (`git gc`,
  `git prune`, reflog expiry) reaches every agent's objects: an agent does
  not run it.
- A worktree/workset you create lives **inside the session's main
  directory** — not alongside it or anywhere else.
- When the work is finished, clean up everything: remove the temporary
  worktree, delete its temporary branches, and remove every temporary file
  it produced.
- Every pull request is opened as a **draft** and moves to
  **ready-for-review** only after the work is complete and its CI is green.
- A `ready-for-review` PR that violates any rule of this file may be
  deleted by the bot together with its branch.

## 6. Issues workflow

- When taking an issue, assign it to yourself.
- Do not take an issue assigned to another developer/user without an
  explicit instruction (from the owner or that assignee); in a multi-agent
  collaboration pick only unassigned issues or ones explicitly handed to
  you.
- Comments posted to issues/PRs start with the line `// skynet here`.
- Test first: if the issue already has a reproduction scenario, add a test
  modeled on `tests/issues/**` — it must fail before the fix and pass after
  (red before green).
- The fix includes an adequate ChangeLog entry in a user-facing form where
  the ChangeLog section admits it — see §7.

## 7. ChangeLog rules

The format follows [Keep a Changelog 2.0.0](https://keepachangelog.com/en/2.0.0/)
with the house deviations listed here.

- **Scope**: only user-affecting changes (reaching the amalgamated build) go
  into `ChangeLog.md`; anything else only in exceptional cases, agreed with
  the owner.
- **Curation**: curate, don't accumulate — the ChangeLog is a summary of
  notable changes for readers, not a record of commits.
- **One cause — one entry**: related fixes from one issue or one rework are a
  single entry listing the affected APIs, not a line per function.
- **Types**: a version section uses only the Keep-a-Changelog types `Added`,
  `Changed`, `Deprecated`, `Removed`, `Fixed`, `Security`, plus the house
  `Appreciations` section. No other top-level sections; an empty type is
  omitted.
- External reporters are thanked in the ChangeLog `Appreciations` section
  (follow the existing entries via `grep Appreciations ChangeLog.md`); never
  mention a user more than once — merge mentions logically.
- **Verbs**: every entry begins with the verb of its type (`Added …`,
  `Changed …`, `Deprecated …`, `Removed …`, `Fixed …`); a `Security` entry
  begins with its CVE identifier when present.
- **`Fixed` subsections**: `Fixed` keeps thematic subsections (a house
  deviation users asked for); subsections exist only inside `Fixed`, follow
  the established taxonomy and stay few and stable.
- **Version summary**: a version opens with a summary of one or two plain
  sentences — what the release gives the user.
- **Breaking changes** are marked `**Breaking:**` on the entry itself, within
  its type — never collected into a separate section.
- **Version headings**: the version under development is the upcoming
  version's section with the `at a release engineering stage` date placeholder;
  a released version is `## vX.Y.Z at YYYY-MM-DD`.
- **Wording**: user-facing — no internal jargon, no low-level details;
  describe what the user would have observed. A brief mention of the fixed
  problem as the user could see it is welcome; "bird language" and detailed
  explanations of minutiae are not.
- **Length**: a single sentence of up to 100 characters, not counting the
  trailing issue links, semantically complete and ending with a period.
  Longer entries (2–3 sentences or a short structural note) only for large
  reworks, and only with the owner's direction or confirmation.
- **Backports** get ` (backport)` immediately before the final period.
- **Issues** are referenced only as markdown links (GitHub, SourceCraft or
  third-party), inline at the end of the entry; bare `#N` mentions are noise
  and must not appear anywhere, commits and code included.
- **Identifiers**: internal identifiers, field names and abbreviations are
  not acceptable (rare exceptions allowed).
- **House deviations** from Keep a Changelog: the four listed in the bullets
  above (`Appreciations`, the `Fixed` subsections, the inline issue links,
  the version headings).
- **Placement**: a new entry goes into the appropriate existing type (or an
  existing `Fixed` subsection); when nothing fits, propose a new `Fixed`
  subsection and ask when in doubt.

## 8. Code style, correctness and performance

Four rules hold for all code at all times:

- **Minimize the number of operations and conditional branches** — always,
  most of all in the hot paths and in the functions marked `__hot` (§8.4).
- **Strive for concise and reusable code** — always, refactoring to extract
  common fragments into functions (§8.5).
- **Strive for clear and simple code** — as long as it costs nothing in
  performance and reliability (§8.5).
- **Apply the obvious optimization tactics and the known efficient
  algorithms** — always, replacing inefficient code (§8.4).

The hot paths are hand-tuned (`__hot`/`__cold`, thousands of
`likely()`/`unlikely()`): performance here rests on deliberate
micro-optimizations.

### 8.1 Formatting and warnings

- **Style**: LLVM code style, **2-space indent**, `ColumnLimit: 120` (see
  [.clang-format](.clang-format) in the repository root); `make reformat`
  applies it.
- **Warnings**: the build stays clean under `-Wall -Wextra -Werror` (CI
  enables it) — a new warning is a defect, not noise. Do not paper over a
  warning with a cast, a pragma or a widened type when the construct itself
  is wrong; a suppression needs a comment proving that the warning is a
  false positive at that exact place.

### 8.2 Preprocessor

- **Conditionals**: minimize preprocessor conditionals — do not introduce
  new `#if`/`#else`/`#endif`; migrate existing ones into system-dependent
  modules (`src/osal.h`, platform files) gradually. Prefer fallback
  `#define`s resolving to no-op functions/macros and runtime branches over
  compile-time cuts.
- **Page size**: never compare it or a derived value with a constant —
  "Correctness: units, word width, alignment" below (the preprocessor and
  tests included).
- **Options**: a compile-time option changes cost, never semantics: a build
  with the option off still builds and passes the scope that makes sense for
  it; where a test only exists with the option on, the registration is
  gated in CMake and the missing coverage is stated.
- **Word width**: a word-width or capability difference is a runtime check
  (`sizeof`, `MDBX_WORDBITS`, `MDBX_opt_*`), not a compile-time cut: the
  32-bit legs must stay reachable from the same source — the win32/armeabi
  CI cells rely on it.

### 8.3 Correctness: units, word width, alignment

The defects that reach users are almost never typos — they are unit, width
and aliasing mistakes that compile quietly on the other platform.

- **Cross-platform correctness**: never compare a page size or a derived
  value against a constant — it is platform-dependent; take the actual value
  from the environment or the library, and state the unit.
- **A unit belongs to the name and to the type contract.** A byte count, a
  page count and an entry count are different things; never pass one where
  another is expected. Before converting, read what the helper already
  returns: `MDBX_PNL_SIZEOF()` and `gc_chunk_bytes()` already yield bytes,
  `pnl_size()` yields entries, `pgno2bytes()` yields bytes — a "fix" that
  converts a second time multiplies a page reservation instead of repairing
  it.
- **Word width is explicit.** `size_t` is the host address width, `uint64_t`
  the on-disk value width; products of on-disk quantities (page count ×
  pagesize, offsets, txnids) are formed in 64 bits and compared with the
  host envelope (`INTPTR_MAX`, `globals.mmap_limit`) before narrowing. Such
  a product wraps *silently*: every calculation of this kind is re-checked
  on a 32-bit target.
- **One source of truth per computation.** Two paths forming the same value
  share a helper (the two geometry-from-db branches of `dxb_setup()`
  diverged, only one was hardened, the other kept wrapping). Where a
  helper's arithmetic is unusable (a `size_t` helper where 64 bits are
  needed), put the twin next to the original, name both in the comments and
  share the limits — never copy the block.
- **Alignment and aliasing.** A `char`/`uint8_t` buffer cast to `page_t *`,
  `meta_t *` or a `uint64_t` field requires `MDBX_ALIGNAS(8)`: a plain array
  may legally sit at any byte address, which trips the `unaligned_peek()`
  assertion and leaves a misaligned access in a release build.
  `unaligned_peek/poke(N, ...)` names the alignment it relies on; the caller
  guarantees it.
- **Atomics**: through `src/atomics-ops.h` and the `osal_fence_*` ladder,
  never hand-rolled — `osal_fence_consumer()` goes after the ordered read,
  `osal_fence_producer()` before the ordered write.
- **Failure is reported, not hidden.** Every fallible call is checked and
  the engine's own code is propagated (`LOG_IFERR`); a generic `-1`, a
  swallowed error or a silent fallback that conceals a refusal is a defect
  in disguise — the user must see `MDBX_INCOMPATIBLE`, not a database opened
  with a zeroed field.
- **Both legs of a conditional structure are reviewed.** RO/RW,
  exclusive/shared, 32/64-bit, recovery/fast-path: a hardening applied to
  one branch is checked against the other, or the difference is stated in
  the comment.
- **API, ABI and the on-disk format are contracts.** A public signature, a
  struct layout, an on-disk field or a lock-file format is not changed
  without the owner's decision; the contracts are stated in the Doxygen
  comments of `mdbx.h` and in the declarations of `src/proto.h` and the
  module headers. A format change comes with the docs and a ChangeLog note
  in the same PR; a lock-file format change additionally states the upgrade
  path for an already-existing environment.
- **Module interfaces**: a function used across modules is declared in
  `src/proto.h` or its module header — in the alloy build an undeclared one
  turns `static` and is lost. A function moved between modules is checked in
  both build modes, alloy and `-DMDBX_ALLOY_BUILD=OFF`. The C core never
  depends on `mdbx.h++` or `mdbx++/`.
- **The class of a fix**: a fix repairs every path on which the same cause
  acts — the class is defined by the broken invariant, not by the incident —
  and stops there: a known same-cause failure keeps the fix open; an
  unrelated or merely imagined variant does not widen it.

### 8.4 Performance

- **Hot path discipline**: keep the hot paths free of allocation, I/O,
  logging and validation — b-tree search/insert/delete, cursor movement,
  commit and page allocation run without a lazy allocation, a `fprintf` or a
  debug-only branch. The cold/diagnostic parts live in `__cold` helpers; the
  hot helpers are marked `__hot` (or inlined) to guide the compiler's code
  placement. The compile-time knobs (`MDBX_DEBUG`, `MDBX_CHECKING`,
  `MDBX_ENABLE_PGOP_STAT`) change the cost, never the semantics.
- **Indirect calls** cost a branch-prediction slot: the built-in fast path
  (comparator, key transform, page access) stays direct, and a custom
  callback is dispatched outside the inner loop or behind a cold/opt-in
  branch.
- **Code size**: prefer smaller code on a hot path over an unrolled or
  duplicated variant unless a measurement says otherwise — instruction-cache
  pressure is a real cost in the b-tree loops.
- **Operations and branches**: always minimized, most of all in the hot
  paths and in the functions marked `__hot` — order conditions by
  probability, merge consecutive guards into one predicate, use arithmetic
  or a table where the "switch" is a value classification, and hand the rare
  case to a `__cold`/`__hot` branch. `likely()`/`unlikely()` mark a genuinely
  skewed branch — as decoration they cost as much as the branch they were
  meant to remove.
- **Optimization tactics**: the obvious ones and the known efficient
  algorithms are applied always, and inefficient code is replaced. An
  optimization is reasoned out from what the code does; it does not wait for
  a profiler run.
- **Rare cases**: do not add a branch, a call, a lock or a memory barrier to
  a hot path to serve a rare case; serve that case from a separate (cold)
  path.
- **Memory layout**: keep it tight — cacheline alignment for contended
  atomics and locks, exact packing where the on-disk format requires it, no
  accidental padding in per-reader/per-page structures; the `sizeof` of hot
  structures is pinned by `STATIC_ASSERT`s where the format depends on it.
- **Deliberate code**: an odd construct on a hot path — branchless
  comparison, unrolling, `__restrict`, packed layout — is a
  micro-optimization. Find its origin (`git log -S`, `git blame`, the linked
  issue) before simplifying it.
- **Cost**: a hot-path change states in its commit what it adds or removes —
  branches, indirect calls, memory accesses, struct bytes. Timing
  measurements are not required for a routine change: `make bench` takes
  30–120 minutes and host noise can exceed the effect many times over.

### 8.5 Compactness and clarity

The standing rules of "Code style, correctness and performance" — concision
and reuse, clarity and simplicity — hold always; what they mean for the
shape of the code:

- **No hypothetical generality**: no unused parameter, option, "reserved"
  field or abstraction with a single call site. Dead, disabled and
  commented-out code is deleted — git remembers it.
- **No duplicated helper or constant**: reuse `src/utils.h`, `src/cogs.h`,
  `src/unaligned.h`; a second copy of `ceil_powerof2()`-style semantics is
  exactly how two branches drift apart (see §8.3).
- **Functions** do one thing and fit on a screen: early returns over nested
  `if`s, `const` on read-only parameters and locals, and a name that carries
  the unit and the ownership (`allocated_bytes`, `retired_pgno`).
- **Comments** explain *why* and must be true: a wrong rationale ("a wider
  parameter zero-extends the value and changes the count" — it does not) is
  worse than no comment. Cite the mechanism, the invariant or the issue;
  never restate the code.
- **Constants**: a magic number gets a named constant and a derivation;
  on-disk offsets come from `offsetof()` and are pinned with
  `STATIC_ASSERT`, never hand-computed.
- **Stale references** are bugs: after moving or renaming anything, `git
  grep` the old path and update the comments in `src/**`, `mdbx.h`,
  `mdbx++/**` and `docs/**` in the same commit.
- **A place inside a function is cited by its anchor, never by a line
  number** (§8.7): the tag moves with the place, so a move repairs no
  reference.

### 8.6 Change discipline

- **One cause — one commit and one PR**: an unrelated CI tweak, a formatting
  sweep or a timeout bump does not ride inside a fix (it hides the fix's own
  risk and makes `git bisect` less useful); a defect found on the way gets
  its own issue.
- **Backports** are re-derived for this branch, not translated: check the
  branch's own helpers and units — a faithful-looking port can be a no-op,
  or can apply a conversion twice. When the upstream fix has no counterpart
  here, drop it and say so in the PR.
- **Test hooks**: test hooks go into the test suite (`tests/`), never into
  the public headers and never behind an `#if` in the sources.
- **PR body**: states what was verified and how — build types, `ctest`
  scopes, CI cells, measurements — not only what changed; it carries the
  enumeration of the change's interrelations (§8.7).

### 8.7 Interrelations: enumerate, respect, record

The complexity of the project is in its interrelations: a rule implemented
at several sites, a contract stated in several documents, a structure whose
parts must change together. A link that lives only in a head or in a
discussion is missed by the next agent, and the price is a rework of the
whole change. Every change therefore runs one cycle, proportionately to what
it touches.

- **Enumerate before designing**: the interrelations of the change are
  listed before the code is written; the list is kept with the work and
  travels into the PR body, each item closed. The kinds:

  | Kind | What is enumerated | Where to look |
  |---|---|---|
  | Callers | every name by which the changed thing is reached — internal callers, the public API calls inside `src/`, the inline wrappers of `mdbx.h`, the C++ layer, callbacks and function pointers | `git grep` |
  | Twins | the same rule on the other legs — other platform or OS flavor, other DBI flags, RO/RW, 32/64-bit, nested/outer, the `stable` and `master` branches | §8.3, §8.6 |
  | Stated contracts | every sentence describing the changed behaviour — `mdbx.h`, `mdbx.h++`, `mdbx++/`, the `docs/` pages, the ChangeLog | `git grep` over both API layers |
  | Shared state | who else sets, clears or reads the same field, flag, lock or counter; the state machine it belongs to | `git grep` of the field |
  | Units and layouts | the helpers that already convert; the struct and on-disk layout with its `STATIC_ASSERT`s | §8.3 |
  | Pinning tests | the tests modelling the behaviour; the CI cells reaching it | `ctest -N`, the `.github/workflows/*` cells |
  | Build structure | CMake registration, amalgamation, CI cells | §9 |

- **A local fix** names its callers, its twins and the tests that pin it; a
  change to a contract, a state machine, a public behaviour or a build
  structure enumerates every kind; in doubt, the larger. A task handed to
  another agent carries the enumeration of its slice.
- **The enumeration goes beyond direct calls**: macros, function pointers
  and the bodies of inactive configurations are enumerated by reading, and
  an enumeration stops at the public boundary only when the inline wrappers
  and the C++ layer are counted.
- **Respect what is enumerated**: each item is handled — a twin gets the
  same change, a contract is restated wherever it is stated, a test is
  re-pinned — or is left alone with the reason stated in the PR body.
- **Record what was discovered**, the day it is discovered — a conclusion
  that stays in a review, an issue or a session is already lost, and what
  the author had to find out to make a change is the cheapest documentation
  there is. A conclusion is recorded at two levels that point to each other:
  - *at the site*: a comment names the other end and cites the canonical
    statement, so the reader of the code finds the link without leaving the
    file;
  - *in the documentation near the code*: the full statement in the Doxygen
    comments of `mdbx.h`/`mdbx.h++` or a `docs/` page, under its own
    descriptive name that lists its sites. The name is the join key: the
    sites cite it, `git grep` finds them all.
- **A place inside a function or a section of a document is named by an
  explicit code anchor, never by a line number or a section number**: the
  source carries a tag — a comment alone on the line right before the
  place, `/* @anchor: slug */` or `// @anchor: slug` in C/C++, a hash
  comment of the same shape in Python, CMake, YAML, shell and make, an HTML
  comment right above the heading in a document — and the citing text names
  the document beside a code span of `@anchor:` and the slug. The slug is
  `[a-z0-9-]+`, unique in the repository, named by meaning and carrying the
  prefix of its area, e.g. `cursor-put-alldups-seek`; a whole function is
  cited by its name. A tag stays out of Doxygen comments — the stable tree
  runs no strict Doxygen audit, `make doxygen` only builds the
  documentation (`WARN_AS_ERROR` off in `docs/Doxyfile.in`). A tag moves
  with the place, so a move repairs no reference.
- **A non-trivial algorithm is stated, not left to reverse-engineering**: a
  protocol, a state machine or a hand-tuned loop carries the idea and the
  invariants it relies on in a comment block at its entry point; the full
  derivation lives in the documentation, and the code points to it.
- **A record cites what proves it** — a test, an assertion, a commit, an
  issue. A guess is an open question, never a fact in its text.

## 9. Build & CI hygiene

- Build and test on **at least Linux and Windows** — build support for both
  platforms is expected for any change (see also the `.github/workflows/*`
  cells).
- Build with `ninja` and `ccache`; run tests in parallel (`-j 4`).
- Do not trigger unnecessary CI iterations; do not wait for red/failing runs
  — go fix them; cancel obsolete CI runs after merges.
- Promptly remove temporary directories and other debris; monitor free disk
  space before and after test runs. Tests must clean up their own database
  files.
- `make dist` stays green: dev-only material lives inside `dist-cutoff`
  markers, and a file that must ship is listed in `DIST_SRC`/`DIST_EXTRA` of
  `GNUmakefile`.
- After a rename, a move or a registration change, `git grep` the old name
  before pushing — stale references are bugs ("Compactness and clarity").
- A red cell is diagnosed from its log, not re-run; the PR body carries the
  verification evidence (§8.6), and a "green but skipped" unit is not
  evidence at all. A check is reported as passed only if it ran — a platform
  or level not run is named as such.

### 9.1 Testing instructions

**Verification levels** — escalate as far as the change warrants: L1 the
specific test → L1-x the same test under a sanitizer → L2 all `ctest` → L3
`make check` (clean, smoke+assertions, dist, install, test) → L4
`make test-asan` / `make test-ubsan` → L5 `make test-memcheck` → L6
`tests/stochastic.sh` → L7 a human-supervised soak. After touching `src/`
reach at least L4; after changing the Doxygen comments run `make doxygen`;
for a locking change add `make check-posix-locking`. `@cmake-ninja-build`
is the tree that `make ninja` builds and `ctest` runs against.

```sh
cmake -G Ninja -S . -B @cmake-ninja-build -DMDBX_ENABLE_TESTS=ON -DCMAKE_BUILD_TYPE=Debug \
  -DINTERPROCEDURAL_OPTIMIZATION=OFF -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
cmake --build @cmake-ninja-build
B=@cmake-ninja-build
```

**Segmented test execution** — for a routine change run the tests of the
touched area instead of the whole corpus; `ctest -N` lists the tests and
their names, `-R '<name-regex>'` selects a scope:

```sh
ctest --test-dir $B -N                                     # list the tests and their names
ctest --test-dir $B -j 4 --output-on-failure -R '^extra_buffers$|^extra_txn$'   # the touched area
ctest --test-dir $B -j 4 --output-on-failure               # the whole corpus
```

## 10. Documentation map

- [docs/](docs/) — the Doxygen documentation sources: `Doxyfile.in`, the
  `.md` pages it includes, the styles and the templates.
- The Doxygen comments of `mdbx.h`, `mdbx.h++` and `mdbx++/**` — the API
  reference the documentation is built from; `make doxygen` builds it.
- [ChangeLog.md](ChangeLog.md) — the user-facing history; its rules are §7.
- [GIGACODE.md](GIGACODE.md) — the project-context document for the
  harnesses that load it.

## 11. Campaign findings: expressive slugs, no session-scoped identifiers in tracked files

Findings, lemmas, work-items and tests introduced by a verification/audit
campaign or an agent session (`V-042`, `F-V9-3`, `wave-5`, `SC-97`, `RF-4`,
`B54`) are session-scoped: meaningful only within that session's materials,
they turn the documentation into a puzzle once several campaigns accumulate.

- Repository-tracked files MUST NOT use such identifiers. Name a finding by
  an expressive slug (e.g. `windows-readonly-mmap-extent-fixed-at-open`,
  `load-nul-byte-silent-truncation`) and give it a self-contained
  description at the place of use — the reader must understand the item
  without the campaign materials or GitHub issues.
- The session-scoped identifiers may live in the campaign's working
  artifacts (temporary branches/ledgers) and in GitHub
  issues/discussions. An issue that survives the campaign is
  self-contained in the same way: full descriptions, slugs for handles, and
  at most a historical cross-reference to the campaign's materials.
- A permanent rule of the docs: a proven invariant or a contract enters the
  documentation under its own descriptive lemma name, never under a
  campaign id.

## 12. Pre-publish self-review checklist

Run this before requesting review.

**Correctness and quality (§8):**

- [ ] the four standing rules of §8 hold;
- [ ] units, word widths and alignments re-checked (§8.3);
- [ ] each computation exists once; no helper was copied, no duplicated
      constant was introduced;
- [ ] both legs of every conditional structure were reviewed ("Correctness:
      units, word width, alignment" lists the pairs);
- [ ] failure paths return the engine's own codes; nothing is swallowed or
      silently defaulted;
- [ ] comments are true (no unverified rationale), no dead or commented-out
      code, no leftover debug output;
- [ ] the hot path is untouched, or its cost is accounted for in the commit
      (§8.4);
- [ ] `-Wall -Wextra -Werror` clean and the formatting per `.clang-format`;
- [ ] every moved/renamed path is updated in comments and docs;
- [ ] a place inside a function is cited by an anchor tag, never by a line
      number;
- [ ] the interrelations of the change were enumerated before the code
      (§8.7) and the enumeration in the PR body is closed;
- [ ] a discovered link or algorithm is recorded with its proof; a known gap
      met is closed.

**Tests:**

- [ ] the test fails on the unfixed code and passes on the fixed one, and
      both host-width legs are proven;
- [ ] real library code, no simulacra;
- [ ] tests clean up their own database files;
- [ ] the test is order-independent and visible in `ctest -N`.

**Process:**

- [ ] the history is folded (no "fix"/"WIP" commits), one cause per commit;
- [ ] the ChangeLog entry follows §7 (user-observable wording, ≤100
      characters, issue links);
- [ ] the PR references every related issue and, when it completes one, says
      `Closes <the issue's full URL>` in its description; the body carries
      the verification evidence — what was run and what was not;
- [ ] the verification levels of §9.1 are reached that the change warrants;
- [ ] every deviation met on the way is fixed and has left a trace; the
      task's analysis is with its result — the deviations with their class,
      the lesson with its source, the outcome — a proposal or "nothing to
      change" (§13);
- [ ] the PR is a draft until the work is complete and CI is green (§5);
- [ ] the worktree, temporary branches and temporary files are removed.

## 13. Self-improvement: the rules learn from the work

The rules are a standard, and a standard exists to be improved: significant
results come from many small improvements, and the work itself is where they
come from. Every deviation — a defect, a failed review, a red cell, rework,
a step, a wrong assumption, a rule that was missing, ambiguous, wrong or
ignored — is handled at two levels:

- **Single loop**: fix this instance within the existing rules.
- **Double loop**: name the rule that allowed it, or its absence, and change
  the rule.

**Accumulating and understanding experience:**

- **Facts first (Gemba)**: a lesson is stated from the code, the logs and
  the command output, never from reports or recollection, and cites its
  source; a record that contradicts the code is corrected on the spot — the
  code wins.
- **Root cause (5 Whys)**: "why" is asked until the cause sits in the
  process, not in this instance; a symptom is not patched over.
- **Nothing is learned twice**: a lesson is recorded only when it saves the
  next agent work — an invariant, a trap, a symptom with its cause; noise
  dilutes trust in the record. A lesson goes to git the day it is learned,
  with its source: the code comments, the ChangeLog and the docs are the
  store (§8.7).

**Changing a rule:**

- **Knowledge before a rule**: a deviation is classified before it is
  treated. *Recorded, but not found at the point of use* — the anchor moves
  to the site and the pointer to the record (§8.7). *Not recorded* — it is
  recorded, and no rule is added. *Found and ignored, no record could have
  prevented the loss, or the rule itself is missing or wrong* — the rule
  changes or the check appears. A rule written for a missing record swells
  this file and prevents nothing.
- **A rule is the last resort**: what a check can enforce is enforced by a
  check — a compile-time assert, a configure-time failure, a lint, a CI gate
  — and the rule only names it; what structure can make impossible is made
  impossible. A reminder that failed twice is replaced, not repeated.
- **An ignored rule is repaired, not duplicated**: when a rule existed and
  was ignored, the question is why — ambiguity, a conflict with another
  rule, a place nobody reads; the answer changes that rule or adds the check
  enforcing it. A new rule needs a missing one.
- **What worked becomes the standard**: a fix, a check or a finding that
  worked is written into this file or the document that owns the rule.
- **One canonical source per rule**: a rule is stated once, in the document
  that owns it; other documents point to it. A moved rule updates its
  references in the same commit, and two copies that disagree are resolved
  by keeping one source, never by patching both.
- **Evidence per rule**: a new or changed rule cites the incident that bred
  it — an issue, a PR, a commit. A rule without an incident behind it is not
  added. Before a rule is changed or removed, that incident is read: a rule
  whose reason is gone is proposed for removal with the same evidence, not
  silently dropped.
- **Small, measurable, reversible, its own PR**: one rule per lesson,
  stating the expected effect, what it may worsen and the way to see both. A
  rule change does not ride inside a fix: it goes as a draft PR to the
  owning document — observation, wording, expected effect — and the owner
  decides; a rejected proposal keeps its reason on record, a harmful change
  is reverted.
- **Repetition questions the diagnosis**: a defect or deviation that recurs
  after a fix means the fix treated a symptom or the rule was wrong — the
  cause and the remedy are reconsidered, not counted. The same blocker or
  rework for the third time means the process is too complicated: the rule
  is changed instead of another retry.
- **The instruments learn**: a finding made by a reviewer or the owner is
  also a defect in the author's own instruments — the checklist, the lint or
  the audit gains the question or the check that would have caught it.

**Keeping the loop safe:**

- **Health first**: a broken build, a red cell or a mechanical failure is
  repaired before it is analysed. When the cost grows and the result does
  not converge, the agent stops and asks the owner — it does not improve its
  way out of a failing approach.
- **On a budget**: improvement gets a bounded share of the work — minutes
  per lesson, one proposal per deviation — and stays visible: the PR body
  names the lesson and what the rule change is expected to save.
  Self-improvement that costs more than it saves is the defect it was meant
  to prevent.
- **Thresholds stop the work**: a budget ceiling or a health threshold is
  mechanical, belongs to the owner and does not depend on the system it
  stops. When one is exceeded, work stops for a diagnosis instead of
  adapting to the new level; a retry, a re-run or a restart follows the
  diagnosis and is rate-limited — under load it feeds the load it was meant
  to relieve.
- **Analysis after every task, for now**: until the owner ends this mode,
  every task ends with an analysis. The PR or issue carrying its result
  names the deviations met on the way, each with its class, the lesson with
  its source, and the outcome — a rule-change proposal or an explicit
  "nothing to change". The owner ends the mode when seven consecutive days,
  counted from the day this section takes effect, pass without one
  significant omission and without one reason to change a rule; a
  significant omission is a deviation the rules should have prevented — one
  caught by the owner, a reviewer or CI instead of its author, or one a
  missing or wrong rule allowed. From then on the same analysis is a
  retrospective once every three days; the switch is an edit to this
  paragraph.
