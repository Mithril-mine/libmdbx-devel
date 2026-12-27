#!/usr/bin/env python3
"""The testing-API regulation lint (tests/AGENTS.md,
`@anchor:tests-agents-md-testing-api`,
issue https://github.com/Mithril-mine/libmdbx-devel/issues/519).

Checks nine invariants of the staged "no direct inclusion" campaign and the
durability-default sweep:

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
    https://github.com/Mithril-mine/libmdbx-devel/issues/924);
(g) a registered unit's single source file stem carries the unit's name
    (check_unit_source_stems(); the issues-corpus rename of pull request
    https://github.com/Mithril-mine/libmdbx-devel/pull/1035 established the
    invariant corpus-wide, and its review counted nine dead citations to the
    old file names a stem-vs-unit check would have caught). The two 1:1
    shapes are checked - a standalone add_ut()/add_gtest() whose explicit
    SOURCE list carries exactly one path, and an add_gtest_unit() whose
    SUITE is defined by exactly one source of its merged binary - compared
    with the `-`/`_` normalization the suite derivation itself applies. The
    non-1:1 shapes are skipped: a multi-source add_ut() cluster (one ctest
    unit over several sources) and a suite defined by zero or several merged
    sources (the orphan/duplication domain of check_merged_suites()); the
    plain-C special-builds units (raw add_executable()/add_test() calls of
    the standalone projects under tests/special-builds/) stay outside the
    registration index this checker reads. The legitimate mismatches are
    enumerated in _STEM_EXCEPTIONS, pairwise with their reasons - a renamed
    or re-registered source stops matching its exception and reddens the
    lint, never silently carries the old admission.
(h) the durability default of an environment opened by a gtest unit is a
    choice, not an accident (check_operate_durability(), issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/817): a silent
    operate_parameters() construction keeps both APIs' robust_synchronous
    default (MDBX_SYNC_DURABLE = 0) - one durable commit is a
    FlushFileBuffers on the Windows runners (312-389 ms on win-msvc
    against 0-1 ms on Linux, tests/AGENTS.md, "Cross-platform
    correctness") - while the suite's durability strategy
    (docs/engineering/test-durability-strategy.md) names safe-nosync as
    the default for the regular units and the durable mode a deliberate
    choice of the crash-recovery units. Every writable
    operate_parameters() construction under tests/ut therefore names its
    durability explicitly - a durability setter, a `durability::`
    constructor argument or a construction factory - or is read-only,
    where durability does not apply; a file is exempt only by its exact
    path in _DURABILITY_EXEMPT_DETAILS, pairwise with its reason - the
    files whose contract pins the durable default or the sync behavior
    itself: the sweep is complete and its transitional per-lane admissions
    are gone (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817);
(i) the `env_files_guard` is the first guard-relevant statement of every
    gtest body that declares one - the bodies found by their
    `TEST(`/`TEST_F(`/`TEST_P(` registration lines, leading whitespace
    allowed; the typed and custom gtest forms (`TYPED_TEST` and friends)
    do not occur under tests/ut today, and a registration form the corpus
    grows extends this scan with it - the file-guard-first rule of
    tests/AGENTS.md, "Test hygiene & cleanup"
    (`@anchor:tests-agents-md-hygiene`), issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/1188
    (check_env_guard_first()). A file-NAME declaration may precede the guard
    (the named-string form): the names are derived by plain, mdbx-free code
    before the guard - no mdbx reference, no skip, no assert, no other
    statement kind - and one guard names them all (every name declared in
    the segment reappears in its own derivation or in the guard's
    constructor arguments). The bodies of a whole file are exempt only by
    the file's exact path in _GUARD_ORDER_EXEMPT_DETAILS, pairwise with the
    reason the document states - the sanctioned structural exceptions,
    one-to-one with the document.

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


def _registration_layouts(root):
    """The (cmake-path, source-base, shown-path) triples of the registration
    sites: the main CMakeLists and the issues subdirectory (its sources
    resolve relative to that directory). Every registration consumer reads
    the same layouts - a new registration site extends this one list."""
    return [(os.path.join(root, "tests", "CMakeLists.txt"), os.path.join(root, "tests"),
             "tests/CMakeLists.txt"),
            (os.path.join(root, "tests", "ut", "issues", "CMakeLists.txt"),
             os.path.join(root, "tests", "ut", "issues"), "tests/ut/issues/CMakeLists.txt")]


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
    layouts = _registration_layouts(root)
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


# The legitimate stem-vs-unit mismatches, pairwise with their reasons: the
# key is (unit, source) with both sides normalized the way the comparison
# normalizes them (`-` -> `_`, the suite derivation's mapping) and the source
# spelled as it is registered, relative to its layout's base - a renamed or
# re-registered source stops matching its key and reddens the lint, so an
# admission never outlives the registration it was written for.
_STEM_EXCEPTION_DETAILS_PREFIX = ("the ut/details source carries the thematic details_ "
                                  "prefix; the unit name drops it (the placement lives in "
                                  "the directory and the ut.details label)")
_STEM_EXCEPTION_PROBES_SUFFIX = ("the probes-gated leg of the cut-txn-error unit runs "
                                 "the -probes-suffixed source of its t_cursor-probes "
                                 "binary; the unit name keeps the base unit's slug")
_STEM_EXCEPTIONS = {
    ("rkl", "ut/details/details_rkl.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("gc_store_retired", "ut/details/details_gc_store_retired.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("pnl", "ut/details/details_pnl.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("troika_fsm", "ut/details/details_troika_fsm.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("gc_dense_solve", "ut/details/details_gc_dense_solve.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("scan4seq", "ut/details/details_scan4seq.c++"): _STEM_EXCEPTION_DETAILS_PREFIX,
    ("cut_txn_error", "ut/cursor/cut_txn_error_probes.c++"): _STEM_EXCEPTION_PROBES_SUFFIX,
}


def check_unit_source_stems(index=None, root=None):
    """A registered unit's single source file stem equals the unit's name
    (tests/AGENTS.md, "Naming and structure": the source file carries its
    unit's name; pull request
    https://github.com/Mithril-mine/libmdbx-devel/pull/1035 established it
    corpus-wide and its review counted nine dead citations to the old file
    names this check would have caught).

    The two 1:1 shapes are compared, both normalized `-` -> `_` before the
    comparison (the add_gtest_unit() suite derivation applies the same
    mapping, and the ut/details corpus spells its file stems underscored):
    a standalone add_ut()/add_gtest() whose explicit SOURCE list carries
    exactly one path (no SOURCE means the ${name}.c++/${name}.cpp default
    of add_gtest() - the invariant by construction), and an add_gtest_unit()
    whose SUITE is defined by exactly one source of its merged binary. The
    non-1:1 shapes are skipped: a multi-source add_ut() cluster (one ctest
    unit over several sources - a stem cannot equal the unit's name there)
    and a suite defined by zero or several merged sources (the orphan and
    duplication domain of check_merged_suites()). The plain-C special-builds
    units (raw add_executable()/add_test() calls of the standalone projects
    under tests/special-builds/) are outside the registration index this
    checker reads. A legitimate mismatch is admitted only by its exact
    (unit, source) pair in _STEM_EXCEPTIONS, each with its reason."""
    root = root or ROOT
    if index is None:
        index = registration_index(root)
    sources_by_binary, unit_by_suite, _ = index
    problems = []

    def stem_problem(unit, source):
        key = (unit.replace("-", "_"), source.replace("-", "_"))
        if key in _STEM_EXCEPTIONS:
            return []
        stem = os.path.splitext(os.path.basename(source))[0]
        if stem.replace("-", "_") == unit.replace("-", "_"):
            return []
        return ["the unit {}: its single source {} carries the stem {} - the "
                "source file must carry the unit's name (tests/AGENTS.md, "
                "\"Naming and structure\"; pull request "
                "https://github.com/Mithril-mine/libmdbx-devel/pull/1035)"
                .format(unit, source, stem)]

    # the merged-binary leg: the unit's suite must have exactly one defining
    # source to compare (the zero/several cases belong to check_merged_suites())
    suites_of = {}
    for binary, sources in sources_by_binary.items():
        for base, rel in sources:
            with open(os.path.join(base, rel), encoding="utf-8", errors="replace") as f:
                suites_of[(binary, rel)] = {m.group(1) for m in TEST_SUITE_RE.finditer(f.read())}
    for (binary, suite), unit in sorted(unit_by_suite.items()):
        files = [rel for (b, rel), suites in suites_of.items() if b == binary and suite in suites]
        if len(files) == 1:
            problems += stem_problem(unit, files[0])

    # the standalone leg: the explicit one-path SOURCE lists of add_ut()/
    # add_gtest(); the keyword ends a list, exactly as the registrations
    # spell their LABELS/LIBRARY tails
    for cmake_path, base, shown in _registration_layouts(root):
        with open(cmake_path, encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r'#[^\n]*', '', text)
        for function in ("add_ut", "add_gtest"):
            for body in _cmake_call_bodies(text, function):
                tokens = body.split()
                if not tokens or "SOURCE" not in tokens:
                    continue
                sources = list(_source_tokens(tokens, tokens.index("SOURCE") + 1))
                if len(sources) == 1:
                    problems += stem_problem(tokens[0], sources[0])
    return problems


# ---------------------------------------------------------------------------
# (h) The durability-default sweep (issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/817): a writable
# operate_parameters() construction under tests/ut must name its durability.
# Both APIs default a silent construction to the robust_synchronous
# (MDBX_SYNC_DURABLE = 0) durability, and one durable commit is a
# FlushFileBuffers on the Windows runners (312-389 ms on win-msvc against
# 0-1 ms on Linux, tests/AGENTS.md, "Cross-platform correctness"), while the
# suite's durability strategy (docs/engineering/test-durability-strategy.md)
# names safe-nosync as the default for the regular units and the durable mode
# a deliberate choice of the crash-recovery units.
#
# The scan is textual over the code only (comments and string/char literals
# blanked, _code_only(); `#if 0` regions skipped - every other conditional is
# treated as taken, so the approximation only ever widens the check). The
# statement window is the construction's own statement (from the construction
# to the next `;` - the constructor arguments are values, so the window
# carries no statement of its own), and a construction counts as named when
# the window carries a durability setter (.lazy_weak_tail()/
# .robust_synchronous()/.half_synchronous_weak_last()/.whole_fragile()/
# .set_durability()), a `durability::` constructor argument, a construction
# factory in either spelling - the dot-chained .safe_write()/.lazy_write()/
# .fragile_write() or the static operate_parameters::name() - or is a
# read-only construction (.readonly(), mode::readonly, .read_only()), where
# durability does not apply.
#
# The construction shapes seen: the constructor call (`operate_parameters(`,
# with or without arguments), the typed declaration with a direct
# initializer, the default-constructed declaration (`operate_parameters
# name;` - the declaration's own `;` ends the window, so a bare declaration
# reddens: a setter assigned or chained outside the window is not the
# construction naming its durability) and the static factory
# (`operate_parameters::name()`). The known default-constructed declarations
# under tests/ut are all pinned today: the parameters unit's own locals and
# the roundtrip_make_flags() leg of options-flags-roundtrip-gh0318.c++ (a
# make_flags() conversion input, not an open - no durability applies). The
# formerly pinned default-constructed opens (the issues corpus' six and the
# durability lane's io-budget.c++ with its per-leg make_operate()) are
# rewritten into the named form: the durability token sits in the
# construction window, the follow-up assignments name the other fields only.
# A future bare declaration outside a pin reddens.
#
# Known false positive of the construction shape: a function whose RETURN
# TYPE is operate_parameters (`operate_parameters fn(`) matches too, and its
# window swallows the signature plus the first body statement - a function
# like that must name the durability as its first statement (the io-budget
# make_operate() shape) to stay green.
#
# A file is exempt only by its exact path in _DURABILITY_EXEMPT_DETAILS,
# pairwise with its reason (the _STEM_EXCEPTIONS pattern: an admission never
# outlives the file state it was written for - a swept file stops needing its
# pin and the entry is removed by the sweep that obsoleted it): the files
# whose contract pins the durable default or the sync behavior itself. The
# durability-default sweep is complete, its transitional per-lane admissions
# are gone. The list is sorted.
_DURABILITY_SETTER_RE = re.compile(
    r"\.(?:lazy_weak_tail|robust_synchronous|half_synchronous_weak_last|whole_fragile|set_durability)\s*\("
    r"|\bdurability\s*::"
    r"|[:.](?:safe_write|lazy_write|fragile_write)\s*\(")
_DURABILITY_READONLY_RE = re.compile(r"\.readonly\s*\(|\bmode\s*::\s*readonly\b|\bread_only\s*\(")
# The construction shapes: the constructor call, the typed declaration with a
# direct initializer, the default-constructed declaration and the static
# factory - see the comment block above.
_OPERATE_CONSTRUCTION_RE = re.compile(
    r"\boperate_parameters(?:"
    r"\s*\("
    r"|\s+[A-Za-z_]\w*\s*\("
    r"|\s+[A-Za-z_]\w*\s*;"
    r"|::(?:safe_write|lazy_write|fragile_write|read_only)\s*\()")

_DURABILITY_EXEMPT_DETAILS = {
    "ut/api/env-maintenance.c++":
        "the unit's contract is the forced flush: sync_to_disk()/poll_sync_to_disk() assert the flush behavior the durability mode governs (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/api/parameters.c++":
        "the unit's contract is the operate_parameters machinery itself, its defaults included - the durable default is pinned here, not chosen silently (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/durability/crash-storm.c++":
        "the crash-storm's subject is the durability contract itself: the SIGKILLed committing children's exact committed prefixes must survive and recover, the durable mode is the subject (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/durability/dead-owner.c++":
        "the dead-writer recovery matrix's subject is the durability semantics themselves: a writer dies holding the write lock and the survivors recover or strand by the documented modes, the durable mode is the subject (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/env/lck-livepid.c++":
        "the durable default is load-bearing: the second-process leg opens the same database through the plain C API while the parent's environment stays open, and the engine refuses a rigorous durability mismatch between concurrent openers (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/gc/defrag-steady.c++":
        "the durable fill environment is load-bearing: the test asserts the steady checkpoint the durable creation left behind, and the second scenario's premise is the durable environment itself (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/issues/api-contract-gh0319.c++":
        "the unit's contract is the multi-process coherence of the open mode flags: 512 forked children open the database with plain C flags, and the engine refuses a rigorous durability mismatch among the processes of one database - a lazy parent's open answers MDBX_INCOMPATIBLE (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/issues/deferred-shrink-converge-gh0173.c++":
        "the robust durability is load-bearing: the gap-must-survive-a-close/reopen leg pins that close/reopen alone does not reconcile the deferral, and that premise belongs to the robust close (the open_env() comment; issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/issues/meta-undo-fault-injection-gh0882.c++":
        "the open_env(path, weak) helper deliberately toggles the two legs of the fsync fault injection: the durable construction is the other leg, whose commits skip the weak mode's meta-sync tail the fault site sits after (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/issues/ntflush-granularity-gh0847.c++":
        "the unit pins the flush-leg counters of the deliberate durable and NOMETASYNC choreography: the durable write-through legs are the subject the counters are asserted against (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/issues/options-flags-roundtrip-gh0318.c++":
        "the roundtrip_make_flags leg constructs operate_parameters as the make_flags() conversion's input - no environment is opened and no durability applies (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
    "ut/txn/crash_safety.c++":
        "the crash-recovery contract: the killed-writer legs assert the committed state survives the abnormal death and the recovery discards the uncommitted, the durable mode is the subject (issue https://github.com/Mithril-mine/libmdbx-devel/issues/817)",
}

def _active_lines(code):
    """The line numbers outside every `#if 0` region of the code, plus the
    per-arm decisions of the open conditionals: (active, decisions), where
    `decisions[number - 1]` is the (node, arm) tuple of every conditional
    open at the line. The common preprocessor cut only: only the `#if` arm
    of an `#if 0` node is inactive, every other conditional is treated as
    taken (an `#ifdef`/`#ifndef`/`#if defined()` arm's constructions stay
    checked - the approximation only ever widens the check), and a
    construction hidden inside a `#define` body is not seen (none exists
    under tests/ut). The nodes number the `#if` occurrences; `#elif` and
    `#else` open the next arm of the current node (per-arm decisions - the
    arms of one conditional never compile together, so a line of another
    arm never matches the decisions of the guard's own arm), `#endif`
    closes it - the guard's own arm no longer holds the node, so the closed
    block's lines are held against everything that follows: a block standing
    between a body's start and its guard precedes the guard in every
    configuration where the block compiles at all (the guard-order check of
    the (i) item relies on exactly that). The state is recorded after the
    directive line itself; a directive line carries the state it leaves
    behind."""
    active, decisions, stack = set(), [], []
    node = 0
    for number, line in enumerate(code.splitlines(), 1):
        stripped = line.lstrip()
        if stripped.startswith("#"):
            directive = re.match(r"#\s*(\w+)\s*(.*)", stripped)
            if directive:
                word, rest = directive.group(1), directive.group(2).strip()
                if word in ("if", "ifdef", "ifndef"):
                    stack.append([node, 0, re.match(r"0\b|false\b", rest) is not None])
                    node += 1
                elif word in ("elif", "else") and stack:
                    stack[-1][1] += 1
                elif word == "endif" and stack:
                    stack.pop()
        elif all(not (if0 and arm == 0) for _, arm, if0 in stack):
            active.add(number)
        decisions.append(tuple((nid, arm) for nid, arm, _ in stack))
    return active, decisions


def check_operate_durability(root=None):
    """Every writable operate_parameters() construction under tests/ut names
    its durability explicitly - the rule and its reasons are stated at the
    _DURABILITY_EXEMPT_DETAILS block above (issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/817)."""
    root = root or ROOT
    problems = []
    ut_root = os.path.normpath(os.path.join(root, "tests", "ut"))
    tests_root = os.path.normpath(os.path.join(root, "tests"))
    for dirpath, _, names in os.walk(ut_root):
        for name in sorted(names):
            if not name.endswith((".c", ".c++", ".h++", ".h")):
                continue
            path = os.path.normpath(os.path.join(dirpath, name))
            key = os.path.relpath(path, tests_root).replace(os.sep, "/")
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
            code = _code_only(text)
            active = _active_lines(code)[0]
            for m in _OPERATE_CONSTRUCTION_RE.finditer(code):
                line_no = code.count("\n", 0, m.start()) + 1
                if line_no not in active:
                    continue
                statement = code[m.start():code.find(";", m.start())]
                if _DURABILITY_READONLY_RE.search(statement):
                    continue  # a read-only construction: durability does not apply
                if _DURABILITY_SETTER_RE.search(statement):
                    continue
                if key in _DURABILITY_EXEMPT_DETAILS:
                    continue
                problems.append(
                    "{}:{}: the operate_parameters() construction names no durability - name the mode "
                    "it needs (the lazy_weak_tail() of docs/engineering/test-durability-strategy.md, "
                    "or another explicit env::durability), or admit the file in "
                    "_DURABILITY_EXEMPT_DETAILS with its reason (issue "
                    "https://github.com/Mithril-mine/libmdbx-devel/issues/817)".format(key, line_no))
    return problems


# ---------------------------------------------------------------------------
# (i) The file-guard-first rule of tests/AGENTS.md, "Test hygiene & cleanup"
# (`@anchor:tests-agents-md-hygiene`, issue
# https://github.com/Mithril-mine/libmdbx-devel/issues/1188): in every gtest
# body that declares an env_files_guard - the bodies found by their
# `TEST(`/`TEST_F(`/`TEST_P(` registration lines, leading whitespace
# allowed; the typed and custom gtest forms (`TYPED_TEST` and friends) do
# not occur under tests/ut today, and a registration form the corpus grows
# extends this scan with it - the guard must be the body's first
# guard-relevant statement. A file-NAME declaration may precede it (the
# named-string form): the names are derived
# by plain, mdbx-free code before the guard, and one guard names them all -
# the guard's constructor arguments or the segment's own derivation must
# reference every name the segment declares. Everything else follows the
# guard: no mdbx reference, no skip (GTEST_SKIP, the MDBX_TST_* preambles),
# no assert, no failure report, no return, no other statement kind.
#
# The scan is textual over the code only (_code_only(); comments and string
# literals are blanked, so a "mdbx" inside a file-name literal is no
# reference). The `#if 0` regions are skipped; the conditionals are resolved
# per line by the shared conditional walker _active_lines() (the durability
# check's helper, the single tracking of the file), and only the statements
# of the guard's own arm-chain are held against the body - the sibling arm
# of a conditional open at the guard never compiles together with the guard
# (the compile-time `#ifdef _WIN32` skip arm of
# nested-commit-dbfull-gh0875.c++ shapes the guard's arm there). A
# conditional block that closes before the guard is held against it: it
# precedes the guard in every configuration where it compiles at all, so a
# runtime skip inside it belongs after the guard (the canon: a skip costs
# nothing to the guard, and its constructor-side delete clears the leftovers
# of an earlier crashed or timed-out run first).
#
# The check reads only the FIRST env_files_guard of a body. A body whose
# first guard sits inside a scoped block or a loop (a per-leg, per-iteration
# structure) is not guard-first at all - the per-leg shape is sanctioned
# only for the files exempted below. A body that declares no guard is
# outside this check's scope (the fixture-held and no-guard shapes are
# stated by tests/AGENTS.md ("Test hygiene & cleanup", "Hygiene and
# handles"), and the leftover files themselves are
# caught by the hygiene-scan, not by an order rule).
#
# The named-string segment's initializer expressions are constrained by the
# excluded tokens only: any call in them is textually mdbx-free by the same
# token rule, but "plain" derivation helpers (std::to_string, snprintf,
# chrono) are admitted freely - a helper that created a guarded file would
# delete its own product through the guard's constructor, and a file created
# outside the guard's names is the hygiene-scan's leftover, not an order
# violation. The statement shapes are:
#   - `char`/`std::string` declarations (const/static/constexpr-qualified,
#     pointers, arrays), the anonymous `struct {...}` aggregate of the
#     derivation's shape constants (repeated-delete-tail-gh0301.c++), a
#     `constexpr` scalar feeding the derivation (the shapes_count of the
#     same file), `static_assert(...)`, and a brace-free `for`/`if`/`while`
#     whose only calls are snprintf/sizeof (the loop that fills the
#     per-iteration names);
#   - nothing else.
#
# A whole file is exempt only by its exact path in _GUARD_ORDER_EXEMPT_
# DETAILS, pairwise with the reason the document states - the sanctioned
# structural exceptions, one-to-one with the document (tests/AGENTS.md,
# "Test hygiene & cleanup", names the same four files). The list is sorted.
_GUARD_ORDER_EXEMPT_DETAILS = {
    "ut/issues/env-delete-orphan-gh0345.c++":
        "the loop's per-iteration guards: each iteration's premise is the files absent, the "
        "constructor-side delete between the iterations is load-bearing - a body-wide guard "
        "would leave the previous iteration's database in place (tests/AGENTS.md "
        "\"Test hygiene & cleanup\")",
    "ut/issues/overwrite-live-dest-gh0058.c++":
        "the directory scope is declared before the guard so it is destroyed after it: the "
        "files are deleted first, then the emptied directory is removed "
        "(tests/AGENTS.md, \"Test hygiene & cleanup\")",
    "ut/issues/shrink-throttle-scope-gh0217.c++":
        "the child-mode re-run caveat: the spawned child must not construct the guard, it "
        "follows the child-mode check "
        "(tests/AGENTS.md, \"Test hygiene & cleanup\")",
    "ut/issues/tool-runner-win32-failures-gh0970.c++":
        "the per-leg guards in scoped blocks: the constructor-side delete between the legs is "
        "load-bearing, every leg must find the files absent no matter what an earlier leg "
        "spawned (tests/AGENTS.md "
        "\"Test hygiene & cleanup\")",
}

_TEST_BODY_HEAD_RE = re.compile(r"^[ \t]*TEST(?:_[A-Z]+)?\s*\(", re.M)
_GUARD_NAME_RE = re.compile(r"\benv_files_guard\b")
_GUARD_EXCLUDED_RE = re.compile(
    r"\bmdbx|GTEST_SKIP|GTEST_FAIL|ADD_FAILURE|\bASSERT_\w+|\bEXPECT_\w+|\bFAIL\s*\("
    r"|\bSUCCEED\s*\(|\bMDBX_TST_\w+|\breturn\b|\bgoto\b|\bthrow\b")
_GUARD_NAME_DECL_RE = re.compile(
    r"^(?:static\s+)?(?:constexpr\s+)?(?:const\s+)?(?:char\b|std::string\b|struct\b)")
_GUARD_CONSTEXPR_SCALAR_RE = re.compile(
    r"^constexpr\s+(?:size_t|ssize_t|ptrdiff_t|int|unsigned|long|short|auto|bool)\b")
_GUARD_CONTROL_RE = re.compile(r"^(?:for|if|while)\b")
_GUARD_CONTROL_CALLS = frozenset(("for", "if", "while", "sizeof", "snprintf"))
_GUARD_CALL_NAME_RE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
_GUARD_DECLARATOR_RE = re.compile(r"\b([A-Za-z_]\w*)\s*(?:=|\[|,|;)")


def _guard_statement_violation(statement):
    """The shape verdict of one pre-guard statement: None when the statement
    is an admitted form (a name declaration, the derivation's aggregate and
    its constexpr scalar, a static_assert, a brace-free derivation loop)."""
    statement = statement.strip()
    if not statement:
        return None
    if _GUARD_NAME_DECL_RE.match(statement):
        if statement.startswith("struct") or " struct" in statement.split("{")[0][:32]:
            return None  # the anonymous aggregate of the derivation's constants
        if "{" in statement or "}" in statement:
            return "no file-name declaration but a braced block"
        return None
    if _GUARD_CONSTEXPR_SCALAR_RE.match(statement) or statement.startswith("static_assert"):
        if "{" in statement or "}" in statement:
            return "no file-name declaration but a braced block"
        return None
    if _GUARD_CONTROL_RE.match(statement):
        if "{" in statement or "}" in statement:
            return "a braced control block precedes the guard"
        calls = set(_GUARD_CALL_NAME_RE.findall(statement))
        if not calls <= _GUARD_CONTROL_CALLS:
            return "a control statement calling {} precedes the guard".format(
                ", ".join(sorted(calls - _GUARD_CONTROL_CALLS)))
        return None
    return "a statement precedes the guard that is no file-name declaration"


def check_env_guard_first(root=None):
    """Every gtest body declaring an env_files_guard holds the guard as the
    first guard-relevant statement, with the named-string form's allowance
    and the per-file structural exemptions (_GUARD_ORDER_EXEMPT_DETAILS).
    The bodies are the `TEST(`/`TEST_F(`/`TEST_P(` registrations the file
    carries (leading whitespace allowed; the typed and custom gtest forms
    do not occur under tests/ut today - the (i) comment block above states
    the coverage and its growth rule), the conditionals are the shared
    walker _active_lines()'s, and the rule with its reasons is stated at
    that block (tests/AGENTS.md, "Test hygiene & cleanup", issue
    https://github.com/Mithril-mine/libmdbx-devel/issues/1188)."""
    root = root or ROOT
    problems = []
    ut_root = os.path.normpath(os.path.join(root, "tests", "ut"))
    tests_root = os.path.normpath(os.path.join(root, "tests"))
    cite = ("(tests/AGENTS.md, \"Test hygiene & cleanup\", issue "
            "https://github.com/Mithril-mine/libmdbx-devel/issues/1188)")
    for dirpath, _, names in os.walk(ut_root):
        for name in sorted(names):
            if not name.endswith((".c", ".c++", ".h++", ".h")):
                continue
            path = os.path.normpath(os.path.join(dirpath, name))
            key = os.path.relpath(path, tests_root).replace(os.sep, "/")
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
            code = _code_only(text)
            lines = code.splitlines()
            active, decisions = _active_lines(code)
            for m in _TEST_BODY_HEAD_RE.finditer(code):
                # the body's extent: from the '{' that follows the macro
                # arguments to its matching '}'
                depth, i = 1, m.end()
                while depth and i < len(code):
                    if code[i] == "(":
                        depth += 1
                    elif code[i] == ")":
                        depth -= 1
                    i += 1
                open_at = code.find("{", i - 1)
                if open_at < 0:
                    continue
                body_depth, close_at = 1, open_at + 1
                while body_depth and close_at < len(code):
                    if code[close_at] == "{":
                        body_depth += 1
                    elif code[close_at] == "}":
                        body_depth -= 1
                    close_at += 1
                body = code[open_at + 1:close_at - 1]
                gm = _GUARD_NAME_RE.search(body)
                if not gm:
                    continue  # no guard in the body: the fixture-held/no-guard scope
                if key in _GUARD_ORDER_EXEMPT_DETAILS:
                    continue  # the file's structural exception, sanctioned by the document
                guard_line = code.count("\n", 0, open_at + 1 + gm.start()) + 1
                if guard_line not in active:
                    continue  # the guard is compiled out (`#if 0`)
                sig = dict(decisions[guard_line - 1])
                # the pre-guard segment: the guard's own arm-chain only, from
                # the body's first line (its text after the '{') to the line
                # before the guard's declaration - whose own leading `const`
                # qualifier stays out of the segment
                head = code[:open_at + 1 + gm.start()]
                head_stripped = head.rstrip()
                segment_end = len(head)
                if head_stripped.endswith("const"):
                    segment_end = len(head_stripped) - len("const")
                segment_lines = []
                body_start_line = code.count("\n", 0, open_at) + 1
                nl = code.find("\n", open_at)
                first_line_end = len(code) if nl < 0 else nl
                for number in range(body_start_line, guard_line + 1):
                    if number == guard_line and number == body_start_line:
                        line = code[open_at + 1:segment_end]
                    elif number == guard_line:
                        line = code[code.rfind("\n", 0, segment_end) + 1:segment_end]
                    elif number == body_start_line:
                        line = code[open_at + 1:first_line_end]
                    else:
                        line = lines[number - 1]
                    stripped = line.lstrip()
                    if stripped.startswith("#"):
                        continue
                    if number not in active:
                        continue
                    if any(sig.get(nid, arm) != arm for nid, arm in decisions[number - 1]):
                        continue  # a sibling arm: never compiles with the guard
                    segment_lines.append(line)
                segment = "\n".join(segment_lines)
                where = "{}:{}".format(key, guard_line)
                if segment.strip():
                    hit = _GUARD_EXCLUDED_RE.search(segment)
                    if hit:
                        problems.append(
                            "{}: {} precedes the env_files_guard - only mdbx-free file-name "
                            "declarations may precede it, everything else follows the guard "
                            "{}".format(where, hit.group(0).strip(), cite))
                        continue
                    # the statements: `;` at bracket depth 0
                    statements, start = [], 0
                    depths = {"(": 0, "{": 0, "[": 0}
                    close_of = {")": "(", "}": "{", "]": "["}
                    for pos, ch in enumerate(segment):
                        if ch in depths:
                            depths[ch] += 1
                        elif ch in close_of:
                            depths[close_of[ch]] -= 1
                        elif ch == ";" and all(v == 0 for v in depths.values()):
                            statements.append(segment[start:pos])
                            start = pos + 1
                    statements.append(segment[start:])
                    shape_problem, statement = None, ""
                    for statement in statements:
                        shape_problem = _guard_statement_violation(statement)
                        if shape_problem:
                            break
                    if shape_problem:
                        problems.append("{}: {} {} - move the guard to the body's first "
                                        "statement or admit the file in "
                                        "_GUARD_ORDER_EXEMPT_DETAILS with its reason "
                                        "{}".format(where, shape_problem,
                                                    repr(statement.strip()[:80]), cite))
                        continue
                    # one guard names them all: every declared name reappears
                    # in the derivation or in the guard's constructor arguments
                    call_at = code.find("(", open_at + 1 + gm.start())
                    arg_depth, j = 1, call_at + 1
                    while arg_depth and j < len(code):
                        if code[j] == "(":
                            arg_depth += 1
                        elif code[j] == ")":
                            arg_depth -= 1
                        j += 1
                    guard_args = code[call_at + 1:j - 1]
                    for declarator in _GUARD_DECLARATOR_RE.findall(segment):
                        word = re.compile(r"\b{}\b".format(re.escape(declarator)))
                        if len(word.findall(segment)) > 1 or word.search(guard_args):
                            continue
                        problems.append(
                            "{}: the name {} declared before the env_files_guard is neither "
                            "named by the guard nor used by the name derivation - one guard "
                            "must name them all {}".format(where, declarator, cite))
                # the guard at body level: any unclosed `{` before it is a
                # per-leg/per-iteration scope, the sanctioned structure of the
                # exempt files only
                if body.count("{", 0, gm.start()) - body.count("}", 0, gm.start()) != 0:
                    problems.append(
                        "{}: the env_files_guard sits inside a scoped block or a loop - the "
                        "guard must be the body's first statement; the per-leg structure is "
                        "sanctioned only for the files exempted in "
                        "_GUARD_ORDER_EXEMPT_DETAILS {}".format(where, cite))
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
    problems += check_unit_source_stems(index)
    problems += check_operate_durability()
    problems += check_env_guard_first()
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
          "the MDBX_TST_UNIT_NAME export and its APPEND-only chain checked, "
          "every writable operate_parameters() construction names its durability, "
          "the single sources' stems carry their units' names, "
          "every env_files_guard is the first guard-relevant statement of its body, "
          "{} stem exception(s) and {} guard-order exception(s) admitted)".format(
              len(mirrors), len(types), len(_STEM_EXCEPTIONS), len(_GUARD_ORDER_EXEMPT_DETAILS)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
