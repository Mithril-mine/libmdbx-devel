"""Tests of the skills sync (sync_skills() of tests/ci/sync_skills.py -
skills/README.md, the canonical-to-generated copy of the skills): the
canonical SKILL.md under `skills/` is discovered by the fixed pattern
list and generated as `SKILL.md` alone into `.agents/skills/<name>/` and
`.opencode/skills/<name>/`; the copy keeps the frontmatter verbatim and
carries the generated-from marker naming the canonical source and this
script; every relative markdown link whose target exists is rewritten to
the same canonical target from the copy's location - a sibling-skill
path, a references/ file of the same skill, an intra-skill LICENSE, a
directory target, a fragment (kept) and an absolute URL (untouched) -
while a dead relative target is an error (exit 2), not a copied defect;
`--check` writes nothing and exits 0 on a fresh tree, 1 naming the
stale (an edited copy), the missing (a removed copy), the extra (a
generated skill directory with no canonical source - only a directory whose
SKILL.md carries the generated-from marker as its own line immediately
after the frontmatter, so a local skill quoting the marker in its body is
preserved) and the conflict (a local ungenerated SKILL.md named like a
canonical skill); the write mode repairs the stale/missing/extra and stops
with exit 2 before any write on a conflict, keeping the local file, the
README.md of the copy roots and leaving non-generated directories and
untracked files intact; a generated target is overwritten normally;
serialized repo-relative paths
(the marker source and the rewritten link targets) use forward slashes even
when the OS separator is a backslash; `--root` relocates the whole tree,
and the docstring names every case.
The cases, named for the check at the bottom of this file:
test_rewrites_relative_links_for_copy_location,
test_preserves_frontmatter_and_adds_marker,
test_fragment_and_absolute_targets_are_untouched,
test_dead_relative_target_is_exit_two,
test_check_mode_passes_on_fresh_tree,
test_check_mode_names_stale_missing_extra,
test_write_mode_repairs_stale_missing_extra_and_keeps_readme,
test_write_mode_is_idempotent,
test_readme_quoting_the_marker_is_not_a_copy,
test_extra_non_generated_dir_is_preserved,
test_local_skill_quoting_marker_in_body_is_preserved,
test_check_mode_names_a_local_conflict,
test_write_mode_refuses_local_conflict_before_any_writes,
test_generated_target_is_overwritten_without_conflict,
test_extra_generated_dir_with_untracked_file_keeps_file,
test_extra_generated_dir_without_other_files_is_removed,
test_serialized_paths_use_forward_slashes,
test_rewrite_links_normalizes_windows_separators,
test_docstring_enumerates_every_case.
Run: python3 -m pytest tests/ci/test_sync_skills.py -q"""

import importlib.util
import os
import subprocess
import sys

import pytest

_here = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location(
    "sync_skills_under_test", os.path.join(_here, "sync_skills.py"))
ss = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ss)

CANONIC = "skills/shared/demo/SKILL.md"

GHOST_COPY = ("---\nname: ghost\ndescription: x\n---\n\n"
              "<!-- generated from skills/shared/ghost/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->\n\n# Ghost\n")

DEMO = """---
name: demo
description: A demo skill for the sync test.
---

# Demo

Siblings: [hygiene](../memory-hygiene/SKILL.md) and
[nearby](../references/approach-bank.md) plus the
[license](LICENSE) and the [references](references/) of this skill;
remote: [libmdbx](https://libmdbx.dqdkfa.ru); same-doc: [rules](#rules).
"""


def _write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def _read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


@pytest.fixture
def tree(tmp_path):
    """A minimal canonical tree with one demo skill."""
    root = str(tmp_path)
    _write(os.path.join(root, CANONIC), DEMO)
    _write(os.path.join(root, "skills/shared/references/approach-bank.md"),
           "# Approach bank\n")
    _write(os.path.join(root, "skills/shared/demo/LICENSE"), "MIT\n")
    os.makedirs(os.path.join(root, "skills/shared/demo/references"), exist_ok=True)
    _write(os.path.join(root, "skills/shared/memory-hygiene/SKILL.md"),
           "---\nname: memory-hygiene\ndescription: x\n---\n\n# Hygiene\n")
    return root


