#!/usr/bin/env python3
"""catch_up_scan.py — «догоняющий» скан карты master (единая точка входа).

Запускается фоном при старте MCP-сервера (mcp/mcp_server.py; задайте
SHARED_GRAPH_MEMORY_CATCH_UP=0/false/пусто, чтобы выключить) и вручную.
Сверяет записанную в meta ревизию карты (map_revision) с головой
refs/heads/master репозитория (map_repo, иначе --repo); отставшую —
догоняет конвейером tools/scan_all.py на временном detached-worktree той
ревизии, с macOS-артефактом ближайшего подходящего успешного прогона
ci-codegraph. Успех одной транзакцией записывает map_revision/map_scanned_at
(Store.cg_map_meta_set). Предохранитель перед конвейером: расхождение
SCHEMA_VERSION worktree и работающего модуля («модуль нужно переустановить
из master») останавливает скан без запуска конвейера. Библиотеку конвейер
собирает сам в своём worktree перед сканом (шаг module-lib в scan_all.py) —
биндинг mcp/libmdbx.py и библиотека всегда из одного дерева: MDBX_SO_PATH
не передаётся, а унаследованная из окружения удаляется — иначе шаг
module-lib пропускается и load подмешивает чужую библиотеку. Запись
сбоя в meta (map_error/map_error_target/map_error_at) оставляют прогон,
прошедший чтение meta и замок (включая отказы определения цели, выбора
прогона CI и проверки схемы) и завершившийся с ненулевым кодом, и
отказ самой блокировки; не пишут её dry-run и отказы до скана (занятый
замок ручного запуска, нечитаемая meta, --repo не репозиторий git,
map_repo не записан). Причину (последнее сообщение прогона, а для
упавшего конвейера — ещё и последние строки его вывода, когда журнал
доступен), цель и время сбоя cg_generations возвращает без журнала;
отказ самой записи сбоя оставляет строку-след в stderr и, когда журнал
доступен, в журнале.
Запись снимает только успешный скан — он очищает эти ключи той же
транзакцией, что и ревизию.

Слои: конвейер закреплён за базовым слоем — он запускается с закреплённым
базовым именем (PIPELINE_BASE_LAYER, "catch-up.base") в переменной слоя
SHARED_GRAPH_MEMORY_LAYER своего окружения. Имя базовое по правилу
Store.layer_prefix (суффикс ".base"), а в иерархии _effective_layer
переменная окружения выше branch_current, поэтому слой ветки — активный
или активированный во время скана — конвейеру не мешает и им не
перезаписывается. Сам инструмент удаляет переменную слоя из своего
окружения до обращений к Store.

Конвейер ограничен по времени (PIPELINE_TIMEOUT_SECONDS): истечение —
убийство группы процессов, код 124, ревизия не записывается. Захватив замок,
инструмент пишет в него держателя (pid, время старта); занятый замок читает
держателя и называет его. Журнал: <каталог БД>/catch-up.log с ротацией по
размеру (одна копия catch-up.log.1).

--dry-run выполняет только выбор прогона CI и печатает команду конвейера,
ничего не записывая и не создавая.
"""

import argparse
import contextlib
import errno
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
MODULE_DIR = os.path.dirname(TOOLS_DIR)
sys.path.insert(0, MODULE_DIR)

from mcp.libmdbx import LibmdbxError, RC_BUSY  # noqa: E402
from mcp.mcp_server import _default_db_path  # noqa: E402
from mcp.store import ENV_LAYER, MAP_META_KEYS, SCHEMA_VERSION, Store  # noqa: E402

LOCK_SUFFIX = ".catch-up.lock"
LOG_NAME = "catch-up.log"
# ротация журнала: достигнут лимит — одна копия .1 (рост ограничен двумя
# файлами; постоянный сбой без лимита писал бы блок на каждый старт)
LOG_MAX_BYTES = 1 << 20
CI_WORKFLOW = "ci-codegraph.yml"
# глубина поиска прогона: --limit gh run list и текст отказа при «нечем
# догонять» берут одно значение
GH_RUN_LIMIT = 10
WORKTREE_REL = os.path.join(".skynet", "wt", "scan-master")
# конфиги конвейера: macos обязателен, потому что macOS-тела карты берутся
# из CI-артефакта (--artifacts-from-ci); без macos в --configs scan_all.py
# отказывает — см. его проверку --artifacts-from-ci
PIPELINE_CONFIGS = "linux,win32,macos"
# зависший внешний вызов не должен вечно держать замок: git локален,
# gh ходит в сеть — запас на медленные ответы API
GIT_TIMEOUT_SECONDS = 120
GH_TIMEOUT_SECONDS = 300
# полный конвейер (configure + три конфига скана + merge + load) идёт
# десятки минут; лимит — 90 минут, чтобы зависший прогон не держал замок
# вечно: истечение убивает группу процессов и завершает прогон кодом 124
PIPELINE_TIMEOUT_SECONDS = 5400
# хвост вывода упавшего конвейера в причине сбоя: вывод конвейера пишет
# сам конвейер в дескриптор журнала, агенту нужен текст ошибки, а он
# обычно в конце вывода — и в конце строки
PIPELINE_TAIL_LINES = 12
PIPELINE_TAIL_LINE_CHARS = 120
PIPELINE_TAIL_BYTES = 32 << 10
# префикс всех сообщений инструмента (журнал и stdout) — одна константа
MSG_PREFIX = "catch-up: "
# ретраи записи meta по BUSY: открытие rw-Store начинает write-txn, а
# _begin_write Store ретраит BUSY только внутри своей операции, — писатели
# роя отказали бы саму запись на подъёме. Помощник записи повторяется
# целиком (WRITE_BUSY_PAUSE_SECONDS между попытками; BUSY роя длится
# секунды, не навсегда)
WRITE_BUSY_RETRIES = 5
WRITE_BUSY_PAUSE_SECONDS = 1.0
# предел причины сбоя в meta — в СИМВОЛАХ (кодовых точках, не байтах):
# её читает каждый агент, а строка отказа может тянуть за собой весь
# stderr (GH_DEBUG — дамп целиком)
ERROR_CAUSE_LIMIT = 2048
# пометка усечения причины: ставится в середине — начало (имя
# отказавшего шага) и конец (последняя строка stderr, где обычно сама
# ошибка) сохраняются
ERROR_CAUSE_MARK = "…(обрезано)"
# закрепление конвейера за базовым слоем: имя слоя в его окружении
# (ENV_LAYER). Имя базовое по правилу Store.layer_prefix — суффикс
# ".base", как "0.15.base", даёт пустой префикс; а переменная окружения
# в иерархии _effective_layer выше branch_current, поэтому слой ветки —
# активный или активированный во время скана — конвейеру не мешает и им
# не перезаписывается
PIPELINE_BASE_LAYER = "catch-up.base"


