"""Tests of the unit-name export check (check_unit_name_export() of
tests/ci/check-testing-api.py - tests/AGENTS.md, "Per-operation logging
goes to a file, never to the captured stdout — MANDATORY"): the
MDBX_TST_UNIT_NAME export is load-bearing, so both
registering functions of cmake/testing.cmake must carry the APPEND literal
of the export and no caller in tests/**/CMakeLists.txt may set the
ENVIRONMENT property without the APPEND keyword - a replacement silently
drops the whole registration chain (the ASAN options, the timeout scale,
the unit name). The record-owner constructions themselves are not linted:
an explicit path is a compile error outside the failure-path selftest's
translation unit (the token-type constructor,
tests/support/log-file.h++), the compiler enforces it. A synthetic tree in
a temporary directory pins the registration index end to end: the merged
binary's SOURCES list (the keyword ends it, a quoted path is registered)
and the SUITE agreement the merged-suite check consumes; the real-tree
export pin; the export mutations (an append dropped from either
registering function, a commented-out append counted as a dropped one, a
caller replacing the ENVIRONMENT chain, a value containing the word APPEND
masking nothing); the api.c allocator pin (the real tree is clean, and a
synthetic tests/api.c shows comments and string/char literals are not
code, a char literal included, a multi-line comment, a comment opener
inside a literal, an apostrophe inside a comment, an escaped quote; a
macro line is code, a call split across lines is reported once, and a
bare reference with no call parentheses is flagged); the stem-vs-unit
invariant (check_unit_source_stems(), the pull-request-1035 rename
invariant: a synthetic mismatch is flagged on both 1:1 shapes, a true
1:1 pair passes, the non-1:1 shapes - the multi-source cluster, the
orphan suite, the suite defined by several merged sources - bring no
stem problems, the enumerated exceptions admit only their exact
(unit, source) pairs, and the real tree is clean with them); and the
module docstring's enumeration of the tests.
The cases, named for the check at the bottom of this file:
test_merged_keyword_ends_the_sources_list,
test_keyword_ends_the_source_list, test_quoted_source_is_registered,
test_unit_name_export_is_pinned, test_unit_name_export_mutations_are_flagged,
test_unit_name_export_body_set_is_flagged,
test_cited_guideline_heading_is_guarded,
test_cited_heading_inside_a_fence_is_not_matched,
test_api_allocators_are_the_osal_wrappers,
test_unit_source_stem_mismatch_is_flagged,
test_unit_source_stem_one_to_one_pairs_pass,
test_unit_source_stem_clusters_and_orphans_are_skipped,
test_unit_source_stem_exceptions_are_pairwise,
test_unit_source_stems_hold_on_the_real_tree,
test_header_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_testing_api.py -q"""

import importlib.util
import os
import re
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_testing_api_under_test", os.path.join(_here, "check-testing-api.py"))
cta = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cta)

# The registrations mirror the real layouts: a merged binary whose units are
# bound by SUITE, and a plain add_ut() whose source is bound directly. The
# merged-binary part pins the SUITE index that check_merged_suites()
# consumes; the export check reads the callers' ENVIRONMENT sets of the same
# layouts.
CM_BASE = """
add_gtest_merged(t_x SOURCES
    ut/a.c++ ut/b.c++)
add_gtest_unit(t_x unit-a SUITE suite_a)
add_gtest_unit(t_x unit-b SUITE suite_b)
add_ut(unit-c SOURCE ut/c.c++)
"""

# The three sources behind the registrations: one TEST() suite each, the
# shapes check_merged_suites() reads them for.
A_OK = ("TEST(suite_a, x) {\n"
        "  EXPECT_EQ(1, 1);\n"
        "}\n")
B_OK = ("TEST(suite_b, x) {\n"
        "  EXPECT_EQ(1, 1);\n"
        "}\n")
C_OK = ("TEST(unit_c, x) {\n"
        "  EXPECT_EQ(1, 1);\n"
        "}\n")

