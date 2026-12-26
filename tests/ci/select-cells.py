#!/usr/bin/env python3
"""Infra v3 (C1): diff -> cell selection (CI v3.5 model, no path_zones).

Maps the changed paths onto a three-tier policy:
  * inert: every changed path is docs/** or a repository-root *.md -> an
    empty selection, exit 0 with empty stdout (the explicit marker the
    orchestrator reads as "skip the gate"): no build cell compiles or runs
    any of it. skynet/**, examples/** and markdown outside docs/ are NOT
    inert (live code and agent infrastructure) - they fall through to the
    prefix policy as before. The inert answer carries a second attribute,
    dist-relevant: an inert diff containing a repository-root *.md keeps
    the dist proof running (the archive's cargo - README.md, ChangeLog.md,
    AGENTS.md, SECURITY.md, CONTRIBUTING-for-amalgama.md - is built by
    literal make rules that a rename or a removal breaks), while a diff
    entirely under docs/** reaches no literal rule and skips it too;
  * any change touching a "common prefix" (src/, cmake/, CMakeLists.txt,
    mdbx.h, mdbx.h++, mdbx++/, GNUmakefile, Makefile, tests/ut/,
    tests/framework/, tests/ci/, .github/workflows/) -> the change-addressed
    gate = union(push-quick, win-gate);
  * otherwise (docs/, skynet/, isolated files) -> push-quick.
An error inside the inert detection fails open to the prefix policy (a
docs-only diff then selects push-quick, never nothing): an error may add
CI, never subtract it.
A gate covers the full Windows axis matrix (see validate-config.py), so a
breakage in common code is always seen on every platform/toolset.

Usage:
  tests/ci/select-cells.py [--base <ref>] [path...]
  tests/ci/select-cells.py                    # changed = git diff vs base
  tests/ci/select-cells.py src/cursor.c        # explicit paths
  tests/ci/select-cells.py --profile NAME      # fixed profile (gate/others)
  tests/ci/select-cells.py --profile fail-safe # the gate plus `full` (the fail-safe)
  tests/ci/select-cells.py --cap N             # shrink to N diverse cells

--profile NAME names one profile of the cell registry (tests/ci/config.json)
or one of the composed names, each standing for a union of profiles (see
COMPOSED_MEMBERSHIP below for their composition and purpose).

Output: newline-separated cell ids on stdout; stats on stderr.
Exit: 0 = ok (an empty stdout - from explicit paths or from git-diff-derived
      ones alike - is the inert tier: no build cells), 1 = nothing selected,
      2 = usage/error."""

import argparse
import fnmatch
import json
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
REGISTRY = REPO_ROOT / "tests" / "ci" / "config.json"

# The default change-selection base: the repository's default branch (the
# remote-qualified form). This is the single Python spelling of it — the
# orchestrator derives its fallback candidate from it — and the shell and
# workflow spellings are pinned to this constant by tests/ci/validate-config.py
# (both check commands). The former default `origin/devel` named a branch the
# repository does not have, so the documented no-argument run failed
# (https://github.com/Mithril-mine/libmdbx-devel/issues/896).
DEFAULT_BASE = "origin/master"


def git(args):
    return subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, text=True)


def profile_cells(cfg, name):
    prof = cfg.get("profiles", {})
    if name not in prof:
        print(f"select-cells: unknown profile '{name}'", file=sys.stderr)
        return None
    return list(prof[name])


def _union_cells(cfg, names):
    """The cells of the named profiles, deduplicated, order-preserving."""
    seen = set()
    out = []
    profiles = cfg.get("profiles", {})
    for name in names:
        for cid in profiles.get(name, []):
            if cid not in seen:
                seen.add(cid)
                out.append(cid)
    return out


