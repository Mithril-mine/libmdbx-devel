#!/usr/bin/env python3
# Infra v3 (D2): validate the CI cell registry (tests/ci/config.json) for
# structural consistency and axis coverage of the change-addressed gate
# (the selector's union(push-quick + win-gate), pinned by import), and the
# change-selection default base for spelling agreement.
#
# Guarantees (auto-checks, no manual bookkeeping):
#   * every id referenced by a profile/common_prefixes exists in cells;
#   * a compat-audit-* profile holds exactly the cells of no other profile
#     (the weekly compat-audit night's lists stay the registry's own
#     complement, so its frozen id lists cannot go stale in either
#     direction);
#   * cell ids are unique; required fields are present; runs-on is known;
#   * the change-addressed gate covers every mandatory axis (OS, Windows
#     toolchain family, arch, CRT mode, shared mode, build type) — the gate
#     is change_addressed_cells() of tests/ci/select-cells.py, the same
#     implementation the workflows run;
#   * every common_prefix exists in the repository tree;
#   * the change-selection default base is one constant per language: the
#     selector defaults --base to its DEFAULT_BASE and the orchestrator
#     falls back to the same constant (pinned by import), and the shell and
#     workflow spellings equal it (pinned by text where no import exists);
#   * the three-tier change-selection policy is the selector's own answer
#     (pinned by import over synthetic diffs, no git history): an inert
#     diff (every path docs/** or a root-level *.md) selects nothing - the
#     tier the orchestrator turns into a skip; the answer carries the dist
#     attribute (only a docs/**-only diff may skip the dist proof, a
#     root-level *.md keeps it running); any common-prefix hit, a mixed
#     docs+code diff included, selects the whole change-addressed gate (a
#     mixed PR never shrinks it); any other diff selects push-quick; the
#     inert detection fails open (a raising predicate degrades to the
#     prefix policy, never to an empty gate), and the fail-safe selection
#     covers the gate, so a fatal error can only add cells;
#   * the checking-first policy: every test-running cell carries an explicit
#     -DMDBX_CHECKING>0, and the designated Release exceptions carry the
#     `checking_exception` field instead — the field is the one source of
#     truth: it must be a non-empty reason on the Release cell with the
#     debug off it names, and a field that lies (next to the option, on a
#     build_only cell that runs no tests, or on a cell of another build
#     type or with the debug on) is an error; a spelled -DMDBX_CHECKING
#     must be a value CMake accepts (OFF, ON, an integer -1..3);
#   * the counts of the cells and the profiles are stated nowhere: a count
#     statement in the prose is verified per statement against the one
#     quantity its words name (the total, a named profile's size, the
#     computed noun count) over the registry's notes, the canonical docs,
#     tests/AGENTS.md and the workflow headers — a stale stated count is
#     an error naming the place and the actual size, and `list-counts`
#     lists the statements over the whole prose scope with their accounts;
#   * the matrix runs the tests once per build-options combination: two
#     cells that both carry a ctest resolution while their field-based
#     build signatures differ only in the version axes (the toolset
#     -T|v142/v143/v145, the NDK r-series, the runner image version) are
#     an error naming the group — the older-version duplicates become
#     build_only (issue #1282); any libmdbx-option difference (an option,
#     a standard, a build type, an arch) defeats the comparison while the
#     test-parameter args (-DMDBX_SMOKE_EXTRA, -DMDBX_TEST_TIMEOUT_SCALE,
#     -DMDBX_TEST_EXPECT_LOCKING) do not, and a build_only cell is exempt;
#   * the wall-time protection of the Windows full-scope profiles: every
#     non-build-only member of win-gate or win-nightly carries a
#     ctest.exclude — a promoted bearer inherits the profile's exclusion
#     the day it joins, and a member without one runs the whole-binary
#     -full entries of the full-scope nightly unfiltered;
#   * the ci-probes.yml target lists agree with the tree's probe
#     registrations in both directions: every build --target name is
#     registered and buildable by the step that names it and hosts a unit
#     the workflow's ctest -R selects; every ctest -R alternative selects
#     a registered unit whose host target a build step names; every unit
#     the if(MDBX_PROBES) gates register on POSIX is selected by the
#     workflow or by the registry's MDBX_PROBES carrier cell — the
#     twice-missed list upkeep of issue #786, enforced as the generic
#     comparison the owner chose (`check-probes-targets` lists the
#     predicate set over the real tree).
#
# Exit codes: 0 = ok, 1 = validation errors/gaps, 2 = usage error.

import argparse
import importlib.util
import json
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
REGISTRY = REPO_ROOT / "tests" / "ci" / "config.json"

# Known GitHub-hosted runner labels appearing in the registry.
KNOWN_RUNNERS = {
    "ubuntu-24.04", "ubuntu-latest", "ubuntu-26.04-arm",
    "windows-latest", "windows-2022", "windows-11-vs2026-arm",
    "macos-latest", "xcode-27",
}


def parse_axes(cell: dict) -> dict:
    """Derive a cell's axes from its id. Deterministic for the current naming
    scheme; additions to the scheme must be mirrored here (validation fails if
    an id cannot be classified)."""
    i = cell["id"]
    a = {"os": None, "toolset": None, "arch": None, "build": None,
         "shared": None, "crt": None}
    if i.startswith("linux"):
        a["os"] = "linux"
        a["toolset"] = "gcc" if "gcc" in i else ("clang" if "clang" in i else None)
        if "-lock-" in i:
            a["arch"] = "x64"  # locking cells don't encode word-size
        else:
            a["arch"] = "arm" if "arm" in i else "x64"
    elif i.startswith("macos"):
        a["os"] = "macos"
        a["toolset"] = "apple-clang"
        a["arch"] = "arm64"
    elif i.startswith("android"):
        a["os"] = "android"
        a["toolset"] = "ndk"
        a["arch"] = "arm64-v8a" if "arm64" in i else ("armv7" if "arm" in i else "x86-64")
    elif i.startswith("win"):
        a["os"] = "windows"
        for k in ("msvc-v145", "msvc-v143", "mscl", "mingw",
                  "cxx-v142", "cxx-v143", "cxx-v145"):
            if k in i:
                a["toolset"] = k
                break
        if a["toolset"] is None:
            a["toolset"] = i.split("-")[1]
        if "mingw" in i:
            a["arch"] = "win32" if "mingw-32" in i else "x64"
        elif "-arm64-" in i:
            a["arch"] = "arm64"
        elif "-win32-" in i:
            a["arch"] = "win32"
        elif "-x64-" in i:
            a["arch"] = "x64"
        a["shared"] = ("on" if "shared-on" in i else
                       ("off" if "shared-off" in i else None))
        a["crt"] = ("on" if "mscrt-on" in i else
                    ("off" if "mscrt-off" in i else None))
    a["build"] = "debug" if "debug" in i else ("release" if "release" in i else None)
    return a


def find_cell(cells, cid):
    for c in cells:
        if c["id"] == cid:
            return c
    return None


def _last_option(cell, name):
    """The last -D<name> value spelled in the cell's cmake args, or None
    when the option is not spelled - both -D<name>=… and -D <name>=… (the
    argv spelling with the space), the value trimmed. Last-wins like the
    cmake command line and the census parser: a repeated spelling takes
    its last value."""
    value = None
    for arg in cell.get("cmake") or []:
        m = re.match(rf"-D\s*{name}(?::\w+)?=(.*)", arg)
        if m:
            value = m.group(1).strip()
    return value


def _build_type(cell):
    """The build type the cell gets: the spelled -DCMAKE_BUILD_TYPE, else
    'Release' — the CMakeLists.txt default ('Set default build type to
    Release')."""
    return _last_option(cell, "CMAKE_BUILD_TYPE") or "Release"


def _checking_state(cell):
    """'checked' / 'unchecked' / 'invalid' for the cell's -DMDBX_CHECKING,
    classified exactly the way CMakeLists.txt resolves and validates it:
    'OFF' resolves to 0, 'ON' to 2, otherwise the value must match
    ^(-1|0|1|2|3)$ and anything else FATAL_ERRORs the configure. None when
    the option is not spelled (the build type's implicit default)."""
    v = _last_option(cell, "MDBX_CHECKING")
    if v is None:
        return None
    if v == "ON":
        return "checked"
    if v == "OFF":
        return "unchecked"
    if re.fullmatch(r"-1|0|1|2|3", v):
        return "unchecked" if v in ("0", "-1") else "checked"
    return "invalid"


def _explicit_debug_above_zero(cell):
    """The spelled -DMDBX_DEBUG when it resolves above 0 — 'ON' resolves to
    2 by CMakeLists.txt and an integer 1..3 stays, while 'OFF' resolves to
    0 — else None. The option's absence is the build type's default (1 on
    a Debug build, 0 elsewhere)."""
    v = _last_option(cell, "MDBX_DEBUG")
    if v is None or v == "OFF":
        return None
    if v == "ON":
        return "2"
    if re.fullmatch(r"1|2|3", v):
        return v
    return None


def gated_cells(cfg, errors):
    """The cells of the change-addressed gate: change_addressed_cells() of
    tests/ci/select-cells.py, the one implementation of the union the
    workflows run — a second loop here would have drifted from the selector's
    the day one of them changed, and nothing compared the two
    (https://github.com/Mithril-mine/libmdbx-devel/issues/762). A broken
    selector is an error entry and an unprovable gate, never a traceback."""
    sc = _import_rel("tests/ci/select-cells.py", "select_cells_gate", errors)
    if sc is None:
        return None
    gate_of = getattr(sc, "change_addressed_cells", None)
    if gate_of is None:
        errors.append("tests/ci/select-cells.py: change_addressed_cells() "
                      "is not found (the gate is pinned through it)")
        return None
    try:
        res = gate_of(cfg)
    except Exception as e:  # noqa: BLE001 — the audit must not crash the audit
        errors.append(f"tests/ci/select-cells.py: change_addressed_cells() "
                      f"failed ({e})")
        return None
    if not isinstance(res, list):
        errors.append(f"tests/ci/select-cells.py: change_addressed_cells() "
                      f"returned {type(res).__name__} instead of a list of "
                      "cell ids (the gate is pinned through it)")
        return None
    return res


