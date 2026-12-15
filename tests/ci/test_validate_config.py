"""Tests of the selection-default consistency check (check_selection_default()
of tests/ci/validate-config.py): the change-selection default base is one
constant per language, and all four spellings of the old default consistently
named the non-existent `devel` branch — agreed with each other and equally
dead (https://github.com/Mithril-mine/libmdbx-devel/issues/896).

The Python behavior is pinned by import, so the synthetic trees carry
importable minimal twins of the two audited modules: the selector's --base
default must be its own DEFAULT_BASE constant (build_parser), and the
orchestrator's fallback candidate must follow the module's own
sc.DEFAULT_BASE — provenance, not merely value equality — without querying
the default head twice. Where no import exists, the spelling is pinned by
text: BASE in tests/select-tests.sh and DEFAULT_BASE_REF in
.github/workflows/ci-dispatch.yml must equal the constant (tolerant to
quotes, spaces and the env-block colon form), the code of every BASE_REF=
fallback line of the workflow must reference $DEFAULT_BASE_REF, and a
missing or unimportable file is an error entry, never a traceback. The real
tree must agree, both validate-config commands must run the check, and one
broken point must not mask the others.
The cases, named for the check at the bottom of this file:
test_real_tree_is_in_agreement,
test_shell_base_drift_is_flagged,
test_shell_base_comment_tail_is_accepted,
test_constantless_selector_is_an_error_entry,
test_unimportable_selector_is_an_error_entry,
test_raising_parser_body_is_an_error_entry,
test_default_queried_twice_is_flagged,
test_workflow_constant_drift_is_flagged,
test_workflow_env_block_colon_form_is_accepted,
test_workflow_fallback_bypass_is_flagged,
test_selector_default_drift_is_flagged,
test_orchestrator_fallback_drift_is_flagged,
test_orchestrator_fallback_provenance_is_flagged,
test_constantless_selector_masks_nothing,
test_missing_file_is_an_error_entry,
test_check_runs_under_both_commands.
"""

import importlib.util
import json
import os
import sys

import pytest

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "validate_config_under_test", os.path.join(_here, "validate-config.py"))
vc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vc)

# Importable minimal twins of the two audited modules: exactly the surface
# the check pins (the constant, the parser builder, the candidate chain and
# the module's own view of the constant, sc).
SELECT_CELLS_OK = (
    "import argparse\n"
    'DEFAULT_BASE = "origin/master"\n'
    "def build_parser():\n"
    "    parser = argparse.ArgumentParser()\n"
    '    parser.add_argument("--base", default=DEFAULT_BASE)\n'
    "    return parser\n")
ORCH_OK = (
    'DEFAULT_BASE = "origin/master"\n'
    "class _Sc:\n"
    '    DEFAULT_BASE = "origin/master"\n'
    "sc = _Sc()\n"
    "def base_candidates(requested):\n"
    "    fallback = sc.DEFAULT_BASE\n"
    "    candidates = [requested]\n"
    "    if requested not in (fallback, fallback.split('/', 1)[-1]):\n"
    "        candidates.append(fallback)\n"
    "    return candidates\n")
SELECT_SH_OK = "BASE=origin/master\n"
WORKFLOW_OK = ('DEFAULT_BASE_REF=origin/master\n'
               'BASE_REF="${PR_BASE_REF:-$DEFAULT_BASE_REF}"\n'
               'BASE_REF="${BASE_REF:-$DEFAULT_BASE_REF}"\n')


def write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_OK, orch=ORCH_OK,
               sh=SELECT_SH_OK, workflow=WORKFLOW_OK, omit=()):
    """A synthetic repo root with the four audited files; the module's
    REPO_ROOT points at it, so the check reads the copies."""
    root = tmp_path / "repo"
    (root / "tests" / "ci").mkdir(parents=True, exist_ok=True)
    (root / ".github" / "workflows").mkdir(parents=True, exist_ok=True)
    files = {"tests/ci/select-cells.py": sc, "tests/ci/orchestrate.py": orch,
             "tests/select-tests.sh": sh,
             ".github/workflows/ci-dispatch.yml": workflow}
    for rel, text in files.items():
        if rel not in omit:
            (root / rel).write_text(text, encoding="utf-8")
    monkeypatch.setattr(vc, "REPO_ROOT", root)
    return root


def flagged(tmp_path, monkeypatch, **kw):
    """The errors of a check over a synthetic tree with the given overrides."""
    write_tree(tmp_path, monkeypatch, **kw)
    errors = []
    vc.check_selection_default(errors)
    return errors


def test_real_tree_is_in_agreement():
    """The check is green on the repository as committed: the selector
    defaults to the constant, the orchestrator falls back to it, and the
    text spellings agree."""
    errors = []
    vc.check_selection_default(errors)
    assert errors == []


