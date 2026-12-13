"""Tests of the record-naming lint (check_log_file_naming() of
tests/ci/check-testing-api.py - tests/AGENTS.md §4, "a file per unit named
after the unit"). A synthetic tree in a temporary directory pins the rule
end to end: the accepted arguments (a plain literal, adjacent literals
joined, and an unambiguous char constant of the same source file - array,
pointer, namespace- or class-qualified at the use site and at the
definition site, the first declarator of a comma-separated line, never a
parameter default); the rejected arguments (one cannot-verify wording for
any rejected shape, in a factory line and at a construction site alike;
an unknown identifier is the resolution finding); the out-of-scope
spellings (the non-construction mentions, the alias constructions, the
pointer/reference parameter declarations, the second declarator of one
line) and the known holes (the comma-line limit, the disabled-region
indexing); the registrations (multi-SOURCE add_ut, the keyword that ends
a SOURCE/SOURCES list, the quoted issues style); the comment stripping;
the exact basename of the selftest exemption; the owner/source counting
of the real tree. The cases, named for the check at the bottom of this
file:
test_ok_sources_pass, test_bad_constant_is_flagged,
test_neighbor_file_is_flagged, test_directory_part_is_flagged,
test_unresolved_source_is_flagged, test_selftest_is_exempt,
test_multi_source_add_ut, test_prefix_lookalike_is_flagged,
test_two_owners_in_one_source_counted,
test_concatenation_argument_is_flagged_once,
test_c_str_argument_is_flagged_once, test_pointer_constant_is_accepted,
test_adjacent_literals_are_joined, test_missing_log_suffix_is_flagged,
test_brace_init_form_is_checked, test_assignment_form_is_checked,
test_non_construction_mentions_are_clean,
test_const_construction_is_checked,
test_factory_line_is_flagged_as_unverifiable,
test_default_argument_is_flagged, test_resolved_wrong_constant_is_named,
test_ambiguous_path_constant_is_flagged, test_two_scopes_are_also_ambiguous,
test_adjacent_literals_and_leading_colons_are_accepted,
test_owner_alias_is_out_of_scope,
test_parameter_declarations_are_out_of_scope,
test_comma_separated_line_indexes_its_first_declarator,
test_raw_string_phantom_is_not_indexed,
test_unbalanced_parens_do_not_desync,
test_stray_close_parens_are_not_a_context,
test_odd_quote_raw_literal_loses_the_constants_that_follow,
test_function_pointer_declarator_is_flagged,
test_second_declarator_is_a_known_hole,
test_namespaced_constant_resolves_by_its_last_segment,
test_out_of_class_constant_resolves_by_its_terminal_segment,
test_parameter_default_is_not_a_constant,
test_boundary_characters_inside_a_default_are_not_a_boundary,
test_comma_inside_the_literal_does_not_cut_the_argument,
test_char_literal_quote_does_not_break_the_argument_scan,
test_ctor_initializer_is_unseen_and_brace_member_is_matched,
test_merged_keyword_ends_the_sources_list,
test_block_commented_owner_is_ignored,
test_char_literal_quote_keeps_comment_recognition,
test_lookalike_selftest_name_is_linted, test_keyword_ends_the_source_list,
test_quoted_source_is_registered_and_linted,
test_unaccepted_argument_in_a_factory_line_is_flagged,
test_unaccepted_argument_at_a_construction_site_is_flagged,
test_real_tree_is_clean_without_arguments,
test_header_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_testing_api.py -q"""

import importlib.util
import os
import pytest
import tempfile

_HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_testing_api_under_test", os.path.join(_HERE, "check-testing-api.py"))
cta = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cta)

# The registrations mirror the real layouts: a merged binary whose units are
# bound by SUITE, and a plain add_ut() whose source is bound directly.
CM_BASE = """
add_gtest_merged(t_x SOURCES
    ut/a.c++ ut/b.c++)
add_gtest_unit(t_x unit-a SUITE suite_a)
add_gtest_unit(t_x unit-b SUITE suite_b)
add_ut(unit-c SOURCE ut/c.c++)
"""

A_OK = ("TEST(suite_a, x) {\n"
        "  unit_log_file r(\"unit-a.log\");\n"
        "}\n")
B_OK = ("TEST(suite_b, x) {\n"
        "  unit_log_file r(\"unit-b.log\");\n"
        "}\n")
