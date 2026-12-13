"""Tests of the record-owner lint (check_log_file_naming() and
check_unit_name_export() of tests/ci/check-testing-api.py - tests/AGENTS.md,
"Per-operation logging goes to a file"): outside the failure-path selftest
every unit_log_file / unit_engine_logger construction must take NO argument
- the record name is derived from MDBX_TST_UNIT_NAME, which the unit's ctest
entry exports, so an explicit argument is a violation naming the mechanics;
the export itself is pinned in cmake/testing.cmake and the ENVIRONMENT
chain's APPEND contract in the tests' registrations. A synthetic tree in a
temporary directory pins the rule end to end: the accepted default spellings
(the plain declaration, the `const` declarator, the empty-brace init and
the copy-init `= {}` form); the flagged explicit arguments (one wording for
every shape, inside a TEST and at file scope alike, a factory line and a
function-pointer declarator included); the declaration anchor (an
inheritance base clause and the empty-`()` function declaration are clean,
a parameter declaration is out of scope); the documented holes (seven
spellings the anchor deliberately does not see, pinned clean); the
non-construction mentions and the declaration spellings that stay out of
scope; the comment and string masking; the exact basename of the selftest
exemption; the merged-binary registration index; the owner/source counting
of the real tree.
The cases, named for the check at the bottom of this file:
test_ok_sources_pass, test_explicit_argument_in_a_test_body_is_flagged,
test_explicit_argument_at_file_scope_is_flagged,
test_brace_initializer_with_argument_is_flagged,
test_copy_init_default_form_is_clean,
test_copy_init_brace_argument_is_flagged,
test_copy_init_expression_initializer_is_flagged,
test_assignment_form_is_flagged, test_factory_line_is_flagged,
test_function_pointer_declarator_is_flagged,
test_const_construction_with_argument_is_flagged,
test_inheritance_clause_is_clean,
test_line_start_is_a_statement_boundary,
test_specifier_prefixes_are_anchored,
test_directive_lines_are_transparent, test_comparison_is_a_limit,
test_empty_parens_function_declaration_is_clean,
test_documented_holes_are_clean, test_non_construction_mentions_are_clean,
test_string_quoting_a_construction_is_flagged,
test_two_owners_in_one_source_counted,
test_owner_alias_declaration_is_counted_and_construction_is_unseen,
test_parameter_declarations_are_out_of_scope,
test_ctor_initializer_is_unseen_and_brace_member_is_matched,
test_second_declarator_is_a_known_hole, test_default_argument_is_flagged,
test_selftest_is_exempt, test_lookalike_selftest_name_is_linted,
test_block_commented_owner_is_ignored,
test_char_literal_quote_keeps_comment_recognition,
test_merged_keyword_ends_the_sources_list,
test_keyword_ends_the_source_list, test_quoted_source_is_registered,
test_unit_name_export_is_pinned, test_unit_name_export_mutations_are_flagged,
test_real_tree_is_clean_without_arguments, test_header_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_testing_api.py -q"""

import importlib.util
import os
import re
import pytest
import tempfile

_HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_testing_api_under_test", os.path.join(_HERE, "check-testing-api.py"))
cta = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cta)

# The registrations mirror the real layouts: a merged binary whose units are
# bound by SUITE, and a plain add_ut() whose source is bound directly. The
# record-owner check reads no registrations; the merged-binary part pins the
# SUITE index that check_merged_suites() consumes.
CM_BASE = """
add_gtest_merged(t_x SOURCES
    ut/a.c++ ut/b.c++)
add_gtest_unit(t_x unit-a SUITE suite_a)
add_gtest_unit(t_x unit-b SUITE suite_b)
add_ut(unit-c SOURCE ut/c.c++)
"""

# The three accepted default spellings, one per source.
A_OK = ("TEST(suite_a, x) {\n"
        "  unit_log_file r;\n"
        "}\n")
