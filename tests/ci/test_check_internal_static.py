"""Tests of the internal-linkage lint (check_internal_static() of
tests/ci/check-internal-static.py - issue
https://github.com/Mithril-mine/libmdbx-devel/issues/753, tests/AGENTS.md,
"Un-hiding a function removes its `static`"): a function defined `static`
in a `src/**/*.c` file must have no `MDBX_INTERNAL` declaration under
`src/` - `MDBX_INTERNAL` is `static` in the amalgamated build and empty in
the per-source one, so the pair compiles the amalgamated form and breaks
the per-source one ("static declaration follows non-static declaration").
The clean shapes must stay clean: the correct un-hidden definition (no
`static`, `MDBX_INTERNAL`-prefixed or bare), the file-static helper no
header declares, the conditional-declaration idiom with its `static
inline` stub in the other branch (headers are not scanned for
definitions), the attribute macros that stand between the linkage keyword
and the name (paren-bearing MDBX_PRINTF_ARGS and __attribute__, paren-free
MDBX_MAYBE_UNUSED and friends), the multiline statements, the comments and
string literals a keyword may sit inside, the C23 digit separators that
open no literal state, the prefixed char literals (`L'x'`) that
open the char state, and the preprocessor-directive
lines (the `#define MDBX_INTERNAL static` of src/essentials.h) that must
not head a statement. The cases, named for the check at the bottom of this
file: test_clean_shapes_are_clean, test_static_behind_declaration_is_flagged,
test_static_inline_definition_is_flagged,
test_attribute_macros_do_not_hide_the_name,
test_multiline_statements_are_parsed, test_comments_and_literals_do_not_trigger,
test_c23_digit_separators_do_not_open_a_quote,
test_prefixed_char_literal_opens_the_char_state,
test_preprocessor_lines_do_not_head_statements,
test_report_names_every_declaration_site, test_main_exit_codes,
test_docstring_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_internal_static.py -q"""

import importlib.util
import os
import subprocess
import sys
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_internal_static_under_test", os.path.join(_here, "check-internal-static.py"))
cis = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cis)


def build_tree(root, files):
    """files are repo-relative POSIX paths under root."""
    for rel, text in files.items():
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text)


def _violations(root):
    return cis.check_internal_static(root)


# The clean shapes of the real tree, one per file: the declared un-hidden
# function defined non-static; a file-static helper nothing declares; the
# conditional-declaration idiom with its `static inline` stub; the
# MDBX_INTERNAL-prefixed definition form.
CLEAN_TREE = {
    "src/ok.h": ("MDBX_INTERNAL int plain(int v);\n"),
    "src/ok.c": ("int plain(int v) {\n"
                 "  return v;\n"
                 "}\n"),
    "src/lone.c": ("static int helper(void) {\n"
                   "  return 1;\n"
                   "}\n"),
    "src/stub.h": ("#if defined(NEED_IT)\n"
                   "MDBX_INTERNAL void maybe_fn(int a);\n"
                   "#else\n"
                   "MDBX_MAYBE_UNUSED static inline void maybe_fn(int a) {\n"
                   "  (void)a;\n"
                   "}\n"
                   "#endif\n"),
    "src/defn.c": ("MDBX_INTERNAL int exported_fn(int q) {\n"
                   "  return q;\n"
                   "}\n"),
}


def test_clean_shapes_are_clean():
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, CLEAN_TREE)
        assert _violations(root) == []
        # the definitions-in-headers are not scanned at all (the stub idiom
        # lives there by construction), and the MDBX_INTERNAL-prefixed
        # definition is not a declaration
        defs = cis.static_definitions(root)
        assert [d for d in defs if d[2] in ("maybe_fn", "exported_fn")] == []
        assert cis.internal_declarations(root) == {
            "plain": [("src/ok.h", 1)], "maybe_fn": [("src/stub.h", 2)]}