C_OK = ("TEST(unit_c, x) {\n"
        "  unit_log_file r(\"unit-c.log\");\n"
        "}\n")
A_BAD_CONSTANT = ("static const char kOther[] = \"wrong-unit.log\";\n"
                  "TEST(suite_a, x) {\n"
                  "  unit_engine_logger r(kOther);\n"
                  "}\n")
B_NEIGHBOR = ("TEST(suite_b, x) {\n"
              "  unit_log_file r(\"unit-a.log\");\n"
              "}\n")
A_DIRECTORY = ("TEST(suite_a, x) {\n"
               "  unit_log_file r(\"sub/dir/unit-a.log\");\n"
               "}\n")
C_UNRESOLVED = ("TEST(unit_c, x) {\n"
                "  unit_log_file r(\"unit-c.log\");\n"
                "}\n")
SELFTEST = ("TEST(selftest_suite, x) {\n"
            "  unit_log_file r(\"totally-unrelated.log\");\n"
            "}\n")
B_PREFIX = ("TEST(suite_b, x) {\n"
            "  unit_log_file r(\"unit-b-extra.log\");\n"
            "}\n")
A_TWO_OWNERS = ("TEST(suite_a, x) {\n"
                "  unit_log_file first(\"unit-a.log\");\n"
                "  unit_log_file second(\"unit-a.log\");\n"
                "}\n")
A_CONCAT = ("TEST(suite_a, x) {\n"
            "  unit_log_file r(dir + \"unit-a.log\");\n"
            "}\n")
A_CSTR = ("TEST(suite_a, x) {\n"
          "  unit_log_file r(std::string(\"unit-a.log\").c_str());\n"
          "}\n")
A_PTR_CONSTANT = ("const char *const kPath = \"unit-a.log\";\n"
                  "TEST(suite_a, x) {\n"
                  "  unit_engine_logger r(kPath);\n"
                  "}\n")
A_ADJACENT = ("static const char kPath[] = \"unit-\" \"a.log\";\n"
              "TEST(suite_a, x) {\n"
              "  unit_log_file r(kPath);\n"
              "}\n")
A_NO_SUFFIX = ("TEST(suite_a, x) {\n"
               "  unit_log_file r(\"unit-a\");\n"
               "}\n")
A_BRACE = ("TEST(suite_a, x) {\n"
           "  unit_log_file r{\"wrong.log\"};\n"
           "}\n")
A_ASSIGN = ("TEST(suite_a, x) {\n"
            "  auto r = unit_log_file(\"wrong.log\");\n"
            "}\n")
A_NOT_CONSTRUCTIONS = ("TEST(suite_a, x) {\n"
                       "  fprintf(stderr, \"unit_log_file is broken\");\n"
                       "  unit_log_file::opened_paths();\n"
                       "  (void)sizeof(unit_log_file);\n"
                       "}\n"
                       "static void take(const unit_log_file &r);\n"
                       "unit_log_file *p;\n")
A_CONST_OWNER = ("TEST(suite_a, x) {\n"
                 "  unit_log_file const r(\"wrong.log\");\n"
                 "}\n")
A_FACTORY = ("unit_log_file make(const char *path) {\n"
             "  return unit_log_file(\"unit-a.log\");\n"
             "}\n"
             "TEST(suite_a, x) {\n"
             "  unit_log_file r(\"unit-a.log\");\n"
             "}\n")
A_COMMA_DIR = ("TEST(suite_a, x) {\n"
               "  unit_log_file r(\"sub,dir/unit-a.log\");\n"
               "}\n")
A_BLOCK_COMMENT = ("/* unit_log_file r(\"some-other.log\"); */\n"
                   "TEST(suite_a, x) {\n"
                   "  unit_log_file r(\"unit-a.log\");\n"
                   "}\n")
A_CHAR_QUOTE = ("TEST(suite_a, x) {\n"
                "  char q = '\"';\n"
                "  unit_log_file r(\"unit-a.log\"); // unit_log_file z(\"bogus.log\")\n"
                "}\n")
D_GOOD = ("TEST(unit_d, first) {\n"
          "  unit_log_file r(\"unit-d.log\");\n"
          "}\n")