SRC_OK = {"ut/a.c++": A_OK, "ut/b.c++": B_OK, "ut/c.c++": C_OK}


def build_tree(root, cmake, sources):
    """sources are relative to tests/ (the CMake base directory)."""
    os.makedirs(os.path.join(root, "tests", "ut", "issues"))
    with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
        f.write(cmake)
    # the checker reads both registration layouts unconditionally - a missing
    # one is a hard error, as it must be in the real tree
    with open(os.path.join(root, "tests", "ut", "issues", "CMakeLists.txt"), "w") as f:
        f.write("")
    for rel, text in sources.items():
        os.makedirs(os.path.dirname(os.path.join(root, "tests", rel)), exist_ok=True)
        with open(os.path.join(root, "tests", rel), "w") as f:
            f.write(text)


def _index(cmake=CM_BASE, sources=None):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, SRC_OK if sources is None else sources)
        return cta.registration_index(root)


def test_merged_keyword_ends_the_sources_list():
    cmake = ("add_gtest_merged(t_x SOURCES ut/a.c++ LIBRARY mdbx-static)\n"
             "add_gtest_unit(t_x unit-a SUITE suite_a)\n")
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, {"ut/a.c++": A_OK})
        index = cta.registration_index(root)
        assert index[2] == []
        # the keyword did not become a source to open
        assert [rel for _, rel in index[0]["t_x"]] == ["ut/a.c++"]
        assert cta.check_merged_suites(index) == []


def test_keyword_ends_the_source_list():
    # the LIBRARY keyword and its value did not become source registrations:
    # the list ended at the keyword, never reaching ut/d.c++
    cmake = CM_BASE.replace("add_ut(unit-c SOURCE ut/c.c++)",
                            "add_ut(unit-c SOURCE ut/c.c++ LIBRARY mdbx-static)")
    sources = dict(SRC_OK, **{"ut/d.c++": A_OK})
    index = _index(cmake=cmake, sources=sources)
    assert index[2] == []
    registered = [rel for _, rel in index[0]["t_x"]]
    assert registered == ["ut/a.c++", "ut/b.c++"]


def test_quoted_source_is_registered():
    # the quoted path is the normal SOURCES style of the issues
    # registrations: registered like a bare one, its LABELS value is not
    cmake = ("add_gtest_merged(t_x SOURCES \"ut/a.c++\" LABELS \"ut;x\")\n"
             "add_gtest_unit(t_x unit-a SUITE suite_a)\n")
    index = _index(cmake=cmake)
    assert [rel for _, rel in index[0]["t_x"]] == ["ut/a.c++"]
    assert not any("ut;x" in str(k) for k in index[0])
    assert index[1] == {("t_x", "suite_a"): "unit-a"}


def test_unit_name_export_is_pinned():
    # the load-bearing export: the registering functions of
    # cmake/testing.cmake carry the MDBX_TST_UNIT_NAME APPEND, no caller
    # in tests/**/CMakeLists.txt replaces the ENVIRONMENT chain, and the
    # bodies themselves hold the APPEND-only contract (the DLL PATH APPEND
    # of add_gtest() is the admitted spelling)
    assert cta.check_unit_name_export() == []