def test_static_behind_declaration_is_flagged():
    files = {
        "src/vis.h": ("/* visibility */\n"
                      "MDBX_INTERNAL int unhidden_one(int x);\n"),
        "src/vis.c": ("#include \"vis.h\"\n"
                      "\n"
                      "static int unhidden_one(int x) {\n"
                      "  return x;\n"
                      "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        # the violation names the definition file and line, the function
        # name and the declaration site
        assert "src/vis.c:3" in problems[0]
        assert "unhidden_one" in problems[0]
        assert "src/vis.h:2" in problems[0]


def test_static_inline_definition_is_flagged():
    # a `static inline` in a .c file is as static as a plain one: the
    # per-source build breaks on it the same way
    files = {
        "src/inl.h": ("MDBX_INTERNAL int inlined(int x);\n"),
        "src/inl.c": ("static inline int inlined(int x) {\n"
                      "  return x;\n"
                      "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        assert "src/inl.c:1" in problems[0] and "inlined" in problems[0]


def test_attribute_macros_do_not_hide_the_name():
    # the paren-bearing attribute macros (MDBX_PRINTF_ARGS with its
    # arguments, __attribute__ with its group) and the paren-free ones
    # (MDBX_MAYBE_UNUSED, MDBX_NOTHROW_PURE_FUNCTION) stand between the
    # linkage keyword and the name on both sides
    files = {
        "src/attr.h": ("MDBX_INTERNAL int MDBX_PRINTF_ARGS(2, 3) "
                       "logged(const char *fmt, ...);\n"
                       "MDBX_MAYBE_UNUSED MDBX_INTERNAL MDBX_NOTHROW_PURE_FUNCTION "
                       "int pure_one(int v);\n"),
        "src/attr.c": ("static int MDBX_PRINTF_ARGS(2, 3) logged(const char *fmt, ...) {\n"
                       "  return 0;\n"
                       "}\n"
                       "static __attribute__((__constructor__)) void boot(void) {\n"
                       "}\n"
                       "static int pure_one(int v) {\n"
                       "  return v;\n"
                       "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 2
        assert "src/attr.c:1" in problems[0] and "logged" in problems[0]
        assert "src/attr.h:1" in problems[0]
        assert "src/attr.c:6" in problems[1] and "pure_one" in problems[1]
        assert "src/attr.h:2" in problems[1]
        # the attribute macro itself is never taken for the name
        assert not any("MDBX_PRINTF_ARGS()" in p for p in problems)
        # `boot` has no MDBX_INTERNAL declaration - not a violation
        assert not any("boot" in p for p in problems)


def test_multiline_statements_are_parsed():
    # the declaration whose name stands on the first line and the one whose
    # name stands after the attribute group on the next; the definition
    # whose parameter list and name span several lines
    files = {
        "src/wide.h": ("MDBX_INTERNAL int __must_check_result wide(MDBX_env *env, unsigned flags,\n"
                       "                                           meta_t *const pending,\n"
                       "                                           troika_t *const troika);\n"
                       "MDBX_INTERNAL void MDBX_PRINTF_ARGS(5, 6)\n"
                       "    chk_like_issue(int scope, const char *object,\n"
                       "                   const char *caption, const char *fmt, ...);\n"),
        "src/wide.c": ("static int wide(MDBX_env *env, unsigned flags,\n"
                       "                meta_t *const pending,\n"
                       "                troika_t *const troika) {\n"
                       "  return 0;\n"
                       "}\n"
                       "static void\n"
                       "chk_like_issue(int scope, const char *object,\n"
                       "               const char *caption, const char *fmt, ...) {\n"
                       "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 2
        assert "src/wide.c:1" in problems[0] and "wide" in problems[0]
        assert "src/wide.h:1" in problems[0]
        assert "src/wide.c:6" in problems[1] and "chk_like_issue" in problems[1]
        assert "src/wide.h:4" in problems[1]


def test_comments_and_literals_do_not_trigger():
    # a keyword inside a comment or a string literal feeds neither set: the
    # commented-out declarations do not make the same-named static
    # definitions violations, and the `static` shapes inside a literal are
    # no definitions. The line numbers survive the stripping: the violation
    # behind the commented lines names its exact line (block, // and ///
    # comment forms included)
    files = {
        "src/quiet.h": ("MDBX_INTERNAL int pinned_check(int x);\n"),
        "src/quiet.c": ("/* MDBX_INTERNAL int ghost_one(int x); */\n"
                        "static int ghost_one(int x) {\n"
                        "  return x;\n"
                        "}\n"
                        "// MDBX_INTERNAL int ghost_two(int x);\n"
                        "static int ghost_two(int x) {\n"
                        "  return x + 1;\n"
                        "}\n"
                        "/* static void ghost_three(int a) {\n"
                        "   return;\n"
                        "} */\n"
                        "static const char *url = \"MDBX_INTERNAL int ghost_four(int x); "
                        "// static int ghost_five(void) {\";\n"
                        "/// MDBX_INTERNAL int ghost_six(int x);\n"
                        "static int pinned_check(int x) {\n"
                        "  return x;\n"
                        "}\n"
                        "static int keeper(void) {\n"
                        "  return ghost_one(1) + ghost_two(2);\n"
                        "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        assert "src/quiet.c:14" in problems[0] and "pinned_check" in problems[0]
        assert "src/quiet.h:1" in problems[0]
        declared = cis.internal_declarations(root)
        assert not any(name.startswith("ghost_") for name in declared)
        defined = [d[2] for d in cis.static_definitions(root)]
        assert "ghost_three" not in defined and "ghost_four" not in defined
        assert "ghost_five" not in defined and "ghost_six" not in defined
        assert "ghost_one" in defined and "ghost_two" in defined


def test_c23_digit_separators_do_not_open_a_quote():
    # the C23 digit separator (`'` between the digits of a numeric literal)
    # opens no char-literal state: the quote inside the comment behind the
    # literal does not pair with the separators, and the static definition
    # behind such a line is reported at its exact line
    files = {
        "src/sep.h": ("MDBX_INTERNAL int counted(int x);\n"),
        "src/sep.c": ("int x = 1'000'000; /* ' */ int y = 2'047;\n"
                      "static int counted(int x) {\n"
                      "  return x;\n"
                      "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        assert "src/sep.c:2" in problems[0] and "counted" in problems[0]
        assert "src/sep.h:1" in problems[0]


def test_prefixed_char_literal_opens_the_char_state():
    # the prefix of a widened char literal (`L'x'`) ends in a letter, not
    # a digit: the literal opens the char state and closes at its own
    # quote, so the static definition behind it is reported at its line
    files = {
        "src/pref.h": ("MDBX_INTERNAL int widened(int x);\n"),
        "src/pref.c": ("int pick(int c) {\n"
                       "  switch (c) {\n"
                       "  case L'x':\n"
                       "static int widened(int x) {\n"
                       "  return x;\n"
                       "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        assert "src/pref.c:4" in problems[0] and "widened" in problems[0]
        assert "src/pref.h:1" in problems[0]


def test_preprocessor_lines_do_not_head_statements():
    # the `#define MDBX_INTERNAL static` preamble of src/essentials.h must
    # not head a statement - otherwise its span would run to the next
    # terminator lines later and name a bystander; a declaration inside an
    # `#if` branch (the src/lck.h flavor shape) is counted as usual
    files = {
        "src/ess.h": ("#if defined(AMALGAMATED)\n"
                      "#define MDBX_INTERNAL static\n"
                      "#else\n"
                      "#define MDBX_INTERNAL\n"
                      "#endif\n"
                      "MDBX_INTERNAL int real_one(int z);\n"
                      "#if LOCKING == FUTEX\n"
                      "MDBX_INTERNAL void flavor_afterfork(void);\n"
                      "#endif\n"),
        "src/ess.c": ("static int real_one(int z) {\n"
                      "  return z;\n"
                      "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        declared = cis.internal_declarations(root)
        assert declared == {"real_one": [("src/ess.h", 6)],
                            "flavor_afterfork": [("src/ess.h", 8)]}
        problems = _violations(root)
        assert len(problems) == 1
        assert "real_one" in problems[0] and "src/ess.c:1" in problems[0]


def test_report_names_every_declaration_site():
    # a name declared in two headers: both sites are printed
    files = {
        "src/a.h": ("MDBX_INTERNAL int twice(int v);\n"),
        "src/b.h": ("MDBX_INTERNAL int twice(int v);\n"),
        "src/twice.c": ("static int twice(int v) {\n"
                        "  return v;\n"
                        "}\n"),
    }
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        problems = _violations(root)
        assert len(problems) == 1
        assert "src/a.h:1" in problems[0] and "src/b.h:1" in problems[0]


def test_main_exit_codes():
    # the script form: 0 and the clean line on a clean tree, 1 and the
    # violations header on a violating one
    script = os.path.join(_here, "check-internal-static.py")
    with tempfile.TemporaryDirectory() as clean_root:
        build_tree(clean_root, CLEAN_TREE)
        done = subprocess.run([sys.executable, script, clean_root], capture_output=True)
        assert done.returncode == 0
        assert b"internal-linkage: clean" in done.stdout
    with tempfile.TemporaryDirectory() as red_root:
        build_tree(red_root, {
            "src/vis.h": ("MDBX_INTERNAL int unhidden_one(int x);\n"),
            "src/vis.c": ("static int unhidden_one(int x) {\n"
                          "  return x;\n"
                          "}\n"),
        })
        done = subprocess.run([sys.executable, script, red_root], capture_output=True)
        assert done.returncode == 1
        assert b"internal-linkage violations" in done.stdout
        assert b"unhidden_one" in done.stdout


def test_docstring_enumerates_every_case():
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