def check_structure(cfg, errors):
    cells = cfg.get("cells", [])
    by_id = {c["id"]: c for c in cells}

    # unique ids
    seen = set()
    for c in cells:
        if c["id"] in seen:
            errors.append(f"duplicate cell id: {c['id']}")
        seen.add(c["id"])

    # required fields
    for c in cells:
        for field in ("id", "runs-on", "cmake", "ctest", "note"):
            if field not in c:
                errors.append(f"cell {c.get('id', '?')}: missing '{field}'")
        if c.get("runs-on") not in KNOWN_RUNNERS:
            errors.append(f"cell {c.get('id', '?')}: unknown runs-on "
                          f"'{c.get('runs-on')}'")
        if c.get("build_only") and c.get("ctest"):
            errors.append(f"cell {c['id']}: build_only with non-null ctest")
        # The ctest selection values are handed to ctest -R/-E as single argv
        # values (run-cell.py): a value that starts with '-' is parsed as a
        # flag on CMake >= 4.0 (a dash plus a non-digit reads as an option,
        # so the value reads as missing - "Invalid value used with -E") and
        # the cell dies at the ctest invocation before running any test.
        # Re-spell the pattern instead: ctest regexes are unanchored, so
        # '.*-full$' names the same set as '-full$' (the coverage-export
        # cells' 2026-12-28 repair, reproduced on cmake 4.2.3).
        ctest_sel = c.get("ctest")
        if isinstance(ctest_sel, dict):
            for sel_key in ("regex", "exclude"):
                sel_value = ctest_sel.get(sel_key)
                if isinstance(sel_value, str) and sel_value.startswith("-"):
                    flag = "-E" if sel_key == "exclude" else "-R"
                    errors.append(
                        f"cell {c['id']}: ctest.{sel_key} starts with '-': "
                        f"ctest on CMake >= 4.0 parses the {flag} value as "
                        f"a flag ('Invalid value used with {flag}') and the "
                        f"cell dies before any test runs; re-spell the "
                        f"pattern without the leading dash")
        if c.get("build_only") and c.get("emulator"):
            errors.append(f"cell {c['id']}: build_only with the emulator "
                          f"field - run-cell.py runs the emulator smoke "
                          f"before the build_only check, the cell runs "
                          f"tests")
        install = c.get("install")
        if install is not None and (
            not isinstance(install, list)
            or not install
            or not all(isinstance(argv, list) and argv
                       and all(isinstance(a, str) and a.strip() for a in argv)
                       for argv in install)
        ):
            errors.append(f"cell {c['id']}: 'install' must be a list of "
                          f"non-empty argv lists of non-empty strings")
        # MDBX_* build options must be explicit cmake[] args: the runner is
        # cmake-based and never reads env (CMake does not consume arbitrary
        # env vars; the legacy GNUmakefile CMAKE_OPT bridge is out of the v3
        # path), so an env-borne option silently degrades to the default.
        for env_key in c.get("env") or {}:
            if env_key.startswith("MDBX_"):
                errors.append(f"cell {c['id']}: env '{env_key}' — MDBX_* build "
                              f"options must be explicit cmake[] args")
        # The checking-first policy (testing-infra-v3.md, "Registry"): a
        # test-running cell (= not build_only; run-cell.py runs ctest or the
        # emulator smoke on it) carries an explicit -DMDBX_CHECKING>0, and
        # the designated Release exceptions carry the reason in the
        # `checking_exception` field instead. The field is the one source of
        # truth, so a field that lies is an error either way: next to the
        # option it contradicts, on a cell the policy does not reach, or on
        # a cell that is not the Release build with the debug fully off the
        # policy names.
        checking = _checking_state(c)
        if checking == "invalid":
            errors.append(f"cell {c['id']}: '-DMDBX_CHECKING="
                          f"{_last_option(c, 'MDBX_CHECKING')}' is a value "
                          f"CMake rejects (OFF, ON, or an integer -1..3) - "
                          f"the configure fails")
        exception = c.get("checking_exception")
        if c.get("build_only"):
            if exception is not None:
                errors.append(f"cell {c['id']}: 'checking_exception' on a "
                              f"build_only cell - it runs no tests")
        elif exception is not None:
            if not isinstance(exception, str) or not exception.strip():
                errors.append(f"cell {c['id']}: 'checking_exception' must be "
                              f"a non-empty string with the reason, got "
                              f"{exception!r}")
            build_type = _build_type(c)
            if build_type != "Release":
                errors.append(f"cell {c['id']}: 'checking_exception' names a "
                              f"Release exception, the cell builds "
                              f"'{build_type}'")
            debug = _explicit_debug_above_zero(c)
            if debug is not None:
                errors.append(f"cell {c['id']}: 'checking_exception' names a "
                              f"Release exception with the debug fully off, "
                              f"the cell carries -DMDBX_DEBUG={debug}")
            if checking == "checked":
                errors.append(f"cell {c['id']}: 'checking_exception' with an "
                              f"explicit -DMDBX_CHECKING>0 - the field "
                              f"contradicts the option, keep one of the two")
        elif checking != "checked" and checking != "invalid":
            errors.append(f"cell {c['id']}: a test-running cell without an "
                          f"explicit -DMDBX_CHECKING>0 - spell the option or "
                          f"add the 'checking_exception' field with the "
                          f"reason")

    # profile references valid
    for pname, ids in cfg.get("profiles", {}).items():
        for cid in ids:
            if cid not in by_id:
                errors.append(f"profile '{pname}': unknown cell '{cid}'")

    # the wall-time protection of the Windows full-scope profiles (the
    # whole-binary -full entries of the merged clusters, the exclusion the
    # durable-commit cost of the Windows cells dictates): a non-build-only
    # member of win-gate or win-nightly runs the full-scope nightly leg and
    # must carry the ctest.exclude name filter - a promoted bearer inherits
    # the profile's protection the day it joins, and a member without it
    # runs every -full entry unfiltered.
    full_scope = set()
    for pname in ("win-gate", "win-nightly"):
        full_scope.update(cfg.get("profiles", {}).get(pname, []))
    for c in cells:
        if c.get("build_only") or c["id"] not in full_scope:
            continue
        ctest = c.get("ctest")
        exclude = ctest.get("exclude") if isinstance(ctest, dict) else None
        if not isinstance(exclude, str) or not exclude.strip():
            errors.append(f"cell {c['id']}: a win-gate/win-nightly member "
                          f"without a ctest.exclude - the full-scope "
                          f"nightly runs the whole-binary -full entries on "
                          f"it unfiltered; carry the wall-time exclusion")

    # The compat-audit profiles (the weekly compat-audit night) hold exactly
    # the registry cells that belong to no other profile - the frozen id
    # lists stay the registry's own complement: a new cell joins a scheduled
    # profile or the compat audit, a cell promoted into a profile leaves the
    # audit's lists, and the check fails on the drift either way. The legs
    # partition the mass: a cell shared between two compat-audit profiles is
    # a duplicate leg of the same night and is named on its own.
    compat_names = sorted(p for p in cfg.get("profiles", {})
                          if p.startswith("compat-audit-"))
    if compat_names:
        others = set()
        for pname, ids in cfg.get("profiles", {}).items():
            if not pname.startswith("compat-audit-"):
                others.update(ids)
        expected = {c["id"] for c in cells} - others
        held = []
        for pname in compat_names:
            ids = cfg["profiles"][pname]
            dupes = sorted({cid for cid in ids if ids.count(cid) > 1})
            if dupes:
                errors.append(f"profile '{pname}': duplicate cell ids: "
                              f"{dupes}")
            held.extend(ids)
        for i, pname in enumerate(compat_names):
            for qname in compat_names[i + 1:]:
                shared = sorted(set(cfg["profiles"][pname])
                                & set(cfg["profiles"][qname]))
                if shared:
                    errors.append(f"compat-audit profiles '{pname}' and "
                                  f"'{qname}' share cells: {shared}")
        extra = sorted(set(held) - expected)
        if extra:
            errors.append(f"compat-audit profiles hold cells another "
                          f"profile also holds: {extra}")
        missing = sorted(expected - set(held))
        if missing:
            errors.append(f"compat-audit profiles miss the profile-less "
                          f"cells: {missing}")

    # common_prefixes exist in the tree
    for prefix in cfg.get("common_prefixes", []):
        p = REPO_ROOT / prefix
        if not p.exists():
            errors.append(f"common_prefix '{prefix}' does not exist in tree")

    # the counts of the cells and the profiles are stated nowhere: the
    # registry is the count (a hand-written copy went stale the day its
    # shape moved - the nightly workflow header, the registry notes), so a
    # stated count must at least be a size the registry actually has
    check_count_statements(cfg, errors)


# --- the count statements: the registry is the one source of the counts
# (AGENTS.md, `@anchor:agents-md-code-style` — no duplicated constant) - its
# length is the total, tests/ci/select-cells.py --profile <name> answers a
# profile, the change-addressed gate is the selector's answer. A count
# statement that reappears in the prose is verified per statement against
# the one quantity its own words name - never against the union of the
# registry's sizes (a number answering any size would pass beside the
# profile it names and beside a zero registry). The places are the
# registry's notes and zones_notes, the canonical engineering docs,
# tests/AGENTS.md and the workflow headers; the `list-counts` command
# lists every statement of the same shapes over the whole prose scope
# (docs/engineering/, .github/workflows/, the registry's notes,
# tests/AGENTS.md - the test files of tests/ci/ are the pins' own
# fixtures, not prose) and marks each statement's account.
COUNT_DOC_PLACES = ("docs/engineering/testing-infra-v3.md",
                    "docs/engineering/workflows.md",
                    "tests/AGENTS.md")
COUNT_WORKFLOW_DIR = ".github/workflows"

_NOT_A_COUNT = r"(?![ \t]*(?:%|-?bits?|-?tier))"
# "<N> cells", with a short word run allowed before the noun ("171
# build/test cells"); the digits of dotted and hyphenated tokens
# (ubuntu-24.04, mingw-32, android-21, x86_64) are not counts
_FREE_COUNT = re.compile(r"(?<![\w.\-])(\d+)" + _NOT_A_COUNT +
                         r"(?:[ \t]+[\w/-]+){0,2}[ \t]+"
                         r"(cells?|build-only|emulators?|profiles?|entries)\b",
                         re.I)
# "<name> N", "<name>: N", "<name>=N", "<name>(N)", "`name` N" - one line,
# horizontal whitespace only
_NAME_COLON_N = re.compile(r"\b`?([a-z][\w-]*)`?[ \t]*[:=(][ \t]*`?[ \t]*"
                           r"(\d+)" + _NOT_A_COUNT + r"\b", re.I)
