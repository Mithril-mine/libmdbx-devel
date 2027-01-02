#!/usr/bin/env python3
"""Sync the canonical skills into the workspace copies (skills/README.md).

The canonical skills live under `skills/` and are edited only there; the
copies under `.agents/skills/` (the ZCode workspace discovery path) and
`.opencode/skills/` (the opencode discovery path) are generated. Each
canonical skill contributes exactly one file, `SKILL.md`:

- the frontmatter is kept as is;
- a marker line follows it, naming the canonical source and this script,
  so that an edit made in a copy is recognized as a lost edit;
- every relative markdown link whose target exists is rewritten to point
  at the same canonical target from the copy's location (a copy sits at
  `<output-root>/<name>/SKILL.md` - the same depth as
  `skills/<area>/<name>/SKILL.md`, one deeper than a standalone
  `skills/<name>/SKILL.md` - so the relative links are re-expressed);
- a relative link whose target does not exist is an error, not a copied
  defect: the canonical skills must not carry dead links
  (AGENTS.md, "Build & CI hygiene" - stale references are bugs,
  `@anchor:agents-md-build-ci`).

The discovered canonical skills:

    skills/profiles/*/SKILL.md
    skills/shared/*/SKILL.md
    skills/superpowers/*/SKILL.md
    skills/cpp/modern-cpp-en/SKILL.md
    skills/refactor/SKILL.md
    skills/libmdbx-amalgamated/SKILL.md

Default mode writes the copies and removes only generated skill directories
that have no canonical source: a directory is a generated copy only when its
`SKILL.md` carries the generated-from marker as its own line immediately
after the frontmatter (the shape `render()` writes), so a local skill that
merely quotes the marker in its body is not a generated copy - neither a
local ungenerated skill, an untracked directory nor such a quoting file is
touched; the cleanup removes only the generated `SKILL.md` and the directory
itself only when it becomes empty (other files stay). A local ungenerated
`SKILL.md` with the same name as a canonical skill is a conflict: before any
write the run stops with an error (exit 2) keeping the local file, and
`--check` reports it as a violation. `README.md` files are never removed.
`--check` writes nothing and exits non-zero when a copy is missing, stale,
extra or conflicting — the CI gate (`ci-dispatch.yml`, the validate-config
job) runs it to keep the copies from drifting after a canonical edit.

Serialized repo-relative paths (the marker source and the rewritten link
targets) always use forward slashes, whatever the OS separator is; filesystem
operations keep the native OS paths.

Exit codes: 0 - in sync; 1 - `--check` found stale/missing/extra/conflicting
copies; 2 - a hard error (a dead relative link target, a malformed
frontmatter, a local ungenerated skill of a canonical name).
`--root` names the repository root (for the tests); the default is the
root this file's directory (`tests/ci`) hangs from.

Run: python3 tests/ci/sync_skills.py [--check] [--root ROOT]
"""

import argparse
import glob
import os
import re
import sys

# The canonical SKILL.md paths, relative to the repository root. The
# first three are per-area globs, the rest are the standalone skills.
CANONIC_PATTERNS = (
    "skills/profiles/*/SKILL.md",
    "skills/shared/*/SKILL.md",
    "skills/superpowers/*/SKILL.md",
    "skills/cpp/modern-cpp-en/SKILL.md",
    "skills/refactor/SKILL.md",
    "skills/libmdbx-amalgamated/SKILL.md",
)

# The workspace copy roots, relative to the repository root: each
# canonical `skills/<area>/<name>/SKILL.md` is generated into
# `<root>/<output>/<name>/SKILL.md` of every directory listed here.
OUTPUT_ROOTS = (".agents/skills", ".opencode/skills")

MARKER = ("<!-- generated from {source} "
          "by tests/ci/sync_skills.py; do not edit -->")

# A generated skill copy carries the marker; only a directory whose SKILL.md
# carries it is a generated copy eligible for extra-copy cleanup.
GENERATED_MARKER_RE = re.compile(
    r"<!-- generated from .+ by tests/ci/sync_skills\.py; do not edit -->")

# A markdown link or image: the text part may not carry ']'; the target
# may not carry whitespace or ')' (the targets of the skills are paths
# and URLs without spaces).
LINK_RE = re.compile(r"(!?\[[^\]]*\]\()([^)\s]+)(\))")

FRONTMATTER_RE = re.compile(r"\A---\n.*?\n---\n", re.S)

# A target the rewriting does not touch: an absolute URL, a scheme-carrying
# target or a pure in-document fragment (the body is copied verbatim, so
# the fragment resolves inside the copy the same way).
SKIP_TARGET_RE = re.compile(r"\A(?:[A-Za-z][A-Za-z0-9+.\-]+:|#)")


