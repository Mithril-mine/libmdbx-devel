"""Tests of the ci-probes target-lists check (check_probes_targets() of
tests/ci/validate-config.py): the explicit name lists of
.github/workflows/ci-probes.yml — the build --target steps and the ctest -R
selection — must agree with the tree's probe registrations in both
directions, the generic comparison the owner chose for the twice-missed
list upkeep (two consolidation rounds of
https://github.com/Mithril-mine/libmdbx-devel/issues/656 left the build list
stale and the need was discovered after the fact;
https://github.com/Mithril-mine/libmdbx-devel/issues/786). The registration
side is scanned from the two CMake files that hold the probe units'
registrations; the registry (tests/ci/config.json, the source the other
checks validate) answers the coverage closure through its MDBX_PROBES
carrier cell. Windows-only gated units stay outside the closure — the
registry carries no Windows probes cell by design (the standing instance,
shrink-retry-throttle-gh0170), so no consumer exists for them to join.
The cases, named for the check at the bottom of this file:
test_real_tree_is_in_sync,
test_real_workflow_lists_parse,
test_real_registrations_flags,
test_check_runs_under_both_commands,
test_stale_build_target_is_flagged,
test_posix_target_in_all_os_step_is_flagged,
test_windows_target_in_any_step_is_flagged,
test_build_target_without_selected_unit_is_flagged,
test_selected_unit_without_build_is_flagged,
test_stale_selection_name_is_flagged,
test_selection_regex_selecting_nothing_is_flagged,
test_broken_regex_alternative_is_an_error_entry,
test_new_gated_unit_without_consumer_is_flagged,
test_windows_only_gated_unit_needs_no_consumer,
test_carrier_stale_name_is_flagged,
test_carrier_cell_without_regex_is_flagged,
test_else_arm_of_win32_gate_is_windows_absent,
test_missing_workflow_file_is_an_error_entry,
test_missing_cmake_file_is_an_error_entry.
"""

import importlib.util
import json
import os
import sys

import pytest

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "validate_config_probes_under_test", os.path.join(_here,
                                                      "validate-config.py"))
vc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vc)

CMAKE_DETAILS = "tests/CMakeLists.txt"
CMAKE_ISSUES = "tests/ut/issues/CMakeLists.txt"

# The synthetic registration files: the same shapes the real ones register —
# the if(MDBX_PROBES) gates with a merged cluster and standalone add_ut
# units, the NOT WIN32 / WIN32 / UNIX platform gates and the WIN32/else()
# arm pair.
CMAKE_DETAILS_OK = """\
if(MDBX_PROBES)
  add_gtest_merged(t_details-probes SOURCES
      ut/details/probes.c++ ut/details/probes_ipc.c++)
  add_gtest_unit(t_details-probes probes SUITE probes LABELS "ut;ut.details")
  add_gtest_unit(t_details-probes probes-ipc SUITE probes_ipc LABELS "ut;ut.details")
endif()
"""
CMAKE_ISSUES_OK = """\
add_gtest_merged(t_issues-env-io SOURCES
    "ntflush-granularity-gh0847.c++")
add_gtest_unit(t_issues-env-io ntflush-granularity-gh0847 SUITE ntflush_granularity_gh0847 LABELS "ut;ut.issues")
if(MDBX_PROBES)
  add_ut(stat-readers-lckless-gh0485 SOURCE "stat-readers-lckless-gh0485.c++" LABELS "ut;ut.issues")
  add_gtest_merged(t_issues-probes SOURCES
      "nested-rollback-restart-gh0103.c++")
  add_gtest_unit(t_issues-probes nested-rollback-restart-gh0103 SUITE nested_rollback_restart_gh0103 LABELS "ut;ut.issues")
  if(NOT WIN32)
    add_ut(sibling-dxb-locks-gh0869 SOURCE "sibling-dxb-locks-gh0869.c++" LABELS "ut;ut.issues")
  endif()
endif()
if(WIN32)
  if(MDBX_PROBES)
    add_ut(win-only-probes SOURCE "win_only_probes.c++")
  endif()
endif()
if(UNIX)
  add_ut(unix-only-unit SOURCE "unix_only_unit.c++")
endif()
if(WIN32)
  add_ut(posix-absent-unit SOURCE "posix_absent_unit.c++")
else()
  add_ut(else-arm-unit SOURCE "else_arm_unit.c++")
endif()
"""

