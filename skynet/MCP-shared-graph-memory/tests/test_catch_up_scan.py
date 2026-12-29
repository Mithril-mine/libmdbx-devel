"""Тесты догоняющего скана (tools/catch_up_scan.py) и его фонового запуска.

Реальных git, gh и конвейера нет: вызовы внедряются подменой швов модуля
(_git/_gh/_pipeline), сеть не трогается. БД — настоящая (tmp_path), как у
соседних тестов Store; инструменты путей conftest.py добавляет заранее.
"""

import contextlib
import json
import os
import re
import subprocess
import sys
import time

import pytest

import catch_up_scan as cus  # noqa: E402  (путь tools/ добавляет conftest.py)

from mcp import Store  # noqa: E402
from mcp import mcp_server as ms  # noqa: E402
from mcp.libmdbx import LibmdbxError, RC_BUSY, RC_WANNA_RECOVERY  # noqa: E402
from mcp.store import ENV_LAYER  # noqa: E402
from mcp.store import SCHEMA_VERSION as LIVE_SCHEMA  # noqa: E402

TARGET = "b" * 40
STALE = "0" * 40
OTHER_HEAD = "c" * 40  # голова, с которой master ушёл (вернулся) назад
RUN_ID = 42


class _FakeGit:
    """Сценарий git-вызовов: ревизия, merge-base, worktree add/remove."""

    def __init__(self):
        self.ancestors = set()       # headSha, для которых merge-base даёт 0
        self.worktree_added = False
        self.worktree_removed = False
        self.calls = []

    def __call__(self, args, repo):
        self.calls.append(list(args))
        if args[:2] == ["rev-parse", "--verify"]:
            return subprocess.CompletedProcess(args, 0, TARGET + "\n", "")
        if args[:2] == ["merge-base", "--is-ancestor"]:
            rc = 0 if args[2] in self.ancestors else 1
            return subprocess.CompletedProcess(args, rc, "", "")
        if args[:1] == ["worktree"] and args[1] == "add":
            self.worktree_added = True
        if args[:1] == ["worktree"] and args[1] == "remove":
            self.worktree_removed = True
        return subprocess.CompletedProcess(args, 0, "", "")


def _fake_gh(runs):
    calls = []

    def _gh(args, repo):
        calls.append(list(args))
        return subprocess.CompletedProcess(args, 0, json.dumps(runs), "")

    _gh.calls = calls
    return _gh


class _FakePipeline:
    def __init__(self, rc=0):
        self.rc = rc
        self.calls = []

    def __call__(self, cmd, cwd, out_fh, env=None):
        self.calls.append({"cmd": list(cmd), "cwd": cwd,
                           "env": dict(env or {})})
        if out_fh is not None:  # None: журнал недоступен, stdout наследуется
            out_fh.write("fake pipeline output\n")
        return self.rc


class _LinesPipeline:
    """Конвейер, пишущий заданные строки в переданный ему дескриптор журнала
    (туда же, куда реальный конвейер пишет свой вывод) и возвращающий код."""

    def __init__(self, rc, lines):
        self.rc = rc
        self.lines = lines

    def __call__(self, cmd, cwd, out_fh, env=None):
        if out_fh is not None:  # None: журнал недоступен, stdout наследуется
            for ln in self.lines:
                out_fh.write(ln + "\n")
            out_fh.flush()
        return self.rc


def _seed(db, **fields):
    with Store(db) as st:
        st.cg_map_meta_set(**fields)


def _meta(db):
    with Store(db, readonly=True) as st:
        return st.cg_map_meta()


def _make_worktree_store(repo, schema=LIVE_SCHEMA):
    """store.py внутри «worktree»: его читает предохранитель схемы; заодно
    создаёт каталог модуля worktree — cwd конвейера."""
    p = os.path.join(str(repo), cus.WORKTREE_REL, "skynet",
                     "MCP-shared-graph-memory", "mcp", "store.py")
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as fh:
        fh.write('SCHEMA_VERSION = "%s"\n' % schema)


def _wire(monkeypatch, runs=None, pipeline_rc=0):
    """Подменяет швы модуля: git/gh/конвейер. Возвращает (git, pipeline)."""
    git = _FakeGit()
    monkeypatch.setattr(cus, "_git", git)
    monkeypatch.setattr(cus, "_gh", _fake_gh(runs if runs is not None else [
        {"databaseId": RUN_ID, "headSha": TARGET,
         "createdAt": "2026-12-16T00:00:00Z"}]))
    pipe = _FakePipeline(rc=pipeline_rc)
    monkeypatch.setattr(cus, "_pipeline", pipe)
    return git, pipe


def _journal(tmp_path):
    path = os.path.join(str(tmp_path), cus.LOG_NAME)
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def _recording_store(writes, busy_rw=0):
    """Обёртка Store вместо копий в отдельных тестах: каждое rw-открытие
    попадает в `writes`; первые `busy_rw` из них отказаны RC_BUSY (роевой
    писатель держит BUSY), `busy_rw=None` — отказаны все; readonly-открытия
    проходят как есть."""
    state = {"n": 0}

    class _Recording:
        def __init__(self, *a, **kw):
            if not kw.get("readonly"):
                writes.append(dict(kw))
                if busy_rw is None or state["n"] < busy_rw:
                    state["n"] += 1
                    raise LibmdbxError(RC_BUSY, "роевой писатель держит BUSY")
            self._real = Store(*a, **kw)

        def __enter__(self):
            return self._real.__enter__()

        def __exit__(self, *exc):
            return self._real.__exit__(*exc)

    return _Recording


def test_target_equals_recorded_skips_pipeline(monkeypatch, tmp_path, capsys):
    """Актуальная карта — выход с нулём: конвейер не запускается, ничего
    не пишется. Остаточная запись сбоя здесь достижимая: карта догнана
    на этой голове, затем master ушёл на другую, прогон на ней отказал
    (цель сбоя — та голова), а master вернулся к записанной ревизии.
    Запись снимает только успешный скан: при совпадении ревизий карта
    не обязательно цела."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=TARGET,
          error="конвейер завершился с кодом 3", error_target=OTHER_HEAD,
          error_at="2026-12-16T00:00:00Z")
    git, pipe = _wire(monkeypatch)
    assert cus.main(["--db", db]) == 0
    assert pipe.calls == [], "карта актуальна — конвейер не запускается"
    assert git.calls == [["rev-parse", "--verify",
                          "refs/heads/master^{commit}"]], \
        "актуальности достаточно: только rev-parse, без worktree"
    meta = _meta(db)
    assert meta["error"] == "конвейер завершился с кодом 3" \
        and meta["error_target"] == OTHER_HEAD \
        and meta["error_at"] == "2026-12-16T00:00:00Z", \
        "выход с нулём запись сбоя не трогает — снимает только успешный скан"
    with Store(db, readonly=True) as st:
        g = st.cg_generations()
    assert g["error"] == meta["error"] and g["error_target"] == OTHER_HEAD, \
        "оставленная запись по-прежнему видна cg_generations"
    # бытовое решение в журнал не идёт: журнал растёт бы на каждом старте
    assert not os.path.exists(os.path.join(str(tmp_path), cus.LOG_NAME))
    assert "скан не нужен" in capsys.readouterr().out


def test_no_repo_recorded_exits_zero_without_run(monkeypatch, tmp_path, capsys):
    db = str(tmp_path / "db.mdbx")
    Store(db).close()  # БД есть, ключей meta карты нет
    git, pipe = _wire(monkeypatch, runs=[])
    assert cus.main(["--db", db]) == 0
    assert git.calls == [] and pipe.calls == []
    assert not os.path.exists(os.path.join(str(tmp_path), cus.LOG_NAME))
    assert "репозиторий не задан" in capsys.readouterr().out


def test_busy_lock_automatic_run_exits_zero(monkeypatch, tmp_path, capsys):
    """Занятый замок: два дескриптора в одном процессе — второй _try_lock
    сообщает «занято» на любой ОС (skipif не нужен; msvcrt-замок другого
    дескриптора того же процесса конфликтует так же, как flock). Авто-
    запуск (без --repo и без --backup) — «уже идёт», код 0, с держателем."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)
    git, pipe = _wire(monkeypatch, runs=[])
    with cus._try_lock(db + cus.LOCK_SUFFIX) as outer:
        assert outer, "первый дескриптор держит замок"
        # макет раскладки: байт 0 — сам замок (на Windows другому
        # дескриптору не читается), держатель — со смещения 1
        with open(db + cus.LOCK_SUFFIX, "rb") as peek:
            peek.seek(1)
            assert peek.read().startswith(b"pid="), "держатель за байтом замка"
        assert cus.main(["--db", db]) == 0, "занято — «уже идёт», код 0"
        assert pipe.calls == [] and git.calls == []
        # «уже идёт» — бытовое решение: в журнале его нет
        assert not os.path.exists(os.path.join(str(tmp_path), cus.LOG_NAME))
        out = capsys.readouterr().out
        assert "уже идёт" in out and "pid=" in out, "держатель назван"


