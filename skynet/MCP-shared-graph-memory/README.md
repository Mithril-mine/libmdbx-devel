# MCP-shared-graph-memory — персистентная память роя на libmdbx

Общая память агентов роя (knowledge graph): решения, баги, процессы, узкие места
и факты о проекте. Хранит **устойчивые результаты**, не промежуточные рассуждения.

- Движок: [libmdbx](https://libmdbx.dqdkfa.ru) (ACID, MVCC, single-writer).
- Реализация: Python 3 + cffi (ABI-режим).
- Документация: [`SKILL.md`](SKILL.md) (использование агентом),
  [`docs/SCHEMA.md`](docs/SCHEMA.md) (схема DBI и форматы),
  [`docs/DESIGN.md`](docs/DESIGN.md) (постановка и проектирование),
  [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) (архитектура реализации).

## Структура

| Путь | Назначение |
|---|---|
| `mcp/libmdbx.py` | Низкоуровневый cffi-биндинг (MVal удерживает буферы iov_base) |
| `mcp/errors.py` | Контракт ошибок `error$CODE \| CLASS \| DESC \| ACTION \| RETRY` |
| `mcp/normalize.py` | Канонизация ключей `тип:модуль:тема` + контролируемый словарь |
| `mcp/index.py` | Токенизация + SimHash (64-бит) для дедупликации |
| `mcp/store.py` | Store: 23 таблицы, все операции, одна write-txn на операцию, бэкап и защита от удаления |
| `mcp/mcp_server.py` | MCP-сервер (JSON-RPC 2.0 над stdio), db_* инструменты интроспекции |
| `mcp/cli.py` | memory-cli (dump/stats/graph/audit/gc/vocab/purge/test-metrics/coverage/ci-jobs/backup/export/upgrade) |
| `tests/` | ~620 тестов |
| `tools/install.sh` | Безопасная установка (никогда не трогает db.mdbx/backups) |
| `tools/collect_test_metrics.py` | Коллектор test_metrics из ctest XML / LastTest.log (+ ci_jobs) |
| `tools/collect_coverage.py` | lcov / llvm-cov → coverage (тест→символы) + covered_by |
| `tools/map_ci_jobs.py` | Парсер `.github/workflows/*.yml` → ci_jobs (matrix/scope/tests) |
| `tools/catch_up_scan.py` | Догоняющий скан карты master — единая точка входа: автозапуск при старте сервера + вручную; ревизия в `meta`, журнал, предохранитель схемы (см. `docs/CODEGRAPH.md`, «Оркестратор») |
| `tools/scan_project.py` | Карта всего репозитория (cmake/scripts/docs/ci/config) → project-map.json |
| `tools/scan_probes.py` | Реестр зондов: MPROBE_*/DEV_ASSERT из src/ + USDT из probe-bus.md |
| `tools/scan_anchors.py` | Явные якоря кода: теги `@anchor` в исходниках и в документах (HTML-комментарий над заголовком, собирается каждым запуском) → `anchors.json` / таблица anchors; проверка ссылок `--check` — документы и комментарии исходников; новые ссылки «файл:строка» — отказ (E_LINE_REF); код-спан `:N` с числом или диапазоном, наследующий файл от предыдущей ссылки, — тоже отказ (E_LINE_REF); мёртвая относительная ссылка документа из LINK_SCOPE — отказ (E_LINK_DEAD, исключения — EXCLUDE_LINK_DEAD); несуществующий путь `docs/**`/`skynet/**` в комментарии `src/**` или `tests/*.{h,c}` — отказ (E_PATH_DEAD); ссылка на раздел документа по номеру — отказ (E_SECTION_REF), список исключений только сокращается и освобождает файл только от ссылок на другие документы, сгенерированные экспорты хранилища исключены |
| `tools/scan_symbols.py --merge` | + semantic-рёбра из implementations (эквивалентность по конфигам) |
| `tools/scan_system_deps.py` | Системный include-граф: PROVIDES (заголовок→символы), USES_SYS (файл→символы), multi-config категории. Ограничение: описывает доступность в конфигурации toolchain, «нет в ответе» ≠ «нет на платформе» (см. docs/CODEGRAPH.md) |
| `tools/gcov_to_coverage.py` | Реальное покрытие из gcov (.gcda) → coverage + блочная детализация |

## Требования

- Python ≥ 3.9, `cffi`, `pytest` (для тестов).
- `libmdbx`: собирается из master-дерева этого же репозитория через CMake
  (см. «Сборка из master»), результат кладётся в `mcp/_lib/` и находится
  автоматически. Порядок поиска: env `MDBX_SO_PATH` → `mcp/_lib/` →
  legacy-дефолт → системная библиотека.
- Догоняющий скан карты (`tools/catch_up_scan.py`): `git` и `gh` с
  аутентификацией в неинтерактивной сессии (автозапуск «по ssh»), сеть
  для CI-артефакта macOS; конвейеру `scan_all.py` нужны `cmake`, `clang`,
  компилятор C (шаг `module-lib` собирает библиотеку модуля),
  `mingw-w64`; `ninja` необязателен (используется, когда найден); место
  под временный worktree у записанного репозитория.

## Сборка из master (основной способ)

Модуль живёт внутри репозитория libmdbx (`skynet/MCP-shared-graph-memory/`),
поэтому исходники для сборки берутся из того же дерева — дополнительных копий
не нужно. Если модуль используется отдельно — укажите корень репо через
`LIBMDBX_SRC_DIR` или `--src`.

Интеграция с основным CMake-проектом (dev-only, не попадает в амальгамат):

```bash
cmake -S . -B build -DMDBX_BUILD_MCP_MEMORY=ON        # + прочие опции проекта
ctest --test-dir build -L mcp-shared-graph-memory --output-on-failure
```

- Опция `MDBX_BUILD_MCP_MEMORY` — default OFF.
- `mcp_prepare` собирает host-libmdbx в `_build-mcp-shared-graph-memory/` (без
  CXX/TESTS/LTO) и кладёт артефакт в `mcp/_lib/`.
- Тесты `mcp_pytest` запускаются только если Python найден **и** в
  окружении хоста можно выполнять тесты (`MDBX_CAN_RUN_HOST_TESTS`; на
  cross-compile без эмулятора — пропускаются).
- Альтернатива без CMake: `python3 tools/build_libmdbx.py && python3 -m pytest tests/`.

Карта исходников и project-map собираются в CI: workflow
`.github/workflows/ci-codegraph.yml` (Linux + macOS + win32-cross)
готовит `_build-scan`, запускает `scan_symbols.py` (linux/macos/win32 +
merge), `scan_project.py`, `scan_probes.py` и валидатор против
golden-счётчиков. Единственная точка входа для скана —
`tools/catch_up_scan.py`: автоматически он запускается при старте сервера
(выключается `SHARED_GRAPH_MEMORY_CATCH_UP`), вручную —
`python3 tools/catch_up_scan.py --repo <репозиторий> --backup`
(первый запуск — ручной, с `--repo`). Конвейер скана закреплён за
базовым слоем (имя `catch-up.base` в его окружении): слой ветки —
активный или активированный во время скана — не трогается и скану не
мешает; скан идёт при любом отличии master от записанной ревизии;
подробности (выбор прогона CI, слои, замок, лимит конвейера, журнал) —
в `docs/CODEGRAPH.md`, секция «Многоплатформенное сканирование».

## Запуск

```bash
SHARED_GRAPH_MEMORY_PATH=~/mem.mdbx python3 -m mcp        # MCP-сервер (stdio)
python3 -m mcp.cli --path ~/mem.mdbx stats        # CLI
python3 -m mcp.cli --path ~/mem.mdbx gc --dry-run # тиринг hot/warm/cold
```

**Дефолт сервера — read-only**: запись только после явного
`db_set_mode(readonly=false)`; агент свободно переключается обратно.

**Профили инструментов.** Полный набор (100+ инструментов) нужен для работы
над libmdbx; в других проектах карта исходников, покрытие, CI, зонды, трассы
и слои веток пусты и только занимают контекст агента.
`SHARED_GRAPH_MEMORY_TOOL_PROFILE=knowledge` оставляет общую память знаний
(записи, поиск, связи, ADR, мост с CBM, `db_set_mode`/`db_backup`/`db_export`).
Скрытые инструменты не публикуются в `tools/list` и не вызываются. Профиль —
файл с одним именем на строку (`#` — комментарий); неизвестное имя или
профиль — ошибка при старте, а не молча урезанный набор.

Переменные окружения:

| Переменная | Значение | Дефолт |
|---|---|---|
| `SHARED_GRAPH_MEMORY_PATH` | путь к `db.mdbx` | `~/.local/share/shared-graph-memory/db.mdbx` |
| `SHARED_GRAPH_MEMORY_READONLY` | `1` — старт read-only | `1` |
| `SHARED_GRAPH_MEMORY_CATCH_UP` | `0`/`false`/пусто — не запускать догоняющий скан карты при старте | включён |
| `SHARED_GRAPH_MEMORY_TOOL_PROFILE` | профиль инструментов: имя из `mcp/profiles/` или путь к файлу | пусто (все инструменты) |
| `SHARED_GRAPH_MEMORY_BACKUP_DIR` | каталог бэкапов (та же ФС!) | `<каталог БД>/backups` |
| `SHARED_GRAPH_MEMORY_AUTO_BACKUP_SECONDS` | тихий интервал бэкапа (не-Windows) | `0` (выкл) |
| `SHARED_GRAPH_MEMORY_PROMPT_BACKUP_SECONDS` | интервал бэкапа с запросом (не-Windows) | `0` (выкл) |
| `SHARED_GRAPH_MEMORY_BACKUP_KEEP` | ротация AUTO-копий | `7` |
| `SHARED_GRAPH_MEMORY_BACKUP_MAX_MB` | кап объёма каталога бэкапов | `512` |

## Бэкап и защита от удаления файла БД

**Тиры копий** (в `backup_dir`):

| Тир | Имя | Создаёт | Удаление |
|---|---|---|---|
| LIFELINE | `current.mdbx` | старт сервера (не-Windows; жёсткая ссылка, инвариант `st_nlink≥2`) | никогда автоматически |
| EMERGENCY | `snapshot_YYMMDD_HHMMSS_txnidN.db` | детекция удаления файла БД (не-Windows; жёсткая ссылка) | никогда автоматически |
| AUTO | `auto-YYYYMMDD-HHMMSS_txnidN.mdbx` | тихий интервал (не-Windows; `…_AUTO_BACKUP_SECONDS`) | ротация (`…_BACKUP_KEEP`) с подтверждением |
| PIN | `pin-YYYYMMDD-HHMMSS_txnidN.mdbx` | `db_backup` / PROMPT-интервал с запросом (интервал — не-Windows) | никогда автоматически (закреплённая точка сохранения) |
| EXPORT | путь по `dest` (ВНЕ `backup_dir`) | `db_export` (внешняя архивация/перенос) | владелец пути назначения; вне лимита и tiers |

- **Детекция удаления** (не-Windows): `mdbx_env_get_fd` + `fstat(st_nlink)`.
  При `st_nlink < 2` и пропаже пути — аварийная жёсткая ссылка в `backup_dir`
  и контрактная ошибка `DB_FILE_DELETED` (предохранитель блокирует операции).
- **PROMPT-таймер** (не-Windows): сервер выставляет notice «спросите
  пользователя»; агент вызывает `db_backup` (pin-точка) или `db_backup skip=true`.
- **Лимит каталога** (`…_BACKUP_MAX_MB`): pin/auto сверх лимита → явная
  ошибка (remedy: cleanup / поднять лимит / `force=true`); auto-пропуск
  ставит персистентный флаг `auto_skipped_limit` (виден в `db_backup_status`).
  EXPORT наружу лимиту не подчинён.
- **Ротация**: `db_backup_cleanup(dry_run=true)` показывает кандидатов (только
  `auto-*`); удаление — `confirm=true`, по подтверждению пользователя.

Инструменты интроспекции: `db_status` (полный `MDBX_envinfo` + `ops`-метрики
writer-контеншена per-process), `db_stat(table?)`, `db_readers`, `db_flush`,
`db_set_mode`, `db_enable_utterly_nosync`, `db_backup` (pin), `db_export`,
`db_backup_status`, `db_backup_cleanup`, `db_fileinfo`, `db_latency`,
`db_recover`.
Карта исходников (codegraph): `cg_symbol(s)`, `cg_edges_of`,
`cg_callers_of`, `cg_group_members`, `cg_regions`/`cg_region`,
`cg_uncovered` (данные — догоняющий скан `tools/catch_up_scan.py`,
полный механизм в `docs/CODEGRAPH.md`).
Слой тестов/CI: `test_metrics_insert/get/all` (окно длительностей),
`coverage_insert/get/all` (тест → символы), `ci_jobs_insert/all`
(коллектор — `tools/collect_test_metrics.py` из ctest XML).

Поиск `search()` использует BM25-ранжирование (IDF редких терминов проекта)
и включает структурный слой (symbols/groups) при совпадении с идентификатором
символа: единая точка входа «код + знания» для глубокого рефакторинга.

### Совместная работа с codebase-memory-mcp (CBM)

Основной режим — совместная работа с [codebase-memory-mcp] (граф кода CBM
доступен параллельно в сессии). Мост **опционален**: модуль полноценно
работает и без CBM.

- `cbm_link(our_key, cbm_node, cbm_project)` — запись соответствия
  «наш fq-ключ ↔ узел CBM» в таблицу `bridge`;
- `cbm_search(query, project?, tool?, args?)` — вызов CBM CLI
  (`codebase-memory-mcp cli --json <tool> <args>`) из нашего поиска;
  при отсутствии бинаря/проекта возвращает `{"unavailable": true}` и
  НЕ мешает работе (без CBM всё остальное работает как обычно);
- `cbm_linked(prefix)` — обзор мостов для навигации в обе стороны.

### Контроль состояния

`version_info` (MCP-инструмент, CLI `mcp version`) отдаёт версии для
оперативного контроля:
- **модуля** (`mcp.__version__`), **libmdbx** (из `mdbx_version`),
  **схемы данных** (persisted в `meta.schema_ver`, сверка `schema_matches`)
  и **данных** (`map_generation`, `records`, `symbols`, `next_id`) —
  ответ на вопросы «что за версия, совместима ли схема, какое поколение
  карты загружено».

## Установка (безопасная)

```bash
tools/install.sh            # -> ~/.local/share/shared-graph-memory
tools/install.sh /path/dir  # -> /path/dir
```

Скрипт синхронизирует код и **никогда не трогает** `db.mdbx`,
`db.mdbx-lck` и `backups/` — именно беззащитный `rsync --delete`
(26.09.2026) стал причиной потери данных MCP-памяти.

Интеграция с opencode (`~/.config/opencode/opencode.json`):

```json
"shared-graph-memory.mdbx": {
  "type": "local",
  "command": ["python3", "/home/user/.local/share/shared-graph-memory/server.py"],
  "environment": {"SHARED_GRAPH_MEMORY_PATH": "/home/user/.local/share/shared-graph-memory/db.mdbx"}
}
```

## Тесты

```bash
nice -n 10 python3 -m pytest tests/
nice -n 10 python3 -m coverage run -m pytest tests/ && python3 -m coverage report
```

Уроки реализации (см. `docs/ARCHITECTURE.md`):
- cffi ABI-режим: enum и `#define` не создают атрибутов `ffi.*` — только числа.
- `ffi.new("void *")` запрещён — out-параметры через `void **`.
- Буферы `MDBX_val.iov_base` освобождаются GC — удерживать через `MVal`.
- Один поток = одна активная транзакция: повторный read-txn переиспользует
  TLS-слот читателя и инвалидирует первый (`MDBX_BAD_RSLOT`) — не открывать
  txn внутри txn.