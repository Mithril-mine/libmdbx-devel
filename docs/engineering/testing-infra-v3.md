# Testing Infrastructure v3 — Design (implemented)

> Part of the [Skynet project index](README.md).
> Status: **implemented on `master`** (ci-dispatch/ci-run + `tests/ci/*`). This document
> describes the shipped design; the operational rules (C0–C6,
> budgets, flaky policy) in [testing-codex.md](testing-codex.md). The runner-level
> supersede/preservation semantics are described in
> [workflows.md §4a](workflows.md).

## 1. Components

- **Registry** — `tests/ci/config.json`, single source of truth: the build/test cells
  (`id`, `runs-on`, `cmake` args incl. the `flag|value` pair form, `ctest`
  regex/exclude/runtime, `env`, optional `coverage`/`build_only`/`ndk`/`emulator`/
  `install` (argv lists run before the configure)/`expected_sec`/`build_parallel`/
  `checking_exception`),
  profiles, and `common_prefixes`.
  All MDBX build options are explicit `cmake` args — an `MDBX_*` env key is
  forbidden by the structure check (CMake never reads env; the runner is cmake-based).
  Every test-running cell carries an explicit `MDBX_CHECKING > 0` (the checked tier:
  `RelWithDebInfo` + `CHECKING=2` + `DEBUG=1`); the designated Release exceptions with
  the debug fully off are exactly the cells carrying the `checking_exception` field
  (enforced by the structure check, which also rejects a field that lies — next to the
  option or on a build-only cell); outside the registry, the ci-windows amalgamated
  job is the designated Windows check with the debug fully off. Counts are stated
  nowhere: the registry's length is the total, `tests/ci/select-cells.py --profile
  <name>` answers a profile, and a count stated in the prose or the registry notes
  fails the structure check unless the registry actually has that size. The `Debug`
  build type differs from the rest only on Windows with
  `MDBX_WITHOUT_MSVC_CRT=OFF` (the CRT runtime choice) — elsewhere the checked tier
  trades optimization for speed and sets `CHECKING`/`DEBUG` explicitly. Runner policy:
  prefer the latest images (ubuntu-latest; a single ubuntu-24.04 compat cell, the
  `make dist` job keeps ubuntu-24.04). `MDBX_LOCKING` is fixed on Windows (a platform
  limitation), so the POSIX LOCKING flavor matrix is Linux-only; macOS carries
  the futex (wait-on-address) flavor cells: `macos-lock-futex` (in the gate and in the
  nightly), its alloy-build twin `macos-lock-futex-alloy` and a Release build
  `macos-lock-futex-release` (the last two in the nightly only). All three build with
  `MDBX_TEST_EXPECT_LOCKING=6`: a unit of that flavor that would skip turns into a
  failure, so the cell cannot be green without its flavor (a cell that built another
  flavor fails every unit of the declared one).
  <!-- @anchor: testing-infra-one-test-run-per-build-options-combination -->
- **The matrix runs the tests once per build-options combination** — the
  registry carries a build-options combination's tests on the latest
  toolchain/runner/SDK alone; a cell that differs from it only in the version
  axes (the `-T|v142`/`v143`/`v145` toolset, the NDK r-series, the runner
  image version) is a build-only compile check (`"build_only": true` +
  `"ctest": null`) that still proves the combination configures and builds.
  The distribution of
  [#1282](https://github.com/Mithril-mine/libmdbx-devel/issues/1282) flipped
  the win-cxx/win-msvc duplicates of the older toolchains to build-only and
  validate-config's version-duplicate lint (`check_version_duplicates`, run
  by both commands) keeps it that way: two cells that both carry a ctest
  resolution while their field-based build signatures (the normalized
  runner family, the cmake args, the CC/CXX env, the `ndk` field) are equal
  are one error. The flip criterion is equal library build options: a
  difference in any libmdbx option — an option, a standard, an arch —
  defeats the comparison, so the option-deviation cells stay test cells,
  while the test-parameter args (`-DMDBX_SMOKE_EXTRA`,
  `-DMDBX_TEST_TIMEOUT_SCALE`, `-DMDBX_TEST_EXPECT_LOCKING`) do not
  defeat it — the lint's signature normalizes them out the same way. The approved policy decisions riding
  the same distribution: the
  all-default v145 bearer `win-cxx-v145-winlatest-win32-release-std20`
  joined `push-quick` beside its build-only v142 twin, and the v145 arm64
  bearer `win-cxx-v145-winlatest-arm64-debug-std17` joined `win-gate`
  beside `win-cxx-v143-win2022-arm64-debug-std17` (both promoted cells left
  the `compat-audit-windows` lists — the audit holds exactly the
  profile-less cells); the review round promoted the old-standard legs the
  same way — `win-cxx-v145-winlatest-x64-debug-std11` joined `win-gate` and
  `full`, `win-cxx-v145-winlatest-x64-debug-std14` joined `win-nightly` —
  keeping the C++11/C++14 x64 MSVC test legs on nightly/gate carriers on
  the latest toolchain (the old standards build the skipping gtest stubs
  of tests/AGENTS.md, "A gtest unit disappears where GoogleTest is
  unusable" — the stubs are what makes their coverage meaningful) and
  leaving the audit under the complement rule (57 → 55); the
  handshake-journal smoke extra
  (`-DMDBX_SMOKE_EXTRA=--handshake-journal=yes`) of a flipped older cell
  was adopted onto its surviving v145 bearer where the bearer lacked it
  (`win-cxx-v145-winlatest-win32-release-std20`,
  `win-msvc-v145-win32-release-shared-off-mscrt-on`,
  `win-msvc-v145-x64-debug-shared-off-mscrt-on`,
  `win-msvc-v145-x64-release-shared-off-mscrt-on`; the reversed pair
  `win-msvc-v145-win32-release-shared-on-mscrt-on` already carried it), and
  the `MDBX_TEST_TIMEOUT_SCALE=2` knob was dropped — not adopted on any
  bearer (it remains spelled only on the build-only
  `win-cxx-v142-win2022-win32-release-std20`, where it scales no test
  because the cell runs none). The
  deliberate test-cell survivors: the v143 arm64 std11/std14 cells and the
  `win-cxx-v143-win2022-arm64-debug-std17-nodbifr` variant (no equal-signature
  v145 twin), and the win-msvc v143 cells with no equal-signature v145 cell
  (`x64-debug-shared-on-mscrt-off`, `x64-release-shared-on-mscrt-off`, the
  `nativeseh-off` variant) or an options-differing v145 twin
  (`x64-release-shared-on-mscrt-on`). Extending the registry: a new version
  axis or a new build-relevant field requires extending the signature
  normalizers — the CC/CXX digit-collapse can merge a future
  mingw-64/mingw-32 word-width pair spelled via the toolchain paths
  (word width must enter the signature explicitly if such cells appear;
  today the `-m32` compiler-flag pairs keep them apart), env beyond CC/CXX
  and the `install`/`emulator` fields are not compared (a cell that
  differentiates a build through them requires adding that axis to the
  signature, otherwise an equal-signature pair is flagged as a duplicate by
  design today), a compound toolset spelling (`-T|v143,host=x64`) or a
  dotted NDK version escapes the normalization, and the comparison is
  order-sensitive over the cmake list without normalizing the
  `-D VAR=VAL` space form — the registry writes cells in a canonical
  order and form, and a new spelling extends the normalizers.
- **The mscrt-off proof is non-Debug and MSVC-only** — the CRT-free proof
  lives in the non-Debug MSVC flavors alone: `CMakeLists.txt` applies
  `/NODEFAULTLIB` to the `mdbx` target inside `if(MSVC)`, with
  `MDBX_NTDLL_EXTRA_IMPLIB` and `MDBX_WITHOUT_MSVC_CRT`, in the non-`Debug`
  configurations only, so a `Debug` cell with `MDBX_WITHOUT_MSVC_CRT=ON`
  links the CRT runtime anyway and its green run is not evidence of anything
  CRT-free; no mingw build carries the proof at all — the proof cells are
  the release `mscrt-off` ones of the MSVC toolchains. Found by the nightly
  of [PR #911](https://github.com/Mithril-mine/libmdbx-devel/pull/911)
  ([issue #924](https://github.com/Mithril-mine/libmdbx-devel/issues/924) and
  [issue #925](https://github.com/Mithril-mine/libmdbx-devel/issues/925)).
  <!-- @anchor: testing-infra-arm64-memory-order -->
- **The memory order of the arm64 cells** — an MP litmus probe decided the
  question on 2026-12-16, by the owner's criterion (a difference between the
  arm64 and the x86 legs in the expected direction, and only then a verdict):
  relaxed `std::atomic` stores with compiler barriers alone (the disassembly
  shows bare `str`/`ldr`, no `dmb`/`dsb`/`isb`), the writer pinned to cpu0 and
  the reader to cpu3, 40M iterations — the x86 control (`ubuntu-latest`) 0
  reorderings; `windows-11-vs2026-arm` 1,927,864; `windows-11-arm` 2,147,165;
  `ubuntu-26.04-arm` 1,197,908. The three ARM runners show the relaxed order
  of a real ARM64 — they are native ARM64, and their cells are valid evidence
  of the memory order: a weak-order regression test takes its red/green proof
  from them. The registry hosts cells on two of the three
  (`ubuntu-26.04-arm`, `windows-11-vs2026-arm`); no cell runs on
  `windows-11-arm` yet, so until one is registered the proof cells are those
  two. The macOS arm64 runners (`macos-latest`, `xcode-27`) were not
  covered by the probe — no statement about their memory model until one is
  made. A runner is an arm64 runner by the notes of the registry, not by the
  word arm in its label (`xcode-27` carries none). The probe is the litmus run
  [49652642415](https://github.com/Mithril-mine/libmdbx-devel/actions/runs/49652642415)
  of the closed throwaway PR (the branch is deleted, the run and its logs
  remain); the torn meta-page read of
  [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710) — red on a
  real Apple M4 without the fix — was the incident behind the refuted
  emulation assumption. What a test of the order is worth, and where its red
  proof comes from: [tests/AGENTS.md](../../tests/AGENTS.md),
  "Cross-platform correctness".
- **Three-tier change addressing** — `tests/ci/select-cells.py`: a diff whose every
  changed path is inert (`docs/**` or a repository-root `*.md`) selects nothing —
  no build cell compiles or runs it, and the orchestrator skips the gate
  (docs/engineering/workflows.md, `@anchor:ci-inert-docs-tier`); the dist proof
  splits off the gate and still runs when the diff carries a repository-root `*.md`
  (the archive's cargo with literal make rules). A diff touching any
  `common_prefixes` entry selects the change-addressed gate
  (`push-quick` ∪ `win-gate`, covering the full Windows axis matrix), otherwise
  `push-quick`. A detection failure fails open to the prefix policy, and a diff
  without a base anchor selects the fail-safe (the gate plus `full`). Explicit path
  lists, fixed profiles (`--profile`) and a diversity-preserving cap (`--cap N`)
  are supported.
- **Dispatcher** — `.github/workflows/ci-dispatch.yml`: `push` (master) and
  `pull_request` (unfiltered: the gate must follow the PR whatever its current base,
  [#492](https://github.com/Mithril-mine/libmdbx-devel/issues/492)) run the
  orchestrated change-addressed gate; `repository_dispatch` carries `profile`/`cell` + `ref`
  for agents (`workflow_dispatch` declares no `ref` input — the run executes the branch it
  was fired from; a bare event falls back to `push-quick`). A
  feature branch without a PR gets no automatic gate — gate it on demand via
  `repository_dispatch`. The `validate-config` job blocks the whole dispatch on
  a registry inconsistency, a selection-default spelling disagreement or a
  failing Python test of `tests/ci`. Nightly
  ownership belongs to the per-platform workflows, not to the dispatcher.
- **Orchestrator** — `tests/ci/orchestrate.py` (requirements:
  [ci-orchestrator-requirements.md](ci-orchestrator-requirements.md)), the sole owner of run cancellation
  (no native `concurrency` group by design): the diff anchor is the nearest
  successful base run (temporary `ci-ok-<run_number>` tags, searched within the
  last 30 days; shas rewritten away by history rewrites are skipped quietly);
  linear-history runs are superseded, force-pushed (history-rewritten) runs
  cancelled, same-SHA push/PR duplicates deduplicated (PR wins); explicit
  dispatch runs (`repository_dispatch`/`workflow_dispatch`) are proofs of a
  chosen ref and take part in neither role
  ([#979](https://github.com/Mithril-mine/libmdbx-devel/issues/979)); `schedule`
  runs prove a calendar and are never superseded or preserved
  ([#1037](https://github.com/Mithril-mine/libmdbx-devel/issues/1037)); a follow-up diff
  that touches no common prefix preserves the superseded run in flight and spawns
  only the complement
  ([#224](https://github.com/Mithril-mine/libmdbx-devel/issues/224)). Branch names are
  normalized before the Actions API call. A run without an anchor, or one that failed
  inside the orchestrator, selects the fail-safe — the change-addressed gate plus `full`
  ([#722](https://github.com/Mithril-mine/libmdbx-devel/issues/722)) — so it never checks
  less than an ordinary push; the matrix resolver refuses a selection without a cell, so
  a failed orchestrator fails the `resolve` job instead of running nothing.
- **Runner** — `.github/workflows/ci-run.yml` (`workflow_call`): exactly one registry
  cell per call, scope `fast`|`fast+hygiene`|`full`, per-cell env/cmake/ctest
  semantics (the `install` argv lists run in-process before the configure — any
  failure, including the executable not being found, fails the cell; build-only,
  emulator, NDK), the `nightly` input (the platform schedules pass
  `CI_NIGHTLY=1` through it: `GTEST_SHUFFLE` rides the nightly alone) and the
  `scheduled` input beside it — the two carriers of the scheduled no-skip
  semantics (which scopes carry them: the canonical coverage-honesty rule of
  tests/AGENTS.md; the wrapper mechanics: testing-codex.md),
  `cell-metrics-<cell>` metrics
  artifact, coverage export and failure artifacts.
- **Matrix resolution** — `tests/ci/resolve-cells.py`: registry ids → matrix rows
  `{cell, runs-on, scope, coverage, ndk}`, stably ordered slowest-first
  (`expected_sec`) to cut the makespan under the runner-queue throttle.

## 2. Profiles and nightly ownership

The profile sizes are the registry's own (`tests/ci/select-cells.py --profile <name>`
answers one); no counts are stated here — the structure check fails a stated count
that the registry does not have.

| Profile | Consumed by |
|---|---|
| `push-quick` | every push (master) / PR gate baseline |
| `win-gate` | added on common-code changes (Windows axis matrix, full scope nightly) |
| `full` | with the change-addressed gate, the fail-safe of the orchestrator; on-demand dispatch |
| `coverage` | weekly `ci-dispatch` schedule (Sunday, the codecov export) + on-demand dispatch |
| `linux-locking` | `MDBX_LOCKING` flavors |
| `win-arm64` | ARM64-Windows cells |
| `android-emulator` | emulator pilot |
| `linux-nightly` | `ci-linux` schedule (+ the classic `make check` gate) |
| `mac-nightly` | `ci-macos` schedule (incl. the three `macos-lock-futex*` cells) |
| `android-nightly` | `ci-android` schedule (the r26d/r27d build-only matrix + the r29 arm64 gate + the emulator pilot) |
| `win-nightly` | `ci-windows` schedule (the settled option-deviation cells + the static/CRT/toolset/target legs) |
| `compat-audit-windows` | `ci-windows` schedule, the Thursday compat-audit night two hours before the nightly |
| `compat-audit-android` | `ci-android` schedule, the Thursday compat-audit night two hours before the nightly |

The nightly control cell stands beside the profiles: `ci-linux-control.yml` (schedule cron `42 0 * * *` + `workflow_dispatch`) runs `make check`, `test-ubsan`, `test-asan` and the C++11 `test-assertion` in one strictly-sequential run with its own concurrency group.

The nightly macOS stochastic leg stands beside the profiles: `ci-macos-stochastic.yml` (schedule cron `47 0 * * *` + `workflow_dispatch`) runs `make test-stochastic` on `macos-latest` with its own concurrency group; the job installs the brew bash >= 4.3 that both make and the script's shebang take from PATH — without it (and before the script's darwin-leg fixes) the run silently went green without a single probe.

`ci-windows` nightly runs the `win-nightly-gate` composition (the `win-gate` and `win-nightly` profiles); the platform workflows also
consume `repository_dispatch {dispatch-event}` (payload `ref`) — the shared agent
fan-out signal (together with `ci-dispatch` and `ci-mcp-shared-graph-memory`).

**codecov export** — the cells flagged `"coverage": true` build with
`ENABLE_GCOV` (or the clang/LLVM instrumentation on `win-mscl`), and the runner's
coverage legs normalize the reports to lcov `coverage/lines.info` (git-relative
`SF:` paths), reject empty reports (the guard step), convert them to cobertura
(tests/ci/lcov_to_cobertura.py — codecov's ingestion silently drops lcov
tracefiles even in the classic shape, while cobertura processes reliably),
and upload via `codecov/codecov-action` with the per-cell flag and the
`CODECOV_TOKEN` repository secret. codecov.io rejects tokenless reports for
the protected branches (HTTP 400), and the uploads run with
`fail_ci_if_error: true` — a missing/invalid token fails the job visibly
instead of a silently-green run without data. The canonical merge of per-exe
reports is the union export (`llvm-cov export <first> -object <second> ...`,
one JSON data entry): exporting each executable separately against the merged
profile reports the same global counters for shared engine functions, and
merging such exports by summation multiplies the shared-TU counts
([issue #661](https://github.com/Mithril-mine/libmdbx-devel/issues/661),
[PR #686](https://github.com/Mithril-mine/libmdbx-devel/pull/686)).

**The uploads are opt-in** (the codecov.io upload quota is limited): only the
scheduled runs — the weekly `ci-dispatch` coverage export and the daily
`ci-codegraph` scan (flag `codegraph-scan-python`) — and the dispatches that
explicitly set the `codecov` flag upload. The PR and push gates never upload,
even when a run happens to select a coverage cell.

<!-- @anchor: testing-infra-option-census -->
### The option census and the coverage lattice (coverage honesty: the CI scope)

The mandatory coverage-honesty rules stay in tests/AGENTS.md ("Coverage
honesty: skips, gates and the CI scope"); this section carries the census
of what the cell sets actually cover. A gate is a coverage hole by design:
`if(WIN32)`, `if(MDBX_PROBES)`, `if(MDBX_ENABLE_BIGFOOT)`, a build-option
gate (the units of the read-write meta alias run in every C++17+ cell, the
option being ON by default, and skip in the explicit option-off cells,
which the registry names), a `DISABLED` property — the covering
configuration is named for each (e.g. the probes units are `DISABLED` on
Windows and covered by the Linux cells), otherwise the branch is simply
untested.

- **The cell sets are designed, not linted** (the option accounting is —
  see the census below): the nightly set covers the meaningful
  option-matrix legs — every `MDBX_*` value that appears in the registry
  has at least one carrier in the nightly union (`win-nightly` ∪
  `win-gate` ∪ `linux-nightly` ∪ `mac-nightly` ∪ `android-nightly`). The
  deliberate exclusions are the states that cannot or need not be carried:
  `MDBX_META_RW_GUARD=ON` over ALIAS=OFF is impossible by the dependent
  option and the reverse (`MDBX_META_RW_GUARD=OFF` over ALIAS=ON) has no
  carrier; `MDBX_PROBES=OFF` is the dist/amalgamated builds' shape (the
  `make dist` guard of `ci-linux` and the amalgamated job of `ci-windows`
  compile it); and the zero-carrier knobs (TRUST_RTC, ENV_CHECKPID,
  ARCH_TSO, MMAP_NEEDS_JOLT, TXN_CHECKOWNER=OFF, USE_MINCORE=OFF,
  USE_OFDLOCKS, AVOID_FTOK=ON, USE_FALLOCATE,
  FAKE_NESTED_READONLY_TRANSACTIONS=ON, DISABLE_VALIDATION=ON,
  DISABLE_GNU_SOURCE=ON, APPLE_SPEED_INSTEADOF_DURABILITY=ON,
  DEBUG_SPILLING, DEBUG_SEARCH_*, DEBUG_GCU, BUILD_TOOLS=OFF,
  INSTALL_STATIC, INSTALL_MANPAGES=OFF, LINK_TOOLS_NONSTATIC) — a registry
  census accounts for every option state by this list.
- **The push/PR set (`push-quick` ∪ `win-gate`) is rationally minimal**;
  the registry still carries cells outside every profile — the win-cxx
  standard-matrix mass and the android build-only compile checks — the
  on-demand compatibility capacity: the nightly covers the meaningful
  legs, the profile-less mass stays dispatchable per cell (the linux
  cxx-off twin joined linux-nightly), and it runs in full as the weekly
  compat-audit night (the owner's decision, 2026-12-25) — the
  `compat-audit-windows` and `compat-audit-android` profiles hold exactly
  the cells of no other profile and ride the `ci-windows` and `ci-android`
  schedules each Thursday night, two hours before that workflow's nightly
  leg, the audit's reds triaging like any red. The equality of the
  `compat-audit-*` profiles to the profile-less mass is pinned by
  validate-config check-structure: a cell joining or leaving the mass
  moves the audit's lists, or the check fails.
- **The push-quick cells that never get a nightly full-scope run** —
  `win-cxx-v145-winlatest-win32-release-std20` (all-default; its v142
  toolset twin rides beside it in the profile as a build-only leg),
  `win-msvc-v145-x64-debug-shared-on-mscrt-off-avoid-msync-off`,
  `linux-gcc-ubuntu-latest-relwithdebinfo-cxx-on-alt-options` and
  `linux-gcc-ubuntu-latest-relwithdebinfo-cxx-off` — the fast-only
  instance legs; their value-level deviations carry nightly carriers
  elsewhere: AVOID_MSYNC=OFF in the win-nightly v143-x64-release CRT+DLL
  cell, BIGFOOT=OFF in the mingw-64 Release cell (also win-nightly), the
  six-way alt-options inversion in the win-nightly Windows alt-options
  cell (the same set incl. PROFGC=ON), and CXX=OFF in the ARM cxx-off twin
  of linux-nightly.
- **The static link-type leg** is covered by one static cell per platform
  family where a static consumption shape exists in CI — android carries
  none (the export surface exists only in shared builds — the
  `LIBMDBX_API` guard of `mdbx.h` defines the exports under
  `LIBMDBX_EXPORTS`); the android-nightly selection is the Release build
  across the r26d/r27d ABI legs, one Debug gate (r27d arm64) and the
  emulator pilot. The CRT-cut cells of the Windows nightly force
  `MDBX_BUILD_CXX=FALSE` and compile C only — the C++-API coverage does
  not extend to them. An engine-testing cell carries `MDBX_CHECKING≥1`
  (an explicit `=1` or a Debug build type deriving 2); CHECKING=0 builds
  are the deliberate minority in two shapes: the designated
  Release/warnings gates run the full suite as a user would see the
  flavor (their notes say so), and the android build-only cells are
  compile-ability checks. Known lattice asymmetries: the
  Debug×DLL×with-CRT shape of the win-msvc family is carried on ARM64
  only (unscheduled), and the macOS static build is compounded with
  ALLOY=OFF (the non-alloy static link untested).
- **The mingw-32 and linux-m32 word-width legs ride the nightlies**: the
  mingw-32 cells ride win-nightly — their word width goes through the
  compiler-flag pairs (`-DCMAKE_C_FLAGS=-m32`/`-DCMAKE_CXX_FLAGS=-m32`; a
  bare `-m32` cmake element fails the configure as an unknown argument)
  and their i686 toolchain through the registry `install` step (the
  x86_64-w64-mingw32 toolchain of the earlier registry had failed them at
  link stage, run 49458454605, issue
  [#923](https://github.com/Mithril-mine/libmdbx-devel/issues/923)). The
  linux-m32 cell rides linux-nightly the same way (issue
  [#1109](https://github.com/Mithril-mine/libmdbx-devel/issues/1109)): the
  `-m32` word width through the compiler-flag pair, the multilib
  toolchain through the registry `install` step. The runtime gather-write
  layer the mingw-32 cells exercise is the one fixed in
  [PR #947](https://github.com/Mithril-mine/libmdbx-devel/pull/947)
  (issue [#944](https://github.com/Mithril-mine/libmdbx-devel/issues/944)).

## 3. Validation gates

- `tests/ci/validate-config.py check-structure` — unique ids, required fields,
  runners from `KNOWN_RUNNERS`, profile references resolve, common prefixes exist
  on disk, `build_only` cells carry no ctest, the wall-time protection of the
  Windows full-scope profiles (every non-build-only member of `win-gate` or
  `win-nightly` carries a `ctest.exclude` — a promoted bearer inherits the
  profile's exclusion the day it joins, and a member without one runs the
  whole-binary `-full` entries of the full-scope nightly unfiltered), the
  `install` field is a non-empty
  list of non-empty argv lists of non-empty strings; the checking-first policy of
  the Registry bullet above (the explicit `MDBX_CHECKING > 0`, the
  `checking_exception` field with its shape — a non-empty reason on a Release
  cell with the debug off — and `-DMDBX_CHECKING` values CMake accepts); the
  count statements of the prose (`check_count_statements`: every stated number is
  verified against the one registry quantity its words name — the total, a named
  profile's size, or the computed noun count — over the registry's notes, this
  document, workflows.md, tests/AGENTS.md and the workflow headers; `list-counts`
  lists the same shapes over the whole prose scope).
- `check-coverage` — the change-addressed gate covers every OS/toolchain/arch/build
  axis derived from cell ids (`parse_axes`); additions to the id scheme must be
  mirrored there. The gate is `change_addressed_cells()` of `tests/ci/select-cells.py`,
  imported — not a union rebuilt a second time
  ([#762](https://github.com/Mithril-mine/libmdbx-devel/issues/762)), so the proof
  cannot silently cover a set the workflows do not run.
- Both commands also run the selection-default consistency check: the
  change-selection default base is one constant per language — the selector
  defaults `--base` to its `DEFAULT_BASE` and the orchestrator falls back to
  the same constant (pinned by import), and the shell and workflow spellings
  equal it (pinned by text).
- Both commands also run the version-duplicate lint
  (`check_version_duplicates`): two cells that both carry a ctest resolution
  while their field-based build signatures differ only in the version axes
  (the toolset `-T|v142`/`v143`/`v145`, the NDK r-series, the runner image
  version) are one error naming the group — the matrix runs the tests once
  per build-options combination
  ([#1282](https://github.com/Mithril-mine/libmdbx-devel/issues/1282), the
  Registry bullet above); any cmake-arg difference defeats the comparison
  and a `build_only` cell is exempt.
- Both commands also run the ci-probes target-lists check
  (`check_probes_targets`; the `check-probes-targets` command names it for a
  direct run): the explicit name lists of `.github/workflows/ci-probes.yml` —
  the build `--target` steps and the ctest `-R` selection — must agree with
  the tree's probe registrations in both directions. Every build target is
  registered and buildable by the step that names it and hosts a unit the
  selection names; every selected unit's host target is built; every `-R`
  alternative selects a registered unit; every POSIX-available unit the
  `if(MDBX_PROBES)` gates register is selected by the workflow or pinned by
  the registry's MDBX_PROBES carrier cell (a Windows-only gated unit stays
  outside the closure — the registry carries no Windows probes cell by
  design). The twice-missed list upkeep of the consolidation rounds is
  enforced by the generic comparison instead of a private rule
  ([#786](https://github.com/Mithril-mine/libmdbx-devel/issues/786)).
- Both run as the blocking `validate-config` job of every dispatch and locally via
  `make test-ci-config`, together with the Python tests of `tests/ci` — the
  orchestrator (`test_orchestrate.py`, over the git history of the checkout), the
  matrix resolver (`test_resolve_cells.py`), the single-cell runner's install
  step (`test_run_cell.py`), the testing-API pins
  (`test_check_testing_api.py`), the selection-default consistency
  (`test_validate_config.py`) and the coverage converter
  (`test_lcov_to_cobertura.py`): `python3 -m pytest tests/ci -q`. pytest is required.

## 4. Extending

- **New cell**: unique id, required fields, known runner; add to profiles
  deliberately — `check-coverage` fails on gate-axis gaps. New id schemes extend
  `parse_axes`. A new version of a toolchain/runner/SDK does not add a test
  cell: the newest version carries the tests and the older-version twins
  become `build_only` (the version-duplicate lint of both commands fails
  otherwise). State no counts anywhere (the Registry bullet, "Profiles and
  nightly ownership"): the registry length and
  `tests/ci/select-cells.py --profile <name>` answer them, and `check-structure`
  fails a stated count the registry does not have.
- **Orchestrator semantics** changes land together with tests
  (`tests/ci/test_orchestrate.py` — fake Actions-API harness over real git
  objects) and with an update of this document / workflows.md §4a.
- **No ChangeLog entries**: the CI infrastructure does not reach the amalgamated
  build (changelog-codex).
