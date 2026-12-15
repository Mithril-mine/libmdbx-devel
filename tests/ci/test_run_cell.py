"""Tests of the per-cell install step of run-cell.py (the `install` field of
the registry, issue https://github.com/Mithril-mine/libmdbx-devel/issues/923):
the field is a list of argv lists run through the cell env BEFORE the cmake
section, rc 1 on a failing install command, and a cell without the field
runs with no install step at all. A fake registry and a recording run()
stand in for the real build (the pin fails if the install loop is reverted)."""

import importlib.util
import json
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent.parent
CI = REPO / "tests" / "ci"

_spec = importlib.util.spec_from_file_location("run_cell", CI / "run-cell.py")
rc_mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rc_mod)

INSTALL = [["toolchain-installer", "--kit", "i686"]]
FAILING = [["toolchain-installer", "fail"]]


def _cell(cid, install=None):
    cell = {"id": cid, "runs-on": "windows-latest",
            "cmake": ["-DCMAKE_BUILD_TYPE=Release"], "ctest": None}
    if install is not None:
        cell["install"] = install
    return cell


@pytest.fixture
def runner(tmp_path, monkeypatch):
    """run-cell wired to a fake registry, a fake build dir and a recording
    run(); argv is pointed at main(). Returns (calls, run_cell)."""
    calls = []

    class FakeResult:
        returncode = 0
        stdout = ""

    def fake_run(argv, cwd=None, env=None, capture=False):
        calls.append([str(a) for a in argv])
        code = 1 if "fail" in " ".join(str(a) for a in argv) else 0
        if capture:
            return type("FakeCompleted", (), {"returncode": code, "stdout": "",
                                              "stderr": ""})()
        return code

    registry = tmp_path / "config.json"
    registry.write_text(json.dumps({"cells": [
        _cell("cell-install", INSTALL),
        _cell("cell-fail", FAILING),
        _cell("cell-plain"),
    ]}), encoding="utf-8")
    monkeypatch.setattr(rc_mod, "REGISTRY", registry)
    monkeypatch.setattr(rc_mod, "run", fake_run)
    monkeypatch.setattr(sys, "argv", ["run-cell.py"])
    build = tmp_path / "build"
    return calls, mod_run_cell(rc_mod), build, tmp_path


def mod_run_cell(mod):
    """A main() caller bound to the module (the argv lives on sys)."""
    import types
    def call(cell_id, build_dir):
        sys.argv = ["run-cell.py", cell_id, "--build-dir", str(build_dir)]
        return mod.main()
    return types.SimpleNamespace(main=call)


def test_install_runs_before_cmake(runner):
    """(a) the install argv list runs first, the cmake configure second
    (the pin reads the recorded commands; the pipeline's tail - the ctest
    of a fake build dir with no test log - is out of scope)."""
    calls, rc, build, _ = runner
    rc.main("cell-install", build)
    installs = [i for i, c in enumerate(calls) if c[:2] == ["toolchain-installer", "--kit"]]
    cmakes = [i for i, c in enumerate(calls) if c[:1] == ["cmake"]]
    assert len(installs) == 1 and len(cmakes) >= 1
    assert installs[0] < cmakes[0]


def test_failing_install_returns_1(runner):
    """(b) a failing install command returns rc 1 and the cmake section
    never runs."""
    calls, rc, build, _ = runner
    assert rc.main("cell-fail", build) == 1
    assert any(c[:1] == ["toolchain-installer"] for c in calls)
    assert not any(c[:1] == ["cmake"] for c in calls)


def test_no_install_field_runs_without_install(runner):
    """(c) a cell without the field runs with no install step at all (the
    same out-of-scope tail as (a))."""
    calls, rc, build, _ = runner
    rc.main("cell-plain", build)
    assert not any(c[:1] == ["toolchain-installer"] for c in calls)
    assert any(c[:1] == ["cmake"] for c in calls)