B_OK = ("TEST(suite_b, x) {\n"
        "  unit_log_file r{};\n"
        "}\n")
C_OK = ("TEST(unit_c, x) {\n"
        "  unit_log_file const r;\n"
        "}\n")
SELFTEST = ("TEST(selftest_suite, x) {\n"
            "  unit_log_file r(\"totally-unrelated.log\");\n"
            "}\n")

SRC_OK = {"ut/a.c++": A_OK, "ut/b.c++": B_OK, "ut/c.c++": C_OK}

# The rule admits no argument at all: every shape of an explicit argument
# gets the same one wording naming the mechanics - a literal, a constant of
# the source, an expression, a declaration-like argument - and the wording
# does not depend on the context (the TEST body and the file scope produce
# the same message). The empty argument list is not here: it is the
# most-vexing-parse function declaration, never a construction (pinned
# clean by test_empty_parens_function_declaration_is_clean).
FLAGGED_ARGUMENTS = (
    '"unit-a.log"',
    "kPath",
    'dir + "unit-a.log"',
    'std::string("x").c_str()',
    "int flags",
)
MESSAGE = ("a record-owner spelling the mechanics do not accept: an argument list - "
           "the record name comes from the unit registration")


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


@pytest.mark.parametrize("argument", FLAGGED_ARGUMENTS)
def test_explicit_argument_in_a_test_body_is_flagged(argument):
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r(" + argument + ");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


@pytest.mark.parametrize("argument", FLAGGED_ARGUMENTS)
def test_explicit_argument_at_file_scope_is_flagged(argument):
    # the file-scope owner is the mechanics-measure shape: the spelling is
    # flagged the same way as inside a TEST
    src = "unit_log_file r(" + argument + ");\n"
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