def test_unit_name_export_body_set_is_flagged():
    # the APPEND-only contract is enforced inside the registering
    # functions too: a whole-property ENVIRONMENT set in either body is a
    # violation naming the function, while the appended entries stay clean
    repo_root = os.path.dirname(os.path.dirname(_here))
    with open(os.path.join(repo_root, "cmake", "testing.cmake"), encoding="utf-8") as f:
        testing = f.read()
    append_re = (r'set_property\(TEST \$\{name\} APPEND PROPERTY\s*'
                 r'\n\s*ENVIRONMENT "MDBX_TST_UNIT_NAME=\$\{name\}"\)')
    parts = re.split("(" + append_re + ")", testing)
    # three compliant appenders carry the spelling today - add_gtest(),
    # add_gtest_unit() and the whole-binary add_gtest_full() of issue 798 -
    # and re.split() yields 2n+1 parts: the +2 against the old 5 are the
    # third match and the between-part it adds
    assert len(parts) == 7
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "cmake"))
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
            f.write("add_test(x some-binary)\n")
        for function, injected in (
                ("add_gtest", parts[0] + parts[1] + parts[2].replace(
                    "endif()",
                    'set_tests_properties(${name} PROPERTIES ENVIRONMENT "A=1")\n        endif()', 1)
                 + parts[3] + parts[4] + parts[5] + parts[6]),
                ("add_gtest_unit", parts[0] + parts[1] + parts[2] + parts[3] + parts[4].replace(
                    "endif()",
                    'set_tests_properties(${name} PROPERTIES ENVIRONMENT "A=1")\n        endif()', 1)
                 + parts[5] + parts[6]),
                # the clean direction: the appended DLL PATH spelling of
                # add_gtest() is the contract's admitted form
                ("clean", parts[0] + parts[1] + parts[2] + parts[3] + parts[4]
                 + parts[5] + parts[6])):
            with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
                f.write(injected)
            problems = cta.check_unit_name_export(root)
            if function == "clean":
                assert problems == []
            else:
                assert len(problems) == 1
                assert ("function({})".format(function) in problems[0]
                        and "sets ENVIRONMENT without APPEND" in problems[0])


def test_unit_name_export_mutations_are_flagged():
    # both directions of the export pin: an append dropped from either
    # registering function, and a caller replacing the ENVIRONMENT chain
    # with a plain SET - each violation names its function. The APPEND
    # keyword must stand as a token BEFORE the ENVIRONMENT token: a value
    # containing the word APPEND ("A=1;APPEND") masks no replacement, and
    # ENVIRONMENT_MODIFICATION is not an ENVIRONMENT hit at all.
    repo_root = os.path.dirname(os.path.dirname(_here))
    with open(os.path.join(repo_root, "cmake", "testing.cmake"), encoding="utf-8") as f:
        testing = f.read()
    append_re = (r'set_property\(TEST \$\{name\} APPEND PROPERTY\s*'
                 r'\n\s*ENVIRONMENT "MDBX_TST_UNIT_NAME=\$\{name\}"\)')
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "cmake"))
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
            f.write("add_test(x some-binary)\n")
        # the add_gtest() append dropped - and a commented-out append is a
        # dropped one: the comments are stripped before the textual
        # assertion
        dropped = re.sub(append_re, "# the export dropped", testing, count=1)
        commented = re.sub(append_re,
                           "# set_property(TEST ${name} APPEND PROPERTY "
                           'ENVIRONMENT "MDBX_TST_UNIT_NAME=${name}")',
                           testing, count=1)
        assert dropped != commented
        for mutated in (dropped, commented):
            with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
                f.write(mutated)
            problems = cta.check_unit_name_export(root)
            assert len(problems) == 1
            assert "function(add_gtest)" in problems[0] and "does not export" in problems[0]
        # the add_gtest_unit() append dropped: named likewise
        parts = re.split("(" + append_re + ")", testing)
        # 7 = 2*3+1: the third compliant match is add_gtest_full()'s append
        # (the whole-binary entries of issue 798) - it stays intact here, so
        # the mutation is the only violation the checker sees
        assert len(parts) == 7
        with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
            f.write(parts[0] + parts[1] + parts[2] + "# the export dropped"
                    + parts[4] + parts[5] + parts[6])
        problems = cta.check_unit_name_export(root)
        assert len(problems) == 1
        assert "function(add_gtest_unit)" in problems[0] and "does not export" in problems[0]
        # the replacement forms of both call spellings - named by the
        # spelling - and the APPEND-in-a-value mask: flagged either way
        with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
            f.write(testing)
        for setter in ('set_tests_properties(x PROPERTIES ENVIRONMENT "A=1")\n',
                       'set_property(TEST x PROPERTY ENVIRONMENT "A=1")\n',
                       'set_tests_properties(x PROPERTIES ENVIRONMENT "A=1;APPEND")\n',
                       'set_property(TEST x PROPERTY ENVIRONMENT "A=1;APPEND")\n',
                       'set_property(TEST x PROPERTY ENVIRONMENT_MODIFICATION "A=1")\n'):
            with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
                f.write("add_test(x some-binary)\n" + setter)
            problems = cta.check_unit_name_export(root)
            if "ENVIRONMENT_MODIFICATION" in setter:
                assert problems == []  # the property token is matched whole
            else:
                assert len(problems) == 1
                assert "without APPEND" in problems[0]
                assert ("set_tests_properties()" if "set_tests_properties" in setter
                        else "set_property(TEST ...)") in problems[0]
        # the same-tree control: an APPENDed caller is clean - the keyword
        # is a bare token before the ENVIRONMENT token, the shape the real
        # registrations carry
        with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
            f.write('set_property(TEST x APPEND PROPERTY ENVIRONMENT "A=1")\n')
        assert cta.check_unit_name_export(root) == []