class SyncError(Exception):
    """A hard error: the copies cannot be derived from the canonical tree."""


def serialize_path(path):
    """A repo-relative path as serialized into the generated files (the
    marker source, the rewritten link targets): always forward slashes,
    whatever the OS separator is. Filesystem operations keep native paths."""
    return path.replace("\\", "/")


def repo_root():
    """The repository root: the tree this file's `tests/ci` hangs from."""
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.dirname(os.path.dirname(here))


def discover_canonical(root):
    """The sorted canonical SKILL.md paths, relative to *root*."""
    found = set()
    for pattern in CANONIC_PATTERNS:
        found.update(glob.glob(os.path.join(root, pattern)))
    root = os.path.abspath(root)
    return sorted(os.path.relpath(p, root) for p in found)


def skill_name(canonical_rel):
    """The skill name: the directory carrying its SKILL.md."""
    return os.path.basename(os.path.dirname(canonical_rel))


def split_frontmatter(text):
    """Split the frontmatter block off; the block itself is mandatory."""
    match = FRONTMATTER_RE.match(text)
    if not match:
        raise SyncError("no frontmatter block")
    return text[:match.end()], text[match.end():]


def rewrite_links(body, source_rel, copy_dir_abs, root):
    """Rewrite the relative markdown links of *body* for a copy location.

    Every relative target is resolved against the source file's directory
    (the canonical location) and re-expressed relative to *copy_dir_abs*,
    so both point at the same file of the repository. A target that does
    not exist is a SyncError - the copies must not inherit a dead link.
    """
    source_dir_abs = os.path.dirname(os.path.join(root, source_rel))

    def replace(match):
        head, target, tail = match.groups()
        if SKIP_TARGET_RE.match(target):
            return head + target + tail
        path, sep, fragment = target.partition("#")
        if not path:
            return head + target + tail
        resolved = os.path.normpath(os.path.join(source_dir_abs, path))
        if not os.path.exists(resolved):
            raise SyncError(
                "%s: dead relative link target %r (resolved %s)"
                % (serialize_path(source_rel), target,
                   serialize_path(os.path.relpath(resolved,
                                                   os.path.abspath(root)))))
        rewritten = serialize_path(os.path.relpath(resolved, copy_dir_abs))
        return head + rewritten + (sep + fragment if sep else "") + tail

    return LINK_RE.sub(replace, body)


def render(canonical_rel, root, output_root_rel):
    """The text of the copy of *canonical_rel* under *output_root_rel*."""
    source_abs = os.path.join(root, canonical_rel)
    with open(source_abs, encoding="utf-8") as f:
        text = f.read()
    front, body = split_frontmatter(text)
    copy_dir_abs = os.path.join(root, output_root_rel, skill_name(canonical_rel))
    body = rewrite_links(body, canonical_rel, copy_dir_abs, root)
    marker = MARKER.format(source=serialize_path(canonical_rel))
    return front + "\n" + marker + "\n\n" + body.lstrip("\n")


def check_sync(root):
    """The stale/missing/extra/conflicting copies; nothing is written."""
    canonical = discover_canonical(root)
    violations = []
    for copy_rel, canonical_rel in _local_conflicts(root, canonical):
        violations.append("conflict: %s (a local ungenerated skill named "
                          "like the canonical %s; the local file is kept)"
                          % (serialize_path(copy_rel),
                             serialize_path(canonical_rel)))
    for output_root_rel in OUTPUT_ROOTS:
        for canonical_rel in canonical:
            copy_rel = os.path.join(output_root_rel, skill_name(canonical_rel),
                                    "SKILL.md")
            copy_abs = os.path.join(root, copy_rel)
            expected = render(canonical_rel, root, output_root_rel)
            if not os.path.exists(copy_abs):
                violations.append("missing: %s (canonical %s)"
                                  % (serialize_path(copy_rel),
                                     serialize_path(canonical_rel)))
                continue
            with open(copy_abs, encoding="utf-8") as f:
                actual = f.read()
            if actual != expected:
                violations.append("stale: %s (canonical %s)"
                                  % (serialize_path(copy_rel),
                                     serialize_path(canonical_rel)))
        for extra in extra_dirs(root, output_root_rel, canonical):
            violations.append("extra: %s (no canonical source)"
                              % serialize_path(extra))
    return violations


def _generated_marker_line(text):
    """The generated-from marker of a generated copy: its own line
    immediately after the frontmatter block - the shape ``render()``
    writes. None when the text has no frontmatter block or does not carry
    the marker on that line: a marker quoted anywhere else in the body
    (a local skill citing the generated-from format) does not make the
    file a generated copy."""
    try:
        _, body = split_frontmatter(text)
    except SyncError:
        return None
    lines = body.split("\n")  # lines[0] is empty: the blank after '---'
    match = GENERATED_MARKER_RE.match(lines[1]) if len(lines) > 1 else None
    return match.group(0) if match else None