D_BAD = ("TEST(unit_d, second) {\n"
         "  unit_log_file r(\"wrong-name.log\");\n"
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
        with open(os.path.join(root, "tests", rel), "w") as f:
            f.write(text)


def _lint(cmake=CM_BASE, sources=None):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, SRC_OK if sources is None else sources)
        return cta.check_log_file_naming(root)


def _index(cmake=CM_BASE, sources=None):
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, SRC_OK if sources is None else sources)
        return cta.registration_index(root)


def test_ok_sources_pass():
    problems, owners, sources = _lint()
    assert problems == []
    assert owners == 3
    assert sources == 3


def test_bad_constant_is_flagged():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_BAD_CONSTANT}))
    assert len(problems) == 1
    assert "wrong-unit.log" in problems[0]
    assert "unit-a" in problems[0]


def test_neighbor_file_is_flagged():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/b.c++": B_NEIGHBOR}))
    assert len(problems) == 1
    assert "unit-b" in problems[0]
    assert "unit-a.log" in problems[0]


def test_directory_part_is_flagged():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_DIRECTORY}))
    assert len(problems) == 1
    assert "directory part" in problems[0]


def test_unresolved_source_is_flagged():
    cmake = ("add_gtest_merged(t_x SOURCES ut/a.c++)\n"
             "add_ut(unit-c SOURCE ut/c.c++)\n")
    problems, _, _ = _lint(cmake=cmake,
                           sources={"ut/a.c++": A_OK, "ut/c.c++": C_UNRESOLVED})
    assert len(problems) == 2
    assert "cannot be resolved" in problems[0]
    assert "skipped without" in problems[1]


def test_selftest_is_exempt():
    problems, owners, sources = _lint(sources=dict(SRC_OK,
                                                   **{"ut/log-file-selftest.c++": SELFTEST}))
    assert problems == []
    assert owners == 3  # the selftest is not counted
    assert sources == 3


def test_multi_source_add_ut():
    cmake = CM_BASE + "add_ut(unit-d SOURCE ut/d1.c++ ut/d2.c++)\n"
    # an owner in the second source with a wrong name is flagged
    problems, _, _ = _lint(cmake=cmake,
                           sources=dict(SRC_OK, **{"ut/d1.c++": D_GOOD, "ut/d2.c++": D_BAD}))
    assert len(problems) == 1
    assert "wrong-name.log" in problems[0]
    assert "unit-d" in problems[0]
    # the correct name in both sources of one unit is clean
    d2_good = D_BAD.replace("wrong-name.log", "unit-d.log")
    problems, owners, sources = _lint(cmake=cmake,
                                      sources=dict(SRC_OK, **{"ut/d1.c++": D_GOOD, "ut/d2.c++": d2_good}))
    assert problems == []
    assert owners == 5
    assert sources == 5


def test_prefix_lookalike_is_flagged():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/b.c++": B_PREFIX}))
    assert len(problems) == 1
    assert "unit-b-extra.log" in problems[0]
    assert "unit-b" in problems[0]


def test_two_owners_in_one_source_counted():
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_TWO_OWNERS}))
    assert problems == []
    assert owners == 4  # two in ut/a.c++, one in each of ut/b.c++, ut/c.c++
    assert sources == 3


def test_concatenation_argument_is_flagged_once():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_CONCAT}))
    assert len(problems) == 1
    assert "cannot verify" in problems[0]
    assert "concatenation" in problems[0]
    assert "unit-a" in problems[0]
    # the unit of this source is known: no unresolved-source summary line
    assert all("skipped without" not in p for p in problems)


def test_c_str_argument_is_flagged_once():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_CSTR}))
    assert len(problems) == 1
    assert "c_str" in problems[0]
    assert all("skipped without" not in p for p in problems)


def test_pointer_constant_is_accepted():
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_PTR_CONSTANT}))
    assert problems == []
    assert owners == 3


def test_adjacent_literals_are_joined():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_ADJACENT}))
    assert problems == []  # "unit-" "a.log" is unit-a.log, not a violation


def test_missing_log_suffix_is_flagged():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_NO_SUFFIX}))
    assert len(problems) == 1
    assert "`.log` suffix" in problems[0]
    assert "unit-a" in problems[0]


def test_brace_init_form_is_checked():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_BRACE}))
    assert len(problems) == 1
    assert "wrong.log" in problems[0]
    assert "unit-a" in problems[0]


def test_assignment_form_is_checked():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_ASSIGN}))
    assert len(problems) == 1
    assert "wrong.log" in problems[0]
    assert "unit-a" in problems[0]


