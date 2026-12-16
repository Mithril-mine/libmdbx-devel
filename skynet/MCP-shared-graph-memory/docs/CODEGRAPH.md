# CODEGRAPH — структурный слой: карта исходного кода для C→C++ и тестов/CI

> **Статус:** черновик (draft). Решения владельца: 2026-09-25.
> Консультация Алисы: `proc:practice:alice-consult-schema` (память).
> Итоговое решение: `decision:meta:schema-refactor-map` (память).
> Связано: SCHEMA.md §1.1 «Расширение схемы», BACKLOG B64/B65.

## Цель

Держать в той же персистентной памяти роя **структурную карту исходного кода**,
достаточную для:
- **тяжёлого рефакторинга**: перевод проекта с C на C++ с сохранением поведения
  (поведенческая паритетность), понимание «что на что влияет»;
- **реорганизации тестов и CI**: какие тесты что покрывают, что медленно/флаки,
  как распределить по джобам.

Урок прошлой итерации (архив старого mcp): сущности были грубые (уровень модуля),
наблюдения — свободный текст без структуры; нельзя было ответить «что вызывает X»,
«где реализован Y», «какие тесты защищают Z». Новый слой — **структурно, точно,
перегенерируемо**, с фаcетами и анкорами.

## Принципы

1. **Аддитивность**: только новые таблицы через `Store.TABLES`; существующий
   курируемый слой (`records`/`links`/`vocab`) не меняется.
2. **Перегенерируемость**: symbols/call_edges/coverage/test_metrics/ci_jobs
   заполняются детерминированными автогенераторами из исходников и прогонов;
   регенерация догоняющим сканом (`tools/catch_up_scan.py` при любом
   отличии master от записанной ревизии) самоизлечивает дрейф координат.
3. **Устойчивые идентификаторы**: привязка к символу и структурному блоку
   (`symbol#block-id`), а не к номерам строк; строки — перегенерируемые
   метаданные; место внутри функции — явный якорь (`anchor:{slug}`).
4. **Мост с курируемым слоем**: `link(record, "related-to", "fn:..." / "anchor:<slug>")`;
   регенерация карты сама ссылки не трогает — чистка висячих ссылок
   `cg_refresh_stale`, пометка `stale` — `cg_mark_stale` (методы Store,
   по требованию).
5. **Единый API доступа/обновления** к обоим слоям — против рассинхрона.

## Таблицы (аддитивные)

| Таблица | Флаги | Ключ → Значение |
|---|---|---|
| `symbols` | DEFAULTS | `fq-имя символа` → JSON (ниже) |
| `call_edges` | DUPSORT | `caller_id` → JSON `{kind, resolved, ambiguous, callee}` |
| `call_edges_rev` | DUPSORT | `callee_id` → `caller_id` (обратные рёбра для impact) |
| `groups` | DUPSORT | `group:{kind}:{name}` → set member_key |
| `sym_ids` | DEFAULTS | symbol_key → uint64 id (стабильный, не чистится) |
| `sym_id2key` | INTEGERKEY | uint64 id → symbol_key (для links/моста) |
| `probes` | DEFAULTS | `probe:{symbol}#{block-id}` → JSON |
| `anchors` | DEFAULTS | `anchor:{tag}` → JSON (раздел «anchors») |
| `coverage` | DUPSORT | `test_id` → set symbol_id |
| `ci_jobs` | DEFAULTS | `{workflow}/{job}` → JSON |
| `test_metrics` | DEFAULTS | `test_id` → JSON (окно истории) |
| `sys_headers` | DEFAULTS | `hdr:{name}` → JSON `{name, path, provides{fn,type,macro}, in_configs}` |
| `sys_refs` | DEFAULTS | `sysref:{symbol}` → JSON `{headers:[hdr:...]}` (инвертированный индекс) |
| `sys_uses` | DUPSORT | `file:{rel}` → member sysref-символ |
| `sys_uses_body` | DEFAULTS | `file:{rel}` → JSON `{sys_refs, unresolved}` |

### symbols

```json
{
  "kind": "function | type | macro | variable | file",
  "signature": "static int mdbx_env_open(MDBX_env *env, ...)",
  "file": "src/api-env.c",
  "module": "api-env",
  "l0": 123, "l1": 245,
  "blocks": [{"id": "B2", "l0": 140, "l1": 175, "kind": "loop|branch|subcall|try|..."}],
  "cpp_status": "none | mapped | partial | done",
  "cpp_eq": "mdbx::env::open"
}
```

- **fq-имя**: `fn:{qname}` для функций (канонизация по qname; перегрузки C++
  получают суффикс `#<sig-hash>`, TU-static — `@<module>`; **module хранится в
  теле**, не в ключе), `type:...`, `macro:...`.
  Примеры: `fn:mdbx_env_open`, `fn:mdbx::env::open#2f1a`, `fn:lck_seize@lck-posix`.
  Поиск по модулям — `cg_symbols(prefix="fn:gc")` фильтрует также по
  `module`-полю тела (аддитивно к префиксу ключа).
- **Идентичность блока** — структурная (`symbol#block-id`), номера строк
  (`l0/l1`) перегенерируются сканером и могут дрейфовать без потери связей.
