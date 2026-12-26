#!/usr/bin/env python3
"""The Valgrind wall-time red-line checker (tests/AGENTS.md, "Test timeouts",
issue https://github.com/Mithril-mine/libmdbx-devel/issues/1074, its item 4).

The memcheck flavor (`make test-memcheck`, the `@cmake-ninja-memcheck` tree)
runs the whole corpus under Valgrind, and issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1074 sets two lines for
a unit's measured wall time there: over 900 s a unit needs rework, over
1800 s is "the red line no unit should ever cross" - the constant below
derives it as 2x the rework threshold. The CI registry has no memcheck cell,
so the enforcement rides on every real memcheck pass: the `test-memcheck`
target of GNUmakefile runs this checker against the flavor tree right after
its `ctest -T memcheck` step (and before the stochastic step), and a unit
over the line fails the make.

The measurement source is the CTest DynamicAnalysis log: in the memcheck
mode CTest appends a "Test time = X sec" line for every finished unit and
keeps the run's log as `Testing/Temporary/LastDynamicAnalysis_<stamp>.log`;
while a run is in flight - or after it was killed mid-run - the log sits
under its `.tmp*` name holding only the units finished so far. Every
`LastDynamicAnalysis*.log*` file of the tree's Temporary directory is
parsed and the per-unit maximum is checked: the red line is "no unit should
ever cross" it, so a measurement recorded by an earlier (interrupted) pass
of the same build tree is as binding as the fresh one.

Parsing is line-regex based and tolerant to a truncated log: a trailing
"Testing:" marker with no "Test time" behind it is a unit still in flight
or killed before it finished - it carries no measurement, is reported as
such and never guessed. A "Test time" line with no recognized marker before
it is counted and reported too - a parse miss must be visible, not silent.
The known limits, chosen to keep the parsing textual: a unit whose own
stdout echoes CTest's "N/M Testing: name" or "Test time = X sec" line shape
at the column start would feed the parse - no unit prints them today; the
value is CTest's whole-test wall clock in seconds whatever its length,
never a per-case time.

Usage: check-valgrind-walltime.py [--threshold SECONDS] <path>
       where <path> is a memcheck build tree (its Testing/Temporary
       directory is scanned) or a single DynamicAnalysis log file.
Exit codes: 0 = every measured unit is under the line (the table printed),
1 = at least one unit is over the line (the offenders listed),
2 = usage error, or the path is unusable, or no unit measurement is found -
    the last is an error, not a pass: the hook runs where a memcheck pass
    must have left its log.
"""

import glob
import os
import re
import sys

# The red line of issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/1074: 2x its 900 s
# rework threshold - "30 minutes is the red line no unit should ever cross"
# under Valgrind.
RED_LINE_SECONDS = 1800

# "275/297 Testing: nested-loose-count-gh0067" - the marker CTest prints
# when a unit starts under the DynamicAnalysis (memcheck) mode; the rest of
# the line is the unit's registered name.
_TESTING_MARKER_RE = re.compile(r"^\s*\d+/\d+ Testing: (.+?)\s*$")

# "Test time =   1.48 sec" - the wall seconds CTest appends when the unit
# finishes.
_TEST_TIME_RE = re.compile(r"^\s*Test time =\s*(\d+(?:\.\d+)?)\s*sec\s*$")


def _parse_log(path):
    """The `(measurements, in_flight, times_seen, stray_times)` of one
    DynamicAnalysis log: `measurements` maps the unit name to its maximal
    wall seconds in the log (a unit repeated within a log is a rerun, and
    each run of it is a real measurement), `in_flight` lists the names
    whose "Testing:" marker never got its "Test time" line (the log cut
    mid-run), `times_seen` counts every "Test time" line met, `stray_times`
    counts those with no recognized marker before them."""
    measurements = {}
    in_flight = []
    times_seen = 0
    stray_times = 0
    pending = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            marker = _TESTING_MARKER_RE.match(line)
            if marker:
                if pending is not None:
                    in_flight.append(pending)
                pending = marker.group(1)
                continue
            time = _TEST_TIME_RE.match(line)
            if time:
                times_seen += 1
                if pending is None:
                    stray_times += 1
                    continue
                seconds = float(time.group(1))
                if pending not in measurements or measurements[pending] < seconds:
                    measurements[pending] = seconds
                pending = None
    if pending is not None:
        in_flight.append(pending)
    return measurements, in_flight, times_seen, stray_times


