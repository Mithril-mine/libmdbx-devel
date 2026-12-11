#!/usr/bin/env python3
"""scan_anchors.py — сбор явных якорей кода (Explicit Code Anchors).

Тег — комментарий, занимающий отдельную строку и содержащий ровно
`@anchor:` и слаг, непосредственно перед местом, на которое ссылаются.
Формы для C/C++:

    /* @anchor: wal-sync-barrier */
    // @anchor: wal-sync-barrier

Для Python, CMake, YAML, shell и make тег — решётка вместо скобок:
`# @anchor: wal-sync-barrier`.

Слаг: [a-z0-9-]+ (полное совпадение), уникален в репозитории. Док-комментарии
Doxygen (`/** ... */`, `/*! ... */`, `///`, `//!`) тег не принимают: строгий
Doxygen-аудит падает на неизвестной команде. Строка сразу после тега — то
самое место: непустая и не строка комментария; `line` якоря = номер этой
строки, `context` = она же, strip(), до 120 символов.
Отступ тега — отступ строки-места; исключение — строка, закрывающая блок
(`} else …`): там clang-format выравнивает отдельный комментарий по отступу
только что закрытого блока, на шаг глубже самой этой строки; сканеру отступ
безразличен, `make reformat` — нет.

Тегом считается только комментарий в начале строки: маркер в другом
положении (хвостовой комментарий после кода, строковый литерал) тегом не
является — ссылка на него падает ошибкой E_REF_UNKNOWN.

Ссылка — код-спан: `@anchor:` и сразу слаг, без пробела, внутри одних обратных
кавычек. При `--check` ссылки проверяются в документах (*.md) и в комментариях
исходников (те же файлы, что и для тегов). В C/C++ комментарием считается
блочный `/* … */` и строчный `// …` в любом месте строки — в том числе
комментарий после кода и внутри док-блока Doxygen; содержимое строковых и
символьных литералов комментарием не является, поэтому код-спан в литерале
или в коде ссылкой не считается. В hash-семействе комментарием считается
часть строки от первого `#` до конца (как для тегов); кавычки не учитываются:
`#` внутри строкового литерала делает хвост строки комментарием — известное
ограничение. Строковый и символьный литералы и строчный комментарий
продолжаются на следующую строку только при нечётном числе обратных слешей
в конце строки (склейка строк): чётное число — последний слеш уже
экранирован парой. Сырая строка лексится по своему завершителю `)delim"`
и может занимать несколько строк, кавычки внутри неё — обычные символы.

При `--check` гейт отказывает и ссылкам на номер строки — форме
`путь.расширение:N` с диапазоном, списком или тире после двоеточия
(E_LINE_REF; файл из списка исключений EXCLUDE_LINE_REF не проверяется).
Расширения — ровно множества сканера плюс `*.md`; гарды: абсолютные пути,
пути внутри URL и пути с сегментом-версией (`…/12.2.0/…`) не считаются.
Те же по смыслу ссылки других форм детектируются на тех же текстах
(документы и комментарии исходников, вне EXCLUDE_LINE_REF), каждое
семейство со своим именем: `function:number` — `функция:число` без
расширения файла (URL `//хост:порт` не считается); `bare:number` —
код-спан `:N`, `:N-M`, `:N,M`, наследующий файл от предыдущей ссылки;
`line:call` — `line N`, `lines N-M`, `(line N)` (регистр слова
не учитывается). По умолчанию находки
только печатаются после итоговой строки (отчёт «other line-reference
forms», счёт по каждому семейству и до 50 находок на семейство) — код
возврата и число ошибок не меняют; с `--strict-line-ref-forms` каждая
находка — ошибка E_LINE_REF_FORM. По-прежнему не видны: `lines ~N`,
форма с русским словом (`строки N–M`), форма с пробелом после двоеточия
(`файл.c: 12`) и путь с версионным хвостом без распознанного расширения
(`libfoo.so.1.2:3`) — ограничение до ручного прохода. Список исключений
задан относительно корня репозитория и рассчитан на запуск с корнем
по умолчанию (`--check .`), как в гейте.

Использование:
  scan_anchors.py [--root DIR] [--src DIR] [--exclude REL] [--out FILE]
                  [--no-out] [--check PATH] [--strict-line-ref-forms]
                  [--db PATH] [--layer LAYER] [--replace] [--quiet]
Пишет tools/artifacts/anchors.json (список якорей, как probes.json);
`--db` грузит якоря в хранилище (Store.anchor_batch). Код возврата:
0 — ошибок нет; 1 — есть ошибки тегов или ссылок (артефакт не пишется,
в БД не грузится); 2 — неверные аргументы, несуществующий корень.
"""

