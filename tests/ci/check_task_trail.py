#!/usr/bin/env python3
"""The task-trail check of a pull-request body (skynet/fix-review-cycle.md,
«Карточка знания», `@anchor:fix-review-cycle-knowledge-card`; issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231).

A PR of a swarm session carries four lines - the trail of the task:

    Knowledge-consulted: <store key>[, <store key>...] | none (<reason>)
    Knowledge-recorded:  <store key> -> @anchor:<slug>[, <store key> -> <repo path>...] | none (<reason>)
    Analysis:            <deviation slug>: <class> -> <outcome>[, ...] | nothing to change (<reason>)
    Rules:               rule-change proposal <URL>[, ...] | nothing to change (<reason>)

`Rules:` and `Analysis:` are common words, so the trail is recognized only
where a body keeps it - at its end: the last four recognized label lines
of the body are the trail, and a recognized line earlier than them counts
only when the earlier lines form a complete four-label set of their own
(a second complete block - the duplicate violation). A stray label word
above the trail - a list item like `- Rules: see AGENTS.md` - stays a
stray word: not a trail line. The recognized lines are top-level lines of
the body: a label matched on a line indented four or more spaces is
ignored (a CommonMark code block), the content of a fenced code block is
skipped whatever its indent (the closing fence must repeat the opening
marker's character with at least its length and carry no info text,
CommonMark) and the content of an HTML comment (`<!-- ... -->`) is
skipped. A quoted (`>`) line is not a trail line; a list marker (`-`, `*`)
and bold are tolerated in front of a label. The check verifies what CI can
verify - the presence and the grammar of the lines, and the git-side of
the recorded references: an `@anchor:<slug>` must be a tag defined in the
tree (the registry is the one of
skynet/MCP-shared-graph-memory/tools/scan_anchors.py, imported, never
copied) and a repository path must be a file in the tree. What CI cannot
verify: the existence of a store key (the store is unreachable from CI) -
the coordinator and the reviewer check the keys against the store.

The check runs for the swarm accounts only (`--accounts`): any other author
is skipped with a message that says the check did not run (not that it
passed). For a draft PR the violations are printed as warnings and the exit
code is 0; a ready-for-review PR fails with the exit code 1.

Usage:
  check_task_trail.py (--body-file FILE | body on stdin)
                      [--author LOGIN] [--draft]
                      [--accounts LOGIN[,LOGIN...]] [--root DIR]
Exit codes: 0 = passed / skipped / draft warnings, 1 = violations,
2 = usage error; an unusable anchor registry exits 2 as an infrastructure
failure - a broken check, never a trail violation.
"""

import argparse
import functools
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# A static derivation of the script location, never of argv: the module is
# imported under pytest, where a sys.argv read would point ROOT at tests/ci.
ROOT = os.path.dirname(os.path.dirname(HERE))

# <type>:<module>:<slug> - lowercase letters, digits and hyphens. The class
# follows the store's key normalizer
# (skynet/MCP-shared-graph-memory/mcp/normalize.py): the topic and the
# module keep lowercase Latin AND Cyrillic letters, digits and hyphens
# (uppercase is normalized away, digits are dropped from the topic) - a
# canonical key returned by the store must be quotable back, so the class
# is exactly the normalizer's alphabet, ASCII never alone.
_KEY_CLASS = r"[a-zа-я0-9-]+"
STORE_KEY_RE = re.compile(_KEY_CLASS + ":" + _KEY_CLASS + ":" + _KEY_CLASS)
# The deviation slug of an Analysis element (AGENTS.md, "Campaign findings"):
# an expressive slug, the same grammar as a code anchor's.
SLUG_RE = re.compile(r"[a-z0-9-]+")
ANCHOR_REF_RE = re.compile(r"@anchor:([a-z0-9-]+)")

ANALYSIS_CLASSES = ("not-found-at-point-of-use", "not-recorded",
                    "rule-missing-or-wrong", "found-and-ignored")
# The outcome forms; the space boundary is part of the form (a glued
# "proposalhttps://..." is not a proposal). A URL ending with sentence
# punctuation is a typo, not a URL.
_FIXED_RE = re.compile(r"^fixed[ \t]+in[ \t]+this[ \t]+PR$")
_PROPOSAL_RE = re.compile(r"^rule-change[ \t]+proposal[ \t]+(https?://\S+)$")
_ADVICE_RE = re.compile(r"^advice[ \t]+in[ \t]+store[ \t]+("
                        + STORE_KEY_RE.pattern + r")$")