def test_busy_lock_manual_run_fails_naming_holder(monkeypatch, tmp_path, capsys):
    """Занятая блокировка ручного запуска (--repo/--backup) — ненулевой код
    и сообщение с держателем: молча отброшенное намерение не повторится
    никогда — автозапуск --backup не передаёт."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)
    git, pipe = _wire(monkeypatch, runs=[])
    with cus._try_lock(db + cus.LOCK_SUFFIX) as outer:
        assert outer
        assert cus.main(["--db", db, "--backup"]) != 0
        assert pipe.calls == [] and git.calls == []
        assert "pid=" in capsys.readouterr().out, "держатель назван"


def test_busy_lock_refusal_writes_no_error_record(monkeypatch, tmp_path):
    """Занятый замок — отказ ручного запуска не сбой скана: скан не
    начинался, повтор на следующем старте. Ненулевой код без записи сбоя
    в meta."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)
    git, pipe = _wire(monkeypatch, runs=[])
    with cus._try_lock(db + cus.LOCK_SUFFIX) as outer:
        assert outer
        assert cus.main(["--db", db, "--backup"]) != 0
        assert pipe.calls == [] and git.calls == []
    meta = _meta(db)
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", "занятый замок — не сбой скана"


def test_lock_error_records_unknown_target(monkeypatch, tmp_path):
    """Отказ самой блокировки (не «занято») — единственный до-сканный отказ,
    оставляющий запись: в автозапуске это единственный сигнал, что скан не
    идёт. Цель ещё не определялась — error_target пуст."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)
    git, pipe = _wire(monkeypatch, runs=[])
    os.makedirs(db + cus.LOCK_SUFFIX)  # замок-каталог: open() даёт OSError
    assert cus.main(["--db", db]) != 0
    assert pipe.calls == [] and git.calls == []
    meta = _meta(db)
    assert "не доступен" in meta["error"], "отказ блокировки записан"
    assert meta["error_target"] == "", "цель ещё неизвестна"


def test_lock_release_failure_after_success_writes_no_record(monkeypatch,
                                                             tmp_path):
    """Ошибка ОСВОБОЖДЕНИЯ замка после завершённого прогона — не сбой
    скана: прогон успел завершиться (и очистить ключи), второй хвост в
    журнале есть, а записи сбоя за ним нет."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)

    @contextlib.contextmanager
    def leaky_lock(path):
        yield True
        raise OSError("unlock failed")

    monkeypatch.setattr(cus, "_try_lock", leaky_lock)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert _journal(tmp_path).count("=== catch-up exit") == 2, \
        "второй хвост в журнале есть, как и обещает docstring"
    meta = _meta(db)
    assert meta["revision"] == TARGET, "скан успел завершиться успешно"
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", \
        "запись сбоя после успешного прогона не появляется"


def test_map_repo_recorded_before_lock(monkeypatch, tmp_path):
    """map_repo — конфигурация: пишется до захвата блокировки, занятость
    запуска запись не отменяет — намерение ручного запуска с новым --repo
    не пропадает молча."""
    repo = str(tmp_path / "repo")
    other = str(tmp_path / "other")
    os.makedirs(repo)
    os.makedirs(other)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)
    _, pipe = _wire(monkeypatch, runs=[])
    with cus._try_lock(db + cus.LOCK_SUFFIX) as outer:
        assert outer
        assert cus.main(["--db", db, "--repo", other]) != 0, \
            "ручной запуск при занятом замке — ненулевой код"
        assert pipe.calls == []
    assert _meta(db)["repo"] == other


def test_bad_repo_refused_before_map_repo_write(monkeypatch, tmp_path, capsys):
    """--repo, не являющийся репозиторием git, отвергается rev-parse
    --git-dir ДО записи: опечатка не попадает в map_repo — иначе все
    автозапуски отказывали бы с «ошибка git», пока путь не перезаписан;
    ничего не записано."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db)  # map_repo не записан
    git, pipe = _wire(monkeypatch, runs=[])

    def no_git_dir(args, r):
        assert args == ["rev-parse", "--git-dir"]
        return subprocess.CompletedProcess(args, 128, "",
                                           "fatal: not a git repository")

    monkeypatch.setattr(cus, "_git", no_git_dir)
    missing = str(tmp_path / "no-such-repo")
    assert cus.main(["--db", db, "--repo", missing]) != 0
    assert _meta(db)["repo"] == "", "в map_repo ничего не записано"
    assert git.calls == [] and pipe.calls == [], \
        "отказ до любой другой работы"
    assert "не репозиторий git" in capsys.readouterr().out
    meta = _meta(db)
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", \
        "отказ ручного запуска до скана записи сбоя не оставляет"


def test_pipeline_pinned_to_base_layer_over_active_feature_layer(
        monkeypatch, tmp_path):
    """Конвейер закреплён за базовым слоем: при активном слое ветки скан
    идёт — в окружении конвейера закреплённое базовое имя (переменная
    окружения в иерархии _effective_layer выше branch_current), слой
    ветки с его маркером не тронут, ревизия записана."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    layer = "0.15.catchup-feat.1"
    with Store(db) as st:
        st.branch_register("0.15", "catchup-feat", n_commits=1)
        st.branch_activate(layer)
        st.cg_put_symbol("fn:catchup-marker",
                         {"kind": "function", "name": "catchup-marker",
                          "file": "src/x.c", "module": "x"}, layer=layer)
    monkeypatch.setenv(ENV_LAYER, layer)  # слой родителя, не конвейера
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert len(pipe.calls) == 1, "скан идёт при активном слое ветки"
    env = pipe.calls[-1]["env"]
    assert env[ENV_LAYER] == cus.PIPELINE_BASE_LAYER, \
        "конвейер закреплён за базовым слоем"
    with Store(db, readonly=True) as st:
        marker = st.cg_symbol("fn:catchup-marker", layer=layer)
        assert marker.get("name") == "catchup-marker", "слой ветки не тронут"
        assert st.cg_map_meta()["revision"] == TARGET, "ревизия записана"


