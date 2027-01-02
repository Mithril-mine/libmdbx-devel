---
name: documentation
description: Profile for maintaining libmdbx documentation — the background round of the retrospective and the documentation shift, recording interrelations and algorithms in comments, engineering docs and the knowledge store, translating decisions into ADRs.
when_to_use: Используй для поддержки документации libmdbx — фоновый раунд ретроспективы, запись взаимосвязей и алгоритмов, ADR, экспорт знаний.
---

<!-- generated from skills/profiles/documentation/SKILL.md by tests/ci/sync_skills.py; do not edit -->

# Documentation profile — документация libmdbx и фоновый раунд

> Обязательный контекст: [AGENTS.md](../../../AGENTS.md),
> `@anchor:agents-md-interrelations` (взаимосвязи:
> перечислить — соблюсти — записать),
> `@anchor:agents-md-doc-map` (состояние документации),
> [skynet/AGENTS-swarm.md](../../../skynet/AGENTS-swarm.md) (фоновый раунд);
> [`docs/engineering/libmdbx-invariants/`](../../../docs/engineering/libmdbx-invariants),
> [`docs/engineering/module-interfaces.md`](../../../docs/engineering/module-interfaces.md)
> (известные пробелы — в конце каждого);
> [`docs/ru/deep-dive/internals.md`](../../../docs/ru/deep-dive/internals.md)
> (алгоритмы);
> [`skynet/MCP-shared-graph-memory/SKILL.md`](../../../skynet/MCP-shared-graph-memory/SKILL.md)
> (запись, связи, экспорт знаний);
> [`skynet/knowledge-codex.md`](../../../skynet/knowledge-codex.md) (процесс
> знания — обязателен для всех профилей),
> [`skills/shared/memory-hygiene/SKILL.md`](../../../skills/shared/memory-hygiene/SKILL.md).

## Область

Поддерживает инженерную документацию и общую память знаний (shared graph
memory): переводит решения, обнаруженные взаимосвязи и алгоритмы в комментарии,
документацию и записи памяти. Меняет комментарии и документацию — логику кода
не меняет и не ревьюит.

## Task Protocols

### Фоновый раунд (DOC-ROUND) — запускает владелец

Что и в каком порядке —
[skynet/AGENTS-swarm.md](../../../skynet/AGENTS-swarm.md),
«The background round»; здесь только исполнение каждого шага.

1. **Слить в git.**
   - Граница — проектные знания: записи типов `decision`, `bug`, `proc`,
     `bottleneck`, `fact` доменов проекта. Не переносятся записи доменов роя
     (`swarm`, `coordination`) и архива (`archive`), события (`event:*`),
     состояние сессии и рабочие todo — граница берётся из скрипта экспорта
     (его классификация и `ALLOWED_PREFIXES`); рабочее состояние — не знание
     (AGENTS.md, `@anchor:agents-md-self-improvement`).
   - Период — с даты последнего коммита `skynet/knowledge-records.yaml`
     (`git log -1 --format=%cs -- <файл>`); дату фильтрует исполнитель.
   - Свежий список модулей словаря — секция `vocab:` экспорта в рабочий каталог
     (`tools/export-knowledge.py --out <каталог>`).
   - Записи, которых нет в экспорте репозитория, перечисляются списком ключей
     `keys_list('<тип>:<модуль>:*')` — инструмент заведён ради этого
     перечисления: `recall` обрезает выдачу десятью записями без пейджинга,
     полный список ключей даёт только `keys_list`.
   - `fact:todo:*` — неразобранное: устойчивое знание переписывается под
     постоянный ключ, рабочее состояние идёт в отчёт как кандидат на удаление
     (удаляет владелец).
   - Для каждой сливаемой записи — комментарий у места, лемма или абзац
     документа со ссылкой на источник; затем
     `python3 skynet/MCP-shared-graph-memory/tools/export-knowledge.py` и
     коммит `skynet/knowledge-records.yaml`, `skynet/knowledge-adr.yaml`
     с `skynet/knowledge-map.md`.
2. **Ретроспектива.** Источники — анализы (AGENTS.md,
   `@anchor:agents-md-self-improvement`) в телах PR и issues за период
   (`gh api`, список по дате обновления); классы отклонений и что делать с
   каждым классом — AGENTS.md,
   `@anchor:agents-md-self-improvement` «Knowledge before a rule».
3. **Починить.** Объём — `AGENTS.md`, `tests/AGENTS.md`, `docs/engineering/`,
   `skynet/AGENTS-swarm.md`, `skills/`, комментарии `src/`. Каждую относительную
   ссылку и каждый путь `docs/…`, `skynet/…` в комментарии разрешить
   относительно файла; ссылки на якоря — сканером модуля памяти:
   `python3 skynet/MCP-shared-graph-memory/tools/scan_anchors.py --check . --no-out`;
   а ссылку «файл:строка» или на раздел документа по номеру — заменить якорем
   (тег в исходнике и слаг в тексте, AGENTS.md,
   `@anchor:agents-md-interrelations`) — гейт ссылку отвергает (E_LINE_REF,
   E_SECTION_REF), а не сверяет; имя
   леммы — поиском по документации.
4. **Задокументировать.** Один срез из секций «Известные пробелы» обязательных
   документов — по свидетельствам: где была переделка, что менялось чаще всего,
   на что опираются горячие пути. Доказательство — тест (`git grep` его
   имени), ассерт в коде, коммит (`git log -S`), issue; гипотеза остаётся
   открытым вопросом в том же разделе.
5. **Отчёт** — тело draft-PR раунда: что слито, починено, документировано,
   какие записи и связи созданы, предложения, токены раунда (из отчёта
   харнесса о затратах); по самому раунду — свой анализ (AGENTS.md,
   `@anchor:agents-md-self-improvement`).

Границы: запись в память — по
[skynet/AGENTS-swarm.md](../../../skynet/AGENTS-swarm.md), «The MCP servers»
(`db_set_mode(readonly=false)` перед записью, `readonly=true` после). Чужие
worktree, процессы и `/dev/shm` не трогаются. Один срез за раунд.

### Решение зафиксировать (DOC-DECISION)

1. Архитектурное решение владельца: ADR (Context→Decision→Consequences) в
   памяти (`adr_update`) и запись `decision:` со ссылкой на git (коммит,
   issue). ADR уходят в git следующим экспортом
   (`skynet/knowledge-adr.yaml`) — решение владельца о переносе исполнено;
   в документации фиксируется то, что должно пережить хранилище.
2. При изменении архитектуры — deep-dive, при изменении API — документация API.

## Инструменты

- Взаимосвязи: `cg_callers_of`, `coverage_symbols`, `file_dependents` (память);
  `detect_changes`, `trace_path`, `get_file_outline` (codebase-memory).
- Связь записи с кодом: `link(запись, related-to, fn:…)` — ключ символа дают
  `search` и `symbol_definitions`; мост в граф кода — `cbm_link`.

## Output Format

```
DOC-RESULT: task-id, status, drained, repaired, documented, links-recorded,
  proposals, lessons, tokens, observations
```
