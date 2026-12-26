"""Tests of the Valgrind wall-time red-line checker (check-valgrind-walltime.py
of tests/ci - issue https://github.com/Mithril-mine/libmdbx-devel/issues/1074,
tests/AGENTS.md, "Test timeouts"): a unit measured over 1800 s wall under
memcheck - 2x the 900 s rework line - fails the make through the
test-memcheck hook, and the checker's parsing must hold both the shapes a
real memcheck pass produces and the shapes an interrupted pass leaves.
A synthetic build tree in a TemporaryDirectory carries hand-written
DynamicAnalysis logs: the clean pass parses and stays under the line, the
unit over the line is listed with its log named, a unit at exactly
1800.00 s stays under it (the line is "exceeds"), a unit repeated within
a log and across the finished `.log` and the in-flight `.tmp*` log merges
by the maximum, the truncated log's trailing "Testing:" marker is reported
in flight and never guessed a measurement, a "Test time" line with no
marker before it is visible in the output and is not attributed to the
unit after it, a tree without a log and a log without a measurement are
errors (exit 2), and --threshold moves the line. The cases, named for the
check at the bottom of this file: test_valid_log_passes,
test_over_line_unit_is_flagged, test_exactly_at_the_line_passes,
test_repeats_merge_by_max_within_and_across_logs,
test_truncated_log_reports_in_flight_without_measurement,
test_stray_time_line_is_visible_and_not_attributed,
test_missing_log_and_no_measurement_are_errors, test_threshold_option,
test_script_exit_codes, test_docstring_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_valgrind_walltime.py -q"""

import importlib.util
import os
import subprocess
import sys
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_valgrind_walltime_under_test", os.path.join(_here, "check-valgrind-walltime.py"))
cvw = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cvw)


def build_tree(root, logs):
    """logs are Temporary-dir file names with their DynamicAnalysis text."""
    temporary = os.path.join(root, "Testing", "Temporary")
    os.makedirs(temporary, exist_ok=True)
    for name, text in logs.items():
        with open(os.path.join(temporary, name), "w") as f:
            f.write(text)


def unit_block(name, seconds):
    """A minimal CTest DynamicAnalysis block of one finished unit: the
    start marker, the echoed command output and the closing wall-time
    line - the shapes the parser keys on, nothing more."""
    return ("2/4 Testing: {0}\n"
            "2/4 Test: {0}\n"
            "Command: \"/usr/bin/valgrind\" \"/tree/{0}\"\n"
            "Directory: /tree\n"
            "\"{0}\" start time: Dec 26 10:00 MSK\n"
            "Output:\n"
            "----------------------------------------------------------\n"
            "<end of output>\n"
            "Test time = {1} sec\n"
            "----------------------------------------------------------\n"
            "Test Passed.\n"
            "\"{0}\" time elapsed: 00:00:01\n"
            "----------------------------------------------------------\n").format(name, seconds)


def in_flight_block(name):
    """A truncated block: the start marker and the output cut mid-run -
    no closing "Test time" line, the shape of a pass killed mid-unit."""
    return ("3/4 Testing: {0}\n"
            "3/4 Test: {0}\n"
            "Command: \"/usr/bin/valgrind\" \"/tree/{0}\"\n"
            "Directory: /tree\n"
            "\"{0}\" start time: Dec 26 10:38 MSK\n"
            "Output:\n"
            "----------------------------------------------------------\n"
            "[ RUN      ] {0}.case\n").format(name)


def table_row(out, unit):
    """The parsed table's row of `unit` (the seconds come after the fixed
    column, the unit name terminates the row)."""
    return next(line for line in out.splitlines() if line.rstrip().endswith(unit))


def test_valid_log_passes(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          unit_block("unit-fast", "1.50") +
                          unit_block("unit-slow-but-legal", "1575.25")})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        out = capsys.readouterr().out
        assert "valgrind-walltime: clean" in out
        assert "the slowest unit 1575.25 s" in out


def test_over_line_unit_is_flagged(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          unit_block("unit-over", "2000.00") +
                          unit_block("unit-fast", "1.50")})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 1
        out = capsys.readouterr().out
        assert "valgrind-walltime violations" in out
        assert "unit-over: 2000.00 s" in out
        assert "LastDynamicAnalysis_20261226-1000.log" in out
        assert "unit-fast" in out  # the table stays on the fail path too


def test_exactly_at_the_line_passes(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          unit_block("unit-boundary", "1800.00")})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        assert "valgrind-walltime: clean" in capsys.readouterr().out


