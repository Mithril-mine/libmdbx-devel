#!/usr/bin/env python3
"""count_check_sites.py — per-TEST check-site counts, the fidelity
instrument of a dedup/refactor PR (tests/AGENTS.md, the "A dedup/refactor
PR shows the fidelity instruments" rule, `@anchor:tests-agents-md-fidelity-instruments`;
issue https://github.com/Mithril-mine/libmdbx-devel/issues/793).

The review of the consolidation plan
(https://github.com/Mithril-mine/libmdbx-devel/issues/656) made the
fidelity gate blocking while ~8.8k LOC of assertions moved into shared
helpers; the campaign ran two instruments per PR, but no rule text
required them. This script is the first instrument: it scans the C++
test sources and emits one line per gtest TEST body with the number of
check call-sites in that body, so a refactor's fidelity (the number of
check sites per TEST preserved) is shown by a mechanical before/after
diff instead of an assertion-by-assertion read.

Check-site families counted — the counting vocabulary of that campaign
(the "fidelity gate" section of the plan the review above belongs to):

  * EXPECT_[A-Z0-9_]+  — every EXPECT_* macro (EXPECT_EQ, EXPECT_TRUE,
    EXPECT_NO_THROW, EXPECT_NEAR, EXPECT_STREQ, ...);
  * ASSERT_[A-Z0-9_]+  — every ASSERT_* macro (ASSERT_EQ, ASSERT_TRUE,
    ASSERT_NO_FATAL_FAILURE, ...);
  * ADD_FAILURE and ADD_FAILURE_AT, plus FAIL — the gtest
    failure-verdict macros; FAIL() is gtest's fatal ADD_FAILURE form and
    is counted as a member of this family.

A site is counted where a family name is immediately followed by `(` in
the TEST body. Comments and string/character literals are stripped
before counting (a mention in a comment is not a call-site), and the
body's brace structure is matched with the same lexer, so literals and
comments cannot confuse it. Sites outside TEST bodies — in fixture or
helper functions — are not attributed to any TEST. The suite's own
check helpers (`MDBX_TST_CHECK`, `mdbx_tst_expect_ok`) are not gtest
macros and are not counted: the families above are what the campaign
counted, and both sides of a before/after diff use the same instrument.
gtest TEST macros other than TEST/TEST_F/TEST_P (TYPED_TEST and
friends) do not occur in this corpus and are not scanned. A TEST
duplicated across `#if` arms yields one row per textual body (the
inactive arm's stub row carries a low count next to the live body's) --
pair them up when diffing. A FAIL() inside a macro body that TESTs
expand (e.g. a fixture SKIP helper) is likewise not attributed to any
TEST; both sides of the diff use the same instrument, so the class
stays diff-safe.

Output (stdout): one tab-separated line per TEST body, sorted by file
and test name, so a before/after diff is mechanical:

    <file>\t<SuiteName.TestName>\t<count>

Files are printed relative to the scan root with `/` separators; TEST
bodies with zero check-sites are listed with a zero count (a dropped
only-check shows as 0). A summary goes to stderr. The scan is
deterministic: the file walk is sorted and nothing is read from the
environment.

Intended use — run on the base, run on the head, diff; the per-TEST
counts of a dedup/refactor PR must be unchanged (a count that does
change is named and justified site by site in the PR body):

    git switch <base> && python3 tests/ci/count_check_sites.py > /tmp/base.txt
    git switch <head> && python3 tests/ci/count_check_sites.py > /tmp/head.txt
    diff /tmp/base.txt /tmp/head.txt

The script is an author instrument, not a CI gate: the evidence lives in
the PR body (the rule text in tests/AGENTS.md). Stdlib only.

Exit codes: 0 — the scan is clean; 1 — parse problems were reported to
stderr (the offending file and line named); 2 — the scan root does not
exist.
"""

import argparse
import os
import re
import sys

TEST_MACRO_RE = re.compile(r"\b(TEST|TEST_F|TEST_P)\s*\(")
CHECK_SITE_RE = re.compile(
    r"\b(EXPECT_[A-Z0-9_]+|ASSERT_[A-Z0-9_]+|ADD_FAILURE_AT|ADD_FAILURE|FAIL)\s*\("
)
SCAN_EXTENSIONS = (".c++", ".h++")

CHAR_LITERAL_RE = re.compile(r"'(\\.|[^\\'\n])'")


def strip_comments_and_literals(text):
    """Replace the contents of comments and string/char literals with
    spaces (keeping the offsets), so neither the brace matcher nor the
    counter sees them. Raw strings R"delim(...)delim" are skipped whole.
    Unterminated literals are stopped at the newline (defensive; none in
    the corpus)."""
    out = list(text)
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if text[k] != "\n":
                    out[k] = " "
            i = j
        elif c == '"':
            j = _string_end(text, i)
            for k in range(i, min(j, n)):
                if text[k] != "\n":
                    out[k] = " "
            i = max(j, i + 1)
        elif c == "'":
            m = CHAR_LITERAL_RE.match(text, i)
            if m:
                for k in range(i, m.end()):
                    out[k] = " "
                i = m.end()
            else:
                i += 1
        elif c == "R" and i + 1 < n and text[i + 1] == '"':
            j = _raw_string_end(text, i + 1)
            for k in range(i, min(j, n)):
                if text[k] != "\n":
                    out[k] = " "
            i = max(j, i + 1)
        else:
            i += 1
    return "".join(out)