_URL_TRAILING_PUNCT = ".,;:!?)\"]}'»"

# The trail lines: the key, the display name, the label body of the regex.
_TRAIL_LINES = (
    ("consulted", "Knowledge-consulted", "knowledge-consulted"),
    ("recorded", "Knowledge-recorded", "knowledge-recorded"),
    ("analysis", "Analysis", "analysis"),
    ("rules", "Rules", "rules"),
)
# A label: the whole word, case-insensitive, markdown decoration tolerated
# in front (a list marker, bold - not a quote: the trail lines are
# top-level lines of the body), spaces before the colon allowed; the bold
# closing after the colon (`**Knowledge-consulted:**`) is stripped from
# the value the same way.
_LABELS = {
    key: re.compile(r"^[-* \t]*\**[ \t]*" + pat + r"[ \t]*:[ \t]*\**[ \t]*(.*)$",
                    re.I)
    for key, _, pat in _TRAIL_LINES
}
_LABEL_NAMES = {key: name for key, name, _ in _TRAIL_LINES}
_FENCE_RE = re.compile(r"(`{3,}|~{3,})[ \t]*(.*)")
_NONE_HEAD_RE = re.compile(r"^none[ \t]*\((.*)\)")
_NOTHING_HEAD_RE = re.compile(r"^nothing[ \t]+to[ \t]+change[ \t]*\((.*)\)")
# the none forms without the parenthesized reason - a named violation, not
# an element-grammar one; the lookahead must not backtrack over its
# whitespace (a glued `none (` belongs to the head form above)
_BARE_NONE_RE = re.compile(r"^none(?![\w(])")
_BARE_NOTHING_RE = re.compile(r"^nothing[ \t]+to[ \t]+change(?![\w(])")
_RECORDED_ELEMENT_RE = re.compile(r"^(\S+)\s*->\s*(\S.*)$")


def extract_lines(body):
    """The recognized label lines of the body in order: (label, value).
    `Rules:` and `Analysis:` are common words, so recognition alone does
    not make a line a trail line - the caller takes the last four
    recognized lines as the trail (see check_trail). Skipped here: the
    content of a fenced code block whatever its indent (a fenced template
    quoted inside a list item is indented four spaces - still code), the
    content of an HTML comment (`<!-- ... -->`, one line or many), a line
    indented four or more spaces (a CommonMark code block) and a quoted
    (`>`) line - none of these are trail lines. The closing fence repeats
    the opening marker's character with at least its length and carries no
    info text."""
    found = []
    open_fence = None
    in_comment = False
    for line in body.splitlines():
        if in_comment:
            if "-->" in line:
                in_comment = False
            continue
        # a fence at any indent: inside a list item a fence is indented
        # four spaces and still opens a code block (CommonMark)
        fence = _FENCE_RE.match(line.lstrip(" "))
        if fence:
            marker, info = fence.group(1), fence.group(2)
            if open_fence is None:
                if "`" not in info:  # a backtick in the info string never opens
                    open_fence = (marker[0], len(marker))
            elif marker[0] == open_fence[0] and len(marker) >= open_fence[1] \
                    and not info:
                open_fence = None
            continue
        if open_fence is not None:
            continue
        if "<!--" in line:
            # an HTML comment's content is not body text; the comment may
            # close on the same line
            if "-->" not in line.split("<!--", 1)[1]:
                in_comment = True
            continue
        indent = len(line) - len(line.lstrip(" "))
        if indent >= 4:
            continue
        stripped = line.strip()
        for name, label_re in _LABELS.items():
            m = label_re.match(stripped)
            if m:
                found.append((name, m.group(1).strip()))
                break
    return found


def split_elements(value):
    """The comma-separated elements of a list value; a comma inside
    parentheses does not split."""
    out, depth, cur = [], 0, []
    for ch in value:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth = max(0, depth - 1)
        if ch == "," and depth == 0:
            out.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
    out.append("".join(cur).strip())
    return [e for e in out if e != ""]


