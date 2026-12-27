#!/usr/bin/env python3
# Infra v3 single-cell runner (Python). Replaces the former bash+cygpath
# wrapper: native path handling on Windows and POSIX alike, no shell quoting /
# escape pitfalls, same logic locally and in CI (codex C5).
#
# Usage:
#   tests/ci/run-cell.py <cell-id> [--scope fast|full] [--build-dir <dir>]
#
# Parses tests/ci/config.json, configures+builds+tests exactly one "cell"
# (a build configuration mirrored from the legacy workflow matrices). Pure
# CMake/CTest, no ci.sh. Mirrors the legacy invocation: cmake is run from the
# build dir with a RELATIVE source path (".."), never -S/-B with absolute
# paths (that combination breaks MSVC/MinGW toolchain detection on GitHub
# hosted Windows runners).
#
# Exit codes:
#   0  success (or build_only cell built OK)
#   1  build/test failure, or a failed install step (the registry `install`
#      argv lists run before the configure; any failure - including the
#      executable not being found - fails the cell here, and the cells
#      without the field pay nothing)
#   2  unknown cell id / usage error
#
# Env knobs:
#   RUN_CELL_EXTRA_CMAKE  extra CMake args for the configure step (policy
#                         flags like -DINTERPROCEDURAL_OPTIMIZATION=OFF)
#   CI_CTEST_TIMEOUT      ctest per-test timeout override (default 600)
#   CI_NIGHTLY            "1" on the nightly runs: no runtime-limit budget is
#                         exported (the units run to completion - the
#                         SKIP-mechanics policy of issue
#                         https://github.com/Mithril-mine/libmdbx-devel/issues/1160),
#                         MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1 is exported instead
#                         (a residual runtime-limit skip fails), the per-unit
#                         budget exports are pinned off in the configure via
#                         -DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF, and
#                         GTEST_SHUFFLE=1 rides along
#   CI_SCHEDULED          "1" on the other scheduled scopes (the weekly
#                         coverage export, a full-scope dispatch - issue
#                         https://github.com/Mithril-mine/libmdbx-devel/issues/1279):
#                         the same no-skip semantics as CI_NIGHTLY, the
#                         shuffle enablement excluded; a dispatch at the
#                         default fast scope does NOT set it - the operator
#                         asked for the quick scope, push/PR-like, and the
#                         budgets stay
#   GTEST_RUNTIME_LIMIT   relative in-test soft deadline in seconds (default
#                         CI_CTEST_TIMEOUT-60), see tests/ut/test-env.h++;
#                         exported on the budget-bearing runs only (push/PR
#                         CI and fast-scope dispatches - tests/AGENTS.md, the
#                         coverage-honesty rule)
#   GTEST_RUNTIME_DEADLINE absolute in-test deadline in UTC epoch seconds;
#                         passed through when set, so a whole parallel run can
#                         share one stop instant (the earliest of the two wins);
#                         exported on the budget-bearing runs only

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
REGISTRY = REPO_ROOT / "tests" / "ci" / "config.json"


def expand_vars(text: str, env: dict) -> str:
    """Expand ${NAME} placeholders against the current environment."""

    def repl(match):
        return env.get(match.group(1), "")

    return re.sub(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}", repl, text)


def parse_registry(cell_id: str) -> dict:
    if not REGISTRY.is_file():
        print(f"error: registry not found: {REGISTRY}", file=sys.stderr)
        sys.exit(2)
    cfg = json.loads(REGISTRY.read_text(encoding="utf-8"))
    for cell in cfg["cells"]:
        if cell["id"] == cell_id:
            return cell
    print(f"error: unknown cell id '{cell_id}' (see tests/ci/config.json)", file=sys.stderr)
    sys.exit(2)


def normalize_path_component(component: str) -> str:
    """Convert a POSIX-style path like /c/mingw64/bin to Windows form when
    running on native Windows. The registry stores the legacy git-bash PATH
    entries verbatim; without this, native Windows tools cannot see them."""
    if os.name == "nt":
        match = re.match(r"^/([a-zA-Z])(/.*)?$", component)
        if match:
            return f"{match.group(1).upper()}:{match.group(2) or '/'}"
    return component


def join_path_list(value: str) -> str:
    """Registry PATH values use POSIX ':' separators regardless of platform;
    re-join with the native separator after normalizing each component."""
    components = [normalize_path_component(p) for p in value.split(":") if p]
    return os.pathsep.join(components)


