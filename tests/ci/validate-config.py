#!/usr/bin/env python3
# Infra v3 (D2): validate the CI cell registry (tests/ci/config.json) for
# structural consistency and axis coverage of the change-addressed gate
# (the selector's union(push-quick + win-gate), pinned by import), and the
# change-selection default base for spelling agreement.
#
# Guarantees (auto-checks, no manual bookkeeping):
#   * every id referenced by a profile/common_prefixes exists in cells;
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
#   * the checking-first policy: every test-running cell carries an explicit
#     -DMDBX_CHECKING>0, and the designated Release exceptions carry the
#     `checking_exception` field instead — the field is the one source of
#     truth: it must be a non-empty reason on the Release cell with the
#     debug off it names, and a field that lies (next to the option, on a
#     build_only cell that runs no tests, or on a cell of another build
#     type or with the debug on) is an error; a spelled -DMDBX_CHECKING
#     must be a value CMake accepts (OFF, ON, an integer -1..3).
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
    when the option is not spelled. Last-wins like the cmake command line
    and the census parser: a repeated spelling takes its last value."""
    value = None
    for arg in cell.get("cmake") or []:
        m = re.match(rf"-D{name}(?::\w+)?=(.*)", arg)
        if m:
            value = m.group(1)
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

    # common_prefixes exist in the tree
    for prefix in cfg.get("common_prefixes", []):
        p = REPO_ROOT / prefix
        if not p.exists():
            errors.append(f"common_prefix '{prefix}' does not exist in tree")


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



# --- the option census (complements the checks above: per the owner's call,
# the per-deviation enforcement was withdrawn in favour of the designed cell
# sets - the census pins the option-leg accounting mechanically instead).
SCHEDULED_PROFILES = ("push-quick", "win-gate", "win-nightly", "linux-nightly",
                      "mac-nightly", "android-nightly", "full", "coverage")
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
    accounting = cfg.get("zones_notes", "") + " " + " ".join(cfg.get("notes", []))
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


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("cmd", choices=("check-coverage", "check-structure"))
    ap.add_argument("--registry", default=str(REGISTRY))
    args = ap.parse_args()

    cfg = json.loads(Path(args.registry).read_text(encoding="utf-8"))
    errors = []
    check_structure(cfg, errors)
    check_selection_default(errors)
    if args.cmd == "check-coverage":
        check_coverage(cfg, errors)
        check_option_census(cfg, errors)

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
