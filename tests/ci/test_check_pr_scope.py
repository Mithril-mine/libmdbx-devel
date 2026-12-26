"""Tests of the PR scope check (check-pr-scope.py of tests/ci - issue
https://github.com/Mithril-mine/libmdbx-devel/issues/770, the pull_request
gate of .github/workflows/ci-dispatch.yml): a pull request that changes
`src/**` without `ChangeLog.md` passes only when its body carries the
marker line `No user-facing impact:` with the explanation after the marker,
on the same line; a diff that updates `ChangeLog.md` and a diff with no
`src/**` file pass without any body requirement. The unit table drives the
fixture body/files verdicts - both the brief's branches (src+changelog,
src without changelog with and without the marker, not-src, empty body +
src) and the precision cases (the `srcx/` sibling never matches, the
`ChangeLog.md` spelling is exact, only markdown bullet/quote decorations
are accepted before the marker, a marker inside a sentence and a bare
marker without an explanation fail); the flag forms (--body/--files,
--body-file/--files-file), the environment fallbacks (PR_BODY,
PR_CHANGED_FILES), the usage/input errors (exit 2) and the script-form
exit codes (0 pass, 1 fail) are pinned too. The cases, named for the check
at the bottom of this file: test_src_with_changelog_passes,
test_src_without_changelog_and_without_marker_fails,
test_src_with_marker_passes, test_bare_marker_without_explanation_fails,
test_non_src_diff_passes_without_body_requirements,
test_empty_body_with_src_fails, test_unit_table, test_flag_forms,
test_env_fallbacks, test_missing_inputs_are_usage_errors,
test_script_exit_codes, test_docstring_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_pr_scope.py -q"""

import importlib.util
import os
import subprocess
import sys
import tempfile

import pytest

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_pr_scope_under_test", os.path.join(_here, "check-pr-scope.py"))
cps = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cps)


def verdict(body, files):
    """The (passed, output) pair for a fixture body and changed-file list."""
    passed, lines = cps.check_pr_scope(body, files)
    return passed, "\n".join(lines)


def test_src_with_changelog_passes(capsys):
    passed, out = verdict("the fix of the spill bug",
                          ["src/dxb.c", "ChangeLog.md", "tests/ut/x.c++"])
    assert passed
    assert "PASS" in out and "ChangeLog.md is updated" in out


def test_src_without_changelog_and_without_marker_fails():
    passed, out = verdict("a plain body", ["src/dbi.c"])
    assert not passed
    assert cps.FAIL_MESSAGE in out
    assert "src/dbi.c" in out
    assert "No user-facing impact: <why" in out


def test_src_with_marker_passes():
    passed, out = verdict(
        "body\n\nNo user-facing impact: dev-only internals, the public API "
        "and the on-disk format are untouched\n",
        ["src/dbi.c"])
    assert passed
    assert "the body states why" in out
    assert "dev-only internals" in out


def test_bare_marker_without_explanation_fails():
    passed, out = verdict("No user-facing impact:\n", ["src/dbi.c"])
    assert not passed
    assert "carries no explanation" in out


def test_non_src_diff_passes_without_body_requirements():
    passed, out = verdict("", ["tests/AGENTS.md", "docs/engineering/build.md",
                               ".github/workflows/ci-dispatch.yml"])
    assert passed
    assert "no src/** file is changed" in out


def test_empty_body_with_src_fails():
    passed, out = verdict("", ["src/txn-basal.c"])
    assert not passed
    assert cps.FAIL_MESSAGE in out


def test_unit_table():
    """The fixture table: (body, files, expected verdict, expected output
    fragment) - one row per branch and precision case of the check."""
    rows = [
        # the brief's branches
        ("body", ["src/x.c", "ChangeLog.md"], True, "ChangeLog.md is updated"),
        ("body", ["src/x.c"], False, cps.FAIL_MESSAGE),
        ("No user-facing impact: internal refactor\n", ["src/x.c"], True,
         "the body states why"),
        ("body", ["src/x.c"], False, "add to the body a line"),
        ("", ["tests/x.c++", "docs/a.md"], True, "does not apply"),
        ("", ["src/x.c"], False, cps.FAIL_MESSAGE),
        # the src/** matching is exactly the root prefix: the siblings and
        # the similarly-named paths never turn the check on
        ("", ["srcx/x.c"], True, "does not apply"),
        ("", ["asrc/x.c"], True, "does not apply"),
        ("", ["mdbx/src/x.c"], True, "does not apply"),
        ("", ["src/osal/osal.h", "src/dbi.c"], False, "src/osal/osal.h"),
        # the ChangeLog spelling is exact: the tracked root file, not a
        # case variant and not a nested namesake
        ("", ["src/x.c", "changelog.md"], False, cps.FAIL_MESSAGE),
        ("", ["src/x.c", "docs/ChangeLog.md"], False, cps.FAIL_MESSAGE),
        # the marker line: the markdown bullet and quote decorations are
        # accepted, a marker inside a sentence, a case variant and a
        # colon-less marker are not
        ("- No user-facing impact: dev-only plumbing\n", ["src/x.c"], True,
         "dev-only plumbing"),
        ("> No user-facing impact: quoted in the review block\n", ["src/x.c"],
         True, "quoted in the review block"),
        ("the reviewer asked for No user-facing impact: and we forgot\n",
         ["src/x.c"], False, cps.FAIL_MESSAGE),
        ("no user-facing impact: nothing user-facing\n", ["src/x.c"], False,
         cps.FAIL_MESSAGE),
        ("No user-facing impact nothing follows\n", ["src/x.c"], False,
         cps.FAIL_MESSAGE),
        # an empty diff is not a src diff
        ("", [], True, "does not apply"),
    ]
    for body, files, expected_pass, fragment in rows:
        passed, out = verdict(body, files)
        assert passed is expected_pass, (body, files, out)
        assert fragment in out, (body, files, out)


