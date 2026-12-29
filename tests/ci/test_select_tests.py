"""Tests of the changed-paths selector (select-tests.sh of tests/): the
`--run` mode executes the same label filters the query line prints, on
both of its command shapes — the in-place eval (the working directory is
a build dir) and the canonical-build-dir detection (the selector finds
`cmake-build-*` and prefixes `--test-dir`, rebuilding the command at the
run site). The regression pinned here (found on the review of
https://github.com/Mithril-mine/libmdbx-devel/issues/1277): the
detection shape carried `-LE 'ut\.heavy'` while the query line carried
`-LE 'ut\.heavy|chk'` — the integrity-only entries the comment promises
to keep out of routine runs ran in the `--run` mode alone. The stub
`ctest` on PATH records what the `--run` mode actually executes (the
echoed line cannot tell the rebuilt run-mode command from the query
one). Run: python3 -m pytest tests/ci/test_select_tests.py -q"""

import os
import shlex
import subprocess

_here = os.path.dirname(os.path.abspath(__file__))
_script = os.path.join(_here, "..", "select-tests.sh")


def _labels(argv):
    """The (-L, -LE) values of a ctest argument list."""
    return tuple(argv[argv.index(flag) + 1] for flag in ("-L", "-LE"))


def _run(selector_args, cwd, env):
    done = subprocess.run([_script] + selector_args, capture_output=True,
                          text=True, cwd=cwd, env=env)
    assert done.returncode == 0, done.stderr
    return done


def _query_labels(env):
    """The (-L, -LE) values of the printed query line: an explicit path
    argument, no git state involved."""
    done = _run(["src/cursor.c"], cwd=os.getcwd(), env=env)
    line = shlex.split(done.stdout.strip().splitlines()[-1])
    assert line[0] == "ctest"
    return _labels(line)


def test_run_mode_exclusions_match_the_query_line(tmp_path, monkeypatch):
    stub = tmp_path / "bin"
    stub.mkdir()
    recorded = tmp_path / "ctest-argv.txt"
    (stub / "ctest").write_text('#!/bin/sh\nprintf \'%s\\n\' "$@"'
                                ' > "$CTEST_STUB_OUT"\n')
    os.chmod(stub / "ctest", 0o755)
    env = os.environ.copy()
    env["PATH"] = str(stub) + os.pathsep + env["PATH"]
    env["CTEST_STUB_OUT"] = str(recorded)

    # The in-place shape: the working directory is a build dir, the
    # selector evals the query command as is
    build = tmp_path / "build"
    build.mkdir()
    (build / "CTestTestfile.cmake").write_text("")
    monkeypatch.chdir(build)
    q_l, q_le = _query_labels(env)
    assert q_le == r"ut\.heavy|chk"
    _run(["--run", "src/cursor.c"], cwd=build, env=env)
    with open(recorded) as fh:
        assert _labels(fh.read().splitlines()) == (q_l, q_le), (
            "the --run mode's label filters drifted from the query line's")

    # The detection shape: no CTestTestfile.cmake in the working
    # directory, the selector finds the canonical `cmake-build-*` dir and
    # rebuilds the command with --test-dir — the site of the regression
    recorded.unlink()
    scratch = tmp_path / "scratch"
    scratch.mkdir()
    detected = scratch / "cmake-build-stub"
    detected.mkdir()
    (detected / "CTestTestfile.cmake").write_text("")
    monkeypatch.chdir(scratch)
    q_l, q_le = _query_labels(env)
    _run(["--run", "src/cursor.c"], cwd=scratch, env=env)
    with open(recorded) as fh:
        argv = fh.read().splitlines()
    # the selector passes the matched entry of the canonical list
    # verbatim - a name relative to the working directory
    assert argv[argv.index("--test-dir") + 1] == detected.name
    assert _labels(argv) == (q_l, q_le), (
        "the --run mode's label filters drifted from the query line's")


def test_query_line_keeps_the_chk_exclusion(tmp_path):
    # The regression's other half: a tool change (the incident of the
    # golden characterization) must still print the chk exclusion
    done = subprocess.run([_script, "src/tools/dump.c"],
                          capture_output=True, text=True, cwd=tmp_path)
    assert done.returncode == 0
    le = _labels(shlex.split(done.stdout.strip().splitlines()[-1]))[1]
    assert le == r"ut\.heavy|chk"
