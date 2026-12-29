# tests/AGENTS.md — Test-Suite Guidelines

> **Dev-only** guidance for agents and developers working on the libmdbx test
> suite (`tests/`). The basic "test first" workflow stays in the root
> [AGENTS.md](../AGENTS.md) — this file covers the test-suite specifics.
> See also [CONTRIBUTING.md](../CONTRIBUTING.md).

<!-- @anchor: tests-agents-md-layout -->
## 1. Layout

- `tests/ut/<area>/` — unit tests by area (`api/`, `details/`, `cursor/`,
  `dbi/`, `txn/`, `durability/`, `env/`, `cxx/`, `gc/`, `issues/`, `tools/`);
  issue regressions live under `tests/ut/issues/` and are modeled on the
  existing files there. The `tests/ut/api/` directory holds the tests of
  the libmdbx API surface: the internal-component characterizations (the
  `details_*` engine units, the on-disk format corpus, the probe units)
  belong to `tests/ut/details/` with the `ut.details` label. The `ut.api`
  area also includes the suite's own selftests — the `tests/support`
  primitives (`log-file-selftest`, `support-eintr-selftest`,
  `parent-death-cascade`) and `tests/ut/test-env.h++` (`test-env-selftest`)
  — which have no area of their own. The gtest-based units run where
  GoogleTest is usable at the
  requested C++ standard (C++17+);
  the old-standard cells register them as skips, so the pnl/rkl/txl engine
  branches and the format-corpus regressions (incl. the 32-bit
  crafted-meta-v023) are not covered there until a plain-C fallback for those
  cells is decided on. The gtest-family migration is complete (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/895): no plain-C unit
  remains under `tests/` (§12) — the one plain-C source left is the subject
  translation unit of the publication-gh0361 special build, which compiles
  the seqlock pattern through the library's emulated atomic helpers and
  stays C because src/atomics-ops.h provides them in C only.
- `tests/support/log-file.h++` — the `unit_log_file` RAII owner of a unit's
  per-operation log file (§4, "Per-operation logging goes to a file");
- `tests/support/engine-log-file.h++` — the `unit_engine_logger` RAII owner of
  the unit's engine-record file (§4, "Per-operation logging goes to a file").
- `tests/support/env-guard.h++` — the `env_files_guard` RAII helper (see the
  "Test hygiene & cleanup" section below). Its cleanup is the bare unlink of
  `MDBX_ENV_JUST_DELETE` — the substrate of the parallel-copies storm
  (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117): a
  scenario with several concurrently running copies of one test on this
  guard's shared fixed paths is inadmissible, such copies take the
  `isolated_db_guard` below instead.
- `tests/support/isolated-db-guard.h++` — the `isolated_db_guard` RAII helper of a test
  that owns its database exclusively: a per-process instance path ("<base>.<pid>.<stamp>",
  unique beyond pid reuse) claimed by a marker environment held for the guard's lifetime,
  the orphan sweep of the same base's claim-verified instances on construction, and the
  own-instance removal on every exit path. Every deletion goes through
  `mdbx_env_delete(MDBX_ENV_ENSURE_UNUSED)`: a live holder the claim verdict missed is
  refused (`MDBX_BUSY`) and its files are left in place — never unlinked under a live
  environment (the bare-unlink cleanup was the substrate of the parallel-copies storm,
  issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117) — so the concurrent
  copies (parallel ctest workers, multi-copy runs) neither collide nor interfere.
  A copy killed by its timeout leaves the claim-marked family behind; the
  hygiene-scan settles such families by the same claim verdicts (§4,
  "Enforcement") instead of stumbling over bare fixed-path files.
- `tests/support/tst-getenv.h++` — the shared CRT-deprecation-silencing
  `mdbx_tst_getenv()` lookup and the record files' exclusive-create
  `mdbx_tst_fopen_exclusive()` (the cross-platform section,
  `@anchor:tests-agents-md-cross-platform`): the single copy of the pragma
  ladder; `tests/ut/test-env.h++` includes the leaf instead of carrying
  its own.
- `tests/support/env-var-guard.h++` — the `env_var_guard` RAII owner of a
  process-environment variable: the constructor saves the value, the
  destructor restores it on every exit path (a failed `ASSERT_*`
  included), so a TEST that sets a variable inside the window cannot leak
  it into the next unit of a merged binary.
- `tests/support/legacy-mode-guard.h++` — the `legacy_mode_guard` RAII
  owner of the process-wide `MDBX_SYSRAM_LEGACY` reporting-mode toggle
  (`mdbx_tst_sysram_report_legacy()` of the testing API): the constructor
  installs the mode, the destructor restores the previous one on every
  exit path (a failed `ASSERT_*` included).
- `tests/support/child-log.h++` — the captured-output bundle of a test that
  spawns a child through `tool_runner::run()`: `mdbx_tst::child_log_path()`
  derives the `<unit>-child.log` name, `mdbx_tst::slurp()` reads the whole
  file back, `mdbx_tst::child_log_excerpt()` bounds that read-back to the
  head and tail windows for a failure message, and the
  `mdbx_tst::child_log_guard` RAII removes the file on the completed paths.
- `tests/support/sigpipe-guard.h++` — the `sigpipe_guard` RAII helper of a test
  that commands a child through a pipe (POSIX only): a child gone before its
  command fails the write instead of killing the test binary.
- `tests/support/exit-code.h++` — the `waited_exit_code()` helper of a test
  that forks a child (POSIX only): the child's `_exit()` code, or -1 on a wait
  error or an abnormal termination; `mdbx_tst::waited_status()` for a test
  that asks how the child died; `mdbx_tst::waited_status_within()`, the
  budgeted form of the same wait for a watchdog that kills a hung child; and
  `mdbx_tst::child_guard`, which kills and reaps the child on an exit path
  that did not wait for it.
- `tests/support/reaped-pid.h++` — the `mdbx_tst::reaped_foreign_pid()`
  helper of a test that plants a dead holder's word (POSIX only): a reaped
  child that has never opened the database, whose pid no liveness byte
  holds; the inherited (atfork-drowned) environment handle is freed in the
  child when the fork follows an open.
- `tests/support/parent-death.h++` — the
  `arm_parent_death_signal(expected_parent)` arming primitive shared by the
  framework (fork.c++, osal-unix.c++) and the units (POSIX only; nothing on
  Windows, where the framework's cascade is the actors' job of
  osal-windows.c++): the invariant is the parent-death cascade of
  `@anchor:framework-parent-death-cascade` below.
- `tests/support/fd-guard.h++` — the `mdbx_tst::fd_guard` and
  `mdbx_tst::pipes_guard<N>` RAII owners of a test's own descriptor and
  pipes, and the `mdbx_tst::xwrite()`/`mdbx_tst::xread()` I/O through them
  and `mdbx_tst::xdup2()`, the child-side rewiring, all restarted on EINTR
  (POSIX only).
- [`tests/support/fs-type.h++`](support/fs-type.h++) —
  `mdbx_tst::filesystem_type_of()`: the filesystem type of a path, best
  effort (safe to include anywhere; a no-op on Windows) — the Linux statfs
  magic mapped to a name (the in-core family mirrors the engine's
  `osal_check_fs_incore()`, overlayfs included), the BSD/macOS
  `f_fstypename`, an empty string on the other POSIX targets and when the
  query fails. The disk-backed-cwd skips and the I/O-cost samplers use it.
- [`tests/support/mapping-layout.h++`](support/mapping-layout.h++) —
  `dump_mapping_layout()`: the regions of a mapping's neighborhood
  (the Windows-only body, with each `MEM_MAPPED` region's backing-file
  name; no-op elsewhere) for the units pinning the mapping placements and
  diagnosing a refused geometry raise.