def test_non_construction_mentions_are_clean():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_NOT_CONSTRUCTIONS}))
    assert problems == []


def test_const_construction_is_checked():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_CONST_OWNER}))
    assert len(problems) == 1
    assert "wrong.log" in problems[0]
    assert "unit-a" in problems[0]


def test_factory_line_is_flagged_as_unverifiable():
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_FACTORY}))
    # a factory hides the path from the construction site: the one
    # cannot-verify wording; its return construction and the TEST's owner
    # are checked, plus one owner in each of ut/b.c++ and ut/c.c++
    assert len(problems) == 1
    assert "cannot verify" in problems[0]
    assert "an expression" in problems[0]
    assert owners == 4


def test_default_argument_is_flagged():
    src = ("unit_log_file make(const char *p = \"wrong-name.log\");\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r(\"unit-a.log\");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    # the wording, never the echoed literal: the wrong-name net lives with
    # the constant-based tests
    assert len(problems) == 1
    assert "cannot verify" in problems[0]
    assert "an expression" in problems[0]


def test_resolved_wrong_constant_is_named():
    src = ("const char kWrong[] = \"wrong-name.log\";\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r(kWrong);\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    # this problem carries the literal only when the constant resolved
    assert len(problems) == 1
    assert "not named after the unit" in problems[0]
    assert "wrong-name.log" in problems[0]


@pytest.mark.parametrize("first_value,second_value", (
    ("wrong-name.log", "unit-a.log"),
    ("unit-a.log", "wrong-name.log"),
))
def test_ambiguous_path_constant_is_flagged(first_value, second_value):
    src = ('const char kP[] = "' + first_value + '";\n'
           'const char kP[] = "' + second_value + '";\n'
           'TEST(suite_a, x) {\n'
           '  unit_log_file r(kP);\n'
           '}\n')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "defined 2 times" in problems[0]
    assert "unambiguous" in problems[0]


def test_two_scopes_are_also_ambiguous():
    src = ("namespace good {\n"
           "const char kPath[] = \"unit-a.log\";\n"
           "}\n"
           "namespace other {\n"
           "const char kPath[] = \"unit-a.log\";\n"
           "}\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r(good::kPath);\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    # scope-aware resolution is the complexity the cure rules out:
    # ambiguity is loud, never silently wrong
    assert len(problems) == 1
    assert "defined 2 times" in problems[0]


def test_adjacent_literals_and_leading_colons_are_accepted():
    src = ('const char kRecord[] = "unit-a.log";\n'
           'TEST(suite_a, x) {\n'
           '  unit_log_file r("unit-a" ".log");\n'
           '  unit_log_file q(::kRecord);\n'
           '}\n')
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert owners == 4


def test_owner_alias_is_out_of_scope():
    using_alias = ("using record_t = unit_log_file;\n"
                   "record_t r(\"wrong-name.log\");\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": using_alias}))
    # a construction through a using alias is silently unseen
    assert problems == []
    assert owners == 2  # only ut/b.c++ and ut/c.c++ carry owners
    typedef_alias = ("typedef unit_log_file record_t;\n"
                     "record_t r(\"wrong-name.log\");\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": typedef_alias}))
    assert problems == []
    assert owners == 2


def test_parameter_declarations_are_out_of_scope():
    # neither declaration can compile today - the copy constructor is
    # deleted - but the lint states its own scope, it does not inherit it
    # from the compiler; the file carries a resolvable owner, so the
    # declarations are exercised against a real skip decision and the
    # test fails if either ever produces a finding
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r(\"unit-a.log\");\n"
           "}\n"
           "void f(unit_log_file r);\n"
           "void f(unit_log_file &&r);\n"
           "void f(unit_log_file r, int n);\n")
    cmake = ("add_gtest_merged(t_x SOURCES ut/a.c++)\n"
             "add_gtest_unit(t_x unit-a SUITE suite_a)\n")
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, {"ut/a.c++": src})
        problems, owners, sources = cta.check_log_file_naming(root)
    assert problems == []
    assert (owners, sources) == (1, 1)