def test_flag_forms(capsys):
    # the string flags
    assert cps.main(["check-pr-scope.py", "--body", "x", "--files",
                     "src/a.c ChangeLog.md"]) == 0
    assert "ChangeLog.md is updated" in capsys.readouterr().out
    # the file flags, one path per line
    with tempfile.TemporaryDirectory() as root:
        body_path = os.path.join(root, "body.txt")
        files_path = os.path.join(root, "files.txt")
        with open(body_path, "w") as f:
            f.write("a plain body\n")
        with open(files_path, "w") as f:
            f.write("src/a.c\nsrc/b.c\nChangeLog.md\n")
        assert cps.main(["check-pr-scope.py", "--body-file", body_path,
                         "--files-file", files_path]) == 0
        out = capsys.readouterr().out
        assert "ChangeLog.md is updated" in out
        assert "2 src/** file(s)" in out
        # the files-file content splits on the newlines and the spaces alike
        with open(files_path, "w") as f:
            f.write("src/a.c\n")
        assert cps.main(["check-pr-scope.py", "--body-file", body_path,
                         "--files-file", files_path]) == 1
        assert cps.FAIL_MESSAGE in capsys.readouterr().out


def test_env_fallbacks(monkeypatch, capsys):
    monkeypatch.setenv("PR_BODY", "No user-facing impact: from the env\n")
    monkeypatch.setenv("PR_CHANGED_FILES", "src/a.c\n")
    assert cps.main(["check-pr-scope.py"]) == 0
    assert "the body states why" in capsys.readouterr().out
    monkeypatch.setenv("PR_BODY", "")
    monkeypatch.setenv("PR_CHANGED_FILES", "docs/a.md tests/x.c++")
    assert cps.main(["check-pr-scope.py"]) == 0
    assert "does not apply" in capsys.readouterr().out
    # the flags win over the environment
    monkeypatch.setenv("PR_CHANGED_FILES", "src/a.c")
    assert cps.main(["check-pr-scope.py", "--body", "x", "--files",
                     "ChangeLog.md src/a.c"]) == 0
    assert "ChangeLog.md is updated" in capsys.readouterr().out


def test_missing_inputs_are_usage_errors(monkeypatch, capsys):
    # no input at all, and a body without the file list: the usage error is
    # exit 2 (argparse), the message names the missing side
    monkeypatch.delenv("PR_BODY", raising=False)
    monkeypatch.delenv("PR_CHANGED_FILES", raising=False)
    with pytest.raises(SystemExit) as done:
        cps.main(["check-pr-scope.py"])
    assert done.value.code == 2
    assert "PR body is required" in capsys.readouterr().err
    with pytest.raises(SystemExit) as done:
        cps.main(["check-pr-scope.py", "--body", "x"])
    assert done.value.code == 2
    assert "changed-file list is required" in capsys.readouterr().err
    # a body file that cannot be read: the input error, exit 2, no traceback
    assert cps.main(["check-pr-scope.py", "--body-file",
                     os.path.join(_here, "no-such-body.txt"),
                     "--files", "src/a.c"]) == 2
    assert "cannot read the body file" in capsys.readouterr().err


def test_script_exit_codes():
    # the script form the gate job runs: 0 on a pass, 1 on the missing
    # marker, 2 on the usage error
    script = os.path.join(_here, "check-pr-scope.py")
    done = subprocess.run([sys.executable, script, "--body",
                           "No user-facing impact: dev-only", "--files",
                           "src/a.c"], capture_output=True)
    assert done.returncode == 0
    assert b"pr-scope: PASS" in done.stdout
    done = subprocess.run([sys.executable, script, "--body", "plain",
                           "--files", "src/a.c"], capture_output=True)
    assert done.returncode == 1
    assert b"pr-scope: FAIL" in done.stdout
    assert cps.FAIL_MESSAGE.encode() in done.stdout
    done = subprocess.run([sys.executable, script], capture_output=True)
    assert done.returncode == 2
    assert b"PR body is required" in done.stderr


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
