"""Tests of the registry install step (tests/ci/run-cell.py): the `install`
field's argv lists run before the cmake configure, any failure - a non-zero
exit or an unexecutable argv[0] - fails the cell (rc 1) before any cmake
invocation, and the cells without the field pay nothing (the mingw-32
enablement, issue https://github.com/Mithril-mine/libmdbx-devel/issues/923).

The runner is pinned by import over a synthetic registry: every process
boundary is faked by replacing the module's `run`, which records the argv and
answers from a per-program script (raising OSError for the exec-failure case),
so the tests observe the real call order and the fail-closed boundary without
running any tool. The cases:
test_install_runs_before_cmake,
test_failing_install_fails_cell_without_cmake,
test_missing_installer_fails_closed,
test_no_install_field_pays_nothing,
test_push_leg_keeps_the_runtime_limits,
test_nightly_stops_the_runtime_limits,
test_scheduled_scope_stops_the_runtime_limits_without_shuffle,
test_fast_scope_composes_the_label_tier_and_the_name_exclude,
test_fast_scope_excludes_a_nonheavy_name_in_the_name_domain,
test_fast_scope_plain_cell_keeps_the_label_tier,
test_full_scope_keeps_the_plain_exclude,
test_regex_cell_honors_its_name_selection_in_both_scopes.
"""

import importlib.util
import json
import os
import sys

import pytest

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "run_cell_under_test", os.path.join(_here, "run-cell.py"))
rc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rc)


class FakeRun:
    """A process-boundary stand-in: records every argv[0] in order, answers
    rc from the per-program script, raises OSError for the program named in
    `exec_fail` (the install step's unexecutable argv[0]), and answers
    capture=True calls with a result namespace."""

    def __init__(self, rc_by_program=None, exec_fail=None):
        self.programs = []
        self.argvs = []
        self.envs = []
        self.rc_by_program = rc_by_program or {}
        self.exec_fail = exec_fail

    class _Result:
        def __init__(self, returncode, stdout="", stderr=""):
            self.returncode = returncode
            self.stdout = stdout
            self.stderr = stderr

    def __call__(self, argv, cwd=None, env=None, capture=False):
        program = str(argv[0])
        self.programs.append(program)
        self.argvs.append([str(a) for a in argv])
        self.envs.append(dict(env) if env is not None else None)
        if self.exec_fail is not None and program == self.exec_fail:
            raise OSError(2, "No such file or directory")
        code = self.rc_by_program.get(program, 0)
        if capture:
            return self._Result(code)
        return code


CELL_INSTALL_OK = {
    "id": "cell-install-ok", "runs-on": "windows-latest",
    "env": {"PATH": "/c/msys64/mingw32/bin"},
    "cmake": ["-DCMAKE_BUILD_TYPE=Debug"], "ctest": None, "note": "t",
    "install": [["fake-pacman", "-S", "pkg"], ["fake-toolchain", "--verify"]],
}
CELL_INSTALL_FAIL = dict(CELL_INSTALL_OK, id="cell-install-fail")
CELL_INSTALL_EXECFAIL = dict(CELL_INSTALL_OK, id="cell-install-execfail")
CELL_PLAIN = {k: v for k, v in CELL_INSTALL_OK.items() if k != "install"}
CELL_PLAIN = dict(CELL_PLAIN, id="cell-plain")
CELL_EXCLUDE = dict(CELL_PLAIN, id="cell-exclude",
                    ctest={"exclude": "crunched-delete|doubtless-positioning|-full$"})
CELL_EXCLUDE_NAME = dict(CELL_PLAIN, id="cell-exclude-name",
                         ctest={"exclude": "txn-dataops"})
CELL_REGEX = dict(CELL_PLAIN, id="cell-regex", ctest={"regex": "^probes$|^probes-ipc$"})


@pytest.fixture
def runner(tmp_path, monkeypatch):
    def _run(cell, rc_by_program=None, exec_fail=None, scope=None):
        # Hermetic: no ninja generator, no ccache stats - the recorded
        # programs stay the runner's own cmake/ctest on any host.
        monkeypatch.setattr(rc.shutil, "which", lambda name: None)
        registry = tmp_path / "config.json"
        registry.write_text(json.dumps({"cells": [cell], "profiles": {}}),
                            encoding="utf-8")
        monkeypatch.setattr(rc, "REGISTRY", registry)
        fake = FakeRun(rc_by_program=rc_by_program, exec_fail=exec_fail)
        monkeypatch.setattr(rc, "run", fake)
        argv = ["run-cell.py", cell["id"], "--build-dir", str(tmp_path / "build")]
        if scope:
            argv += ["--scope", scope]
        monkeypatch.setattr(sys, "argv", argv)
        return fake, rc.main()

    return _run


