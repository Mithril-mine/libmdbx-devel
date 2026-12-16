"""Тесты оркестратора многоплатформенного сканирования (tools/scan_all.py).

Инструменты не запускаются по-настоящему: subprocess.run мокается, чтобы
тесты не зависели от _build-scan/compile_commands и работали на любой
платформе (без сравнений pagesize и производных с константами).
"""

import json
import os
import subprocess
import sys

import pytest

TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                     "tools")
sys.path.insert(0, TOOLS)
import scan_all as sa  # noqa: E402

from mcp.libmdbx import _PACKAGE_LIB_NAMES  # noqa: E402


class _FakeProc:
    returncode = 0
    stdout = ""
    stderr = ""


@pytest.fixture()
def fake_run(monkeypatch, tmp_path):
    calls = []

    def _run(cmd, **kwargs):
        calls.append(cmd)
        return _FakeProc()

    monkeypatch.setattr(subprocess, "run", _run)
    # все артефакты пишем во временный каталог, чтобы не мусорить в репо
    monkeypatch.setattr(sa, "ARTIFACTS", str(tmp_path))
    return calls


def _argv(configs="linux,win32", skip_load=True, **flags):
    a = ["--configs", configs, "--db", ":memory:", "--skip-build"]
    if skip_load:
        a.append("--skip-load")
    for k, v in flags.items():
        if v is True:
            a.append("--" + k.replace("_", "-"))
        elif v:
            a += ["--" + k.replace("_", "-"), str(v)]
    return a


def _write_artifact(tmp_path, name, functions):
    path = os.path.join(str(tmp_path), name)
    body = {
        "config": name.split("-")[1].split(".")[0],
        "configs": [name.split("-")[1].split(".")[0]],
        "platform": "test",
        "counts": {"functions": functions, "types": 1, "macros": 1,
                   "blocks": 10, "edges": 2, "unresolved_edges": 0,
                   "regions": 3},
        "symbols": {"fn:f%d" % i: {"kind": "function", "name": "f%d" % i,
                                    "file": "src/x.c", "module": "x",
                                    "l0": 1, "l1": 2, "blocks": [], "regions": []}
                    for i in range(functions)},
        "edges": [], "regions": [], "tus": [], "errors": {},
    }
    with open(path, "w", encoding="utf-8") as f:
        json.dump(body, f)
    return path


def _step_indices(calls, *tools):
    """Индексы вызовов, содержащих ВСЕ названные инструменты; инструмент —
    сам элемент списка аргументов или его basename (точное сравнение
    элементов, не подстрока по str(list): путь, содержащий имя другого
    инструмента, не матчится)."""
    out = []
    for i, c in enumerate(calls):
        if all(any(str(x) == t or os.path.basename(str(x)) == t for x in c)
               for t in tools):
            out.append(i)
    return out


def test_win32_scan_uses_mingw_target(fake_run, tmp_path):
    """win32-конфиг сканируется через clang --target=x86_64-w64-windows-gnu."""
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    sa.main(_argv())
    win = [c for c in fake_run if "--config" in c and "win32" in c[c.index("--config") + 1:]]
    assert win, "нет вызова scan_symbols.py --config win32"
    assert "--target" in win[0] and win[0][win[0].index("--target") + 1] == "x86_64-w64-windows-gnu", win[0]


def test_anchors_step_runs_after_probes(fake_run, tmp_path):
    """anchors — шаг оркестратора сразу после probes; --skip-anchors убирает его."""
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    sa.main(_argv())
    cmds = [str(c) for c in fake_run]
    probes_i = next(i for i, c in enumerate(cmds) if "scan_probes.py" in c)
    anchors = [c for c in fake_run
               if any(str(x).endswith("scan_anchors.py") for x in c)]
    assert anchors, "ожидался вызов scan_anchors.py"
    cmd = anchors[0]
    assert "--root" in cmd, "якоря собираются от корня репозитория"
    out_i = cmd.index("--out")
    assert str(cmd[out_i + 1]).endswith("anchors.json"), cmd
    assert probes_i < cmds.index(str(cmd)), "anchors должен идти после probes"
    fake_run.clear()
    sa.main(_argv(skip_anchors=True))
    assert not any(any(str(x).endswith("scan_anchors.py") for x in c)
                   for c in fake_run), "--skip-anchors убирает шаг"


