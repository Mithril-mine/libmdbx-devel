"""docs/SCHEMA.md §1 соответствует Store.TABLES (чистый Python, БД не нужна).

Раздел «1. Таблицы (DBI)»: число в заголовке — длина Store.TABLES, каждая
таблица имеет ровно одну строку вида «| имя-в-обратных-кавычках | …»,
лишних строк нет.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mcp import Store  # noqa: E402

DOC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "docs", "SCHEMA.md")
_ROW_RE = re.compile(r"^\| `([a-z_0-9]+)` \|")
_HEADER_RE = re.compile(r"^## 1\. Таблицы \(DBI\) — (\d+)$")


def _section1_lines():
    with open(DOC, encoding="utf-8") as fh:
        lines = fh.read().splitlines()
    start = next(i for i, ln in enumerate(lines) if ln.startswith("## 1."))
    end = next(i for i in range(start + 1, len(lines))
               if lines[i].startswith("## "))
    return lines[start:end]


def test_schema_doc_header_counts_tables():
    sec = _section1_lines()
    m = _HEADER_RE.match(sec[0])
    assert m, "заголовок раздела 1 не вида «## 1. Таблицы (DBI) — N»: %r" % sec[0]
    assert int(m.group(1)) == len(Store.TABLES)


def test_schema_doc_rows_match_tables():
    sec = _section1_lines()
    rows = [_ROW_RE.match(ln).group(1) for ln in sec if _ROW_RE.match(ln)]
    assert sorted(rows) == sorted(Store.TABLES), \
        "строки таблицы ≠ Store.TABLES: %s" % \
        set(rows).symmetric_difference(Store.TABLES)