import argparse
import json
import os
import re
import sys

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
MODULE_DIR = os.path.dirname(TOOLS_DIR)
sys.path.insert(0, MODULE_DIR)
REPO_ROOT = os.path.dirname(os.path.dirname(MODULE_DIR))

C_EXTS = (".c", ".h", ".c++", ".h++", ".cc", ".cpp", ".cxx", ".hpp", ".hxx",
          ".hh", ".inc", ".inl")
HASH_EXTS = (".py", ".cmake", ".yml", ".yaml", ".sh", ".bash", ".mk")
HASH_NAMES = ("CMakeLists.txt", "GNUmakefile", "Makefile", "makefile")
# каталоги, пропускаемые всегда; плюс любой каталог, имя которого
# начинается с "@" (рабочие/временные деревья)
DEFAULT_EXCLUDES = (".git", ".skynet", ".zcode", "dist")

SLUG_RE = re.compile(r"[a-z0-9-]+")
CONTEXT_MAX = 120


def _trailing_backslashes(text: str) -> int:
    """Число обратных слешей в конце строки (нечётное — склейка строк)."""
    return len(text) - len(text.rstrip("\\"))

_C_BLOCK_TAG_RE = re.compile(r"^\s*/\*\s*@anchor:\s*([^\s*]+)\s*\*/\s*$")
_C_LINE_TAG_RE = re.compile(r"^\s*//\s*@anchor:\s*([^\s]+)\s*$")
_HASH_TAG_RE = re.compile(r"^\s*#\s*@anchor:\s*([^\s]+)\s*$")
_REF_RE = re.compile(r"`@anchor:([^`\s]+)`")
_RAW_STR_RE = re.compile(r'(?:u8|[uUL])?R"([^()\\\s]*)\(')

# ссылки «файл:строка»: расширения — ровно множества сканера плюс документы
# (один источник множества), длинные раньше коротких, чтобы `.c++` не
# съедался как `.c`; имена без расширения — отдельной альтернативой ПЕРЕД
# обобщённым путём (обобщённая ветка имена без расширения не матчит)
_LINE_REF_EXTS = sorted(set(C_EXTS) | set(HASH_EXTS) | {".md"},
                        key=len, reverse=True)
_LINE_REF_NAMES = tuple(re.escape(n) for n in HASH_NAMES)
# общий гард начала имени: позиция не внутри слова, пути и URL
# (`//хост:порт` отсечён слешем), не хвост идентификатора с точкой/долларом
_REF_LEFT_GUARD = "(?<![\\w@.$/])"
# единая грамматика числа/диапазона/списка после двоеточия — у всех форм
# ссылок «файл:строка», чтобы ветки не расходились (§8.3)
_NUMS_PAT = ("\\d+(?:\\s*,\\s*\\d+(?:\\s*(?:-|–|—|\\.\\.)\\s*\\d+)?"
             "|\\s*(?:-|–|—|\\.\\.)\\s*\\d+)*")
_LINE_REF_RE = re.compile(
    _REF_LEFT_GUARD
    + "(?P<path>"
    + "(?:" + "|".join(_LINE_REF_NAMES) + ")"
    + "|[A-Za-z0-9_][A-Za-z0-9_.+\\-/]*\\.(?:"
    + "|".join(re.escape(ext[1:]) for ext in _LINE_REF_EXTS)
    + ")"
    + "):"
    + "(?P<nums>" + _NUMS_PAT + ")")

