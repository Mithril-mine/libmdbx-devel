"""Tests of the task-trail check (check_task_trail() of tests/ci/check_task_trail.py -
skynet/fix-review-cycle.md, «Карточка знания»,
`@anchor:fix-review-cycle-knowledge-card`, issue
https://github.com/Mithril-mine/libmdbx-devel/issues/1231): the four trail
lines of a swarm-session PR body hold their grammar - the store-key shape
(the store's normalizer alphabet: Latin and Cyrillic lowercase), the
none/reason forms (a nested parenthesis inside a reason survives, a `|`
inside a reason is no alternative, a tail after the none form is its own
violation), the recorded pair's git-side references (an @anchor:<slug>
resolves against the real anchor registry of scan_anchors.py, a
repository path is a file inside the tree), the Analysis element's class
and outcome vocabularies (with the space boundary of the outcome forms
and no trailing punctuation in a URL) and the Rules line's
proposal/nothing-to-change forms - with the markdown decoration tolerated
in front of a label, the trail read from the last four recognized label
lines of the body (a stray `Rules:` word above it - a list item or an
HTML comment - is not a trail line, a second complete block is the
duplicate), a repeated label refused, the fenced code blocks skipped at
any indent (a quoted format template is not a trail) and a quoted line
never a trail line, and the '|' alternative named before the none forms.
The cases, named for the check at the bottom of this file:
test_valid_trail_passes, test_missing_lines_are_flagged,
test_none_without_reason_is_flagged, test_malformed_store_key_is_flagged,
test_cyrillic_store_keys_pass, test_pipe_alternative_is_flagged,
test_pipe_inside_reason_passes, test_recorded_path_resolution,
test_anchor_resolution_real_tree, test_analysis_element_grammar,
test_rules_line_grammar, test_nested_paren_reason_passes,
test_tail_after_none_is_named, test_url_trailing_punctuation,
test_markdown_decor_is_tolerated, test_stray_rules_word_is_not_trail,
test_html_comment_is_not_trail, test_indented_fence_is_skipped,
test_quoted_lines_are_not_trail, test_fenced_template_is_skipped,
test_pipe_tail_after_none_is_flagged, test_outcome_space_boundary,
test_registry_failure_is_exit_two, test_duplicate_line_is_flagged,
test_second_trail_block_is_duplicate,
test_author_outside_accounts_is_skipped, test_main_exit_codes,
test_docstring_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_task_trail.py -q"""

import importlib.util
import os
import subprocess
import sys
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_task_trail_under_test", os.path.join(_here, "check_task_trail.py"))
ctt = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ctt)

# The repository tree the module derives statically: the real anchor
# registry lives there (only the @anchor-resolution test pays for its scan).
REPO_ROOT = ctt.ROOT

RULES_LINE = "Rules:               nothing to change " \
             "(the rules ride in this PR)\n"

VALID_BODY = (
    "Knowledge-consulted: decision:meta:lesson-advice-first, "
    "proc:meta:absolute-paths\n"
    "Knowledge-recorded:  none (the mechanism is the record)\n"
    "Analysis:            nothing to change (no deviations met)\n"
    + RULES_LINE)


def _violations(body, root="."):
    return ctt.check_trail(body, root)


def test_valid_trail_passes():
    assert _violations(VALID_BODY) == []
    # the elements form of the recorded line, the path variant
    body = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  proc:meta:comment-claims-traced -> AGENTS.md\n"
            "Analysis:            windows-mmap-refusal: found-and-ignored "
            "-> fixed in this PR\n"
            "Rules:               rule-change proposal "
            "https://github.com/Mithril-mine/libmdbx-devel/issues/1231\n")
    with tempfile.TemporaryDirectory() as root:
        with open(os.path.join(root, "AGENTS.md"), "w") as f:
            f.write("x\n")
        assert _violations(body, root) == []


def test_missing_lines_are_flagged():
    problems = _violations("a PR body without the trail\n")
    assert len(problems) == 4
    assert any("Knowledge-consulted" in p for p in problems)
    assert any("Knowledge-recorded" in p for p in problems)
    assert any("Analysis" in p for p in problems)
    assert any("Rules" in p for p in problems)


