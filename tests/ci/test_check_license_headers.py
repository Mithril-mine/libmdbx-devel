"""Tests of the license-header lint (check-license-headers.py of tests/ci -
tests/AGENTS.md, `@anchor:tests-agents-md-hygiene`): the suite's files are
governed by tests/LICENCE alone, so no file claims another license for
itself - a violation; the files without the reference license sentence are
the owner's word (the issue's item 3), so the lint lists them as pending and
passes until --require-header turns them into failures. A synthetic tree in
a temporary directory (the checker's filesystem-walk inventory) pins both
modes end to end: a source with the reference block passes; a foreign claim
(an SPDX Apache line, an Apache-2.0 boilerplate opener) fails with the
file's name; a headerless source, a source with the older proprietary notice
and a non-source opening with such a notice are pending, and the same list
fails under --require-header; the excluded paths (the license document, the
third-party stubs, the generated golden/fixtures corpora) are ignored with
the same content; the real tree carries no foreign claim, its pending list
is exactly the eighteen files known today, and both modes of main() hold on
it;
and the module docstring's enumeration of the tests. The cases, named for
the check at the bottom of this file:
test_clean_source_passes, test_foreign_claim_is_flagged,
test_reference_sentence_is_pending, test_require_header_flag,
test_excluded_paths_are_ignored, test_real_tree,
test_header_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_check_license_headers.py -q"""

import importlib.util
import os
import tempfile

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "check_license_headers_under_test", os.path.join(_here, "check-license-headers.py"))
clh = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(clh)

# The reference header block, exactly as the sources of the suite carry it
# (the reference shape: tests/ut/durability/dead-owner.c++).
REFERENCE_BLOCK = (
    "/// \\copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.\n"
    "///\n"
    "/// Part of the libmdbx test suite and its supporting infrastructure, which is licensed under the non-free\n"
    "/// " + clh.REFERENCE_SENTENCE + ": the full license text is in the `tests/LICENCE` file of this repository.\n"
    "/// The Apache-2.0 license that governs the libmdbx library sources does NOT apply to this file.\n"
    "///\n"
    "/// The software is provided \"AS IS\", without warranty of any kind, express or implied, including but not\n"
    "/// limited to the warranties of merchantability, fitness for a particular purpose and non infringement.\n"
    "/// In no event shall the authors or copyright holders be liable for any claim, damages or other liability,\n"
    "/// whether in an action of contract, tort or otherwise, arising from, out of or in connection with the\n"
    "/// software or the use or other dealings in the software.\n"
    "///\n"
    "/// \\author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \\date 2026\n"
    "\n")

# The older proprietary notice (the eight framework headers, the two
# CMakeLists and the two shell scripts carry it): a license header, but not
# the suite's reference one.
FOREIGN_BLOCK = (
    "/// \\copyright Copyright (c) 2015-2026 Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru>. All Rights Reserved.\n"
    "///\n"
    "/// THE CONTENTS OF THIS PROJECT ARE PROPRIETARY AND CONFIDENTIAL.\n"
    "\n")

# The library's SPDX line - the whole incident of the thirteen files. The
# tag is assembled: this selftest file is itself scanned by the real-tree
# case, and a whole literal would trip the lint's own check (a).
APACHE_SPDX_LINE = "/// \\copyright " + "SPDX-License-" + "Identifier: Apache-2.0\n"

# A phrase of the Apache-2.0 boilerplate header, assembled for the same
# self-scan reason.
APACHE_BOILERPLATE_LINE = "/// " + "li" + "censed under the Apa" + "che License\n"

SOURCE_BODY = "#include \"mdbx.h++\"\n\nTEST(suite, x) {\n  EXPECT_EQ(1, 1);\n}\n"


def build_tree(root, files):
    for rel, text in files.items():
        path = os.path.join(root, "tests", rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text)


def both_checks(files):
    """The lint's two checks on a synthetic tree: (violations, pending)."""
    with tempfile.TemporaryDirectory() as root:
        build_tree(root, files)
        return (clh.check_no_foreign_claim(root), clh.check_reference_sentence(root))


def test_clean_source_passes():
    # a source opening with the reference block: no violation, not pending
    assert both_checks({"ut/clean.c++": REFERENCE_BLOCK + SOURCE_BODY}) == ([], [])


def test_foreign_claim_is_flagged():
    # the foreign claims - a violation each, with the file's name: the
    # library's SPDX line (anywhere in the file) and the Apache boilerplate
    # opener; the issue asks this outright, no flag involved
    violations, pending = both_checks(
        {"ut/spdx.c++": APACHE_SPDX_LINE + "\n" + REFERENCE_BLOCK + SOURCE_BODY})
    assert len(violations) == 1 and pending == []
    assert violations[0].startswith("ut/spdx.c++: carries an")
    assert "tests/LICENCE" in violations[0]
    violations, pending = both_checks(
        {"ut/boiler.c++": APACHE_BOILERPLATE_LINE + REFERENCE_BLOCK + SOURCE_BODY})
    assert len(violations) == 1 and pending == []
    assert violations[0].startswith("ut/boiler.c++: opens with an Apache-2.0 boilerplate claim")


