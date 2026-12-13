#!/usr/bin/env python3
"""The testing-API regulation lint (tests/AGENTS.md,
`@anchor:tests-agents-md-testing-api`,
issue https://github.com/Mithril-mine/libmdbx-devel/issues/519).

Checks four invariants of the staged "no direct inclusion" campaign:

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
(d) the per-operation record files are named after their units
    (tests/AGENTS.md, "Per-operation logging goes to a file"): the lint
    reads the add_ut()/add_gtest_merged()/add_gtest_unit() registrations of
    tests/CMakeLists.txt and tests/ut/issues/CMakeLists.txt, and every
    unit_log_file / unit_engine_logger owner must take its path as a
    direct init with a plain string literal or a char-array/pointer
    constant of the source, whose basename is exactly the ctest unit name
    plus the `.log` suffix; the file named log-file-selftest.c++ is exempt
    (its paths are intentionally wrong). The scope is every owner of a
    recognized spelling - the direct inits `type name(...)`,
    `type name{...}`, `type const name(...)` and the assignment-form
    temporary `type(...)`.
    * the accepted arguments: a plain literal (adjacent literals joined)
      and a char-array/pointer constant of the source, qualified or not
      and unambiguous within its file;
    * flagged, whatever the argument, with one cannot-verify wording for
      any rejected shape - "a construction spelling the lint cannot
      verify: <form>": a concatenation, a std::string temporary, a
      .c_str() call, an expression - factory declarations included, the
      rule requires the path visible at the construction site, and a
      factory hides it; an identifier that names no char constant of the
      source is reported as a resolution finding;
    * out of scope, silently unseen: member/static access,
      sizeof/alignof and template arguments, pointer/reference
      declarations and parameters, string mentions of the type, a
      construction through a typedef/using alias of the owner, and the
      ctor-initializer-list spelling; a function-pointer declarator -
      `unit_log_file (*cb)(int);` standalone or as a parameter - is
      flagged as an unverifiable spelling;
    * known holes: the second declarator of a multi-declarator line
      (`type a("ok"), b("wrong")`) is neither seen nor flagged while its
      file would be written, and the later declarators of a
      comma-separated constant line are invisible to the ambiguity check
      (two same-name definitions on one line count as one); a constant
      inside a disabled preprocessor region or a macro body is indexed as
      live - two textual definitions of one name stay an ambiguity; an
      odd-quote raw literal can lose the constants that follow (the
      parity limit).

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
    """The path tokens of a SOURCE/SOURCES list: a fully quoted token is a
    path (the quoted style of the issues registrations) stripped and kept,
    a capitalized token is a keyword (LIBRARY, DEPENDS, LABELS, TIMEOUT,
    PREFIX - every keyword of the registrations is capitalized) and ends
    the list, and a token with inner quotes is neither a path nor a
    keyword - it ends the list too. Without the keyword stop a trailing
    LIBRARY would be opened as a source file by the consumers. The
    tokenizer is whitespace-based: a quoted path containing a space reads
    as two tokens and its source lands as "cannot be resolved" - loud
    and actionable, never silently unchecked."""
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
    """The unit/binary registration index shared by check_merged_suites()
    and check_log_file_naming(): the add_ut() sources keyed by their unit
    name, the sources of every add_gtest_merged() binary keyed by the
    binary, the add_gtest_unit() entries keyed by (binary, suite). One
    parser for both checks: a malformed registration is reported once,
    here, and never re-reported by a consumer that would parse the same
    call again."""
    problems = []
    units_by_source = {}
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
        for body in _cmake_call_bodies(text, "add_ut"):
            tokens = body.split()
            if "SOURCE" not in tokens:
                continue
            name = tokens[0]
            for rel in _source_tokens(tokens, tokens.index("SOURCE") + 1):
                units_by_source[os.path.normpath(os.path.join(base, rel))] = name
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
    return units_by_source, sources_by_binary, unit_by_suite, problems


def check_merged_suites(index=None):
    """The SUITE of every add_gtest_unit() matches a TEST() suite of its
    merged binary's sources, and every source suite has an entry: a mismatched
    --gtest_filter selects no tests while the ctest entry stays green."""
    if index is None:
        index = registration_index()
    _, sources_by_binary, unit_by_suite, _ = index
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
# The construction of a record owner: the optional `name` / `const name`
# declarator (the const construction is `type const name(...)`), the brace
# init, and the assignment-form temporary `type(...)`. The captured group
# is the opening paren or brace whose balance the argument extraction
# follows. What the regex cannot see - member/static access, declarations
# and parameters, one declarator of many - is out of the lint's scope by
# its module docstring, item (d): it is neither checked nor flagged.
LOG_OWNER_RE = re.compile(r'\b' + _LOG_OWNER_NAMES + r'(?:\s+(?:const\s+)?\w+)?\s*([{(])')
# The char-array and char-pointer constants an owner's path may be taken
# from: the modifier order varies (`static const char kX[]`, `const char
# *const kX`, `static constexpr const char kX[]`, `char const kX[]`), so the
# modifiers repeat around the `*`; a namespace- or class-qualified
# definition (`const char fixture::kPath[]`) is keyed by its terminal
# segment, while a global `::kX` definition is not captured - its use is
# reported as the resolution finding. The known-uncaptured spellings, so
# the next widening starts from facts: u8"..." literals, template-id
# qualified names (`F<int>::kPath`), the global-`::` definitions. The
# value group captures adjacent literals whole ("a" "b"); the consumer
# concatenates the quoted fragments.
CONSTANT_DEF_RE = re.compile(
    r'\b(?:(?:static|constexpr|const)\s+)*char\s*(?:const\s+)?\*?\s*(?:const\s+)?'
    r'((?:(?:\w+::)*)\w+)\s*'
    r'(?:\[[^\]]*\])?\s*=\s*((?:"[^"]*"\s*)+)')
# The failure-path selftest is exempt by its exact basename - its record
# paths are intentionally wrong. A substring match would exempt a future
# lookalike (real-selftest.c++ and the like) that must be linted.
SELFTEST_BASENAME = "log-file-selftest.c++"


def strip_cpp_comments(text):
    """Drops the // and /* */ comments, keeping "..." and '...' spans
    intact: a comment marker inside a literal is text (backslash escapes
    honored), and a quote inside a comment does not open a literal - a
    '"' character literal must not switch the // recognition off.

    Approximations: an R"(...)" raw literal is treated as a plain quoted
    span (a quote-like sequence inside it ends the span early; an odd
    number of inner quotes makes the last span run to the end of the
    file - the constants that follow start inside a span and report the
    resolution finding), and an apostrophe outside a literal (a digit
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


def _quoted_span_intervals(text):
    """The [start, end) intervals of the quoted spans - string and
    character literals, backslash escapes honored. The same raw-string
    approximation as strip_cpp_comments: a raw literal's first quote
    closes it early, so a phantom definition inside a raw literal starts
    inside a span and is not indexed; an odd number of inner quotes makes
    the last span run to the end of the file - the constants that follow
    start inside a span and report the resolution finding."""
    intervals = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if ch == '"' or ch == "'":
            start = i
            i += 1
            while i < n:
                if text[i] == '\\' and i + 1 < len(text):
                    i += 2
                elif text[i] == ch:
                    i += 1
                    break
                else:
                    i += 1
            intervals.append((start, i))
        else:
            i += 1
    return intervals


def _in_span(intervals, position):
    """True when position sits inside one of the quoted-span intervals."""
    for start, end in intervals:
        if start <= position < end:
            return True
    return False


def _inside_paren_context(text, intervals, match_start):
    """True when a constant sitting at match_start is inside a parameter
    list or an argument list: an unmatched `(` on the way back - counting
    `)` up and `(` down at positions outside the quoted spans - means the
    paren context is open at the constant. The statement boundary (`;`,
    `{`, `}` or the file start) is searched outside the quoted spans too:
    a `;`/`{`/`}` inside a string default is a literal, not a boundary. A
    statement boundary bounds the damage of an unmatched `(`, and a
    stray `)` above the boundary is not this statement's context; a
    preprocessor line is not a boundary - directive content before the
    constant participates in the count."""
    boundary = match_start
    while boundary > 0 and (text[boundary - 1] not in ";{}"
                            or _in_span(intervals, boundary - 1)):
        boundary -= 1
    count = 0
    for position in range(match_start - 1, boundary - 1, -1):
        if _in_span(intervals, position):
            continue
        ch = text[position]
        if ch == ')':
            count += 1
        elif ch == '(':
            count -= 1
            if count < 0:
                return True
    return False


def _owner_argument(text, match):
    """The first argument of the owner construction whose opening paren or
    brace the match ends with: a balanced scan to the matching closer, cut
    at the first top-level comma (the path is the first argument). A
    quoted span, string or character, is argument text, not structure:
    its commas and parens (`"sub,dir/unit-a.log"`) do not cut and do not
    shift the balance, and the `"` inside a character literal
    (`pick('"')`) does not open a string span (backslash escapes
    honored). An argument containing a template comma is quoted up to
    that comma - chosen over `<`/`>` depth tracking, which a comparison
    inside an expression argument would unbalance and misdiagnose the
    cut. None when the construction never closes."""
    depth, i, start = 1, match.end(), match.end()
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
    else:  # the loop ran out of text: the construction is never closed
        return None
    return text[start:i].strip()


def _cannot_verify(form):
    """The one message for an unaccepted argument, at every context: a
    declaration and an expression alike are constructions the lint
    cannot verify."""
    return ("a construction spelling the lint cannot verify: {} - only a plain "
            "string literal or a char-array/pointer constant of the source is "
            "accepted (tests/AGENTS.md, \"Per-operation logging goes to a file\")".format(form))


def _owner_path_literal(argument, constants):
    """The path literal behind an owner's first argument, or (None,
    message) naming why it is not one. Only a run of adjacent string
    literals and a char constant of the source - qualified or not - are
    accepted; everything else is flagged, nothing is skipped: one
    cannot-verify wording for any rejected shape, an identifier that
    names no char constant of the source as a resolution finding.
    Accepting the first quoted fragment anywhere would let `dir +
    "unit-a.log"` pass with its directory prefix dropped, and a factory
    declaration hides the path from the construction site - flagged for
    exactly that."""
    if argument is None:
        return None, _cannot_verify("a construction whose argument list does not close")
    adjacent = re.fullmatch(r'((?:"[^"]*"\s*)+)', argument)
    if adjacent:
        return "".join(re.findall(r'"([^"]*)"', adjacent.group(1))), None
    if re.fullmatch(r'(?:::)?\w+(?:::\w+)*', argument):
        # the definitions are keyed by their terminal segment; a
        # qualified argument resolves the same way, a bare one as it is
        # written
        name = argument.rsplit("::", 1)[-1] if "::" in argument else argument
        values = constants.get(name)
        if values is None:
            return None, "an identifier `{}` that names no char constant of the source".format(argument)
        if len(values) > 1:
            return None, ("the path constant `{}` is defined {} times in the source - a path "
                          "constant name must be unambiguous within its source file "
                          "(tests/AGENTS.md, \"Per-operation logging goes to a file\")".format(name, len(values)))
        return values[0], None
    if argument == "":
        form = "no argument"
    elif '"' in argument and "+" in argument:
        form = "a concatenation `{}`".format(argument)
    elif ".c_str()" in argument:
        form = "a c_str() call"
    elif "std::string" in argument:
        form = "a std::string temporary"
    elif "(" in argument or "::" in argument:
        form = "a call expression `{}`".format(argument)
    else:
        form = "an expression `{}`".format(argument)
    return None, _cannot_verify(form)


def check_log_file_naming(root=None, index=None):
    """Every per-operation record file is named after its unit: the first
    constructor argument of unit_log_file / unit_engine_logger must resolve
    to a path whose basename is exactly the ctest unit name plus the
    `.log` suffix, with no directory part (tests/AGENTS.md, "a file per
    unit named after the unit"; the suffix is what the CI artifact
    collection gathers, tests/**/*.log). Only a plain literal (adjacent
    literals joined) and an unambiguous char-array/pointer constant of
    the source are accepted as the argument - anything else is reported
    with its wording instead of being guessed. Sources whose unit name is
    not resolvable from the registrations are
    violations, not skips - a silent skip would hide exactly the floods
    this rule exists for (the
    [issue 890](https://github.com/Mithril-mine/libmdbx-devel/issues/890)
    class). The failure-path selftest is exempt by its exact basename: its
    paths are intentionally wrong.

    Returns (problems, owners_checked, sources_checked): an owner is
    counted once its argument resolves, a source once its unit does."""
    problems = []
    owners_checked = 0
    sources_checked = 0
    unresolved_sources = 0
    root = root or ROOT
    if index is None:
        index = registration_index(root)
    units_by_source, sources_by_binary, unit_by_suite, _ = index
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
            suites = sorted({m.group(1) for m in TEST_SUITE_RE.finditer(text)})
            unit = units_by_source.get(path)
            if unit is None:
                resolved = []
                for (binary, suite), unit_name in sorted(unit_by_suite.items()):
                    if suite not in suites:
                        continue
                    sources = [os.path.normpath(os.path.join(base, rel))
                               for base, rel in sources_by_binary.get(binary, [])]
                    if path in sources:
                        resolved.append(unit_name)
                unit = resolved[0] if len(resolved) == 1 else None
            if unit is None:
                unresolved_sources += 1
                problems.append("{}: a per-operation record owner whose unit name cannot be "
                                "resolved from the registrations (tests/AGENTS.md, "
                                "the naming lint)".format(path))
                continue
            sources_checked += 1
            # name -> every value defined in the source: a repeated name is
            # ambiguous, and ambiguity is reported, never silently picked.
            # A qualified definition is keyed by its terminal segment,
            # matching the use-site resolution. A capture is indexed only
            # when it starts outside a quoted span and outside a paren
            # context: the spans come from one forward pass (the same
            # raw-string approximation as strip_cpp_comments - a raw
            # literal's first quote closes it early, so a phantom
            # definition inside a raw literal starts inside a span and is
            # not indexed, and an odd number of inner quotes makes the
            # last span run to the end of the file), the paren context
            # from a statement-local back-scan. The documented limits: a
            # comma-separated line
            # indexes only its first declarator - the later declarators
            # are invisible to the ambiguity check, two same-name
            # definitions on one line count as one; a constant inside a
            # disabled preprocessor region or a macro body is indexed as
            # live - two textual definitions of one name stay an
            # ambiguity.
            spans = _quoted_span_intervals(text)
            constants = {}
            for m in CONSTANT_DEF_RE.finditer(text):
                if _in_span(spans, m.start()):
                    continue
                if _inside_paren_context(text, spans, m.start()):
                    continue
                name = m.group(1).rsplit("::", 1)[-1]
                constants.setdefault(name, []).append(
                    "".join(re.findall(r'"([^"]*)"', m.group(2))))
            for m in owners:
                argument = _owner_argument(text, m)
                literal, message = _owner_path_literal(argument, constants)
                if message is not None:
                    # An argument failure is a finding of its own, reported
                    # here and never by the unresolved-sources summary: the
                    # unit of this source is known, only the spelling is not.
                    problems.append("{}: {}".format(path, message))
                    continue
                owners_checked += 1
                if not literal.endswith(".log"):
                    problems.append("{}: the record file `{}` must carry the `.log` suffix - "
                                    "the CI artifact collection gathers tests/**/*.log "
                                    "(tests/AGENTS.md, \"Per-operation logging goes to a file\")".format(path, literal))
                elif "/" in literal[:-4]:
                    problems.append("{}: the record file `{}` carries a directory part - the "
                                    "records live in the ctest working directory "
                                    "(tests/AGENTS.md, \"Per-operation logging goes to a file\")".format(path, literal))
                elif literal[:-4] != unit:
                    problems.append("{}: the record file `{}` is not named after the unit `{}` "
                                    "(tests/AGENTS.md, \"Per-operation logging goes to a file\", the naming lint)".format(path, literal, unit))
    if unresolved_sources:
        problems.append("check-testing-api: {} record-owner source(s) were skipped without "
                        "a resolved unit name - the lint must not check only part of "
                        "the corpus (tests/AGENTS.md, \"Per-operation logging goes to a file\")".format(unresolved_sources))
    return problems, owners_checked, sources_checked


def main(argv):
    global ROOT
    if len(argv) > 1:
        ROOT = argv[1]
    mirrors, problems = check_mirror_pins()
    types, type_problems = check_type_pins()
    problems += type_problems
    problems += check_sanctioned_includes()
    index = registration_index()
    problems += index[3]
    problems += check_merged_suites(index)
    naming_problems, naming_owners, naming_sources = check_log_file_naming(index=index)
    problems += naming_problems
    if problems:
        print("testing-API regulation violations "
              "(tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`, "
              "issue https://github.com/Mithril-mine/libmdbx-devel/issues/519):")
        for item in problems:
            print("  - " + item)
        print("mirrors found in tests/api.h: " + (", ".join(mirrors) if mirrors else "(none)"))
        print("types found in tests/api.h: " + (", ".join(types) if types else "(none)"))
        return 1
    print("testing-API regulation: clean ({} mirror(s) and {} type(s) pinned, "
          "the src/-includes within the sanctioned list, "
          "{} record-naming owner(s) in {} source(s) checked)".format(
              len(mirrors), len(types), naming_owners, naming_sources))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
