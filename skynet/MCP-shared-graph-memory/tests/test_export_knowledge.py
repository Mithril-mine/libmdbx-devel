"""Классификация и генерация экспорта знаний: включение/исключение решает
included() в tools/export-knowledge.py — префиксы allow-list, явные
исключения (EXCLUDED_KEYS), снапшоты контекста и роевые записи; конец
генератора (collect/collect_adr/write_*) проверяется на одноразовом сторе.

Модуль загружается по пути (имя файла с дефисом не импортируется напрямую);
загрузка не открывает БД — argparse исполняется только в main()."""

import importlib.util
import os
import sys

import pytest

from mcp import Store

_TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                      "tools", "export-knowledge.py")
_spec = importlib.util.spec_from_file_location("export_knowledge", _TOOLS)
export_knowledge = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(export_knowledge)
included = export_knowledge.included

_MODULE_DIR = os.path.dirname(os.path.dirname(_TOOLS))   # .../MCP-shared-graph-memory
_SKYNET_DIR = os.path.dirname(_MODULE_DIR)               # .../skynet
_REPO_DIR = os.path.dirname(_SKYNET_DIR)                 # корень репозитория


def _swarm_section(text, heading):
    """Текст раздела «## heading» файла AGENTS-swarm.md (до следующего «## »)."""
    lines = text.splitlines()
    start = next(i for i, ln in enumerate(lines) if ln == heading)
    end = next((i for i in range(start + 1, len(lines))
                if lines[i].startswith("## ")), len(lines))
    return "\n".join(lines[start:end])


def _swarm_bullet(text, marker):
    """Один пункт верхнего уровня списка AGENTS-swarm.md (до следующего «- »)."""
    lines = text.splitlines()
    start = next(i for i, ln in enumerate(lines) if ln.startswith(marker))
    end = next((i for i in range(start + 1, len(lines))
                if lines[i].startswith("- ")), len(lines))
    return "\n".join(lines[start:end])


def test_export_artifacts_single_source():
    """EXPORT_ARTIFACTS — генератор-декларируемый список (issue #1203):
    все три имени присутствуют в каждом перечислении артефактов —
    AGENTS-swarm.md («Knowledge index» и «Store summaries in git»),
    профиль documentation (канонический skills/profiles/ и активный
    .opencode/ экземпляры), pin-списки scan_anchors.py
    (EXCLUDE_LINE_REF, GENERATED_SECTION_REF). Рассинхрон любого места
    с генератором краснеет здесь."""
    assert export_knowledge.EXPORT_ARTIFACTS == (
        "skynet/knowledge-records.yaml",
        "skynet/knowledge-adr.yaml",
        "skynet/knowledge-map.md")
    # перечисления ссылаются и полным путём, и голым именем
    short = [a.rsplit("/", 1)[1] for a in export_knowledge.EXPORT_ARTIFACTS]

    with open(os.path.join(_SKYNET_DIR, "AGENTS-swarm.md"), encoding="utf-8") as fh:
        swarm = fh.read()
    for place in (_swarm_section(swarm, "## Store summaries in git"),
                  _swarm_bullet(swarm, "- **Knowledge index**:")):
        for name in short:
            assert name in place, (name, "AGENTS-swarm.md: перечень без %s" % name)

    for rel in (os.path.join("skills", "profiles", "documentation", "SKILL.md"),
                os.path.join(".opencode", "skills", "documentation", "SKILL.md")):
        path = os.path.join(_REPO_DIR, rel)
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        for name in short:
            assert name in text, (name, "%s: перечень без %s" % (rel, name))

    sys.path.insert(0, os.path.join(_MODULE_DIR, "tools"))
    import scan_anchors  # noqa: E402

    for pins in (scan_anchors.EXCLUDE_LINE_REF, scan_anchors.GENERATED_SECTION_REF):
        for artifact in export_knowledge.EXPORT_ARTIFACTS:
            assert artifact in pins, \
                (artifact, "scan_anchors.py: pin-список без %s" % artifact)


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
    # кампан-ключи (V-NNN, F-Cn, «stream/wave/tranche», B65, окна W1..W5) —
    # вне экспорта до переписывания summaries в slug-языке (issue #1203)
    ("bug:tools:load-nul-swallow", False),
    ("bug:tests:isolated-db-guard", False),
    ("decision:meta:refactor-map-phases", False),
    ("fact:testing:perf-profile", False),
    ("proc:testing:gc-details-rework", False),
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