def test_install_runs_before_cmake(runner):
    """The install argv lists run before the configure, in their listed
    order, against the cell's toolchain env - the normalized registry PATH
    entry leads the inherited PATH - and the cell succeeds."""
    fake, code = runner(CELL_INSTALL_OK)
    assert code == 0
    assert fake.programs[0] == "fake-pacman"
    assert fake.programs[1] == "fake-toolchain"
    assert "cmake" in fake.programs
    assert fake.programs.index("fake-pacman") < fake.programs.index("cmake")
    path = fake.envs[0]["PATH"]
    # The same normalization the runner applies: the assertion holds on
    # both host legs (the git-bash form on POSIX, C:/... on native nt).
    assert path.startswith(rc.join_path_list("/c/msys64/mingw32/bin")
                           + os.pathsep)


def test_failing_install_fails_cell_without_cmake(runner):
    """A non-zero install exit fails the cell with rc 1 before any cmake
    invocation: the build is never reached."""
    fake, code = runner(CELL_INSTALL_FAIL, rc_by_program={"fake-pacman": 3})
    assert code == 1
    assert "fake-pacman" in fake.programs
    assert "cmake" not in fake.programs


def test_missing_installer_fails_closed(runner):
    """An unexecutable install argv[0] fails the cell with rc 1 - the process
    boundary is fail-closed, the OSError of the missing executable is not
    allowed to skip the step."""
    fake, code = runner(CELL_INSTALL_EXECFAIL, exec_fail="fake-pacman")
    assert code == 1
    assert "cmake" not in fake.programs


def test_no_install_field_pays_nothing(runner):
    """A cell without the field runs the runner's own programs only - no
    install-like invocation ever happens."""
    fake, code = runner(CELL_PLAIN)
    assert code == 0
    assert set(fake.programs) <= {"cmake", "ctest"}


def _ctest_env(fake):
    """The environment the runner handed to ctest."""
    return fake.envs[fake.programs.index("ctest")]


def _ctest_argv(fake):
    """The ctest argv (the selection flags included)."""
    return fake.argvs[fake.programs.index("ctest")]


def test_fast_scope_composes_the_label_tier_and_the_name_exclude(runner):
    """A fast-scope cell carrying ctest.exclude keeps the label tier: the
    tier stays plain (-L/-LE) and the cell's exclude applies as the name
    exclude -E beside it, each filter in its own domain
    (issue https://github.com/Mithril-mine/libmdbx-devel/issues/1264) - not
    an exclude-only flip, and not a name pattern inside the -LE domain,
    where it would be inert (-LE matches labels)."""
    fake, code = runner(CELL_EXCLUDE)
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-L") + 1] == "smoke-t1|ut\\.|hygiene"
    assert argv[argv.index("-LE") + 1] == "ut\\.heavy"
    assert argv[argv.index("-E") + 1] == "crunched-delete|doubtless-positioning|-full$"
    assert "-R" not in argv


def test_fast_scope_excludes_a_nonheavy_name_in_the_name_domain(runner):
    """The latent-scenario pin: a cell excluding a test NAME that is neither
    the ut.heavy label nor a label at all gets that name excluded in the
    fast scope - through -E, the name domain (the name composed into the
    -LE pattern would be inert there, silently running the excluded test in
    the fast scope while the full scope's plain -E excludes it)."""
    fake, code = runner(CELL_EXCLUDE_NAME)
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-L") + 1] == "smoke-t1|ut\\.|hygiene"
    assert argv[argv.index("-LE") + 1] == "ut\\.heavy"
    assert argv[argv.index("-E") + 1] == "txn-dataops"


def test_fast_scope_plain_cell_keeps_the_label_tier(runner):
    """A cell without its own ctest narrowing runs the fast tier as before:
    the label scope minus the heavy entries."""
    fake, code = runner(CELL_PLAIN)
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-L") + 1] == "smoke-t1|ut\\.|hygiene"
    assert argv[argv.index("-LE") + 1] == "ut\\.heavy"


def test_full_scope_keeps_the_plain_exclude(runner):
    """The full scope keeps a cell's exclude as the plain -E name filter: the
    composition is the fast tier's, the full scope has no label tier."""
    fake, code = runner(CELL_EXCLUDE, scope="full")
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-E") + 1] == "crunched-delete|doubtless-positioning|-full$"
    assert "-L" not in argv and "-LE" not in argv and "-R" not in argv