def run_emulator_tests(cell, build_dir, scope) -> int:
    """Run the cross-compiled Android test binaries on a booted emulator (B5).

    Expected to be invoked from CI after the emulator boot step
    (tests/ci/android-emulator-boot.sh, the device is already booted); pushes
    the binaries into /data/local/tmp/mdbx
    and replays the quick-smoke scenarios through `adb shell`, recording
    per-test metrics the same way the ctest path does.
    """
    import shutil
    import time

    if not shutil.which("adb"):
        print("error: 'adb' not found in PATH (Android platform-tools required)",
              file=sys.stderr)
        return 2

    def locate(name):
        for sub in ("", "Release/", "Debug/"):
            path = Path(build_dir) / (sub + name)
            if path.is_file():
                return path
        return None

    mdbx_test = locate("mdbx_test")
    mdbx_chk = locate("mdbx_chk")
    if mdbx_test is None:
        print("error: mdbx_test binary not found in the build dir", file=sys.stderr)
        return 1

    def adb(args):
        return run(["adb", *args])

    started_ns = time.time_ns()
    # The CI emulator action already waited for boot; this is a cheap guard
    # against a wedged adb transport, not a substitute for boot completion.
    for _ in range(30):
        probe = run(["adb", "get-state"], capture=True)
        if probe.returncode == 0 and probe.stdout.strip() == "device":
            break
        time.sleep(2)
    else:
        print("error: no Android device online (adb get-state timed out)",
              file=sys.stderr)
        return 1

    remote_dir = "/data/local/tmp/mdbx"
    if adb(["shell", f"mkdir -p {remote_dir}"]) != 0:
        print("error: adb shell mkdir failed", file=sys.stderr)
        return 1
    binaries = [str(mdbx_test)]
    if mdbx_chk:
        binaries.append(str(mdbx_chk))
    if adb(["push", *binaries, remote_dir]) != 0:
        print("error: adb push failed", file=sys.stderr)
        return 1
    chmod_cmd = f"chmod 755 {remote_dir}/mdbx_test"
    if mdbx_chk:
        chmod_cmd += f" {remote_dir}/mdbx_chk"
    if adb(["shell", chmod_cmd]) != 0:
        print("error: adb chmod failed", file=sys.stderr)
        return 1

    # Quick-smoke replay (mirrors tests/CMakeLists.txt smoke-basic/smoke-chk,
    # tuned down for the emulator: shorter duration, repeat=2, bounded timeout).
    smoke = [
        "./mdbx_test", "--duration=60", "--table=+data.integer", "--keygen.split=29",
        "--datalen.min=min", "--datalen.max=max", "--progress", "--console=no",
        "--mode=+nosync-safe", "--repeat=2", "--timeout=300",
        "--pathname=smoke.db", "--dont-cleanup-after", "basic",
    ]
    scenarios = [("smoke-basic", smoke)]
    if mdbx_chk:
        scenarios.append(("smoke-chk", ["./mdbx_chk", "-vvn", "smoke.db"]))

    per_test = []
    rc_final = 0
    for name, cmd in scenarios:
        start = time.time_ns()
        rc = adb(["shell", f"cd {remote_dir} && " + " ".join(cmd)])
        sec = round((time.time_ns() - start) / 1e9, 3)
        status = "Passed" if rc == 0 else "Failed"
        per_test.append({"test": name, "status": status, "sec": sec})
        print(f"==> {name}: {status} ({sec}s)")
        if rc != 0:
            rc_final = rc

    elapsed_ms = (time.time_ns() - started_ns) // 1_000_000
    write_metrics(build_dir, cell["id"], scope, rc_final, elapsed_ms, per_test)
    if rc_final != 0:
        print(f"==> cell {cell['id']} FAILED on emulator (rc={rc_final})",
              file=sys.stderr)
    return rc_final


def run(argv, cwd=None, env=None, capture=False):
    display = " ".join(str(a) for a in argv)
    if cwd is not None:
        display = f"(cd {cwd} && {display})"
    print(f"==> {display}")
    result = subprocess.run([str(a) for a in argv], cwd=cwd, env=env,
                            capture_output=capture, text=True)
    if capture:
        return result
    return result.returncode


