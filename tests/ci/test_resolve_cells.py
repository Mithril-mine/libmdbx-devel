"""Tests of the matrix resolver (tests/ci/resolve-cells.py — the "Matrix resolution"
component of testing-infra-v3.md): a selected cell becomes one matrix row, and a
selection without a cell is an error, never an empty matrix."""

import json
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
CI = REPO / "tests" / "ci"
# A cell of the registry, taken from the registry: a cell that is renamed or
# removed fails the validator, not this test.
with open(CI / "config.json", encoding="utf-8") as fh:
    CELL = json.load(fh)["profiles"]["push-quick"][0]


def _run(cells, scope="fast"):
    return subprocess.run([sys.executable, str(CI / "resolve-cells.py"), cells, scope],
                          capture_output=True, text=True, cwd=REPO)


def test_a_cell_becomes_a_row():
    """A selected cell becomes one matrix row with its runner and the scope."""
    r = _run(CELL)
    assert r.returncode == 0, r.stderr
    rows = json.loads(r.stdout)
    assert [row["cell"] for row in rows] == [CELL]
    assert rows[0]["scope"] == "fast"
    assert rows[0]["runs-on"]


def test_an_empty_selection_is_an_error():
    """INV-1 (ci-orchestrator-requirements.md): a selection without a cell must
    not become an empty matrix — the run job would be skipped and the dispatch
    green with no cell run. The skip signal is the literal `[]`, which the
    caller passes through."""
    for cells in ("", " \n"):
        r = _run(cells)
        assert r.returncode == 1, (cells, r.stdout, r.stderr)
        assert r.stdout == ""
        assert "empty selection" in r.stderr


def test_an_unknown_cell_is_refused_by_name():
    """An id the registry of this checkout does not know fails the resolve with
    the id named: the dispatch is refused in the `resolve` job, before any cell
    job starts. An id the registry of THIS checkout knows but the checked-out
    ref's registry lacks is refused later, by ci-run.yml's detect step — the
    two-ref dispatch contract (`@anchor:ci-two-ref-dispatch-contract`)."""
    unknown = "cell-that-exists-nowhere"
    r = _run(unknown)
    assert r.returncode == 1, (r.stdout, r.stderr)
    assert r.stdout == ""
    assert "dispatch-error: unknown cells:" in r.stderr
    assert unknown in r.stderr