# прочие формы ссылки на номер строки, которые _LINE_REF_RE не видит:
# каждое семейство — имя и регулярное выражение; по умолчанию находки идут
# в отчёт после итоговой строки, с --strict-line-ref-forms каждая —
# ошибка E_LINE_REF_FORM
_OTHER_LINE_REF_RES = (
    # `функция:число` без расширения файла; имя без точки, поэтому `path.ext:N`
    # не совпадает (и его хвост отсечён точкой в гарде — дважды не считается)
    ("function:number",
     re.compile(_REF_LEFT_GUARD + "[a-z_][A-Za-z0-9_]*:\\d+")),
    # код-спан `:N`, `:N-M`, `:N,M` — имя файла наследуется от предыдущей
    # ссылки; закрывающая кавычка обязательна (`:Nabc` — не ссылка).
    # Грамматика чисел здесь своя, с единственным разбором: общий
    # _NUMS_PAT даёт два пути на каждом «,N-M» сегменте (диапазон после
    # `,N` или `,N` и отдельный `-M`), и на незакрытой кавычке длинного
    # списка возврат растёт как 2^n — сканер и гейт подвисают
    ("bare:number",
     re.compile("`:(\\d+(?:\\s*(?:,|-|–|—|\\.\\.)\\s*\\d+)*)`")),
    # вызов строки: `line N`, `lines N-M`, скобки необязательны; слово
    # без учёта регистра («Line» с заглавной в начале предложения),
    # граница слова отсекает `deadline`/`baseline`
    ("line:call",
     re.compile("\\(?\\b(?i:lines?)\\s+(" + _NUMS_PAT + ")\\s*\\)?")),
)
# предел находок одного семейства в отчёте (счёт в заголовке — полный)
_REPORT_MAX = 50

# файлы, где ссылки «файл:строка» пока разрешены (исторический снимок,
# генерируемый экспорт хранилища): список только сокращается, мёртвая
# запись удаляется тестом-инвариантом
EXCLUDE_LINE_REF = frozenset((
    "docs/engineering/structure-review.md",
    "skynet/knowledge-map.md",
    "skynet/knowledge-records.yaml",
))


def family_of(filename: str) -> str:
    """Семейство файла: "c", "hash" или "" (файл не сканируется)."""
    if filename.endswith(C_EXTS):
        return "c"
    if filename.endswith(HASH_EXTS) or os.path.basename(filename) in HASH_NAMES:
        return "hash"
    return ""


def iter_source_files(roots: list, excludes: list):
    """Отсортированный обход roots: абсолютные пути сканируемых файлов.

    Пропускаются каталоги с именем из DEFAULT_EXCLUDES и с именем на "@",
    и всё, что лежит в excludes (абсолютные пути).
    """
    skip = {os.path.abspath(x) for x in excludes}

    def excluded(path: str) -> bool:
        ap = os.path.abspath(path)
        return any(ap == e or ap.startswith(e + os.sep) for e in skip)

    for root in sorted(roots):
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(
                d for d in dirnames
                if d not in DEFAULT_EXCLUDES and not d.startswith("@")
                and not excluded(os.path.join(dirpath, d)))
            for fname in sorted(filenames):
                if family_of(fname):
                    fpath = os.path.abspath(os.path.join(dirpath, fname))
                    if not excluded(fpath):
                        yield fpath


def _err(file: str, line: int, code: str, message: str) -> dict:
    return {"file": file, "line": line, "code": code, "message": message}


def _accept(anchors: list, errors: list, rel: str, lines: list, i: int,
            slug: str, leaders: tuple) -> None:
    """Кандидат-тег: слаг-проверка, строка сразу после тега — якорь."""
    if SLUG_RE.fullmatch(slug) is None:
        errors.append(_err(rel, i, "E_SLUG",
                           "слаг не соответствует [a-z0-9-]+"))
        return
    if i >= len(lines):
        errors.append(_err(rel, i, "E_GAP", "после тега нет строки"))
        return
    nxt = lines[i]  # i — 1-based номер тега → lines[i] — строка номер i+1
    if not nxt.strip() or nxt.strip().startswith(leaders):
        errors.append(_err(rel, i, "E_GAP",
                           "между тегом и местом пусто или комментарий"))
        return
    anchors.append({"slug": slug, "file": rel, "line": i + 1,
                    "context": nxt.strip()[:CONTEXT_MAX]})


