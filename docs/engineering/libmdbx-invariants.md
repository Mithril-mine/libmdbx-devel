#Инварианты libmdbx — сводный чек - лист(S1–S14, ABI, модульные риски)

> Сводный справочник критических инвариантов и границ подсистем libmdbx.> Источники
    : [`deep - dive.ru.md`](../ ru / deep - dive / internals.md)(механизмы, §2.3 /§2.4 /§5.2 /§6.2),
    > [`structure.md`](structure.md)(карта модулей),
    [`module - interfaces.md`](module - interfaces.md).> Используется как чек - лист при ревью,
    написании тестов и рефакторинге;
> детальная матрица конфликтов подсистем — [`module - lock - matrix.md`](module - lock - matrix.md)
            .

        ##1. Базовые свойства

        libmdbx — встраиваемая транзакционная key
        - value БД,
    потомок LMDB.Ключевые свойства :

    -**B
        + tree ** — сбалансированные страницы - деревья;
поиск спуском корень→лист.- **MVCC ** — страница помечена `txnid` создания;
читатели видят снапшот без блокировок.- **CoW(copy - on - write) * * — запись создаёт новую версию страницы,
    видимая не меняется.- **Memory - mapped файл ** — чтение = обращение к mmap;
нет буферного кэша.- **Без WAL ** — атомарность через двухфазное обновление тройки мета - страниц.- **Wait -
    free читатели,
    один писатель ** — чтение без блокировок,
    запись сериализована.- **Встроенный GC ** — освобождённые страницы переиспользуются,
    когда не видны читателям(детент).

        ##2. Подсистемы и границы

        | ID | Подсистема | Зона ответственности | Риск при рефакторинге | | -- --| -- -- -- -- -- -|
        -- -- -- -- -- -- -- -- -- -- -| -- -- -- -- -- -- -- -- -- -- --| | S1
        | API - поверхность(C / C++) | env / txn / dbi / cursor / value | ABI - совместимость,
    сигнатуры | | S2 | B + tree | поиск / вставка / удаление, split / merge, мультизначения | CoW - инвариант,
    cursor tracking | | S3 | CoW / жизненный цикл страниц | frozen / spilled / shadowed / modified, touch,
    dirty list | все, кто работает с mmap - страницами | | S4 | GC | GC - дерево, детент, LIFO / FIFO, bigfoot, rkl,
    rp_augment_limit, gc_time_limit | минная зона : RLT, детент,
    писатель | | S5 | Meta - тройка / геометрия | двухфазное обновление, 216 состояний,
    геометрия | критично : crash recovery | | S6 | Транзакции / MVCC | снапшот, RLT, commit pipeline(7 шагов), nested,
    park / unpark | взаимодействие GC / meta / cursor | | S7 | Большие значения / overflow | overflow - страницы,
    контигуальность, churn,
    bigfoot | S4 + S2 | | S8 | Долговечность / синхронизация
        | DURABLE / NOMETASYNC / SAFE_NOSYNC / UTTERLY_NOSYNC / WRITEMAP | crash recovery,
    perf | | S9 | Параллелизм / координация | RLT, HSR, файл блокировок, TLS, fork,
    парковка / вытеснение | межпроцессные примитивы | | S10 | Рост и переполнение | непереиспользуемые страницы,
    MAP_FULL,
    auto - compaction | S4 / S5 / S8 | | S11 | Курсоры / трекинг | signature - based repoint, lazy repositioning,
    shadow / couple, dangling | CoW - зависимость | | S12 | Сервисные механизмы | backup, chk, defrag,
    статистика | читающие пути,
    online | | S13 | Get - cached(ленивый кэш) |
        7 статусов : HIT / CONFIRMED / REFRESHED / DIRTY / BEHIND / UNABLE / RACE | ABA,
    race | | S14 | WAF / оптимизация записи | path - to - root, батчинг, merge / rebalance,
    prefer_waf_insteadof_balance | баланс vs WAF |

        Полная карта подсистем с ключевыми модулями `src/*` и уровнями риска —
[`subsystem-map.md`](subsystem-map.md). Полная карта с терминами —
`deep-dive.ru.md` (разделы).

## 3. Критические инварианты (чек-лист в каждом ревью/тесте)

1. **Достижимость**: каждая не-мета страница до `first_unallocated` достижима ровно
   один раз — принадлежит дереву или перечислена в GC (deep-dive.ru.md §2.4).
2. **Детент**: страницы из GC-записи с ключом ≤ детента переиспользуемы; выше — заморожены (§6.2).
3. **CoW**: замороженная страница не модифицируется; создаётся новая с `front txnid` (§5.2).
4. **Мета-тройка**: двухфазное обновление; 216 состояний; читатель видит цельную мету (§2.3).
5. **Курсор**: после CoW стек курсора repoint'ится или помечается для lazy repositioning.
6. **WAF**: страница попадает в грязный список один раз за транзакцию (§5.3).
7. **Детерминизм позиционирования**: неудача любой команды позиционирования
   оставляет курсор в единственном детерминированном состоянии, определённом
   для этой команды, — одинаковом для всех внутренних путей исполнения
   (§5).

Дополнительные инварианты подсистем (диск-формат, wait-free читатели, TLS-destructor,
page state machine, GC/читатели, курсорная машина) — в [`subsystem-map.md`](subsystem-map.md) §2.

## 4. Граница C/C++ и ABI

- **C API** (`mdbx.h`): публичный интерфейс, ABI-stable; on-disk формат не зависит от платформы.
- **C++ API** (`mdbx.h++`): тонкий типобезопасный слой поверх C-ядра.
- **C++ migration**: разворот зависимости; требует ABI test suite + signal safety.
- **Amalgamation**: `amalgamate.py` собирает всё в один файл; структурные изменения
  `#include` обязаны пройти amalgamation-gate **до merge**.

## 5. Детерминизм состояния курсора: правила позиционирования