- `cpp_status`/`cpp_eq` — статус миграции C→C++; наполняется курируемо
  (агенты помечают при работе) + стартовые эвристики из карты соответствий.

#### Многоконфигурационные символы (`implementations`)

Один логический символ может иметь разные тела в разных конфигурациях
сборки (например `lck_seize`: posix в `lck-posix.c`, win32 в
`lck-windows.c`). При слиянии per-config артефактов (`scan_symbols.py
--merge`) такой символ получает общие поля наверху (`kind/name/signature/
configs/in_configs`) и список тел:

```json
{
  "kind": "function",
  "name": "lck_seize",
  "signature": "int (MDBX_env *)",
  "configs": ["linux", "win32"],
  "in_configs": ["linux", "win32"],
  "implementations": [
    {"config": "linux", "file": "src/lck-posix.c", "module": "lck-posix",
     "l0": 280, "l1": 399, "blocks": [...], "regions": [...]},
    {"config": "win32", "file": "src/lck-windows.c", "module": "lck-windows",
     "l0": 421, "l1": 459, "blocks": [...], "regions": [...]}
  ]
}
```

Правила (решение владельца + консультация Алисы
`proc:practice:alice-consult-implementations`):
- символ в одном конфиге остаётся плоским (без `implementations`);
- идентичное тело (та же `file+l0+l1`) в нескольких конфигах не
  дублируется — только `in_configs` расширяется;
- разные тела — список `implementations`; блоки переносятся внутрь
  каждого тела (поэтому block-id неймспейсены конфигом);
- `configs` наверху = union конфигураций тел; `regions` связываются для
  каждого тела отдельно.

Рёбра в merged-артефакте дедуплицируются до уникальных пар
`caller→callee` (impact-анализ), поэтому `counts.edges` может быть меньше
суммы по конфигам.

### call_edges

```json
{"kind": "syntax | semantic", "caller_block": "fn:api-env:mdbx_env_open#B5"}
```
- `syntax` — фактические вызовы (из сканера);
- `semantic` — «реализуют одну функциональность / параллельны» (курируемо или
  из анализаторов) — решено добавить **сразу**.

### groups (фасеты)

`group:{kind}:{name}` → set ключей любого типа (символы, тесты, записи знаний, доки).
Kind: `subsystem | domain | theme | problem | task | todo | mechanism`.
Примеры:
```
group:subsystem:gc        → {fn:gc-get:..., fn:gc-put:..., test:ut-gc-put, fact:meta:...}
group:task:B63            → {символы, тесты, записи, доки по задаче}
```
Транверсальный запрос «всё, что трогает GC» = union групп по префиксу.

### probes (SystemMap — карта инструментирования)

```json
{
  "kind": "usdt | bookmark | injected",
  "status": "candidate | inserted | validated",
  "mechanism": "gc",
  "test_theme": "gc-put",
  "symbol": "fn:gc-put#B5"
}
```
- Точки, куда можно внедрить/внедрены трассировочные пробники (USDT/SystemTap)
  и «закладки»; привязка к механикам/подсистемам и темам тестов.
- Ценность для C→C++: сравнение трасс до/после переписывания — поведенческая
  паритетность.
- Источники реестра: `docs/engineering/probe-bus.md` (devel), контур B3/B17b.

### anchors (явные якоря кода — Explicit Code Anchors)

```json
{"slug": "wal-sync-barrier", "file": "src/osal.c", "line": 120,
 "symbol": "fn:osal_sync", "context": "mdbx_txn_sync(txn);"}
```

- **Грамматика тега** — в docstring `tools/scan_anchors.py`: комментарий
  отдельной строкой, содержащий `@anchor:` и слаг (`[a-z0-9-]+`, уникален
  в репозитории) непосредственно перед местом; в C/C++ — блочный или
  строчный комментарий, в Python/CMake/YAML/shell/make — комментарий с
  решёткой, в документах (`*.md`) — HTML-комментарий прямо над заголовком
  (рендереры глотают HTML-комментарии, тег невидим на странице). Теги
  документов собираются каждым запуском сканера, не только при `--check`;
  обход документов берёт только обычные файлы по одному реальному пути
  (символическая ссылка GIGACODE.md на AGENTS.md не задаивает теги).
  Док-комментарии Doxygen тег не принимают.
- `line` — номер строки места (строки сразу после тега); `context` — та
  строка, `strip()`, до 120 символов; `symbol` — объемлющий символ карты
  (определение слоя, покрывающее `line`; из вложенных — с наибольшим `l0`),
  пуст, если определения нет.
- Слоистость — как у probes: ключ `anchor:{layer/}{slug}`; наполняется
  ТОЛЬКО сканером (`scan_anchors.py --db`); `--replace` — пакет полон:
  якоря слоя, чьих слагов нет в пакете, удаляются.
- **Мост**: `link(record, "related-to", "anchor:wal-sync-barrier")` —
  объект связи `anchor:{slug}` — слаг любого слоя, записи знаний общие
  для слоёв; связь живёт, пока слаг есть в anchors любого слоя,
  исчезнувшие чистит `cg_refresh_stale`; тот же объект
  уходит в codebase-memory через `cbm_link` (как для символов карты).
