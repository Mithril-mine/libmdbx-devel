#!/usr/bin/env python3
"""The PR scope check of the pull_request fast gate (.github/workflows/
ci-dispatch.yml) - issue
https://github.com/Mithril-mine/libmdbx-devel/issues/770.

A pull request whose diff touches `src/**` and does not touch `ChangeLog.md`
states in its body why the change has no user-facing entry: a line beginning
with the marker `No user-facing impact:` and carrying the explanation after
the marker, on the same line (the markdown list/bullet decorations `-`, `*`,
`>` before the marker are accepted). Without such a marker line the check
fails and names the remedy; a diff that updates `ChangeLog.md` passes as
today, and a diff that touches no `src/**` file makes the check not
applicable (pass). The rule the check enforces is AGENTS.md,
`@anchor:agents-md-changelog` and `@anchor:agents-md-issues` - they stand
unchanged; the marker wording is the PR's proposal for the owner to approve
at the review.

Inputs: the PR body and the changed-file list, each from its flag
(--body-file/--body, --files-file/--files) or its environment fallback
(PR_BODY, PR_CHANGED_FILES) - the gate job feeds the `gh pr view`/
`gh pr diff --name-only` outputs as files.

Usage: check-pr-scope.py (--body-file PATH | --body TEXT)
                         (--files-file PATH | --files TEXT)
Exit codes: 0 = pass, 1 = fail (the remedy is printed to stdout),
2 = usage or input error.
"""

import argparse
import os
import re
import sys

# The marker line the body must carry (issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/770, the proposed
# wording): the explanation must follow on the same line, so a bare marker
# line fails instead of passing silently.
MARKER = "No user-facing impact:"

# The changed path that turns the check on: any file under the engine
# sources (`src/**` in the diff's POSIX spellings - `srcx/...` and every
# other sibling of `src/` does not match).
SRC_PREFIX = "src/"

# The updated path that satisfies the rule outright (AGENTS.md,
# `@anchor:agents-md-changelog`): the exact spelling of the tracked file -
# the diff names repository paths, so no case or nested variants exist.
CHANGELOG_PATH = "ChangeLog.md"

# The failure message the gate prints (the wording of the change's brief).
FAIL_MESSAGE = ("PR touches src/** without ChangeLog.md and without the "
                "'No user-facing impact:' marker in the body — state why the "
                "engine change has no user-facing entry, or update "
                "ChangeLog.md")

# The markdown decorations a marker line may open with: list bullets and
# blockquote marks, possibly nested.
_DECORATION = re.compile(r"^(?:[-*>][ \t]+)+")


def marker_explanation(body):
    """The explanation of the marker line, or None when the body carries no
    marker line at all; '' when a marker line is present but bare (nothing
    follows the marker on its line). The first marker line that carries an
    explanation wins."""
    bare = False
    for line in body.splitlines():
        stripped = _DECORATION.sub("", line.strip())
        if not stripped.startswith(MARKER):
            continue
        explanation = stripped[len(MARKER):].strip()
        if explanation:
            return explanation
        bare = True
    return "" if bare else None


def check_pr_scope(body, files):
    """The verdict: (passed, output lines). `files` is an iterable of the
    diff's paths (POSIX spellings as `gh pr diff --name-only` prints them);
    `body` is the PR body text."""
    files = [f.strip().replace(os.sep, "/") for f in files if f and f.strip()]
    src_files = [f for f in files if f.startswith(SRC_PREFIX)]
    if not src_files:
        return True, ["pr-scope: PASS - no src/** file is changed, the "
                      "ChangeLog rule does not apply ({} file(s) in the "
                      "diff)".format(len(files))]
    if CHANGELOG_PATH in files:
        return True, ["pr-scope: PASS - ChangeLog.md is updated ({} src/** "
                      "file(s), {} file(s) in the diff)".format(
                          len(src_files), len(files))]
    explanation = marker_explanation(body)
    if explanation:
        shown = explanation if len(explanation) <= 80 else explanation[:77] + "..."
        return True, ["pr-scope: PASS - the body states why the src/** change "
                      "carries no ChangeLog entry (marker: \"No user-facing "
                      "impact: {}\")".format(shown)]
    lines = ["pr-scope: FAIL - " + FAIL_MESSAGE,
             "  src/** files changed: " + _cap(src_files)]
    if explanation is None:
        lines.append("  add to the body a line: No user-facing impact: <why "
                     "this engine change has no user-facing entry>")
    else:
        lines.append("  the marker line found in the body carries no "
                     "explanation - the reason follows the marker, on the "
                     "same line")
    return False, lines


def _cap(paths, limit=10):
    """The changed-file list of the failure message, capped to keep the log
    readable: the first `limit` entries and the count of the rest."""
    if len(paths) <= limit:
        return ", ".join(paths)
    return ", ".join(paths[:limit]) + ", and {} more".format(len(paths) - limit)


def _read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def build_parser():
    parser = argparse.ArgumentParser(
        description="The PR scope check: a src/** diff without ChangeLog.md "
                    "states its user-facing impact in the body "
                    "(issue https://github.com/Mithril-mine/libmdbx-devel/issues/770)")
    parser.add_argument("--body-file", help="the file carrying the PR body")
    parser.add_argument("--body", help="the PR body text")
    parser.add_argument("--files-file",
                        help="the file carrying the changed paths, one per line")
    parser.add_argument("--files",
                        help="the changed paths as one whitespace-separated string")
    return parser


def main(argv):
    parser = build_parser()
    args = parser.parse_args(argv[1:])
    body = None
    if args.body_file:
        try:
            body = _read(args.body_file)
        except OSError as err:
            print("pr-scope: cannot read the body file: {}".format(err),
                  file=sys.stderr)
            return 2
    elif args.body is not None:
        body = args.body
    elif os.environ.get("PR_BODY") is not None:
        body = os.environ["PR_BODY"]
    if body is None:
        parser.error("the PR body is required: --body-file PATH, --body TEXT "
                     "or the PR_BODY environment variable")

    files_text = None
    if args.files_file:
        try:
            files_text = _read(args.files_file)
        except OSError as err:
            print("pr-scope: cannot read the files file: {}".format(err),
                  file=sys.stderr)
            return 2
    elif args.files is not None:
        files_text = args.files
    elif os.environ.get("PR_CHANGED_FILES") is not None:
        files_text = os.environ["PR_CHANGED_FILES"]
    if files_text is None:
        parser.error("the changed-file list is required: --files-file PATH, "
                     "--files TEXT or the PR_CHANGED_FILES environment "
                     "variable")

    passed, lines = check_pr_scope(body, files_text.split())
    for line in lines:
        print(line)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