def test_feature_layer_activated_during_pipeline_is_untouched(
        monkeypatch, tmp_path):
    """Слой ветки, активированный ВО ВРЕМЯ скана, не тронут: закреплённое
    имя в окружении конвейера выше branch_current — активация чужая и
    после скана остаётся активной, ревизия пишется в базовый meta."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    layer = "0.15.midrun.2"

    def activate_mid_run(cmd, cwd, out_fh, env=None):
        with Store(db) as st:
            st.branch_register("0.15", "midrun", n_commits=2)
            st.branch_activate(layer)
            st.cg_put_symbol("fn:midrun-marker",
                             {"kind": "function", "name": "midrun-marker",
                              "file": "src/y.c", "module": "y"}, layer=layer)
        return 0

    _, _ = _wire(monkeypatch)
    monkeypatch.setattr(cus, "_pipeline", activate_mid_run)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    with Store(db, readonly=True) as st:
        marker = st.cg_symbol("fn:midrun-marker", layer=layer)
        assert marker.get("name") == "midrun-marker", "слой ветки не тронут"
        assert st.branch_current()["layer"] == layer, \
            "чужая активация пережила скан"
        assert st.cg_map_meta()["revision"] == TARGET, "ревизия записана"


def test_store_env_base_name_resolves_to_base_layer(monkeypatch, store_path):
    """Закреплённое имя — базовое по правилам Store: при активном слое
    ветки Store, открытый с переменной окружения PIPELINE_BASE_LAYER,
    разрешает _effective_layer в это имя, а layer_prefix даёт пустой
    префикс (базовый слой)."""
    with Store(store_path) as st:
        st.branch_register("0.15", "other-feat", n_commits=3)
        st.branch_activate("0.15.other-feat.3")
    monkeypatch.setenv(ENV_LAYER, cus.PIPELINE_BASE_LAYER)
    with Store(store_path) as st:
        assert st._effective_layer() == cus.PIPELINE_BASE_LAYER, \
            "переменная окружения выше branch_current"
        assert Store.layer_prefix(st._effective_layer()) == "", \
            "catch-up.base — базовый слой: пустой префикс"


def test_pipeline_env_carries_base_layer_not_parent_layer(monkeypatch,
                                                          tmp_path):
    """В окружении конвейера нет родительского слоя и есть закреплённое
    базовое имя: конвейер пишет базовый слой, чья бы переменная слоя ни
    стояла в окружении запуска."""
    monkeypatch.setenv(ENV_LAYER, "0.15.some-feature.9")
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    env = pipe.calls[-1]["env"]
    assert env.get(ENV_LAYER) != "0.15.some-feature.9", \
        "родительский слой в окружение конвейера не попадает"
    assert env[ENV_LAYER] == cus.PIPELINE_BASE_LAYER, \
        "конвейер закреплён за базовым слоем"
    assert _meta(db)["revision"] == TARGET, "базовый слой догнан"


def test_inherited_mdbx_so_path_dropped_from_pipeline_env(monkeypatch, tmp_path):
    """Унаследованная MDBX_SO_PATH удаляется из окружения конвейера:
    экспортированная в профиле переменная иначе пропускает шаг module-lib
    (он смотрит её в своём окружении), и load подмешивает чужую библиотеку
    к биндингу целевого дерева."""
    monkeypatch.setenv("MDBX_SO_PATH", "/nonexistent/libmdbx.so")
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert "MDBX_SO_PATH" not in pipe.calls[-1]["env"], \
        "конвейер не наследует MDBX_SO_PATH"
    assert _meta(db)["revision"] == TARGET, "скан завершён как обычно"


def test_leftover_forgotten_by_git_gives_way(tmp_path):
    """Остаток прерванного запуска: git уже снял worktree с учёта, а ещё
    живой cmake успел создать в нём файлы. Настоящий git, без подмены."""
    repo = str(tmp_path / "repo")

    def git(*args):
        return subprocess.run(
            ["git", "-C", repo, "-c", "user.name=t", "-c", "user.email=t@t",
             *args], check=True, capture_output=True, text=True).stdout.strip()

    subprocess.run(["git", "init", "-q", repo], check=True)
    git("commit", "-q", "--allow-empty", "-m", "head")
    head = git("rev-parse", "HEAD")
    wt = os.path.join(repo, cus.WORKTREE_REL)
    leftover = os.path.join(wt, "_build-scan", "CMakeFiles")
    os.makedirs(leftover)
    assert cus._ensure_worktree(repo, head, wt) == ""
    assert not os.path.exists(leftover), "остаток убран"
    # и рабочая копия, которую git помнит, по-прежнему уступает место
    os.makedirs(leftover)
    assert cus._ensure_worktree(repo, head, wt) == ""
    assert not os.path.exists(leftover)


def test_schema_mismatch_refuses_without_pipeline(monkeypatch, tmp_path):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, revision=STALE)  # записанная ревизия отстаёт от цели
    git, pipe = _wire(monkeypatch)
    _make_worktree_store(repo, schema="99")
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert pipe.calls == [], "расхождение схемы останавливает конвейер"
    assert git.worktree_removed, "worktree убирается при любом исходе"
    meta = _meta(db)
    assert meta["error_target"] == TARGET, "цель известна — в записи сбоя"
    assert meta["error"].startswith("модуль нужно переустановить"), \
        "причина в записи — сам отказ схемы: конвейер не запускался"


def test_unreadable_worktree_store_refuses_without_pipeline(monkeypatch,
                                                            tmp_path):
    """store.py worktree отсутствует/не читается — явная ветка отказа до
    конвейера, а не общий «сбой прогона»."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, revision=STALE)
    git, pipe = _wire(monkeypatch)
    # каталог модуля worktree есть, store.py нет — чтение невозможно
    os.makedirs(os.path.join(repo, cus.WORKTREE_REL, "skynet",
                             "MCP-shared-graph-memory"))
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert pipe.calls == []
    assert "SCHEMA_VERSION" in _journal(tmp_path)
    assert git.worktree_removed


def test_pick_run_prefers_exact_head_sha(monkeypatch):
    monkeypatch.setattr(cus, "_git", _FakeGit())
    runs = [
        {"databaseId": 2, "headSha": "a" * 40,
         "createdAt": "2026-12-15T00:00:00Z"},
        {"databaseId": 1, "headSha": TARGET,
         "createdAt": "2026-12-01T00:00:00Z"},
    ]
    assert cus._pick_run(runs, TARGET, "repo")["databaseId"] == 1


def test_pick_run_falls_back_to_newest_ancestor(monkeypatch):
    g = _FakeGit()
    g.ancestors = {"a" * 40, "b" * 40}  # оба предки цели, b новее
    monkeypatch.setattr(cus, "_git", g)
    runs = [
        {"databaseId": 3, "headSha": "c" * 40,
         "createdAt": "2026-12-16T00:00:00Z"},  # не предок
        {"databaseId": 2, "headSha": "b" * 40,
         "createdAt": "2026-12-10T00:00:00Z"},
        {"databaseId": 1, "headSha": "a" * 40,
         "createdAt": "2026-12-01T00:00:00Z"},
    ]
    assert cus._pick_run(runs, TARGET, "repo")["databaseId"] == 2


def test_pick_run_none_without_exact_or_ancestor(monkeypatch):
    monkeypatch.setattr(cus, "_git", _FakeGit())
    runs = [{"databaseId": 3, "headSha": "c" * 40,
             "createdAt": "2026-12-16T00:00:00Z"}]
    assert cus._pick_run(runs, TARGET, "repo") is None


