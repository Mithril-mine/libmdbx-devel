# Базовые свойства и подсистемы (S1–S14)

## Базовые свойства

libmdbx — встраиваемая транзакционная key-value БД, потомок LMDB. Ключевые свойства:

- **B+tree** — сбалансированные страницы-деревья; поиск спуском корень→лист.
- **MVCC** — страница помечена `txnid` создания; читатели видят снапшот без блокировок.
- **CoW (copy-on-write)** — запись создаёт новую версию страницы, видимая не меняется.
- **Memory-mapped файл** — чтение = обращение к mmap; нет буферного кэша.
- **Без WAL** — атомарность через двухфазное обновление тройки мета-страниц.
- **Wait-free читатели, один писатель** — чтение без блокировок, запись сериализована.
- **Встроенный GC** — освобождённые страницы переиспользуются, когда не видны читателям (детент).

## Подсистемы и границы

| ID | Подсистема | Зона ответственности | Риск при рефакторинге |
|----|-----------|---------------------|----------------------|
| S1 | API-поверхность (C/C++) | env/txn/dbi/cursor/value | ABI-совместимость, сигнатуры |
| S2 | B+tree | поиск/вставка/удаление, split/merge, мультизначения | CoW-инвариант, cursor tracking |
| S3 | CoW / жизненный цикл страниц | frozen/spilled/shadowed/modified, touch, dirty list | все, кто работает с mmap-страницами |
| S4 | GC | GC-дерево, детент, LIFO/FIFO, bigfoot, rkl, rp_augment_limit, gc_time_limit | минная зона: RLT, детент, писатель |
| S5 | Meta-тройка / геометрия | двухфазное обновление, 216 состояний, геометрия | критично: crash recovery |
| S6 | Транзакции / MVCC | снапшот, RLT, commit pipeline (7 шагов), nested, park/unpark | взаимодействие GC/meta/cursor |
| S7 | Большие значения / overflow | overflow-страницы, контигуальность, churn, bigfoot | S4 + S2 |
| S8 | Долговечность / синхронизация | DURABLE/NOMETASYNC/SAFE_NOSYNC/UTTERLY_NOSYNC/WRITEMAP | crash recovery, perf |
| S9 | Параллелизм / координация | RLT, HSR, файл блокировок, TLS, fork, парковка/вытеснение | межпроцессные примитивы |
| S10 | Рост и переполнение | непереиспользуемые страницы, MAP_FULL, auto-compaction | S4/S5/S8 |
| S11 | Курсоры / трекинг | signature-based repoint, lazy repositioning, shadow/couple, dangling | CoW-зависимость |
| S12 | Сервисные механизмы | backup, chk, defrag, статистика | читающие пути, online |
| S13 | Get-cached (ленивый кэш) | 7 статусов: HIT/CONFIRMED/REFRESHED/DIRTY/BEHIND/UNABLE/RACE | ABA, race |
| S14 | WAF / оптимизация записи | path-to-root, батчинг, merge/rebalance, prefer_waf_insteadof_balance | баланс vs WAF |

Полная карта подсистем с ключевыми модулями `src/*` и уровнями риска —
[`subsystem-map.md`](../subsystem-map.md). Полная карта с терминами —
`deep-dive.ru.md` (разделы).

## Модульные риски (matrix HIGH/MED/LOW)

HIGH = последовательная работа (module-lock конфликт); MED = координация через
ограничения; LOW = параллельно безопасно. Пересечения по
S2/S3/S4/S6/S7/S11/S14 (B+tree↔CoW↔GC↔Txn↔Cursor↔Overflow↔WAF) —
полная матрица пар в [`module-lock-matrix.md`](../module-lock-matrix.md).
В amalgamated сборке подсистемы в одном файле → module-lock ≈ file-lock.
