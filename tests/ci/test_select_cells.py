"""Tests of the composed profile selection (tests/ci/select-cells.py — the
composed names of testing-infra-v3.md): the Windows nightly gate resolves to
the designed disjoint cell set (the win-gate and win-nightly profiles), every
cell of the gate resolves to a matrix row at the full scope, and the
three-tier change addressing routes an inert docs-only diff to an empty
selection, a common-prefix hit to the whole gate and anything else to
push-quick."""

import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
CI = REPO / "tests" / "ci"

# The real selector, for the routing pins that need the module surface
# (select_for_paths, the gate accessor): the same import idiom as
# test_validate_config.py.
_sc_spec = importlib.util.spec_from_file_location(
    "select_cells_three_tier", os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                            "select-cells.py"))
sc = importlib.util.module_from_spec(_sc_spec)
_sc_spec.loader.exec_module(sc)


def _registry():
    return json.loads((CI / "config.json").read_text(encoding="utf-8"))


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


# --- the three-tier change addressing (explicit path lists: nothing here
# depends on the checkout's own HEAD; docs/engineering/workflows.md,
# `@anchor:ci-inert-docs-tier`).

def test_inert_docs_only_selects_nothing():
    """The inert tier: a diff whose every path is docs/** or a repository-root
    *.md answers exit 0 with an empty selection - the explicit marker the
    orchestrator reads as "skip the gate"; a failure would exit non-zero and
    reach the fail-safe instead."""
    r = _select("docs/engineering/workflows.md", "AGENTS.md", "docs/README.md")
    assert r.returncode == 0, r.stderr
    assert r.stdout.strip() == ""
    assert "inert" in r.stderr


def test_mixed_docs_code_diff_selects_the_whole_gate():
    """A mixed docs+code diff hits a common prefix and selects the whole
    change-addressed gate: a mixed PR never shrinks the gate."""
    r = _select("docs/engineering/workflows.md", "src/cursor.c")
    assert r.returncode == 0, r.stderr
    assert r.stdout.split() == sc.change_addressed_cells(_registry())


def test_nested_markdown_outside_docs_is_not_inert():
    """Markdown outside docs/ (skynet/** included) is not inert: a nested
    *.md selects push-quick as any other non-common diff."""
    r = _select("skynet/knowledge-map.md")
    assert r.returncode == 0, r.stderr
    assert r.stdout.split() == sc.profile_cells(_registry(), "push-quick")
    assert "push-quick" in r.stderr


def test_inert_detection_fails_open_to_push_quick(monkeypatch):
    """The inert detection fails open: a raising predicate degrades to the
    prefix policy - push-quick for a docs-only diff, never an empty gate (an
    error may only add CI)."""
    def raising(paths):
        raise RuntimeError("synthetic detection failure")

    monkeypatch.setattr(sc, "hits_inert", raising)
    cells, tier, dist = sc.select_for_paths(_registry(), ["docs/notes.md"])
    assert tier == "push-quick"
    assert cells == sc.profile_cells(_registry(), "push-quick")
    # the dist attribute is computed independently of the detection: a
    # docs-only diff may skip the dist proof even in the degraded plan
    assert dist is (not sc.hits_docs_only(["docs/notes.md"]))


def test_inert_dist_relevance_split():
    """The second attribute of the inert answer: only a diff entirely under
    docs/** is not dist-relevant (the dist proof may skip with the gate); a
    diff carrying a repository-root *.md - the archive's cargo with literal
    make rules - keeps the dist proof running. The namespace edges (`docs`,
    `docs.md`, `docsX/**`) are not inert and stay dist-relevant."""
    cfg = _registry()
    cells, tier, dist = sc.select_for_paths(cfg, ["docs/a.md", "docs/b/c.md"])
    assert tier == "inert" and cells == [] and dist is False
    for paths in (["README.md"], ["AGENTS.md"], ["SECURITY.md"],
                  ["README.md", "docs/a.md"]):
        cells, tier, dist = sc.select_for_paths(cfg, paths)
        assert tier == "inert" and cells == [] and dist is True, paths
    for path in ("docs", "docs.md", "docsX/notes.md"):
        cells, tier, dist = sc.select_for_paths(cfg, [path])
        assert tier == "push-quick" and dist is True, path
        assert cells == sc.profile_cells(cfg, "push-quick")