def test_gh_run_list_wrong_shape_fails_loudly(monkeypatch, tmp_path, capsys):
    """Форма JSON gh run list проверяется: запись без databaseId/headSha —
    внятная ошибка, а не KeyError в общем блоке «сбоя»."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, revision=STALE)
    git, pipe = _wire(monkeypatch)
    monkeypatch.setattr(cus, "_gh", _fake_gh([{"headSha": TARGET}]))  # без id
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert pipe.calls == [] and git.worktree_added is False
    assert "databaseId" in capsys.readouterr().out
    meta = _meta(db)
    assert "databaseId" in meta["error"] and meta["error_target"] == TARGET, \
        "причина gh и цель ревизии — в записи сбоя"


def test_pipeline_failure_keeps_revision_unrecorded_and_removes_worktree(
        monkeypatch, tmp_path):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, _ = _wire(monkeypatch, pipeline_rc=3)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 3, \
        "код конвейера возвращается наружу"
    meta = _meta(db)
    assert meta["revision"] == "", "неудачный прогон ревизию не записывает"
    assert meta["repo"] == repo, "map_repo — конфигурация, пишется и при сбое"
    assert git.worktree_added and git.worktree_removed
    assert "exit 3" in _journal(tmp_path)
    assert "переустановите модуль" in _journal(tmp_path), \
        "подсказка: конвейер — scan_all.py целевой ревизии, при master " \
        "новее установленного модуля модуль переустанавливают"


@pytest.mark.parametrize(
    "pipe_rc,exit_code,cause,advice",
    [(3, 3, "конвейер завершился с кодом 3", True),
     (124, 124, "остановлен по лимиту", False),
     (-9, 1, "конвейер завершён сигналом 9", False),
     (247, 1, "шаг конвейера завершился кодом 247 (сигнал 9)", False)],
)
def test_pipeline_failure_cause_is_named(monkeypatch, tmp_path,
                                         pipe_rc, exit_code, cause, advice):
    """Причина сбоя конвейера называет, что случилось: собственный код —
    с советом о переустановке модуля; останов по лимиту и сигнал — без
    него, с общим хвостом «повтор на следующем старте». Шаг, убитый
    сигналом, назван обоими числами — кодом выхода и сигналом: собственный
    код шага из этого диапазона от сигнала неотличим. Цель и время
    сбоя — в записи, cg_map_meta показывает то же, ревизия не записана."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch, pipeline_rc=pipe_rc)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == exit_code
    with Store(db, readonly=True) as st:
        g = st.cg_generations()
        meta = st.cg_map_meta()
    assert cause in g["error"], "причина — последнее сообщение этого прогона"
    assert "ревизия не записана" in g["error"], "конвейер ревизию не записал"
    if advice:
        assert "переустановите модуль" in g["error"], \
            "совет о переустановке — собственным кодам конвейера"
    else:
        assert "повтор на следующем старте" in g["error"], "общий хвост"
        assert "переустановите" not in g["error"], \
            "совет о переустановке модуля не по адресу"
    assert g["error_target"] == TARGET, \
        "цель — ревизия, на которую скан не успел догнать"
    assert re.match(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$", g["error_at"]), \
        "время сбоя — UTC в ISO 8601"
    assert meta["error"] == g["error"] \
        and meta["error_target"] == TARGET and meta["error_at"] == g["error_at"]
    assert meta["revision"] == "", "неудачный прогон ревизию не записывает"


def test_pipeline_failure_cause_carries_journal_tail(monkeypatch, tmp_path):
    """При упавшем конвейере причина несёт последние строки его вывода:
    настоящий текст ошибки (трейсбек упавшего шага) пишет сам конвейер
    в дескриптор журнала, агенту нужен его хвост, а не только обёрточная
    фраза инструмента. Причина начинается с обёрточной фразы и содержит
    конец вывода; начало вывода за пределами хвоста не попадает, предел
    причины не превышен."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    monkeypatch.setattr(cus, "_pipeline", _LinesPipeline(
        1, ["step line %04d" % n for n in range(1, 41)]))
    assert cus.main(["--db", db, "--repo", repo]) == 1
    meta = _meta(db)
    assert meta["error"].startswith("конвейер завершился с кодом 1"), \
        "причина начинается с обёрточной фразы инструмента"
    assert "последние строки вывода конвейера" in meta["error"], \
        "хвост вывода конвейера присутствует в причине"
    assert "step line 0040" in meta["error"], \
        "последняя строка вывода — в причине"
    assert "step line 0001" not in meta["error"], \
        "начало вывода (за пределами хвоста) в причину не попадает"
    assert len(meta["error"]) <= cus.ERROR_CAUSE_LIMIT, "предел причины"
    assert "конвейер запущен" not in meta["error"]
    assert "=== catch-up" not in meta["error"]


def test_pipeline_tail_absent_without_journal(monkeypatch, tmp_path):
    """Недоступный журнал (деградировал до запуска конвейера) — хвоста в
    причине нет: причина — только обёрточная фраза инструмента."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    os.makedirs(os.path.join(str(tmp_path), cus.LOG_NAME))  # журнал-каталог
    monkeypatch.setattr(cus, "_pipeline", _LinesPipeline(1, ["step line 1"]))
    assert cus.main(["--db", db, "--repo", repo]) == 1
    meta = _meta(db)
    assert meta["error"].startswith("конвейер завершился с кодом 1")
    assert "последние строки вывода конвейера" not in meta["error"], \
        "журнала нет — хвост вывода неоткуда взять"


def test_pipeline_tail_clipped_to_cause_limit(monkeypatch, tmp_path):
    """Длинный вывод с длинными строками: причина обрезана ровно до
    ERROR_CAUSE_LIMIT, обёрточная фраза — в начале, самая последняя строка
    вывода конвейера — в конце. Лимит уменьшен: сами константы хвоста
    (12 строк по 120 символов) держат причину в пределах полного лимита,
    превышение достигается длинным выводом только с уменьшенным лимитом."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    monkeypatch.setattr(cus, "ERROR_CAUSE_LIMIT", 800)
    lines = [("шаг конвейера %02d " % n) + "x" * 200 for n in range(1, 31)]
    lines[-1] = "ХВОСТ-ВЫВОДА: последний шаг отказал"
    monkeypatch.setattr(cus, "_pipeline", _LinesPipeline(1, lines))
    assert cus.main(["--db", db, "--repo", repo]) == 1
    meta = _meta(db)
    assert len(meta["error"]) == cus.ERROR_CAUSE_LIMIT, \
        "причина обрезана ровно до предела"
    assert meta["error"].startswith("конвейер завершился с кодом 1"), \
        "обёрточная фраза в начале сохранена"
    assert meta["error"].endswith("последний шаг отказал"), \
        "самая последняя строка вывода в конце сохранена"
    assert meta["error"].count(cus.ERROR_CAUSE_MARK) == 1, "одна пометка"


def test_pipeline_tail_starts_at_mark(tmp_path):
    """Хвост начинается с отметки, взятой перед запуском конвейера:
    строка инструмента до отметки в хвост не попадает."""
    j = cus._Journal(str(tmp_path / "db.mdbx"), dry=False)
    j.start("-", "-", "тест")
    j.line("до отметки")
    mark = j.pipeline_mark()
    j.fh().write("после отметки\n")
    j.fh().flush()
    assert j.pipeline_tail(mark) == "после отметки"


def test_pipeline_tail_keeps_end_of_long_line(monkeypatch, tmp_path):
    """Длинная строка хвоста сохраняет конец — текст ошибки обычно в
    конце строки, а не в её начале."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    monkeypatch.setattr(cus, "_pipeline", _LinesPipeline(
        1, ["x" * 200 + " ERROR-AT-END"]))
    assert cus.main(["--db", db, "--repo", repo]) == 1
    meta = _meta(db)
    assert "ERROR-AT-END" in meta["error"], "конец длинной строки сохранён"
    assert "x" * 121 not in meta["error"], "начало длинной строки отброшено"


def test_success_after_failure_clears_error_keys(monkeypatch, tmp_path):
    """Успех после сбоя: поля error* исчезают из cg_generations, ключи meta
    пусты — вместо устаревшего сбоя агент видит, что карта догнана."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, pipe = _wire(monkeypatch, pipeline_rc=3)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 3
    with Store(db, readonly=True) as st:
        assert st.cg_generations()["error"], "запись сбоя предшествует успеху"
    pipe.rc = 0
    assert cus.main(["--db", db, "--repo", repo]) == 0
    with Store(db, readonly=True) as st:
        g = st.cg_generations()
        meta = st.cg_map_meta()
    assert g["revision"] == TARGET, "успешный прогон догнал карту"
    assert "error" not in g and "error_target" not in g \
        and "error_at" not in g, "успех запись сбоя очищает"
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == ""


def test_pipeline_timeout_kills_process_group(monkeypatch, tmp_path):
    """Лимит конвейера: зависший прогон убивается группой, код 124, строка
    журнала с pid, ребёнок мёртв, lock свободен, worktree нет, ревизия не
    записана."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    git = _FakeGit()
    monkeypatch.setattr(cus, "_git", git)
    monkeypatch.setattr(cus, "_gh", _fake_gh([
        {"databaseId": RUN_ID, "headSha": TARGET,
         "createdAt": "2026-12-16T00:00:00Z"}]))
    monkeypatch.setattr(cus, "PIPELINE_TIMEOUT_SECONDS", 0.2)
    monkeypatch.setattr(cus, "_pipeline_cmd",
                        lambda wt_module, db, run_id, backup:
                        [sys.executable, "-c", "import time; time.sleep(30)"])
    _make_worktree_store(repo)  # создаёт и каталог модуля — cwd конвейера
    assert cus.main(["--db", db, "--repo", repo]) == 124, "лимит — код 124"
    log = _journal(tmp_path)
    m = re.search(r"конвейер не завершился за .+ с — остановлен \(pid (\d+)\)",
                  log)
    assert m, "в журнале строка остановки с pid"
    # портабельно OSError (ProcessLookupError — его частный случай на POSIX;
    # тип исключения за мёртвый pid на других ОС не гарантирован)
    with pytest.raises(OSError):
        os.kill(int(m.group(1)), 0)  # ребёнок убит и дожат (wait за ним)
    assert git.worktree_removed, "worktree убирается при любом исходе"
    assert _meta(db)["revision"] == STALE, "ревизия цели не записана"
    with cus._try_lock(db + cus.LOCK_SUFFIX) as got:
        assert got, "замок свободен после остановки"