def _check_pipe(value, label, violations):
    """The `|` alternative belongs to the format spec; checked before the
    none forms, so a tail after `none (<reason>)` is named by its own
    violation and never silently passes inside a matched group. A `|`
    inside a parenthesized reason (`none (a | b)`) is no alternative -
    only one outside every parenthesis is."""
    depth = 0
    for ch in value:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth = max(0, depth - 1)
        elif ch == "|" and depth == 0:
            violations.append(
                "%s: '|' carries the format's alternative, a line holds "
                "either the elements or the none form (<reason>), got %r"
                % (label, value))
            return True
    return False


def _check_none_form(value, label, head, bare, form_name, violations):
    """The shared none-form of a trail line (`none (<reason>)` for the
    knowledge lines, `nothing to change (<reason>)` for Analysis and
    Rules): the reason must be non-empty. The reason may carry nested
    parentheses - the head match is not end-anchored, and a recognized
    non-empty tail after the form is its own named violation. True when
    the value IS the none form (handled), False when the elements form
    must be parsed."""
    m = head.match(value)
    if m is None:
        if bare.match(value):
            violations.append(
                "%s: the %s form needs a non-empty reason in parentheses, "
                "got %r" % (label, form_name, value))
            return True
        return False
    tail = value[m.end():].strip()
    if tail:
        violations.append(
            "%s: unrecognized tail after the none form: %r" % (label, tail))
        return True
    if not m.group(1).strip():
        violations.append(
            "%s: the %s form needs a non-empty reason in parentheses, "
            "got %r" % (label, form_name, value))
    return True


def _url_tail_error(url):
    """The error of a URL that ends with sentence punctuation, or None -
    a trailing dot or bracket is a typo of the body, not a part of the
    link."""
    if url and url[-1] in _URL_TRAILING_PUNCT:
        return "the URL %r carries trailing punctuation" % url
    return None


def check_consulted(value, violations):
    """`<store key>[, ...]` or `none (<reason>)`."""
    label = _LABEL_NAMES["consulted"]
    if _check_pipe(value, label, violations):
        return
    if _check_none_form(value, label, _NONE_HEAD_RE, _BARE_NONE_RE, "none",
                        violations):
        return
    elements = split_elements(value)
    if not elements:
        violations.append(
            "%s: the line holds no store key and no none (<reason>) form"
            % label)
    for element in elements:
        if not STORE_KEY_RE.fullmatch(element):
            violations.append(
                "%s: %r is not a store key <type>:<module>:<slug> of "
                "lowercase letters (Latin and Cyrillic), digits and "
                "hyphens" % (label, element))


def check_recorded(value, violations, slugs, root):
    """`<store key> -> (@anchor:<slug> | <repo path>)[, ...]` or
    `none (<reason>)`; the git-side references resolve here."""
    label = _LABEL_NAMES["recorded"]
    if _check_pipe(value, label, violations):
        return
    if _check_none_form(value, label, _NONE_HEAD_RE, _BARE_NONE_RE, "none",
                        violations):
        return
    elements = split_elements(value)
    if not elements:
        violations.append(
            "%s: the line holds no record and no none (<reason>) form"
            % label)
    for element in elements:
        m = _RECORDED_ELEMENT_RE.match(element)
        if not m or not STORE_KEY_RE.fullmatch(m.group(1)):
            violations.append(
                "%s: %r is not a pair <store key> -> @anchor:<slug> "
                "(or -> <repo path>)" % (label, element))
            continue
        ref = m.group(2).strip()
        anchor = ANCHOR_REF_RE.fullmatch(ref)
        if anchor:
            if anchor.group(1) not in slugs:
                violations.append(
                    "%s: @anchor:%s is not a tag defined in the tree (the "
                    "registry of skynet/MCP-shared-graph-memory/tools/"
                    "scan_anchors.py)" % (label, anchor.group(1)))
        elif ref.startswith("@anchor:"):
            violations.append(
                "%s: %r is not an @anchor:<slug> form ([a-z0-9-]+)"
                % (label, ref))
        elif ref.startswith("/"):
            violations.append(
                "%s: the path %r must be relative to the repository root"
                % (label, ref))
        else:
            norm = os.path.normpath(os.path.join(root, ref))
            inside = norm == os.path.normpath(root) or \
                norm.startswith(os.path.normpath(root) + os.sep)
            if not inside:
                violations.append(
                    "%s: the path %r leaves the tree" % (label, ref))
            elif not os.path.isfile(norm):
                violations.append(
                    "%s: the path %r is not a file in the tree"
                    % (label, ref))