# The composed names stand for a union of profiles rather than for one
# profile; the membership table below is the single source of their tuples
# and `composed_cells()` the one accessor over `_union_cells()`.
#   change-addressed   union(push-quick, win-gate): the gate a common change runs
#   fail-safe          union(push-quick, win-gate, full): never less than an
#                      ordinary push - it contains every cell an ordinary push
#                      runs, so a run without a diff anchor — or one that failed
#                      inside the orchestrator — never checks less than an
#                      ordinary push
#                      (https://github.com/Mithril-mine/libmdbx-devel/issues/722)
#   win-nightly-gate   union(win-gate, win-nightly): the Windows nightly
#                      platform gate of ci-windows.yml - the win-gate cells keep
#                      their nightly full-scope run; the win-nightly profile
#                      carries the settled option-deviation cells
COMPOSED_MEMBERSHIP = {
    "change-addressed": ("push-quick", "win-gate"),
    "fail-safe": ("push-quick", "win-gate", "full"),
    "win-nightly-gate": ("win-gate", "win-nightly"),
}


def composed_cells(cfg, name):
    """union(COMPOSED_MEMBERSHIP[name]), deduplicated, order-preserving."""
    return _union_cells(cfg, COMPOSED_MEMBERSHIP[name])


def change_addressed_cells(cfg):
    """union(push-quick, win-gate), deduplicated, order-preserving. The
    validator's axis-coverage proof consumes this accessor too —
    `gated_cells()` of tests/ci/validate-config.py imports it instead of
    building the union a second time, so the gate proven by `check-coverage`
    is the gate the workflows run
    (https://github.com/Mithril-mine/libmdbx-devel/issues/762)."""
    return composed_cells(cfg, "change-addressed")


def failsafe_cells(cfg):
    """union(push-quick, win-gate, full), deduplicated, order-preserving: the
    orchestrator's fail-safe selection (never less than an ordinary push)."""
    return composed_cells(cfg, "fail-safe")


def hits_common(cfg, paths):
    prefixes = cfg.get("common_prefixes", [])
    for p in paths:
        for pref in prefixes:
            if p == pref or p.startswith(pref):
                return True
    return False


def is_inert_path(path):
    """One inert path: under docs/, or a repository-root *.md (a case-sensitive
    fnmatch over the bare name only - a markdown file in any other directory,
    skynet/** included, is not inert: the directories hold live code and agent
    infrastructure). A bare name entering the docs namespace (`docs`,
    `docs.md`) is not inert either: it would shadow the documentation tree's
    own name, and the conservative reading only ever adds CI (the review's
    edge pins)."""
    if path.startswith("docs/"):
        return True
    return ("/" not in path and not path.startswith("docs")
            and fnmatch.fnmatchcase(path, "*.md"))


def hits_inert(paths):
    """The inert tier: EVERY changed path is inert. An empty path list is
    not inert (a no-op diff is refused by the caller, not skipped)."""
    return bool(paths) and all(is_inert_path(p) for p in paths)


def is_docs_path(path):
    """One docs/ path: under the documentation tree, which the archive
    assembles dynamically (docs/ru, docs/en enter DIST_EXTRA via ls-files)
    and whose renames no literal make rule can break."""
    return path.startswith("docs/")


def hits_docs_only(paths):
    """The dist-skip marker of the inert tier: EVERY changed path is under
    docs/, so the diff reaches none of the archive's literal make rules
    (the root *.md cargo of DIST_EXTRA - README.md, ChangeLog.md, AGENTS.md,
    SECURITY.md, CONTRIBUTING-for-amalgama.md - is built by literal names).
    An empty path list is not docs-only."""
    return bool(paths) and all(is_docs_path(p) for p in paths)


def select_for_paths(cfg, paths):
    """The three-tier policy over an explicit path list; returns
    (cell ids, tier, dist-relevant) with tier 'inert' | 'common' |
    'push-quick'. dist-relevant is the second attribute of the inert answer:
    False only when every path is under docs/** (the dist proof may skip),
    True when the diff carries any path outside docs/** - for an inert diff
    that is the repository-root *.md cargo with its literal make rules. The
    inert detection fails open: an error inside hits_inert() degrades to the
    prefix policy, so a broken detection selects push-quick for a docs-only
    diff instead of nothing - an error may only add CI."""
    try:
        if hits_inert(paths):
            return [], "inert", not hits_docs_only(paths)
    except Exception as e:  # noqa: BLE001 — fail open toward more CI
        print(f"select-cells: inert-diff detection failed ({e}); falling "
              f"through to the path-prefix policy", file=sys.stderr)
    if hits_common(cfg, paths):
        return change_addressed_cells(cfg), "common", not hits_docs_only(paths)
    return profile_cells(cfg, "push-quick") or [], "push-quick", \
        not hits_docs_only(paths)