def _record_cause(tmp_path, cause):
    """record_failure напрямую: единица и содержимое обрезки причины."""
    db = str(tmp_path / "db.mdbx")
    j = cus._Journal(db, dry=False)
    j.target = TARGET
    j._last = cause
    j.record_failure()
    return _meta(db)["error"]


@pytest.mark.parametrize("cause", [
    "x" * cus.ERROR_CAUSE_LIMIT,
    "ж" * cus.ERROR_CAUSE_LIMIT,
    "x" * (cus.ERROR_CAUSE_LIMIT + 1),
    "ж" * (cus.ERROR_CAUSE_LIMIT + 1),
], ids=["exact", "exact-cyr", "over", "over-cyr"])
def test_error_cause_clip_boundary(tmp_path, cause):
    """Граница обрезки причины: длина ровно ERROR_CAUSE_LIMIT — причина
    без изменений; лимит+1 — ровно лимит символов (кодовых точек: символ
    не рвётся) с одной пометкой; начало и конец причины сохранены."""
    error = _record_cause(tmp_path, cause)
    if len(cause) == cus.ERROR_CAUSE_LIMIT:
        assert error == cause, "ровно лимит — причина не меняется"
        return
    assert len(error) == cus.ERROR_CAUSE_LIMIT, "не длиннее лимита"
    assert error.count(cus.ERROR_CAUSE_MARK) == 1, "пометка одна"
    assert error.startswith(cause[0]) and error.endswith(cause[0]), \
        "начало и конец сохранены, пометка — в середине"
    if cause[0] == "ж":
        assert set(error) - set(cus.ERROR_CAUSE_MARK) == {"ж"}, \
            "не-ASCII символ не разорван"


def test_error_cause_truncated_to_limit(monkeypatch, tmp_path):
    """Причина сбоя в meta ограничена: её читает каждый агент, а строка
    отказа может тянуть за собой весь stderr (GH_DEBUG — дамп целиком).
    Режется середина: начало (имя отказавшего шага) и конец (последняя
    строка, где обычно сама ошибка) сохранены, между ними пометка."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    monkeypatch.setattr(cus, "_git", _FakeGit())

    def gh_with_huge_stderr(args, repo):
        return subprocess.CompletedProcess(
            args, 7, "", "x" * 5000 + "\nХВОСТ-STDERR: no space left")

    monkeypatch.setattr(cus, "_gh", gh_with_huge_stderr)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    with Store(db, readonly=True) as st:
        meta = st.cg_map_meta()
    assert len(meta["error"]) == cus.ERROR_CAUSE_LIMIT, \
        "причина — ровно лимит"
    assert meta["error"].startswith("gh run list не удался"), \
        "начало причины сохранено"
    assert meta["error"].endswith("no space left"), \
        "конец причины (последняя строка stderr) сохранён"
    assert meta["error"].count(cus.ERROR_CAUSE_MARK) == 1, \
        "одна пометка в середине"


def test_interrupt_stops_pipeline_and_removes_worktree(monkeypatch, tmp_path):
    """Прерывание (Ctrl-C) не оставляет конвейер доигрывать: _pipeline
    пробрасывает исключение после остановки группы процессов, worktree
    убирается в finally, замок свободен."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, pipe = _wire(monkeypatch)

    def interrupt(cmd, cwd, out_fh, env=None):
        raise KeyboardInterrupt

    monkeypatch.setattr(cus, "_pipeline", interrupt)
    _make_worktree_store(repo)
    with pytest.raises(KeyboardInterrupt):
        cus.main(["--db", db, "--repo", repo])
    assert pipe.calls == [], "подменённый конвейер поднял прерывание"
    assert git.worktree_removed, "worktree убирается при прерывании"
    with cus._try_lock(db + cus.LOCK_SUFFIX) as got:
        assert got, "замок свободен после прерывания"


def test_interrupt_journals_failed_worktree_removal(monkeypatch, tmp_path):
    """Сбой удаления worktree журналируется в САМОМ finally: при прерывании
    управление после finally уходит наружу — отложенный до-после-finally
    флаг строки бы лишил. Строка о неудалённом worktree в журнале есть,
    замок свободен, исключение проброшено."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, _ = _wire(monkeypatch)

    def interrupt(cmd, cwd, out_fh, env=None):
        raise KeyboardInterrupt

    monkeypatch.setattr(cus, "_pipeline", interrupt)

    def failing_remove(args, r):
        if args[:2] == ["worktree", "remove"]:
            return subprocess.CompletedProcess(args, 128, "",
                                               "fatal: не удаляется")
        return git(args, r)

    monkeypatch.setattr(cus, "_git", failing_remove)
    _make_worktree_store(repo)
    with pytest.raises(KeyboardInterrupt):
        cus.main(["--db", db, "--repo", repo])
    assert "не удалён" in _journal(tmp_path), \
        "строка о неудалённом worktree — в журнале этого прогона"
    with Store(db, readonly=True) as st:
        g = st.cg_generations()
    assert "прерван" in g["error"], \
        "прерванный прогон тоже оставляет запись сбоя: карта осталась " \
        "позади master, а вопрос о поколении должен видеть это без журнала"
    assert g["error_target"] == TARGET, "цель — ревизия, на которую не успели"
    with cus._try_lock(db + cus.LOCK_SUFFIX) as got:
        assert got, "замок свободен после прерывания"


def test_interrupt_inside_finished_run_writes_no_record(monkeypatch, tmp_path):
    """Ctrl-C внутри finish(0) после успешного прогона — ложной записи нет:
    прогон уже завершён (finished), обработчик прерывания не пишет ни
    строки после хвоста, ни записи сбоя."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    real_finish = cus._Journal.finish

    def finish_then_interrupt(self, code, **kw):
        real_finish(self, code, **kw)
        raise KeyboardInterrupt

    monkeypatch.setattr(cus._Journal, "finish", finish_then_interrupt)
    with pytest.raises(KeyboardInterrupt):
        cus.main(["--db", db, "--repo", repo])
    meta = _meta(db)
    assert meta["revision"] == TARGET, "успех успел записать ревизию"
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", "Ctrl-C после успеха записи не оставляет"


def test_interrupt_after_success_writes_no_false_record(monkeypatch, tmp_path):
    """Ctrl-C в работе после успешной записи ревизии (удаление worktree в
    finally идёт секундами реального времени) — записи «прогон прерван»
    нет: прогон считается завершённым сразу после успешной записи ревизии,
    и ложная запись с error_target == revision, которую снял бы только
    следующий успешный скан, за успехом не появляется."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, _ = _wire(monkeypatch)
    _make_worktree_store(repo)

    def interrupt_on_remove(args, r):
        if args[:2] == ["worktree", "remove"]:
            raise KeyboardInterrupt
        return git(args, r)

    monkeypatch.setattr(cus, "_git", interrupt_on_remove)
    with pytest.raises(KeyboardInterrupt):
        cus.main(["--db", db, "--repo", repo])
    assert git.worktree_removed is False, "прерывание застало удаление"
    meta = _meta(db)
    assert meta["revision"] == TARGET, "успех успел записать ревизию"
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", \
        "Ctrl-C после успешной записи ревизии ложной записи не оставляет"


def test_interrupt_during_error_record_keeps_original(monkeypatch, tmp_path):
    """Повторное прерывание во время записи сбоя (окно BUSY-ретраев записи)
    исходное не подменяет: строка и запись гасятся, наружу выходит исходное
    прерывание, замок и worktree свободны."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)  # map_repo записан: pre-lock записи нет
    git, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    first = KeyboardInterrupt("исходное")
    second = KeyboardInterrupt("повтор во время записи")

    def interrupt_pipeline(cmd, cwd, out_fh, env=None):
        raise first

    monkeypatch.setattr(cus, "_pipeline", interrupt_pipeline)

    def interrupt_record(db, **fields):
        raise second

    monkeypatch.setattr(cus, "_write_map_meta", interrupt_record)
    with pytest.raises(KeyboardInterrupt) as ei:
        cus.main(["--db", db, "--repo", repo])
    assert ei.value is first, \
        "наружу выходит исходное прерывание, повторное погашено"
    assert git.worktree_removed, "worktree убирается при прерывании"
    with cus._try_lock(db + cus.LOCK_SUFFIX) as got:
        assert got, "замок свободен после прерывания"


