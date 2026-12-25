"""Классификация и генерация экспорта знаний: включение/исключение решает
included() в tools/export-knowledge.py — префиксы allow-list, явные
исключения (EXCLUDED_KEYS), снапшоты контекста и роевые записи; конец
генератора (collect/collect_adr/write_*) проверяется на одноразовом сторе.

Модуль загружается по пути (имя файла с дефисом не импортируется напрямую);
загрузка не открывает БД — argparse исполняется только в main()."""

import importlib.util
import os

import pytest

from mcp import Store

_TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                      "tools", "export-knowledge.py")
_spec = importlib.util.spec_from_file_location("export_knowledge", _TOOLS)
export_knowledge = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(export_knowledge)
included = export_knowledge.included


@pytest.mark.parametrize("key,expected", [
    # новые префиксы раунда проходят (proc:testing/delegation/verification, bug: шире bug:core:)
    ("proc:verification:methodology-effectiveness", True),
    ("proc:testing:windows-macro-landmines", True),
    ("proc:delegation:protocol", True),
    ("bug:testing:issues-parallel-buserror-diskfull", True),
    # базовые allow-list-префиксы проходят
    ("fact:core:verification-state", True),
    ("proc:memory:durability-policy", True),
    # EXCLUDED_KEYS — нет
    ("proc:meta:context-breadcrumbs", False),
    ("proc:meta:state", False),
    ("proc:memory:context-snapshot", False),  # снимки dump_context()
    ("proc:todo:mcpx-diagnostics", False),
    ("proc:practice:superpowers-integration", False),
    # вне allow-list — нет (роевые, события, чужие домены)
    ("event:core:bug-found", False),
    ("fact:swarm:private", False),
    ("decision:core:unknown-domain", False),
])
def test_included(key, expected):
    assert included(key) is expected, key


def test_generator_end_to_end(tmp_path):
    """Генератор на одноразовом сторе: ADR-записи ложатся в yaml целиком
    (collect_adr/write_adr_yaml — краснеет при их откате к return []),
    связи не-экспортируемых записей не утекают в records.yaml."""
    store_path = str(tmp_path / "db.mdbx")
    with Store(store_path, readonly=False, _skip_sync_thread=True) as s:
        s.safe_store("fact:core:probe-link", "fact", "probe carrier", 0.5)
        s.safe_store("fact:swarm:private", "fact", "swarm state stays out", 0.5)
        s.safe_store("event:core:private-event", "event", "event stays out", 0.5)
        s.link("fact:core:probe-link", "related-to", "fact:swarm:private")
        s.link("fact:core:probe-link", "related-to", "event:core:private-event")
        s.adr_update("probe adr: alpha", {"title": "Alpha", "status": "accepted",
                                          "date": "2026-12-26", "context": "ctx",
                                          "decision": "do", "consequences": "kept",
                                          "sections": {"Steps": "one two"}})
        s.adr_update("probe-adr-beta", {"title": "Beta", "status": "draft",
                                        "date": "2026-12-27", "context": "ctx2",
                                        "decision": "do2", "consequences": "kept2"})
    with Store(store_path, readonly=True, _skip_sync_thread=True) as s:
        records, links, vocab = export_knowledge.collect(s)
        adrs = export_knowledge.collect_adr(s)
    out = tmp_path / "out"
    os.makedirs(out)
    export_knowledge.write_yaml(str(out / "records.yaml"), records, links, vocab)
    export_knowledge.write_adr_yaml(str(out / "adr.yaml"), adrs)
    adr_text = (out / "adr.yaml").read_text(encoding="utf-8")
    yaml_text = (out / "records.yaml").read_text(encoding="utf-8")
    # ADR-поля на месте (обе записи; имя с «:»/пробелом — экранированный скаляр)
    assert "- name: \"probe adr: alpha\"" in adr_text
    assert "- name: \"probe-adr-beta\"" in adr_text
    assert "title: \"Alpha\"" in adr_text
    assert "  sections:" in adr_text
    assert "\"Steps\": \"one two\"" in adr_text
    # связи не-экспортируемых не утекли: в yaml нет ни ключей, ни рёбер
    assert "fact:swarm:private" not in yaml_text
    assert "event:core:private-event" not in yaml_text
    assert "- key: fact:core:probe-link" in yaml_text
    assert "- subject:" not in yaml_text  # оба ребра ведут в не-экспортируемое