def test_brace_initializer_with_argument_is_flagged():
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r{\"wrong.log\"};\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "a non-empty brace initializer" in problems[0]
    assert "the record name comes from the unit registration" in problems[0]


def test_copy_init_default_form_is_clean():
    # `= {}` is the default construction in the copy-init spelling, like
    # the plain `{}`; the realistic empty-`()` spelling - the function
    # declaration - is pinned by
    # test_empty_parens_function_declaration_is_clean
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r = {};\n"
           "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_copy_init_expression_initializer_is_flagged():
    # the copy-init accepts only the empty-brace initializer: any other
    # non-`(` one - the declared-only factory included - can only be an
    # elided temporary whose construction site is what the rule forbids
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r = make_record(\"hardcoded.log\");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "an initializer without braces" in problems[0]
    assert "the record name comes from the unit registration" in problems[0]


def test_copy_init_brace_argument_is_flagged():
    # `= {"hardcoded.log"}` is the same violation as the direct brace init
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r = {\"hardcoded.log\"};\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert "a non-empty brace initializer" in problems[0]
    assert "the record name comes from the unit registration" in problems[0]


def test_assignment_form_is_flagged():
    # the assignment/factory temporary spelling dies with the argument-taking
    # rule: the owner name needs no declarator to be matched
    src = ("TEST(suite_a, x) {\n"
           "  auto r = unit_log_file(\"wrong.log\");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


def test_factory_line_is_flagged():
    # a factory hides the path from the construction site and is the
    # anti-pattern the rule forbids: its declaration (an argument list after
    # the owner name) is flagged. The return construction is an expression,
    # not a declaration position - the anchor leaves it unseen; the
    # factory's declaration line is what carries the finding.
    src = ("unit_log_file make(const char *path) {\n"
           "  return unit_log_file(\"unit-a.log\");\n"
           "}\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r;\n"
           "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]
    assert owners == 3  # the TEST's own default construction, plus b and c


def test_function_pointer_declarator_is_flagged():
    # `unit_log_file (*cb)(int);` is an argument list after an owner name to
    # the textual lint - the same one wording, never a silent skip; a
    # function-pointer PARAMETER is a declaration position of another
    # function and stays out of scope
    owner = ("TEST(suite_a, x) {\n"
             "  unit_log_file r;\n"
             "}\n")
    standalone = owner + "unit_log_file (*cb)(int);\n"
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": standalone}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]
    parameter = owner + "void f(unit_log_file (*cb)(int));\n"
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": parameter}))
    assert problems == []


def test_const_construction_with_argument_is_flagged():
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file const r(\"wrong.log\");\n"
           "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


def test_inheritance_clause_is_clean():
    # the inheritance base is not a construction: neither the keyword form
    # nor the bare-colon one may match (the `:` anchors an access specifier
    # only), and the class body's `{` is not an initializer
    public_base = ("struct F : public unit_log_file { int n = 0; };\n"
                   "TEST(suite_a, x) {\n"
                   "  unit_log_file r;\n"
                   "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": public_base}))
    assert problems == []
    assert (owners, sources) == (3, 3)
    bare_colon = public_base.replace(" : public unit_log_file", " : unit_log_file")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": bare_colon}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_line_start_is_a_statement_boundary():
    # a line start is a boundary only after a statement: the wrapped base
    # list's continuation line is a continuation, never a start - with and
    # without the `public` keyword; a genuine statement at a line start and
    # the wrapped copy-init's `= {}` stay counted
    wrapped_public = ("struct fixture : public ::testing::Test,\n"
                      "                 unit_log_file { int member = 0; };\n"
                      "TEST(suite_a, x) {\n"
                      "  unit_log_file r;\n"
                      "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": wrapped_public}))
    assert problems == []
    assert (owners, sources) == (3, 3)
    wrapped_plain = wrapped_public.replace(": public ::testing::Test", ": ::testing::Test")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": wrapped_plain}))
    assert problems == []
    assert (owners, sources) == (3, 3)
    wrapped_init = ("TEST(suite_a, x) {\n"
                    "  unit_log_file r =\n"
                    "      {};\n"
                    "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": wrapped_init}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_specifier_prefixes_are_anchored():
    # the declaration-specifier chain anchors like a preceder: the prefixed
    # default forms are counted, the prefixed explicit arguments flagged;
    # both `const` spellings count - the leading prefix and the trailing
    # declarator
    # static/const/extern/inline only - every row is valid C++; the
    # constexpr/mutable locals of the earlier pin were invalid code
    counted = ("extern unit_log_file e;\n"
               "inline unit_log_file i;\n"
               "TEST(suite_a, x) {\n"
               "  static unit_log_file r;\n"
               "  const unit_log_file q;\n"
               "  unit_log_file const s;\n"
               "  thread_local unit_log_file t;\n"
               "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": counted}))
    assert problems == []
    assert (owners, sources) == (8, 3)
    flagged = ("extern unit_log_file e(\"p.log\");\n"
               "inline unit_log_file i(\"p.log\");\n"
               "TEST(suite_a, x) {\n"
               "  static unit_log_file r(\"p.log\");\n"
               "  const unit_log_file q(\"p.log\");\n"
               "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": flagged}))
    assert len(problems) == 4
    assert all(MESSAGE in p for p in problems)


DIRECTIVE_LINES = (
    "#if defined(X)\n#endif\n",
    "#else\n",
    "#define SOMETHING\n",
    '#include "some-header.h++"\n',
    "#pragma once\n",
    "#define CHK(x) \\\n    do_something()\n",
    "#if defined(A) && \\\n    defined(B)\n",
)