def test_comma_separated_line_indexes_its_first_declarator():
    good = ('const char kP[] = "unit-a.log", kQ[] = "x.log";\n'
            'TEST(suite_a, x) {\n'
            '  unit_log_file r(kP);\n'
            '}\n')
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": good}))
    assert problems == []
    assert owners == 3
    bad = good.replace('kP[] = "unit-a.log"', 'kP[] = "wrong-name.log"')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": bad}))
    assert len(problems) == 1
    assert "wrong-name.log" in problems[0]
    second = good.replace('r(kP)', 'r(kQ)')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": second}))
    # the documented limit: only the first declarator of the line is
    # indexed, the second reports the resolution finding
    assert len(problems) == 1
    assert "an identifier `kQ` that names no char constant" in problems[0]


def test_raw_string_phantom_is_not_indexed():
    phantom = ('auto s = R"x(const char kP[] = "unit-a.log";)x";\n'
               'TEST(suite_a, x) {\n'
               '  unit_log_file r(kP);\n'
               '}\n')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": phantom}))
    # the raw-string approximation closes the phantom at its first inner
    # quote: the match starts inside a span and is not indexed
    assert len(problems) == 1
    assert "an identifier `kP` that names no char constant" in problems[0]
    wrong = phantom.replace("unit-a.log", "wrong-name.log")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": wrong}))
    assert len(problems) == 1
    assert "an identifier `kP` that names no char constant" in problems[0]
    assert "wrong-name.log" not in problems[0]
    real = ('const char kP[] = "unit-a.log";\n'
            'auto s = R"x(const char kP[] = "unit-a.log";)x";\n'
            'TEST(suite_a, x) {\n'
            '  unit_log_file r(kP);\n'
            '}\n')
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": real}))
    # the phantom beside a real kP: the real value resolves, no ambiguity
    assert problems == []
    assert owners == 3


def test_unbalanced_parens_do_not_desync():
    # the desync shapes of a global depth counter: the statement-local
    # back-scan contains the damage at the nearest statement boundary
    broken_paren = ("#if 0\n"
                    "void broken( { }\n"
                    "#endif\n"
                    "const char kGood[] = \"unit-a.log\";\n"
                    "TEST(suite_a, x) {\n"
                    "  unit_log_file r(kGood);\n"
                    "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": broken_paren}))
    assert problems == []
    open_if = ("#if 0\n"
               "if (a && b\n"
               "#endif\n"
               "void helper() { }\n"
               "const char kGood[] = \"unit-a.log\";\n"
               "TEST(suite_a, x) {\n"
               "  unit_log_file r(kGood);\n"
               "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": open_if}))
    # the unmatched ( is contained by the helper's boundary - a constant
    # before any boundary would stay unindexed (the documented limit)
    assert problems == []
    macro = ("#define LOG_IT(msg) \\\n"
             "  fprintf(stderr, \"(%s)\\n\", (msg))\n"
             "const char kGood[] = \"unit-a.log\";\n"
             "TEST(suite_a, x) {\n"
             "  unit_log_file r(kGood);\n"
             "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": macro}))
    # the quoted paren of the macro sits inside a span and does not count
    assert problems == []
    stray = ("#endif)\n"
             "void run_case(const char *name = \"unit-a.log\") {\n"
             "  (void)name;\n"
             "}\n"
             "TEST(suite_a, x) {\n"
             "  unit_log_file r(name);\n"
             "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": stray}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]


def test_stray_close_parens_are_not_a_context():
    # a stray `)` raises the count and never lowers it: it is not this
    # statement's context, and the constants below the malformed
    # directives resolve
    fn_tail = ("#if 0 fn(a, b))\n"
               "const char kP[] = \"unit-a.log\";\n"
               "TEST(suite_a, x) {\n"
               "  unit_log_file r(kP);\n"
               "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": fn_tail}))
    assert problems == []
    macro_tail = ("#define CLOSE(x) f(x))\n"
                  "const char kP[] = \"unit-a.log\";\n"
                  "TEST(suite_a, x) {\n"
                  "  unit_log_file r(kP);\n"
                  "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": macro_tail}))
    assert problems == []


def test_odd_quote_raw_literal_loses_the_constants_that_follow():
    # the parity limit: the odd inner quote makes the last span run to
    # the end of the file, and the constant that follows starts inside
    # it - the documented outcome is the resolution finding
    src = ('auto s = R"(the " character)";\n'
           'const char kP[] = "unit-a.log";\n'
           'TEST(suite_a, x) {\n'
           '  unit_log_file r(kP);\n'
           '}\n')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "an identifier `kP` that names no char constant" in problems[0]