Сформулированы при устранении неоднозначностей позиции курсора после неудачных
операций (issues [#301](https://github.com/Mithril-mine/libmdbx-devel/issues/301), [#304](https://github.com/Mithril-mine/libmdbx-devel/issues/304), [#305](https://github.com/Mithril-mine/libmdbx-devel/issues/305), [#313](https://github.com/Mithril-mine/libmdbx-devel/issues/313)) и обязательны для любого изменения
навигации/позиционирования (S3).

**R1 — per-command uniformity.** Неудача команды позиционирования обязана
приводить курсор к **одному** детерминированному состоянию, определённому для
данной команды, независимо от причины неудачи и внутреннего пути исполнения
(nested tree vs sub-page, split/merge, положение точки вставки). Разные
команды могут иметь разные «неудачные» состояния, но внутри одной команды
исход един.

**R2 — determinism of follow-ups.** Из неудачного состояния все последующие
операции (`GET_CURRENT`, `NEXT*`/`PREV*`, `del`, `put(CURRENT)`) имеют
детерминированное поведение, одинаковое для всех путей, приведших к состоянию.

**R3 — no hidden data access.** Из состояния неудачного позиционирования
данные не выдаются и не изменяются, если только позиция не является
семантически валидной записью по документированному определению команды
(например, eof-soft `E` после неудачного `MDBX_NEXT` от последней записи
читается — `GET_CURRENT` отвечает записью текущей позиции на месте
`@anchor:cursor-ops-get-current-node-read`;
напротив, промах поиска за концом паркует непрочитываемый слот `Xa`, и
`GET_CURRENT` отвечает `MDBX_NOTFOUND`).

**R4 — preserve the command semantics.** Состояние неудачи согласовано со
смыслом команды: miss точного совпадения (`SET`, `GET_BOTH`,
`TO_*_EQUAL`, `TO_KEY_EQUAL`) не выдаёт данных; исключения — `TO_KEY_EQUAL`
и промахи `TO_PAIR_EQUAL`/`TO_EXACT_KEY_VALUE_EQUAL` вне мультизначений —
оставляют читаемую запись (вердикт keep —
[#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)); miss «первый ≥»
(`SET_RANGE`, `SET_UPPERBOUND/LOWERBOUND`) даёт позицию
первого большего либо строгое «за концом»; промах `GET_BOTH_RANGE` —
`H`, как у прочих точных промахов; `GREATER_THAN`/`LESSER_THAN`
оседают на соседней записи либо возвращают `MDBX_NOTFOUND`.

**R5 — explicit marking.** Промежуточные состояния (за хвостом
мультизначений, хвост удалённых мультизначений) обязаны быть явно
пометены флагами (`z_eof_soft`/`z_eof_hard`, `z_inner_tail_deleted`) и не
могут читаться как заполненная позиция. Контракт зон младшего байта
состояния и правило «одного сравнения» fastpath/slowpath — в комментарии
перед `enum cursor_state` в `src/cursor.h` (зафиксировано `STATIC_ASSERT`).

**`eof-soft-park-backward-miss-cancels`.** Любой ход назад из читаемого
eof-soft парка `E` — `MDBX_PREV`, `MDBX_PREV_NODUP`, `MDBX_PREV_DUP`,
`MDBX_PREV_MULTIPLE` — сначала снимает парк, при любом ответе. Успех
сбрасывает те же биты сам (be_filled() на новом месте); промах (`MDBX_PREV`
на левом крае, `MDBX_PREV_NODUP` на первом ключе таблицы, `MDBX_PREV_DUP` при
внутреннем на первом значении ключа либо без наведённого внутреннего —
plain-таблица включительно — с ответом `MDBX_NOTFOUND` сразу) оставляет
курсор на той же записи читаемым, но без метки: состояние `R`,
`mdbx_cursor_eof()` отвечает «данные доступны», а следующий `MDBX_NEXT`
выдает следующий элемент, как и после того же промаха из чистой позиции.
Отмена выполняется до попытки хода, поэтому «парка после хода назад» нет —
это зеркальное дополнение правила о снятии `z_eof_hard` после ходов
`NEXT`-семейства (З2/L-2 `docs/engineering/cursor-mechanics.md`). Метка `E`
— байтовое состояние внешнего курсора, и возникает она не только из
неустранённого хода вперёд (парк `cursor_sibling_right()`
`z_eof_soft|z_eof_hard`, у которого `eof_hard_clear()` на наведённой внутри
страницы позиции снимает `z_eof_hard`), но и напрямую от ноги eof в
`cursor_bring()` на последней записи (`!tend2first`): `MDBX_LAST` на
plain-узле и `put(APPEND)` с равным ключом
(`@anchor:cursor-put-append-equal-update-inplace`) оставляют внешнему ровно
`z_eof_soft` — гейт байтовый и накрывает все эти происхождения. Отказ без
попытки хода метки не
трогает: в ветке `MDBX_PREV_MULTIPLE` проверки `EINVAL` и `INCOMPATIBLE`
стоят до гейта парка; её входной отказ `ENODATA` (пара не заполнена:
hollow, за-конечные `Xb`/`Xv`, ненаведённый внутренний после вырожденного
`NEXT_MULTIPLE` [#687](https://github.com/Mithril-mine/libmdbx-devel/issues/687),
внутренний за хвостом удалённых мультизначений — `z_inner_tail_deleted` с
`z_eof_hard`; отмена снимает только внешний байт, guard
`inner_plain_positioned()` маркер хвоста сохраняет)
стоит сразу после гейта — обратный ход из парка снимает его и при ответе
этим отказом, а из состояний, которых гейт не касается, отказ отвечает без
попытки хода и без мутации состояния; сбой же попытанного хода застает
курсор уже после отмены, когда метки нет. Сайты — медленный путь
`cursor_step()`
(`@anchor:cursor-step-eof-soft-backward-miss`; в повороте внутреннего
`@anchor:cursor-step-eof-soft-inner-turn` отмены нет) и ветка
`MDBX_PREV_MULTIPLE` в `cursor_ops()`
(`@anchor:cursor-get-prev-multiple-eof-soft-cancel`), помощник
`eof_soft_park_cancel()` с гейтом `is_eof_soft_park()` и guard-ом
`inner_plain_positioned()` в `src/cursor.h`; закреплено юнитом
`missed-backward-keeps-eof-gh0967`
(issue [#967](https://github.com/Mithril-mine/libmdbx-devel/issues/967)).

**`cursor-seek-error-pair-consistent`.** Ошибочные выходы ноги N_DUP в
`cursor_seek()` — отказ вложенного поиска значения либо `inner_first()`,
происходящие после того, как `cursor_dupsort_setup()` уже настроил пару
(для дупсета-подстраницы setup сам позиционирует внутренний; для
дупсета-поддерева `N_DUP|N_TREE` setup оставляет его свежим и позицию берёт
собственная навигация внутреннего — те же два выхода обслуживают и эту
форму), обязаны оставлять пару «внешний/внутренний» согласованной — ни
полым внешним с позиционированным внутренним (нарушение предусловия
`is_hollow()` в `src/cursor.h`), ни позиционированным внешним с ошибкой,
кроме оговорённых ниже. Постусловие выхода — по результату
(`@anchor:cursor-seek-dup-err-pair-normalize`):

- `MDBX_BAD_VALSIZE` — контракт отказа по длине ключа/значения (issue
  [#690](https://github.com/Mithril-mine/libmdbx-devel/issues/690),
  исключение из poor-проверки в `cursor_ops()`): внешний остаётся на
  искомом ключе, но позиция значения не сохраняется — для
  дупсета-подстраницы внутренний позиционирован setup'ом на первое значение
  (даже если предсостояние стояло на позднем значении) и `GET_CURRENT`
  отвечает эту пару, для дупсета-поддерева внутренний остаётся свежим и
  `GET_CURRENT` отвечает `MDBX_ENODATA`; у полого внешнего внутренний
  сбрасывается `inner_gone()` и `GET_CURRENT` отвечает `MDBX_ENODATA`;
- `MDBX_NOTFOUND` — промах: из полого предсостояния сохраняет форму
  hollow-нормализации `target_not_found`, внешний остаётся pointed, как
  требует постусловие промаха в `cursor_ops()`; из заполненного
  предсостояния (достижимо только крафтом — промах `inner_first()` на
  пустом вложенном поддереве) хелпер пару не меняет: курсор остаётся
  заполненным на узле искомого ключа со свежим внутренним, а флаг `exact`
  остаётся таким, каким его оставил спуск (намеренно: снятие флага увело
  бы `cursor_put()` в путь вставки над позиционированной парой);
- всякая иная ошибка (класс порчи и прочие) оставляет пару целиком poor
  `be_poor()` — решение владельца о той же причине: ошибочный выход после
  настройки пары не должен оставлять её рассогласованной, — и сбрасывает
  `exact` ради инварианта «exact ⇒ успех» (читатели `csr.exact` вместе с
  ошибкой — `cursor_put()` и ноги `TO_KEY_*`/`TO_PAIR_*` в `cursor_ops()`),
  как уже делает отказ `cursor_dupsort_setup()`; тот же контур
  «настройка пары + навигация» нормализован и в `cursor_bring()`
  (`cursor_dupsort_setup()` + `inner_first()`/`inner_last()`).

Неудачи навигации внутреннего оставляют его poor сами (`be_poor()` внутри
`tree_search()` — отказ `check_leaf_type()` внутри неё не исключение, он
уходит через bailout); позиционированным внутренний остаётся при «сыром»
возврате уже позиционированного спуска — отказе `check_leaf_type()` на
листве собственного спуска seek'а (`got_node`) или в `cursor_bring()`.
До исправления промах
`MDBX_GET_BOTH`/`MDBX_GET_BOTH_RANGE` по длине значения на DUPFIXED-дупсете
оставлял (для дупсета-подстраницы) «полый внешний + позиционированный
внутренний» — свежий внешний несёт нетронутый `z_fresh_mark`,
байт-классифицирующийся как hollow (`flags < 0`), — и следующий
`GET_CURRENT` падал по ассерту `is_hollow()` в checking-сборке, а ошибки,
отличные от `BAD_VALSIZE` и `NOTFOUND`, оставляли позиционированный
внешний и падали по poor-проверке `cursor_ops()`
([#917](https://github.com/Mithril-mine/libmdbx-devel/issues/917)).
Закрепляет юнит `dupset-miss-inner-cursor-gh0917`; таблица исходов —
[cursor-mechanics.md](cursor-mechanics.md),
`@anchor:cursor-both-family-tables`.

**Опорная таблица исходов** (классы исходов каждой строки накрыты ячейками
измерителя `mechanics-measure` — golden-фазы
[_cursor-mechanics.md_](cursor-mechanics.md) §5 и §9, таблицы
`MDBX_DUPSORT`/`DUPFIXED`/`INTEGERKEY`; состояния `Xa`/`Xb`/`Xv` определены
там же, §4):

| Команда | Неудачный исход | Состояние | `GET_CURRENT` | `del` |
|---|---|---|---|---|
| `SET`/`SET_KEY` absent (есть больший) | `MDBX_NOTFOUND` | `H` (hollow, стек тёплый) | `ENODATA` | `ENODATA` |
| `SET`/`SET_KEY` absent (за концом) | `MDBX_NOTFOUND` | `H` (hollow, оба пути — быстрый и дерево) | `ENODATA` | `ENODATA` |
| `GET_BOTH` miss (мультиключ) | `MDBX_NOTFOUND` | `H` | `ENODATA` | `ENODATA` |
| `GET_BOTH_RANGE` miss (значение не найдено) | `MDBX_NOTFOUND` | `H` — на мульти- и на одиночном ключе (лемма `cursor-seek-exact-miss-hollow` в §7.4; юнит `both-range-single-miss-hollow-gh0674`, [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674); ячейка `key_single_value_above_all` измерителя) | `ENODATA` | `ENODATA` |
| `SET_RANGE`/`UPPERBOUND`/`LOWERBOUND` past-end | `MDBX_NOTFOUND` — никогда `RESULT_TRUE`, он отвечает только неточному попаданию до конца (`@anchor:cursor-ops-upperbound-fixups`) | `Xa` — единый past-the-end слот, любой путь поиска ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689)); на последнем мультиключе четвёртый исход — сырой `outer_next`(`NEXT_NODUP`) ноги LB/UB оставляет `Xb` с внутренним за хвостом значений: читается как `Xa` — eof-зона отказывает одинаково ([#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691), `@anchor:cursor-ops-eof-hard-notfound`; [cursor-mechanics.md](cursor-mechanics.md) §5.8) | `NOTFOUND` | `ENODATA` |
| `TO_KEY_EQUAL` miss | `MDBX_NOTFOUND` | `R` на соседнем большем ключе (натяжение с R3 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)) | читает его | удаляет его |
| `TO_PAIR_EQUAL` miss | `MDBX_NOTFOUND` | промах не делает шага сверх поиска: по ключу — на паре, где остановился поиск (первая большая), по значению на одиночном ключе — на записи искомого ключа (`R.Vs`), она читается (натяжение с R3 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)); за концом — `Xa`; среди мультизначений — единое past-the-tail внутреннего (`Vx`) | читает её; из `Xa`/`Vx` — `NOTFOUND` | удаляет её; из `Xa`/`Vx` — `ENODATA` |
| `TO_EXACT_KEY_VALUE_EQUAL` miss | `MDBX_NOTFOUND` | ключа нет — `H`; одиночный ключ — курсор остаётся на той же записи, она читается; среди мультизначений — `Vx` | читает её; из `H`/`Vx` — `ENODATA`/`NOTFOUND` | удаляет её; из `H`/`Vx` — `ENODATA` |
| `TO_PAIR_GREATER/LESSER_*` miss | `MDBX_SUCCESS` | соседняя запись | читает её | удаляет её |

Любое изменение таблицы исходов — с прогоном позиционного аудита, обновлением
inline golden-дайджестов фаз измерителя `mechanics-measure` и таблиц
[cursor-mechanics.md](cursor-mechanics.md) §5.

## 6. Модульные риски (matrix HIGH/MED/LOW)

HIGH = последовательная работа (module-lock конфликт); MED = координация через
ограничения; LOW = параллельно безопасно. Пересечения по
S2/S3/S4/S6/S7/S11/S14 (B+tree↔CoW↔GC↔Txn↔Cursor↔Overflow↔WAF) —
полная матрица пар в [`module-lock-matrix.md`](module-lock-matrix.md).
В amalgamated сборке подсистемы в одном файле → module-lock ≈ file-lock.
## 7. Каталог инвариантов, доказанных верификацией (2026-11, issue [#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485))

Кампания постанционной верификации (statement-level, 155/155 файлов, три
линзы + performance-проходы, итог в
[#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485)) установила
и машинно проверила приведённые ниже инварианты. Таблица — индекс: при
ревью/рефакторинге соответствующих модулей проверяйте сохранность этих
инвариантов (нарушение любого из них — дефект). Полные доказательства и
преподы — в базе знаний shared-graph-memory (ключи `fact:core:verification-state`,
`bug:issue485:final-rollup`, `proc:verification:*`); архив кампании
(`docs/verification/` ветки `docs/engineering-verification`) расформирован
после переноса знаний.

### 7.1 Структуры данных (PNL/DPL/RKL/sort)

| ID | Инвариант |
|----|-----------|
| PNL-slack | Буфер PNL: raw-слотов ≥ 2·alloclen+3, alloclen ≥ запроса ⇒ in-buffer tmp radixsort и cmov-overread bsearch — в аллокации |
| PNL-capacity | `len = pnl[0] ≤ alloclen = pnl[-1]` для живых списков (исключение — granulation slack ≤ ~510 за ≈PL-запросом) |
| PNL-order | `wr.repnl` строго убывающий в `[MIN_PAGENO, limit)` в каждой точке потребления |
| DPL-cap/order | Блок `dpl_t` даёт ≥ 2·detent+18 слотов; дизъюнктные диапазоны, строгое возрастание sorted-головы, сентинеллы 0/P_INVALID |
| RKL-I1…I5 | rkl: пустое состояние; `empty ⇔ begin>end`; список строго возрастает; нет элементов в `[begin−1, end]`; `list_length ≤ list_limit` — сохраняются всеми мутаторами |
| L1/PAIR-N1 | `pnl_merge` сохраняет убывание; результат = сумма−1 ⇔ пара-дубликат (флаг, не счётчик); при флаге содержимое — мусор, список отбрасывается; дубликаты **внутри** одного входа ловит только `pnl_check_full` (MDBX_VALIDATION) |
| SORT-search/quicksort/radix | SEARCH_IMPL — точная lower_bound; Hoare-сканы останавливаются на pivot; stable 2-pass LSD radix с in-buffer tmp |

### 7.2 Долговечность / мета / формат

| ID | Инвариант |
|----|-----------|
| Two-phase-reader-safety | Читатель через `meta_snap()` (двойное чтение a/b + acq/rel) видит цельную старую или новую мету при всех трёх транспортах записи; false-valid требует `new ≡ old (mod 2³²)` — невозможно при +1/+2 инкрементах. Запись меты вне WRITEMAP — L6-записи через read-write ALIAS мета-страниц (лемма `meta-rw-alias` ниже; под CMake-опцией `MDBX_META_RW_ALIAS`, умолч. ON — без неё транспорт тот же двухзаписный pwrite-протокол мастера (draft с нулевой парой → идентичность; лемма `@anchor:meta-two-pwrite-update`); sign-only head — одна запись знака, undo нет; undo tail-цели — одна запись цельного undo_meta (undo-абзац леммы `@anchor:meta-two-pwrite-update`)): стирается идентичность (пара txnid'ов, mo_AcquireRelease), затем полный образ, затем release-store `txnid_b`; обновляемая страница — tail тройки (старейшая), поэтому при читаемой исходной паре она не избирается поверх валидной альтернативы (гарантированно есть более новые мета-страницы), обнулённая пара читается txnid'ом нулём (< MIN_TXNID), а полуобнулённая — как `a != b`; когда валидной альтернативы нет вовсе — tap, растянутый `jitter4testing()` в Debug-сборке, ловит разные страницы в окнах стирания последовательных коммитов и все три сэмпла нулевые, — тройка избирает нулевую страницу по tie-break, и такая голова отсекается guard'ом `ro_seize()` (лемма `@anchor:reader-slot-txnid-minimum` ниже). Один идемпотентный `pwrite()` того же образа через `fd4meta` несёт только долговечность. Путь отката (`dxb_alias_meta_undo()`) начинается с отдельного release-обнуления `txnid_b`: цель там может нести pending-идентичность — наибольший валидный txnid, избираемый — после отказа записи или мета-sync; после обнуления все состояния невалидны и не избираются поверх валидной альтернативы, и финальные записи восстанавливают старейшую пару на уже-полный старый образ. Копия `pwrite()` не упорядочена (fast-string stores вне адресного порядка, TSO включительно); при опции OFF двухзаписный протокол делает промежуточные состояния невыбираемыми поверх валидной альтернативы или невалидными (draft несёт нулевую пару, цель невыбираема, пока несёт прежнюю пару — предусловие «pending больше всех» леммы `@anchor:meta-two-pwrite-update`), порядок записей несёт граница syscall'ов; undo-нога одно-записной формы ограничена симметрично: промежуточные состояния undo ограничены уже-видимым pending-состоянием, либо невалидны/проигрывают голове восстановленной (K,K)-парой (undo-абзац леммы `@anchor:meta-two-pwrite-update`); алиас выводит копию из читательского пути, issues [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710), [#380](https://github.com/Mithril-mine/libmdbx/issues/380). Квалификация модели памяти — читательское окно r1→копия→r2 потребления образа (`coherency_fetch_head()`, src/coherency.c): граница применимости аргумента «tail неизбираема» (покрывает выбор пары, но не окно после выбора), край копия→перепроверка и его литмус-форма — лемма `@anchor:two-phase-reader-window-model`; модельные вердикты этой формы и статус прогона — открытый вопрос раздела known gaps ([#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085)) |
| meta-rw-alias | Read-write ALIAS первых NUM_METAS страниц файла данных: создаётся только при опции сборки `MDBX_META_RW_ALIAS` (умолч. ON: без неё никакой алиас нет, `meta_rw.scrambled == 0`, и коммиты не-WRITEMAP идут двухзаписным pwrite-протоколом мастера (инлайн в `dxb_sync_locked()`; см. лемму `@anchor:meta-two-pwrite-update`) — ветвление в `dxb_sync_locked()` по предикату наличия `meta_rw_alias_present()`, не по опции) у записываемого не-WRITEMAP окружения (in-core включительно) в `dxb_setup()` сразу после основного mmap и до любых внутренних записей меты; разрушается в `env_close()`/`rthc_afterfork()` (POSIX: MADV_DONTFORK). Секретность: в `MDBX_env` хранится только XOR-скремблированный базовый адрес (`meta_rw.scrambled = base ^ secret`, секрет из `osal_guid()`, никогда не логируется; минтится ДО основного mmap, `meta_rw_secret_mint()` в `src/dxb.c`, — источники энтропии ОС оставляют после себя отображённые регионы (CoCreateGuid/CryptoAPI sections на Windows), и дамп CI отказа geometry-raise показывает именно их в комнате роста над основным view; минт до mmap ОЖИДАЕМО кладёт их ниже позднейшего основного mapping (наблюдаемый bottom-up порядок, который слот-нога проверяет), — assumption, а не гарантия ОС), декодирование — только в локальную переменную пути коммита/жизненного цикла (`meta_rw_alias()` в `src/meta.h` с range-assert); скремблирование АБСОЛЮТНОЕ, не смещение: POSIX mremap MAYMOVE и Windows unmap+re-map двигают/пересоздают основной view, а alias — независимый VMA того же файла. Записи — только одним писателем под writer lock (CAS не нужен), mo_AcquireRelease через `src/atomics-ops.h` и лестницу `osal_fence_*`; читатели не менялись (основной read-only view), связность views одного file mapping object доказана memcmp'ом NUM_METAS страниц при открытии и после каждого Windows reattach (MS Learn, CreateFileMapping: views одного section когерентны). Неизменяемые поля заголовка (stamp, reserve, validator_id, dxbid) копируются в begin-фазе (`meta_alias_header_stores()` в `src/meta.h`), пока мета не избирается поверх валидной альтернативы с момента стирания идентичности: view alias'а всегда несёт полный образ, и идемпотентный durability-pwrite не вносит правок, неся только parity записи. Windows: alias — второй view той же section (SECTION_MAP_WRITE на обоих сайтах NtCreateSection), усечение section требует отмапирования ВСЕХ views — detach (unmap alias-views + hold адреса) → существующее окно unmap+remap `dxb_resize()` → reattach ТОЧНО ПО ТОМУ ЖЕ АДРЕСУ с проверкой факта посадки (WriteTxnOwner заморожен механизмом suspension `lck-windows.c`, регистр с декодированным адресом остаётся валидным); любой отказ reattach (отказ map, несовпадение адреса, несвязность) выводит алиас из строя по политике fallback: `ERROR`-лог, скремблированная ссылка уже обнулена при detach — диспетчер сам уходит на двухзаписный pwrite-транспорт, транзакция и окружение продолжают работу до закрытия (remap от этого не меняет исход), hold держит диапазон недоступным до конца жизни процесса — замороженный между store'ами писатель не попадает в чужую память; NtExtendSection in-place alias не трогает. Релокация основного view при raise (move разрешён) доступна только без живой write-txn и живых читателей процесса (вето в `dxb_resize()`), поэтому замороженного между store'ами протокола писателя и его регистрового адреса там нет — регистровое обоснование прежнего адреса относится к другим remap'ам с активной write-txn (например, усечению при коммите), когда WriteTxnOwner заморожен механизмом suspension; Windows после перемещения базы reattach'ит alias по прежнему адресу и НЕ пересоздаёт его относительно нового основания — алиас остаётся на прежнем адресе; рейз с разрешением unmap/move отцепляет алиас до remap'а и не ограничивается им; обычный рост (включая принятие чужого увеличения на старте транзакции) не отцепляет и может отказывать из-за алиаса, пока такой рейз не пройдёт; reattach, не севший на прежний адрес, выводит алиас из строя (fallback). Неудача посадки новой view после unmap'а откатывает remap (`osal_mresize()` в `src/osal/windows/osal-mmap.c`): прежний mapping восстанавливается по сохранённому до unmap'а старому основанию без касания файла данных — файл может остаться длиннее mapping'а (лишний хвост вберёт следующий shrink), отказ `MDBX_UNABLE_EXTEND_MAPSIZE` повторяем, окружение остаётся живым. POSIX: после смещения base алиас пересоздаётся относительно новой базы — `meta_rw_alias_relocate_after_move()` (`src/dxb.c`), та же длина и span-принцип, четыре кандидата ниже новой базы, системный выбор как последнее средство; без этого старый адрес alias'а, оказавшись над новым основанием, ограничивал бы рост, включая принятие чужого увеличения предела на старте транзакции (`txn_setup_primal()`), вопреки контракту `mdbx.h`. Записи через alias обходят byte-range lock'и: «Locking a region of a file does not prevent reading or writing from a mapped file view» (MS Learn, LockFileEx). CMake-опция `MDBX_META_RW_GUARD` (умолч. ON, зависима от `MDBX_META_RW_ALIAS` — без него прижата в OFF) ставит alias в span `[guard 256KiB | view | guard]` недоступных страниц. Область действия `MDBX_META_RW_ALIAS` — только транспорт коммита меты: семантики raise'а — релокация базы, когда комната над занята, вето читателей/живой write-транзакции на перенос и безусловный отказ в перемещении под `MDBX_NOSTICKYTHREADS` (`dxb_resize()`) — собственное поведение мастера, алиасом не вводятся и не меняются; жизненный цикл алиаса им служит — виндовый detach/reattach вокруг remap-окна и POSIX-перепостановка ниже сместившейся базы (`meta_rw_alias_relocate_after_move()`). Восстановительная запись `meta_override()` вне WRITEMAP (откат setup / обновление формата / восстановление) алиасом не идёт: все её вызовы — под эксклюзивностью lock-file (`lck_rc == MDBX_RESULT_TRUE` в `dxb_setup()`, режим `MDBX_EXCLUSIVE` в `mdbx_env_turn_for_recovery()`), обычных читателей нет, наблюдатели — только lck-less читатели, для которых one-shot неупорядоченная копия мастера и была всегда видимой; поэтому двухфазный транспорт ей не требуется, и она сохраняет one-shot-форму мастера для обоих транспортов — доказательство (вызывающие, режимы блокировок, наблюдатели) в комментарии `meta_override()` в `src/meta.c` |
| L6 | Протокол `meta_update_begin/end`: `txnid_b←0` → `txnid_a←txnid` → `txnid_b←txnid`; bootid пишется до release-store `txnid_b`. Носитель — общие L6-записи `meta_update_begin_stores`/`meta_update_end_stores` в `src/meta.h`, используемые обеими ногами: основной mapping (WRITEMAP, `meta_update_begin/-end`) и read-write alias (`meta_alias_update_begin/-end`, лемма `meta-rw-alias`); читатель семплирует пару через `meta_snap()` (`src/meta.c`, двойное чтение + acq/rel), пара к release-store'ам обеих ног. Край erase→image (issue [#1086](https://github.com/Mithril-mine/libmdbx-devel/issues/1086)): release-store упорядочивает лишь предшествующее, поэтому plain-поля образа (заголовок, geometry, trees, canary, pages_retired, sign) без ограды не упорядочены за стиранием — читатель с устаревшей troika в окне ротации (meta_tap → coherency_fetch_head) принял бы старую идентичность со свежим образом (смешанный снимок). Порядок несёт producer-ограда `osal_fence_producer()` между стиранием и образом на каждой in-place ноге — якорь `@anchor:meta-commit-erase-image-fence` (src/dxb.c, WRITEMAP-нога), те же ограды в alias-ноге коммита (инлайн в `dxb_sync_locked()`); pwrite-транспорт опции OFF — отдельная двухзаписная форма без стирания и без оград (лемма `@anchor:meta-two-pwrite-update`). Оговорка WRITEMAP-ноги: poke слабого знака `unaligned_poke_u64(4, target->sign, DATASIGN_WEAK)` стоит до ограды намеренно — свежих полей образа он не несёт, а ограда ставит его раньше всех образ-сторов, так что его видимость на фоне старой идентичности (N,N) и старого образа даёт лишь исторически легитимное переходное состояние (страница покоится в слабознаковой форме между собственным коммитом и steady-перезаписью), смесь «старая идентичность ∧ свежий образ» не образуется; carve-out — лемма `@anchor:explicit-fence-last-resort` |
| meta-validate-branches | Все 14 reject/skip-ветвей `meta_validate()` полны; цепочка коррекций геометрии сохраняет `lower ≤ upper`, `fua ≤ now ≤ upper`; эквивалентности height/root/leaf/branch (issue [#454](https://github.com/Mithril-mine/libmdbx-devel/issues/454)) полны |
| sync-locked-exit-map | Каждый отказ `dxb_sync_locked()` ставит ENV_FATAL_ERROR **кроме** игнорируемого discard-scan madvise EINVAL (`dxb.c` `@anchor:dxb-sync-locked-madvise-einval-ignore`, задокументированное исключение); обновление `wr.troika` цепочки пишущих txn тем же вызовом — [module-interfaces.md](module-interfaces.md), `@anchor:sync-tap-writer-chain` |
| shrink-two-phase | `dxb_shrink_bottom ≥ largest ≥ fua` — shrink никогда не режет живые данные; нулевой сентинелл коллизионно-свободен |
| fetch-head-protocol | Цикл coherency [#269](https://github.com/Mithril-mine/libmdbx/issues/269): validate-after-read корректен; bailout 100 мс (6553 × 16.16) |
| troika-tie-rule | Полный tie тройки ⇒ старший индекс; tie-состояния = clashed (недостижимы при `meta_eq_mask == 0`) |
| pv-pages-roundtrip | `pv2pages(pages2pv(v)) == v` (машина-проверка в `mdbx_init`, CHECKING-сборки); `E∘D` идемпотентен |
| L3/troika-fsm-proof-unused | `troika_verify_fsm()` — исчерпывающее машинное доказательство FSM (216 состояний), но не вызывается нигде — обязательство: активировать ut-тестом |

### 7.3 Страничная машина / дерево

| ID | Инвариант |
|----|-----------|
| LEM-V3-1 | iov-запись нормализует disk-txnid страниц (замыкает петлю front/disk/coherency машины состояний) — load-bearing |
| PAIR-N7 | page_split root-split: сдвиг стеков курсоров ограничен `CURSOR_STACK_SIZE`; цепочка `meta_validate height < CURSOR_STACK_SIZE` ⇒ `top ≤ 30`, `top+stash ≤ 31` |
| PAIR-N9 | Машина состояний страницы `front_txnid` + запрет nested-WRITEMAP — несущие гейты `is_frozen/spilled/shadowed/modifiable` |
| PAIR-N6 | Все raw-записи `top_and_stash` в границах `[0,31]`, `stash ≥ 0` после записи |
| LEM-V4-1..5 | Branchless-поиск = точная lower_bound; сепаратор node-0 = don't-care; frozen parent ⇒ frozen children; walk-учёт байт точен для всех 5 форм страниц; combo_state packing |
| INV-V4-Z | cutoff_zikkurat: точная область вырезания, точное трёхстороннее разбиение прочих курсоров |
| LEM-V4-2 | Сепаратор ветки: node i ≥ 1 = min поддерева i; node 0 — заполнитель; refresh-at-0 в node_move/page_merge — несущий |

### 7.4 Курсоры

| ID | Инвариант |
|----|-----------|
| L7 | Зоны Z0–Z3 младшего байта flags: fastpath/slowpath одним сравнением; знак combo_state ⇔ poor/pointed (STATIC_ASSERT) |
| PAIR-N4 | Вложенный курсор всегда имеет `subcur == nullptr`; гейт `!m3->subcur` в `cursor-mut.c` `@anchor:cursor-del-subcur-gate` несущий |
| PAIR-N5 | `F_ISSET` — ALL-bits: advance-ветка `cursor_del` недостижима для не-filled outer-состояний |
| INV-CC4/CC5 | Каждая явная регистрация временного курсора в `txn->cursors[dbi]` обязана париться на каждом выходе (23 сайта проверены; единственное нарушение — cursor-put-current-dangling-registration, исправлен) |
| INV-CB1..CB6 | Границы роста sub-page (subpage_limit ≤ leaf_nodemax−NODESIZE); dupfix size bound; «отравленный» txn содержит курсоры; clc pin discipline; единая кодировка seek-промаха за концом; full-collapse навигация |
| INV-SEEK-MISS | Дополнение к `cursor-seek-exact-miss-hollow` (точный промах ⇒ полая пара — там): EQUAL-вердикты `MDBX_TO_KEY_EQUAL`, `MDBX_TO_PAIR_EQUAL`, `MDBX_TO_EXACT_KEY_VALUE_EQUAL` детерминированы и после seek шага не делают — классы исходов промахов даёт таблица семейства [cursor-mechanics.md](cursor-mechanics.md) (`@anchor:cursor-both-family-tables`); судьба курсора при промахе `MDBX_TO_KEY_EQUAL` оговорена в контракте `mdbx.h` — NOTFOUND при существующем большем ключе, курсор остаётся на ближайшем большем ключе, запись читаема и removable; промах за концом — единая EOF-кодировка (INV-CB6), после незавершённого SET_RANGE за концом отказавший курсор не читает и не перезаписывает последнюю запись (issue [#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689), фикс [b1d2f87a](https://github.com/Mithril-mine/libmdbx-devel/commit/b1d2f87a21cb6e681daf6dbaf45187f328651a66), юнит `tests/ut/issues/set-range-past-end-gh689.c++`); измеренные классы и судьбы промахов — [cursor-mechanics.md](cursor-mechanics.md) (+ `.en`, [PR #926](https://github.com/Mithril-mine/libmdbx-devel/pull/926)) |
| INV-CUT-COUNT | Счётчик таблицы (`tree->items`) — свидетельство удалений для cut-API (`mdbx_cursor_bunch_delete()` и `mdbx_cursor_delete_range()` в `api-cursor.c`): на каждом выходе после удалённой записи счётчик уже уменьшен, поэтому одно сравнение на выходе (`tree_cutoff_range()` в `tree-cutoff.c` и выход `mdbx_cursor_bunch_delete()`) отличает ошибку после удаления — счётчик изменён, транзакция помечается `MDBX_TXN_ERROR` — от ошибки до первого удаления — счётчик цел, транзакция остаётся в состоянии, которое оставил отказавший шаг. Свойство держат сайты: `cursor_del()` в `cursor-mut.c` считает целый ключ до `node_del()` и одно значение DUPSORT-ключа — на выходе ошибки вложенного удаления; дубликатный цикл `cutoff_storey()` сводит счётчик таблицы и копию второго курсора на каждом выходе, ошибочные включены; заголовок вложенного дерева в узле на успехе пишет хвост выреза — внешний `cursor_del()` возвращает в узел освеженную копию `begin` или удаляет узел вместе с последними значениями ключа, на ошибочном выходе пишет заголовок сам выход, поскольку ошибка возвращается мимо хвоста; `tree_cutoff_twig()` уменьшает счётчик на листе до его retire; `cutoff_zikkurat()` и `tbl_purge()` в `table.c` помечают транзакцию при любой своей ошибке, а счётчик очищаемой таблицы обнуляется только по завершении очистки. Доказано матрицами отказов с fault'ом после первого удаления: `cut-txn-error` (все 11 действий и все 7 форм диапазона) и `delete-range-contracts` ([#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)) |
| cursor-seek-exact-miss-hollow | Каждый промах точного поиска в `cursor_seek()` модуля `cursor-seek.c` (`SET`/`SET_KEY` — по ключу; `GET_BOTH` — по паре; `GET_BOTH_RANGE` — по ключу и по значению, на мульти- и на одиночном ключе) выходит из функции только через общий `target_not_found` (`@anchor:cursor-seek-target-not-found-hollow`): `NOTFOUND` ⇒ hollow пары. Постусловие проверяют `cASSERT0` в `cursor_ops()`; иные `NOTFOUND`-выходы — транзиентные пустые структуры (пустой первый лист при создании первой страницы, пустой корень пустой таблицы), исключённые условием `mc->tree->items` постусловия. Закрепления: юнит `both-range-single-miss-hollow-gh0674`, ячейки `key_single_value_above_all` измерителя `mechanics-measure`; близнецы `stable`/`lts` несут ту же ногу без исправления — лемма верна для master; перенос — отдельная производная для ветки |
| cursor-check-drowned-baddbi | «Утонувший» курсор — читающей транзакции, чей dbi-слот освобождён на уровне env чужим `mdbx_drop(dbi, del=true)`+commit или синхронным освобождением, либо пишущей транзакции, чей слот освобождён коммитом вложенной: метку слота пишут (`src/dbi.c`) `dbi_update()` при коммите чужой или вложенной транзакции и `dbi_close_locked()` — из `mdbx_dbi_close()`, из `mdbx_drop(dbi, del=true)` для fresh-хендла (обе через `dbi_close_release()`) и из bail-out/gone веток `dbi_open_locked()` — во всех случаях без коммита транзакции, держащей курсор; все очищают `env->dbs_flags[dbi]` и сдвигают последовательность, а env->n_dbi за освобождённый слот уменьшает фактически лишь освобождение верхнего именованного слота: `dbi_update()` пропускает хендл, который находит неизменным, и не трогает безымянный слот, `dbi_close_locked()` для безымянного слота ничего не делает, а цикл усечения идёт по концевым «дырам» и может остановиться ниже освобождённого слота, — отчего dbi_state курсора указывает мимо `txn->dbi_state + env->n_dbi` (единственный дизъюнкт предиката `cursor_drowned()`, `src/cursor.h`; подтверждено gdb в Debug-дереве по читающей и пишущей ногам юнита; предикат вычисляется только за воротами живой сигнатуры, а живой курсор получает dbi_state в `couple_init()` и лишается его лишь `cursor_drown()` — вместе со сменой сигнатуры, т.е. мимо ворот). Условие распознавания отвечает о настоящем `env->n_dbi`: хендл курсора лежит за текущим пространством хендлов env (`dbi_state >= txn->dbi_state + env->n_dbi`) — чем его фактически наделяет освобождение верхнего именованного слота; занявший слот обратно возвращает хендл внутрь пространства и распознавание заканчивается (`mdbx_cursor_dbi()` возвращает номер слота, чтения отвечают через механизм последовательности dbi — проверено чтением кода `cursor_check()`/`dbi_changed()`). Для позиции слота, которая не была освобождена, и для освобождения не-верхнего слота (хендл внутри пространства, предикат ложен) курсор сохраняет прежние ответы базы — abort там не было и не добавлено: чтения отвечают `MDBX_BAD_DBI` прежним механизмом последовательности dbi, `mdbx_cursor_dbi()` возвращает номер слота, unbind при активной вложенной транзакции — `MDBX_EINVAL` (нога `two_tables` закрепляет это как «не изменилось», не часть нового контракта). Тогда операции с кодом ошибки читают `MDBX_BAD_DBI`, как остальные операции того же читателя через `dbi_check()->dbi_import()`; put/del поверх read-only транзакции отвечают `MDBX_EACCES` из `check_txn()` — он вынесен в `cursor_check()` до предиката, ибо зависит только от транзакции (сигнатура, флаги, владелец), но не от dbi-номера; приоритет `check_txn()`: ошибочное (`MDBX_TXN_ERROR`) состояние отвечает `MDBX_BAD_TXN` только для операций, чья проверка включает этот бит — `cursor_check_pure()`/`cursor_check_ro()`/`cursor_check_rw()` (все операции с данными); `cursor_check(mc, 0)` (`mdbx_cursor_set_userctx()`/`mdbx_cursor_ignord()`) вовсе не ставит ворот транзакции, а семейство перепривязки/сброса/копирования (`check_txn()` с `MDBX_TXN_FINISHED`/`MDBX_TXN_HAS_CHILD`, без `MDBX_TXN_ERROR`) её пропускает — там отвечает воротами утонувшего `MDBX_BAD_DBI`, а перепривязка к валидному хендлу — `SUCCESS` (unbind отвечает `MDBX_BAD_DBI` при совпадении ошибочного состояния и активной вложенной); припаркованное состояние отвечает `MDBX_BAD_TXN` для операций с данными, чья проверка включает бит `MDBX_TXN_PARKED`, без автораспарковки, чистые проверки (`cursor_check_pure`) припаркованную транзакцию пропускают и отвечают `MDBX_BAD_DBI`; перепривязка (`mdbx_cursor_bind()`/`mdbx_cursor_renew()`, чей `check_txn()` вызывается с битом `MDBX_TXN_HAS_CHILD`) при активной вложенной транзакции отвечает `MDBX_BAD_TXN`, а не `SUCCESS`/`MDBX_BAD_DBI`; перепривязка утонувшего курсора к валидному хендлу — `mdbx_cursor_bind()` и `mdbx_cursor_copy()` с утонувшим приёмником — отвечает `SUCCESS`, как разрешает контракт `mdbx_cursor_bind()`: сравнение `mc->dbi_state == txn->dbi_state + dbi` для такого курсора всегда ложно и выполняется без ассерта `cursor_dbi()`, дальше unbind/cursor_init() перепривязывают курсор, и он снова пригоден (валидность самого хендла отвечает `dbi_check()`); `mdbx_cursor_dbi()` отвечает `UINT_MAX` — как для неживого курсора; `mdbx_cursor_renew()` отвечает `MDBX_BAD_DBI` через `dbi_check()`; отцепление `mdbx_cursor_unbind()`/`mdbx_cursor_close2()` (`src/api-cursor.c`) берёт dbi-номер из `clc` (`cursor_dbi_from_clc()`, как `mdbx_cursor_renew()`) и отвечает `SUCCESS`, но при активной вложенной транзакции `mdbx_cursor_unbind()` утонувшего курсора отвечает `MDBX_BAD_DBI` — её «специальный случай» вычисляет `cursor_dbi()` (утопание достижимо и в пишущей транзакции: drop+commit вложенной освобождает слот через `dbi_update()` и топит курсор внешней). Никогда abort и работа по «дикому» dbi-номеру. Держат сайты: `cursor_check()` распознаёт предикатом `cursor_drowned()` после `check_txn()`, но до `cursor_is_tracked()`/`cursor_dbi()`/`cursor_dbi_changed()` — порядок: сигнатура → check_txn → утонувший → tracked → dbi_changed (`@anchor:cursor-check-drowned-baddbi`); `mdbx_cursor_dbi()` отвечает `UINT_MAX`; ворота активной вложенной транзакции в `mdbx_cursor_unbind()` (`@anchor:api-cursor-unbind-drowned-baddbi`). Ассерт `cursor_dbi` (`dbi < env->n_dbi`) остаётся индикатором настоящего повреждения и не ослаблен. Контракт заявлен в `mdbx.h` при `mdbx_cursor_get()` (`\retval MDBX_BAD_DBI` для операций чтения, put/del оговаривают `MDBX_EACCES` как первоочередной ответ read-only транзакции, unbind и перепривязка к валидному хендлу — `SUCCESS`), соседи — отсылкой (`\retval MDBX_BAD_DBI` и/или `\see`: `mdbx_cursor_renew()`, `mdbx_cursor_bind()`, `mdbx_cursor_copy()`, `mdbx_cursor_put()`, `mdbx_cursor_del()`, `mdbx_cursor_count()`, `mdbx_cursor_get_batch()`, `mdbx_cursor_count_ex()`, `mdbx_cursor_on_first()`, `mdbx_cursor_on_last()`, `mdbx_cursor_on_first_dup()`, `mdbx_cursor_on_last_dup()`, `mdbx_cursor_reset()`, `mdbx_cursor_scroll()`, `mdbx_cursor_distance()`, `mdbx_cursor_distribute()`, `mdbx_cursor_bunch_delete()`, `mdbx_cursor_delete_range()`, `mdbx_cursor_set_userctx()`, `mdbx_cursor_ignord()`, `mdbx_estimate_move()`); `mdbx_cursor_compare()` отсылает `\see` с оговоркой — отвечает величиной-сентинелом, а не кодом ошибки; `mdbx_cursor_unbind()` оговаривает `SUCCESS` и исключение активной вложенной транзакции, `mdbx_cursor_dbi()` — `UINT_MAX`. Закреплено юнитом `dropped-table-cursor-baddbi-gh0976` (`tests/ut/issues/dropped-table-cursor-baddbi-gh0976.c++`, 9 ног): красное доказательство юнита — на чистом базовом дереве (master) в отдельном worktree, Debug — SIGABRT ассерта `cursor_dbi`, в NDEBUG — расхождение пинов (ответ `mdbx_cursor_dbi()` и unbind_nested); захват красного прогона покрывает юнит до позднейших двух ассертов ноги two_tables (не-верхний getter и unbind) и до ноги txn_state_priority, ноги get/read/write/foreign-close/rebind/copy-dest/unbind-nested/two-tables/txn-state-priority зелёные на исправлении (issue [#976](https://github.com/Mithril-mine/libmdbx-devel/issues/976)) |
| cursor-full-marks-transaction | Каждый выход-индикатор повреждения — `MDBX_CURSOR_FULL` и `MDBX_CORRUPTED` компактирующего копирования — помечает транзакцию операции (`MDBX_TXN_ERROR`) без исключений: код — индикатор повреждения («usually indicates corruption» по `mdbx.h`), а вызывающий, игнорирующий ошибку, не должен оставить операцию рабочей. Недостижимость для корректного дерева выводится из формы, а не из границы роста: тело `fix_parent` входится только при `mc->top > 0` внутреннего курсора, а его in-place перезапись достижима лишь через `MDBX_CURRENT`-ногу внешнего put с предусловием «ровно одно значение и тот же размер» (условие ветки `@anchor:cursor-put-current-replace-values`, не взятой); корректное дерево с одним элементом — одна страница, `top == 0`, нога не входится. Walk: проверка `mc->top >= deep_limit` не наступает, ибо `deep_limit` — глубина левого края плюс один, а корректное дерево однородно по глубине листьев. Выходы, помечавшие и прежде (`cursor_push()`, stash-выход `page_split()`), недостижимы для открытой БД по соседней строке `PAIR-N7` этой таблицы (высота < `CURSOR_STACK_SIZE`, где `CURSOR_STACK_SIZE = 16 + MDBX_WORDBITS / 4`; отсюда на 64 битах `top ≤ 30`, `top+stash ≤ 31`, на 32 битах `top ≤ 22`, `top+stash ≤ 23`). Сайты: `cursor_push()` (`src/cursor.h`) — `be_poor()` + пометка, каноническая идиома; stash-выход `page_split()` (`src/page-split.c`) — через общий `bailout:`; восемь отказов `cursor_validate()` (`src/cursor-setup.c`) — в `cursor_put()`/`cursor_del()` (`src/cursor-mut.c`) через `cursor_validate_failed()`, в `page_split()` и `tree-ops.c` через `ENSURE_OBJ`-паники (кода пользователю нет); выход предела стека в `fix_parent` ветке `cursor_put()` после применённого in-place изменения и выполненного распространения ключа — `@anchor:cursor-put-fixparent-cursor-full`, issue [#870](https://github.com/Mithril-mine/libmdbx-devel/issues/870); компактирующее копирование `mdbx_txn_copy2fd()`/`mdbx_txn_copy2pathname()` (и их W/T-варианты, C++ `txn::copy()`, `env::copy()`, `mdbx_env_copy*()`, `src/tools/copy.c`) — все его выходы-индикаторы возвращают код к единственной точке пометки в `copy2fd()` сразу после вызова копии (`@anchor:copy2fd-indicator-exit-marks-txn`) без промежуточной подмены, кроме отказа самого `osal_thread_join()` после уже обнаруженного индикатора — практически недостижимого (EINVAL/ESRCH/EDEADLK от `pthread_join`; на Windows `WAIT_FAILED` переводится в код `GetLastError()`), когда возвращается его код, а пометка не ставится: `MDBX_CURSOR_FULL` обхода (`@anchor:copy-walk-cursor-full`) и собственные `MDBX_CORRUPTED` копии (`@anchor:copy-walk-corrupt-node-size`, `@anchor:copy-gc-rowdata-corrupt`, `@anchor:copy-post-walk-page-mismatch`, `@anchor:copy-pipe-root-mismatch`); `copy_asis()` ни того, ни другого кода не возвращает — проверка инертна на неуплотняющей ноге; помечается транзакция, переданная копии: у `mdbx_txn_copy2fd()`/`mdbx_txn_copy2pathname()` — переданная вызывающим (не обязательно read-only: `copy2fd()` требует лишь отсутствия `MDBX_TXN_DIRTY`), `MDBX_CP_DISPOSE_TXN` лишь завершает её после копии, а внутреннюю транзакцию создают и сами же завершают только `mdbx_env_copy*()`. Историческое обоснование непометки при копировании («обходной путь для восстановления БД») устраняется: сценарий спасения данных переезжает в режим спасения `mdbx_chk`, который ещё не реализован — открытый вопрос issue [#934](https://github.com/Mithril-mine/libmdbx-devel/issues/934). Мотивация пометки та же, что у правила audit-валидаций из issue [#757](https://github.com/Mithril-mine/libmdbx-devel/issues/757) (комментарий перед `cursor_validate_failed()` в `src/cursor-mut.c`). Контракт зеркалится заметкой при `MDBX_CURSOR_FULL` и у `mdbx_txn_copy2pathname()` в `mdbx.h` (`mdbx_txn_copy2fd()` отсылает `\see`); закреплено юнитом `cursor-full-txn-error-gh0870` — три `TEST_F`-ноги: две на крафт-файле высокого тонкого вложенного дерева (fix_parent через `MDBX_CURRENT`-put; walk по `MDBX_CURSOR_FULL`), третья — на отдельном файле без высокого дерева, где копия возвращает `MDBX_CORRUPTED` ещё до walk'а: испорченный счётчик слотов GC-записи отвергается `gc_check_rowdata()` (`@anchor:copy-gc-rowdata-corrupt`), красные на базе и зелёные на исправлении |
| cursor-put-writes-leave-filled | Каждый пишущий put оставляет курсор на записанной записи без меток конца данных (состояние `R`); put без новой записи не позиционирует курсор на новую запись и сохраняет состояние предыдущей операции. Пишущие выходы `cursor_put()`: общий успех-выход (`@anchor:cursor-put-shared-exit-refill`) — путь вставки ключа; no-seek-нога `MDBX_CURRENT` с другим размером значения (удаление `node_del` + вставка) и append-equal нога (`@anchor:cursor-put-append-equal-update-inplace`); in-place-перезаписи — `@anchor:cursor-put-current-inplace-refill` (тот же размер, plain и `DUPSORT`-одиночный узел), `@anchor:cursor-put-overflow-inplace-refill` (перезапись в существующей overflow-странице: равная длина ⇒ тот же `largechunk_npages`, страница данной транзакции, `MAIN_DBI` ⇒ порог 0), `@anchor:cursor-put-fixparent-inplace-refill` (dupfix-слот и inner-key); multi-value replace `@anchor:cursor-put-current-replace-values` приходит заполненным (del + seek, который снимает метки). Выходы без записи — курсор сохраняет состояние предыдущей операции: равное значение до проверки порядка (`@anchor:cursor-put-samedata-noop`), те же данные под `MDBX_CURRENT` (`@anchor:cursor-put-same-data-nothing-to-update`), тот же ключ и значение во вложенном дереве (`@anchor:cursor-put-inner-same-key-kept`), равное одиночное значение plain-узла на ноге `MDBX_ALLDUPS` (`@anchor:cursor-put-alldups-equal-single-kept`), внутренний точный поиск с теми же данными (`@anchor:cursor-put-inner-exact-same-data-kept`), пустая пачка `MDBX_MULTIPLE` (`@anchor:cursor-put-multiple-empty-after-delete`; без `CURRENT` — возврат до всякого поиска, `@anchor:cursor-put-multiple-zero-len-success`; с `CURRENT` — удаление текущих значений `@anchor:cursor-put-multiple-del-then-insert` без последующей вставки). Закрепления: юнит `cursor-put-current-at-eof-gh0958` — пять красных/зелёных ног с eof- и immediate-PREV-оракулами и две characterisation-ноги; золото `put_flags_lifecycle` измерителя `mechanics-measure` (`29/9e2af280fce782e6` против `29/803ce692ce56b4b5` на неисправленном движке); строки 5.12 `cursor-mechanics.md` (+ `.en`) |

### 7.5 Транзакции / GC

| ID | Инвариант |
|----|-----------|
| INV-T1 | nested begin: geo/dbi_seqs/dbi_sparse снимок ДО первой падающей аллокации ([#448](https://github.com/Mithril-mine/libmdbx-devel/issues/448)); field-state-таблица всех failure-сайтов |
| INV-T2/L4 | `txn_shadow_cursors` при отказе восстанавливает родительские цепочки через backup для любой позиции отказа |
| INV-T3 | nested_join: все резервы (repnl/spill/dirty) выполнены до границы «дальше отказов нет» |
| INV-T5 | Между успехом `txn_write` и `dxb_sync_locked` нет падающих операций: полузаписанные страницы — недостижимый мусор до flip меты |
| INV-T6 | NOMETASYNC `txnid_dist` согласован между txn-basal и dxb_sync_locked (машина-проверено) |
| INV-T8 | unpark: POSIX-veto move при живом слоте; Windows same-base remap — проектное поведение; moved-base detection несущий |
| INV-T9 | dpl_setlen НЕ клампит `sorted` — на этом держится учёт refund/spill |
| INV-T10 | `audit_ex` — тождество страничного баланса (ловит двойное выделение и неучтённые страницы), доверяет поддерживаемой статистике |
| L5 | Аллокация `basal_txn` включает `sizeof(cursor_couple_t)` под GC-курсор |
| INV-PREPFLAG | `flags += / -= z_gcu_preparation` — точный set/clear (ни одно zone-состояние не несёт бит 0x02); + STATIC_ASSERT(ALLOC_RESERVE == z_gcu_preparation) делает GC self-reclaim гейт |
| LEM-STOCKPILE/ESCALATION | Терминация gc_prepare_stockpile(4retired): каждый успешный num=1 RESERVE растит repnl или поглощает конечный GC id; эскалация бюджета — 1/13 геометрическая сумма |
| INV-D1 | Дедупликация arcs-карты defrag через чередование walk-опций (cycle-2+ с dont_walk_MAIN) |
| INV-D2 | Defrag двигает только free/moving страницы — смещение LP самозалечивается |
| L4 | rkl_push при дубликате откатывает сдвинутый хвост (исторический off-by-one закрыт) |
| checkpoint-failure-aborts-transaction | Судьба транзакции при отказе `mdbx_txn_checkpoint()`: чекпоинт эквивалентен commit + новый begin без отпускания writer-блокировки (`txn_rw_already_locked`), и отказ любого плеча оставляет дескриптор транзакции завершённым (`MDBX_TXN_FINISHED`) — живой транзакции нет, работу — согласно плечу (ниже); явный `mdbx_txn_abort()` от вызывающего для basal-случая отвечает лишь `MDBX_BAD_TXN`, для nested трогает уже освобождённую память — корректная реакция вызывающего в обоих случаях «забыть» мёртвый дескриптор. Basal (`txn_basal_checkpoint()`): отказ commit-плеча `txn_basal_commit()` ⇒ `MDBX_TXN_ERROR` и `txn_basal_end(txn, true)` — abort с откатом dbi-состояний и отпуском блокировки; отказ begin-плеча `txn_basal_start()` (падение `basal_start_locked()`; pre-lock проверки BUSY/OVERLAPPING сюда не доходят — чекпоинт приходит с `txn_rw_already_locked`) ⇒ тот же `txn_basal_end(txn, true)` внутри `txn_basal_start()` (с `txn_rw_already_locked` сам begin блокировки не брал и своей разблокировки не выполняет — этот `txn_basal_end(txn, true)` единственный владелец отпуска блокировки на этом пути (второй триггер отпуска у `txn_basal_end()`, отказ `dbi_update()`, на этом пути не достигается — начинаемая транзакция ещё не «грязна»; в ASan/Valgrind-сборках второй потенциальный участник отпуска — `dxb_sanitize_tail()`, но на этом пути он идёт ветвью владельца блокировки и её не отпускает)), при этом данные уже зафиксированы предыдущим шагом — abort завершает дескриптор и несостоявшийся begin, не данные; отказ самого `txn_basal_end(txn, false)` после успешного commit оставляет дескриптор `FINISHED` и отпускает блокировку. Nested (`txn_nested_checkpoint()`): отказ любого плеча — `nested_join()` (commit-плечо, отказ до влития в родителя) или `nested_start()` (begin-плечо) — ⇒ `txn_nested_abort()` (`nested_undo()` + `nested_free()`): дескриптор прерван и освобождён, а работа вложенной транзакции отменена целиком, включая уже влитую в родителя — `nested_undo()` возвращает списки retired-страниц, курсоры и геометрию родителя к до-чекпоинтному состоянию. Обёртка `mdbx_txn_checkpoint()` при отказе commit'а вложенного ребёнка (средняя точка) явно прерывает внешнюю транзакцию `mdbx_txn_abort()`. Диспозиция смоделирована guard'ом `checkpoint()` тестового harness — ветка MDBX_MAP_FULL при `--ignore-dbfull`, `@anchor:checkpoint-guard-forgets-dead-handle` (issue [#658](https://github.com/Mithril-mine/libmdbx-devel/issues/658)) |

### 7.6 Координация (S9)

| ID | Инвариант |
|----|-----------|
| INV-S9-1 | bind: poison-txnid → publish-pid; краш в любой точке публикации не оставляет видимой «живой» записи |
| INV-S9-2 | `rdt_length` — единственный писатель-сайт под мьютексом; все читатели через `rdt_count()` (кламп к max_readers) |
| INV-S9-3 | pid-reuse деградирует только liveness (ложная «живость» — безопасна); EOWNERDEAD-recovery проверяет всех читателей до `pthread_mutex_consistent` |
| INV-S9-4 | lckless ⇔ только RDONLY-совместимые сценарии (гейт ALL-bits, машина-проверено) |
| INV-S9-5 | fork: ребёнок реинициализирует все process-мьютексы, никогда не разрушает родительские ipc |
| INV-S9-6 | Все `#error` flavor-гейты (lck-posix, lck-futex, layout-lck, и гейт привязки в options.h) — compile-time; автодетект выбирает только покрытые flavors |
| INV-S9-7 | futex-steal-protocol (MACOS-WAIT-ADDRESS-ROBUST), правила безопасности (`src/lck-futex.c`): (1) слово блокировки — `{флаг ожидающих:1 | штамп31 << 32 | pid32}`, 0 = свободно, поколение держателя — штамп и pid; штамп — один случайный nonce на процесс: минтуется при создании первого окружения, в пределах одного запуска процесса не меняется, а ребёнок после fork сбрасывает унаследованный штамп (`lck_futex_afterfork`) и минтует свой при первом создании окружения или первом открытии lck-файла — иначе слово умершего предка читалось бы как своё поколение потомка с переиспользованным pid; коллизия nonce с мёртвым предшественником (2^-31) даёт stall, но не ошибочную кражу; (2) слово классифицируется при захвате в одном месте: своё поколение (наш pid, наш штамп) — держит поток этого процесса, не пробуется и не крадётся никогда; «остаток» (наш pid, чужой штамп) — доказуемо мёртвый предшественник (pid живых процессов уникальны, у живого процесса один штамп), реклейм CAS'ом без пробы; чужой pid — проба байта живости по расписанию (первая при первом наблюдении поколения слова, далее удвоение 10→640 мс), кража CAS'ом только после двух подряд свободных проб одного и того же поколения слова (флаг ожидающих свидетельство не перезапускает) не ближе базового интервала (10 мс) друг от друга: мёртвый при первом наблюдении реклеймится в пределах двух базовых интервалов, умерший позже — в пределах 640 мс плюс базовый; (3) собственный pid при захвате не пробуется никогда: на darwin проба собственного байта через собственный дескриптор окружения всегда отвечает «свободен» (измерено для per-descriptor замков `F_OFD_SETLK` — выбор по умолчанию всех darwin-мишеней, чей SDK их имеет, macOS 11 и новее; классический record lock не конфликтует с процессом-владельцем), и ни одна платформа не считается отвечающей иначе; (4) каждый steal и каждый heal — CAS ровно того значения, которое наблюдено до сбора свидетельств; неудачный CAS = слово изменил кто-то другой — оно перечитывается и классифицируется заново, и у heal свидетельство смерти — штамп остатка: перечитанное слово того же остатка освобождается без новой пробы, даже с поднятым флагом ожидающих; (5) try-lock не ждёт живого держателя: не более двух проб на вызов, сон суммарно не длиннее базового интервала и только для подтверждения предполагаемой смерти, поэтому мёртвый писатель реклеймится и через `MDBX_TXN_TRY`-цикл (критерий теста `killed-writer-recovery-gh0328`); (6) ошибки инфраструктуры — «неизвестно», никогда не смерть, и никогда не бесконечный цикл: ошибка пробы — лог и счётчик подряд, три подряд → recoverable `MDBX_BUSY` без hosing (тот же код у блокирующего захвата, в т.ч. читающей транзакции через таблицу читателей); исход wait: сигнал, таймаут и spurious — не ошибка, слово перечитывается и wait повторяется, счётчик неудач обнуляется; неудачный wait — лог и один счётчик подряд (через изменения поколения слова), три подряд любого вида → конец захвата, вид третьего решает: transient-ответ примитива (ENOMEM, EFAULT) → recoverable `MDBX_BUSY`, иначе (EINVAL и т.п. — сломанный примитив) → через общую воронку отказа, env hosed, как в остальных flavor'ах; try-lock при первой же неудаче wait отвечает `MDBX_BUSY`; (7) украденное или реклеймированное слово используется только после успешного `lck_ipclock_ownerdead_recover()`, при ошибке восстановления слово освобождается; (8) остатки краша лечатся при открытии процесса, переиспользовавшего pid умершего (`lck_init_flavor`), иначе чужие ожидающие читают этот pid как живого, пока процесс держит БД открытой; (9) флаг ожидающих живёт в самом слове (бит 63) — один объект, одно действие: ожидающий поднимает его CAS'ом того же слова перед первым сном на поколении (неудачный CAS — слово сменилось либо флаг поднял другой ожидающий — и слово перечитывается без сна), освобождение — CAS слова в 0: обычно ожидаемое значение — своё поколение без флага, а когда этот CAS не удался (в слове флаг ожидающего либо оно уже не наше), холодный помощник берёт только что прочитанное значение ожидаемым для своего CAS; флаг освобождение узнаёт из значения, которое заменил его CAS (RMW читает последнее значение в порядке модификаций слова), так что порядок между двумя объектами не требуется и C11 здесь достаточно; ядро перепроверяет значение слова при входе в wait; wait и wake одного адреса идут в одном режиме — shared для слов отображения lck-файла, private для stub'а без lck; (10) ограничения с последствиями: смерть отдельного потока внутри живого процесса не обнаруживается (как у SYSV), наследования приоритета нет; один pid в двух PID-namespace и две копии библиотеки в одном процессе — вне контракта: слово живого держателя там имеет вид «остатка» и захватывается без пробы; надёжность держится на per-descriptor замках — закрытие дескриптора снимает замки только этого дескриптора, и байт живого окружения живёт, пока открыто окружение; классические per-process замки её не дают: закрытие любого дескриптора lck-файла снимает все замки процесса на нём, и живой процесс без байта читается как мёртвый — его слоты читателей подчищаются, а слова блокировки захватываются после двух «свободных» проб; такие пути требуют двух окружений одного процесса на одну БД: при `MDBX_DBG_LEGACY_MULTIOPEN` они сосуществуют (флаг, выставленный до первого замка, выбирает и сами классические замки), а без флага существуют одно мгновение, когда два потока впервые открывают одну БД одновременно — проверка соседей до открытия lck-файла пропускает окружение, ещё не опубликовавшее дескриптор (`rthc_neighbor_check()`), отказ приходит лишь после открытия lck-файла: из `lck_seize()`, когда замки двух дескрипторов одного процесса конфликтуют между собой (per-descriptor конфликтуют), иначе из `lck_setup_locked()` после захвата — потоку, который встретил там другого (одному из двух либо обоим); при классических замках закрытие отклонённого выполняет тот же restore; закрытие дескриптора соседа в `lck_destroy()` возвращает байт первым, не блокируясь — два «свободных» ответа претендент получает лишь при вытеснении восстанавливающего потока между двумя соседними syscall'ами дольше базового интервала, а при неудаче самого восстановления байта не возвращает ничего и помечает соседа отказавшим; отказ close восстановлению не помеха, а его ошибка остаётся исходом разрушения; ветвь отказа `osal_fileid_by_fd()` в `lck_setup()` и закрытие lck-дескриптора, открытого `mdbx_env_delete()`, возвращают байты соседа тем же restore'ом (`lck_sibling_restore()`), каким их возвращает `lck_destroy()`; отказ удаления — третий контракт семейства: `mdbx_env_delete()` с режимом выше `MDBX_ENV_JUST_DELETE` под классическими замками ищет открытое окружение этого процесса по идентичности lck-файла до открытия lck-дескриптора — stat по пути, как проверка соседей при открытии (`rthc_neighbor_check()`): отклонённое удаление не открывает lck-дескриптора, а потому ничего не роняет у соседа, — и отвечает `MDBX_BUSY`; неудачный запрос идентичности отклоняет удаление с ошибкой запроса, ничего не удаляя; если же lck-файл появился между stat'ом и открытием дескриптора, идентичность дозапрашивается у дескриптора и ключит повторную проверку отказа и тот же restore; та же идентичность — ключ restore при закрытии дескриптора для соседа, зарегистрировавшегося после проверки ([#865](https://github.com/Mithril-mine/libmdbx-devel/pull/865)); тот же restore берёт соседа таким, каков он в этот момент: сосед, захвативший БД эксклюзивно и ещё не завершивший открытие (обычный путь первого открытия, оно заканчивается downgrade'ом), получает кооперативные замки — байт блокировки shared, замок файла данных, сведённый к байту процесса, — и инициализирует регион блокировки как единственный процесс, держа меньше эксклюзивных замков: в это время другой процесс может открыть БД; классические замки действуют и без флага — в сборке, выключившей per-descriptor замки (`MDBX_USE_OFDLOCKS=0`, `MDBX_SAFE4QEMU`), и через run-time fallback `lck_op()` на файловой системе без них, — так что одновременное первое открытие приводит к этим путям и без отладочного флага; позднее повторное открытие отказывается ещё до открытия lck-файла, а окружение закрывается, оставаясь зарегистрированным; свидетельство захвата привязано к поколению слова, одинаковому при каждом захвате одного процесса, поэтому довольно двух таких окон одного удерживаемого слова; семейство относится к общему коду lck и в равной мере к очистке устаревших читателей всех POSIX-flavor'ов, его и структурное лечение несёт [#692](https://github.com/Mithril-mine/libmdbx-devel/issues/692); dxb-половина семейства — восстановление замков файла данных КАЖДОГО соседа того же процесса на путях close и ворот отказа удаления по dxb-идентичности — выделена в лемму lck-dxb-classic-restore |
| LEM-LCK-FCNTL-KIND-ONE-SHOT | Однократный выбор fcntl op-кодов процесса (`@anchor:lck-fcntl-kind-one-shot`, src/lck-posix.c, сборки с per-descriptor замками) — одно атомарное слово и ни одного транзиентного состояния: 0 = «не выбрано», иначе упакованная тройка кодов (байты [23:16] setlk, [15:8] setlkw, [7:0] getlk), читатель кодов — аксессоры op_setlk/op_setlkw/op_getlk, одна acquire-загрузка слова каждая, так что согласованность тройки структурна; вид замков выводится `classic_locks_p()` из кода setlk слова relaxed-загрузкой — доводы достаточности relaxed-загрузки приведены при определении в src/lck-posix.c по группам потребителей: для `lck_classic_locks()` — вызовы из `mdbx_env_delete()` (src/api-env.c), свежим чтением в каждой точке решения, без одного значения на вызов удаления: первое — до открытия дескрипторов (stat-поиск lck-ключа), затем fd-блок окна дозапроса перечитывает слово после открытия lck-дескриптора — он исполняется ровно при несформированной lck-идентичности, то есть именно в случае, когда устаревшее «не classic» первого чтения пропустило stat-поиск, — и отказывает сам, и dxb-ворот (`@anchor:env-delete-dxb-classic-sibling-refusal`) перечитывает перед собственным поиском; такое чтение возможно лишь в пределах задержки распространения CAS понижения OFD→classic, а остаток этого окна несёт тот же класс снапшот-ответов, что назван в лемме lck-dxb-classic-restore; whole-file замок под классическим видом не защита: per-process замки внутри процесса не конфликтуют; для `lck_sibling_restore()` и `lck_destroy()` — довод временной, и именно временной, а не отношение happens-before (acquire-загрузка его бы не дала): classic-кодов замок существует лишь по завершении syscall того `lck_op()`, который прочитал слово после этого CAS, — повтор понижающего или любой позднейший вызов; устаревшим («не classic») бывает лишь чтение, выданное в пределах задержки распространения CAS — окна «в полёте» загрузки на когерентной памяти, которое syscall расстановщика переживает; оба потребителя читают слово sequenced после собственного `close()`, так что неправильно пропущенное восстановление требовало бы завершения syscall расстановщика внутри этой задержки — на когерентной памяти эти окна не пересекаются; что этот довод по времени не ограничивает, здесь не доказывается и остаётся открытым вопросом владельца (раздел «решения для владельца» тела PR); выбор публикуется одним CAS 0→тройка — первый публикующий выигрывает, проигравший вход читает его слово, ожиданий нет вовсе, — и понижение OFD→classic при первой OFD-команде, ответившей ENOSYS/EINVAL (`lck_op()`, `@anchor:lck-op-ofd-downgrade`) публикуется одним CAS того же слова OFD-тройка→classic-тройка, не удающийся CAS означает, что понизивший был, и повтор берёт код из слова; команда вызова `lck_op()` классифицируется по значению (`cmd_getlk_p()`/`cmd_setlkw_p()`) — решение одного вызова опирается на одно наблюдение вида, и слово в `lck_op()` вне ветки отката не перечитывается (доказательство — нога «проба живости переживает понижение вида» юнита first-open-choice-race-gh0891 (tests/ut/issues/first-open-choice-race-gh0891.c++)); единственность каждого перехода держится CAS'ом целого слова — никаких промежуточных состояний и никаких вторых писателей, которые могли бы гоняться. Входы в выбор — четыре места вызова `choice_fcntl_once()`: `@anchor:lck-choice-entry-osal-lockfile` (osal_lockfile()), `@anchor:lck-choice-entry-lck-seize` (lck_seize()), `@anchor:lck-choice-entry-lck-classic-locks` (lck_classic_locks() — вызывается и до первого seize процесса, и после него из `mdbx_env_delete()`), `@anchor:lck-choice-entry-lck-sibling-restore` (lck_sibling_restore() под удерживаемым `rthc_lock()`); ни один вход не ждёт и не оставляет незавершённого состояния: вошедший в окно выбора (например, удержанный testing-API задержкой `mdbx_tst_lck_choice_delay()`) может исчезнуть вместе с fork — слово остаётся нулём, и следующий входящий выбирает сам, так что первое открытие ребёнка не ждёт; нога «fork внутри окна выбора» выполняется без `MDBX_DBG_LEGACY_MULTIOPEN`: в ребёнке `rthc_afterfork()` (src/rthc.c) затапливает унаследованные регистрации и обнуляет таблицу, так что первое открытие ребёнка регистрируется как в отдельном процессе — отказа `MDBX_BUSY` нет, и флаг там недостижим (настоящий дубликат в пределах процесса остаётся в ноге двух состязающихся потоков, под её guard'ом). Доказательство: юнит first-open-choice-race-gh0891 (tests/ut/issues/first-open-choice-race-gh0891.c++) тремя ногами — «два состязающихся первых открытия» (на неисправленном assert-then-write — детерминированный `MDBX_PANIC` гоночного ребёнка через testing-API `mdbx_tst_lck_choice_delay()`; красное получено на дереве «база + добавленная консультация хука», как описано в Verification тела PR [#921](https://github.com/Mithril-mine/libmdbx-devel/pull/921)) и «fork внутри окна выбора» (первое открытие ребёнка обязано удаться в бюджете, заметно меньшем вооружённой задержки выбирающего; на базе нога зелёная — ребёнок наследует нули и выбирает сам, нога держит отсутствие транзиентного состояния у однократного выбора и красна только на отменённой ранней форме этого исправления, где выбор шёл через транзиентное состояние «выбирается») и «проба живости переживает понижение вида» (см. выше) ([#891](https://github.com/Mithril-mine/libmdbx-devel/issues/891)) |
| lck-dxb-classic-restore | Восстановление классических замков файла данных (dxb) КАЖДОГО соседа того же процесса и отказ удаления по dxb-идентичности — dxb-половина семейства restore, сторона lck-файла — INV-S9-7; при классических per-process `fcntl`-замках закрытие любого дескриптора файла снимает ВСЕ замки процесса на нём, поэтому close `lazy_fd` в `lck_destroy()` возвращает форму каждого соседа на этом файле, а не первого найденного: соседи перечисляются итератором `rthc_sibling_find_by_dxb()` (`@anchor:rthc-sibling-find-by-dxb`, поиск под `rthc_lock()`, видит и соседей с неопубликованным lck-дескриптором, и без него вовсе), форма — то, что сосед фактически держит: цельно-файловый замок у без-lck соседа (`lck == lckless_stub()`, тот же маркер, что утверждает `src/txn-ro.c`) и у эксклюзивного, байт процесса у кооперативного — писателя и читателя одинаково, ибо downgrade любого не-эксклюзивного открытия (`src/env.c`) снимает extent вокруг байта и оставляет сам байт, того же типа, что цельно-файловый замок захвата (F_RDLCK у читателя, `lck_downgrade()`, src/lck-posix.c); проходы восстановления упорядочены — сначала читающие (цельно-файловые R и байт кооперативного читателя), затем пишущие (W), и порядок несущий: новый замок заменяет замки процесса на покрываемой области, поэтому любой R, взятый поверх писавшего байта, превратил бы байт в общий тип — читающие формы возвращаются до пишущих; внутри читающего прохода обе формы одного общего типа и их взаимный порядок не несущий; цельно-файловый W — тот же тип, что и байт, и безопасен в любом месте пишущего прохода; взятие формы неблокирующее (`op_setlk()`): восстановление исполняется под удерживаемым `rthc_lock()` этого drown, и блокирующее ожидание здесь заклинило бы каждое открытие и закрытие процесса — соперник, взявший конфликтующую форму в окне между close и восстановлением, держал бы процесс заложником; конкурентность (класс EACCES/EAGAIN, как его отвечает `lck_op()`) — неуспешное восстановление этого соседа: логируется, сосед помечается `ENV_FATAL_ERROR` (его замки вернуть не удалось, и он помечен, а не оставлен молча разлокенным), обход продолжается остальными соседями; исход — первая ошибка шагов: собственная ошибка close или отказ восстановления, что наступила раньше, — отказ восстановления становится исходом лишь при чистом результате; поиск соседей в `rthc_drown()` — у умирающего без опубликованного lck-дескриптора (`@anchor:rthc-drown-lckless-dxb-neighbor`: очистка неудачного открытия, отказавшего в `lck_setup()` после открытия dxb-дескриптора, и закрытие without-lck окружения; до fork выключен воротом `current_pid == env->pid` — в ребёнке соседей нет — и воротом вида `lck_classic_chosen()` (чтение слова без выбора: под per-descriptor замками, на Windows и до выбора поиска нет — ронять нечего, а непустой сосед дал бы лишь пропуск ipc-drown и пропуск усечения lck-файла Windows, ключом которых остаётся lck-поиск)) и fallback-ом у умирающего с опубликованным дескриптором при пустом lck-поиске (`@anchor:rthc-drown-lckless-neighbor-fallback`; под legacy multi-open держатель с lck сосуществует с без-lck соседом, чьё lck-открытие отказало по EACCES/EROFS) — даёт одиночного соседа для пропуска ветви drown-ipc и для lck-restore (`lck_sibling_restore()` — только соседу с опубликованным дескриптором: у без-lck соседа lck-замки данным close не ронялись), полный же обход соседей исполняет сам `lck_destroy()` под удерживаемым `rthc_lock()` этого drown; на Windows нога `lck_classic_chosen()` отвечает false — оба ворота поиска dxb в общем `rthc_drown()` там закрыты и поиска dxb нет (соседа Windows-варианту `lck_destroy()`, который при непустом соседе лишь пропускает усечение lck-файла, доставляет только lck-поиск); то же восстановление встречает preopen-инспекция: `mdbx_preopen_snapinfo_exW()` (`src/api-env.c`) открывает dxb-дескриптор стекового окружения, нигде не зарегистрированного, и её bailout закрывает этот дескриптор через `env_close()` → `rthc_remove()` → `rthc_drown()` → `lck_destroy()` — идентичность dxb формируется сразу после открытия БЕЗУСЛОВНО (`@anchor:preopen-dxb-fileid-neighbor-restore`, тем же `osal_fileid_by_fd()`, каким её формирует `env_open()`) — чтение «не классика» (`lck_classic_chosen()`, чтение слова без выбора) и закрывающий bailout не атомарны: между ними другой поток процесса может выбрать классический вид (первый захват под legacy-флагом, рантайм-даунгрейд OFD→classic) и взять замки dxb, и тогда ворот поиска в `rthc_drown()` ответит «классика» при несформированной идентичности — поиска нет, и замки держателей снимаются без восстановления и без пометки; цена — один вызов класса `fstat` на холодном пути preopen; отказ запроса — обычный отказ инспекции, а её bailout закрывает дескриптор с несформированной идентичностью: поиск держится на пустоте и замки держателей роняются без восстановления (остаток, см. ниже); удаление `mdbx_env_delete()` режимом выше `MDBX_ENV_JUST_DELETE` под классическими замками отказывает и по dxb-идентичности одним воротом после окна дозапроса у дескриптора; вид замков читается свежим вызовом `lck_classic_locks()` в каждой точке решения, без кэша на вызов: устаревшее «не classic» у первого ворот (stat-поиск lck-ключа) лишь пропускает этот поиск при несформированной lck-идентичности — и перехватывается перечитыванием слова в fd-блоке окна дозапроса после открытия lck-дескриптора (блок исполняется ровно при несформированной идентичности) и у самого dxb-ворота; одно закэшированное значение пропустило бы все ворота разом (`@anchor:env-delete-dxb-classic-sibling-refusal`, помощник `env_delete_dxb_sibling_refusal()`): без-lck сосед не виден lck-ключу в принципе, а whole-file замок dxb под классикой не защита — per-process замки внутри процесса не конфликтуют; сосед, зарегистрировавшийся в окне «stat увидел отсутствие, файл открылся», достаётся вороту, потому что сосед регистрируется до открытия lck-файла (`lck_setup()`), равно как сосед при действительно убранном lck-файле (проглоченное отсутствие); отказ запроса dxb-идентичности отклоняет удаление с ошибкой запроса, «файла нет» — идентичность сбрасывается и поиск пропускается; отказ закрывает lck-дескриптор удаления восстанавливающим close (`@anchor:env-delete-lck-close-restore`), а dxb-дескриптор удаления при отказанном удалении не открывается вовсе; остаточные окна гонки — ответ поиска снапшот, а не барьер: сосед, зарегистрировавшийся после поиска в `rthc_drown()` (за ним close неизбежен) или после ворота отказа удаления, остаётся невидимым, класс таких окон close-путей закрывается самим восстановлением всех соседей на пути close — с двумя названными остатками: собственный dxb-close удаления — простой `osal_closefile()` после ворота отказа: сосед, зарегистрировавшийся после ворота `@anchor:env-delete-dxb-classic-sibling-refusal`, остаётся невидимым, удаление снимает файлы под ним, и собственный close dxb-дескриптора удаления роняет его классические замки без восстановления; отказ запроса dxb-идентичности (`env_open()`, src/env.c, и preopen выше) — очистка закрывает дескриптор с несформированной идентичностью, поиск держится на пустоте и классические замки держателей роняются без восстановления; доказательство — юнит sibling-dxb-locks-gh0869 (tests/ut/issues/sibling-dxb-locks-gh0869.c++, девять ног; оракул проб различает цельно-файловую форму и байт, нога конкурентности в окне — близ возвращает отказ, конкурент помечен, формы остальных соседей возвращены) ([#869](https://github.com/Mithril-mine/libmdbx-devel/issues/869)) |
| PAIR-N10 | cached_oldest distrust-дисциплина + терминация kick-цикла |
| PAIR-N11 | tail-refund не может обрезать живой снапшот (writer-local, без cached-oldest) |

<!-- @anchor: reader-slot-double-read-validation-fence -->
### Лемма `reader-slot-double-read-validation-fence`: acquire-якорь на txnid в валидациях слота читателя

Единое правило семьи валидаций слота читателя: якорь — начальное чтение txnid
по acquire. Писатель публикует слот как used/retired (release-записи самих
полей, `mo_AcquireRelease`) → txnid (release), поэтому acquire-чтение
release-публикации проецирует её на
последующие перевычитывания (happens-before) — разорванная пара «устаревшие
данные (used/retired) + свежий txnid» обнаруживается перевычитыванием. Явный
fence в горячем цикле не применяется — нужный край даёт acquire-загрузка;
классы явных fence, их цена и правило допустимости — лемма
`@anchor:explicit-fence-last-resort`. Места (все без ограды):
`mvcc_snapshot_oldest_rw()` (src/mvcc-readers.c) — retired relaxed, txnid
acquire-якорь, композиция как у largest/this; `mdbx_reader_list()`
(src/api-extra.c) — txnid acquire-якорь (`safe64_read()`): для направления
[#382](https://github.com/Mithril-mine/libmdbx/issues/382)/[#1047](https://github.com/Mithril-mine/libmdbx-devel/pull/1047)
(устаревшие данные + свежий txnid) якорь присутствовал изначально; для пары
«старый валидный txnid + свежие данные» перевалидация перечитывает данные
(acquire), затем txnid (acquire), несовпадение любого с выборочным значением
перечитывает слот — композиция как у `mvcc_snapshot_oldest_rw()`
([#1072](https://github.com/Mithril-mine/libmdbx-devel/issues/1072)); скан
следующего читателя в
`mdbx_txn_info()` (src/api-txn.c) — все начальные чтения acquire;
`mvcc_snapshot_largest()` и `mvcc_largest_this()` (src/mvcc-readers.c) —
pages relaxed, txnid acquire; `mvcc_kick_laggards()` (src/mvcc-readers.c) —
выборка stuck-слота для колбэка HSR: retired relaxed при выборке, а
post-проверка перед колбэком перечитывает retired (acquire), затем txnid
(acquire) — несовпадение любого с выборочным значением перевыбирает слот,
композиция как у `mvcc_snapshot_oldest_rw()`. Доказательство закрываемого
направления —
herd7-литмус из [#382](https://github.com/Mithril-mine/libmdbx/issues/382):
он воспроизводил дыру прежней композиции (начальные relaxed-чтения данных и
acquire-перевычитывания без края: AArch64: Sometimes → Never с `dmb ishld`;
RISC-V RVWMO: Sometimes → Never с `fence r,rw`); якорная композиция здесь —
та же, что у существующих в дереве задолго до этого PR
`mvcc_snapshot_largest()`/`mvcc_largest_this()` (src/mvcc-readers.c).

Отдельно `ro_seize()` (src/txn-ro.c): выборка данных meta-страницы для
публикации слота — acquire-загрузки аксессоров meta.h
(`meta_first_unallocated()`/`meta_pages_retired()`, форма `fetch_txnid()`),
каждая якорит identity-перевычитывание `meta_txnid()` головы перед
публикацией пары (bdee260b4) — acquire-ограда снята, место в семье;
producer-край маркер→данные несут release-записи самих полей used/retired
(см. «Границу правила» ниже); миграция volatile→atomics и снятие ограды —
[#1050](https://github.com/Mithril-mine/libmdbx-devel/issues/1050).

Второй санкционированный экземпляр — consumer-fence fastpath-ноги
`dbi_open()` (src/dbi.c, `@anchor:dbi-open-fastpath-consumer-fence`):
без ограды acquire-загрузки последовательностей и граница косвенного вызова
не привязывают consequential-чтения перевалидации слота к завершению
непрозрачного компаратора `snap_cmp()` с его реэнтрентными мутациями
реестра — обоснование при ограде.

Граница правила: направление «свежие данные + устаревший txnid»
одной consumer-стороной не закрывается; до producer-края оно оставалось
возможным при якоре во всех местах: писатель публикует слот как
`safe64_reset()` (release-запись маркера ≥ SAFE64_INVALID_THRESHOLD —
UINT64_MAX на 64-битной atomic-ветви, src/atomics-ops.h) →
used/retired (`mo_Relaxed`) → txnid (release), а C11-release не упорядочивает
последующие relaxed-записи после себя. Producer-край маркер→данные в каждом
месте публикации слота закрыт release-записями самих полей данных —
used/retired публикуются с `mo_AcquireRelease` (release-нога лестницы:
mo_c11_store отображает mo_AcquireRelease в memory_order_release, та же
форма, что у erase/publish meta-коммита в src/meta.h)
([#1048](https://github.com/Mithril-mine/libmdbx-devel/issues/1048)): в
`ro_seize()` (src/txn-ro.c), в `txn_ro_clone()` (src/txn-ro.c) — публикация
used/retired клона и её откат (`safe64_reset_compare()` +
release-обнуление used/retired). Аргумент (C11 5.1.2.4p11 + 5.1.2.4p22,
per-site один и тот же): acquire-чтение r3, прочитавшее свежие данные,
синхронизируется с release-записью данных, поэтому предшествующие ей по
program order записи маркера видны до r3 и до следующего за ним
acquire-перечитывания txnid r4 — старое значение r4 исключено, и равенства
валидации требуют тогда старых данных в обоих перечитываниях; маркер здесь
sequenced-before release-записи данных на том же потоке (в `txn_ro_clone()`
— от более раннего bind/reset того же потока). Вытеснение припаркованного
читателя (`mvcc_kick_laggards()`, src/mvcc-readers.c) изменений не требует —
после `safe64_reset_compare()` новые данные в слот не записываются.
Release-записи закрывают лишь producer-край: пара «старый валидный txnid +
свежие данные» исчезает у
потребителя, лишь если его последнее перечитывание данных acquire-упорядочено
перед последним перечитыванием txnid — форма `mvcc_snapshot_oldest_rw()`
(src/mvcc-readers.c); одиночное relaxed-чтение retired при выборке
stuck-слота в `mvcc_kick_laggards()` (src/mvcc-readers.c) закрыто той же
формой — post-проверка перед колбэком HSR перечитывает retired (acquire),
затем txnid (acquire), несовпадение любого с выборочным значением
перевыбирает слот ([#1049](https://github.com/Mithril-mine/libmdbx-devel/issues/1049),
пин формы — юнит kick-laggards-retired-revalidate-gh1049
(tests/ut/issues/kick-laggards-retired-revalidate-gh1049.c++), красная нога
вероятностная: окно требует слабой памяти и на TSO не воспроизводится);
`mdbx_reader_list()` (src/api-extra.c) закрыт той же формой — перевалидация
перед колбэком перечитывает данные (acquire), затем txnid (acquire),
несовпадение любого с выборочным значением перечитывает слот
([#1072](https://github.com/Mithril-mine/libmdbx-devel/issues/1072), пин
ledger-сверки строк — юнит reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++), красная нога
вероятностная: окно требует слабой памяти и на TSO не воспроизводится). Сторона
освобождения слота закрыта тем же правилом «маркер первым» — решение владельца
([#1063](https://github.com/Mithril-mine/libmdbx-devel/issues/1063)): и в `ro_slot_clean()`
(src/txn-ro.c), и в bailout `mdbx_txn_clone()` (src/api-txn.c) маркер (`safe64_reset()`,
UINT64_MAX) записывается первым, затем нули данных release-записями (`mo_AcquireRelease`) —
пара «валидный txnid + обнулённые данные» ненаблюдаема: нули не могут стать видимыми раньше
маркера, а acquire-чтение нулей синхронизируется с release-записью (C11 5.1.2.4p11), поэтому
маркер happens-before последующих перевычитываний txnid (5.1.2.4p22) — прежнее валидное
значение перевычитывание вернуть не может, и в acquire-форме
(`mvcc_snapshot_oldest_rw()`, src/mvcc-readers.c) равенства валидации пару
исключают, как и в acquire-форме `mdbx_reader_list()` (src/api-extra.c,
[#1072](https://github.com/Mithril-mine/libmdbx-devel/issues/1072)); на TSO
пару исключает и порядок store-видимости (следует program order писателя). Раньше обнуление
(`mo_Relaxed`) предшествовало маркеру, и
пара была наблюдаема в архитектурном окне на всех платформах — единицы попаданий за 15-с
прогон юнита; тот же класс учёт-искажения. В `ro_slot_clean()` зануляется только
`snapshot_pages_used`, retired остаётся в слоте до следующей публикации слота
(release-запись retired в `ro_seize()`/`txn_ro_clone()` предшествует записи txnid). Юнит
reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++): после
[#1106](https://github.com/Mithril-mine/libmdbx-devel/issues/1106) строки с
`bytes_used == 0` не выдаются потребителю вовсе — `mdbx_reader_list()` пропускает их с
диагностическим счётчиком (лемма
`@anchor:zero-used-never-held-with-valid-txnid` ниже), и юнит проверяет ненарастание
счётчика за прогон; прежняя жёсткая нога (kTsoTarget-классификация, затем бюджет)
отозвана вместе с открытием перекрёстно-мгновенной композиции. До исправления
по трассе потребителей (кредитованный txnid всегда текущий-или-старый ⇒
оценка oldest только занижается ⇒ GC-detent консервативен; retired идёт в
учёт/profiling; `mvcc_kick_laggards()` завершается по `!stucked`) пути к
порче не найдено — класс искажения: учёт/liveness; формальная доказанность не
утверждается; доказательство закрываемого направления — herd7-литмус
(методология [#382](https://github.com/Mithril-mine/libmdbx/issues/382)),
двойное чтение в точности в форме композиции `mvcc_snapshot_oldest_rw()`
(src/mvcc-readers.c — relaxed-чтение данных, acquire-чтение txnid-якоря,
acquire-перечитывание данных, acquire-перечитывание txnid): x = txnid
(1 — старая публикация, 0 — маркер, 2 — новая публикация), y = данные
(0 — старые, 1 — свежие); P0: `store_rel(x, 0); store_release(y, 1);
store_rel(x, 2)`; P1: `r2 = load_relaxed(y);
r1 = load_acquire(x); r3 = load_acquire(y); r4 = load_acquire(x)`;
`exists (1:r1=1 /\ 1:r4=1 /\ 1:r2=1 /\ 1:r3=1)` — Sometimes на слабых
моделях (C11/AArch64/RISC-V RVWMO) с relaxed-записью y, Never с
release-записью y: r3 acquire, прочитавшее y = 1, синхронизируется с
release-записью y (C11 5.1.2.4p11) ⇒ маркер W(x, 0) виден до r3 и до r4
(5.1.2.4p22 исключает старое значение r4) ⇒ равенства валидации требуют
тогда старых данных в обоих перечитываниях; на TSO — Never даже с
relaxed-записью (порядок load-load сохраняет r2 перед r1). Одиночная форма
(якорь и одно чтение данных без перечитываний) направление не доказывает:
acquire-якорь упорядочивает лишь последующие чтения (зеркально
release-записи), и исход «старый txnid + свежие данные» остаётся Sometimes
даже с оградой — на TSO тоже (store buffer). Вердикты — по модельному
анализу, herd7 локально не запускался; стресс-юнит
reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++).

<!-- @anchor: cache-entry-seqlock-publication -->
### Лемма `cache-entry-seqlock-publication`: MT-публикация get-cached — release-записи самих полей и acquire-перечитывания вместо volatile-подглядываний

Правило seqlock-кэша (src/api-get-cached.c): и поля данных `trunk_txnid`/`offset`/`length`,
и маркер `last_confirmed_txnid` записи кэша (MDBX_cache_entry_t, mdbx.h) — атомарные
слова, и обе стороны протокола упорядочены доступами самих слов. Писатель
(`mdbx_cache_get()` на пути `> MDBX_CACHE_HIT`): `safe64_reset_compare()` маркера
(poison UINT64_MAX) → release-записи полей (`mo_AcquireRelease`: обнуление
`trunk_txnid`, затем `offset`/`length`, затем валидный `trunk_txnid`) →
`safe64_write()` маркера (release-store на C11-ноге, `osal_fence_producer()` +
release-запись старшей половины на fallback-ногах, src/atomics-ops.h). Читатель:
начальный снапшот — `safe64_read()` маркера (acquire) и relaxed-чтения полей, затем
в цикле валидации acquire-перечитывания полей (`mo_AcquireRelease`) и финальный
`safe64_read()` маркера; guard принимает только согласованую тройку «маркер ==
маркер == третий маркер» при равенстве полей снапшота и перечитываний. Поля —
атомарно-способные union-типы публичной структуры (MDBX_atomic_uint64_t /
MDBX_atomic_size_t / MDBX_atomic_uint32_t), той же ширины, выравнивания и
раскладки, что прежние plain-поля (пины — static_assert в
tests/ut/api/get-cached/trivia.c++); C++-обёртка mdbx::cache_entry копирует
записи через объектное представление. Дефект прежней формы: перечитывания полей
читателем стояли volatile-plain ДО acquire-якоря `safe64_read()` и им не
упорядочивались, а начальный снапшот был volatile-копией всей структуры — на
32-битных платформах нецелословной в том числе по маркеру; ложный PASS пары
«устаревший валидный маркер + свежие поля» давал MDBX_CACHE_HIT на страницу
будущей MVCC-версии — нарушение snapshot-корректности. Класс тот же, что у
consumer-края слота читателя
([#1072](https://github.com/Mithril-mine/libmdbx-devel/issues/1072), лемма
`@anchor:reader-slot-double-read-validation-fence`), сайт другой
([#1088](https://github.com/Mithril-mine/libmdbx-devel/issues/1088)).

Доказательство закрываемого направления — литмус в форме
[#382](https://github.com/Mithril-mine/libmdbx/issues/382), композиция в точности
цикла валидации `mdbx_cache_get()`: x = маркер (0 — валидный старый, 1 — poison,
2 — новая публикация), y = поля (0 — старые, 1 — свежие); P0: `W(x, 1);
store_release(y, 1); W(x, 2)`; P1: `r1 = load_acquire(x); r2 = load_relaxed(y);
r3 = load_acquire(x); r4 = load_acquire(y); r5 = load_acquire(x)`, guard принимает
при `r1 = r3 = r5` и равенстве значений y в снапшоте и перечитывании.
Опасный исход — «принято при свежих полях (y = 1 в r2 и r4) и устаревшем валидном
маркере (r1 = r3 = r5 = 0)» — с прежней формой (plain-перечитывания y без
атомарности) — Sometimes; с release-записью y и acquire-чтением y — Never:
acquire-чтение r4, увидевшее свежие поля, синхронизируется с release-записью
(C11 5.1.2.4p11), поэтому предшествующая ей по program order запись маркера
W(x, 1) видна до r4 и до следующего за ней acquire-перечитывания r5 — старое
значение r5 = 0 исключено (5.1.2.4p22), и равенства валидации требуют тогда
старых полей в обоих снапшотах. На TSO пару «свежие поля + старый валидный
маркер» исключает и порядок store-видимости (следует program order писателя),
поэтому красной ноги на TSO-целях нет и при прежней форме. Вердикты — по
модельному анализу, herd7 локально не запускался.

Граница правила. (а) Начальные чтения полей relaxed: направление «свежие поля в
начальном снапшоте» закрывается не самими relaxed-чтениями, а guard-равенствами —
relaxed-чтение допустимо ровно потому, что его результат проверяется
acquire-перечитыванием и финальным acquire-якорем, та же форма
`mvcc_snapshot_oldest_rw()` (src/mvcc-readers.c), что и в семье слота читателя.
(б) Producer-ограда между полями и маркером не нужна и не возвращается (снята
[#1090](https://github.com/Mithril-mine/libmdbx-devel/issues/1090)): порядок
«поля → маркер» несёт sequenced-before одного потока плюс release-ноги лестницы
(mo_c11_store отображает mo_AcquireRelease в memory_order_release), маркер
завершает публикацию release-store'ом на C11-ноге; release-записи полей не
требуют ограды и перед собой — pair-им с acquire-перечитываниями потребителя.
(в) Маркер остаётся plain `uint64_t` в публичной структуре: все его MT-доступы
уже идут через safe64-семью с punning-кастами, целословность и порядок даёт сама
семья; правило не требует атомарного типа для поля, чьи доступы уже
упорядочены. (г) Эксклюзивные ноги вне правила: `cache_get()` работает с
приватной копией снапшота либо с записью пользователя под документированным
single-threaded контрактом `mdbx_cache_get_SingleThreaded()` — поля там
доступны plain-видом `weak` (комментарий при cache_get()); `mdbx_cache_init()`
(mdbx.h) — единственный легальный инициализатор до первого MT-доступа;
shared-memory-использование несколькими процессами библиотекой не
предоставляется (note при MDBX_cache_entry_t в mdbx.h). (д) Пин формы —
стресс-юнит get-cached/multithread
(tests/ut/api/get-cached/multithread.c++); вероятностная красная нога
«свежие поля + устаревший маркер» отдельным юнитом не выделена — окно требует
слабой памяти, на TSO-целях не воспроизводится (как у семьи слота читателя до
юнита gh1048).
<!-- @anchor: zero-used-never-held-with-valid-txnid -->
### Лемма `zero-used-never-held-with-valid-txnid`: слот читателя никогда не удерживает валидный txnid с нулевым used

Состояние «слот читателя с валидным txnid (`txnid < SAFE64_INVALID_THRESHOLD`) и
`snapshot_pages_used == 0`» — used = 0 при удерживаемом MVCC-снимке — не существует ни на
одном пути записи; пара «валидный txnid + обнулённый used», наблюдаемая потребителем, есть
перекрёстно-мгновенная композиция чтений разных мгновений, а не состояние слота. Пути
записи пары (txnid, used) слота читателя:

- `ro_seize()` (src/txn-ro.c), публикация begin: used (`mo_AcquireRelease`) →
  txnid (`safe64_write()`, release), маркер (`safe64_reset()`) предшествует обоим.
  Значение used — `meta_first_unallocated()` головы; мета-страницы всегда заняты, поэтому
  used > 0 в любой публикации валидного txnid. acquire-чтение валидного txnid видит
  свежий used (C11 5.1.2.4p11/5.1.2.4p22, лемма
  `@anchor:reader-slot-double-read-validation-fence`).
- `ro_slot_clean()` (src/txn-ro.c), unpublish: маркер (`safe64_reset()`) первым, затем
  used := 0 (`mo_AcquireRelease`) — валидный txnid исключён до нулей (решение владельца
  [#1063](https://github.com/Mithril-mine/libmdbx-devel/issues/1063), форма той же
  леммы `@anchor:reader-slot-double-read-validation-fence`).
- `txn_ro_clone()` (src/txn-ro.c), публикация клона: источник перевалидируется по форме
  леммы `@anchor:reader-slot-double-read-validation-fence` — acquire-чтения used/retired
  источника, затем acquire-чтение txnid источника последним — ДО любой записи в слот
  клона; при несовпадении txnid или used == 0 клон отказывается (`MDBX_OUSTED`,
  существующий bailout вызывающего). Без этого выборка used/retired источника слабой
  формой публиковала (T, used = 0) источника, завершающегося параллельно клонированию —
  doomed-публикацию, наблюдаемую листингом до отката. Откат публикации (как и bailout
  `mdbx_txn_clone()`, src/api-txn.c) — «маркер первым»
  (`safe64_reset_compare()`/`safe64_reset()`), затем release-обнуление used/retired.
- `mvcc_cleanup_dead()` (src/mvcc-readers.c), зачистка мёртвого читателя: обнуляет только
  pid (used/txnid остаются несинхронизированными), но слот с pid = 0 исключён из
  листинга до чтения пары.
- `txn_ro_start()` (src/txn-ro.c), prepare-нога: used := 0 при маркере в txnid
  (`slot->txnid >= SAFE64_INVALID_THRESHOLD`, см. также снятый ложный ассерт нулевого
  used сразу после bind) — валидного txnid нет.
- Остальные пути записи txnid слота — только маркер (после него used не записывается до
  следующей публикации пары), и к лемме они не относятся: выборка stuck-слота в
  `mvcc_snapshot_oldest_rw()` (src/mvcc-readers.c), вытеснение и parked-ouster (CAS
  tid→OUSTED + `safe64_reset_compare()`) в `mvcc_kick_laggards()` (src/mvcc-readers.c),
  цикл восстановления parked-читателя (`safe64_reset(&slot->txnid, false)` + rebind-loop)
  в `ro_slot_clean()` (src/txn-ro.c), `ro_slot_release()` и `mvcc_bind_slot()`
  (src/txn-ro.c, src/mvcc-readers.c) — валидного txnid не возникает, инвариант не
  затрагивают; полное перечисление писателей слова txnid — лемма
  `@anchor:reader-slot-txnid-writer-set`.

Следствие для потребителей: acquire-чтение валидного txnid читает used > 0; строка
`mdbx_reader_list()` (src/api-extra.c) с `bytes_used == 0` — перекрёстно-мгновенная
композиция растянутого revalidation-span читателя, а не состояние слота. Листинг таких
строк не содержит — `mdbx_reader_list()` пропускает их и считает диагностику
(счётчик `seen` записи `reader_list_zeroed_row` probe-bus реестра, зонд
`mdbx_tst_reader_list_zeroed_rows()` tests/api.{h,c}); юнит
reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++) проверяет, что счётчик за прогон
не выходит за калиброванный бюджет грубых усилений (4× бюджета прогона) — без
классификации платформ, ибо скорость легитимного композита следует модели памяти и ширине
чтения, а не классу платформы: на TSO x86-64 не наблюдалась (аудит ~400K наблюдений), на
слабо упорядоченном arm64 выразима и при тесном span (~1.2% — 3 из 258 пар в клетке CI,
run 51455121057, job 159006911041, 2026-12-22), на 32-бит split-ladder ~1.5–2% (джиттер
лестницы растягивает revalidation-span); естественную скорость ловят вердикты ledger'а,
own-row-учёт и round-trip. Клоны в листинге не участвуют и в судьбу счётчика не вносят:
doomed-публикация закрыта refusal'ом выше, а легитимная публикация клона несёт used > 0.

<!-- @anchor: reader-slot-txnid-writer-set -->
### Лемма `reader-slot-txnid-writer-set`: множество писателей слова txnid слота читателя и непроизводимость сырого нуля

Утверждение. Каждый писатель слова `txnid` слота читателя (`reader_slot_t::txnid`,
src/layout-lck.h) идёт через семью safe64 (src/atomics-ops.h), и ни один из них не
оставляет слову сырой ноль: значение слова — либо маркер (≥ SAFE64_INVALID_THRESHOLD
= 0xffffFFFF00000000, src/atomics-types.h; ровно UINT64_MAX на 64-битных atomic-ногах,
high-половина UINT32_MAX на 32-битных), либо реальный txnid ≥ MIN_TXNID = 1
(src/layout-dxb.h); композиция (high = 0, low = 0), которую whole-word чтение
(`atomic_load64()`/`safe64_read()`, на 32-битных ногах — лестница, требующая двух
подряд согласованных половин) приняла бы за «валидный txnid нуль», не порождается.
Единственный писатель сырого нуля стоит вне семьи и вне путей публикации слота —
memset всего lock-региона при эксклюзивном захвате
(`@anchor:lck-setup-locked-memset-wipe`, src/lck.c), — и именно его след под живым
сканом распознаёт сторож второго инициализации региона
(лемма `@anchor:lck-region-wipe-guard`).

Места — 13: заявка слота в `mvcc_bind_slot()` (src/mvcc-readers.c) идёт под
мьютексом таблицы читателей (`lck_rdt_lock`), остальные — без общей блокировки,
от имени владельца слота (begin/end/парковка/восстановление), писателя
(вытеснение hsr) или клонирующего потока. `safe64_reset()` (маркер) — 7:
`ro_slot_release()` (src/txn-ro.c, single_writer = false — конкурентный hsr-kick
возможен); петля восстановления припаркованного читателя и marker-first unpublish
в `ro_slot_clean()` (src/txn-ro.c); маркер перед публикацией в `ro_seize()`
(src/txn-ro.c); заявка слота в `mvcc_bind_slot()` (src/mvcc-readers.c); нога
«процесс читателя убит — слот очищен» в `mvcc_kick_laggards()`
(src/mvcc-readers.c); bailout marker-first unpublish `mdbx_txn_clone()`
(src/api-txn.c). `safe64_write()` (публикация реального txnid) — 2: публикация
`head.txnid` в `ro_seize()` и публикация `clone->txnid` в слот клона в
`txn_ro_clone()` (src/txn-ro.c). `safe64_reset_compare()` (CAS в маркер) — 4: kick
застрявшего читателя в `mvcc_snapshot_oldest_rw()`, вытеснение припаркованного
(«ouster») и нога «hsr сообщил асинхронный abort» в `mvcc_kick_laggards()`
(src/mvcc-readers.c), откат публикации клона в `txn_ro_clone()` (src/txn-ro.c).

Механика непроизводимости. `safe64_reset()` каждый своей ногой завершает
записью high-половины UINT32_MAX: целым словом UINT64_MAX на 64-битных
atomic-ногах, одной половиной на 32-битных; нога без CAS (путь
single_writer = false) оборачивает два приращения low вокруг записи high
(защита от ABA для
`safe64_reset_compare()`, STATIC_ASSERT(xMDBX_TXNID_STEP > 1)), так что во всех
мгновенных состояниях всех ног значение ≥ порога. `safe64_reset_compare()` пишет
только маркер: CAS целого слова в UINT64_MAX, а нога без CAS — high := UINT32_MAX
под гейтом low, с откатом high к выборке при конкурентном сдвиге low; иных
исходов, кроме «слово не изменилось» и «маркер», нет. `safe64_write()` публикует
реальный txnid из предусловия «слово несёт маркер» (assert ≥ порога): на
64-битной ноге — целый store; на 32-битных — low перед high, переходное состояние
(UINT32_MAX, low) остаётся ≥ порога, а финальная композиция равна записанному
значению — нулём она была бы лишь при txnid = 0, исключённом местами вызова
(`head.txnid` и `clone->txnid`, оба ≥ MIN_TXNID).

Следствие. Чтение сырого нуля слова txnid при опубликованном pid — запись из-за
пределов движковых путей (след memset'а wipe), а не состояние, которое движок
может опубликовать сам: это посылка постоянной, release-активной проверки сторожа
«pid опубликован, txnid == 0 сырым нулём → PANIC» в `mdbx_reader_list()` (лемма
`@anchor:lck-region-wipe-guard`; расследование
[#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117), партия
[#1118](https://github.com/Mithril-mine/libmdbx-devel/issues/1118); форма
подтверждена первым же CI-броском прибора) и соседнего eASSERT `txnid > 0`.
Перечисление — инвентаризация всех писателей слова на master 3e9971144
(2026-12-25, после партий
[#1090](https://github.com/Mithril-mine/libmdbx-devel/issues/1090)–
[#1118](https://github.com/Mithril-mine/libmdbx-devel/issues/1118)): писателей
вне семьи safe64 нет; добавление нового писателя мимо семьи — нарушение леммы.

<!-- @anchor: lck-fileid-publication-ordering -->
### Лемма `lck-fileid-publication-ordering`: публикация fileid lck-файла — producer-ограда перед plain-стором дескриптора, consumer-ограда после guard-чтения

Три сайта одной пары оград: producer — `lck_setup()` (src/lck.c): fileid, сформированный
`osal_fileid_by_fd()` из только что открытого дескриптора, отделён `osal_fence_producer()` от
plain-стора `env->lck_mmap.fd = lck_fd` (блок повторной проверки
`@anchor:lck-fileid-reverify-posix-only`, ограда сразу за WARNING-веткой); consumer —
`rthc_sibling_find()` (`@anchor:rthc-sibling-find-lck-publication-fence`) и
`rthc_neighbor_check()` (`@anchor:rthc-neighbor-check-lck-publication-fence`) (src/rthc.c):
`osal_fence_consumer()` стоит после guard-чтения `scan->lck_mmap.fd` (пропуск неопубликованных)
и упорядочивает его против fileid-чтений. Порядок «fileid → producer-fence → fd» у писателя
против «guard → consumer-fence → fileid» у читателя: увидевшему опубликованный дескриптор виден
и соответствующий fileid; ограда до guard-чтения (форма до исправления
[#1084](https://github.com/Mithril-mine/libmdbx-devel/issues/1084)) ничего не упорядочивает.
Пара оград необходима, потому что публикация идёт вне `rthc_lock()`: окружение регистрируется
раньше открытия lck-файла и уже зарегистрированным пишет пару (fileid, fd) без захваченного
мьютекса — видимость dxb-fileid и факта регистрации несёт сам мьютекс
(`@anchor:rthc-sibling-find-by-dxb`), а эта пара — только ограды. Наблюдаемость разорванного
чтения расщеплена по платформам и по жизни окружения: на POSIX окно открыто лишь там, где
pending-идентичность pathname-stat не установлена (только что созданный lck-файл: отказ stat
в `env_open()` игнорируется) или расходится с идентичностью открытого файла (замена lck-файла,
WARNING-ветка), иначе pre-publication fileid совпадает с публикуемым; на Windows раннего stat
нет вовсе (src/env.c, нога `#if !IS_WINDOWS`) и окно открыто на каждом конкурентном открытии
(цели Windows ARM64 слабо-упорядочены), а pre-publication fileid там — то, что осталось от
прежней жизни окружения: нули у свежего, прежняя целостная идентичность у переиспользованного
(`env_close()` поле не стирает; повторное открытие того же хендла допустимо — `mdbx_env_open()`
отказывает лишь активному окружению, а resurrect-нога переоткрывает хендл через
`env_close()`+`env_open()`) — переиспользование лишь усиливает необходимость ограды: разорванное
чтение возвращает осмысленно-неверную идентичность, которая проходит проверку
`osal_fileid_is_set()`. Цена разрыва — неверный вердикт о сиблинге: ложный отказ `MDBX_BUSY`
либо пропущенное восстановление классических замков сиблинга, класс взаимного исключения;
eASSERT `osal_fileid_is_set()` в checking-сборках: на POSIX стреляет лишь в окне unset-pending
(только что созданный lck-файл — отказ раннего stat игнорируется), в окне замены stale-чтение
возвращает прежнюю целостную идентичность и не стреляет; на Windows стреляет на нулевом чтении
свежего окружения, а у переиспользованного молчит при том же неверном вердикте. Ограды стоят
безусловно на обеих платформах; альтернативная форма — release-стор маркера дескриптора с
acquire-чтениями, снимающая обе ограды, требует смены типа поля и остаётся отдельным решением
владельца. Вердикты — по модельному анализу: на TSO-хосте порядок load-load сохраняется и дефект
не наблюдаем (красной ноги перестановка ограды не даёт), herd7 локально не запускался.

<!-- @anchor: meta-two-pwrite-update -->
### Лемма `meta-two-pwrite-update`: обновление меты вне WRITEMAP — ровно два pwrite, без оград между ними

Транспорт коммита меты без WRITEMAP при отсутствии алиаса — сборка с выключенной
`MDBX_META_RW_ALIAS` (умолчание — ON, транспорт не-умолчательный) и легитимная деградация
fallback'а — это pwrite-плечо хвостового коммита `dxb_sync_locked()` (оба транспорта инлайнены в
него, плечо `if (alias)`): мета-страница кладётся ровно двумя
`pwrite()`. Запись 1 — draft: новые данные (заголовок, geometry, trees, canary, pages_retired,
слабый знак `DATASIGN_WEAK`) с нулевой парой `txnid_a`/`txnid_b`. Запись 2 — `pending` целиком, с
актуальной парой и её знаком. Отдельная erase-запись (`txnid_b←0` перед draft'ом) и
producer-ограды между записями — запрещённая форма; никаких трёх-pwrite обновлений (история:
трёхзаписная форма с двумя producer-оградами между стиранием→draft и draft→идентичностью
вводилась и снята этой же схемой,
[#1086](https://github.com/Mithril-mine/libmdbx-devel/issues/1086)).

Почему достаточно двух:

- **Предусловие невыбираемости.** Обновление начинается только когда pending-транзакция новее
  всех трёх мет: `pending->unsafe_txnid > constmeta_txnid(meta0/1/2)` (assert'ы
  `dxb_sync_locked()`, ужесточены bbc7268c8; debug-only) плюс
  `ENSURE_OBJ(target == head.ptr_c || constmeta_txnid(target) < pending->unsafe_txnid)`
  (always-on). Release-безопасность держится не на assert'ах, а на структурных гарантиях
  тройки — наибольший валидный txnid выбирается упаковкой сравнений `meta_cmp2pack()`
  (src/meta.c). Выбор читателя (`meta_tap()`/`meta_snap()`) берёт наибольший валидный txnid,
  поэтому обновляемая страница — tail тройки, старейшая — при текущем tap'е невыбираема, что
  бы ни читалось на ней в mid-update.
- **Запись 1 невыбираема/невалидна в любом состоянии копии.** Ядро копирует fast-string store'ами
  вне адресного порядка (TSO включительно, Intel SDM Vol. 3A; issues
  [#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710),
  [#380](https://github.com/Mithril-mine/libmdbx/issues/380)), но любая смесь байтов draft'а со
  старой страницей несёт либо прежнюю пару (невыбираемую по предусловию), либо нулевую/разорванную
  (invalid: ноль ниже `MIN_TXNID`, полуобнулённая — `a != b`).
- **Запись 2 безвредна внутри себя.** Её байты образа совпадают с байтами записи 1 (тот же `pending`),
  отличаются только пара и знак: внутренняя неупорядоченность копии лишь кладёт совпадающие байты
  поверх самих себя в ином порядке. Порядок двух записей несёт граница syscall'а — ядро завершает
  байты первой записи в page cache до выпуска store'ов второй, поэтому ограда между записями не
  нужна (явный fence — последнее средство, лемма
  `@anchor:explicit-fence-last-resort`).

Знак: draft форсирует `DATASIGN_WEAK`, `pending` может нести steady (force-steady коммиты,
`meta_sign_as_steady()`), поэтому между записями страница несёт «новые данные при слабом знаке»
и после записи 2 — «новая идентичность при слабом знаке»: оба перехода легитимны, слабый знак
избираемости не мешает, steady-изация — отдельная sign-перезапись мета-sync'а.

Отказ коммита не откатывается — контракт no-undo (директива владельца,
[#1146](https://github.com/Mithril-mine/libmdbx-devel/issues/1146)): ни отказ записи, ни отказ
meta-sync'а, ни отказ sign-only head-перезаписи не сопровождается undo-путём — путь отказа не
выполняет ни одной дополнительной записи меты, состояние покоя есть то, что записи оставили:
- новая мета — записи долетели до страницы (при durable-плече identity-запись через
  `fd4meta` долговечна, иначе долговечность неопределённа);
- старая мета — до страницы не долетело ничего;
- невыбираемый draft — долетела только запись 1, пара на странице нулевая (invalid).
Sign-only head-цель и прежде не нуждалась в откате: её перезапись головы (одна запись
8-байтового знака) оставляет страницу цельной метой с любым из двух легитимных знаков.
Обоснование: причина ошибки неизвестна, неизвестно и то, что дошло до носителя; по
общепринятой практике мета-страница должна быть либо записана, либо остаться старой — откат
ничего не добавляет и открывает окно невалидности на избираемой мете, что исторический
head-undo и показал измеримым read-own-commit провалом (стирание пары новейшей, избираемой
меты; снят 0412ab658 линии [#1130](https://github.com/Mithril-mine/libmdbx-devel/pull/1130),
измерение в
[#842](https://github.com/Mithril-mine/libmdbx-devel/pull/842#issuecomment-7636624302)).
Граница отказа не меняется: окружение уходит в `ENV_FATAL_ERROR`, новые коммиты в нём
невозможны, читатели держат старые снимки; при reopen тройка читается как есть —
избирается наибольшая валидная мета (новая при долетевшей identity, старая при
невыбираемом draft).

Оговорка заякорившегося читателя — окно принято владельцем
([#1146](https://github.com/Mithril-mine/libmdbx-devel/issues/1146)): читатель, заякорившийся
на странице X при r1 (X — тогдашняя голова) и вытесненный до r2, при двух последующих коммитах
писателя (X ротирует в tail) может прочитать разорванный образ под старой парой — draft-копия
кладёт байты нового образа, пока пара ещё читается (K,K), и проверка стабильности
заякорившегося читателя проходит. Байтово-картная верификация покрывала только свежий выбор
(невыбираемые состояния); заякорившийся читатель — исторический класс
[#710](https://github.com/Mithril-mine/libmdbx-devel/issues/710)/[#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085)
(требует два коммита и вытеснение внутри одной memcpy; статус литмуса — документированный
открытый вопрос known gaps). Возврат к трёх-pwrite форме этим не мотивирован — она запрещена
настоящей леммой.

<!-- @anchor: reader-slot-txnid-minimum -->
### Лемма `reader-slot-txnid-minimum`: опубликованный слот читателя несёт txnid реального снапшота (≥ MIN_TXNID); нулевая голова — re-tap

Инвариант: слот читателя публикуется только с txnid'ом реального снапшота —
значением из диапазона `[MIN_TXNID, MAX_TXNID]`; ноль и маркерные значения
(≥ `SAFE64_INVALID_THRESHOLD`) публикацией снапшота не являются. Легитимная
голова ниже `MIN_TXNID` невозможна: свежий формат инициализирует меты
значениями `MIN_TXNID + n` (`meta_set_txnid()`, src/meta.c). Оборотная
сторона двухфазной записи меты (инвариант `Two-phase-reader-safety` выше):
`meta_snap()` представляет страницу, застигнутую разорванной
(`txnid_a != txnid_b`, окно стирания идентичности при обновлении), нулевым
txnid'ом как значение, и тройка избирает такую страницу головой, когда
валидной альтернативы нет вовсе — tap, растянутый `jitter4testing()` в
Debug-сборке, ловит разные страницы в окнах стирания последовательных
коммитов, все три сэмпла нулевые, сравнения равны и выбор решается
tie-break'ом (захват журнала CI: `Ne 0 0x0000000000000000 ...
ro_seize:publish`, issue
[#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117)). Поэтому
абсолютная неизбираемость обнулённой страницы нигде не утверждается: она не
избирается только поверх валидной альтернативы, а избравшаяся нулевая голова
отсекается на стороне читателя до публикации слота. Места правила:

- `ro_seize()` (src/txn-ro.c, `@anchor:ro-seize-torn-head-retap`): guard
  `head.txnid < MIN_TXNID` сразу после выбора головы — обе ноги выбора,
  `meta_recent()` и recovery-нога `meta_ptr()` «застрявшей» меты
  (разорванную страницу она представляет нулём тем же образом), — до
  публикации слота и до on-page identity-перепроверки, слепой к разорванной
  странице (ноль равен нулю); тело guard'а повторяет ногу изменения головы —
  re-tap тройки, сброс timestamp, повтор итерации, слот не трогается
  (маркер или устаревший-но-валидный снапшот сбрасывает следующая итерация
  либо завершающая очистка).
- `txn_ro_clone()` (src/txn-ro.c): клонирование отказывает (`MDBX_BAD_TXN`)
  при готовом (`MDBX_TXN_FINISHED`) origin или txnid'е вне диапазона — слот
  клона недопустимого значения не получает.
- `meta_validate()` (src/meta.c): мета с txnid'ом вне диапазона
  пропускается (`MDBX_RESULT_TRUE`) при открытии/восстановлении.

Доказательство дефекта — захват журнала CI на неисправленном дереве (выше);
юнит reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++) держит форму с
guard'ом на обеих проверенных конфигурациях (Debug; RelWithDebInfo с
`MDBX_AVOID_MSYNC=ON` и `MDBX_DEBUG=1`).

<!-- @anchor: two-phase-reader-window-model -->
### Лемма `two-phase-reader-window-model`: читательское окно потребления образа меты — выбор, копия, перепроверка

Модель. Читатель потребляет мета-страницу последовательностью трёх шагов — окно
r1→копия→r2: r1 — выбор head-пары по acquire (`meta_tap()`/`meta_snap()`,
двойное чтение a/b + acq/rel); копия — plain-загрузки образа (geometry, trees,
canary) через не-volatile `ptr_c`; r2 — acquire-перепроверка идентичности
(`meta_txnid(head.ptr_v)` против выборки) и value-guard'ы `coherency_check()`.
Носитель окна — `coherency_fetch_head()` (src/coherency.c), три места вызова:
`ro_seize()` (src/txn-ro.c, begin читателя), fetch снимка пишущей транзакции
(src/txn-basal.c) и применение параметров к открытому окружению (src/api-env.c);
цикл выборки с байлаутом по таймауту несёт `coherency_timeout()` — yield с
повторной валидацией вызывающим, собственной память-модели роли не имеющий
(лемма `@anchor:explicit-fence-last-resort`).

Граница аргумента «tail неизбираема». Аргумент двухфазной записи (строка
Two-phase-reader-safety, лемма `@anchor:meta-two-pwrite-update`) покрывает
только шаг r1: обновляемая страница — tail тройки, и выбор пары её не избирает.
Шаги копия и r2 им не покрыты: acquire не упорядочивает предшествующие чтения
(принцип леммы `@anchor:reader-slot-double-read-validation-fence`), поэтому без
края между копией и перепроверкой слабый CPU мог бы обслужить перепроверку
раньше копии — принять снимок head.txnid по дереву страницы, которая ротировала
в tail за два коммита и была переписана следующим: при r1 = r2 = N снимок N
принимался по дереву более нового коммита — чужие данные или ложный CORRUPTED
при порче, отсутствующей на диске (issue
[#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085); producer-сторона
того же окна — край erase→image леммы L6,
`@anchor:meta-commit-erase-image-fence`).

Край несёт acquire-ограда между копией и перепроверкой
(`@anchor:coherency-fetch-head-image-copy-fence`, src/coherency.c; санкция —
carve-out «consumer-сторона однородной plain-группы» леммы
`@anchor:explicit-fence-last-resort`, где acquire-якорь для неатомарных
plain-загрузок образа невыразим в принципе): release-публикация txnid писателем
синхронизируется с acquire-перепроверкой (C11 5.1.2.4p11/p22), копия не
опускается ниже неё. Для групп, где поля атомарны, тот же край выражается
якорями acquire/release без ограды — форма семьи валидаций.

Литмус-форма края — r1/acquire → plain-копия → ограда → r2/acquire,
`exists (r1 = старое ∧ r2 = старое ∧ копия = новое)`; модельные вердикты этой
формы и статус прогона litmus — открытый вопрос раздела known gaps
([#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085), методология
[#382](https://github.com/Mithril-mine/libmdbx/issues/382)) — до прогона они
держатся там, а не в теле леммы.

<!-- @anchor: explicit-fence-last-resort -->
### Лемма `explicit-fence-last-resort`: явный fence — последнее средство

Классы: (а) C11 acquire-load fence — `osal_memory_fence(mo_AcquireRelease,
false)` опускается в `atomic_thread_fence(memory_order_acquire)`
(src/atomics-ops.h), то есть `dmb ishld` на AArch64 и `fence r,rw` на
RISC-V; оговорка: на generic-fallback-ноге (платформы без C11-атомик,
GNU/Clang builtins и не MSC x86) `osal_fence_consumer()` и
`osal_fence_producer()` вырождаются в `osal_fence_full()` — полный барьер,
и «дешевле seq_cst» на таких ногах не выполняется; (б) producer-нога
`osal_memory_fence(mo_AcquireRelease, true)` →
`atomic_thread_fence(memory_order_release)` → на AArch64 `dmb ish` — это
уже класс полного барьера, не только fallback; (в) прямые вызовы
`osal_fence_full()` встречались и на C11-сборках (src/dbi.c — seq_cst →
`dmb ish` — понижен до consumer-ноги #1099; src/rthc.c — ни с чем не
парующаяся ограда снята #1084): после этих правок прямых вызовов
`osal_fence_full()` в src/ не осталось — употребления только внутренние
fallback-ноги consumer/producer (src/osal/osal.h);
 (г) на fallback-ногах `atomic_load64` сам вызывает
`osal_memory_fence` (src/atomics-ops.h), поэтому «нет fence в горячем
пути» — утверждение C11-ноги. Механизм цены: инструкция класса барьера
останавливает конвейер и синхронизирует локальный кеш с отложенными
операциями со стороны других ядер — до трёх порядков (×1000) дороже одного
acquire-чтения, и это верно и для load-ноги `dmb ishld`. Правило:
упорядочивание на слабо-упорядоченных CPU по умолчанию выражается якорями
acquire/release — чтения с `mo_AcquireRelease` (acquire) и записи с
`mo_AcquireRelease` (release) (лемма
`@anchor:reader-slot-double-read-validation-fence`); где упорядочиваемые
поля атомарны, порядок выражают release-записи самих полей и acquire-чтения
— явный fence там чистый проигрыш горячего пути (×1000); carve-out
«producer-сторона seqlock-протокола» применим только когда порядок не
выражается атомарными доступами вовсе — группы неатомарных
volatile-подглядываний (единственный санкционированный экземпляр —
meta-страница в `ro_seize()`, защита identity-перевычитывания
bdee260b4 — ретирирован миграцией
[PR #1100](https://github.com/Mithril-mine/libmdbx-devel/pull/1100):
подглядывания стали acquire-аксессорами
`meta_first_unallocated()`/`meta_pages_retired()` и вошли в семью
валидаций). Тот же carve-out — consumer-сторона
смешанной группы: откат припаркованного origin в `txn_ro_clone()`
(src/txn-ro.c) читает geo/canary/dbi-массив origin plain-доступами
неатомарных полей и used/retired слота origin в `.weak`-форме полей
атомарных типов; для первых acquire-якорь невыразим в принципе, для
вторых выразим поодиночке (якорная форма `mvcc_snapshot_largest()`), но
разнородная группа упорядочивается одной consumer-оградой: все
data-чтения группы завершаются до acquire-перепроверки txnid origin —
без ограды слабый CPU мог бы обслужить txnid-загрузку раньше
data-чтений и принять вытесненный origin с устаревшим валидным txnid
([#1082](https://github.com/Mithril-mine/libmdbx-devel/issues/1082)).
Тот же carve-out — consumer-сторона однородной plain-группы:
`coherency_fetch_head()` (src/coherency.c) копирует образ меты
(geo/trees/canary) plain-загрузками через не-volatile ptr_c и затем
acquire-перепроверяет txnid; acquire-ограда между копией и
перепроверкой (`@anchor:coherency-fetch-head-image-copy-fence`)
завершает копию до перепроверки — без неё слабый CPU мог бы обслужить
перепроверку раньше копии и принять снимок head.txnid по дереву
страницы, ротировавшей в tail за два коммита и переписанной следующим
([#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085)).
Тот же carve-out — producer-сторона plain-структуры образа меты:
три producer-ограды фаз мета-коммита (issue
[#1086](https://github.com/Mithril-mine/libmdbx-devel/issues/1086), край
erase→image леммы L6) — WRITEMAP-нога `dxb_sync_locked()`
(`@anchor:meta-commit-erase-image-fence`, src/dxb.c) и alias-нога коммита
(инлайн в `dxb_sync_locked()`); pwrite-транспорт
вне WRITEMAP — двухзаписная форма без оград и без отдельной erase-записи
(лемма `@anchor:meta-two-pwrite-update`), прежние pwrite-ограды
стирание→draft и draft→идентичность сняты как не нужные схеме;
parity-ограды тех же путей (идемпотентные
durability-pwrite/msync) — другая роль (ядерный писатель, читателю
невидимо) и в перечень не входят. Форма смешанной пары «старая
идентичность ∧ свежий образ» (литмус-заготовка, методология
[#382](https://github.com/Mithril-mine/libmdbx/issues/382); awaits herd7 —
expected Sometimes для тройки без value-guard'а): x = пара
идентичности (1 — старая N, 0 — стёрта, 2 — новая N+2), y = поля образа
(0 — старые, 1 — свежие); P0 (in-place ноги, исправленная форма):
`store_rel(x, 0); fence(release); store_relaxed(y, 1); store_rel(x, 2)`;
P1 (читатель с устаревшей troika N в окне ротации): `r1 = load_acquire(x);
r2 = load_relaxed(y); r3 = load_acquire(x)`; `exists (1:r1=1 /\ 1:r2=1 /\
1:r3=1)`. Свойство ограды — writer-side: release-ограда ставит стирание
раньше каждого образ-стора в порядке видимости, то есть мгновенные
состояния страницы — complete-old / invalid / complete-new (несущее
утверждение — комментарий `@anchor:meta-commit-erase-image-fence`,
src/dxb.c; знак вне этой тройки:
draft несёт слабый знак, финальная копия приносит знак src — переходное
«новая идентичность при слабом знаке» легитимно, слабый знак избираемости
не мешает). Закрытие смешанной
пары для читателя = эта ограда плюс value-guard'ы `coherency_check()`
(src/coherency.c: сравнение свежего `mod_txnid` образа против txnid
и txnid корневой страницы против `mod_txnid`): сравнение уже
прочитанных значений, без памяти-модели. Край r2/r3 читателя (acquire не
упорядочивает предшествующие чтения — принцип леммы
`@anchor:reader-slot-double-read-validation-fence`) на слабых моделях
(C11/AArch64/RISC-V RVWMO) остаётся открыт — сфера issue
[#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085)
(coherency_fetch_head).
Запрет: явный fence требует
исчерпывающего доказательства, что порядок не выражается ни атомарными
операциями, ни рефакторингом, ни редизайном (инцидент: PR
[#1064](https://github.com/Mithril-mine/libmdbx-devel/pull/1064), ревью
владельца CHANGES_REQUESTED — три producer-ограды #1048 заменены
release-записями самих полей used/retired, см. лемму
`@anchor:reader-slot-double-read-validation-fence`). История: ограды
[#382](https://github.com/Mithril-mine/libmdbx/issues/382) в
`mvcc_snapshot_oldest_rw()` и `mdbx_reader_list()` заменены acquire-якорем
txnid-чтения; в
[#1050](https://github.com/Mithril-mine/libmdbx-devel/issues/1050)
volatile-подглядывания meta-страницы в `ro_seize()` мигрированы в
acquire-аксессоры meta.h с снятием acquire-ограды bdee260b4, легаси-fence
`mvcc_kick_laggards()` (src/mvcc-readers.c) зачищен; последние легаси-fence
вне семьи валидаций ушли из src/api-txn.c и src/coherency.c своими
исправлениями — producer-ограды `mdbx_txn_clone()` сняты как wrong-leg
no-op в [#1096](https://github.com/Mithril-mine/libmdbx-devel/pull/1096)
([#1082](https://github.com/Mithril-mine/libmdbx-devel/issues/1082)),
producer-ограда `coherency_timeout()` снята как упорядочивающая пустоту —
после неё оставались только `osal_yield()` и возврат, release-нога на
RISC-V (`fence rw,w`) мертва для load-load, устойчивость workaround'а
несёт повторная валидация вызывающим после yield'а
([#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085));
инвентарь erase→image оград был расширен до шести трёх-записной итерацией
[#1086](https://github.com/Mithril-mine/libmdbx-devel/issues/1086) и сокращён
до трёх возвратом на двух-записную схему (лемма
`@anchor:meta-two-pwrite-update`).

<!-- @anchor: atomic64-whole-width-gate -->
### Лемма `atomic64-whole-width-gate`: целословный 64-битный доступ легален только при целословной ширине обеих сторон

Целословное чтение или запись слова `mdbx_atomic_uint64_t` (одним 64-битным
доступом) легальны только если обе стороны слова — читатели и писатели —
целословны и lock-free, то есть `MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS`
(для C11-ноги — плюс `MDBX_HAVE_C11ATOMICS`); иначе слово обслуживается
split-протоколом: писатели публикуют половинами (low relaxed, затем high
release — семейство `safe64_*`), читатели читают лестницей двойного
чтения `atomic_load64()` (src/atomics-ops.h). Наличие C11-атомик — или
даже lock-free `long long` (`MDBX_64BIT_CAS`) — само по себе правила не
создаёт: при `MDBX_64BIT_ATOMIC` 0 писатели `safe64_*` пишут половинами
без лока, и целословное чтение — lock-free (ARMv7/thumb2: CAS 1 при
ATOMIC 0) или под скрытым локом llong (armv5/mips32/ppc32/sparcv8: CAS 0,
лок чтения не удерживается половинным писателем) — ловит пару «новый
high + старый low», составленную из разных мгновений, которая проходит
`SAFE64_INVALID_THRESHOLD` и читается валидным txnid; завышенный oldest
позволяет GC переиспользовать страницы живого читателя
([#1087](https://github.com/Mithril-mine/libmdbx-devel/issues/1087)).
Гейт-сайты: C11-нога `atomic_load64()` и её LCC-твин (макроблок `__LCC__`
того же файла), не-C11 целословная нога того же `atomic_load64()` — все
три при нарушении ширины любой из сторон уходят в лестницу; split-члены
`low`/`high` союза существуют во всех таких конфигурациях
(`!MDBX_64BIT_CAS || !MDBX_64BIT_ATOMIC`). Исключение — открытое решение
владельца: `atomic_store64()` остаётся целословным на всех конфигурациях
(вопрос стор-стороны
[#1087](https://github.com/Mithril-mine/libmdbx-devel/issues/1087)); его
поля advisory, fail-closed или перевалидируются читателями (кэш oldest —
перевычитываниями леммы
`@anchor:reader-slot-double-read-validation-fence`).

<!-- @anchor: lck-region-wipe-guard -->
### Лемма `lck-region-wipe-guard`: сторож второй инициализации lock-региона

Утверждение. Поле `lck_t::wipe_guard` (src/layout-lck.h) хранит случайное
ненулевое 64-битное значение, минтуемое при каждом эксклюзивном захвате сразу
после memset-очистки региона (`@anchor:lck-setup-locked-memset-wipe`; минт —
`@anchor:lck-region-wipe-guard-mint`, src/lck.c), а каждое окружение держит
копию `MDBX_env::lck_wipe_guard` — ту же при собственном захвате, прочитанную
из региона при кооперативном attach (`@anchor:lck-region-wipe-guard-adopt`).
Инвариант скана: в любой точке, где выполняется скан таблицы читателей
(`mdbx_reader_list()`, src/api-extra.c, `@anchor:lck-region-wipe-guard-verify`),
значение региона обязано совпадать с копией сканирующего окружения;
несовпадение доказывает вторую инициализацию региона под живым сканом —
дефектное состояние, PANIC с обоими значениями. Само поле, минт и adopt
безусловны (семантика и layout региона не зависят от уровня проверок);
скан-сторонняя верификация — только при `MDBX_CHECKING >= 1` (домовый
`#if MDBX_CHECKING > 0`-гейт всего прибора верификации — см. комментарий
гейта в src/api-extra.c): ниже этого уровня исполняемый код не несёт её
следа, включая соседний `eASSERT0(txnid > 0)` того же уровня CHECK0().
Уровень гейта = уровень CHECK0()/eASSERT0() (CHECKS0_ENABLED(),
src/logging_and_debug.h): стоимость скан-сторонней проверки — одно
relaxed-чтение и сравнение на строку уже `__cold`-функции, класс
«lite-costs», поэтому runtime-управляемые уровни выше (MDBX_CHECKING > 1)
не требуются; тяжёлая диагностика (resample, снимок таблицы) стоит только
на терминальном пути паники. Покрытие — на каждый вызов `mdbx_reader_list()`,
а не только на
строки с pid ≠ 0: проверка стоит до цикла, на каждой выводимой строке и на
выходе из функции — целиком умещённый между двумя проверками wipe
детектируется выходной проверкой даже когда не оставил следа в строках
(пустая таблица, остановка коллбеком — покрыты тоже).

Зачем. Скан выполняется без блокировок по разделяемой памяти, поэтому вторая
инициализация региона (memset эксклюзивного захвата) под живым сканом
архитектурно возможна и до сторожа была необнаружима: существующие проверки
молчат в этом сценарии структурно, а не по недосмотру. Liveness-пробы
(`mvcc_cleanup_dead()` → `lck_livepid_check()`, src/mvcc-readers.c, src/lck.h)
выполняются только на ведомых писателем путях (переполнение таблицы при
bind, `mdbx_reader_check()`, `mvcc_kick_laggards()`, recovery умершего
владельца) и отвечают «жив» слоту, чей процесс жив, — подмена региона под
живым процессом не делает его слот мёртвым. Внутри-процессная машинерия
(rthc-реестр, neighbors-check по fileid) видит только свой процесс.
Двойное-чтение валидации скана (`retry_reader` в `mdbx_reader_list()`, семья
леммы `@anchor:reader-slot-double-read-validation-fence`) проверяет
стабильность, а не валидность: замерший посреди memset поток оставляет
стабильное состояние. Окно: memset затирает txnid (смещение 0) раньше pid
(смещение 16), поэтому посреди слота стабильно наблюдаема пара
(pid ≠ 0, txnid == 0) — тот самый CI-аборт `mdbx_reader_list: Assertion
'txnid > 0'` (issue
[#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117); класс:
параллельные копии окружения в CI, удаляющие файлы друг друга,
`mdbx_env_delete(JUST_DELETE)` — голый unlink).

Проверка слота. Рядом с assert стоит постоянная, release-активная проверка
«pid опубликован, txnid == 0 сырым нулём → PANIC»: движок никогда не пишет
сырой ноль в txnid — множество писателей слова txnid слота и механика
непроизводимости сырого нуля — лемма
`@anchor:reader-slot-txnid-writer-set`; посылка та же, на которой стоит
соседний eASSERT. Обе формы окна wipe (со
старым tid и с затёртым) несут txnid == 0, поэтому проверка не зависит от
судьбы байта tid и держится в режиме MDBX_NOSTICKYTHREADS, слоты которого
легально несут tid == 0 при опубликованном pid (`mvcc_bind_slot()`,
src/mvcc-readers.c); наивная форма «pid ≠ 0 ⇒ tid ≠ 0» там ложна и потому
не принята.

Формат не меняется. Поле лежит в байтах, бывших паддингом структуры до первой
границы cacheline; нейтральность держится тремя ногами: обычной
арифметикой размещения (поле объявлено внутри первой секции, чей хвост
ALIGNAS'ом `pgops` округляется до границы — пока секция помещается, ни одно
последующее смещение не двигается), пином
`STATIC_ASSERT(offsetof(lck_t, pgops) == MDBX_CACHELINE_SIZE)` в
src/layout-lck.h (любой рост первой секции — расширение самого сторожа или
новый член — роняет сборку вместо тихого сдвига границы и всех смещений за
ней, входов подписи MDBX_LOCK_FORMAT в том числе), и тем, что изменение
члена поздней секции меняет сами входы подписи MDBX_LOCK_FORMAT (определена
над offsetof `cached_oldest_txnid`/`rdt_length`/`rdt` и sizeof
`reader_slot_t`) и ловится при attach проверкой `os_and_format`
(MDBX_VERSION_MISMATCH). Поэтому upgrade-path для существующих окружений
не нужен.
Ноль в регионе означает «регион создан сборкой без сторожа» (невообразимый
ноль минта перемапливается в единицу): окружение, прицепившееся к такому
региону, держит копию-ноль, и несовпадение невозможно до первого захвата
сборкой со сторожем. Ограничение: wipe региона сборкой без сторожа над
регионом guarded-эры не детектируется (смешанная ферма версий) — принимается;
одноверсионная ферма покрыта полностью.

Замыкание ложных PANIC. Единственный писатель значения региона — эксклюзивный
захват (src/lck.c — единственный писатель и `magic_and_version`); захват при
живом внутри-процессном соседе деградирует до attach (LEGACY_MULTIOPEN) или
отказывает MDBX_BUSY, межпроцессный захват требует эксклюзива, который держат
открытые окружения, — несовпадение означает нарушение протокола блокировок
(класс гонок файлов/копий), а не штатное событие. Уничтожение при последнем
закрытии (`lck_destroy()`, src/lck-posix.c, src/lck-windows.c) регион не
реинициализирует — новый сторож рождает memset следующего захвата.
Триггеримость: детерминированно легальным поведением в одном процессе сторож
не триггерится (протокол, см. выше); white-box симуляция
возможна без вноса fault-сайта в движок — запись в отображённый регион из
теста, компилирующего исходники, плюс `mdbx_set_panic()` хук вместо смерти
процесса (механизм white-box'а — exported evaluators,
src/logging_and_debug.h) — юнит такого рода остаётся решением владельца.
Испытатель чистой среды — юнит reader-slot-producer-fence-gh1048
(tests/ut/issues/reader-slot-producer-fence-gh1048.c++), чей наблюдатель
округляет `mdbx_reader_list()` непрерывно: сторож обязан молчать на всех его
прогонах. Carve-out: сборка с `MDBX_CHECKING=-1` гасит ENSURE-семью целиком,
включая PANIC сторожа (обе проверки выражены `panic_fmt()`,
src/logging_and_debug.h), — по контракту опции; эпизод 2026-12-22: прибор
подтвердил гипотезу первым же CI-броском (alt-options клетка, аборт с
сообщением сторожа о сыром нуле txnid при живом pid — форма подтверждена,
issue [#1117](https://github.com/Mithril-mine/libmdbx-devel/issues/1117)).

### 7.7 API / C++

| ID | Инвариант |
|----|-----------|
| INV-CC1..CC3 | walk containment (z_pagecheck), dbi seq-last публикация (единственное seq-first исключение — нога пересоздания/клона `dbi_bind()` (src/dbi.c): последовательность store'ится перед публикацией DB_VALID-квалифицированных флагов слота; безопасно — до публикации DB_VALID lockfree-fastpath скан слот пропускает, а несовпадение снимка последовательности/флагов уводит читателя в locking slowpath), temp-курсоры самозациклены |
| INV-E1 | Лестницы mdbx_env_create/open/close освобождают ровно выделенное |
| INV-CACHE1 | 7-статусная машина get-cached: фильтры `> DIRTY` и `> HIT` корректны по порядку enum; CONFIRMED опирается на INV-P1 (re-stamp root) |
| INV-CXX1..CXX3 | managed-обёртки C++: матрица null-on-death/keep-on-mismatch на всех выходах; ctor exception safety делегированием; пользовательские исключения пересекают C-границу только через exception_thunk |
| LEM-V9-CACHE-SEQLOCK | MT-публикация get-cached — корректный seqlock (poison → поля → publish) — лемма `@anchor:cache-entry-seqlock-publication` |
| LEM-V9-VSIZE-CAP | `valsize_max ≤ 0x7FF00000` — валидирует `(int)`-геттеры лимитов и uint32-хранение длины кэша |
| table-absent-in-snapshot-codes | Коды ответов случая «записи именованной таблицы нет в снимке транзакции» (таблица создана после начала снимка либо отсутствует в нём) разделены по классам входов и закреплены контрактом `mdbx.h`. Поиск по имени: `mdbx_dbi_open()` существующей в окружении таблицы без `MDBX_CREATE` и `mdbx_dbi_stat()` отвечают `MDBX_NOTFOUND` — причину видно и можно отличить от прочих ошибок. `mdbx_dbi_flags_ex()` отвечает `MDBX_NOTFOUND` с нулевыми флагами и состоянием (`@anchor:dbi-flags-ex-absent-notfound`, src/api-dbi.c): присутствие записи проверяет `tbl_fetch()` по снимку транзакции, «absent» здесь не нормализуется. Операции с данными и таблицей по хендлу, непригодному в этой транзакции, — `mdbx_get()`/`mdbx_put()`/`mdbx_del()`, операции курсора, `mdbx_dbi_rename()`, `mdbx_dbi_sequence()`, `mdbx_drop()` — отвечают `MDBX_BAD_DBI` (нормализация `tbl_refresh_absent2baddbi()`, src/cogs.h; в читающей транзакции `mdbx_drop()` и `mdbx_dbi_rename()` отказывают `MDBX_EACCESS` из RO-проверки `check_txn_rw()` раньше проверки хендла и снимка, а `mdbx_dbi_sequence()` проверяет хендл раньше RO-отказа — `dbi_check()` с ответом `MDBX_BAD_DBI` по дрейфу последовательности и stale-обновление предшествуют `MDBX_EACCESS` на ненулевом increment (пины — ноги `dead_handle_freed_reader_answers` и `same_flags_recreate_commit_no_stale` юнита table-lifecycle-matrix: мёртвый хендл + RO + increment → `MDBX_BAD_DBI`, валидный хендл → `MDBX_EACCESS`)). При этом чужой зафиксированный `mdbx_drop()` освобождает dbi-слот окружения, так что операции по номеру такого хендла отвечают `MDBX_BAD_DBI` уже из проверки хендла, а снимок читателя продолжает обслуживать таблицу через повторное открытие по имени. Случай «запись в снимке есть, хендл устарел» (таблица удалена и пересоздана под тем же именем, в том числе с другим набором флагов) сохраняет ответ `mdbx_dbi_flags_ex()` ровно прежним — `MDBX_SUCCESS` + `MDBX_DBI_STALE` с флагами из кэша связки хендла (`txn->dbs[dbi]`); штатный способ узнать устаревание хендла. Критерий применимости форм — дрейф последовательности слота: чужой зафиксированный drop освобождает слот (закрытие/перевыпуск), и операции по номеру отвечают `MDBX_BAD_DBI` уже из проверки хендла; drop+re-create под тем же именем в одной транзакции (один commit) слот сохраняет — re-create с иными флагами переключает реестр с новым sequence и делает хендл устаревшим (форма `MDBX_SUCCESS` + `MDBX_DBI_STALE` выше), а same-flags re-create кэш-форму и компараторы не меняет: третья форма — `mdbx_dbi_flags_ex()` отвечает `MDBX_SUCCESS` без `MDBX_DBI_STALE`, и снимок читателя обслуживает собственные данные (пин — нога `same_flags_recreate_commit_no_stale` юнита table-lifecycle-matrix). Контракт проверки присутствия: она не пишет ни кэшированной записи, ни состояния хендла, ни слот хендла — запись `txn->dbs[dbi]` сохраняется до `tbl_fetch()` и безусловно восстанавливается после (сам `tbl_fetch()` пишет в транзакцию только `txn->dbs[dbi]` и делает это до собственной проверки высоты, поэтому восстановление обязательно на всех исходах; чтения страниц под ним — следующая оговорка); как и любое чтение страницы, поиск увеличивает счётчик чтений страниц (`txn->ops_pget`, виден через `mdbx_txn_info()`), а на повреждённой странице помечает транзакцию сломанной (`MDBX_TXN_ERROR`). Иначе запись снимка в кэше разряжает стражи последующих операций: `mdbx_get()`/`mdbx_put()`/`mdbx_del()`, курсоры, `mdbx_dbi_stat()`, `mdbx_dbi_sequence()`, `mdbx_dbi_rename()` отвечали бы `MDBX_SUCCESS` для таблицы, пересозданной с другим набором флагов, где по контракту `mdbx.h` положено `MDBX_INCOMPATIBLE`, а инвариант `dbi_bind()` (`(txn->dbs[dbi].flags | DB_VALID) == env->dbs_flags[dbi]`) нарушался бы на последующем `mdbx_dbi_open()`. Доказательство: юнит `absent-snapshot-table-codes-gh0630` (tests/ut/issues/absent-snapshot-table-codes-gh0630.c++), нога `mdbx_dbi_flags_ex()` красная на базе (было `MDBX_SUCCESS` + `MDBX_DBI_STALE` + флаги реестра), ноги пересоздания с другим набором флагов — читающая — красные на варианте, клавшем запись снимка в кэш транзакции: показаны отказы ноги `flags_ex` (прежний ответ) и `mdbx_get()` (ожидалось `MDBX_INCOMPATIBLE`), после чего инвариант `dbi_bind()` прерывает запуск до ноги с голым `MDBX_DB_ACCEDE`. Достижимая в одном окружении форма устаревшего пишущего хендла — носитель семьи: движок держит единственного писателя, re-create несёт вложенная транзакция, хендл носителя следует за переключением реестра (лемма dropped-table-recreate-honest-binding), и `mdbx_put()` обслуживает свежее воплощение — `MDBX_SUCCESS` с уже переключёнными флагами и без `MDBX_DBI_STALE` (пин — нога `carrier_put_follows_recreate_switch` юнита table-lifecycle-matrix). Ответ `MDBX_INCOMPATIBLE` — форма чужого читателя, закреплённая юнитом gh0630; запись в читающей транзакции отказывает `MDBX_EACCESS` из RO-проверки `check_txn_rw()` раньше проверки хендла и снимка — issue [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630) |
| failed-open-keeps-env-handle-state | Неудачный `mdbx_dbi_open()` не меняет состояние хендлов окружения (`env->dbs_flags[]`, `env->kvs[].name`, `env->dbi_seqs[]`, `env->n_dbi`): слот, найденный сканом по имени с `DB_VALID`, — чужой и живой, его владельцы продолжают обслуживаться (`mdbx_dbi_stat()`/`mdbx_get()` отвечают `MDBX_SUCCESS` по снимку с записью таблицы), а имя и номер не освобождаются для перевыделения под тем же номером. Отказ возвращает код (`MDBX_NOTFOUND`, `MDBX_INCOMPATIBLE`, `MDBX_EINVAL`, `MDBX_DANGLING_DBI`, коды отказа-валидации `tbl_fetch()`) и пишет только в собственную копию транзакции (`txn->dbi_state`, `txn->dbi_seqs`, `txn->dbs[dbi]` — импорт ленивого связывания и запись поиска в кэш хендла; их отката нет и не требуется: стражи seq/state перевычисляются при следующем обращении). Нога re-create `dbi_bind()` на слоте, найденном сканом (`drop` в той же транзакции + open с `MDBX_CREATE` и иными флагами, [#1003](https://github.com/Mithril-mine/libmdbx-devel/issues/1003)), с 19.12.2026 пишет сначала N_TREE-запись честного пересоздания (`tbl_create()`/`tbl_rebind()`), и лишь после успеха переключает реестр (`dbi_rebind()`: poison, компараторы, флаги, seq): отказы ноги — отказ записи записи (MAP_FULL и пр.) и out-of-memory узла undo — приходят с нетронутым реестром; отказ над таблицей, удалённой в этой семье транзакций (метка `DBI_SLAIN` — собственный факт семьи, `mdbx_drop()`, а не гипотеза о снимке: отсутствие записи установлено самим drop'ом), на ВСЕХ выходах с ошибкой пути открытия восстанавливает txn-состояние слота к форме drop'а — `DBI_SLAIN` плюс биты «новой таблицы» семьи (`DBI_CREAT\|DBI_FRESH\|DBI_DIRTY`), снятые до сброса ветки скана и `dbi_import()`. Одна точка восстановления — выход `gone:` и ветка `bailout:` `dbi_open_locked()` (форма запомнена до `dbi_check()`, чей ленивый импорт перезаписывает состояние): они покрывают отказ импорта, отказ хвоста `dbi_bind()` (`MDBX_EINVAL` несовпавших компараторов при равных persistent-флагах), `MDBX_INCOMPATIBLE`, отказы ноги re-create `dbi_bind_recreate()` (alloc узла undo, `tbl_create()`, `dbi_rebind()`, висячие курсоры, непустая таблица) и отказ-ссылку `tbl_fetch()` (не `MDBX_NOTFOUND`) — исключений на пути открытия не осталось; для прямых вызывающих `dbi_bind()` без сброса ветки скана (lockfree-fastpath `dbi_open()`) та же восстановление выполняет `dbi_bind_fail_slain()`, вызовы которой в `dbi_bind_recreate()` идемпотентны — commit закрывает слот как после обычного drop'а, abort закрывает его для созданной в семье таблицы, повторный open по имени отвечает кодами slain-хэндла; отсутствие записи в снимке проверяется `tbl_fetch()` напрямую, без `dbi_gone()`, поэтому состояния хэндлов родителей не повреждаются, а при abort переключение реестра откатывается узлами `dbi_rebind_tracking_t` (список мест: `dbi_update()`). Места: `dbi_open_locked()` (src/dbi.c) — метка `gone:` достижима только из ветки скана и не закрывает слот; `bailout:` откатывает registry-записи только для слота, выделенного этим вызовом (`slot_claimed`): poison очищается, а с клоном имени `dbi_close_locked()` освобождает слот через defer-цепочку (bump seq, сжатие `n_dbi`); без клона имя не присваивалось — close находит безымянный слот и не делает ничего, остаются bump seq и рост `n_dbi`, для безымянного свободного слота это безвредно. Незаявленный слот ветки SLAIN+CREATE реестра не трогается и сохраняет метку `DBI_SLAIN` в состоянии транзакции (её перезаписывают сброс ветки скана и `dbi_import()` на пути к `tbl_create()`, поэтому бит восстанавливается): повторный open по имени отвечает кодами slain-хендла — `MDBX_NOTFOUND` без `MDBX_CREATE`, повторная попытка re-create с ним. Drop той же транзакции откладывает закрытие слота до коммита (`mdbx_drop()`, src/api-dbi.c), поэтому метка DBI_SLAIN хендла не означает освобождённый слот; в дефолтных сборках lockfree-fastpath `dbi_open()` сам отвечает `MDBX_NOTFOUND` для SLAIN-хендла, не трогая слот, — разрушительный путь остаётся только в локинг-slowpath, т.е. и в сборках без `MDBX_ENABLE_DBI_LOCKFREE`. Доказательство: юнит `absent-open-anomaly-gh0987` (tests/ut/issues/absent-open-anomaly-gh0987.c++), ноги `incompatible_open_keeps_handle` и `drop_in_same_txn_keeps_handle` красные на базе (чужие читатели получали `MDBX_BAD_DBI`), нога drop — красная в сборке без `MDBX_ENABLE_DBI_LOCKFREE`; ноги `writer_handle_survives_absent_open` и `predating_incompatible_open_keeps_newer_handle` — пин публичного репорта [Mithril-mine/libmdbx#381](https://github.com/Mithril-mine/libmdbx/issues/381) — красные на базе (хендл пишущей транзакции и хендл более свежего читателя получали `MDBX_BAD_DBI`); нога `family_created_enomem_commit_gone` юнита table-lifecycle-matrix (tests/ut/dbi/table-lifecycle-matrix.c++) пинит ENOMEM ноги re-create над семейной таблицей и закрытие её слота коммитом базовой; соседняя лемма table-absent-in-snapshot-codes — issues [#987](https://github.com/Mithril-mine/libmdbx-devel/issues/987), [#630](https://github.com/Mithril-mine/libmdbx-devel/issues/630) |
| dbi-state-shape-of-unimported-slot | На штатных путях чтения `txn->dbi_state[]`, способные увидеть неимпортированный (неопределённый) слот, выполняются только через guard-доступ `dbi_state()` (src/dbi.h), который для слота, ещё не импортированного транзакцией (за `txn->n_dbi` либо без sparse-бита), отвечает 0; остальные прямые чтения — пост-импортные (после `dbi_check()`/`dbi_import()`) либо идут на собственных путях записи этого состояния (установка транзакции, цепной обход `dbi_import()`, `mdbx_drop()`, `dbi_update()`/распространение nested-join, `dbi_gone()`). 0 — правильная «форма drop'а» для слота, совпавшего по имени в ветке скана `dbi_open_locked()`: коммитный drop закрывает слот (`dbi_update()`, лемма dropped-table-handle-close-timing), поэтому скан по имени его не найдёт, а семейный локальный drop определяет состояние сам — `mdbx_drop()` пишет `DBI_SLAIN\|DBI_LINDO` в уже импортированный слот. Прямое чтение до импорта зависит от памяти переиспользованной транзакции, объявленной `VALGRIND_MAKE_MEM_UNDEFINED()` при установке (`txn_setup_primal()`, клон читающей транзакции в src/txn-ro.c): valgrind отвечает «Conditional jump depends on uninitialised value(s)», а без valgrind устаревшие биты могли восстановить SLAIN/семейные биты на чужом живом слоте при выходе `gone:` — коммит закрыл бы его слот (поведение класса issues [#987](https://github.com/Mithril-mine/libmdbx-devel/issues/987), [#1003](https://github.com/Mithril-mine/libmdbx-devel/issues/1003)). Соответствие «sparse-бит установлен ⇒ состояние определено» держится тем, что бит ставится только `dbi_import()` (после определения состояния для всей семьи цепным обходом) и установкой CORE_DBS, а вложенная транзакция обнуляет всё состояние ниже скопированного `n_dbi` (src/txn-nested.c), поэтому чтения состояния ПОСЛЕ `dbi_check()` безопасны на всех достижимых путях: ранний `MDBX_BAD_DBI` импорта требует `dbi >= env->n_dbi \|\| !env->dbs_flags[dbi]` — под `dbi_lock` (ветка скана и заявленный слот) он исключён предусловиями DB_VALID/границ безусловно, а в lockfree-fastpath `dbi_open()` (src/dbi.c), работающем без `dbi_lock`, он реален при коллизии с параллельным `mdbx_dbi_close()` того же слота между валидацией fastpath и `dbi_check()` — слот освобождён, импорт отвечает ранним отказом, не определяя состояние, и потому чтения формы той ноги идут через guard `dbi_state()`, чей 0-шейп даёт детерминированный `MDBX_BAD_DBI` независимо от `MDBX_CREATE` ([#1059](https://github.com/Mithril-mine/libmdbx-devel/issues/1059)). Места: guard-чтения формы до импорта — ветка скана `dbi_open_locked()` (сохранение формы drop'а перед `dbi_check()`) и нога `MDBX_BAD_DBI` lockfree-fastpath `dbi_open()` (src/dbi.c) — до-импортные чтения неядерных слотов на штатных путях идут только через guard; guard-контракт — `dbi_state()` (src/dbi.h). Доказательство: юниты `absent-open-anomaly-gh0987` (tests/ut/issues/absent-open-anomaly-gh0987.c++) и `open-names-flags-gh0107` (tests/ut/issues/open-names-flags-gh0107.c++) красные под valgrind (ctest -T memcheck, --error-exitcode=42) до правки и зелёные после; оговорка: этот пин относится к скановой ноге, fastpath-нога валидируется трассой (0-шейп guard'а на пути коллизии даёт детерминированный `MDBX_BAD_DBI`), детерминированный пин гоночного сценария — follow-up |
| dropped-table-recreate-honest-binding | Пересоздание таблицы, удалённой в той же транзакции или в зафиксированной вложенной (open с `MDBX_CREATE` и иными флагами, [#1003](https://github.com/Mithril-mine/libmdbx-devel/issues/1003)), — честное: `tbl_create()`/`tbl_rebind()` пишут N_TREE-запись в момент open (запись видна `mdbx_enumerate_tables()` сразу, а не появляется через обновление корней на коммите), прежние данные новой таблице не видны. Слот привязывается транзакцией целиком: состояние транзакции `DBI_LINDO\|DBI_VALID\|DBI_DIRTY` без добавления `DBI_CREAT`, но с сохранением имевшихся битов «новой таблицы» семьи (`DBI_CREAT\|DBI_FRESH` — таблица, созданная в семье и пересозданная после зафиксированного вложенного drop, обязана закрыть слот на abort наравне с прочими следами транзакции); abort не закрывает слот реестра сам, а переключение реестра (флаги, компараторы, пределы) откатывается узлами `dbi_rebind_tracking_t` (восстановление прежних флагов и компараторов под `dbi_lock`, пересчёт пределов `tbl_setup()` по прежним флагам; проверка целости слота по счётчику последовательности — `post_seq` узла: закрытие/перевыпуск слота сдвигают счётчик, и восстановление пропускается, а переименование счётчик не трогает и восстановлению не мешает; счётчик последовательности сам не откатывается — его уже «съели» наблюдатели переключения, и убитые переключением чужие хэндлы остаются мёртвыми; счётчик двигают переключения `dbi_rebind()` при пересозданиях, закрытие/перевыпуск слота, пересоздание `MAIN_DBI` и собственные восстановления: `dbi_rebind_rollback()` двигает счётчик вперёд тем же приращением `dbi_seq_next()`, его release-store несёт край публикации для не-локинговых читателей, а сдвинутый восстановлением счётчик синхронизируется в общий для семьи `txn->dbi_seqs` (семья разделяет один массив, см. `nested_start()`) — хендлы семьи сохраняют валидность: абортивная транзакция умирает на собственном abort, а композиция восстановлений от свежайшего undo-узла к старшему приземляет реестр на конфигурацию переживших предков, чьи хендлы синк общего массива сохраняет валидными; край публикации адресует лишь чужие держатели, импортировавшие счётчик в окне пересоздания, — они получают консервативный `MDBX_BAD_DBI` при следующем обращении (утверждённый владельцем эффект)). Abort вложенной, восстановив слот, синхронизирует `post_seq` ожидающих узлов этого слота в предках семьи с текущим счётчиком (под уже взятым `dbi_lock`): пересоздания потомков не считаются перевыпуском слота, поэтому восстановление в предке после их отката не пропускается — иначе abort предка после abort вложенной со своим пересозданием оставил бы реестр с флагами промежуточного пересоздания при данных, вернувшихся к исходным. Commit делает переключение видимым: при commit вложенной обязательство отката переходит к родителю (узлы списка переносятся, как у undo переименований), при commit базовой — узлы освобождаются. Переключение реестра необходимо сразу при open, а не на коммите: компараторы слота (`env->kvs[].clc`) разделяются курсорами всех транзакций, поэтому чужой хэндл прежнего снимка не может корректно обслуживаться новыми компараторами — отложенное до коммита завершение чужих хэндлов для пересозданного слота невозможно без посохранённых (per-transaction) компараторов; переключение сопровождается новым sequence, и чужие хэндлы отвечают `MDBX_BAD_DBI` при следующем обращении, повторный open по имени с прежними флагами — `MDBX_INCOMPATIBLE` до коммита. Повторное пересоздание той же таблицы в той же семье с ещё иными флагами (`tbl_rebind()`) требует пустой таблицы — непустая отвечает `MDBX_INCOMPATIBLE`; повторный open с текущими флагами пересоздания без `MDBX_CREATE` отвечает `MDBX_SUCCESS`. Маршрутизация различает собственную пересозданную запись семьи от унаследованной из снимка по наличию незакрытого обязательства (`dbi_rebind_tracking_pending()`), поскольку из данных транзакции они неотличимы; open с `MDBX_DB_ACCEDE` на снимке, предшествующем пересозданию, отвечает `MDBX_INCOMPATIBLE` (иначе старое дерево связалось бы с новыми компараторами реестра), с пометкой хэндла «погибшим» — как всякий вызов `dbi_gone()`, цикл пометки идёт от текущего уровня вверх до корня семьи либо до ближайшего уровня, чей хэндл несёт `DBI_FRESH\|DBI_CREAT` (на нём он останавливается): хэндлы достигнутых уровней получают `DBI_OLDEN`, а `dbi_seqs` обнуляется на достигнутом (корневом) уровне. Отказ открытого с прежними флагами действует до коммита пересоздания; в той же пишущей транзакции повторный open с `MDBX_CREATE` честно пересоздаёт таблицу обратно (оговорка в mdbx.h, `mdbx_dbi_open()`). Отсутствие записи в снимке проверяется `tbl_fetch()` без `dbi_gone()` (состояния хэндлов родителей целы, см. лемму failed-open-keeps-env-handle-state). Доказательство: юнит `dbi-handle-lifetime-gh1003` (tests/ut/issues/dbi-handle-lifetime-gh1003.c++) — матрица отказов открытия `failed_open_*` (причины ENOMEM узла undo, висячий курсор, кастомный компаратор → `MDBX_EINVAL`, live-непустая таблица → `MDBX_INCOMPATIBLE`, семья/abort/commit; красные до закрытия класса: `failed_open_comparator_einval_commit_frees_slot`, `failed_open_dangling_cursor_family_created_abort_frees_slot`), `recreate_other_flags_same_txn`, `recreate_other_flags_nested_commit`, `recreate_other_flags_nested_abort` красные на базе до правки (Debug-SIGABRT `dbi_bind`, ложный `MDBX_SUCCESS` без записи, смерть чужого хэндла на abort). Места: `dbi_bind()` и `dbi_rebind()`/`dbi_rebind_tracking_discharge()` (src/dbi.c), `tbl_create()`/`tbl_rebind()` (src/table.c), разрядка — `dbi_update()` (src/dbi.c); reader-side того же края публикации компараторов: `dbi_check()`/`dbi_changed()` (src/dbi.h) на прочих публичных входах и `dbi_cmp_reader_edge()` на публичных `mdbx_cmp()`/`mdbx_dcmp()` (`@anchor:mdbx-cmp-reader-publication-edge`, src/api-misc.c) |
| dropped-table-handle-close-timing | Момент закрытия хэндла при `mdbx_drop()` с `del=true` и при завершениях транзакций ([#1003](https://github.com/Mithril-mine/libmdbx-devel/issues/1003)): таблица, созданная в той же транзакции (`DBI_CREAT`, невидима другим до коммита), теряет хэндл немедленно в `mdbx_drop()` (src/api-dbi.c); иначе — `DBI_SLAIN\|DBI_LINDO`, слот жив, чужие хэндлы обслуживаются их снимками, закрытие решается на завершении транзакции в `dbi_update()` (src/dbi.c): нога commit закрывает `DBI_SLAIN`-слоты только у базовой транзакции (commit вложенной не разряжает ничего — удаление становится видимым лишь на коммите базовой, родитель ещё может откатиться; перенесённые метки закрывают слоты там), нога abort закрывает только `DBI_CREAT`-слоты (abort ничего не ломает: таблица восстановлена, хэндлы нетронуты; пересоздание откатывает переключение реестра узлами `dbi_rebind_tracking_t`, см. лемму dropped-table-recreate-honest-binding). Неудачное честное пересоздание отсутствующей в снимке таблицы (все выходы с ошибкой пути открытия, где источник — удалённая таблица: единая точка — выход `gone:` и ветка `bailout:` `dbi_open_locked()` с формой drop'а, запомненной до сброса ветки скана; `dbi_bind_fail_slain()` — для прямых вызывающих `dbi_bind()`; src/dbi.c) возвращает слоту форму состояния drop'а, так что момент его закрытия не меняется: commit закрывает, abort — только для созданной в семье. `DBI_FRESH` (слот выделен клон-открытием этой транзакции) не препятствие для отложенного закрытия: таблица существовала до транзакции. Доказательство: юнит `dbi-handle-lifetime-gh1003` (tests/ut/issues/dbi-handle-lifetime-gh1003.c++) — ноги `failed_open_*` матрицы отказов и drop_created_in_txn_closes_immediately (A), drop_preexisting_handle_commit_and_abort и drop_preexisting_handle_nested (B), drop_opened_in_txn_handle_commit/abort и drop_opened_in_nested_handle_abort (C), сосед `nested_drop_abort`; до правки ноги C и вложенная нога B были красными (чужой читатель отвечал `MDBX_BAD_DBI` уже на drop/abort вложенной); юнит table-lifecycle-matrix (tests/ut/dbi/table-lifecycle-matrix.c++) пинит фазы вложенного и глубины-2 drop'а до/после outermost commit (ноги `nested_drop_outermost_commit`, `depth2_outermost_commit`, `depth2_abort_discards`) и ответы `mdbx_dbi_close()` по мёртвым хендлам — `MDBX_BAD_DBI` освобождённого слота и повторного close, `MDBX_DANGLING_DBI` после переключения re-create (ноги `dead_handle_freed_reader_answers`, `close_after_recreate_kill`, `close_repeat_and_use_after`). Места: `mdbx_drop()` (src/api-dbi.c), `dbi_update()` (src/dbi.c), контракты — mdbx.h mdbx_drop() |
| table-lifecycle-matrix-completeness | Матрица жизненного цикла таблицы-имени полна: каждая допустимая клетка пространства «состояние слота реестра × класс хендла семьи × отношение снимка × класс наблюдателя × класс действия × разрешение транзакции» закреплена пином, сведена доказанным сокращением или исключена с причиной. Пространство: слот реестра — {never-allocated, valid-named, poison-claimed (транзиент под `dbi_lock`, наблюдателю недоступен — столкновение детектирует `dbi_snap()`), free-released}; хендл семьи — достижимые комбинации битов `dbi_state` (src/internals.h): `LINDO`, `LINDO\|VALID`, `LINDO\|VALID\|DIRTY`, `LINDO\|VALID\|STALE`, `LINDO\|FRESH`, `LINDO\|FRESH\|CREAT`, `LINDO\|FRESH\|CREAT\|DIRTY`, `LINDO\|SLAIN`, `LINDO\|SLAIN\|OLDEN`, `LINDO\|OLDEN`, `LINDO\|SLAIN\|DIRTY` (nested-join), `LINDO\|SLAIN\|CREAT\|FRESH\|DIRTY` (семья после отказного re-create) — каждая возникает правилом из лемм failed-open-keeps-env-handle-state, table-absent-in-snapshot-codes, dropped-table-recreate-honest-binding, dropped-table-handle-close-timing, slain-table-not-resurrected-at-basal-commit; снимок — {present-same, present-stale, absent}; наблюдатель — {R, W, nested(d≥1), parked, failed, family-member}; действия — классы публичной поверхности (open с классами флагов DEFAULTS/CREATE/иные-persistent/ACCEDE/ACCEDE-комбинации, drop-del/drop-empty, rename, sequence чтение/запись, stat, flags(+ex), close, dupsort_depthmask, операции данных, cursor_open/bind, enumerate_tables-оракул, события txn); разрешение — {—, abort, commit с распространением}. Критерий полноты: допустимость отсекается правилами (RO не CREATE/commit; parked/failed — BAD_TXN из одного guard-сайта; FRESH/CREAT только при absent-снимке; семейные биты только в носителе; W не видит stale-инкарнацию; ACCEDE-комбинации — отказ EINVAL; ядро-CORE_DBS вне реестра имён; close поверх модифицирующей транзакции — контрактно не определён), и после закрытия зазоров некартированных клеток нет. Сокращения (каждое доказано кодом/леммой/ногой): name-uniformity, slot-number-uniformity (пин recreate_high_slot_undo_restores), flags-class-uniformity, holder-count-independence (чужие держатели — лемма failed-open-keeps-env-handle-state; девять читателей — absent-open-anomaly-gh0987), open-wrapper-equivalence (open2/ex/ex2, rename2 — тонкие обёртки), data-op-guard-uniformity (get/stat/sequence-чтение/dupsort_depthmask — одна цепочка check_txn→dbi_check→tbl_fetch; flags — шорткат flags_ex), cursor-bind-guard-uniformity, parked-failed-answer-uniformity, ro-refusal-order (drop/rename — check_txn_rw первым; sequence — dbi_check раньше RO-отказа; пины dead_handle_freed_reader_answers, same_flags_recreate_commit_no_stale), data-op-family-equivalence (get_ex/put/del/replace), txn-amend-destroys-reader (аменд завершает читающий txn, хендлы не переживают), drop-empty-neutrality, nested-depth-uniformity (пины recreate_chain_commit_abort_mix, recreate_nested_checkpoint_continues). Исключения: кросс-env (второй env одного файла в процессе — MDBX_BUSY), рестарт окружения, платформенные близнецы 32-бит (компиляция CI), транзиентный poison, контрактно-неопределённая close-ветка (MUST-NOT mdbx_dbi_close). Носители пинов: table-lifecycle-matrix (tests/ut/dbi/table-lifecycle-matrix.c++, 20 ног), dbi-handle-lifetime-gh1003 (36), absent-open-anomaly-gh0987 (6), absent-snapshot-table-codes-gh0630 (6), slain-dirty-basal-commit-gh1023 (3), rename-dbi (1); пересчёт после закрытия зазоров: отказ CREATE в читающей транзакции — пин open_create_read_only_refused, put носителя за переключением — пин carrier_put_follows_recreate_switch, сохранение до-паркового снимка при unpark — документировано в mdbx.h (mdbx_txn_unpark), ветка OUSTED/RESULT_TRUE — за recycler'ом и в матрицу не пинится. Публичный репорт класса — [Mithril-mine/libmdbx#381](https://github.com/Mithril-mine/libmdbx/issues/381) |
| slain-table-not-resurrected-at-basal-commit | Обновление корней таблиц на коммите базовой транзакции (`txn_basal_update_tbl_roots()`, src/txn-basal.c; тот же обход вызывает дефрагментация, src/defrag.c) не пишет записи слоенных слотов: слот с `DBI_SLAIN` пропускается целиком, независимо от прочих меток, включая `DBI_DIRTY` — таблица удалена, и её запись в дереве именованных таблиц не восстанавливается. Сочетание `DBI_SLAIN\|DBI_DIRTY` в родителе законно возникает из цикла распространения состояния при commit вложенной (`txn_nested_join()`, src/txn-nested.c): метка `DBI_DIRTY` родителя (запись в таблицу до вложенного `mdbx_drop`) переживает принесённый слэйн; без пропуска Debug-ассерт `!(txn->dbi_state[i] & DBI_SLAIN)` ронял процесс на коммите родителя, а Release-сборка тем же ходом писала запись обратно (`cursor_put` с `N_TREE`) — «воскрешение» удалённой таблицы пустой записью. Пропуск соблюдает инвариант, а не заглушает ассерт: ассерт `!(DBI_SLAIN)` на ноге записи остаётся (после пропуска для слоенных слотов недостижим и потому всегда истин), а в skip-ветке ассертом закреплено, что `DBI_CREAT` без `DBI_DIRTY` допустим лишь у слоенного слота. Двойники: abort родителя не выполняет обход корней вовсе (таблица восстанавливается целиком, собственная запись родителя умирает с ним); commit вложенной ничего не разряжает (лемма dropped-table-handle-close-timing), а разрядка имени слота `dbi_update()` выполняется на завершении базовой уже после обхода корней — поэтому разрядка меток в `dbi_update()` этот класс не чинит; метки `DBI_CREAT`/`DBI_FRESH` родителя при слэйне безвредны для обхода; ассерт skip-ветки закрепляет: `DBI_CREAT` возможен лишь у слоенного или `DBI_DIRTY`-слота, `DBI_FRESH` ассерт не ограничивает. Доказательство: юнит `slain-dirty-basal-commit-gh1023` (tests/ut/issues/slain-dirty-basal-commit-gh1023.c++), нога nested_drop_commit_outer_commit красная на базе — Debug SIGABRT ассерта `txn_basal_update_tbl_roots`, Release — ложная запись (mdbx_dbi_open отвечает SUCCESS вместо MDBX_NOTFOUND, mdbx_enumerate_tables видит имя); ноги outer-abort и nested-abort зелёные на базе. Места: `txn_basal_update_tbl_roots()` (src/txn-basal.c), `txn_nested_join()` (src/txn-nested.c) |
| L8 | Отказ `dxb_sync_locked()` ⇒ ENV_FATAL_ERROR (исключение — игнорируемый madvise discard EINVAL, `dxb.c` `@anchor:dxb-sync-locked-madvise-einval-ignore`) |

### 7.8 Производительность (проверено оптимальным; негативные результаты — тоже результат)

Branchless-поиск компилируется branchless (дизасм gcc/clang, барьер
`CLEAR_VALUE_PROPAGATION` несущий); sort.h cmov-bsearch быстрее классики на
всех размерах 16..8192; DPL 42-window pivot, txn_write compaction
(error-path-only), oldest-scan early-break + 4-pass bound, cursor
page-walks (формат-ограничены), scan4seq SIMD dispatch, prefault batching,
dense-hist редкость, rkl cost model, comparators (UNALIGNED_OK single
loads), mdbx.h inline layer, C++-обёртки zero-overhead (асс-проверка).

## 8. Известные пробелы (known gaps)

Что этим документом ещё не описано — ведётся по [AGENTS.md](../../AGENTS.md), `@anchor:agents-md-doc-map`:
отсутствие леммы здесь — не свидетельство отсутствия требования. По состоянию
на 2026-12-20 документ не называет — в тексте до заголовка этого раздела, —
ни именем файла без расширения (регистр не важен, дефис и подчёркивание
опускаются, достаточно подстрочного вхождения), ни именем функции,
определённой в этом файле (достаточно вхождения имени с границами слова), — 16 модулей `src/`: `alloy.c`,
`api-gc.c`, `api-get-cached.c`, `api-key-transform.c`,
`api-opts.c`, `api-range-estimate.c`, `chk-report.c`,
`chk-walk.c`, `dml.c`, `histogram.c`,
`logging_and_debug.c`, `page-get.c`, `page-iov.c`,
`page-ops.c`, `txl.c`, `utils.c`.

Часть из них покрыта предметными леммами без имени модуля (`page-iov` —
как «iov-запись»), у остальных инварианты
не сформулированы; какая из двух вещей верна, список не различает. Очередной
фоновый раунд ([skynet/AGENTS-swarm.md](../../skynet/AGENTS-swarm.md),
«The background round») берёт из списка один срез:
называет модуль в лемме, переносит его в каталог §7 с доказательством или
оставляет здесь. Список сокращает и работа, которая разобралась в модуле
([AGENTS.md](../../AGENTS.md), `@anchor:agents-md-interrelations`). Гипотеза без доказательства записывается
сюда как открытый вопрос — с источником; доказанной она становится в §7.
Открытые вопросы: нет. (Натяжение `TO_KEY_EQUAL`/GBR
[#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) разобрано:
`TO_KEY_EQUAL` — вердикт keep с судьбой курсора в контракте `mdbx.h`; промах
GBR на одиночном ключе сведён к `H` — лемма `cursor-seek-exact-miss-hollow`.)
(Вопрос о восстановительной записи `meta_override()` вне WRITEMAP решён:
двухфазный транспорт ей не требуется, доказательство — в лемме `meta-rw-alias`
и в комментарии `meta_override()` в `src/meta.c`.)

Открытый вопрос: вердикты по моделям памяти для литмус-формы края
`coherency_fetch_head()` ([#1085](https://github.com/Mithril-mine/libmdbx-devel/issues/1085)) —
«Sometimes на слабых моделях без ограды, Never с ней и на TSO, где окно
закрывал сам порядок load-load; до ограды окно открыто на слабых моделях» —
сформулированы модельным анализом и записаны здесь, а не в теле леммы
`two-phase-reader-window-model`, до прогона litmus (arm/riscv cats, методология
[#382](https://github.com/Mithril-mine/libmdbx/issues/382)); herd7 локально
недоступен, красной ноги тестом не даёт и TSO-цель.