def _dynamic_analysis_logs(build_tree):
    """Every DynamicAnalysis log of a build tree - the finished runs and
    the in-flight (`.tmp*`) ones alike - sorted for a stable report."""
    temporary = os.path.join(build_tree, "Testing", "Temporary")
    return sorted(glob.glob(os.path.join(temporary, "LastDynamicAnalysis*.log*")))


def _usage():
    return ("usage: check-valgrind-walltime.py [--threshold SECONDS] "
            "<build-tree-or-log>")


def main(argv):
    threshold = RED_LINE_SECONDS
    positional = []
    rest = list(argv[1:])
    while rest:
        arg = rest.pop(0)
        if arg == "--threshold":
            if not rest:
                print(_usage())
                return 2
            try:
                threshold = float(rest.pop(0))
            except ValueError:
                print(_usage())
                return 2
        elif arg.startswith("-") and arg != "-":
            print(_usage())
            return 2
        else:
            positional.append(arg)
    if len(positional) != 1:
        print(_usage())
        return 2
    target = positional[0]
    if os.path.isdir(target):
        logs = _dynamic_analysis_logs(target)
        if not logs:
            print("valgrind-walltime: no DynamicAnalysis log in {}/Testing/"
                  "Temporary - nothing to check; is this a memcheck flavor "
                  "tree, and did a `ctest -T memcheck` pass run in "
                  "it?".format(target))
            return 2
    elif os.path.isfile(target):
        logs = [target]
    else:
        print("valgrind-walltime: no such build tree or log: {}".format(target))
        return 2

    best = {}       # unit -> (seconds, log-name)
    in_flight = []  # (unit, log-name)
    times_seen = 0
    stray_times = 0
    for log in logs:
        measurements, flight, seen, stray = _parse_log(log)
        times_seen += seen
        stray_times += stray
        name = os.path.basename(log)
        for unit, seconds in measurements.items():
            if unit not in best or best[unit][0] < seconds:
                best[unit] = (seconds, name)
        in_flight.extend((unit, name) for unit in flight)

    line = "{:g}".format(threshold)
    print("valgrind-walltime, the red line {} s "
          "(issue https://github.com/Mithril-mine/libmdbx-devel/issues/1074): "
          "{} unit(s), {} measurement(s) from {} log file(s)".format(
              line, len(best), times_seen, len(logs)))
    for unit, (seconds, _) in sorted(best.items(),
                                     key=lambda item: (-item[1][0], item[0])):
        print("  {:>9.2f} s  {:>7.2f} min  {}".format(
            seconds, seconds / 60.0, unit))
    if in_flight:
        print("  without a measurement (in flight when the log ended):")
        for unit, name in in_flight:
            print("    {} ({})".format(unit, name))
    if stray_times:
        print("  {} \"Test time\" line(s) with no recognized \"Testing:\" "
              "marker before them - a parse miss, check the log(s)".format(
                  stray_times))

    offenders = sorted(((unit, seconds, name)
                        for unit, (seconds, name) in best.items()
                        if seconds > threshold),
                       key=lambda item: (-item[1], item[0]))
    if offenders:
        print("valgrind-walltime violations (issue https://github.com/"
              "Mithril-mine/libmdbx-devel/issues/1074, tests/AGENTS.md, "
              "\"Test timeouts\"): {} unit(s) over the {} s red "
              "line:".format(len(offenders), line))
        for unit, seconds, name in offenders:
            print("  - {}: {:.2f} s ({:.2f} min, {})".format(
                unit, seconds, seconds / 60.0, name))
        return 1
    if not best:
        print("valgrind-walltime: no unit measurement parsed from {} log "
              "file(s) - a memcheck pass that measured nothing is an "
              "error".format(len(logs)))
        return 2
    slowest = max(best.values())
    print("valgrind-walltime: clean (the slowest unit {:.2f} s - under the "
          "{} s red line, issue https://github.com/Mithril-mine/"
          "libmdbx-devel/issues/1074)".format(slowest[0], line))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