def test_shell_base_drift_is_flagged(tmp_path, monkeypatch):
    """A drifted BASE in tests/select-tests.sh is flagged with the value;
    the quoted spelling must not dodge the text pin."""
    errors = flagged(tmp_path, monkeypatch, sh='BASE="origin/devel"\n')
    assert errors == ["tests/select-tests.sh: the default BASE is "
                      "'origin/devel', expected 'origin/master'"]


def test_shell_base_comment_tail_is_accepted(tmp_path, monkeypatch):
    """A trailing comment on the BASE line is not a drift; the match must
    not jump to a later BASE= line such as the argument handler's
    `BASE="$1"`."""
    commented = 'BASE=origin/master  # pinned by validate-config\nBASE="$1"\n'
    assert flagged(tmp_path, monkeypatch, sh=commented) == []


def test_constantless_selector_is_an_error_entry(tmp_path, monkeypatch):
    """A selector module without the constant: an error entry naming the
    source file, no traceback — and the other pins still run, reporting
    their spellings as found but not comparable."""
    errors = flagged(tmp_path, monkeypatch, sc="X = 1\n")
    assert len(errors) == 3
    assert errors[0] == ("tests/ci/select-cells.py: the DEFAULT_BASE "
                         "constant is not found")
    assert errors[1] == ("tests/select-tests.sh: the default BASE is "
                         "'origin/master' (the DEFAULT_BASE constant is "
                         "missing — not comparable)")
    assert errors[2] == (".github/workflows/ci-dispatch.yml: the "
                         "DEFAULT_BASE_REF spellings are ['origin/master'] "
                         "(the DEFAULT_BASE constant is missing — not "
                         "comparable)")


def test_unimportable_selector_is_an_error_entry(tmp_path, monkeypatch):
    """A selector module that does not import: an error entry, no
    traceback."""
    errors = flagged(tmp_path, monkeypatch, sc="import no_such_module\n")
    assert len(errors) == 3
    assert "tests/ci/select-cells.py: not importable" in errors[0]
    assert "no_such_module" in errors[0]
    assert errors[1] == ("tests/select-tests.sh: the default BASE is "
                         "'origin/master' (the DEFAULT_BASE constant is "
                         "missing — not comparable)")
    assert errors[2] == (".github/workflows/ci-dispatch.yml: the "
                         "DEFAULT_BASE_REF spellings are ['origin/master'] "
                         "(the DEFAULT_BASE constant is missing — not "
                         "comparable)")


def test_raising_parser_body_is_an_error_entry(tmp_path, monkeypatch):
    """A build_parser() that raises: an error entry, no traceback."""
    raising = SELECT_CELLS_OK.replace(
        "    return parser\n",
        '    raise RuntimeError("parser construction is broken")\n')
    errors = flagged(tmp_path, monkeypatch, sc=raising)
    assert len(errors) == 1
    assert "tests/ci/select-cells.py: build_parser() failed" in errors[0]
    assert "parser construction is broken" in errors[0]


def test_default_queried_twice_is_flagged(tmp_path, monkeypatch):
    """A base_candidates() without the remote-qualified/bare guard queries
    the default head twice: the check flags it."""
    unguarded = ORCH_OK.replace(
        "    if requested not in (fallback, fallback.split('/', 1)[-1]):\n",
        "    if True:\n")
    errors = flagged(tmp_path, monkeypatch, orch=unguarded)
    assert len(errors) == 1
    assert "the default base ('origin/master') must not be queried twice" \
        in errors[0]


def test_workflow_constant_drift_is_flagged(tmp_path, monkeypatch):
    """A drifted DEFAULT_BASE_REF in the workflow is flagged; every spelling
    of the constant is compared, not just the first."""
    drifted = WORKFLOW_OK.replace("origin/master", "origin/next")
    two = 'DEFAULT_BASE_REF=origin/master\n' + drifted
    assert flagged(tmp_path, monkeypatch,
                   workflow=drifted) == [
        ".github/workflows/ci-dispatch.yml: the DEFAULT_BASE_REF spellings "
        "are ['origin/next'], expected 'origin/master'"]
    assert flagged(tmp_path, monkeypatch, workflow=two) == [
        ".github/workflows/ci-dispatch.yml: the DEFAULT_BASE_REF spellings "
        "are ['origin/master', 'origin/next'], expected 'origin/master'"]


def test_workflow_env_block_colon_form_is_accepted(tmp_path, monkeypatch):
    """The DEFAULT_BASE_REF constant spelled in the env-block colon form is
    the same pin: the text check tolerates the spelling."""
    colon = '      DEFAULT_BASE_REF: origin/master  # the default branch\n'
    assert flagged(tmp_path, monkeypatch, workflow=colon + WORKFLOW_OK) == []