def test_function_pointer_declarator_is_flagged():
    owner = ("TEST(suite_a, x) {\n"
             "  unit_log_file r(\"unit-a.log\");\n"
             "}\n")
    standalone = owner + "unit_log_file (*cb)(int);\n"
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": standalone}))
    assert len(problems) == 1
    assert "cannot verify" in problems[0]
    assert "an expression `*cb`" in problems[0]
    parameter = owner + "void f(unit_log_file (*cb)(int));\n"
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": parameter}))
    assert len(problems) == 1
    assert "cannot verify" in problems[0]
    assert "an expression `*cb`" in problems[0]


def test_second_declarator_is_a_known_hole():
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file a(\"unit-a.log\"), b(\"wrong.log\");\n"
           "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    # the known hole: only the first declarator of one line is seen, the
    # second is neither seen nor flagged (documented in the lint's
    # docstring)
    assert problems == []
    assert owners == 3


def test_namespaced_constant_resolves_by_its_last_segment():
    good = ("namespace ns {\n"
            "const char *const kPath = \"unit-a.log\";\n"
            "}\n"
            "TEST(suite_a, x) {\n"
            "  unit_log_file r(ns::kPath);\n"
            "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": good}))
    assert problems == []
    assert owners == 3
    bad = good.replace("unit-a.log", "wrong-name.log")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": bad}))
    assert len(problems) == 1
    assert "wrong-name.log" in problems[0]


def test_out_of_class_constant_resolves_by_its_terminal_segment():
    good = ("struct fixture {\n"
            "  static const char kPath[];\n"
            "};\n"
            "const char fixture::kPath[] = \"unit-a.log\";\n"
            "TEST(suite_a, x) {\n"
            "  unit_log_file r(fixture::kPath);\n"
            "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": good}))
    # the qualified definition is keyed by its terminal segment, like the
    # use site
    assert problems == []
    assert owners == 3
    bad = good.replace("= \"unit-a.log\"", "= \"wrong-name.log\"")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": bad}))
    assert len(problems) == 1
    assert "wrong-name.log" in problems[0]


def test_parameter_default_is_not_a_constant():
    # a parameter default is a runtime path, not a constant definition:
    # the resolution finding for r(name), with a correct and a wrong
    # default alike - never a resolved-value message
    correct = ("void run_case(const char *name = \"unit-a.log\") {\n"
               "  unit_log_file r(name);\n"
               "}\n"
               "TEST(suite_a, x) {\n"
               "  unit_log_file r(\"unit-a.log\");\n"
               "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": correct}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]
    wrong = ("void run_case(const char *name = \"wrong-name.log\") {\n"
             "  unit_log_file r(name);\n"
             "}\n"
             "TEST(suite_a, x) {\n"
             "  unit_log_file r(\"unit-a.log\");\n"
             "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": wrong}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]
    # the default lives in an unrelated helper, the owner only in a TEST:
    # it must not resolve a call site elsewhere
    isolated = ("void run_case(const char *name = \"wrong-name.log\") {\n"
                "  (void)name;\n"
                "}\n"
                "TEST(suite_a, x) {\n"
                "  unit_log_file r(name);\n"
                "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": isolated}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]
    assert "wrong-name.log" not in problems[0]
    multi = ("void f(int n, const char *name = \"unit-a.log\") {\n"
             "  (void)n;\n"
             "  (void)name;\n"
             "}\n"
             "TEST(suite_a, x) {\n"
             "  unit_log_file r(name);\n"
             "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": multi}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]


@pytest.mark.parametrize("fmt_default", ("{}", "; ", "%s", "%s;%s"))
def test_boundary_characters_inside_a_default_are_not_a_boundary(fmt_default):
    # the statement boundary is searched outside the quoted spans: the
    # `;`/`{`/`}` inside an earlier parameter's string default ends
    # nothing, and the path default stays unresolved
    src = ('void f(const char *fmt = "' + fmt_default + '", '
           'const char *name = "unit-a.log") {\n'
           '  (void)fmt;\n'
           '  (void)name;\n'
           '}\n'
           'TEST(suite_a, x) {\n'
           '  unit_log_file r(name);\n'
           '}\n')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "an identifier `name` that names no char constant" in problems[0]


