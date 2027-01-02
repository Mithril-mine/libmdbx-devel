# Build, Configuration & Testing

> Part of the [Skynet project index](README.md).
> How this repository is built (CMake, GNU Make, Conan), the key options, the CI matrix,
> the **testing infrastructure** in depth (`mdbx_test`, `tests/stochastic.sh`,
> `tests/battery-tmux.sh`, GNUmakefile test targets, CTest) and the **amalgamation process**
> (`make dist`, `dist-cutoff` markers, alloy) — both areas are central for the upcoming work
> (test rework incl. possible GoogleTest integration, refactoring). Facts verified against sources.

---

## 1. Overview

| Method | Entry point | Status |
| --- | --- | --- |
| CMake | `CMakeLists.txt` (root) | **Primary/recommended**, incl. Windows (MSVC/MinGW), macOS, Android/iOS (toolchain files), HarmonyOS |
| GNU Make | `GNUmakefile` via `Makefile` thunk | Legacy but supported; GNU Make >= 3.81 + bash |
| Conan | `conanfile.py` | Packaging recipe (package name `mdbx`) |

## 2. CMake build

### 2.1 Source-layout detection

`CMakeLists.txt` distinguishes two layouts by probing for files:

- **Amalgamated** (`MDBX_AMALGAMATED_SOURCE=TRUE`): single-file distribution at root
  (`mdbx.c`, `mdbx.c++`, `mdbx.h`, `mdbx-internals.h`, `config.h.in`, tool sources...).
  **This repo is not in this layout.**
- **Development** (`FALSE`): requires `.git` + full `src/` tree (`MDBX_SOURCE_DIR=src`) +
  `tests/CMakeLists.txt`. **Current state.**

Anything else → `FATAL_ERROR "The set of libmdbx source code files is incomplete!"`.

### 2.2 Versions & reproducibility

- `include(cmake/utils.cmake)` + `semver_provide(MDBX ...)` derive version from git tags;
  `MDBX_BUILD_METADATA` appends extra metadata.
- `MDBX_BUILD_TIMESTAMP` (default `$SOURCE_DATE_EPOCH` else now). Reproducible builds:
  `cmake -DMDBX_BUILD_TIMESTAMP:STRING=unknown` or `make MDBX_BUILD_TIMESTAMP=unknown`.

### 2.3 Project/subproject modes

- Subdirectory use (`PROJECT_NAME` defined) without `MDBX_FORCE_BUILD_AS_MAIN_PROJECT` →
  SUBPROJECT mode (`MDBX_MANAGE_BUILD_FLAGS_DEFAULT=OFF`).
- Else main-project mode (`MDBX_MANAGE_BUILD_FLAGS_DEFAULT=ON`, full option control).

### 2.4 Key CMake options (verified)

| Option | Default | Meaning |
| --- | --- | --- |
| `MDBX_FORCE_BUILD_AS_MAIN_PROJECT` | OFF | Full control even as subdirectory |
| `MDBX_ENABLE_TESTS` | `${BUILD_TESTING}` | Build tests (`include(CTest)`) |
| `MDBX_BUILD_EXAMPLES` | `${MDBX_AMALGAMATED_SOURCE}` | Build the examples with the tests: ON in the amalgamated sources (the dist gate runs them as an extra control level), OFF for the development builds by default |
| `MDBX_BUILD_CXX` | ON if C++11+ | Build C++ API |
| `MDBX_BUILD_TOOLS` | ON (OFF on iOS) | Build `mdbx_chk/copy/drop/dump/load/stat/defrag` |
| `MDBX_BUILD_SHARED_LIBRARY` | platform | Shared vs static; `mdbx-static` naming logic (`@anchor:cmake-mdbx-static-output-name`) |
| `MDBX_MANAGE_BUILD_FLAGS` | per mode | libmdbx manages its own flags |
| `MDBX_WITHOUT_MSVC_CRT` | OFF | No MSVC CRT dependency |
| `MDBX_CHECKING` | 2 (DEBUG) / 0 else | Internal checking level (-1..3); gates `CHECKS0/1/2` |
| `MDBX_DEBUG` | 1 (DEBUG) / 0 else | Debug logging level (-1..3) |
| `MDBX_FORCE_ASSERTIONS` | — | Forces `MDBX_CHECKING=2` |
| `MDBX_AVOID_MSYNC` | ON (WIN32) / OFF | Use flush-type sync instead of msync |
| `MDBX_META_RW_ALIAS` | ON | Commit the metas of a writable non-WRITEMAP environment through a read-write alias of the meta pages: one buffered write of a meta page less per commit against the option-off two-write `pwrite()` protocol (a write-through one on the Windows exclusive fastpath), at the cost of the wild-write protection (the process holds a writable view of the metas), plus two failure-mode costs (a failed alias reattach or re-placement retires the alias: an ERROR is logged and the environment degrades to the two-write pwrite() transport; a system-placed alias can cap further raises); see the `meta-rw-alias` lemma of `libmdbx-invariants/verification-catalog.md` |
| `MDBX_META_RW_GUARD` | ON (only under `MDBX_META_RW_ALIAS`) | Places the read-write meta alias inside a guarded span of inaccessible pages; a debugging aid (pinned OFF when `MDBX_META_RW_ALIAS` is OFF) |
| `MDBX_OUTPUT_DIR` | build dir | Binary output directory |
| `MDBX_ALLOY_BUILD` | ON for non-DEBUG | Single-object ("alloy") build of the dev tree |
| `ENABLE_ASAN` / `ENABLE_UBSAN` / `ENABLE_MEMCHECK` | — | Sanitizer switches (used by make targets and CI); an `ENABLE_MEMCHECK` build (the memcheck flavor of the test suite) also caps the default geometry upper bound of fresh environments to a modest 512 MiB instead of the RAM-derived value (~19 GB): under Valgrind's `--track-origins=yes` every env open/close flips the permissions of the whole mapping, a ~48x tax per scenario ([issue #1092](https://github.com/Mithril-mine/libmdbx-devel/issues/1092), `reasonable_db_maxsize()`). Builds without `ENABLE_MEMCHECK` are unaffected |
| `MDBX_PROBES` | OFF | probe-bus (mdbx-probes): controllable probe-sites + fault injection for tests; dev-only, code lives inside `dist-cutoff` + `#if MDBX_PROBES`. See `docs/engineering/probe-bus.md` |
| `MDBX_NATIVE_SEH`, `MDBX_USE_MINCORE`, `MDBX_NEED_LIBATOMIC` | platform | Platform auto-setup |

C/C++ standards: C11 default (C99 fallback for old MSVC, C23 if available); C++
23→20→17→14→11 chain. Stored in `MDBX_C_STANDARD`/`MDBX_CXX_STANDARD`.

### 2.5 Targets