def _string_end(text, start):
    """The index past the closing quote of the string opening at
    `text[start] == '"'`; escapes honored, the scan stops at a newline."""
    i = start + 1
    n = len(text)
    while i < n:
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == '"':
            return i + 1
        if c == "\n":
            return i
        i += 1
    return n


def _raw_string_end(text, quote_at):
    """The index past the closing `"...)delim"` of a raw string whose `R"`
    sits at `quote_at - 1`. Returns `quote_at` unchanged when the prefix
    is not a raw-string shape, so the main loop re-examines the quote as
    a plain string's opening."""
    m = re.compile(r'R"([^()\\\s]*)\(').match(text, quote_at - 1)
    if not m:
        return quote_at
    delim = m.group(1)
    closer = ')' + delim + '"'
    j = text.find(closer, m.end())
    return len(text) if j < 0 else j + len(closer)


def match_brace(text, open_at):
    """The index of the `}` closing the `{` at `text[open_at]`, or -1.
    The text must already be comment/literal-stripped."""
    depth = 0
    for i in range(open_at, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return -1


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def split_macro_args(text, open_at):
    """The two macro arguments (suite, name) as stripped strings plus the
    index of the argument list's closing `)`, or None when the
    parentheses do not balance or the arity is not two."""
    depth = 0
    for i in range(open_at, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                args = text[open_at + 1:i].split(",")
                if len(args) != 2:
                    return None
                return args[0].strip(), args[1].strip(), i
    return None


def scan_file(path, rel, rows, errors):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    plain = strip_comments_and_literals(text)
    for m in TEST_MACRO_RE.finditer(plain):
        parsed = split_macro_args(plain, m.end() - 1)
        if parsed is None:
            errors.append("%s:%d: TEST macro arguments do not split into two"
                          % (rel, line_of(text, m.start())))
            continue
        suite, name, args_close = parsed
        body_open = _body_open(plain, args_close + 1)
        if body_open < 0:
            errors.append("%s:%d: no `{` body found after the TEST macro"
                          % (rel, line_of(text, m.start())))
            continue
        body_close = match_brace(plain, body_open)
        if body_close < 0:
            errors.append("%s:%d: the TEST body braces do not balance"
                          % (rel, line_of(text, m.start())))
            continue
        count = len(CHECK_SITE_RE.findall(plain, body_open + 1, body_close))
        rows.append((rel, "%s.%s" % (suite, name), count))


def _body_open(plain, search_from):
    """The index of the TEST body's `{`: the first non-whitespace
    character after the macro's argument list must be that `{` (the
    gtest macros are class declarations); anything else is a parse
    error, reported by the caller."""
    i = search_from
    n = len(plain)
    while i < n and plain[i] in " \t\r\n":
        i += 1
    if i < n and plain[i] == "{":
        return i
    return -1


def collect_files(root):
    found = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for filename in sorted(filenames):
            if filename.endswith(SCAN_EXTENSIONS):
                found.append(os.path.join(dirpath, filename))
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Per-TEST gtest check-site counts (EXPECT_*/ASSERT_*/"
                    "ADD_FAILURE/FAIL) over the C++ test sources; a "
                    "dedup/refactor PR shows the counts unchanged by a "
                    "before/after diff (tests/AGENTS.md, the fidelity "
                    "instruments rule).",
        epilog="Intended use: run on the base, run on the head, diff — the\n"
               "per-TEST counts must be unchanged:\n"
               "  python3 tests/ci/count_check_sites.py > /tmp/base.txt\n"
               "  git switch <head>\n"
               "  python3 tests/ci/count_check_sites.py > /tmp/head.txt\n"
               "  diff /tmp/base.txt /tmp/head.txt\n"
               "\n"
               "The counts go into the PR body; the script is not a CI gate.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--root", default="tests",
        help="the directory scanned recursively (default: tests); only "
             ".c++ and .h++ files are read",
    )
    args = parser.parse_args(argv)

    if not os.path.isdir(args.root):
        print("count_check_sites.py: no such directory: %s" % args.root,
              file=sys.stderr)
        return 2

    rows = []
    errors = []
    files = collect_files(args.root)
    for path in files:
        rel = os.path.relpath(path, args.root).replace(os.sep, "/")
        scan_file(path, rel, rows, errors)
    rows.sort()

    for rel, test_name, count in rows:
        print("%s\t%s\t%d" % (rel, test_name, count))

    sites = sum(count for _, _, count in rows)
    print("# files: %d, TEST bodies: %d, check-sites: %d"
          % (len(files), len(rows), sites), file=sys.stderr)
    for message in errors:
        print("count_check_sites.py: %s" % message, file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
