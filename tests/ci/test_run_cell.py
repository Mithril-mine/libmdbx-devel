"""Tests of the per-cell install step of run-cell.py (the `install` field of
the registry, issue https://github.com/Mithril-mine/libmdbx-devel/issues/923):
the field is a list of argv lists run through the cell env BEFORE the cmake
section, rc 1 on a failing install command, and a cell without the field
runs with no install step at all. A fake registry and a recording run()
stand in for the real build; the process boundary is fail-closed (any
subprocess call that escapes the recorded run() fails the pin), and the
argv[0] of every recorded call must stay inside the whitelist - so a
hardcoded default install inside run-cell.py cannot slip through either."""

import importlib.util
import json
import sys
import types
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent.parent
CI = REPO / "tests" / "ci"

_spec = importlib.util.spec_from_file_location("run_cell", CI / "run-cell.py")
rc_mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rc_mod)

INSTALL = [["toolchain-installer", "--kit", "i686"]]
FAILING = [["toolchain-installer", "fail"]]
# The argv[0] whitelist of a legitimate run (the installer only when the
# field exists): anything else fails the pin, incl. a hardcoded default
# install step inside run-cell.py.
WHITELIST = {"cmake", "ctest", "ccache", "toolchain-installer"}


def _cell(cid, install=None):
    cell = {"id": cid, "runs-on": "windows-latest",
            "cmake": ["-DCMAKE_BUILD_TYPE=Release"], "ctest": None}
    if install is not None:
        cell["install"] = install
    return cell


@pytest.fixture
def runner(tmp_path, monkeypatch):
    """Returns (calls, main, build): `calls` records every argv reaching
    run(), `main(cell_id, build_dir)` runs run-cell.py's main() against the
    fake registry with sys.argv restored via try/finally, and the process
    boundary is fail-closed (subprocess.run replaced)."""
    calls = []

    def fake_run(argv, cwd=None, env=None, capture=False):
        calls.append([str(a) for a in argv])
        code = 1 if "fail" in " ".join(str(a) for a in argv) else 0
        if capture:
            return types.SimpleNamespace(returncode=code, stdout="", stderr="")
        return code

    registry = tmp_path / "config.json"
    registry.write_text(json.dumps({"cells": [
        _cell("cell-install", INSTALL),
        _cell("cell-fail", FAILING),
        _cell("cell-plain"),
    ]}), encoding="utf-8")
    monkeypatch.setattr(rc_mod, "REGISTRY", registry)
    monkeypatch.setattr(rc_mod, "run", fake_run)
    monkeypatch.setattr(rc_mod.subprocess, "run",
                        lambda *a, **k: (_ for _ in ()).throw(
                            AssertionError("run-cell escaped the recorded run()")))
    saved_argv = sys.argv

    def main(cell_id, build_dir):
        sys.argv = ["run-cell.py", cell_id, "--build-dir", str(build_dir)]
        try:
            return rc_mod.main()
        finally:
            sys.argv = saved_argv

    return calls, main, tmp_path / "build"


def test_install_runs_before_cmake(runner):
    """(a) the install argv list runs first, the cmake configure second
    (the pin reads the recorded commands; the pipeline's tail - the ctest
    of a fake build dir with no test log - is out of scope)."""
    calls, main, build = runner
    main("cell-install", build)
    installs = [i for i, c in enumerate(calls) if c[:1] == ["toolchain-installer"]]
    cmakes = [i for i, c in enumerate(calls) if c[:1] == ["cmake"]]
    assert len(installs) == 1 and len(cmakes) >= 1 and installs[0] < cmakes[0]
    assert {c[0] for c in calls} <= WHITELIST


def test_failing_install_returns_1(runner):
    """(b) a failing install command returns rc 1 and the cmake section
    never runs."""
    calls, main, build = runner
    assert main("cell-fail", build) == 1
    assert any(c[:1] == ["toolchain-installer"] for c in calls)
    assert not any(c[:1] == ["cmake"] for c in calls)
    assert {c[0] for c in calls} <= WHITELIST


def test_no_install_field_runs_without_install(runner):
    """(c) a cell without the field runs with no install step at all - a
    hardcoded default install inside run-cell.py would add a foreign argv[0]
    and fail the whitelist."""
    calls, main, build = runner
    main("cell-plain", build)
    assert not any(c[:1] == ["toolchain-installer"] for c in calls)
    assert any(c[:1] == ["cmake"] for c in calls)
    assert {c[0] for c in calls} <= WHITELIST
