"""Tests of the composed profile selection (tests/ci/select-cells.py — the
composed names of testing-infra-v3.md): the Windows nightly gate resolves to
the designed disjoint cell set (the win-gate and win-nightly profiles), and
every cell of the gate resolves to a matrix row at the full scope."""

import json
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
CI = REPO / "tests" / "ci"


def _select(*args):
    return subprocess.run([sys.executable, str(CI / "select-cells.py"), *args],
                          capture_output=True, text=True, cwd=REPO)


def test_win_nightly_gate_is_the_designed_union():
    """`--profile win-nightly-gate` selects exactly the disjoint union of
    the win-gate and win-nightly profiles, in the registry's order."""
    r = _select("--profile", "win-nightly-gate")
    assert r.returncode == 0, r.stderr
    cells = r.stdout.split()
    registry = json.loads((CI / "config.json").read_text(encoding="utf-8"))["profiles"]
    union = set(registry["win-gate"]) | set(registry["win-nightly"])
    assert set(cells) == union and len(cells) == len(union)


def test_win_nightly_gate_resolves_full():
    """Every cell of the Windows nightly gate resolves to a matrix row at
    the full scope - the gate is runnable end to end."""
    r = _select("--profile", "win-nightly-gate")
    assert r.returncode == 0, r.stderr
    cells = r.stdout.strip()
    m = subprocess.run([sys.executable, str(CI / "resolve-cells.py"), cells, "full"],
                       capture_output=True, text=True, cwd=REPO)
    assert m.returncode == 0, m.stderr
    rows = json.loads(m.stdout)
    # resolve-cells orders the matrix by expected_sec (longest first)
    assert sorted(row["cell"] for row in rows) == sorted(r.stdout.split())