_NAME_TICK_N = re.compile(r"`([a-z][\w-]*)`[ \t]+(\d+)" + _NOT_A_COUNT +
                          r"\b", re.I)
_NAME_SPACE_N = re.compile(r"\b([a-z][\w-]*)[ \t]+(\d+)" + _NOT_A_COUNT +
                           r"\b", re.I)
# a "cell counts" line spells the statements as name=value pairs
_CELL_COUNTS_LINE = re.compile(r"cell counts", re.I)
# "cells=N" / "total: N" - the total, wherever the words name it
_TOTAL_CELLS_ASSIGN = re.compile(r"\b`?(cells?|total)`?[ \t]*[:=][ \t]*`?[ \t]*"
                                 r"(\d+)" + _NOT_A_COUNT + r"\b", re.I)
_NAME_N_PAIR = re.compile(r"\b([a-z][\w-]*)[ \t]*[:=][ \t]*(\d+)\b", re.I)
# the table row "| `name` | N |"
_CLAUSE_BOUNDARY = re.compile(r"(?:^|[^\w-])(?:totals?|union|gate|registry)"
                              r"(?![\w-])", re.I)


def _boundary_before(line, pos):
    """A clause boundary before pos on the line - total(s), union, gate,
    registry named as words: the number after the boundary is a free count
    of a computed set (the total, the change-addressed gate, the
    fail-safe), never a profile attachment."""
    return _CLAUSE_BOUNDARY.search(line, 0, pos) is not None


def _count_noun(word):
    """The registry quantity a count noun names: 'total'/'cells'/'cell' the
    total, 'build-only' the build-only cells, 'emulators' the cells with
    the emulator field, 'profiles' the profiles, 'entries' the common
    prefixes; None for a word that names no registry quantity."""
    word = word.lower()
    for key in ("total", "cell", "cells", "build-only", "emulator",
                "profile", "entries", "entry"):
        if word.startswith(key):
            if key in ("total", "cell", "cells"):
                return "cell"
            return "entry" if key.startswith("entr") else key
    return None


def _registry_prose(cfg, errors, report=True):
    """The registry's notes and zones_notes under their shape guards: not a
    list, a non-string element (one error per element, naming the index and
    the type) and not a string are error entries - the well-formed part is
    returned, the rest skipped, so both commands report and neither
    crashes. The entries are appended only when `report` - the caller that
    owns prose reporting (check_structure's count check); the other caller
    (the option census) reads the guards silently and keeps its own errors
    flowing to the live list."""
    notes = cfg.get("notes", [])
    zones = cfg.get("zones_notes", "")
    if not report:
        errors = []
    if not isinstance(notes, list):
        errors.append(f"registry notes: a list is expected, got "
                      f"{type(notes).__name__} - the count check cannot "
                      f"read it")
        notes = []
    else:
        for i, note in enumerate(notes):
            if not isinstance(note, str):
                errors.append(f"registry notes[{i}]: a string is expected, "
                              f"got {type(note).__name__} - the note is "
                              f"skipped")
        notes = [n for n in notes if isinstance(n, str)]
    if not isinstance(zones, str):
        errors.append(f"registry zones_notes: a string is expected, got "
                      f"{type(zones).__name__} - the count check cannot "
                      f"read it")
        zones = ""
    return notes, zones


def _workflow_header(path):
    """The leading comment block of a workflow file - the prose of the
    header; the code below it (shell, YAML) is not prose and is not
    scanned (a redirection like the "2>" of resolve-cells.py is not a
    count statement)."""
    lines = path.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines) and not lines[i].lstrip().startswith("#"):
        i += 1
    header = []
    while i < len(lines) and (lines[i].lstrip().startswith("#")
                              or not lines[i].strip()):
        header.append(lines[i])
        i += 1
    while header and not header[-1].strip():
        header.pop()
    return "\n".join(header)


def _count_places(cfg, errors):
    """The prose places with their texts: the guarded registry notes and
    zones_notes, the canonical docs, tests/AGENTS.md and every workflow
    header of .github/workflows."""
    notes, zones = _registry_prose(cfg, errors)
    places = [(f"registry note[{i}]", note) for i, note in enumerate(notes)]
    if zones:
        places.append(("registry zones_notes", zones))
    for rel in COUNT_DOC_PLACES:
        text = _read_rel(rel, errors)
        if text is not None:
            places.append((rel, text))
    workflows = REPO_ROOT / COUNT_WORKFLOW_DIR
    if workflows.is_dir():
        for path in sorted(workflows.glob("*.yml")):
            rel = path.relative_to(REPO_ROOT).as_posix()
            text = _workflow_header(path)
            if text:
                places.append((rel, text))
    return places


def _iter_count_statements(line, profile_names):
    """The count statements of one line, the one spelling of the shapes for
    the check and the `list-counts` finder: ('profile', name, number) for a
    number attached to a profile name (name whitespace/backtick/colon/
    equal/parenthesis separated, one line, never across a newline),
    ('total', word, number) for a free '<N> cells' / 'cells: N' /
    'total: N' whose line names no profile, ('noun', word, number) for the
    other noun counts, ('cellcounts', name, number) for a name=value pair
    on a 'cell counts' line, ('unknown', name, number) for such a pair
    naming no profile and no total."""
    cellcounts = _CELL_COUNTS_LINE.search(line) is not None
    seen = set()
    for pattern in (_NAME_COLON_N, _NAME_TICK_N, _NAME_SPACE_N):
        for m in pattern.finditer(line):
            name = m.group(1)
            canonical = profile_names.get(name.lower())
            if canonical is None or _boundary_before(line, m.start()):
                # after a clause boundary the number is a free count of a
                # computed set - the free scan verifies it
                continue
            seen.add((m.start(), m.end()))
            yield "profile", canonical, m.group(2), m
    for m in _NAME_N_PAIR.finditer(line):
        if (m.start(), m.end()) in seen:
            continue
        if not cellcounts and _boundary_before(line, m.start()):
            # after a clause boundary the number is a free count - the
            # free scan verifies it against the computed sums
            continue
        seen.add((m.start(), m.end()))
        name = m.group(1)
        canonical = profile_names.get(name.lower())
        if canonical is not None:
            yield "profile", canonical, m.group(2), m
        elif name.lower() in ("total", "cells"):
            yield "total", name.lower(), m.group(2), m
        elif _CELL_COUNTS_LINE.search(line):
            yield "unknown", name, m.group(2), m
    for m in _TOTAL_CELLS_ASSIGN.finditer(line):
        if (m.start(), m.end()) in seen:
            continue
        seen.add((m.start(), m.end()))
        yield "total", m.group(1).lower(), m.group(2), m
    for m in _FREE_COUNT.finditer(line):
        if (m.start(), m.end()) in seen:
            continue
        noun = _count_noun(m.group(2))
        if noun is None:
            continue
        if noun == "cell":
            yield "free", "cells", m.group(1), m
        else:
            yield "noun", noun, m.group(1), m


def _profile_sizes(cfg):
    """The profile sizes of the registry: name -> the length of the id
    list."""
    return {p: len(ids) for p, ids in cfg.get("profiles", {}).items()}


def _row_patterns(profile_sizes):
    """The table-row patterns "| `name` | N |", one per profile - shared by
    the check and the `list-counts` finder."""
    return {pname: re.compile(r"^[ \t]*\|\s*`?" + re.escape(pname) +
                              r"`?\s*\|\s*(\d+)\s*\|", re.M)
            for pname in profile_sizes}


def check_count_statements(cfg, errors):
    """The count statements of the prose are verified per statement against
    the one quantity the statement's own words name - the registry total,
    a named profile's size, or the computed count of the noun (build-only
    cells, cells with the emulator field, profiles, common prefixes) -
    never against a union of the registry's sizes (a number answering any
    size would pass beside the profile it names and beside a zero
    registry). The shapes: '<N> cells' (a short word run allowed: '171
    build/test cells'), 'cells: N'/'total: N', '<N> build-only',
    '<N> emulators', '<N> profiles', '<N> entries', a number attached to a
    profile name on the same line (whitespace, backticks around the name,
    ':', '=', an opening parenthesis; horizontal whitespace only), the
    table row '| `name` | N |', and on a 'cell counts' line every
    name=value pair (a name that is neither the total nor a profile is an
    error - the registry's own earlier 'linux=23' shape). A number before
    '%', 'bit', '-bit', '-tier' is not a count; the digits of dotted and
    hyphenated tokens (ubuntu-24.04, mingw-32, android-21, x86_64) are not
    counts; the cell notes are not scanned. A malformed field is an error
    entry, never a silent skip. The places: the registry's notes and
    zones_notes, the canonical docs (testing-infra-v3.md, workflows.md),
    tests/AGENTS.md and the workflow headers; `list-counts` lists the same
    shapes over the whole prose scope."""
    total = len(cfg.get("cells", []))
    cells = cfg.get("cells", [])
    profile_sizes = _profile_sizes(cfg)
    noun_count = {"cell": total,
                  "build-only": sum(1 for c in cells if c.get("build_only")),
                  "emulator": sum(1 for c in cells if c.get("emulator")),
                  "profile": len(cfg.get("profiles", {})),
                  "entry": len(cfg.get("common_prefixes", []))}
    profile_names = {p.lower(): p for p in profile_sizes}
    row_patterns = _row_patterns(profile_sizes)
    # the computed set sums a free '<N> cells' can answer: the total, each
    # profile, the change-addressed gate, the fail-safe (the gate plus
    # full) - never a number beside a profile name (that is the attached
    # shape's own strict verification)
    gate = gated_cells(cfg, [])
    full = set(cfg.get("profiles", {}).get("full", []))
    sums = {total} | set(profile_sizes.values())
    if gate is not None:
        sums.add(len(gate))
        sums.add(len(set(gate) | full))

    def flag(place, statement, message):
        errors.append(f"{place}: the stated count '{statement}' - {message}")

    for place, text in _count_places(cfg, errors):
        for pname, row in row_patterns.items():
            for m in row.finditer(text):
                if int(m.group(1)) != profile_sizes[pname]:
                    errors.append(
                        f"{place}: the table row of '{pname}' states "
                        f"{m.group(1)}, the registry profile holds "
                        f"{profile_sizes[pname]}")
        for lineno, line in enumerate(text.splitlines(), 1):
            # one defect, one entry: the same wrong number spelled twice on
            # a line (beside the name and free-standing) is flagged once
            flagged_here = set()
            for kind, name, number, m in _iter_count_statements(
                    line, profile_names):
                statement = m.group(0)
                if kind == "unknown":
                    message = None
                    errors.append(
                        f"{place}: '{name}={number}' is not a verifiable "
                        f"count statement: name the profile or the total")
                elif kind == "profile":
                    size = profile_sizes[name]
                    message = None if int(number) == size else \
                        f"the registry's profile '{name}' holds {size}"
                elif kind == "free":
                    message = None if int(number) in sums else (
                        f"no computed set of the registry holds "
                        f"{number} cells (the total {total}"
                        + (f", the change-addressed gate {len(gate)}"
                           if gate is not None else "")
                        + (f", the fail-safe {len(set(gate) | full)}"
                           if gate is not None else "")
                        + f", the profiles {profile_sizes})")
                else:
                    expected = total if kind == "total" else noun_count[name]
                    if kind == "total" or name == "cell":
                        message = None if int(number) == expected else \
                            f"the registry holds {expected} cells"
                    else:
                        word = {"build-only": "build-only cells",
                                "emulator": "emulator cells",
                                "profile": "profiles",
                                "entry": "common prefixes"}[name]
                        message = None if int(number) == expected else \
                            f"the registry counts {expected} {word}"
                if message and message not in flagged_here:
                    flagged_here.add(message)
                    flag(place, statement, message)


