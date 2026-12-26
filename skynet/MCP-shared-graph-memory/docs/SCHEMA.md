# SCHEMA — структура хранилища MCP-shared-graph-memory

> Схема DBI, формирование ключей, форматы записей и API.
> Эволюционировала из исходной спецификации владельца; целочисленные индексы
> — по `docs/DESIGN.md`.

## 1. Таблицы (DBI) — 39

| DBI | Флаги | Ключ → Значение | Назначение |
|---|---|---|---|
| `records` | DEFAULTS | канонический ключ → JSON body | основные записи |
| `vocab` | DEFAULTS | `module:{m}` / `{m}:{topic}` → `{}` | контролируемый словарь |
| `history` | DEFAULTS | `_history:{key}:{ts}` → JSON | версии записей |
| `ids` | DEFAULTS | record_key → uint64 id | key → id |
| `id2key` | INTEGERKEY | uint64 id → record_key | id → key |
| `inverted` | DUPSORT\|DUPFIXED\|INTEGERDUP | term → set of uint64 id | постинг-списки |
| `links` | DUPSORT\|DUPFIXED\|INTEGERDUP | `subject_id\0predicate` → set of object_id | граф связей |
| `simhash` | INTEGERKEY | uint64 id → uint64 hash | дедупликация (Hamming ≤ 3) |
| `access` | INTEGERKEY | uint64 id → 24 B: score+last_access+count | LRU/тиринг |
| `archive` | DEFAULTS | record_key → JSON | миграция cold-записей |
| `meta` | DEFAULTS | `next_id` → uint64; `schema_ver` → str; `map_repo`/`map_revision`/`map_scanned_at`/`map_error`/`map_error_target`/`map_error_at` → str | sequence id; версия схемы (SCHEMA_VERSION); репозиторий/ревизия/время догоняющего скана карты и запись его последнего сбоя (пишет `tools/catch_up_scan.py`) |
| `symbols` | DEFAULTS | fq-имя символа → JSON | карта исходников (codegraph) |
| `call_edges` | DUPSORT | `caller_id` → JSON `{kind, resolved, ambiguous, callee}` | вызовы (syntax/semantic) |
| `call_edges_rev` | DUPSORT | `callee_id` → `caller_id` | обратные рёбра (impact) |
| `groups` | DUPSORT | `group:{kind}:{name}` → set member_key | фасеты (подсистемы/темы) |
| `sym_ids` | DEFAULTS | symbol_key → uint64 id | стабильный id символа (sequence) |
| `sym_id2key` | INTEGERKEY | uint64 id → symbol_key | обратное отображение символа |
| `sym_aliases` | DEFAULTS | old_symbol_key → new_symbol_key | переименования (жизненный цикл) |
| `regions` | DEFAULTS | `region:{module}:{n}` → JSON | #if-дерево (1131 регионов) |
| `uncovered` | DEFAULTS | `uncovered:{module}:{n}` → JSON | uncovered-острова смысла (433) |
| `links_in` | INTEGERKEY | uint64 id → uint64 count | денормализованный счётчик входящих рёбер (ускоряет score/stats) |
| `coverage` | DEFAULTS | `coverage:{test_id}` → JSON `{symbols, pct}` | покрытие теста (символы fn:/type:/macro:) |
| `project_files` | DEFAULTS | `rel_path` → JSON `{kind, lang, module, deps}` | карта проекта (весь репо: cmake/scripts/docs/ci/config) |
| `file_deps` | DEFAULTS | `file:{rel}` → JSON `[dep_rel]` | рёбра файл→файл (include/import/source/ссылка/workflow) |
| `probes` | DEFAULTS | `probe:{tag}` → JSON | SystemMap: реестр зондов (usdt/bookmark/injected/dev_assert), status |
| `call_traces` | DEFAULTS | `caller` → JSON `{callee: count}` | наблюдаемые вызовы (runtime traces) |
| `call_traces_rev` | DUPSORT | `callee` → `caller` | обратные рёбра observed-вызовов |
| `adr` | DEFAULTS | `adr:{name}` → JSON | архитектурные решения (context/decision/consequences/sections) |
| `bridge` | DEFAULTS | `bridge:{our_key}` → JSON | мост с codebase-memory-mcp (наш fq-ключ ↔ узел CBM) |
| `branches` | DEFAULTS | `branch:{layer}` → JSON | слои веток (нелинейное версионирование БЗ, см. BRANCHES.md) |
| `sys_headers` | DEFAULTS | `hdr:{name}` → JSON `{name, path, provides, in_configs}` | системный include-граф: PROVIDES (см. CODEGRAPH.md «Системный include-граф») |
| `sys_refs` | DEFAULTS | `sysref:{symbol}` → JSON `{headers:[...]}` | инвертированный индекс: системный символ → заголовки |
| `sys_uses` | DUPSORT | `file:{rel}` → sysref-символ | USES_SYS: файл → используемые системные символы |
| `sys_uses_body` | DEFAULTS | `file:{rel}` → JSON `{sys_refs, unresolved}` | полное тело sys-использования файла |
| `anchors` | DEFAULTS | `anchor:{tag}` → JSON | явные якоря кода: слаг → файл, строка, объемлющий символ карты, контекст |
| `coverage_blocks` | DEFAULTS | `coverage_blocks:{test_id}:{sym}` → JSON `[blocks]` | блочная детализация покрытия теста |
| `covered_by` | DEFAULTS | `covered_by:{sym}` → JSON `[test_id]` | обратный индекс: какие тесты защищают символ |
| `test_metrics` | DEFAULTS | `test_metrics:{test_id}` → JSON окно истории | длительности/флаки (скользящее окно) |
| `ci_jobs` | DEFAULTS | `{workflow}/{job}` → JSON | параметры CI-джоб (matrix/scope/tests_hint) |

