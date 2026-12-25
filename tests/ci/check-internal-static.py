#!/usr/bin/env python3
"""The internal-linkage lint (tests/AGENTS.md, "Un-hiding a function removes
its `static`"; AGENTS.md, "Module interfaces";
issue https://github.com/Mithril-mine/libmdbx-devel/issues/753).

`MDBX_INTERNAL` is `static` in the amalgamated build
(`xMDBX_ALLOY` without `xMDBX_TOOLS`, src/essentials.h) and empty in the
per-source build. A function declared `MDBX_INTERNAL` in a header and
defined `static` in a source file therefore compiles in the amalgamated
form (both sides `static`) and breaks the per-source one ("static
declaration follows non-static declaration"). No Linux cell of the gate
builds per source: in a file that only Linux compiles the defect reaches
master with a green gate and shows at the weekly coverage cell at the
earliest (its Debug build is per-source); macOS builds per source only in
the macos-lock-futex cell of the mac-nightly profile (tests/ci/config.json,
a flavor cell the PR-time gate does not compile), so the class is caught
there at the nightly, and an engine change touching the flavor's files
proves the flavor on the PR head by dispatching the cell through the cell
dispatch (the flavor-dispatch rule, docs/engineering/workflows.md,
`@anchor:ci-flavor-dispatch-before-ready`). The rule the lint enforces: a function
defined `static` in a
`src/**/*.c` source file must have no `MDBX_INTERNAL` declaration anywhere
under `src/` - a function that leaves TU-local visibility drops `static`
from the definition (the `rkl_resize()` precedent of the testing-API
campaign, https://github.com/Mithril-mine/libmdbx-devel/issues/519).

Told apart by construction:

- the correct counterpart idiom - a conditional `MDBX_INTERNAL` declaration
  with a `static inline` stub in the other branch of the same `#if`/`#else`
  (src/proto.h, src/lck.h, src/osal/osal.h) - lives in headers, and the
  definition scan covers `.c` files only, so the stubs never enter it;
- the correct un-hidden definitions spelled `MDBX_INTERNAL ... name(...) {`
  are not `static` and are skipped by the definition scan; they are not
  declarations either (their statement ends with `{`), so they do not feed
  the declaration set;
- the `#define MDBX_INTERNAL static` lines of src/essentials.h stand on
  preprocessor-directive lines, which never head a statement.

Not covered (the option A of the issue - a `-DMDBX_ALLOY_BUILD=OFF` CI
cell - remains the net for it): a function used across modules with no
`MDBX_INTERNAL` declaration at all is lost in the amalgamated build but is
invisible to a name-based lint; macros, function pointers and the bodies
of inactive configurations are enumerated by reading (AGENTS.md, "The code
graph is the start, not the end").

The parsing is regex-based, without compilation. Comments and string/char
literals are blanked before the scan (one pass over each file's text,
since a literal may carry `//` or `/*` and a comment may carry quotes -
neither survives a naive two-strip), so a commented-out declaration or a
keyword inside a literal cannot feed either set; the C23 digit separator
(a `'` inside a decimal numeric literal) is told apart from a quote by
its digits on both sides and opens no literal state. The remaining known
limits, each chosen to keep the violation class whole rather than to
parse C: a name is taken only from a function-shaped statement (a `(`
before the terminator), and a function-pointer-typed statement names its
return type instead of the function (`static void (*factory(void))(void)`
is recorded as `void`); the hex/binary digit separators (`0xFF'FF`) are
not flanked by digits, so their quote opens the char-literal state, and
in `u8'1'` the opening quote passes the digit test (prefix digit, body
digit) while the closing one opens it - either way the text blanks up to
the next quote; a genuinely all-caps function name directly followed by
its parameter list would be skipped as an attribute group; two different
functions sharing one name (a file-static helper and an unrelated
same-named internal) would be reported together - none exists today.

Usage: check-internal-static.py [repo-root]  (defaults to the repo of this file)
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

# The scan's scope: the library sources, the issue's `src/**`. The tools
# (`src/tools/`) are included - their amalgamated build defines
# `xMDBX_TOOLS`, so `MDBX_INTERNAL` is empty there and the same class
# breaks them too.
SOURCE_EXTENSIONS = (".c", ".h")

# An attribute group that stands between the linkage keyword and the name:
# `static __attribute__((__constructor__)) void mdbx_global_constructor(void)`
# (src/global.c), `static size_t MDBX_PRINTF_ARGS(2, 3) print(...)` (the
# printf-attribute forms of src/proto.h, src/chk-internal.h, src/tools/chk.c).
# The group is skipped whole before the name lookup; the paren-free attribute
# macros (MDBX_MAYBE_UNUSED, MDBX_NOTHROW_PURE_FUNCTION and friends) need no
# skip. A genuinely all-caps function name directly followed by its parameter
# list would be skipped the same way and the statement would name nothing -
# none exists under src/ today.
_ATTRIBUTE_RE = re.compile(r'\b(__attribute__|MDBX_[A-Z0-9_]+)\s*\(')


def strip_comments(text):
    """The comments and the string/char literals are replaced by spaces
    (the newlines kept, so the line numbers survive): a `MDBX_INTERNAL`
    declaration inside a commented-out block (src/comparators.h had one)
    must not feed the declaration set, and a `static` inside a comment or
    a literal must not head a definition. One pass, because a literal may
    carry `//` or `/*` (a URL) and a comment may carry quotes - neither
    survives a naive two-strip. The C23 digit separator (`1'000'000`) is
    not a quote: a `'` with a digit on both sides stands inside a numeric
    literal and opens no literal state; the neighbors must be digits, not
    just alphanumeric - a prefixed char literal (`L'x'`) has alphanumeric
    neighbors too, and its quote must open the char state."""
    out = []
    i, n = 0, len(text)
    state = "code"  # code | block | line | str | char
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ''
        if state == "code":
            if c == '/' and nxt == '*':
                state = "block"
                out.append('  ')
                i += 2
            elif c == '/' and nxt == '/':
                state = "line"
                out.append('  ')
                i += 2
            elif c == "'" and i and text[i - 1].isdigit() and nxt.isdigit():
                # the C23 digit separator inside a numeric literal
                # (1'000'000): not a quote, no literal state; the neighbors
                # are digits - a prefixed char literal (L'x') has an
                # alphanumeric prefix and must open the char state
                out.append(c)
                i += 1
            elif c == '"' or c == "'":
                state = "str" if c == '"' else "char"
                out.append(' ')
                i += 1
            else:
                out.append(c)
                i += 1
        elif state == "block":
            if c == '*' and nxt == '/':
                state = "code"
                out.append('  ')
                i += 2
            else:
                out.append(c if c == '\n' else ' ')
                i += 1
        elif state == "line":
            if c == '\n':
                state = "code"
                out.append(c)
                i += 1
            else:
                out.append(' ')
                i += 1
        else:  # str | char
            if c == '\\' and nxt:
                out.append('\n' if nxt == '\n' else '  ')
                i += 2
            elif (state == "str" and c == '"') or (state == "char" and c == "'"):
                state = "code"
                out.append(' ')
                i += 1
            else:
                out.append(c if c == '\n' else ' ')
                i += 1
    return ''.join(out)


def _source_files(root):
    """Every `.c`/`.h` file under `src/`, as repo-relative POSIX paths."""
    for dirpath, _, names in os.walk(os.path.join(root, "src")):
        for name in sorted(names):
            if name.endswith(SOURCE_EXTENSIONS):
                path = os.path.normpath(os.path.join(dirpath, name))
                yield os.path.relpath(path, root).replace(os.sep, "/")


def _statement(text, start):
    """The span from `start` (just after a keyword) to the statement
    terminator: the first `;` or `{`, whichever comes first. Returns
    `(terminator, span)` - a `;` ends a declaration, a `{` ends a
    definition."""
    tail = text[start:]
    m = re.search(r'[;{]', tail)
    if not m:
        return None, tail
    return m.group(0), tail[:m.start()]


def _name_of(span):
    """The declared/defined function name of a statement span: the
    identifier before the parameter-list `(` - the first `(` that does not
    open an `__attribute__((...))` group. A span without a function-shape
    `(` (a data declaration, a macro body) names nothing."""
    pos = 0
    while True:
        m = _ATTRIBUTE_RE.search(span, pos)
        if not m:
            open_p = span.find("(", pos)
            break
        # skip the balanced group of the attribute
        depth, i = 1, m.end()
        while depth and i < len(span):
            if span[i] == '(':
                depth += 1
            elif span[i] == ')':
                depth -= 1
            i += 1
        pos = i
    if open_p < 0:
        return None
    before = span[:open_p]
    n = re.search(r'([A-Za-z_][A-Za-z0-9_]*)\s*$', before)
    return n.group(1) if n else None


def _keyword_statements(text, keyword):
    """`(line, terminator, name)` of every statement headed by `keyword`
    (a whole word). A statement opening on a preprocessor-directive line
    is skipped (declarations never sit on `#` lines; the
    `#define MDBX_INTERNAL` lines of src/essentials.h must not head one -
    their span would otherwise run to the next terminator lines later and
    name a bystander)."""
    for m in re.finditer(r'\b%s\b' % keyword, text):
        line = text.count('\n', 0, m.start()) + 1
        line_start = text.rfind('\n', 0, m.start()) + 1
        line_end = text.find('\n', m.start())
        line_text = text[line_start:line_end if line_end >= 0 else len(text)]
        if line_text.lstrip().startswith('#'):
            continue
        terminator, span = _statement(text, m.end())
        if terminator is None:
            continue
        yield line, terminator, _name_of(span)


def internal_declarations(root=None):
    """The `MDBX_INTERNAL` function declarations under `src/`, as a map
    name -> `[(file, line)]`. Only declarations feed the set: the
    statement must end with `;` - an `MDBX_INTERNAL`-prefixed definition
    (`MDBX_INTERNAL void defrag_name_limits(...) {`, the correct un-hidden
    form) ends with `{` and is not one."""
    root = root or ROOT
    declarations = {}
    for rel in _source_files(root):
        with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
            text = strip_comments(f.read())
        for line, terminator, name in _keyword_statements(text, "MDBX_INTERNAL"):
            if terminator == ';' and name:
                declarations.setdefault(name, []).append((rel, line))
    return declarations


def static_definitions(root=None):
    """Every `static` function definition in a `.c` file under `src/`, as
    `(file, line, name)` tuples. The statement must end with `{` - a
    `static` declaration or a data definition ends with `;` and is not a
    definition; headers are not scanned at all, which keeps the
    `static inline` stubs of the conditional-declaration idiom out by
    construction."""
    root = root or ROOT
    definitions = []
    for rel in _source_files(root):
        if not rel.endswith(".c"):
            continue
        with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
            text = strip_comments(f.read())
        for line, terminator, name in _keyword_statements(text, "static"):
            if terminator == '{' and name:
                definitions.append((rel, line, name))
    return definitions


def _scan(root=None):
    """Two full passes over the tree - `internal_declarations()` first,
    then `static_definitions()`, each reading its files once - and the
    intersection of the collected sets: `(declarations, definitions,
    problems)` - the consumers beyond the problems (the report's
    counters) reuse the collected sets instead of rescanning."""
    root = root or ROOT
    declarations = internal_declarations(root)
    definitions = static_definitions(root)
    problems = []
    for rel, line, name in definitions:
        if name in declarations:
            sites = ", ".join("{}:{}".format(d, l) for d, l in declarations[name])
            problems.append(
                "{}:{}: the static definition of {}() is declared MDBX_INTERNAL "
                "at {} - in the per-source build MDBX_INTERNAL is empty and the "
                "static definition breaks the compile (\"static declaration "
                "follows non-static declaration\"), while the amalgamated build "
                "(MDBX_INTERNAL = static) cannot see the defect; drop the static "
                "from the definition (tests/AGENTS.md, \"Un-hiding a function "
                "removes its `static`\")".format(rel, line, name, sites))
    return declarations, definitions, problems


def check_internal_static(root=None):
    """The issue https://github.com/Mithril-mine/libmdbx-devel/issues/753's
    class: a `static` definition in a `src/**/*.c` file whose name is
    declared `MDBX_INTERNAL` under `src/`. In the amalgamated build the
    declaration is `static` too and the compile cannot see the defect; in
    the per-source build `MDBX_INTERNAL` is empty and the definition
    breaks it."""
    return _scan(root)[2]


def main(argv):
    global ROOT
    if len(argv) > 1:
        ROOT = argv[1]
    declarations, definitions, problems = _scan()
    if problems:
        print("internal-linkage violations "
              "(issue https://github.com/Mithril-mine/libmdbx-devel/issues/753, "
              "tests/AGENTS.md, \"Un-hiding a function removes its `static`\"):")
        for item in problems:
            print("  - " + item)
        print("MDBX_INTERNAL declarations found under src/: {} "
              "name(s); static definitions in .c files: {}".format(
                  len(declarations), len(definitions)))
        return 1
    print("internal-linkage: clean ({} MDBX_INTERNAL declaration name(s), "
              "{} static definition(s) in .c files under src/ - no static "
              "definition behind an MDBX_INTERNAL declaration)".format(
                  len(declarations), len(definitions)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
