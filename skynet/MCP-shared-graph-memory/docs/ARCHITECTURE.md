# ARCHITECTURE — архитектура реализации MCP-shared-graph-memory

## 1. Слои

```
┌─────────────────────────────────────────────┐
│ MCP-сервер (mcp_server.py)  JSON-RPC 2.0     │   tools/list, tools/call, initialize
│ CLI (cli.py)               memory-cli        │   dump/stats/graph/gc/vocab/purge
├─────────────────────────────────────────────┤
│ Store (store.py)                            │   операции, 11 DBI, 1 write-txn/операция
├─────────────────────────────────────────────┤
│ libmdbx.py (cffi ABI)                       │   MVal, Env/Txn/Cursor, константы
├─────────────────────────────────────────────┤
│ libmdbx.so (движок)                         │
└─────────────────────────────────────────────┘
```

Служебные модули: `errors.py` (контракт ошибок), `normalize.py` (ключи+словарь),
`index.py` (токенизация + SimHash).

## 2. Модель транзакций

- **Чтение**: короткие read-only txn (`MDBX_TXN_RDONLY`). Вложенные read-txn в
  одном потоке запрещены — при их открытии движок возвращает
  `MDBX_BAD_RSLOT`; поэтому вспомогательные функции (`_score_of`,
  `_incoming_count`) принимают активный `txn`, а полные обходы читают данные в
  память (`_all_records()`).
- **Запись**: одна write-txn на операцию (`_begin_write`). Конкуренция между
  процессами сериализуется single-writer моделью; `MDBX_BUSY` ретраится до 3 раз
  с задержкой 50/100/150 мс, затем поднимается контрактная ошибка `busy-io`.
  Контеншен наблюдаем: `db_status` → секция `ops` (`busy_retries`,
  `busy_failures`, `commit_p90_us`/mean/max — **per-process**, только
  счётчики своего процесса; контеншен роя не агрегируется).
- `safe_store` = один write-txn: normalize → проверка существования →
  merge (old → `history`) или SimHash-дедуп (`conflict`) → `records` +
  `ids` + `id2key` + `inverted`(термы) + `simhash` + `access` + `meta.next_id`.
- **LRU-касания — по требованию, батчем**: `recall`/`search` по умолчанию
  (`touch=false`) НЕ обновляют LRU — чтения дашбордов роя не искажают
  recency/score и не плодят write-txn; `touch=true` или явный `touch()` —
  принудительный учёт использования (in-memory rate-limit 60 с на запись,
  сброс одной write-txn `_flush_touches`; сам `touch()` — метод Store,
  не MCP-инструмент: над MCP учёт использования делается параметром
  `touch=true` у `recall`/`search`).

### 2.1 Синхронизация

- **Sync-режим (по умолчанию `safe_nosync`)**: env открывается с
  `MDBX_SAFE_NOSYNC` (без fsync мета-страниц на коммите; страницы данных — в
  page cache). Целостность БД сохраняется при любом краше (откат к последнему
  steady-коммиту); OS-краш может потерять коммиты, сделанные после последнего
  сброса. Это осознанно «не надёжнее окружения».
- **Ротация режимов на лету** (`db_set_mode`, `set_sync_mode`): только безопасный
  набор `durable | metasync | safe_nosync` через `mdbx_env_set_flags`.
  **`MDBX_UTTERLY_NOSYNC` в ротацию НЕ входит** — только отдельный опасный
  инструмент `db_enable_utterly_nosync` (одноразовые кэши; после краха данные
  теряются).
- **Read-only дефолт**: сервер стартует в read-only (признак
  `SHARED_GRAPH_MEMORY_READONLY`, по умолчанию "1"); запись требует явного
  `db_set_mode(readonly=false)`. RDONLY задаётся только при `mdbx_env_open`,
  поэтому переключение = закрытие + переоткрытие env (без потери данных;
  перед переоткрытием делается force-sync). В read-only режиме env открывается
  с `MDBX_ACCEDE`, sync-тред не запускается, CREATE не передаётся.