def _lex_c(lines: list) -> tuple:
    """Единственный механизм отслеживания комментариев C/C++.

    Возвращает (doxy_open, segments). doxy_open[i] — открыт ли док-блок
    `/**`/`/*!` перед строкой i; блок открывает только строка, начинающаяся
    с `/**` или `/*!`, закрывает — первая строка, содержащая `*/`
    (грамматика тегов и док-блоков этим не меняется). segments — [(i, текст)]
    — все сегменты комментариев по строкам: блочные (в том числе док-блоки),
    строчные и комментарии после кода; содержимое строковых и символьных
    литералов, сырых строк и кода сегментом не считается. Строковый и
    символьный литералы и строчный комментарий продолжаются на следующую
    строку только при нечётном числе обратных слешей в конце строки
    (склейка строк): чётное число — последний слеш уже экранирован парой.
    Сырая строка лексится по своему завершителю `)delim"` и может занимать
    несколько строк.
    """
    doxy_block = False
    doxy_open = [False] * len(lines)
    segments = []
    state = "code"  # code | str | chr | block | raw
    raw_closer = ""
    line_cont = False
    for i, raw in enumerate(lines):
        doxy_open[i] = doxy_block
        s = raw.strip()
        if line_cont:
            # хвост строчного комментария, склеенного `\`-ом с предыдущей
            segments.append((i, raw))
            line_cont = _trailing_backslashes(raw) % 2 == 1
            continue
        if doxy_block:
            if "*/" in s:
                doxy_block = False
        elif s.startswith(("/**", "/*!")) and "*/" not in s:
            doxy_block = True
        seg = 0 if state == "block" else None
        ranges = []
        j = 0
        while j < len(raw):
            if state == "raw":
                end = raw.find(raw_closer, j)
                if end == -1:
                    j = len(raw)
                else:
                    state = "code"
                    j = end + len(raw_closer)
            elif state == "block":
                if raw[j:j + 2] == "*/":
                    state = "code"
                    ranges.append((seg, j + 2))
                    seg = None
                j += 1
            elif state in ("str", "chr"):
                if raw[j] == "\\":
                    j += 1
                elif raw[j] == ('"' if state == "str" else "'"):
                    state = "code"
                j += 1
            elif raw[j:j + 2] == "//":
                ranges.append((j, len(raw)))
                line_cont = _trailing_backslashes(raw) % 2 == 1
                break
            elif raw[j:j + 2] == "/*":
                state = "block"
                seg = j
                j += 1
            else:
                m = _RAW_STR_RE.match(raw, j)
                if m is not None and (j == 0 or not (raw[j - 1].isalnum()
                                                     or raw[j - 1] == "_")):
                    state = "raw"
                    raw_closer = ")" + m.group(1) + '"'
                    j = m.end()
                    continue
                if raw[j] == '"':
                    state = "str"
                elif raw[j] == "'":
                    state = "chr"
                j += 1
        if state in ("str", "chr") and _trailing_backslashes(raw) % 2 == 0:
            state = "code"
        if state == "block" and seg is not None:
            ranges.append((seg, len(raw)))
        segments.extend((i, raw[a:b]) for a, b in ranges)
    return doxy_open, segments


def _read_lines(fpath: str, rel: str, errors: list):
    """Строки файла; при ошибке чтения — None и E_IO в errors."""
    try:
        with open(fpath, encoding="utf-8", errors="replace") as fh:
            return fh.read().splitlines()
    except OSError as e:
        errors.append(_err(rel, 0, "E_IO", "файл не читается: %s" % e.strerror))
        return None


def _validate_references(rel: str, pairs: list, slugs: set) -> tuple:
    """Пары (номер строки, текст) → (errors, число проверенных ссылок)."""
    errors, checked = [], 0
    for i, text in pairs:
        for m in _REF_RE.finditer(text):
            checked += 1
            slug = m.group(1)
            if SLUG_RE.fullmatch(slug) is None:
                errors.append(_err(rel, i, "E_REF_FORM",
                                   "слаг ссылки не соответствует [a-z0-9-]+"))
            elif slug not in slugs:
                errors.append(_err(rel, i, "E_REF_UNKNOWN",
                                   "слаг не найден среди якорей"))
    return errors, checked


def _is_line_ref(text: str) -> bool:
    """Строка содержит ссылку «файл:строка» (с диапазоном/списком после
    двоеточия). Гарды: абсолютные пути и пути с сегментом-версией
    (`…/12.2.0/…`) не считаются — цитаты диагностики компилятора и логов."""
    for m in _LINE_REF_RE.finditer(text):
        path = m.group("path")
        if path.startswith("/") or re.search(r"/\d+(?:\.\d+)+/", path):
            continue
        return True
    return False


