#!/usr/bin/env python3
"""The license-header lint of the test-suite files (tests/AGENTS.md,
`@anchor:tests-agents-md-hygiene`, issue
https://github.com/Mithril-mine/libmdbx-devel/issues/755).

The suite is proprietary in full: the governing text is `tests/LICENCE` (the
Test Suite Proprietary License), the reference header is the top of
`tests/ut/durability/dead-owner.c++`. No check looked at the license lines of
the suite, and thirteen files carried the library's Apache-2.0 line until
https://github.com/Mithril-mine/libmdbx-devel/pull/699 corrected them. The
lint checks every tracked file under `tests/` - the license document itself,
the third-party stubs (their own notices stay) and the generated
golden/fixtures corpora excluded:

(a) no license claim for itself other than `tests/LICENCE`: any SPDX license
    identifier line (the thirteen carried the Apache-2.0 one) or an
    Apache-2.0 boilerplate claim in the head of the file - a violation, the
    lint fails; the issue asks this outright (its item 1);
(b) the reference sentence (the issue's item 2) is reported, not enforced:
    a source file opens with the reference header, and a file of any other
    kind that opens with a license header carries the sentence too (the
    older "PROPRIETARY AND CONFIDENTIAL" notices are the residual shape).
    Whether the files without the sentence must get it is the owner's word -
    the issue's item 3 states so. Every file without the sentence (eighteen
    on the base tree: twelve old-form headers and six sources without any
    header, whose normalization is that same decision) is listed as pending
    and the lint exits 0; `--require-header` turns the pending list into
    failures, for the day the owner's word is given - the enforcement is
    then a one-flag switch.

The exact block shape and the copyright years are not linted - only the
sentence naming `tests/LICENCE` and the absence of a foreign claim are
machine-checkable without following the text of `tests/LICENCE` as it drifts.

Usage: check-license-headers.py [--require-header] [repo-root]
       (the root defaults to the repo of this file)
Exit codes: 0 = no violation (a pending list, if any, is printed),
1 = violations found (printed to stdout), 2 = usage error.
"""

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# A static derivation of the script location, never of argv: the module is
# imported under pytest, where a sys.argv read would point ROOT at tests/ci.
# The script-form override happens in main().
ROOT = os.path.dirname(os.path.dirname(HERE))

# The reference sentence a license header of the suite must carry: the name
# of the governing license, spelled by `tests/LICENCE` and quoted by the
# reference header (the top of tests/ut/durability/dead-owner.c++).
REFERENCE_SENTENCE = "Test Suite Proprietary License"

# The tag of a machine-readable license claim, assembled from parts: this
# file is itself scanned (it lives under tests/), and a whole literal here
# would trip its own check (a) - a false positive with no meaning.
SPDX_TAG = "SPDX-License-" + "Identifier"

# The claim phrases of the Apache-2.0 boilerplate header - the library's
# license, which does not apply to the suite's files. A reference to that
# license in prose ("does NOT apply to this file", the README's "differs
# from") matches none of them.
APACHE_CLAIM_RE = re.compile(
    r"licensed under the apache license"
    r"|apache\.org/licenses/LICENSE-2\.0"
    r"|compliance with the license", re.I)

# The markers a file opens a license header with: the `\copyright` Doxygen
# tag, a copyright line, the SPDX tag, the proprietary notice or the
# "licensed under" / "permission notice" boilerplate.
LICENSE_MARKER_RE = re.compile(
    r"\\copyright|copyright \(c\)|copyright \xa9|proprietary and confidential"
    r"|licensed under|permission notice", re.I)
SPDX_RE = re.compile(re.escape(SPDX_TAG) + r"\s*:", re.I)

# The windows, in lines: where a license header of a file opens (MARKER) and
# where the reference sentence and a boilerplate claim live (HEAD) - every
# conforming file of the tree carries the sentence within the first 25 lines
# (verified on the base tree: no file carries it deeper), and a header opens
# within the first 6. A sentence deeper than the window would be prose, not
# a header.
MARKER_LINES = 6
HEAD_LINES = 25

# The C/C++ sources of the suite: the reference-header rule covers them in
# full (any of them without the sentence is listed), where a file of any
# other kind enters the list only when it opens with a license header.
SOURCE_EXTENSIONS = (".c", ".h", ".c++", ".h++")

# The paths under tests/ outside the suite's own license: the license
# document itself, the third-party pthread_barrier stubs (Aleksey Demakov's
# BSD notice stays, `tests/framework/stub/LICENSE`), the generated golden
# corpus and its fixtures (data, not sources).
EXCLUDED_EXACT = ("LICENCE",)
EXCLUDED_PREFIXES = ("framework/stub/", "ut/tools/golden/", "ut/tools/fixtures/")


def _excluded(rel):
    return rel in EXCLUDED_EXACT or rel.startswith(EXCLUDED_PREFIXES)