def test_cited_guideline_heading_is_guarded():
    # the citation guard: the heading check_unit_name_export() cites stands
    # verbatim as a heading line of the real tests/AGENTS.md, and a renamed
    # section reddens the guard on a temporary copy of the document - the
    # same mechanism as the registration tests above, a synthetic root
    repo_root = os.path.dirname(os.path.dirname(_here))
    assert cta.check_cited_guideline_heading(repo_root) == []
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(repo_root, "tests", "AGENTS.md"), encoding="utf-8") as f:
            agents = f.read()
        drifted = agents.replace(cta._GUIDELINE_HEADING,
                                 "Per-operation logging goes to a file")
        assert drifted != agents and cta._GUIDELINE_HEADING not in drifted
        with open(os.path.join(root, "tests", "AGENTS.md"), "w", encoding="utf-8") as f:
            f.write(drifted)
        problems = cta.check_cited_guideline_heading(root)
        assert len(problems) == 1
        assert "the cited guideline heading is not found verbatim" in problems[0]


def test_cited_heading_inside_a_fence_is_not_matched():
    # a `#`-line inside a fenced block is code, not a heading: quoting the
    # old heading in a fence must not mask the rename of the real section -
    # the guard still reddens on the drifted document
    repo_root = os.path.dirname(os.path.dirname(_here))
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(repo_root, "tests", "AGENTS.md"), encoding="utf-8") as f:
            agents = f.read()
        drifted = agents.replace(cta._GUIDELINE_HEADING,
                                 "Per-operation logging goes to a file")
        assert drifted != agents and cta._GUIDELINE_HEADING not in drifted
        drifted = drifted.replace(
            "### Per-operation logging goes to a file\n",
            "### Per-operation logging goes to a file\n"
            "```sh\n"
            "# " + cta._GUIDELINE_HEADING + "\n"
            "```\n")
        assert drifted.count("```") == 2
        with open(os.path.join(root, "tests", "AGENTS.md"), "w", encoding="utf-8") as f:
            f.write(drifted)
        problems = cta.check_cited_guideline_heading(root)
        assert len(problems) == 1
        assert "the cited guideline heading is not found verbatim" in problems[0]