def list_count_statements(cfg):
    """The finder of the count statements over the whole prose scope - the
    registry's notes and zones_notes, docs/engineering/*.md,
    .github/workflows/*.yml (their leading comment blocks, the headers -
    the workflow bodies are code, not prose, and are out of the scope)
    and tests/AGENTS.md; the test files of tests/ci/ are the pins' own
    fixtures, not prose. Every statement of the check's shapes - the
    inline counts and the table rows alike - is printed with its account:
    accounted when the place is one of check-structure's (the statement is
    verified there), UNACCOUNTED otherwise, so a hand-written count cannot
    hide outside the checked places. The check-structure entries of the
    registry are reported after the statement listing, and the return is 1
    when anything is UNACCOUNTED or the structure is broken, else 0 -
    report-only for the statements, a gate for both - main() propagates it. A shape false positive (a
    numeral that is no registry count - the "2>" redirection of a shell
    line, a histogram's "31 entries") is reported and reworded in the doc,
    never silenced by a special case in the shapes."""
    errors = []
    profile_names = {p.lower(): p for p in cfg.get("profiles", {})}
    row_patterns = _row_patterns(_profile_sizes(cfg))
    entries = []
    for rel in COUNT_DOC_PLACES:
        path = REPO_ROOT / rel
        try:
            entries.append((rel, path.read_text(encoding="utf-8"), "accounted"))
        except OSError as e:
            print(f"{rel}: not readable ({e.strerror})")
    workflows = REPO_ROOT / COUNT_WORKFLOW_DIR
    if workflows.is_dir():
        for p in sorted(workflows.glob("*.yml")):
            rel = p.relative_to(REPO_ROOT).as_posix()
            header = _workflow_header(p)
            if header:
                entries.append((rel, header, "accounted"))
    docs = REPO_ROOT / "docs" / "engineering"
    for p in sorted(docs.glob("*.md")):
        rel = p.relative_to(REPO_ROOT).as_posix()
        if rel in COUNT_DOC_PLACES:
            continue
        try:
            entries.append((rel, p.read_text(encoding="utf-8"), "UNACCOUNTED"))
        except OSError as e:
            print(f"{rel}: not readable ({e.strerror})")
    notes, zones = _registry_prose(cfg, errors)
    entries.append(("tests/ci/config.json (notes, zones_notes)",
                    "\n".join(notes + ([zones] if zones else [])),
                    "accounted"))
    for message in errors:
        print(f"registry: {message}")
    structural = []
    check_structure(cfg, structural)
    found = accounted = unaccounted = 0

    def report(place, lineno, statement, account):
        nonlocal found, accounted, unaccounted
        found += 1
        if account == "accounted":
            accounted += 1
            verdict = "accounted (check-structure verifies it)"
        else:
            unaccounted += 1
            verdict = account
        print(f"{place}:{lineno}: {statement!r} [{verdict}]")

    for rel, text, account in entries:
        for pname, row in row_patterns.items():
            for m in row.finditer(text):
                lineno = text.count("\n", 0, m.start()) + 1
                report(rel, lineno,
                       f"the table row of '{pname}' states {m.group(1)}",
                       account)
        for lineno, line in enumerate(text.splitlines(), 1):
            for kind, name, number, m in _iter_count_statements(
                    line, profile_names):
                report(rel, lineno, m.group(0), account)
    print(f"list-counts: {found} statement(s) ({accounted} accounted, "
          f"{unaccounted} UNACCOUNTED) - the prose scope: "
          f"docs/engineering/*.md, {COUNT_WORKFLOW_DIR}/*.yml headers, "
          f"tests/AGENTS.md, the registry's notes")
    for message in structural:
        print(f"check-structure: {message}")
    return 1 if (unaccounted or structural) else 0


def check_coverage(cfg, errors):
    """Mandatory axes that the change-addressed gate must cover."""
    ids = gated_cells(cfg, errors)
    if ids is None:
        return
    by_id = {c["id"]: c for c in cfg["cells"]}
    present = []
    for cid in ids:
        c = by_id.get(cid)
        if c:
            present.append(parse_axes(c))

    def has(**want):
        for a in present:
            if all(a.get(k) == v for k, v in want.items()):
                return True
        return False

    # OS coverage
    for os_name in ("linux", "windows", "macos"):
        if not has(os=os_name):
            errors.append(f"COVERAGE-GAP: gate lacks an '{os_name}' cell")

    # Windows toolchain family x arch (the user-mandated matrix)
    toolchains = ("msvc-v145", "msvc-v143", "mscl", "mingw",
                  "cxx-v142", "cxx-v143", "cxx-v145")
    for tc in toolchains:
        if not has(os="windows", toolset=tc):
            errors.append(f"COVERAGE-GAP: gate lacks Windows toolchain '{tc}'")
    for arch in ("x64", "win32", "arm64"):
        if not has(os="windows", arch=arch):
            errors.append(f"COVERAGE-GAP: gate lacks Windows arch '{arch}'")
    for crt in ("on", "off"):
        if not has(os="windows", crt=crt):
            errors.append(f"COVERAGE-GAP: gate lacks Windows mscrt '{crt}'")
    for sh in ("on", "off"):
        if not has(os="windows", shared=sh):
            errors.append(f"COVERAGE-GAP: gate lacks Windows shared '{sh}'")
    for bt in ("debug", "release"):
        if not has(os="windows", build=bt):
            errors.append(f"COVERAGE-GAP: gate lacks Windows '{bt}'")

    # At least one runnable (non build-only) Windows cell.
    runnable_w = sum(
        1 for cid in ids
        if by_id.get(cid) and by_id[cid]["id"].startswith("win")
        and not by_id[cid].get("build_only")
    )
    if runnable_w == 0:
        errors.append("COVERAGE-GAP: gate has no runnable (non build-only) Windows cell")


def _read_rel(relpath, errors):
    """The text of a repository file; a missing or unreadable file is an
    error entry, never a traceback."""
    try:
        return (REPO_ROOT / relpath).read_text(encoding="utf-8")
    except OSError as e:
        errors.append(f"{relpath}: not readable ({e.strerror})")
        return None


def _import_rel(relpath, modname, errors):
    """Import a dash-named tests/ci module (the orchestrate.py idiom); a
    missing or broken module is an error entry, never a traceback."""
    try:
        spec = importlib.util.spec_from_file_location(modname,
                                                      REPO_ROOT / relpath)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
    except Exception as e:  # noqa: BLE001 — the audit must not crash the audit
        errors.append(f"{relpath}: not importable ({e})")
        return None
    return mod