def check_analysis(value, violations):
    """`<slug>: <class> -> <outcome>[, ...]` or `nothing to change (<reason>)`."""
    label = _LABEL_NAMES["analysis"]
    if _check_pipe(value, label, violations):
        return
    if _check_none_form(value, label, _NOTHING_HEAD_RE, _BARE_NOTHING_RE,
                        "nothing-to-change", violations):
        return
    elements = split_elements(value)
    if not elements:
        violations.append(
            "%s: the line holds no deviation element and no "
            "nothing-to-change (<reason>) form" % label)
    for element in elements:
        head, arrow, outcome = element.partition("->")
        if not arrow:
            violations.append(
                "%s: %r is not a deviation element <slug>: <class> -> "
                "<outcome>" % (label, element))
            continue
        slug, _, cls = head.partition(":")
        slug, cls = slug.strip(), cls.strip()
        outcome = outcome.strip()
        if not SLUG_RE.fullmatch(slug):
            violations.append(
                "%s: the deviation slug %r of %r is not an expressive "
                "slug ([a-z0-9-]+)" % (label, slug, element))
        if cls not in ANALYSIS_CLASSES:
            violations.append(
                "%s: the class %r of %r is none of %s"
                % (label, cls, element, ", ".join(ANALYSIS_CLASSES)))
        if _FIXED_RE.match(outcome):
            continue
        m = _PROPOSAL_RE.match(outcome)
        if m:
            err = _url_tail_error(m.group(1))
            if err:
                violations.append("%s: %s" % (label, err))
            continue
        if _ADVICE_RE.match(outcome):
            continue
        violations.append(
            "%s: the outcome %r of %r is none of 'fixed in this PR', "
            "'rule-change proposal <URL>', 'advice in store <store key>'"
            % (label, outcome, element))


def check_rules(value, violations):
    """`rule-change proposal <URL>[, ...]` or `nothing to change (<reason>)`
    - the verdict on the rules (AGENTS.md, "Self-improvement: the rules
    learn from the work": the lesson's outcome is a rule-change proposal or
    an explicit nothing to change)."""
    label = _LABEL_NAMES["rules"]
    if _check_pipe(value, label, violations):
        return
    if _check_none_form(value, label, _NOTHING_HEAD_RE, _BARE_NOTHING_RE,
                        "nothing-to-change", violations):
        return
    elements = split_elements(value)
    if not elements:
        violations.append(
            "%s: the line holds no rule-change proposal and no "
            "nothing-to-change (<reason>) form" % label)
    for element in elements:
        m = _PROPOSAL_RE.match(element)
        if not m:
            violations.append(
                "%s: %r is not a 'rule-change proposal <URL>' form"
                % (label, element))
            continue
        err = _url_tail_error(m.group(1))
        if err:
            violations.append("%s: %s" % (label, err))


@functools.lru_cache(maxsize=None)
def anchor_slugs(root):
    """The slugs of every anchor tag defined in the tree - source tags and
    document tags, the union the anchor gate itself checks; the registry is
    imported from skynet/MCP-shared-graph-memory/tools/scan_anchors.py, not
    copied. Raises on an unusable registry: the caller reports it as an
    infrastructure failure, never as a trail violation. A scan of the tree
    costs seconds, hence the cache."""
    path = os.path.join(root, "skynet", "MCP-shared-graph-memory", "tools",
                        "scan_anchors.py")
    spec = importlib.util.spec_from_file_location("scan_anchors_for_trail",
                                                  path)
    module = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(module)
    except (OSError, ImportError) as e:
        raise RuntimeError("the anchor scanner is unusable at %s (%s)"
                           % (path, e))
    src_anchors, src_errors = module.scan([root], [], root)
    doc_anchors, doc_errors = module.scan_documents([root], root)
    if src_errors or doc_errors:
        for e in src_errors + doc_errors:
            sys.stderr.write("%s:%d: %s: %s\n"
                             % (e["file"], e["line"], e["code"], e["message"]))
        raise RuntimeError(
            "the anchor scanner reported malformed tags; fix the tree "
            "(the anchor gate covers it separately)")
    return {a["slug"] for a in src_anchors + doc_anchors}