def tests_files(root=None):
    """The suite's own files, as relpaths under tests/ (POSIX slashes): the
    tracked ones (git ls-files - the lint guards the repository's files, not
    a working tree's debris), with the exclusions applied. A non-git root
    (the selftest's synthetic trees) falls back to the filesystem walk."""
    root = root or ROOT
    tests_root = os.path.join(root, "tests")
    if os.path.exists(os.path.join(root, ".git")):
        raw = subprocess.run(["git", "-C", root, "ls-files", "-z", "--", "tests/"],
                             check=True, stdout=subprocess.PIPE).stdout
        rels = [p[len("tests/"):] for p in raw.decode("utf-8", "replace").split("\0") if p]
    else:
        rels = [os.path.relpath(os.path.join(dirpath, name), tests_root).replace(os.sep, "/")
                for dirpath, _, names in os.walk(tests_root) for name in names]
    return sorted(rel for rel in rels if not _excluded(rel))


def _head(text, limit):
    return "\n".join(text.splitlines()[:limit])


def _read(root, rel):
    with open(os.path.join(root, "tests", rel), encoding="utf-8", errors="replace") as f:
        return f.read()


def check_no_foreign_claim(root=None, rels=None):
    """(a) No file of the suite claims a license for itself other than
    `tests/LICENCE`: no SPDX license identifier line anywhere (the suite's
    license is not an SPDX entry - the thirteen files of the incident carried
    the Apache-2.0 tag), and no Apache-2.0 boilerplate claim in the head.
    The issue asks this outright - a violation, not a pending item."""
    problems = []
    root = root or ROOT
    for rel in tests_files(root) if rels is None else rels:
        text = _read(root, rel)
        hit = SPDX_RE.search(text)
        if hit:
            problems.append("{}: carries an {} claim ({}) - the suite's license is "
                            "tests/LICENCE, no identifier of another license applies"
                            .format(rel, SPDX_TAG, hit.group(0)))
        hit = APACHE_CLAIM_RE.search(_head(text, HEAD_LINES))
        if hit:
            problems.append("{}: opens with an Apache-2.0 boilerplate claim ({}) - the "
                            "Apache license of the library sources does not apply to "
                            "the suite (tests/LICENCE)".format(rel, hit.group(0)))
    return problems


def check_reference_sentence(root=None, rels=None):
    """(b) The files the reference-sentence rule covers without the sentence:
    a source file of the suite opens without the reference header (no header
    at all, or an old-form one), and a file of any other kind opens with a
    license header that carries no sentence. Whether these files must get
    the sentence is the owner's word (the issue's item 3 - and the twelve
    old-form headers are that same decision), so main() lists the result as
    pending and passes; --require-header turns it into failures. Each entry
    is '<rel>: <what is missing>'."""
    pending = []
    root = root or ROOT
    for rel in tests_files(root) if rels is None else rels:
        text = _read(root, rel)
        if REFERENCE_SENTENCE in _head(text, HEAD_LINES):
            continue
        if rel.endswith(SOURCE_EXTENSIONS):
            pending.append("{}: no reference license header - a source file of the "
                           "suite opens without the {} sentence naming tests/LICENCE "
                           "(the reference block: tests/ut/durability/dead-owner.c++)"
                           .format(rel, REFERENCE_SENTENCE))
        elif (SPDX_RE.search(_head(text, MARKER_LINES)) or
              LICENSE_MARKER_RE.search(_head(text, MARKER_LINES))):
            pending.append("{}: opens with a license header without the {} sentence "
                           "naming tests/LICENCE".format(rel, REFERENCE_SENTENCE))
    return pending


def main(argv):
    global ROOT
    require_header = False
    positional = []
    for arg in argv[1:]:
        if arg == "--require-header":
            require_header = True
        elif arg.startswith("-"):
            print("usage: check-license-headers.py [--require-header] [repo-root]")
            return 2
        else:
            positional.append(arg)
    if positional:
        ROOT = positional[0]
    problems = check_no_foreign_claim()
    pending = check_reference_sentence()
    if require_header:
        problems = problems + pending
        pending = []
    if problems:
        print("license-header violations "
              "(tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`, "
              "issue https://github.com/Mithril-mine/libmdbx-devel/issues/755):")
        for item in problems:
            print("  - " + item)
        return 1
    if pending:
        print("the reference-header rule - pending the owner's word "
              "(item 3 of https://github.com/Mithril-mine/libmdbx-devel/issues/755):")
        for item in pending:
            print("  - " + item)
        print("no violation ({} files pending; --require-header turns them "
              "into failures)".format(len(pending)))
        return 0
    print("license headers: clean ({} files scanned - no foreign license claim, "
          "the reference sentence of tests/LICENCE checked)".format(len(tests_files())))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