# The synthetic workflow: the same shape as ci-probes.yml — the all-OS build
# step, the posix-only one behind `if: runner.os != 'Windows'`, the ctest -R
# selection with --no-tests=error.
WORKFLOW_OK = """\
name: ci-probes
jobs:
  ci-job:
    steps:
    - name: configure
      shell: bash
      run: |
        cmake -S . -B @ci-probes -G Ninja -DMDBX_PROBES=ON
    - name: build
      shell: bash
      run: |
        cmake --build @ci-probes --target t_details-probes t_issues-probes t_issues-env-io -j 4
    - name: build posix-only
      if: runner.os != 'Windows'
      shell: bash
      run: |
        cmake --build @ci-probes --target t_sibling-dxb-locks-gh0869 -j 4
    - name: test
      shell: bash
      run: |
        ctest --test-dir @ci-probes -R '^probes$|^probes-ipc$|^nested-rollback-restart-gh0103$|^ntflush-granularity-gh0847$|^sibling-dxb-locks-gh0869$' --output-on-failure --no-tests=error
"""

# The synthetic registry: one MDBX_PROBES=ON carrier cell whose ctest regex
# pins the gated units the workflow's selection does not run.
CFG_OK = {"cells": [{
    "id": "linux-gcc-ubuntu-latest-debug-probes-cxx-on",
    "runs-on": "ubuntu-latest",
    "cmake": ["-DCMAKE_BUILD_TYPE=Debug", "-DMDBX_PROBES=ON"],
    "ctest": {"regex": "^probes$|^probes-ipc$|^stat-readers-lckless-gh0485$"},
    "note": "the MDBX_PROBES=ON carrier",
}]}


def check(errors, workflow=WORKFLOW_OK, cfg=CFG_OK, issues=CMAKE_ISSUES_OK,
          details=CMAKE_DETAILS_OK):
    """The check over the synthetic fixtures with the given overrides."""
    return vc.check_probes_targets(cfg, errors,
                                   workflow_text=workflow,
                                   cmake_texts={CMAKE_DETAILS: details,
                                                CMAKE_ISSUES: issues})


def test_real_tree_is_in_sync():
    """The check is green on the repository as committed: the workflow's
    build and selection lists, the CMake registrations and the registry's
    carrier pin agree."""
    with open(os.path.join(_here, "config.json"),
              encoding="utf-8") as f:
        cfg = json.loads(f.read())
    errors = []
    vc.check_probes_targets(cfg, errors)
    assert errors == []


def test_real_workflow_lists_parse():
    """The parser answers the real workflow's lists: six all-OS build
    targets, the two posix-only targets behind their runner.os condition, and
    the fourteen anchored ctest -R names."""
    with open(os.path.join(_here, "..", "..", vc.PROBES_WORKFLOW),
              encoding="utf-8") as f:
        lists = vc._probes_workflow_lists(f.read(), [])
    assert lists["build_all"] == [
        "t_details-probes", "t_issues-probes", "t_issues-probes-defs",
        "t_issues-env-io", "t_reader-lock-failure-gh0332",
        "t_remap-suspend-failure-gh0333"]
    assert lists["build_posix"] == ["t_sibling-dxb-locks-gh0869",
                                    "t_thread-exit-gh1342"]
    assert lists["ctest_alts"] == [
        "^probes$", "^probes-ipc$", "^nested-rollback-restart-gh0103$",
        "^txn-park-clone-gh0104$", "^copy-range-fallback-gh0327$",
        "^reader-lock-failure-gh0332$", "^remap-suspend-failure-gh0333$",
        "^copy-renew-ousted-gh0337$", "^copy-create-direct-gh0331$",
        "^mapsize-fail-remap-gh0334$", "^meta-undo-fault-injection-gh0882$",
        "^sibling-dxb-locks-gh0869$", "^thread-exit-gh1342$",
        "^ntflush-granularity-gh0847$"]