def test_macos_without_ci_artifact_fails(fake_run):
    """macos без --artifacts-from-ci — понятная ошибка (локально нет SDK)."""
    with pytest.raises(SystemExit) as exc:
        sa.main(_argv(configs="linux,macos"))
    assert exc.value.code == 1


def test_merge_requires_two_artifacts(fake_run, tmp_path):
    """<2 артефакта для merge — понятная ошибка (fail-loudly)."""
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    with pytest.raises(SystemExit) as exc:
        sa.main(_argv(configs="linux,win32"))
    assert exc.value.code == 1


def test_report_prints_merged_counts(fake_run, tmp_path):
    """После успешного merge report печатает счётчики merged-артефакта."""
    _write_artifact(tmp_path, "codegraph-linux.json", 4)
    _write_artifact(tmp_path, "codegraph-win32.json", 5)
    # merged-артефакт (оркестратор бы его создал; тут — вручную для отчёта)
    merged = os.path.join(str(tmp_path), "codegraph.json")
    body = {"configs": ["linux", "win32"], "counts": {"functions": 7},
            "uncovered": [], "symbols": {}, "edges": [], "regions": []}
    with open(merged, "w", encoding="utf-8") as f:
        json.dump(body, f)
    sa.main(_argv())


def test_dry_run_prints_commands_without_executing(fake_run, tmp_path):
    """--dry-run не исполняет subprocess, только печатает."""
    sa.main(_argv(dry_run=True))
    assert fake_run == [], "dry-run не должен вызывать subprocess"


def test_merge_fails_loudly_on_missing_requested_config(fake_run, tmp_path, capsys):
    """Запрошенный конфиг без артефакта — явная ошибка, не тихий пропуск.

    Раньше оркестратор фильтровал merge_inputs по os.path.exists() и молча
    терял запрошенную платформу из merged-артефакта.
    """
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    # win32 запрошен, но его артефакта нет
    with pytest.raises(SystemExit) as exc:
        sa.main(_argv(configs="linux,win32"))
    assert exc.value.code == 1
    err = capsys.readouterr().err
    assert "win32" in err and "artifact" in err.lower()

def test_load_makes_pin_backup_before_replace(fake_run, tmp_path, capsys):
    """load: pin-бэкап (mcp.cli backup) идёт ПЕРЕД load_map --replace.

    Защита от перезаписи структурного слоя без контрактной точки
    сохранения — то, что обещает CODEGRAPH.md.
    """
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    # merged-артефакт для отчёта
    merged = os.path.join(str(tmp_path), "codegraph.json")
    with open(merged, "w", encoding="utf-8") as f:
        json.dump({"configs": ["linux", "win32"], "counts": {"functions": 7},
                   "uncovered": [], "symbols": {}, "edges": [], "regions": []}, f)
    sa.main(_argv(skip_load=False))
    backup_i = _step_indices(fake_run, "mcp.cli", "backup")
    load_i = _step_indices(fake_run, "load_map.py")
    assert backup_i, "ожидался pin-бэкап перед load"
    assert load_i, "ожидался load_map"
    assert backup_i[0] < load_i[0], "pin-бэкап должен идти раньше load_map --replace"


def test_load_skips_backup_with_skip_backup(fake_run, tmp_path):
    """--skip-backup отключает pin-бэкап, load_map остаётся."""
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    merged = os.path.join(str(tmp_path), "codegraph.json")
    with open(merged, "w", encoding="utf-8") as f:
        json.dump({"configs": ["linux", "win32"], "counts": {"functions": 7},
                   "uncovered": [], "symbols": {}, "edges": [], "regions": []}, f)
    sa.main(_argv(skip_load=False, skip_backup=True))
    assert not _step_indices(fake_run, "mcp.cli", "backup"), \
        "--skip-backup не должен вызывать pin-бэкап"
    assert _step_indices(fake_run, "load_map.py"), "load_map должен запуститься"