def test_api_allocators_are_the_osal_wrappers():
    # the allocator check: the real tests/api.c is clean (the osal wrappers
    # only), and a synthetic file pins both directions - comments and
    # string/char literals are not code (a char literal included, a
    # multi-line comment, a comment opener inside a literal, an apostrophe
    # inside a comment, an escaped quote), a macro line is code, a call
    # split across lines is reported once at the line of the name, and a
    # bare reference with no call parentheses is flagged
    repo_root = os.path.dirname(os.path.dirname(_here))
    assert cta.check_api_allocators(repo_root) == []
    clean = ("void *a = osal_malloc(16);\n"
             "void *b = osal_calloc(2, 16);\n"
             "void *c = osal_realloc(a, 32);\n"
             "char *d = osal_strdup(\"x\");\n"
             "osal_free(b);\n"
             "/* free(p) in a comment */\n"
             "// malloc(1)\n"
             "int x = 0; /* free(p) */\n"
             "char q = '\"'; log(\"free()\");\n"
             "/* a block comment over\n"
             "   two lines: calloc(2, 16) */\n"
             "log(\"/* not a comment: free()\");\n"
             "/* don't realloc here */\n"
             "log(\"escaped \\\"quote: strdup()\");\n")
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(root, "tests", "api.c"), "w") as f:
            f.write(clean)
        assert cta.check_api_allocators(root) == []
        dirty = ("void *a = malloc(16);\n"
                 "void *b = calloc(2, 16);\n"
                 "void *c = realloc(a, 32);\n"
                 "char *d = strdup(\"x\");\n"
                 "free(b);\n"
                 "#define xmalloc(n) malloc(n)\n"
                 "void *e =\n"
                 "malloc\n"
                 "(16);\n"
                 "void *(*alias)() = malloc;\n")
        with open(os.path.join(root, "tests", "api.c"), "w") as f:
            f.write(dirty)
        problems = cta.check_api_allocators(root)
        assert len(problems) == 8
        # each of the five raw names in a plain call: exactly once, at its
        # own line, the name in the message
        for name, line_no in (("malloc", 1), ("calloc", 2), ("realloc", 3),
                              ("strdup", 4), ("free", 5)):
            hits = [p for p in problems
                    if p.startswith("tests/api.c:{}:".format(line_no))]
            assert len(hits) == 1 and "the raw CRT {}".format(name) in hits[0]
        # the macro line is code: `#define xmalloc(n) malloc(n)` is reported
        hits = [p for p in problems if p.startswith("tests/api.c:6:")]
        assert len(hits) == 1 and "the raw CRT malloc" in hits[0]
        # the split call is reported once, at the line of the name
        hits = [p for p in problems if p.startswith("tests/api.c:8:")]
        assert len(hits) == 1 and "the raw CRT malloc" in hits[0]
        # a bare reference with no call parentheses is flagged too
        hits = [p for p in problems if p.startswith("tests/api.c:10:")]
        assert len(hits) == 1 and "the raw CRT malloc" in hits[0]


def test_unit_source_stem_mismatch_is_flagged():
    # the stem-vs-unit invariant has teeth on both 1:1 shapes: a standalone
    # add_ut() whose single source's stem differs from the unit name, and a
    # merged-binary unit whose suite's single defining source carries another
    # stem - each violation names the unit and its source
    cmake = ("add_ut(renamed-unit SOURCE ut/old-name.c++)\n"
             "add_gtest_merged(t_x SOURCES ut/stale-stem.c++)\n"
             "add_gtest_unit(t_x renamed-unit SUITE the_suite)\n")
    sources = dict(SRC_OK, **{
        "ut/old-name.c++": C_OK,
        "ut/stale-stem.c++": "TEST(the_suite, x) {\n  EXPECT_EQ(1, 1);\n}\n"})
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, sources)
        problems = cta.check_unit_source_stems(cta.registration_index(root), root)
        assert len(problems) == 2
        assert all("renamed-unit" in p and "must carry the unit's name" in p for p in problems)
        assert any("ut/old-name.c++" in p and "old-name" in p for p in problems)
        assert any("ut/stale-stem.c++" in p and "stale-stem" in p for p in problems)


def test_unit_source_stem_one_to_one_pairs_pass():
    # the 1:1 shapes are clean: a standalone unit whose source stem carries
    # the unit's name, a merged unit likewise - and the underscore file
    # spelling normalized against the hyphenated name, the same `-` -> `_`
    # mapping the suite derivation applies
    cmake = ("add_ut(own-named SOURCE ut/own-named.c++)\n"
             "add_gtest_merged(t_x SOURCES ut/own_named.c++)\n"
             "add_gtest_unit(t_x own-named SUITE suite_x)\n")
    sources = dict(SRC_OK, **{
        "ut/own-named.c++": C_OK,
        "ut/own_named.c++": "TEST(suite_x, x) {\n  EXPECT_EQ(1, 1);\n}\n"})
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, sources)
        assert cta.check_unit_source_stems(cta.registration_index(root), root) == []