- **Ссылка** — код-спан: `@anchor:` и сразу слаг, без пробела — в
  документах (`*.md`) и в комментариях исходников: C/C++ — в любом месте
  комментария (после кода и внутри док-блоков Doxygen), содержимое
  литералов комментарием не является; hash-семейство — от `#` до конца
  строки (кавычки не учитываются). Сканер проверяет её формой слага и
  существованием якоря (`--check`, E_REF_FORM / E_REF_UNKNOWN). Новая
  ссылка на номер строки (`путь.расширение:N`) отвергается — E_LINE_REF;
  список исключений (EXCLUDE_LINE_REF в сканере) только сокращается.
  Код-спан `:N` с числом или диапазоном, наследующий файл от предыдущей
  ссылки, отвергается той же ошибкой E_LINE_REF. Ссылка на раздел
  документа по номеру (документ, знак раздела, точечное число, диапазон
  или список) отвергается — E_SECTION_REF; список исключений
  (EXCLUDE_SECTION_REF) только сокращается и наполняется тем же
  выражением, которым гейт проверяет, и освобождает файл только от ссылок
  на другие документы — ссылка на руководство (AGENTS.md, tests/AGENTS.md)
  проверяется в нём как везде; сгенерированные экспорты хранилища
  (GENERATED_SECTION_REF) исключены целиком и навсегда.