def build_parser():
    """The CLI surface, built separately from main() so the consistency
    check of tests/ci/validate-config.py can pin the --base default to the
    DEFAULT_BASE constant by import (no source scraping)."""
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--base", default=DEFAULT_BASE)
    parser.add_argument("--profile")
    parser.add_argument("--cap", type=int, default=0)
    parser.add_argument("paths", nargs="*")
    parser.add_argument("-h", "--help", action="store_true")
    return parser


def main():
    parser = build_parser()
    args = parser.parse_args()

    if args.help:
        print(__doc__.strip())
        return 0

    cfg = json.loads(REGISTRY.read_text(encoding="utf-8"))

    if args.profile:
        if args.profile in COMPOSED_MEMBERSHIP:
            result = composed_cells(cfg, args.profile)
        else:
            result = profile_cells(cfg, args.profile)
        if result is None:
            return 1
    else:
        paths = list(args.paths)
        if not paths:
            base = args.base
            r = git(["rev-parse", "--verify", "-q", base])
            if r.returncode != 0:
                print(f"select-cells: base '{base}' not found (give --base or paths)",
                      file=sys.stderr)
                return 1
            paths = git(["diff", "--name-only", f"{base}...HEAD"]).stdout.splitlines()
            paths += git(["diff", "--name-only"]).stdout.splitlines()
            paths += git(["ls-files", "--others", "--exclude-standard"]).stdout.splitlines()
            paths = [p for p in paths if p]
            if not paths:
                print(f"select-cells: no changes vs {base}", file=sys.stderr)
                return 1
        # three-tier policy: inert -> empty (the gate skips; the dist proof
        # skips for docs/**-only diffs), common -> change-addressed gate,
        # else push-quick
        result, tier, dist_relevant = select_for_paths(cfg, paths)
        if tier == "inert":
            # An explicit empty selection, exit 0 with empty stdout: the
            # marker the orchestrator reads as "skip the gate". A failure
            # (a non-zero exit) would select the fail-safe instead - an
            # error may only ever add CI, never subtract it.
            print(f"select-cells: inert change (docs/** and root *.md only) "
                  f"-> no build cells (dist-relevant: {dist_relevant})",
                  file=sys.stderr)
            return 0
        if tier == "common":
            print("select-cells: common change -> change-addressed gate "
                  f"({len(result)} cells)", file=sys.stderr)
        else:
            print("select-cells: non-common change -> push-quick "
                  f"({len(result)} cells)", file=sys.stderr)

    if not result:
        print("select-cells: nothing selected (gate may be empty)", file=sys.stderr)
        return 1

    # --cap N: shrink keeping platform diversity and gate priority.
    if args.cap > 0 and len(result) > args.cap:
        pushquick = set(cfg.get("profiles", {}).get("push-quick", []))
        runs_on = {c["id"]: c.get("runs-on", "") for c in cfg["cells"]}
        capped = []
        chosen = set()
        # 1st pass: intersection with push-quick (highest-value cells).
        for cid in result:
            if len(capped) >= args.cap:
                break
            if cid in pushquick and cid not in chosen:
                chosen.add(cid)
                capped.append(cid)
        # 2nd pass: one cell per runs-on for diversity.
        seen_runson = set()
        for cid in result:
            if len(capped) >= args.cap:
                break
            ro = runs_on.get(cid, "")
            if cid in chosen or not ro or ro in seen_runson:
                continue
            seen_runson.add(ro)
            chosen.add(cid)
            capped.append(cid)
        # 3rd pass: fill the rest in original order.
        for cid in result:
            if len(capped) >= args.cap:
                break
            if cid not in chosen:
                chosen.add(cid)
                capped.append(cid)
        result = capped
        print(f"select-cells: capped {len(result)} cells (--cap {args.cap})",
              file=sys.stderr)

    for cid in result:
        print(cid)
    print(f"select-cells: selected {len(result)} cells", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