def test_real_registrations_flags():
    """The scan answers the real registrations: the probe clusters are
    gated, the env-io host cluster is not, the sibling fork unit and the
    Windows shrink throttle carry their platform legs — and the Windows-only
    gated unit is the closure's standing exemption."""
    texts = {}
    for rel in vc.PROBES_CMAKE_SOURCES:
        with open(os.path.join(_here, "..", "..", rel),
                  encoding="utf-8") as f:
            texts[rel] = f.read()
    units, targets = vc._probes_registrations(texts, [])
    assert units["probes"]["gated"]
    assert units["probes"]["target"] == "t_details-probes"
    assert not targets["t_issues-env-io"]["gated"]
    assert not units["sibling-dxb-locks-gh0869"]["on_windows"]
    assert units["sibling-dxb-locks-gh0869"]["on_posix"]
    assert units["shrink-retry-throttle-gh0170"]["gated"]
    assert not units["shrink-retry-throttle-gh0170"]["on_posix"]
    assert targets["t_issues-probes-defs"]["gated"]
    assert "mapsize-fail-remap-gh0334" in targets["t_issues-probes-defs"][
        "units"]
    assert units["reader-slot-producer-fence-gh1048"]["gated"] is False


@pytest.mark.parametrize("cmd", ("check-structure", "check-coverage",
                                 "check-probes-targets"))
def test_check_runs_under_both_commands(tmp_path, monkeypatch, cmd):
    """The ci-dispatch validate-config job runs check-structure and
    check-coverage as separate invocations: both commands audit the
    ci-probes target lists through the unconditional call, and the
    check-probes-targets command names it for a direct run."""
    registry = tmp_path / "config.json"
    registry.write_text(json.dumps({"cells": [], "profiles": {}}),
                        encoding="utf-8")
    calls = []
    original = vc.check_probes_targets

    def recording(cfg, errors, **kw):
        calls.append(cmd)
        return original(cfg, errors, **kw)

    monkeypatch.setattr(vc, "check_probes_targets", recording)
    monkeypatch.setattr(sys, "argv", ["validate-config.py", cmd,
                                      "--registry", str(registry)])
    vc.main()
    assert calls == [cmd]


def test_stale_build_target_is_flagged():
    """A build step naming a target the tree no longer registers — the both
    missed consolidation rounds' shape — is an error naming the target."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "--target t_details-probes t_issues-probes",
        "--target t_details-probes t_nested-rollback-restart-gh0103 "
        "t_issues-probes"))
    assert any("no target of that name is registered" in e
               and "t_nested-rollback-restart-gh0103" in e for e in errors)


def test_posix_target_in_all_os_step_is_flagged():
    """A NOT WIN32-gated target named by the all-OS step fails the Windows
    leg: the error names the cure (the posix-only step)."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "--target t_details-probes t_issues-probes t_issues-env-io",
        "--target t_details-probes t_issues-probes t_issues-env-io "
        "t_sibling-dxb-locks-gh0869"))
    assert any("does not run on Windows" in e
               and "t_sibling-dxb-locks-gh0869" in e
               and "posix-only step" in e for e in errors)


def test_windows_target_in_any_step_is_flagged():
    """A WIN32-gated target named by any step fails the POSIX legs: no step
    of the ubuntu/windows/macos matrix can build it."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "--target t_sibling-dxb-locks-gh0869",
        "--target t_sibling-dxb-locks-gh0869 t_win-only-probes"))
    assert any("does not run on POSIX" in e
               and "t_win-only-probes" in e for e in errors)


def test_build_target_without_selected_unit_is_flagged():
    """Deleting a selection name leaves its host a stale build entry: the
    closure fires alongside — the gated unit no consumer carries."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "^nested-rollback-restart-gh0103$|", ""))
    assert any("no unit the ctest -R selection names lives in it" in e
               and "t_issues-probes" in e for e in errors)
    assert any("is selected neither by" in e
               and "'nested-rollback-restart-gh0103'" in e for e in errors)


def test_selected_unit_without_build_is_flagged():
    """A selected unit whose host target no build step names — the binary
    is never built (the missed build-list update of the selection's own
    cluster)."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(" t_issues-probes", "", 1))
    assert errors == [
        f"{vc.PROBES_WORKFLOW}: the ctest -R selection names "
        f"'nested-rollback-restart-gh0103' whose host target "
        f"'t_issues-probes' no build step names - the binary is never "
        f"built"]


def test_stale_selection_name_is_flagged():
    """A renamed registration leaves the workflow's anchored alternative
    stale: an error naming the alternative."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "^nested-rollback-restart-gh0103$", "^nested-rollback-renamed-gh0103$"))
    assert any("names no unit the tree registers" in e
               and "'^nested-rollback-renamed-gh0103$'" in e for e in errors)