Library `mdbx`/`mdbx-static`; tools `mdbx_chk/copy/drop/dump/load/stat/defrag`; examples
`mdbx_legacy_example`/`mdbx_modern_example`; test framework binary `mdbx_test`; per-test
executables (see §6).

## 3. GNU Make build (legacy)

`Makefile` forwards targets to `GNUmakefile`. `make options`/`make help` list variables/targets.
`check_buildflags_tag` forces rebuild when `MDBX_BUILD_FLAGS` change (stored in `@buildflags.tag`).

| Target | Meaning |
| --- | --- |
| `all` | libs + tools |
| `lib` / `lib-static` / `lib-shared` | library only |
| `tools` / `tools-static` | tools (`.static`, `.static-lto` variants) |
| `check` | smoke + amalgamation/install check (`DESTDIR=@check-install`, `-Werror=dev`); a recursive sequential run: `clean` → `smoke-assertion ninja-assertions dist install test ctest test-doxygen` — so `clean` never races with the builds under `make -j` |
| `smoke`, `smoke-singleprocess`, `smoke-fault`, `smoke-assertion`, `smoke-memcheck` | fast scenarios (§6.4) |
| `test`, `test-assertion`/`test-assertions`, `test-singleprocess`, `test-long`, `test-ci`, `test-ci-extra` | scenarios (§6.4) |
| `test-asan`, `test-ubsan`, `test-leak`, `test-memcheck` | sanitizer/valgrind (§6.4) |
| `build-stochastic` | build `mdbx_test` + libs |
| `ctest` | `cmake-build` (ninja) + `ctest --parallel $(CTEST_JOBS) --schedule-random` (default 4) |
| `run-ut` | run example binaries as smoke |
| `check-posix-locking-{sysv,1988,2001,2008}` | `MDBX_BUILD_OPTIONS += -DMDBX_LOCKING=5/1988/2001/2008` + `check` |
| `bench*` | ioarena benchmarks (couple/triplet/quartet) |
| `cross-gcc`, `cross-qemu`, `gcc-analyzer`, `reformat`, `doxygen`, `release-assets` | QA/analysis/docs/release |

Variables: `CC/CXX`, `CFLAGS_EXTRA`, `MDBX_DEBUG`, `MDBX_CHECKING`, `MDBX_BUILD_OPTIONS`
(e.g. `-DMDBX_CHECKING=2 -DMDBX_DEBUG=0 -DMDBX_FORCE_ASSERTIONS=1 -DMDBX_DEBUG_SPILLING=1`),
`GNUMAKE_EXTRA_CMAKE` (the extra CMake args the make-driven scheduled jobs forward into every
configure), `MDBX_BUILD_TIMESTAMP`, `MDBX_BUILD_CXX` (default YES), `MDBX_BUILD_METADATA`,
`MDBX_SMOKE_EXTRA` (extra args for `mdbx_test` in smoke targets), `DESTDIR`, `prefix`, `suffix`,
`TEST_DB`, `TEST_LOG`, `TEST_ITER`.

Auto-probing: C standard (gnu11), C++ standard chain, per-OS linker flags (`uname2ldflags`/
`uname2libs`: `-lrt -latomic` Linux, `-lntdll -lwinmm` Windows, `-lkstat -lrt` Solaris), shared
lib suffix (so/dylib/dll). `TEST_ITER` (repeat count): 7 locally, 3 under CI, 2 on macOS/Windows.
`TEST_DB`/`TEST_LOG` live in `/dev/shm` (or `/tmp`), or `pwd` under CI.

## 4. Conan packaging

`conanfile.py` (`required_conan_version >= 2.7`, `name='mdbx'`, `revision_mode='scm'`,
`no_copy_source=True`, `test_type='explicit'`, `build_policy='missing'`). ~40 `mdbx.*` options
mirroring `options.h`: `locking`, `cacheline_size`, `enable_bigfoot`, `enable_dbi_lockfree`,
`enable_dbi_sparse`, `enable_pgop_stat`, `enable_profgc`, `env_checkpid`, `force_assertions`,
`mmap_*`, `trust_rtc`, `txn_checkowner`, `avoid_msync`, `build_cxx`, `build_tools`,
`disable_validation`, `without_msvc_crt`, `64bit_atomic`, `64bit_cas`, `apple.speed_insteadof_durability`.

## 5. CI

### 5.1 SourceCraft (`.sourcecraft/ci.yaml`) — primary CI

Triggers: push on the three workflow names; daily cron `42 3 * * *`.

Global env: `MDBX_BUILD_OPTIONS=-DMDBX_CHECKING=2 -DMDBX_DEBUG=0 -DMDBX_FORCE_ASSERTIONS=1 -DMDBX_DEBUG_SPILLING=1`

| Workflow | Compiler | Config | `CI_MAKE_TARGET` | C++ API |
| --- | --- | --- | --- | --- |
| `ci-linux-debug-gcc` | gcc/g++ | `-DCMAKE_BUILD_TYPE=Devel -DMDBX_BUILD_CXX:BOOL=OFF` | `smoke` | OFF |
| `ci-linux-debug-clang` | clang/clang++ | `-DCMAKE_BUILD_TYPE=MinSizeRel -DMDBX_BUILD_CXX:BOOL=ON` | `test` | ON |
| `ci-linux-release-spilling` | clang/clang++ | `-DCMAKE_BUILD_TYPE=RelWithDebInfo` | `check` | default |

Cube image `dh-mirror.gitverse.ru/jakoch/cpp-devbox:forky-latest`, max 30m, script
`CC=... CXX=... test*/ci/ci.sh "<cfg1>|<cfg2>"` (performs several configure+build rounds).

### 5.2 GitHub Actions (`.github/workflows/`)

`ci-linux.yml`, `ci-macos.yml`, `ci-windows.yml`, `ci-android.yml` — platform gates
over the Infra v3 cell registry (`tests/ci/config.json`, fast scope).
`ci-dispatch.yml` — change-addressed push gate + nightly full profile.
`ci-probes.yml` — probe-bus (MDBX_PROBES) runs.
`ci-linux-control.yml` — the nightly control cell (schedule cron `42 0 * * *` + `workflow_dispatch`): one strictly-sequential run of `make check`, `test-ubsan`, `test-asan` and the C++11 `test-assertion`, its own concurrency group.
`ci-macos-stochastic.yml` — the nightly `make test-stochastic` leg on `macos-latest` (schedule cron `47 0 * * *` + `workflow_dispatch`): brew bash >= 4.3 installed so the script's darwin leg runs for real, its own concurrency group.

---

## 6. Testing — in depth

> **Verification levels**: for day-to-day work use the 7-level escalation model defined in
> [`skills/superpowers/verification-before-completion/SKILL.md`](../../skills/superpowers/verification-before-completion/SKILL.md):
> L1 = the specific test; L1-x = that test rebuilt under ASAN/UBSAN/MEMCHECK; L2 = full `ctest`
> (3–7 min); L3 = `make check` (5–10 min, incl. amalgamation); L4 = + `test-ubsan`/`test-asan`
> (10–30 min); L5 = + `test-memcheck` (30–90 min); L6 = `stochastic.sh` with a context-chosen
> option set and iteration count; L7 = human-controlled extended testing (`battery-tmux.sh` etc.).

