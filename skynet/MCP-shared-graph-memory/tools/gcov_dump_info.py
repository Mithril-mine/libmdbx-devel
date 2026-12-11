#!/usr/bin/env python3
"""gcov_dump_info.py — построить lines.info (lcov) из .gcov-файлов.

Используется CI в Windows-ветке coverage report (нет lcov на windows,
mingw-gcov пишет .gcov-файлы): пробегает по glob-у, собирает
SF/DA/LF/LH/end_of_record. Пути нормализует: оставляет как git-путь
(relative к repo-root или уже git-relative), срезая префикс root.

Формат строки .gcov — «count:line:text» с паддингом полей; счётчик может
быть числом (со '*' для частично исполненных), '#####' (не исполнена),
'=====' (не исполнена в исполненном блоке), '$$$$$' (только через
исключения) или '-' (нет кода). В tracefile попадает каждая
инструментированная строка с реальным счётчиком, включая нули — lcov
перечисляет все инструментированные строки, а не только исполненные.
Один исходник из нескольких .gcov (несколько объектов) даёт сумму
счётчиков — как lcov при склейке tracefile.

Вывод — в stdout (перенаправляется в coverage/lines.info в workflow).

Usage:
  python3 tools/gcov_dump_info.py [--gcov-glob '/tmp/*.gcov'] [--root <abs>] \
      [--include src/]
"""

import argparse
import glob
import re

# Паддинг полей реального gcov («        -:    0:Source:...») не даёт
# матчить строку заголовка по startswith — только по регулярке.
_SOURCE_RE = re.compile(r"^\s*-\s*:\s*0:Source:(.+)$")
_LINE_RE = re.compile(r"^\s*([^:]*):\s*(\d+):")
_ZERO_MARKS = {"#####", "=====", "$$$$$"}


def _norm_path(path):
    """Прямые слэши + дисковая форма 'X:/...' к MSYS-виду '/x/...'."""
    path = path.replace("\\\\", "/").replace("\\", "/")
    m = re.match(r"^([A-Za-z]):/(.*)$", path)
    if m:
        path = "/%s/%s" % (m.group(1).lower(), m.group(2))
    return path


def parse_gcov(path):
    """Один .gcov → [(путь, {line: count}), ...].

    Секций несколько: gcov печатает исходник и каждый включённый файл с
    кодом отдельным блоком под своим заголовком «-: 0:Source:»; строки
    между заголовками принадлежат своему заголовку, а не последней
    секции файла.
    """
    sections, src, lines = [], None, {}
    with open(path, encoding="utf-8", errors="replace") as fh:
        for ln in fh:
            m = _SOURCE_RE.match(ln)
            if m:
                if src is not None and lines:
                    sections.append((src, lines))
                src, lines = m.group(1).strip(), {}
                continue
            if src is None:
                continue
            m = _LINE_RE.match(ln)
            if not m:
                continue
            field, num = m.group(1), int(m.group(2))
            if field == "-":
                continue  # нет инструментированного кода
            if field in _ZERO_MARKS:
                count = 0
            else:
                field = field.rstrip("*")
                if not field.isdigit():
                    continue  # посторонний мусор не роняет отчёт
                count = int(field)
            lines[num] = lines.get(num, 0) + count
    if src is not None and lines:
        sections.append((src, lines))
    return sections


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gcov-glob", default="/tmp/*.gcov")
    ap.add_argument("--root", default="")
    ap.add_argument("--include", action="append", default=[],
                    help="оставить только пути с этим префиксом (повторяемо)")
    args = ap.parse_args()

    files = {}
    for gcov in sorted(glob.glob(args.gcov_glob)):
        for src, lines in parse_gcov(gcov):
            # Root приходит из bash в MSYS-виде (/d/a/...), а Source: у gcov —
            # в любой из двух форм (D:/a/... у нативного mingw-gcov, /d/a/...
            # у вызванного из MSYS): сравниваем после нормализации.
            norm_root = _norm_path(args.root).rstrip("/") if args.root else ""
            norm_src = _norm_path(src)
            if norm_root and norm_src.startswith(norm_root + "/"):
                src = norm_src[len(norm_root):].lstrip("/")
            else:
                src = norm_src
            if args.include and not any(src.startswith(p) for p in args.include):
                continue
            dst = files.setdefault(src, {})
            for ln, count in lines.items():
                dst[ln] = dst.get(ln, 0) + count

    out = []
    for src in sorted(files):
        lines = files[src]
        if not lines:
            continue
        out.append("SF:%s" % src)
        for ln in sorted(lines):
            out.append("DA:%d,%d" % (ln, lines[ln]))
        out.append("LF:%d" % len(lines))
        out.append("LH:%d" % sum(1 for c in lines.values() if c > 0))
        out.append("end_of_record")
    print("\n".join(out))


if __name__ == "__main__":
    main()
