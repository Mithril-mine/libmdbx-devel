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
And the change-addressed gate pins (the gate is one implementation,
change_addressed_cells() of tests/ci/select-cells.py, which the validator's
gated_cells() loads by import — a second loop over the same profiles would
have drifted from the selector's the day one of them changed, and nothing
compared the two,
https://github.com/Mithril-mine/libmdbx-devel/issues/762):
test_real_gate_is_the_selector_gate,
test_gate_is_the_selector_answer,
test_coverage_proves_the_selector_gate,
test_coverage_gap_in_the_selector_gate_is_flagged,
test_unimportable_selector_gate_is_an_error_entry,
test_gateless_selector_is_an_error_entry,
test_raising_selector_gate_is_an_error_entry,
test_none_answering_selector_gate_is_an_error_entry.
The `install` registry-field shape (check_structure) is pinned separately
by test_install_field_shape_is_enforced at the bottom of this file.
And the checking-first policy pins (check_structure): every test-running
cell carries an explicit -DMDBX_CHECKING>0, and the designated Release
exceptions carry the `checking_exception` field instead — the field is the
one source of truth and a field that lies is an error
(https://github.com/Mithril-mine/libmdbx-devel/issues/752):
test_unchecked_test_cell_names_the_cure,
test_explicit_zero_without_the_field_is_flagged,
test_checking_exception_field_passes,
test_explicit_checking_option_passes,
test_field_with_the_option_is_flagged,
test_field_on_a_build_only_cell_is_flagged,
test_emulator_cell_is_test_running,
test_duplicated_checking_spelling_is_last_wins,
test_build_only_with_emulator_is_flagged,
test_empty_exception_field_is_flagged,
test_false_exception_field_is_flagged,
test_exception_field_on_a_debug_cell_is_flagged,
test_exception_field_with_the_debug_on_is_flagged,
test_boolean_checking_spellings_are_invalid,
test_cmake_valid_checking_values_are_not_invalid,
test_real_registry_satisfies_the_checking_policy.
And the count-statement pins (check_count_statements, run by
check_structure): the counts of the cells and the profiles are stated
nowhere — the registry is the count (its length, a profile's id list, the
change-addressed gate; tests/ci/select-cells.py --profile <name> answers a
profile), so a count stated in the registry notes or the canonical docs
must be a size the registry actually has,
https://github.com/Mithril-mine/libmdbx-devel/issues/751:
test_stale_free_count_is_flagged,
test_true_counts_pass,
test_total_and_cells_assignment_shapes,
test_collision_with_another_profile_is_flagged,
test_zero_and_prefix_only_counts_are_flagged,
test_cell_counts_line_pairs,
test_computed_noun_counts,
test_workflow_header_count_is_flagged,
test_stale_attached_count_is_flagged,
test_stale_table_row_is_flagged,
test_version_tokens_are_not_counts,
test_real_registry_states_no_false_counts,
test_stale_count_fails_the_check_structure_command,
test_malformed_notes_field_is_an_error_entry,
test_non_string_note_element_is_an_error_entry,
test_malformed_zones_notes_field_is_an_error_entry.
And the `list-counts` finder pins (round 4): test_finder_clean_tree_rc0,
test_finder_unaccounted_doc_rc1, test_finder_table_row_printed_rc1.
And the version-duplicate lint pins (check_version_duplicates, run by both
commands): the matrix runs the tests once per build-options combination —
two cells that both carry a ctest resolution while their field-based build
signatures differ only in the version axes (the toolset -T|v142/v143/v145,
the NDK r-series, the runner image version) are one error naming the
group; any cmake-arg difference defeats the comparison, a build_only cell
is exempt, and the comparison is field-based, never name tokens
(https://github.com/Mithril-mine/libmdbx-devel/issues/1282):
test_version_duplicate_pair_is_flagged,
test_version_triple_is_one_group_error,
test_options_differing_pair_is_not_flagged,
test_adopted_bearer_restored_twin_is_flagged,
test_expect_locking_only_difference_is_flagged,
test_build_only_duplicate_is_exempt,
test_version_signature_is_field_based,
test_ndk_version_axis_is_normalized,
test_version_check_runs_under_both_commands,
test_real_registry_has_no_version_duplicates.
And the wall-time-protection pin (check_structure): every non-build-only
member of win-gate or win-nightly carries the ctest.exclude wall-time
protection - a promoted bearer inherits the profile's exclusion the day
it joins:
test_win_full_scope_member_without_exclude_is_flagged.
And the scheduled-scope pins (check_structure +
check_ci_run_call_sites, the runtime-limit SKIP-mechanics policy of
issues #1160/#1279): a ctest selection value that starts with '-' is
rejected (ctest on CMake >= 4.0 parses it as a flag) and every reusable
ci-run.yml call site passes both the `nightly:` and the `scheduled:`
inputs - the two carriers of the scheduled no-skip semantics:
test_dash_leading_ctest_selection_is_flagged,
test_ci_run_call_sites_need_both_marker_inputs,
test_ci_run_call_sites_real_tree_is_complete.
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

# The real selector, for the real-tree gate pin: the gate of the validator
# must be the cells this module answers.
_sc_spec = importlib.util.spec_from_file_location(
    "select_cells_under_test", os.path.join(_here, "select-cells.py"))
sc = importlib.util.module_from_spec(_sc_spec)
_sc_spec.loader.exec_module(sc)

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


# --- the change-addressed gate: one implementation, the selector's
# change_addressed_cells(), which the validator's gated_cells() loads by
# import (see the module docstring).

# Importable minimal twin of the selector for the gate pins: the gate is the
# registry's `gate_cells` key — a value no union over the profiles can
# produce, so a green pin is provenance (the selector's answer), not a
# coincidence of today's membership.
SELECT_CELLS_GATE_OK = (
    "def change_addressed_cells(cfg):\n"
    "    return list(cfg.get('gate_cells', []))\n")

# Ten cells covering every mandatory axis the check-coverage gate proof
# walks (parse_axes derives the axes from the ids): both non-Windows OSes,
# the seven Windows toolchains, the three Windows arches, both CRT modes,
# both shared modes, both build types, a runnable Windows cell; the
# cxx-v143 toolchain has a second x64 carrier, so dropping the arm64 cell
# moves the arm64 axis alone.
GATE_AXES_CELLS = [
    {"id": "linux-gcc-x64-debug", "runs-on": "ubuntu-latest",
     "cmake": [], "ctest": None, "note": ""},
    {"id": "macos-arm64-debug", "runs-on": "macos-latest",
     "cmake": [], "ctest": None, "note": ""},
    {"id": "win-msvc-v145-x64-mscrt-on-shared-on-debug",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-msvc-v143-x64-mscrt-off-shared-off-release",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-mscl-x64-mscrt-on-shared-off-debug",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-mingw-x64-shared-on-debug",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-cxx-v142-win32-shared-off-release",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-cxx-v143-arm64-shared-on-release",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-cxx-v143-x64-mscrt-off-shared-on-debug",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
    {"id": "win-cxx-v145-x64-mscrt-off-shared-on-debug",
     "runs-on": "windows-latest", "cmake": [], "ctest": None, "note": ""},
]
GATE_AXES_IDS = [c["id"] for c in GATE_AXES_CELLS]
WIN_ARM64_ID = "win-cxx-v143-arm64-shared-on-release"
IDS_MINUS_WIN_ARM64 = [i for i in GATE_AXES_IDS if i != WIN_ARM64_ID]
PROFILES_ALL = {"push-quick": GATE_AXES_IDS[:4], "win-gate": GATE_AXES_IDS[4:]}
PROFILES_MINUS_WIN_ARM64 = {
    "push-quick": GATE_AXES_IDS[:4],
    "win-gate": [i for i in GATE_AXES_IDS[4:] if i != WIN_ARM64_ID],
}


def gate_case(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK,
              gate_cells=GATE_AXES_IDS, profiles=PROFILES_ALL):
    """check_coverage() over a synthetic tree whose selector answers
    `gate_cells` and whose profiles spell `profiles`."""
    write_tree(tmp_path, monkeypatch, sc=sc)
    cfg = {"cells": GATE_AXES_CELLS, "profiles": profiles,
           "gate_cells": list(gate_cells)}
    errors = []
    vc.check_coverage(cfg, errors)
    return errors


def test_real_gate_is_the_selector_gate():
    """The registry test the issue asks for: on the repository as committed,
    the gate whose axes check-coverage proves is cell for cell the gate the
    selector answers — the fail-safe pin of test_orchestrate.py, for the
    gate."""
    cfg = json.loads(vc.REGISTRY.read_text(encoding="utf-8"))
    errors = []
    gate = vc.gated_cells(cfg, errors)
    assert errors == []
    assert gate
    assert gate == sc.change_addressed_cells(cfg)


def test_gate_is_the_selector_answer(tmp_path, monkeypatch):
    """The gate is the selector's answer verbatim, not a union rebuilt over
    the profiles a second time: a selector answering cells no profile loop
    can produce is followed — on the second loop this pin fails."""
    write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK)
    cfg = {"cells": [], "profiles": {"push-quick": ["p1"], "win-gate": ["w1"]},
           "gate_cells": ["sentinel-gate-cell"]}
    errors = []
    assert vc.gated_cells(cfg, errors) == ["sentinel-gate-cell"]
    assert errors == []


def test_coverage_proves_the_selector_gate(tmp_path, monkeypatch):
    """check-coverage proves the axes of the gate the selector answers: the
    profiles alone miss the Windows arm64 leg, the selector's gate carries
    the cell, and the proof must go green — on the second loop it flagged a
    leg the running gate does cover."""
    assert gate_case(tmp_path, monkeypatch,
                     profiles=PROFILES_MINUS_WIN_ARM64) == []


def test_coverage_gap_in_the_selector_gate_is_flagged(tmp_path, monkeypatch):
    """The proof runs over the selector's answer, so a real gap in it is
    still seen: the selector's gate without the arm64 cell is flagged even
    though the profiles carry it — on the second loop the gap was invisible
    behind the profile union."""
    errors = gate_case(tmp_path, monkeypatch,
                       gate_cells=IDS_MINUS_WIN_ARM64)
    assert errors == ["COVERAGE-GAP: gate lacks Windows arch 'arm64'"]


def test_unimportable_selector_gate_is_an_error_entry(tmp_path, monkeypatch):
    """A selector that does not import: one error entry, the gate is not
    provable, no traceback."""
    errors = gate_case(tmp_path, monkeypatch, sc="import no_such_module\n")
    assert len(errors) == 1
    assert "tests/ci/select-cells.py: not importable" in errors[0]
    assert "no_such_module" in errors[0]


def test_gateless_selector_is_an_error_entry(tmp_path, monkeypatch):
    """A selector without the accessor: an error entry naming the pin, no
    traceback."""
    errors = gate_case(tmp_path, monkeypatch, sc="X = 1\n")
    assert errors == ["tests/ci/select-cells.py: change_addressed_cells() "
                      "is not found (the gate is pinned through it)"]


def test_raising_selector_gate_is_an_error_entry(tmp_path, monkeypatch):
    """A change_addressed_cells() that raises: an error entry, no
    traceback."""
    raising = SELECT_CELLS_GATE_OK.replace(
        "    return list(cfg.get('gate_cells', []))\n",
        "    raise RuntimeError('gate exploded')\n")
    errors = gate_case(tmp_path, monkeypatch, sc=raising)
    assert len(errors) == 1
    assert ("tests/ci/select-cells.py: change_addressed_cells() failed"
            in errors[0])


def test_none_answering_selector_gate_is_an_error_entry(
        tmp_path, monkeypatch):
    """A change_addressed_cells() that answers None: one error entry naming
    the accessor and the actual type, gated_cells() is None — and
    check-coverage is red, not a silent green."""
    none = SELECT_CELLS_OK.replace(
        "    return parser\n",
        "    return parser\n"
        "\n"
        "def change_addressed_cells(cfg):\n"
        "    return None\n")
    root = write_tree(tmp_path, monkeypatch, sc=none)
    cfg = {"cells": GATE_AXES_CELLS, "profiles": PROFILES_ALL,
           "gate_cells": list(GATE_AXES_IDS)}
    errors = []
    assert vc.gated_cells(cfg, errors) is None
    assert errors == ["tests/ci/select-cells.py: change_addressed_cells() "
                      "returned NoneType instead of a list of cell ids "
                      "(the gate is pinned through it)"]
    registry = root / "config.json"
    registry.write_text(json.dumps(cfg), encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["validate-config.py", "check-coverage",
                                      "--registry", str(registry)])
    assert vc.main() == 1


def test_install_field_shape_is_enforced():
    """check_structure rejects a malformed `install` field: the runner's
    install loop would crash on an empty argv list (subprocess argv) or
    silently mis-run a non-list element, so the field must be a non-empty
    list of non-empty argv lists of non-empty strings; a well-formed field
    passes and the cells without the field are unconstrained."""
    def cell_with(install):
        cell = {"id": "cell-x", "runs-on": "windows-latest",
                "cmake": ["-DCMAKE_BUILD_TYPE=Debug", "-DMDBX_CHECKING=2"],
                "ctest": None, "note": "t"}
        if install is not None:
            cell["install"] = install
        return cell

    errors = []
    vc.check_structure({"cells": [cell_with([["pacman", "-S", "pkg"]])],
                        "profiles": {}}, errors)
    assert errors == []

    for bad in ([], [[]], [["pacman", ""]], [["pacman", "  "]],
                [["pacman"], []], "pacman -S", [["pacman", 1]]):
        errors = []
        vc.check_structure({"cells": [cell_with(bad)], "profiles": {}}, errors)
        assert any("'install' must be a list of non-empty argv lists" in e
                   for e in errors), bad

    errors = []
    vc.check_structure({"cells": [cell_with(None)], "profiles": {}}, errors)
    assert errors == []


# --- the checking-first policy (check_structure): every test-running cell
# (= not build_only; run-cell.py runs ctest or the emulator smoke on it)
# carries an explicit -DMDBX_CHECKING>0, and the designated Release
# exceptions carry the reason in the `checking_exception` field instead —
# the field is the one source of truth, so a field that lies (next to the
# option it contradicts, or on a build_only cell the policy does not reach)
# is an error.

def checking_cell(checking=None, exception=None, build_only=False):
    """A Release test-running cell with the given -DMDBX_CHECKING spelling
    and the given `checking_exception` field."""
    cell = {"id": "linux-gcc-x64-release", "runs-on": "ubuntu-latest",
            "cmake": ["-DCMAKE_BUILD_TYPE=Release"], "ctest": None,
            "note": "t"}
    if checking is not None:
        cell["cmake"].append(checking)
    if exception is not None:
        cell["checking_exception"] = exception
    if build_only:
        cell["build_only"] = True
    return cell


def test_unchecked_test_cell_names_the_cure():
    """A test-running cell with no explicit MDBX_CHECKING and no field: one
    error naming the cell id and the cure (the option or the field)."""
    errors = []
    vc.check_structure({"cells": [checking_cell()], "profiles": {}}, errors)
    assert len(errors) == 1
    assert "linux-gcc-x64-release" in errors[0]
    assert "checking_exception" in errors[0]


def test_explicit_zero_without_the_field_is_flagged():
    """An explicit -DMDBX_CHECKING=0 without the field is the same breach as
    no spelling at all: the policy wants the option >0 or the designated
    exception."""
    errors = []
    vc.check_structure({"cells": [checking_cell(checking="-DMDBX_CHECKING=0")],
                        "profiles": {}}, errors)
    assert len(errors) == 1
    assert "linux-gcc-x64-release" in errors[0]


def test_checking_exception_field_passes():
    """The designated exception: Release, explicit CHECKING=0, the field
    with the reason — green."""
    errors = []
    vc.check_structure({"cells": [checking_cell(
        checking="-DMDBX_CHECKING=0",
        exception="the designated Release exception: debug fully off")],
        "profiles": {}}, errors)
    assert errors == []


def test_explicit_checking_option_passes():
    """The policy's normal leg: an explicit -DMDBX_CHECKING>0, no field."""
    errors = []
    vc.check_structure({"cells": [checking_cell(checking="-DMDBX_CHECKING=2")],
                        "profiles": {}}, errors)
    assert errors == []


def test_field_with_the_option_is_flagged():
    """The field next to an explicit -DMDBX_CHECKING>0 contradicts the
    option: one of the two must go."""
    errors = []
    vc.check_structure({"cells": [checking_cell(
        checking="-DMDBX_CHECKING=2", exception="a stale reason")],
        "profiles": {}}, errors)
    assert len(errors) == 1
    assert "contradicts" in errors[0]


def test_field_on_a_build_only_cell_is_flagged():
    """The field on a build_only cell lies — build-only cells run no tests,
    the policy does not reach them, so the field names a constraint that
    does not exist."""
    errors = []
    vc.check_structure({"cells": [checking_cell(build_only=True,
                                                exception="no tests run")],
                        "profiles": {}}, errors)
    assert len(errors) == 1
    assert "build_only" in errors[0]


def test_emulator_cell_is_test_running():
    """The emulator cells run their smoke via the `emulator` field (no
    build_only, no ctest), so the policy reaches them: without the option or
    the field the cell is flagged, with the option (the android emulator
    pilot as committed) it is green."""
    cell = checking_cell()
    cell["emulator"] = {"api-level": 30, "arch": "x86_64"}
    errors = []
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert len(errors) == 1
    assert "linux-gcc-x64-release" in errors[0]

    cell["cmake"].append("-DMDBX_CHECKING=1")
    errors = []
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert errors == []


def test_duplicated_checking_spelling_is_last_wins():
    """A repeated -DMDBX_CHECKING spelling takes its last value, like the
    cmake command line and the census parser: 2 then 0 builds unchecked and
    is flagged, 0 then 2 builds checked and passes."""
    cell = checking_cell()
    cell["cmake"] += ["-DMDBX_CHECKING=2", "-DMDBX_CHECKING=0"]
    errors = []
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert len(errors) == 1
    assert "linux-gcc-x64-release" in errors[0]

    cell["cmake"] = ["-DCMAKE_BUILD_TYPE=Release",
                     "-DMDBX_CHECKING=0", "-DMDBX_CHECKING=2"]
    errors = []
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert errors == []


def test_build_only_with_emulator_is_flagged():
    """build_only with the emulator field: run-cell.py runs the emulator
    smoke before the build_only check, so the cell runs tests — the shape
    is a structural error, symmetric to build_only with non-null ctest."""
    cell = checking_cell()
    cell["build_only"] = True
    cell["emulator"] = {"api-level": 30, "arch": "x86_64"}
    errors = []
    vc.check_structure({"cells": [cell], "profiles": {}}, errors)
    assert len(errors) == 1
    assert "build_only with the emulator field" in errors[0]


def test_win_full_scope_member_without_exclude_is_flagged():
    """A non-build-only member of win-gate or win-nightly must carry the
    ctest.exclude wall-time protection: a promoted bearer without it is
    flagged, with the exclusion green - and a build_only member runs no
    tests and is exempt."""
    def member(cid, exclude=None, build_only=False):
        cell = {"id": cid, "runs-on": "windows-latest",
                "cmake": ["-T|v145", "-DCMAKE_BUILD_TYPE=Debug",
                          "-DMDBX_CHECKING=2"],
                "ctest": None, "note": "t"}
        if exclude is not None:
            cell["ctest"] = {"exclude": exclude}
        if build_only:
            cell["build_only"] = True
        return cell

    cfg = {"cells": [member("win-cxx-promoted")],
           "profiles": {"win-gate": ["win-cxx-promoted"]}}
    errors = []
    vc.check_structure(cfg, errors)
    assert any("win-cxx-promoted" in e and "ctest.exclude" in e
               for e in errors)

    cfg["cells"][0]["ctest"] = {"exclude": "crunched-delete|-full$"}
    errors = []
    vc.check_structure(cfg, errors)
    assert not any("ctest.exclude" in e for e in errors)

    cell = cfg["cells"][0]
    cell["ctest"] = None
    cell["build_only"] = True
    errors = []
    vc.check_structure(cfg, errors)
    assert not any("ctest.exclude" in e for e in errors)


def test_real_registry_satisfies_the_checking_policy():
    """The repository as committed: every test-running cell carries the
    explicit option or the field, and every field names a real exception."""
    cfg = json.loads(vc.REGISTRY.read_text(encoding="utf-8"))
    errors = []
    vc.check_structure(cfg, errors)
    assert errors == []


# --- the round-2 pins of the two rules the first review left loose: the
# shape of an exception cell (a non-empty reason on the Release build with
# the debug off) and a spelled -DMDBX_CHECKING being a value CMake accepts.

def test_empty_exception_field_is_flagged():
    """An empty or whitespace-only `checking_exception`: the field must be
    a non-empty string with the reason."""
    for field in ("", "   "):
        errors = []
        vc.check_structure({"cells": [checking_cell(
            checking="-DMDBX_CHECKING=0", exception=field)],
            "profiles": {}}, errors)
        assert len(errors) == 1
        assert "non-empty string" in errors[0]


def test_false_exception_field_is_flagged():
    """A non-string `checking_exception` (false): the same shape error,
    naming the value."""
    errors = []
    vc.check_structure({"cells": [checking_cell(
        checking="-DMDBX_CHECKING=0", exception=False)],
        "profiles": {}}, errors)
    assert len(errors) == 1
    assert "non-empty string" in errors[0]
    assert "False" in errors[0]


def test_exception_field_on_a_debug_cell_is_flagged():
    """The field names a Release exception: a cell of any other build type
    carrying it is an error naming the build type the cell actually gets
    (Debug, and RelWithDebInfo — the checked tier's own type)."""
    for build_type in ("Debug", "RelWithDebInfo"):
        cell = checking_cell(checking="-DMDBX_CHECKING=0",
                             exception="a reason")
        cell["cmake"][0] = f"-DCMAKE_BUILD_TYPE={build_type}"
        errors = []
        vc.check_structure({"cells": [cell], "profiles": {}}, errors)
        assert len(errors) == 1, build_type
        assert f"the cell builds '{build_type}'" in errors[0], build_type


def test_exception_field_with_the_debug_on_is_flagged():
    """The field names the debug fully off: an explicit -DMDBX_DEBUG above
    0 on the exception cell is an error - the integer 1 and the ON
    spelling (which CMakeLists.txt resolves to 2) alike."""
    for arg, spelled in (("-DMDBX_DEBUG=1", "-DMDBX_DEBUG=1"),
                         ("-DMDBX_DEBUG=ON", "-DMDBX_DEBUG=2")):
        cell = checking_cell(checking="-DMDBX_CHECKING=0",
                             exception="a reason")
        cell["cmake"].append(arg)
        errors = []
        vc.check_structure({"cells": [cell], "profiles": {}}, errors)
        assert len(errors) == 1, arg
        assert spelled in errors[0], arg


def test_boolean_checking_spellings_are_invalid():
    """=TRUE, =YES and a quoted "2" are values CMake rejects (the configure
    FATAL_ERRORs): one invalid-value error per cell, no policy error."""
    for arg in ("-DMDBX_CHECKING=TRUE", "-DMDBX_CHECKING=YES",
                '-DMDBX_CHECKING="2"'):
        errors = []
        vc.check_structure({"cells": [checking_cell(checking=arg)],
                            "profiles": {}}, errors)
        assert len(errors) == 1, arg
        assert "a value CMake rejects" in errors[0], arg
        assert arg.split("=", 1)[1] in errors[0], arg
        assert "checking_exception" not in errors[0], arg


def test_cmake_valid_checking_values_are_not_invalid():
    """The values CMake accepts spell as the policy reads them: ON and the
    :BOOL=ON form and 2 are checked (green), while OFF, 0 and -1 are valid
    but unchecked - only the policy error, never an invalid-value one."""
    for arg in ("-DMDBX_CHECKING=ON", "-DMDBX_CHECKING:BOOL=ON",
                "-DMDBX_CHECKING=1", "-DMDBX_CHECKING=2",
                "-DMDBX_CHECKING=3"):
        errors = []
        vc.check_structure({"cells": [checking_cell(checking=arg)],
                            "profiles": {}}, errors)
        assert errors == [], arg
    for arg in ("-DMDBX_CHECKING=OFF", "-DMDBX_CHECKING=0",
                "-DMDBX_CHECKING=-1"):
        errors = []
        vc.check_structure({"cells": [checking_cell(checking=arg)],
                            "profiles": {}}, errors)
        assert len(errors) == 1, arg
        assert "checking_exception" in errors[0], arg
        assert "CMake rejects" not in errors[0], arg
# --- the count statements (check_structure -> check_count_statements): the
# counts of the cells and the profiles are stated nowhere - the registry is
# the count - and a count statement that reappears in the prose is verified
# per statement against the one quantity its own words name (the total, a
# named profile's size, the computed noun count), never against a union of
# the registry's sizes: a number answering any size would pass beside the
# profile it names and beside a zero registry.


def count_cfg(notes=(), zones=None):
    """A small registry: 5 cells, push-quick of 3, win-gate of 2 (the
    change-addressed gate is their union of 5), 4 common prefixes."""
    return {"cells": [{"id": f"c{i}"} for i in range(5)],
            "profiles": {"push-quick": ["c0", "c1", "c2"],
                         "win-gate": ["c3", "c4"]},
            "common_prefixes": ["src/", "cmake/", "tests/", "docs/"],
            "notes": list(notes),
            "zones_notes": zones or ""}


def test_stale_free_count_is_flagged():
    """A stated cell count off the registry total: one error naming the
    place and the actual total."""
    errors = []
    vc.check_count_statements(
        count_cfg(notes=("nightly runs the gate: 99 cells on every push",)),
        errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry note[0]:")
    assert "99" in errors[0]


def test_true_counts_pass():
    """The counts the registry really has - the total on a line of its own,
    a profile's size attached to its name - are green."""
    errors = []
    vc.check_count_statements(count_cfg(notes=(
        "the fail-safe runs 5 cells\npush-quick profile: 3 cells, "
        "fast scope")), errors)
    assert errors == []
    errors = []
    vc.check_count_statements(count_cfg(
        zones="the nightly set: push-quick 3 and win-gate 2\n"
              "the fail-safe runs 5 cells"), errors)
    assert errors == []


def test_total_and_cells_assignment_shapes():
    """'total=N' and 'cells=N' (and the colon form) are statements about
    the registry total - the true value green, a stale one flagged."""
    errors = []
    vc.check_count_statements(count_cfg(
        notes=("total=5 everywhere; cells: 5 in the registry; "
               "cells=5 after the rework",)), errors)
    assert errors == []
    errors = []
    vc.check_count_statements(count_cfg(notes=("total=175",)), errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry note[0]:")
    assert "total=175" in errors[0]
    assert "holds 5 cells" in errors[0]


def test_collision_with_another_profile_is_flagged():
    """A number beside a profile name answers that profile alone: 5 is the
    total here, yet beside 'push-quick' it states push-quick's size - the
    collision with another profile's size (win-gate holds 2, the union
    would have accepted 5) is flagged."""
    errors = []
    vc.check_count_statements(count_cfg(
        zones="push-quick: 5 cells, fast scope"), errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry zones_notes:")
    assert "holds 3" in errors[0]


def test_zero_and_prefix_only_counts_are_flagged():
    """A count is not accepted for answering some other registry quantity:
    '0 cells' on a non-empty registry and '4 cells' where 4 is only the
    common-prefix count are both flagged."""
    for note, stale in (("the sweep found 0 cells", "0 cells"),
                        ("the set holds 4 cells", "4 cells")):
        errors = []
        vc.check_count_statements(count_cfg(notes=(note,)), errors)
        assert len(errors) == 1, note
        assert f"no computed set of the registry holds {stale}" in \
            errors[0], note


def test_cell_counts_line_pairs():
    """On a 'cell counts' line every name=value pair is a statement: the
    total and the profile names verify, any other name is an error - the
    registry's own earlier 'linux=23' shape cannot pass silently."""
    errors = []
    vc.check_count_statements(count_cfg(notes=(
        "cell counts: total=5, push-quick=3, win-gate=2 - all stated",)), errors)
    assert errors == []
    errors = []
    vc.check_count_statements(count_cfg(notes=(
        "cell counts: linux=29, total=5",)), errors)
    assert len(errors) == 1
    assert "not a verifiable count statement" in errors[0]
    assert "linux=29" in errors[0]


def test_computed_noun_counts():
    """'<N> build-only', '<N> emulators', '<N> profiles' and '<N> entries'
    are verified against the computed count of the noun, not the union:
    with one build-only cell and one emulator cell in the registry the
    true 1s are green, and the stale 2/0/3/5 are each flagged once with
    the noun's word in the message."""
    cfg = count_cfg()
    cfg["cells"][0]["build_only"] = True
    cfg["cells"][1]["emulator"] = {"api-level": 30}
    errors = []
    vc.check_count_statements(cfg, errors)
    assert errors == []
    for note in ("the matrix drives 1 build-only",
                 "the fleet runs 1 emulators",
                 "2 profiles registered",
                 "4 entries listed"):
        scoped = dict(cfg)
        scoped["notes"] = [note]
        errors = []
        vc.check_count_statements(scoped, errors)
        assert errors == [], (note, errors)
    for stale, word in (("2 build-only", "counts 1 build-only cells"),
                        ("0 emulators", "counts 1 emulator cells"),
                        ("3 profiles", "counts 2 profiles"),
                        ("5 entries", "counts 4 common prefixes")):
        scoped = dict(cfg)
        scoped["notes"] = [f"the records say {stale}"]
        errors = []
        vc.check_count_statements(scoped, errors)
        assert len(errors) == 1, (stale, errors)
        assert word in errors[0], (stale, errors)


def test_workflow_header_count_is_flagged(tmp_path, monkeypatch):
    """The workflow headers are scanned: a stale count planted in one is
    an error naming the workflow file (the incident's own location)."""
    root = write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK)
    docs = root / "docs" / "engineering"
    docs.mkdir(parents=True, exist_ok=True)
    (docs / "testing-infra-v3.md").write_text("", encoding="utf-8")
    (docs / "workflows.md").write_text("", encoding="utf-8")
    (root / "tests" / "AGENTS.md").write_text("", encoding="utf-8")
    workflows = root / ".github" / "workflows"
    workflows.mkdir(parents=True, exist_ok=True)
    (workflows / "ci-linux.yml").write_text(
        "name: ci-linux\n\n"
        "# The nightly resolve runs the linux-nightly profile (14 registry "
        "cells) with the full ctest scope.\n", encoding="utf-8")
    errors = []
    vc.check_count_statements(count_cfg(), errors)
    assert len(errors) == 1
    assert errors[0].startswith(".github/workflows/ci-linux.yml:")
    assert "no computed set of the registry holds 14 cells" in errors[0]


def test_stale_attached_count_is_flagged():
    """A number attached to a profile name must be that profile's size: the
    error names the place, the stated number and the actual one."""
    errors = []
    vc.check_count_statements(count_cfg(
        zones="the nightly set: push-quick 7 and win-gate 2"), errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry zones_notes:")
    assert "push-quick 7" in errors[0]
    assert "holds 3" in errors[0]


def test_stale_table_row_is_flagged(tmp_path, monkeypatch):
    """The profile table's count column is checked row by row — in the
    flush-left table of testing-infra-v3.md and in the indented copy of
    workflows.md alike: a stale row names the doc and the actual profile
    size."""
    root = write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK)
    docs = root / "docs" / "engineering"
    docs.mkdir(parents=True, exist_ok=True)
    (root / "tests" / "AGENTS.md").write_text("", encoding="utf-8")
    (docs / "testing-infra-v3.md").write_text(
        "| Profile | Cells | Use |\n|---|---|---|\n"
        "| `push-quick` | 13 | every push |\n", encoding="utf-8")
    (docs / "workflows.md").write_text(
        "- **Profile table**:\n\n  | Profile | Cells | Use |\n"
        "  |---|---|---|\n  | `win-gate` | 99 | the Windows axis |\n",
        encoding="utf-8")
    errors = []
    vc.check_count_statements(count_cfg(), errors)
    assert len(errors) == 2
    assert errors[0].startswith("docs/engineering/testing-infra-v3.md:")
    assert "states 13" in errors[0]
    assert "holds 3" in errors[0]
    assert errors[1].startswith("docs/engineering/workflows.md:")
    assert "states 99" in errors[1]
    assert "holds 2" in errors[1]


def test_version_tokens_are_not_counts():
    """The digits of dotted and hyphenated tokens, the spelled-out counts
    and the size/percent qualifiers are not count statements: ubuntu-24.04
    cell, mingw-32 cells, API-30 x86_64 AVD, "three cells", 64-bit cells,
    100% of the cells — all green."""
    errors = []
    vc.check_count_statements(count_cfg(notes=(
        "exactly one ubuntu-24.04 cell (the old-image compat); the mingw-32 "
        "cells; boots an API-30 x86_64 AVD; macos carries three cells of "
        "the flavor; runs on 64-bit cells; covers 100% of the cells",)),
        errors)
    assert errors == []


def test_real_registry_states_no_false_counts():
    """The repository as committed states no counts in the notes or the
    canonical docs — the check is green without an error entry."""
    cfg = json.loads(vc.REGISTRY.read_text(encoding="utf-8"))
    errors = []
    vc.check_count_statements(cfg, errors)
    assert errors == []


def test_stale_count_fails_the_check_structure_command(tmp_path, monkeypatch,
                                                       capsys):
    """check-structure runs the count check: a stale stated count fails the
    command (the validate-config job)."""
    root = write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK)
    registry = root / "config.json"
    registry.write_text(json.dumps(count_cfg(
        notes=("the nightly set: push-quick 7 and win-gate 2",))),
        encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["validate-config.py",
                                      "check-structure",
                                      "--registry", str(registry)])
    assert vc.main() == 1
    assert "push-quick 7" in capsys.readouterr().err


def test_malformed_notes_field_is_an_error_entry():
    """A string where the notes list is expected: one error entry naming
    the field and the expected type — not a silent skip (a string scans as
    one-character "notes", and every stated count in it stays invisible)."""
    cfg = count_cfg()
    cfg["notes"] = "the registry holds 999 cells"
    errors = []
    vc.check_count_statements(cfg, errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry notes:")
    assert "a list is expected" in errors[0]


def test_non_string_note_element_is_an_error_entry():
    """A non-string element in the notes: one error per element naming its
    index and type, the string notes around it are still scanned."""
    cfg = count_cfg()
    cfg["notes"] = ["nightly runs 99 cells", 42, None]
    errors = []
    vc.check_count_statements(cfg, errors)
    assert len(errors) == 3
    assert errors[0].startswith("registry notes[1]:")
    assert "got int" in errors[0]
    assert errors[1].startswith("registry notes[2]:")
    assert "got NoneType" in errors[1]
    assert "registry note[0]" in errors[2]
    assert "99" in errors[2]


def test_malformed_zones_notes_field_is_an_error_entry():
    """A list where the zones_notes string is expected: one error entry
    naming the field and the expected type — the scan is skipped, not a
    TypeError."""
    cfg = count_cfg()
    cfg["zones_notes"] = ["push-quick 7 and win-gate 2"]
    errors = []
    vc.check_count_statements(cfg, errors)
    assert len(errors) == 1
    assert errors[0].startswith("registry zones_notes:")
    assert "a string is expected" in errors[0]


# --- the `list-counts` finder pins (round 4): the finder shares the
# check's shapes and table-row patterns, reports the prose-guard errors,
# returns 1 when anything is UNACCOUNTED (main() propagates it) - a
# hand-written count cannot hide outside the checked places.

def finder_cfg():
    """A well-formed registry whose counts are internally consistent: 14
    cells, push-quick of 12, win-gate of 2 (one build-only, one the
    emulator pilot carrying the full-scope exclusion the win-gate
    membership requires; the exclude is re-spelled like the registry's -
    a dash-leading pattern is a CMake >= 4.0 -E flag error)."""
    return {"cells": [
        {"id": f"p{i}", "runs-on": "ubuntu-latest",
         "cmake": ["-DCMAKE_BUILD_TYPE=RelWithDebInfo", "-DMDBX_CHECKING=2"],
         "ctest": None, "note": "t"} for i in range(12)] + [
        {"id": "w0", "runs-on": "ubuntu-latest",
         "cmake": ["-DCMAKE_BUILD_TYPE=Release", "-DMDBX_CHECKING=2"],
         "ctest": None, "note": "t", "build_only": True},
        {"id": "w1", "runs-on": "ubuntu-latest",
         "cmake": ["-DCMAKE_BUILD_TYPE=Release", "-DMDBX_CHECKING=2"],
         "ctest": {"exclude": ".*-full$"}, "note": "t",
         "emulator": {"api-level": 30, "arch": "x86_64"}}],
        "profiles": {"push-quick": [f"p{i}" for i in range(12)],
                     "win-gate": ["w0", "w1"]},
        "common_prefixes": [],
        "notes": [], "zones_notes": ""}


def finder_tree(tmp_path, monkeypatch, docs=None, rows=None):
    """A synthetic repo with the scanned docs; `docs` and `rows` are
    {filename: text} extras planted into docs/engineering (an unaccounted
    count) and into testing-infra-v3.md (a table row)."""
    root = write_tree(tmp_path, monkeypatch, sc=SELECT_CELLS_GATE_OK)
    (root / "CMakeLists.txt").write_text(
        'add_option(MDBX BUILD_CXX "Build the C++ API" AUTO)\n',
        encoding="utf-8")
    docs_dir = root / "docs" / "engineering"
    docs_dir.mkdir(parents=True, exist_ok=True)
    (docs_dir / "testing-infra-v3.md").write_text(
        (rows or "") or "\n", encoding="utf-8")
    (docs_dir / "workflows.md").write_text("\n", encoding="utf-8")
    (root / "tests" / "AGENTS.md").write_text("\n", encoding="utf-8")
    for filename, text in (docs or {}).items():
        (docs_dir / filename).write_text(text, encoding="utf-8")
    registry = root / "config.json"
    registry.write_text(json.dumps(finder_cfg()), encoding="utf-8")
    return root, registry


def finder_main(tmp_path, monkeypatch, capsys, registry):
    monkeypatch.setattr(sys, "argv", ["validate-config.py", "list-counts",
                                      "--registry", str(registry)])
    rc = vc.main()
    return rc, capsys.readouterr().out


def test_finder_clean_tree_rc0(tmp_path, monkeypatch, capsys):
    """A clean tree: the finder exits 0 and prints no statement."""
    root, registry = finder_tree(tmp_path, monkeypatch)
    monkeypatch.setattr(vc, "REPO_ROOT", root)
    rc, out = finder_main(tmp_path, monkeypatch, capsys, registry)
    assert rc == 0
    assert "0 statement(s) (0 accounted, 0 UNACCOUNTED)" in out


def test_finder_unaccounted_doc_rc1(tmp_path, monkeypatch, capsys):
    """A count statement in a doc outside the checked places: printed as
    UNACCOUNTED and the finder exits 1."""
    root, registry = finder_tree(tmp_path, monkeypatch, docs={
        "history.md": "the old gate was a fixed list of 25 cells\n"})
    monkeypatch.setattr(vc, "REPO_ROOT", root)
    rc, out = finder_main(tmp_path, monkeypatch, capsys, registry)
    assert rc == 1
    assert "docs/engineering/history.md" in out
    assert "UNACCOUNTED" in out
    assert "25 cells" in out


def test_finder_table_row_printed_rc1(tmp_path, monkeypatch, capsys):
    """A table row is one of the shapes: a planted row in a doc outside
    the checked places is printed with its line number, marked UNACCOUNTED,
    and the finder exits 1 (a stale row in a checked place is
    check-structure's own failure)."""
    root, registry = finder_tree(tmp_path, monkeypatch, docs={
        "history.md": "| Profile | Cells | Use |\n|---|---|---|\n"
                      "| `push-quick` | 13 | every push |\n"})
    monkeypatch.setattr(vc, "REPO_ROOT", root)
    rc, out = finder_main(tmp_path, monkeypatch, capsys, registry)
    assert rc == 1
    assert "docs/engineering/history.md:3:" in out
    assert "the table row of 'push-quick' states 13" in out
    assert "UNACCOUNTED" in out


def test_census_errors_flow_under_check_coverage(tmp_path, monkeypatch,
                                                 capsys):
    """A cell carrying an unknown -DMDBX_* arg: the census's error flows to
    the live list and check-coverage fails (rc=1) - the round-3 throwaway
    list at the census call site discarded every census error."""
    root, registry = finder_tree(tmp_path, monkeypatch)
    cfg = json.loads(registry.read_text(encoding="utf-8"))
    cfg["cells"].append({"id": "odd", "runs-on": "ubuntu-latest",
                         "cmake": ["-DCMAKE_BUILD_TYPE=Release",
                                   "-DMDBX_CHECKING=2", "-DMDBX_FOO=1"],
                         "ctest": None, "note": "t"})
    registry.write_text(json.dumps(cfg), encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["validate-config.py", "check-coverage",
                                      "--registry", str(registry)])
    assert vc.main() == 1
    assert "MDBX_FOO is not an add_option option" in capsys.readouterr().err


def test_finder_malformed_registry_rc1(tmp_path, monkeypatch, capsys):
    """A malformed cell shape: list-counts reports the check-structure
    entries after the statement listing and exits non-zero."""
    root, registry = finder_tree(tmp_path, monkeypatch)
    cfg = json.loads(registry.read_text(encoding="utf-8"))
    cfg["cells"].append({"id": "broken"})
    registry.write_text(json.dumps(cfg), encoding="utf-8")
    monkeypatch.setattr(vc, "REPO_ROOT", root)
    monkeypatch.setattr(sys, "argv", ["validate-config.py", "list-counts",
                                      "--registry", str(registry)])
    assert vc.main() != 0
    assert "broken: missing 'runs-on'" in capsys.readouterr().out


def test_free_counts_against_computed_sums(tmp_path, monkeypatch):
    """The round-5 sentences: a free '<N> cells' is verified against the
    computed set sums (the total, the change-addressed gate, the
    fail-safe, the profile sizes) and never attached to a profile name
    after a clause boundary; the stale variants fail naming the
    quantities."""
    pq = [f"p{i}" for i in range(12)]
    wg = [f"w{i}" for i in range(9)]
    full = pq[:6] + wg[:5] + [f"f{i}" for i in range(13)]
    cells = [{"id": i} for i in set(pq) | set(wg) | set(full) |
             {f"x{i}" for i in range(6)}]
    cfg = {"cells": cells,
           "profiles": {"push-quick": pq, "win-gate": wg, "full": full},
           "common_prefixes": [], "notes": [], "zones_notes": ""}
    import types
    sc = types.ModuleType("sc")
    sc.change_addressed_cells = lambda c: list(dict.fromkeys(pq + wg))
    monkeypatch.setattr(vc, "_import_rel",
                        lambda rel, mod, errors:
                        sc if "select-cells" in rel else None)
    for sentence in ("The push-quick profile picks 12 cells; the union "
                     "totals 21 cells.",
                     "the change-addressed gate has 21 cells "
                     "(push-quick 12 + win-gate 9)",
                     "the fail-safe covers the gate plus full = 34 cells"):
        scoped = dict(cfg)
        scoped["zones_notes"] = sentence
        errors = []
        vc.check_count_statements(scoped, errors)
        assert errors == [], (sentence, errors)
    for sentence, stale in (("The push-quick profile picks 12 cells; the "
                             "union totals 22 cells.", "22 cells"),
                            ("the change-addressed gate has 22 cells "
                             "(push-quick 12 + win-gate 9)", "22 cells")):
        scoped = dict(cfg)
        scoped["zones_notes"] = sentence
        errors = []
        vc.check_count_statements(scoped, errors)
        assert len(errors) == 1, (sentence, errors)
        assert stale in errors[0], (sentence, errors)
        assert "no computed set of the registry holds" in errors[0], \
            (sentence, errors)


def test_d_space_form_and_trimmed_value():
    """-D MDBX_CHECKING=2 (the argv spelling with the space) and a
    trailing-space value are classified like the plain form: checked."""
    for arg in ("-D MDBX_CHECKING=2", "-DMDBX_CHECKING=2 "):
        errors = []
        vc.check_structure({"cells": [checking_cell(checking=arg)],
                            "profiles": {}}, errors)
        assert errors == [], arg


# --- the version-duplicate lint (check_version_duplicates, run by both
# validate-config commands): the matrix runs the tests once per
# build-options combination - two cells that both carry a ctest resolution
# while their field-based build signatures differ only in the version axes
# (the toolset -T|v142/v143/v145, the NDK r-series, the runner image
# version) are one error naming the whole group; any cmake-arg difference
# defeats the comparison, a build_only cell is exempt, and the comparison
# is field-based, never name tokens
# (https://github.com/Mithril-mine/libmdbx-devel/issues/1282).


def win_cell(cid, toolset, runner="windows-latest", standard="17", extra=(),
             build_only=None):
    """A minimal win-cxx cell: the toolset arg and the runner label are the
    version axes, `extra` carries the defeating build options."""
    cmake = ["-A|x64", f"-T|{toolset}", "-DCMAKE_BUILD_TYPE=Debug",
             f"-DCMAKE_CXX_STANDARD={standard}",
             "-DMDBX_CHECKING=2", "-DMDBX_DEBUG=1"]
    cmake.extend(extra)
    cell = {"id": cid, "runs-on": runner, "cmake": cmake, "ctest": None,
            "note": "t"}
    if build_only is not None:
        cell["build_only"] = build_only
    return cell


def dup_errors(*cells):
    errors = []
    vc.check_version_duplicates({"cells": list(cells)}, errors)
    return errors


def test_version_duplicate_pair_is_flagged():
    """Two test cells differing only in the toolset version and the runner
    image version (the v142/win-2022 vs v143/windows-latest shape of the
    flipped matrix): one error naming both ids and the cure."""
    errors = dup_errors(win_cell("win-cxx-a", "v142", runner="windows-2022"),
                        win_cell("win-cxx-b", "v143"))
    assert len(errors) == 1
    assert "win-cxx-a, win-cxx-b" in errors[0]
    assert "build_only" in errors[0]
    assert "once per build-options combination" in errors[0]


def test_version_triple_is_one_group_error():
    """The v142/v143/v145 trio of one combination is one error naming all
    three cells - a group message, not a per-pair flood."""
    errors = dup_errors(win_cell("win-cxx-a", "v142"),
                        win_cell("win-cxx-b", "v143"),
                        win_cell("win-cxx-c", "v145"))
    assert len(errors) == 1
    assert "win-cxx-a, win-cxx-b, win-cxx-c" in errors[0]


def test_options_differing_pair_is_not_flagged():
    """A pair whose libmdbx build options differ is never flagged - the
    deliberate survivor: the win-msvc v143-vs-v145 pair with the
    AVOID_MSYNC/EXCLUSIVE_FASTPATH inversion stays green, while a test
    parameter is not a build option: a timeout-scale-only difference does
    not defeat the comparison (the smoke-extra shape is pinned by
    test_adopted_bearer_restored_twin_is_flagged)."""
    inversion = ("-DMDBX_AVOID_MSYNC:BOOL=OFF",
                 "-DMDBX_ENABLE_EXCLUSIVE_FASTPATH:BOOL=OFF")
    assert dup_errors(
        win_cell("win-msvc-a", "v143", extra=inversion),
        win_cell("win-msvc-b", "v145")) == []
    assert dup_errors(
        win_cell("win-cxx-a", "v142"),
        win_cell("win-cxx-b", "v145",
                 extra=("-DMDBX_TEST_TIMEOUT_SCALE=2",))) != []


def test_adopted_bearer_restored_twin_is_flagged():
    """The adopted bearer's shape (win-cxx-v145-winlatest-win32-release-std20):
    a restored test-cell twin of it that differs only in the smoke extra is
    flagged - the signature normalizes -DMDBX_SMOKE_EXTRA and
    -DMDBX_TEST_TIMEOUT_SCALE out, so hanging a test parameter on one twin
    cannot pass the version-duplicate guard green."""
    smoke = ("-DMDBX_SMOKE_EXTRA=--handshake-journal=yes",)
    errors = dup_errors(
        win_cell("win-cxx-v145-bearer", "v145", standard="20", extra=smoke),
        win_cell("win-cxx-v142-twin", "v142", runner="windows-2022",
                 standard="20"))
    assert len(errors) == 1
    assert "win-cxx-v142-twin, win-cxx-v145-bearer" in errors[0]


def test_expect_locking_only_difference_is_flagged():
    """A test-only setting is not a build option: two cells differing only
    by -DMDBX_TEST_EXPECT_LOCKING (the declared flavor of the locking
    cells) are one flagged group - parallel to the smoke-extra twin."""
    errors = dup_errors(
        win_cell("win-cxx-a", "v142",
                 extra=("-DMDBX_TEST_EXPECT_LOCKING=6",)),
        win_cell("win-cxx-b", "v145"))
    assert len(errors) == 1
    assert "win-cxx-a, win-cxx-b" in errors[0]


def test_build_only_duplicate_is_exempt():
    """A build_only cell carries no ctest resolution: the same version pair
    with the older cell build_only is the approved distribution and is
    green."""
    assert dup_errors(
        win_cell("win-cxx-a", "v142", build_only=True),
        win_cell("win-cxx-b", "v143")) == []


def test_version_signature_is_field_based():
    """The comparison reads the fields, never the id tokens: two cells with
    version-free ids and equal fields are flagged, and two cells whose ids
    differ in a version token but whose fields differ (another C++
    standard) are green."""
    assert dup_errors(win_cell("combo-alpha", "v142"),
                      win_cell("combo-beta", "v143")) != []
    assert dup_errors(win_cell("win-cxx-v142-old", "v142", standard="11"),
                      win_cell("win-cxx-v143-new", "v143", standard="17")) == []


def test_ndk_version_axis_is_normalized():
    """The `ndk` field is a version axis: two android-style test cells
    differing only by the r-series value are flagged, and the NDK
    normalization cannot merge cells of different ABIs."""
    def android_cell(cid, ndk, abi):
        return {"id": cid, "runs-on": "ubuntu-latest",
                "cmake": [f"-DANDROID_ABI={abi}",
                          "-DCMAKE_BUILD_TYPE=Release",
                          "-DMDBX_CHECKING=2"],
                "ctest": None, "note": "t", "ndk": ndk}
    errors = dup_errors(android_cell("android-a", "r26d", "arm64-v8a"),
                        android_cell("android-b", "r27d", "arm64-v8a"))
    assert len(errors) == 1
    assert "android-a, android-b" in errors[0]
    assert dup_errors(android_cell("android-a", "r26d", "arm64-v8a"),
                      android_cell("android-b", "r27d", "armeabi-v7a")) == []


def test_version_check_runs_under_both_commands(tmp_path, monkeypatch, capsys):
    """Both validate-config commands run the version-duplicate check: a
    violating registry fails either of them."""
    cfg = {"cells": [win_cell("win-cxx-a", "v142"),
                     win_cell("win-cxx-b", "v143")],
           "profiles": {}, "notes": [], "zones_notes": ""}
    for cmd in ("check-structure", "check-coverage"):
        registry = tmp_path / "config.json"
        registry.write_text(json.dumps(cfg), encoding="utf-8")
        monkeypatch.setattr(sys, "argv", ["validate-config.py", cmd,
                                          "--registry", str(registry)])
        assert vc.main() == 1
        assert "win-cxx-a, win-cxx-b" in capsys.readouterr().err


def test_real_registry_has_no_version_duplicates():
    """The repository as committed: the flips removed the version-duplicate
    groups and the lint is green - the forward guard stands watch."""
    cfg = json.loads(vc.REGISTRY.read_text(encoding="utf-8"))
    errors = []
    vc.check_version_duplicates(cfg, errors)
    assert errors == []
def test_dash_leading_ctest_selection_is_flagged():
    """A ctest selection value that starts with '-' is rejected by
    check_structure: run-cell.py hands the value to ctest -R/-E as a single
    argv element, and ctest on CMake >= 4.0 parses a dash-leading value as a
    flag ("Invalid value used with -E"), so the cell dies at the ctest
    invocation before running any test (the coverage-export cells'
    '-full$' exclude, repaired to '.*-full$' - ctest regexes are unanchored,
    so the match set is identical). A re-spelled pattern and the combined
    Windows pattern (a '-' only mid-pattern, as a | alternative) pass."""
    def cell_with(ctest):
        return {"id": "cell-x", "runs-on": "windows-latest",
                "cmake": ["-DCMAKE_BUILD_TYPE=Debug", "-DMDBX_CHECKING=2"],
                "ctest": ctest, "note": "t"}

    for bad in ({"exclude": "-full$"}, {"regex": "-heavy$"},
                {"exclude": "-full$", "regex": "^ok$"},
                {"regex": "-full$", "exclude": "^ok$"}):
        errors = []
        vc.check_structure({"cells": [cell_with(bad)], "profiles": {}},
                           errors)
        assert len(errors) == 1, (bad, errors)
        assert "starts with '-'" in errors[0], (bad, errors)
        assert "re-spell the pattern" in errors[0], (bad, errors)
    for good in ({"exclude": ".*-full$"}, {"regex": "^probes$"},
                 {"exclude": "crunched-delete|doubtless-positioning|-full$"},
                 {"exclude": None}, None):
        errors = []
        vc.check_structure({"cells": [cell_with(good)], "profiles": {}},
                           errors)
        assert errors == [], (good, errors)


def _ci_run_caller(tmp_path, name, with_block):
    """A minimal caller workflow fixture: the `with:` block is the
    contiguous deeper-indented tail of the `uses:` line, the shape every
    real caller carries."""
    lines = ["jobs:", "  run:", "    uses: ./.github/workflows/ci-run.yml",
             "    with:"] + [f"      {line}" for line in with_block]
    (tmp_path / name).write_text("\n".join(lines) + "\n", encoding="utf-8")


def test_ci_run_call_sites_need_both_marker_inputs(tmp_path):
    """Every reusable ci-run.yml call site passes BOTH the `nightly:` and
    the `scheduled:` inputs (check_ci_run_call_sites): the scheduled
    no-skip semantics travel the two inputs alone and a forgotten one
    silently defaults to false - the budget-bearing/scheduled decision
    would ride the default instead of the caller. A complete caller and
    the real tree pass; a caller missing either input is flagged."""
    _ci_run_caller(tmp_path, "complete.yml",
                   ["cell: x", "runs-on: ubuntu-latest", "nightly: false",
                    "scheduled: true"])
    errors = []
    vc.check_ci_run_call_sites(errors, workflows_dir=tmp_path)
    assert errors == [], errors

    for missing in ("nightly", "scheduled"):
        block = [entry for entry in ("cell: x", "runs-on: ubuntu-latest",
                                     "nightly: false", "scheduled: true")
                 if not entry.startswith(missing + ":")]
        _ci_run_caller(tmp_path, f"missing-{missing}.yml", block)
        errors = []
        vc.check_ci_run_call_sites(errors, workflows_dir=tmp_path)
        assert any(f"passes no '{missing}:' input" in e for e in errors), \
            (missing, errors)


def test_ci_run_call_sites_real_tree_is_complete():
    """The real workflows complete the check: the six ci-run.yml callers
    (ci-dispatch, the four platform gates, the smoke-writemap-hang
    diagnostic) pass both marker inputs explicitly."""
    errors = []
    vc.check_ci_run_call_sites(errors)
    assert errors == [], errors
