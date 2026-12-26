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


def _doc_profile_commit_step(text):
    """Блок шага «…затем export-knowledge.py и коммит <артефакты>» профиля
    documentation: строки одного отступа от команды перечисления до его
    конца (образец — _swarm_bullet); имена вне этого блока проверку не
    проходят (в файле они встречаются и вне перечисления)."""
    lines = text.splitlines()
    start = next(i for i, ln in enumerate(lines)
                 if ln.strip().startswith(
                     "`python3 skynet/MCP-shared-graph-memory/"
                     "tools/export-knowledge.py`"))
    indent = lines[start][:len(lines[start]) - len(lines[start].lstrip())]
    end = start + 1
    while end < len(lines) and lines[end].startswith(indent) \
            and lines[end].strip():
        end += 1
    return "\n".join(lines[start:end])


def test_export_artifacts_single_source():
    """EXPORT_ARTIFACTS — генератор-декларируемый список (issue #1203):
    все три имени присутствуют в каждом перечислении артефактов —
    AGENTS-swarm.md («Knowledge index», «Store summaries in git» и
    «The store's export into git» — последний называет только
    knowledge-adr.yaml, «the ADRs whole»), профиль documentation
    (канонический skills/profiles/ и активный .opencode/ экземпляры),
    pin-списки scan_anchors.py (EXCLUDE_LINE_REF, GENERATED_SECTION_REF).
    Рассинхрон любого места с генератором краснеет здесь.
    presence-only: extra stale names are not detected."""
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
    # третий перечень AGENTS-swarm.md («The store's export into git»)
    # называет один артефакт — ADR экспортируются целиком
    assert "knowledge-adr.yaml" in \
        _swarm_section(swarm, "## The store's export into git"), \
        "AGENTS-swarm.md: в «The store's export into git» нет knowledge-adr.yaml"

    for rel in (os.path.join("skills", "profiles", "documentation", "SKILL.md"),
                os.path.join(".opencode", "skills", "documentation", "SKILL.md")):
        path = os.path.join(_REPO_DIR, rel)
        with open(path, encoding="utf-8") as fh:
            step = _doc_profile_commit_step(fh.read())
        for name in short:
            assert name in step, \
                (name, "%s: шаг коммита перечисления без %s" % (rel, name))

    sys.path.insert(0, os.path.join(_MODULE_DIR, "tools"))
    import scan_anchors  # noqa: E402

    for pins in (scan_anchors.EXCLUDE_LINE_REF, scan_anchors.GENERATED_SECTION_REF):
        for artifact in export_knowledge.EXPORT_ARTIFACTS:
            assert artifact in pins, \
                (artifact, "scan_anchors.py: pin-список без %s" % artifact)


def test_docstring_names_all_artifacts():
    """Docstring генератора держит ручную копию перечня артефактов:
    каждое имя EXPORT_ARTIFACTS присутствует в нём — рассинхрон
    (артефакт переименован, докстринг нет) краснеет здесь."""
    doc = export_knowledge.__doc__ or ""
    for artifact in export_knowledge.EXPORT_ARTIFACTS:
        assert artifact in doc, (artifact, "docstring без %s" % artifact)


@pytest.mark.parametrize("key,expected", [
    # новые префиксы раунда проходят (proc:testing/delegation/verification, bug: шире bug:core:)
    ("proc:verification:methodology-effectiveness", True),
    ("proc:testing:windows-macro-landmines", True),
    ("proc:delegation:protocol", True),
    ("bug:testing:issues-parallel-buserror-diskfull", True),
    # базовые allow-list-префиксы проходят
    ("fact:core:cpp-api-layer", True),
    ("proc:memory:durability-policy", True),
    # EXCLUDED_KEYS — нет
    ("proc:meta:context-breadcrumbs", False),
    ("proc:meta:state", False),
    ("proc:memory:context-snapshot", False),  # снимки dump_context()
    ("proc:todo:mcpx-diagnostics", False),
    ("proc:practice:superpowers-integration", False),
    # кампан-ключи (V-NNN, F-Cn, «stream/wave/tranche», B65, окна W1..W5,
    # SC-NN, P1..P7, PAIR-NN) — вне экспорта до переписывания summaries
    # в slug-языке (issue #1203)
    ("bug:tools:load-nul-swallow", False),
    ("bug:tests:isolated-db-guard", False),
    ("decision:meta:refactor-map-phases", False),
    ("fact:testing:perf-profile", False),
    ("proc:testing:gc-details-rework", False),
    ("bug:issue485:final-rollup", False),    # summary named two findings
    # by campaign ids; verification-state names tranche, P1..P7, PAIR-N
    ("fact:core:verification-state", False),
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
