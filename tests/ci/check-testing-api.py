#!/usr/bin/env python3
"""The testing-API regulation lint (tests/AGENTS.md,
`@anchor:tests-agents-md-testing-api`,
issue https://github.com/Mithril-mine/libmdbx-devel/issues/519).

Checks five invariants of the staged "no direct inclusion" campaign:

(a) every `MDBX_TST_*` mirror macro defined in `tests/api.h` is pinned with
    a `STATIC_ASSERT`/`STATIC_ASSERT_MSG` in `tests/api.c` - a drift of a
    mirrored constant is a build break, not a silent test skew;
(b) every type declared in `tests/api.h` (an opaque instance handle, a
    mirrored struct, a value-mirror enum, a forwarded function-type
    typedef) is pinned with a `STATIC_ASSERT` in `tests/api.c` that
    references the type - the size (and, for the mirrored structs, the
    offsets of the fields the tests read) must be checked against the
    live internal definition, so a layout drift is a build break, not a
    silent test skew;
(c) the direct `#include`s of library sources (`src/...`) within `tests/ut`
    and `tests/framework` stay inside the sanctioned list of issue https://github.com/Mithril-mine/libmdbx-devel/issues/519 -
    the list shrinks to empty as the rework stages land, and any new
    direct inclusion outside it fails the lint;
(d) the per-operation record files are named by the unit registration
    (tests/AGENTS.md, "Per-operation logging goes to a file"): outside
    the file named log-file-selftest.c++ (the failure-path selftest, whose
    paths are intentionally wrong), every unit_log_file /
    unit_engine_logger construction must take NO argument - the owner
    derives the record name from MDBX_TST_UNIT_NAME, which the unit's
    ctest entry exports (cmake/testing.cmake); an explicit argument - a
    path or anything else, an argument list or a non-empty brace
    initializer, at a construction site or in a factory line - is a
    violation naming the mechanics.
    * the accepted spellings: the plain declaration `type name;`, the
      `type const name;` declarator, the empty-brace `type name{};` init
      and the copy-init `type name = {};`; the declaration-specifier
      prefixes (static, const, extern, constexpr, thread_local, mutable,
      inline) anchor like the preceders - `static unit_log_file r;` is
      counted and `static unit_log_file r("p")` is flagged;
    * the match is anchored to a statement: the owner token must start a
      statement - it follows `;{}`/`=` or a specifier chain at a boundary,
      never a comma or a base-list colon (the `:` anchors only an access
      specifier, `public:`/`protected:`/`private:`). A line start is a
      boundary only when the previous non-space character is one of `;{}=`
      or there is none: a continuation line is never a boundary, so a
      multi-line spelling whose owner token does not start its line (the
      wrapped base list, the wrapped-parens copy-init included) is out of
      scope; a statement also follows a preprocessor line (including a
      backslash-continued one) - directive lines are transparent to the
      boundary search;
    * out of scope, silently unseen - the documented holes, each pinned
      clean by the lint's tests: member/static access, sizeof/alignof and
      template arguments (the `std::make_unique<unit_log_file>("p")`
      factory included - the owner token is a template argument and no
      owner spelling matches it), pointer/reference declarations and
      parameters, the for/if-init declarations, string mentions of the
      type, a construction through a typedef/using alias of the owner, the
      ctor-initializer-list spelling, the second declarator of a
      multi-declarator line, a function declaration returning the owner
      (the empty `()` argument list - the most-vexing-parse: it is never
      a construction in C++), an inheritance base clause
      (`struct F : public unit_log_file { ... }`), the
      `optional<unit_log_file>::emplace("path")`-style template member
      calls, a new-expression (`new unit_log_file("x")`), a construction
      inside a call argument (`take(unit_log_file("x"))`), an
      attribute-prefixed declaration (`[[maybe_unused]] unit_log_file
      r("x")`), a macro body (`#define REC(name) unit_log_file name("x")`),
      a case/label follower, and a lambda's `return unit_log_file(p)`;
    * limits: the copy-init accepts only the empty-brace initializer - any
      other non-`(` one (`= make_record("hardcoded.log")`, a factory
      declared in another file included) is flagged, for a legal one can
      only be an elided temporary whose construction site is what the rule
      forbids; a comparison against the owner (`a == unit_log_file("p")`)
      is unseen - a lone `=` is the copy-init preceder, the tail of `==`
      is not, and the class defines no comparison today (a future
      operator== makes the row live); a using-alias DECLARATION of the
      owner (`using record_t = unit_log_file;`) reads as a default
      construction and is counted as one - the `=` anchor; a typedef
      declaration is not a construction position and is unseen, like any
      expression spelling; a function-pointer declarator -
      `unit_log_file (*cb)(int);` standalone - is flagged with the same
      wording as any other argument list; a diagnostic string quoting a
      construction spelling can be flagged when the quoted spelling sits
      at a declaration-shaped position
      (`"...; unit_log_file r(path);..."`) - the lint has no literal
      awareness, the string-interior masking was dropped with the parsing
      machinery;
    * limits of the scan itself: only the .c/.c++/.cpp sources of tests/ut
      are walked (no headers, no other directory), and an export missing
      under CI is silent - the owner falls back to the executable's name
      (the selftest's CI leg and check_unit_name_export() carry it).

(e) the MDBX_TST_UNIT_NAME export is load-bearing: the add_gtest() and
    add_gtest_unit() bodies of cmake/testing.cmake must each carry the
    APPEND literal of the export, and no caller in tests/**/CMakeLists.txt
    may set the ENVIRONMENT property without the APPEND keyword - a
    replacement silently drops the whole registration chain
    (check_unit_name_export()).

Usage: check-testing-api.py [repo-root]  (defaults to the repo of this file)
Exit codes: 0 = clean, 1 = violations found (printed to stdout).
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# A static derivation of the script location, never of argv: the module is
# imported under pytest, where a sys.argv read would point ROOT at tests/ci.
# The script-form override happens in main().
ROOT = os.path.dirname(os.path.dirname(HERE))

# The sanctioned direct inclusions of library sources within the test
# units, keyed by the path under tests/ (POSIX slashes). The https://github.com/Mithril-mine/libmdbx-devel/issues/519 campaign
# is complete - nothing is sanctioned anymore: neither the gtest units, nor
# the scenario framework (the latter consumes the testing API and the public
# headers only). The map stays as the guard against future regressions.
SANCTIONED = {}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]*)"', re.M)
MIRROR_RE = re.compile(r'^#\s*define\s+(MDBX_TST_[A-Za-z0-9_]+)', re.M)
# The types declared in tests/api.h: everything spelled `MDBX_tst_*` there is
# a type (struct/union/enum tags, their typedefs, function-type typedefs) -
# the API functions are lowercase `mdbx_tst_*` and the macro mirrors are
# uppercase `MDBX_TST_*`.
TYPES_RE = re.compile(r'\bMDBX_tst_[A-Za-z0-9_]+\b')


def check_mirror_pins():
    """Every MDBX_TST_* macro in tests/api.h has a STATIC_ASSERT in tests/api.c."""
    with open(os.path.join(ROOT, "tests", "api.h"), encoding="utf-8") as f:
        header = f.read()
    with open(os.path.join(ROOT, "tests", "api.c"), encoding="utf-8") as f:
        impl = f.read()
    mirrors = MIRROR_RE.findall(header)
    problems = []
    for name in mirrors:
        pattern = re.compile(r'STATIC_ASSERT(?:_MSG)?\s*\([^;]*\b{}\b'.format(name))
        if not pattern.search(impl):
            problems.append("the mirror macro {} has no STATIC_ASSERT pin in tests/api.c".format(name))
    return mirrors, problems


def check_type_pins():
    """Every type declared in tests/api.h has a STATIC_ASSERT in tests/api.c.

    A `typedef struct MDBX_tst_foo {...} MDBX_tst_foo_t;` declaration is one
    type: the pin may reference either spelling, so the bare tag is satisfied
    by a pin on its typedef alias (and vice versa)."""
    with open(os.path.join(ROOT, "tests", "api.h"), encoding="utf-8") as f:
        header = f.read()
    with open(os.path.join(ROOT, "tests", "api.c"), encoding="utf-8") as f:
        impl = f.read()
    # the tag -> typedef-alias pairs of the struct/union declarations
    pairs = {}
    for tag, alias in re.findall(
            r'typedef\s+(?:struct|union)\s+(MDBX_tst_\w+)\s*\{[^}]*\}\s*(MDBX_tst_\w+)\s*;', header, re.S):
        pairs[tag] = alias
    names = set(TYPES_RE.findall(header))
    # one pin per declaration: the bare tag is the same type as its typedef
    required = sorted(n for n in names if n not in pairs)
    problems = []
    for name in required:
        pattern = re.compile(r'STATIC_ASSERT(?:_MSG)?\s*\([^;]*\b{}\b'.format(name))
        if not pattern.search(impl):
            problems.append("the testing-API type {} has no STATIC_ASSERT pin in tests/api.c "
                            "(the size and, for a mirrored struct, the offsets of the fields "
                            "the tests read must be pinned against the live definition)".format(name))
    return required, problems


def check_sanctioned_includes():
    """No direct src/-includes in tests/ut and tests/framework beyond the sanctioned list."""
    problems = []
    src_root = os.path.normpath(os.path.join(ROOT, "src"))
    tests_root = os.path.normpath(os.path.join(ROOT, "tests"))
    scan_roots = [os.path.normpath(os.path.join(tests_root, "ut")), os.path.normpath(os.path.join(tests_root, "framework")),
                  os.path.normpath(os.path.join(tests_root, "support"))]
    for root in scan_roots:
        for dirpath, _, names in os.walk(root):
            for name in names:
                if not name.endswith((".c", ".c++", ".h++", ".h")):
                    continue
                path = os.path.normpath(os.path.join(dirpath, name))
                unit_key = os.path.relpath(path, tests_root).replace(os.sep, "/")
                allowed = SANCTIONED.get(unit_key, set())
                with open(path, encoding="utf-8", errors="replace") as f:
                    text = f.read()
                for m in INCLUDE_RE.finditer(text):
                    target = m.group(1)
                    resolved = os.path.normpath(os.path.join(os.path.dirname(path), target))
                    if not resolved.startswith(src_root + os.sep):
                        continue  # not an include of the library sources
                    src_ref = "src/" + os.path.relpath(resolved, src_root).replace(os.sep, "/")
                    if src_ref not in allowed:
                        problems.append("{}: unsanctioned direct inclusion of {} "
                                        "(issue https://github.com/Mithril-mine/libmdbx-devel/issues/519)"
                                        .format(unit_key, src_ref))
    return problems


def _cmake_call_bodies(text, name):
    """The argument bodies of every `name(...)` call: balanced-paren scan."""
    for m in re.finditer(r'\b%s\(' % re.escape(name), text):
        depth, i = 1, m.end()
        while depth and i < len(text):
            if text[i] == '(':
                depth += 1
            elif text[i] == ')':
                depth -= 1
            i += 1
        yield text[m.end():i - 1]


TEST_SUITE_RE = re.compile(r'^TEST(?:_[A-Z]+)?\(\s*([A-Za-z0-9_]+)\s*,', re.M)


def _source_tokens(tokens, start):
    """The path tokens of a SOURCES list: a fully quoted token is a path
    (the quoted style of the issues registrations) stripped and kept, a
    capitalized token is a keyword (LIBRARY, DEPENDS, LABELS, TIMEOUT,
    PREFIX - every keyword of the registrations is capitalized) and ends
    the list, and a token with inner quotes is neither a path nor a
    keyword - it ends the list too. Without the keyword stop a trailing
    LIBRARY would be opened as a source file by the consumers. The
    tokenizer is whitespace-based: a quoted path containing a space reads
    as two tokens and the source is not registered - its SUITE then has no
    entry and check_merged_suites reports the orphan loudly, never
    silently unchecked."""
    for token in tokens[start:]:
        if not token:
            continue
        if token[0].isupper():
            return
        if token.startswith('"') and token.endswith('"') and len(token) > 1:
            yield token[1:-1]
        elif '"' in token:
            return
        else:
            yield token


def registration_index(root=None):
    """The merged-binary registration index of check_merged_suites(): the
    sources of every add_gtest_merged() binary keyed by the binary, the
    add_gtest_unit() entries keyed by (binary, suite). The record-owner
    check does not read the registrations at all - the record name comes
    from the MDBX_TST_UNIT_NAME export at run time - so this index serves
    the SUITE agreement alone, and a malformed registration is reported
    once, here."""
    problems = []
    sources_by_binary = {}
    unit_by_suite = {}
    root = root or ROOT
    # The registrations live in the main CMakeLists and in the issues
    # subdirectory (its sources resolve relative to that directory).
    layouts = [(os.path.join(root, "tests", "CMakeLists.txt"), os.path.join(root, "tests"),
                "tests/CMakeLists.txt"),
               (os.path.join(root, "tests", "ut", "issues", "CMakeLists.txt"),
                os.path.join(root, "tests", "ut", "issues"), "tests/ut/issues/CMakeLists.txt")]
    for cmake_path, base, shown in layouts:
        with open(cmake_path, encoding="utf-8") as f:
            text = f.read()
        # Comments name the functions too (e.g. "via add_gtest_unit()"): drop
        # their content before the paren scan.
        text = re.sub(r'#[^\n]*', '', text)
        for body in _cmake_call_bodies(text, "add_gtest_merged"):
            tokens = body.split()
            if "SOURCES" in tokens:
                sources_by_binary[tokens[0]] = [
                    (base, rel) for rel in _source_tokens(tokens, tokens.index("SOURCES") + 1)]
        for body in _cmake_call_bodies(text, "add_gtest_unit"):
            tokens = body.split()
            if len(tokens) < 2:
                problems.append(shown + ": add_gtest_unit() without a unit name")
                continue
            binary, name = tokens[0], tokens[1]
            if "SUITE" in tokens and tokens.index("SUITE") + 1 < len(tokens):
                suite = tokens[tokens.index("SUITE") + 1]
            else:
                suite = name.replace("-", "_")
            unit_by_suite[(binary, suite)] = name
    return sources_by_binary, unit_by_suite, problems


def check_merged_suites(index=None):
    """The SUITE of every add_gtest_unit() matches a TEST() suite of its
    merged binary's sources, and every source suite has an entry: a mismatched
    --gtest_filter selects no tests while the ctest entry stays green."""
    if index is None:
        index = registration_index()
    sources_by_binary, unit_by_suite, _ = index
    suites_by_binary = {}
    for binary, suite in unit_by_suite:
        suites_by_binary.setdefault(binary, set()).add(suite)
    problems = []
    for binary, sources in sources_by_binary.items():
        file_suites = {}
        for base, rel in sources:
            with open(os.path.join(base, rel), encoding="utf-8", errors="replace") as f:
                file_suites[rel] = {m.group(1) for m in TEST_SUITE_RE.finditer(f.read())}
        registered = suites_by_binary.get(binary, set())
        suite_files = {}
        for rel, suites in sorted(file_suites.items()):
            if len(suites) != 1:
                problems.append("{}: {} gtest suites in one merged source {}: {}"
                                .format(binary, len(suites), rel, sorted(suites)))
            elif suites & registered == set():
                problems.append("{}: suite {} of {} has no add_gtest_unit() entry - "
                                "the --gtest_filter would select nothing"
                                .format(binary, next(iter(suites)), rel))
            for suite in suites:
                suite_files.setdefault(suite, []).append(rel)
        for suite, files in sorted(suite_files.items()):
            if len(files) > 1:
                problems.append("{}: gtest suite {} is defined by more than one merged source: {} - "
                                "the entries of the later sources would select nothing"
                                .format(binary, suite, files))
        orphaned = registered - set().union(*file_suites.values()) if file_suites else registered
        for suite in sorted(orphaned):
            problems.append("{}: add_gtest_unit() SUITE {} matches no TEST() suite "
                            "in the merged sources".format(binary, suite))
    return problems


_LOG_OWNER_NAMES = r'(?:unit_log_file|unit_engine_logger)'
# The spellings of a record owner: the declarator (plain, or `const` after
# the type) followed by `;` - the default construction the mechanics accept -
# or by `{`, `(` or `=` (the copy-init `type name = {...}`). The empty-brace
# init and the empty `= {}` copy-init are accepted; any argument list and a
# non-empty brace initializer are flagged; the empty `()` argument list is
# the most-vexing-parse function declaration, never a construction. The
# optional declarator is what keeps the assignment/factory form `type(...)`
# and the function-pointer declarator `type (*cb)(int)` matched too. What
# the regex cannot see - member/static access, declarations and parameters,
# one declarator of many - is out of the lint's scope by its module
# docstring, item (d): it is neither checked nor flagged.
LOG_OWNER_RE = re.compile(
    r'\b' + _LOG_OWNER_NAMES + r'(?:\s+const\s+\w+|\s+\w+)?\s*(?P<opener>[;{(=])')
# The failure-path selftest is exempt by its exact basename - its record
# paths are intentionally wrong. A substring match would exempt a future
# lookalike (real-selftest.c++ and the like) that must be linted.
SELFTEST_BASENAME = "log-file-selftest.c++"

# The declaration preceders a statement may follow on the same line; the
# `:` case keeps its own branch (an access specifier anchors, an
# inheritance clause does not), and a `=` anchors only as a lone one (the
# tail of `==` is a comparison, not an initializer).
_DECLARATION_PRECEDERS = ";{}="
# The declaration-specifier words the anchor walks back through: each word
# of the chain must itself sit at a boundary by the same rule.
_DECLARATION_SPECIFIERS = (
    "static", "const", "extern", "constexpr", "thread_local", "mutable", "inline")


def _logical_line_start(text, line_start):
    """The start of the logical line the physical line at line_start
    belongs to: a backslash-continued directive spills its body over the
    physical lines that follow, so the walk goes back while the previous
    physical line rstrip()-ends with a backslash."""
    while line_start > 0:
        prev_start = text.rfind("\n", 0, line_start - 1) + 1
        if not text[prev_start:line_start - 1].rstrip().endswith("\\"):
            break
        line_start = prev_start
    return line_start


def _at_declaration_boundary(text, match_start):
    """True when the owner token starts a statement: it follows one of
    `;{}`/`=` or an access specifier at a boundary, or a chain of
    declaration-specifier words (static, const, extern, constexpr,
    thread_local, mutable, inline) whose own start is anchored the same
    way - `static unit_log_file r;` is anchored, `return
    unit_log_file("x")` is not. A line start is a boundary only when the
    previous non-space character is one of `;{}=` (the declaration
    preceders minus the base-list colon) or there is none: a line whose
    predecessor is a comma, an operator, a `(` or a base-list colon is a
    continuation, never a start - the clang-format-wrapped base list
    (`struct fixture : ::testing::Test,\\n unit_log_file { ... }`) is not
    read as a construction. The `:` anchors only an access specifier -
    the word before it must be public/protected/private - so a base-list
    colon does not anchor either. A preprocessor line is transparent: the
    predecessor that ends a directive line is the keyword's last letter,
    never a preceder, so the resolution repeats from the line before it -
    a directive is never a boundary by itself, mid-continuation it keeps
    the continuation unresolved; the logical line is resolved, so a
    backslash-continued directive is transparent as a whole. A lone `=`
    anchors, the tail of `==` is a comparison and does not."""
    start = match_start
    while True:
        i = start - 1
        while i >= 0 and text[i] in " \t\r":
            i -= 1
        if i < 0:
            return True  # the file start
        if text[i] == "\n":
            # the first token of its line: the previous non-space character
            # decides (a continuation line is never a boundary)
            while i >= 0 and text[i] in " \t\r\n":
                i -= 1
            if i < 0:
                return True  # nothing but blanks before: the file start
        # a preprocessor line is transparent to the boundary search: the
        # predecessor that ends a directive line is the keyword's last
        # letter, never a preceder - jump to the line before it and repeat
        # the resolution (a loop: consecutive directives). The logical line
        # is resolved: a backslash-continued directive spills its body over
        # the physical lines that follow, and a continuation line does not
        # start with `#` by itself.
        line_start = text.rfind("\n", 0, i) + 1
        logical_start = _logical_line_start(text, line_start)
        line_end = text.find("\n", i)
        if line_end < 0:
            line_end = len(text)
        if (text[logical_start:line_end].lstrip().startswith("#")
                and text[i + 1:line_end].strip() == ""):
            start = logical_start
            continue
        if text[i] == "=":
            # a copy-init preceder is a lone `=`: the tail of `==` is a
            # comparison, not an initializer
            if i > 0 and text[i - 1] == "=":
                return False
            return True
        if text[i] in _DECLARATION_PRECEDERS:
            return True
        if text[i] == ":":
            j = i - 1
            while j >= 0 and (text[j].isalnum() or text[j] == "_"):
                j -= 1
            return text[j + 1:i] in ("public", "protected", "private")
        # the preceding word may be a declaration specifier, whose own
        # start is anchored by the same rule
        j = i
        while j >= 0 and (text[j].isalnum() or text[j] == "_"):
            j -= 1
        if text[j + 1:i + 1] in _DECLARATION_SPECIFIERS:
            start = j + 1
            continue
        return False


def strip_cpp_comments(text):
    """Drops the // and /* */ comments, keeping "..." and '...' spans
    intact: a comment marker inside a literal is text (backslash escapes
    honored), and a quote inside a comment does not open a literal - a
    '"' character literal must not switch the // recognition off.

    Approximations: an R"(...)" raw literal is treated as a plain quoted
    span (a quote-like sequence inside it ends the span early; an odd
    number of inner quotes makes the last span run to the end of the
    file, so the // comments that follow read as literal text and the
    owner spellings inside them are not masked - a malformed region can
    produce a false finding, the lint must not be read as justifying
    every message), and an apostrophe outside a literal (a digit
    separator) would open a character span running to the next quote -
    the test sources use no digit separator outside comments."""
    out = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if ch == '"' or ch == "'":
            out.append(ch)
            i += 1
            while i < n:
                if text[i] == '\\' and i + 1 < n:
                    out.append(text[i:i + 2])
                    i += 2
                elif text[i] == ch:
                    out.append(ch)
                    i += 1
                    break
                else:
                    out.append(text[i])
                    i += 1
        elif text.startswith('//', i):
            while i < n and text[i] != '\n':
                i += 1
        elif text.startswith('/*', i):
            end = text.find('*/', i + 2)
            end = n if end < 0 else end + 2
            # keep the newlines of the span: the TEST() suite regex is
            # line-anchored, and a multi-line comment must not glue the
            # following line onto a prefixed one
            out.append("".join(c if c == "\n" else " " for c in text[i:end]))
            i = end
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def _bracket_content(text, opener_at):
    """The content between the bracket at opener_at and its matching
    closer: a balanced scan, cut at the first top-level comma. A quoted
    span, string or character literal, is content text, not structure:
    its commas and parens (`"sub,dir/unit-a.log"`) do not cut and do not
    shift the balance, and the `"` inside a character literal
    (`pick('"')`) does not open a string span (backslash escapes
    honored). None when the bracket never closes. The record-owner check
    uses it to tell an empty brace/paren group from a non-empty one; the
    comma cut is harmless there (a group of any content is flagged either
    way)."""
    depth, i, start = 1, opener_at + 1, opener_at + 1
    while i < len(text):
        ch = text[i]
        if ch == '"' or ch == "'":
            i += 1
            while i < len(text):
                if text[i] == '\\' and i + 1 < len(text):
                    i += 2
                elif text[i] == ch:
                    i += 1
                    break
                else:
                    i += 1
            continue
        if ch in "({":
            depth += 1
        elif ch in ")}":
            depth -= 1
            if depth == 0:
                break
        elif ch == "," and depth == 1:
            break
        i += 1
    else:  # the loop ran out of text: the bracket never closes
        return None
    return text[start:i].strip()


def check_log_file_naming(root=None):
    """Every per-operation record owner takes no argument outside the
    failure-path selftest: the record name comes from the unit registration
    (the ctest entry exports MDBX_TST_UNIT_NAME, cmake/testing.cmake) and
    the owner derives it at the first open, so the accepted spellings are
    the default constructions - the plain declaration, the `const`
    declarator, the empty-brace init and the `= {}` copy-init - and any
    explicit argument (a path or anything else, an argument list or a
    non-empty brace initializer, a factory line included) is a violation
    naming the mechanics (tests/AGENTS.md, "Per-operation logging goes to a file"). The match is anchored to a
    declaration position (_at_declaration_boundary); the empty `()`
    argument list is the most-vexing-parse function declaration, never a
    construction, and is out of scope. The selftest is exempt by its exact
    basename: its paths are intentionally wrong.

    Returns (problems, owners_checked, sources_checked): an owner is
    counted once its spelling is accepted, a source once a match of the
    owner regex is seen in it."""
    problems = []
    owners_checked = 0
    sources_checked = 0
    root = root or ROOT
    for dirpath, _, names in os.walk(os.path.join(root, "tests", "ut")):
        for name in names:
            if not name.endswith((".c", ".c++", ".cpp")):
                continue
            if name == SELFTEST_BASENAME:
                continue  # the failure-path selftest: intentionally-bad paths
            path = os.path.normpath(os.path.join(dirpath, name))
            with open(path, encoding="utf-8", errors="replace") as f:
                text = strip_cpp_comments(f.read())
            owners = list(LOG_OWNER_RE.finditer(text))
            if not owners:
                continue
            sources_checked += 1
            for m in owners:
                if not _at_declaration_boundary(text, m.start()):
                    continue
                opener = m.group("opener")
                opener_at = m.end() - 1
                if opener == ";":
                    # the default construction: the name is derived from
                    # MDBX_TST_UNIT_NAME at the first open
                    owners_checked += 1
                    continue
                if opener == "=":
                    # the copy-init spelling `type name = {...}`: the
                    # initializer follows the `=`. Only the empty-brace
                    # initializer is accepted - any other non-`(` one can
                    # only be an elided temporary whose construction site
                    # is what the rule forbids, a factory declared in
                    # another file included. A lone `=` only: the opener
                    # followed by another `=` is a comparison, not an
                    # initializer (the class defines no comparison today;
                    # a future operator== makes the shape live)
                    if text[m.end():m.end() + 1] == "=":
                        continue
                    j = m.end()
                    while j < len(text) and text[j] in " \t\r\n":
                        j += 1
                    if j >= len(text):
                        continue
                    if text[j] in "{(":
                        opener = text[j]
                        opener_at = j
                content = _bracket_content(text, opener_at)
                if content == "":
                    if opener == "{":
                        # the empty-brace init is the default construction
                        owners_checked += 1
                    # the empty `()` argument list is a function
                    # declaration (the most-vexing-parse), not a
                    # construction: neither counted nor flagged
                    continue
                if opener == "{":
                    form = "a non-empty brace initializer"
                elif opener == "(":
                    form = "an argument list"
                else:
                    # the initializer is neither a brace nor a paren group:
                    # an identifier or a call expression
                    form = "an initializer without braces"
                problems.append("{}: a record-owner spelling the mechanics do not accept: {} - "
                                "the record name comes from the unit registration (the ctest "
                                "entry exports MDBX_TST_UNIT_NAME, tests/AGENTS.md, "
                                '"Per-operation logging goes to a file"); '
                                "the explicit path is the failure-path selftest's tool"
                                .format(path, form))
    return problems, owners_checked, sources_checked


# The load-bearing export of the record-name mechanics: the literal both
# registering functions of cmake/testing.cmake must carry (compared with
# normalized whitespace), and the APPEND keyword the callers must keep.
_UNIT_NAME_APPEND = ('set_property(TEST ${name} APPEND PROPERTY '
                     'ENVIRONMENT "MDBX_TST_UNIT_NAME=${name}")')


def _cmake_function_body(text, name):
    """The body of the `function(name ...)` definition, from after the
    header to the matching endfunction() (spelled with or without the
    name); None when the definition is absent."""
    m = re.search(r'\bfunction\(%s\b[^)]*\)' % re.escape(name), text)
    if not m:
        return None
    end = re.search(r'\bendfunction\b', text[m.end():])
    return text[m.end():m.end() + end.start()] if end else None


def check_unit_name_export(root=None):
    """The MDBX_TST_UNIT_NAME export is load-bearing: the record owners
    derive the record name from it (tests/AGENTS.md, "Per-operation
    logging goes to a file", the APPEND-only contract of the registration
    chain), so a dropped APPEND silently reverts every unit to the
    executable-name fallback. Two invariants:
    (i) the add_gtest() and add_gtest_unit() bodies of cmake/testing.cmake
    each carry the export literal (a normalized-whitespace textual
    assertion over the comment-stripped file - a commented-out append is
    a dropped one);
    (ii) a caller in tests/**/CMakeLists.txt that sets the ENVIRONMENT
    property without the APPEND keyword would silently drop the whole
    registration chain (the ASAN options, the timeout scale, this name) -
    the tests/ut/issues/CMakeLists.txt conversions are the precedent; the
    property token is matched whole-word, so ENVIRONMENT_MODIFICATION is
    not a hit."""
    problems = []
    root = root or ROOT
    with open(os.path.join(root, "cmake", "testing.cmake"), encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r'#[^\n]*', '', text)
    target = " ".join(_UNIT_NAME_APPEND.split())
    for function in ("add_gtest", "add_gtest_unit"):
        body = _cmake_function_body(text, function)
        if body is None:
            problems.append("cmake/testing.cmake: the function({}) definition is not found"
                            .format(function))
            continue
        if target not in " ".join(body.split()):
            problems.append("cmake/testing.cmake: function({}) does not export MDBX_TST_UNIT_NAME "
                            "- the record owners derive the record name from it".format(function))
    for dirpath, _, names in os.walk(os.path.join(root, "tests")):
        if "CMakeLists.txt" not in names:
            continue
        path = os.path.normpath(os.path.join(dirpath, "CMakeLists.txt"))
        shown = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r'#[^\n]*', '', text)
        cite = ('(tests/AGENTS.md, "Per-operation logging goes to a file", '
                'the APPEND-only chain)')
        for call in _cmake_call_bodies(text, "set_tests_properties"):
            if re.search(r'\bENVIRONMENT\b', call) and not re.search(r'\bAPPEND\b', call):
                problems.append("{}: set_tests_properties() sets ENVIRONMENT without APPEND - "
                                "a replacement drops the registration chain (the ASAN options, "
                                "the timeout scale, MDBX_TST_UNIT_NAME) {}".format(shown, cite))
        for call in _cmake_call_bodies(text, "set_property"):
            tokens = call.split()
            if (tokens and tokens[0] == "TEST" and re.search(r'\bENVIRONMENT\b', call)
                    and not re.search(r'\bAPPEND\b', call)):
                problems.append("{}: set_property(TEST ...) sets ENVIRONMENT without APPEND - "
                                "a replacement drops the registration chain (the ASAN options, "
                                "the timeout scale, MDBX_TST_UNIT_NAME) {}".format(shown, cite))
    return problems


def main(argv):
    global ROOT
    if len(argv) > 1:
        ROOT = argv[1]
    mirrors, problems = check_mirror_pins()
    types, type_problems = check_type_pins()
    problems += type_problems
    problems += check_sanctioned_includes()
    index = registration_index()
    problems += index[2]
    problems += check_merged_suites(index)
    naming_problems, naming_owners, naming_sources = check_log_file_naming()
    problems += naming_problems
    problems += check_unit_name_export()
    if problems:
        print("testing-API regulation violations "
              "(tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`, issue https://github.com/Mithril-mine/libmdbx-devel/issues/519):")
        for item in problems:
            print("  - " + item)
        print("mirrors found in tests/api.h: " + (", ".join(mirrors) if mirrors else "(none)"))
        print("types found in tests/api.h: " + (", ".join(types) if types else "(none)"))
        return 1
    print("testing-API regulation: clean ({} mirror(s) and {} type(s) pinned, "
          "the src/-includes within the sanctioned list, "
          "{} record-owner spelling(s) in {} source(s) checked)".format(
              len(mirrors), len(types), naming_owners, naming_sources))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
