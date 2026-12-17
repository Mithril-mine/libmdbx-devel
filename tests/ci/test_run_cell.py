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
test_no_install_field_pays_nothing.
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


@pytest.fixture
def runner(tmp_path, monkeypatch):
    def _run(cell, rc_by_program=None, exec_fail=None):
        # Hermetic: no ninja generator, no ccache stats - the recorded
        # programs stay the runner's own cmake/ctest on any host.
        monkeypatch.setattr(rc.shutil, "which", lambda name: None)
        registry = tmp_path / "config.json"
        registry.write_text(json.dumps({"cells": [cell], "profiles": {}}),
                            encoding="utf-8")
        monkeypatch.setattr(rc, "REGISTRY", registry)
        fake = FakeRun(rc_by_program=rc_by_program, exec_fail=exec_fail)
        monkeypatch.setattr(rc, "run", fake)
        monkeypatch.setattr(sys, "argv", [
            "run-cell.py", cell["id"], "--build-dir", str(tmp_path / "build")])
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