- **Догоняющий скан при старте**: после создания БД сервер фоном запускает
  `tools/catch_up_scan.py` (`SHARED_GRAPH_MEMORY_CATCH_UP=0/false/пусто`
  выключает); при любом отличии master от записанной ревизии тот
  перегенерирует карту и пишет ключи `meta` — полный механизм в
  `docs/CODEGRAPH.md`, «Оркестратор».
- **Автосброс движком**: `sync_bytes = 64 MiB`, `sync_period = 60 c`
  (межпроцессные пороги) — движок сам делает steady-точку по объёму/времени.
- **Фоновый тред** (`Store._sync_loop`): раз в секунду
  `mdbx_env_sync_poll` = `mdbx_env_sync_ex(force=false, nonblock=true)`.
  Транзакций не создаёт; на `close()` — stop+join и один финальный
  `mdbx_env_sync_ex(force=true)`.
- **Контракт дурабилити**:
  - close() / SIGTERM (обработчик в `main()`): принудительный flush → всё на
    диске. Только POSIX: на Windows `send_signal(SIGTERM)` — это
    TerminateProcess, грациозное закрытие недостижимо;
  - краш процесса (SIGKILL): page cache сохраняет данные, но меты остаются
    unsteady (троица `s:w:w`). Повторное **read-only** открытие возвращает
    `MDBX_WANNA_RECOVERY` — защита от «молчаливого отката»: пользователь явно
    выбирает между `mdbx_chk` и осознанным read-write открытием (rw само
    делает steady-sync, данные при safe_nosync обычно уже на диске);
  - открытие на запись в той же загрузке (boot-id совпал) принимает
    слабую мету без отката и помечает базу к steady-sync — сам sync
    делает следующий `env_sync` или коммит, форсирующий steady-sync
    (порог или период автосинка, durable-режим); откат к устойчивой
    мете — лишь при чужой загрузке или испорченной недавней мете
    (`dxb_setup()` в `src/dxb.c`). Read-only открытие в каждом из
    этих состояний возвращает `MDBX_WANNA_RECOVERY`, а при
    испорченной недавней мете без устойчивой — `MDBX_CORRUPTED`;
    выбор за пользователем: поэтому фоновый догоняющий скан, который
    сервер запускает раньше своего открытия, при нечитаемой meta
    хранилище на запись не открывает;
  - `mdbx_preopen_snapinfo` на unsteady базе → `MDBX_CORRUPTED`
    (ожидаемо — это индикатор состояния «требует решения»);
  - OS-краш — потеря ≤ ~60 с (до последней steady-точки). Критичные знания
    дополнительно фиксируются явным `db_flush` (`force=true`).

## 3. Контракт ошибок

`MemoryError` сериализуется как
`error$<CODE> | CLASS=<class> | DESC=<human> | ACTION=<hint> | RETRY=<policy>`.
MCP-сервер отдаёт его как **JSON-RPC protocol error (-32000)** — единственный
гарантированный транспорт ошибки до модели в opencode (поддержка `isError`
в бинарнике не подтверждена). Классы: `invalid`, `size-limit`, `busy-io`,
`internal`. `ACTION` — рекомендация агенту.

## 4. cffi-ловушки (проверено на практике)

| Проблема | Решение |
|---|---|
| enum и `#define` не дают атрибутов `ffi.*` в ABI-режиме | только числовые литералы в Python-константах (значения сверены с mdbx.h) |
| `ffi.new("void *")` запрещён | out-параметры через `ffi.new("void **")` |
| буферы `MDBX_val.iov_base` освобождаются GC (dangling pointer → мусор в ключах) | класс `MVal` держит `_buf` живым рядом с `ptr` |
| `ffi.new("MDBX_env *")` нельзя (opaque struct) | все handle'ы — `void*` |
| вложенные read-txn → `MDBX_BAD_RSLOT` | один поток = одна активная txn (TLS-слот читателя); не открывать txn внутри txn |

## 5. Индексы

- `inverted`: term → `set<uint64>` (`DUPSORT|DUPFIXED|INTEGERDUP`).
  Обновление — точечное: `NODUPDATA`-вставка, `mdbx_del(term,id)` удаление,
  при merge — diff старых/новых термов из `_terms` в теле записи.