def test_comma_inside_the_literal_does_not_cut_the_argument():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_COMMA_DIR}))
    assert len(problems) == 1
    assert "directory part" in problems[0]


def test_char_literal_quote_does_not_break_the_argument_scan():
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r(pick('" + '"' + "') + \"x.log\");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "concatenation" in problems[0]


def test_ctor_initializer_is_unseen_and_brace_member_is_matched():
    ctor_init = ("struct F {\n"
                 "  unit_log_file rec;\n"
                 "  F() : rec(\"wrong.log\") {}\n"
                 "};\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": ctor_init}))
    # the ctor-initializer-list spelling is silently unseen
    assert problems == []
    brace_member = ("struct F {\n"
                    "  unit_log_file rec{\"wrong.log\"};\n"
                    "};\n"
                    "TEST(suite_a, x) {\n"
                    "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": brace_member}))
    # the brace default-member-initializer is matched and flagged
    assert len(problems) == 1
    assert "wrong.log" in problems[0]


def test_merged_keyword_ends_the_sources_list():
    cmake = ("add_gtest_merged(t_x SOURCES ut/a.c++ LIBRARY mdbx-static)\n"
             "add_gtest_unit(t_x unit-a SUITE suite_a)\n")
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, cmake, {"ut/a.c++": A_OK})
        index = cta.registration_index(root)
        assert index[3] == []
        # the keyword did not become a source to open
        assert [rel for _, rel in index[1]["t_x"]] == ["ut/a.c++"]
        assert cta.check_merged_suites(index) == []


def test_block_commented_owner_is_ignored():
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_BLOCK_COMMENT}))
    assert problems == []
    assert all("some-other.log" not in p for p in problems)
    assert owners == 3  # only the live owner of ut/a.c++ counts


def test_char_literal_quote_keeps_comment_recognition():
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": A_CHAR_QUOTE}))
    assert problems == []
    assert all("bogus.log" not in p for p in problems)


def test_lookalike_selftest_name_is_linted():
    # a lookalike name is registered and linted like any other source
    cmake = ("add_gtest_merged(t_x SOURCES ut/a.c++ ut/b.c++ ut/real-selftest.c++)\n"
             "add_gtest_unit(t_x unit-a SUITE suite_a)\n"
             "add_gtest_unit(t_x unit-b SUITE suite_b)\n"
             "add_ut(unit-c SOURCE ut/c.c++)\n")
    lookalike = ("TEST(suite_a, x) {\n"
                 "  unit_log_file r(\"totally-unrelated.log\");\n"
                 "}\n")
    problems, _, _ = _lint(cmake=cmake, sources=dict(SRC_OK, **{"ut/real-selftest.c++": lookalike}))
    assert len(problems) == 1
    assert "totally-unrelated.log" in problems[0]


def test_keyword_ends_the_source_list():
    cmake = CM_BASE.replace("add_ut(unit-c SOURCE ut/c.c++)",
                            "add_ut(unit-c SOURCE ut/c.c++ LIBRARY mdbx-static)")
    sources = dict(SRC_OK, **{"ut/d.c++": D_BAD})
    problems, _, _ = _lint(cmake=cmake, sources=sources)
    # ut/d.c++ is not registered to unit-c: its owner's unit cannot be
    # resolved, reported once with the summary line
    assert len(problems) == 2
    assert "cannot be resolved" in problems[0]
    assert "skipped without" in problems[1]
    # ut/c.c++ itself is still registered and clean
    assert all("ut/c.c++" not in p for p in problems)
    index = _index(cmake=cmake, sources=sources)
    units_by_source = index[0]
    # the LIBRARY keyword and its value did not become source registrations
    assert not any(k.endswith("LIBRARY") or k.endswith("mdbx-static")
                   for k in units_by_source)
    assert not any(k.endswith("ut/d.c++") for k in units_by_source)