@pytest.mark.parametrize("directive", DIRECTIVE_LINES)
def test_directive_lines_are_transparent(directive):
    # a preprocessor line is transparent to the boundary search: the
    # statement below it is anchored like any other statement - the
    # default construction counted (the directive must not leave it
    # uncounted), the explicit path flagged
    counted = directive + "unit_log_file r;\n"
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": counted}))
    assert problems == []
    assert (owners, sources) == (3, 3)
    flagged = directive + 'unit_log_file r("p.log");\n'
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": flagged}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]
    indented = ("TEST(suite_a, x) {\n"
                + directive.replace("#", "  #")
                + "  unit_log_file r;\n"
                "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": indented}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_comparison_is_a_limit():
    # `a == unit_log_file("p")` is unseen: a lone `=` is the copy-init
    # preceder, the tail of `==` is not - no operator== exists today, the
    # documented limit (a future operator== makes the row live); the mirror
    # shape (the owner token followed by `==`) is unseen by the same guard
    src = ("TEST(suite_a, x) {\n"
           "  bool b = a == unit_log_file(\"p\");\n"
           "  unit_log_file == c;\n"
           "  unit_log_file r;\n"
           "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_documented_holes_are_clean():
    # the anchor's documented holes: the spellings master's lint flagged
    # and this one deliberately does not see - every previous widening of
    # this anchor introduced a new false-positive or false-negative class,
    # so these holes are documented instead (the docstring and
    # tests/AGENTS.md name them) and pinned clean, never silently wrong
    holes = ("struct B : ::testing::Test {\n"
             "  static unit_log_file *factory() { return new unit_log_file(\"x.log\"); }\n"
             "  void pass() { take(unit_log_file(\"x.log\")); }\n"
             "  [[maybe_unused]] unit_log_file attr(\"x.log\");\n"
             "  auto lambda = [] { return unit_log_file(\"x.log\"); };\n"
             "  auto made = std::make_unique<unit_log_file>(\"x.log\");\n"
             "};\n"
             "#define REC(name) unit_log_file name(\"x.log\")\n"
             "TEST(suite_a, x) {\n"
             "  int x = 1;\n"
             "  switch (x) {\n"
             "  case 1:\n"
             "    unit_log_file case_owner(\"x.log\");\n"
             "    break;\n"
             "  }\n"
             "retry:\n"
             "  unit_log_file label_owner(\"x.log\");\n"
             "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": holes}))
    assert problems == []
    # every hole matches the owner regex (make_unique alone never does: the
    # owner token is a template argument) and is dropped by the anchor
    assert (owners, sources) == (2, 3)


def test_string_quoting_a_construction_is_flagged():
    # a string that quotes a construction spelling is flagged when the
    # quoted spelling sits at a declaration-shaped position: the lint has
    # no literal awareness (a plain string mention of the type is unseen)
    src = ('TEST(suite_a, x) {\n'
           '  fprintf(stderr, "x; unit_log_file r(path); y");\n'
           '  unit_log_file r;\n'
           '}\n')
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


def test_empty_parens_function_declaration_is_clean():
    # `unit_log_file f();` declares a function (the most-vexing-parse), it
    # is never a construction: clean, and not counted as an owner - while
    # the source still counts, for the spelling was seen
    src = ("unit_log_file f();\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r;\n"
           "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert (owners, sources) == (3, 3)


def test_non_construction_mentions_are_clean():
    # the string mention, the static access, the sizeof, the pointer and the
    # reference declarations match no accepted or flagged spelling
    src = ("TEST(suite_a, x) {\n"
           "  fprintf(stderr, \"unit_log_file is broken\");\n"
           "  unit_log_file::opened_paths();\n"
           "  (void)sizeof(unit_log_file);\n"
           "  for (unit_log_file r = make(); false;)\n"
           "    break;\n"
           "  if (unit_log_file r2 = make(); false)\n"
           "    (void)r2;\n"
           "  optional<unit_log_file>::emplace(\"path\");\n"
           "}\n"
           "static void take(const unit_log_file &r);\n"
           "unit_log_file *p;\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    # the for/if-init declarations and the emplace-style call are among the
    # documented holes: unseen, and pinned here so the docstring's
    # "each pinned clean" claim stays true
    assert problems == []


def test_two_owners_in_one_source_counted():
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file first;\n"
           "  unit_log_file second;\n"
           "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert owners == 4  # two in ut/a.c++, one in each of ut/b.c++, ut/c.c++
    assert sources == 3


def test_owner_alias_declaration_is_counted_and_construction_is_unseen():
    # a construction through a using/typedef alias of the owner is silently
    # unseen. The using-alias DECLARATION itself reads as a default
    # construction and is counted as one - the `=` anchor of the rule; a
    # typedef declaration is not a construction position for the anchor and
    # is unseen, like any expression spelling
    using_alias = ("using record_t = unit_log_file;\n"
                   "record_t r(\"wrong-name.log\");\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": using_alias}))
    assert problems == []
    assert owners == 3  # ut/b.c++, ut/c.c++ and the using-alias declaration
    typedef_alias = ("typedef unit_log_file record_t;\n"
                     "record_t r(\"wrong-name.log\");\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": typedef_alias}))
    assert problems == []
    assert owners == 2  # the typedef declaration is unseen, like b and c only