def semaphore_sets() -> dict[str, str]:
    """The kernel semaphore sets from ipcs(1), as a mapping of the semid to
    its key; empty when ipcs(1) is unavailable (the guard is for the Linux
    lock-sysv cells)."""
    result = run(["ipcs", "-s"], capture=True)
    if result.returncode != 0:
        if shutil.which("ipcs"):
            # ipcs(1) present but failing: the cell would run unguarded, so
            # the blind spot stays visible in the log.
            print("==> WARNING: ipcs(1) failed, the kernel semaphore-set leak guard is disabled",
                  file=sys.stderr)
        return {}
    sets = {}
    for line in result.stdout.splitlines():
        if line.startswith("0x"):
            key, semid = line.split()[:2]
            sets[semid] = key
    return sets


def main() -> int:
    parser = argparse.ArgumentParser(description="Infra v3 single-cell runner")
    parser.add_argument("cell", help="registry cell id (tests/ci/config.json)")
    parser.add_argument("--scope", choices=("fast", "fast+hygiene", "full"), default="fast",
                        help="ctest scope: fast (smoke-t1|ut.*|hygiene minus heavy) or full; "
                             "fast+hygiene is a deprecated alias of fast")
    parser.add_argument("--build-dir", default=None,
                        help="build directory (default @ci-cmake-build/<cell>)")
    args = parser.parse_args()

    cell = parse_registry(args.cell)
    started_ns = time_ns()
    # The scheduled-scope markers travel the channel the plumbing already has:
    # the platform schedules (the nightlies and the compat-audit night) pass
    # ci-run.yml's `nightly` input, the other scheduled scopes (the weekly
    # coverage export, a full-scope dispatch - issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/1279) pass its
    # `scheduled` input, and ci-run.yml maps both to the runner's environment.
    # Nightly is scheduled plus the GTEST_SHUFFLE enablement: one no-skip
    # mechanism below, the shuffle stays nightly-only.
    nightly = os.environ.get("CI_NIGHTLY", "") == "1"
    scheduled = nightly or os.environ.get("CI_SCHEDULED", "") == "1"

    if args.build_dir:
        build_dir = Path(args.build_dir)
        if not build_dir.is_absolute():
            build_dir = REPO_ROOT / build_dir
    else:
        build_dir = REPO_ROOT / "@ci-cmake-build" / cell["id"]
    build_dir.mkdir(parents=True, exist_ok=True)
    # Relative source path from the build dir to the repo root: this is what
    # makes native Windows cmake work (no -S/-B with absolute paths).
    source_rel = os.path.relpath(REPO_ROOT, build_dir)

    runs_on = cell.get("runs-on", "")
    build_only = bool(cell.get("build_only", False))
    print(f"==> run-cell: {cell['id']} (runs-on: {runs_on})")
    print(f"==> build dir: {build_dir}")

    # Report every explicit MDBX_* build option so the effective configuration
    # of a cell is visible at a glance in the CI log. Only the cmake[] args
    # are authoritative (see validate-config.py: MDBX_* env is forbidden —
    # CMake never reads it).
    mdbx_options = sorted(
        arg for arg in (cell.get("cmake") or [])
        if arg.replace("-D", "", 1).startswith("MDBX_")
    )
    if mdbx_options:
        print(f"==> mdbx-options: {' '.join(mdbx_options)}")

    # --- toolchain env ------------------------------------------------------
    env = dict(os.environ)
    for key, value in (cell.get("env") or {}).items():
        value = expand_vars(value, env)
        if key == "PATH":
            env["PATH"] = join_path_list(value) + os.pathsep + env["PATH"]
        else:
            env[key] = value

    # --- the registry install step ------------------------------------------
    # Each element is an argv list (e.g. the MSYS2 pacman invocation of the
    # mingw-32 cells): run before the configure, against the toolchain env
    # above. Any failure - a non-zero exit or an unexecutable argv[0] -
    # fails the cell before any cmake invocation; the cells without the
    # field pay nothing.
    for argv in cell.get("install") or []:
        try:
            rc = run(argv, env=env)
        except OSError as exc:
            print(f"error: the install step failed to execute {argv}: {exc}",
                  file=sys.stderr)
            return 1
        if rc != 0:
            print(f"error: the install step failed (rc={rc}): {argv}",
                  file=sys.stderr)
            return 1

    # --- cmake args ('flag|value' pairs or plain '-D...' args) --------------
    cmake_args = []
    build_config = ""
    for arg in cell.get("cmake") or []:
        arg = expand_vars(arg, env)
        if "|" in arg:
            flag, _, value = arg.partition("|")
            cmake_args += [flag, value]
        else:
            cmake_args.append(arg)
        if arg.startswith("-DCMAKE_BUILD_TYPE="):
            build_config = arg.split("=", 1)[1]

    # Policy (TASK-23): test builds never enable LTO; ccache launchers come
    # from the environment when the image provides them.
    extra = os.environ.get("RUN_CELL_EXTRA_CMAKE", "").split()
    if extra:
        cmake_args += extra
        print(f"==> extra cmake args: {' '.join(extra)}")

    # The per-unit GTEST_RUNTIME_LIMIT exports (`mdbx_set_gtest_runtime_limit()`,
    # `@anchor:gtest-runtime-limits-cmake-gate` in cmake/utils.cmake) are CMake
    # test ENVIRONMENT properties: pinned at the configure, they ignore the
    # runner's environment, so a scheduled run pins the CMake gate along with
    # the env block below. Both legs pass the flag explicitly: a build dir
    # shared between the legs must not keep the other leg's cached value, and
    # the PR/push configuration stays the default (ON).
    cmake_args.append("-DMDBX_TEST_GTEST_RUNTIME_LIMITS=%s" % ("OFF" if scheduled else "ON"))

    # Deterministic generator selection (legacy ci.sh semantics): default to
    # Ninja only when the cell does not pin -G/-A/-T and the build dir is new.
    generator = []
    if not (build_dir / "CMakeCache.txt").exists():
        joined = " ".join(cmake_args)
        if shutil.which("ninja") and not any(
            f" {flag} " in f" {joined} " for flag in ("-G", "-A", "-T")
        ):
            generator = ["-G", "Ninja"]

    print(f"==> cmake configure: {' '.join(cmake_args)}")
    conf_start = time_ns()
    rc = run(["cmake", *generator, *cmake_args, source_rel], cwd=build_dir, env=env)
    configure_ms = (time_ns() - conf_start) // 1_000_000
    if rc != 0:
        return 1
    print("==> cmake build")
    # Build always in parallel: one worker per core. Some cells (mingw on
    # shared Windows runners) run out of memory when the whole suite compiles
    # unthrottled, so a per-cell "build_parallel" acts as an upper ceiling
    # rather than a fixed value.
    build_parallel = os.cpu_count() or 2
    cap = cell.get("build_parallel")
    if cap:
        build_parallel = min(build_parallel, int(cap))
    build_parallel_args = ["--parallel", str(build_parallel)]
    build_start = time_ns()
    if build_config:
        rc = run(["cmake", "--build", ".", *build_parallel_args, "--config", build_config],
                 cwd=build_dir, env=env)
    else:
        rc = run(["cmake", "--build", ".", *build_parallel_args], cwd=build_dir, env=env)
    build_ms = (time_ns() - build_start) // 1_000_000
    if rc != 0:
        return 1
    # Report ccache stats when it is used as the compiler launcher: a read
    # the hit/miss rates at a glance and feeds the build-mode experiments.
    if shutil.which("ccache"):
        stats = run(["ccache", "-s"], cwd=build_dir, env=env, capture=True)
        if stats.returncode == 0:
            print("==> ccache stats:")
            print(stats.stdout, end="")

    if cell.get("emulator"):
        return run_emulator_tests(cell, build_dir, args.scope)

    if build_only:
        # No CTest to run: report a zero-test cell so the metrics artifact is
        # still produced (ci-run.yml uploads it unconditionally) instead of
        # warning "No files were found".
        elapsed_ms = (time_ns() - started_ns) // 1_000_000
        write_metrics(build_dir, cell["id"], args.scope, 0, elapsed_ms,
                      [], configure_ms=0, build_ms=build_ms)
        print(f"==> build_only cell: skipping ctest ({cell['id']}, wall_ms={elapsed_ms}, "
              f"configure_ms={configure_ms}, build_ms={build_ms})")
        return 0

    # --- ctest --------------------------------------------------------------
    cell_ctest = cell.get("ctest") or {}
    cell_regex = cell_ctest.get("regex") or ""
    cell_exclude = cell_ctest.get("exclude") or ""

    if args.scope == "full":
        # Full scope: plain ctest, or the cell's own narrowing honored as-is
        # (by name, regex and/or exclusion).
        ctest_regex, ctest_exclude, name_exclude = cell_regex, cell_exclude, ""
        by_label = False
    elif cell_regex:
        # A cell selecting by name (the probes carrier) runs that selection
        # in the fast scope as-is: a name regex does not compose with the
        # label tier.
        ctest_regex, ctest_exclude, name_exclude = cell_regex, cell_exclude, ""
        by_label = False
    else:
        # Fast tier: select by CTest labels (smoke-t1|ut.*|hygiene minus
        # ut.heavy). The hygiene label (hygiene-scan) runs
        # unconditionally: it costs a fraction of a second and guards against
        # leftover database files in the build directory on every CI cell,
        # not only on the master pushes (see issue https://github.com/Mithril-mine/libmdbx-devel/issues/417 and the
        # tests_changed() escalation this replaces).
        #
        # A cell's own ctest.exclude composes with the tier as the NAME
        # exclude -E beside the label exclusion -LE ut\.heavy, each filter in
        # its own domain (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1264):
        # -LE matches labels, so a test name composed into the -LE pattern is
        # inert there - the previous composed form held only because every
        # excluded entry happened to carry the ut.heavy label, and a future
        # cell excluding a non-heavy, non-label-carried name would silently
        # NOT exclude it in the fast scope while the full scope's plain -E
        # does. The label tier stays plain, the excluded names stay out by
        # -E the same way they do at full scope, and the smoke-t2 set (which
        # carries no fast-tier label) stays out of the PR-gate cells.
        ctest_regex = "smoke-t1|ut\\.|hygiene"
        ctest_exclude = "ut\\.heavy"
        name_exclude = cell_exclude
        by_label = True

    # Runtime limiter for the gtest binaries (tests/ut/test-env.h++): a soft
    # in-test deadline with a 60s margin under CI_CTEST_TIMEOUT (default 600),
    # so long suites GTEST_SKIP() the remainder instead of being killed by the
    # hard ctest timeout. GTEST_RUNTIME_DEADLINE (an absolute UTC-epoch
    # deadline) is passed through when set by the caller, so a whole parallel
    # run can share one stop instant; the limiter picks the earliest of the two.
    #
    # The SKIP-mechanics policy (issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/1160, extended to
    # every scheduled scope by issue
    # https://github.com/Mithril-mine/libmdbx-devel/issues/1279; the
    # canonical rule is tests/AGENTS.md's coverage-honesty budget-bearing
    # bullet): a scheduled run (CI_NIGHTLY=1 or CI_SCHEDULED=1) exports
    # neither budget - the externally-set ones included - so every
    # runtime-limit guard is inert here; MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1
    # rides along instead and a residual firing limiter fails the TEST
    # (`@anchor:runtime-limiter-no-skip-enforcement`). The budget export
    # below is the budget-bearing legs' behavior (push/PR CI and fast-scope
    # dispatches). GTEST_SHUFFLE=1 (random test order) stays nightly-only.
    # @anchor: run-cell-nightly-no-runtime-limits
    if scheduled:
        env.pop("GTEST_RUNTIME_LIMIT", None)
        env.pop("GTEST_RUNTIME_DEADLINE", None)
        env["MDBX_TEST_EXPECT_NO_RUNTIME_SKIP"] = "1"
        print("==> scheduled: no runtime limits are exported, the tests run to "
              "completion; MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1 fails a residual "
              "runtime-limit skip")
    else:
        env["GTEST_RUNTIME_LIMIT"] = os.environ.get(
            "GTEST_RUNTIME_LIMIT",
            str(max(int(os.environ.get("CI_CTEST_TIMEOUT", "600")) - 60, 60)),
        )
        # A cell may pin its own test-execution budget via `ctest.runtime`
        # (seconds). Translate it into an absolute UTC-epoch deadline measured
        # from the moment the tests actually start, so a whole parallel run
        # shares one stop instant; an externally-set GTEST_RUNTIME_DEADLINE
        # always wins (PR gate overrides).
        cell_runtime = ((cell.get("ctest") or {}) or {}).get("runtime")
        if os.environ.get("GTEST_RUNTIME_DEADLINE"):
            env["GTEST_RUNTIME_DEADLINE"] = os.environ["GTEST_RUNTIME_DEADLINE"]
        elif isinstance(cell_runtime, int) and cell_runtime > 0:
            env["GTEST_RUNTIME_DEADLINE"] = str(int(time.time()) + cell_runtime)
            print(f"==> runtime deadline set from cell.ctest.runtime={cell_runtime}s"
                  f" (deadline={env['GTEST_RUNTIME_DEADLINE']})")
    if nightly:
        env.setdefault("GTEST_SHUFFLE", "1")

    # Run the tests in parallel on one more worker than the physical cores,
    # keeping one slot free for the CI runner itself.
    parallel_jobs = os.cpu_count() or 1
    ctest_cmd = ["ctest", "--output-on-failure", "--parallel", str(parallel_jobs + 1),
                 "--schedule-random", "--no-tests=error",
                 "--timeout", os.environ.get("CI_CTEST_TIMEOUT", "600")]
    if build_config:
        ctest_cmd += ["-C", build_config]
    if by_label:
        if ctest_regex:
            ctest_cmd += ["-L", ctest_regex]
        if ctest_exclude:
            ctest_cmd += ["-LE", ctest_exclude]
        if name_exclude:
            ctest_cmd += ["-E", name_exclude]
    else:
        if ctest_regex:
            ctest_cmd += ["-R", ctest_regex]
        if ctest_exclude:
            ctest_cmd += ["-E", ctest_exclude]

    # The kernel semaphore-set leak guard for the System V locking cells: a
    # test that acquires a semaphore set with IPC_CREAT|IPC_EXCL and loses it
    # on an error path poisons every later open of that database until reboot
    # (the set carries no libmdbx signature, so the next open sees a foreign
    # set under its key). Snapshot the sets before the ctest and fail the
    # cell on any newly created one after it. No-ops without ipcs(1).
    leak_guard = "lock-sysv" in cell["id"] and shutil.which("ipcs") is not None
    semaphores_before = semaphore_sets() if leak_guard else None

    print(f"==> ctest: {' '.join(ctest_cmd)}")
    start = time_ns()
    result = run(ctest_cmd, cwd=build_dir, env=env, capture=True)
    elapsed_ms = (time_ns() - start) // 1_000_000
    print(result.stdout, end="")
    if result.stderr:
        print(result.stderr, file=sys.stderr)

    if leak_guard:
        leaked = {semid: key for semid, key in semaphore_sets().items()
                  if semid not in semaphores_before}
        if leaked:
            print(f"==> cell {cell['id']} FAILED: leaked kernel semaphore sets: "
                  + ", ".join(f"semid {semid} (key {key})"
                              for semid, key in sorted(leaked.items(), key=lambda kv: int(kv[0]))),
                  file=sys.stderr)
            for semid in leaked:
                # ipcs(1) refuses an ID without a resource type ("when using an
                # ID, a single resource must be specified"), so -s is what makes
                # this print the set: the owner, the times, the last-op pids.
                run(["ipcs", "-s", "-i", semid])
            result.returncode = 1

    # --- metrics (codex C4) -------------------------------------------------
    per_test = []
    pattern = re.compile(
        r"Test\s+#\d+:\s+(\S+)\s+[. ]*?(Passed|Failed|Not Run|Timeout)\s+([0-9.]+)\s+sec"
    )
    for m in pattern.finditer(result.stdout):
        per_test.append({"test": m.group(1), "status": m.group(2),
                         "sec": round(float(m.group(3)), 3)})
    write_metrics(build_dir, cell["id"], args.scope, result.returncode, elapsed_ms,
                  per_test, configure_ms=configure_ms, build_ms=build_ms)

    if result.returncode != 0:
        print(f"==> cell {cell['id']} FAILED (rc={result.returncode})", file=sys.stderr)
    return result.returncode


def write_metrics(build_dir, cell_id, scope, rc, wall_ms, per_test,
                  configure_ms=0, build_ms=0):
    # wall_ms is the ctest wall time when tests ran; for build_only cells it
    # covers the whole run. test_ms is narrow (only the ctest exec time).
    test_ms = wall_ms - configure_ms - build_ms if rc is not None else wall_ms
    if test_ms < 0:
        test_ms = wall_ms
    metrics = {
        "cell": cell_id,
        "scope": scope,
        "rc": rc,
        "wall_ms": wall_ms,
        "configure_ms": configure_ms,
        "build_ms": build_ms,
        "test_ms": test_ms,
        "tests": per_test,
    }
    metrics_path = Path(build_dir) / "Testing" / "Temporary" / "cell-metrics.json"
    metrics_path.parent.mkdir(parents=True, exist_ok=True)
    metrics_path.write_text(json.dumps(metrics, indent=1), encoding="utf-8")
    print(f"==> cell-metrics: {metrics_path} ({len(per_test)} tests, "
          f"configure_ms={configure_ms}, build_ms={build_ms}, test_ms={test_ms})")


def time_ns() -> int:
    import time
    return time.time_ns()


if __name__ == "__main__":
    sys.exit(main())