def test_artifacts_from_ci_without_macos_config_fails(fake_run, capsys):
    """--artifacts-from-ci без macos в --configs — отказ до любой работы
    (в --dry-run тот же отказ): флаг без конфига macos принимался, но
    молча не использовался, и merged-карта выходила без macOS-тел."""
    with pytest.raises(SystemExit) as exc:
        sa.main(_argv(configs="linux,win32", artifacts_from_ci=123))
    assert exc.value.code == 1
    assert fake_run == [], "отказ должен случиться до любого шага"
    assert "linux,win32,macos" in capsys.readouterr().err
    with pytest.raises(SystemExit) as dry_exc:
        sa.main(_argv(configs="linux,win32", artifacts_from_ci=123,
                      dry_run=True))
    assert dry_exc.value.code == 1
    assert fake_run == [], "в dry-run тот же отказ без выполнения шагов"


def test_artifacts_from_ci_downloads_despite_existing_local(fake_run, tmp_path):
    """--artifacts-from-ci задан — артефакт macOS скачивается из запрошенного
    прогона даже при существующем локальном: запрошенный прогон — источник
    истины. (Настоящий gh существующий файл не перезаписывает — скачивание
    тогда отказывает громко; молча остался бы устаревший локальный файл,
    что и делало прежнее условие os.path.exists.)"""
    with open(os.path.join(str(tmp_path), "codegraph-macos.json"), "w",
              encoding="utf-8") as fh:
        json.dump({"configs": ["macos"]}, fh)
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    sa.main(_argv(configs="linux,macos", artifacts_from_ci=123))
    downloads = _step_indices(fake_run, "gh", "run", "download", "123")
    assert downloads, "запрошенный прогон скачивается при существующем локальном"


def test_module_library_built_before_scan_regardless_of_backup(fake_run,
                                                               tmp_path,
                                                               monkeypatch):
    """Сборка библиотеки — перед сканом, независимо от --skip-backup:
    раньше она была вложена в ветку бэкапа, и конвейер с --skip-backup
    на свежем checkout отсканировал всё и падал на load с
    "cannot load library"."""
    monkeypatch.setattr(sa, "MODULE_DIR", str(tmp_path / "module"))
    monkeypatch.delenv("MDBX_SO_PATH", raising=False)
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    merged = os.path.join(str(tmp_path), "codegraph.json")
    with open(merged, "w", encoding="utf-8") as f:
        json.dump({"configs": ["linux", "win32"], "counts": {"functions": 7},
                   "uncovered": [], "symbols": {}, "edges": [], "regions": []}, f)
    sa.main(_argv(skip_load=False, skip_backup=True))
    builds = _step_indices(fake_run, "build_libmdbx.py")
    # fake_run хранит списки: позиция после "--config" — имя конфига
    scans = [i for i, c in enumerate(fake_run)
             if "--config" in c and c[c.index("--config") + 1] == "linux"]
    assert builds and scans, "ожидались вызовы build_libmdbx.py и scan linux"
    assert builds[0] < scans[0], "сборка библиотеки выполняется перед сканом"
    assert not _step_indices(fake_run, "mcp.cli", "backup"), \
        "--skip-backup не вызывает pin-бэкап"


def test_module_library_built_once_before_backup(fake_run, tmp_path,
                                                 monkeypatch):
    """С бэкапом библиотека собирается РОВНО один раз и до бэкапа:
    вынос не должен удвоить сборку, а шаг бэкапа больше ничего не строит."""
    monkeypatch.setattr(sa, "MODULE_DIR", str(tmp_path / "module"))
    monkeypatch.delenv("MDBX_SO_PATH", raising=False)
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    merged = os.path.join(str(tmp_path), "codegraph.json")
    with open(merged, "w", encoding="utf-8") as f:
        json.dump({"configs": ["linux", "win32"], "counts": {"functions": 7},
                   "uncovered": [], "symbols": {}, "edges": [], "regions": []}, f)
    sa.main(_argv(skip_load=False))
    builds = _step_indices(fake_run, "build_libmdbx.py")
    backups = _step_indices(fake_run, "mcp.cli", "backup")
    assert len(builds) == 1, "сборка библиотеки — один раз, не в ветке бэкапа"
    assert backups and builds[0] < backups[0], "сборка выполняется до шага бэкапа"


