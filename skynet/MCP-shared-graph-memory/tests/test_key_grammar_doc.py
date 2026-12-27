"""Грамматика ключа: норматив — кодекс знания, повторы — в точках
использования (описания safe_store/normalize_key, раздел «Формат ключа»
SKILL.md); пин держит повторы синхронными с нормативом (чистый Python,
БД не нужна).

Нормативная формулировка — skynet/knowledge-codex.md
(`@anchor: knowledge-codex-find-record`). Пин проверяет опорные маркеры
(форма ключа, лимит темы, канонический ключ), а не дословность: формулировки
точек использования могут меняться, маркеры — нет.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mcp.mcp_server import McpServer  # noqa: E402

MODULE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO_ROOT = os.path.dirname(os.path.dirname(MODULE_DIR))
CODEX = os.path.join(REPO_ROOT, "skynet", "knowledge-codex.md")
SKILL_DOC = os.path.join(MODULE_DIR, "SKILL.md")

# опорные маркеры нормативной формулировки (кодекс) и её повторов
FORM_MARK = "тип:модуль:тема"
LIMIT_MARK = "30 символов"
CANON_MARK = "канонический ключ"


def _descriptions():
    return {name: entry["description"]
            for name, entry in McpServer._build_tools(None).items()}


def _text(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def test_codex_is_the_normative_source():
    text = _text(CODEX)
    assert "@anchor: knowledge-codex-find-record" in text, \
        "в кодексе нет нормативного раздела грамматики ключа"
    for mark in (FORM_MARK, LIMIT_MARK):
        assert mark in text, "в кодексе нет маркера грамматики: %r" % mark


def test_tool_descriptions_carry_the_grammar():
    tools = _descriptions()
    for name in ("safe_store", "normalize_key"):
        assert name in tools, "в реестре нет инструмента %s" % name
        for mark in (FORM_MARK, LIMIT_MARK, CANON_MARK):
            assert mark in tools[name], \
                "в описании %s нет маркера грамматики: %r" % (name, mark)


def test_skill_format_section_matches():
    text = _text(SKILL_DOC)
    start = text.index("### Формат ключа")
    end = text.index("###", start + 1)
    section = text[start:end]
    assert FORM_MARK in section and "3 сегмента" in section \
        and LIMIT_MARK in section, \
        "раздел «Формат ключа» SKILL.md разошёлся с нормативом кодекса"