- [`tests/support/meta-alias-skip.h++`](support/meta-alias-skip.h++) — the
  `MDBX_TST_META_ALIAS_OPTION_SKIP()` /
  `MDBX_TST_META_ALIAS_OPTION_PRESENT()` availability preamble of the units pinned to the
  read-write meta alias (the option's value read from `mdbx_build.options`).
- `tests/support/thread-guard.h++` — the two thread-owner RAII helpers:
  `mdbx_tst::thread_releaser` joins a test's own thread on every exit path
  and on request (`release_and_join()`) when the test reads the threads'
  final state before leaving the scope; `mdbx_tst::thread_joiner` joins a
  thread that ends by itself, unconditionally at scope end — for threads
  that need no stop flag.
- [`tests/support/cursor-probe.h++`](support/cursor-probe.h++) — the shared
  helpers of the issue units that drive a cursor through the readable
  end-of-data park (the state `E` of `docs/engineering/cursor-mechanics.md`):
  the `cursor_probe` namespace with the MDBX_val/string bridges, a checked
  put, the local-env opener and the park's premises helper.
- [`tests/support/stats.h++`](support/stats.h++) — the
  `mdbx_tst::samples` header-only accumulator (count/avg/rms/min/max over
  `uint64` samples) of the units that print per-scenario cost tables.
- [`tests/test-timeouts.cmake`](test-timeouts.cmake) — the per-test CTest
  `TIMEOUT` registry (see the "Test timeouts" section below).
- `tests/ut/tools/cleanup-tool.c++` — the `t_cleanup-tool` binary:
  FIXTURES_CLEANUP driver for the chained smoke scenarios and the `--scan`
  enforcement mode.
- `tests/ut/tools/golden_runner.py` — the `golden-*` golden characterization
  runner. Golden files may carry line markers for environment-dependent log
  lines: a line `...` matches zero or more consecutive actual lines, a line
  `~ TEXT` matches exactly one actual line where each `...` in TEXT stands
  for any run of characters; everything else is byte-exact. Mark the
  variance at its observed position (e.g. the tmpfs-only `in-core database`
  NOTICE), never strip such lines globally — see the runner's header.
- `tests/framework/` — the stochastic test framework (`mdbx_test`); `tests/ci/`
  — CI cells and orchestration.

## 2. Naming and structure

- When adding tests, prefer extending existing files; split large files into
  rational thematic parts consistent with the tests being added.
- Do not add redundant prefixes/suffixes to test file names; no tautology in
  test or test-file names, no serial numbers, no noise — only a strict
  rational minimum and order. All tests must follow a single uniform style
  and form a coherent, tidy structure.
- Issue regressions: `<slug>-ghNNNN.c++` — the source file carries its
  unit's name — registered in
  `tests/ut/issues/CMakeLists.txt` (mind the gates used there — the `if()`
  blocks of "Keep the registration lists ordered and flat" below).
- **The naming scheme of the accounting units** (the ctest test name and
  the GoogleTest suite): the ctest name is the kebab-case slug of the
  scenario (`dead-owner`, `pnl`, `weak-checkpoint-open-gh0182`); the
  suite is the same slug in snake_case (a mechanical `-`→`_` mapping);
  issue regressions append the issue number at the end
  (`<slug>-ghNNNN`, legs `<base>-<leg>-ghNNNN`). No area prefixes in the
  names — the directory and the `ut.<area>` label carry the placement.
  The CMake target/executable is `t_` + the suite for a standalone unit
  (`t_rkl`, `t_open-stderr-quiet-gh0535`); a unit merged into a cluster
  (issue [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)) shares
  the cluster's `t_<area>-*` target while its CTest entry keeps the slug.
- Keep the registration lists ordered and flat: unconditional tests go into
  the primary section in strict numeric order; gated tests go into the few
  dedicated `if()` blocks (`if(WIN32)/else()`, `if(MDBX_PROBES)`,
  `if(MDBX_BUILD_TOOLS)`), preserving numeric order within each. A test
  needing a compound gate nests as an inner `if()` in the most suitable
  existing block instead of opening a new top-level one. Every test file
  must have exactly one registration — after merges, check for orphans in
  both directions (files without registration and vice versa).
- **Merged clusters run each unit in its own process** (the per-suite
  `--gtest_filter`), so a unit may not rely on process-global state
  surviving from a previous unit, and must restore any process-global
  state it changes on all exit paths (ASSERT failures included — an
  RAII guard, not a trailing restore): a dangling logger buffer, an
  unset debug flag or an armed probe leaks into the next unit of the
  same binary (the gh0116 stack-smash class). Note what is actually
  enforced: the per-entry runs do not catch such leaks, and the
  whole-binary coverage exists where a whole-binary entry exists — and
  every merged cluster carries one now (the owner's decision of issue
  [#798](https://github.com/Mithril-mine/libmdbx-devel/issues/798)): each
  `t_<area>-*` binary has a `<slug>-full` ctest entry (the
  `add_gtest_full()` helper of
  [cmake/testing.cmake](../cmake/testing.cmake) — the binary unfiltered
  under `--gtest_shuffle`, all its units in the one process; the entry is
  absent where the target is not built, with no skip stub standing in for
  it — unlike the per-unit entries' named skips of the old-standard cells),
  labelled `ut.heavy` so it runs in
  the full-scope nightly runs alone: the fast scope keeps its label tier
  plain (`-L "smoke-t1|ut\.|hygiene" -LE ut\.heavy`) and applies the
  cell's own `ctest.exclude` where the cell carries one as the name
  exclude `-E` beside it (tests/ci/run-cell.py), each filter in its own
  domain — on such cells the heavy entries stay out by the label
  exclusion and the excluded names by the name filter, never by an
  exclude-only flip. The Windows full-scope
  cells — win-gate and win-nightly — exclude the `-full$` names by their
  `ctest.exclude` besides, the wall-time protection their durable-commit
  cost dictates. The `TIMEOUT` is set to the sum of the cluster's
  per-unit manifest bases. The run's working directory is the per-name
  `ctest-scratch/<name>` of the build tree: two concurrent registrations of
  the one binary in the shared default working directory would wipe each
  other's fixed-name scratch files (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/1278). The standalone binaries keep their bespoke full
  runs (`rkl-full`, `get-cached-full`, with their own env profiles); a new
  standalone unit that leaks process-global state needs the same treatment.
  The process
  environment variables are such state too: their set/restore goes through
  `mdbx_tst_setenv()`/`mdbx_tst_unsetenv()` of
  [tests/ut/test-env.h++](ut/test-env.h++).
- **A binary merge keeps an explicit isolation list** — the fork scenarios,
  the probe-fault families, the linkage specials (`--wrap`, static/dlsym),
  the compile-flag units (`MDBX_PROBES`) and the self-exec children stay out
  of the general clusters — in their own dedicated binaries (the fork/probes
  clusters or standalone units), and the list of what stays standalone is
  stated in the merge PR.

<!-- @anchor: tests-agents-md-real-code -->
## 3. Tests must exercise the real code — no simulacra (MANDATORY)

A test that contains a copy of library code (a "verbatim extraction", a
duplicated function body, a snapshot of an algorithm) is not a test of the
library — it is a simulacrum testing the copy: when the real code changes or
regresses, the simulacrum keeps passing silently. Such tests are categorically
forbidden in the test suite.

- The exercised logic must be the actual library sources: through the public
  API, through the testing API (`tests/api.{h,c}` - its wrappers call the
  live linked functions), or by linking the real library objects. Direct
  `#include` of the sources into a test binary is not allowed: the single
  sanctioned consumer of `src/` headers is `tests/api.c` (see §8), and a
  compiled-in copy inevitably drifts into a simulacrum.
- Macro-seams (renaming a mocked dependency before including the real source)
  are acceptable only where source inclusion itself is still sanctioned (i.e.
  inside the testing API implementation, such as the `gc-store-retired.h`
  multi-instance pattern of `tests/api.c`), as long as the code under test
  itself is the real source.
- Independent re-implementations written from the specification (oracles,
  brute-force references, alternative algorithms used for cross-checking) are
  fine: they do not copy library code and cannot drift along with it.
- Mocks, stubs and fault injection are fine for the environment around the
  code under test (I/O, clocks, allocation failures) — not for the exercised
  logic itself.
- Analysis/probe programs that copy code for investigation are documentation
  artifacts, not tests: they must not be registered as tests, and their
  findings must be backed by suite tests that exercise the real code.
- Litmus: a test registered in this suite must fail when the exercised
  library code is changed or broken. If no change to the library can make
  your test fail, it is not a test of the library.
- **A test that exercises a loop drives it to the second round**: the first
  form can pass with the retry loop never taken (the first read of the lock
  word returned the healed value and the CAS succeeded), so the state is
  driven so the loop under test is actually entered.

<!-- @anchor: tests-agents-md-hygiene -->
## 4. Test hygiene & cleanup — MANDATORY

Every test must remove the database files it creates on **every exit path** —
including failed `ASSERT_*`, `GTEST_SKIP()` and partial corpus runs — and must
leave nothing behind on success either. This is enforced, not encouraged: the
bullet's guard-first order by the `check_env_guard_first()` check of
`tests/ci/check-testing-api.py`, the leftover files by the `hygiene-scan`
below.

- **gtest tests opening an environment**: declare
  `const env_files_guard guard({...file names...});` as the first statement of
  the `TEST()`, `TEST_F()` or `TEST_P()` body, before the
  `MDBX_TST_TIMEOUT_SKIP()` preamble wherever the body carries one — the
  constructor-side delete exists for the runs that end by a timeout, and a
  skip costs nothing to a guard (the constructor removes leftovers of an
  earlier crashed or timed-out run, the destructor deletes the files on
  every exit path through `mdbx_env_delete()`, including the `-lck`
  companions and directory environments). The environment, its transactions
  and their cursors are the managed classes of the C++ API, declared
  **after** the file guard and each after its owner, so they are closed
  before the files are deleted (see "Hygiene and handles" below). When the
  files are owned by the fixture instead — the guard held before the body —
  the preamble follows it as the first statement of the body
  (`meta-alias-exclusive-commit-gh0380.c++`).
  Examples: `tests/ut/issues/deferred-shrink-converge-gh0173.c++`,
  `gc-handle-guard-gh0069.c++`, `compact-copy-pipe-gh0309.c++`. A
  file-name declaration may precede the guard (the named-string form,
  https://github.com/Mithril-mine/libmdbx-devel/issues/1188): the names
  are derived by plain, mdbx-free code before the guard, and one guard
  names them all — a loop's per-iteration names included
  (`repeated-delete-tail-gh0301.c++`).
  Caveat: when a `TEST()` body re-runs itself as a spawned child (see
  `shrink-throttle-scope-gh0217.c++`), the child must not construct the
  guard — put it after the child-mode check. Two further exceptions are
  sanctioned, each stating its reason at the site: a body whose legs
  hold their own guards in scoped blocks or loop iterations, where the
  constructor-side delete between the legs is load-bearing — every leg
  must find the files absent no matter what an earlier leg spawned
  (`tool-runner-win32-failures-gh0970.c++`, the per-iteration loop of
  `env-delete-orphan-gh0345.c++`); and a scope declared before the guard
  so that it is destroyed after it — the guard's files must be deleted
  before the emptied directory is removed
  (`overwrite-live-dest-gh0058.c++`). The four exceptions are keyed by
  file in the `_GUARD_ORDER_EXEMPT_DETAILS` of
  `tests/ci/check-testing-api.py`, pairwise with these reasons.
- **Chained smoke scenarios** (`mdbx_test` with `--dont-cleanup-after`, where
  later tests consume the files of earlier ones): wire each chain with CTest
  fixtures — `FIXTURES_SETUP` on the producer, `FIXTURES_REQUIRED` on the
  consumers, and a `<chain>_cleanup` test with `FIXTURES_CLEANUP` driven by
  `t_cleanup-tool` (see `smoke-long`, `smoke-quick` fixtures and the
  `smoke-fault`, `dupsort-writemap`, `uniq-nested`, `smoke-sp-*`,
  `smoke-t1-*` tests in
  `tests/CMakeLists.txt`).
- **Enforcement**: `t_cleanup-tool --scan` recursively walks the build tree
  and fails listing any leftover database file. It runs as the
  `hygiene-scan` ctest test (`ctest -L hygiene`) — invoke it **after**
  the whole corpus, never in parallel with the tests. If it goes red, the
  culprit test is missing its guard or its cleanup arguments.
  The `*.claim` markers of the `isolated_db_guard` factory speak for the
  instance families a killed copy leaves behind (a timeout kill bypasses
  every in-process cleanup): the scan settles a family by its claim's
  verdict (`@anchor:hygiene-scan-claim-marker-pivot` in
  `tests/ut/tools/cleanup-tool.c++`) — a dead owner's family is swept (the
  factory's own `MDBX_ENV_ENSURE_UNUSED` deletion, the instance first, the
  marker last), a live claim — a process still holding database files after
  the corpus — and an unprovable verdict are flagged like any leftover, and
  a `*.claim` name that does not carry the factory's instance token is not
  the factory's and stays invisible. The scan passes only what it has
  proven clean or reclaimed.
- **The license-header lint** (the rule itself lives in CONTRIBUTING.md,
  "License & Copyright" — the suite is proprietary in full,
  `tests/LICENCE`): `tests/ci/check-license-headers.py` (the
  `license-header-lint` ctest entry, the `hygiene` label) checks that no
  file under `tests/` claims another license for itself; the files without
  the reference header stay pending the owner's word
  (issue https://github.com/Mithril-mine/libmdbx-devel/issues/755).
- **`tests/stochastic.sh` reaps on start only the leftovers of dead runs on
  Linux** — the owning pid is the `mdbx-test.<pid>` name's suffix, and a
  directory is reaped only when its owner is proven gone (`/proc/<pid>`
  absent, proc(5)); everything is kept when no verdict is provable — an
  unreadable pid, no procfs, a restricted `/proc`, `hidepid=<nonzero>` on
  the `/proc` mount, the script itself being pid 1; a pid reused between
  the probe and the `rm -rf` stays a known residual window. A live
  concurrent run keeps its directory, a parallel run takes its own
  `--dir`. The FreeBSD `/tmp`, Darwin `/Volumes` and MSYS `/tmp` legs keep
  the master's unconditional sweep of their own leftover ramdisks/tmpfs,
  and its known limit stays there: a foreign concurrent run loses its
  directory (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/988). In a build
  with `MDBX_DEBUG=0` the log level is clamped from above at NOTICE
  (VERBOSE/DEBUG/TRACE unreachable, `src/logging_and_debug.c`), so a
  diagnostic that must survive runs through `ERROR` lines — and the
  buffered NOTICE tail of the unit's log file is lost on a hard abort
  (`tests/support/engine-log-file.h++`). `--prng-seed` accepts values up
  to 2147483647.

### Per-operation logging goes to a file, never to the captured stdout — MANDATORY

A line written to the stdout that ctest captures costs **~1.1 ms** per call
on the `windows-latest` runner fleet (the Linux CI release legs show 15–30 µs
of the same printf; the ASan leg ~0.3 ms). Measured inside a unit by timing
the parts of its scenario on such a runner: the `printf` of one ~250-byte
line took 1,097,668 ns per scenario, while every engine call around it (a
write-transaction begin/abort, cursor copies, the operation itself) stayed
sub-microsecond-and-a-half. The tax is on **write syscalls** in general -
the first gate of the same work showed 4 KB flush writes to a plain file
costing milliseconds apiece on some VMs of the fleet - so heavy file I/O
deserves the same suspicion. The incident: the Windows nightly went red on
six of eight nights over this
([issue 749](https://github.com/Mithril-mine/libmdbx-devel/issues/749));
the same-cell slowness of `crunched-delete` is tracked as a candidate of
this class separately
([issue 887](https://github.com/Mithril-mine/libmdbx-devel/issues/887)),
and the remaining heavy-captured-output units are listed in
[issue 890](https://github.com/Mithril-mine/libmdbx-devel/issues/890). The
victims of the fast scope were exactly the units printing tens of
thousands of lines in the **release** cells (`mechanics-measure`, 22.4k own
lines - the 120 s kills of the Windows nightly; `reverse-insertions`, 73.5k
trace lines - 20.8–69.4 s of every such cell), while `get-cached` - 91k
engine-log lines in a DEBUG run - stayed fast: those lines exist only in
DEBUG builds, so a unit's chattiness must be judged in the release
configuration.

Therefore:

- **Per-scenario/per-operation logging is written to a file** in the test's
  working directory (`<build>/tests`), a file per unit named after the unit
  (a merged-binary cluster runs unit processes in parallel), with a **large
  `setvbuf` buffer** (1 MB - the default 4 KB turns 22k lines into ~1400
  flush syscalls, and a single such write costs milliseconds on some runner
  VMs); stdout carries only the digest summary lines. The record file is
  named by the unit registration: the ctest entry exports
  `MDBX_TST_UNIT_NAME` (cmake/testing.cmake) and the owner derives the name
  from it - the unit name plus the `.log` suffix (the CI artifact
  collection gathers `tests/**/*.log`; a whole-binary `<cluster>-full`
  entry exports the entry's own name - its units share that one record
  file, see "Merged clusters run each unit in its own process" above); a
  local run outside ctest falls
  back to the executable name (for local debugging; the CI exports the
  variable, all but the hand-written `rkl-full` and `get-cached-full`
  entries, which bypass the chain and have no record owner today). The
  owner is default-constructed, and any construction or copy-init other
  than the default forms (the plain declaration, the empty-brace `{}` and
  copy-init `= {}` inits - and the C++17 guaranteed-elision
  `unit_log_file r = unit_log_file{}`, which is a default construction)
  is a compile error: an explicit path is a COMPILE ERROR outside the
  selftest's translation unit - the explicit-path constructor takes a
  trailing token parameter whose type (`record_path_token`,
  `tests/support/log-file.h++`) is defined only in the failure-path
  selftest's translation unit, following the `runtime_limiter::for_testing`
  pattern of `tests/ut/test-env.h++` (its public tag is constructible by
  anyone; this token is defined in one TU), so the compiler enforces the
  rule and no textual lint is needed for it. A boundary, not an absolute:
  a translation unit that completes the token type itself can bypass this
  - one visible line, which the rule forbids. The registration's
  ENVIRONMENT property is an APPEND-only chain - every caller APPENDs; a
  replacement silently drops the ASAN options, the DLL's PATH, the
  timeout scale and `MDBX_TST_UNIT_NAME`; check_unit_name_export() of
  tests/ci/check-testing-api.py enforces the export in
  add_gtest()/add_gtest_unit(), the APPEND at every caller and the
  registering bodies included. Reference
  implementation: `tests/support/log-file.h++` (the `unit_log_file` owner)
  used by `tests/ut/cursor/mechanics-measure.c++`; the engine's own records
  (the spill and slowpath NOTICE lines) route through
  `tests/support/engine-log-file.h++` (the `unit_engine_logger` owner, a
  global logger installed with the DONTCHANGE sentinels) used by the
  spill-heavy units.
- **The log file is part of the evidence**: it survives the run (no removal
  on exit) and the harness collects `tests/**/*.log` into the `cell-failure`
  artifact, so a red cell carries its records (`.github/workflows/ci-run.yml`).
  This is a deliberate exception to the nothing-left-behind rule above: it
  is a log, not a database file — `hygiene-scan` does not flag it. The
  first open of a path in the process truncates the stale record of a
  previous run and the rest of the process's writers append, so the record
  stays bounded by the run (a `--gtest_repeat` iteration appends to the
  same run's file); a hard kill loses the buffered tail, up to the
  `setvbuf` size. The record assumes a single writer per unit - do not run
  a whole-binary writer and a per-unit writer of the same unit
  concurrently. **A unit that cannot write its
  record fails the test**: the owners latch the first failure, report it
  once, and their destructors fail the TEST - phase-less units included;
  assert the owner's state where the phase end is not enough
  (`unit_log_file::operator bool`, `unit_engine_logger::operator bool`).
- A trace that is only for interactive use (not part of the measured
  contract) is additionally gated behind an environment switch, silent by
  default: `MDBX_REVERSE_VERBOSE` of `tests/ut/txn/reverse_insertions.c++`.
- Before publishing a heavy unit, look at what it prints in the release
  configuration: thousands of stdout lines from one unit are a defect by
  this rule, not a style question.

<!-- @anchor: tests-agents-md-slot-journal -->
### The reader-slot journal of the gh1048 unit — the slot-lifecycle instrument

The `reader-slot-producer-fence-gh1048` unit (`tests/ut/issues/`) journals
every modifying action on the lock region's reader table into append-only
per-process files `<unit-record-name>.slot-journal.<pid>.<body>.log` in the
unit's working directory (the unit's record name of the logging rule above,
its `.log` suffix replaced by `.slot-journal.<pid>.<body>.log`):
created exclusively (an existing file is never opened, let alone
rewritten; the body suffix bumps to the next free name across restarts and
pid reuse), appended element by element, each handed to the kernel before
the append returns (an unbuffered stream, one write syscall per element) —
the record survives SIGABRT and SIGKILL by construction and no dump pass
exists at all. The file is a log, not a database file (the hygiene exception
above), and the harness collects it into the `cell-failure` artifact. The
header anchors the `osal_cpu_cycles()` counter against CLOCK_MONOTONIC (two
back-to-back pairs) for the cross-process alignment over the inter-core TSC
drift.

The format (v3): one element per line, the columns
`seq t0 t1 ev role slot txnid tid pid used retired tid_thread site`;
`t0`/`t1` are the two `osal_cpu_cycles()` stamps of the operation's begin and
end (the CPU's own counter, never the OS timer ticks; an all-zero stream is
the documented "no hardware clock" shape), `ev`/`role` are the row's single
letters (B/W/C/I/L/E/A/M/X the roles' calls, D the audit delta, G the
wipe-guard, F the hunted shape and the file-tap, N the engine hook, S the
summary; w/p/c/o/l/a/e/t the roles), `site` is a static literal naming the
producing code location, `tid_thread` the producing thread's OS identity.
The one-shot file-vs-map discriminator's row (`F`/`a`, site
`audit:hunted-form-vs-file`) appends four columns before the site (the
file's word, the pread's errno, the two identities of the lck file); the
file-tap's marker rows carry slot 65535. The `#` lines are the header (the
clock's identity, the anchor pairs, the columns' and rows' legend) and the
`# leg:` line naming the run's instrument leg. The marker conflates:
hooks-off means no engine row reached the journal — both the hook-less legs
(`MDBX_DEBUG < 1`) and the legs whose cycle counter yields zeros (a
`MDBX_DEBUG > 0` build on a platform without a user-space counter: the
all-zero begin stamps never fire the events) land there; when in doubt,
verify the build configuration beside the line.

The tier discipline (the owner's directive for this instrument):

- **MDBX_DEBUG is the build gate of the engine's rows.** At
  `MDBX_DEBUG < 1` the engine's lifecycle sites are compiled out (the
  `TST_RDT_JOURNAL*` macros resolve to void-cast no-ops the compiler
  deletes): no traces of the instrument in the engine's executable code, no
  engine rows in the journal. At `MDBX_DEBUG > 0` the sites are compiled in:
  unarmed (the default) the cost is one pointer check and one begin-stamp
  check per site, armed the cost is the two stamps and one cold emit per
  event.
- **MDBX_CHECKING carries none of the instrument**: the journal adds no
  assert checks of its own, nothing to tier.
- **The runtime enablement is the receiver's install alone** (the testing
  API's `mdbx_tst_journal_hook()`, "the test installs the hook"): the
  journal is off until a test installs the receiver — no option-level
  activation, and the public API `mdbx.h` is not extended by it.

Graceful degradation: the unit compiles and passes in every build shape, its
registration is not gated. At `MDBX_DEBUG < 1` the journal degrades — the
unit's own role rows, the audit thread's delta rows and the lck file-tap
live, the engine's rows do not — and the `# leg:` line marks which leg the
run was on (`hooks-on`/`hooks-off`, decided behaviorally by whether the
first read transaction's seize landed as an engine row, the receiver runs
synchronously in the engine's own thread). The absence of the engine rows on
the DEBUG<1 builds is a declared property, not a loss (§9, coverage
honesty): a journal analysis never mixes the legs.

<!-- @anchor: tests-agents-md-root-cause -->
## 5. Root-cause fixes over suppressions — MANDATORY

When a sanitizer or an analysis tool (Valgrind/Memcheck, ASan, UBSan, static
analyzers) reports a failure **caused by our code or our tests**, the cause
must be fixed — the report must not be silenced by adding an exception to the
tool's suppression file. A suppression hides the defect from every future run
and turns the tool into a rubber stamp.

- **Acceptable**: a suppression for a defect in *foreign, unfixable-here*
  code — e.g. the `bash-self-leaks` entry for the `/usr/bin/bash` internals
  that the script-driven cells drag through the tool as traced children.
- **Acceptable**: a suppression for a *tool false positive* that our code
  cannot express otherwise — and only with a comment proving it (e.g. the
  `msync-uninit-page-holes` entry: `msync()` flushes whole mapped pages
  including the never-written gaps between nodes, which nothing reads back).
- **Unacceptable**: a suppression that masks a defect of our own — a memory
  leak, a use-after-free, an uninitialized read. Fix the leak/free/init, then
  delete the failure report. An exit-path cleanup (close the environment,
  release the handles) is a root-cause fix too; `_exit()` + a suppression is
  not.
- **A fork() child that exits without cleanup is still our code**: close the
  inherited environments and free the inherited handles before `_exit()`, or
  restructure the test so the child has nothing to leak. "The child dies
  anyway" does not make the leak disappear — it makes it permanent.

## 6. Test timeouts — MANDATORY

Every registered test must carry an explicit CTest `TIMEOUT` — roughly 3× the
test's runtime in its slowest **reference** configuration, i.e. the x86-64
Linux cells (the per-cell per-test metrics artifacts of the nightly/gate
runs are the data source; the ASan builds are usually the slowest of them).
The systematically slower setups — the ARM64/ARM runners, Darwin, the Debug
builds — are covered by the configure-time platform scale (see the
"Reference calibration + platform scale" bullet below), not by larger
manifest values. A runaway test must burn its timeout budget, not the CI
cell's.

- **gtest-family tests** (`add_gtest()`/`add_ut()`): add a `"name=seconds"` entry to
  the [`tests/test-timeouts.cmake`](test-timeouts.cmake) manifest (kept
  sorted). The helpers resolve the timeout from the manifest automatically
  and **fail the configure step** when an entry is missing, so a new test
  cannot be registered without one. An explicit `TIMEOUT` argument to the
  helper still wins over the manifest — use it only with a good reason.
- **Directly registered tests** (plain `add_test()` in `tests/CMakeLists.txt`
  and `examples/CMakeLists.txt` — the smoke chains and their cleanups,
  `golden-*`, `hygiene-scan`, the examples): set the `TIMEOUT`
  property explicitly at the registration site.
- Values are rounded up to a 30s boundary (the floor for tests running well
  under a second); update an entry when a test or a *reference*
  configuration grows slower.
- **Reference calibration + platform scale — one scheme, no
  double-counting**: the manifest values (and the explicit registration-site
  `TIMEOUT`s) are the reference calibration only — ~3× the slowest reference
  (x86-64 Linux) runtime, rounded up to a 30s boundary. At the configure
  step every registered test's `TIMEOUT` is multiplied by
  `MDBX_TEST_TIMEOUT_SCALE` — ×2 for ARM64/ARM runners, ×2 for Darwin, ×2
  for the Debug build type, composed multiplicatively and overridable, e.g.
  `-DMDBX_TEST_TIMEOUT_SCALE=4` — and, when the valgrind/memcheck runs are
  enabled, additionally by ×42. Both factors are applied by the
  `mdbx_scale_dir_test_timeouts()` call ([cmake/utils.cmake](../cmake/utils.cmake))
  at the end of each registering CMakeLists (`tests/CMakeLists.txt`,
  `tests/ut/issues/CMakeLists.txt`, `examples/CMakeLists.txt`,
  `skynet/MCP-shared-graph-memory/CMakeLists.txt`); repeated
  calls are idempotent, each applied factor leaves its own mark on the test.
  Never raise a manifest value (or a registration-site `TIMEOUT`) because a
  slower platform/configuration kills a test — that double-counts with the
  scale and inflates every other cell; a higher value there is justified
  only when the slowest *reference* configuration itself needs it, otherwise
  the scale (or its per-cell override) handles the slower setup. Keep the
  call in place when adding a new registering CMakeLists.
- **A timeout failure has exactly three remedies — fix or speed up the test, raise
  the timeout, or remove the test** (the owner's ruling of 2026-12-25,
  [#1162](https://github.com/Mithril-mine/libmdbx-devel/issues/1162)). Raising is
  legitimate only per the calibration bullet above; an intermittent hang is never
  treated by raising — in that case the limits already sat at 900/1800 s
  against a ~100 s norm, so the raise is meaningless and its lane is a
  diagnosis: instrument the choreography to catch
  the next fire, do not bump the budget.
<!-- @anchor: tests-agents-md-runtime-limit -->
- **The soft deadline only works when it is configured — every TEST of a
  heavy or long-running binary must carry the runtime-limit preamble**:
  `MDBX_TST_TIMEOUT_SKIP()` (or the explicit
  `if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) { GTEST_SKIP() << ...; }` shape)
  immediately after the file guard when the body declares one (§4), else
  the first statement of the `TEST()`/`TEST_F()`/`TEST_P()` body - a
  file-name declaration may precede the guard (the named-string form,
  https://github.com/Mithril-mine/libmdbx-devel/issues/1188). The per-test
  hard timeouts back up this soft gtest deadline: the soft limit bounds how
  deep a gtest binary digs within a run, the hard timeout kills a runaway
  binary regardless - `GTEST_RUNTIME_LIMIT`, see `tests/ci/run-cell.py`.
  The registering CMakeLists must export `GTEST_RUNTIME_LIMIT` for that
  test (a fraction of the scaled ctest `TIMEOUT`, e.g. 3/4 — see the
  `mechanics-measure` registration in `tests/CMakeLists.txt`). The guards
  without a
  configured limit are dead letters: `ci_runtime_limiter.is_timeout()`
  stays false forever, the binary runs unbounded and is killed by the
  hard timeout anyway (the windows cell killed `mechanics-measure` at
  120s exactly this way). A budget-exhausted run degrades to
  `SKIPPED by RUNTIME_LIMIT` states and keeps the cell green unless the
  unit pins a golden contract (below); the heavy phases may also truncate
  mid-matrix into a skipped state.
  The scheduled scopes are the exception — the canonical rule is the
  coverage-honesty "budget-bearing scopes" bullet
  (`@anchor:tests-agents-md-coverage-honesty`; the SKIP-mechanics policy of
  issue https://github.com/Mithril-mine/libmdbx-devel/issues/1160): there no
  budget is exported, the guards stay inert and every unit runs to
  completion, the scaled hard timeouts staying the runaway cap;
  `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` turns a residual firing limiter into
  a TEST failure (`@anchor:runtime-limiter-no-skip-enforcement`), not a
  green skip.
  <!-- @anchor: tests-agents-md-golden-contract-enforced -->
- **A golden contract pinned by such phases is enforced separately from the
  measurement**: a never-skipping global test-environment listener, whose
  `TearDown()` runs after ALL the tests whatever order `GTEST_SHUFFLE`
  dealt them, fails the unit unless every phase completed and matched its
  committed constant - a truncated run is red to ctest, not a silent green
  skip (the mechanics-measure golden-digest contract, issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/746).
- **In-test wall-clock budgets follow the same scheme**: every
  `alarm()` watchdog, spin/deadline and transaction-count cap inside a test
  is calibrated for the reference configuration and must scale by the same
  factors as the CTest timeouts — the `MDBX_TEST_TIMEOUT_SCALE` env (via
  `mdbx_tst_timeout_scale()`) and ×42 under Valgrind
  (the shared `mdbx_tst_scaled_wait_seconds()` helper of
  `tests/ut/test-env.h++` is the pattern). An unscaled in-test budget fires
  long before a scaled CTest timeout would, turning a slow-but-correct run
  into false failures (observed as the SIGALRM deaths of the durability
  children in the 2026-11-24 memcheck sweep). `usleep()` and other sleeping
  waits are wall-clock and are NOT inflated by Valgrind, but every
  stat()/transaction between them is.
- **Heavy-case units carry manifest bases above the 30s default by
  measurement** (the memcheck run of 2026-12-20): when the widest single
  case dominates a unit's runtime, the manifest value is derived from that
  case's time, the case count and a wide-cell margin — not from a nominal
  whole-unit run.
- **The Valgrind wall-time red line is enforced, not remembered**: a unit
  measured over 1800 s wall under memcheck — 2× the 900 s rework line of
  issue [#1074](https://github.com/Mithril-mine/libmdbx-devel/issues/1074) —
  fails the make. `make test-memcheck` runs
  [`tests/ci/check-valgrind-walltime.py`](ci/check-valgrind-walltime.py)
  on the `@cmake-ninja-memcheck` tree right after its `ctest -T memcheck`
  step (the checker reads the run's DynamicAnalysis logs, the in-flight
  `.tmp*` ones included, and lists the offenders). The line bounds the
  measured wall time, not the `TIMEOUT` budget: a unit over it is reworked
  (scaled or shrunk under Valgrind, or split — the issue's item 2), never
  re-budgeted by a higher manifest value.

<!-- @anchor: tests-agents-md-cross-platform -->
## 7. Cross-platform correctness

- Never compare page-size or derived values against constants — the
  cross-platform correctness rule of [AGENTS.md](../AGENTS.md) ("Correctness:
  units, word width, alignment").
- A test's runtime must not grow with the page size: size bulk-data
  scenarios in pages and let the element size (not the element count)
  absorb the page-size difference (see `api-contract-gh0319.c++`), so a
  16-KiB-page CI cell runs as fast as a 4-KiB one.
- A pipe is accounted full by whole kernel page buffers, not bytes
  (observed on Linux): draining only the written bytes leaves the tail
  page occupied and the pipe full, so a small blocking `write()` into it
  never completes — drain in multiples of the page size from
  `sysconf(_SC_PAGESIZE)` to free a whole page of room (see
  `support-eintr-selftest`, whose write leg asserts the pipe holds at
  least a page).
- Build and test on at least Linux and Windows (the root rule of
  [AGENTS.md](../AGENTS.md), "Build & CI hygiene"); on Windows mind the
  narrow-vs-wide literals (`MDBX_LOCK_SUFFIX` and friends are wide in unicode
  builds) and the absence of POSIX headers (`dirent.h` and friends must stay
  behind `#ifndef _WIN32` gates).
- MSVC (C mode) rejects an empty initializer for an array of unknown size —
  `(pgno_t[]){}` is error C7757; use `{0}` or spell the size out (the
  element is not read when the count is 0).
- A local filled inside `ASSERT_NO_FATAL_FAILURE` and read after the macro
  trips MSVC C4701 (potentially uninitialized local variable) as an error
  under `/W4 /WX`: the macro hides the control flow, so the compiler cannot
  see that a fatal failure returns, and the Linux fronts stay silent —
  declare the variable initialized (`MDBX_dbi dbi = 0;`). Observed 2026-12-16 in
  [PR #943](https://github.com/Mithril-mine/libmdbx-devel/pull/943): eight
  Windows cells red on the `dupset-miss-inner-cursor-gh0917` unit while the
  Linux and macOS cells passed.
- SourceCraft CI cubes run their steps as root, and root bypasses file
  permissions: inductions via `chmod` (e.g. forcing the lck-less mode with
  `0444`) silently degrade to a normal locked open there. Gate such
  scenarios on the effective uid (`geteuid()`) or verify the induced state
  behaviorally (see `env-open-contention-gh0317.c++`).
- A test of the weak memory order of ARM64 — a torn read of a multi-field
  record, a visibility race — takes its red/green proof from a CI cell on
  the runners whose relaxed order the MP litmus probe demonstrated
  (`ubuntu-26.04-arm`, `windows-11-arm`, `windows-11-vs2026-arm`;
  `docs/engineering/testing-infra-v3.md`, "The memory order of the arm64
  cells") — registered cells run on `ubuntu-26.04-arm` and
  `windows-11-vs2026-arm`; `windows-11-arm` hosts none yet. On the runners
  the probe did not cover (the macOS arm64 pair
  `macos-latest`/`xcode-27`) the green run proves only that the test runs
  there, and the red proof comes from real hardware. The test is added and
  registered either way; the pull request names where each leg of its
  proof came from (see `nonwritemap-meta-torn-read-gh0710.c++`).
- **A unit commits in the durable mode unless it asks for another** — both
  APIs default to it (`MDBX_SYNC_DURABLE` = 0,
  `durability::robust_synchronous`), and a durable commit is a
  `FlushFileBuffers` on Windows: 312–389 ms on the win-msvc cells and
  67–79 ms on win-mscl against 0–1 ms on Linux (timing probe runs of
  [PR #812](https://github.com/Mithril-mine/libmdbx-devel/pull/812)). A unit
  that commits per operation names the mode it needs or scales its budget
  for the platform.
- **A key held as `const char *` is never compared with `==`/`!=` against
  another `const char *`** — that compares pointers. GCC and Clang merge
  equal string literals, so the case runs as written on Linux and macOS,
  while the debug cells of MSVC keep the literals apart and the case
  misfires there; compare by content.
- **`fopen()`'s C11 `'x'` exclusive mode does not exist for the classic
  msvcrt** — the runtime of the msys2 `mingw32` toolchain behind the
  win-mingw-32 cells: its `fopen()` refuses the whole mode string with
  `EINVAL` (the UCRT and the POSIX legs implement it). Every exclusive
  create of a record file goes through
  `mdbx_tst_fopen_exclusive()`
  (`tests/support/tst-getenv.h++`): the `_O_EXCL` descriptor open
  (`_open()` + `_fdopen()`) on every Windows CRT — one shape of the create
  and of the handle, non-inheritable — and the native
  `fopen(path, "…x…")` on the POSIX legs; the bare `fopen(path, "…x…")` is
  how the gh1048 slot journal lost every creation on the mingw-32 cells
  and its lost-record path SEGFAULTed (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/1336).

<!-- @anchor: tests-agents-md-testing-api -->
## 8. The testing API (`tests/api.{h,c}`)

The official name of this facility is the **testing API**: the uniform
place for the additional API needed exclusively for introspection,
testing and debugging - instead of ad-hoc hooks scattered over the
sources. The former "injection" name was rejected to avoid confusion
with fault injection (the probe-bus/MPROBE family).

- declare the entry point in `tests/api.h` with a doc comment; the header
  is included from the tail of `mdbx.h`, so every consumer of the public
  header sees the declarations in development builds;
- **naming rules**: every public function is prefixed with `mdbx_tst_`,
  every private (implementation-internal) function/type with `tst_`; the
  public mirror constants follow the same `MDBX_TST_*` pattern; the
  doc-group is `c_testing`. The same `mdbx_tst_` prefix is also carried by
  the shared test-environment utilities (`mdbx_tst_getenv` of
  `tests/support/tst-getenv.h++`, and `tests/ut/test-env.*`'s
  `mdbx_tst_setenv/unsetenv/timeout_scale/running_on_valgrind/
  mdbx_tst_scaled_wait_seconds/...`) - do not confuse them with the `c_testing`
  API entry points;
- implement it in `tests/api.c` (`#include "../src/internals.h"`), which
  is compiled **into the library**: `src/alloy.c` includes it under
  `#if MDBX_ENABLE_TESTS` (so the implementation reaches internal
  interfaces inside the same translation unit - no link-time acrobatics),
  and the non-alloy CMake source list appends it under the same gate.
  There is nothing per-test to wire up: every consumer of `mdbx.h` sees
  the declarations;
- **allocations through the osal allocators**: the implementation uses
  `osal_malloc`/`osal_calloc`/`osal_realloc`/`osal_free`, never the CRT
  allocators directly - the Release CRT-free Windows links resolve no CRT
  allocators in the library TU (`/NODEFAULTLIB` in non-Debug configs;
  issues https://github.com/Mithril-mine/libmdbx-devel/issues/924 and
  https://github.com/Mithril-mine/libmdbx-devel/issues/925);
  `tests/ci/check-testing-api.py` refuses the raw spellings;
- **no direct `#include` from `src/**` in tests**: neither tests nor the
  framework `#include` anything from `src/` - not the implementation code
  (`src/*.c`) and not the headers. The single exception is `tests/api.c`,
  the implementation of the testing API: it may `#include` **headers**
  from `src/` (`internals.h` and the per-area engine headers such as
  `pnl.h`/`rkl.h`/`txl.h`) - never `.c` files. Every other access to the
  internals goes through the testing API extensions. Three reasons, in
  short:
    1. a direct `#include` couples the test to the internal scope and
       makes the planned refactorings harder (every include site must be
       re-accounted when the internals move);
    2. it obstructs using different languages for the core and the tests
       (implementation inclusion is compile-time C-only - tests could not
       be lua/tcl/python);
    3. it forces fragmenting the code into separate include files that
       have to be included into common headers and/or handled separately
       during the amalgamation.
  (The legacy white-box units and their staged rework were tracked in issue
  [#519](https://github.com/Mithril-mine/libmdbx-devel/issues/519) - closed,
  no permanent exceptions: nothing under `tests/` includes `src/` anymore
  except `tests/api.c`. The scenario framework follows the same rule: its
  `base.h++` includes the public headers only, the config knobs are read at
  runtime through the accessors, and the compiler/platform idioms are
  defined locally.)
- the wiring is gated by `MDBX_ENABLE_TESTS`: the exact value comes from
  the CMake config (`src/config.h.in`, `#cmakedefine01`), the default for
  config-less development builds from `src/options.h` - and both snippets
  are wrapped into `dist-cutoff` markers, so the amalgamated sources have
  the macro undefined and every gated region (the tails of `mdbx.h` and
  `src/alloy.c`, the non-alloy `CMakeLists.txt` branch, also
  dist-cutoff-wrapped) compiles out: the testing API is never present in
  the distributed sources, is not part of the ABI and carries no
  stability promises;
- an implementation must be **inert unless explicitly called** and must
  not be gated by `#if` conditionals (see AGENTS.md of the root,
  `@anchor:agents-md-code-style`): the no-op-when-unused rule replaces
  compile-time cuts. A flavor-only subject needs no gate either: the hook
  forwards to an engine entry point declared for every flavor; the flavor
  files select the definition at compile time (their existing
  `#if MDBX_LOCKING` arms), the entry points themselves carry no cut. The
  hooks over the FUTEX
  flavor's 64-bit lock words (`mdbx_tst_lck_poke_wrt_owner()`/
  `mdbx_tst_lck_poke_rdt_owner()`/`mdbx_tst_lck_heal_raced_by_waiter()`)
  forward to `lck_poke_wrt_owner()`/`lck_poke_rdt_owner()`/
  `lck_heal_raced_by_waiter()` (src/lck.h): the FUTEX arm of
  src/lck-futex.c plants the words and runs the heal, the other flavors
  answer `MDBX_ENOSYS` from their stubs (src/lck-posix.c,
  src/lck-windows.c). The word exists on the FUTEX flavor alone
  (`src/layout-lck.h`; the lock objects of the other flavors are an OS
  mutex, a semaphore, or a bare pid - none carries the 64-bit `owner`
  word), and the entry points carry `MDBX_MAYBE_UNUSED MDBX_INTERNAL`, so
  a build without the tests loses nothing. The expected effect: the
  flavor-only members stay reachable to the tests with no `#if` of their
  own. The way to see it: every `#if` on `MDBX_LOCKING` in
  tests/api.c is enumerated here (today: one `== MDBX_LOCKING_FUTEX` pair
  - the errno-comparison of `mdbx_tst_lck_inject_wait_err()`, the
  flavor-knowledge of the FUTEX flavor inside a flavor-agnostic hook: the
  counter's sole consumer is the wait of src/lck-futex.c, and on Windows
  EINTR is poisoned (src/osal/windows/push-posix-macros.h) - and one
  `MDBX_LOCKING > 0`, the lookup of a lock object for
  `mdbx_tst_lck_wrt_lock_bytes()` and `mdbx_tst_lck_poke_lock_bytes()`, whose
  field exists only where the lock region has one); a mismatch
  is a subject of the review. The same accounting covers the gates on the
  build options: one `MDBX_DEBUG > 0` pair gates the dbi holds' forwards
  (the debug tier's forwards above it, the `MDBX_ENOSYS` stubs below it -
  the engine's machinery exists only at `MDBX_DEBUG > 0`,
  `@anchor:tests-agents-md-dbi-holds`). The incidents behind it:
  https://github.com/Mithril-mine/libmdbx-devel/issues/733 - the
  busy-ladders' hooks of
  https://github.com/Mithril-mine/libmdbx-devel/pull/873 needed the
  reader-table word, beside the wrt variant that carried the gate already;
  https://github.com/Mithril-mine/libmdbx-devel/issues/734 - way A moved
  the gates into the engine's entry points, the hooks' cut is gone;
- when mirroring internal constants (zone flags, walk options, page
  types), define the public `MDBX_TST_*` value in the header and pin the
  correspondence with a `STATIC_ASSERT_MSG` in `tests/api.c` (a drift is
  a build break, not a silent test skew);
- **no copies of the implementation**: the simulacra rule of
  "Tests must exercise the real code — no simulacra" governs the testing
  API as well - a wrapper calls the live linked function; copying the body
  of a file-static function into a wrapper is explicitly forbidden;
- **every type declared in `tests/api.h` is pinned**: each such type
  (an opaque instance handle, a mirrored struct, a value-mirror enum, a
  forwarded function-type typedef) must be referenced by a
  `STATIC_ASSERT`/`STATIC_ASSERT_MSG` in `tests/api.c` that checks it
  against the live internal definition - the `sizeof`, exact - a storage
  handle whose internal record is address-width-sensitive repeats the
  record's member widths (see `MDBX_tst_rkl_t` and `MDBX_tst_rkl_iter_t`),
  and for the mirrored structs also the
  `offsetof` of every field the tests read (e.g. `MDBX_tst_rkl_t` against
  `sizeof(rkl_t)`, `MDBX_tst_rkl_hole_t` against `sizeof(rkl_hole_t)` and
  the `begin`/`end` offsets). The layout knowledge stays inside the
  testing API and a drift is a build break, not a silent test skew.
  The regulation lint (`tests/ci/check-testing-api.py`) enforces the
  presence of such pins for every declared type;
- **file-static engine functions are un-hidden, never copied**: when a
  test must exercise a function that is file-static in an engine module,
  drop the `static` and declare it in the engine header as
  `MDBX_INTERNAL` - the code itself does not change. A function made
  visible outside its module carries the module prefix in its name (e.g.
  `extend_solid()` becomes `rkl_extend_solid()`). Each un-hidden function
  must be justified by a concrete branch that is unreachable otherwise
  (e.g. the `rkl_resize()` shrink-failure path is not reachable through
  `rkl_reserve()`);
- **surface design**: prefer narrow reusable accessors over
  snapshot-style functions; group tightly coupled fields into one
  accessor (e.g. the solid interval bounds are always written together)
  instead of one accessor per field; do not add per-field readers for
  fields that only one or two tests use together. A thin one-to-one
  forward of an engine function is the canonical form of a call wrapper
  (zero logic, no duplication), and every entry must be justified by an
  existing call of the reworked unit - nothing is added "in reserve";
- tests do not hijack the library logging (the `#define debug_log ...`
  seams disappear together with the engine inclusions): logging behavior
  belongs to the library, and probes/instrumentation are reached through
  generic testing-API accessors following the MPROBE no-`#if` idiom;
- prefer exposing a *behavioral* seam (run the internal engine, force a
  rare-but-legal internal condition) or a *read-only introspection* of
  internal state over exposing raw internals; keep the surface small -
  each entry must be justified by a concrete test or debugging need.

<!-- @anchor: tests-agents-md-coverage-honesty -->
## 9. Coverage honesty: skips, gates and the CI scope

A test that never runs is not coverage, and a green cell that silently
skipped the unit is not evidence. Registered does not mean executed.

- **Know where the unit runs.** `ctest -N -L '<label>'` (or `-R '<name>'`)
  is the check that the unit is inside the scope it claims: the CI cells
  select by labels (e.g. `-L 'smoke-t1|ut\.|hygiene'` in the fast+hygiene
  profile) and by name. A new unit must be inside at least one cell's
  scope, and the PR body names that cell.
- **A gtest unit disappears where GoogleTest is unusable.**
  `add_gtest()`/`add_ut()` register a *skipping stub* when GoogleTest
  requires a newer C++ standard than the cell requests (the C++11/C++14
  cells), and an extra test registered under `if(TARGET <gtest-target>)` is
  not created at all. So a characterization whose coverage must hold on the
  old-standard cells stays plain-C (a direct `add_executable()`/`add_test()`
  registration) or gets a plain-C twin; a conversion to gtest that trades
  that coverage away is stated in the PR body and here (§12), if permanent.
- **A gate is a coverage hole by design**: `if(WIN32)`, `if(MDBX_PROBES)`,
  `if(MDBX_ENABLE_BIGFOOT)`, a build-option gate (the units of the read-write
  meta alias run in every C++17+ cell, the option being ON by default, and
  skip in the explicit option-off cells, which the registry names), a
  `DISABLED` property — name the configuration
  that covers the case instead (e.g. the probes units are `DISABLED` on
  Windows and covered by the Linux cells), otherwise the branch is simply
  untested.
  The cell sets are designed, not linted (the option accounting is — see the
  census): the nightly set covers the meaningful option-matrix legs — every
  `MDBX_*` value that appears in the registry has at least one carrier in the
  nightly union (`win-nightly` ∪ `win-gate` ∪ `linux-nightly` ∪
  `mac-nightly` ∪ `android-nightly`). The
  deliberate exclusions are the states that cannot or need not be carried:
  `MDBX_META_RW_GUARD=ON` over ALIAS=OFF is impossible by the dependent
  option and the reverse (`MDBX_META_RW_GUARD=OFF` over ALIAS=ON) has no
  carrier; `MDBX_PROBES=OFF` is the dist/amalgamated builds' shape (the
  `make dist` guard of `ci-linux` and the amalgamated job of `ci-windows`
  compile it); and the zero-carrier knobs (TRUST_RTC, ENV_CHECKPID,
  ARCH_TSO, MMAP_NEEDS_JOLT, TXN_CHECKOWNER=OFF, USE_MINCORE=OFF,
  USE_OFDLOCKS, AVOID_FTOK=ON, USE_FALLOCATE,
  FAKE_NESTED_READONLY_TRANSACTIONS=ON, DISABLE_VALIDATION=ON,
  DISABLE_GNU_SOURCE=ON, APPLE_SPEED_INSTEADOF_DURABILITY=ON, DEBUG_SPILLING,
  DEBUG_SEARCH_*, DEBUG_GCU, BUILD_TOOLS=OFF, INSTALL_STATIC,
  INSTALL_MANPAGES=OFF, LINK_TOOLS_NONSTATIC) — a registry census accounts
  for every option state by this list. The push/PR set
  (`push-quick` ∪ `win-gate`) is rationally minimal; the registry still
  carries cells outside every profile — the win-cxx standard-matrix mass
  and the android build-only compile checks — the on-demand compatibility
  capacity: the nightly covers the meaningful legs, the profile-less mass
  stays dispatchable per cell (the linux cxx-off twin joined
  linux-nightly), and it runs in full as the weekly compat-audit night
  (the owner's decision, 2026-12-25) — the `compat-audit-windows` and
  `compat-audit-android` profiles hold exactly the cells of no other
  profile and ride the `ci-windows` and `ci-android` schedules each
  Thursday night, two hours before that workflow's nightly leg, the
  audit's reds triaging like any red. The equality of the
  `compat-audit-*` profiles to the profile-less mass is pinned by
  validate-config check-structure: a cell joining or leaving the mass
  moves the audit's lists, or the check fails. The
  push-quick cells that never get a nightly full-scope run —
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
  of linux-nightly. The static link-type leg is
  covered by one static cell per platform family where a static consumption
  shape exists in CI — android carries none (the export surface exists only
  in shared builds — the `LIBMDBX_API` guard of `mdbx.h` defines the exports
  under `LIBMDBX_EXPORTS`); the android-nightly selection is the Release
  build across the r26d/r27d ABI legs, one Debug gate (r27d arm64) and the
  emulator pilot. The CRT-cut cells of the Windows nightly force
  `MDBX_BUILD_CXX=FALSE` and compile C only — the C++-API coverage does not
  extend to them. An engine-testing cell
  carries `MDBX_CHECKING≥1` (an explicit `=1` or a Debug build type
  deriving 2); CHECKING=0 builds are the deliberate minority in two shapes:
  the designated Release/warnings gates run the full suite as a user would
  see the flavor (their notes say so), and the android build-only cells are
  compile-ability checks. Known lattice asymmetries: the Debug×DLL×with-CRT
  shape of the win-msvc family is carried on ARM64 only (unscheduled), and
  the macOS static build is compounded with ALLOY=OFF (the non-alloy static
  link untested). The mingw-32 cells ride win-nightly: their word width
  goes through the compiler-flag pairs and their i686 toolchain through the
  registry `install` step (the x86_64-w64-mingw32 toolchain of the earlier
  registry had failed them at link stage, run 49458454605, issue
  [#923](https://github.com/Mithril-mine/libmdbx-devel/issues/923)).
  The linux-m32 cell rides linux-nightly the same way (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/1109): the `-m32`
  word width through the compiler-flag pair, the multilib toolchain
  through the registry `install` step.
- **Tests run once per build-options combination**: the registry carries a
  combination's tests on the latest toolchain/runner/SDK alone, and a cell
  that differs from it only in the version axes (the toolchain
  `-T|v142`/`v143`/`v145`, the NDK r-series, the runner image version) is a
  build-only compile check — validate-config's version-duplicate lint fails
  a registry where two test-carrying cells share a build signature. The
  canonical statement and the approved policy decisions of the
  distribution (the `push-quick`/`win-gate` bearer promotions, the
  handshake-journal smoke-extra adoption onto the bearers, the dropped
  `MDBX_TEST_TIMEOUT_SCALE=2`):
  [docs/engineering/testing-infra-v3.md](../docs/engineering/testing-infra-v3.md),
  `@anchor:testing-infra-one-test-run-per-build-options-combination`.
- **A skip must explain itself**: `GTEST_SKIP()` with the reason and the
  condition; a silent `return` on an unmet precondition is forbidden.
- **A runtime-limit skip exists in the budget-bearing scopes only** — the
  push/PR CI and the fast-scope dispatches (the owner's decision,
  2026-12-28, issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/1279): every
  scheduled scope runs the units to conclusion — the platform nightlies,
  the weekly coverage export, the compat-audit night, every full-scope
  dispatch (ci-dispatch's, the platform workflows' dispatch legs and the
  smoke-writemap-hang diagnostic included), and the make-driven and
  SourceCraft scheduled legs (the `ci-linux` `check` job, the
  `ci-linux-control` flavors, the SourceCraft `ci-linux-nightly-full`).
  There the runner exports no `GTEST_RUNTIME_LIMIT`/`GTEST_RUNTIME_DEADLINE`
  budget and `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1` instead, so a residual
  runtime-limit skip fails its test. A dispatch at the default fast scope
  keeps the budgets: the operator asked for the quick scope — push/PR-like;
  only a scope=full dispatch joins the scheduled semantics. The mechanism is
  the runner's, not the test author's — a unit carries no scheduled-scope
  condition of its own: the runner-driven cells through
  `tests/ci/run-cell.py`
  (`@anchor:run-cell-nightly-no-runtime-limits`), the make-driven jobs
  through the `GNUMAKE_EXTRA_CMAKE` gate pin
  (`@anchor:make-check-no-runtime-limits`), the SourceCraft nightly through
  `tests/ci/ci.sh`
  (`@anchor:sourcecraft-nightly-no-runtime-limits`).
- **A unit specific to one locking flavor skips through
  `MDBX_TST_FLAVOR_SKIP(required, reason)`** (`required` is the
  `MDBX_TST_LOCKING_*` value the unit needs) whenever it skips for the
  flavor's sake, never through a bare `GTEST_SKIP()`: a cell built with
  `MDBX_TEST_EXPECT_LOCKING=<value>` (the dedicated flavor cells of
  `tests/ci/config.json`) turns a skip of the very flavor it declares into a
  failure that ends the test, so a green cell proves that its flavor ran —
  once the reach of the declared flavor is proved: a diagnostic branch that
  makes the cell build another flavor while keeping the declared one must
  redden every case of the declared flavor (the PCH consumers included) in
  the resulting run; a branch that only declares another flavor proves
  nothing about them, for the skip macro fails the declared flavor's cases
  alone. The units of the other flavors skip there as usual. A unit of
  several flavors keeps its bare `GTEST_SKIP()` and enumerates the flavors
  it cannot work in, so that a new flavor runs it; when the subject of the
  unit is a property that only some flavors have, the list may name the
  flavors that have it instead - then
  a new flavor is skipped with the reason until its author extends it.
  The recovery of a dead owner is asked by `mdbx_tst_recovers_dead_owner()`
  (tests/ut/test-env.h++), the only list of the flavors without it.
- **Green is not evidence by itself**: a new test must be shown to fail on
  the unfixed code (red before green), and the PR body says which leg
  proves it — a 64-bit host proves the 64-bit leg only, the 32-bit leg is
  proven by the win32/armeabi cells and the linux-m32 cell. The method: the
  defect that turns the test red is named, injected on a never-merged
  branch, and the cell is run on it - and the red run is read against the
  rule of the mechanism it exercises: the injection must redden the target
  cases, not an unrelated unit.
- **The GCC (mingw) 32-bit Windows legs**: the mingw-32 cells are enabled
  by the compiler-flag pairs (`-DCMAKE_C_FLAGS=-m32`/
  `-DCMAKE_CXX_FLAGS=-m32`; a bare `-m32` cmake element fails the
  configure as an unknown argument) and the MSYS2 toolchain install step
  of the registry `install` field. The runtime gather-write layer they
  exercise is the one fixed in
  [PR #947](https://github.com/Mithril-mine/libmdbx-devel/pull/947) (issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/944). The cells ride
  the `win-nightly` profile (the `ci-windows` nightly).
- **Labels are contract, not decoration**: every test carries the root `ut`
  label plus its area label; the attribute labels of the tree are added,
  never substituted. The label tree is the comment block in
  `tests/CMakeLists.txt` and the source of truth: a new area gets its
  `ut.<area>` label there and in §1 in the same commit.
- **The red proof belongs to the unit as it is committed**, not to an
  earlier form of it: after any edit of the unit or its data the final form
  runs once on the unfixed code — a case whose first element equals the old
  value leaves the unfixed engine the same table and goes green there. The
  recipe without a local build: the CI cells of the branch's head.
- **Scenarios of one TEST that prove different paths of one defect do not
  share an environment** when the unfixed code commits the damage: one
  helper per scenario with its own guarded environment, or the red proof
  shows one path instead of two
  ([PR #736](https://github.com/Mithril-mine/libmdbx-devel/pull/736), closed without merge).
- **An oracle derived from the rule of the implementation proves the
  implementation only**: for a contract of the form "action X equals the
  call Y" the oracle is a differential twin — a sibling implementation whose
  equivalence with the code under test is not the rule being fixed. A state
  matrix that was green on a regression had already passed three
  cross-reviews ([PR #736](https://github.com/Mithril-mine/libmdbx-devel/pull/736), closed without merge).
- **A case that pins an insert-position defect meets the LAST key of the
  table**, or the last key of a leaf that has a leaf to its right: a
  middle-key case lands in the right order on the unfixed code and proves
  nothing about the fix.
- **A red proof of a checking-class defect needs a tree with checking
  on**: the assert-like `cASSERT1/2` families are compiled out whenever
  `MDBX_CHECKING < 2` (`CHECKS1_ENABLED()` is a constant 0 in
  `src/logging_and_debug.h`) — the CMake default is `MDBX_CHECKING=2` for
  the Debug configuration and `0` for every other, so a Release or
  RelWithDebInfo tree without the option carries none of them — with
  `MDBX_CHECKING=0` the `CHECKS0/1/2_ENABLED()` gates are constant 0
  (`src/logging_and_debug.h`). A checking-class red proof runs in the
  Debug configuration or in
  a tree built with `-DMDBX_CHECKING=2` (the `MDBX_DBG_ASSERT` runtime
  flag then defaults on, `src/global.c`).

<!-- @anchor: tests-agents-md-determinism -->
## 10. Determinism, ordering and signal robustness

- **Order independence.** CI runs the gtest units with `GTEST_SHUFFLE=1`
  (nightly profiles) and every corpus with `--schedule-random`, so no
  `TEST()` may depend on another `TEST()`'s state or on the declaration
  order: reset the unit's globals at the start of every `TEST()` (a small
  `tst_reset()` helper that zeroes the counters and the seed), build the
  fixture inside the `TEST()` that needs it, and never seed a PRNG in one
  `TEST()` for another one to use — the printed seed must describe the
  sequence that `TEST()` actually consumed.
- **Reproducibility.** A randomised `TEST()` prints its seed, accepts an
  override (`MDBX_RKL_CASES`/`MDBX_RKL_LOOPS`-style knobs stay documented
  in the `TEST()`), and keeps its default scale equal to the historical one
  so the nightly coverage does not quietly shrink.
- **Counter-driven verdicts stay honest.** A check vocabulary that keeps
  counters (bailouts, per-pass verdicts) reports each failure through
  `ADD_FAILURE()`/`EXPECT_*` as well, so a failed check marks the
  `TEST()`; a helper that returns early must increment its counter or flag
  the failure before returning, otherwise the `return` turns a failure into
  a pass.
- **Blocking calls are retried on `EINTR`.** `semop()`, `waitpid()`,
  `poll()`, `nanosleep()` and friends are interrupted by the suite's own
  process-directed signals (SIGCHLD, SIGALRM, the SIGUSR progress canary);
  a barrier/latch is a safe re-entry by definition, a `waitpid()` for a
  specific child restarts. Failing on `EINTR` kills a healthy cell — that
  is what the fork-storm barrier and the fork choreography used to do.
- **Wall-clock budgets scale** ("Test timeouts", the in-test budgets bullet):
  an `alarm()`, a deadline or a spin cap
  inside a `TEST()` goes through `mdbx_tst_timeout_scale()`, otherwise a
  slow-but-correct run turns into a false failure.
- **The soft runtime limit is a skip, not a kill** — the runtime-limit
  preamble of "Test timeouts" above.
- **A forked child of a multithreaded parent may die by SIGKILL that
  nothing in libmdbx or the unit sends** (seen on the macos cells; the same
  cell passed on the rerun): the fork-loop units retry such a child three
  times, and a unit's own watchdog kill is reported as a hang, never
  retried.
- **A synchronization primitive added to a test is checked on its unwind
  paths as well as its happy path**: a start-together gate turned a
  throwing thread creation into a hang of the whole test.
- **A test that emulates a crash does not pass through the library's close
  path after planting shared state**: `mdbx_env_close()` runs
  `rthc_drown()` → `lck_destroy()` and zeroes exactly the planted words —
  and it re-reads the planted state if the plant is not self-evident
  ([PR #675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)).

<!-- @anchor: tests-agents-md-word-width -->
## 11. Word width, alignment and crafted fixtures

- **Host-width legs are runtime, not `#if`.** A case that exists only on a
  32-bit (or only on a 64-bit) host is gated by a runtime
  `sizeof(size_t)`/`MDBX_WORDBITS` check mapped to `GTEST_SKIP` or to the
  other branch, so one source covers both legs and the win32/armeabi-v7a
  cells exercise the narrow one (the linux-m32 cell likewise, on the
  Linux carrier).
- **A host-width regression proves both legs**: the value is preserved
  where it fits and the case is refused cleanly where it does not. Assert
  the *exact* expected code (`EXPECT_EQ(MDBX_INCOMPATIBLE, rc)`), never
  "not success"/"some error" — a change that starts refusing for the wrong
  reason must break the test.
- **Crafted page images are 8-byte aligned** by construction
  (`union align8_u { uint64_t force_align; uint8_t bytes[MDBX_MAX_PAGESIZE]; }`):
  the engine casts the buffer to `page_t *` and peeks `uint64_t` fields
  through it, and a plain array is not guaranteed to be aligned.
- **The on-disk-format corpus** builds every page through the testing API
  (never a hand-written byte layout), keeps one case per reject branch
  listed in the file header, and self-checks the crafting constants against
  the live encoders (`pages2pv()` etc.) instead of hard-coding a constant
  with a duplicated rationale. It is format-dependent by nature: a format
  change revisits it in the same PR.
- **Needle and fixture buffers are caller-owned storage**: a helper that
  forms an `MDBX_val` from its own by-value parameter leaves the val
  pointing into the dead frame, and the call reads a garbage key/value. The
  caller owns the key/value buffers for the whole call and passes them by
  reference (observed as a dangling-key read in the crafted-meta tests,
  issue [#378](https://github.com/Mithril-mine/libmdbx/issues/378)).
- **Records loaded with MDBX_APPEND or MDBX_APPENDDUP must ascend as byte
  strings**: the library does not sort an append into place — it compares
  with the last key only and refuses a disordering insert with
  `MDBX_EKEYMISMATCH`, so a `v%u`
  series breaks at `v10` < `v9` — use leading zeroes (`v%03u`) or ordinary
  MDBX_UPSERT. An ASSERT inside a void helper returns from the helper only,
  so the test goes on with a partial table and the cascading
  NOTFOUND/ENODATA failures look like engine defects
  ([PR #736](https://github.com/Mithril-mine/libmdbx-devel/pull/736), closed without merge).
- **A test that emulates a torn meta read plants the window with a writer
  whose value changes at every commit**: repeating the put of an unchanged
  k/v pair does not reopen the window — the real-hardware validation on
  Apple M4 caught the first form of the writer
  ([issue #710](https://github.com/Mithril-mine/libmdbx-devel/issues/710),
  [comment 7466053608](https://github.com/Mithril-mine/libmdbx-devel/issues/710#issuecomment-7466053608)),
  and the changing-value writer is the form adopted with its red/green
  numbers (red 4 of 5 runs without the fix, green 8 of 8 with it;
  [comment 7466354743](https://github.com/Mithril-mine/libmdbx-devel/issues/710#issuecomment-7466354743)).
- **The baseline is real**: the corpus snapshots a genuinely committed meta
  page of a freshly created database as its positive control, so a
  silently broken crafting path fails the control case first.

<!-- @anchor: tests-agents-md-legacy-conversion -->
## 12. Converting a legacy unit to the gtest family

The staged rework converts plain-C characterizations into `add_ut()` units
(and moves them to their area); a conversion must not lose a check or a
case. The migration is complete ([#895](https://github.com/Mithril-mine/libmdbx-devel/issues/895),
the owner's decision of 2026-12-25): no plain-C unit remains under `tests/` —
`tests/ut/` holds none, and the eight former plain-C sources outside it
(`tests/probe-mdbx-multiple-iovlen.c` and the seven of `tests/special-builds/`)
are gtest units now. One subject translation unit stays C by necessity:
`tests/special-builds/c11-atomics-off/publication-gh0361.c` compiles the
seqlock publication pattern through the library's emulated atomic helpers,
which src/atomics-ops.h provides in C only (`#ifndef __cplusplus`), and a C++
reimplementation would be the forbidden simulacrum (§3) — the verdict is owned
by its gtest harness (`publication-gh0361.c++`). By the owner's exception some
units may still stay in C — at least one test of the C API does.

- **Fidelity is reviewable**: the number and the order of the check
  call-sites and their expected values are preserved, the case names map
  one-to-one, and the counter/bailout semantics survive (§10). Put the
  mapping in the commit message (`CHECK_TRUE` → `EXPECT_TRUE`, the counters
  kept, the bailout threshold unchanged) and diff the check sequences, not
  only the files.
  <!-- @anchor: tests-agents-md-fidelity-instruments -->
- **A dedup/refactor PR shows the fidelity instruments**: a pull request
  that moves assertions into shared helpers, or otherwise dedups or
  refactors the test logic, carries in its body the scripted per-TEST
  counts of the check call-sites (the `EXPECT_*`, `ASSERT_*`,
  `ADD_FAILURE`/`FAIL` families) unchanged: run
  [tests/ci/count_check_sites.py](ci/count_check_sites.py) on the base
  and on the head, and the before/after diff goes into the PR body — a
  count that does change is named and justified site by site. The
  before/after evidence carries the script's stderr census line (the
  `# files: ..., TEST bodies: ..., check-sites: ...` totals) next to the
  diff, so a test that silently vanishes from the scan (a TEST macro the
  script does not scan, e.g. a typed test) shows as a census mismatch
  instead of passing unnoticed. The same
  PR demonstrates a red check on a sample of the refactored tests: with
  the exercised behaviour broken — the library-side fix reverted, a
  probe fault armed, or the extracted helper's verdict inverted — a
  sampled test still fails (the §3 litmus survives the refactor). The
  script is an author instrument: the evidence lives in the PR body, it
  is not a CI gate.
- **The old `main()` disappears**: the setup becomes a helper called by
  each `TEST()`, the hygiene guards (§4) cover every `TEST()` that opens an
  environment, and the `debug_log` hijack and the `src/` inclusions go away
  in favour of the testing API (§8).
- **Registration follows the target family**: `add_ut()` plus the manifest
  entry under the CTest name, and the caller sets the labels with
  `set_tests_properties()` after the helper (the helper's own defaults are
  only the root label).
- **The coverage consequence is stated**: where the unit used to run (the
  old-standard cells) it now skips (§9) — say it in the PR body, or keep a
  plain-C twin.
- **A unit converted to the C++ API registers inside the MDBX_BUILD_CXX
  gate of tests/CMakeLists.txt**: everything registered above the gate is
  built and linked by the cells built without the C++ API — the Linux
  cxx-off cells and the Windows mscrt-off cells (`MDBX_WITHOUT_MSVC_CRT`
  forces `MDBX_BUILD_CXX` off) — and fails there with undefined references
  to `mdbx::env_managed::...`
  ([PR #821](https://github.com/Mithril-mine/libmdbx-devel/pull/821)).
- **Managed C++ objects are declared in their destruction order**: the
  `mdbx::env_managed` after the `txn_managed` bound to it — on a fatal
  ASSERT the destructors run in reverse declaration order, the env is
  closed under the live write transaction and the pending transaction
  destructor aborts a freed handle; the order of declarations is part of
  the test's correctness. A helper must not re-open an environment of its
  own behind the guard.

## 13. Documentation map (testing)

- [docs/engineering/testing-codex.md](../docs/engineering/testing-codex.md),
  [docs/engineering/testing-methodology.md](../docs/engineering/testing-methodology.md)
  (rules, methodology, the coverage map and its white spots),
  [docs/engineering/test-scenarios.md](../docs/engineering/test-scenarios.md) +
  [test-scenarios-codex.md](../docs/engineering/test-scenarios-codex.md) —
  scenario specs and their codex.
- [docs/engineering/test-durability-strategy.md](../docs/engineering/test-durability-strategy.md) —
  durability modes and speed-up transports for tests.
- [docs/engineering/testing-infra-design.md](../docs/engineering/testing-infra-design.md) —
  CI v2 infrastructure design (background).
- [docs/engineering/testing-infra-v3.md](../docs/engineering/testing-infra-v3.md) —
  CI v3 infrastructure (implemented): registry, addressing, orchestrator, profiles.
- [docs/engineering/ci-orchestrator-requirements.md](../docs/engineering/ci-orchestrator-requirements.md) —
  authoritative requirements & design of the ci-dispatch orchestrator
  (ORCH-*/INV-*); read before changing `tests/ci/orchestrate.py` or
  `ci-dispatch.yml`.
- [docs/engineering/probe-bus.md](../docs/engineering/probe-bus.md) — probe
  conventions.
- [AGENTS.md](../AGENTS.md), `@anchor:agents-md-interrelations` — a place of
  the library or a section of a document cited from the comment of a test or
  from a testing document is cited by an explicit code anchor (`@anchor:` and
  the slug; in a document the tag is an HTML comment right above the heading),
  never by a line or section number; the gate rejects a line number in a test
  comment (E_LINE_REF) and a numbered section reference to a document
  (E_SECTION_REF), the generated exports of the store stay excluded.

## 14. Pre-publish checklist (tests)

- the unit fails on the unfixed code and passes on the fixed one, and both
  host-width legs are proven (§9, §11); a test of the memory order takes its
  proof from the proven-native arm64 cells or, on the unprobed ones, from
  real hardware (§7);
- a dedup/refactor PR shows the scripted per-TEST check-site counts
  unchanged — the `tests/ci/count_check_sites.py` before/after diff in the
  PR body, any count change named and justified site by site (§12,
  `@anchor:tests-agents-md-fidelity-instruments`);
- a red check on a sample of the refactored tests is in the same PR body:
  with the exercised behaviour broken (the fix reverted, a probe fault
  armed, the helper's verdict inverted), a sampled test still fails
  (§3, §12);
- real library code, no simulacra, no `src/` inclusion outside the testing
  API (§3, §8);
- a test that reads a call's output buffers asserts that call (`ASSERT_*`,
  not `EXPECT_*`): a non-asserting check continues into the outputs of a
  failed call, which are undefined;
- hygiene guards on every `TEST()` that creates files; `hygiene-scan`
  green afterwards (§4);
- per-operation logging goes to a file collected by the failure artifacts,
  stdout carries only rare summary lines; nothing prints thousands of
  lines in the release configuration (§4);
- the manifest entry is present and the list stays sorted; in-test budgets
  are scaled (§6);
- the area/label placement is correct and `ctest -N -L '<label>'` shows the
  unit in the intended scope (§9);
- order-independent under `GTEST_SHUFFLE=1`, seeds printed and overridable
  (§10);
- `EINTR` retries on the blocking calls, `GTEST_SKIP()` with reasons (§10);
- the registration lists are free of orphans in both directions, and every
  moved path is updated in the comments, docs and lint pins (§2, §12);
- `ctest -R '<name>'`/`-L '<label>'` run locally on the exact final tree,
  and nothing is left behind in the build directory (§4);
- the ready-made machinery is used instead of hand-rolled logic, and the
  visible infrastructure improvements are carried out in the same work
  (§15).

## 15. The test machinery: use the ready-made primitives, and grow it — MANDATORY

The suite carries ready-made machinery around the tests. Every TEST uses
it instead of hand-rolling its own setup, cleanup, handle management,
timeouts or budget logic — and the machinery itself is a living part of
the suite: when a gap or a duplication becomes visible during the work,
it is extended and refactored as part of that work, not postponed.

- **A test reaches for the `mdbx::` wrappers first** (the owner's directive
  of 2026-11-29): a missing wrapper operation is filed into the C++ API, not
  hand-rolled in raw C inside the test; the C-API-pinning corpora (the issue
  corpus of C-level contracts, the crafted-format corpora) keep the C API
  deliberately, and the primitives stay two thin sets (the C-API RAII
  helpers and the wrapper-style fixtures).
- **Hygiene and handles** ([tests/support/env-guard.h++](support/env-guard.h++),
  [tests/support/lck-unwritable.h++](support/lck-unwritable.h++)):
  `env_files_guard` (the database-file cleanup on every exit path, §4).
  Never hand-roll `mdbx_env_delete()` calls or trailing closes. A unit owns
  its env/txn/cursor through the managed C++ API classes
  (`mdbx::env_managed`/`txn_managed`/`cursor_managed`,
  the constructor-with-parameters idiom), never through a hand-rolled owner
  of a raw handle (a guard struct, a `unique_ptr` with a closer, an `env_ptr`
  alias). The entry points without a C++ wrapper stay C calls on `handle()`;
  a site that cannot own a managed object — a forked child, a thread
  function, a handle left open on purpose, an open whose geometry the
  constructor would change, an open flag the parameters have no counterpart
  for, an environment created but never opened, a transaction that
  `mdbx_txn_rollback()` frees when its restart fails — keeps the C calls on
  a raw handle, the reason at the site. The units still opening their environment through the C API are
  tracked in
  [#818](https://github.com/Mithril-mine/libmdbx-devel/issues/818).
  `mdbx_tst::lck_unwritable` for the chmod-induction
  of the lck-less mode (saves and restores the lck file's mode; pair it
  with the behavioral engagement check `mdbx_env_info_ex().mi_numreaders
  == INT32_MAX`, for root bypasses the file permissions).
- **Data containers** (`mdbx::slice`, `mdbx::buffer<>`): minimize `std::string`
  and raw `MDBX_val` juggling in test code — a dangling `MDBX_val` off a
  temporary `std::string` is the live shape of the §11 caller-owned-storage
  trap, and the GCC 15 LTO `-Wstringop-overflow` false positives
  ([#1107](https://github.com/Mithril-mine/libmdbx-devel/issues/1107)) strike
  the `std::string`-using targets. Every rework of a test refactors the sites
  it touches to these types; the full sweep follows after the v0.15.1 release
  (the owner's direction, 2026-12-25).
- **Armed faults** ([tests/ut/probe-ctl.h++](ut/probe-ctl.h++)):
  `mdbx_tst::arm_fault()` arms a FAULT site with a code (a zero code arms
  without injecting - the fires count as hits), `mdbx_tst::site_hits()` reads a
  site's hits counter, `mdbx_tst::reset_counters()` zeroes them,
  `mdbx_tst::faults_guard` disarms the sites when the
  scope ends, a failed assertion included — an armed site that outlives its
  `TEST()` fires in the next unit of the merged binary (§2).
- **The busy-ladders' injection hooks** (`mdbx_tst_lck_inject_probe_err()`/
  `mdbx_tst_lck_inject_wait_err()`, beside `mdbx_tst_lck_poke_rdt_owner()`,
  the testing API): the next `count` liveness probes and waits of the FUTEX
  flavor's cold acquisition answer the chosen error - the ladder conditions
  of both the write-lock and the reader-table leg, without the probe-bus;
  an armed FAULT site of the same answer point overrides them (the bus
  stays the last word). The busy-ladders unit stays outside the
  `MDBX_PROBES` gate for this: its RO legs run on the hooks alone where the
  bus is not built in, while its write-lock legs are FAULT-driven and skip
  there. Named hole (§8.2/§9): no CI cell runs with `MDBX_PROBES=OFF`, so
  the hooks' no-probes leg is exercised by development builds alone.
  <!-- @anchor: tests-agents-md-dbi-holds -->
- **The dbi registry's hold injectors** (`mdbx_tst_dbi_fill_hold_arm()`/
  `mdbx_tst_dbi_rebind_hold_arm()` with their `hit`/`release` pairs, the
  testing API): the same one-shot arm/consume/spin-until-release shape as the
  lck op-hold, per environment - the next shared-slot fill freezes right
  after its baseline sequence read (the consult beside it in
  `tbl_setup_ifneed_shared()`, src/table.c) and the next `dbi_rebind()` right
  after its poison-window bump, so the regression unit lands the other
  actor's complete run inside the held window (the fill-vs-rebind
  deterministic legs of dbi-slot-clc-publication-gh1094). No flavor: the
  hooks are dev-only material under the dist-cutoff markers. Tier
  discipline (the owner's directive, the TST_RDT_JOURNAL pattern of
  src/logging_and_debug.h): a debug instrument gated by `MDBX_DEBUG` at the
  build level - at `MDBX_DEBUG > 0` the unarmed cost is one relaxed load and
  an untaken branch per fill/rebind call of the dev tree's cold paths (the
  CAS runs only when the load finds the arm), and the CHECKING tiers carry
  none of it: the injectors add no assert checks of their own. At
  `MDBX_DEBUG < 1` there are no traces in the executable code - no symbols,
  no state in `MDBX_env::tst_dbi_hold`, no call sites (the gates live in the
  `TST_DBI_FILL_HOLD_CONSULT`/`TST_DBI_REBIND_HOLD_CONSULT` macros of
  src/proto.h, no `#if` at the call sites), and the arm/hit/release trio
  answers `MDBX_ENOSYS` (the lck hooks' stub-family precedent). The units
  degrade to the unforced legs and stay green on them (the honest
  injectors-on/off leg marker in the run's log, the `# leg:` precedent of the
  slot journal): the forced fill-vs-rebind interleave exists only on the
  `MDBX_DEBUG > 0` builds - a declared property, not a coverage loss, and
  the unit registration stays ungated.
- **Descriptors, pipes, threads and children**
  ([tests/support/fd-guard.h++](support/fd-guard.h++),
  [tests/support/thread-guard.h++](support/thread-guard.h++),
  [tests/support/exit-code.h++](support/exit-code.h++),
  [tests/support/reaped-pid.h++](support/reaped-pid.h++); POSIX only):
  `mdbx_tst::fd_guard` for a descriptor, `mdbx_tst::pipes_guard<N>` for the
  pipes a test commands a child through (an end given away or closed by the
  test is dropped by `mdbx_tst::drop_fd()`, the rest is closed on every exit
  path), `mdbx_tst::xwrite()`/`mdbx_tst::xread()` for the bytes through them
  (one call, restarted on EINTR), `mdbx_tst::thread_releaser` to join the
  threads of a choreography on every exit path (or on request, before
  reading their final state), `mdbx_tst::child_guard`
  to kill and reap a forked child when the test leaves before its normal
  exit, and `mdbx_tst::reaped_foreign_pid()` for the pid of a reaped child
  that has never opened the database - the dead holder's word tests plant.
- **Per-operation logging** ([tests/support/log-file.h++](support/log-file.h++)):
  `unit_log_file` - the buffered per-unit record file of the §4 rule (lazy
  open, loud one-shot failure reports, no stdout substitution);
  `unit_engine_logger` (engine-log-file.h++) - the global engine logger
  routed into that file.
- **Runtime budget and timeouts** ([tests/support/timeout-skip.h++](support/timeout-skip.h++),
  [tests/ut/test-env.h++](ut/test-env.h++)):
  `MDBX_TST_TIMEOUT_SKIP()` (or the explicit
  `if (MDBX_GTEST_IS_EXECUTION_TIMEOUT()) { GTEST_SKIP() << ...; }` shape)
  immediately after the file guard when the body declares one (§4), else
  the first statement, at the top of every heavy
  `TEST()`/`TEST_F()`/`TEST_P()` body (a file-name declaration may precede
  the guard - the named-string form,
  https://github.com/Mithril-mine/libmdbx-devel/issues/1188), the
  `tests/test-timeouts.cmake` manifest entry (§6), and the
  `GTEST_RUNTIME_LIMIT` export at the registration site for the heavy
  binaries - through the test's `ENVIRONMENT` property, e.g.
  `set_property(TEST <name> APPEND PROPERTY ENVIRONMENT
  "GTEST_RUNTIME_LIMIT=<seconds>")` with the seconds being a fraction of
  the scaled ctest `TIMEOUT` (for example, 3/4). Set this property
  explicitly at each heavy test's registration; `add_ut()` does not
  export a runtime limit. The scheme, its dead-letter failure mode and the
  graceful truncation of the heavy loops are stated in "Test timeouts"
  above. On every scheduled scope (the coverage-honesty
  "budget-bearing scopes" rule) the whole scheme is off: the runners pin
  `-DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF` for the configure
  (`@anchor:gtest-runtime-limits-cmake-gate`) and export
  `MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1`, so these registration-site exports
  are inert there and a firing limiter fails instead of skipping
  (`@anchor:runtime-limiter-no-skip-enforcement`).
- **Availability preambles** ([tests/support/meta-alias-skip.h++](support/meta-alias-skip.h++)):
  `MDBX_TST_META_ALIAS_OPTION_SKIP()` at the top of a `TEST()` body pinned to the read-write
  meta alias (next to `MDBX_TST_TIMEOUT_SKIP()`), and
  `MDBX_TST_META_ALIAS_OPTION_PRESENT()` to gate only the alias-pinned assertions of a unit
  that must run in both transports - the option's value is read from `mdbx_build.options`,
  the only seam a prebuilt library exposes for its compile-time constants.
- **Scales and waits** ([tests/ut/test-env.h++](ut/test-env.h++)):
  `mdbx_tst_timeout_scale()` and `mdbx_tst_scaled_wait_seconds()` for the
  in-test budgets and waits - the scheme is in "Test timeouts" above (§6).
- **Checks** ([tests/support/check.h++](support/check.h++)):
  `MDBX_TST_CHECK()` in the `TEST()` body only - it expands into an
  `ASSERT_*`, which aborts the `TEST()` (in a helper it would only leave
  the helper, and in a bool-returning helper it does not compile);
  `mdbx_tst_expect_ok()` is its bool-returning form for the helper
  functions - it reports the failure and returns false, and the caller
  propagates the result to its own assertion. A C++ API call that must
  succeed - a commit, an abort, a close - is asserted with
  `ASSERT_NO_THROW` at the site, in the `TEST` body (`EXPECT_NO_THROW` in a
  non-void helper); a unit that leaves its environment fatal or in use on
  purpose says so where it does not assert the close. The code of a
  throwing call is taken through `mdbx_tst_rc_of()` of
  [tests/support/check.h++](support/check.h++) only where it carries
  information: compared with a value other than `MDBX_SUCCESS`, or
  guarding a failure branch.
- **Build machinery** (the helpers of [cmake/testing.cmake](../cmake/testing.cmake)):
  `add_gtest()`/`add_ut()`, `add_gtest_merged()`/`add_gtest_unit()` (the
  merged clusters and the per-suite CTest entries, issue
  [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656)), the
  `tests/test-timeouts.cmake` manifest, `mdbx_add_pch_anchor()` (the
  precompiled-header anchors; the anchor carries no link libraries - its
  consumers link the library themselves). A new test never hand-writes
  its own CTest registration, timeout or PCH plumbing.

- **Refactor and grow - always, not "someday"**: as soon as a rework of
  the tests makes an improvement of the machinery visible (a duplicated
  setup or teardown, a shared environment or table set, a new reusable
  guard or check, a heavy test the budget machinery should cover), that
  improvement is part of the same work: the shared code is extracted into
  `tests/support/` (or the CMake helpers), the consumers are switched,
  and the scenario keeps its assertions. A per-file hack that a second
  user would copy is the failure mode this rule exists to prevent.
- **New primitives land in `tests/support/`** with the same care as the
  library sources: documented, minimal, reused by at least the
  introducing test, and referenced here so the next author finds them.
- Litmus: if a new test hand-rolls something that `tests/support/` (or a
  CMake helper) already provides, or a change leaves an obviously
  reusable piece duplicated in place, the review flags it and the work is
  not done.
- **A new `tests/support/*.h++` leaf compiles standalone**: the shared test
  PCH masks an unlisted include, and the leaf included first by another TU
  breaks the build ([PR #912](https://github.com/Mithril-mine/libmdbx-devel/pull/912)).
- **The test PCH anchored at the repository root does not inherit the `-D`
  of the tests directory**: Clang repeats the command-line `-D` on top of
  the PCH — a definition that matters for the PCH's own headers is given
  to the PCH anchor as well (`cmake/testing.cmake`).
- **Un-hiding a function removes its `static`**: the rule itself stays in
  the root [AGENTS.md](../AGENTS.md) ("Module interfaces") — on the test
  side it is enforced by the `tests/ci/check-internal-static.py` lint (the
  `hygiene` ctest label, issue
  https://github.com/Mithril-mine/libmdbx-devel/issues/753).

<!-- @anchor: framework-parent-death-cascade -->
### The parent-death cascade of the framework's spawned processes

Every process the framework spawns dies with its parent. On POSIX the death
is the per-link `PR_SET_PDEATHSIG` SIGKILL: every fork child arms its own
through `arm_parent_death_signal(expected_parent)`
(tests/support/parent-death.h++, the leaf shared by the framework and the
units) at its start — the fork children arm as their first work, the fork.c++
run entry after its fork-depth bookkeeping. The arming sites are
the actor fork child of `osal_actor_start()` (osal-unix.c++), the deep fork
child and the run entry of fork.c++; the fork clears the setting, so every
link of the fork chain carries its own arming and the chain covers
transitively. The expected-parent race probe closes the fork-to-prctl
window: a parent that died first can never fire the signal, and the orphan
`_exit`s with `EXIT_SUCCESS` silently — nothing failed and the code is
unobservable, for the mismatch means the parent is dead. The prctl refusal
is loud: a fixed literal to stderr and `_exit(EXIT_FAILURE)` — a
seccomp-filtered environment must not void the cure silently (issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1262). Only Linux
carries the signal facility: on the other POSIX targets the probe answers at
its arming-moment check alone, and a parent's death after it stays
uncovered — a declared residual. On Windows the death is the actors' job of
osal-windows.c++ (`actors_job()`): `osal_actor_start()` assigns every actor
to it by `AssignProcessToJobObject()` at the suspended start, the job
carries `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, the
handle is not inheritable and is never closed — the OS terminates every
member, the actors' own children included, when the overlord dies however it
dies.

The cascade stops at the overlord upward: the overlord (`mdbx_test`) does
not arm, so a death above it — the ctest hard `TIMEOUT`, the runner — is not
propagated to it; what dies with it is what it spawned. The regression unit
`parent-death-cascade` (tests/ut/api/, the `ut.api` selftest area, standalone
by the fork/self-exec rule of §2) pins the Linux cascade — the orphaned
grandchild reaped by the SIGKILL, the race-probe refusal on a foreign
expected_parent and the Windows job's kill-on-close through the local API;
the framework's own actor-spawn arming is exercised by the framework cells on
both platforms.