def test_unit_source_stem_clusters_and_orphans_are_skipped():
    # the non-1:1 shapes are not the stem check's domain: a multi-source
    # add_ut() cluster (one ctest unit over several sources - no stem can
    # equal the unit's name there), a unit whose suite no merged source
    # defines (the orphan, check_merged_suites()'s domain), and a suite two
    # merged sources define (the duplication, the same domain) bring no
    # stem problems even with stems that match nothing
    cmake = ("add_ut(cluster SOURCE ut/one.c++ ut/two.c++)\n"
             "add_gtest_merged(t_x SOURCES ut/a.c++)\n"
             "add_gtest_unit(t_x mismatched SUITE other_suite)\n"
             "add_gtest_merged(t_y SOURCES ut/leg-one.c++ ut/leg-two.c++)\n"
             "add_gtest_unit(t_y not-either SUITE dup_suite)\n")
    sources = dict(SRC_OK, **{
        "ut/one.c++": C_OK, "ut/two.c++": C_OK,
        "ut/leg-one.c++": "TEST(dup_suite, x) {\n  EXPECT_EQ(1, 1);\n}\n",
        "ut/leg-two.c++": "TEST(dup_suite, y) {\n  EXPECT_EQ(1, 1);\n}\n"})
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, sources)
        assert cta.check_unit_source_stems(cta.registration_index(root), root) == []


def test_unit_source_stem_exceptions_are_pairwise():
    # the enumerated mismatches pass - and only their exact (unit, source)
    # pairs: the same unit over another source, or the same source under
    # another unit, is still flagged - the exception is an admission of a
    # named registration, never a blanket; the merged-binary leg's exception
    # (the probes-gated cut-txn-error leg) is admitted the same way
    admitted = "add_ut(rkl SOURCE ut/details/details_rkl.c++)\n"
    probes_cmake = ("add_gtest_merged(t_cursor-probes SOURCES "
                    "ut/cursor/cut-txn-error-probes.c++)\n"
                    "add_gtest_unit(t_cursor-probes cut-txn-error SUITE cut_txn_error)\n")
    probes_sources = {
        "ut/cursor/cut-txn-error-probes.c++": "TEST(cut_txn_error, x) {\n  EXPECT_EQ(1, 1);\n}\n"}
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, admitted, {})
        assert cta.check_unit_source_stems(cta.registration_index(root), root) == []
    for mutated, stem in ((admitted.replace("details/details_rkl.c++", "details/other_rkl.c++"),
                           "other_rkl"),
                          (admitted.replace("add_ut(rkl", "add_ut(other-name"), "details_rkl")):
        with tempfile.TemporaryDirectory() as root:
            build_tree(root, mutated, {})
            problems = cta.check_unit_source_stems(cta.registration_index(root), root)
            assert len(problems) == 1 and stem in problems[0]
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, probes_cmake, probes_sources)
        assert cta.check_unit_source_stems(cta.registration_index(root), root) == []
        # the same probes source under another unit's name is a mismatch
        # again - the admission names the cut-txn-error registration, not
        # the file (and the plain cut-txn-error.c++ stem needs no admission
        # at all: it carries its unit's name by itself)
        drifted = probes_cmake.replace("add_gtest_unit(t_cursor-probes cut-txn-error",
                                       "add_gtest_unit(t_cursor-probes cut-txn-error-leg")
        with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
            f.write(drifted)
        problems = cta.check_unit_source_stems(cta.registration_index(root), root)
        assert len(problems) == 1 and "cut-txn-error-leg" in problems[0]


def test_unit_source_stems_hold_on_the_real_tree():
    # the real tree is clean: every registered 1:1 pair carries the unit's
    # name, and the only mismatches are the ones _STEM_EXCEPTIONS names
    assert cta.check_unit_source_stems() == []


def test_header_enumerates_every_case():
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