> **Ограничение модели** (sys-*): описывается доступность в конкретной
> конфигурации **toolchain** (win32-mingw / clang-cl / cygwin дают разные
> наборы символов даже на одной ОС). «Нет в ответе» ≠ «отсутствует на
> платформе»: символ может приходить из не-просканированного include,
> резолвиться транзитивно или через макрос. Негативные запросы не
> предоставляются.

Зарезервировано дизайном (CODEGRAPH.md), данные появятся с коллекторами:
`probes` — добавляются аддитивно (§1.1). Реализованы коллекторы:
`test_metrics` (tools/collect_test_metrics.py, ctest XML/LastTest.log → окно
длительностей), `coverage` (tools/collect_coverage.py: lcov/llvm-cov →
тест→символы + covered_by), `ci_jobs` (tools/map_ci_jobs.py:
.github/workflows/*.yml → matrix/scope/tests), `project_files`/`file_deps`
(tools/scan_project.py → project-map.json: cmake/scripts/docs/ci/config,
загрузка `load_map.py --project`) — методы Store + MCP-инструменты.

`mdbx_env_set_option(env, MDBX_opt_max_db, 32)`. Одна write-транзакция на операцию
(в т.ч. LRU-касания — батчем, см. §8).

Регионы и uncovered загружаются `load_map.py` из merged-артефакта
(`tools/artifacts/codegraph.json`), читаются через MCP `cg_regions`/
`cg_region`/`cg_uncovered`; перегенерируемы и затираются `--replace`.

Числовые id записей, символов и якорей (ключ `anchor:{slug}`) выделяются из
**общего** счётчика `meta/next_id`: links/coverage оперируют единым числовым
пространством, пересечение диапазонов было бы неоднозначностью
(`_sym_id_locked`).

### 1.1 Расширение схемы (аддитивное)

Схема рассчитана на **наращивание**: новые таблицы добавляются одной строкой в
`Store.TABLES` (`store.py`) с флагами (`DEFAULTS`/`INTEGERKEY`/`DUPSORT|...`).
Ожидаемые расширения: карта исходных текстов и функциональных блоков (для
рефакторинга C→C++), длительности тестов. Правила:
- таблицы открываются один раз при старте (`open_dbi(CREATE)`) — добавлять можно
  и в рантайме (libmdbx поддерживает создание именованных DBI в любой момент);
- под новые таблицы держать запас `maxdbs` (сейчас 32, используется 18);
- кодирование существующих строк (`access`, `ids`) централизовано в
  `pack_access`/`unpack_access` — смена формата затрагивает одно место;
- при необходимости схема может управляться через MCP (новый инструмент,
  работающий поверх `open_dbi`) — единый реестр `TABLES` это уже позволяет.
- структурный слой (symbols/call_edges/groups) заполняется автогенераторами
  (`tools/scan_symbols.py` + `tools/load_map.py`), API — методы `map_*`
  (`Store`), детерминированные и перегенерируемые (см. `docs/CODEGRAPH.md`).
- многоконфигурационные символы: поле `implementations` внутри значения
  symbols (не отдельная таблица) — схема не меняется; `in_configs`/
  `configs` фаcеты также в значении.

### Ключевые решения (обоснование — в `DESIGN.md`)

- **dupsort живёт только в двух таблицах** (`inverted`, `links`) и только как
  постинг-набор целых id `uint64` — это снимает лимит ~2022 B на значение
  (корень инцидента B48).
- `id2key`/`simhash`/`access` — `INTEGERKEY` (быстрые компактные числовые ключи).
- Прикладной лимит значения записи — 16 MiB (`Store(max_value_bytes=...)`).

## 2. Формирование ключей

### 2.1 Структура

```
{тип}:{модуль}:{тема}
```

- **тип** — `decision` \| `bug` \| `proc` \| `bottleneck` \| `fact` \| `event`;
- **модуль** — из контролируемого словаря (см. §2.4 «Домены знаний»);
- **тема** — 1–3 нормализованных слова через дефис, из словаря, ≤ 30 символов.

### 2.3 Домены знаний

Знания делятся на домены; **домен кодируется модулем** ключа (схема ключа
остаётся `тип:модуль:тема`, новый сегмент не вводится). Это позволяет запросам
роя и общим практикам сосуществовать: выборка по домену = выборка по модулю.

| Домен | Модули | Содержимое |
|---|---|---|
| **0. meta** (нулевой, обязательный) | `meta` | знания о знаниях: карта, схема, процедуры, самонаблюдения |
| **1. general** | `practice` | общие практики и принципы (Кайдзен, методологии) |
| **2. swarm** | `swarm`, `coordination` | рой и протоколы (доки — в skynet-draft) |
| **3. project** | `crypto`, `network`, `storage`, `ui`, `build`, `testing`, `review`, `platform`, `core`, `memory` | проект libmdbx |
| **4. todo** | `todo` | неклассифицированное, ждёт разбора |
| **5. archive** | `archive` | устаревшее/legacy (хранится, не импортируется) |

Модули доменов 0–5 входят в `DEFAULT_MODULES` (`normalize.py`) и доступны сразу.
Карта доменов хранится в записи `fact:meta:knowledge-map` (самописание памяти).

### 2.2 Нормализация (детерминированная)

1. lowercase + NFKC;
2. kebab-case (слова через дефис);
3. без артиклей/предлогов/союзов (en+ru стоп-слова);
4. без версий платформы и дат в теме (токены с цифрами отбрасываются);
5. максимум 3 слова, длина темы ≤ 30 символов;
6. проверка по словарю: модуль и тема должны существовать в `vocab`;
7. если нет — ошибка `invalid`, агент должен вызвать `vocab_add`.

### 2.3 Anti-patterns (запрещено)

- Свободный текст в ключе.
- Синонимы в одном словаре («testing» и «tests» одновременно).
- Изменение арности (2 или 4 сегмента вместо 3).
- Вложенные двоеточия в теме.
- Дата или версия в ключе.

## 3. Формат записи (JSON body в `records`)

```json
{
  "type": "bug",
  "summary": "1–3 предложения, без воды",
  "importance": 0.7,
  "date": "2026-09-25",
  "_id": 42,
  "_terms": ["segfault", "arm64"]
}
```

`summary`, `importance`, `date` — пользовательские; `_id`, `_terms` — служебные
(индексация, обновление inverted). `Связи` в теле НЕ хранятся — управляются
`link`, в человекочитаемых выводах строятся из `graph`.

## 4. API процедур (MCP tools)

Полный список и сигнатуры — в `SKILL.md`. Кратко:

| Процедура | Поведение |
|---|---|
| `safe_store` | normalize → merge (старая версия → `history`) или SimHash-дедуп (`conflict`) → создание + индексация (ids/id2key/inverted/simhash/access) в одной write-txn |
| `recall(pattern, limit≤10)` | prefix-скан `records` + композитный score |
| `search(query)` | термы → пересечение постинг-списков `inverted` → score |
| `lookup(term)` | точный поиск по `inverted` → ключи |
| `link` / `unlink` | Рёбра `{sid}\0pred` → oid и обратное `{oid}\0back:pred` → sid |
| `graph(key, depth≤3)` | BFS по связям, дедуп рёбер |
| `vocab_add` / `vocab_find` | пополнение/поиск словаря (fuzzy) |
| `vocab_list` / `keys_list` | реестр словаря (модули/темы) / ключи записей по префиксу (в отличие от recall, cap которого — 10 записей; limit=0 — без лимита, как у соседних листингов) |
| `dump_context` / `restore_context` | снимок `proc:memory:context-snapshot` |
| `gc(dry_run, archive)` | тиринг hot/warm/cold; archive перемещает cold в `archive` |
| `purge(keys)` | явное удаление записи + всех её индексов и связей |
| `stats()` | количество/типы/средняя важность/top-linked/словарь |

## 5. CLI-утилиты (`python -m mcp.cli`)

```
dump   [--type T] [--module M] [--key K]
stats
graph  --key K [--depth N] [--format json|dot]
audit
gc     [--execute] [--archive] [--threshold F]
vocab  [--add module|topic --value V] [--find Q]
purge  KEY [KEY ...]
keys   [--pattern P] [--limit N]
```

## 6. Жизненный цикл записи

```
Создание:   safe_store → normalize → vocab check → SimHash-дедуп →
            records + ids/id2key + inverted(terms→id) + simhash + access  [1 txn]
Обновление: safe_store → old → history; body → records; terms diff → inverted
Конфликт:   близкий SimHash (Hamming ≤ 3) → "conflict: {key}" → агент решает
Удаление:   purge → records/ids/id2key/inverted/simhash/access + связи → чистка
Архив:      gc(archive=true) → cold-записи в `archive`, из `records` удаляются
```

## 7. Лимиты (измерены на 4K-странице)

| Сущность | Лимит |
|---|---|
| Ключ | ≈ ½ страницы (~2022 B @4K) — для наших ключей недостижимо |
| Значение в dupsort-таблице | ≈ ½ страницы — обходится INTEGERDUP-постингами |
| Значение в non-dupsort | до ~2 GiB; прикладной лимит Store — 16 MiB |
| Именованные таблицы | ≤ `MDBX_MAX_DBI` (32765) |

## 8. Синхронизация и транзакции

- **Sync-режим**: env открывается с `MDBX_SAFE_NOSYNC` — на коммите нет fsync,
  данные пишутся в page cache (переживают падение процесса; OS-краш откатывает
  к последнему steady-коммиту без потери целостности).
- **Пороги автосброса** (`mdbx_env_set_option`): `sync_bytes = 64 MiB`,
  `sync_period = 60 c` — движок сам делает steady-точку по объёму изменений или
  времени (пороги межпроцессные, общие для роя).
- **Фоновый тред** (`Store`): раз в секунду `mdbx_env_sync_poll` =
  `mdbx_env_sync_ex(force=false, nonblock=true)` — дешёвый опрос порогов.
  Транзакций не создаёт. На `close()` — stop+join и один финальный
  `mdbx_env_sync_ex(force=true)`.
- **LRU-касания батчем**: `recall`/`search` копят касания в памяти
  (in-memory rate-limit 60 с на запись) и сбрасывают **одной** write-txn —
  никаких N мелких транзакций на выдачу.
- **Инвариант потоков**: «один поток = одна активная транзакция» (TLS-слот
  читателя). Второй read-txn в том же потоке переиспользует слот первого →
  `MDBX_BAD_RSLOT`. Фоновый тред синка никогда не открывает транзакции.