def test_module_library_build_skipped_with_mdbx_so_path(fake_run, tmp_path,
                                                        monkeypatch):
    """Заданный MDBX_SO_PATH отменяет сборку библиотеки."""
    monkeypatch.setattr(sa, "MODULE_DIR", str(tmp_path / "module"))
    monkeypatch.setenv("MDBX_SO_PATH", "/tmp/scan-all-fake-libmdbx.so")
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    merged = os.path.join(str(tmp_path), "codegraph.json")
    with open(merged, "w", encoding="utf-8") as f:
        json.dump({"configs": ["linux", "win32"], "counts": {"functions": 7},
                   "uncovered": [], "symbols": {}, "edges": [], "regions": []}, f)
    sa.main(_argv(skip_load=False, skip_backup=True))
    assert not any("build_libmdbx.py" in str(c) for c in fake_run), \
        "MDBX_SO_PATH вызывающего запрещает сборку"


def test_existing_module_library_cancels_build(fake_run, tmp_path, monkeypatch):
    """Существующая библиотека модуля (имя — из единого источника
    mcp.libmdbx, платформенные .so/.dylib/.dll) отменяет сборку; тест
    краснеет, если пробу по таблице имён удалить из scan_all."""
    lib_dir = os.path.join(str(tmp_path), "module", "mcp", "_lib")
    os.makedirs(lib_dir)
    with open(os.path.join(lib_dir, _PACKAGE_LIB_NAMES[0]), "w",
              encoding="utf-8") as fh:
        fh.write("")
    monkeypatch.setattr(sa, "MODULE_DIR", os.path.join(str(tmp_path), "module"))
    monkeypatch.delenv("MDBX_SO_PATH", raising=False)
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    sa.main(_argv(skip_load=False, skip_backup=True))
    assert not any("build_libmdbx.py" in str(c) for c in fake_run), \
        "существующая библиотека отменяет сборку"


def test_skip_load_cancels_module_library_build(fake_run, tmp_path, monkeypatch):
    """--skip-load отменяет сборку библиотеки (без load библиотека не нужна);
    тест краснеет, если условие not args.skip_load удалить из scan_all."""
    monkeypatch.setattr(sa, "MODULE_DIR", os.path.join(str(tmp_path), "module"))
    monkeypatch.delenv("MDBX_SO_PATH", raising=False)
    _write_artifact(tmp_path, "codegraph-linux.json", 3)
    _write_artifact(tmp_path, "codegraph-win32.json", 3)
    sa.main(_argv(skip_load=True))
    assert not any("build_libmdbx.py" in str(c) for c in fake_run), \
        "--skip-load отменяет сборку библиотеки"


def test_module_lib_step_imports_own_package_without_pythonpath(tmp_path):
    """scan_all делает свой пакет импортируемым сам (sys.path.insert —
    паттерн load_map.py): конвейер догоняющего скана запускает его скриптом
    с пустым PYTHONPATH и cwd вне каталога модуля — без вставки шаг
    module-lib падал ModuleNotFoundError ещё до сканов (репетиция прогона)."""
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"),
           "HOME": os.environ.get("HOME", str(tmp_path))}
    r = subprocess.run(
        [sys.executable, os.path.join(os.path.dirname(sa.__file__),
                                      "scan_all.py"),
         "--dry-run", "--skip-build", "--configs", "linux,win32",
         "--db", str(tmp_path / "x.mdbx")],
        cwd=str(tmp_path), env=env, capture_output=True, text=True,
        timeout=120)
    assert "ModuleNotFoundError" not in r.stderr, r.stderr
    assert r.returncode == 0, (r.stdout + r.stderr)