def check_trail(body, root):
    """The violations of the four trail lines of `body`; `root` resolves
    the git-side references. The anchor registry is built lazily and only
    for lines that carry an @anchor reference (a body without anchor
    references pays nothing).

    The trail is the last four recognized label lines of the body - the
    lines live at the body's end, and `Rules:`/`Analysis:` are common
    words: a stray label line above the trail (a list item `- Rules: see
    AGENTS.md`) must not fail a valid body. A recognized line earlier
    than the last four counts only when the earlier lines form a complete
    four-label set - a second trail block, the duplicate violation. A
    label matched twice within the last four is named by its own
    violation, and the missing labels of the last four are named as
    missing."""
    violations = []
    recognized = extract_lines(body)
    trail = recognized[-4:]
    if {name for name, _ in recognized[:-4]} >= set(_LABELS):
        violations.append(
            "the trail appears more than once - one four-line block per "
            "PR body")
    values = {name: [v for n, v in trail if n == name]
              for name in _LABELS}
    for name, _, _ in _TRAIL_LINES:
        found = values[name]
        if not found:
            violations.append(
                "the %s line is missing from the PR body (the format: "
                "skynet/fix-review-cycle.md, «Карточка знания», "
                "`@anchor:fix-review-cycle-knowledge-card`)"
                % _LABEL_NAMES[name])
        elif len(found) > 1:
            violations.append(
                "the %s line appears more than once - one line per PR body"
                % _LABEL_NAMES[name])
    if len(values["consulted"]) == 1:
        check_consulted(values["consulted"][0], violations)
    if len(values["recorded"]) == 1:
        needs_slugs = any(ANCHOR_REF_RE.search(v) for v in values["recorded"])
        slugs = anchor_slugs(root) if needs_slugs else None
        check_recorded(values["recorded"][0], violations, slugs, root)
    if len(values["analysis"]) == 1:
        check_analysis(values["analysis"][0], violations)
    if len(values["rules"]) == 1:
        check_rules(values["rules"][0], violations)
    return violations


def read_body(path):
    """The body text: from --body-file, else from stdin."""
    if path:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    return sys.stdin.read()


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="The task-trail check of a pull-request body "
                    "(skynet/fix-review-cycle.md). The existence of the "
                    "store keys is NOT checked (the store is unreachable "
                    "from CI) - the coordinator and the reviewer check "
                    "them; the git-side references (@anchor tags, "
                    "repository files) resolve against the tree.")
    ap.add_argument("--body-file", default=None,
                    help="the file with the PR body (default: stdin)")
    ap.add_argument("--author", default=None,
                    help="the PR author's login")
    ap.add_argument("--draft", action="store_true",
                    help="the PR is a draft: violations are warnings, "
                         "the exit code is 0")
    ap.add_argument("--accounts", default="",
                    help="the swarm account logins, comma-separated")
    ap.add_argument("--root", default=".",
                    help="the tree root for the git-side reference "
                         "resolution (default: the current directory)")
    args = ap.parse_args(argv)

    root = os.path.abspath(args.root)
    accounts = {a.strip() for a in args.accounts.split(",") if a.strip()}
    author = (args.author or "").strip()
    if author not in accounts:
        print("skipped: author %s is not a swarm account - the check did "
              "not run (not passed)" % (author or "(none)"))
        return 0

    try:
        body = read_body(args.body_file)
    except OSError as e:
        print("check-task-trail: the body is unreadable (%s)" % e.strerror,
              file=sys.stderr)
        return 2

    # an infrastructure failure is not a trail violation: a broken
    # registry fails the job with a named error, never as a red trail
    try:
        violations = check_trail(body, root)
    except Exception as e:
        print("check-task-trail: infrastructure failure, not a trail "
              "violation (%s)" % e, file=sys.stderr)
        return 2

    if not violations:
        print("check-task-trail: clean (the four trail lines hold; the "
              "store keys' existence is not a CI check)")
        return 0
    if args.draft:
        for v in violations:
            print("warning: %s" % v)
        print("check-task-trail: %d warning(s) on a draft - the trail "
              "must hold before the PR leaves draft" % len(violations))
        return 0
    print("task-trail violations (the format: skynet/fix-review-cycle.md, "
          "«Карточка знания», `@anchor:fix-review-cycle-knowledge-card`):")
    for v in violations:
        print("  - %s" % v)
    print("check-task-trail: %d violation(s); the store keys' existence is "
          "not a CI check - the coordinator and the reviewer check them"
          % len(violations))
    return 1


if __name__ == "__main__":
    sys.exit(main())