def check_selection_default(errors):
    """The change-selection default base is one constant per language: the
    single Python spelling is DEFAULT_BASE of tests/ci/select-cells.py. All
    four spellings consistently named the non-existent `devel` branch — in
    agreement with each other and equally dead — so nothing flagged the
    default pointing at nothing
    (https://github.com/Mithril-mine/libmdbx-devel/issues/896). The Python
    behavior is pinned by import: the selector's --base default is the
    constant (build_parser), and the orchestrator's fallback candidate
    follows the orchestrator's own sc.DEFAULT_BASE — provenance, not merely
    value equality: a literal spelled with today's value is flagged by
    substituting a sentinel for sc.DEFAULT_BASE. Where no import exists, the
    spelling is pinned by text: BASE in tests/select-tests.sh and
    DEFAULT_BASE_REF in .github/workflows/ci-dispatch.yml must equal the
    constant, and the code of every BASE_REF= fallback line of the workflow
    must reference $DEFAULT_BASE_REF (a comment mention is not a fallback
    through it). The checks are independent: a broken selector module is
    recorded and the rest of the audit still runs. The text pins are
    line-anchored on code columns, so comments never match as code; each
    file is read once."""
    sc = _import_rel("tests/ci/select-cells.py", "select_cells_audit", errors)
    base = None
    if sc is not None:
        base = getattr(sc, "DEFAULT_BASE", None)
        if not base:
            errors.append("tests/ci/select-cells.py: the DEFAULT_BASE "
                          "constant is not found")
            base = None

    if base is not None:
        build_parser = getattr(sc, "build_parser", None)
        if build_parser is None:
            errors.append("tests/ci/select-cells.py: build_parser() is not "
                          "found (the --base default is pinned through it)")
        else:
            try:
                default = build_parser().get_default("base")
            except Exception as e:  # noqa: BLE001 — an error entry, not a traceback
                errors.append(f"tests/ci/select-cells.py: build_parser() "
                              f"failed ({e})")
            else:
                if default != base:
                    errors.append(f"tests/ci/select-cells.py: --base "
                                  f"defaults to '{default}', expected the "
                                  f"DEFAULT_BASE constant ('{base}')")

    orch = _import_rel("tests/ci/orchestrate.py", "orchestrate_audit", errors)
    if orch is not None:
        candidates_for = getattr(orch, "base_candidates", None)
        orch_base = getattr(getattr(orch, "sc", None), "DEFAULT_BASE", None)
        if candidates_for is None:
            errors.append("tests/ci/orchestrate.py: base_candidates() is not "
                          "found (the fallback candidate is pinned through "
                          "it)")
        elif orch_base is None:
            errors.append("tests/ci/orchestrate.py: sc.DEFAULT_BASE is not "
                          "found (the fallback provenance is pinned through "
                          "it)")
        else:
            try:
                fallback = candidates_for("origin/<other>")[-1]
                twice = candidates_for(base) if base is not None else None
                sentinel = orch_base + "/sentinel"
                orch.sc.DEFAULT_BASE = sentinel
                try:
                    follows = \
                        candidates_for("origin/<other>")[-1] == sentinel
                finally:
                    orch.sc.DEFAULT_BASE = orch_base
            except Exception as e:  # noqa: BLE001 — an error entry, not a traceback
                errors.append(f"tests/ci/orchestrate.py: base_candidates() "
                              f"failed ({e})")
            else:
                if base is not None and fallback != base:
                    errors.append(f"tests/ci/orchestrate.py: the fallback "
                                  f"candidate is '{fallback}', expected the "
                                  f"select-cells DEFAULT_BASE ('{base}')")
                if base is not None and twice != [base]:
                    errors.append(f"tests/ci/orchestrate.py: the default base "
                                  f"('{base}') must not be queried twice")
                if follows is False:
                    errors.append("tests/ci/orchestrate.py: the fallback "
                                  "candidate does not follow sc.DEFAULT_BASE "
                                  "(it is a literal, not the constant)")

    sh = _read_rel("tests/select-tests.sh", errors)
    if sh is not None:
        # tolerant to quotes and a trailing comment; line-anchored, so a
        # commented line never matches
        m = re.search(r'^[ \t]*BASE=[ \t]*"?([^"\s]+)"?[ \t]*(?:#.*)?$',
                      sh, re.M)
        if m is None:
            errors.append(f"tests/select-tests.sh: the default BASE spelling "
                          f"is not found (expected '{base}')")
        elif base is None:
            errors.append(f"tests/select-tests.sh: the default BASE is "
                          f"'{m.group(1)}' (the DEFAULT_BASE constant is "
                          f"missing — not comparable)")
        elif m.group(1) != base:
            errors.append(f"tests/select-tests.sh: the default BASE is "
                          f"'{m.group(1)}', expected '{base}'")

    wf = _read_rel(".github/workflows/ci-dispatch.yml", errors)
    if wf is not None:
        spellings = re.findall(
            r'^[ \t]*DEFAULT_BASE_REF[=:][ \t]*["\']?([^"\s#]+)', wf, re.M)
        if not spellings:
            errors.append(".github/workflows/ci-dispatch.yml: the "
                          "DEFAULT_BASE_REF spelling is not found "
                          f"(expected '{base}')")
        elif base is None:
            errors.append(f".github/workflows/ci-dispatch.yml: the "
                          f"DEFAULT_BASE_REF spellings are "
                          f"{sorted(set(spellings))} (the DEFAULT_BASE "
                          f"constant is missing — not comparable)")
        elif set(spellings) != {base}:
            errors.append(f".github/workflows/ci-dispatch.yml: the "
                          f"DEFAULT_BASE_REF spellings are "
                          f"{sorted(set(spellings))}, expected '{base}'")
        for line in wf.splitlines():
            m = re.match(r"^[ \t]*BASE_REF=(.*)$", line)
            if m and "$DEFAULT_BASE_REF" not in m.group(1).split("#")[0]:
                errors.append(".github/workflows/ci-dispatch.yml: a BASE_REF= "
                              f"fallback bypasses $DEFAULT_BASE_REF "
                              f"('{line.strip()}')")


def check_selection_policy(cfg, errors):
    """The three-tier change-selection policy, pinned by import over
    synthetic diffs (no git history is read; the counts are the registry's
    own answers, never frozen literals - the counts live in the registry
    alone):

      * an inert diff (every path docs/** or a repository-root *.md) selects
        nothing - the tier the orchestrator turns into a skip with the
        "inert-docs" reason; a nested *.md outside docs/ (skynet/**, a
        doc-worded path anywhere else) is NOT inert and selects push-quick;
      * the inert answer carries the dist attribute: only a diff entirely
        under docs/** is not dist-relevant (the dist proof may skip), any
        repository-root *.md (README.md, AGENTS.md - the archive's cargo
        built by literal make rules) keeps the dist proof running;
      * any common-prefix hit - a mixed docs+code diff included - selects
        the whole change-addressed gate (a mixed PR never shrinks the gate);
      * any other diff selects push-quick;
      * the inert detection fails open: a raising predicate degrades to the
        prefix policy (push-quick for a docs-only diff), never to an empty
        gate;
      * the fail-safe selection covers the gate, so a fatal selection error
        can only add cells."""
    sc = _import_rel("tests/ci/select-cells.py", "select_cells_policy_audit",
                     errors)
    if sc is None:
        return
    select_for_paths = getattr(sc, "select_for_paths", None)
    if select_for_paths is None:
        errors.append("tests/ci/select-cells.py: select_for_paths() is not "
                      "found (the three-tier policy is pinned through it)")
        return

    gate = gated_cells(cfg, errors)
    pushquick = list(cfg.get("profiles", {}).get("push-quick", []))
    failsafe = None
    failsafe_of = getattr(sc, "failsafe_cells", None)
    if failsafe_of is not None:
        try:
            failsafe = failsafe_of(cfg)
        except Exception as e:  # noqa: BLE001 — an error entry, not a traceback
            errors.append(f"tests/ci/select-cells.py: failsafe_cells() "
                          f"failed ({e})")

    def routed(paths):
        try:
            return select_for_paths(cfg, paths)
        except Exception as e:  # noqa: BLE001 — an error entry, not a traceback
            errors.append(f"tests/ci/select-cells.py: select_for_paths() "
                          f"failed on {paths} ({e})")
            return None, None, None

    def expect(paths, *, tier_want, cells_want=None, dist_want=None, label):
        cells, tier, dist = routed(paths)
        if tier is None:
            return
        if tier != tier_want or (cells_want is not None and cells != cells_want):
            errors.append(f"tests/ci/select-cells.py: {label} selected "
                          f"{len(cells or [])} cells at tier '{tier}' "
                          f"(expected tier '{tier_want}'"
                          + (" with an empty selection"
                             if cells_want == [] else "")
                          + (" with the whole gate"
                             if gate is not None and cells_want == gate else "")
                          + (" with push-quick"
                             if pushquick and cells_want == pushquick else "")
                          + ")")
        if dist_want is not None and dist != dist_want:
            errors.append(f"tests/ci/select-cells.py: {label} answered "
                          f"dist-relevant={dist} (expected {dist_want})")

    # the inert tier proper
    docs_only = ["docs/engineering/workflows.md", "docs/README.md"]
    expect(docs_only, tier_want="inert", cells_want=[], dist_want=False,
           label="a docs/**-only diff")
    expect(["docs/engineering/x.md"], tier_want="inert", cells_want=[],
           dist_want=False, label="a docs/engineering diff")
    expect(["README.md"], tier_want="inert", cells_want=[], dist_want=True,
           label="a root README.md diff")
    expect(["AGENTS.md"], tier_want="inert", cells_want=[], dist_want=True,
           label="a root AGENTS.md diff")
    expect(["README.md", "docs/engineering/workflows.md"],
           tier_want="inert", cells_want=[], dist_want=True,
           label="a mixed root-*.md + docs diff")
    # the predicate's edges: a bare `docs`, a root `docs.md` and `docsX/**`
    # are none of them under docs/** and none of them inert
    for path in ("docs", "docs.md", "docsX/notes.md"):
        expect([path], tier_want="push-quick", label=f"a '{path}' path")
    expect(["skynet/knowledge-map.md"], tier_want="push-quick",
           label="a nested *.md outside docs/")

    # the other two tiers
    mixed = docs_only + ["src/cursor.c"]
    expect(mixed, tier_want="common", cells_want=gate,
           label="a mixed docs+code diff")
    expect(["skynet/README.md", "examples/sample.c"], tier_want="push-quick",
           cells_want=pushquick, label="a non-common, non-inert diff")

    # the fail-open of the detection: a raising predicate must degrade to
    # the prefix policy (push-quick for a docs-only diff), never to an
    # empty gate - an error may only add CI.
    original = sc.hits_inert

    def _raising(paths):
        raise RuntimeError("synthetic detection failure")

    sc.hits_inert = _raising
    try:
        cells, tier, dist = select_for_paths(cfg, docs_only)
    except Exception as e:  # noqa: BLE001 — a leak is the defect itself
        errors.append(f"tests/ci/select-cells.py: a raising inert detection "
                      f"is not contained (it must fail open): {e}")
    else:
        if not cells or tier == "inert":
            errors.append(f"tests/ci/select-cells.py: a raising inert "
                          f"detection emptied the selection at tier '{tier}' "
                          f"(it must fail open to push-quick)")
        elif cells != pushquick:
            errors.append(f"tests/ci/select-cells.py: a raising inert "
                          f"detection degraded to {len(cells)} cells at tier "
                          f"'{tier}' (expected push-quick)")
    finally:
        sc.hits_inert = original

    if gate is not None and failsafe is not None and not set(gate) <= set(failsafe):
        errors.append(f"tests/ci/select-cells.py: the fail-safe selection "
                      f"does not cover the change-addressed gate ({len(gate)} "
                      f"cells, {len(set(gate) - set(failsafe))} outside the "
                      f"fail-safe) - a fatal selection error must only add "
                      f"cells")


# --- the option census (complements the checks above: per the owner's call,
# the per-deviation enforcement was withdrawn in favour of the designed cell
# sets - the census pins the option-leg accounting mechanically instead).
SCHEDULED_PROFILES = ("push-quick", "win-gate", "win-nightly", "linux-nightly",
                      "mac-nightly", "android-nightly", "full", "coverage",
                      # the weekly compat-audit night (the compat-audit-*
                      # profiles run on the ci-windows/ci-android schedules)
                      "compat-audit-windows", "compat-audit-android")
CENSUS_SETTINGS = {"MDBX_BUILD_CXX", "MDBX_CHECKING", "MDBX_DEBUG",
                   "MDBX_ENABLE_TESTS", "MDBX_TEST_TIMEOUT_SCALE",
                   "MDBX_SMOKE_EXTRA", "MDBX_TEST_EXPECT_LOCKING"}