def _line_ref_errors(rel: str, pairs: list) -> list:
    """Ошибки E_LINE_REF по парам (номер строки, текст); файлы из
    EXCLUDE_LINE_REF не проверяются (список только сокращается)."""
    if rel in EXCLUDE_LINE_REF:
        return []
    return [_err(rel, i, "E_LINE_REF",
                 "ссылка на номер строки — назовите место якорем или "
                 "именем (AGENTS.md §8.7)")
            for i, text in pairs if _is_line_ref(text)]


def _other_line_ref_findings(rel: str, pairs: list) -> list:
    """Находки «прочих форм» ссылки на номер строки по парам (номер
    строки, текст): dicts с file/line/family/fragment; файлы из
    EXCLUDE_LINE_REF не проверяются, как у E_LINE_REF. По умолчанию это
    материал отчёта, с --strict-line-ref-forms — ошибки E_LINE_REF_FORM."""
    if rel in EXCLUDE_LINE_REF:
        return []
    found = []
    for i, text in pairs:
        for family, regex in _OTHER_LINE_REF_RES:
            for _ in regex.finditer(text):
                found.append({"file": rel, "line": i, "family": family,
                              "fragment": text.strip()[:CONTEXT_MAX]})
    return found


def _print_other_forms(findings: list) -> None:
    """Отчёт «прочих форм» после итоговой строки: счёт по каждому
    семейству и до _REPORT_MAX находок на семейство
    (`файл:строка: фрагмент`); код возврата и число ошибок не меняет."""
    if not findings:
        return
    order = [name for name, _ in _OTHER_LINE_REF_RES]
    by_family: dict = {}
    for f in findings:
        by_family.setdefault(f["family"], []).append(f)
    print("other line-reference forms (report only; --strict-line-ref-forms "
          "fails on them): %s" % ", ".join(
              "%s %d" % (name, len(by_family.get(name, []))) for name in order))
    for name in order:
        for f in by_family.get(name, [])[:_REPORT_MAX]:
            print("  %s %s:%d: %s"
                  % (name, f["file"], f["line"], f["fragment"]))


def _scan_c(lines: list, rel: str, doxy_open: list) -> tuple:
    anchors, errors = [], []
    for i, raw in enumerate(lines, 1):
        s = _REF_RE.sub("", raw.strip())
        if doxy_open[i - 1]:
            # док-комментарий Doxygen: тег не принимается в любой его строке
            if "@anchor:" in s:
                errors.append(_err(rel, i, "E_DOXYGEN",
                                   "тег в док-комментарии Doxygen"))
            continue
        if s.startswith(("/**", "/*!")):
            if "@anchor:" in s:
                errors.append(_err(rel, i, "E_DOXYGEN",
                                   "тег в док-комментарии Doxygen"))
            continue
        if s.startswith(("///", "//!")):
            if "@anchor:" in s:
                errors.append(_err(rel, i, "E_DOXYGEN",
                                   "тег в док-комментарии Doxygen"))
            continue
        if "@anchor:" not in s:
            continue
        # строки с маркером тега, не начавшиеся с комментария (код,
        # строковые литералы), тегом не считаются
        if s.startswith("/*"):
            m = _C_BLOCK_TAG_RE.match(raw.strip())
            if m is None:
                errors.append(_err(rel, i, "E_FORM",
                                   "тег не по форме блочного комментария"))
                continue
            _accept(anchors, errors, rel, lines, i, m.group(1), ("/*", "//"))
        elif s.startswith("//"):
            m = _C_LINE_TAG_RE.match(raw.strip())
            if m is None:
                errors.append(_err(rel, i, "E_FORM",
                                   "тег не по форме строчного комментария"))
                continue
            _accept(anchors, errors, rel, lines, i, m.group(1), ("/*", "//"))
    return anchors, errors


def _scan_hash(lines: list, rel: str) -> tuple:
    anchors, errors = [], []
    for i, raw in enumerate(lines, 1):
        s = raw.strip()
        if "@anchor:" not in s or not s.startswith("#"):
            continue
        m = _HASH_TAG_RE.match(s)
        if m is None:
            errors.append(_err(rel, i, "E_FORM",
                               "тег не по форме hash-комментария"))
            continue
        _accept(anchors, errors, rel, lines, i, m.group(1), ("#",))
    return anchors, errors