- `search()`: BM25-подобное ранжирование (IDF редких терминов поверх
  композитного score), query-aware; включает структурный слой при совпадении
  с идентификатором символа/фаcеты (`_structural_hits_locked`).
- `links_in` (INTEGERKEY): денормализованный счётчик входящих рёбер —
  обновляется при link/unlink/purge; `_incoming_count` читает его с fallback
  на скан при отсутствии записи (миграция).
- `links`: `{sid}\0pred` → `set<oid>`; обратная связь — `{oid}\0back:pred` → sid.
  `graph()` BFS с дедупликацией рёбер (обратные рёбра не дублируются).
  `purge` удаляет все рёбра узла (по субъекту — префиксным диапазоном, по
  объекту — сканом значений).
- `simhash`: id → 64-бит хэш; конфликт-дедуп — скан (корпус мал), Hamming ≤ 3.
- `access`: id → 24 байта `double score + uint64 last_access + uint64 count`.
  LRU обновляется только при явном использовании (`touch=true` в
  recall/search или `touch()` — метод Store, не MCP-инструмент;
  rate-limit 60 с, `_bump_access`) — чтения по умолчанию LRU
  не кормят (D1/N9).
- `test_metrics` / `coverage` / `ci_jobs`: слой тестов и CI, наполняется
  коллекторами (tools/collect_test_metrics.py) и методами Store;
  `cg_load_batch(replace=True)` инкрементирует поколение карты (canary.y).

## 6. Персистентность словаря

`vocab` хранит `module:{m}` и `{m}:{topic}`. При старте `Store` загружает словарь
в `Normalizer`. `vocab_add(module, topic)` всегда персистит и модуль, и тему
(иначе после перезапуска модуль теряется).

## 7. gc и purge

- `gc(dry_run=true)`: классификация по композитному score, всегда возвращает
  hot/warm/cold; **никогда не удаляет**.
- `gc(archive=true)`: cold → `archive` DBI, из `records` и индексов удаляются.
- `purge(keys)`: явное удаление записей со всеми индексами и связями.
- `proc:memory:context-snapshot` всегда помечается hot (не кандидат на архив).

## 8. Тестирование

- Прямые вызовы Store без MCP (фикстура создаёт env во временном каталоге);
  MCP-сервер тестируется через `handle()` и `loop(stdin/stdout)` с инъекцией
  потоков; CLI — прямыми вызовами `main()` и подпроцессами.
- ~400 тестов, покрытие 99% (непокрытое — entry-pointы `__main__` и недостижимые
  защитные ветки).
- Прогон: `nice -n 10 python3 -m pytest tests/`.

## 9. Развёртывание

### 9.1 Сборка libmdbx (интеграция с основным CMake)

Модуль живёт внутри репозитория libmdbx (`skynet/MCP-shared-graph-memory/`), поэтому
исходники для сборки — это само master-дерево рядом (никаких копий/субмодулей).
Интеграция выполнена в корневом `CMakeLists.txt` **строго внутри dist-cutoff-региона**
(не попадает в амальгамат):

```cmake
option(MDBX_BUILD_MCP_MEMORY "Build shared-graph-memory Python module (dev-only)" OFF)
# MDBX_CAN_RUN_HOST_TESTS = NOT (CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
if(MDBX_BUILD_MCP_MEMORY AND NOT MDBX_AMALGAMATED_SOURCE AND NOT_SUBPROJECT)
  add_subdirectory(skynet/MCP-shared-graph-memory)
endif()
```

- `tools/build_libmdbx.py` собирает host-libmdbx независимо (отдельный
  `_build-mcp-shared-graph-memory/`, `MDBX_BUILD_CXX=OFF`, `MDBX_ENABLE_TESTS=OFF`,
  `MDBX_BUILD_SHARED_LIBRARY=ON`, LTO=OFF, ccache) и кладёт артефакт в
  `mcp/_lib/`.
- CTest-фикстура `mcp_fixture` готовит библиотеку, тест
  `mcp_pytest` (LABELS `mcp-shared-graph-memory`) запускает pytest; оба выполняются
  только при `Python3_FOUND AND MDBX_CAN_RUN_HOST_TESTS`.