def test_none_without_reason_is_flagged():
    for body in (
        # the bare none without parentheses
        "Knowledge-consulted: none\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (no deviations met)\n"
        + RULES_LINE,
        # the empty parentheses
        "Knowledge-consulted: proc:meta:absolute-paths\n"
        + "Knowledge-recorded:  none ()\n"
        + "Analysis:            nothing to change (no deviations met)\n"
        + RULES_LINE,
        # the bare nothing-to-change without parentheses
        "Knowledge-consulted: proc:meta:absolute-paths\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change\n" + RULES_LINE,
        # the whitespace-only reason
        "Knowledge-consulted: proc:meta:absolute-paths\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (   )\n" + RULES_LINE,
        # the same on the Rules line
        "Knowledge-consulted: proc:meta:absolute-paths\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (no deviations met)\n"
        + "Rules:               nothing to change\n",
    ):
        problems = _violations(body)
        assert len(problems) == 1, (body, problems)
        assert "reason" in problems[0]


def test_malformed_store_key_is_flagged():
    body = ("Knowledge-consulted: Bad Key, proc:meta (upper), "
            "two:segments\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    problems = _violations(body)
    # the three malformed keys are named, the none-forms pass
    assert len(problems) == 3
    assert all("is not a store key" in p for p in problems)


def test_cyrillic_store_keys_pass():
    # the store's normalizer keeps lowercase Cyrillic in the topic and the
    # module - a canonical key the store returned must be quotable back
    body = ("Knowledge-consulted: fact:механика:рост-карты\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            "Rules:               nothing to change "
            "(no rule change needed)\n")
    assert _violations(body) == []
    # the uppercase spelling the normalizer would have normalized away is
    # a malformed key here
    problems = _violations(body.replace("fact:механика:", "fact:Механика:"))
    assert len(problems) == 1
    assert "is not a store key" in problems[0]


def test_pipe_alternative_is_flagged():
    body = ("Knowledge-consulted: proc:meta:absolute-paths | none (why)\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    problems = _violations(body)
    assert len(problems) == 1
    assert "|" in problems[0]
    # the same outside the parens on a plain elements form
    body = ("Knowledge-consulted: k1:a:b | k2:c:d\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    problems = _violations(body)
    assert len(problems) == 1
    assert "|" in problems[0]


def test_pipe_inside_reason_passes():
    # a `|` inside a parenthesized reason is a character of the reason,
    # not the format's alternative
    body = ("Knowledge-consulted: none (the topic was empty | nothing "
            "found)\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations "
            "(a | b) met)\n"
            + RULES_LINE)
    assert _violations(body) == []


def test_recorded_path_resolution():
    def recorded(ref):
        return ("Knowledge-consulted: proc:meta:absolute-paths\n"
                "Knowledge-recorded:  proc:meta:comment-claims-traced -> %s\n"
                "Analysis:            nothing to change (no deviations met)\n"
                + RULES_LINE) % ref
    with tempfile.TemporaryDirectory() as root:
        os.makedirs(os.path.join(root, "docs", "engineering"))
        with open(os.path.join(root, "docs", "engineering", "build.md"),
                  "w") as f:
            f.write("x\n")
        # an existing tree file passes; a missing one, an absolute one, a
        # directory and one leaving the tree are named
        assert _violations(recorded("docs/engineering/build.md"), root) == []
        problems = _violations(recorded("docs/engineering/nope.md"), root)
        assert len(problems) == 1 and "not a file" in problems[0]
        problems = _violations(recorded("docs"), root)
        assert len(problems) == 1 and "not a file" in problems[0]
        problems = _violations(recorded("/etc/passwd"), root)
        assert len(problems) == 1 and "relative" in problems[0]
        problems = _violations(recorded("../outside.md"), root)
        assert len(problems) == 1 and "leaves the tree" in problems[0]
        # a broken pair without the arrow
        body = ("Knowledge-consulted: proc:meta:absolute-paths\n"
                "Knowledge-recorded:  proc:meta:comment-claims-traced\n"
                "Analysis:            nothing to change (no deviations met)\n"
                + RULES_LINE)
        problems = _violations(body, root)
        assert len(problems) == 1 and "is not a pair" in problems[0]


def test_anchor_resolution_real_tree():
    # the real registry: a defined slug resolves, an undefined one is named;
    # the registry is scan_anchors.py's own scan of this tree, so the same
    # slug list the anchor gate checks answers here
    good = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  proc:meta:comment-claims-traced "
            "-> @anchor:fix-review-cycle-knowledge-card\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    bad = good.replace("fix-review-cycle-knowledge-card",
                       "no-such-anchor-slug-anywhere")
    assert _violations(good, REPO_ROOT) == []
    problems = _violations(bad, REPO_ROOT)
    assert len(problems) == 1
    assert "no-such-anchor-slug-anywhere" in problems[0]
    assert "not a tag defined" in problems[0]


def test_analysis_element_grammar():
    base = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            %s\n" + RULES_LINE)
    # every legal outcome form passes
    ok = base % ("windows-mmap-refusal: rule-missing-or-wrong "
                 + "-> rule-change proposal https://github.com/Mithril-mine/"
                 + "libmdbx-devel/issues/1231,"
                 + " mid-glob-recall: not-recorded "
                 + "-> advice in store proc:meta:comment-claims-traced,"
                 + " stale-comment: found-and-ignored -> fixed in this PR")
    assert _violations(ok) == []
    cases = {
        "x: unknown-class -> fixed in this PR": "class",
        "X-Ray: not-recorded -> fixed in this PR": "slug",
        "windows-mmap-refusal: not-recorded -> fixed in this PR tomorrow":
            "outcome",
        "windows-mmap-refusal: rule-missing-or-wrong -> rule-change proposal":
            "URL",
        "windows-mmap-refusal: rule-missing-or-wrong -> advice in store Bad":
            "store key",
    }
    for element, needle in cases.items():
        problems = _violations(base % element)
        assert len(problems) == 1, (element, problems)
        assert needle in problems[0], (element, problems[0])
    # a head without the colon: both the slug and the class are named
    problems = _violations(
        base % "windows-mmap-refusal not-recorded -> fixed in this PR")
    assert len(problems) == 2
    assert any("slug" in p for p in problems)
    assert any("class" in p for p in problems)


def test_rules_line_grammar():
    good = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            "Rules:               rule-change proposal "
            "https://github.com/Mithril-mine/libmdbx-devel/issues/1231, "
            "rule-change proposal https://example.com/roadmap\n")
    assert _violations(good) == []
    for value, needle in (
            ("Rules:               a proposal "
             + "https://example.com/x", "rule-change proposal"),
            ("Rules:               proposal https://example.com/x",
             "rule-change proposal")):
        body = ("Knowledge-consulted: proc:meta:absolute-paths\n"
                "Knowledge-recorded:  none (the mechanism is the record)\n"
                "Analysis:            nothing to change "
                "(no deviations met)\n" + value + "\n")
        problems = _violations(body)
        assert len(problems) == 1, (value, problems)
        assert needle in problems[0], (value, problems[0])


def test_nested_paren_reason_passes():
    # a reason with a nested parenthesis survives: the none form is
    # head-matched, not end-anchored
    body = ("Knowledge-consulted: none (the facts went to git (see the "
            "lemma); no record needed)\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    assert _violations(body) == []


def test_tail_after_none_is_named():
    body = ("Knowledge-consulted: none (why) and some keys\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    problems = _violations(body)
    assert len(problems) == 1
    assert "unrecognized tail after the none form" in problems[0]


def test_url_trailing_punctuation():
    base = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n")
    body = base + "Rules:               rule-change proposal " \
        "https://example.com/roadmap.\n"
    problems = _violations(body)
    assert len(problems) == 1
    assert "trailing punctuation" in problems[0]
    body = (base.replace("nothing to change (no deviations met)",
                         "x: rule-missing-or-wrong -> rule-change proposal "
                         "https://example.com/roadmap.")
            + RULES_LINE)
    problems = _violations(body)
    assert len(problems) == 1
    assert "trailing punctuation" in problems[0]


def test_markdown_decor_is_tolerated():
    body = ("- **Knowledge-consulted:** proc:meta:absolute-paths\n"
            "*Knowledge-recorded:*  none (the mechanism is the record)\n"
            "- **Analysis:**            nothing to change "
            "(no deviations met)\n"
            "*Rules:*              nothing to change "
            "(the rules ride in this PR)\n")
    assert _violations(body) == []
    # a stray decorated label word above the trail stays not a trail line
    noisy = ("- Rules: see AGENTS.md\n" + body)
    assert _violations(noisy) == []


def test_stray_rules_word_is_not_trail():
    # `Rules:` and `Analysis:` are common words: a list item that starts
    # with one is not a trail line - the trail is the last four recognized
    # lines of the body, the stray word above it counts for nothing
    body = ("The rules of the session live in AGENTS.md.\n"
            "- Rules: see AGENTS.md\n"
            "Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    assert _violations(body) == []


def test_html_comment_is_not_trail():
    # the content of an HTML comment (a template's remark, one line or
    # many) is not body text and not a trail line
    comment = ("<!--\n"
               + "Analysis:            nothing to change (from a "
                 "template)\n"
               + "-->\n")
    real = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            + "Knowledge-recorded:  none (the mechanism is the record)\n"
            + "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    assert _violations(comment + real) == []
    single = "<!-- Analysis: nothing to change (x) -->\n"
    assert _violations(single + real) == []
    problems = _violations(comment)
    assert len(problems) == 4
    assert all("is missing" in p for p in problems)


def test_indented_fence_is_skipped():
    # a fenced block inside a list item is indented four spaces and is
    # still code - a trail-format line inside it is not a trail line; a
    # plain four-space-indented label line is a code block by CommonMark
    # and is not a trail line either
    template = ("    ```\n"
                + "    Analysis:            <слаг отклонения>: <класс> -> "
                  "<исход> | nothing to change (<почему>)\n"
                + "    ```\n")
    real = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            + "Knowledge-recorded:  none (the mechanism is the record)\n"
            + "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    assert _violations(template + real) == []
    indented = "    Analysis:            nothing to change (indented)\n"
    assert _violations(indented + real) == []
    problems = _violations(template + indented)
    assert len(problems) == 4
    assert all("is missing" in p for p in problems)


def test_quoted_lines_are_not_trail():
    # a quoted line is not a trail line: the trail lines are top-level
    # lines of the body, a `>` quote quoting the trail counts for nothing
    body = ("> Knowledge-consulted: proc:meta:absolute-paths\n"
            "> Knowledge-recorded:  none (the mechanism is the record)\n"
            "> Analysis:            nothing to change (no deviations met)\n"
            "> Rules:               nothing to change "
            "(no rule change needed)\n")
    problems = _violations(body)
    assert len(problems) == 4
    assert all("is missing" in p for p in problems)


def test_fenced_template_is_skipped():
    # a body quoting the format template inside a fenced code block is not
    # a duplicate: the fence content carries no trail lines; without the
    # real lines outside the fence the body has none at all
    template = ("```\n"
                "Knowledge-consulted: <ключ store>[, <ключ store>…] | "
                "none (<почему>)\n"
                "Knowledge-recorded:  <ключ store> -> @anchor:<slug>[, "
                "<ключ store> -> <путь к файлу в репозитории>…] | "
                "none (<почему>)\n"
                "Analysis:            <слаг отклонения>: <класс> -> "
                "<исход>[, …] | nothing to change (<почему>)\n"
                "Rules:               rule-change proposal <URL>[, …] | "
                "nothing to change (<почему>)\n"
                "```\n")
    real = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            + RULES_LINE)
    assert _violations(template + real) == []
    problems = _violations(template)
    assert len(problems) == 4
    assert all("is missing" in p for p in problems)


def test_pipe_tail_after_none_is_flagged():
    # the '|' alternative is checked before the none form: a tail after
    # `none (<reason>)` is named by its own violation, never swallowed by
    # the matched group - and `none () | x` is not a valid none form
    bodies = [
        "Knowledge-consulted: none (why) | and the keys\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (no deviations)\n"
        + "Rules:               nothing to change (no rule change needed)\n",
        "Knowledge-consulted: none () | x\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (no deviations)\n"
        + "Rules:               nothing to change (no rule change needed)\n",
        "Knowledge-consulted: proc:meta:absolute-paths\n"
        + "Knowledge-recorded:  none (the mechanism is the record)\n"
        + "Analysis:            nothing to change (no deviations)\n"
        + "Rules:               nothing to change (why) | more\n",
    ]
    for body in bodies:
        problems = _violations(body)
        assert len(problems) == 1, (body, problems)
        assert "|" in problems[0], (body, problems[0])


def test_outcome_space_boundary():
    # the outcome forms carry the space boundary: a glued
    # "proposalhttps://..." / "storeproc:meta:x" is not the form
    base = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            %s\n" + RULES_LINE)
    for element in ("x: rule-missing-or-wrong -> rule-change "
                    "proposalhttps://example.com/pull/1",
                    "x: not-recorded -> advice in storeproc:meta:x"):
        problems = _violations(base % element)
        assert len(problems) == 1, (element, problems)
        assert "outcome" in problems[0]


def test_registry_failure_is_exit_two():
    # an unusable anchor registry is an infrastructure failure, not a
    # trail violation: the exit code is 2 and the message says so
    script = os.path.join(_here, "check_task_trail.py")
    with tempfile.TemporaryDirectory() as root:
        body_file = os.path.join(root, "body.md")
        with open(body_file, "w") as f:
            f.write("Knowledge-consulted: proc:meta:absolute-paths\n"
                    "Knowledge-recorded:  proc:meta:comment-claims-traced "
                    "-> @anchor:fix-review-cycle-knowledge-card\n"
                    "Analysis:            nothing to change "
                    "(no deviations met)\n"
                    + RULES_LINE)
        done = subprocess.run(
            [sys.executable, script, "--body-file", body_file,
             "--author", "skynetdqdkfa", "--accounts", "skynetdqdkfa",
             "--root", root], capture_output=True)
        assert done.returncode == 2
        assert b"infrastructure failure, not a trail violation" \
            in done.stderr


def test_duplicate_line_is_flagged():
    # a repeated label inside the trail window: the repeat is named, and
    # the label it crowded out of the last four recognized lines is named
    # as missing
    body = ("Knowledge-consulted: proc:meta:absolute-paths\n"
            "Knowledge-recorded:  none (the mechanism is the record)\n"
            "Analysis:            nothing to change (no deviations met)\n"
            "Analysis:            stale-comment: found-and-ignored "
            "-> fixed in this PR\n"
            + RULES_LINE)
    problems = _violations(body)
    assert len(problems) == 2, problems
    assert any("more than once" in p for p in problems)
    assert any("Knowledge-consulted line is missing" in p for p in problems)


def test_second_trail_block_is_duplicate():
    # two complete four-line blocks: the trail is the last four lines,
    # the earlier complete block is the duplicate - while an incomplete
    # group of recognized lines above the trail (a stray label word) is
    # not a duplicate (test_stray_rules_word_is_not_trail)
    block = ("Knowledge-consulted: proc:meta:absolute-paths\n"
             + "Knowledge-recorded:  none (the mechanism is the record)\n"
             + "Analysis:            nothing to change (no deviations met)\n"
             + RULES_LINE)
    problems = _violations(block + block)
    assert len(problems) == 1, problems
    assert "more than once" in problems[0]
    assert "one four-line block per PR body" in problems[0]


def test_author_outside_accounts_is_skipped():
    # the skip says the check did not run, not that it passed
    script = os.path.join(_here, "check_task_trail.py")
    done = subprocess.run(
        [sys.executable, script, "--author", "human-contributor",
         "--accounts", "skynetdqdkfa", "--root", REPO_ROOT],
        input=b"a body without the trail\n", capture_output=True)
    assert done.returncode == 0
    assert b"skipped: author human-contributor is not a swarm account" \
        in done.stdout
    assert b"did not run" in done.stdout


def test_main_exit_codes():
    # the script form: 0 and the clean line on a holding trail, 1 and the
    # violations on a ready PR, warnings and 0 on a draft; the body comes
    # from --body-file
    script = os.path.join(_here, "check_task_trail.py")
    with tempfile.TemporaryDirectory() as root:
        body_file = os.path.join(root, "body.md")
        with open(body_file, "w") as f:
            f.write(VALID_BODY)
        done = subprocess.run(
            [sys.executable, script, "--body-file", body_file,
             "--author", "skynetdqdkfa", "--accounts", "skynetdqdkfa",
             "--root", root], capture_output=True)
        assert done.returncode == 0
        assert b"check-task-trail: clean" in done.stdout
        with open(body_file, "w") as f:
            f.write("a body without the trail\n")
        done = subprocess.run(
            [sys.executable, script, "--body-file", body_file,
             "--author", "skynetdqdkfa", "--accounts", "skynetdqdkfa",
             "--root", root], capture_output=True)
        assert done.returncode == 1
        assert b"task-trail violations" in done.stdout
        assert b"Knowledge-consulted line is missing" in done.stdout
        done = subprocess.run(
            [sys.executable, script, "--body-file", body_file,
             "--author", "skynetdqdkfa", "--accounts", "skynetdqdkfa",
             "--draft", "--root", root], capture_output=True)
        assert done.returncode == 0
        assert b"warning:" in done.stdout
        # an empty --accounts list: nobody is a swarm account, no PR is
        # checked
        done = subprocess.run(
            [sys.executable, script, "--body-file", body_file,
             "--author", "skynetdqdkfa", "--root", root],
            input=b"", capture_output=True)
        assert done.returncode == 0
        assert b"skipped:" in done.stdout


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