def _now_utc() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def _run_timeout(cmd, cwd, timeout):
    """subprocess.run с таймаутом; истечение и отсутствующий бинарник —
    CompletedProcess с кодом и объяснением в stderr (та же форма отчёта,
    что у обычного сбоя): сбойный путь вызывающего донесёт его до журнала.
    """
    try:
        return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                              check=False, timeout=timeout)
    except FileNotFoundError:
        return subprocess.CompletedProcess(
            cmd, 127, "", "исполняемый файл не найден: %s" % cmd[0])
    except subprocess.TimeoutExpired:
        return subprocess.CompletedProcess(
            cmd, 124, "",
            "команда %s не завершилась за %s с — таймаут: %s"
            % (cmd[0], timeout, " ".join(str(a) for a in cmd)))


def _git(args, repo):
    """git-вызов от имени репозитория; шов для тестов (реальный git не нужен)."""
    return _run_timeout(["git", "-C", repo] + list(args), None,
                        GIT_TIMEOUT_SECONDS)


def _gh(args, repo):
    """gh-вызов с cwd=репозиторий: репозиторий gh определяет по remote —
    так же, как scan_all.py делает для gh run download."""
    return _run_timeout(["gh"] + list(args), repo, GH_TIMEOUT_SECONDS)


def _kill_pipeline(proc):
    """Остановка конвейера целиком. POSIX: os.killpg по своей группе
    (start_new_session). Windows: процессов-групп нет — дерево процессов
    убивается taskkill /F /T /PID, когда утилита есть; без неё остаётся
    proc.kill() — только родитель, дети осиротеют (платформенная
    деградация). Пропавший процесс — гонка завершения, не ошибка."""
    if os.name == "nt":
        taskkill = shutil.which("taskkill")
        if taskkill:
            subprocess.run([taskkill, "/F", "/T", "/PID", str(proc.pid)],
                           capture_output=True, check=False)
            return
        proc.kill()
        return
    try:
        os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
    except ProcessLookupError:
        pass  # гонка: конвейер завершился сам в момент остановки