- Рантайм-поиск библиотеки: `MDBX_SO_PATH` → `mcp/_lib/` → legacy-дефолт →
  системная.

### 9.2 Установка

Установлено отдельно от legacy: `~/.local/share/shared-graph-memory/` (launcher
`server.py`), БД по умолчанию `~/.local/share/shared-graph-memory/db.mdbx`,
имя MCP-инстанса в конфиге opencode — `shared-graph-memory.mdbx`. Старый сервер
(`libmdbx-memory/`) остаётся нетронутым до переключения сессий.

Установка выполняется **только** через `tools/install.sh` — он синхронизирует
код и явно исключает `db.mdbx`, `db.mdbx-lck` и `backups/`.

> ⚠️ Урок 26.09.2026: именно `rsync --delete` в живой каталог данных удалил
> `db.mdbx` (данные MCP-памяти «пропали»). Это была операция развёртывания,
> а не дефект движка/модуля. С тех пор — безопасный `tools/install.sh`.

### 9.3 Резервное копирование и защита от удаления файла БД

#### Тиры копий (в `backup_dir`, по умолчанию `<каталог БД>/backups`)

| Тир | Имя | Создаёт | Тип | Судьба |
|---|---|---|---|---|
| LIFELINE | `current.mdbx` | старт (не-Windows; инвариант `st_nlink ≥ 2`) | жёсткая ссылка (0 места) | никогда не удаляется |
| EMERGENCY | `snapshot_YYMMDD_HHMMSS_txnidN.db` | детекция удаления файла БД (не-Windows) | жёсткая ссылка | никогда автоматически |
| AUTO | `auto-YYYYMMDD-HHMMSS_txnidN.mdbx` | тихий интервал (не-Windows) | реальная копия (`txn_copy2pathname`) | ротация с подтверждением |
| PIN | `pin-YYYYMMDD-HHMMSS_txnidN.mdbx` | `db_backup` / PROMPT с запросом (интервал — не-Windows) | реальная копия | никогда не ротируется (закреплённая точка сохранения) |
| EXPORT | путь по `dest` (ВНЕ backup_dir) | `db_export` | реальная копия | судьбу решает владелец пути; НЕ учитывается в лимите и tiers |

#### Детекция удаления (не-Windows)

- `mdbx_env_get_fd` → `fstat(st_nlink)`.
- При старте: если `st_nlink < 2` → `os.link("/proc/self/fd/N", backup_dir/current.mdbx)`
  (жёсткая ссылка на inode живого файла; `EEXIST` игнорируется). Инвариант `≥ 2`.
- В работе (каждый tool-call + sync-тред + начало write-txn): если
  `st_nlink < 2` **и** путь БД исчез → аварийная жёсткая ссылка
  `snapshot_*` → флаг-предохранитель `db_file_deleted=True` →
  контрактная ошибка `DB_FILE_DELETED` на всех операциях до рестарта.
  SKILL: агент предупреждает пользователя и спрашивает решение.
- Жёсткие ссылки требуют той же ФС, что и БД (дефолт `backup_dir` — рядом).

#### Интервалы и ротация

- **Windows**: оба таймера отключены (`Store.maybe_run_auto_backup`
  выходит рано при `os.name == "nt"`) — копии только ручные
  (`db_backup`/`db_export`).
- `…_AUTO_BACKUP_SECONDS` (0=выкл, не-Windows): тихо создаёт AUTO-копию
  на вызове инструмента (синхронно, тестируемо); таймеры в `.backup-state.json`.
- `…_PROMPT_BACKUP_SECONDS` (0=выкл, не-Windows): выставляет pending →
  notice «спросите пользователя» → `db_backup` (сделать PIN-точку) /
  `db_backup skip=true`.