_CENSUS_BOOL = {"ON": "ON", "TRUE": "ON", "1": "ON", "YES": "ON", "Y": "ON",
                "OFF": "OFF", "FALSE": "OFF", "0": "OFF", "NO": "OFF", "N": "OFF"}


def _cm_add_options():
    """The MDBX_* options of CMakeLists.txt: name -> the default expression
    (a paren-balanced scan of the add_option()/cmake_dependent_option()
    calls; the default is the last call argument)."""
    path = REPO_ROOT / "CMakeLists.txt"
    if not path.exists():
        return {}
    text = path.read_text(encoding="utf-8")
    out = {}
    for m in re.finditer(r"\b(add_option|cmake_dependent_option)\s*\(\s*MDBX\s+(\w+)", text):
        depth, i = 1, m.end()
        while depth and i < len(text):
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
            i += 1
        call = text[m.end():i - 1]
        out["MDBX_" + m.group(2)] = call.rsplit(",", 1)[-1].strip()
    return out


def _census_default(name, default, cid, args, cmake):
    """The option's default for a cell; None = the census skips it (an
    explicit AUTO default is its own coverage: any pin is a deviation)."""
    if default == "AUTO":
        return None
    fixed = {"${BUILD_SHARED_LIBS}": "ON", "${MDBX_BUILD_TOOLS_DEFAULT}": "ON",
             "${MDBX_ENABLE_TESTS}": "ON"}
    if default in fixed:
        return fixed[default]
    if default in ("${MDBX_AVOID_MSYNC_DEFAULT}", "${MDBX_ENABLE_EXCLUSIVE_FASTPATH_DEFAULT}"):
        return "ON" if cid.startswith("win") else "OFF"
    if default == "${MDBX_NATIVE_SEH_DEFAULT}":
        cut = args.get("MDBX_WITHOUT_MSVC_CRT", "OFF") == "ON"
        if "mingw" in cid:
            return "OFF"
        return "OFF" if "win32" in cid and cut else "ON"
    if default == "${MDBX_ALLOY_BUILD_DEFAULT}":
        multi = any(a.split("|", 1)[0] in ("-A", "-T") for a in cmake)
        return "OFF" if "debug" in cid or multi else "ON"
    return default


def check_option_census(cfg, errors):
    """The option census: every MDBX_* option of CMakeLists.txt is either
    set non-default by a cell of a scheduled profile or named in the
    registry's accounting note (the designed zero-carrier list of
    tests/AGENTS.md, "Coverage honesty"). An MDBX_* argument that is not an
    add_option option and not a known build setting fails loudly."""
    scheduled = set(SCHEDULED_PROFILES) & set(cfg.get("profiles", {}))
    options = _cm_add_options()
    if not options:
        errors.append("option census: CMakeLists.txt holds no MDBX add_option "
                      "calls (or the file is missing) - nothing to account")
        return
    notes, zones = _registry_prose(cfg, errors)
    accounting = zones + " " + " ".join(notes)
    carried = set()
    for cell in cfg.get("cells", []):
        cid = cell["id"]
        in_sched = bool({p for p, ids in cfg.get("profiles", {}).items()
                         if cid in ids} & scheduled)
        args, cmake = {}, cell.get("cmake") or []
        for arg in cmake:
            m = re.match(r"-D(MDBX_[A-Z0-9_]+)(?::\w+)?=(.*)", arg)
            if m:
                args[m.group(1)] = m.group(2)
        for name, raw in args.items():
            if name in CENSUS_SETTINGS:
                continue
            if name not in options:
                errors.append(
                    f"option census: cell {cid}: {name} is not an add_option "
                    f"option of CMakeLists.txt and not a known build setting - "
                    f"extend the census")
                continue
            if in_sched and name not in carried:
                default = _census_default(name, options[name], cid, args, cmake)
                value = raw.strip().strip('"').upper()
                value = _CENSUS_BOOL.get(value, value)
                if default is None or value != default:
                    carried.add(name)
    for name in sorted(options):
        if name not in carried and not re.search(r"\b" + name + r"\b", accounting):
            errors.append(
                f"option census: {name} has no non-default value carried by a "
                f"scheduled cell and is not named in the registry's accounting "
                f"note - carry it or document the exclusion")


# --- the version-duplicate lint (the matrix runs the tests once per
# build-options combination): cells that differ only in the version axes of
# the toolchain/runner/SDK (the -T|v142/v143/v145 toolset, the NDK r-series,
# the runner image version) and both carry tests are the duplication issue
# #1282 removed from the matrix - the lint keeps it removed as a forward
# guard. The comparison is field-based, never name tokens: the signature is
# the normalized runner family, the normalized cmake args, the CC/CXX env
# and the `ndk` field; two test-carrying cells whose signatures are EQUAL
# are a violation pair. The flip criterion is equal LIBRARY build options:
# the test-parameter args (-DMDBX_SMOKE_EXTRA, -DMDBX_TEST_TIMEOUT_SCALE,
# -DMDBX_TEST_EXPECT_LOCKING) are stripped from the signature and do not
# defeat it, while any
# libmdbx-option difference (an option, a standard, a build type, an arch)
# does - different build combinations by design, the
# AVOID_MSYNC/EXCLUSIVE_FASTPATH inversion of the win-msvc v143-vs-v145
# pair being the deliberate survivor. A build_only cell carries no ctest
# resolution and is exempt: a build-only duplicate is the approved
# distribution itself.
#
# Extending the registry: a new version axis or a new build-relevant field
# requires extending the signature normalizers. The known boundary:
# (a) the CC/CXX digit-collapse can merge a future mingw-64/mingw-32
#     word-width pair spelled via the toolchain paths - a word-width axis
#     must enter the signature explicitly if such cells appear (today the
#     -m32 compiler-flag pairs keep them apart);
# (b) env beyond CC/CXX and the `install`/`emulator` fields are not in the
#     signature - when a cell uses such a field to differentiate a build
#     (a CXXFLAGS-only or install-only variant), the new build-relevant
#     axis must be added to the signature, otherwise an equal-signature
#     pair is flagged as a duplicate by design today;
# (c) a compound toolset spelling (`-T|v143,host=x64`) and a dotted NDK
#     version escape the normalizers - new spellings extend them;
# (d) the comparison is order-sensitive over the cmake list and does not
#     normalize the `-D VAR=VAL` space form - the registry cells are
#     written in a canonical order and form, and a new spelling extends
#     the normalizers.
_TOOLSET_ARG = re.compile(r"^(-T\|)v\d+$")
_NDK_VERSION = re.compile(r"r\d+\w*")
_ENV_DIGITS = re.compile(r"\d+")
# the test parameters of the cmake line: they scale, annotate or declare
# the test run (the smoke extra, the timeout scale, the expected locking
# flavor), never the library build, so they are stripped from the
# signature - a test-parameter-only difference is the version-duplicate
# shape itself (a twin hidden behind a smoke extra must stay flagged)
_TEST_PARAMETER_ARGS = ("-DMDBX_SMOKE_EXTRA", "-DMDBX_TEST_TIMEOUT_SCALE",
                        "-DMDBX_TEST_EXPECT_LOCKING")


def _runner_family(runner):
    """The runner label without its image version: the whole windows*/macos*/
    xcode* family is one version axis (windows-2022 == windows-latest, the
    arm64 distinction lives in the -A| cmake arg - except the
    win-mscl-arm64-* cells, whose arm64 distinction lives in the CC/CXX
    toolchain paths, which the signature compares); ubuntu* keeps the -arm
    arch marker (ubuntu-26.04-arm vs ubuntu-latest differ in arch, not just
    in the image). An unknown label is its own family."""
    if runner.startswith("windows"):
        return "windows"
    if runner.startswith("macos") or runner.startswith("xcode"):
        return "macos"
    if runner.startswith("ubuntu"):
        return "ubuntu-arm" if runner.endswith("-arm") else "ubuntu"
    return f"runner:{runner}"


def _version_signature(cell):
    """The build-relevant signature of a cell with the version axes and the
    test parameters normalized away: (runner family, cmake args, CC/CXX
    env, ndk). The toolset -T|vNNN arg, the digit runs of the CC/CXX values
    (the Visual Studio version inside the clang-cl paths) and the r-series
    `ndk` field normalize; the -DMDBX_SMOKE_EXTRA,
    -DMDBX_TEST_TIMEOUT_SCALE and -DMDBX_TEST_EXPECT_LOCKING args are
    stripped (test parameters, not libmdbx build options); every other
    cmake arg - the build options, the C/C++ standard, the build type, the
    arch - stays verbatim."""
    args = []
    for arg in cell.get("cmake") or []:
        if arg.startswith(_TEST_PARAMETER_ARGS):
            continue
        m = _TOOLSET_ARG.match(arg)
        args.append(f"{m.group(1)}vNNN" if m else arg)
    env = cell.get("env") or {}
    compilers = tuple(sorted((k, _ENV_DIGITS.sub("N", v))
                             for k, v in env.items() if k in ("CC", "CXX")))
    ndk = cell.get("ndk")
    if isinstance(ndk, str) and _NDK_VERSION.fullmatch(ndk):
        ndk = "ndk-version"
    return (_runner_family(cell.get("runs-on") or ""), tuple(args),
            compilers, ndk)


def check_version_duplicates(cfg, errors):
    """The version-duplicate lint: two cells that both carry a ctest
    resolution (not build_only) while their version-normalized
    build-relevant signatures are equal are one error naming the whole
    group (https://github.com/Mithril-mine/libmdbx-devel/issues/1282; the
    canonical rule: testing-infra-v3.md,
    `@anchor:testing-infra-one-test-run-per-build-options-combination`).
    A difference in any libmdbx build-relevant
    field defeats the comparison, so a pair that differs in an option, a
    standard or an arch is never flagged; the test-parameter args
    (-DMDBX_SMOKE_EXTRA, -DMDBX_TEST_TIMEOUT_SCALE,
    -DMDBX_TEST_EXPECT_LOCKING) and ctest differences do not defeat it -
    the signature is the library build, and running the tests twice on one
    build is the duplication itself. Extending the
    registry: a new version axis or a new build-relevant field requires
    extending the signature normalizers (the boundary is stated at the
    section comment above)."""
    groups = {}
    for cell in cfg.get("cells", []):
        if cell.get("build_only"):
            continue
        groups.setdefault(_version_signature(cell), []).append(cell["id"])
    for ids in groups.values():
        if len(ids) > 1:
            errors.append(
                "cells " + ", ".join(sorted(ids)) + ": the same "
                "build-options combination differing only in the version "
                "axes (toolset/NDK/runner image) all carry tests - the "
                "matrix runs the tests once per build-options combination, "
                "on the latest toolchain/runner/SDK: the older-version "
                "duplicates become build_only (issue "
                "https://github.com/Mithril-mine/libmdbx-devel/issues/1282)")