The testing stack has four layers:

1. **`mdbx_test`** — the big stochastic test framework (CLI utility).
2. **`tests/stochastic.sh`** — orchestrator that sweeps parameters/modes and calls `mdbx_test`
   in a loop, verifying each DB with `mdbx_chk`.
3. **`tests/battery-tmux.sh`** — parallel runner of several `stochastic.sh` instances in tmux.
4. **Small C/C++ tests** — `tests/ut/` (areas: `api|cursor|cxx|dbi|details|env|gc|txn|issues`,
   layout с TASK-36 C2), plus a few `mdbx_test` scenarios wired into CTest.

### 6.1 `mdbx_test` — the stochastic test framework

Built from `tests/framework/*.c++` (plus `osal-unix.c++`/`osal-windows.c++`) into `mdbx_test`;
compiled with `-DMDBX_BUILD_TEST=1 -DMDBX_BUILD_CXX=1`, linked against libmdbx and `-lm`
(GNUmakefile) or via CMake target (tests/framework/CMakeLists.txt). Scenario modules:
`hill`, `deadread`, `deadwrite`, `forkread`/`forkwrite` (non-Windows), `jitter`, `try`, `copy`,
`append`, `ttl`, `nested`, plus the **`basic`** meta-case. Key generators in `keygen.c++`
(`keygen.split/width/mesh/rotate/offset/case`, cases: random/dashes/custom). `actor_testcase`
enum and status mapping in `config.h++`.

Options (verified from `main.c++`; `--option` or `--option=value`):

| Group | Options |
| --- | --- |
| Run control | `--duration NN[s|m|h]`, `--nops NN`, `--timeout NN`, `--delay NN`, `--wait4ops NN` / `--no-wait4ops`, `--repeat NN`, `--threads NN`, `--failfast`, `--dump-config`, `--loglevel LEVEL` |
| Database | `--pathname PATH`, `--pagesize N`, `--size-upper-upto N`, `--shrink-threshold N`, `--growth-step N`, `--max-readers N`, `--max-tables N`, `--drop`, `--cleanup-before`/`--cleanup-after`/`--dont-cleanup-after`, `--ignore-dbfull` |
| Table shape | `--table=+/-key.integer,+/-data.multi,+/-data.fixed,+/-data.integer`, `--keylen[.min/.max]`, `--datalen[.min/.max]` (`rnd`), `--keygen.*`, `--prng-seed N` |
| Mode flags | `--mode=+/-writemap,+/-lifo,+/-nosync-safe,+/-nosync-utterly,+/-nometasync,+/-nostickythreads,+/-perturb,+/-nomeminit,+/-nordead,+/-validation` (comma list) |
| Batches | `--batch.read N`, `--batch.write N` |
| Special | `--speculum`, `--random-writemap`, `--random-treeopts`, `--geometry-jitter`/`--no-...`, `--defrag-jitter`, `--progress`, `--console=no`, `--inject-writefault N`, `--case NAME` |
| Testcase selectors | `basic`, `--hill`, `--jitter`, `--dead.reader`, `--dead.writer`, `--try`, `--copy`, `--append`, `--ttl`, `--nested`, `--fork.reader`, `--fork.writer` |

`--speculum` enables a second, independent in-memory model to cross-check CRUD results
(used for small `--nops`/`--batch.write` runs).

`--timeout NN` bounds the whole run from the overlord's main thread (no worker threads,
see `main.c++`): multi-actor runs are always overlord-driven, and a single-actor run with
`--timeout` is routed through the same overlord->child scheme so the parent can enforce the
deadline. A single-actor run WITHOUT `--timeout` keeps the classic in-process "singlemode"
path (no fork), which is required for QEMU/cross-compiled runs; such runs have no internal
deadline and rely on the outer CTest timeout only.

### 6.2 `tests/stochastic.sh` — parameter-sweep orchestrator (798 lines)

Flow: parse options → platform prep → RAM estimation → (optionally) `make mdbx_test mdbx_chk`
→ build caseset → iterate nops/batch ladder → run probes (each probe = `mdbx_test` + `mdbx_chk`
on the DB and its online copy) → report/fail.

Options: `--multi` (default; multi-process cases) / `--single` (nested/hill/append/ttl/copy for
QEMU) / `--nested|--hill|--append|--ttl` (single case); `--with-valgrind`, `--with-gdb`,
`--skip-make`; `--from NN`, `--upto NN`, `--repeat NN`, `--rounds NN`, `--loops NN`;
`--probe-duration NN[s|m|h]`, `--whole-duration NN[s|m|h|d]`, `--delay NN`; `--dir PATH`,
`--db-upto-mb NN`, `--db-upto-gb NN`, `--no-geometry-jitter`, `--pagesize min|max|NN`,
`--numa NODE`, `--dont-check-ram-size`, `--extra`, `--taillog`, `--report-depth`, `--small`,
`--help`.

Details worth knowing:

- RAM budgeting: DB ≤ `(ram_avail − 1234) / 4` MB (comment explains dirty-page accumulation +
  online copy), capped by `--db-upto-mb`; skippable with `--dont-check-ram-size`.
  Exports `MALLOC_CHECK_=7 MALLOC_PERTURB_=42`; sets Linux `core_pattern=core.%E.%s.%p`.
- Logging: full probe log compressed via `lz4`/`gzip` (`--taillog` dumps tail on failure);
  `tee -i -p` for pipe safety; `SIGPIPE` ignored.
- Caseset generation: for every bitmask over `options=(perturb nomeminit nordead writemap lifo
  nostickythreads validation)` (or `(writemap lifo nostickythreads)` without `--extra`), the
  mode string is `bits2options` (each `+opt`/`-opt`, comma-joined) plus a cycling syncmode from
  `("", +nosync-safe, +nosync-utterly, +nometasync)`. For each combo: table configurations
  (`int-key w/o-dups`, `int-key with-dups`, `int-key int-data`, `w/o-dups`, `with-dups`,
  `int-key fixdups`, `fixdups`) across splits 30, 24, 16, (10 only with `--extra`), 4.
- Probe command: `mdbx_test [--duration=Ns] [--speculum] --random-writemap=no --ignore-dbfull
  --repeat=$REPEAT --pathname=$DIR/long.db --cleanup-after=no --geometry-jitter=yes
  --prng-seed=$seed --pagesize=$PAGESIZE --size-upper-upto=${db_size_mb}M <case-args>
  --nops=$nops --batch.write=$wbatch <case>`; then `mdbx_chk long.db` (+ `long.db-copy`).