def test_workflow_fallback_bypass_is_flagged(tmp_path, monkeypatch):
    """A BASE_REF= fallback spelling a branch instead of DEFAULT_BASE_REF —
    in the value or behind a comment that merely mentions the constant."""
    bypass = 'BASE_REF="${PR_BASE_REF:-origin/devel}"\n'
    errors = flagged(tmp_path, monkeypatch, workflow=WORKFLOW_OK + bypass)
    assert len(errors) == 1
    assert "bypasses $DEFAULT_BASE_REF" in errors[0]
    assert "origin/devel" in errors[0]

    poisoned = 'BASE_REF="${BASE_REF:-origin/devel}" # DEFAULT_BASE_REF\n'
    errors = flagged(tmp_path, monkeypatch, workflow=WORKFLOW_OK + poisoned)
    assert len(errors) == 1
    assert "bypasses $DEFAULT_BASE_REF" in errors[0]


def test_selector_default_drift_is_flagged(tmp_path, monkeypatch):
    """The selector's --base must default to the constant, not a literal."""
    drifted = SELECT_CELLS_OK.replace("default=DEFAULT_BASE",
                                      'default="origin/devel"')
    errors = flagged(tmp_path, monkeypatch, sc=drifted)
    assert errors == ["tests/ci/select-cells.py: --base defaults to "
                      "'origin/devel', expected the DEFAULT_BASE constant "
                      "('origin/master')"]


def test_orchestrator_fallback_drift_is_flagged(tmp_path, monkeypatch):
    """The orchestrator's fallback candidate must be the select-cells
    constant, not a literal of its own: a literal append is both a value
    drift and a provenance break."""
    drifted = ORCH_OK.replace("candidates.append(fallback)",
                              'candidates.append("origin/devel")')
    errors = flagged(tmp_path, monkeypatch, orch=drifted)
    assert len(errors) == 2
    assert "the fallback candidate is 'origin/devel'" in errors[0]
    assert "expected the select-cells DEFAULT_BASE ('origin/master')" in \
        errors[0]
    assert errors[1] == ("tests/ci/orchestrate.py: the fallback candidate "
                         "does not follow sc.DEFAULT_BASE (it is a literal, "
                         "not the constant)")


def test_orchestrator_fallback_provenance_is_flagged(tmp_path, monkeypatch):
    """Value equality alone cannot see a literal spelled with today's
    value: the provenance pin substitutes a sentinel for sc.DEFAULT_BASE
    and the fallback must follow it."""
    literal = ORCH_OK.replace("    fallback = sc.DEFAULT_BASE\n",
                              '    fallback = "origin/master"\n')
    errors = flagged(tmp_path, monkeypatch, orch=literal)
    assert errors == ["tests/ci/orchestrate.py: the fallback candidate does "
                      "not follow sc.DEFAULT_BASE (it is a literal, not the "
                      "constant)"]


def test_constantless_selector_masks_nothing(tmp_path, monkeypatch):
    """The checks are independent: a selector without its constant is one
    error entry, and the shell and workflow pins still run — a drifted BASE
    is reported as found but not comparable, not swallowed."""
    errors = flagged(tmp_path, monkeypatch, sc="X = 1\n",
                     sh="BASE=origin/devel\n")
    assert errors == [
        "tests/ci/select-cells.py: the DEFAULT_BASE constant is not found",
        "tests/select-tests.sh: the default BASE is 'origin/devel' "
        "(the DEFAULT_BASE constant is missing — not comparable)",
        ".github/workflows/ci-dispatch.yml: the DEFAULT_BASE_REF spellings "
        "are ['origin/master'] (the DEFAULT_BASE constant is missing — not "
        "comparable)",
    ]


def test_missing_file_is_an_error_entry(tmp_path, monkeypatch):
    """A missing audited file is an error entry, never a traceback."""
    errors = flagged(tmp_path, monkeypatch, omit=("tests/select-tests.sh",))
    assert len(errors) == 1
    assert "tests/select-tests.sh: not readable" in errors[0]


def test_install_field_shape_is_enforced():
    """check_structure rejects a malformed `install` field: an empty argv
    list would crash subprocess.run, so the lists must be non-empty."""
    errors = []
    cell = {"id": "cell-x", "runs-on": "windows-latest",
            "cmake": [], "ctest": None, "install": [[]]}
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert any("'install' must be a list of non-empty argv lists" in e
               for e in errors), errors


@pytest.mark.parametrize("cmd", ["check-structure", "check-coverage"])
def test_check_runs_under_both_commands(tmp_path, monkeypatch, capsys, cmd):
    """Both validate-config commands run the selection-default check: a
    drifted spelling fails either of them."""
    root = write_tree(tmp_path, monkeypatch, sh="BASE=origin/devel\n")
    registry = root / "config.json"
    registry.write_text(json.dumps({"cells": [], "profiles": {}}),
                        encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["validate-config.py", cmd,
                                      "--registry", str(registry)])
    assert vc.main() == 1
    assert "the default BASE is 'origin/devel'" in capsys.readouterr().err