def test_outer_crash_handler_keeps_resolved_target(monkeypatch, tmp_path):
    """Сбой после определения цели, но до конвейера: внешний обработчик
    _decide сохраняет уже найденную цель — и в заголовке, и в записи
    сбоя; заполнитель «-» только если цели ещё не было."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, pipe = _wire(monkeypatch)

    def boom(wt_module, db, run_id, backup):
        raise RuntimeError("команда конвейера не собралась")

    monkeypatch.setattr(cus, "_pipeline_cmd", boom)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    meta = _meta(db)
    assert meta["error_target"] == TARGET, \
        "цель сохранена внешним обработчиком прогона"
    assert "RuntimeError" in meta["error"], "причина — сам сбой"
    assert pipe.calls == [], "до конвейера дело не дошло"


def test_meta_reread_under_lock_failure_is_named(monkeypatch, tmp_path,
                                                 capsys):
    """LibmdbxError повторного чтения meta под замком — RuntimeError, а не
    OSError: внятная строка «ошибка чтения meta» и ненулевой код вместо
    трейсбека."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    real_read = cus._read_meta
    calls = {"n": 0}

    def flaky_read(path):
        calls["n"] += 1
        if calls["n"] == 2:  # второе чтение — уже под замком
            raise LibmdbxError(RC_BUSY, "meta не читается (тест)")
        return real_read(path)

    monkeypatch.setattr(cus, "_read_meta", flaky_read)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    out = capsys.readouterr().out
    assert "meta не читается под замком" in out, \
        "внятная строка вместо трейсбека"
    log = _journal(tmp_path)
    assert "ошибка чтения meta" in log
    assert "meta не читается под замком" in log
    assert pipe.calls == [], "конвейер не запускается"


def test_meta_read_failure_writes_nothing(monkeypatch, tmp_path):
    """meta не читается (база ждёт recovery после краша писателя) —
    хранилище на запись не открывается ни на одном из двух выходов
    «ошибка чтения meta»: сервер запускает инструмент раньше своего
    открытия, и фоновый ребёнок не делает выбор за пользователя —
    открытие на запись в той же загрузке делает steady-sync, откат к
    устойчивой мете бывает лишь при чужой загрузке или испорченной
    недавней мете (отказ сервера MDBX_WANNA_RECOVERY,
    docs/ARCHITECTURE.md)."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)  # map_repo записан: pre-lock записи нет
    writes = []
    monkeypatch.setattr(cus, "Store", _recording_store(writes))
    real_read = cus._read_meta

    def refusing_read(path):
        raise LibmdbxError(RC_WANNA_RECOVERY, "mdbx_env_open")

    monkeypatch.setattr(cus, "_read_meta", refusing_read)
    assert cus.main(["--db", db]) == 1, "путь 1: чтение meta до замка"
    assert writes == [], "хранилище на запись не открывается"

    calls = {"n": 0}

    def flaky_read(path):
        calls["n"] += 1
        if calls["n"] == 2:  # второе чтение — уже под замком
            raise LibmdbxError(RC_WANNA_RECOVERY, "mdbx_env_open")
        return real_read(path)

    monkeypatch.setattr(cus, "_read_meta", flaky_read)
    assert cus.main(["--db", db]) == 1, "путь 2: чтение meta под замком"
    assert writes == [], "и под замком на запись не открывается"
    with Store(db, readonly=True) as st:
        meta = st.cg_map_meta()
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", "ключи error* пусты на обоих путях"


def test_meta_read_oserror_under_lock_is_not_lock_error(monkeypatch, tmp_path,
                                                        capsys):
    """OSError чтения meta под замком — не ветвь ошибки блокировки (замок
    уже захвачен): сообщение об ошибке чтения meta, никакого открытия
    хранилища на запись (выбор восстановления за пользователем) и код 1.
    Ошибка замка после успеха записи ревизии была бы ложью вдвойне."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo)  # map_repo записан: pre-lock записи нет
    _, pipe = _wire(monkeypatch, runs=[])
    writes = []
    monkeypatch.setattr(cus, "Store", _recording_store(writes))
    real_read = cus._read_meta
    calls = {"n": 0}

    def flaky_read(path):
        calls["n"] += 1
        if calls["n"] == 2:  # второе чтение — уже под замком
            raise OSError(5, "input/output error")
        return real_read(path)

    monkeypatch.setattr(cus, "_read_meta", flaky_read)
    assert cus.main(["--db", db]) == 1
    assert writes == [], "хранилище на запись после отказа чтения не открывается"
    assert "meta не читается под замком" in capsys.readouterr().out
    log = _journal(tmp_path)
    assert "ошибка чтения meta" in log, "своя ветвь, а не «ошибка блокировки»"
    assert "ошибка блокировки" not in log, "замок не виноват"
    assert pipe.calls == [], "конвейер не запускается"


def test_success_records_revision_and_generations(monkeypatch, tmp_path):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo, "--backup"]) == 0
    with Store(db, readonly=True) as st:
        g = st.cg_generations()
        meta = st.cg_map_meta()
    assert meta["revision"] == TARGET
    assert re.match(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$",
                    meta["scanned_at"]), "время UTC в ISO 8601"
    assert g["revision"] == TARGET and g["scanned_at"] == meta["scanned_at"]
    assert git.worktree_removed
    log = _journal(tmp_path)
    assert TARGET in log and "exit 0" in log
    # команда конвейера: scan_all из worktree, macos-конфиг обязателен
    # (артефакт CI — единственный источник macOS-тел карты)
    c = pipe.calls[-1]
    wt_module = os.path.join(repo, cus.WORKTREE_REL, "skynet",
                             "MCP-shared-graph-memory")
    assert c["cmd"][0] == sys.executable
    assert c["cmd"][1] == os.path.join(wt_module, "tools", "scan_all.py")
    assert c["cmd"][c["cmd"].index("--db") + 1] == db
    assert c["cmd"][c["cmd"].index("--configs") + 1] == "linux,win32,macos"
    assert c["cmd"][c["cmd"].index("--artifacts-from-ci") + 1] == str(RUN_ID)
    assert "--skip-backup" not in c["cmd"], "--backup убирает --skip-backup"
    assert c["cwd"] == wt_module
    assert "MDBX_SO_PATH" not in c["env"], \
        "библиотеку конвейер собирает сам в worktree (шаг module-lib): " \
        "биндинг и библиотека из одного дерева"


def test_result_write_failure_blames_storage_not_pipeline(monkeypatch, tmp_path):
    """Успешный конвейер при отказе записи ревизии: своя строка в журнале,
    ненулевой код — сообщение не винит прогон; повтор на следующем старте."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, pipe = _wire(monkeypatch)
    _seed(db, repo=repo, revision=STALE)  # repo записан: pre-lock записи нет
    _make_worktree_store(repo)

    def boom(db, **fields):
        raise RuntimeError("busy: store busy-io")

    monkeypatch.setattr(cus, "_write_map_meta", boom)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert len(pipe.calls) == 1, "конвейер отработал один раз"
    assert _meta(db)["revision"] == STALE, "ревизия цели не записана"
    assert git.worktree_removed
    log = _journal(tmp_path)
    assert "записать ревизию не удалось" in log
    assert "сбой прогона" not in log, "конвейер не объявлен сбойным"
    assert "конвейер завершился успешно" in log


def test_error_record_write_failure_leaves_journal_trace(monkeypatch, tmp_path,
                                                         capsys):
    """Отказ самой записи сбоя не бесследен: у автозапуска stderr —
    DEVNULL, поэтому строка-след попадает и в журнал (не через line() —
    она сделала бы отказ причиной записи); код выхода прежний, попытка
    записи одна."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch, pipeline_rc=3)
    _make_worktree_store(repo)
    real_write = cus._write_map_meta
    attempts = {"n": 0}

    def boom(db, **fields):
        if "error" in fields:  # только запись сбоя, не ревизия
            attempts["n"] += 1
            raise RuntimeError("busy: store busy-io")
        return real_write(db, **fields)

    monkeypatch.setattr(cus, "_write_map_meta", boom)
    assert cus.main(["--db", db, "--repo", repo]) == 3, "код выхода прежний"
    assert attempts["n"] == 1, "попытка записи сбоя одна — без ретраев"
    assert "не удалось" in capsys.readouterr().err, "строка в stderr"
    assert "записать сбой скана в meta не удалось" in _journal(tmp_path), \
        "строка-след и в журнале: stderr автозапуска — DEVNULL"