- Iteration: nops ladder `10 33 100 333 1000 ... 1e9` (×10/3), each with
  `wbatch=nops/7+1` then repeatedly `/7` while `nops/wbatch ≤ 1000`; `--speculum` when
  `nops ≤ 1000`. `--small` iterates wbatch instead. `--loops` bounds outer loops,
  `--rounds` repeats each nops/wbatch round with a fresh `--prng-seed`.
- Under GDB: wraps `mdbx_test`/`mdbx_chk` with `gdb --init-command=tests/.gdbinit
  --command=tests/with.gdb --return-child-result`.

### 6.3 `tests/battery-tmux.sh` — parallel stochastic batteries

Base command: `stochastic.sh --skip-make --db-upto-gb 32`, workdir prefix `/dev/shm/mdbxtest-`.
Creates tmux session `mdbx` (first window `htop`), then for each `page-size ∈ {min, 4k, max}` ×
`from ∈ {1, 30000}` × `n ∈ {0..3}` spawns windows/splits running
`stochastic.sh --delay $((n*7)) --page-size $ps --from $from --dir $PREFIX...`; an `--extra`
variant uses `--delay $((3+n*7))`. If multiple NUMA nodes exist, commands cycle through
`--numa <node>` (`numactl --membind/--cpunodebind`). Attaches to the session at the end.

### 6.4 GNUmakefile test targets (non-amalgamated section)

`TEST_TARGETS = ctest mdbx_legacy_example mdbx_modern_example test-stochastic`;
`test: $(TEST_TARGETS)`; `build-test: cmake-build build-stochastic`.

| Target | What it does |
| --- | --- |
| `smoke` | 2× `mdbx_test --duration 100 --table=+data.integer --keygen.split=29 --datalen.min=min --datalen.max=max --progress --console=no --repeat=$TEST_ITER --pathname=$TEST_DB --dont-cleanup-after $MDBX_SMOKE_EXTRA basic` — first default mode, second `--mode=-writemap,-nosync-safe,-lifo`; log gzipped, `tail -n 99`; then `mdbx_chk -vvn` on DB and copy |
| `smoke-singleprocess` | `--hill` (repeat 42), `--copy` (repeat 2), `--nested` (repeat 42, `--mode=-writemap,-nosync-safe,-lifo`) + `mdbx_chk -vvn` |
| `smoke-fault` | `mdbx_test --duration 300 --inject-writefault=42 --dump-config basic` expecting a fault, then `mdbx_chk -vvnw` (repair mode) |
| `smoke-assertion`/`test-assertion` | same as smoke/test with `MDBX_CHECKING=2` |
| `smoke-ubsan`/`test-ubsan` | `CFLAGS_EXTRA += -DENABLE_UBSAN -Ofast -fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all`, `MDBX_CHECKING=2`, `CMAKE_OPT` ENABLE_UBSAN=ON |
| `smoke-asan`/`test-asan` | `CFLAGS_EXTRA += -Os -fsanitize=address`, `MDBX_CHECKING=2`, ENABLE_ASAN=ON |
| `test-leak` | re-run `test-stochastic` with `CFLAGS_EXTRA="-fsanitize=leak"` |
| `smoke-memcheck`/`test-memcheck` | `VALGRIND=valgrind --trace-children=yes --log-file=valgrind-%p.log --leak-check=full --track-origins=yes --read-var-info=yes --error-exitcode=42 --suppressions=valgrind.supp`; `CFLAGS_EXTRA=-Ofast -DENABLE_MEMCHECK`, `MDBX_CHECKING=1`; `test-memcheck` also runs `stochastic.sh --with-valgrind --loops 2 --db-upto-mb 256 --skip-make` |
| `test-stochastic` | `tests/stochastic.sh --whole-duration 600 --probe-duration 60 --dont-check-ram-size --loops 2 --db-upto-mb 256 --skip-make --taillog` |
| `test-long` | `tests/stochastic.sh --loops 42 --db-upto-mb 1024 --extra --skip-make --taillog` (weeks) |
| `test-singleprocess` | `tests/stochastic.sh --single --loops 2 --whole-duration 600 --probe-duration 60 --dont-check-ram-size --db-upto-mb 256 --skip-make --taillog` |
| `test-ci-config` | `validate-config.py check-structure`, `check-coverage`, then `python3 -m pytest tests/ci -q` — the checks of the `validate-config` job of `ci-dispatch`; needs pytest |
| `test-ci` | `test-ci-config`, then the loop: `check smoke-singleprocess smoke-fault smoke-memcheck test-leak test-asan test-ubsan test-singleprocess test-memcheck` |
| `test-ci-extra` | `test-ci` + `cross-gcc` + `cross-qemu` |
| `check` | recursive sequential: `clean` → `smoke-assertion ninja-assertions dist install test ctest test-doxygen` with `DESTDIR=@check-install` |

Sanitizer env defaults: `ASAN_OPTIONS=log_path=asan.log:poison_history_size=42:abort_on_error=1:disable_coredump=0`,
`UBSAN_OPTIONS=log_path=ubsan.log:print_stacktrace=1:abort_on_error=1` — `abort_on_error=1` routes a
sanitizer failure through `abort()`, so the core-dump capture gets the core, and the ASan-specific
`disable_coredump=0` keeps ASan's own default (lowering `RLIMIT_CORE` itself: to 1 on Linux, 0
elsewhere) from suppressing it.
Valgrind suppressions file: `valgrind.supp`.