def test_regex_cell_honors_its_name_selection_in_both_scopes(runner):
    """A cell selecting by name (the probes carrier) runs that selection
    as-is in the fast scope too - a name regex does not compose with the
    label tier, and the full scope keeps it unchanged."""
    fake, code = runner(CELL_REGEX)
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-R") + 1] == "^probes$|^probes-ipc$"
    assert "-L" not in argv and "-LE" not in argv
    fake, code = runner(CELL_REGEX, scope="full")
    assert code == 0
    argv = _ctest_argv(fake)
    assert argv[argv.index("-R") + 1] == "^probes$|^probes-ipc$"


def _cmake_argv(fake):
    """The configure argv (the first cmake invocation)."""
    return fake.argvs[fake.programs.index("cmake")]


def test_push_leg_keeps_the_runtime_limits(runner, monkeypatch):
    """The PR/push behavior is today's (issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/1160): the cell-wide
    soft limit (or the externally-set value) is exported, the externally-set
    absolute deadline passes through, no enforcement marker is exported, and
    the per-unit budget gate is pinned ON - the export set is the default."""
    for name in ("CI_NIGHTLY", "CI_SCHEDULED", "CI_CTEST_TIMEOUT",
                 "GTEST_RUNTIME_LIMIT", "GTEST_RUNTIME_DEADLINE"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv("GTEST_RUNTIME_DEADLINE", "1234567890")
    fake, code = runner(CELL_PLAIN)
    assert code == 0
    env = _ctest_env(fake)
    assert env["GTEST_RUNTIME_LIMIT"] == "540"  # CI_CTEST_TIMEOUT(600) - 60
    assert env["GTEST_RUNTIME_DEADLINE"] == "1234567890"
    assert "MDBX_TEST_EXPECT_NO_RUNTIME_SKIP" not in env
    assert "-DMDBX_TEST_GTEST_RUNTIME_LIMITS=ON" in _cmake_argv(fake)


def test_nightly_stops_the_runtime_limits(runner, monkeypatch):
    """The lever (issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/1160): a nightly run
    exports no budget - the externally-set values included, so a leak cannot
    rearm the limiter - and exports MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1
    instead; the shuffle stays nightly-only, and the CMake gate is pinned OFF
    (the per-unit ENVIRONMENT properties ignore the runner's environment)."""
    monkeypatch.setenv("CI_NIGHTLY", "1")
    monkeypatch.setenv("GTEST_RUNTIME_LIMIT", "7")
    monkeypatch.setenv("GTEST_RUNTIME_DEADLINE", "1234567890")
    fake, code = runner(CELL_PLAIN)
    assert code == 0
    env = _ctest_env(fake)
    assert "GTEST_RUNTIME_LIMIT" not in env
    assert "GTEST_RUNTIME_DEADLINE" not in env
    assert env["MDBX_TEST_EXPECT_NO_RUNTIME_SKIP"] == "1"
    assert env["GTEST_SHUFFLE"] == "1"
    assert "-DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF" in _cmake_argv(fake)


def test_scheduled_scope_stops_the_runtime_limits_without_shuffle(runner, monkeypatch):
    """The other scheduled scopes (issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/1279): CI_SCHEDULED=1
    (the weekly coverage export, a full-scope dispatch) carries the same
    no-skip semantics as the nightly - no budget is exported, the
    externally-set values included, MDBX_TEST_EXPECT_NO_RUNTIME_SKIP=1 rides
    instead and the per-unit CMake gate is pinned OFF - but gains no shuffle:
    GTEST_SHUFFLE stays nightly-only."""
    monkeypatch.setenv("CI_SCHEDULED", "1")
    monkeypatch.setenv("GTEST_RUNTIME_LIMIT", "7")
    monkeypatch.setenv("GTEST_RUNTIME_DEADLINE", "1234567890")
    fake, code = runner(CELL_PLAIN)
    assert code == 0
    env = _ctest_env(fake)
    assert "GTEST_RUNTIME_LIMIT" not in env
    assert "GTEST_RUNTIME_DEADLINE" not in env
    assert env["MDBX_TEST_EXPECT_NO_RUNTIME_SKIP"] == "1"
    assert "GTEST_SHUFFLE" not in env
    assert "-DMDBX_TEST_GTEST_RUNTIME_LIMITS=OFF" in _cmake_argv(fake)