def test_parameter_declarations_are_out_of_scope():
    # neither declaration can compile today - the copy constructor is
    # deleted - but the lint states its own scope, it does not inherit it
    # from the compiler; the file carries a resolvable owner, so the
    # declarations are exercised against a real skip decision and the
    # test fails if either ever produces a finding
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file r;\n"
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


def test_ctor_initializer_is_unseen_and_brace_member_is_matched():
    # the member declaration of a default-constructed owner is the accepted
    # plain spelling; the ctor-initializer-list spelling of an explicit path
    # is silently unseen (the documented out-of-scope), while the brace
    # member initializer with an argument is matched and flagged
    ctor_init = ("struct F {\n"
                 "  unit_log_file rec;\n"
                 "  F() : rec(\"wrong.log\") {}\n"
                 "};\n"
                 "TEST(suite_a, x) {\n"
                 "  unit_log_file r;\n"
                 "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": ctor_init}))
    assert problems == []
    assert owners == 4  # the member declaration and the TEST's owner count
    brace_member = ("struct F {\n"
                    "  unit_log_file rec{\"wrong.log\"};\n"
                    "};\n"
                    "TEST(suite_a, x) {\n"
                    "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": brace_member}))
    assert len(problems) == 1
    assert "a non-empty brace initializer" in problems[0]


def test_second_declarator_is_a_known_hole():
    # the known hole (adapted from the constant-era pin): a multi-declarator
    # line is matched by its FIRST declarator only, and a comma after the
    # declarator is not an opener - so the second declarator's explicit
    # path is neither seen nor flagged while its file would be written
    # (documented in the lint's docstring)
    src = ("TEST(suite_a, x) {\n"
           "  unit_log_file a, b(\"wrong.log\");\n"
           "}\n")
    problems, owners, sources = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert (owners, sources) == (2, 2)
    # the first declarator with an argument IS seen and flagged; the second
    # stays unseen behind it
    first_flagged = ("TEST(suite_a, x) {\n"
                     "  unit_log_file a(\"unit-a.log\"), b(\"wrong.log\");\n"
                     "}\n")
    problems, _, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": first_flagged}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]