Core dumps: the crash-prone test targets prepend `CORE_DUMP_ENV` (GNUmakefile) — `RLIMIT_CORE`
unlimited and, when the caller has not provided one, a fresh `@tmp/cores/<flavor>/<target>` directory
exported as `MDBX_TEST_COREDIR`, the stale cores wiped before the run. The system `core_pattern` is
touched only where it is owned: on CI by `tests/ci/enable-core-dumps.sh` (which also proves the
capture with a crash probe), and `tests/stochastic.sh` honours a preset `MDBX_TEST_COREDIR` instead
of rewriting the pattern mid-run; on a local machine `tests/stochastic.sh` sets its own relative
pattern when the variable is unset, so a run under a pipe handler (apport, systemd-coredump) keeps
its cores wherever the handler puts them. The make-layer targets themselves never touch the pattern:
the kernel puts a local core wherever the system pattern says (the test process's cwd, or the
handler's storage), and the prepared `MDBX_TEST_COREDIR` directory serves those who point the
pattern at it themselves. A red run's cores are collected size-capped — 5 newest by
mtime, 256MB per file, 1GB total, gzipped (`tests/ci/collect-core-dumps.sh`) — and uploaded as the
`cores-<cell>-<run-id>` artifacts. The memcheck (Valgrind) and qemu cross flavors stay outside the
set: no usable core of a synthetic guest exists.

### 6.5 CTest integration (`tests/CMakeLists.txt`, `tests/ut/issues/CMakeLists.txt`)

- The single registration helper is `add_ut(name, SOURCE, ...)` — a thin
  wrapper over `add_gtest` with `PREFIX t_` (cmake/testing.cmake): it builds
  the `t_<name>` target and registers the CTest entry named `<name>`, a bare
  slug in kebab-case, e.g. target `t_open-stderr-quiet-gh0535` → ctest
  `open-stderr-quiet-gh0535`. The units merged into a cluster (issue [#656](https://github.com/Mithril-mine/libmdbx-devel/issues/656))
  share the cluster's `t_issues-*`/`t_<area>-*` target, while the CTest
  entries keep their slugs. The former `add_simple_test`/`add_extra_test`
  helpers (the `te_`/`extra_`/`ut_` target prefixes) are removed.
- Registered unit tests — `tests/ut/<area>/` (areas: `api`, `cursor`, `cxx`,
  `dbi`, `details`, `env`, `gc`, `txn`, `issues`), e.g. `upsert-alldups`,
  `dupfix-addodd`, `rkl` (details), `global-init` (api), `cursor-closing`,
  `doubtless-positioning`, `distance-scroll-distribute` (cursor),
  `dbi-nested-txn` (dbi, UNIX), `rename-dbi`, `nested-drop-abort`,
  `early-close-dbi`, `maindb-ordinal`, `dupfix-multiple` (dbi),
  `crunched-delete`, `reverse-insertions` (txn), `hex-base64-base58` (api);
  C++ ones (when `MDBX_BUILD_CXX`) and long `TIMEOUT 10800`. Every test
  carries the root label `ut` + the area label
  (`ut.api|cxx|details|env|dbi|txn|cursor|gc|issues`) — selection via
  `tests/select-tests.sh`.
- A unit that uses the C++ API (`mdbx.h++`) is registered inside the
  `MDBX_BUILD_CXX` gate of `tests/CMakeLists.txt`: the CI cells built with
  `MDBX_BUILD_CXX=OFF` (the Linux `cxx-off` and the Windows `mscrt-off`
  ones) build and link everything registered above it without the C++ API.
- Framework-based CTest scenarios (mdbx_test): the quick chain `smoke-basic`
  (`--duration 100 --pathname=smoke.db --dont-cleanup-after basic`) →
  `smoke-writemap` (the no-writemap, no-lifo variant over the same DB) →
  `smoke-chk` (`mdbx_chk -vvn`), `smoke-chk-copy` → `smoke-cleanup`
  (the `t_cleanup-tool` fixture cleanup); the fault-injection `smoke-fault`
  chain; the single-process `smoke-sp-*` and `smoke-t1-*` chains; and the
  long scenarios `smoke-long` (`--duration=5m`) with `smoke-long-chk`,
  `smoke-long-chk-copy`, `smoke-long-copy-asis` (`mdbx_copy -f`),
  `smoke-long-copy-compactify` (`mdbx_copy -f -c`); `dupsort-writemap`
  (`--mode=+writemap --table=+data.fixed --keygen.split=29 --datalen=rnd`)
  + chk/cleanup tests; `uniq-nested` (`--mode=-writemap,-nosync-safe,-lifo`)
  + chk/cleanup tests.

### 6.6 Shared test-env object and the gtest PCH (`cmake/testing.cmake`)

Two build-time optimisations keep the ~120 single-TU gtest binaries cheap to build:

- **`mdbx_test_env` OBJECT library** — `tests/ut/test-env.c++` (the single
  `ci_runtime_limiter` instance and the CI-only CRT popup suppressor) is compiled
  **once** and its object is placed on the link line of every gtest target via
  `$<TARGET_OBJECTS:mdbx_test_env>`. An OBJECT (not STATIC) library is used
  deliberately: its object always reaches the link line, so the linker cannot drop
  it from binaries that never reference the limiter (which would silently disable
  the popup suppression). Verify with `nm <test-binary> | grep ci_runtime_limiter`.
- **`mdbx_test_pch` shared PCH** — `tests/ut/pch.h++` (GoogleTest via `test-env.h++`
  + the common standard headers) is precompiled once into the `mdbx_test_pch`
  anchor library, and every gtest target reuses it through
  `target_precompile_headers(<target> REUSE_FROM mdbx_test_pch)` (applied by the
  `ut_apply_pch()` macro inside `add_gtest()`). Saves ~1 s per TU. Notes:
  - Gated on CMake ≥ 3.16 (`REUSE_FROM`); on older CMake `ut_apply_pch()` is a
    no-op, so the project's 3.12 minimum is untouched and call sites need no branch.
  - GCC validates a reused PCH against the compile options of the consumer, so
    the anchor mirrors the gtest targets' standard, include dirs and `-fPIE`
    (`POSITION_INDEPENDENT_CODE OFF` + explicit `-fPIE`, because a static library
    would default to `-fPIC` and GCC rejects a PIC/PIE-mismatched PCH under
    `-Werror`).
  - Compile definitions are not compared at all, and the compilers part ways there
    (the GCC manual, *Precompiled Headers*; the record of `MDBX_GCOV_FLUSH` in
    `cmake/compiler.cmake`). Clang keeps the PCH of a consumer that carries a
    definition the anchor lacks and replays that `-D` after the macros of the
    headers inside the PCH. GCC refuses the PCH when the definition affects it —
    "not used because `X' is defined", an error under `-Werror` — and keeps it when
    no header of the PCH refers to it (the per-target `MDBX_PROBES` ones). So a
    definition that a header of the PCH branches on is given to the anchor as well
    (`MDBX_TEST_EXPECT_LOCKING`, the expected locking flavor of the cells that
    declare it), or no consumer that carries it can reuse the PCH: GCC refuses it, and
    Clang fails the build on the redefinition of the header's fallback define.
  - `mdbx.h` / `mdbx.h++` **are** in the PCH: since the issue [#519](https://github.com/Mithril-mine/libmdbx-devel/issues/519) stage
    reworks no test includes the library internals — the white-box access
    goes through the testing API (`tests/api.{h,c}`), so the macro collisions
    (e.g. `MDBX_DEPRECATED`) that once kept the public headers out of the
    PCH are gone.
  - The `mdbx_test` framework and the other non-gtest binaries do not use
    the PCH.
  - The PCH masks a missing include: a gtest TU that uses the C++ layer
    (`mdbx::`) without an explicit `#include "mdbx.h++"` compiles only
    because the shared PCH carries the header, and no CI configuration
    builds the tests without the PCH — neither CI nor a review sees it.
    To check a unit: take its compile command from `compile_commands.json`,
    drop the PCH bits (the forced include of the PCH header and the
    `.gch`/`.pch` use), add `-fsyntax-only` (`/Zs` with cl) — a missing
    include shows up.

### 6.7 Per AGENTS.md rules

- Build with CMake, test with CTest.
- Build and test at least on **Linux and Windows**.

The working commands of `AGENTS.md` (`@anchor:agents-md-build-ci`; §9.1
points here):

```sh
cmake -G Ninja -S . -B @cmake-ninja-build -DMDBX_ENABLE_TESTS=ON -DCMAKE_BUILD_TYPE=Debug \
  -DINTERPROCEDURAL_OPTIMIZATION=OFF -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
cmake --build @cmake-ninja-build
B=@cmake-ninja-build
```

**Segmented test execution** — select a scope (`ctest -N -L '<label>'` lists
it) instead of running the whole corpus for a routine change:

```sh
ctest --test-dir $B -j 4 --output-on-failure -L 'ut\.' -LE 'ut\.heavy|chk'   # the fast unit scope
ctest --test-dir $B -j 4 -L 'ut\.cxx'                                         # one area: api cxx dbi txn cursor gc env details issues tools durability
ctest --test-dir $B -R '^txn-dataops$'                                        # one unit; an issue regression is <slug>-ghNNNN, a tool's golden run golden-<tool>
tests/select-tests.sh --base <remote>/<branch>                                # changed paths -> the ctest -L line (printed; the default base is the repository default branch)
ctest --test-dir $B -L hygiene                                                # leftovers scan and testing-API lint: after the corpus, never alongside it
```

```sh
tests/ci/check-clang-format.sh                       # tracked C/C++ vs .clang-format (`make reformat` applies it)
tests/ci/check-testing-api.py                        # testing-API pins, the sanctioned src/ inclusions and the unit-name export check
tests/ci/check-internal-static.py                    # no static definition behind an MDBX_INTERNAL declaration (src/**)
python3 skynet/MCP-shared-graph-memory/tools/scan_anchors.py --check . --no-out   # anchor tags and references (§8.7)
python3 tests/ci/validate-config.py check-structure  # CI cell registry; then with check-coverage
make test-doxygen                                    # strict audit of the public-header Doxygen comments (doxygen >= 1.18)
make check                                           # clean, smoke+assertions, dist, install, test, ctest, doxygen
make test-asan && make test-ubsan                    # sanitizers; make test-memcheck for Valgrind
```

### 6.8 Test-time budget rules (owner strategy, Kaizen 2026-09-21/22)

Tests and CI dominate the schedule (>90% of wall time); every check must be as
fast and as targeted as possible.

- **LTO is forbidden in test builds unless explicitly required.** With LTO each
  test re-optimizes the whole library separately (hours). LTO applies only to
  the library/tools; test configurations must be built without LTO by default.
  Configure test build dirs with `-DINTERPROCEDURAL_OPTIMIZATION=OFF`
  (the option defaults ON for non-Debug builds); keep LTO ON only for
  release/library/tools builds that explicitly require it.
- **ccache is mandatory for test/re-iterative builds** (owner policy + TASK-23
  research, 2026-09-23): `mdbx.c` is one giant TU, so every fresh build-dir or
  worktree rebuild pays minutes of compilation per config. Wire the compiler
  launcher into every test-build configure step:
  `-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`,
  with a SHARED cache: `export CCACHE_DIR=${SKYNET_ROOT}/.skynet/ccache`
  (all pool nooks share one cache; host: `apt-get install -y ccache`).
  Cache policy (owner, 2026-09-23): `max_size = 5.0G` (LRU-like eviction —
  "new displaces old" at the cap) + `max_age = 30d` in
  `~/.config/ccache/ccache.conf`; `cache_dir` points at the shared dir.
  CI runners: install ccache + `actions/cache` keyed on compiler+flags+config.
- **Adding a unit test does not justify running long stochastic `mdbx_test`
  iterations** — only build + launch sanity of `mdbx_test` (it is stochastic,
  seeded from `date+%s+RANDOM`; a fixed `--prng-seed` gives a reproducible
  per-actor sequence). Use bounded `--nops`, fixed seeds, tiered smoke
  T1/T2/T3 (`make smoke-t1/t2/t3`): T1 seconds / deterministic, T2 medium,
  T3 long — milestone/nightly only.
- **Addressability** — run only the subset intersecting the change:
  `tests/select-tests.sh` maps changed paths → CTest labels
  (see "Segmented test execution"); do NOT blindly run everything.
- **Disk hygiene is part of the build/test process** (owner, 2026-09-24):
  heavy intermediates (`golden-*`, `repro-*`, `<task>-build`, `fixNN-*`) MUST be
  created in the scanned temp area (`.skynet/tmp`, idempotently recreated) and
  NOT in bare `/tmp` or worktrees — `tools/tmp-gc.sh` reclaims them there
  (idle>2h; it also sweeps `/tmp/golden-* /tmp/repro-* /*-build /tmp/fixNN-*`).
  A full disk stalls the whole swarm (retro E6), so a build/test creating big
  artifacts must expect later GC removal: never leave the final result only in
  temp. `df` + `.skynet/health.json` (disk metric; emergency tmp-gc at <2GB
  free) are part of every health report.
- The full catalog of slow-build/test causes is tracked in BACKLOG B21–B33
  (LTO, gtest network fetch, fresh build-dirs/ccache, Debug-in-routine,
  full-length mdbx_test, mdbx_chk in every ctest, durable-sync, serial ctest,
  no impact-selection, duplicate runs, session races, full ctest on CMakeLists
  edits, test-artifact collisions).
- Validation matrices in REPORTS carry wall-clock (`build 4m12s / test 38s`)
  so duration trends stay visible.

---

## 7. Amalgamation (`make dist`) — how the "clean & flat" sources are produced

Since 2026 the project is distributed as **amalgamated single-file sources** (like SQLite):
`dist/` contains a flat set of files with no internal dependencies beyond the OS, no tests, no
internal docs. `make dist` (in this dev repo) generates `dist/` and the source tarball
`libmdbx-sources-<version>.tar.gz`. This matters for test-tooling integration (e.g. GoogleTest):
everything that must not ship in the amalgamated package is kept out via **`dist-cutoff`
markers** or by simply not being listed in `DIST_SRC`/`DIST_EXTRA`.

### 7.1 The `dist-cutoff` markers

Regions between `dist-cutoff-begin` and `dist-cutoff-end` are **deleted** when the file is
refined for `dist/`. Four comment syntaxes are recognized (see the `dist-extra-rule`
target of `GNUmakefile`):

| Syntax | Used in |
| --- | --- |
| `#> dist-cutoff-begin` … `#< dist-cutoff-end` | shell/make/python style: `GNUmakefile`, `Makefile`, `CMakeLists.txt`, `cmake/*.cmake`, `conanfile.py`, `tests/ci/ci.sh`-style scripts |
| `// > dist-cutoff-begin` … `// < dist-cutoff-end` | C/C++ line comments: `mdbx.h`, `mdbx++/*.h++` (wraps `#pragma once`, `namespace mdbx {`, header guards) |
| `/* > dist-cutoff-begin */` … `/* < dist-cutoff-end */` | block comments (covered for future use) |
| `<!-- dist-cutoff-begin -->` … `<!-- dist-cutoff-end -->` | HTML/XML comments: `README.md` (dev-only banner, stochastic-test notes) |

Concrete examples found by scan: `README.md` (dev banner inside `<!-- dist-cutoff-begin -->`…`<!-- dist-cutoff-end -->`, stochastic notes),
`GNUmakefile` (help text for dev-only targets, amalgamated-vs-dev conditional branches,
`TEST_TARGETS`/`build-stochastic`, ALLOY/dist rules), `CMakeLists.txt` (the whole
development-layout `elseif` branch, tests/examples wiring, `MDBX_ALLOY_BUILD` block),
`cmake/utils.cmake` (git-version machinery), `cmake/compiler.cmake`, `conanfile.py`
(`Git` import, `fetch_versioninfo_from_git`), `mdbx.h` (`MDBX_AMALGAMATED_SOURCE` 1→0 toggle),
`mdbx++/*.h++` (every header's `#pragma once` + `namespace mdbx {`/`}`).

Strip recipes apply to every source that carries markers, including the raw-C concatenation
recipe of `mdbx.c` (see §7.5) and `mdbx-internals.h` — so dev-only blocks such as the
probe-bus implementation in `src/logging_and_debug.c` / `src/osal/osal.h` never reach `dist/`.
The only probe leftovers in `dist/` are the `DEV_ASSERT[_T] → CHECK0` fallbacks and no-op
`MPROBE_*` macros required for the amalgamated build.

### 7.2 `dist` target chain

```
dist: tags @dist-checked.tag libmdbx-sources-<version>.tar.gz
@dist-checked.tag: (all dist artifacts)  → verify: copy dist/ → @dist-check → make all check ninja-assertions
%.tar.gz/.xz/.bz2/.zip/.zpaq: @dist-checked.tag → package $(DIST_SRC) $(DIST_EXTRA)
```

- `tags`: `git fetch --tags --force` (version info required).
- `@dist-checked.tag`: greps that `define xMDBX_ALLOY` did not absorb `MDBX_BUILD_SOURCERY`
  (sed correctness check), greps the amalgamated output for the dev-only tst identifiers
  (`mdbx_tst_`, `_tst_`, both letter cases — a leak fails the target with the match list), then **builds and tests
  a standalone copy** `@dist-check` (`make -C @dist-check all check ninja-assertions`) — this
  guarantees the amalgamated output is self-sufficient before packaging.
- `check` target also depends on `dist`, so a full `make check` exercises amalgamation too.
- `release-assets` additionally verifies the tree is at a clean annotated `v*` tag.

### 7.3 `DIST_SRC` / `DIST_EXTRA` — what ships

```
DIST_SRC  := mdbx.h mdbx.h++ mdbx.c mdbx.c++ mdbx_<tool>.c (chk,copy,drop,dump,load,stat,defrag)
             mdbx-internals.h mdbx-wingetopt.h
DIST_EXTRA:= LICENSE NOTICE COPYRIGHT README.md TODO.md CMakeLists.txt GNUmakefile Makefile ChangeLog.md
             VERSION.json config.h.in ntdll.def windows-safeseh-{masm,yasm}.asm windows-safeseh.obj
             valgrind.supp conanfile.py man1/* cmake/{compiler,profile,utils}.cmake
             examples/** (textbook examples c/, c++, common/, config-store/, c/pcrf/, example-mdbx.*,
             sample-bdb.txt, CMakeLists.txt, README.md)
             docs/textbook/{en,ru}/** (both textbook localizations)
```

NOT shipped: `tests/**` (framework, ut, issues, scripts), `src/**` except the tool
sources inlined into `mdbx_<tool>.c`, internal docs (`docs/engineering/`, `docs/textbook` except
the shipped `en/`+`ru/`), `.github/`, `.sourcecraft/`, `.codeassistant/`, `skynet/`.
`mdbx.h` is generated via `dist-extra-rule` (cutoff removal) — **note**: the dev
`mdbx.h` must stay valid after cutoff deletion, and the `MDBX_AMALGAMATED_SOURCE` value flips
from 0 to 1 in the shipped copy (`mdbx.h` `@anchor:mdbx-h-amalgamated-source-flip`).

### 7.4 The alloy mechanism

- `src/alloy.c` defines `#define xMDBX_ALLOY 1` and `#include`s **all** `src/*.c` in order
  (api-*, audit, chk, …, walk, windows-import). In `essentials.h`, `xMDBX_ALLOY` turns
  `MDBX_INTERNAL` into `static` — that is how the single translation unit keeps internal
  linkage.
- Regular GNUmake/CMake dev builds compile `src/alloy.c` directly for the library objects
  (`mdbx-static.o`/`mdbx-dylib.o` depend on `src/alloy.c $(ALLOY_DEPS)`), i.e. the dev tree
  itself is built as one alloyed TU; CMake option `MDBX_ALLOY_BUILD` controls this
  (OFF for DEBUG builds → per-module objects).
- `ALLOY_DEPS = git ls-files src/ | grep -v '/tools' -v '/man'` — all engine sources.

### 7.5 Sed-based inlining pipeline (GNUmakefile rules)

| Artifact | Production rule (essence) |
| --- | --- |
| `dist/@tmp-amalgam.inc` | `src/amalgam.in` with version placeholders (`@MDBX_GIT_DESCRIBE@`, `@MDBX_GIT_TIMESTAMP@`) — the banner prepended to every amalgamated file |
| `dist/mdbx-internals.h` | `src/alloy.c` minus `#include` lines + `#define MDBX_BUILD_SOURCERY <sha256(src/version.c)>_<version>`; then `essentials.h` with `preface.h`, `osal.h`, `options.h`, `atomics-types.h`, `layout-dxb.h`, `layout-lck.h`, `logging_and_debug.h`, `utils.h`, `pnl.h` inlined at their `#include` markers (sed `r`); then strip `#include "..."`, `#pragma once`, `clang-format off/on`, `*INDENT-O*`; drop `///` doxygen lines; prepend banner |
| `dist/@tmp-squashed.inc` | `internals.h` with all its module headers inlined (`atomics-ops, proto, rkl, txl, unaligned, comparators, cogs, cursor, dbi, dml, dpl, gc, lck, meta, node, page-iov, page-ops, spill, sort, rthc, walk, windows-import`); `#include "essentials.h"` rewritten to `@INCLUDE "mdbx-internals.h"`; same stripping |
| `dist/mdbx.c` | squashed + every `src/*.c` except `alloy.c` + `src/version.c`; `debug-begin.h`/`debug-end.h` inlined at markers; includes stripped; banner |
| `dist/mdbx.h` | `dist-extra-rule` on dev `mdbx.h` (cutoff removal + version subs) |
| `dist/mdbx.h++` | dev `mdbx.h++` with all `mdbx++/{begin,decl_*,impl_*,end}.h++` inlined at include markers; `#include "../mdbx.h"` → `@INCLUDE "mdbx.h"`; explicit `/dist-cutoff-begin/,/dist-cutoff-end/d` (loose marker match, because `// >` syntax); remaining includes stripped |
| `dist/mdbx.c++` | squashed minus the `#ifndef __cplusplus` guard + `src/mdbx.c++`; `#include "../mdbx.h++"` → `@INCLUDE "mdbx.h++"` |
| `dist/mdbx_<tool>.c` | `src/tools/<tool>.c` with `essentials.h`→`mdbx-internals.h`, `wingetopt.h`→`mdbx-wingetopt.h`; `#define xMDBX_ALLOY` removed (tools keep external linkage semantics); banner |
| `dist/mdbx-wingetopt.h` | `src/tools/wingetopt.{h,c}` concatenated, includes stripped |
| `dist/VERSION.json` | generated JSON (`git_describe`, `git_timestamp`, `git_tree`, `git_commit`, `semver`) |
| `dist/config.h.in`, `dist/man1/mdbx_*.1`, `dist/.clang-format-ignore`, ntdll/safeseh assets | refined/copied as appropriate |

The `#include "..."` stripping works because every include that must survive is rewritten to
`@INCLUDE "..."` first, then restored after deletion — leaving only the intended
cross-file includes (`mdbx.h`, `mdbx.h++`, `mdbx-internals.h`).

### 7.6 Implications for adding GoogleTest / other test dependencies

- Tests already live exclusively under `tests/`, which is **not** part of `DIST_SRC`/
  `DIST_EXTRA`; a GTest-based suite added there will not leak into `dist/` by construction.
- Any new CMake hooks for tests must be placed inside `dist-cutoff` regions (or guarded by
  `NOT MDBX_AMALGAMATED_SOURCE`) so the amalgamated `CMakeLists.txt` stays free of them —
  exactly like the existing `MDBX_ENABLE_TESTS`/`add_subdirectory(tests)` wiring.
- `GNUmakefile` additions for GTest targets must also be inside `#> dist-cutoff-begin` …
  `#< dist-cutoff-end` (pattern: `TEST_TARGETS += test-stochastic`).
- New repo files that should ship in the amalgamated package must be added to `DIST_EXTRA`
  (and pass the standalone `@dist-check` build); everything else is excluded automatically.
- If GTest is fetched/bundled, prefer locating it under `tests/` (e.g. `tests/third_party/`)
  and marking it with the same cutoff conventions if any build file must reference it.

---

## 8. Reproducibility & containers

- Set `MDBX_BUILD_TIMESTAMP` (§2.2). Toolchain must also be reproducible.
- Containers: single physical copy of mapped pages; shared PID namespace (`--pid=host`);
  libmdbx/libc/pthreads versions must match host/containers (compare `mdbx_chk -V` options
  string). WSL1 unsupported (returns `ENOLCK`).

## 9. Common gotchas

- Non-GNU `make` (BSD) fails; use `gmake`.
- macOS: needs GNU sed/tar (`brew install bash make cmake ninja gnu-sed gnu-tar`).
- Windows: MSVC 2019+ recommended; MinGW 10.2+; `-DMDBX_WITHOUT_MSVC_CRT:BOOL=ON` drops CRT deps.
- `MDBX_CHECKING`/`MDBX_DEBUG` gate the internal `CHECKS0/1/2` and logging (see
  [`structure.md`](structure.md) §2.7).
- The framework tests are **stochastic**: a fix must survive `test-stochastic` (and ideally a
  `test-long`/battery run) plus the deterministic `ut/` regressions in CTest.
- `make dist` requires git tags present and a clean-enough tree for `@dist-checked.tag`;
  amending `DIST_SRC`/`DIST_EXTRA` or moving a file in/out of `dist-cutoff` regions changes
  the shipped artifact set.
- GCC 11's ASan runtime deadlocks a child forked while another thread
  allocates (the default gcc of Ubuntu 22.04): the fork-loop unit
  `fork-mutex-child-gh0324` hangs and fails after 15 s, the library is not
  involved — ASan runs use `CC=gcc-13 CXX=g++-13`
  ([issue #702](https://github.com/Mithril-mine/libmdbx-devel/issues/702)).
  <!-- @anchor: gcc-stringop-overflow-troika-store -->
- GCC 15's `-Wstringop-overflow` fires on the deliberate whole-`troika_t` store of a `meta_tap()`
  result through an out-pointer: after inlining the `mdbx_env_close_ex() => env_sync() =>
  dxb_sync_locked()` chain the size analysis models the destination as its 1-byte first member
  `fsm` and reports the whole-struct store as an overflow, while every caller passes a full-size
  object (the build completes, nothing is wrong at runtime). The house cure: land the result in a
  local `const troika_t` first and copy from it (`dxb_sync_locked()` in `src/dxb.c`). The same
  pointer-shape stores in `meta_should_retry()` (`src/meta.c`) and in `env_info_snap()` reached by
  `mdbx_env_info_ex()` (`src/api-env.c`) and by `env_chk()` (`src/chk.c`), and the same whole-object
  stores in `env_sync()` (`src/env.c`), `meta_wipe_steady()` (`src/meta.c`), `basal_start_locked()`
  (`src/txn-basal.c`), `mdbx_env_set_geometry()` (`src/api-env.c`) warn nowhere today — do not
  widen without evidence ([issue #937](https://github.com/Mithril-mine/libmdbx-devel/issues/937)).
  <!-- @anchor: cold-helper-lto-maybe-uninitialized -->
- A `__cold` engine helper that stores its out-parameter on some of its
  paths only breeds a false `-Werror=maybe-uninitialized` at its caller in
  the LTO builds of the library and the tools: a `__cold` callee stays
  outlined (the `__cold__` attribute marks the call edge unlikely and keeps
  the callee outlined in the LTO builds; the `__optimize("Os")` clause
  covers only legacy clang builds that lack the attribute), the return
  stays opaque to the interprocedural analysis, and a success path whose
  store the analysis cannot see looks like a use of an unwritten value. The
  test builds carry no LTO, so only the dist/release builds see it —
  observed on the dist (linux) cell of
  [PR #943](https://github.com/Mithril-mine/libmdbx-devel/pull/943); prove
  such a change by building the tools with LTO (a build directory with
  `-DINTERPROCEDURAL_OPTIMIZATION=ON`, the tools targets) — a bare local
  build shows the warning, with `CI=true` or a manual `-Werror` it is the
  error the dist cell saw.
- Units merged into a cluster target carry their per-target settings (compile definitions,
  link options, `if(TARGET ...)` blocks) to the merged target: CMake silently evaluates a
  consumed target's block to false and nothing fails.
- The house `STATIC_ASSERT` expands to a statement valid only in C: a header
  that C++ translation units include carries no file-scope `STATIC_ASSERT` —
  it broke the build that way
  ([PR #675](https://github.com/Mithril-mine/libmdbx-devel/pull/675)).