- Кап объёма `…_BACKUP_MAX_MB` (512): при превышении AUTO пропускается +
  notice + ПЕРСИСТЕНТНЫЙ флаг `auto_skipped_limit` в state-файле (виден
  рою). Флаг отражает СОСТОЯНИЕ лимита: снимается успешным auto-бэкапом
  ИЛИ cleanup'ом, когда размер каталога снова под лимитом (даже если
  ротация ничего не удалила — при pin-only переполнении место освобождается
  вручную). Ставится только при лимитной причине (контрактный INVALID),
  не при любой ошибке backup. Лимит — для ЛЮБОЙ копии ВНУТРИ каталога
  (auto/pin; EXPORT наружу не расходует бюджет). Граница — строгое `>`
  (size==max проходит; каталог может превысить max на одну копию — это
  предохранитель роста, не точная квота). Обход — `force=true` (pin).
- `db_export dest=…` — экспорт НАРУЖУ каталога (внешняя архивация/перенос):
  dest обязателен и вне backup_dir ВКЛЮЧАЯ ПОДКАТАЛОГИ — сравнение через
  realpath+normcase (закрывает symlink-обход и Windows-регистр), иначе
  invalid; не учитывается в лимите/tiers, не ротируется. `kind=auto` через
  MCP недоступен (внутренний таймер); устаревшие kind/dest у db_backup
  отклоняются fail-loud.
- **State-файл и flock (Б3 claim/reserve)**: `.backup-state.json` — per-key
  merge под коротким `_file_lock`; AUTO-copy (~ГБ) выполняется ВНЕ лока:
  под локом только claim (`last_auto=now`, `last_auto_txnid=cur`) и
  finalize. Рой не блокируется на время копии; дубль исключён claim'ом
  (второй агент видит свежий `last_auto` → гейт закрыт). Crash между
  claim/finalize стоит один interval. `_file_lock` реентерабелен
  (вложенный save на тот же файл — yield) и при OSError деградирует до
  lockless с ЗАМЕТНЫМ `warnings.warn` + `backup_notice` (не тихо).
- **Backoff**: при не-лимитной ошибке `auto_failure_count` растёт,
  `last_auto` отодвигается на `interval*2^count` (потолок 32×); с учётом
  гейта `now >= last_auto + interval` реальная попытка — через
  `last_auto + interval` (~33×interval на потолке). `next_auto` (в
  `backup_status`) = `last_auto + interval` в обоих режимах — точен.
  Trade-off: при включённом auto каждый tool-call делает listdir+stat
  backup-каталога (дёшево, но пер-тиковая стоимость Q5).
- Ротация: старейшие `auto-*` сверх `…_BACKUP_KEEP` (7) — кандидаты
  (`db_backup_cleanup dry_run`); удаление — только с `confirm=true` по
  подтверждению пользователя. PIN/LIFELINE/EMERGENCY ротация не трогает
  (EXPORT вне каталога — тем более).

#### Аварийное восстановление

- `db_backup` = `mdbx_txn_copy2pathname(txn, dest, CP_COMPACT|CP_OVERWRITE)`
  на read-txn (MVCC-снапшот консистентен при живых писателях).
- `db_recover` — информационный probe меты через `open_for_recovery`
  (требует остановленного сервера); на живом сервере возвращает троицу мет
  и рекомендацию: `mdbx_chk` либо восстановление из бэкапа.
- TODO (libmdbx): добавить `st_nlink` в `MDBX_envinfo` (см. mdbx.h).

### 9.4 Соглашение об именах (аффиксы к ядру `shared-graph-memory`)

| Контекст | Имя |
|---|---|
| Глобальный (документы/журнал; отличие от системного `mcp_memory`) | `mcp-shared-graph-memory-mdbx` |
| Внутренняя структура и сборка (репо, CI, CMake) | `MCP-shared-graph-memory` / `mcp-shared-graph-memory` |
| Конфиг mcp.json (имя MCP-инстанса) | `shared-graph-memory.mdbx` |
| Каталог установки / рабочая копия | `~/.local/share/shared-graph-memory/` |
| Файлы внутри каталога (без повтора слага) | `server.py`, `db.mdbx` |

В контексте MCP-конфига префикс `mcp-` избыточен; суффикс `-mdbx` подчёркивает
«shared граф на libmdbx» и отличает модуль от системного `mcp_memory`.