def test_error_record_trace_stderr_only_without_journal(monkeypatch, tmp_path,
                                                        capsys):
    """Недоступный журнал — след отказа записи сбоя остаётся только в
    stderr: деградация журнала не прячет след и не роняет прогон, код
    выхода прежний."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch, pipeline_rc=3)
    _make_worktree_store(repo)
    os.makedirs(os.path.join(str(tmp_path), cus.LOG_NAME))  # журнал-каталог
    real_write = cus._write_map_meta

    def boom(db, **fields):
        if "error" in fields:  # только запись сбоя, не ревизия
            raise RuntimeError("busy: store busy-io")
        return real_write(db, **fields)

    monkeypatch.setattr(cus, "_write_map_meta", boom)
    assert cus.main(["--db", db, "--repo", repo]) == 3, "код выхода прежний"
    err = capsys.readouterr().err
    assert "записать сбой скана в meta не удалось" in err, \
        "след отказа записи — в stderr"


def test_error_record_trace_close_failure_keeps_exit_code(monkeypatch,
                                                          tmp_path, capsys):
    """Отказ close() журнала в ветви следа записи сбоя (close сбрасывает
    буфер и может отказать тем же ENOSPC, что и flush) не меняет исход:
    исключение не выходит из record_failure, наружу возвращается код
    конвейера, строка-след в stderr. Подмена журнала — только внутри
    record_failure: остальной прогон пишет журнал как обычно."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch, pipeline_rc=3)
    _make_worktree_store(repo)
    real_write = cus._write_map_meta
    real_record = cus._Journal.record_failure
    real_open = cus._Journal._open

    class _BoomFH:
        def write(self, _):
            raise OSError(28, "no space left on device")

        def flush(self):
            raise OSError(28, "no space left on device")

        def close(self):
            raise OSError(28, "no space left on device")

    def boom(db, **fields):
        if "error" in fields:  # только запись сбоя, не ревизия
            raise RuntimeError("busy: store busy-io")
        return real_write(db, **fields)

    def record_with_dying_journal(self):
        monkeypatch.setattr(cus._Journal, "_open", lambda j: _BoomFH())
        try:
            real_record(self)
        finally:
            monkeypatch.setattr(cus._Journal, "_open", real_open)

    monkeypatch.setattr(cus, "_write_map_meta", boom)
    monkeypatch.setattr(cus._Journal, "record_failure",
                        record_with_dying_journal)
    assert cus.main(["--db", db, "--repo", repo]) == 3, \
        "код конвейера наружу: отказ следа в журнал исход не меняет"
    assert "записать сбой скана в meta не удалось" in capsys.readouterr().err, \
        "строка-след в stderr"


def test_exception_after_success_writes_no_false_record(monkeypatch, tmp_path):
    """Не-прерывательное исключение после успешной записи ревизии (печать
    строки «карта догнана» упала — stdout может отдать ошибку) не даёт
    ложной записи сбоя: настоящий сбой доходит до record_failure с
    finished == False, а этот прогон уже завершён. Ревизия записана,
    ключи error* пусты."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, _ = _wire(monkeypatch)  # конвейер успешен
    _make_worktree_store(repo)
    real_line = cus._Journal.line

    def line_boom_on_done(self, text):
        if "карта догнана" in text:
            raise RuntimeError("stdout отдал ошибку")
        return real_line(self, text)

    monkeypatch.setattr(cus._Journal, "line", line_boom_on_done)
    assert cus.main(["--db", db, "--repo", repo]) != 0, \
        "прогон с упавшей строкой не успешен, но ложной записи быть не должно"
    meta = _meta(db)
    assert meta["revision"] == TARGET, "успех успел записать ревизию"
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", \
        "завершённому прогону запись сбоя не пишется"


def test_write_map_meta_retries_whole_write_on_busy(monkeypatch, tmp_path):
    """BUSY на записи meta повторяет помощник ЦЕЛИКОМ: открытие rw-Store
    начинает write-txn, которую _begin_write Store ретраит только внутри
    своей операции. Первая попытка отказана роем, вторая пишет ревизию."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    writes = []
    monkeypatch.setattr(cus, "Store", _recording_store(writes, busy_rw=1))
    monkeypatch.setattr(cus, "WRITE_BUSY_PAUSE_SECONDS", 0)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert len(writes) >= 2, "отказанная попытка повторена"
    assert _meta(db)["revision"] == TARGET, "ревизия записана повтором"


def test_write_map_meta_busy_exhaustion_is_its_own_failure(monkeypatch,
                                                           tmp_path):
    """Исчерпание BUSY-ретраев записи meta — ненулевой код и своя строка
    журнала, конвейер не объявлен сбойным; повтор на следующем старте."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    writes = []
    monkeypatch.setattr(cus, "Store", _recording_store(writes, busy_rw=None))
    monkeypatch.setattr(cus, "WRITE_BUSY_RETRIES", 2)
    monkeypatch.setattr(cus, "WRITE_BUSY_PAUSE_SECONDS", 0)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    log = _journal(tmp_path)
    assert "записать ревизию не удалось" in log
    assert "сбой прогона" not in log, "конвейер не объявлен сбойным"


def test_pipeline_default_passes_skip_backup(monkeypatch, tmp_path):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert "--skip-backup" in pipe.calls[-1]["cmd"]


def test_dry_run_writes_nothing_and_prints_command(monkeypatch, tmp_path,
                                                   capsys):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, revision=STALE)  # карта отстаёт — без dry-run был бы скан
    git, pipe = _wire(monkeypatch)
    assert cus.main(["--db", db, "--repo", repo, "--dry-run"]) == 0
    assert pipe.calls == [] and git.worktree_added is False
    assert _meta(db) == {"repo": "", "revision": STALE, "scanned_at": "",
                         "error": "", "error_target": "", "error_at": ""}
    assert not os.path.exists(db + cus.LOCK_SUFFIX), "dry-run не создаёт замок"
    assert not os.path.exists(os.path.join(str(tmp_path), cus.LOG_NAME))
    out = capsys.readouterr().out
    assert "scan_all.py" in out
    assert "linux,win32,macos" in out
    assert str(RUN_ID) in out


def test_dry_run_failure_writes_no_error_record(monkeypatch, tmp_path):
    """dry-run не пишет ничего и при ненулевом коде: отказ «нечем догонять»
    на dry-run оставляет ключи error* пустыми."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)  # карта отстаёт — dry-run дойдёт до gh
    _, _ = _wire(monkeypatch, runs=[])
    assert cus.main(["--db", db, "--repo", repo, "--dry-run"]) != 0
    meta = _meta(db)
    assert meta["error"] == "" and meta["error_target"] == "" \
        and meta["error_at"] == "", "dry-run и его отказ ничего не пишут"