def scan_file(path: str, rel: str, comment_segments: list = None) -> tuple:
    """Разбор одного файла → (anchors, errors). Когда передан
    comment_segments, собранные сегменты комментариев файла попадают в этот
    список как (rel, [(номер строки, текст)]): файл лексится один раз, теги
    и проверка ссылок пользуются одним результатом."""
    errors = []
    lines = _read_lines(path, rel, errors)
    if lines is None:
        return [], errors
    if family_of(os.path.basename(path)) == "c":
        doxy_open, segments = _lex_c(lines)
        anchors, errors = _scan_c(lines, rel, doxy_open)
    else:
        # hash-семейство: комментарий — от первого `#` до конца строки;
        # кавычки не учитываются (см. docstring)
        segments = [(i, raw[raw.find("#"):])
                    for i, raw in enumerate(lines) if "#" in raw]
        anchors, errors = _scan_hash(lines, rel)
    if comment_segments is not None:
        comment_segments.append((rel, [(i + 1, t) for i, t in segments]))
    return anchors, errors


def scan(roots: list, excludes: list, root: str,
         comment_segments: list = None) -> tuple:
    """Обход roots → (anchors, errors); E_DUP у повторных слагов (дубликат
    в anchors не попадает), якоря отсортированы по (file, line)."""
    anchors, errors = [], []
    first: dict = {}
    for fpath in iter_source_files(roots, excludes):
        rel = os.path.relpath(fpath, root).replace(os.sep, "/")
        file_anchors, file_errors = scan_file(fpath, rel, comment_segments)
        errors.extend(file_errors)
        for a in file_anchors:
            seen = first.get(a["slug"])
            if seen is not None:
                errors.append(_err(a["file"], a["line"], "E_DUP",
                                   "слаг занят: %s:%d" % seen))
            else:
                first[a["slug"]] = (a["file"], a["line"])
                anchors.append(a)
    anchors.sort(key=lambda x: (x["file"], x["line"]))
    return anchors, errors


def _iter_doc_files(root: str):
    """Все *.md под корнем документов (корень может быть файлом)."""
    if os.path.isfile(root):
        if root.endswith(".md"):
            yield os.path.abspath(root)
        return
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames
                             if d not in DEFAULT_EXCLUDES
                             and not d.startswith("@"))
        for fname in sorted(filenames):
            if fname.endswith(".md"):
                yield os.path.abspath(os.path.join(dirpath, fname))


def check_references(doc_roots: list, slugs: set, root: str,
                     line_ref_out: list = None,
                     other_out: list = None) -> tuple:
    """Ссылки в документах (*.md под корнями; корень может быть файлом):
    (errors, число проверенных ссылок). Путь в ошибке — относительно root.
    Ссылки «файл:строка» накапливаются в line_ref_out, прочие формы —
    в other_out (если переданы)."""
    errors, checked = [], 0
    for doc_root in doc_roots:
        for fpath in _iter_doc_files(doc_root):
            rel = os.path.relpath(fpath, root).replace(os.sep, "/")
            doc_errors = []
            lines = _read_lines(fpath, rel, doc_errors)
            errors.extend(doc_errors)
            if lines is None:
                continue
            pairs = list(enumerate(lines, 1))
            file_errors, file_checked = _validate_references(rel, pairs, slugs)
            errors.extend(file_errors)
            checked += file_checked
            if line_ref_out is not None:
                line_ref_out.extend(_line_ref_errors(rel, pairs))
            if other_out is not None:
                other_out.extend(_other_line_ref_findings(rel, pairs))
    return errors, checked


