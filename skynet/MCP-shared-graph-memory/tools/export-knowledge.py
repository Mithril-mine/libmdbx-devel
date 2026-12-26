#!/usr/bin/env python3
"""Экспорт проектных знаний живой MCP-памяти в git (skynet/, самодостаточный слой).

Читает живую БД shared-graph-memory (read-only) и генерирует:
  skynet/knowledge-records.yaml  — машинный дамп (records + links + vocab);
  skynet/knowledge-adr.yaml      — машинный дамп ADR (архитектурные решения);
  skynet/knowledge-map.md        — человеко/агент-читаемая карта знаний (мета).

Классификация: в git уходят проектные и мета-записи (core/build/testing/tools/
memory/practice/meta/bug/decision/proc по разрешённым префиксам, включая
процедурные слои testing/delegation/verification) и ADR целиком, а роевые
(fact:swarm:*), события (event:*), сессионное состояние (context-breadcrumbs,
state, снимки контекста) и рабочие todo — остаются вне git (в живой памяти /
workspace).

Регенерация: python3 tools/export-knowledge.py [--db PATH] [--out DIR]
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from mcp import Store  # noqa: E402
from mcp import libmdbx as mdbx  # noqa: E402

MODULE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_DB = os.path.expanduser("~/.local/share/shared-graph-memory/db.mdbx")
DEFAULT_OUT = os.path.join(MODULE_DIR, "..")  # репозиторий/skynet

ALLOWED_PREFIXES = (
    "fact:core:", "fact:build:", "fact:testing:", "fact:tools:",
    "fact:meta:", "fact:memory:", "fact:practice:",
    "decision:memory:", "decision:meta:",
    "proc:memory:", "proc:meta:", "proc:practice:",
    "proc:testing:", "proc:delegation:", "proc:verification:",
    "bug:",
)
EXCLUDED_KEYS = {
    # в алфавитном порядке: новая запись встаёт по месту, а не в конец
    # записи, чьи summaries несут кампан-идентификаторы — V-NNN; F-формы
    # F-Cn, R-Cn, F-Vn-m, F-Vn[A-Z]-m (напр. F-V13B-1); «stream/wave/tranche»;
    # B\d\d (B65, kb_B56); окна W1..W5; SC-NN; PAIR-NN; P1..P7 — классы
    # обязательств верификационной кампании (профили прогона P0/P1 —
    # ci-state, corpus-organization — не кампан-иды) — против правила
    # «summaries в slug-языке» (AGENTS.md «Campaign findings»,
    # AGENTS-swarm.md «The store's export into git»); переписываются в
    # slug-языке — фоновая задача, до тех пор вне экспорта (issue #1203)
    "bug:api-env:syncbytes-truncation",
    "bug:api-get-cached:offset-unbounded",
    "bug:api-txn-data:put-dangling-cursor",
    "bug:cursor-mut:fix-parent-cursor",
    "bug:cursor:distance-eof-hard",
    "bug:cursor:estimate-past-end",
    "bug:cursor:key-equal-miss",
    "bug:cursor:set-range-past",
    "bug:cxx:erroneous-empty-source",
    "bug:cxx:inline-api-missing",
    "bug:cxx:printable-ascii",
    "bug:defrag:adopted-txn-midtxn",
    "bug:defrag:stuck-retry-noobstacles",
    "bug:defrag:timelimit-goal-gate",
    "bug:dxb:geo-wrap",
    "bug:dxb:pagesize-discovery-blindspot",
    "bug:dxb:readahead-anchor-overflow",
    "bug:dxb:sync-locked-exception",
    "bug:gc:crafted-interior-disorder",
    "bug:global:rthc-postfini-reuse",
    "bug:issue485:final-rollup",
    "bug:lck:replaced-lck-copy",
    "bug:meta:dxb-bootid-geo",
    "bug:meta:troika-dump-tail",
    "bug:mvcc-readers:cleanup-dead-negative",
    "bug:mvcc:cached-oldest-forged",
    "bug:node:crafted-offset-guard",
    "bug:osal:win-ior-drain",
    "bug:osal:win-readonly-grow",
    "bug:page-iov:max-io-bytes",
    "bug:page-ops:subpage-threshold-assert",
    "bug:page-ops:unspill-error-flag",
    "bug:page-split:root-shift-oob",
    "bug:tests:isolated-db-guard",
    "bug:tools:cli-exit-message",
    "bug:tools:copy-signal-options",
    "bug:tools:drop-abort-terminated",
    "bug:tools:load-isxdigit-signed",
    "bug:tools:load-nul-swallow",
    "bug:tools:logger-null-fmt",
    "bug:tools:stat-reader-exit",
    "bug:tree-cutoff:dump-position-latent",
    "bug:tree-ops:bunches-removal-build",
    "bug:txn:dbi-update-lock",
    "bug:txn:rename-undo-nested",
    "decision:meta:refactor-map-phases",
    "decision:meta:refactor-map-scanner",
    "fact:core:verification-state",
    "fact:testing:perf-profile",
    "proc:memory:context-snapshot",  # сессионное/рабочее состояние — вне git; снимки dump_context()
    "proc:meta:context-breadcrumbs",  # сессионное/рабочее состояние — вне git
    "proc:meta:refactor-map-pilot",
    "proc:meta:state",  # сессионное/рабочее состояние — вне git
    "proc:practice:superpowers-integration",  # агентская методология (рой), доки в workspace
    "proc:testing:gc-details-rework",
    # defensive: префикса proc:todo: в allow-list нет (случай расширения allow-list)
    "proc:todo:mcpx-diagnostics",
}

# единый, генератор-декларируемый список артефактов экспорта (issue #1203):
# перечисления в AGENTS-swarm.md («Knowledge index», «Store summaries in
# git», «The store's export into git»), skills/profiles/documentation/SKILL.md
# и его активная копия .opencode/skills/documentation/SKILL.md, pin-списки
# tools/scan_anchors.py (EXCLUDE_LINE_REF/GENERATED_SECTION_REF) проверяются
# на рассинхрон с этим списком тестом (test_export_knowledge.py)
EXPORT_ARTIFACTS = (
    "skynet/knowledge-records.yaml",
    "skynet/knowledge-adr.yaml",
    "skynet/knowledge-map.md",
)
RECORDS_YAML, ADR_YAML = EXPORT_ARTIFACTS[:2]


def included(key: str) -> bool:
    if key in EXCLUDED_KEYS:
        return False
    return any(key.startswith(p) for p in ALLOWED_PREFIXES)


def collect(store: Store) -> tuple:
    records = {}
    with store.env.begin(readonly=True) as txn:
        cur = txn.cursor(store.dbi(txn, "records"))
        rc, k, v = cur.get(mdbx.CURSOR_FIRST)
        while rc == mdbx.RC_SUCCESS:
            key = k.decode()
            if included(key):
                body = json.loads(v.decode())
                records[key] = {
                    "key": key,
                    "type": key.split(":", 1)[0],
                    "date": body.get("date"),
                    "importance": body.get("importance"),
                    "summary": body.get("summary"),
                }
            rc, k, v = cur.get(mdbx.CURSOR_NEXT)
        vocab = {"modules": [], "topics": []}
        cur = txn.cursor(store.dbi(txn, "vocab"))
        rc, k, _ = cur.get(mdbx.CURSOR_FIRST)
        while rc == mdbx.RC_SUCCESS:
            text = k.decode()
            if text.startswith("module:"):
                vocab["modules"].append(text[7:])
            elif ":" in text:
                vocab["topics"].append(text)
            rc, k, _ = cur.get(mdbx.CURSOR_NEXT)
    # связи только между включёнными записями
    links = []
    for key in records:
        try:
            g = store.graph(key, depth=1)
        except Exception:  # noqa: BLE001
            continue
        for e in g["edges"]:
            if e["subject"] in records and e["object"] in records:
                links.append(e)
    seen = set()
    uniq = []
    for e in links:
        sig = (e["subject"], e["predicate"], e["object"])
        if sig not in seen:
            seen.add(sig)
            uniq.append(e)
    return sorted(records.values(), key=lambda r: r["key"]), uniq, vocab


def collect_adr(store: Store) -> list:
    """Все ADR таблицы ``adr`` (через публичные adr_outline/adr_get — таблица
    опциональна на старых схемах: её отсутствие даёт пустой список)."""
    out = []
    for head in store.adr_outline():
        body = store.adr_get(head["name"])
        body["name"] = head["name"]
        out.append(body)
    return sorted(out, key=lambda a: a["name"])


def write_yaml(path: str, records, links, vocab) -> None:
    lines = [
        "# Экспорт проектных знаний живой MCP-памяти (генерируется).",
        "# Регенерация: python3 skynet/MCP-shared-graph-memory/tools/export-knowledge.py",
        f"# generated_at: {time.strftime('%Y-%m-%d %H:%M UTC', time.gmtime())}",
        "",
        "vocab:",
        "  modules:",
    ]
    for m in sorted(vocab["modules"]):
        lines.append(f"    - {m}")
    lines.append("  topics:")
    for t in sorted(vocab["topics"]):
        lines.append(f"    - {t}")
    lines.append("")
    lines.append("records:")
    for r in records:
        lines.append(f"- key: {r['key']}")
        lines.append(f"  type: {r['type']}")
        if r["date"]:
            lines.append(f"  date: {r['date']}")
        if r["importance"] is not None:
            lines.append(f"  importance: {r['importance']}")
        summary = (r["summary"] or "").strip().replace("\n", " ")
        # yaml-двойные кавычки требуют экранирования: '"', '\', управляющие —
        # json.dumps даёт совместимый с YAML double-quoted скаляр (gh0433)
        lines.append("  summary: " + json.dumps(summary, ensure_ascii=False))
    lines.append("")
    lines.append("links:")
    for e in links:
        lines.append(f"- subject: {e['subject']}")
        lines.append(f"  predicate: {e['predicate']}")
        lines.append(f"  object: {e['object']}")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def write_adr_yaml(path: str, adrs) -> None:
    lines = [
        "# Экспорт ADR живой MCP-памяти в git (генерируется).",
        "# Регенерация: python3 skynet/MCP-shared-graph-memory/tools/export-knowledge.py",
        f"# generated_at: {time.strftime('%Y-%m-%d %H:%M UTC', time.gmtime())}",
        "",
        "adr:",
    ]
    for a in adrs:
        lines.append("- name: " + json.dumps(a["name"], ensure_ascii=False))
        for field in ("title", "status", "date"):
            if a.get(field):
                lines.append(f"  {field}: "
                             + json.dumps(str(a[field]), ensure_ascii=False))
        for field in ("context", "decision", "consequences"):
            if a.get(field):
                lines.append(f"  {field}: "
                             + json.dumps(str(a[field]).strip().replace("\n", " "),
                                          ensure_ascii=False))
        sections = a.get("sections") or {}
        if sections:
            lines.append("  sections:")
            for name in sorted(sections):
                lines.append("    " + json.dumps(name, ensure_ascii=False) + ": "
                             + json.dumps(str(sections[name]).strip().replace("\n", " "),
                                          ensure_ascii=False))
        lines.append("")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines).rstrip() + "\n")


def write_map(path: str, records, links, vocab) -> None:
    by_domain = {}
    for r in records:
        domain = r["key"].split(":", 2)[1]
        by_domain.setdefault(domain, []).append(r)
    by_link = {}
    for e in links:
        by_link.setdefault(e["subject"], []).append(
            "%s -> %s" % (e["predicate"], e["object"]))
    L = ["# Knowledge map (meta) — libmdbx shared knowledge",
         "",
         "Слой знаний о знаниях для работы над проектом. Самодостаточен:",
         "агент с чистым клоном этого репозитория находит здесь всё нужное.",
         "",
         "_Сгенерирован_: `skynet/MCP-shared-graph-memory/tools/export-knowledge.py`.",
         "_Регенерация после изменений живой памяти_: те же команда.",
         "",
         "## Где что лежит",
         "",
         "| Куда | Что |",
         "| --- | --- |",
         "| `docs/engineering/` | человеко-ориентированные доки (архитектура, сборка, структура, C++ API, тесты, бэклог техдолга…) |",
         "| `%s` | машинный экспорт записей + связей + словаря (allow-list "
         "`ALLOWED_PREFIXES`/`EXCLUDED_KEYS` в `tools/export-knowledge.py` "
         "модуля; вне git — роевые записи, события и сессионное/рабочее "
         "состояние) |" % RECORDS_YAML,
         "| `%s` | машинный экспорт ADR (архитектурные решения) из живой "
         "памяти |" % ADR_YAML,
         "| этот файл | карта знаний (мета) |",
         "| `skynet/MCP-shared-graph-memory/` | модуль памяти (Store, схема, SKILL, тулзы) |",
         "| `skynet/git-history-policy.md` | правило перезаписи истории/публикации |",
         "| `skynet/fix-review-cycle.md` | цикл «правка — ревью» субагентов: роли, шаги, промпт ревьюера |",
         "| вне git: `~/skynet/` | роевое (протоколы, роли, миссия, координация) + BOOTSTRAP (операционная точка входа) |",
         "",
         "## Словарь доменов",
         "",
         "| Домен | Содержание |",
         "| --- | --- |",
         "| core | инварианты движка, структуры данных, синхронизация, слоты читателей, меты, traps, perf, USDT |",
         "| build | опции сборки, CMake-особенности |",
         "| testing | организация тестов, CI-состояние, профиль длительностей |",
         "| tools | фиксы инструментов (mdbx_load stdin и т.п.) |",
         "| practice | проверенные clang-инварианты сканера, консультации Алисы |",
         "| memory | дизайн/решения модуля MCP-памяти (backup-tiers, readonly, durability, инцидент) |",
         "| meta | знания о знаниях: карта, паспорт данных карты, инвентарь архива, жизненный цикл AST |",
         # домены расширенного экспорта (issue #1203); домены, чьи записи
         # исключены как кампан-идентификаторы (EXCLUDED_KEYS), в словарь
         # не входят — после регенерации секций с ними не будет
         "| api-cursor | контракты bunch-операций курсора API (отравление состояния транзакции) |",
         "| ci | дефекты CI-клеток (mingw i686, CRT-free MSVC Debug) |",
         "| cursor | поведение DUPSORT-курсора (ALLDUPS с одним значением, PREV после miss-парковки) |",
         "| delegation | постоянный протокол делегирования (test-first, repro-first, план проверки) |",
         "| gc | dense-packing solver и хранение retired (замкнутая форма решения, ретраи, рефутации) |",
         "| issue485-fix-campaign | уроки фиксов кампании [issue #485]"
         "(https://github.com/Mithril-mine/libmdbx-devel/issues/485)"
         " (границы m3-shift root-split/collapse) |",
         "| sanitizer | гонка poison-очистки слотов с живостью write-txn (ASAN/Valgrind) |",
         "| tests | дефекты тест-инфраструктуры (изоляция копий, ledger слотов читателей) |",
         "| txn-ro | read-only-транзакции: порядок видимости записей при commit (reader-corrupted-under-commit) |",
         "| verification | методология верификационных кампаний (эффективность, ловушки дифф-харнесов) |",
         "",
         "## Записи по доменам",
         ""]
    for domain in sorted(by_domain):
        L.append("### %s" % domain)
        L.append("")
        for r in by_domain[domain]:
            imp = r["importance"] if r["importance"] is not None else "?"
            L.append("- **`%s`** (%s, %s, imp %s): %s"
                     % (r["key"], r["type"], r["date"] or "?",
                        imp, (r["summary"] or "").strip()))
            for rel in by_link.get(r["key"], []):
                L.append("    - `%s`" % rel)
        L.append("")
    L += [
        "## Провенанс",
        "",
        "- Архив роя `.archive/mcp-memory-dump.yaml` (25.09, 126 сущностей/104 связи) —",
        "  дистилляция в домены выполнена 27.09 (`proc:meta:archive-distillation`);",
        "  рабочее состояние роя (ящики/реестры/статусы) в знания не переносится.",
        "- Данные codegraph верифицированы (`fact:meta:map-data-passport`).",
        "- События после дистилляции (CI-фикс, консолидация веток) — в живой памяти;",
        "  журнал ведётся также в `~/BOOTSTRAP.md`.",
        "",
        "## Процедура обновления",
        "",
        "1. Внести изменения через `safe_store`/`recall` (SKILL.md модуля).",
        "2. Перегенерировать: `python3 skynet/MCP-shared-graph-memory/tools/export-knowledge.py`.",
        "3. Закоммитить обновлённые `%s`, `%s` и этот файл."
        % (RECORDS_YAML, ADR_YAML),
        "",
    ]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(L))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", default=DEFAULT_DB)
    ap.add_argument("--out", default=DEFAULT_OUT)
    args = ap.parse_args()
    out = os.path.abspath(args.out)
    with Store(args.db, readonly=True, _skip_sync_thread=True) as store:
        records, links, vocab = collect(store)
        adrs = collect_adr(store)
    os.makedirs(out, exist_ok=True)
    records_path, adr_path, map_path = (
        os.path.join(out, os.path.basename(a)) for a in EXPORT_ARTIFACTS)
    write_yaml(records_path, records, links, vocab)
    write_adr_yaml(adr_path, adrs)
    write_map(map_path, records, links, vocab)
    print("exported %d records, %d links, %d adr, %d modules, %d topics -> %s"
          % (len(records), len(links), len(adrs), len(vocab["modules"]),
             len(vocab["topics"]), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
