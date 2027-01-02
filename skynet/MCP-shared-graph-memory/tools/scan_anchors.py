#!/usr/bin/env python3
"""scan_anchors.py — сбор явных якорей кода (Explicit Code Anchors).

Тег — комментарий, занимающий отдельную строку и содержащий ровно
`@anchor:` и слаг, непосредственно перед местом, на которое ссылаются.
Формы для C/C++:

    /* @anchor: wal-sync-barrier */
    // @anchor: wal-sync-barrier

Для Python, CMake, YAML, shell и make тег — решётка вместо скобок:
`# @anchor: wal-sync-barrier`.

Слаг: [a-z0-9-]+ (полное совпадение), уникален в репозитории.
Док-комментарии Doxygen (`/** ... */`, `/*! ... */`, `///`, `//!`) тег не
принимают: строгий Doxygen-аудит падает на неизвестной команде. Строка
сразу после тега — то самое место: непустая и не строка комментария;
`line` якоря = номер этой строки, `context` = она же, strip(), до 120
символов. Отступ тега — отступ строки-места; исключение — строка,
закрывающая блок (`} else …`): там clang-format выравнивает отдельный
комментарий по отступу только что закрытого блока, на шаг глубже самой
этой строки; сканеру отступ безразличен, `make reformat` — нет.

Тегом считается только комментарий в начале строки: маркер в другом
положении (хвостовой комментарий после кода, строковый литерал) тегом не
является — ссылка на него падает ошибкой E_REF_UNKNOWN.

Ссылка — код-спан: `@anchor:` и сразу слаг, без пробела, внутри одних
обратных кавычек. При `--check` ссылки проверяются в документах (*.md) и в
комментариях исходников (те же файлы, что и для тегов). В C/C++
комментарием считается блочный `/* … */` и строчный `// …` в любом месте
строки — в том числе комментарий после кода и внутри док-блока Doxygen;
содержимое строковых и символьных литералов комментарием не является,
поэтому код-спан в литерале или в коде ссылкой не считается. В
hash-семействе комментарием считается часть строки от первого `#` до конца
(как для тегов); кавычки не учитываются: `#` внутри строкового литерала
делает хвост строки комментарием — известное ограничение. Строковый и
символьный литералы и строчный комментарий продолжаются на следующую
строку только при нечётном числе обратных слешей в конце строки (склейка
строк): чётное число — последний слеш уже экранирован парой. Сырая строка
лексится по своему завершителю `)delim"` и может занимать несколько строк,
кавычки внутри неё — обычные символы.

При `--check` гейт отказывает и ссылкам на номер строки — форме
`путь.расширение:N` с диапазоном, списком или тире после двоеточия, а
также код-спану `:N`, `:N-M`, `:N,M`, наследующему файл от предыдущей
ссылки, — тем же кодом E_LINE_REF (файл из списка исключений
EXCLUDE_LINE_REF не проверяется). Расширения — ровно множества сканера
плюс `*.md`; гарды: абсолютные пути, пути внутри URL и пути с
сегментом-версией (`…/12.2.0/…`) не считаются. Другие формы той же ссылки
— «функция:число», «line N» — гейт не видит: в дереве они совпадают с 25
местами, которые не ссылки (цитаты вывода библиотеки, учебные примеры,
«имя:значение»), а проверка, сообщающая не-ссылки, обесценивает гейт.
Список исключений задан относительно корня репозитория и рассчитан на
запуск с корнем по умолчанию (`--check .`), как в гейте.

Обход ограничен файлами, отслеживаемыми git: для корня обхода вызывается
`git ls-files` (индекс = отслеживаемое + staged, свежий `git add` виден),
и сканируются или проверяются только файлы из его выдачи — локальные
заметки, сборочные каталоги и чужие рабочие деревья ошибок не порождают.
Если git недоступен или корень — не репозиторий, обход молча возвращается к
полному проходу каталога; ошибка git или таймаут (`GIT_LS_FILES_TIMEOUT`) —
одна строка на stderr, обход также без фильтра отслеживаемого. Подмодуль в
выдаче `ls-files` — одна запись: его исходники не сканируются (исходники C
живут в верхнем дереве репозитория). Вывод — якоря, ошибки, итоговая строка
— всегда в UTF-8: stdout и stderr перенастраиваются, когда поток умеет
`reconfigure` (redirect на Windows с локальной кодовой страницей иначе
падает на кириллице и тире).

В документах (`*.md`) тег — HTML-комментарий на отдельной строке
непосредственно перед местом: `<!-- @anchor: wal-sync-barrier -->`;
рендереры глотают HTML-комментарии, тег невидим на странице. Теги
документов собираются каждым запуском, не только при `--check`: артефакт
и загрузка `--db` полны, `--replace` обычного запуска не вычищает якоря
документов; проверка ссылок остаётся при `--check`. Обход документов
берёт только обычные файлы и каждый физический файл один раз:
символическая ссылка (GIGACODE.md — ссылка на AGENTS.md) и повтор
реального пути пропускаются, слаги не задваиваются. Блоки кода тегов
не несут: ограждённый блок — от строки на три и более backtick/tilde
(отступ до трёх пробелов) до закрывающей ограды того же знака той же или
большей длины с отступом до трёх пробелов — и строки с отступом от
четырёх пробелов или за табуляцией. Ограда принадлежит своему
контейнеру — глубине цепочки маркеров цитаты: более глубокая цепочка —
содержимое, менее глубокая кончает цитату и снимает ограду, равная —
тело строки; ограда открывается и за маркером элемента списка
(неупорядоченным и упорядоченным), и закрывается с отступом содержимого
этого элемента; ограда элемента списка кончается там, где кончается его
элемент — на строке с отступом меньше содержимого элемента; отступления от
правила оград названы ниже, перед «Использование». В исходных семействах
до распознавания тега убирается код-спан ссылки, в документах Markdown —
каждый код-спан строки. `--exclude` действует на обход тегов — исходников
и документов.

При `--check` гейт отказывает и ссылке на раздел документа по номеру — кодом
E_SECTION_REF. Грамматика одна для всех форм и перечислена здесь один раз:
путь — необязательное ведущее `./`, затем имя файла с расширением `.md`,
перед ним — сегменты `..` хвоста markdown-ссылки; между путём и знаком
раздела — необязательная закрывающая кавычка (` ' » ") и пунктуация —
пробелы, круглая и квадратная скобки, запятая, точка с запятой, двоеточие,
тире (дефис, эн-даш, эм-даш), звёздочка и подчёркивание выделения; число —
точечное, ряд чисел продолжается диапазоном или списком с разделителями
«запятая, точка с запятой, тире (дефис, эн-даш, эм-даш), ..», перед каждым
следующим числом знак повторять не обязательно. Правого гарда нет: точечная
группа жадная, `§8.3` даёт одно совпадение 8.3, точка предложения не
съедается. Гарды те же, что у «файл:строка»: пути с сегментом-версией не
считаются (абсолютный путь отсекён гардом начала имени); голый знак без
документа и обращённый порядок («§2 of cursor-mechanics.md») гейт не видит:
голый знак не аттрибутируем, а проверка, сообщающая не-ссылки, обесценивает
гейт. Файл из списка исключений EXCLUDE_SECTION_REF освобождён только от
ссылок на другие документы — новая ссылка на руководство (AGENTS.md,
tests/AGENTS.md) проверяется в нём так же; список только сокращается,
мёртвая запись удаляется тестом-инвариантом. Сгенерированные экспорты
хранилища GENERATED_SECTION_REF исключены целиком и навсегда: файл
перезаписывается экспортом, ссылки в нём не мигрируют. Многочисленная ссылка
(«§5, §7») — одно совпадение на весь ряд чисел; миграция заменяет весь ряд
одной правкой: после частичной замены остаток теряет смежный путь
(якорь-спан рвёт смежность пути, хвоста и знака) и гейтом больше не виден.
Запрет видит и ограждённые блоки кода документов: механизма исключения у
правила нет — пример запрещённой формы не пишется ни в одном проверяемом
тексте.

Гейт не видит и потому не мигрирует сам: файлы типов, которые он не
сканирует (`.gitignore` и прочие вне исходных семейств и документов);
знак раздела вне комментария — в док-строке или строковом литерале Python;
обращённый порядок («§9 процедуры»); голый знак, в том числе
после уже переведённой ссылки на той же строке; знак и документ,
разнесённые переносом строки. Такие места переводятся на якорь руками.

Известные пробелы правил оград и отступа — в дереве таких документов нет,
записаны с примерами и условием приёмки исправления:
https://github.com/Mithril-mine/libmdbx-devel/issues/909
Теги документов сканер собирает с запроса 905: это пробелы его правил, а
не потеря прежде верных вердиктов. Ограда, открытая на строке элемента
списка внутри цитаты или за цитатой за маркером элемента, даёт ложный
E_FORM на строке с тегом внутри блока; ограда, открытая на отступе
содержимого элемента без маркера на своей строке, глотает настоящий якорь
за элементом и тег в цитате за ним; тег в цитате не помечается за
элементом, чья первая строка открыла ограду; строка, закрывающая ограду
элемента своим отступом, не проверяется как новый открыватель — тег за
ней даёт ложный E_GAP, ложный E_FORM или ложный якорь; тег на четырёх и
более столбцах от начала строки внутри элемента списка не собирается —
правило отступа считает от начала строки, CommonMark — от содержимого
элемента. Исправление не должно менять вердикты, верные сейчас, — оно
проверяется дифференциальным прогоном против текущего сканера по
сгенерированным документам и по дереву.

При `--check` гейт проверяет и указатели на файлы репозитория.
Относительные markdown-ссылки инлайн-формы (`[текст](цель)`; ссылочные
`[текст][ref]` и `[ref]: цель` гейтом не видны) документов из LINK_SCOPE:
цель должна существовать в репозитории относительно каталога документа —
иначе E_LINK_DEAD, и имя цели сверяется с фактическим с точностью до
байта, каждый компонент пути ниже корня: на нечувствительной к регистру
ФС (macOS CI, Windows) exists() отвечает и для цели в другом регистре,
и гейт дал бы ложный пропуск там, где Linux видит мёртвую ссылку, а
`os.listdir` каталога возвращает реальные имена — проверка одного лишь
последнего имени пропустила бы не тот регистр на уровень выше (кэш на каталог).
Не проверяются формы, которые ни с чем не путаются, но
ссылкой на файл не являются (цели-фрагменты `#…`, внешние со схемой,
абсолютные, с заголовком или незакрытой скобкой в пути), содержимое
инлайн код-спанов, HTML-комментариев `<!-- … -->` и ограждённых блоков
кода — ограждение закрывает ран того же символа не меньшей длины, чем
открывшее (` внутри ```` не закрывает), отступ ограждения — до трёх
пробелов без табуляции (строка ограды с большим отступом — литерал), —
а пары (файл, цель) из
EXCLUDE_LINK_DEAD пропускаются — их место решает владелец, список
только сокращается; skills/** и docs/{en,ru} вне LINK_SCOPE, причина —
у комментария LINK_SCOPE.
Пути `docs/**` и `skynet/**` с расширением из множества сканера (один
источник с E_LINE_REF) в комментариях `src/**` и верхнего уровня `tests/`
(`*.h`, `*.c`) должны существовать — иначе E_PATH_DEAD; гард начала
отсекает пути внутри URL, содержимое литералов комментарием не является.

Использование:
  scan_anchors.py [--root DIR] [--src DIR] [--exclude REL] [--out FILE]
                  [--no-out] [--check PATH]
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
import subprocess
import sys
import urllib.parse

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
# таймаут выдачи `git ls-files`: рабочий репозиторий отвечает за секунды
GIT_LS_FILES_TIMEOUT = 30


def _trailing_backslashes(text: str) -> int:
    """Число обратных слешей в конце строки (нечётное — склейка строк)."""
    return len(text) - len(text.rstrip("\\"))

_C_BLOCK_TAG_RE = re.compile(r"^\s*/\*\s*@anchor:\s*([^\s*]+)\s*\*/\s*$")
_C_LINE_TAG_RE = re.compile(r"^\s*//\s*@anchor:\s*([^\s]+)\s*$")
_HASH_TAG_RE = re.compile(r"^\s*#\s*@anchor:\s*([^\s]+)\s*$")
_MD_TAG_RE = re.compile(r"^<!--\s*@anchor:\s*([^\s>]+)\s*-->\s*$")
_REF_RE = re.compile(r"`@anchor:([^`\s]+)`")
_RAW_STR_RE = re.compile(r'(?:u8|[uUL])?R"([^()\\\s]*)\(')

# ссылки «файл:строка»: расширения — ровно множества сканера плюс документы
# (один источник множества), длинные раньше коротких, чтобы `.c++` не
# съедался как `.c`; имена без расширения — отдельной альтернативой ПЕРЕД
# обобщённым путём (обобщённая ветка имена без расширения не матчит)
_LINE_REF_EXTS = sorted(set(C_EXTS) | set(HASH_EXTS) | {".md"},
                        key=len, reverse=True)
# расширения единым чередованием — один источник для _LINE_REF_RE и
# _DOC_PATH_RE (code-style-codex.md, "Correctness: units, word width,
# alignment");
# длинные раньше коротких, чтобы `.c++` не съедался как `.c` — даёт
# sorted() выше
_EXTS_ALT = "|".join(re.escape(ext[1:]) for ext in _LINE_REF_EXTS)
_LINE_REF_NAMES = tuple(re.escape(n) for n in HASH_NAMES)
# общий гард начала имени: позиция не внутри слова, пути и URL
# (`//хост:порт` отсечён слешем), не хвост идентификатора с точкой/долларом
_REF_LEFT_GUARD = "(?<![\\w@.$/])"
# тело сегмента пути — один источник для _LINE_REF_RE, _SECTION_PATH_PAT и
# _DOC_PATH_RE (code-style-codex.md, "Compactness and clarity": ни одной
# второй копии)
_PATH_BODY = "[A-Za-z0-9_][A-Za-z0-9_.+\\-/]*"
# единая грамматика числа/диапазона/списка после двоеточия — у всех форм
# ссылок «файл:строка», чтобы ветки не расходились (code-style-codex.md,
# "Correctness: units, word width, alignment")
_NUMS_PAT = ("\\d+(?:\\s*,\\s*\\d+(?:\\s*(?:-|–|—|\\.\\.)\\s*\\d+)?"
             "|\\s*(?:-|–|—|\\.\\.)\\s*\\d+)*")
_LINE_REF_RE = re.compile(
    _REF_LEFT_GUARD
    + "(?P<path>"
    + "(?:" + "|".join(_LINE_REF_NAMES) + ")"
    + "|" + _PATH_BODY + "\\.(?:"
    + _EXTS_ALT
    + ")"
    + "):"
    + "(?P<nums>" + _NUMS_PAT + ")")

# та же ссылка без имени файла: код-спан `:N`, `:N-M`, `:N,M` — файл
# наследуется от предыдущей ссылки; та же ошибка E_LINE_REF. Грамматика
# чисел здесь своя, с единственным разбором: общий _NUMS_PAT даёт два
# пути на каждом «,N-M» сегменте (диапазон после `,N` или `,N` и
# отдельный `-M`), и на незакрытой кавычке длинного списка возврат
# растёт как 2^n — сканер и гейт подвисают
_BARE_LINE_REF_RE = re.compile(
    "`:(\\d+(?:\\s*(?:,|-|–|—|\\.\\.)\\s*\\d+)*)`")

# ссылки «документ.md §N»: грамматика одна для всех форм, перечислена в
# докстринге модуля, — здесь только сборка выражения: тот же гард начала
# имени, что у «файл:строка»; правого гарда нет — точечная группа жадная,
# `§8.3` даёт одно совпадение 8.3 и точка предложения не съедается
_SECTION_PATH_PAT = "(?:\\./)?(?:\\.\\./)*" + _PATH_BODY + "\\.md"
_SECTION_TAIL_PAT = "[`'»\"]?[\\s\\)\\],(:\\-–—;*_]*"
_SECTION_NUM_PAT = ("\\d+(?:\\.\\d+)*(?:\\s*(?:,|;|-|–|—|\\.\\.)"
                    "\\s*§?\\d+(?:\\.\\d+)*)*")
_SECTION_REF_RE = re.compile(
    _REF_LEFT_GUARD
    + "(?P<path>" + _SECTION_PATH_PAT + ")"
    + _SECTION_TAIL_PAT
    + "§\\s*(?P<num>" + _SECTION_NUM_PAT + ")")

# два руководства и их символьный двойник: ссылки на них гейт проверяет
# и в файлах списка исключений (освобождение списка — только от других
# документов)
GUIDELINE_FILES = ("AGENTS.md", "tests/AGENTS.md", "GIGACODE.md")

# markdown-ссылка: цель — всё до первой закрывающей скобки, разбор в
# Python (единственный квантификатор — возврата, растущего как 2^n, нет)
_MD_LINK_RE = re.compile(r"!?\[[^\[\]]*\]\(([^)]*)\)")

# ограждение блока кода: ран из 3+ одинаковых символов (` или ~) в начале
# строки; закрывает ограждение ран того же символа не меньшей длины, чем
# открывшее (` внутри ```` не закрывает — вложенное ограждение)
_FENCE_RE = re.compile(r"^(`{3,}|~{3,})")
# ран бэктиков инлайн код-спана (строчный разбор — _strip_code_spans)
_CODE_RUN_RE = re.compile(r"`+")
# цепочка маркеров блок-цитаты после отступа до трёх пробелов; хвост после
# последнего маркера съедает и отступ содержимого элемента списка за цитатой
# ("> - ```"), поэтому при суждении ограды один пробел хвоста считается
# маркером, остальные возвращаются в строку (_scan_md) — отступы всех строк
# оказываются в одних координатах
_MD_CHAIN_RE = re.compile(r"(?:>[ \t]*)*")
# маркер элемента списка (неупорядоченного и упорядоченного) с хвостом из
# пробельных
_MD_ITEM_RE = re.compile(r"(?:[-*+]|\d{1,9}[.)])[ \t]+")
# ограждение с info-строкой: ран и всё после него
_MD_RUN_RE = re.compile(r"(`{3,}|~{3,})(.*)$")
# HTML-комментарий разбирается строковым поиском (find "<!--"/"-->"), не
# regex-ом: шаблон `<!--.*?-->` похож на HTML-фильтр и обходится
# (CodeQL "Bad HTML filtering regexp"), а строковый проход и линеен

# путь к файлу репозитория (docs/**, skynet/**) в комментарии исходника:
# расширения — ровно множество сканера (один источник с _LINE_REF_RE), в
# множестве нет .html страниц сайта и порождаемых документов; гард начала
# отсекает пути внутри URL (`…/master/docs/32-bit-abi.md`), lookahead
# после расширения — усечённое совпадение: продолжение имени файла
# отсечено вместе с буквенно-цифровыми (`…index.html` не ловится
# как «…index.h», `…real.md_old` — как «…real.md»); точка после
# расширения не отсечена — на дереве это конец предложения
# (замер: «…probe-bus.md.» ×2), отсечение дало бы пропуск живого пути
_DOC_PATH_RE = re.compile(
    _REF_LEFT_GUARD
    + "((?:docs|skynet)/" + _PATH_BODY + "\\.(?:"
    + _EXTS_ALT + "))(?![A-Za-z0-9_])")

# схема внешней цели markdown-ссылки (https://, mailto:, …): буква и не
# менее одного символа класса — схема короче двух символов (CommonMark)
# схемой не считается, цель вида `c:имя.md` остаётся относительной
_SCHEME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9+.\-]+:")

# файлы, где ссылки «файл:строка» пока разрешены (исторический снимок,
# генерируемый экспорт хранилища): список только сокращается, мёртвая
# запись удаляется тестом-инвариантом
EXCLUDE_LINE_REF = frozenset((
    "skynet/knowledge-map.md",
    "skynet/knowledge-records.yaml",
    "skynet/knowledge-adr.yaml",
))

# файлы, где ссылки «документ.md §N» пока разрешены; наполняется механически
# — тем же выражением, которым гейт проверяет (см. docstring модуля), поэтому
# мёртвая запись невозможна у механического наполнения, а у ручной правки
# ловится тестом-инвариантом; список только сокращается
EXCLUDE_SECTION_REF = frozenset((
    ".github/workflows/ci-run.yml",
    "AGENTS.md",
    "docs/docsite/base.yml",
    "docs/engineering/backlog.md",
    "docs/engineering/build.md",
    "docs/engineering/ci-orchestrator-requirements.md",
    "docs/engineering/cxx-api.md",
    "docs/engineering/debugging-methodology.md",
    "docs/engineering/module-interfaces.md",
    "docs/engineering/module-lock-matrix.md",
    "docs/engineering/probe-bus.md",
    "docs/engineering/roadmap.md",
    "docs/engineering/subsystem-map.md",
    "docs/engineering/systemtap-reference.md",
    "docs/engineering/test-durability-strategy.md",
    "docs/engineering/test-scenarios.md",
    "docs/engineering/testing-codex.md",
    "docs/engineering/testing-infra-v3.md",
    "docs/engineering/verification-state.md",
    "docs/engineering/workflows.md",
    "skills/cpp/modern-cpp-en/SKILL.md",
    "skills/refactor/SKILL.md",
    "skills/refactor/references/catalog-api.md",
    "skills/refactor/references/catalog-architecture.md",
    "skills/refactor/references/catalog-organizing.md",
    "skills/refactor/references/catalog-simplifying.md",
    "skills/refactor/references/process.md",
    "skills/refactor/references/smells.md",
    "skills/superpowers/executing-plans/SKILL.md",
    "skills/superpowers/verification-before-completion/SKILL.md",
    "skills/superpowers/writing-plans/SKILL.md",
    "skynet/MCP-shared-graph-memory/docs/CODEGRAPH.md",
    "skynet/MCP-shared-graph-memory/mcp/store.py",
    "src/cursor-mut.c",
    "src/cursor-seek.c",
    "tests/CMakeLists.txt",
    "tests/ut/cursor/cut-txn-error-probes.c++",
    "tests/ut/cursor/delete_after_tail.c++",
    "tests/ut/cursor/delete_range_contracts.c++",
    "tests/ut/issues/deferred-shrink-converge-gh0173.c++",
    "tests/ut/issues/next-multiple-fresh-gh0687.c++",
    "tests/ut/issues/resize-with-reader-gh0154.c++",
))

# сгенерированные экспорты хранилища: файл перезаписывается экспортом,
# ссылки в нём не мигрируют — исключены навсегда, тестом-инвариантом
# не проверяются
GENERATED_SECTION_REF = frozenset((
    "skynet/knowledge-map.md",
    "skynet/knowledge-records.yaml",
    "skynet/knowledge-adr.yaml",
))

# документы, относительные markdown-ссылки которых проверяет гейт
# (E_LINK_DEAD): фиксированный набор, цели — файлы и каталоги репозитория.
# docs/{en,ru} вне набора: публикуемые деревья docsite — их ссылки
# собираются при сборке сайта (цели examples/** и порождаемый Doxygen
# вывод api/**), на замере сканера это 396 мёртвых ссылок, перенацеливание
# решает владелец. skills/** вне набора: включение SKILL.md/README.md
# даёт на дереве шесть мёртвых ссылок сверх чинимых этим изменением
# (architecture.md ×3 → docs/{en,ru}/deep-dive/architecture.md по
# истории, test-coverage.md ×2 и references/approach-bank.md без
# преемника) — перенацеливание решает владелец, а не гейт. Остальные
# деревья чисты на замере сканера и проверяются: docs/README.md,
# docs/changelog-history, docs/docsite, skynet/**. docs/textbook вне
# набора: сегодня без .md — проверять нечего; появление страниц —
# предмет ревью.
LINK_SCOPE = ("README.md", "AGENTS.md", "tests/AGENTS.md", "docs/engineering",
              "docs/README.md", "docs/changelog-history", "docs/docsite",
              "skynet")

# ссылки, чьё место решает владелец: цель не существует, а её преемник не
# прослеживается по истории git (документ удалён без преемника, не
# написан либо существует лишь на невлитой ветке); пара (файл документа,
# цель как написано), список только сокращается, мёртвая запись удаляется
# тестом-инвариантом. Индекс больше не называет пять документов ссылкой
# — docs/engineering/README.md именует их без цели: techdebt.md, test-coverage.md и
# coverage-pilot-inventory.md удалены, sourcecraft/README.md и
# skynet-protocol.md нет в этом дереве — живут на невлитой ветке skynet;
# последние две живые ссылки на такие цели убраны из документов 2026-12-25 (workflows.md, debugging-methodology.md); список пуст
EXCLUDE_LINK_DEAD = frozenset()


def family_of(filename: str) -> str:
    """Семейство файла: "c", "hash" или "" (файл не сканируется)."""
    if filename.endswith(C_EXTS):
        return "c"
    if filename.endswith(HASH_EXTS) or os.path.basename(filename) in HASH_NAMES:
        return "hash"
    return ""


def _tracked_files(root: str):
    """Множество отслеживаемых git файлов корня (абсолютные пути) — выдача
    `git ls-files`; None, если git недоступен, завершился ошибкой или корень
    вне репозитория (обход без фильтра, как до ограничения отслеживаемым).
    Индекс = отслеживаемое + staged. Подмодуль — одна запись выдачи, его
    исходники фильтром отсекаются (см. docstring модуля). Вне репозитория
    отказ молчалив; ошибка git или таймаут — одна строка на stderr."""
    try:
        proc = subprocess.run(
            ["git", "-C", root, "ls-files", "-z"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True,
            timeout=GIT_LS_FILES_TIMEOUT,
            env={**os.environ, "LC_ALL": "C"})
    except subprocess.TimeoutExpired:
        sys.stderr.write("git ls-files не завершился за %d с — обход без "
                         "фильтра отслеживаемого: %s\n"
                         % (GIT_LS_FILES_TIMEOUT, root))
        return None
    except subprocess.SubprocessError as e:
        # корень вне репозитория — обычный случай, молча; ошибка git — строка
        if isinstance(e, subprocess.CalledProcessError) and not (
                e.stderr and b"not a git repository" in e.stderr):
            code = e.returncode
            sys.stderr.write("git ls-files завершился с ошибкой (%s) — обход "
                             "без фильтра отслеживаемого: %s\n" % (code, root))
        return None
    except OSError:
        return None
    tracked = set()
    for rel in proc.stdout.split(b"\0"):
        if rel:
            tracked.add(os.path.abspath(os.path.join(root, os.fsdecode(rel))))
    return tracked


def _excluded_by(excludes: list):
    """Предикат «путь лежит под одним из исключений» (абсолютные пути);
    один механизм для обхода исходников и обхода документов."""
    skip = {os.path.abspath(x) for x in excludes}

    def excluded(path: str) -> bool:
        ap = os.path.abspath(path)
        return any(ap == e or ap.startswith(e + os.sep) for e in skip)

    return excluded


def iter_source_files(roots: list, excludes: list):
    """Отсортированный обход roots: абсолютные пути сканируемых файлов.

    Пропускаются каталоги с именем из DEFAULT_EXCLUDES и с именем на "@",
    и всё, что лежит в excludes (абсолютные пути). Внутри репозитория обход
    ограничен выдачей `git ls-files` корня (_tracked_files): неотслеживаемое
    не сканируется; вне репозитория или при недоступном git — полный проход.
    """
    excluded = _excluded_by(excludes)
    for root in sorted(roots):
        tracked = _tracked_files(root)
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(
                d for d in dirnames
                if d not in DEFAULT_EXCLUDES and not d.startswith("@")
                and not excluded(os.path.join(dirpath, d)))
            for fname in sorted(filenames):
                if family_of(fname):
                    fpath = os.path.abspath(os.path.join(dirpath, fname))
                    # только обычные файлы: символическая ссылка читается
                    # по цели и дублирует чужие теги/ошибки
                    if os.path.islink(fpath) or not os.path.isfile(fpath):
                        continue
                    if tracked is not None and fpath not in tracked:
                        continue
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
    """Строка содержит ссылку «файл:строка»: `путь.расширение:N` (с
    диапазоном/списком после двоеточия) или код-спан `:N`/`:N-M`/`:N,M`,
    наследующий файл от предыдущей ссылки. Гарды: абсолютные пути и пути
    с сегментом-версией (`…/12.2.0/…`) не считаются — цитаты диагностики
    компилятора и логов; кавычка код-спана — гард самой формы."""
    for m in _LINE_REF_RE.finditer(text):
        path = m.group("path")
        if path.startswith("/") or re.search(r"/\d+(?:\.\d+)+/", path):
            continue
        return True
    return _BARE_LINE_REF_RE.search(text) is not None


def _line_ref_errors(rel: str, pairs: list) -> list:
    """Ошибки E_LINE_REF по парам (номер строки, текст); файлы из
    EXCLUDE_LINE_REF не проверяются (список только сокращается)."""
    if rel in EXCLUDE_LINE_REF:
        return []
    return [_err(rel, i, "E_LINE_REF",
                 "ссылка на номер строки — назовите место якорем или "
                 "именем (AGENTS.md, `@anchor:agents-md-interrelations`)")
            for i, text in pairs if _is_line_ref(text)]


def _is_section_ref(text: str, guideline_only: bool = False) -> bool:
    """Строка содержит ссылку «документ.md §N». Грамматика одна для всех
    форм и перечислена в докстринге модуля (ведущее `./`, кавычка и
    пунктуация до знака, точечное число с диапазоном и списком); правого
    гарда нет: точечная группа жадная, `§8.3` — одно совпадение 8.3, точка
    предложения не съедается. С guideline_only — только ссылки на два
    руководства (AGENTS.md, tests/AGENTS.md)."""
    for m in _SECTION_REF_RE.finditer(text):
        path = m.group("path")
        if re.search(r"/\d+(?:\.\d+)+/", path):
            continue
        if guideline_only and not (
                path.endswith(tuple("/" + g for g in GUIDELINE_FILES))
                or path in GUIDELINE_FILES):
            continue
        return True
    return False


# маркер сгенерированной копии скилла: путь канонического источника внутри
# него (tests/ci/sync_skills.py, «Синхронизация» в skills/README.md);
# совпадение по всей строке, но ищется только в шапке файла
# (_generated_copy_marker)
_GENERATED_COPY_RE = re.compile(
    r"<!-- generated from (\S+) by tests/ci/sync_skills\.py")

# деревья сгенерированных копий скиллов: в них маркер ищется; второй конец —
# OUTPUT_ROOTS генератора tests/ci/sync_skills.py
GENERATED_COPY_ROOTS = (".agents/skills/", ".opencode/skills/")

# граница шапки файла при поиске маркера: фронтматтер копии короток, и
# render() генератора ставит маркер сразу за ним; достаточно заведомо
# большей границы
_MARKER_HEAD_LIMIT = 100


def _generated_copy_marker(lines: list):
    """Путь канонического источника из маркера в шапке файла; None —
    шапка маркера не несёт. render() генератора пишет копию как
    «фронтматтер, пустая строка, маркер, пустая строка, тело», поэтому
    маркер ищется на первых строках сразу за закрывающим `---`
    фронтматтера — цитата маркера в глубине файла (README дерева копий
    приводит его как пример текста) копией не считается."""
    if not lines or lines[0].strip() != "---":
        return None
    for i in range(1, min(len(lines), _MARKER_HEAD_LIMIT)):
        if lines[i].strip() != "---":
            continue
        for text in (t.strip() for t in lines[i + 1:i + 3]):
            if not text:
                continue
            m = _GENERATED_COPY_RE.match(text)
            return m.group(1) if m else None
        return None
    return None


def _generated_copy_source(rel: str, pairs: list):
    """Канонический источник сгенерированной копии скилла — путь из
    маркера tests/ci/sync_skills.py; None — файл не сгенерированная
    копия. Копия — SKILL.md под деревом копий (GENERATED_COPY_ROOTS),
    маркер — в шапке, сразу после фронтматтера (_generated_copy_marker):
    цитата маркера в глубине файла копией не считается."""
    if not rel.startswith(GENERATED_COPY_ROOTS) or not rel.endswith("/SKILL.md"):
        return None
    return _generated_copy_marker([text for _, text in pairs])


def _is_generated_copy(rel: str, lines: list) -> bool:
    """Файл — сгенерированная копия скилла: SKILL.md под деревом копий
    (GENERATED_COPY_ROOTS), маркер tests/ci/sync_skills.py — в шапке,
    сразу после фронтматтера. Копия тегов не несёт — якорь принадлежит
    её каноническому источнику."""
    if not rel.startswith(GENERATED_COPY_ROOTS) or not rel.endswith("/SKILL.md"):
        return False
    return _generated_copy_marker(lines) is not None


def _section_ref_errors(rel: str, pairs: list) -> list:
    """Ошибки E_SECTION_REF по парам (номер строки, текст). Файл из
    EXCLUDE_SECTION_REF освобождён только от ссылок на другие документы:
    новая ссылка на руководство проверяется и в нём. Сгенерированная
    копия скилла (маркер tests/ci/sync_skills.py) наследует исключение
    своего канонического источника — правится канон, копия
    перегенерируется, отдельные записи копий в списке не нужны.
    Сгенерированные экспорты GENERATED_SECTION_REF не проверяются вовсе
    (список только сокращается; инвариант записей — тест)."""
    if rel in GENERATED_SECTION_REF:
        return []
    guideline_only = rel in EXCLUDE_SECTION_REF
    if not guideline_only:
        source = _generated_copy_source(rel, pairs)
        if source is not None and source in EXCLUDE_SECTION_REF:
            guideline_only = True
    return [_err(rel, i, "E_SECTION_REF",
                 "ссылка на раздел по номеру — назовите место якорем или "
                 "именем (AGENTS.md, `@anchor:agents-md-interrelations`)")
            for i, text in pairs
            if _is_section_ref(text, guideline_only)]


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
        # ссылки-код-спаны убираются до распознавания тега, как в C: комментарий
        # несёт ссылки, и только маркер вне код-спана — кандидат в теги
        s = _REF_RE.sub("", raw.strip())
        if "@anchor:" not in s or not s.startswith("#"):
            continue
        m = _HASH_TAG_RE.match(s)
        if m is None:
            errors.append(_err(rel, i, "E_FORM",
                               "тег не по форме hash-комментария"))
            continue
        _accept(anchors, errors, rel, lines, i, m.group(1), ("#",))
    return anchors, errors


def _md_code_indent(text: str) -> bool:
    """Отступ кода: табуляция в отступе или четыре пробела и больше."""
    ws = text[:len(text) - len(text.lstrip(" \t"))]
    return "\t" in ws or len(ws) >= 4


def _scan_md(lines: list, rel: str) -> tuple:
    """Теги документов: HTML-комментарий на отдельной строке, слаг и место
    — по общему правилу _accept (следующая строка); строка-место не может
    начинаться с opener'а HTML-комментария. Каждый код-спан строки убирается
    до распознавания тега, не только спан ссылки: пример формы в кавычках —
    не тег. Блоки кода тегов не несут: ограждённый блок открывает строка на
    три и более backtick/tilde — с отступом до трёх пробелов, за маркером
    элемента списка (неупорядоченным и упорядоченным) или за цепочкой цитат,
    в любом чередовании контейнеров; backtick-ограда с backtick'ом в
    info-строке ограды не открывает; закрывает блок первая ограда того же
    знака той же или большей длины, после которой ничего нет, с отступом до
    содержимого элемента; строка с отступом от четырёх пробелов или с
    табуляцией в отступе — код, отсчитанным от содержимого открытого
    элемента списка, если строка внутри него (CommonMark считает отступ
    элемента: тег на четырёх колонках внутри элемента собирается).
    Ограда принадлежит своим контейнерам — цитате и элементу списка. Цитата:
    глубина цепочки (число маркеров, снятых после отступа до трёх пробелов)
    меньше открывшей кончает цитату и снимает ограду, больше — содержимое,
    равная судится по телу строки; в ограде верхнего уровня строка-цитата —
    содержимое. Элемент списка: первая непустая строка, чей контейнер
    начинается раньше содержимого элемента (в сырых колонках: отступ строки
    до цепочки или тело строки после цепочки до отступа элемента), кончает
    элемент и снимает ограду — строка судится заново (пустая — содержимое
    блока; ленивая строка-продолжение абзаца элемент не кончает). Хвост
    цепочки цитат съедает отступ содержимого элемента за цитатой
    ("> - ```"), поэтому один пробел после последнего маркера считается
    маркером, остальные возвращаются в строку — отступы всех строк
    сравниваются в одних координатах. Тег узнаётся по сырой строке:
    тег-форма в блок-цитате — E_FORM.
    Строка с HTML-комментарием и маркером тега, не по форме тега (цитата,
    хвост, разбитая форма), — ошибка E_FORM, не молчаливый пропуск."""
    anchors, errors = [], []
    fence = ""
    fence_depth = 0      # глубина цитаты-контейнера ограды (число маркеров)
    fence_pad = 0        # отступ содержимого элемента списка с оградой
    fence_item = None    # содержимое элемента-контейнера, сырые колонки
    fence_item_post = 0  # оно же в координатах тела, для элемента в цитате
    fence_after = False  # элемент внутри цепочки цитат ("> - ```")
    items = []           # стек открытых элементов списка верхнего уровня
    prev_para = False    # предыдущая непустая строка — текст абзаца
    for i, raw in enumerate(lines, 1):
        # ограды ищутся за снятой цепочкой маркеров блок-цитаты: ограда в
        # цитате — код, тег в ней не собирается и формой не считается; тег
        # узнаётся по сырой строке — тег в блок-цитате остаётся E_FORM.
        # Контейнер ограды — глубина цепочки (число маркеров), не её длина:
        # цепочка ищется только после отступа до трёх пробелов — строка с
        # отступом в четыре или с табуляцией — код, не цитата
        lead = re.match(r"[ ]{0,3}", raw).end()
        rest_lead = raw[lead:]
        quote = _MD_CHAIN_RE.match(rest_lead)
        depth = rest_lead[:quote.end()].count(">")
        tail = ""
        if quote.end():
            tail = rest_lead[rest_lead.rfind(">", 0, quote.end()) + 1
                             :quote.end()]
        body = raw if quote.end() == 0 else rest_lead[quote.end():]
        # хвост цепочки съедает отступ содержимого элемента за цитатой:
        # один пробел — маркер, остальные возвращаются в строку, чтобы
        # отступы всех строк были в одних координатах. Табуляция в хвосте
        # цепочки — объявленное приближение грамматики (tabs in the chain
        # tail are an announced approximation of the grammar): координаты
        # отступа считают пробелы
        body_eff = " " * max(0, tail.count(" ") - 1) + body
        norm_pad = len(body_eff) - len(body_eff.lstrip(" "))
        # колонка сырой строки, где начинается тело, при хвосте цепочки
        # из одного пробела на маркер
        prefix1 = lead + depth + (1 if tail else 0)
        fence_was_open = bool(fence)
        if fence:
            if depth < fence_depth:
                # цитата открывшей глубины кончилась: ограда принадлежала
                # ей — снять и судить эту строку заново
                fence = ""
            elif (fence_item is not None and body_eff.strip()
                  and not ((norm_pad >= fence_item_post) if fence_after
                           else ((norm_pad if depth == 0 else lead)
                                 >= fence_item))):
                # элемент-контейнер кончился: непустая строка начинается
                # раньше содержимого элемента — ограда снята, строка
                # судится заново (пустая — содержимое блока)
                fence = ""
            else:
                if depth > fence_depth:
                    # более глубокая цепочка — содержимое: закрывающей не
                    # считается, ограду не кончает (и в ограде верхнего
                    # уровня строка-цитата — содержимое)
                    prev_para = False
                    continue
                # та же глубина — закрывающая ограда: тот же знак, не короче
                # открывающей, и ничего после неё; отступ содержимого
                # элемента списка с оградой снимается перед проверкой
                within = body_eff[min(norm_pad, fence_pad):]
                stripped = within.strip()
                rest = within.lstrip(" ")
                closer_indent = len(within) - len(rest)
                if (closer_indent < 4 and rest[:1] != "\t"
                        and stripped[:1] == fence[:1]
                        and stripped == stripped[:1] * len(stripped)
                        and len(stripped) >= len(fence)):
                    fence = ""
                    prev_para = False
                    continue
                prev_para = False
                continue       # содержимое блока (пустая строка — тоже)
        # -- строка вне ограды --
        stripped = body_eff.strip()
        rest = body_eff.lstrip(" ")
        indent = len(body_eff) - len(rest)
        raw_code = rest[:1] == "\t" or indent >= 4
        item = None if raw_code else _MD_ITEM_RE.match(stripped)
        run_shape = None if raw_code else _MD_RUN_RE.match(stripped)
        # стек элементов верхнего уровня: маркер вкладывает элемент в
        # открытые (более глубокие кончаются); непустая строка вне
        # содержимого кончает самый глубокий; пустая строка не кончает
        # элемент никогда (CommonMark), как и ленивая строка-продолжение
        # абзаца — не ограждённый блок, не цитата, не код, не HTML-блок
        lazy_kept = False
        if item is not None and depth == 0:
            while items and items[-1] > indent:
                items.pop()
            items.append(indent + item.end())
        elif items:
            coverage = norm_pad if depth == 0 else lead
            if (not raw.strip()
                    or (not fence_was_open and prev_para and depth == 0
                        and run_shape is None
                        and not stripped.startswith("<!--")
                        and coverage < items[-1])):
                lazy_kept = True
            else:
                while items and coverage < items[-1]:
                    items.pop()
        # строка кода: отступ считается от содержимого открытого элемента —
        # четыре колонки от начала строки внутри элемента — две внутри его
        # содержимого (CommonMark)
        if lazy_kept or not items:
            code_line = raw_code
        else:
            shift = (items[-1] if depth == 0
                     else max(0, items[-1] - prefix1))
            code_line = _md_code_indent(body_eff[shift:])
        if code_line:
            prev_para = False
            continue
        candidate = stripped[item.end():] if item is not None else stripped
        # ограда ищется и за цепочкой цитат за маркером элемента
        # ("- > ```"); глубже одного шага элемент↔цитата грамматика не идёт
        depth2 = 0
        run_at = candidate
        if item is not None and depth == 0:
            inner = _MD_CHAIN_RE.match(candidate)
            if inner.end():
                tail2 = candidate[candidate.rfind(">", 0, inner.end()) + 1
                                  :inner.end()]
                depth2 = candidate[:inner.end()].count(">")
                run_at = " " * max(0, tail2.count(" ") - 1) \
                    + candidate[inner.end():]
        opening = _MD_RUN_RE.match(run_at)
        # ограда открывается с отступом до трёх пробелов — и за маркером
        # элемента списка; info-строка с backtick'ом не открывает
        # backtick-ограду (CommonMark), tilde-ограде backtick в info не
        # мешает
        if (opening is not None
                and not (opening.group(1)[0] == "`"
                         and "`" in opening.group(2))):
            fence = opening.group(1)
            fence_depth = depth + depth2
            fence_pad = 0
            fence_item = None
            fence_item_post = 0
            fence_after = False
            if item is not None:
                if depth2:
                    # элемент перед своей цепочкой цитат: живость строки —
                    # отступ цепочки не меньше содержимого элемента
                    fence_item = indent + item.end()
                elif depth == 0:
                    fence_pad = fence_item = indent + item.end()
                else:
                    # элемент внутри цепочки цитат: живость строки — отступ
                    # тела не меньше содержимого элемента в координатах
                    # тела, посчитанного один раз от opener'а (хвосты
                    # цепочек последующих строк различны)
                    fence_item = prefix1 + indent + item.end()
                    fence_item_post = fence_item - prefix1
                    fence_after = True
            elif depth == 0 and items and norm_pad >= items[-1]:
                # ограда на отступе содержимого открытого элемента, без
                # маркера на своей строке: кончается вместе с элементом
                fence_pad = fence_item = items[-1]
            elif depth and items and lead >= items[-1]:
                # ограда за цепочкой цитат внутри открытого элемента:
                # строка-цитата вне содержимого элемента кончает и его, и
                # ограду — как у элемента перед своей цепочкой
                fence_item = items[-1]
            prev_para = False
            continue
        prev_para = bool(stripped) and depth == 0 \
            and not stripped.startswith("<!--")
        # код-спаны убираются целиком из сырой строки: пример формы в
        # кавычках — не тег; тег в блок-цитате — E_FORM
        s = re.sub(r"`[^`]*`", "", raw.strip())
        if "@anchor:" not in s or "<!--" not in s:
            continue
        m = _MD_TAG_RE.match(s)
        if m is None:
            # знак внутри HTML-комментария не по форме тега (цитата в
            # блоке-цитате, хвост, разбитая форма) — ошибка, не молчаливый
            # пропуск
            errors.append(_err(rel, i, "E_FORM",
                               "тег не по форме HTML-комментария"))
            continue
        _accept(anchors, errors, rel, lines, i, m.group(1), ("<!--",))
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


def _collect(anchors: list, errors: list, file_anchors: list,
             first: dict) -> None:
    """Дедуп слагов: первый входит в first и anchors, повтор — E_DUP."""
    for a in file_anchors:
        seen = first.get(a["slug"])
        if seen is not None:
            errors.append(_err(a["file"], a["line"], "E_DUP",
                               "слаг занят: %s:%d" % seen))
        else:
            first[a["slug"]] = (a["file"], a["line"])
            anchors.append(a)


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
        _collect(anchors, errors, file_anchors, first)
    anchors.sort(key=lambda x: (x["file"], x["line"]))
    return anchors, errors


def scan_documents(doc_roots: list, root: str,
                   excludes: list = None) -> tuple:
    """Обход документов (каждый запуск, не только `--check`) → (anchors,
    errors): теги `<!-- @anchor: slug -->` из _scan_md; E_DUP у повторных
    слагов внутри документов; сгенерированная копия скилла (маркер
    tests/ci/sync_skills.py) тегов не несёт — якорь принадлежит её
    каноническому источнику. `--exclude` действует и здесь — путь,
    попавший в него, тегов не несёт. Проверка ссылок здесь не выполняется —
    она остаётся при `--check` (check_references)."""
    excluded = _excluded_by(excludes or [])
    anchors, errors = [], []
    first: dict = {}
    for doc_root in doc_roots:
        for fpath in _iter_doc_files(doc_root):
            if excluded(fpath):
                continue
            rel = os.path.relpath(fpath, root).replace(os.sep, "/")
            lines = _read_lines(fpath, rel, errors)
            if lines is None:
                continue
            if _is_generated_copy(rel, lines):
                # сгенерированная копия скилла тегов не несёт: якорь
                # принадлежит каноническому источнику (маркер
                # tests/ci/sync_skills.py называет его), копия
                # перегенерируется — иначе один слаг собирается трижды
                # (канон и два дерева копий) и гейт краснеет на E_DUP;
                # ссылки копии проверяет check_references по-прежнему
                continue
            file_anchors, file_errors = _scan_md(lines, rel)
            errors.extend(file_errors)
            _collect(anchors, errors, file_anchors, first)
    return anchors, errors


def _iter_doc_files(root: str):
    """Все *.md под корнем документов (корень может быть файлом).

    Асимметрия с iter_source_files: каталоги DEFAULT_EXCLUDES и на "@"
    отсекаются, а `--exclude` здесь не применяется — этот обход служит
    корням `--check`, чьи пути заданы явно (к обходу тегов, scan_documents,
    исключения применяются отдельно). Как обход тегов, ограничен выдачей
    `git ls-files`; корень-файл — путь задан явно, без фильтра.
    """
    if os.path.isfile(root):
        if root.endswith(".md"):
            yield os.path.abspath(root)
        return
    tracked = _tracked_files(root)
    seen_real = set()
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames
                             if d not in DEFAULT_EXCLUDES
                             and not d.startswith("@"))
        for fname in sorted(filenames):
            if fname.endswith(".md"):
                fpath = os.path.abspath(os.path.join(dirpath, fname))
                # только обычные файлы (символическая ссылка GIGACODE.md
                # ведёт в AGENTS.md: чтение задвоило бы каждый тег) и каждый
                # физический файл один раз — по реальному пути
                if os.path.islink(fpath) or not os.path.isfile(fpath):
                    continue
                real = os.path.realpath(fpath)
                if real in seen_real:
                    continue
                seen_real.add(real)
                if tracked is not None and fpath not in tracked:
                    continue
                yield fpath


def check_references(doc_roots: list, slugs: set, root: str,
                     line_ref_out: list = None,
                     section_ref_out: list = None) -> tuple:
    """Ссылки в документах (*.md под корнями; корень может быть файлом):
    (errors, число проверенных ссылок). Путь в ошибке — относительно root.
    Ссылки «файл:строка» и «документ.md §N» накапливаются в line_ref_out и
    section_ref_out (если переданы)."""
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
            if section_ref_out is not None:
                section_ref_out.extend(_section_ref_errors(rel, pairs))
    return errors, checked


def check_comment_references(file_segments: list, slugs: set,
                             line_ref_out: list = None,
                             section_ref_out: list = None) -> tuple:
    """Ссылки в комментариях исходников из сегментов, собранных scan()
    (один лексинг на файл): (errors, число проверенных ссылок)."""
    errors, checked = [], 0
    for rel, pairs in file_segments:
        file_errors, file_checked = _validate_references(rel, pairs, slugs)
        errors.extend(file_errors)
        checked += file_checked
        if line_ref_out is not None:
            line_ref_out.extend(_line_ref_errors(rel, pairs))
        if section_ref_out is not None:
            section_ref_out.extend(_section_ref_errors(rel, pairs))
    return errors, checked


def _md_link_target(raw: str) -> str:
    """Цель markdown-ссылки или None (форма, ссылками не проверяемая):
    пустая, с заголовком, с пробелами вне угловой формы, со скобкой или
    остатком угловой формы; угловая `<…>` пробелы в цели допускает
    (CommonMark)."""
    s = raw.strip()
    if s.startswith("<") and s.endswith(">") and ">" not in s[:-1]:
        s = s[1:-1].strip()
        if not s or "(" in s or "<" in s or ">" in s:
            return None
        return s
    if not s or len(s.split()) != 1 or "<" in s or ">" in s:
        return None
    return s


def _strip_code_spans(text: str, opened: int = 0) -> tuple:
    """Инлайн код-спаны вырезаются из строки: ран бэктиков длины N
    закрывается следующим раном длины не меньше N; opened — длина рана,
    оставшегося незакрытым на предыдущей строке (0 — нет). Возвращает
    (текст без спанов, длина рана, оставшегося незакрытым к концу
    строки): содержимое спана ссылками не проверяется, хвост строки
    после незакрытого рана может закрыться на следующей."""
    out, pos, i, need = [], 0, 0, opened
    while True:
        m = _CODE_RUN_RE.search(text, i)
        if need:
            while m is not None and len(m.group()) < need:
                m = _CODE_RUN_RE.search(text, m.end())
            if m is None:
                return "".join(out), need  # вся строка внутри спана
            i = pos = m.end()
            need = 0
            continue
        if m is None:
            return "".join(out) + text[pos:], 0
        m2 = _CODE_RUN_RE.search(text, m.end())
        while m2 is not None and len(m2.group()) < len(m.group()):
            m2 = _CODE_RUN_RE.search(text, m2.end())
        if m2 is None:
            # незакрытый ран: хвост строки — спан, закрывающийся дальше
            out.append(text[pos:m.start()])
            return "".join(out), len(m.group())
        out.append(text[pos:m.start()])
        pos = m2.end()
        i = pos


def _case_exact(resolved: str, listings: dict, root: str) -> bool:
    """Имя цели совпадает с фактическим с точностью до байта, каждый
    компонент пути ниже корня: на нечувствительной к регистру ФС (macOS
    CI, Windows) exists() отвечает и для цели в другом регистре, и гейт
    дал бы ложный пропуск там, где Linux видит мёртвую ссылку, а listdir
    каталога возвращает реальные имена, поэтому проверка одного лишь
    последнего имени пропустила бы не тот регистр на уровень выше. Сверяется
    каждый компонент, сверху вниз, с кэшем listing'ов на каталог;
    компонент мимо listing'а — ложь без listdir глубже. Компоненты самого
    корня не сверяются — они заданы запуском гейта, а не документом;
    вызыватель гарантирует цель внутри корня и существование (exists()
    до вызова), нечитаемый каталог — сверить нельзя, существование уже
    установлено."""
    tail = os.path.relpath(resolved, root)
    if tail == os.curdir:
        return True
    done = root
    for part in tail.split(os.sep):
        listing = listings.get(done)
        if listing is None:
            try:
                listing = frozenset(os.listdir(done))
            except OSError:
                return True
            listings[done] = listing
        if part not in listing:
            return False
        done = os.path.join(done, part)
    return True


def check_relative_links(root: str) -> tuple:
    """Относительные markdown-ссылки инлайн-формы (`[текст](цель)`;
    ссылочные `[текст][ref]` и `[ref]: цель` гейтом не видны) документов
    из LINK_SCOPE: цель — существование файла или каталога репозитория
    относительно каталога документа (иначе E_LINK_DEAD), имя цели —
    с точностью до байта, каждый компонент пути ниже корня (_case_exact).
    Не проверяются — формы, которые ни с чем не путаются,
    но ссылкой на файл репозитория не являются: цели-фрагменты (`#…`),
    внешние (со схемой), абсолютные (`/…`), с заголовком или незакрытой
    скобкой в пути (URL вида `…_(Unix_shell))`), содержимое инлайн
    код-спанов, HTML-комментариев и ограждённых блоков кода — примеры,
    не ссылки (ограждение закрывается раном не меньшей длины, чем
    открывшее; отступ ограждения — до трёх пробелов без табуляции,
    строка ограды с большим отступом — литерал, ссылкам дальше не мешает;
    ограждение распознаётся и в цитате — за снятой цепочкой маркеров `>`
    («>» и не более одного пробела на маркер) — и принадлежит глубине
    открывшей цитаты: строка с меньшей глубиной его кончает, большая —
    содержимое, как у _scan_md; backtick-ограда с backtick'ом в
    info-строке не открывается;
    ограждение прерывает абзац — пустая строка кончает незакрытый
    код-спан, незакрытый HTML-комментарий длится дальше; `<!--` ищется
    до вырезания спанов — бэктик внутри комментария строку не режет;
    `?query` цели отсекается, схема короче двух символов схемой не
    считается); цель вне
    репозитория — тоже (корень репозитория — цель внутри, проверяется).
    Не распознаётся ограждение в элементе списка и за отступом от четырёх
    пробелов перед цитатой — ссылки внутри такого ограждения проверяются
    как текст, мёртвая цель может быть названа ложной (на дереве таких
    форм нет).
    Пары (файл, цель) из EXCLUDE_LINK_DEAD пропускаются (список только
    сокращается)."""
    errors, checked = [], 0
    root = os.path.abspath(root)
    listings = {}
    for entry in LINK_SCOPE:
        base = os.path.join(root, entry.replace("/", os.sep))
        for fpath in _iter_doc_files(base):
            rel = os.path.relpath(fpath, root).replace(os.sep, "/")
            doc_errors = []
            lines = _read_lines(fpath, rel, doc_errors)
            errors.extend(doc_errors)
            if lines is None:
                continue
            fenced = None      # вне ограждения; (символ, длина, глубина цитаты) — внутри
            code_open = 0      # длина рана незакрытого код-спана (0 — нет)
            html_open = False  # внутри HTML-комментария
            for i, raw in enumerate(lines, 1):
                stripped = raw.lstrip()
                m = _FENCE_RE.match(stripped)
                # ограда открывается и закрывается с отступом до трёх
                # пробелов и без табуляции в отступе (CommonMark; признак
                # кода — тот же, что у _scan_md): строка ограды с отступом
                # от четырёх пробелов или с табуляцией ограду не открывает
                # и не закрывает, её ран — литерал, ссылкам следующих строк
                # не мешает; сама строка ссылок не носит
                lead = raw.lstrip(" ")
                if (m is not None
                        and (len(raw) - len(lead) >= 4 or lead[:1] == "\t")):
                    continue
                # контейнер-цитата снимается перед матчем ограды: ограждение
                # в цитате — ограждение своей глубины (число маркеров цепочки,
                # тот же признак, что у _scan_md); маркер — «>» и не более
                # одного пробела, остальное — отступ содержимого: ограда с
                # отступом от четырёх пробелов или с табуляцией в цитате —
                # литерал; с концом цитаты ограждение кончается
                qlead = re.match(r"[ ]{0,3}", raw).end()
                quote = re.match(r"(?:> ?)*", raw[qlead:])
                depth = raw[qlead:qlead + quote.end()].count(">")
                body = raw[qlead + quote.end():]
                rest = body.lstrip(" ")
                if depth:
                    stripped = body.lstrip()
                    m = _FENCE_RE.match(stripped)
                    if (m is not None
                            and (len(body) - len(rest) >= 4
                                 or rest[:1] == "\t")):
                        continue
                if fenced is not None:
                    if depth > fenced[2]:
                        # более глубокая цепочка — содержимое:
                        # закрывающей не считается, ограду не кончает
                        continue
                    if depth == fenced[2]:
                        if (m is not None and m.group(1)[0] == fenced[0]
                                and len(m.group(1)) >= fenced[1]
                                and not stripped[m.end():].strip()):
                            fenced = None
                        continue
                    # цитата открывшей глубины кончилась: ограждение
                    # принадлежало ей — снять и судить строку заново
                    fenced = None
                if m is not None:
                    # backtick-ограда с backtick'ом в info-строке ограды не
                    # открывает (CommonMark) — литерал, ссылкам не мешает
                    if m.group(1)[0] == "`" and "`" in stripped[m.end():]:
                        continue
                    fenced = (m.group(1)[0], len(m.group(1)), depth)
                    code_open = 0
                    continue
                # HTML-комментарий ищется до вырезания спанов: бэктик
                # внутри `<!-- … -->` не режет строку до `-->`
                if html_open:
                    end = stripped.find("-->")
                    if end == -1:
                        continue
                    html_open = False
                    stripped = stripped[end + 3:]
                if not stripped:
                    # пустая строка кончает абзац: незакрытый ран прошлой
                    # строки — литерал, спан дальше не тянется
                    code_open = 0
                    continue
                start = stripped.find("<!--")
                while start != -1:
                    end = stripped.find("-->", start + 4)
                    if end == -1:
                        # незакрытый комментарий — до конца строки: хвост
                        # вырезается одним проходом, пересканирования нет
                        html_open = True
                        stripped = stripped[:start]
                        break
                    # диапазон замещается пробелами равной длины: текст —
                    # одна строка, переводов строк внутри нет, номера строк
                    # не съезжают; содержимое ссылками не проверяется
                    stripped = (stripped[:start] + " " * (end + 3 - start)
                                + stripped[end + 3:])
                    start = stripped.find("<!--", start)
                text, code_open = _strip_code_spans(stripped, code_open)
                for m in _MD_LINK_RE.finditer(text):
                    target = _md_link_target(m.group(1))
                    if target is None:
                        continue
                    path_part = target.partition("#")[0].partition("?")[0]
                    if (not path_part or path_part.startswith("/")
                            or "(" in path_part
                            or _SCHEME_RE.match(path_part) is not None):
                        continue
                    resolved = os.path.normpath(os.path.join(
                        os.path.dirname(fpath),
                        urllib.parse.unquote(path_part)))
                    if resolved != root and not resolved.startswith(
                            root + os.sep):
                        continue
                    if (rel, path_part) in EXCLUDE_LINK_DEAD:
                        continue
                    checked += 1
                    if (not os.path.exists(resolved)
                            or not _case_exact(resolved, listings, root)):
                        errors.append(_err(rel, i, "E_LINK_DEAD",
                                           "цель не существует или имя "
                                           "отличается: %s" % target))
    return errors, checked


def _doc_path_scope(rel: str) -> bool:
    """Файлы, комментарии которых гейт проверяет на пути docs/** и
    skynet/**: src/** и верхний уровень tests/ (*.h, *.c — testing API)."""
    if rel.startswith("src/"):
        return True
    if rel.startswith("tests/"):
        rest = rel[len("tests/"):]
        return "/" not in rest and rest.endswith((".h", ".c"))
    return False


def check_doc_paths(root: str, file_segments: list) -> tuple:
    """Пути к файлам репозитория (docs/**, skynet/**) в комментариях
    src/** и верхнего уровня tests/ (*.h, *.c): цель — существование
    файла или каталога относительно корня (иначе E_PATH_DEAD). Форма —
    как у названных мёртвыми указателей: путь с расширением из множества
    сканера (один источник с _LINE_REF_RE) и существующим префиксом
    каталога; гард начала отсекает пути внутри URL, содержимое
    литералов комментарием не является; имя цели — с точностью до байта
    (_case_exact), чтобы вердикт не зависел от нечувствительной к регистру
    ФС (macOS CI, Windows). Другие формы того же рода —
    пути под src/** и tests/** в комментариях — в дереве совпадают с
    десятками мест, которые не указатели на документацию (цитаты старых
    имён файлов, примеры), и гейтом не проверяются."""
    errors, checked = [], 0
    listings = {}
    for rel, pairs in file_segments:
        if not _doc_path_scope(rel):
            continue
        for i, text in pairs:
            for m in _DOC_PATH_RE.finditer(text):
                checked += 1
                path = m.group(1)
                target = os.path.join(root, path.replace("/", os.sep))
                if (not os.path.exists(target)
                        or not _case_exact(target, listings, root)):
                    errors.append(_err(rel, i, "E_PATH_DEAD",
                                       "путь не существует или имя "
                                       "отличается: %s" % path))
    return errors, checked


def main(argv=None) -> int:
    # вывод (кириллица, тире, §) в поток с локальной кодовой страницей —
    # redirect stdout на Windows — падает UnicodeEncodeError: вывод всегда
    # UTF-8; поток без reconfigure (подмена в тестах) остаётся как есть
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(
        description="Сбор явных якорей кода (Explicit Code Anchors)")
    ap.add_argument("--root", default=REPO_ROOT,
                    help="база относительных путей (по умолчанию REPO_ROOT)")
    ap.add_argument("--src", action="append", default=None,
                    help="корень источников для тегов (повторяемый; "
                         "по умолчанию — сам --root)")
    ap.add_argument("--exclude", action="append", default=[], metavar="REL",
                    help="пропускаемый путь относительно --root (повторяемый; "
                         "действует на обход тегов — исходники и документы; "
                         "корни --check не исключаются)")
    ap.add_argument("--out",
                    default=os.path.join(TOOLS_DIR, "artifacts",
                                         "anchors.json"))
    ap.add_argument("--no-out", action="store_true",
                    help="не писать артефакт")
    ap.add_argument("--check", action="append", default=[], metavar="PATH",
                    help="корень проверки ссылок: документы и комментарии "
                         "исходников (повторяемый)")
    ap.add_argument("--db", default=None,
                    help="если задан — загрузить якоря в хранилище "
                         "(anchor_batch)")
    ap.add_argument("--layer", default="",
                    help="слой ветки (см. docs/BRANCHES.md); пустой — активная")
    ap.add_argument("--replace", action="store_true",
                    help="пакет полон: якоря слоя, чьих слагов нет в пакете, "
                         "удаляются")
    ap.add_argument("--quiet", action="store_true",
                    help="без списка якорей (ошибки и итоговая строка "
                         "остаются)")
    args = ap.parse_args(argv)

    roots = args.src or [args.root]
    for r in roots + args.check:
        if not os.path.exists(r):
            sys.stderr.write("корень не найден: %s\n" % r)
            return 2
    excludes = [os.path.join(args.root, e) for e in args.exclude]
    comment_segments = [] if args.check else None
    line_ref_out = [] if args.check else None
    section_ref_out = [] if args.check else None
    anchors, errors = scan(roots, excludes, args.root, comment_segments)
    # теги документов собираются каждым запуском: реестр полон и без
    # --check, --replace обычного запуска не вычищает якоря документов;
    # E_DUP — по объединению исходников и документов
    md_anchors, md_errors = scan_documents(roots, args.root, excludes)
    errors.extend(md_errors)
    first = {a["slug"]: (a["file"], a["line"]) for a in anchors}
    _collect(anchors, errors, md_anchors, first)
    anchors.sort(key=lambda x: (x["file"], x["line"]))
    references = links = paths = 0
    if args.check:
        slugs = {a["slug"] for a in anchors}
        ref_errors, references = check_references(
            args.check, slugs, args.root, line_ref_out, section_ref_out)
        errors.extend(ref_errors)
        cmt_errors, cmt_refs = check_comment_references(
            comment_segments, slugs, line_ref_out, section_ref_out)
        errors.extend(cmt_errors)
        references += cmt_refs
        link_errors, links = check_relative_links(args.root)
        errors.extend(link_errors)
        path_errors, paths = check_doc_paths(args.root, comment_segments)
        errors.extend(path_errors)
        # E_LINE_REF и E_SECTION_REF печатаются после ошибок
        # E_REF_*, E_LINK_DEAD, E_PATH_DEAD
        errors.extend(line_ref_out)
        errors.extend(section_ref_out)
    if not args.quiet:
        for a in anchors:
            print("%s:%d: anchor: %s" % (a["file"], a["line"], a["slug"]))
    for e in errors:
        print("%s:%d: %s: %s" % (e["file"], e["line"], e["code"],
                                 e["message"]))
    print(json.dumps({"anchors": len(anchors),
                      "files": len({a["file"] for a in anchors}),
                      "references": references,
                      "relative_links": links,
                      "doc_paths": paths,
                      "errors": len(errors)}, ensure_ascii=False))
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