def test_selection_regex_selecting_nothing_is_flagged():
    """A non-anchored alternative that matches no registered name selects
    nothing — an error entry, since --no-tests=error would fail the cell."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "^probes-ipc$", "subunit-[0-9]+|^probes-ipc$"))
    assert any("selects nothing the tree registers" in e
               and "subunit-[0-9]+" in e for e in errors)


def test_broken_regex_alternative_is_an_error_entry():
    """A malformed alternative is an error entry naming it, never a
    traceback."""
    errors = []
    check(errors, workflow=WORKFLOW_OK.replace(
        "^probes-ipc$", "^probes[(|^probes-ipc$"))
    assert any("is a broken regex" in e and "'^probes[('" in e
               for e in errors)


def test_new_gated_unit_without_consumer_is_flagged():
    """The forward duty: a probes-gated unit registered without updating
    any consumer list — the workflow's selection and the carrier's regex —
    is an error naming the unit and its target."""
    errors = []
    check(errors, issues=CMAKE_ISSUES_OK.replace(
        "if(NOT WIN32)", "  add_ut(new-probes-unit SOURCE \"new_probes_unit.c++\")\n"
        "  if(NOT WIN32)", 1))
    assert any("the probes-gated unit 'new-probes-unit'" in e
               and "'t_new-probes-unit'" in e
               and "no CI consumer carries" in e for e in errors)


def test_windows_only_gated_unit_needs_no_consumer():
    """The registry carries no Windows probes cell by design, so a
    WIN32-gated probe unit has no consumer to join: it stays outside the
    closure (shrink-retry-throttle-gh0170's standing shape)."""
    errors = []
    check(errors)
    assert errors == []


def test_carrier_stale_name_is_flagged():
    """A carrier-regex alternative naming no registered unit is an error
    naming the cell — the same staleness the workflow's selection is
    checked against, on the other consumer."""
    errors = []
    cfg = json.loads(json.dumps(CFG_OK))
    cfg["cells"][0]["ctest"]["regex"] += "|^gone-unit$"
    check(errors, cfg=cfg)
    assert any("names no unit the tree registers" in e
               and "linux-gcc-ubuntu-latest-debug-probes-cxx-on" in e
               and "'^gone-unit$'" in e for e in errors)


def test_carrier_cell_without_regex_is_flagged():
    """An MDBX_PROBES=ON cell without a ctest regex leaves the closure
    unanswerable: an error naming the cell."""
    errors = []
    cfg = json.loads(json.dumps(CFG_OK))
    cfg["cells"][0]["ctest"] = None
    check(errors, cfg=cfg)
    assert any("the MDBX_PROBES=ON carrier carries no ctest regex" in e
               and "linux-gcc-ubuntu-latest-debug-probes-cxx-on" in e
               for e in errors)


def test_else_arm_of_win32_gate_is_windows_absent():
    """The else() arm of a WIN32 gate is the complement: its registrations
    do not run on Windows, the WIN32 arm's do not run on POSIX."""
    errors = []
    check(errors)
    texts = {CMAKE_DETAILS: CMAKE_DETAILS_OK, CMAKE_ISSUES: CMAKE_ISSUES_OK}
    units, _ = vc._probes_registrations(texts, [])
    assert units["else-arm-unit"]["on_windows"] is False
    assert units["else-arm-unit"]["on_posix"] is True
    assert units["posix-absent-unit"]["on_posix"] is False
    assert units["posix-absent-unit"]["on_windows"] is True
    assert errors == []


def test_missing_workflow_file_is_an_error_entry(tmp_path, monkeypatch):
    """A missing workflow file is an error entry, never a traceback."""
    monkeypatch.setattr(vc, "REPO_ROOT", tmp_path)
    errors = []
    vc.check_probes_targets(CFG_OK, errors)
    assert errors == [
        f"{vc.PROBES_WORKFLOW}: not readable (No such file or directory)"]


def test_missing_cmake_file_is_an_error_entry(tmp_path, monkeypatch):
    """A missing registration file is an error entry, never a traceback."""
    (tmp_path / ".github" / "workflows").mkdir(parents=True)
    (tmp_path / vc.PROBES_WORKFLOW).write_text(WORKFLOW_OK, encoding="utf-8")
    (tmp_path / "tests").mkdir()
    (tmp_path / CMAKE_DETAILS).write_text(CMAKE_DETAILS_OK, encoding="utf-8")
    monkeypatch.setattr(vc, "REPO_ROOT", tmp_path)
    errors = []
    vc.check_probes_targets(CFG_OK, errors)
    assert errors == [
        f"{CMAKE_ISSUES}: not readable (No such file or directory)"]
