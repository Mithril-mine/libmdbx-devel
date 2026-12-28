# Module Lock Matrix — матрица конфликтов подсистем

> Справочник конфликтов между подсистемами libmdbx для планирования параллельной
> работы (рефакторинг, разработка) и module-locks. Уровни: **HIGH** — последовательная
> работа (пересечение по зонам изменений); **MED** — координация через ограничения,
> параллельность с оговорками; **LOW** — параллельно безопасно.
> Источники: [`structure.md`](structure.md) (§2/§7), [`module-interfaces.md`](module-interfaces.md),
> [`libmdbx-invariants/subsystems.md`](libmdbx-invariants/subsystems.md) (подсистемы S1–S14).
> В amalgamated сборке lock ≈ file-lock (подсистемы в одном файле).

## 1. Матрица подсистем (пары с конфликтом)

| Подсистема A | Подсистема B | Уровень | Комментарий |
|---|---|---|---|
| S1 API | S2 B+tree | MED | API вызывает дерево; сигнатуры тронуть можно, но параллельный рефакторинг обоих рискован |
| S1 API | S6 Txn | MED | api-txn* тесно связаны с txn.c |
| S2 B+tree | S3 CoW | 🔴 HIGH | node/dml/page-ops — одна зона изменений |
| S2 B+tree | S11 Cursor | 🔴 HIGH | cursor.c реализует поиск по дереву |
| S3 CoW | S6 Txn | 🔴 HIGH | dirtylist/spilled/refund в `MDBX_txn.wr` |
| S4 GC | S5 Meta | MED | gc-put обновляет мету через txn path |
| S4 GC | S6 Txn | 🔴 HIGH | GC участвует в commit pipeline |
| S4 GC | S9 Parallel | MED | rkl/RTL разделяют файл блокировок |
| S5 Meta | S8 Durability | 🔴 HIGH | двухфазное обновление меты + sync |
| S5 Meta | S10 Growth | MED | dxb resize трогает геометрию |
| S6 Txn | S9 Parallel | MED | rthc/lck связаны с txn жизненным циклом |
| S6 Txn | S11 Cursor | MED | txn_commit шедоуит курсоры (`txn_done_cursors`) |
| S7 Overflow | S4 GC | MED | bigfoot/overflow страницы переиспользуются GC |
| S8 Durability | S10 Growth | MED | fsync при resize |
| S9 Parallel | S12 Service | LOW | chk/backup читают без блокировок |
| S11 Cursor | S13 Get-cached | MED | оба читающие пути к dbi |
| S13 Get-cached | S14 WAF | LOW | независимые оптимизации |
| S14 WAF | S2 B+tree | MED | rebalance/merge на дереве |

## 2. Модульный уровень (src/*)

Конкретные файлы — зоны с наивысшим риском (из `structure.md` §8):

| Файл/зона | Причина | Параллельные задачи |
|---|---|---|
| `internals.h` (`MDBX_txn`) | центральная структура, union `wr` | НЕ делить: любой refactor = HIGH |
| `cursor.c` / `cursor.h` | 4-состоятельная машина, z_eof | HIGH с tree/dml |
| `page-ops.h` | page state machine | HIGH с dml/txl/spill |
| `proto.h` | индекс «кто что экспортирует» | любое добавление функции = MED |
| `api-get-cached.c` | 7 статусов, ABA | MED с api-cursor |
| `lck-windows.c` / `lck-posix.c` / `lck-futex.c` | платформенные бэкенды (FUTEX — wait-on-address, живость чужого pid по байту живости процесса через `lck_livepid_check()`, воронки исходов — inline-хелперы `lck.h`; POSIX-2001 — захват у мёртвого владельца под коротким замком байта `LCK_RESCUE_BYTE` lck-файла и под `rthc_lock()`, который берётся только попыткой: один спасатель на все процессы, открывающий БД процесс его пережидает); семейство restore/отказа классических замков (`lck_sibling_restore()`, dxb-restore форм КАЖДОГО соседа в `lck_destroy()` — упорядоченные проходы: читающие формы (цельно-файловые и байт кооперативного читателя) раньше пишущих, иначе R поверх писавшего байта превращает его в общий тип; итератор соседа по dxb `rthc_sibling_find_by_dxb()`; тот же restore достаёт preopen-инспекцию — `mdbx_preopen_snapinfo_exW()` в `src/api-env.c` формирует идентичность dxb стекового окружения `@anchor:preopen-dxb-fileid-neighbor-restore`; один ворот отказа удаления по dxb-ключу после окна дозапроса) исполняется под удерживаемым `rthc_lock()` общего кода `rthc.c` — лемма `lck-dxb-classic-restore` в [libmdbx-invariants/verification-catalog.md](libmdbx-invariants/verification-catalog.md) | LOW между собой (разные OS) |
| `options.h` ↔ `conanfile.py` | зеркальные опции | MED: менять согласованно |
| `src/mdbx.c++` / `mdbx++/` | C++-слой | MED с S1 C API |

> Синхронизировать с [`subsystem-map.md`](subsystem-map.md) и
> [`libmdbx-invariants/subsystems.md`](libmdbx-invariants/subsystems.md) (S-таблица) при изменении
> состава `src/` модулей.

## 3. Известные пробелы (known gaps)

По состоянию на 2026-12-06 строку в §1 имеют 18 пар подсистем из 91 возможной;
для остальных 73 наличие или отсутствие конфликта не устанавливалось. Модули с
общим состоянием вне §2 не перечислены: отсутствие строки — не свидетельство
независимости. Очередной фоновый раунд
([skynet/AGENTS-swarm.md](../../skynet/AGENTS-swarm.md), «The background round»)
добавляет строки по одному срезу; список сокращает и работа, которая нашла
общее состояние ([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-interrelations`). Гипотеза без
доказательства записывается сюда как открытый вопрос с источником. Открытые
вопросы: пока нет.
