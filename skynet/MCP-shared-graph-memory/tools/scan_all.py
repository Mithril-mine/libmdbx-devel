#!/usr/bin/env python3
"""Оркестратор многоплатформенного сканирования карты исходников.

Связывает существующие инструменты в детерминированную последовательность:

    configure → scan (linux/win32[/macos]) → merge → uncovered
             → project → probes → anchors → validate → load (pin-бэкап → --replace) → report

Локально воспроизводит то, что делает CI (`.github/workflows/ci-codegraph.yml`),
включая кросс-скан win32 через clang → mingw-w64. macOS-артефакт локально
невозможен без osxcross/SDK — берётся из CI (`--artifacts-from-ci <run-id>`).

Каждый конфиг обязан внести символы (fail-loudly, см. CODEGRAPH.md).
"""

import argparse
import json
import os
import subprocess
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
MODULE_DIR = os.path.dirname(TOOLS_DIR)
# шаг module-lib импортирует mcp.libmdbx (единая таблица имён библиотеки):
# запуск скриптом не кладёт cwd на sys.path, а у конвейера догоняющего
# скана PYTHONPATH пуст — свой пакет делаем импортируемым сами, как
# load_map.py (без этого в окружении конвейера module-lib падал бы
# ModuleNotFoundError ещё до сканов)
sys.path.insert(0, MODULE_DIR)
REPO_ROOT = os.path.dirname(os.path.dirname(MODULE_DIR))
ARTIFACTS = os.path.join(TOOLS_DIR, "artifacts")
DEFAULT_DB = os.path.expanduser("~/.local/share/shared-graph-memory/db.mdbx")

BUILD_SCAN = os.path.join(REPO_ROOT, "_build-scan")
COMPILE_DB = os.path.join(BUILD_SCAN, "compile_commands.json")

CMAKE_CONFIGURE = [
    "cmake", "-S", REPO_ROOT, "-B", BUILD_SCAN,
    "-DCMAKE_BUILD_TYPE=Debug",
    "-DMDBX_BUILD_CXX=ON",
    "-DMDBX_ENABLE_TESTS=ON",
    "-DMDBX_BUILD_TOOLS=ON",
    "-DINTERPROCEDURAL_OPTIMIZATION=OFF",
    "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    "-DMDBX_ALLOY_BUILD=ON",
    "-DMDBX_USE_MINCORE=OFF",
]


def _sh(cmd, step, dry_run=False, cwd=REPO_ROOT):
    if dry_run:
        print("  [dry-run] %s" % " ".join(str(c) for c in cmd))
        return 0
    print("  → %s" % " ".join(str(c) for c in cmd))
    r = subprocess.run(cmd, cwd=cwd)
    if r.returncode != 0:
        sys.stderr.write("scan_all: step '%s' failed (exit %d)\n" % (step, r.returncode))
        raise SystemExit(r.returncode)
    return r.returncode


def _tool(name):
    return os.path.join(TOOLS_DIR, name)


def _scan_cmd(config, target=None, extra=None):
    cmd = [sys.executable, _tool("scan_symbols.py"), "--config", config,
           "--cc", COMPILE_DB,
           "--out", os.path.join(ARTIFACTS, "codegraph-%s.json" % config)]
    if target:
        cmd += ["--target", target]
    if extra:
        cmd += ["--extra-flags", extra]
    return cmd