def _pipeline(cmd, cwd, out_fh, env=None):
    """Конвейер scan_all; вывод дочернего процесса — сразу в журнал.

    Своя группа процессов (start_new_session): и истечение лимита, и
    прерывание запуска останавливают группу целиком — scan_all порождает
    детей (cmake, clang, gh), и осиротевшие дети держали бы сборку и сеть
    за убитого родителя. POSIX убивает группу os.killpg; на Windows
    процессов-групп нет (start_new_session игнорируется) — дерево убивает
    taskkill /F /T, без утилиты только родитель proc.kill(): дети
    остаются осиротевшими (платформенная деградация, _kill_pipeline).
    Прерывание (KeyboardInterrupt и прочий BaseException) пробрасывается
    после остановки группы: прерванный запуск не оставляет конвейер
    доигрывать. Код 124 — как у timeout в _run_timeout.
    """
    proc = subprocess.Popen(cmd, cwd=cwd, stdout=out_fh, stderr=out_fh,
                            env=env, start_new_session=True)
    try:
        rc = proc.wait(timeout=PIPELINE_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        _kill_pipeline(proc)
        proc.wait()
        text = (MSG_PREFIX + "конвейер не завершился за %s с — остановлен "
                "(pid %s)" % (PIPELINE_TIMEOUT_SECONDS, proc.pid))
        wrote = False
        if out_fh is not None:
            try:
                out_fh.write(text + "\n")
                out_fh.flush()
                wrote = True
            except OSError:
                pass  # журнал отказал: строка уходит в stdout ниже
        if not wrote:
            print(text)  # журнал недоступен: вывод конвейера идёт в stdout
        return 124
    except BaseException:
        # Ctrl-C и прочие прерывания: группа не доигрывает — остановлена и
        # дожата; исключение пробрасывается дальше, замок и worktree
        # освобождают контекстные обработчики вызывающего
        _kill_pipeline(proc)
        proc.wait()
        raise
    return rc


def _lock_holder(lock_path):
    """Держатель занятого замка — строка pid=… started=…, записанная
    захватившим запуском со смещения 1 (байт 0 — сам замок: на Windows
    заблокированный байт другому дескриптору не читается); прочитать не
    удалось — честная пометка вместо пустоты."""
    try:
        with open(lock_path, "rb") as fh:
            fh.seek(1)
            text = fh.read().decode("utf-8", "replace").strip()
    except OSError:
        return "не прочитан"
    return text.replace("\n", "; ") or "не записан"


@contextlib.contextmanager
def _try_lock(lock_path):
    """Неблокирующая попытка захвата файла-замка: yield True — захвачено,
    False — занято другим запуском; любая иная ошибка — исключение наружу
    (без деградации: работу без замка скан не ведёт).

    Блокирующий близнец — _file_lock в mcp/store.py — не подходит: тот ждёт
    освобождения (LOCK_EX без NB), реентерабелен и при OSError деградирует
    до lockless с предупреждением — а догоняющему скану нужен моментальный
    ответ «занято — уже идёт», не ожидание и не второй параллельный конвейер.

    После захвата тем же дескриптором пишется держатель (pid, время старта):
    занятый замок читается другим запуском и называет держателя в сообщении.
    """
    fh = open(lock_path, "a+b")
    acquired = False
    try:
        if os.name == "nt":
            import msvcrt  # локально: только Windows
            try:
                fh.seek(0)  # байт замка — начало файла, симметрично unlock
                msvcrt.locking(fh.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as e:
                if e.errno not in (errno.EACCES, errno.EDEADLOCK):
                    raise  # не «занято» — сбой без деградации
                yield False
                return
        else:
            import fcntl  # локально: только POSIX
            try:
                fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:  # занято другим запуском
                yield False
                return
        acquired = True
        # текст держателя — со смещения 1: msvcrt-замок держит байт 0,
        # который другой дескриптор (даже в том же процессе) не читает;
        # читатель (_lock_holder) берёт строку с того же смещения
        fh.seek(0)
        fh.truncate()
        fh.write(b"\0" + ("pid=%d started=%s\n"
                          % (os.getpid(), _now_utc())).encode())
        fh.flush()
        yield True
    finally:
        try:
            if acquired:
                if os.name == "nt":
                    import msvcrt
                    fh.seek(0)
                    msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
        finally:
            fh.close()


class _Journal:
    """Журнал прогона: <каталог БД>/catch-up.log, добавлением.

    Заголовок — одна строка: время UTC, цель, записанная ревизия, решение;
    далее строки прогона и вывод конвейера; в конце — строка с кодом выхода.
    Бытовые решения (актуально, нет репозитория, уже идёт) в журнал не идут —
    только в stdout: иначе журнал рос бы при каждом старте сервера. При
    --dry-run и при недоступном журнале файл не пишется: строки идут в
    stdout/stderr, вывод конвейера наследует stdout. Ротация по размеру:
    достигнут LOG_MAX_BYTES — одна копия catch-up.log.1. Отказ записи не
    роняет прогон: одна строка в stderr, дальнейшая запись прекращается —
    трейсбек из обработчиков маскировал бы исход. Все кодовые исходы
    прогона сходятся в finish(): ненулевой код прогона, прошедшего
    чтение meta и замок, — запись сбоя в meta карты (record_failure),
    которую видит cg_generations, не открывая журнал; прерывание пишет
    запись сбоя из обработчика _decide, минуя finish; отказ самой
    записи оставляет после хвоста строку-след.
    """

    def __init__(self, db, dry):
        self.db = db
        self.dry = dry
        self.path = os.path.join(os.path.dirname(os.path.abspath(db)), LOG_NAME)
        self._fh = None
        self._header = None
        self._broken = False
        self.target = None
        self._last = None
        self.finished = False

    def start(self, target, recorded, decision):
        # цель запоминается для записи сбоя (record_failure)
        self.target = target
        self._header = "=== catch-up %s | target %s | recorded %s | %s ===" % (
            _now_utc(), target or "-", recorded or "-", decision)

    def _rotate(self):
        """Лимит размера: журнал ≥ LOG_MAX_BYTES — переименовать в .1 (одна
        копия, старая заменяется): рост ограничен двумя файлами."""
        if (os.path.exists(self.path)
                and os.path.getsize(self.path) >= LOG_MAX_BYTES):
            os.replace(self.path, self.path + ".1")

    def _degrade(self, e):
        """Отказ журнала: одна строка в stderr (повторно не печатается),
        дальнейшая запись прекращается; прогон и код выхода не меняются."""
        self._broken = True
        if self._fh is not None:
            with contextlib.suppress(OSError):
                self._fh.close()
            self._fh = None
        print("%sжурнал %s не пишется (%s) — только stdout"
              % (MSG_PREFIX, self.path, e), file=sys.stderr)

    def _open(self):
        """Хэндл журнала или None (dry-run, недоступен); заголовок — первым."""
        if self._fh is None and not self.dry and not self._broken:
            try:
                os.makedirs(os.path.dirname(self.path), exist_ok=True)
                self._rotate()
                self._fh = open(self.path, "a", encoding="utf-8")
            except OSError as e:
                # одна строка в stderr вместо повторного исключения из
                # обработчиков: прогон продолжается, код выхода прежний
                self._broken = True
                print("%sжурнал %s недоступен (%s) — только stdout"
                      % (MSG_PREFIX, self.path, e), file=sys.stderr)
        if self._fh is not None and self._header is not None:
            try:
                self._fh.write(self._header + "\n")
            except OSError as e:
                self._degrade(e)
                return None
            self._header = None
        return self._fh

    def line(self, text):
        """Строка прогона: stdout и журнал (ошибки, конвейер, результат).
        Префикс прогона добавляется здесь — в одном месте, а не в каждом
        вызове. Последнее сообщение запоминается: на ненулевом коде оно
        становится причиной сбоя в meta (record_failure)."""
        self._last = text
        text = MSG_PREFIX + text
        print(text)
        fh = self._open()
        if fh is not None:
            try:
                fh.write(text + "\n")
                fh.flush()
            except OSError as e:
                self._degrade(e)

    def note(self, text):
        """Бытовое решение: только stdout, журнал не растёт."""
        print(text)

    def fh(self):
        """Хэндл журнала для вывода конвейера; None — stdout наследуется."""
        return self._open()

    def pipeline_mark(self):
        """Смещение конца журнала перед запуском конвейера — точка, от
        которой pipeline_tail() читает его вывод. None — журнала нет
        (dry-run, недоступен) или размер не прочитать: хвост в причину
        не попадёт."""
        fh = self._open()
        if fh is None:
            return None
        try:
            fh.flush()
            return os.fstat(fh.fileno()).st_size
        except OSError:
            return None

    def pipeline_tail(self, mark):
        """Последние строки вывода конвейера из журнала (вывод пишет сам
        конвейер в дескриптор журнала). mark — смещение от pipeline_mark();
        строки до него в хвост не попадают. Первая строка может быть
        обрезана посередине (чтение с границы байтов) — допустимо: её
        остаток не мешает; длинная строка сохраняет свой конец — текст
        ошибки обычно в конце строки. Отказ журнала — пустой хвост:
        причина остаётся обёрточной фразой инструмента."""
        if mark is None:
            return ""
        try:
            with open(self.path, "rb") as fh:
                size = os.fstat(fh.fileno()).st_size
                fh.seek(max(mark, size - PIPELINE_TAIL_BYTES))
                text = fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""
        lines = [line.rstrip()[-PIPELINE_TAIL_LINE_CHARS:]
                 for line in text.splitlines()[-PIPELINE_TAIL_LINES:]]
        return "\n".join(lines)

    def finish(self, code, write=True, record_failure=True):
        """Хвост прогона; в нём сходятся все кодовые исходы, поэтому
        ненулевой код пишется в meta одним местом (record_failure);
        прерывание пишет запись сбоя из обработчика _decide, минуя
        finish. Запись оставляют только отказ самой блокировки и
        ненулевой код прогона, прошедшего чтение meta и замок (включая
        отказы определения цели, выбора прогона CI и проверки схемы);
        dry-run отсекается самой record_failure (self.dry),
        остальные отказы до скана (занятый замок ручного запуска,
        нечитаемая meta, --repo не репозиторий git, map_repo не записан)
        передают record_failure=False.

        Флаг finished: нулевой код — до хвоста, за успехом ни строки после
        хвоста, ни записи быть не должно; ненулевой — после попытки записи
        сбоя: прерывание до той записи оставляет прогон незавершённым, и
        обработчик прерывания пишет запись настоящего сбоя сам."""
        if code == 0:
            self.finished = True
        tail = "=== catch-up exit %d ===" % code
        print(tail)
        if write:
            fh = self._open()
            if fh is not None:
                try:
                    fh.write(tail + "\n")
                    fh.close()
                except OSError as e:
                    self._degrade(e)
                else:
                    self._fh = None
        if code != 0:
            if record_failure:
                self.record_failure()
            self.finished = True

    def record_failure(self):
        """Сбой прогона — в meta карты: причина, цель и время видит
        cg_generations, не открывая журнал, который никто не читает.
        Не пишет dry-run (self.dry) и завершённый прогон (self.finished):
        настоящий сбой доходит до записи с finished == False — флаг
        ставится после записи, а любой исход после успеха (упавшая строка
        «карта догнана», прерывание в хвосте) записи за успехом не
        оставляет. Причина — последнее сообщение этого прогона (текст
        строки, без префикса журнала), обрезанная до ERROR_CAUSE_LIMIT
        символов (кодовых точек) с пометкой в середине: начало и конец
        сохранены; цель — из заголовка, заполнитель «-» означает
        «неизвестна» и записывается пустой строкой. Зовётся из finish до
        постановки флага finished и из обработчика прерывания
        незавершённого прогона; отказ самой записи не меняет исход —
        трейсбек или другой код выхода маскировали бы его."""
        if self.dry or self.finished:
            return
        target = self.target or ""
        if target == "-":  # заполнитель заголовка, не ревизия
            target = ""
        cause = self._last or ""
        if len(cause) > ERROR_CAUSE_LIMIT:
            keep = ERROR_CAUSE_LIMIT - len(ERROR_CAUSE_MARK)
            cause = (cause[:keep - keep // 2] + ERROR_CAUSE_MARK
                     + cause[len(cause) - keep // 2:])
        try:
            _write_map_meta(self.db, error=cause,
                            error_target=target, error_at=_now_utc())
        except Exception as e:  # noqa: BLE001
            # след и в журнале: у автозапуска stderr — DEVNULL, а хвост к
            # этому моменту уже записан. НЕ line(): она сделала бы этот
            # отказ причиной записи (_last)
            trace = ("%sзаписать сбой скана в meta не удалось: %r"
                     % (MSG_PREFIX, e))
            print(trace, file=sys.stderr)
            fh = self._open()
            if fh is not None:
                try:
                    fh.write(trace + "\n")
                    fh.flush()
                except OSError:
                    pass  # журнал тоже не пишется: остаётся stderr
                finally:
                    try:
                        # close() сбрасывает буфер и может отказать той же
                        # причиной (ENOSPC), что и flush выше: след уже в
                        # stderr, код выхода прогона менять нельзя
                        fh.close()
                    except OSError:
                        pass  # закрытие отказало той же причиной: след уже в stderr, код выхода не меняем
                    self._fh = None


def _read_meta(db):
    """Ключи meta карты из существующей БД; файла нет — ключей нет (БД для
    чтения не создаётся: её создаёт сервер при старте)."""
    if not os.path.exists(db):
        return {field: "" for field in MAP_META_KEYS}
    with Store(db, readonly=True) as st:
        return st.cg_map_meta()


def _pick_run(runs, target, repo):
    """Прогон ci-codegraph для скана: headSha, равный цели, иначе новейший
    успешный, чей headSha — предок цели; None, если такого нет."""
    runs = sorted(runs, key=lambda r: r.get("createdAt", ""), reverse=True)
    for r in runs:
        if r.get("headSha") == target:
            return r
    for r in runs:
        if _git(["merge-base", "--is-ancestor", r.get("headSha", ""), target],
                repo).returncode == 0:
            return r
    return None


def _ensure_worktree(repo, target, wt):
    """Detached-worktree цели; место, занятое остатком прошлого запуска,
    убирается --force и добавление повторяется ОДИН раз. `git worktree prune`
    не используется: он вычищает записи ВСЕХ worktree репозитория, а не только
    наш след. Возвращает текст ошибки или пустую строку."""
    r = _git(["worktree", "add", "--detach", wt, target], repo)
    if r.returncode == 0:
        return ""
    _git(["worktree", "remove", "--force", wt], repo)
    # снятый с учёта остаток git не убирает: сборка прерванного запуска могла
    # писать в каталог уже после снятия. Место только наше, а второй скан
    # исключён блокировкой
    shutil.rmtree(wt, ignore_errors=True)
    r2 = _git(["worktree", "add", "--detach", wt, target], repo)
    if r2.returncode != 0:
        return ((r2.stderr or "") + "\n" + (r.stderr or "")).strip()
    return ""


def _worktree_schema_version(wt_module):
    """SCHEMA_VERSION из store.py worktree (строка-присваивание константы);
    None — прочитать не удалось (файл отсутствует или не читается): явная
    ветка отказа до конвейера, а не общий «сбой прогона»."""
    src_path = os.path.join(wt_module, "mcp", "store.py")
    try:
        with open(src_path, encoding="utf-8") as fh:
            src = fh.read()
    except OSError:
        return None
    m = re.search(r'^SCHEMA_VERSION\s*=\s*["\']([^"\']+)["\']', src, re.M)
    return m.group(1) if m else None


def _pipeline_cmd(wt_module, db, run_id, backup):
    cmd = [sys.executable, os.path.join(wt_module, "tools", "scan_all.py"),
           "--db", db,
           "--configs", PIPELINE_CONFIGS,
           "--artifacts-from-ci", str(run_id)]
    if not backup:
        cmd.append("--skip-backup")
    return cmd


def _write_map_meta(db, **fields):
    """Запись ключей meta карты — каждая запись ключей meta идёт через
    этого помощника (конфигурация repo, результат скана
    revision/scanned_at с очисткой записи сбоя, сама запись сбоя
    error*); по BUSY повторяется целиком — до
    WRITE_BUSY_RETRIES попыток с паузой WRITE_BUSY_PAUSE_SECONDS:
    открытие rw-Store начинает write-txn, а _begin_write Store ретраит
    BUSY только внутри своей операции, так что без собственного повтора
    писатели роя отказывали бы запись на подъёме. Исчерпание —
    LibmdbxError последней попытки наружу: строку журнала и ненулевой
    код даёт сбойный путь вызывающего. Шов для тестов: все записывающие
    пути инструмента — один помощник."""
    last = None
    for attempt in range(WRITE_BUSY_RETRIES):
        try:
            with Store(db) as st:
                st.cg_map_meta_set(**fields)
            return
        except LibmdbxError as e:
            if e.rc != RC_BUSY:
                raise
            last = e
            if attempt < WRITE_BUSY_RETRIES - 1:
                time.sleep(WRITE_BUSY_PAUSE_SECONDS)
    raise last


def _abort(j, target, recorded, decision, text, code=1, record_failure=True):
    """Отказ: заголовок, строка и код в одном помощнике вместо копий
    j.start/j.line/j.finish; возвращает код для return. Запись сбоя
    оставляют только отказ самой блокировки и прогон, прошедший чтение
    meta и замок (включая отказы определения цели, выбора прогона CI и
    проверки схемы) — остальные отказы до скана передают
    record_failure=False."""
    j.start(target, recorded, decision)
    j.line(text)
    j.finish(code, record_failure=record_failure)
    return code


def _decide(args, db, repo, recorded, j):
    """Цель, выбор прогона CI, worktree, предохранитель схемы, конвейер,
    запись ревизии. Любой сбой — в журнал и ненулевой код; при любом
    исходе (включая исключение и прерывание) конвейер останавливается,
    worktree убирается в finally, а блокировка снимается контекстным
    менеджером замка."""
    wt = os.path.join(repo, WORKTREE_REL)
    wt_module = os.path.join(wt, "skynet", "MCP-shared-graph-memory")
    try:
        r = _git(["rev-parse", "--verify", "refs/heads/master^{commit}"], repo)
        if r.returncode != 0:
            return _abort(
                j, "-", recorded["revision"], "ошибка git",
                "rev-parse refs/heads/master не удался:\n%s\n"
                "подсказка: один раз запустите с --repo <checkout>, чтобы "
                "записать map_repo" % (r.stderr or "").strip())
        target = r.stdout.strip()
        if recorded["revision"] == target:
            # записанный сбой здесь не снимается: при совпадении ревизий
            # карта не обязательно цела — прогон, упавший на шаге load,
            # мог заменить базовый слой частично. Запись снимает только
            # успешный скан
            j.note(MSG_PREFIX + "карта уже построена на этой ревизии — "
                   "скан не нужен")
            j.finish(0, write=False)
            return 0
        r = _gh(["run", "list", "--workflow", CI_WORKFLOW, "--branch", "master",
                 "--status", "success", "--limit", str(GH_RUN_LIMIT),
                 "--json", "databaseId,headSha,createdAt"], repo)
        if r.returncode != 0:
            return _abort(j, target, recorded["revision"], "ошибка gh",
                          "gh run list не удался:\n%s"
                          % (r.stderr or "").strip())
        try:
            runs = json.loads(r.stdout or "[]")
        except ValueError:
            return _abort(j, target, recorded["revision"], "ошибка gh",
                          "gh run list вернул не-JSON: %r"
                          % r.stdout[:200])
        bad = [x for x in runs if not isinstance(x, dict)
               or "databaseId" not in x or not x.get("headSha")]
        if bad:
            return _abort(
                j, target, recorded["revision"], "ошибка gh",
                "gh run list вернул запись без databaseId/"
                "headSha, форма ответа не та, что запрошена флагом --json: %r"
                % bad[0])
        run = _pick_run(runs, target, repo)
        if run is None:
            return _abort(
                j, target, recorded["revision"], "нет прогона CI",
                "среди %d последних успешных прогонов %s нет ни "
                "headSha==цели, ни предка цели — догонять нечем; дождитесь "
                "успешного прогона для головы master или её предка"
                % (GH_RUN_LIMIT, CI_WORKFLOW))
        run_id = run["databaseId"]
        how = "headSha совпал" if run.get("headSha") == target else "предок цели"
        j.start(target, recorded["revision"], "скан run=%s (%s)" % (run_id, how))
        cmd = _pipeline_cmd(wt_module, db, run_id, args.backup)
        if args.dry_run:
            j.line("dry-run — команда конвейера (не выполняется):"
                   "\n  %s" % shlex.join([str(c) for c in cmd]))
            j.finish(0)
            return 0
        err = _ensure_worktree(repo, target, wt)
        if err:
            j.line("worktree %s не создан:\n%s" % (wt, err))
            j.finish(1)
            return 1
        # отказ/сбой внутри работы: (код, строка); worktree убирается в
        # finally при любом исходе (включая прерывание) ДО finish() — сбой
        # удаления журналируется в самом finally (см. комментарий там)
        fail = None
        try:
            wt_ver = _worktree_schema_version(wt_module)
            if wt_ver is None:
                fail = (1, "не удалось прочитать SCHEMA_VERSION "
                        "из %s — конвейер не запускается" % wt_module)
            elif wt_ver != SCHEMA_VERSION:
                fail = (1, "модуль нужно переустановить из master "
                        "(схема %s -> %s) — конвейер не запускается"
                        % (SCHEMA_VERSION, wt_ver))
            else:
                env = dict(os.environ)
                # журнал в UTF-8 независимо от locale конвейера
                env["PYTHONIOENCODING"] = "utf-8"
                # унаследованная MDBX_SO_PATH пропускает шаг module-lib и
                # подмешивает load чужую библиотеку (биндинг — из master,
                # библиотека — нет); свой передачи переменной инструмент
                # не делает, шаг сборки сам смотрит её в своём окружении
                env.pop("MDBX_SO_PATH", None)
                # закрепление за базовым слоем: _effective_layer конвейера
                # берёт переменную окружения выше branch_current, поэтому
                # слой ветки, активный сейчас или активированный во время
                # скана, не перезаписывается картой master и скану не мешает
                env[ENV_LAYER] = PIPELINE_BASE_LAYER
                if j.fh() is not None:
                    j.line("конвейер запущен (run=%s), вывод в %s"
                           % (run_id, j.path))
                else:
                    j.line("конвейер запущен (run=%s), вывод в "
                           "stdout (журнал недоступен)" % run_id)
                # точка отсчёта хвоста — сразу перед запуском (строка
                # «запущен» уже в журнале): в хвост попадает только вывод
                # самого конвейера
                mark = j.pipeline_mark()
                rc = _pipeline(cmd, wt_module, j.fh(), env)
                if rc != 0:
                    # хвост, общий для ветвей «не завершался сам»: конвейер
                    # ревизию не записал — автоповтор на следующем старте
                    suffix = (" — ревизия не записана; повтор на следующем "
                              "старте сервера")
                    if rc < 0:
                        # негативный код wait() — группу убил сигнал
                        # (OOM-killer, внешний kill): конвейер не
                        # «завершался» сам
                        fail = (1, "конвейер завершён сигналом %d%s"
                                % (-rc, suffix))
                    elif rc == 124:
                        # лимит: _pipeline остановил группу процессов —
                        # конвейер не «завершался», и совет о переустановке
                        # модуля к таймауту не относится. Собственный код
                        # шага 124 от лимита неотличим — сегодня ни один
                        # шаг конвейера его не даёт
                        fail = (124, "конвейер остановлен по лимиту %s с%s"
                                % (PIPELINE_TIMEOUT_SECONDS, suffix))
                    elif 225 <= rc <= 255:
                        # убитый сигналом N шаг — wait-код −N, то есть
                        # SystemExit(-N) и выход конвейера с 256−N
                        # (SIGKILL — 247); собственный код шага из этого
                        # диапазона от сигнала неотличим — в тексте оба
                        # числа. Совет о переустановке модуля не по
                        # адресу — как у сигнала самому конвейеру
                        fail = (1, "шаг конвейера завершился кодом %d "
                                "(сигнал %d)%s" % (rc, 256 - rc, suffix))
                    else:
                        fail = (rc,
                                "конвейер завершился с кодом %s — ревизия не "
                                "записана; конвейер — scan_all.py целевой "
                                "ревизии, инструмент — установленный модуль: "
                                "если master новее установленного модуля, "
                                "переустановите модуль" % rc)
                    # хвост вывода конвейера — одним местом после выбора
                    # ветви: настоящий текст ошибки (трейсбек упавшего шага)
                    # остался в журнале, куда конвейер пишет свой вывод.
                    # Обрезка причины до ERROR_CAUSE_LIMIT в record_failure
                    # сохраняет начало (обёрточную фразу) и конец (последние
                    # строки, где обычно сама ошибка)
                    tail = j.pipeline_tail(mark)
                    if tail:
                        fail = (fail[0],
                                fail[1] + "\nпоследние строки вывода "
                                "конвейера:\n" + tail)
                else:
                    try:
                        # успех одной транзакцией: ревизия и очистка записи
                        # сбоя — устаревший сбой не должен пережить догнавшую
                        # его карту
                        _write_map_meta(db, revision=target,
                                        scanned_at=_now_utc(),
                                        error="", error_target="",
                                        error_at="")
                    except Exception as e:  # noqa: BLE001
                        # помощник ретраит BUSY сам (WRITE_BUSY_RETRIES);
                        # сюда попадает исчерпание его ретраев и прочие
                        # ошибки записи: конвейер тут ни при чём — повтор
                        # на следующем старте
                        fail = (1, "конвейер завершился успешно, "
                                "но записать ревизию не удалось (%r) — "
                                "повтор на следующем старте сервера" % e)
                    else:
                        # прогон завершён: флаг — сразу после успешной записи
                        # ревизии, чтобы ни один выход после неё (прерывание
                        # в окне удаления worktree, хвост прогона, отказ
                        # освобождения замка) не оставил записи сбоя за
                        # успехом — снимает её только следующий успешный
                        # скан, и ложной записи быть не должно
                        j.finished = True
                        j.line("карта догнана, записана ревизия %s" % target)
        except Exception as e:  # noqa: BLE001 — сбой прогона: журнал + код 1
            fail = (1, "сбой прогона: %r" % e)
        finally:
            r = _git(["worktree", "remove", "--force", wt], repo)
            if r.returncode != 0:
                # строка журнала — здесь, внутри finally: при прерывании
                # управление после finally уходит наружу, и отложенный
                # флаг, проверяемый снаружи, строки бы лишил. OSError не
                # роняет finally: собственную деградацию журнала _Journal.
                # line гасит сам, внешний перехват — для печати в stdout
                try:
                    j.line("временный worktree %s не удалён:\n%s"
                           % (wt, (r.stderr or "").strip()))
                except OSError:
                    pass
        if fail is not None:
            j.line(fail[1])
            j.finish(fail[0])
            return fail[0]
        j.finish(0)
        return 0
    except Exception as e:  # noqa: BLE001 — сбой до конвейера: журнал + код 1
        # цель могла быть уже определена (start хранит её публично) —
        # заполнитель «-» только если нет
        j.start(j.target or "-", recorded["revision"], "ошибка")
        j.line("%r" % e)
        j.finish(1)
        return 1
    except BaseException as e:  # noqa: BLE001 — прерывание, не «сбой»
        # карта осталась позади master: прерванный прогон тоже оставляет
        # запись сбоя (cg_generations видит её без журнала). Прогон,
        # завершённый к моменту прерывания, записи не оставляет — за
        # успехом ложного сбоя быть не должно: finished ставится и сразу
        # после успешной записи ревизии (окно удаления worktree до хвоста
        # покрыто), и в finish — в его начале для нулевого кода и после
        # попытки записи для ненулевого. Повторное прерывание во время
        # строки или записи (окно BUSY-ретраев записи) исходное не
        # подменяет — наружу идёт именно оно. Прерывание обязано
        # пробрасываться, как прежде, — finish() здесь не зовут: второй
        # хвост и подмена кода нежелательны
        if not j.finished:
            try:
                j.line("прогон прерван: %r" % e)
                j.record_failure()
            except BaseException:
                pass  # повторное прерывание гасим: наружу идёт исходное (raise ниже)
        raise


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", default=None,
                    help="корень репозитория libmdbx (иначе — записанный "
                         "в meta map_repo)")
    ap.add_argument("--db", default=None,
                    help="путь к живой БД (по умолчанию — дефолт сервера)")
    ap.add_argument("--backup", action="store_true",
                    help="конвейеру НЕ передаётся --skip-backup "
                         "(pin-бэкап перед replace)")
    ap.add_argument("--dry-run", action="store_true",
                    help="только выбор прогона CI и печать команды конвейера; "
                         "ничего не записывает и не создаёт")
    args = ap.parse_args(argv)

    # абсолютные пути при разборе аргументов: относительный --repo попал бы
    # в meta.map_repo как есть и разрешался от чужого cwd; замок от
    # относительного --db зависел бы от каталога запуска
    db = os.path.abspath(args.db or _default_db_path())
    if args.repo:
        args.repo = os.path.abspath(args.repo)

    # инструмент работает с базовым слоем: переменная слоя удаляется из
    # окружения до обращений к Store (чтение meta, запись ревизии), чтобы
    # унаследованная переменная не переключала слой этих операций — в
    # иерархии _effective_layer она выше branch_current. Конвейеру базовое
    # имя задаёт закрепление PIPELINE_BASE_LAYER. Имя переменной —
    # константа ENV_LAYER из mcp/store.py, не новый литерал.
    os.environ.pop(ENV_LAYER, None)

    j = _Journal(db, args.dry_run)
    try:
        recorded = _read_meta(db)
    except Exception as e:  # noqa: BLE001 — meta не читается: сообщить и выйти
        # запись сбоя не нужна: meta может не читаться потому, что база
        # ждёт recovery после краша писателя. Хранилище на запись не
        # открываем — почему: docs/ARCHITECTURE.md, «Контракт дурабилити»
        # (steady-sync и условия отката dxb_setup()); сервер запускает
        # инструмент раньше своего открытия
        j.start("-", "-", "ошибка чтения meta")
        j.line("%r" % e)
        j.finish(1, record_failure=False)
        return 1
    repo = (args.repo or recorded["repo"]).strip()
    if not repo:
        j.note(MSG_PREFIX + "репозиторий не задан (--repo) и не записан в meta"
               " — первый запуск делается вручную с --repo")
        j.finish(0, write=False)
        return 0
    # map_repo — конфигурация, а не результат скана: пишем до захвата
    # блокировки, чтобы намерение ручного запуска с новым --repo не пропало
    # молча при занятой блокировке (dry-run ничего не пишет). Путь
    # проверяется ДО записи: опечатка в --repo не попадает в map_repo —
    # иначе все автозапуски отказывали бы с «ошибка git», пока не перезаписан
    if not args.dry_run and args.repo and args.repo != recorded["repo"]:
        r = _git(["rev-parse", "--git-dir"], repo)
        if r.returncode != 0:
            return _abort(
                j, "-", recorded["revision"], "ошибка git",
                "--repo %s не репозиторий git (rev-parse --git-dir):\n%s"
                % (repo, (r.stderr or "").strip()), record_failure=False)
        try:
            _write_map_meta(db, repo=repo)
        except Exception as e:  # noqa: BLE001
            return _abort(j, "-", recorded["revision"], "ошибка записи map_repo",
                          "map_repo не записан: %r" % e, record_failure=False)
    if args.dry_run:
        # без замка: его захват создал бы файл, а dry-run ничего не создаёт
        return _decide(args, db, repo, recorded, j)
    lock_path = os.path.realpath(db) + LOCK_SUFFIX
    manual = bool(args.repo or args.backup)
    try:
        with _try_lock(lock_path) as got:
            if not got:
                holder = _lock_holder(lock_path)
                if manual:
                    # ручному запуску занятость молча возвращать нельзя:
                    # --repo/--backup не были бы применены; запись сбоя не
                    # нужна — скан не начинался, это отказ запуска
                    return _abort(
                        j, "-", recorded["revision"], "замок занят",
                        "скан уже идёт (замок занят: %s, держатель:"
                        " %s) — ручной запуск (--repo/--backup) отклонён"
                        % (lock_path, holder), record_failure=False)
                j.note(MSG_PREFIX + "скан уже идёт (замок занят: %s, держатель:"
                       " %s)" % (lock_path, holder))
                j.finish(0, write=False)
                return 0
            # решение — по мета, перечитанному уже под блокировкой: старт в
            # момент чужого завершения не даёт лишнего полного скана.
            # Чтение — под своим обработчиком: иначе его OSError попадает
            # в ветвь ошибки блокировки ниже, а record_failure там
            # открывает хранилище НА ЗАПИСЬ после отказа чтения — выбор
            # восстановления не за пользователем. Хранилище на запись не
            # открываем по той же причине, что и до замка
            # (docs/ARCHITECTURE.md)
            try:
                fresh = _read_meta(db)
            except Exception as e:  # noqa: BLE001 — meta не читается: сообщить и выйти
                return _abort(j, "-", recorded["revision"],
                              "ошибка чтения meta",
                              "meta не читается под замком: %r" % e,
                              record_failure=False)
            return _decide(args, db, repo, fresh, j)
    except OSError as e:
        # сбой самой блокировки — захват, запись держателя или
        # освобождение: без деградации — журнал + код; отказ ОСВОБОЖДЕНИЯ
        # после завершённого прогона (finish ставит finished) — не сбой
        # скана, записи сбоя за ним нет
        return _abort(j, "-", recorded["revision"], "ошибка блокировки",
                      "замок %s не доступен: %s" % (lock_path, e),
                      record_failure=not j.finished)


if __name__ == "__main__":
    sys.exit(main())