def _is_generated_copy(dir_abs):
    """Whether *dir_abs* carries a SKILL.md generated by this script: the
    marker as its own line right after the frontmatter."""
    skill_abs = os.path.join(dir_abs, "SKILL.md")
    if not os.path.isfile(skill_abs):
        return False
    try:
        with open(skill_abs, encoding="utf-8") as f:
            text = f.read()
    except (OSError, UnicodeError):
        return False
    return _generated_marker_line(text) is not None


def _local_conflicts(root, canonical):
    """The target SKILL.md files that exist but are not generated copies:
    local skills (or unknown content) with the same name as a canonical
    skill. Each is ``(copy_rel, canonical_rel)`` - the generator must not
    overwrite them, the local file wins."""
    conflicts = []
    for output_root_rel in OUTPUT_ROOTS:
        for canonical_rel in canonical:
            copy_rel = os.path.join(output_root_rel, skill_name(canonical_rel),
                                    "SKILL.md")
            copy_abs = os.path.join(root, copy_rel)
            if not os.path.isfile(copy_abs):
                continue
            if not _is_generated_copy(os.path.dirname(copy_abs)):
                conflicts.append((copy_rel, canonical_rel))
    return conflicts


def extra_dirs(root, output_root_rel, canonical):
    """Generated skill directories without a canonical source.

    A directory is treated as an extra generated copy only when its SKILL.md
    carries the generated-from marker; a local ungenerated skill or any other
    directory outside the canonical names is ignored and preserved."""
    output_abs = os.path.join(root, output_root_rel)
    if not os.path.isdir(output_abs):
        return []
    names = {skill_name(rel) for rel in canonical}
    extras = []
    for entry in sorted(os.listdir(output_abs)):
        dir_abs = os.path.join(output_abs, entry)
        if entry in names or not os.path.isdir(dir_abs):
            continue
        if _is_generated_copy(dir_abs):
            extras.append(os.path.join(output_root_rel, entry))
    return extras


def write_sync(root):
    """Write the copies; remove the extra generated skill directories.

    A local ungenerated SKILL.md named like a canonical skill is a
    conflict: the run stops with a SyncError before anything is written
    or removed - the local file is kept, the copies are not touched."""
    canonical = discover_canonical(root)
    conflicts = _local_conflicts(root, canonical)
    if conflicts:
        raise SyncError(
            "refusing to overwrite local ungenerated SKILL.md: %s - rename "
            "the local skill or remove it (the local file is kept)"
            % "; ".join(serialize_path(copy_rel)
                        for copy_rel, _ in conflicts))
    for output_root_rel in OUTPUT_ROOTS:
        os.makedirs(os.path.join(root, output_root_rel), exist_ok=True)
        for canonical_rel in canonical:
            copy_dir_abs = os.path.join(root, output_root_rel,
                                        skill_name(canonical_rel))
            os.makedirs(copy_dir_abs, exist_ok=True)
            expected = render(canonical_rel, root, output_root_rel)
            with open(os.path.join(copy_dir_abs, "SKILL.md"), "w",
                      encoding="utf-8") as f:
                f.write(expected)
        # A generated skill directory with no canonical source is a leftover
        # of a rename or a deletion: remove only the generated SKILL.md and
        # the directory when it becomes empty; untracked files and
        # non-generated directories stay intact.
        for extra in extra_dirs(root, output_root_rel, canonical):
            extra_abs = os.path.join(root, extra)
            try:
                os.remove(os.path.join(extra_abs, "SKILL.md"))
            except FileNotFoundError:
                pass  # the SKILL.md may already be gone since the listing
            try:
                os.rmdir(extra_abs)
            except OSError:
                pass  # not empty (untracked files) or already gone


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true",
                        help="report the stale/missing/extra copies, "
                             "write nothing")
    parser.add_argument("--root", default=repo_root(),
                        help="the repository root (default: the root of "
                             "this script's tree)")
    args = parser.parse_args(argv)
    root = args.root
    try:
        if args.check:
            violations = check_sync(root)
        else:
            write_sync(root)
            violations = check_sync(root)
            if violations:
                raise SyncError("the written tree is not in sync: %s"
                                % "; ".join(violations))
    except SyncError as exc:
        print("sync_skills: error: %s" % exc, file=sys.stderr)
        return 2
    if violations:
        for line in violations:
            print("sync_skills: %s" % line)
        print("sync_skills: %d violation(s); run without --check to "
              "regenerate" % len(violations), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