def _artifact(name):
    return os.path.join(ARTIFACTS, name)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--configs", default="linux,win32",
                    help="конфигурации сканирования через запятую (linux, win32, macos)")
    ap.add_argument("--db", default=DEFAULT_DB, help="путь к живой БД (для --load)")
    ap.add_argument("--skip-build", action="store_true",
                    help="пропустить cmake-configure _build-scan; подразумевает, что "
                         "compile_commands.json уже существует (или не нужен — dry-run/тесты)")
    ap.add_argument("--skip-merge", action="store_true")
    ap.add_argument("--skip-project", action="store_true")
    ap.add_argument("--skip-probes", action="store_true")
    ap.add_argument("--skip-anchors", action="store_true")
    ap.add_argument("--skip-system-deps", action="store_true",
                    help="пропустить скан системного include-графа")
    ap.add_argument("--skip-validate", action="store_true")
    ap.add_argument("--validate-full", action="store_true",
                    help="дополнительно к fixture запустить validate_map.py --tus full")
    ap.add_argument("--skip-load", action="store_true", help="не писать в БД")
    ap.add_argument("--skip-backup", action="store_true",
                    help="не делать pin-бэкап перед load (по умолчанию делается)")
    ap.add_argument("--skip-uncovered", action="store_true")
    ap.add_argument("--dry-run", action="store_true", help="только печатать команды")
    ap.add_argument("--artifacts-from-ci", default=None, metavar="RUN_ID",
                    help="скачать macOS-артефакт из GitHub Actions (gh run download)")
    ap.add_argument("--merge-extra", default=None, metavar="ARTIFACT",
                    help="доп. артефакт для merge (путь к JSON), напр. из CI")
    args = ap.parse_args(argv)

    configs = [c.strip() for c in args.configs.split(",") if c.strip()]
    if args.artifacts_from_ci and "macos" not in configs:
        # fail-loudly до любой работы: без конфига macos ветка macOS ниже не
        # выполняется, флаг принимался, но не использовался — merged-карта
        # выходила без macOS-тел
        sys.stderr.write(
            "scan_all: --artifacts-from-ci %s бесполезен без macos в --configs; "
            "передайте --configs linux,win32,macos\n" % args.artifacts_from_ci)
        raise SystemExit(1)

    os.makedirs(ARTIFACTS, exist_ok=True)

    if not os.path.exists(COMPILE_DB):
        if args.skip_build:
            # вызывающий обещал, что _build-scan уже настроен; в dry-run/тестах
            # этого файла может и не быть — оставляем на совести вызывающего
            pass
        else:
            _sh(CMAKE_CONFIGURE, "configure", args.dry_run)

    # Библиотека модуля нужна шагу load (mcp.cli/load_map импортируют mcp).
    # Сборка раньше была вложена в ветку бэкапа и при --skip-backup не
    # выполнялась: конвейер отсканировал всё и падал на load с
    # "cannot load library". Строим ПЕРЕД сканом независимо от
    # --skip-backup; шаг бэкапа больше ничего не строит.
    if not args.skip_load and not os.environ.get("MDBX_SO_PATH"):
        # имена библиотеки платформенные (.so/.dylib/.dll) — единый источник
        # mcp.libmdbx; сам пакет здесь не импортируется при --skip-load
        from mcp.libmdbx import _PACKAGE_LIB_NAMES  # noqa: PLC0415
        lib_dir = os.path.join(MODULE_DIR, "mcp", "_lib")
        if not any(os.path.isfile(os.path.join(lib_dir, name))
                   for name in _PACKAGE_LIB_NAMES):
            _sh([sys.executable, _tool("build_libmdbx.py"), "--src", REPO_ROOT],
                "module-lib", args.dry_run)

    # scan per config
    for cfg in configs:
        if cfg == "win32":
            cmd = _scan_cmd(cfg, target="x86_64-w64-windows-gnu")
        elif cfg == "macos":
            macos_art = _artifact("codegraph-macos.json")
            if args.artifacts_from_ci:
                # запрошенный прогон — источник истины: артефакт скачивается
                # из него. С --name gh распаковывает файлы артефакта прямо в
                # --dir, то есть ровно в путь macos_art, — отдельное
                # перемещение не нужно (убрано: это было перемещение файла
                # самого в себя). Существующий локальный файл gh не
                # перезаписывает — скачивание тогда отказывает громко
                # (SystemExit из _sh), и молча использовать устаревший
                # локальный файл нельзя; в конвейере догоняющего скана
                # worktree свежий, путь всегда пуст
                _sh(["gh", "run", "download", args.artifacts_from_ci,
                     "--name", "codegraph-macos", "--dir", ARTIFACTS],
                    "download-macos", args.dry_run)
            elif not os.path.exists(macos_art):
                sys.stderr.write("scan_all: macOS-скан локально невозможен; "
                                 "используйте --artifacts-from-ci <run-id> или не включайте macos\n")
                raise SystemExit(1)
            continue
        else:
            cmd = _scan_cmd(cfg)
        _sh(cmd, "scan-%s" % cfg, args.dry_run)

    # system-deps: per-config scan + merge (системный include-граф)
    if not args.skip_system_deps and not args.dry_run:
        # Конвейер на конфиг: scan-headers -> system-deps-headers-<cfg>.json;
        # scan-uses (provides_from=headers) -> system-deps-<cfg>.json
        # (headers+uses вместе). Merge берёт полные per-config артефакты.
        sd_arts = []
        for cfg in configs:
            if cfg == "macos":
                continue  # локально невозможен; артефакт из CI через --merge-extra
            hdrs_art = _artifact("system-deps-headers-%s.json" % cfg)
            full_art = _artifact("system-deps-%s.json" % cfg)
            cross = ["--target", "x86_64-w64-windows-gnu"] if cfg == "win32" else []
            _sh([sys.executable, _tool("scan_system_deps.py"),
                 "--mode", "scan-headers", "--config", cfg,
                 "--cc", COMPILE_DB, *cross,
                 "--out", hdrs_art],
                "sysdeps-headers-%s" % cfg, args.dry_run)
            _sh([sys.executable, _tool("scan_system_deps.py"),
                 "--mode", "scan-uses", "--config", cfg,
                 "--cc", COMPILE_DB, *cross,
                 "--provides-from", hdrs_art,
                 "--out", full_art],
                "sysdeps-uses-%s" % cfg, args.dry_run)
            sd_arts.append(full_art)
        merge_sd = sd_arts + ([args.merge_extra] if args.merge_extra else [])
        if len(merge_sd) >= 2 or args.dry_run:
            _sh([sys.executable, _tool("scan_system_deps.py"),
                 "--mode", "merge", "--scans", ",".join(merge_sd),
                 "--out", _artifact("system-deps.json")],
                "sysdeps-merge", args.dry_run)

    # merge
    if not args.skip_merge:
        merge_inputs = [_artifact("codegraph-%s.json" % c) for c in configs]
        missing = [c for c, p in zip(configs, merge_inputs) if not os.path.exists(p)]
        if missing and not args.dry_run:
            # fail-loudly: запрошенный конфиг молча не выпадает из merged —
            # ровно тот класс silent-loss, против которого весь конвейер.
            sys.stderr.write("scan_all: merge: отсутствуют артефакты конфигов: %s; "
                             "запустите их скан или передайте --artifacts-from-ci\n" % missing)
            raise SystemExit(1)
        merge_inputs = [p for p in merge_inputs if os.path.exists(p)]
        if args.merge_extra:
            merge_inputs.append(args.merge_extra)
        if len(merge_inputs) < 2 and not args.dry_run:
            sys.stderr.write("scan_all: для merge нужно ≥2 артефакта, есть: %s\n" % merge_inputs)
            raise SystemExit(1)
        cmd = [sys.executable, _tool("scan_symbols.py"), "--merge"] + merge_inputs + \
              ["--out", _artifact("codegraph.json")]
        _sh(cmd, "merge", args.dry_run)

        if not args.skip_uncovered:
            _sh([sys.executable, _tool("scan_uncovered.py"),
                 "--map", _artifact("codegraph.json")],
                "uncovered", args.dry_run)

    # project-map
    if not args.skip_project:
        _sh([sys.executable, _tool("scan_project.py"), "--repo", REPO_ROOT,
             "--out", _artifact("project-map.json")], "project", args.dry_run)

    # probes
    if not args.skip_probes:
        _sh([sys.executable, _tool("scan_probes.py"),
             "--src", os.path.join(REPO_ROOT, "src"),
             "--probe-bus", os.path.join(REPO_ROOT, "docs", "engineering", "probe-bus.md"),
             "--out", _artifact("probes.json"), "--dry-run"], "probes", args.dry_run)

    # anchors — явные якоря кода (теги в исходниках и документах)
    if not args.skip_anchors:
        _sh([sys.executable, _tool("scan_anchors.py"), "--root", REPO_ROOT,
             "--out", _artifact("anchors.json")], "anchors", args.dry_run)

    # validate
    merged = _artifact("codegraph.json")
    if not args.skip_validate and os.path.exists(merged):
        _sh([sys.executable, _tool("validate_map.py"), "--map", merged, "--tus", "fixture"],
            "validate-fixture", args.dry_run)
        if args.validate_full:
            _sh([sys.executable, _tool("validate_map.py"), "--map", merged, "--tus", "full"],
                "validate-full", args.dry_run)

    # load into DB
    if not args.skip_load and os.path.exists(merged):
        if not args.skip_backup and not args.dry_run:
            # pin-точка перед перезаписью структурного слоя: контрактный бэкап.
            # cwd = MODULE_DIR: пакет mcp живёт в skynet/MCP-shared-graph-memory/mcp/,
            # и "-m mcp.cli" резолвится только при запуске из этого каталога
            # (issue gh0372: cwd=REPO_ROOT не попадает в sys.path).
            # Библиотека для mcp.cli гарантирована шагом module-lib выше
            # (или MDBX_SO_PATH вызывающего).
            _sh([sys.executable, "-m", "mcp.cli", "--path", args.db, "backup"],
                "backup-pin", args.dry_run, cwd=MODULE_DIR)
        project = _artifact("project-map.json")
        cmd = [sys.executable, _tool("load_map.py"), "--map", merged, "--db", args.db,
               "--replace"]
        if os.path.exists(project):
            cmd += ["--project", project]
        sysdeps = _artifact("system-deps.json")
        if not args.skip_system_deps and os.path.exists(sysdeps):
            cmd += ["--system-deps", sysdeps]
        _sh(cmd, "load", args.dry_run)

    # report
    if os.path.exists(merged):
        with open(merged, encoding="utf-8") as f:
            a = json.load(f)
        print("=== report ===")
        print("configs:", a.get("configs"))
        print("counts:", json.dumps(a.get("counts", {})))
        print("uncovered:", len(a.get("uncovered", [])))


if __name__ == "__main__":
    main()