def test_repeats_merge_by_max_within_and_across_logs(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {
            # a unit repeated within one log: the rerun of 5.00 s must not
            # lower the recorded 10.00 s
            "LastDynamicAnalysis_20261226-1000.log":
                unit_block("unit-repeat", "10.00") +
                unit_block("unit-repeat", "5.00") +
                unit_block("unit-fast", "1.50"),
            # the in-flight `.tmp*` log of an interrupted pass: its 500.00 s
            # of the same unit binds over the 1.50 s of the finished run
            "LastDynamicAnalysis_20261226-1030.log.tmpe9f2a1":
                unit_block("unit-fast", "500.00"),
        })
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        out = capsys.readouterr().out
        assert "500.00" in table_row(out, "unit-fast")
        assert "10.00" in table_row(out, "unit-repeat")
        assert "2 unit(s), 4 measurement(s) from 2 log file(s)" in out


def test_truncated_log_reports_in_flight_without_measurement(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1030.log.tmpe9f2a1":
                          unit_block("unit-fast", "45.50") +
                          in_flight_block("unit-killed")})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        out = capsys.readouterr().out
        assert "without a measurement (in flight when the log ended):" in out
        assert "unit-killed" in out
        # the in-flight unit carries no table row of its own: nothing is
        # guessed (the table rows carry both the seconds and the minutes
        # columns, the in-flight list line carries neither)
        table_lines = [line for line in out.splitlines()
                       if " s  " in line and " min  " in line]
        assert all("unit-killed" not in line for line in table_lines)
        assert any("unit-fast" in line for line in table_lines)
        assert "1 unit(s), 1 measurement(s)" in out


def test_stray_time_line_is_visible_and_not_attributed(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          "Test time = 9999.00 sec\n" +
                          unit_block("unit-after-stray", "42.00")})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        out = capsys.readouterr().out
        assert '1 "Test time" line(s) with no recognized "Testing:" marker' in out
        # the stray line must not feed the unit after it: 42.00 stays 42.00
        assert "42.00" in table_row(out, "unit-after-stray")
        assert "9999.00" not in out


def test_missing_log_and_no_measurement_are_errors(capsys):
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "Testing", "Temporary"))
        assert cvw.main(["check-valgrind-walltime.py", root]) == 2
        assert "no DynamicAnalysis log" in capsys.readouterr().out
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          "Start testing: Dec 26 10:00 MSK\n"
                          "End testing: Dec 26 10:00 MSK\n"})
        assert cvw.main(["check-valgrind-walltime.py", root]) == 2
        assert "no unit measurement parsed" in capsys.readouterr().out


def test_threshold_option(capsys):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, {"LastDynamicAnalysis_20261226-1000.log":
                          unit_block("unit-mid", "1000.00")})
        # the default line leaves it clean, the 900 s rework line flags it
        assert cvw.main(["check-valgrind-walltime.py", root]) == 0
        assert cvw.main(["check-valgrind-walltime.py",
                         "--threshold", "900", root]) == 1
        out = capsys.readouterr().out
        assert "the red line 900 s" in out
        assert "unit-mid: 1000.00 s" in out


def test_script_exit_codes():
    # the script form the make hook runs: 0 on a clean tree, 1 with the
    # offenders on a violating one, 2 without a log at all
    script = os.path.join(_here, "check-valgrind-walltime.py")
    with tempfile.TemporaryDirectory() as clean_root:
        build_tree(clean_root, {"LastDynamicAnalysis_20261226-1000.log":
                                unit_block("unit-fast", "1.50")})
        done = subprocess.run([sys.executable, script, clean_root], capture_output=True)
        assert done.returncode == 0
        assert b"valgrind-walltime: clean" in done.stdout
    with tempfile.TemporaryDirectory() as red_root:
        build_tree(red_root, {"LastDynamicAnalysis_20261226-1000.log":
                              unit_block("unit-over", "2000.00")})
        done = subprocess.run([sys.executable, script, red_root], capture_output=True)
        assert done.returncode == 1
        assert b"valgrind-walltime violations" in done.stdout
        assert b"unit-over" in done.stdout
    with tempfile.TemporaryDirectory() as bare_root:
        done = subprocess.run([sys.executable, script, bare_root], capture_output=True)
        assert done.returncode == 2
        assert b"no DynamicAnalysis log" in done.stdout


def test_docstring_enumerates_every_case():
    """The module docstring must name every test of this module: the
    header can never omit a test again."""
    with open(os.path.abspath(__file__), encoding="utf-8") as f:
        module = f.read()
    end = module.index('"""', module.index('"""') + 3) + 3
    header = module[:end]
    for line in module.splitlines():
        if line.startswith("def test_"):
            name = line[4:line.index("(")]
            assert name in header, "the module docstring does not name " + name