# --- the ci-probes target lists: the workflow's explicit name lists must
# agree with the tree's probe registrations in both directions — the generic
# comparison the owner chose for the twice-missed list upkeep of
# https://github.com/Mithril-mine/libmdbx-devel/issues/786 (a check, not a
# private "update the list" rule; the both #656 consolidation rounds and the
# #655 rename round left the workflow's build list stale and the need was
# discovered after the fact, by a red cell). The registration side is scanned
# from the two CMake files that hold the probe units' registrations (the
# if(MDBX_PROBES) gates and the host clusters of their members); the
# consumer side is .github/workflows/ci-probes.yml — the build --target
# steps and the ctest -R selection; the registry (config.json, the source
# the other checks validate) answers the coverage closure through its
# MDBX_PROBES carrier cell, the scheduled leg whose ctest regex pins the
# probes-registered set. The predicates:
#   * every build --target name is a target the tree registers — a stale
#     name fails the build leg (the both missed rounds' shape);
#   * every build --target name is buildable by the step that names it: a
#     registration under a NOT WIN32/UNIX gate runs on POSIX alone and must
#     be named by the posix-only step, a WIN32-gated one runs on Windows
#     alone and no step of the ubuntu/windows/macos matrix can build it;
#   * every build --target name hosts at least one unit the workflow's
#     ctest -R selects — a host of nothing is a stale build entry or the
#     deletion of a selection name;
#   * every ctest -R alternative selects at least one registered unit;
#   * every selected unit's host target is named by a build step — the
#     binary a selected unit needs is never built otherwise;
#   * the coverage closure: every unit the probes gates register on POSIX
#     is selected by the workflow's ctest -R or by the carrier cell's ctest
#     regex — a registered probes target no CI consumer carries is the
#     forward duty the missed rounds left unchecked. A Windows-only gated
#     unit stays outside the closure: the registry carries no Windows
#     probes cell by design (the option-census accounting of config.json,
#     the coverage-honesty statement of tests/AGENTS.md), so no consumer
#     exists for it to join (shrink-retry-throttle-gh0170, the WIN32+PROBES
#     gate of https://github.com/Mithril-mine/libmdbx-devel/issues/170, is
#     the standing instance);
#   * the carrier cell's ctest regex names only registered units — the same
#     staleness the workflow's selection is checked against, on the other
#     consumer.
#   Known blind spot (the tree's own shape, not the check's): the workflow
#   deliberately runs a subset of a built cluster's units (t_issues-probes
#   builds seven, the selection names five), so dropping one sibling of an
#   already-covered host from the -R regex is invisible — the check pins
#   the target-list agreement, not the selection's internal completeness.
PROBES_WORKFLOW = ".github/workflows/ci-probes.yml"
PROBES_CMAKE_SOURCES = ("tests/CMakeLists.txt",
                        "tests/ut/issues/CMakeLists.txt")
_PROBES_OPEN = re.compile(r"^(?:if|foreach|while|macro|function)\s*\((.*)\)$")
_PROBES_IF = re.compile(r"^if\s*\((.*)\)$")
_PROBES_ELSE = re.compile(r"^(else|elseif)\b")
_PROBES_CLOSE = re.compile(r"^end(?:if|foreach|while|macro|function)\b")
_PROBES_GTEST_MERGED = re.compile(
    r"\badd_gtest_merged\s*\(\s*([^\s()]+)\s+SOURCES\b")
_PROBES_GTEST_UNIT = re.compile(
    r"\badd_gtest_unit\s*\(\s*([^\s()]+)\s+([^\s()]+)")
_PROBES_ADD_UT = re.compile(r"\badd_ut\s*\(\s*([^\s()]+)")
_PROBES_ANCHORED = re.compile(r"\^([A-Za-z0-9_.+-]+)\$")


def _cm_strip_comment(line):
    """The line without its trailing comment - a '#' outside the quotes."""
    quote = None
    for i, ch in enumerate(line):
        if quote:
            if ch == quote:
                quote = None
        elif ch in "\"'":
            quote = ch
        elif ch == "#":
            return line[:i]
    return line


def _cm_commands(text):
    """The CMake commands of a file, one string per command: a command spans
    source lines until its parenthesis balance closes (CMake needs no
    continuation marks), the comments outside the quotes are stripped."""
    out, buf = [], ""
    for line in text.splitlines():
        s = _cm_strip_comment(line).strip()
        buf = s if not buf else buf + " " + s
        if buf and buf.count("(") <= buf.count(")"):
            out.append(buf)
            buf = ""
    if buf.strip():
        out.append(buf)
    return out


def _cm_condition_flags(cond):
    """How one CMake condition constrains the legs this check reasons about:
    `probes` - the frame is the MDBX_PROBES gate itself (the workflow and
    the carrier cell both spell -DMDBX_PROBES=ON, so the frame holds in the
    build the check describes); `win32` - True when the condition holds on
    Windows alone (a WIN32 gate), False when on POSIX alone (NOT WIN32,
    UNIX), None when it says nothing about the platform (an option gate -
    the workflow spells MDBX_BUILD_CXX=ON and takes the MDBX_BUILD_TOOLS
    default ON, so a platform-silent frame is assumed to hold in its
    configure; the check's stated model)."""
    flags = {"probes": False, "win32": None}
    if re.fullmatch(r"\s*MDBX_PROBES\s*", cond):
        flags["probes"] = True
    if re.search(r"\bNOT\s+WIN32\b", cond) or re.search(r"\bUNIX\b", cond):
        flags["win32"] = False
    elif re.search(r"\bWIN32\b", cond):
        flags["win32"] = True
    return flags


def _cm_negated_flags(flags):
    """The flags of an else() arm - the complement of its if() condition."""
    return {"probes": flags["probes"],
            "win32": None if flags["win32"] is None
            else not flags["win32"]}


def _probes_registrations(texts, errors):
    """The test registrations of the probe units' CMake files: `units` maps
    a ctest unit name to {target, source, gated, on_windows, on_posix},
    `targets` maps a target name to the same flags plus its `units` set
    (add_gtest_merged builds the binary, add_gtest_unit registers the
    per-unit ctest entry, add_ut is the standalone unit target t_<name).
    The flags come from the enclosing if()-frames: `gated` - a MDBX_PROBES
    frame encloses the registration (the unit registers in the probes
    builds alone); `on_windows`/`on_posix` - every frame holds on that leg.
    A twice-registered unit is an error entry naming both places, never a
    silent overwrite."""
    units, targets = {}, {}

    def record(unit, target, flags, rel):
        reg = targets.setdefault(target, {"units": set()})
        reg.update(flags)
        reg["units"].add(unit)
        if unit in units:
            errors.append(f"{rel}: the unit '{unit}' registers twice (also "
                          f"in {units[unit]['source']}) - the scan cannot "
                          f"attribute its registration")
            return
        units[unit] = {"target": target, "source": rel, **flags}

    for rel in sorted(texts):
        stack = []
        for cmd in _cm_commands(texts[rel]):
            m = _PROBES_OPEN.match(cmd)
            if m:
                stack.append({"flags": _cm_condition_flags(m.group(1)),
                              "if_cond": m.group(1)
                              if _PROBES_IF.match(cmd) else None})
                continue
            m = _PROBES_ELSE.match(cmd)
            if m and stack:
                if m.group(1) == "else" and stack[-1]["if_cond"] is not None:
                    stack[-1] = {"flags":
                                 _cm_negated_flags(stack[-1]["flags"]),
                                 "if_cond": None}
                elif m.group(1) == "elseif":
                    cm = re.match(r"^elseif\s*\((.*)\)$", cmd)
                    stack[-1] = {"flags":
                                 _cm_condition_flags(cm.group(1) if cm
                                                     else ""),
                                 "if_cond": None}
                continue
            if _PROBES_CLOSE.match(cmd):
                if stack:
                    stack.pop()
                continue
            flags = {"gated": any(f["flags"]["probes"] for f in stack),
                     "on_windows": all(f["flags"]["win32"] is not False
                                       for f in stack),
                     "on_posix": all(f["flags"]["win32"] is not True
                                     for f in stack)}
            m = _PROBES_GTEST_MERGED.search(cmd)
            if m:
                targets.setdefault(m.group(1),
                                   {"units": set()}).update(flags)
                continue
            m = _PROBES_GTEST_UNIT.search(cmd)
            if m:
                record(m.group(2), m.group(1), flags, rel)
                continue
            m = _PROBES_ADD_UT.search(cmd)
            if m:
                record(m.group(1), "t_" + m.group(1), flags, rel)
    return units, targets


def _probes_workflow_lists(text, errors):
    """The explicit name lists of ci-probes.yml: the build --target names of
    the all-OS and the posix-only steps and the ctest -R alternatives. The
    steps are told apart by the nearest `if:` line above each build command
    (the runner.os != 'Windows' condition marks the posix-only step); the
    file's actual shape - the target list inline to the end of the command
    line, the -R regex quoted. A workflow without the lists is a shape the
    check cannot audit: an error entry, not an empty green pass."""
    build_all, build_posix, ctest_alts = [], [], []
    last_if = ""
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("- "):  # a step boundary: the previous if: is spent
            last_if = ""
        m = re.match(r"if:\s*(.*)$", s)
        if m:
            last_if = m.group(1)
            continue
        m = re.search(r"\bcmake\s+--build\s+\S+.*\s--target\s+(.+)$", s)
        if m:
            # the target list runs to the first flag (t1 t2 -j 4): the names
            # never start with '-', the flags follow the list
            names = []
            for t in m.group(1).split():
                if t.startswith("-"):
                    break
                names.append(t)
            if re.search(r"runner\.os\s*!=\s*['\"]?Windows", last_if):
                build_posix.extend(names)
            else:
                build_all.extend(names)
            last_if = ""
            continue
        m = re.search(r"\bctest\s+.*?\s-R\s+(?:'([^']*)'|\"([^\"]*)\"|(\S+))",
                      s)
        if m:
            regex = m.group(1) if m.group(1) is not None else (
                m.group(2) if m.group(2) is not None else m.group(3))
            ctest_alts.extend(a.strip() for a in regex.split("|")
                              if a.strip())
    if not (build_all or build_posix):
        errors.append(f"{PROBES_WORKFLOW}: the workflow carries no build "
                      f"--target list - the subject of the probes-targets "
                      f"check is gone")
    if not ctest_alts:
        errors.append(f"{PROBES_WORKFLOW}: the workflow carries no ctest -R "
                      f"selection - the subject of the probes-targets check "
                      f"is gone")
    return {"build_all": build_all, "build_posix": build_posix,
            "ctest_alts": ctest_alts}