def test_dry_run_interrupt_opens_no_writable_store(monkeypatch, tmp_path):
    """Ctrl-C на dry-run (внешний вызов gh) ничего не записывает: dry
    отсечён в record_failure — rw-Store не открывался, прерывание
    проброшено, конвейер не запускался."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)  # карта отстаёт — dry-run дойдёт до gh
    _, pipe = _wire(monkeypatch)
    writes = []
    monkeypatch.setattr(cus, "Store", _recording_store(writes))

    def interrupted_gh(args, repo):
        raise KeyboardInterrupt

    monkeypatch.setattr(cus, "_gh", interrupted_gh)
    with pytest.raises(KeyboardInterrupt):
        cus.main(["--db", db, "--repo", repo, "--dry-run"])
    assert writes == [], "rw-Store на dry-run с прерыванием не открывался"
    assert pipe.calls == [], "dry-run конвейер не запускает"


def test_journal_rotates_at_size_limit(monkeypatch, tmp_path):
    """Ротация журнала: достигнут лимит размера — переименован в .1 (одна
    копия), текущий продолжается с нового прогона."""
    monkeypatch.setattr(cus, "LOG_MAX_BYTES", 16)
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    log_path = os.path.join(str(tmp_path), cus.LOG_NAME)
    with open(log_path, "w", encoding="utf-8") as fh:
        fh.write("старый прогон содержимого журнала\n")
    assert cus.main(["--db", db, "--repo", repo]) == 0
    with open(log_path + ".1", encoding="utf-8") as fh:
        assert "старый прогон" in fh.read(), "прежний журнал — в .1"
    with open(log_path, encoding="utf-8") as fh:
        assert "exit 0" in fh.read()


def test_journal_write_failure_degrades_without_traceback(monkeypatch, tmp_path,
                                                          capsys):
    """Отказ записи журнала не роняет прогон и не печатает трейсбек:
    одна строка в stderr, дальнейшая запись прекращена, код выхода прежний."""
    class _BoomFH:
        def __init__(self):
            self.writes = 0

        def write(self, _):
            self.writes += 1
            raise OSError(28, "no space left on device")

        def flush(self):
            pass

        def close(self):
            pass

    boom = _BoomFH()
    monkeypatch.setattr(cus._Journal, "_open", lambda self:
                        boom if boom.writes == 0 else None)
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, _ = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0, "код выхода прежний"
    err = capsys.readouterr().err
    assert "не пишется" in err and "no space left" in err, \
        "одна строка в stderr с причиной"
    assert boom.writes == 1, "дальнейшая запись в журнал прекращена"
    assert _meta(db)["revision"] == TARGET, "прогон завершился как обычно"


def test_cg_map_meta_set_partial_keeps_other_keys(store_path):
    with Store(store_path) as st:
        st.cg_map_meta_set(repo="/r")
        st.cg_map_meta_set(revision="abc")
    # повторное открытие — отдельный Store: libmdbx запрещает два env одной
    # БД в одном процессе; чтение работает в read-only режиме
    with Store(store_path, readonly=True) as ro:
        assert ro.cg_map_meta() == {"repo": "/r", "revision": "abc",
                                    "scanned_at": "", "error": "",
                                    "error_target": "", "error_at": ""}


def test_cg_generations_shape_without_recorded_revision(store):
    g = store.cg_generations()
    assert g["generation"] == 0 and g["symbols"] == 0
    assert "revision" not in g and "scanned_at" not in g
    assert "error" not in g and "error_target" not in g \
        and "error_at" not in g, "без сбоя полей error* в ответе нет"
    assert store.cg_map_meta() == {"repo": "", "revision": "",
                                   "scanned_at": "", "error": "",
                                   "error_target": "", "error_at": ""}


def test_git_timeout_fails_loudly_and_journals(monkeypatch, tmp_path):
    """Зависшая команда не держит замок вечно: истечение таймаута —
    ненулевой код и строка журнала с именем команды."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)  # карта отстаёт — нужен rev-parse
    monkeypatch.setattr(cus, "GIT_TIMEOUT_SECONDS", 0.1)

    def slow_run(cmd, **kw):  # «команда», которая спит дольше таймаута
        time.sleep(0.3)
        raise subprocess.TimeoutExpired(cmd=cmd, timeout=kw.get("timeout"))

    monkeypatch.setattr(cus.subprocess, "run", slow_run)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    # код возврата зависшего вызова закреплён: истечение таймаута в
    # _run_timeout даёт CompletedProcess с кодом 124
    assert cus._git(["rev-parse", "--verify",
                     "refs/heads/master^{commit}"], repo).returncode == 124, \
        "истечение таймаута — код возврата 124"
    log = _journal(tmp_path)
    assert "таймаут" in log and "rev-parse" in log, \
        "в журнале имя зависшей команды"
    meta = _meta(db)
    assert "таймаут" in meta["error"] and meta["error_target"] == "", \
        "цель ещё не определялась — в записи пустая"


def test_missing_binary_reported_as_such(monkeypatch, tmp_path):
    """Отсутствующий бинарник — внятное «исполняемый файл не найден» с кодом
    127, а не общий сбой (без _wire: нужен настоящий путь _git → subprocess)."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    monkeypatch.setattr(cus, "GIT_TIMEOUT_SECONDS", 0.1)

    def no_binary(cmd, **kw):
        raise FileNotFoundError(2, "No such file or directory", cmd[0])

    monkeypatch.setattr(cus.subprocess, "run", no_binary)
    assert cus.main(["--db", db, "--repo", repo]) != 0
    assert cus._git(["rev-parse", "--verify",
                     "refs/heads/master^{commit}"], repo).returncode == 127
    assert "исполняемый файл не найден" in _journal(tmp_path)


def test_unwritable_journal_degrades_to_stderr(monkeypatch, tmp_path, capsys):
    """Недоступный журнал — одна строка в stderr; прогон и код выхода прежние."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, revision=STALE)
    os.makedirs(os.path.join(str(tmp_path), cus.LOG_NAME))  # каталог вместо журнала
    _, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0, "код выхода прежний"
    assert "недоступен" in capsys.readouterr().err
    assert _meta(db)["revision"] == TARGET, "прогон завершился как обычно"
    assert len(pipe.calls) == 1


# --- фоновый запуск сервером (mcp.mcp_server._spawn_catch_up_scan) ---------

class _FakeProc:
    def __init__(self):
        self.waited = False

    def wait(self):
        self.waited = True


class _FakeSub:
    DEVNULL = object()
    calls = []
    procs = []

    @classmethod
    def Popen(cls, cmd, **kw):
        cls.calls.append((cmd, kw))
        proc = _FakeProc()
        cls.procs.append(proc)
        return proc


class _FakeThread:
    instances = []

    def __init__(self, target=None, daemon=None):
        self.target = target
        self.daemon = daemon
        self.started = False
        _FakeThread.instances.append(self)

    def start(self):
        self.started = True


class _FakeThreading:
    Thread = _FakeThread


def test_server_spawns_catch_up_with_expected_args(monkeypatch):
    _FakeSub.calls = []
    _FakeSub.procs = []
    _FakeThread.instances = []
    monkeypatch.setattr(ms, "subprocess", _FakeSub)
    monkeypatch.setattr(ms, "threading", _FakeThreading)
    ms._spawn_catch_up_scan("/tmp/fake/db.mdbx")
    cmd, kw = _FakeSub.calls[0]
    tool = os.path.join(os.path.dirname(os.path.dirname(ms.__file__)),
                        "tools", "catch_up_scan.py")
    assert cmd == [sys.executable, tool, "--db", "/tmp/fake/db.mdbx"]
    assert kw["stdin"] is _FakeSub.DEVNULL
    assert kw["stdout"] is _FakeSub.DEVNULL
    assert kw["stderr"] is _FakeSub.DEVNULL
    assert kw["start_new_session"] is True
    assert kw["close_fds"] is True
    # дочерний дожидается потоком-демоном: без wait() он — зомби, пока жив сервер
    proc = _FakeSub.procs[0]
    assert len(_FakeThread.instances) == 1
    th = _FakeThread.instances[0]
    assert th.target == proc.wait
    assert th.daemon is True
    assert th.started is True, "start() вызван: поток ожидания запущен"
    th.target()
    assert proc.waited


@pytest.mark.parametrize("value", ["0", "false", ""])
def test_server_catch_up_env_switch(monkeypatch, value):
    _FakeSub.calls = []
    _FakeSub.procs = []
    _FakeThread.instances = []
    monkeypatch.setattr(ms, "subprocess", _FakeSub)
    monkeypatch.setattr(ms, "threading", _FakeThreading)
    monkeypatch.setenv(ms.ENV_CATCH_UP, value)
    ms._spawn_catch_up_scan("/tmp/fake/db.mdbx")
    assert _FakeSub.calls == [], "SHARED_GRAPH_MEMORY_CATCH_UP выключает скан"
    monkeypatch.delenv(ms.ENV_CATCH_UP)
    ms._spawn_catch_up_scan("/tmp/fake/db.mdbx")
    assert len(_FakeSub.calls) == 1, "по умолчанию скан запускается"
    assert len(_FakeThread.instances) == 1, "дочерний дожидается потоком-демоном"


def test_server_catch_up_spawn_failure_is_swallowed(monkeypatch, capsys):
    class _Boom:
        DEVNULL = object()

        @staticmethod
        def Popen(cmd, **kw):
            raise OSError("no such tool")

    monkeypatch.setattr(ms, "subprocess", _Boom)
    ms._spawn_catch_up_scan("/tmp/fake/db.mdbx")  # не бросает
    err = capsys.readouterr().err
    assert "не запущен" in err and "catch_up_scan.py" in err, \
        "устойчивые части сообщения об отказе, без привязки к пути checkout"