def test_quoted_source_is_registered_and_linted():
    # the quoted path is the normal add_ut() style of the issues
    # registrations: registered like a bare one, its LABELS value is not
    cmake = CM_BASE.replace("add_ut(unit-c SOURCE ut/c.c++)",
                            'add_ut(unit-c SOURCE "ut/c.c++" LABELS "ut;x")')
    c_wrong = ("TEST(unit_c, x) {\n"
               "  unit_log_file r(\"wrong-name.log\");\n"
               "}\n")
    sources = dict(SRC_OK, **{"ut/c.c++": c_wrong})
    problems, _, _ = _lint(cmake=cmake, sources=sources)
    # the wrong record name of the quoted source is flagged against unit-c
    assert len(problems) == 1
    assert "wrong-name.log" in problems[0]
    assert "unit-c" in problems[0]
    # the source is registered: no unresolved-source report for it
    assert all("cannot be resolved" not in p for p in problems)
    index = _index(cmake=cmake, sources=sources)
    units_by_source = index[0]
    assert any(k.endswith("ut/c.c++") and v == "unit-c"
               for k, v in units_by_source.items())
    assert not any("ut;x" in k for k in units_by_source)


# The rule admits only a plain literal and an unambiguous char constant of
# the source: every other argument of a recognized construction gets the
# cannot-verify wording, and the table pins a row per spelling; an
# identifier that names no char constant of the source is reported as a
# resolution finding. The rows run in both contexts: a factory line and a
# TEST body must produce the same message - the second context proves the
# message does not depend on the context, and nine rows (the type-bearing
# spellings) are declarations in both.
FLAGGED_ARGUMENTS = (
    "*ptr",
    "&buf[0]",
    "(const char *)buf",
    "static_cast<const char *>(buf)",
    'use_alt == 1 ? "unit-a.log" : "other.log"',
    "cfg.path",
    'dir + "unit-a.log"',
    'std::string("x").c_str()',
    "int flags",
    "std::string s",
    "void",
    'const char *p = "unit-a.log"',
    "",
    "std::string &&name",
    "const char **argv",
    "std::pair<int, int> p",
    "enum class Mode m",
    'p = "wrong-name.log"',
    "a * b",
    "a & b",
    "a = b",
)
MESSAGE_BY_ARGUMENT = {
    "*ptr": "cannot verify: an expression",
    "&buf[0]": "cannot verify: an expression",
    "(const char *)buf": "cannot verify: a call expression",
    "static_cast<const char *>(buf)": "cannot verify: a call expression",
    'use_alt == 1 ? "unit-a.log" : "other.log"': "cannot verify: an expression",
    "cfg.path": "cannot verify: an expression",
    'dir + "unit-a.log"': "cannot verify: a concatenation",
    'std::string("x").c_str()': "cannot verify: a c_str() call",
    "int flags": "cannot verify: an expression",
    "std::string s": "cannot verify: a std::string temporary",
    "void": "an identifier",
    'const char *p = "unit-a.log"': "cannot verify: an expression",
    "": "cannot verify: no argument",
    "std::string &&name": "cannot verify: a std::string temporary",
    "const char **argv": "cannot verify: an expression",
    "std::pair<int, int> p": "cannot verify: a call expression",
    "enum class Mode m": "cannot verify: an expression",
    'p = "wrong-name.log"': "cannot verify: an expression",
    "a * b": "cannot verify: an expression",
    "a & b": "cannot verify: an expression",
    "a = b": "cannot verify: an expression",
}


def _factory_source(argument):
    """A source whose make() line reads to the lint as a construction of
    `argument`; the real owner inside the TEST keeps the unit resolvable."""
    return ("TEST(suite_a, x) {\n"
            "  unit_log_file r(\"unit-a.log\");\n"
            "}\n"
            "unit_log_file make(" + argument + ");\n")


def _construction_source(argument):
    """A source whose TEST body carries the construction of `argument`."""
    return ("TEST(suite_a, x) {\n"
            "  unit_log_file r(" + argument + ");\n"
            "}\n")


@pytest.mark.parametrize("argument", FLAGGED_ARGUMENTS)
def test_unaccepted_argument_in_a_factory_line_is_flagged(argument):
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": _factory_source(argument)}))
    assert len(problems) == 1
    assert MESSAGE_BY_ARGUMENT[argument] in problems[0]


@pytest.mark.parametrize("argument", FLAGGED_ARGUMENTS)
def test_unaccepted_argument_at_a_construction_site_is_flagged(argument):
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": _construction_source(argument)}))
    assert len(problems) == 1
    assert MESSAGE_BY_ARGUMENT[argument] in problems[0]


def test_real_tree_is_clean_without_arguments():
    # the count is the lint's coverage statement: growing the corpus grows
    # this tripwire deliberately
    problems, owners, sources = cta.check_log_file_naming()
    assert problems == []
    assert (owners, sources) == (15, 4)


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
