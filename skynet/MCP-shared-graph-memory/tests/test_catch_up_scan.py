"""Тесты догоняющего скана (tools/catch_up_scan.py) и его фонового запуска.

Реальных git, gh и конвейера нет: вызовы внедряются подменой швов модуля
(_git/_gh/_pipeline), сеть не трогается. БД — настоящая (tmp_path), как у
соседних тестов Store; инструменты путей conftest.py добавляет заранее.
"""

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
from mcp.libmdbx import LibmdbxError, RC_BUSY  # noqa: E402
from mcp.store import ENV_LAYER  # noqa: E402
from mcp.store import SCHEMA_VERSION as LIVE_SCHEMA  # noqa: E402

TARGET = "b" * 40
STALE = "0" * 40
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


def test_target_equals_recorded_skips_pipeline(monkeypatch, tmp_path, capsys):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=TARGET)
    git, pipe = _wire(monkeypatch)
    assert cus.main(["--db", db]) == 0
    assert pipe.calls == [], "карта актуальна — конвейер не запускается"
    assert git.calls == [["rev-parse", "--verify",
                          "refs/heads/master^{commit}"]], \
        "актуальности достаточно: только rev-parse, без worktree"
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
    git, pipe = _wire(monkeypatch, runs=[])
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
    git, pipe = _wire(monkeypatch)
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

    git, _ = _wire(monkeypatch)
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
    git, pipe = _wire(monkeypatch)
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
    git, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert "MDBX_SO_PATH" not in pipe.calls[-1]["env"], \
        "конвейер не наследует MDBX_SO_PATH"
    assert _meta(db)["revision"] == TARGET, "скан завершён как обычно"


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


def test_pipeline_failure_keeps_revision_unrecorded_and_removes_worktree(
        monkeypatch, tmp_path):
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    git, pipe = _wire(monkeypatch, pipeline_rc=3)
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
    with cus._try_lock(db + cus.LOCK_SUFFIX) as got:
        assert got, "замок свободен после прерывания"


def test_meta_reread_under_lock_failure_is_named(monkeypatch, tmp_path,
                                                 capsys):
    """LibmdbxError повторного чтения meta под замком — RuntimeError, а не
    OSError: внятная строка «ошибка чтения meta» и ненулевой код вместо
    трейсбека."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    git, pipe = _wire(monkeypatch)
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


def test_write_map_meta_retries_whole_write_on_busy(monkeypatch, tmp_path):
    """BUSY на записи meta повторяет помощник ЦЕЛИКОМ: открытие rw-Store
    начинает write-txn, которую _begin_write Store ретраит только внутри
    своей операции. Первая попытка отказана роем, вторая пишет ревизию."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    git, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    real_store = Store
    attempts = {"n": 0}

    class _BusyOnce:
        def __init__(self, *a, **kw):
            attempts["n"] += 1
            if attempts["n"] == 1 and not kw.get("readonly"):
                raise LibmdbxError(RC_BUSY, "роевой писатель держит BUSY")
            self._real = real_store(*a, **kw)

        def __enter__(self):
            return self._real.__enter__()

        def __exit__(self, *exc):
            return self._real.__exit__(*exc)

    monkeypatch.setattr(cus, "Store", _BusyOnce)
    monkeypatch.setattr(cus, "WRITE_BUSY_PAUSE_SECONDS", 0)
    assert cus.main(["--db", db, "--repo", repo]) == 0
    assert attempts["n"] >= 2, "отказанная попытка повторена"
    assert _meta(db)["revision"] == TARGET, "ревизия записана повтором"


def test_write_map_meta_busy_exhaustion_is_its_own_failure(monkeypatch,
                                                           tmp_path):
    """Исчерпание BUSY-ретраев записи meta — ненулевой код и своя строка
    журнала, конвейер не объявлен сбойным; повтор на следующем старте."""
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    git, pipe = _wire(monkeypatch)
    _make_worktree_store(repo)
    real_store = Store

    class _AlwaysBusy:
        def __init__(self, *a, **kw):
            if not kw.get("readonly"):
                raise LibmdbxError(RC_BUSY, "роевой писатель держит BUSY")
            self._real = real_store(*a, **kw)

        def __enter__(self):
            return self._real.__enter__()

        def __exit__(self, *exc):
            return self._real.__exit__(*exc)

    monkeypatch.setattr(cus, "Store", _AlwaysBusy)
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
    assert _meta(db) == {"repo": "", "revision": STALE, "scanned_at": ""}
    assert not os.path.exists(db + cus.LOCK_SUFFIX), "dry-run не создаёт замок"
    assert not os.path.exists(os.path.join(str(tmp_path), cus.LOG_NAME))
    out = capsys.readouterr().out
    assert "scan_all.py" in out
    assert "linux,win32,macos" in out
    assert str(RUN_ID) in out


def test_journal_rotates_at_size_limit(monkeypatch, tmp_path):
    """Ротация журнала: достигнут лимит размера — переименован в .1 (одна
    копия), текущий продолжается с нового прогона."""
    monkeypatch.setattr(cus, "LOG_MAX_BYTES", 16)
    repo = str(tmp_path / "repo")
    os.makedirs(repo)
    db = str(tmp_path / "db.mdbx")
    _seed(db, repo=repo, revision=STALE)
    _, pipe = _wire(monkeypatch)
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
    _, pipe = _wire(monkeypatch)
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
                                    "scanned_at": ""}


def test_cg_generations_shape_without_recorded_revision(store):
    g = store.cg_generations()
    assert g["generation"] == 0 and g["symbols"] == 0
    assert "revision" not in g and "scanned_at" not in g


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