def _run(root, *args):
    return subprocess.run(
        [sys.executable, os.path.join(_here, "sync_skills.py"), "--root", root]
        + list(args), capture_output=True, text=True)


def _demo_copy(root, output_root=".opencode/skills"):
    return _read(os.path.join(root, output_root, "demo", "SKILL.md"))


def test_rewrites_relative_links_for_copy_location(tree):
    assert _run(tree).returncode == 0
    copy = _demo_copy(tree)
    # every relative target resolves to the same canonical file from the
    # copy's location: the copy dir is three levels below the root, the
    # same depth as `skills/shared/demo/`, but under a different path
    assert "(../../../skills/shared/memory-hygiene/SKILL.md)" in copy
    assert "(../../../skills/shared/references/approach-bank.md)" in copy
    assert "(../../../skills/shared/demo/LICENSE)" in copy
    assert "(../../../skills/shared/demo/references)" in copy
    # both workspace roots get the same copy
    assert _demo_copy(tree, ".agents/skills") == copy


def test_preserves_frontmatter_and_adds_marker(tree):
    assert _run(tree).returncode == 0
    copy = _demo_copy(tree)
    assert copy.startswith(DEMO[:DEMO.index("\n---\n") + len("\n---\n")])
    marker = ("<!-- generated from skills/shared/demo/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    assert marker in copy
    assert copy.index("---\n", 4) < copy.index(marker)


def test_fragment_and_absolute_targets_are_untouched(tree):
    assert _run(tree).returncode == 0
    copy = _demo_copy(tree)
    assert "(https://libmdbx.dqdkfa.ru)" in copy
    assert "(#rules)" in copy


def test_dead_relative_target_is_exit_two(tmp_path):
    root = str(tmp_path)
    _write(os.path.join(root, CANONIC),
           "---\nname: demo\ndescription: x\n---\n\n[no](no-such.md)\n")
    result = _run(root)
    assert result.returncode == 2
    assert "dead relative link target" in result.stderr
    # --check fails the same way without writing
    assert _run(root, "--check").returncode == 2


def test_check_mode_passes_on_fresh_tree(tree):
    assert _run(tree).returncode == 0
    result = _run(tree, "--check")
    assert result.returncode == 0
    assert result.stdout == ""


def test_check_mode_names_stale_missing_extra(tree):
    assert _run(tree).returncode == 0
    # stale: an edit made in a copy (the marker stays - the copy is still
    # the generator's output, only its content drifted)
    _write(os.path.join(tree, ".opencode/skills/demo/SKILL.md"),
           ss.render(CANONIC, tree, ".opencode/skills")
           + "\nan edited tail\n")
    # missing: a copy removed
    os.remove(os.path.join(tree, ".agents/skills/demo/SKILL.md"))
    # extra: a generated skill directory with no canonical source
    _write(os.path.join(tree, ".opencode/skills/ghost/SKILL.md"), GHOST_COPY)
    result = _run(tree, "--check")
    assert result.returncode == 1
    assert "stale: .opencode/skills/demo/SKILL.md" in result.stdout
    assert "missing: .agents/skills/demo/SKILL.md" in result.stdout
    assert "extra: .opencode/skills/ghost" in result.stdout
    # nothing was written by --check
    assert _read(os.path.join(tree, ".opencode/skills/demo/SKILL.md")) \
        .endswith("an edited tail\n")


def test_write_mode_repairs_stale_missing_extra_and_keeps_readme(tree):
    assert _run(tree).returncode == 0
    _write(os.path.join(tree, ".opencode/skills/demo/SKILL.md"),
           ss.render(CANONIC, tree, ".opencode/skills")
           + "\nan edited tail\n")
    os.remove(os.path.join(tree, ".agents/skills/demo/SKILL.md"))
    _write(os.path.join(tree, ".opencode/skills/ghost/SKILL.md"), GHOST_COPY)
    readme = os.path.join(tree, ".opencode/skills/README.md")
    _write(readme, "# Active skills\n")
    assert _run(tree).returncode == 0
    assert _demo_copy(tree) == ss.render(CANONIC, tree, ".opencode/skills")
    assert os.path.exists(os.path.join(tree, ".agents/skills/demo/SKILL.md"))
    assert not os.path.exists(os.path.join(tree, ".opencode/skills/ghost"))
    assert _read(readme) == "# Active skills\n"
    assert _run(tree, "--check").returncode == 0


def test_write_mode_is_idempotent(tree):
    assert _run(tree).returncode == 0
    first = _demo_copy(tree)
    assert _run(tree).returncode == 0
    assert _demo_copy(tree) == first


def test_readme_quoting_the_marker_is_not_a_copy(tree):
    assert _run(tree).returncode == 0
    # a copy-root README quoting the generated-from marker (the way
    # .opencode/skills/README.md cites it as text) is not a generated
    # copy - only `<output-root>/<name>/SKILL.md` files are - so it is
    # not reported extra and the write mode keeps it as is
    marker = ("<!-- generated from skills/shared/demo/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    readme = os.path.join(tree, ".agents/skills/README.md")
    text = "# Active skills\n\nthe marker is\n  `" + marker + "`\n"
    _write(readme, text)
    assert _run(tree).returncode == 0
    assert _read(readme) == text
    assert _run(tree, "--check").returncode == 0


def test_extra_non_generated_dir_is_preserved(tree):
    assert _run(tree).returncode == 0
    local = os.path.join(tree, ".opencode/skills/local")
    local_skill = ("---\nname: local\ndescription: x\n---\n\n# Local\n")
    _write(os.path.join(local, "SKILL.md"), local_skill)
    _write(os.path.join(local, "notes.md"), "keep\n")
    result = _run(tree, "--check")
    assert result.returncode == 0
    assert "extra:" not in result.stdout
    assert _run(tree).returncode == 0
    assert _read(os.path.join(local, "SKILL.md")) == local_skill
    assert _read(os.path.join(local, "notes.md")) == "keep\n"
    assert _run(tree, "--check").returncode == 0


def test_local_skill_quoting_marker_in_body_is_preserved(tree):
    assert _run(tree).returncode == 0
    local = os.path.join(tree, ".agents/skills/local")
    marker = ("<!-- generated from skills/shared/ghost/SKILL.md "
              "by tests/ci/sync_skills.py; do not edit -->")
    # the marker quoted on its own line deep in the body (a local skill
    # citing the generated-from format) is not the marker line the
    # generator writes - that one sits immediately after the frontmatter
    local_skill = ("---\nname: local\ndescription: x\n---\n\n"
                   "# Local\n\n"
                   "generated copies carry a marker like:\n"
                   + marker + "\n")
    _write(os.path.join(local, "SKILL.md"), local_skill)
    result = _run(tree, "--check")
    assert result.returncode == 0
    assert "extra:" not in result.stdout
    assert "conflict:" not in result.stdout
    assert _run(tree).returncode == 0
    assert _read(os.path.join(local, "SKILL.md")) == local_skill


def _plant_local_demo(root, output_root=".opencode/skills"):
    """A local ungenerated skill with the name of the canonical demo."""
    local_skill = ("---\nname: demo\ndescription: a local skill of mine\n"
                   "---\n\n# My own demo\n")
    _write(os.path.join(root, output_root, "demo", "SKILL.md"), local_skill)
    return local_skill


def test_check_mode_names_a_local_conflict(tree):
    local_skill = _plant_local_demo(tree)
    result = _run(tree, "--check")
    assert result.returncode == 1
    assert "conflict: .opencode/skills/demo/SKILL.md" in result.stdout
    # --check wrote nothing: the local file is untouched
    assert _read(os.path.join(tree, ".opencode/skills/demo/SKILL.md")) \
        == local_skill
    assert not os.path.exists(os.path.join(tree, ".agents/skills/demo"))


def test_write_mode_refuses_local_conflict_before_any_writes(tree):
    local_skill = _plant_local_demo(tree)
    result = _run(tree)
    assert result.returncode == 2
    assert "refusing to overwrite local ungenerated SKILL.md" in result.stderr
    # stopped before any write: the local file is kept as is and no copy
    # was written into the other output root either
    assert _read(os.path.join(tree, ".opencode/skills/demo/SKILL.md")) \
        == local_skill
    assert not os.path.exists(os.path.join(tree, ".agents/skills/demo"))
    # once the local file is renamed away, the sync succeeds
    os.remove(os.path.join(tree, ".opencode/skills/demo", "SKILL.md"))
    assert _run(tree).returncode == 0
    assert _demo_copy(tree) == ss.render(CANONIC, tree, ".opencode/skills")


def test_generated_target_is_overwritten_without_conflict(tree):
    assert _run(tree).returncode == 0
    # an existing copy that carries the generator's marker (right after
    # the frontmatter) is the generator's own output - overwritten
    # normally, no conflict raised
    _write(os.path.join(tree, ".opencode/skills/demo/SKILL.md"),
           GHOST_COPY.replace("ghost", "demo"))
    assert _run(tree).returncode == 0
    assert _demo_copy(tree) == ss.render(CANONIC, tree, ".opencode/skills")
    assert _run(tree, "--check").returncode == 0


def test_extra_generated_dir_with_untracked_file_keeps_file(tree):
    assert _run(tree).returncode == 0
    ghost = os.path.join(tree, ".opencode/skills/ghost")
    _write(os.path.join(ghost, "SKILL.md"), GHOST_COPY)
    _write(os.path.join(ghost, "notes.md"), "untracked\n")
    result = _run(tree, "--check")
    assert result.returncode == 1
    assert "extra: .opencode/skills/ghost" in result.stdout
    assert _run(tree).returncode == 0
    assert not os.path.exists(os.path.join(ghost, "SKILL.md"))
    assert _read(os.path.join(ghost, "notes.md")) == "untracked\n"
    assert os.path.isdir(ghost)
    assert _run(tree, "--check").returncode == 0


def test_extra_generated_dir_without_other_files_is_removed(tree):
    assert _run(tree).returncode == 0
    ghost = os.path.join(tree, ".opencode/skills/ghost")
    _write(os.path.join(ghost, "SKILL.md"), GHOST_COPY)
    assert _run(tree, "--check").returncode == 1
    assert _run(tree).returncode == 0
    assert not os.path.exists(ghost)
    assert _run(tree, "--check").returncode == 0


def test_serialized_paths_use_forward_slashes():
    assert (ss.serialize_path("skills\\shared\\demo\\SKILL.md")
            == "skills/shared/demo/SKILL.md")
    assert (ss.serialize_path("skills/shared/demo/SKILL.md")
            == "skills/shared/demo/SKILL.md")


def test_rewrite_links_normalizes_windows_separators(tree, monkeypatch):
    real_relpath = os.path.relpath

    def backslash_relpath(path, start):
        return real_relpath(path, start).replace("/", "\\")

    monkeypatch.setattr(ss.os.path, "relpath", backslash_relpath)
    rendered = ss.render(CANONIC, tree, ".opencode/skills")
    assert "(../../../skills/shared/memory-hygiene/SKILL.md)" in rendered
    assert "(../../../skills/shared/references/approach-bank.md)" in rendered
    assert "\\" not in rendered


def test_docstring_enumerates_every_case():
    doc = __doc__
    for name in sorted(globals()):
        if name.startswith("test_"):
            assert name in doc, "the docstring misses %s" % name
