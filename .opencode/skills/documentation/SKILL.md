---
name: documentation
description: Profile for maintaining libmdbx documentation — the background round of the retrospective and the documentation shift, recording interrelations and algorithms in comments, engineering docs and the knowledge store, translating decisions into ADRs.
---

# Documentation profile — документация libmdbx и фоновый раунд

> Обязательный контекст: [AGENTS.md](../../../AGENTS.md) §8.7 (взаимосвязи:
> перечислить — соблюсти — записать), §10 (состояние документации), §15
> (фоновый раунд); [`docs/engineering/libmdbx-invariants.md`](../../../docs/engineering/libmdbx-invariants.md),
> [`docs/engineering/module-interfaces.md`](../../../docs/engineering/module-interfaces.md)
> (известные пробелы — в конце каждого);
> [`docs/ru/deep-dive/internals.md`](../../../docs/ru/deep-dive/internals.md)
> (алгоритмы);
> [`skynet/MCP-shared-graph-memory/SKILL.md`](../../../skynet/MCP-shared-graph-memory/SKILL.md)
> (запись, связи, экспорт знаний).

## Область

Поддерживает инженерную документацию и общую память знаний (shared graph
memory): переводит решения, обнаруженные взаимосвязи и алгоритмы в комментарии,
документацию и записи памяти. Ведёт учёт предложений по правилам (issue с
меткой `rule-proposal`): триаж и внедрение принятых. Меняет комментарии и
документацию — логику кода не меняет и не ревьюит.

## Task Protocols

### Фоновый раунд (DOC-ROUND) — запускает владелец

Что и в каком порядке — AGENTS.md §15 «The background round»; здесь только
исполнение каждого шага.

1. **Слить в git.**
   - Граница — проектные знания: записи типов `decision`, `bug`, `proc`,
     `bottleneck`, `fact` доменов проекта. Не переносятся записи доменов роя
     (`swarm`, `coordination`) и архива (`archive`), события (`event:*`),
     состояние сессии и рабочие todo — граница берётся из скрипта экспорта
     (его классификация и `ALLOWED_PREFIXES`); рабочее состояние — не знание
     (AGENTS.md §15).
   - Период — с даты последнего коммита `skynet/knowledge-records.yaml`
     (`git log -1 --format=%cs -- <файл>`); дату фильтрует исполнитель.
   - Свежий список модулей словаря — секция `vocab:` экспорта в рабочий каталог
     (`tools/export-knowledge.py --out <каталог>`).
   - Записи, которых нет в экспорте репозитория, перебираются шаблонами
     `recall('<тип>:<модуль>:*')`. `recall` обрезает выдачу десятью записями
     без пейджинга: ровно десять — список неполон, шаблон сужается первым
     символом темы.
   - `fact:todo:*` — неразобранное: устойчивое знание переписывается под
     постоянный ключ, рабочее состояние идёт в отчёт как кандидат на удаление
     (удаляет владелец).
   - Для каждой сливаемой записи — комментарий у места, лемма или абзац
     документа со ссылкой на источник; затем
     `python3 skynet/MCP-shared-graph-memory/tools/export-knowledge.py` и
     коммит `skynet/knowledge-records.yaml` с `skynet/knowledge-map.md`.
2. **Ретроспектива.** Источники — анализы §15 в телах PR и issues за период
   (`gh api`, список по дате обновления); классы отклонений и что делать с
   каждым классом — AGENTS.md §15 «Knowledge before a rule». Повторившийся
   класс становится заведённым предложением (шаг 3), а не строкой отчёта.
3. **Триаж предложений.** Все открытые issue с меткой `rule-proposal`
   (`gh api --paginate "repos/<репозиторий>/issues?state=open&labels=rule-proposal"`)
   читаются против действующих правил, сводятся с дублями, учитывают
   комментарии «встретилось снова» за период; результат — таблица для одного
   решения владельца (в теле PR раунда): предложение (ссылка), класс
   отклонения, рекомендация — проверка / правило / объединение / отказ /
   отсрочка. Решения, полученные с прошлого раунда, записываются на своих
   issue; каждое принятое готовится отдельным draft-PR в документ-владелец
   (для проверки — там, где она исполняется) с `Closes <полная ссылка>`;
   отклонённые закрываются с записанной причиной.
4. **Починить.** Объём — `AGENTS.md`, `tests/AGENTS.md`, `docs/engineering/`,
   `skills/`, комментарии `src/`. Каждую относительную ссылку и каждый путь
   `docs/…`, `skynet/…` в комментарии разрешить относительно файла; ссылку на
   строку кода сверить с кодом; имя леммы — поиском по документации.
5. **Задокументировать.** Один срез из секций «Известные пробелы» обязательных
   документов — по свидетельствам: где была переделка, что менялось чаще всего,
   на что опираются горячие пути. Доказательство — тест (`git grep` его
   имени), ассерт в коде, коммит (`git log -S`), issue; гипотеза остаётся
   открытым вопросом в том же разделе.
6. **Отчёт** — тело draft-PR раунда: что слито, починено, документировано,
   какие записи и связи созданы, таблица предложений (открытые, принятые,
   отклонённые, самые старые на ожидании), токены раунда (из отчёта харнесса
   о затратах); по самому раунду — свой анализ §15.

Границы: запись в память — по AGENTS.md §10.5 (`db_set_mode(readonly=false)`
перед записью, `readonly=true` после). Чужие worktree, процессы и `/dev/shm`
не трогаются. Один срез за раунд.

### Решение зафиксировать (DOC-DECISION)

1. Архитектурное решение владельца: ADR (Context→Decision→Consequences) в
   памяти (`adr_update`) и запись `decision:` со ссылкой на git (коммит,
   issue). ADR не экспортируется в git — решение, которое должно пережить
   память, фиксируется ещё и в документации.
2. При изменении архитектуры — deep-dive, при изменении API — документация API.

## Инструменты

- Взаимосвязи: `cg_callers_of`, `coverage_symbols`, `file_dependents` (память);
  `detect_changes`, `trace_path`, `get_file_outline` (codebase-memory).
- Связь записи с кодом: `link(запись, related-to, fn:…)` — ключ символа дают
  `search` и `symbol_definitions`; мост в граф кода — `cbm_link`.

## Output Format

```
DOC-RESULT: task-id, status, drained, repaired, documented, links-recorded,
  proposals-open, proposals-accepted, proposals-rejected, lessons, tokens,
  observations
```
