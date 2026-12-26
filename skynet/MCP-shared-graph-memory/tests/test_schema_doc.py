"""docs/SCHEMA.md §1 соответствует Store.TABLES, а таблица инструментов
SKILL.md — реестру MCPServer._build_tools (чистый Python, БД не нужна).

Раздел «1. Таблицы (DBI)»: число в заголовке — длина Store.TABLES, каждая
таблица имеет ровно одну строку вида «| имя-в-обратных-кавычках | …»,
лишних строк нет.

Таблица «Инструменты (MCP tools)» SKILL.md: у каждого инструмента реестра
есть строка, каждое имя таблицы — реальный инструмент (без фантомов).
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mcp import Store  # noqa: E402
from mcp.mcp_server import McpServer  # noqa: E402

MODULE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOC = os.path.join(MODULE_DIR, "docs", "SCHEMA.md")
SKILL_DOC = os.path.join(MODULE_DIR, "SKILL.md")
_ROW_RE = re.compile(r"^\| `([a-z_0-9]+)` \|")
_HEADER_RE = re.compile(r"^## 1\. Таблицы \(DBI\) — (\d+)$")


def _section1_lines():
    with open(DOC, encoding="utf-8") as fh:
        lines = fh.read().splitlines()
    start = next(i for i, ln in enumerate(lines) if ln.startswith("## 1."))
    end = next(i for i in range(start + 1, len(lines))
               if lines[i].startswith("## "))
    return lines[start:end]


def _skill_table_names():
    """Имена инструментов из первого столбца таблицы
    «Инструменты (MCP tools)» SKILL.md (код-спаны вида `name(...)` / `name`)."""
    with open(SKILL_DOC, encoding="utf-8") as fh:
        lines = fh.read().splitlines()
    start = next(i for i, ln in enumerate(lines)
                 if ln.startswith("## Инструменты (MCP tools)"))
    end = next(i for i in range(start + 1, len(lines))
               if lines[i].startswith("## "))
    names = []
    for ln in lines[start:end]:
        if not ln.startswith("| `"):
            continue
        for span in re.findall(r"`([^`]+)`", ln.split("|")[1]):
            m = re.match(r"^([a-z_0-9]+)", span)
            if m:
                names.append(m.group(1))
    return names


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


def test_skill_tool_table_covers_registry():
    """Таблица «Инструменты (MCP tools)» SKILL.md ⊇ реестр _build_tools
    (issue #1203): у каждого зарегистрированного инструмента есть строка;
    обратное направление ловит фантомы (имена, не являющиеся
    инструментами, — как remove_topic). _build_tools не использует self,
    поэтому вызывается с заглушкой."""
    registry = set(McpServer._build_tools(None))
    table = _skill_table_names()
    missing = registry - set(table)
    assert not missing, \
        "в таблице SKILL.md нет инструментов реестра: %s" % sorted(missing)
    phantoms = set(table) - registry
    assert not phantoms, \
        "в таблице SKILL.md имена не-инструментов: %s" % sorted(phantoms)
    assert len(table) == len(set(table)), \
        "дубли имён в таблице SKILL.md: %s" % \
        sorted(n for n in table if table.count(n) > 1)