- **Гейт ссылок** (`--check`): относительная markdown-ссылка инлайн-формы
  (`[текст](цель)`; ссылочные `[текст][ref]` и `[ref]: цель` гейтом не
  видны) документа из LINK_SCOPE должна существовать в репозитории
  относительно каталога документа — иначе E_LINK_DEAD; набор перечислен
  буквально: README.md, AGENTS.md, tests/AGENTS.md, docs/engineering,
  docs/README.md, docs/changelog-history, docs/docsite, skynet/**
  (docs/{en,ru} вне набора — публикуемые деревья docsite, docs/textbook —
  сегодня без .md, skills/** — неразобранные ссылки, все причины
  у комментария LINK_SCOPE). Имя цели сверяется с фактическим с точностью
  до байта, каждый компонент пути ниже корня (_case_exact), чтобы вердикт
  не зависел от нечувствительной к регистру ФС (macOS CI, Windows).
  Пары (файл, цель) из EXCLUDE_LINK_DEAD пропускаются — их место решает
  владелец, список только сокращается. Путь `docs/**` или `skynet/**`
  с расширением из множества сканера в комментарии `src/**` и верхнего
  уровня `tests/` (`*.h`, `*.c`) должен существовать — иначе E_PATH_DEAD.

### coverage, ci_jobs, test_metrics

- `coverage`: тест → какие символы покрывает (из коллектора).
- `ci_jobs`: джоба → матрица/платформа/набор тестов (из workflow-файлов).
- `test_metrics`: **окно истории** (решено владельцем):
  ```json
  {"last_ms": 1200, "min_ms": 900, "max_ms": 2500, "p90_ms": 1800,
   "runs": 12, "flaky_count": 2, "timeout_sec": 60, "labels": ["ut.gc"]}
  ```
  Не чистый снапшот — история последних N прогонов (коллектор из ctest/CI).

## Автогенераторы (tools/)

| Инструмент | Наполняет | Вход |
|---|---|---|
| `scan_symbols.py --config` | symbols, call_edges(syntax), per-config | `src/` (clang AST) |
| `scan_symbols.py --merge` | merged symbols (`implementations`) | per-config артефакты |
| `scan_symbols.py --tests` | тестовые символы, рёбра тест→lib | `tests/{ut,issues,framework}` |
| `scan_uncovered.py` | `uncovered` + `coverage_pct` | merged артефакт + regions |
| `collect_coverage.py` | coverage | ctest/CI-артефакты |
| `collect_test_metrics.py` | test_metrics | ctest XML / LastTest.log / CI |
| `map_ci_jobs.py` | ci_jobs | `.github/workflows/*.yml` |
| `cg_mark_stale` / `cg_refresh_stale` (методы Store) | пометка `stale` / чистка висячих ссылок | вызов MCP — скрипта нет |
| `scan_system_deps.py` | `sys_headers`, `sys_refs`, `sys_uses(+body)` | clang AST per-header + `-E -dD` file-marks TU |
| `scan_anchors.py` | anchors | теги `@anchor` в исходниках и документах (regex) |

Паттерн исполнения — как `tools/build_libmdbx.py`; детерминированный прогон,
сверка счётчиков с эталонным подмножеством (валидатор генератора).

## Дорожная карта

1. **Шаг 0 (готово)**: фиксация контекста (этот документ, память, BACKLOG B65).
2. **Шаг 1 (пилот — реализован полностью)**:
   - `scan_symbols.py`: C + C++ (функции/типы/макросы/блоки/рёбра),
     clang ast-dump=json + `-E -dD` для макросов; **канонизация ключей**
     `fn:{qname}` (+`#sig` перегрузки, `@module` TU-static, дедуп inline);
   - `scan_regions.py`: **#if-дерево** (cond_regions) без компиляции +
     классификация (platform/option/technical, inner-function/gating) +
     визуализация `--tree`; привязка символов к регионам + фаcет `configs`;
   - `validate_map.py`: инварианты генератора на фиксированных
     fixture-файлах (независимо от объёма ядра; см. «Валидатор» ниже);
   - таблицы symbols/call_edges(+rev)/groups/sym_ids/sym_id2key + батчевый
     загрузчик `load_map.py --replace` (самоизлечение дрейфа);
   - **мост curated ↔ structural**: `link()` принимает символы
     (`fn:`/`type:`/`macro:`), id через `mdbx_dbi_sequence`, `refresh_stale`,
     `mdbx_canary_get/put` (magic/pоколение карты).
   (C++-перегрузки учитываются: один qname + сигнатура → `#sig-hash`.)
   Текущие счётчики ядра — диагностические (`validate_map.py --tus full`)
   и меняются при любом рефакторинге; эталоном НЕ являются.
   Подготовка `_build-scan` (важно, иначе сканер молча теряет C-ядро):
   `cmake -S . -B _build-scan -DCMAKE_BUILD_TYPE=Debug
    -DMDBX_BUILD_CXX=ON -DMDBX_ENABLE_TESTS=ON -DMDBX_BUILD_TOOLS=ON
    -DINTERPROCEDURAL_OPTIMIZATION=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    -DMDBX_ALLOY_BUILD=ON -DMDBX_USE_MINCORE=OFF`
   — `MDBX_ALLOY_BUILD=ON` обязателен: `select_tus` ждёт TU `src/alloy.c`
     в compile_commands (в Debug по умолчанию OFF, т.к. библиотека
     собирается из split-файлов, и C-ядро выпадает из скана: functions
     падают ~3127→2400, blocks ~31213→4067);
   - `MDBX_USE_MINCORE=OFF` обязателен: linux-конфиг выставляет его в 1,
     а для win32-target mingw не объявляет `mincore()` → alloy.c не
     компилируется под `--target=x86_64-w64-windows-gnu`.
4. **Шаг 1b (многоконфигурационный скан + uncovered — реализовано)**:
   - `scan_symbols.py --config NAME [--target ... --defines ... --includes ...
     --extra-flags ...]`: кросс-конфигурационный прогон (win32 через
     mingw/clang `--target=x86_64-w64-windows-gnu`); из compile_commands
     сохраняются только `-D/-I`/`-isystem`, остальное собирается из
     аргументов;
   - `--merge ARTIFACT...`: слияние per-config артефактов в один —
     общие поля наверху + `implementations: [{config, file, module, l0,
     l1, blocks, regions, configs}]` для символов с телами в нескольких
     конфигурациях; идентичное тело не дублируется (`in_configs`);
     рёбра дедуплицируются (unique caller→callee);
   - `scan_uncovered.py`: «острова смысла» — строки кода вне union-AST
     всех конфигов, классификация по #if-регионам, метрика `coverage_pct`;
   - тестовые домены: `scan_symbols.py --tests {ut,issues,framework}`
     (синтетические TU, `-DMDBX_BUILD_TEST=1`, без detailed-pp для
     framework); рёбра тест→lib резолвятся через библиотечный артефакт
     (coverage seed). googletest-include берётся из реальных тестовых TU
     compile_commands (`-isystem .../googletest/...`), в cross-режиме
     `-isystem` сохраняется (иначе issues-домен не находит gtest.h).
   Многоконфигурационные счётчики (linux+win32 merged, 29.09):
   functions 4448, types 406, macros 573, blocks 34376, edges 12110
   (unique pairs), unresolved 1295, coverage_pct 96.09%, uncovered 443
   островов. Тестовые домены: ut 2503 fn / issues 1936 fn /
   framework 2302 fn.
5. **Шаг 2 (реализован, окт 2026)**:
- **semantic-рёбра**: генератор в `scan_symbols.py --merge` — для символа
      с телами в нескольких конфигах кладёт self-ребро `fn:{key} → fn:{key}`
      с kind=semantic и `configs`=[эквивалентные конфигурации] (вкл.
      `in_configs` — конфиги с идентичным телом); `cg_edges_of(key)` отвечает
      «в каких конфигах функция эквивалентна»;
   - **реестр probes**: `probes`-таблица + MCP `probe_*` + `scan_probes.py`
     (MPROBE/DEV_ASSERT из src + USDT из probe-bus.md; §4.1 — правило
     регистрации и запрет временных зондов);
   - **коллекторы**: coverage (`collect_coverage.py`, lcov/llvm-cov →
     тест→символы + `covered_by`), test_metrics (`collect_test_metrics.py`,
     окно длительностей/флаки), ci_jobs (`map_ci_jobs.py`, workflows +
     cells→tests);
   - **project-map**: `scan_project.py` — карта ВСЕГО репозитория
     (cmake/scripts/docs/ci/config → файловые депсы, док→код), таблицы
     `project_files`/`file_deps`;
   - **observed traces**: `call_traces`/`call_traces_rev`, MCP
     `trace_ingest/observed/path/compare` — possible vs observed;
   - **жизненный цикл**: `cg_mark_stale` (пометка, не удаление),
     `cg_generations`/`cg_snapshot`/`cg_diff`;
   - **ADR**: `adr:*` + MCP `adr_update/get/outline/delete`;
   - **CBM-мост** (опциональный): `bridge` + `cbm_*` (полноценная работа
     без CBM сохраняется);
   - **macOS-скан — через GitHub Actions** (`.github/workflows/ci-codegraph.yml`,
     runner macos-latest; merge linux+macos в `implementations`; uncovered в CI);
   - **контроль состояния**: `version_info` (модуль / libmdbx / схема /
     данные).
   Покрытие от instrumented-прогона mdbx_test — единственный pending-пункт
   (не зависит от этого модуля).

## Многоплатформенное сканирование (воспроизведение)

Полнота структурной карты достигается многоконфигурационным прогоном
(linux + win32 + macos) с последующим merge в один артефакт. Ниже —
точные рецепты, чтобы это можно было легко повторить локально и в CI.

### Оркестратор `tools/scan_all.py`

Конвейер запускается `tools/catch_up_scan.py` — единая точка входа для
скана: автоматически при старте MCP-сервера (выключается
`SHARED_GRAPH_MEMORY_CATCH_UP`) и вручную —
`python3 tools/catch_up_scan.py --repo <репозиторий> --backup`; первый
запуск делается вручную с `--repo` (пишется в `meta.map_repo`).
Инструмент сверяет `meta.map_revision` с головой `refs/heads/master`;
репозиторий цели — записанный `meta.map_repo`, иначе `--repo`. Скан
идёт при любом отличии master от записанной ревизии, не только при
«отставании». Прогон CI выбирается по `headSha`: равен цели, иначе
новейший предок цели (прогона на голове нет — тела macOS берутся из
прогона-предка, номер прогона остаётся в журнале, автоповтора при
появлении точного прогона нет). Инструмент строит временный
detached-worktree `<репозиторий>/.skynet/wt/scan-master` той ревизии и
предохранителем перед конвейером проверяет `SCHEMA_VERSION` worktree
против работающего модуля (расхождение — «модуль нужно переустановить
из master»). Слои: конвейер закреплён за базовым слоем (имя
`catch-up.base` в его окружении — базовое по правилу `Store.layer_prefix`,
а в иерархии `_effective_layer` переменная окружения
`SHARED_GRAPH_MEMORY_LAYER` выше `branch_current`): слой ветки —
активный или активированный во время скана — не трогается и скану не
мешает.
Библиотеку конвейер собирает сам в своём worktree (шаг `module-lib`) —
биндинг `mcp/libmdbx.py` и библиотека всегда из одного дерева
(`MDBX_SO_PATH` не передаётся, а унаследованная из окружения
удаляется). Успех одной транзакцией пишет
`meta.map_revision`/`map_scanned_at`; запись meta при BUSY писателей
роя повторяется целиком (несколько попыток с паузой), исчерпание —
своя строка в журнале и повтор на следующем старте. Запись сбоя в
`meta` — причина (последнее сообщение инструмента, а для упавшего
конвейера — ещё и последние строки его вывода, когда журнал
доступен: вывод конвейера идёт в дескриптор журнала мимо строк),
целевая ревизия и время
(`map_error`/`map_error_target`/`map_error_at`) — оставляют прогон,
прошедший чтение meta и замок (включая отказы определения цели,
выбора прогона CI и проверки схемы) и завершившийся с ненулевым
кодом, и отказ самой блокировки (в автозапуске это единственный знак,
что скан не идёт); `cg_generations` возвращает их полями
`error`/`error_target`/`error_at`; не пишут её dry-run и отказы до
скана (нечитаемая meta, занятый замок ручного запуска, `--repo` не
репозиторий git, map_repo не записан), а отказ самой записи сбоя
оставляет строку-след в stderr и, когда журнал доступен, в журнале.
Успешный скан очищает эти ключи той же транзакцией, что и ревизию;
запись сбоя снимает только успешный скан: при совпадении ревизий карта
не обязательно цела — прогон, упавший на шаге load, мог заменить
базовый слой частично (load идёт несколькими транзакциями — символы и
рёбра, затем regions/uncovered, project-map, system-deps).

Сопутствующие правила (инварианты взаимодействия):

- **Замок и сроки.** Замок `<БД>.catch-up.lock` неблокирующий, в нём
  держатель (`pid=… started=<UTC>`). Занятая блокировка: автоматический
  запуск выходит с 0 — повтор на следующем старте сервера; ручной
  (`--repo`/`--backup`) — ненулевой код с именем держателя. Сессия,
  стартовавшая во время скана, работает с прежней картой до перезапуска;
  неудачный скан повторится на следующем старте. Лимит конвейера —
  90 минут: истечение убивает группу процессов, код 124, ревизия не
  записывается. Прерывание запуска (Ctrl-C) останавливает группу
  конвейера и убирает worktree — доигрывать в фоне прерванный конвейер
  не остаётся. На Windows без `taskkill` дерево процессов не убивается
  одной командой — осиротевшие дети донаследуются следующей догоняйкой
  (замок и worktree освобождаются).
- **Файлы рядом с БД**: `<БД>.catch-up.lock` (держатель) и
  `catch-up.log` (журнал прогонов; ротация по размеру — 1 МиБ, одна
  копия `catch-up.log.1`; бытовые решения — только stdout).
- **Требования к запуску**: `git`; `gh` с аутентификацией в
  неинтерактивной сессии (автозапуск «по ssh» — сценарий владельца);
  сеть для CI-артефакта macOS; инструмент `scan_all.py` — `cmake`,
  `clang`, компилятор C (шаг `module-lib` собирает библиотеку модуля),
  `mingw-w64`; `ninja` необязателен (используется, когда найден);
  место под временный worktree у записанного репозитория.

Прямой вызов `scan_all.py` ниже — для отладки самого конвейера; в живую
БД он пишет только с шагом load — для отладки берите `--skip-load` (или
`--dry-run`, который не выполняет ничего):

```bash
python3 tools/scan_all.py --configs linux,win32,macos \
  --artifacts-from-ci <run-id> \
  --db ~/.local/share/shared-graph-memory/db.mdbx --skip-load
```

Шаги (каждый можно пропустить флагом):

| Шаг | Команда/скрипт | Флаг пропуска |
|---|---|---|
| `configure` | `cmake -S . -B _build-scan -DCMAKE_BUILD_TYPE=Debug -DMDBX_BUILD_CXX=ON -DMDBX_ENABLE_TESTS=ON -DMDBX_BUILD_TOOLS=ON -DINTERPROCEDURAL_OPTIMIZATION=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DMDBX_ALLOY_BUILD=ON -DMDBX_USE_MINCORE=OFF` | `--skip-build` |
| `module-lib` | `build_libmdbx.py --src .` — сборка библиотеки модуля, когда не задан `MDBX_SO_PATH`, в `mcp/_lib/` нет ни одного имени библиотеки из `_PACKAGE_LIB_NAMES` (`mcp/libmdbx.py`: платформенные `.so`/`.dylib`/`.dll`) и нет `--skip-load`; нужна шагам `backup` и `load`. Раньше была вложена в ветку бэкапа и при `--skip-backup` не выполнялась — конвейер падал на load | `--skip-load` |
| `scan linux` | `scan_symbols.py --config linux` | `--configs` |
| `scan win32` | `scan_symbols.py --config win32 --target x86_64-w64-windows-gnu` | `--configs` |
| `scan macos` | из CI-артефакта запрошенного прогона (`--artifacts-from-ci <run-id>` — источник истины: скачивание выполняется и при существующем локальном файле; настоящий gh существующий файл не перезаписывает — тогда скачивание отказывает громко, устаревший локальный файл молча не используется), локально невозможен без osxcross/SDK; флаг без `macos` в `--configs` — отказ до любой работы | `--configs` |
| `merge` | `scan_symbols.py --merge {linux,win32,macos}` + `scan_uncovered.py` | `--skip-merge` |
| `project` | `scan_project.py --repo $REPO` | `--skip-project` |
| `probes` | `scan_probes.py --src src --probe-bus docs/engineering/probe-bus.md` | `--skip-probes` |
| `anchors` | `scan_anchors.py --root .` | `--skip-anchors` |
| `validate` | `validate_map.py --map merged --tus fixture`; `--validate-full` включает дополнительно `--tus full` | `--skip-validate` |
| `load` | pin-бэкап БД (`mcp.cli backup`, флаг `--skip-backup`) → `load_map.py --replace --map merged --project project-map --db …` | `--skip-load` |
| `report` | счётчики по конфигам, coverage_pct, uncovered | — |

`scan_all.py` не изобретает новые шаги — он только связывает существующие
инструменты в детерминированную последовательность и проверяет непустоту
каждого конфига (см. «Fail-loudly» ниже).

### Конфигурации и их особенности

**linux (нативный, эталон).** Флаги берутся из `_build-scan/compile_commands.json`
как есть. `MDBX_ALLOY_BUILD=ON` обязателен: иначе `src/alloy.c` нет в
compile_commands и C-ядро выпадает из скана (functions ~3127→2400).
`MDBX_USE_MINCORE=OFF` обязателен для кросс-win32 (mingw не объявляет
`mincore()`).

**win32 (кросс, clang → mingw-w64).** `--target=x86_64-w64-windows-gnu`
на ubuntu (пакет `mingw-w64`). Заголовки — из системного каталога
mingw-w64; clang находит их автоматически. Никаких дополнительных
`-D/-I/-include` не требуется: код C-ядра с 2026-10-28 (`cc98781e`,
«fuses against using POSIX error codes») компилируется под Windows-таргетом
чисто — все POSIX-коды ошибок вынесены из платформенно-нейтрального кода в
POSIX-ветки `#if`.

> **Fuse (предохранитель) `src/essentials.h`:** для не-MinGW Windows
> (`IS_WINDOWS && !(__MINGW__||__MINGW32__||__MINGW64__||__CYGWIN__)`)
> все POSIX `E*`-коды `#undef`-ятся и переопределяются в ядовитый символ
> `POSIX_error_codes_should_not_be_used_in_Windows_build` (`EINVAL` — как
> вызов функции, чтобы не ломать контексты STL/MSVC-заголовков). Под
> **MinGW-таргетом fuse не активен** (guard исключает MinGW): поэтому
> win32-cross-скан сам по себе НЕ детектирует утечки POSIX-кодов — их
> ловят нативные MSVC-сборки в CI (fuse активен там) плюс структурные
> проверки (строки вне `#if`). Это осознанное решение: MinGW-заголовки
> сами определяют POSIX-имена, и «ядовитые» макросы ломали бы сборку
> системных заголовков.

**macos (только CI).** Локально невозможен без osxcross/SDK; артефакт
берётся из GitHub Actions (`scan-macos` job workflow
`ci-codegraph.yml`). Раннер использует **AppleClang**, чей
`-ast-dump=json` отличается от LLVM clang: один объект JSON + хвост →
`json.loads()` даёт `Extra data`. Сканер обрабатывает это через
`JSONDecoder.raw_decode` (берёт первый валидный объект, хвост отбрасывает;
см. `run_tu()`).

### Fail-loudly (защита от молчаливой потери конфига)

Сканирование многоплатформенно и дорого, поэтому пайплайн обязан падать,
а не писать «пустой» артефакт:

- `scan_symbols.py`: артефакт с `functions == 0` **не пишется** — выход
  с ненулевым кодом и сообщением (раньше писался молча, из-за чего
  macOS-скан с 0 функций «успешно» доезжал в merged).
- `--merge`: конфиг, внёсший 0 символов, **отклоняется** с ошибкой.
- `--artifacts-from-ci` без `macos` в `--configs` — отказ до любой работы
  (в `--dry-run` тоже): флаг без конфига macos принимался, но молча
  не использовался, и карта выходила без macOS-тел.
- CI `merge-validate`: проверка непустоты каждого конфига (иначе job красный).
- CI `scan-macos`: после скана — явная проверка `functions > 0` на раннере.

### Как это выглядело раньше (история дефектов)

- `-include errno.h` в win32-скане — **костыль, запрещён**: он маскировал
  реальную хрупкость кода (POSIX-коды вне `#if`), а не исправлял её.
  Корень был в `api-copy.c` `@anchor:api-copy-locked-by-other-branch`
  (`const bool locked_by_other = osal_is_sharing_violation_error(rc);` вне
  `#if IS_WINDOWS`, добавлено [#112](https://github.com/Mithril-mine/libmdbx-devel/issues/112)): clang-mingw честно
  падал (`EWOULDBLOCK` undeclared), mingw-gcc/MSVC проходили лишь из-за
  транзитивного `<errno.h>`. Исправлено в ядре (`cc98781e`): строка
  перенесена в POSIX-ветку, Windows получил `locked_by_other = false`.
- macOS-скан молча давал `functions:0` (AppleClang «Extra data») и вливался
  в merged — до появления fail-loudly и `raw_decode`.

## Загрузка покрытия в БЗ и codecov

- Загрузчик `tools/lcov_to_coverage.py` (lcov lines.info → Store) пишет
  **блочную детализацию по умолчанию** (`coverage_blocks`); `--no-store-blocks`
  — для быстрых проб. Блоки — единственный источник честных %-по-блокам в
  `coverage_summary` (символьный уровень даёт только да/нет по функциям).
- Источники lines.info в CI (профиль `coverage`): linux (gcov/lcov),
  win-mscl (clang/LLVM instrumentation: profraw → llvm-profdata → union-
  экспорт llvm-cov по всем тестовым exe (`-object`) → конвертер
  `llvm_cov_to_lcov.py`), win-mingw (gcov: сборщик спаривает .gcda,
  написанные в cwd теста, с .gcno в каталогах объектов — PR [#686](https://github.com/Mithril-mine/libmdbx-devel/pull/686)).
- Каждый источник выгружается в **codecov** (`codecov/codecov-action@v5`)
  с `flags: <cell-id>`; пустые lines.info фильтруются guard-шагом
  (`codecov guard` в ci-run.yml). Конфиг — `.codecov.yml` (ignore tests/
  examples/skynet/docs; статусы informational).

## Валидатор (`validate_map.py`)

Гейт генератора — инварианты на **фиксированных fixture-файлах**
(`tests/fixtures/scan_fixture.*`), не зависящих от ядра libmdbx:
минимальные счётчики (функции/типы/макросы/блоки/рёбра) должны
достигаться при каждом скане. Регрессия генератора (потеря символов,
разъехавшиеся макросы) ловится даже если fixture-файлы не менялись;
изменения ядра libmdbx на гейт не влияют.

- `--tus fixture` (дефолт): скан фикстур + сверка инвариантов. CI-гейт
  (`ci-codegraph`: scan-linux и merge-validate).
- `--tus full`: **диагностический** скан ядра (вывод абсолютных
  счётчиков без сверок). Легитимно меняется при любом рефакторинге;
  исторический golden-файл (`tests/golden/map-counts.json`, правило
  «текущее ≥ эталон») удалён: наказывал легитимное уменьшение ядра
  (удаление мёртвого кода, перенос в osal-слой) и требовал ручного
  `--refresh-golden` после каждого существенного изменения.

## Ограничения (зафиксированы)

- **Тела функций из веток, неактивных в текущей конфигурации, отсутствуют
  в AST** (например `lck-windows.c` на Linux): `configs`-разметка честно
  показывает платформу, но строки/блоки таких тел недоступны без
  win32/macOS-скана. Полнота достигается многоконфигурационным прогоном
  (win32 — через mingw; macOS нужен osxcross/SDK).
- Канонические ключи зависят от `c++filt` (деманглинг Itanium ABI). На
  платформах без него C++-методы не получат namespace-квалификацию из
  mangledName (fallback — индекс по (имя, сигнатура)).
- `scan_uncovered` покрывает только файлы `src/` (по умолчанию); тестовые
  домены сканируются отдельно и в coverage_pct не входят.
- Многоконфигурационный merge опирается на тело (file+l0+l1) как
  идентичность: две конфигурации с одним и тем же диапазоном, но разными
  телами (переключение внутри функции через #if) будут считаться одним
  телом — редкий крайний случай, документируется в жизненном цикле.

## Uncovered-острова (`scan_uncovered.py`)

`coverage_pct` — доля «кодовых» строк src/, представленных хотя бы в одном
AST-узле хотя бы одного конфига. Оставшиеся острова — это:
- **platform**: ветки apple/bsd/solaris и прочие платформы без локального SDK;
- **option**: выключенные опции (ENABLE_MEMCHECK, __SANITIZE_THREAD__ и т.п.);
- **none/unknown**: код вне регионов или в неклассифицированных условиях —
  кандидаты на ручной разбор («остатки смысла»).

Для каждого острова артефакт хранит `{file, l0, l1, region, cls, cond,
lines}` — по ним можно решить: это «живой» код (нужен ещё один конфиг/
опция) или мёртвый (кандидат на удаление/рефакторинг).

## Системный include-граф (`scan_system_deps.py`)

Карта «системный заголовок → объявляемые символы» (PROVIDES) и «использование
системных символов файлами» (USES_SYS). Источник — clang AST per-header
(`-Xclang -ast-dump=json -x c <header>`: loc.file узлов совпадает с самим
заголовком, привязка точна) + препроцессорные file-marks (`-E -dD`) для
макросов. Никаких эвристик.

### Модель (ограничения зафиксированы)

- **Конфигурация — это toolchain, не ОС**: `linux-gcc`, `win32-mingw`,
  `win32-clang-cl`, `freebsd-clang` дают РАЗНЫЕ наборы символов даже на одной
  платформе. Узлы несут `in_configs` — факт наблюдения в конфиге.
- **«Нет в ответе» ≠ «отсутствует на платформе»**: символ может приходить из
  не-просканированного include (в т.ч. ошибочного), резолвиться транзитивно
  или через макрос. Поэтому предоставляются только «позитивные» запросы
  (`sys_known_on` — известно по сканам; `sys_headers_required_for`); негативные
  запросы (`sys_missing_*`) не предоставляются принципиально.
- **Категории** `linux-only/win32-only/...` — производные от наблюдаемых
  конфигов, не платформенные факты.
- Макро-использования в TU извлекаются из ИСХОДНОГО текста (ast-dump json не
  эмитит MacroExpansion); trade-off: идентификаторы из комментариев/строк
  тоже матчатся — ложных резолвов нет (матч только по реально объявленным
  именам), но могут быть лишние unresolved-упоминания.
- Таблицы **не слоистые** (как regions/project-map): при feature-слое
  пропускаются с warning.

### Конвейер

`scan_all.py`: `scan-headers` → `system-deps-headers-<cfg>.json`;
`scan-uses` (provides_from=headers) → `system-deps-<cfg>.json` (headers+uses);
`merge` → `system-deps.json`; `load_map.py --system-deps` → sys-таблицы.

### Запросы (MCP)

- `sys_headers_required_for(file)` — заголовки файла по подтверждённым символам
- `sys_known_on(file, config)` — символы файла, известные в конфиге
- `sys_uses_of(file)` / `sys_refs_of(symbol)`
- `symbol_definitions(name, layer)` — все карточки идентификатора (декларации
  и тела, все TU/файлы). Только факты: linkage (`static`), `is_definition`,
  сигнатуры, конфиги. Решение «конфликт ли это» — за вызывающим: одинаковые
  идентификаторы могут присутствовать и не пересекаться (оба TU-static).

## Открытые вопросы

- ~~Сканер: лёгкий regex-парсер vs clang-инструментация~~ → **clang**:
  ast-dump=json (блоки/рёбра) + `-E -dD` (макросы). Обход системных
  хидеров — фильтром по `loc.file`/tracker; `file` эмитится clang-ом только
  при смене FileID (дельта-кодирование), поэтому нужен сквозной трекер.
- Статус миграции: отдельная таблица `migration_map` или поле `cpp_status`
  в symbols (пока поле).
- `groups` наполнение: автогенерация из coverage/ci/задач + курируемо.
- Ветки `#else` получают буквальную инверсию условия (`!A && !B`) — для
  сложных условий полезен нормализатор/мини-оценщик в cond_regions.