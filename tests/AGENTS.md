# tests/AGENTS.md — Test-Suite Guidelines

> **Dev-only** guidance for agents and developers working on the libmdbx test suite (`tests/`). The
> basic "test first" workflow stays in the root [AGENTS.md](../AGENTS.md) — this file covers the
> test-suite specifics. See also [CONTRIBUTING.md](../CONTRIBUTING.md). This file states the
> mandatory rules; the long-form detail lives in the testing documents cited per section:
> [structure.md](../docs/engineering/structure.md),
> [testing-codex.md](../docs/engineering/testing-codex.md),
> [testing-infra-v3.md](../docs/engineering/testing-infra-v3.md).

<!-- @anchor: tests-agents-md-layout -->
## 1. Layout

- `tests/ut/<area>/` — unit tests by area (`api/`, `details/`, `cursor/`, `dbi/`, `txn/`,
  `durability/`, `env/`, `cxx/`, `gc/`, `issues/`, `tools/`); issue regressions live under
  `tests/ut/issues/`, modeled on the existing files there. The `ut.api` area holds the tests of the
  libmdbx API surface and the suite's own selftests; the internal-component characterizations (the
  `details_*` engine units, the on-disk format corpus, the probe units) belong to
  `tests/ut/details/` with the `ut.details` label. The gtest-based units run where GoogleTest is
  usable at the requested C++ standard (C++17+); the old-standard cells register them as skips, so
  the pnl/rkl/txl engine branches and the format-corpus regressions (incl. the 32-bit
  crafted-meta-v023) are not covered there until a plain-C fallback for those cells is decided on.
  The gtest-family migration is complete (issue
  [#895](https://github.com/Mithril-mine/libmdbx-devel/issues/895)): no plain-C unit remains under
  `tests/` (§12) — the one plain-C source left is the subject translation unit of the
  publication-gh0361 special build (src/atomics-ops.h provides the emulated atomic helpers in C
  only).
- `tests/support/` — the ready-made primitives a unit uses instead of hand-rolling setup, cleanup,
  handle management, budgets and I/O (§15); the catalog of every primitive:
  [structure.md](../docs/engineering/structure.md), "The `tests/support/` primitives and the suite's
  own files" (`@anchor:structure-tests-support-catalog`). `tests/framework/` — the stochastic test
  framework (`mdbx_test`); `tests/ci/` — CI cells and orchestration.

## 2. Naming and structure

- When adding tests, prefer extending existing files; split large files into rational thematic parts
  consistent with the tests being added. No redundant prefixes/suffixes in test-file names, no
  tautology, no serial numbers, no noise — one uniform style and a coherent, tidy structure.
- Issue regressions: `<slug>-ghNNNN.c++` — the source file carries its unit's name — registered in
  `tests/ut/issues/CMakeLists.txt` (mind the `if()` gates of the ordered-and-flat rule below).
- **The naming scheme of the accounting units**: the ctest name is the kebab-case slug of the
  scenario, the suite is the same slug in snake_case; issue regressions append the issue number
  (`<slug>-ghNNNN`). No area prefixes — the directory and the `ut.<area>` label carry the placement;
  the CMake target is `t_` + the suite for a standalone unit, a merged unit shares the cluster's
  `t_<area>-*` target (issue [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)).
- **Keep the registration lists ordered and flat**: unconditional tests go into the primary section
  in strict numeric order; gated tests go into the few dedicated `if()` blocks (`if(WIN32)/else()`,
  `if(MDBX_PROBES)`, `if(MDBX_BUILD_TOOLS)`), preserving numeric order within each; a compound gate
  nests as an inner `if()`. Every test file must have exactly one registration — after merges, check
  for orphans in both directions.
- **Merged clusters run each unit in its own process** (the per-suite `--gtest_filter`), so a unit
  may not rely on process-global state surviving from a previous unit, and must restore any
  process-global state it changes on all exit paths (ASSERT failures included — an RAII guard, not a
  trailing restore). Every merged cluster carries a whole-binary `<slug>-full` ctest entry, labelled
  `ut.heavy`; the process environment variables are such state too — their set/restore goes through
  `mdbx_tst_setenv()`/`mdbx_tst_unsetenv()` of [tests/ut/test-env.h++](ut/test-env.h++) (the
  mechanics: [structure.md](../docs/engineering/structure.md),
  `@anchor:structure-tests-registration-clusters`). **A binary merge keeps an explicit isolation
  list** — the fork scenarios, the probe-fault families, the linkage specials, the compile-flag
  units (`MDBX_PROBES`) and the self-exec children stay out of the general clusters — and the list
  of what stays standalone is stated in the merge PR.

<!-- @anchor: tests-agents-md-real-code -->
## 3. Tests must exercise the real code — no simulacra (MANDATORY)

A test that contains a copy of library code (a "verbatim extraction", a duplicated function body, a
snapshot of an algorithm) is not a test of the library — it is a simulacrum testing the copy: when
the real code changes or regresses, the simulacrum keeps passing silently. Such tests are
categorically forbidden in the test suite.

- The exercised logic must be the actual library sources: through the public API, through the
  testing API (`tests/api.{h,c}` — its wrappers call the live linked functions), or by linking the
  real library objects. Direct `#include` of the sources into a test binary is not allowed: the
  single sanctioned consumer of `src/` headers is `tests/api.c` (see §8).
- Macro-seams (renaming a mocked dependency before including the real source) are acceptable only
  where source inclusion itself is still sanctioned (i.e. inside the testing API implementation), as
  long as the code under test itself is the real source.
- Independent re-implementations written from the specification (oracles, brute-force references)
  are fine: they do not copy library code and cannot drift along with it. Mocks, stubs and fault
  injection are fine for the environment around the code under test (I/O, clocks, allocation
  failures) — not for the exercised logic itself. Analysis/probe programs that copy code for
  investigation are documentation artifacts, not tests: they must not be registered as tests, and
  their findings must be backed by suite tests that exercise the real code.
- Litmus: a test registered in this suite must fail when the exercised library code is changed or
  broken. If no change to the library can make your test fail, it is not a test of the library. A
  test that exercises a loop drives it to the second round: the first form can pass with the retry
  loop never taken, so the state is driven so the loop under test is actually entered.

<!-- @anchor: tests-agents-md-hygiene -->
## 4. Test hygiene & cleanup — MANDATORY

Every test must remove the database files it creates on **every exit path** — including failed
`ASSERT_*`, `GTEST_SKIP()` and partial corpus runs — and must leave nothing behind on success
either. This is enforced, not encouraged: the guard-first order by the `check_env_guard_first()`
check of `tests/ci/check-testing-api.py`, the leftover files by the `hygiene-scan` below.

- **gtest tests opening an environment**: declare `const env_files_guard guard({...file names...});`
  as the first statement of the `TEST()`/`TEST_F()`/`TEST_P()` body, before the
  `MDBX_TST_TIMEOUT_SKIP()` preamble wherever the body carries one — the constructor-side delete
  exists for the runs that end by a timeout, and a skip costs nothing to a guard. The environment,
  its transactions and their cursors are the managed classes of the C++ API, declared **after** the
  file guard and each after its owner, so they are closed before the files are deleted (see "Hygiene
  and handles" in §15); a file-name declaration may precede the guard. The sanctioned exceptions are
  keyed by file, with their reasons, in the `_GUARD_ORDER_EXEMPT_DETAILS` of
  `tests/ci/check-testing-api.py`.
- **Chained smoke scenarios** (`mdbx_test` with `--dont-cleanup-after`): wire each chain with CTest
  fixtures — `FIXTURES_SETUP` on the producer, `FIXTURES_REQUIRED` on the consumers, and a
  `<chain>_cleanup` test with `FIXTURES_CLEANUP` driven by `t_cleanup-tool`.
- **Enforcement**: `t_cleanup-tool --scan` recursively walks the build tree and fails listing any
  leftover database file; it runs as the `hygiene-scan` ctest test (`ctest -L hygiene`) — invoke it
  **after** the whole corpus, never in parallel with the tests. The `*.claim` markers of the
  `isolated_db_guard` factory speak for the instance families a killed copy leaves behind: the scan
  settles a family by its claim's verdict (`@anchor:hygiene-scan-claim-marker-pivot` in
  `tests/ut/tools/cleanup-tool.c++`). **The license-header lint** (the rule itself lives in
  CONTRIBUTING.md, "License & Copyright" — the suite is proprietary in full): the
  `license-header-lint` ctest entry (`tests/ci/check-license-headers.py`, the `hygiene` label)
  checks that no file under `tests/` claims another license for itself.
- **`tests/stochastic.sh` reaps on start only the leftovers of dead runs on Linux** — a directory is
  reaped only when its owner is proven gone, everything is kept when no verdict is provable; a live
  concurrent run keeps its directory. With `MDBX_DEBUG=0` the log level is clamped from above at
  NOTICE, so a diagnostic that must survive runs through `ERROR` lines (the codex C6.3,
  `@anchor:testing-codex-stochastic-reaper`).

### Per-operation logging goes to a file, never to the captured stdout — MANDATORY

A line written to the stdout that ctest captures costs **~1.1 ms** per call on the `windows-latest`
runner fleet — the tax is on write syscalls in general, so heavy file I/O deserves the same
suspicion (issue [#749](https://github.com/Mithril-mine/libmdbx-devel/issues/749)). Therefore:

- **Per-scenario/per-operation logging is written to a file** in the test's working directory, a
  file per unit named after the unit (the ctest entry exports `MDBX_TST_UNIT_NAME`), with a **large
  `setvbuf` buffer** (1 MB); stdout carries only the digest summary lines. The owner is
  `tests/support/log-file.h++` (`unit_log_file`), where an explicit-path construction is a compile
  error outside the selftest's translation unit; the engine's own records route through
  `tests/support/engine-log-file.h++`. The registration's `ENVIRONMENT` property is an APPEND-only
  chain — a replacement silently drops the ASAN options, the DLL's PATH, the timeout scale and
  `MDBX_TST_UNIT_NAME`; `check_unit_name_export()` of tests/ci/check-testing-api.py enforces the
  export at every caller.
- **The log file is part of the evidence**: it survives the run, the harness collects
  `tests/**/*.log` into the `cell-failure` artifact — a deliberate exception to the
  nothing-left-behind rule (a log, not a database file). **A unit that cannot write its record fails
  the test**: the owners latch the first failure and their destructors fail the TEST. A trace that
  is only for interactive use is additionally gated behind an environment switch, silent by default.
  Before publishing a heavy unit, look at what it prints in the release configuration: thousands of
  stdout lines from one unit are a defect by this rule, not a style question.

- The measurements, the victims and the full owner mechanics: the codex C6.2,
  `@anchor:testing-codex-per-op-logging`.

<!-- @anchor: tests-agents-md-slot-journal -->
### The reader-slot journal of the gh1048 unit — the slot-lifecycle instrument

The `reader-slot-producer-fence-gh1048` unit (`tests/ut/issues/`) journals every modifying action on
the lock region's reader table into append-only per-process files
`<unit-record-name>.slot-journal.<pid>.<body>.log` (a log, not a database file — the hygiene
exception above; collected into the `cell-failure` artifact). The tier discipline (the owner's
directive): **MDBX_DEBUG is the build gate of the engine's rows** — at `MDBX_DEBUG < 1` the engine's
lifecycle sites are compiled out (the `TST_RDT_JOURNAL*` macros resolve to no-ops), no engine rows
in the journal; **MDBX_CHECKING carries none of the instrument**; **the runtime enablement is the
receiver's install alone** (the testing API's `mdbx_tst_journal_hook()`), and the public API
`mdbx.h` is not extended by it. Graceful degradation: the unit compiles and passes in every build
shape, its registration is not gated; at `MDBX_DEBUG < 1` the journal degrades to the unit's own
rows, the audit delta rows and the lck file-tap, and the `# leg:` line marks which leg the run was
on — a journal analysis never mixes the legs, and the absence of the engine rows on the DEBUG<1
builds is a declared property, not a loss (§9). The format (v3), the clock anchoring, the marker
semantics: the codex C7, `@anchor:testing-codex-slot-journal`.

<!-- @anchor: tests-agents-md-root-cause -->
## 5. Root-cause fixes over suppressions — MANDATORY

When a sanitizer or an analysis tool (Valgrind/Memcheck, ASan, UBSan, static analyzers) reports a
failure **caused by our code or our tests**, the cause must be fixed — the report must not be
silenced by adding an exception to the tool's suppression file. A suppression hides the defect from
every future run and turns the tool into a rubber stamp.

- **Acceptable**: a suppression for a defect in *foreign, unfixable-here* code, or for a *tool false
  positive* our code cannot express otherwise — only with a comment proving it (the
  `msync-uninit-page-holes` entry: `msync()` flushes whole mapped pages including the never-written
  gaps, which nothing reads back).
- **Unacceptable**: a suppression that masks a defect of our own — a memory leak, a use-after-free,
  an uninitialized read. Fix the leak/free/init, then delete the failure report. An exit-path
  cleanup (close the environment, release the handles) is a root-cause fix too; `_exit()` + a
  suppression is not. **A fork() child that exits without cleanup is still our code**: close the
  inherited environments and free the inherited handles before `_exit()`, or restructure the test so
  the child has nothing to leak — "the child dies anyway" makes the leak permanent, not gone.

## 6. Test timeouts — MANDATORY

Every registered test must carry an explicit CTest `TIMEOUT` — roughly 3× the test's runtime in its
slowest **reference** configuration (the x86-64 Linux cells; the per-cell per-test metrics artifacts
are the data source, the ASan builds usually the slowest). A runaway test must burn its timeout
budget, not the CI cell's.

- **gtest-family tests** (`add_gtest()`/`add_ut()`): add a `"name=seconds"` entry to the
  [`tests/test-timeouts.cmake`](test-timeouts.cmake) manifest (kept sorted); the helpers resolve it
  automatically and **fail the configure step** when an entry is missing; an explicit `TIMEOUT`
  argument to the helper still wins — use it only with a good reason.
- **Directly registered tests** (plain `add_test()` in `tests/CMakeLists.txt` and
  `examples/CMakeLists.txt`): set the `TIMEOUT` property explicitly at the registration site. Values
  are rounded up to a 30s boundary (the floor for tests running well under a second); update an
  entry when a test or a *reference* configuration grows slower.
- **Reference calibration + platform scale — one scheme, no double-counting**: the manifest values
  are the reference calibration only; at the configure step every registered test's `TIMEOUT` is
  multiplied by `MDBX_TEST_TIMEOUT_SCALE` (the platform/Debug factors, ×42 under Valgrind, applied
  by `mdbx_scale_dir_test_timeouts()` at the end of each registering CMakeLists — the factors: the
  codex C2.2). Never raise a manifest value because a slower platform kills a test — that
  double-counts with the scale.
<!-- @anchor: tests-agents-md-runtime-limit -->
- **A timeout failure has exactly three remedies — fix or speed up the test, raise the timeout, or
  remove the test** (the owner's ruling,
  [#1162](https://github.com/Mithril-mine/libmdbx-devel/issues/1162)). Raising is legitimate only
  per the calibration bullet; an intermittent hang is never treated by raising — its lane is a
  diagnosis.
<!-- @anchor: tests-agents-md-golden-contract-enforced -->
- **The soft deadline only works when it is configured — every TEST of a heavy or long-running
  binary must carry the runtime-limit preamble**: `MDBX_TST_TIMEOUT_SKIP()` (or the explicit
  `MDBX_GTEST_IS_EXECUTION_TIMEOUT()` + `GTEST_SKIP()` shape) immediately after the file guard when
  the body declares one (§4), else the first statement of the body. The per-test hard timeouts back
  up this soft gtest deadline: the registering CMakeLists must export `GTEST_RUNTIME_LIMIT` for that
  test (`tests/ci/run-cell.py`; a fraction of the scaled ctest `TIMEOUT`, e.g. 3/4). The guards
  without a configured limit are dead letters: the binary runs unbounded and is killed by the hard
  timeout anyway. A budget-exhausted run degrades to `SKIPPED by RUNTIME_LIMIT` states and keeps the
  cell green unless the unit pins a golden contract (below). The scheduled scopes are the exception
  — the coverage-honesty "budget-bearing scopes" bullet (§9): there no budget is exported, the
  guards stay inert, every unit runs to completion, and `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` turns a
  residual firing limiter into a TEST failure (`@anchor:runtime-limiter-no-skip-enforcement`), not a
  green skip.
- **A golden contract pinned by such phases is enforced separately from the measurement**: a
  never-skipping global test-environment listener, whose `TearDown()` runs after ALL the tests
  whatever order `GTEST_SHUFFLE` dealt them, fails the unit unless every phase completed and matched
  its committed constant — a truncated run is red, not a silent green skip (issue
  [#746](https://github.com/Mithril-mine/libmdbx-devel/issues/746)).
- **In-test wall-clock budgets follow the same scheme**: every `alarm()` watchdog, spin/deadline and
  transaction-count cap scales by the same factors as the CTest timeouts
  (`mdbx_tst_timeout_scale()`, ×42 under Valgrind; the caveats: the codex C2.2). **Heavy-case units
  carry manifest bases above the 30s default by measurement**: derived from the widest single case's
  time, the case count and a wide-cell margin.
- **The Valgrind wall-time red line is enforced, not remembered**: a unit measured over 1800 s wall
  under memcheck (2× the 900 s rework line, issue
  [#1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074)) fails the make — `make
  test-memcheck` runs [`tests/ci/check-valgrind-walltime.py`](ci/check-valgrind-walltime.py) right
  after its `ctest -T memcheck` step; a unit over the line is reworked, never re-budgeted. The
  incident stories and the factor details: the codex C2.2, `@anchor:testing-codex-timeouts-detail`.

## 7. Cross-platform correctness

- Never compare page-size or derived values against constants — the cross-platform correctness rule
  of [docs/engineering/code-style-codex.md](../docs/engineering/code-style-codex.md)
  ("Correctness: units, word width, alignment").
- A test's runtime must not grow with the page size: size bulk-data scenarios in pages and let the
  element size (not the element count) absorb the page-size difference (see
  `api-contract-gh0319.c++`).
- A pipe is accounted full by whole kernel page buffers, not bytes: drain in multiples of the page
  size from `sysconf(_SC_PAGESIZE)` (see `support-eintr-selftest`).
- Build and test on at least Linux and Windows; on Windows mind the narrow-vs-wide literals
  (`MDBX_LOCK_SUFFIX` and friends are wide in unicode builds) and the absence of POSIX headers
  (`dirent.h` and friends stay behind `#ifndef _WIN32` gates).
- MSVC quirks: (C mode) rejects an empty initializer for an array of unknown size — `(pgno_t[]){}`
  is error C7757, use `{0}`; a local filled inside `ASSERT_NO_FATAL_FAILURE` and read after the
  macro trips C4701 under `/W4 /WX` — declare it initialized (`MDBX_dbi dbi = 0;`, [PR
  #943](https://github.com/Mithril-mine/libmdbx-devel/pull/943)).
- SourceCraft CI cubes run their steps as root, and root bypasses file permissions: inductions via
  `chmod` silently degrade there. Gate such scenarios on the effective uid (`geteuid()`) or verify
  the induced state behaviorally (see `env-open-contention-gh0317.c++`).
- A test of the weak memory order of ARM64 takes its red/green proof from a CI cell on the runners
  whose relaxed order the MP litmus probe demonstrated (the registered cells: `ubuntu-26.04-arm`,
  `windows-11-vs2026-arm`; the probe's data:
  [testing-infra-v3.md](../docs/engineering/testing-infra-v3.md)); on the unprobed runners the red
  proof comes from real hardware, and the pull request names where each leg of its proof came from.
- **A unit commits in the durable mode unless it asks for another** — a durable commit is a
  `FlushFileBuffers` on Windows (hundreds of ms against 0–1 ms on Linux; a shared Linux runner's
  disk stalls too, issue [#1297](https://github.com/Mithril-mine/libmdbx-devel/issues/1297)): a unit
  that commits per operation names the mode it needs or scales its budget for the platform. **A key
  held as `const char *` is never compared with `==`/`!=` against another `const char *`** — that
  compares pointers: GCC and Clang merge equal string literals, MSVC keeps them apart; compare by
  content.

<!-- @anchor: tests-agents-md-testing-api -->
## 8. The testing API (`tests/api.{h,c}`)

The official name of this facility is the **testing API**: the uniform place for the additional API
needed exclusively for introspection, testing and debugging — instead of ad-hoc hooks scattered over
the sources (the former "injection" name was rejected to avoid confusion with fault injection, the
probe-bus/MPROBE family).

- declare the entry point in `tests/api.h` with a doc comment; the header is included from the tail
  of `mdbx.h`, so every consumer of the public header sees the declarations in development builds;
- **naming rules**: public functions prefixed `mdbx_tst_`, private ones `tst_`, mirror constants
  `MDBX_TST_*`, the doc-group `c_testing`; the shared test-environment utilities (`mdbx_tst_getenv`,
  the `mdbx_tst_*` helpers of test-env.h++) carry the same prefix — do not confuse them with the
  `c_testing` entry points;
- implement it in `tests/api.c` (`#include "../src/internals.h"`), which is compiled **into the
  library**: `src/alloy.c` includes it under `#if MDBX_ENABLE_TESTS`, and the non-alloy CMake source
  list appends it under the same gate — nothing per-test to wire up; **allocations through the osal
  allocators**, never the CRT allocators directly — the Release CRT-free Windows links resolve no
  CRT allocators in the library TU; the lint refuses the raw spellings.
- **no direct `#include` from `src/**` in tests**: neither tests nor the framework `#include`
  anything from `src/`. The single exception is `tests/api.c`: it may `#include` **headers** from
  `src/` — never `.c` files; the scenario framework includes the public headers only (the reasons,
  issue #519: the codex C8, `@anchor:testing-codex-testing-api-detail`);
- the wiring is gated by `MDBX_ENABLE_TESTS` (the CMake config value, the config-less default from
  `src/options.h`, both snippets wrapped into `dist-cutoff` markers): the testing API never reaches
  the distributed sources, is not part of the ABI and carries no stability promises. an
  implementation must be **inert unless explicitly called** and must not be gated by `#if`
  conditionals (AGENTS.md of the root, `@anchor:agents-md-code-style`); a flavor-only subject needs
  no gate either — the hook forwards to an engine entry point declared for every flavor. Every `#if`
  in tests/api.c is accounted in the codex C8; a mismatch is a subject of the review;
- **Mirror internal constants, never copy the implementation.** When mirroring internal constants
  (zone flags, walk options, page types), define the public `MDBX_TST_*` value in the header and pin
  the correspondence with a `STATIC_ASSERT_MSG` in `tests/api.c`; every type declared in
  `tests/api.h` is pinned by such an assert against the live internal definition — the exact
  `sizeof`, for mirrored structs also the `offsetof` of every field the tests read — and the
  regulation lint enforces the pins. The simulacra rule of §3 governs the testing API as well: a
  wrapper calls the live linked function; copying the body of a file-static function into a wrapper
  is explicitly forbidden.
- **file-static engine functions are un-hidden, never copied**: drop the `static`, declare the
  function in the engine header as `MDBX_INTERNAL` with the module prefix in its name, and justify
  each un-hidden function by a concrete branch that is unreachable otherwise;
- **surface design**: narrow reusable accessors over snapshot-style functions; tightly coupled
  fields in one accessor; a thin one-to-one forward is the canonical call wrapper; every entry is
  justified by an existing call of the reworked unit — nothing is added "in reserve";
- tests do not hijack the library logging: probes and instrumentation are reached through generic
  testing-API accessors following the MPROBE no-`#if` idiom. Prefer exposing a *behavioral* seam or
  a *read-only introspection* of internal state over exposing raw internals; keep the surface small
  — each entry must be justified by a concrete test or debugging need.

<!-- @anchor: tests-agents-md-coverage-honesty -->
## 9. Coverage honesty: skips, gates and the CI scope

A test that never runs is not coverage, and a green cell that silently skipped the unit is not
evidence. Registered does not mean executed.

- **Know where the unit runs.** `ctest -N -L '<label>'` (or `-R '<name>'`) is the check that the
  unit is inside the scope it claims: the CI cells select by labels (e.g. `-L
  'smoke-t1|ut\.|hygiene'` in the fast+hygiene profile) and by name. A new unit must be inside at
  least one cell's scope, and the PR body names that cell.
- **A gtest unit disappears where GoogleTest is unusable.** `add_gtest()`/`add_ut()` register a
  *skipping stub* on the old-standard cells, and an extra test registered under `if(TARGET
  <gtest-target>)` is not created at all. Coverage that must hold there stays plain-C or gets a
  plain-C twin; a conversion that trades it away is stated in the PR body and in §12, if permanent
  (the pnl/rkl/txl and format-corpus gap: §1).
- **A gate is a coverage hole by design**: `if(WIN32)`, `if(MDBX_PROBES)`,
  `if(MDBX_ENABLE_BIGFOOT)`, a build-option gate, a `DISABLED` property — name the configuration
  that covers the case instead, otherwise the branch is simply untested. The nightly set covers the
  meaningful option-matrix legs, the push/PR set (`push-quick` ∪ `win-gate`) is rationally minimal,
  the profile-less mass runs in full as the weekly compat-audit night (the option census:
  [testing-infra-v3.md](../docs/engineering/testing-infra-v3.md),
  `@anchor:testing-infra-option-census`). **Tests run once per build-options combination**: the
  registry carries a combination's tests on the latest toolchain/runner/SDK alone; a cell differing
  only in the version axes is a build-only compile check — the version-duplicate lint fails a
  registry where two test-carrying cells share a build signature
  ([testing-infra-v3.md](../docs/engineering/testing-infra-v3.md),
  `@anchor:testing-infra-one-test-run-per-build-options-combination`).
- **A skip must explain itself**: `GTEST_SKIP()` with the reason and the condition; a silent
  `return` on an unmet precondition is forbidden.
- **A runtime-limit skip exists in the budget-bearing scopes only** — the push/PR CI and the
  fast-scope dispatches (the owner's decision, issue
  [#1279](https://github.com/Mithril-mine/libmdbx-devel/issues/1279)): every scheduled scope runs
  the units to conclusion; there the runner exports no budget and
  `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` instead, so a residual runtime-limit skip fails its test; a
  dispatch at the default fast scope keeps the budgets, only a scope=full dispatch joins the
  scheduled semantics. The mechanism is the runner's, not the test author's — a unit carries no
  scheduled-scope condition of its own: `tests/ci/run-cell.py`
  (`@anchor:run-cell-nightly-no-runtime-limits`), the `GNUMAKE_EXTRA_CMAKE` gate pin
  (`@anchor:make-check-no-runtime-limits`), `tests/ci/ci.sh`
  (`@anchor:sourcecraft-nightly-no-runtime-limits`).
- **Green is not evidence by itself**: a new test must be shown to fail on the unfixed code (red
  before green), and the PR body says which leg proves it — a 64-bit host proves the 64-bit leg
  only, the 32-bit leg by the win32/armeabi cells and the linux-m32 cell. The red-proof method (the
  named-defect injection, the separate environments per scenario, the differential-twin oracle rule,
  the LAST-key rule, the checking-class proof): the codex C11,
  `@anchor:testing-codex-skips-and-red-proofs`.
- **Labels are contract, not decoration**: every test carries the root `ut` label plus its area
  label; the attribute labels are added, never substituted. The label tree is the comment block in
  `tests/CMakeLists.txt` and the source of truth: a new area gets its `ut.<area>` label there and in
  §1 in the same commit.

<!-- @anchor: tests-agents-md-determinism -->
## 10. Determinism, ordering and signal robustness

- **Order independence.** CI runs the gtest units with `GTEST_SHUFFLE=1` (nightly profiles) and
  every corpus with `--schedule-random`, so no `TEST()` may depend on another `TEST()`'s state or on
  the declaration order: reset the unit's globals at the start of every `TEST()`, build the fixture
  inside the `TEST()` that needs it, and never seed a PRNG in one `TEST()` for another one to use —
  the printed seed must describe the sequence that `TEST()` actually consumed. A randomised `TEST()`
  prints its seed, accepts an override (knobs documented in the `TEST()`), and keeps its default
  scale equal to the historical one so the nightly coverage does not quietly shrink.
- **Counter-driven verdicts stay honest.** A check vocabulary that keeps counters reports each
  failure through `ADD_FAILURE()`/`EXPECT_*` as well; a helper that returns early must increment its
  counter or flag the failure before returning, otherwise the `return` turns a failure into a pass.
- **Blocking calls are retried on `EINTR`.** `semop()`, `waitpid()`, `poll()`, `nanosleep()` and
  friends are interrupted by the suite's own process-directed signals; a barrier/latch is a safe
  re-entry, a `waitpid()` for a specific child restarts. Failing on `EINTR` kills a healthy cell.
- **Wall-clock budgets scale** ("Test timeouts", the in-test budgets bullet): an `alarm()`, a
  deadline or a spin cap inside a `TEST()` goes through `mdbx_tst_timeout_scale()`.
- **The soft runtime limit is a skip, not a kill** — the runtime-limit preamble of "Test timeouts"
  above.
- **Signal robustness.** A forked child of a multithreaded parent may die by SIGKILL that nothing in
  libmdbx or the unit sends (seen on the macos cells): the fork-loop units retry such a child three
  times, and a unit's own watchdog kill is reported as a hang, never retried. A synchronization
  primitive added to a test is checked on its unwind paths as well as its happy path. A test that
  emulates a crash does not pass through the library's close path after planting shared state:
  `mdbx_env_close()` runs `rthc_drown()` → `lck_destroy()` and zeroes exactly the planted words ([PR
  #675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)).

<!-- @anchor: tests-agents-md-word-width -->
## 11. Word width, alignment and crafted fixtures

- **Host-width legs are runtime, not `#if`.** A case that exists only on a 32-bit (or only on a
  64-bit) host is gated by a runtime `sizeof(size_t)`/`MDBX_WORDBITS` check mapped to `GTEST_SKIP`
  or to the other branch, so one source covers both legs and the win32/armeabi-v7a cells exercise
  the narrow one. A host-width regression proves both legs: the value is preserved where it fits,
  the case is refused cleanly where it does not. Assert the *exact* expected code
  (`EXPECT_EQ(MDBX_INCOMPATIBLE, rc)`), never "not success"/"some error" — a change that starts
  refusing for the wrong reason must break the test.
- **Crafted page images are 8-byte aligned** by construction (`union align8_u { uint64_t
  force_align; uint8_t bytes[MDBX_MAX_PAGESIZE]; }`): the engine casts the buffer to `page_t *` and
  peeks `uint64_t` fields through it, and a plain array is not guaranteed to be aligned.
- **The on-disk-format corpus** builds every page through the testing API (never a hand-written byte
  layout), keeps one case per reject branch listed in the file header, and self-checks the crafting
  constants against the live encoders; a format change revisits it in the same PR.
- **Needle and fixture buffers are caller-owned storage**: a helper that forms an `MDBX_val` from
  its own by-value parameter leaves the val pointing into the dead frame; the caller owns the
  key/value buffers for the whole call and passes them by reference (observed as a dangling-key read
  in the crafted-meta tests, issue [#378](https://github.com/Mithril-mine/libmdbx/issues/378)).
- **Records loaded with MDBX_APPEND or MDBX_APPENDDUP must ascend as byte strings**: the library
  compares an append with the last key only and refuses a disordering insert with
  `MDBX_EKEYMISMATCH` (a `v%u` series breaks at `v10` < `v9` — use leading zeroes or ordinary
  MDBX_UPSERT). An ASSERT inside a void helper returns from the helper only: the test goes on with a
  partial table and the cascading failures look like engine defects.
- **A test that emulates a torn meta read plants the window with a writer whose value changes at
  every commit**: repeating the put of an unchanged k/v pair does not reopen the window (issue
  [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710)).
- **The baseline is real**: the corpus snapshots a genuinely committed meta page of a freshly
  created database as its positive control.

<!-- @anchor: tests-agents-md-legacy-conversion -->
## 12. Converting a legacy unit to the gtest family

The staged rework converts plain-C characterizations into `add_ut()` units; a conversion must not
lose a check or a case. The migration is complete (issue
[#895](https://github.com/Mithril-mine/libmdbx-devel/issues/895), the owner's decision of
2026-12-25): no plain-C unit remains under `tests/` (§1 names the one C exception). By the owner's
exception some units may still stay in C — at least one test of the C API does. The conversion
mechanics: the codex C10, `@anchor:testing-codex-legacy-conversion`.

- **Fidelity is reviewable**: the number and the order of the check call-sites and their expected
  values are preserved, the case names map one-to-one, and the counter/bailout semantics survive.
  Put the mapping in the commit message (`CHECK_TRUE` → `EXPECT_TRUE`, the counters kept, the
  bailout threshold unchanged) and diff the check sequences, not only the files.
  <!-- @anchor: tests-agents-md-fidelity-instruments -->
- **A dedup/refactor PR shows the fidelity instruments**: a pull request that moves assertions into
  shared helpers, or otherwise dedups or refactors the test logic, carries in its body the scripted
  per-TEST counts of the check call-sites (`EXPECT_*`, `ASSERT_*`, `ADD_FAILURE`/`FAIL` families)
  unchanged: run [tests/ci/count_check_sites.py](ci/count_check_sites.py) on the base and on the
  head, and the before/after diff goes into the PR body — a count that does change is named and
  justified site by site. The evidence carries the script's stderr census line (the
  `# files: ..., TEST bodies: ..., check-sites: ...` totals) next to the diff, so a test that
  silently vanishes from the scan (a TEST macro the script does not scan, e.g. a typed test) shows
  as a census mismatch instead of passing unnoticed. The same PR demonstrates a red check on a
  sample of the refactored tests: with the exercised behaviour broken — the library-side fix
  reverted, a probe fault armed, or the extracted helper's verdict inverted — a sampled test still
  fails. The script is an author instrument: the evidence lives in the PR body, it is not a CI
  gate. The full wording lives in [docs/engineering/testing-codex.md](../docs/engineering/testing-codex.md),
  `@anchor:testing-codex-legacy-conversion`.

## 13. Documentation map (testing)

- [docs/engineering/testing-codex.md](../docs/engineering/testing-codex.md) — the test/CI life rules
  and the detail sections absorbed from this file (C2.2, C6.2–C6.3, C7–C11);
  [testing-methodology.md](../docs/engineering/testing-methodology.md),
  [test-scenarios.md](../docs/engineering/test-scenarios.md) +
  [test-scenarios-codex.md](../docs/engineering/test-scenarios-codex.md) — methodology and scenario
  specs.
- [docs/engineering/test-durability-strategy.md](../docs/engineering/test-durability-strategy.md) —
  durability modes and speed-up transports for tests.
- [docs/engineering/testing-infra-v3.md](../docs/engineering/testing-infra-v3.md) — CI v3
  infrastructure (implemented): registry, addressing, orchestrator, profiles, the option census.
  [docs/engineering/ci-orchestrator-requirements.md](../docs/engineering/ci-orchestrator-requirements.md)
  — requirements & design of the ci-dispatch orchestrator; read before changing
  `tests/ci/orchestrate.py` or `ci-dispatch.yml`.
  [docs/engineering/probe-bus.md](../docs/engineering/probe-bus.md) — probe conventions.
- [AGENTS.md](../AGENTS.md), `@anchor:agents-md-interrelations` — a place cited from a test comment
  or a testing document is cited by an explicit code anchor, never by a line or section number (the
  gate: E_LINE_REF, E_SECTION_REF).

## 14. Pre-publish checklist (tests)

- the unit fails on the unfixed code and passes on the fixed one, both host-width legs proven (§9,
  §11); a memory-order test takes its proof from the proven-native arm64 cells or from real hardware
  (§7);
- a dedup/refactor PR shows the scripted per-TEST check-site counts unchanged and a red check on a
  sample of the refactored tests (§12, `@anchor:tests-agents-md-fidelity-instruments`);
- real library code, no simulacra, no `src/` inclusion outside the testing API (§3, §8); a test that
  reads a call's output buffers asserts that call (`ASSERT_*`, not `EXPECT_*`) — a non-asserting
  check continues into the outputs of a failed call, which are undefined;
- hygiene guards on every `TEST()` that creates files, `hygiene-scan` green afterwards;
  per-operation logging goes to a file collected by the failure artifacts — nothing prints thousands
  of lines in the release configuration (§4); the manifest entry is present and sorted, in-test
  budgets scaled (§6); the area/label placement is correct and `ctest -N -L '<label>'` shows the
  unit in the intended scope (§9);
- order-independent under `GTEST_SHUFFLE=1`, seeds printed and overridable, `EINTR` retries,
  `GTEST_SKIP()` with reasons (§10); the registration lists are free of orphans in both directions,
  every moved path updated in the comments, docs and lint pins (§2, §12);
- `ctest -R '<name>'`/`-L '<label>'` run locally on the exact final tree; nothing left behind in the
  build directory (§4); the ready-made machinery is used instead of hand-rolled logic, and the
  visible infrastructure improvements are carried out in the same work (§15).

## 15. The test machinery: use the ready-made primitives, and grow it — MANDATORY

The suite carries ready-made machinery around the tests. Every TEST uses it instead of hand-rolling
its own setup, cleanup, handle management, timeouts or budget logic — and the machinery itself is a
living part of the suite: when a gap or a duplication becomes visible during the work, it is
extended and refactored as part of that work, not postponed. The catalog of every primitive with its
contract: [structure.md](../docs/engineering/structure.md),
`@anchor:structure-tests-support-catalog`. What follows are the rules of use; each rule names its
primitive.

- **A test reaches for the `mdbx::` wrappers first** (the owner's directive): a missing wrapper
  operation is filed into the C++ API, not hand-rolled in raw C inside the test; the C-API-pinning
  corpora keep the C API deliberately.
- **Hygiene and handles**: `env_files_guard` cleans the database files on every exit path (§4);
  never hand-roll `mdbx_env_delete()` calls or trailing closes. A unit owns its env/txn/cursor
  through the managed C++ API classes, never through a hand-rolled owner of a raw handle; the sites
  that cannot own one keep the C calls, the reason at the site (the legitimate sites: the catalog;
  issue [#818](https://github.com/Mithril-mine/libmdbx-devel/issues/818)).
<!-- @anchor: tests-agents-md-dbi-holds -->
- **The dbi registry's hold injectors**
  (`mdbx_tst_dbi_fill_hold_arm()`/`mdbx_tst_dbi_rebind_hold_arm()` with their `hit`/`release` pairs,
  the testing API): the one-shot arm/consume/spin-until-release shape of the lck op-hold, per
  environment — the next shared-slot fill and the next `dbi_rebind()` freeze at the named points, so
  the regression unit lands the other actor's run inside the held window. Tier discipline (the
  TST_RDT_JOURNAL pattern): build-gated by `MDBX_DEBUG`; the CHECKING tiers carry none of it; at
  `MDBX_DEBUG < 1` no traces in the executable code, the trio answers `MDBX_ENOSYS`; the units
  degrade to the unforced legs with the honest on/off leg marker — a declared property, not a
  coverage loss, the registration ungated (the codex C9,
  `@anchor:testing-codex-machinery-injectors`).
- **The rest of the catalog**: the armed faults (`faults_guard` — an armed site that outlives its
  `TEST()` fires in the next unit of the merged binary, §2), the logging owners, the checks, the
  scales and preambles, the POSIX descriptor/thread/child owners, the build helpers, and the
  standalone-leaf/PCH rules — a new test never hand-writes its own CTest registration, timeout or
  PCH plumbing (the contracts: the catalog).
- **Runtime budget and timeouts**: `MDBX_TST_TIMEOUT_SKIP()` immediately after the file guard when
  the body declares one (§4), else the first statement of every heavy `TEST()` body; the manifest
  entry and the registration-site `GTEST_RUNTIME_LIMIT` export for the heavy binaries (§6;
  `add_ut()` exports none). On every scheduled scope the scheme is off (§6): the runners pin
  `-DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF` (`@anchor:gtest-runtime-limits-cmake-gate`) and export
  `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` (`@anchor:runtime-limiter-no-skip-enforcement`).
- **Refactor and grow — always, not "someday"**: a visible improvement of the machinery is part of
  the same work: extracted into `tests/support/` (or the CMake helpers), consumers switched, the
  scenario keeps its assertions; a per-file hack that a second user would copy is the failure mode
  this rule exists to prevent. Litmus: if a new test hand-rolls something the machinery already
  provides, the review flags it and the work is not done.
- **A new `tests/support/*.h++` leaf compiles standalone** (the shared test PCH masks an unlisted
  include), and the PCH anchored at the repository root does not inherit the `-D` of the tests
  directory — Clang repeats the command-line `-D` on top of the PCH (the details: the catalog).
- **Un-hiding a function removes its `static`**: the rule itself stays in the root
  [AGENTS.md](../AGENTS.md) ("Module interfaces") — on the test side it is enforced by the
  `tests/ci/check-internal-static.py` lint (the `hygiene` ctest label, issue
  [#753](https://github.com/Mithril-mine/libmdbx-devel/issues/753)).

<!-- @anchor: framework-parent-death-cascade -->
### The parent-death cascade of the framework's spawned processes

Every process the framework spawns dies with its parent. On POSIX the death is the per-link
`PR_SET_PDEATHSIG` SIGKILL: every fork child arms its own through
`arm_parent_death_signal(expected_parent)` (tests/support/parent-death.h++) at its start — the fork
clears the setting, so every link of the fork chain carries its own arming and the chain covers
transitively. The expected-parent race probe closes the fork-to-prctl window; the prctl refusal is
loud — a fixed literal to stderr and `_exit(EXIT_FAILURE)`, a seccomp-filtered environment must not
void the cure silently (issue [#1262](https://github.com/Mithril-mine/libmdbx-devel/issues/1262)).
Only Linux carries the signal facility: on the other POSIX targets the probe answers at its
arming-moment check alone — a declared residual. On Windows the death is the actors' job of
osal-windows.c++ (`actors_job()`): `osal_actor_start()` assigns every actor to it by
`AssignProcessToJobObject()`, the job carries `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` — the OS
terminates every member when the overlord dies however it dies.

The cascade stops at the overlord upward: the overlord (`mdbx_test`) does not arm, so a death above
it — the ctest hard `TIMEOUT`, the runner — is not propagated to it. The regression unit
`parent-death-cascade` (tests/ut/api/) pins the Linux cascade and the Windows job's kill-on-close
through the local API; the framework's own actor-spawn arming is exercised by the framework cells on
both platforms.