def _probes_regex_hits(alt, names, where, errors):
    """The registered names one ctest -R alternative selects: `^name$` is
    the literal spelling of both consumers, anything else is matched as a
    regex over the registered names - a broken regex is an error entry,
    never a traceback. The second answer tells the literal spelling apart,
    so a stale literal is named as such."""
    m = _PROBES_ANCHORED.fullmatch(alt)
    if m:
        return {m.group(1)}, True
    try:
        return {n for n in names if re.search(alt, n)}, False
    except re.error as e:
        errors.append(f"{where}: the ctest alternative '{alt}' is a broken "
                      f"regex ({e})")
        return set(), False


def _probes_carrier_cells(cfg, errors):
    """The registry's MDBX_PROBES carrier cells: the cells spelling
    -DMDBX_PROBES=ON (the census's boolean spellings) with a ctest regex -
    the scheduled legs that run the probe-gated units by name. The registry
    is the same source the other checks validate."""
    carriers = []
    for cell in cfg.get("cells", []):
        raw = (_last_option(cell, "MDBX_PROBES") or "").strip().strip('"')
        if _CENSUS_BOOL.get(raw.upper(), raw.upper()) != "ON":
            continue
        ctest = cell.get("ctest")
        regex = ctest.get("regex") if isinstance(ctest, dict) else None
        if not regex:
            errors.append(f"cell {cell.get('id', '?')}: the MDBX_PROBES=ON "
                          f"carrier carries no ctest regex - the coverage "
                          f"closure of the probes-gated units is "
                          f"unanswerable")
            continue
        carriers.append((cell.get("id", "?"), regex))
    return carriers


def check_probes_targets(cfg, errors, workflow_text=None, cmake_texts=None):
    """The ci-probes.yml name lists vs the tree's probe registrations, both
    directions (https://github.com/Mithril-mine/libmdbx-devel/issues/786) -
    the predicate set is stated at the section comment above. The workflow
    and CMake texts are injectable for the tests; without them the files
    are read from the tree, and the registry answers the carrier side (the
    MDBX_PROBES cells' ctest regexes)."""
    if workflow_text is None:
        workflow_text = _read_rel(PROBES_WORKFLOW, errors)
        if workflow_text is None:
            return
    if cmake_texts is None:
        cmake_texts = {}
        for rel in PROBES_CMAKE_SOURCES:
            text = _read_rel(rel, errors)
            if text is None:
                return
            cmake_texts[rel] = text
    units, targets = _probes_registrations(cmake_texts, errors)
    lists = _probes_workflow_lists(workflow_text, errors)
    registered = set(units)

    selected = set()
    for alt in lists["ctest_alts"]:
        hits, literal = _probes_regex_hits(alt, registered,
                                           PROBES_WORKFLOW, errors)
        if literal:
            name = next(iter(hits))
            if name not in units:
                errors.append(f"{PROBES_WORKFLOW}: the ctest -R alternative "
                              f"'{alt}' names no unit the tree registers - "
                              f"a renamed or removed registration left the "
                              f"selection stale")
        elif not hits:
            errors.append(f"{PROBES_WORKFLOW}: the ctest -R alternative "
                          f"'{alt}' selects nothing the tree registers")
        selected |= hits

    built = set(lists["build_all"]) | set(lists["build_posix"])
    for step, names, posix_step in (("all-OS", lists["build_all"], False),
                                    ("posix-only", lists["build_posix"],
                                     True)):
        for t in dict.fromkeys(names):
            reg = targets.get(t)
            if reg is None:
                errors.append(f"{PROBES_WORKFLOW}: the {step} build names "
                              f"target '{t}' - no target of that name is "
                              f"registered in "
                              f"{', '.join(PROBES_CMAKE_SOURCES)} (a "
                              f"merged, renamed or removed target: the "
                              f"build leg fails)")
                continue
            if not posix_step and not reg["on_windows"]:
                errors.append(f"{PROBES_WORKFLOW}: the {step} build names "
                              f"target '{t}' - its registration does not "
                              f"run on Windows (a NOT WIN32/UNIX gate): the "
                              f"Windows leg fails, name it in the "
                              f"posix-only step")
            if not reg["on_posix"]:
                errors.append(f"{PROBES_WORKFLOW}: the {step} build names "
                              f"target '{t}' - its registration does not "
                              f"run on POSIX (a WIN32 gate): the Linux and "
                              f"macOS legs fail, and no step of this "
                              f"workflow can build it")
            if not (reg["units"] & selected):
                errors.append(f"{PROBES_WORKFLOW}: the {step} build names "
                              f"target '{t}' - no unit the ctest -R "
                              f"selection names lives in it (a stale build "
                              f"entry, or a selection name was deleted)")
    for u in sorted(selected & registered):
        host = units[u]["target"]
        if host not in built:
            errors.append(f"{PROBES_WORKFLOW}: the ctest -R selection names "
                          f"'{u}' whose host target '{host}' no build step "
                          f"names - the binary is never built")

    carriers = _probes_carrier_cells(cfg, errors)
    carrier_names = set()
    for cid, regex in carriers:
        for alt in (a.strip() for a in regex.split("|")):
            if not alt:
                continue
            hits, literal = _probes_regex_hits(alt, registered,
                                               f"cell {cid}", errors)
            if literal and not hits <= registered:
                errors.append(f"cell {cid}: the ctest regex alternative "
                              f"'{alt}' names no unit the tree registers - "
                              f"a renamed or removed registration left the "
                              f"carrier's pin stale")
            carrier_names |= hits
    ids = ", ".join(cid for cid, _ in carriers)
    for u, reg in sorted(units.items()):
        if (reg["gated"] and reg["on_posix"]
                and u not in selected and u not in carrier_names):
            errors.append(f"the probes-gated unit '{u}' (target "
                          f"'{reg['target']}') is selected neither by "
                          f"{PROBES_WORKFLOW}'s ctest -R nor by the "
                          f"MDBX_PROBES carrier cell's ctest regex ({ids}) "
                          f"- a registered probes target no CI consumer "
                          f"carries")


def check_ci_run_call_sites(errors, workflows_dir=None):
    """Every reusable ci-run.yml call site passes BOTH the `nightly:` and the
    `scheduled:` inputs. The scheduled no-skip semantics (the SKIP-mechanics
    policy of issues https://github.com/Mithril-mine/libmdbx-devel/issues/1160
    and https://github.com/Mithril-mine/libmdbx-devel/issues/1279) travel
    these two inputs alone: run-cell.py takes the scheduled leg when either
    is set, and a caller that forgets one of them silently falls back to the
    input's default (false) - which is right for the push/PR-like legs and a
    silent skip-export for a scheduled or full-scope one. The `with:` block
    follows the `uses:` line in every caller; the block is its contiguous
    deeper-indented tail (the same text-pinning style as the
    selection-default spelling check, no YAML dependency)."""
    workflows_dir = workflows_dir or REPO_ROOT / ".github" / "workflows"
    uses_re = re.compile(r"^(\s*)uses:\s*\./\.github/workflows/ci-run\.yml\s*$")
    with_re = re.compile(r"^(\s+)with:\s*$")
    key_re = re.compile(r"^\s+\"?([A-Za-z-]+)\"?:")
    for path in sorted(workflows_dir.glob("*.yml")):
        lines = path.read_text(encoding="utf-8").splitlines()
        for idx, line in enumerate(lines):
            m = uses_re.match(line)
            if not m:
                continue
            # The `with:` mapping is a sibling of `uses:` (the same indent);
            # its entries are the contiguous deeper-indented tail after it.
            with_line = next((j for j in range(idx + 1, len(lines))
                              if with_re.match(lines[j])), None)
            if with_line is None:
                errors.append(f"{path.name}: the ci-run.yml call site "
                              f"carries no 'with:' block at all")
                continue
            with_indent = len(with_re.match(lines[with_line]).group(1))
            keys = set()
            walk = with_line + 1
            while walk < len(lines):
                nxt = lines[walk]
                if not nxt.strip() or nxt.lstrip().startswith("#"):
                    walk += 1
                    continue
                if len(nxt) - len(nxt.lstrip()) <= with_indent:
                    break
                km = key_re.match(nxt)
                if km:
                    keys.add(km.group(1))
                walk += 1
            for required in ("nightly", "scheduled"):
                if required not in keys:
                    errors.append(
                        f"{path.name}: the ci-run.yml call site passes no "
                        f"'{required}:' input - the runtime-limit budgets "
                        f"ride the nightly/scheduled inputs alone and a "
                        f"missing one silently defaults to false")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("cmd", choices=("check-coverage", "check-structure",
                                    "check-probes-targets", "list-counts"))
    ap.add_argument("--registry", default=str(REGISTRY))
    args = ap.parse_args()

    cfg = json.loads(Path(args.registry).read_text(encoding="utf-8"))
    errors = []
    check_structure(cfg, errors)
    check_ci_run_call_sites(errors)
    check_selection_default(errors)
    check_selection_policy(cfg, errors)
    # the ci-dispatch validate-config job runs check-structure and
    # check-coverage as separate invocations: both commands audit the
    # ci-probes target lists and the version-duplicate lint through the
    # unconditional calls above, and the check-probes-targets command names
    # the probes audit for a direct run
    check_probes_targets(cfg, errors)
    check_version_duplicates(cfg, errors)
    if args.cmd == "check-coverage":
        check_coverage(cfg, errors)
        check_option_census(cfg, errors)
    if args.cmd == "list-counts":
        return list_count_statements(cfg)

    if errors:
        print(f"validate-config[{args.cmd}]: {len(errors)} issue(s):",
              file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1
    print(f"validate-config[{args.cmd}]: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
