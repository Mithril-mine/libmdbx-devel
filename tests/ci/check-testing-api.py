#!/usr/bin/env python3
"""The testing-API regulation lint (tests/AGENTS.md,
`@anchor:tests-agents-md-testing-api`,
issue https://github.com/Mithril-mine/libmdbx-devel/issues/519).

Checks six invariants of the staged "no direct inclusion" campaign:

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
(d) the MDBX_TST_UNIT_NAME export is load-bearing: the add_gtest() and
    add_gtest_unit() bodies of cmake/testing.cmake must each carry the
    APPEND literal of the export, and no caller in tests/**/CMakeLists.txt
    may set the ENVIRONMENT property without the APPEND keyword - a
    replacement silently drops the whole registration chain
    (check_unit_name_export()); the bodies included - a whole-property
    ENVIRONMENT set inside either registering function is a violation.
    The record names themselves are not linted: an explicit path is a compile error outside the failure-path
    selftest's translation unit (the token-type constructor,
    tests/support/log-file.h++), the compiler enforces it;
(e) the guideline heading the unit-name export check cites stands verbatim
    as a heading line of tests/AGENTS.md - the citation follows the
    document, a renamed or reworded section reddens the lint
    (check_cited_guideline_heading());
(f) `tests/api.c` allocates through the osal allocators
    (`osal_malloc`/`osal_calloc`/`osal_realloc`/`osal_free`), never the raw
    CRT allocators - the Release CRT-free Windows links resolve no CRT
    allocators in the library TU the file is compiled into
    (check_api_allocators(), tests/AGENTS.md, issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/924).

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

# C comments and string/char literals are not code: an allocator name
# inside them is no reference (tests/api.c is C - no raw strings; a
# backslash-newline splice is not unwound - the file carries none).
_C_NONCODE_RE = re.compile(r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S)

# The raw CRT allocator names as whole words in the code: a call, an
# address-of or a macro reference all pull the CRT symbol into the library TU.
_RAW_ALLOCATOR_RE = re.compile(r"\b(malloc|calloc|realloc|strdup|free)\b")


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


def _code_only(text):
    """`text` with every comment and string/char literal blanked out - the
    newlines are kept, so a match is still reported at its own line."""
    return _C_NONCODE_RE.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def check_api_allocators(root=None):
    """No raw CRT allocators in tests/api.c: the osal wrappers only.

    The file is compiled into the library TU, and the Release CRT-free
    Windows links (/NODEFAULTLIB) resolve no CRT allocators
    (tests/AGENTS.md, issue https://github.com/Mithril-mine/libmdbx-devel/issues/924).
    Under MDBX_PROBES the osal_* wrappers route through the probe-bus, so
    the testing API's allocations stay probe-controllable on every leg.
    The scan runs over the code only - comments and string/char literals
    are not code - and flags every whole-word reference to a raw allocator
    name: a call, an address-of, a macro line."""
    with open(os.path.join(root or ROOT, "tests", "api.c"), encoding="utf-8") as f:
        text = f.read()
    problems = []
    for m in _RAW_ALLOCATOR_RE.finditer(_code_only(text)):
        problems.append("tests/api.c:{}: the raw CRT {} - use the osal wrappers "
                        "(osal_malloc/osal_calloc/osal_realloc/osal_strdup/osal_free); the "
                        "CRT-free links resolve no CRT allocators in the library "
                        "TU (issue https://github.com/Mithril-mine/libmdbx-devel/issues/924)"
                        .format(text.count("\n", 0, m.start()) + 1, m.group(1)))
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
    add_gtest_unit() entries keyed by (binary, suite). The record name
    comes from the MDBX_TST_UNIT_NAME export at run time (the export is
    check_unit_name_export()'s invariant), so this index serves the SUITE
    agreement alone, and a malformed registration is reported once, here."""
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


def _sets_environment_without_append(call):
    """True when a cmake call body sets the ENVIRONMENT property with no
    APPEND keyword before it. The tokenization is a plain split() on
    whitespace - no quoted-span awareness: the approximation's known
    false accepts are an APPEND inside an earlier quoted value (it masks a
    replacement), a lowercase `environment`/`append` spelling (CMake
    keywords are case-insensitive, this check is not), the property name
    passed through a variable, and a bare unquoted value APPEND earlier in
    the call; the property token is matched whole (`ENVIRONMENT_MODIFICATION`
    is a different token, the quoted `"ENVIRONMENT"` spelling is accepted as
    the same property) and the APPEND keyword must stand as a bare token
    before the ENVIRONMENT token."""
    tokens = call.split()
    environment_at = next((i for i, token in enumerate(tokens)
                           if token in ("ENVIRONMENT", '"ENVIRONMENT"')), None)
    if environment_at is None:
        return False
    return "APPEND" not in tokens[:environment_at]


# The guideline heading the unit-name export check cites: one constant - the
# citation of check_unit_name_export() and the guard below both read it, so a
# rename of the section reddens the lint instead of drifting the citation
# away from the words the document carries.
_GUIDELINE_HEADING = ('Per-operation logging goes to a file, never to the '
                      'captured stdout — MANDATORY')


def check_unit_name_export(root=None):
    """The MDBX_TST_UNIT_NAME export is load-bearing: the record owners
    derive the record name from it (tests/AGENTS.md, "Per-operation logging
    goes to a file, never to the captured stdout — MANDATORY"), so a dropped
    APPEND silently reverts every unit to the executable-name fallback.
    Three invariants:
    (i) the add_gtest() and add_gtest_unit() bodies of cmake/testing.cmake
    each carry the export literal (a normalized-whitespace textual
    assertion over the comment-stripped file - a commented-out append is
    a dropped one);
    (ii) a caller in tests/**/CMakeLists.txt that sets the ENVIRONMENT
    property without the APPEND keyword would silently drop the whole
    registration chain (the ASAN options, the DLL's PATH, the timeout
    scale, this name) - the tests/ut/issues/CMakeLists.txt conversions are
    the precedent; the tokenization is the plain split() of
    _sets_environment_without_append() - no quoted-span awareness, so an
    APPEND inside an earlier quoted value (a LABELS value included) is a
    false accept that masks a replacement - and the property token is
    matched whole-word (so ENVIRONMENT_MODIFICATION is not a hit), the
    APPEND keyword standing as a token BEFORE the ENVIRONMENT token - a
    value merely containing the word APPEND masks no replacement. Half (i)
    is a presence check: an APPEND inside an
    if(FALSE) branch or after a return() passes it, and only the
    add_gtest_unit entries carry the runtime canary (the selftest's CI
    leg) - a literal dropped from add_gtest() alone is caught by the
    textual assertion, its dead-letter placement is not;
    (iii) a whole-property ENVIRONMENT set inside either registering body
    is a violation - the APPEND-only contract applies inside the
    registering functions too."""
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
        # the APPEND-only contract holds inside the registering functions
        # too: a whole-property ENVIRONMENT set in either body would drop
        # the entries appended before it (the DLL PATH APPEND is the
        # appended spelling the contract admits)
        for call in _cmake_call_bodies(body, "set_tests_properties"):
            if _sets_environment_without_append(call):
                problems.append("cmake/testing.cmake: function({}) sets ENVIRONMENT without APPEND "
                                "(set_tests_properties) - a replacement drops the registration "
                                "chain (the ASAN options, the DLL's PATH, the timeout scale, "
                                "MDBX_TST_UNIT_NAME)".format(function))
        for call in _cmake_call_bodies(body, "set_property"):
            tokens = call.split()
            if tokens and tokens[0] == "TEST" and _sets_environment_without_append(call):
                problems.append("cmake/testing.cmake: function({}) sets ENVIRONMENT without APPEND "
                                "(set_property(TEST ...)) - a replacement drops the registration "
                                "chain (the ASAN options, the DLL's PATH, the timeout scale, "
                                "MDBX_TST_UNIT_NAME)".format(function))
    for dirpath, _, names in os.walk(os.path.join(root, "tests")):
        if "CMakeLists.txt" not in names:
            continue
        path = os.path.normpath(os.path.join(dirpath, "CMakeLists.txt"))
        shown = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r'#[^\n]*', '', text)
        cite = '(tests/AGENTS.md, "{}")'.format(_GUIDELINE_HEADING)
        for call in _cmake_call_bodies(text, "set_tests_properties"):
            if _sets_environment_without_append(call):
                problems.append("{}: set_tests_properties() sets ENVIRONMENT without APPEND - "
                                "a replacement drops the registration chain (the ASAN options, "
                                "the DLL's PATH, the timeout scale, MDBX_TST_UNIT_NAME) {}"
                                .format(shown, cite))
        for call in _cmake_call_bodies(text, "set_property"):
            tokens = call.split()
            if tokens and tokens[0] == "TEST" and _sets_environment_without_append(call):
                problems.append("{}: set_property(TEST ...) sets ENVIRONMENT without APPEND - "
                                "a replacement drops the registration chain (the ASAN options, "
                                "the DLL's PATH, the timeout scale, MDBX_TST_UNIT_NAME) {}"
                                .format(shown, cite))
    return problems