def check_comment_references(file_segments: list, slugs: set,
                             line_ref_out: list = None,
                             other_out: list = None) -> tuple:
    """Ссылки в комментариях исходников из сегментов, собранных scan()
    (один лексинг на файл): (errors, число проверенных ссылок). Прочие
    формы ссылок накапливаются в other_out (если передан)."""
    errors, checked = [], 0
    for rel, pairs in file_segments:
        file_errors, file_checked = _validate_references(rel, pairs, slugs)
        errors.extend(file_errors)
        checked += file_checked
        if line_ref_out is not None:
            line_ref_out.extend(_line_ref_errors(rel, pairs))
        if other_out is not None:
            other_out.extend(_other_line_ref_findings(rel, pairs))
    return errors, checked


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="Сбор явных якорей кода (Explicit Code Anchors)")
    ap.add_argument("--root", default=REPO_ROOT,
                    help="база относительных путей (по умолчанию REPO_ROOT)")
    ap.add_argument("--src", action="append", default=None,
                    help="корень источников для тегов (повторяемый; "
                         "по умолчанию — сам --root)")
    ap.add_argument("--exclude", action="append", default=[], metavar="REL",
                    help="пропускаемый путь относительно --root (повторяемый)")
    ap.add_argument("--out",
                    default=os.path.join(TOOLS_DIR, "artifacts",
                                         "anchors.json"))
    ap.add_argument("--no-out", action="store_true",
                    help="не писать артефакт")
    ap.add_argument("--check", action="append", default=[], metavar="PATH",
                    help="корень проверки ссылок: документы и комментарии "
                         "исходников (повторяемый)")
    ap.add_argument("--strict-line-ref-forms", action="store_true",
                    help="прочие формы ссылок «файл:строка» (функция:число, "
                         "голое число, вызов строки) — ошибки E_LINE_REF_FORM; "
                         "без опции — только отчёт")
    ap.add_argument("--db", default=None,
                    help="если задан — загрузить якоря в хранилище "
                         "(anchor_batch)")
    ap.add_argument("--layer", default="",
                    help="слой ветки (см. docs/BRANCHES.md); пустой — активная")
    ap.add_argument("--replace", action="store_true",
                    help="пакет полон: якоря слоя, чьих слагов нет в пакете, "
                         "удаляются")
    ap.add_argument("--quiet", action="store_true",
                    help="без списка якорей (ошибки, итоговая строка и "
                         "отчёт прочих форм остаются)")
    args = ap.parse_args(argv)

    roots = args.src or [args.root]
    for r in roots + args.check:
        if not os.path.exists(r):
            sys.stderr.write("корень не найден: %s\n" % r)
            return 2
    excludes = [os.path.join(args.root, e) for e in args.exclude]
    comment_segments = [] if args.check else None
    line_ref_out = [] if args.check else None
    other_out = [] if args.check else None
    anchors, errors = scan(roots, excludes, args.root, comment_segments)
    references = 0
    if args.check:
        slugs = {a["slug"] for a in anchors}
        ref_errors, references = check_references(
            args.check, slugs, args.root, line_ref_out, other_out)
        errors.extend(ref_errors)
        cmt_errors, cmt_refs = check_comment_references(
            comment_segments, slugs, line_ref_out, other_out)
        errors.extend(cmt_errors)
        references += cmt_refs
        # E_LINE_REF печатаются после ошибок E_REF_*; прочие формы — за
        # ними: без опции отчётом, с --strict-line-ref-forms ошибками
        errors.extend(line_ref_out)
        if args.strict_line_ref_forms:
            errors.extend(
                _err(f["file"], f["line"], "E_LINE_REF_FORM",
                     "прочая форма ссылки на номер строки (%s) — назовите "
                     "место якорем или именем (AGENTS.md §8.7)" % f["family"])
                for f in other_out)
    if not args.quiet:
        for a in anchors:
            print("%s:%d: anchor: %s" % (a["file"], a["line"], a["slug"]))
    for e in errors:
        print("%s:%d: %s: %s" % (e["file"], e["line"], e["code"],
                                 e["message"]))
    print(json.dumps({"anchors": len(anchors),
                      "files": len({a["file"] for a in anchors}),
                      "references": references,
                      "errors": len(errors)}, ensure_ascii=False))
    if args.check and not args.strict_line_ref_forms:
        _print_other_forms(other_out)
    if errors:
        return 1
    if not args.no_out:
        os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as fh:
            json.dump(anchors, fh, ensure_ascii=False, indent=1)
        if not args.quiet:
            print("written:", args.out)
    if args.db:
        from mcp import Store  # noqa: PLC0415
        with Store(args.db) as store:
            r = store.anchor_batch(anchors, layer=args.layer,
                                   replace=args.replace)
            print("anchor_batch:", r)
    return 0


if __name__ == "__main__":
    sys.exit(main())