def test_reference_sentence_is_pending():
    # the sentence-less files - pending, not violations: a source without any
    # header, a source with the older proprietary notice, and a non-source
    # opening with such a notice
    violations, pending = both_checks({"ut/bare.c++": SOURCE_BODY})
    assert violations == [] and len(pending) == 1
    assert pending[0].startswith("ut/bare.c++: no reference license header")
    violations, pending = both_checks({"ut/old-form.c++": FOREIGN_BLOCK + SOURCE_BODY})
    assert violations == [] and len(pending) == 1
    assert pending[0].startswith("ut/old-form.c++: no reference license header")
    violations, pending = both_checks({"old.sh": FOREIGN_BLOCK.replace("/// ", "# ") + "#!/bin/sh\n"})
    assert violations == [] and len(pending) == 1
    assert pending[0].startswith("old.sh: opens with a license header without the")
    # a non-source without any license header is not listed at all
    assert both_checks({"script.sh": "#!/bin/sh\n\necho hi\n"}) == ([], [])


def test_require_header_flag(capsys):
    # --require-header turns the pending list into failures: the same file,
    # exit 0 without the flag and exit 1 with it (main() runs on a synthetic
    # tree through its argv, the ROOT global saved and restored)
    violations, pending = both_checks({"ut/bare.c++": SOURCE_BODY})
    assert violations == [] and len(pending) == 1
    saved_root = clh.ROOT
    try:
        with tempfile.TemporaryDirectory() as root:
            build_tree(root, {"ut/bare.c++": SOURCE_BODY})
            assert clh.main(["check-license-headers.py", root]) == 0
            assert "pending the owner's word" in capsys.readouterr().out
            assert clh.main(["check-license-headers.py", "--require-header", root]) == 1
            out = capsys.readouterr().out
            assert "license-header violations" in out
            assert "ut/bare.c++: no reference license header" in out
    finally:
        clh.ROOT = saved_root


def test_excluded_paths_are_ignored():
    # the same foreign content under the excluded relpaths - the license
    # document, the third-party stubs, the generated corpora - is ignored
    foreign = APACHE_SPDX_LINE + FOREIGN_BLOCK + SOURCE_BODY
    files = {rel: foreign for rel in ("LICENCE", "framework/stub/barrier.c",
                                      "ut/tools/golden/dump/gold.out",
                                      "ut/tools/fixtures/case.rc")}
    assert both_checks(files) == ([], [])
    # and the identical content one directory away is both a violation (the
    # SPDX line) and pending (no reference sentence): the exclusion is the
    # path, not the content
    violations, pending = both_checks(dict(files, **{"framework/moved.c": foreign}))
    assert len(violations) == 1 and len(pending) == 1
    assert violations[0].startswith("framework/moved.c:")
    assert pending[0].startswith("framework/moved.c:")


# The tree's state pending the owner's word (the issue's item 3), as of the
# base master: the four old-form non-sources, the eight old-form framework
# headers and the six sources without any header. They leave the pending
# list when the owner's word normalizes them - the list travels with that
# change.
TREE_PENDING = (
    "CMakeLists.txt", "battery-tmux.sh", "framework/CMakeLists.txt", "stochastic.sh",
    "framework/base.h++", "framework/chrono.h++", "framework/config.h++",
    "framework/keygen.h++", "framework/log.h++", "framework/osal.h++",
    "framework/test.h++", "framework/utils.h++",
    "ut/issues/copy-onto-self-gh0450.c++", "ut/issues/distance-fulldepth-dupset-gh0453.c++",
    "ut/issues/dupset-height-seek-gh0454.c++", "ut/issues/nested-begin-geo-undo-gh0448.c++",
    "ut/issues/put-current-dangling-gh0485.c++", "ut/issues/zero-length-replace-gh0444.c++")


def test_real_tree(capsys):
    # the tree the lint ships in: no foreign claim anywhere; the pending
    # list is exactly the manifest of today's sentence-less files - as many
    # entries as the manifest lists, and every one of them from it (a
    # nineteenth sentence-less file, or a manifest file that has got its
    # header, fails here); main() passes without the flag and fails with it
    # (the ROOT global saved and restored)
    root = os.path.dirname(os.path.dirname(_here))
    assert clh.check_no_foreign_claim(root) == []
    pending = clh.check_reference_sentence(root)
    assert len(pending) == len(TREE_PENDING), \
        "{} pending, the manifest lists {}".format(len(pending), len(TREE_PENDING))
    for entry in pending:
        assert entry.partition(":")[0] in TREE_PENDING, \
            "pending outside the manifest: " + entry
    saved_root = clh.ROOT
    try:
        assert clh.main(["check-license-headers.py", root]) == 0
        assert "pending the owner's word" in capsys.readouterr().out
        assert clh.main(["check-license-headers.py", "--require-header", root]) == 1
        assert "license-header violations" in capsys.readouterr().out
    finally:
        clh.ROOT = saved_root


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