def _document_headings(document):
    """The ATX heading texts of a markdown document: `#`-lines at the column
    0 outside the fenced code blocks (``` or ~~~; the closing fence is the
    same character and no shorter than the opening one), a whitespace-
    preceded closing-hash run stripped. A `#`-line inside a fence is code,
    not a heading - a future occurrence of a cited heading there must not
    mask the rename of the real section. The single-line `<!-- ... -->`
    comments this document uses start with `<!--`, never with `#`, and need
    no handling of their own."""
    headings, fence = set(), None
    for line in document.splitlines():
        opening = re.match(r'^(`{3,}|~{3,})', line)
        if opening:
            marker = opening.group(1)
            if fence is None:
                fence = marker
            elif marker[0] == fence[0] and len(marker) >= len(fence):
                fence = None
        elif fence is None:
            m = re.match(r'^#+\s+(.+?)\s*$', line)
            if m:
                headings.add(re.sub(r'\s+#+\s*$', '', m.group(1)))
    return headings


def check_cited_guideline_heading(root=None):
    """The guard of the citation itself: the heading check_unit_name_export()
    cites (_GUIDELINE_HEADING) must stand verbatim as a heading line of
    tests/AGENTS.md - a renamed or reworded section would otherwise leave
    the citation pointing at words the document does not carry, silently."""
    root = root or ROOT
    with open(os.path.join(root, "tests", "AGENTS.md"), encoding="utf-8") as f:
        document = f.read()
    if _GUIDELINE_HEADING not in _document_headings(document):
        return ['the cited guideline heading is not found verbatim in tests/AGENTS.md: "{}"'
                .format(_GUIDELINE_HEADING)]
    return []


def main(argv):
    global ROOT
    if len(argv) > 1:
        ROOT = argv[1]
    mirrors, problems = check_mirror_pins()
    types, type_problems = check_type_pins()
    problems += type_problems
    problems += check_sanctioned_includes()
    problems += check_api_allocators()
    index = registration_index()
    problems += index[2]
    problems += check_merged_suites(index)
    problems += check_unit_name_export()
    problems += check_cited_guideline_heading()
    if problems:
        print("testing-API regulation violations "
              "(tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`, issue https://github.com/Mithril-mine/libmdbx-devel/issues/519):")
        for item in problems:
            print("  - " + item)
        print("mirrors found in tests/api.h: " + (", ".join(mirrors) if mirrors else "(none)"))
        print("types found in tests/api.h: " + (", ".join(types) if types else "(none)"))
        return 1
    print("testing-API regulation: clean ({} mirror(s) and {} type(s) pinned, "
          "the src/-includes within the sanctioned list, the api.c allocators "
          "through the osal wrappers, "
          "the MDBX_TST_UNIT_NAME export and its APPEND-only chain checked)".format(
              len(mirrors), len(types)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