def test_default_argument_is_flagged():
    # a path default in a factory declaration is an explicit argument of a
    # recognized construction spelling (adapted from the constant-era pin)
    src = ("unit_log_file make(const char *p = \"wrong-name.log\");\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r;\n"
           "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert len(problems) == 1
    assert MESSAGE in problems[0]
    assert owners == 3  # the TEST's own default construction, plus b and c


def test_selftest_is_exempt():
    problems, owners, sources = _lint(sources=dict(SRC_OK,
                                                   **{"ut/log-file-selftest.c++": SELFTEST}))
    assert problems == []
    assert owners == 3  # the selftest is not counted
    assert sources == 3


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
    assert MESSAGE in problems[0]


def test_block_commented_owner_is_ignored():
    src = ("/* unit_log_file r(\"some-other.log\"); */\n"
           "TEST(suite_a, x) {\n"
           "  unit_log_file r;\n"
           "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert all("some-other.log" not in p for p in problems)
    assert owners == 3  # only the live owner of ut/a.c++ counts


def test_char_literal_quote_keeps_comment_recognition():
    # the `"` inside the character literal must not switch the // comment
    # recognition off: the commented-out owner with an argument stays masked
    src = ("TEST(suite_a, x) {\n"
           "  char q = '\"';\n"
           "  unit_log_file r; // unit_log_file z(\"bogus.log\")\n"
           "}\n")
    problems, owners, _ = _lint(sources=dict(SRC_OK, **{"ut/a.c++": src}))
    assert problems == []
    assert all("bogus.log" not in p for p in problems)
    assert owners == 3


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
    cmake = CM_BASE.replace("add_ut(unit-c SOURCE ut/c.c++)",
                            "add_ut(unit-c SOURCE ut/c.c++ LIBRARY mdbx-static)")
    sources = dict(SRC_OK, **{"ut/d.c++": "unit_log_file r(\"wrong.log\");\n"})
    index = _index(cmake=cmake, sources=sources)
    # the LIBRARY keyword and its value did not become source registrations
    registered = [rel for _, rel in index[0]["t_x"]]
    assert registered == ["ut/a.c++", "ut/b.c++"]
    # and the record-owner check needs no registration at all: the explicit
    # argument in ut/d.c++ is flagged regardless of any unit binding
    problems, _, _ = _lint(cmake=cmake, sources=sources)
    assert len(problems) == 1
    assert "ut" + os.sep + "d.c++" in problems[0]
    assert MESSAGE in problems[0]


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
    # the load-bearing export: both registering functions of
    # cmake/testing.cmake carry the MDBX_TST_UNIT_NAME APPEND, and no
    # caller in tests/**/CMakeLists.txt replaces the ENVIRONMENT chain
    assert cta.check_unit_name_export() == []


def test_unit_name_export_mutations_are_flagged():
    # both directions of the export pin: an append dropped from either
    # registering function, and a caller replacing the ENVIRONMENT chain
    # with a plain SET - each violation names its function
    repo_root = os.path.dirname(os.path.dirname(_HERE))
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
        assert len(parts) == 5
        with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
            f.write(parts[0] + parts[1] + parts[2] + "# the export dropped" + parts[4])
        problems = cta.check_unit_name_export(root)
        assert len(problems) == 1
        assert "function(add_gtest_unit)" in problems[0] and "does not export" in problems[0]
        # the SET forms of both call spellings: named by the spelling
        with open(os.path.join(root, "cmake", "testing.cmake"), "w") as f:
            f.write(testing)
        for setter in ('set_tests_properties(x PROPERTIES ENVIRONMENT "A=1")\n',
                       'set_property(TEST x PROPERTY ENVIRONMENT "A=1")\n',
                       'set_property(TEST x PROPERTY ENVIRONMENT_MODIFICATION "A=1")\n'):
            with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
                f.write("add_test(x some-binary)\n" + setter)
            problems = cta.check_unit_name_export(root)
            if "ENVIRONMENT_MODIFICATION" in setter:
                assert problems == []  # the property token is matched whole-word
            else:
                assert len(problems) == 1
                assert "without APPEND" in problems[0]
                assert ("set_tests_properties()" if "set_tests_properties" in setter
                        else "set_property(TEST ...)") in problems[0]
        # the same-tree control: an APPENDed caller is clean
        with open(os.path.join(root, "tests", "CMakeLists.txt"), "w") as f:
            f.write('set_property(TEST x APPEND PROPERTY ENVIRONMENT "A=1")\n')
        assert cta.check_unit_name_export(root) == []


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
