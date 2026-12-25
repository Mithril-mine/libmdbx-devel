# Механика курсоров libmdbx — состояния, законы, таблицы переходов

> Канонический документ (русский); английский перевод —
> [cursor-mechanics.en.md](cursor-mechanics.en.md), обновляются одним PR.
> Формат утверждений: «закон → вывод» (помечено «по ЗN»), «измерено CM-…»
> (измеритель `mechanics-measure`) либо «@код» (проверено по исходнику с
> якорем `файл:функция`). Ссылки на места внутри функций — явные якоря кода:
> код-спан из `@anchor:` и сразу слага, тег `/* @anchor: slug */` стоит в коде
> на отдельной строке непосредственно перед местом; сканер `scan_anchors.py`
> проверяет, что каждая ссылка разрешается. Пин исходников:
> якоря сверены на master `7d39719cf` и сверены заново при изменении ветки
> `MDBX_ALLDUPS` — исправление
> ([#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)) — и при
> переходе мест внутри функций на явные якоря, на master `7a9d8ecbb`; якорь
> сверяется заново, когда меняется его файл. Смежные документы: правила R1–R5
> и инварианты PAIR-N6/N7, INV-CC4/CC5 —
> [libmdbx-invariants/cursor-determinism.md](libmdbx-invariants/cursor-determinism.md),
> [libmdbx-invariants/verification-catalog.md](libmdbx-invariants/verification-catalog.md) (цитируются, не
> дублируются); зонный контракт байта состояния — шапка
> [src/cursor.h](../../src/cursor.h). Родственные issues:
> [#301](https://github.com/Mithril-mine/libmdbx-devel/issues/301),
> [#304](https://github.com/Mithril-mine/libmdbx-devel/issues/304),
> [#305](https://github.com/Mithril-mine/libmdbx-devel/issues/305),
> [#313](https://github.com/Mithril-mine/libmdbx-devel/issues/313),
> [#326](https://github.com/Mithril-mine/libmdbx-devel/issues/326),
> [#388](https://github.com/Mithril-mine/libmdbx-devel/issues/388)
> (контракт returned-pair — образец метода),
> [#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503)
> (bunch_delete),
> [#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)
> (put ищет ключ заново после собственного удаления — З9).

## 1. Метод

- **Проба-набор** (всё наблюдаемое состояние выражается через него):
  `eof`, `on_first`, `on_last`, `on_first_dup`, `on_last_dup`,
  `GET_CURRENT` (с data и с `data==NULL` — отдельная проба GCK),
  `NEXT`, `PREV` — каждый на копии `mdbx_cursor_copy()`, чтобы не
  сдвигать курсор под наблюдением.
- **Происхождение утверждений**: «по ЗN» — выведено из закона раздела 3;
  «измерено CM-…» — подтверждено измерителем
  `tests/ut/cursor/mechanics-measure.c++` (строки `CM|`): 34 876 строк в
  пяти golden-фазах (число строк + дайджест замаскированных строк закреплены
  в измерителе — любое изменение поведения ломает golden-тест): get 34 278,
  put_del 346, mc 23, bunch 198,
  put_flags_lifecycle 31; вне дайджестов — только 11 строк заголовка setup
  (окружение и десять таблиц) и одна заметка `put_del` (см. §9). Каждая строка `CM|` проходит через маску
  платформозависимых полей (page size, maxkey, depth, длины значений);
  дайджест проверяется inline в конце каждой фазы — порядок тестов не
  важен (GTEST_SHUFFLE безопасен); скоуп — `ut.cursor` (не heavy): юнит
  исполняется в каждой PR-клетке;
  «@код» — проверено по исходнику с якорем.
- **Пин и платформа**: измерения выполнены на Linux/gcc на пине из шапки;
  контрактная сверка ([cursor-contract.md @
  c26d8d4b](https://github.com/Mithril-mine/libmdbx-devel/blob/c26d8d4b/docs/engineering/cursor-contract.md)) гонялась на Windows+Linux — при переносе вердиктов
  между пинами сверять заново (часть вердиктов контракта на текущем пине
  не воспроизводится — см. §10).
- **Периметр**: механика курсоров при исправных транзакциях. Отказные
  сценарии (ошибка страницы/памяти, `CURSOR_FULL`, broken-txn,
  use-after-free, сбой mid-операции с reset в P — `cursor-nav.c:sibling`)
  — вне контракта (нужна инжекция отказов MDBX_PROBES; контракт
  `MID-1..6`). OUSTED/park — см. §5.18 и §7.

## 2. Носители состояния

Состояние курсора — это ровно следующие поля (всё остальное пользователю
не видно):

| Носитель | Где | Содержание |
|---|---|---|
| `combo_state` | `src/internals.h` (`struct MDBX_cursor`) | одно 32-битное слово = флаговое поле `flags` (`int16_t`; зонный контракт — младший байт, новые флаги только в битах старше 7-го) + `top` (вершина стека, −1 = не позиционирован) + `stash` (спаркованные выше `top` уровни). Отрицательное значение слова = не позиционирован; одна запись в слово сбрасывает курсор (`z_poor_mark`, `z_fresh_mark`) |
| `pg[]`, `ki[]` | там же | стек позиций: страница + индекс на каждом уровне дерева; глубина `CURSOR_STACK_SIZE = 16 + MDBX_WORDBITS/4` (32 на 64-бит; 24 на 32-бит); живой диапазон `0..top+stash` |
| внутренний курсор | `cursor_couple_t.inner` | полный `MDBX_cursor` со своим `combo_state`/стеком + `nested_tree` — ось значений DUPSORT |
| `subcur` | там же | указатель наружного курсора на внутренний; не-NULL ⇔ таблица DUPSORT |
| `signature` | там же | жизненный цикл: `live` / `ready4dispose` (отвязан, годен к reuse) / `wait4eot` (закрыт внутри вложенной транзакции) |
| `backup` | там же | тень-снимок на входе во вложенную транзакцию |
| `txn`, `tree`, `dbi_state`, `clc` | там же | привязка: транзакция, живой заголовок дерева, состояние DBI, компараторы |
| `next` | там же | звено списка `txn->cursors[dbi]` — механика, по которой мутации и структурные события находят курсоры |

Флаговый байт (`src/cursor.h`, `enum cursor_state`; зонный контракт
зафиксирован `STATIC_ASSERT`):

| Бит | Флаг | Смысл |
|---|---|---|
| 0x01 | `z_inner` | это внутренний курсор пары |
| 0x02 | `z_gcu_preparation` | подготовка GC-обновления |
| 0x04 | `z_fresh` | свежий: относительный ход дегенерирует в FIRST/LAST |
| 0x08 | `z_after_delete` | предыдущая операция — удаление; физически стоим на следующей записи; ближайший относительный ход поглощается; снимается позиционированием на запись, включая `FIRST_DUP`/`LAST_DUP` ([issue #713](https://github.com/Mithril-mine/libmdbx-devel/issues/713)) |
| 0x10 | `z_inner_tail_deleted` | внутренний курсор за хвостом значений ключа; повторное удаление — легальный no-op |
| 0x20 | `z_eof_soft` | логический конец, физически на последней записи; позиция читается и CRUD разрешён (зона edge) |
| 0x40 | `z_eof_hard` | логически за концом; вся зона запрещает CRUD: `GET_CURRENT` — `NOTFOUND` из `Xa` и из `Xb`, `put(MDBX_CURRENT)` — `NOTFOUND` (следует за внутренним `GET_CURRENT`), `del` — `MDBX_ENODATA`; ход назад — ре-вход в последнюю запись ([issue #691](https://github.com/Mithril-mine/libmdbx-devel/issues/691); 5.1, 5.12, 5.13) |
| 0x80 | `z_hollow` | позиция не определена (стек может быть тёплым) |

Зоны байта: `0x00–0x07` plain, `0x08–0x3F` edge, `0x40–0x7F` eof,
`0x80…`/`top<0` hollow — см. З1.

Предикаты (все — чистые функции байта и `top`): `is_poor` (`top<0`),
`is_pointed`, `is_hollow` (`flags<0`), `is_eof` (`flags>=z_eof_soft`),
`is_filled` (`flags<z_eof_hard`), `inner_pointed/filled/hollow`,
`inner_tail_deleted`, `be_poor`, `be_filled`, `eof_hard_clear`,
`inner_gone` — `src/cursor.h`.

**Два разных предиката «у курса есть позиция»** (частая путаница —
фиксируем): `is_pointed` = «есть стек» (может быть несвежим: H, Xa, Xb
проходят такую проверку), `is_filled` = «позиция валидна для CRUD».
Массовые операции проверяют по-разному — см. §5.14.

## 3. Законы

**З1 — Зоны.** Байт состояния монотонен: plain (полный доступ) → edge
(позиция читается, CRUD возможен: `z_after_delete`,
`z_inner_tail_deleted`, `z_eof_soft`) → eof (только `z_eof_hard`: чтение,
замещение и удаление запрещены — вся зона `0x40–0x7F`, включая `Xb`
(физически на последней записи; строка `0x40` таблицы состояний, issue
[#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691)) → hollow
(читать нечего).
Зона — грубая классификация fastpath/slowpath, а не решающий исход:
исход операции определяется полным состоянием (байт + `top` + `ki` +
внутренний курсор). Внутри eof-зоны ответы `GET_CURRENT` едины: `NOTFOUND`
из `Xa` и `Xb` (гейт зоны `@anchor:cursor-ops-eof-hard-notfound`, до
[#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) `Xb`
отвечал записью через `@anchor:cursor-ops-get-current-node-read`) и
`NOTFOUND` из `Xv` — гейт внешнего срабатывает раньше спуска к внутреннему
(`@anchor:cursor-ops-nodup-descend-subcur`); `put(MDBX_CURRENT)` следует за
внутренним `GET_CURRENT` и отказывает изо всех трёх (5.12); пара `H`/`P` —
обе hollow — расходится в
`scroll`/`estimate` (гейт `is_pointed`: из `H` ход идёт от несвежей `ki`,
5.14) и в пробах `on_first`/`on_last` (из `H` они читают несвежий стек,
из `P` — всегда TRUE, 4). Шапка `src/cursor.h` описывает те же зоны
([#677](https://github.com/Mithril-mine/libmdbx-devel/issues/677)).

**З2 — EOF логичен, позиция физична.** eof-состояния не стирают позицию:
`z_eof_soft` — физически на последней записи; `z_eof_hard` — физически за
последней (`ki==numkeys`) либо на ней. Ход назад из hard — ре-вход в
последнюю запись; ход вперёд из eof — `MDBX_NOTFOUND` без движения.
Любой ход назад из читаемого eof-soft парка `E` (`MDBX_PREV`,
`MDBX_PREV_DUP`, `MDBX_PREV_NODUP`, `MDBX_PREV_MULTIPLE`) снимает парк до
попытки хода, при любом ответе — успехе или промахе: при успехе курсор
читаем на записи, куда пришёл ход (be_filled() на новом месте снимает те
же биты сам), при промахе — остается на той же записи без метки
(`eof_soft_park_cancel()` позицию не меняет), `mdbx_cursor_eof()` отвечает
«данные доступны», а следующий `NEXT` выдает следующий элемент
(`eof_soft_park_cancel`, `@anchor:cursor-step-eof-soft-backward-miss`;
issue [#967](https://github.com/Mithril-mine/libmdbx-devel/issues/967)) —
уцелевший `z_eof_soft` иначе отправлял бы `NEXT` в ранний возврат конца
данных. `z_eof_hard` после неуспешного хода сбрасывают только ноги `NEXT`/`NEXT_DUP`/
`NEXT_NODUP` в `cursor_ops()` (`eof_hard_clear`,
`@anchor:cursor-seek-eof-hard-downgrade`), ходы `scan`/`scan_from`
(`api-cursor.c:scan_continue`) и неудачный шаг действий
`*_AFTER_EXCLUDING` (`api-cursor.c:mdbx_cursor_bunch_delete`). Остальные
шаги вперёд — сырые и маркер не снимают: `NEXT_MULTIPLE`, внутренний промах
`SET_LOWERBOUND`/`SET_UPPERBOUND`, `TO_KEY_GREATER_THAN`
(`@anchor:cursor-ops-to-key-greater-raw-next`), `TO_PAIR_*_GREATER_*`
(`@anchor:cursor-ops-pair-greater-outer-next`), `TO_EXACT_KEY_VALUE_GREATER_THAN`;
исчерпание в них оставляет `Xb`, а не `E`. **Исключение-подтверждение**:
фиксация `SET_UPPERBOUND` (`cursor-seek.c:cursor_ops`) выполняет сырой
`cursor_step` без `eof_hard_clear`, поэтому исчерпание в ней оставляет
`Xb`, а не `E` (измерено, @код).

**З3 — Относительный ход = один шаг.** `NEXT*`/`PREV*` перемещают ровно на
одну позицию соответствующей оси. `z_after_delete` поглощает ближайший
относительный ход (физическая позиция уже следующая), но поглощаемый ход —
только внешний `NEXT`/`NEXT_NODUP`: `NEXT_DUP` и `PREV_DUP` из
`z_after_delete` и из eof-состояний с `z_eof_hard` отвечают `MDBX_NOTFOUND`
сразу: внутренний курсор шагает при plain-байте внешнего, а назад — ещё и
из читаемого eof-soft парка `E` (только `z_eof_soft`, внутренний наведён)
для `PREV`/`PREV_DUP` (З4, @код `cursor-nav.c:cursor_step`,
`@anchor:cursor-step-eof-soft-inner-turn`); `PREV` — обычный шаг назад. Поглощает и
`GET_CURRENT`: он исполняет шаг `NEXT_NODUP`/`NEXT` вместо чтения и снимает
`z_after_delete`/`z_inner_tail_deleted`, поэтому из `D` он отвечает
запись и переводит курсор в `R` (измерено: после удаления `GET_CURRENT`
затем `NEXT` возвращают запись через одну) (5.1). `z_fresh`
дегенерирует в FIRST (вперёд) / LAST (назад). Дискриминатор отказа
относительного хода: poor с `z_after_delete` → `NOTFOUND`; poor/hollow
без него → `MDBX_ENODATA`. **Асимметрия**: деградация из `N` действует
для `NEXT_DUP`/`PREV_DUP` и одиночных `NEXT`/`PREV`, но НЕ для
`FIRST_DUP`/`LAST_DUP` (из `N` — `ENODATA`; измерено и @код
`cursor-seek.c:cursor_ops`).

**З4 — Пара outer+inner.** В DUPSORT-паре относительный ход идёт сначала
по внутреннему курсору (значения текущего ключа) — при plain-байте внешнего
или назад из читаемого eof-soft парка `E` (только `z_eof_soft`, внутренний
наведён; @код `@anchor:cursor-step-eof-soft-inner-turn`): из краевого
состояния или eof-состояния с `z_eof_hard` шаг `*_DUP` отвечает
`MDBX_NOTFOUND` сразу (@код `cursor-nav.c:cursor_step`). Исчерпание
внутреннего означает переход к соседнему ключу для `NEXT`/`PREV` и границу
дупсета (`MDBX_NOTFOUND`) для `*_DUP`. Состояния оси значений `V*` — проекция
внутреннего курсора (`nested_tree`: под-страница или поддерево,
`cursor_dupsort_setup`).

**З5 — Мутации помечают, не двигают.** Вставка сдвигает `ki` на +1 у
курсоров с `ki ≥` точки вставки (курсор на самой точке сохраняет запись,
сдвигающуюся вниз; replace-вставка не сдвигает никого).
Удаление: стоявший на удалённом узле получает `z_after_delete` и сброс
inner; стоящий правее — `ki−=1`. Массовые удаления (`delete_range`,
`bunch_delete`) подчиняются тому же: выжившие помечаются/сдвигаются,
ничего не перемещается. Чужой неудачный вызов (ошибка аргументов,
`MAP_FULL`) позиций не меняет. Иных перемещений чужих позиций нет —
кроме перечисленных ниже, где мутация действительно переезжает/переклассифицирует
чужую позицию: чужое удаление последней записи переводит hollow-курсор
`H` с тёплым стеком в за-конечный `Xb`/`Xv` — как и курсор-удалятель
(`cursor_sibling_right` парковки, `@anchor:cursor-del-inner-past-end`;
измерено: на plain-таблице `GET_CURRENT` отвечала новую последнюю запись,
на DUPSORT-мультиключе — `ENODATA`; с
[#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) оба чтения
отвечают `NOTFOUND` — гейт eof-зоны); удаление переезжает чужие курсоры
на следующую страницу дерева (`cursor_sibling_right`, тот же цикл);
конверсия одиночного значения в дупсет сбрасывает внутренние позиции
чужих курсоров на узле ключа (@код `cursor-mut.c`, цикл канонизации
вставки); вырез (`delete_range`/`bunch_delete`) заново спускает
курсоры внутри диапазона (`tree-cutoff.c`, §6).

**З6 — Канонизация past-the-tail.** `ki==numkeys` легален в едином
eof-состоянии `z_eof_soft|z_eof_hard` (±`z_after_delete`
±`z_inner_tail_deleted`) и в hollow `H` после промаха точного поиска за
концом — `target_not_found` сохраняет тёплый стек с `ki==numkeys`
(`@anchor:cursor-seek-target-not-found-hollow`, @код
`cursor-seek.c:cursor_ops`); иначе позиция немедленно канонизируется:
`cursor_sibling_right` (шаг к следующей записи) или то же единое
eof-состояние.

**З7 — Структурные события переписывают стеки целиком.** Расщепление
корня поднимает стек каждого курсора на уровень сдвигом всего
`top+stash` («не доверяя сохранённой высоте»); collapse корня опускает
(`top−=1`, `top<0` → poor); merge переносит курсор с уходящей страницы
(`ki+=dst_nkeys`, родительский слот от merge-курсора) и уменьшает `ki`
правым соседям; node_move переносит курсор, стоящий ровно на переносимом
узле. Коррекции — инлайн-циклы по `txn->cursors[dbi]`, но фильтр у каждого
события свой, а не общий `is_related`: расщепление берёт `is_pointed` и
корректирует и hollow-курсоры с тёплым стеком (`page-split.c:page_split`),
опустошение корня — `!is_poor` (уже poor `N`/`P` сохраняют свои флаги,
`tree-ops.c:tree_rebalance`), канонизация удаления — `is_related_include`
и фильтр «уровень+страница», который переписывает и курсор-удалятель
(@код `cursor-mut.c:cursor_del`); `stash` паркует уровни на время
структурной работы (`cursor_enroot`/`cursor_undo_enroot`).

**З8 — Курсор переживает транзакцию.** В конце транзакции объект курсора
не уничтожается: он отвязывается и приводится в poor («kept cursors»),
возобновляется `mdbx_cursor_renew`/`bind`. Вход во вложенную транзакцию:
ленивая тень-снимок всех полей (`cursor_shadow`); commit потомка
сохраняет позицию, полученную в нём, и возвращает только привязку к
родителю; abort — и неудачный commit потомка (`MDBX_TXN_ERROR`) —
восстанавливает снимок целиком (`cursor_eot`, @код
`@anchor:cursor-setup-nested-restore-shadow`).

**З9 — После собственного удаления put ищет ключ заново.** Когда put перед
вставкой удаляет — ветки `MDBX_CURRENT` (несколько значений под ключом; или одно
значение, оставшееся в sub-page или в sub-tree, при другом размере нового
значения; значение, не влезающее в узел; пачка `MDBX_MULTIPLE`; @код
`@anchor:cursor-put-multiple-leg`, `@anchor:cursor-put-current-replace-values`,
`@anchor:cursor-put-current-oversize-node-del`: только текущее значение либо узел ключа со всеми его
значениями), ветка `MDBX_ALLDUPS` (@код `@anchor:cursor-put-alldups-replace-values`: узел ключа со
всеми его значениями) и самостоятельное удаление в `mdbx_put()` с `MDBX_CURRENT`
на многозначном ключе (@код `@anchor:api-put-current-alldups-decode`: поиск оставлен
`cursor_put()`) — ключ ищется заново: позиция, оставленная удалением, не
является местом вставки. После удаления курсор стоит на следующей записи с
`z_after_delete` либо за концом своего листа (З3, З6), и вставка туда клала
ключ, последний в таблице, перед предыдущей записью, а ключ, последний на листе,
— в лист справа, где его больше не находил поиск
([#688](https://github.com/Mithril-mine/libmdbx-devel/issues/688)). Поиск
оставляет курсор между соседями — то место, куда вставляет обычный upsert. Отказ
этого поиска — отказный сценарий, он вне периметра §1; здесь он описан по коду,
как исключение, потому что значения уже удалены: ветка `MDBX_ALLDUPS` ставит
`MDBX_TXN_ERROR` у своего отказного возврата (@код `@anchor:cursor-put-dupsort-deletion-txn-error`), а
ветки `MDBX_CURRENT` и самостоятельное удаление в `mdbx_put()` возвращают ошибку
общего поиска как есть (@код `@anchor:cursor-put-current-deletion-no-spoil`): плохая страница уже
испортила транзакцию там, где возникла (@код `@anchor:page-get-leaf-txn-error`), лист неверного
типа — нет (`check_leaf_type`, @код `@anchor:cursor-seek-leaf-type-check`). Различие между
ветками — известное расхождение, а не контракт: портить ли транзакцию и в двух
других местах — открытое решение владельца. Ветку `MDBX_ALLDUPS` закрепляет юнит
`alldups-single-value-gh0688`.

## 4. Состояния, видимые через API

Состояния определяются **пробой-сигнатурой** (раздел 1) — это их
единственное API-видимое определение; внутренняя кодировка указана для
реализации.

| Код | Проба-сигнатура | Внутренне | Как возникает |
|---|---|---|---|
| `U` | все пробы отказывают: `mdbx_cursor_copy` → `EINVAL`, операции → `EINVAL` | unbound (`ready4dispose`) | `create` до bind; **после конца транзакции** (kept); после OUSTED-сброса — пробами не различаются (сверено с контрактом) |
| `N` | `eof=T`, GC=`ENODATA`, NEXT и PREV — записи | `z_fresh` | bind/reset (`create` даёт `U` — несвязанный `ready4dispose`, @код `api-cursor.c:mdbx_cursor_create`) |
| `P` | `eof=T`, все три `ENODATA`, first=last=T | poor | после drop/defrag/ошибок; опустошение удалением даёт `D0` (poor + `z_after_delete` — младшие биты `be_poor` сохраняет, и `D` поверх `drop` читается как `D0`); на одностраничном дереве пробами не отличим от H, только пока стоп поиска `H` лежит на `ki==0` (см. «Ограничения проб-набора») |
| `H` | `eof=T`, GC=`ENODATA`, NEXT=`ENODATA`, PREV=`ENODATA` | `z_hollow`, стек тёплый | промах точного поиска по ключу (SET/SET_KEY/GET_BOTH/GET_BOTH_RANGE, в том числе по значению на одиночном ключе — 5.3) и по паре (`TO_EXACT_KEY_VALUE_*` при отсутствии ключа); промах `SEEK_AND_GET_MULTIPLE` (ее seek — `MDBX_SET`, @код `cursor-seek.c:cursor_ops`) |
| `R` | `eof=F`, GC=запись | plain/edge | успешное позиционирование |
| `E` | `eof=T`, GC=запись, NEXT=`NOTFOUND`, PREV≠GC | `z_eof_soft` | пользовательский ход вперёд от последней записи с промахом (парк `cursor_sibling_right()`, `eof_hard_clear` сработал; `NEXT_NODUP` — внутренний сохраняет выданное значение); нога eof в `cursor_bring()` на последней записи (`!tend2first`) — `MDBX_LAST` на plain-узле и `put(APPEND)` с равным ключом (три происхождения леммы `eof-soft-park-backward-miss-cancels`) |
| `Xa` | `eof=T`, GC=`NOTFOUND`, GCK=`NOTFOUND`, NEXT=`NOTFOUND`, PREV=запись | `z_eof_soft|z_eof_hard`, `ki==numkeys` | промах за концом, **любой путь поиска** (`@anchor:cursor-seek-eof-right-edge`, `@anchor:cursor-seek-miss-past-end-slot`) |
| `Xb` | `eof=T`, GC=`NOTFOUND`, GCK=`NOTFOUND`, NEXT=`NOTFOUND`, PREV==PREV(`Xa`) — запись | те же флаги, `ki==numkeys−1` | сырые-шаговые исключения (фиксация UB; сырой следующий шаг `TO_KEY_GREATER` — на plain, на DUPSORT-мультиключе он оставляет eof-гибрид с мёртвым внутренним — описан в 5.9, одиночное значение на последнем ключе не измерено; tree+sibling-промах паркует `Xa` с seek-нормализации), служебный шаг UB/scan, удаление последней записи; с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) пробами неотличим от `Xa` — различие только в происхождении и `ki` |
| `Xv` | `eof=T`, GC=`NOTFOUND`, NEXT=`NOTFOUND`, PREV=запись, `on_*_dup=T` | как `Xb` + внутренний сброшен (`inner_gone`) | сырые-шаговые гибриды DUPSORT-пары путём со сбросом inner (из N/P; удаление последнего ключа); GC отвечает `NOTFOUND` гейтом внешнего |
| `D` | `eof=F`, GC=запись, NEXT==GC | `z_after_delete` | удаление текущей записи (позиция на следующей) |
| `D0` | как N, NEXT/PREV=`NOTFOUND` | poor + `z_after_delete` | удаление, опустошившее таблицу |

Ось значений (DUPSORT, суффикс к `R`/`E`/`D`/`Xb`): `Vs` — единственное
значение; `V1` — первое; `Vm` — среднее; `Vn` — последнее; `Vd` —
позиция на следующем значении после удаления; `Vt` —
`z_inner_tail_deleted` (за хвостом значений; повторный del — no-op);
`Vx` — единое past-the-tail внутреннего после промаха EQUAL среди
мультизначений.

**Ограничения проб-набора** (зафиксировано, сверено с контрактом M-3/M-4):
пары `P`/`H` и `N`/`D0` (на пустой) пробами не различаются — документ
именует их `P-or-H` и `N-or-D0`. `P-or-H` неразличимы, пока стоп поиска `H`
лежит на `ki==0` (на одностраничном дереве — промах ниже единственного
ключа); промах за концом оставляет `H` с `ki==numkeys`, и проба
`on_first` отвечает `FALSE` (измерено) — пара различима. `E` и
«`R` на последней записи» пробой `eof` различаются (`TRUE`/`FALSE`,
@код `api-cursor.c:mdbx_cursor_eof`), а `NEXT` — нет: из обоих он
отвечает `MDBX_NOTFOUND`. `N`/`D0` на пустой таблице неразличимы
(NEXT/PREV=`NOTFOUND` в обоих).
**Дополнительная проба GCK** (`GET_CURRENT` с `data==NULL`): до
[#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) она
отделяла `Xa` (`NOTFOUND`) от `Xb`/`Xv` (оба возвращали последний ключ, @код
`@anchor:cursor-ops-get-current-node-read`), а `Xb`/`Xv` различались пробой
GC (запись против `ENODATA`); с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691)
гейт eof-зоны отвечает до чтения ключа, все три отвечают `NOTFOUND` и
пробами не различаются — `Xa`/`Xb` различаются только происхождением и
`ki`. Гибрид `Xb.Vx` (внешний eof-парк + внутренний в past-the-tail) тоже
отвечает `NOTFOUND` из обоих проб. Ещё одна неразличимая пробами пара —
`Vx`/`Vt` на последнем ключе.

## 5. Таблицы переходов по семействам

Каждая таблица исчерпывает матрицу «предсостояние × аргумент» — ячейки,
выводимые законами, помечены «(ЗN)»; не-выводимые stated явно с
якорем/измерением. Полные измеренные матрицы — в логе
`mechanics-measure` (`CM|op=…`), 0 unmatched.

### 5.1 `GET_CURRENT`

| Предсостояние | Исход |
|---|---|
| `R`, `E` (±V*) | запись текущей позиции, состояние без изменений (З1: позиция читается) |
| `D` (±V*) | запись (физически следующую) и **состояние становится `R`**: шаг поглощения `NEXT_NODUP`/`NEXT_DUP` исполняется и снимает `z_after_delete` (измерено: после удаления `GET_CURRENT` затем `NEXT` возвращают запись через одну) |
| `H`, `P`, `N`, `D0` | `MDBX_ENODATA` (З1: hollow) |
| `Xa`, `Xb` | `MDBX_NOTFOUND` — гейт eof-зоны (@код `@anchor:cursor-ops-eof-hard-notfound`; до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) `Xb` — `ki==numkeys−1` — отвечал записью) |
| `Xv` | `MDBX_NOTFOUND` — тот же гейт внешнего срабатывает раньше спуска к внутреннему; до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) — `MDBX_ENODATA` от сброшенного внутреннего (@код `@anchor:cursor-ops-nodup-descend-subcur`) |
| `Vx` | `MDBX_NOTFOUND` — позиция за хвостом значений, шага нет |
| `Vt` | шаг к следующей записи (поглощение хвоста): на ключе, который не последний — `MDBX_SUCCESS` на первом значении соседнего ключа; на последнем ключе — `MDBX_NOTFOUND`, причём `z_eof_hard` остаётся установленным и последующий `del` отвечает `MDBX_ENODATA` (измерено) |
| `data==NULL` | `NOTFOUND` из `Xa`/`Xb`/`Xv` — тот же гейт зоны, до чтения ключа; `ENODATA` из `H` (@код `@anchor:cursor-ops-eof-hard-notfound`) |

### 5.2 Абсолютный поиск: `SET`, `SET_KEY`, `SET_RANGE`

| Ситуация | Исход | |
|---|---|---|
| ключ найден | `MDBX_SUCCESS`, состояние `R` (±V*: на первом/заданном значении) | З2 |
| точный промах (ключа нет, есть больший) | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`: позиция на большем, `SUCCESS` | З2/З6 |
| промах за концом, **якорь на правом листе** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xa`** (быстрый путь `ki==numkeys`, @код `@anchor:cursor-seek-eof-right-edge`) | З2, З6 |
| промах за концом, **без якоря или якорь на другом листе** | `SET`/`SET_KEY`: `NOTFOUND`, `H`; `SET_RANGE`/LB/UB: `NOTFOUND`, **`Xa`** — тот же слот, что и у быстрого пути (дерево+sibling_right, поиск нормализует `ki==numkeys`, @код `@anchor:cursor-seek-inexact-leaf-sibling` + `@anchor:cursor-seek-miss-past-end-slot` + `cursor-nav.c:cursor_sibling_right`); сброс inner на DUPSORT внутренний не меняет внешнего слота (измерено: `GET_CURRENT`=`NOTFOUND` на plain/DUPSORT/DUPFIXED) | З2, З6 |
| пустая таблица | `NOTFOUND`; **состояние без изменений** (`N` остаётся `N`, `D0` остаётся `D0` — измерено; из иных poor — poor) | З1 |
| `key==NULL` | `MDBX_EINVAL`, состояние без изменений | З1 |
| `key>maxkey`, таблица с ключами переменной длины | ключ ищется как отсутствующий → исходы «промаха» выше (`NOTFOUND`+H/Xa; измерено, @код `cogs.h:check_key` — `BAD_VALSIZE` только при `lmin==lmax`) | З1 |
| `key>maxkey`, fixed-size ключи (`INTEGERKEY`) | `MDBX_BAD_VALSIZE`, состояние без изменений — проверка до касания курсора; контракт допускает ключ длины 4 или 8 (`uint32_t`/`uint64_t`), всякая иная длина — `BAD_VALSIZE` (@код `cogs.h:check_key`, `cursor-seek.c:cursor_ops`; измерено: `sizeof(size_t)`-ключи и `key_too_long` (`maxkey+1`), состояние `N` остаётся `N`) | З1 |

<!-- @anchor: cursor-both-family-tables -->
### 5.3 `GET_BOTH`, `GET_BOTH_RANGE` (только DUPSORT)

| Ситуация | Исход |
|---|---|
| пара найдена | `SUCCESS`, `R` на заданном значении (GBR — на первом ≥ заданного; @код `@anchor:cursor-seek-dupsort-range-leg`) |
| значение ниже единственного (GBR): одиночный ключ | `SUCCESS` на единственном значении — оно и есть первое ≥ искомого (@код `@anchor:cursor-seek-single-value-compare-leg`) |
| ключ есть, значения нет (GBR) | `SUCCESS` на первом > заданного либо `NOTFOUND` (за хвостом дупсета) |
| мультиключ, пара/значение не найдены | `NOTFOUND`, `H` |
| ключ есть, значение не найдено (GBR): одиночный ключ | `NOTFOUND`, `H` — та же нормализация в hollow, что у мультиключа и `GET_BOTH`, со всякого предсостояния (контракт [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674); @код `@anchor:cursor-seek-single-value-compare-leg` + `@anchor:cursor-seek-target-not-found-hollow`) |
| пара/ключ не найдены (GB) | `NOTFOUND`, `H` |
| не-DUPSORT таблица | `MDBX_INCOMPATIBLE` (@код `@anchor:cursor-ops-multival-args-checks`) |
| `data==NULL` | `EINVAL` (@код `@anchor:cursor-ops-multival-args-checks`) |
| `data>lmax` значения (GBR) | `MDBX_BAD_VALSIZE` (@код `@anchor:cursor-seek-dupsort-badvalsize`) |
| значение вне `lmin..lmax` дупсета на мультиключе (GB/GBR; DUPFIXED/INTEGERDUP) | `MDBX_BAD_VALSIZE`; пара согласована: из `N` — внутренний сброшен, `GET_CURRENT`=`ENODATA`; из `R` (±V*) внешний остаётся на искомом ключе (в том числе перейдя с другого ключа): `GET_CURRENT` отвечает первое значение дупсета-подстраницы (внутренний перепозиционирован setup'ом), для дупсета-поддерева (`N_DUP|N_TREE`) внутренний остаётся свежим и `GET_CURRENT` отвечает `MDBX_ENODATA`; всякая иная ошибка этих выходов (и того же контура настройки пары в `cursor_bring()`) оставляет пару целиком poor — `GET_CURRENT`=`ENODATA` (@код `@anchor:cursor-seek-dup-err-pair-normalize`; до исправления [#917](https://github.com/Mithril-mine/libmdbx-devel/issues/917) из `N` для дупсета-подстраницы оставался «полый внешний + позиционированный внутренний» — срабатывал ассерт `is_hollow()`, а иные ошибки оставляли позиционированный внешний — poor-проверка `cursor_ops()`; закрепляет юнит `dupset-miss-inner-cursor-gh0917`) |

### 5.4 `FIRST`, `LAST`

| Ситуация | Исход |
|---|---|
| таблица пуста | `NOTFOUND`, poor (З1; @код `@anchor:tree-search-empty-root-notfound`) |
| иначе | `SUCCESS`, `R`·V-первое/последнее; `LAST` оставляет метку eof-читаемости (`E` при bringing с eof — З2; @код `cursor-nav.c:cursor_brim`) только когда узел последнего ключа plain; на DUPSORT-узле с дупсетом (N_DUP, даже из одного значения) `LAST` даёт `R.Vn` с eof=`FALSE` (измерено); любые предсостояния перезаписываются |
| `E`+`LAST` | остаётся `E` |

### 5.5 Относительные: `NEXT`, `NEXT_DUP`, `NEXT_NODUP`, `PREV`, `PREV_DUP`, `PREV_NODUP`

| Предсостояние | Вперёд (NEXT*) | Назад (PREV*) |
|---|---|---|
| `N` (`z_fresh`) | деградация в FIRST (З3); `NEXT_DUP` деградирует тоже (измерено) | деградация в LAST (З3); `PREV_DUP` — тоже |
| `P`/`H` без `z_after_delete` | `ENODATA` (З3) | `ENODATA` (З3) |
| `D` (есть позиция, `z_after_delete`) | `SUCCESS` — возвращает ту же физически-следующую запись (поглощение З3; `mdbx_cursor_del()`); `NEXT_DUP` — `MDBX_NOTFOUND` сразу (внутренний сброшен, З4) | `PREV`/`PREV_NODUP` — ход назад от позиции; `PREV_DUP` — `MDBX_NOTFOUND` без движения (З4) |
| `D0` (poor+after_delete) | `NOTFOUND` (поглощение на poor, З3); состояние становится plain-poor, и следующий шаг отвечает `MDBX_ENODATA` (измерено) | `NOTFOUND` (тот же расход поглощения) |
| `E`/`Xa`/`Xb`/`Xv` (eof) | `NOTFOUND` без движения (З2); `*_DUP` — `MDBX_NOTFOUND` сразу (З4); из `Xb` ход канонизирует состояние в читаемый eof-soft `E` на той же последней записи (`eof_hard_clear` при `ki` внутри страницы, @код `@anchor:cursor-seek-eof-hard-downgrade`; измерено), из `Xa`/`Xv` — состояние без изменений | из `E` на DUPSORT с наведённым внутренним `PREV` идёт по закону строки `R` (предыдущее значение того же ключа, с первого — предыдущий ключ), `PREV_DUP` — предыдущее значение того же ключа, с первого — `MDBX_NOTFOUND`, причём любой ход назад из `E` снимает парк до попытки, при любом ответе: при успехе курсор на записи, куда пришёл ход, при промахе — на той же без метки, eof=`FALSE`, следующий `NEXT` выдает следующий элемент (@код `@anchor:cursor-step-eof-soft-backward-miss`; З2); plain-`E`: PREV → предпоследняя, его промах на левом крае (таблица из одной записи) снимает метку так же, `PREV_DUP` без наведённого внутреннего — `MDBX_NOTFOUND` сразу со снятым парком; `Xb`, `Xv`: PREV → последняя запись (ре-вход), `PREV_DUP` — `MDBX_NOTFOUND` сразу (З4), состояние без изменений; `Xa`: ре-вход в последнюю (З2) |
| `R` (±V*) | следующая позиция оси: SUCCESS; конец оси → `NOTFOUND` + eof-состояние (З2, З4) | предыдущая позиция оси; из первой → `NOTFOUND` с сохранением позиции |
| `*_DUP` на границе дупсета | `NOTFOUND` (З4) | симметрично (З4) |

После пользовательских ходов вперёд `z_eof_hard` сбрасывается при `ki`
внутри страницы (З2). Любой ход назад из читаемого eof-soft парка `E`
снимает парк до попытки хода, при любом ответе — при успехе курсор читаем
на записи, куда пришёл ход, при промахе — на той же без метки
(З2, `@anchor:cursor-step-eof-soft-backward-miss`;
[#967](https://github.com/Mithril-mine/libmdbx-devel/issues/967)).
`NEXT_NODUP`/`PREV_NODUP` игнорируют внутренний
курсор (З4).

### 5.6 `FIRST_DUP`, `LAST_DUP` (DUPSORT)

Требуют `data!=NULL` (`EINVAL`). Не-заполненный курсор → `ENODATA`
(измерено: из `H`/`N`/`Xa`/`Xv` — `ENODATA`; из `R.V*` — переход к
первому/последнему значению, `SUCCESS`). **Из `N` деградации в
FIRST/LAST нет** — асимметрия с З3 для `NEXT_DUP` (зафиксировано как
измеренный факт; @код `cursor-seek.c:cursor_ops`). Успешное
позиционирование снимает `z_after_delete` pending-delete состояния
(раньше флаг сохранялся, и `GET_CURRENT` возвращал первое значение
ключа, а `PREV_DUP`/`NEXT_DUP` — `MDBX_NOTFOUND`
([#713](https://github.com/Mithril-mine/libmdbx-devel/issues/713);
измерено).

### 5.7 `GET_MULTIPLE`, `NEXT_MULTIPLE`, `PREV_MULTIPLE`, `SEEK_AND_GET_MULTIPLE`

Только `MDBX_DUPFIXED`-таблицы, иначе `MDBX_INCOMPATIBLE`. `GET_MULTIPLE`
возвращает страницу значений целиком (`data` = массив), курсор встаёт на
последний элемент пакета; не-заполненный → `ENODATA`.
`NEXT_MULTIPLE` = шаг `NEXT_DUP` + пакет; **из `N` деградирует в FIRST
(З3) и возвращает первый пакет** (@код `cursor-seek.c:cursor_ops`;
измерено на `dupfix_small`-таблице измерителя; исчерпание первого ключа
с одним значением закрепляет юнит `next-multiple-fresh-gh0687`).
`PREV_MULTIPLE` — шаг к предыдущей dupfix-странице. Из читаемого
eof-soft парка `E` снимает парк до попытки, при любом ответе
(`@anchor:cursor-get-prev-multiple-eof-soft-cancel`; З2): проверки
`EINVAL`/`INCOMPATIBLE` стоят до гейта и метку не трогают, входной отказ
`ENODATA` — сразу после него.
`SEEK_AND_GET_MULTIPLE` = `SET` + пакет (`key` обязателен); **seek
выполняется ДО проверок `data`/DUPFIXED** — `EINVAL`/`INCOMPATIBLE`
оставляет курсор на найденном ключе, а не в предсостоянии (torn-state,
измерено). Пустой `data->iov_len` → `BAD_VALSIZE` — только для
`mdbx_cursor_put(MDBX_MULTIPLE)` (`cursor_check_multiple`,
`@anchor:cursor-check-multiple-flags`); у ног `get` такой проверки нет.

### 5.8 `SET_LOWERBOUND`, `SET_UPPERBOUND`

`SET_LOWERBOUND`: позиция на первой паре ≥ заданной; точное совпадение →
`SUCCESS`, иначе — позиция на следующей паре и `MDBX_RESULT_TRUE` (З2
плюс уточнение кода). `data == NULL` → `MDBX_EINVAL`
(@код `cursor-seek.c:cursor_ops`); при `data->iov_base == NULL` поиск по
значению пропускается (семантика LOWERBOUND), и точное совпадение ключа
отвечает `MDBX_RESULT_TRUE`, а не `SUCCESS` (измерено). Промах за концом →
`MDBX_NOTFOUND` — никогда `MDBX_RESULT_TRUE`; состояние — **`Xa`** для обоих путей
(быстрый путь и дерево+sibling_right).
Внутренний промах значения на **последнем мультиключе** — четвёртый
за-конечный исход: сырой `outer_next` парковкивает внешний `Xb` при
внутреннем, оставленном своим промахом за хвостом; пара читается как
`Xa` — с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691)
гейт eof-зоны отвечает раньше спуска к внутреннему: `GET_CURRENT` и GCK
отвечают `MDBX_NOTFOUND`, `del` — `MDBX_ENODATA` (измерено).

`SET_UPPERBOUND`: первая пара > заданной; найдена (не последняя) →
`SUCCESS`, `R`. Совпадение с последней записью → `NOTFOUND` + **`Xb`**:
фиксация UB делает сырой `outer_next` без `eof_hard_clear` — служебный шаг
не эквивалентен пользовательскому NEXT (З2-исключение; @код
`@anchor:cursor-ops-upperbound-fixups` против `@anchor:cursor-seek-eof-hard-downgrade`; измерено: `hit_last` → `Xb`).
**Поиск за концом** (нет пары > заданной вообще) → `NOTFOUND` + состояние
seek-а — **`Xa`** для обоих путей, как в 5.2 (измерено: `miss_high`
→ `Xa`).

### 5.9 `TO_KEY_*` — безусловное позиционирование по ключу

Никогда не ошибка на отсутствующем ключе: курсор встаёт на ближайший
ключ, удовлетворяющий границе; `NOTFOUND` — только если границу
удовлетворяет ни один ключ.

| Байт | found==key | seek дал больший | seek NOTFOUND |
|---|---|---|---|
| LESSER_THAN | `PREV_NODUP` | `PREV_NODUP` | `PREV_NODUP` |
| LESSER_OR_EQUAL | стоит | `PREV_NODUP` | `PREV_NODUP` |
| EQUAL | стоит | `NOTFOUND`; курсор **остаётся `R` на большем ключе** (@код `@anchor:cursor-ops-to-key-equal-notfound`) | `NOTFOUND` |
| GREATER_OR_EQUAL | стоит | стоит (SUCCESS) | стоит |
| GREATER_THAN | `NEXT_NODUP` | стоит (`SUCCESS`) | стоит |

На **пустой** таблице: `EQUAL`/`GREATER_OR_EQUAL`/`GREATER_THAN` →
`NOTFOUND` всегда; `LESSER_THAN`/`LESSER_OR_EQUAL` → `NOTFOUND` из `N`
(деградация) и из `D0` (поглощение хода на poor, З3; после него курсор —
plain poor, и следующий шаг отвечает `ENODATA` — измерено), `ENODATA` из
plain-poor без `z_fresh`/`z_after_delete` (@код `@anchor:cursor-ops-nodup-outer-steps` +
`@anchor:cursor-step-after-delete-notfound`). Точное попадание
`LESSER_THAN` в **первую** запись: `PREV_NODUP` за начало → `NOTFOUND`,
курсор остаётся читаемым на первой записи (З3/5.5). Точное попадание GREATER_THAN в последнюю запись →
`NEXT_NODUP` за конец → `NOTFOUND` + `Xb` (сырой шаг, З2-исключение;
@код `@anchor:cursor-ops-to-key-greater-raw-next`; на plain измерено).
На DUPSORT с мультизначением на последнем ключе тот же сырой шаг
оставляет состояние вне списка раздела 4 — читаемый eof-soft на
последнем ключе с мёртвым внутренним: GC=его первое значение, GCK=ключ,
PREV=его последнее значение, `CNT=0` (измерено, детерминированно для
мультизначения; одиночное значение на последнем ключе не измерено — в
матрице измерителя нет одиночного значения);
seek-промах за концом → **`Xa`** (оба пути, как в 5.2; измерено:
`miss_high` → `Xa`).

### 5.10 `TO_EXACT_KEY_VALUE_*` (DUPSORT; ключ обязан совпасть точно)

`SET_KEY` обязан попасть точно; затем внутренний seek значения:

| Внутренний исход | LESSER_THAN | LESSER_OR_EQUAL | EQUAL | GREATER_OR_EQUAL | GREATER_THAN |
|---|---|---|---|---|---|
| точное значение | `inner_prev` | стоит | стоит | стоит | `inner_next` |
| неточное (есть большее значение) | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | стоит | стоит |
| за хвостом дупсета | `inner_prev` | `inner_prev` | `NOTFOUND`+Vx | `NOTFOUND`; внутренний в past-the-tail (ki по пути промаха — единый `numkeys`, @код `@anchor:cursor-ops-inner-dupsort-seek`) | `NOTFOUND`; внутренний в past-the-tail (там же) |

Одинокий ключ (без дупсета): чистое сравнение текущего значения без
движения. `EQUAL`-промах оставляет курсор на том же ключе (`R.Vs`,
запись читается; измерено) — нормализация внутреннего в единое
past-the-tail: `ki==numkeys`, `z_eof_soft|z_eof_hard` (З6) — измерена
только для промаха среди мультизначений, ячейки `NOTFOUND`+Vx выше.

### 5.11 `TO_PAIR_*` (DUPSORT; границы по парам)

`SET_RANGE` + внутренний seek; относительные шаги — `NEXT`/`PREV`
(пересекают границы ключей):

| Внутренний исход | *_LESSER_THAN | *_LESSER_OR_EQUAL | *_EQUAL | *_GREATER_OR_EQUAL | *_GREATER_THAN |
|---|---|---|---|---|---|
| точная пара | `PREV` | стоит | стоит | стоит | `NEXT` |
| неточное (найдено большее значение) | `PREV` | `PREV` | `NOTFOUND`+Vx | стоит (`SUCCESS` на найденном) | стоит (`SUCCESS` на найденном) |
| NOTFOUND (за хвостом дупсета) | `PREV` | `PREV` | `NOTFOUND`+Vx | `NEXT` | `NEXT` |
| ключа нет (внешний промах `SET_RANGE`) | `PREV_NODUP` | `PREV_NODUP` | `NOTFOUND`, `R` на первой большей паре — шага сверх поиска нет, `Vx` не возникает (натяжение с R3 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)) | стоит (`SUCCESS` на ней) | стоит (`SUCCESS` на ней) |

Одинокий ключ: сравнение значения, шаг `outer_prev/next` при
неудовлетворении границы. `EQUAL`-промах не делает шага сверх поиска:
при промахе по ключу курсор — на паре, где остановился поиск (первая
большая), при промахе по значению — на записи искомого ключа (`R.Vs`),
запись читается; нормализация EQUAL-в-past-the-tail измерена только
среди мультизначений (ячейки `NOTFOUND`+Vx; измерено, натяжение с R3 —
[#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)).
Ячейки past-end-промахов — **`Xa`** для обоих путей, как в 5.2
(сброс inner на DUPSORT внутренний не меняет внешнего слота).
Исключение: промахи `GREATER_*` на DUPSORT-мультиключе оставляют гибрид
`Xb.Vx` — внешний за концом последнего ключа, внутренний в past-the-tail
Vx; GET_CURRENT и GCK=`NOTFOUND` (гейт eof-зоны внешнего; до
[#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) GCK
отвечал внешний ключ, а GET_CURRENT — `NOTFOUND` через внутренний)
(@код `@anchor:cursor-ops-pair-greater-outer-next`, `@anchor:cursor-ops-eof-hard-notfound`; измерено, 128 строк лога).

### 5.12 `mdbx_cursor_put` — постсостояния и флаги

Каждый пишущий put оставляет курсор на записанной записи без меток конца данных — состояние `R` (якоря `cursor-put-current-inplace-refill`, `cursor-put-overflow-inplace-refill`, `cursor-put-fixparent-inplace-refill`, общий выход `cursor-put-shared-exit-refill`); put без новой записи не позиционирует курсор на новую запись: те же данные под `MDBX_CURRENT` (`cursor-put-same-data-nothing-to-update`) сохраняют состояние курсора, пустая пачка `MDBX_MULTIPLE` (`cursor-put-multiple-empty-after-delete`) оставляет курсор там, куда его поставило удаление (без `CURRENT` — `cursor-put-multiple-zero-len-success`, возврат до всякого поиска). Лемма `cursor-put-writes-leave-filled` — в `libmdbx-invariants/verification-catalog.md`.

| Ситуация | Исход |
|---|---|
| вставка нового ключа (UPSERT/NOOVERWRITE/APPEND) | `SUCCESS`, `R` на вставленной записи; `z_after_delete` снят; APPEND требует ключ ≥ текущего последнего (меньший → `EKEYMISMATCH`), позиция готовится `ki==numkeys` (З6) |
| APPEND с ключом **равным** последнему | `SUCCESS`, **update на месте** (@код `@anchor:cursor-put-append-equal-update-inplace` — `cmp==0 → exact`; измерено); состояние `R` на записанной записи (метки конца данных сняты) |
| replace того же размера (CURRENT/UPSERT) | `SUCCESS`, позиция сохранена (З5: replace не двигает); eof-метка снята — курсор на записанной записи в `R` |
| CURRENT с другим размером / DUPSORT-значением | удаление + вставка: как удаление, затем вставка после нового поиска (З9; @код `@anchor:cursor-put-current-replace-values`, `@anchor:cursor-put-current-oversize-node-del`) |
| CURRENT не на записи | код из GET_CURRENT: `Xa`/`Xb`/`Xv` → `NOTFOUND` — гейт eof-зоны (`@anchor:cursor-ops-eof-hard-notfound`); до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) `Xb` при совпадении ключа замещал последнюю запись (`SUCCESS`, постсостояние `R`), а при несовпадении отвечал `EKEYMISMATCH`, `Xv` — `ENODATA`; `N`/`P`/`H` → `ENODATA`; из `D`/`Vt` вложенный `GET_CURRENT` сначала исполняет шаг поглощения и переводит курсор на следующую запись, и только затем идёт сравнение ключей — `MDBX_EKEYMISMATCH` отвечает уже после перехода (измерено, @код `@anchor:cursor-put-current-get-ekeymismatch`) |
| NOOVERWRITE на существующем | `MDBX_KEYEXIST`, позиция на существующей записи, `data` = старое значение (@код `@anchor:cursor-put-nooverwrite-keyexist`; измерено — разногласие контракта «KEYEXIST vs EKEYMISMATCH» не подтверждается) |
| APPENDDUP со значением меньше существующего одиночного | `EKEYMISMATCH` (@код `@anchor:cursor-put-appenddup-ekeymismatch`); равное значение ничего не пишет и состояние курсора сохраняется — равенство отвечается до проверки порядка (@код `@anchor:cursor-put-samedata-noop`) |
| RESERVE | `SUCCESS`, `data` получает указатель на зарезервированное место; на таблицах DUPSORT/REVERSEDUP/INTEGERDUP/DUPFIXED → `INCOMPATIBLE` (@код `@anchor:api-cursor-reserve-incompatible`; измерено) |
| MULTIPLE | требует `MDBX_DUPFIXED` (иначе `INCOMPATIBLE`); `data[1]` — счётчик in/out; +RESERVE → `EINVAL`; нулевой размер элемента → `BAD_VALSIZE` (@код `@anchor:cursor-check-multiple-flags`); пустая пачка → `SUCCESS`, ничего не пишется, состояние курсора сохраняется (@код `@anchor:cursor-put-multiple-zero-len-success`) — без `MDBX_CURRENT`: с ним текущие значения удаляются до этого ответа и курсор остаётся в состоянии после удаления (@код `@anchor:cursor-put-multiple-del-then-insert`); с CURRENT требует subcur → `EINVAL` (@код `@anchor:cursor-put-multiple-leg`) |
| ALLDUPS без CURRENT | легален: при совпадении — одиночное значение в plain-узле, равное новому, ничего не пишет и отвечает `MDBX_SUCCESS`, либо `MDBX_KEYEXIST`, когда вызов несёт и `MDBX_NODUPDATA` (с `MDBX_MULTIPLE` пачка пишется и тогда, когда её первый элемент равен старому значению; измерено: голый `MDBX_ALLDUPS` на равном одиночном значении — `SUCCESS`, ячейка `alldups_dup_single_equal`); в любом другом состоянии ключа — другие значения либо одно значение, оставшееся удалениями в подстранице или в поддереве (@код `@anchor:cursor-del-nested-tree-update`), — замещается: узел ключа удаляется вместе со всеми значениями, ключ ищется заново и новое значение вставляется в слот, который дал поиск (З9), и `MDBX_NODUPDATA` отвечает там `SUCCESS` — конфликтовать уже не с чем; с `MDBX_APPENDDUP` проверка порядка не действует: набор значений замещается, равное одиночное значение plain-узла ничего не пишет; с `MDBX_APPEND` ключ должен быть последним в таблице, как и без `MDBX_ALLDUPS`: ключ раньше последнего получает отказ `EKEYMISMATCH` до какого-либо удаления; на plain-таблице работает как upsert-replace (@код `@anchor:cursor-put-append-block` — ветка append, `@anchor:cursor-put-alldups-replace-values` — сама ветка; юнит `alldups-single-value-gh0688` закрепляет каждый случай этой строки) |
| вставка с расщеплением страницы | позиция на вставленной записи (на сестре либо с новыми предками — З7) |
| `key/data == NULL`, неизвестные биты флагов | `EINVAL` (@код `@anchor:api-cursor-put-args-validation`) |
| длина ключа вне `lmin..lmax` | `BAD_VALSIZE` безусловно (в отличие от seek; @код `@anchor:cursor-put-checklen-key-size`) |
| ошибка | `MDBX_TXN_ERROR`; итоговое состояние зависит от точки отказа (вне периметра, §1; @код `@anchor:cursor-put-nested-hive-problem`) |

### 5.13 `mdbx_cursor_del` — постсостояния

| Ситуация | Исход |
|---|---|
| удаление записи с последующей | `SUCCESS`, `D` (З3, З5); позиция физически на следующей записи |
| удаление последней записи plain-таблицы | `SUCCESS`, `Xb` — за концом, PREV возвращает бывшую последнюю (З6; измерено) |
| удаление последнего **ключа** DUPSORT-таблицы с мультизначением на новом последнем | `SUCCESS`; состояние **`Xv`** во всех хореографиях удаления — для курсора на самом ключе и для чужих курсоров (стоявшего на ключе и стоявшего за концом; все три измерены): `cursor_sibling_right` садит внешнюю половину на новую последнюю запись, `inner_gone` сбрасывает внутреннюю; PREV восстанавливает значения (после `cursor_sibling_right`+`inner_gone`, @код `@anchor:cursor-del-inner-past-end`); чтения из состояния: до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) GET_CURRENT=`ENODATA`, GCK=новый последний ключ — с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) оба отвечают `NOTFOUND` (гейт eof-зоны внешнего) |
| удаление единственной записи страницы → merge/rebalance | как выше после коррекций З7; `D` или `Xb` |
| удаление, опустошившее таблицу | `SUCCESS`, poor (`D0`-класс); все курсоры таблицы poor+`z_after_delete` (З7) |
| DUPSORT: удаление значения из мультизначения | `R` на следующем значении; у стоящих правее inner `ki−1` |
| DUPSORT: удаление последнего значения ключа | `Vt` (`z_inner_tail_deleted`); повторный del — `SUCCESS` no-op; GET_CURRENT уводит к следующему ключу |
| DUPSORT: чужой курсор стоял на удалённом последнем значении под-страницы | внешний остаётся на ключе, внутренний парковкивается шагом на новом последнем значении с eof-флагами; `GET_CURRENT` отвечает `NOTFOUND` — гейт eof-зоны внутреннего (до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) отвечал новое последнее значение, измерено), `del` — `MDBX_ENODATA` (позиция, достигнутая чужим удалением, CRUD запрещает так же, как поиск, @код `cursor-mut.c:cursor_del`); коррекции — строка «del: усадка под-страницы» в §6 |
| DUPSORT: `ALLDUPS` | как удаление всего ключа |
| не-заполненный курсор | `ENODATA`; попытка шага вперёд с последующим `ENODATA` — для состояния с битом `z_inner` либо `z_eof_hard` (проверка `F_ISSET(z_inner | z_eof_hard)` — любой из битов, @код `@anchor:cursor-del-not-filled-enodata`); внешний курсор в eof-hard (`Xa`/`Xb`) проходит проверку, но его шаг вперёд из eof-состояния — no-op, `MDBX_NOTFOUND` без движения (З2), так что наблюдаемый исход — `MDBX_ENODATA` (измерено); шаг вперёд исполняется и переходит к следующей записи только у внутреннего с `z_inner`, когда у внешнего есть следующая запись (delete_after_tail) |
| Vt-состояние | `SUCCESS` no-op |

### 5.14 Массовые операции и «позиционированность»

Два разных предиката (§2): проверки массовых операций неодинаковы —
ячейки ниже различают «есть стек» (`is_pointed`) и «позиция валидна»
(`is_filled`).

| Операция | Проверка | Из H/Xa/Xb (есть стек) | Из N/P (нет стека) | Старт |
|---|---|---|---|---|
| `get_batch` | `is_eof` → `NOTFOUND`/`ENODATA` | `NOTFOUND` (все eof-варианты) | `ENODATA` | **с текущей записи включительно** (@код `@anchor:api-cursor-get-batch-eof`); `D` — со следующей; конец таблицы → `MDBX_RESULT_TRUE`; только `NEXT`/`FIRST`; только не-DUPSORT |
| `scroll` | только `is_pointed` (`ENODATA`) | **проходит** — идёт от несвежей `ki` | `ENODATA` | `scroll(amount)` |
| `delete_range` | оба конца действуют на запись, которую отвечает `MDBX_GET_CURRENT` таблицы (§5.15, `ENODATA`); отклонённый вырез не потребляет ни один | `ENODATA` (`H`, past-tail `Xa` — после любого пути поиска за концом, якорь и дерево одинаково; eof-зона целиком с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691) — `Xb` на последней записи тоже отказывает); читаемые состояния (`D`, eof-soft) канонизируются на записи `GET_CURRENT` | `ENODATA` | пара курсоров |
| `bunch_delete` | по записи действия (§5.15): `DELETE_CURRENT_VALUE`/`MULTIVAL_ALL` — простой delete без допуска; `*_CURRENT_MULTIVAL_*` — значение ключа под курсором; `*_BEFORE/AFTER_*` — запись `GET_CURRENT` таблицы; `DELETE_WHOLE` всегда доступна (`[#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503)`) | `ENODATA` (`H`, past-tail `Xa`, eof-зона целиком с [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691), DUPSORT-хвост: для действий на ключ — всегда, для действий на запись таблицы — без следующей записи); читаемые состояния канонизируются — действия идут от записи `GET_CURRENT` | `ENODATA` | см. 5.15 |
| `estimate_move/distance` | `is_pointed` | проходит (клон) | `ENODATA` | клон курсора |

### 5.15 `mdbx_cursor_bunch_delete` — 11 действий

Предусловия: RW-транзакция; `action>DELETE_WHOLE` → `EINVAL`; выходной
`number_of_affected` обнуляется на входе. **Допуск** действия следует записи,
на которую оно действует (@код `api-cursor.c:mdbx_cursor_bunch_delete`;
[#503](https://github.com/Mithril-mine/libmdbx-devel/issues/503),
[#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)):

- `DELETE_CURRENT_VALUE` и `DELETE_CURRENT_MULTIVAL_ALL` — простой delete:
  они доходят до `cursor_del()` без допуска и отвечают на всякое состояние
  так же, как `mdbx_cursor_del()` с `MDBX_CURRENT` или `MDBX_ALLDUPS`, —
  позицией на следующей записи после удаления (`D`), легальным no-op
  повторного удаления на хвосте дупсета (`Vt`), `MDBX_ENODATA` из eof-состояния,
  в котором оставляет курсор удаление последней записи (`Xb`, `Xv`), из hollow,
  poor или fresh;
- четыре `*_CURRENT_MULTIVAL_BEFORE/AFTER_*` действуют на значение **ключа под
  курсором** (`cut_position_current()` с `of_a_key`): читаемое отложенное состояние внутри
  ключа потребляется на запись `GET_CURRENT`, как описано ниже; когда хвост
  значений ключа съеден удалением (`Vt`), действие **отклоняется
  `MDBX_ENODATA` до любого удаления** — ключ сохраняет прежние значения, а
  `MDBX_GET_CURRENT` ответил бы записью следующего ключа;
- четыре `*_BEFORE/AFTER_*` и оба конца `mdbx_cursor_delete_range()` действуют
  на **запись таблицы, которую отвечает `MDBX_GET_CURRENT`**
  (`cut_position_current()`): состояние без такой записи — poor/fresh (нет
  стека), hollow после неудачного точного поиска, past-tail `Xa`
  (`ki == numkeys` с eof-флагами после промаха за концом — любой путь
  поиска, якорь и дерево одинаково), eof-парк на последней записи `Xb`
  (гейт eof-зоны; до [#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691)
  допуск шёл через чтение `GET_CURRENT` и канонизировал `Xb` на запись),
  DUPSORT-хвост без следующей записи — **отклоняется `MDBX_ENODATA` до любого
  удаления**; читаемое состояние (`D`/`z_after_delete`, eof-soft `E`,
  хвост с следующей записью) **канонизируется**:
  курсор приземляется заполненным plain на записи `GET_CURRENT`, и действия
  идут от неё (в частности, `*_EXCLUDING` исключает именно запись
  `GET_CURRENT`);
- `DELETE_WHOLE` запись не нужна.

Отклонённый вырез не меняет состояния курсора: следующая операция отвечает
из него так, будто выреза не было. Допуск конца `mdbx_cursor_delete_range()`
перемещает курсор в отложенном состоянии, поэтому оба конца сначала
проверяются на клонах и потребляются, лишь когда у обоих есть запись (З5). Тем
самым ассерты `cutoff_storey` / `tree_diff_level` (заполненные plain-курсоры
с обеих сторон) из публичного API недостижимы. Ошибка, возвращённая после того,
как вырез удалил хотя бы одну запись, помечает транзакцию `MDBX_TXN_ERROR`;
ошибка до первого удаления оставляет транзакцию в состоянии, которое оставил
отказавший шаг. Различает их одно сравнение счётчика таблицы на выходе
`tree_cutoff_range()` и `mdbx_cursor_bunch_delete()`: счётчик следует за каждым
удалением выреза раньше, чем ошибка сможет вернуться, — свойство
`INV-CUT-COUNT` [libmdbx-invariants/verification-catalog.md](libmdbx-invariants/verification-catalog.md) с сайтами
и доказательством. Отсюда `number_of_affected` после ошибки равен числу
удалённых записей, с двумя исключениями: вырез всего дерева, счётчик которого
обнуляется лишь по завершении, и отказ при удалении листа диапазона, где
`tree_cutoff_twig()` снижает счётчик листа до его удаления из дерева, а отказ
после этого снижения не требует повреждённой страницы: нехватка памяти при
пополнении списка отработанных страниц (`pnl_append_span()`) или списка
страниц для переиспользования (`pnl_insert_span()`), или переполнение стека
курсора (`MDBX_CURSOR_FULL` от `cursor_push()`, который помечает транзакцию
сам); прочие отказы там помечает `cutoff_zikkurat()`. Пометка, которую
остальные шаги ставят при собственных
ошибках, не менялась: `cursor_del()` помечает на метке `fail:`, `tbl_purge()`
и `cutoff_zikkurat()` — при любой своей ошибке, в том числе до собственного
первого удаления. На plain-таблице движок действует на запись как на
единственное значение её ключа; обязан ли он так — `mdbx.h` не говорит
(открытый вопрос владельца), матрицы закрепляют то, что он делает. Диапазонные
действия
(`*_BEFORE/AFTER_*`) работают «топором» (`tree_cutoff_range`) — вырезают
страницы целиком. Доказано двумя матрицами ([#670](https://github.com/Mithril-mine/libmdbx-devel/issues/670)):
`cut-txn-error` (все 11 действий и все 7 форм `mdbx_cursor_delete_range()` с
отказом после первого удаления) и `cut_state_matrix` в
`delete-range-contracts` (всякое действие и всякая форма диапазона из
всякого состояния курсора: код, `number_of_affected`, оставшиеся записи,
счётчик таблицы, коммит; оба действия простого delete — против
`mdbx_cursor_del()` на таблице-близнеце, за отклонённым вырезом — простой
delete на подопытном курсоре и на близнеце).

Измеренная матрица (plain и dup, 197 сценариев; affected честный):

| Действие | С текущей записи | На первой | На последней |
|---|---|---|---|
| `DELETE_CURRENT_VALUE` | `SUCCESS`, `D` (или `Xb`, если была последней); affected=1 | — | `Xb` |
| `MULTIVAL_BEFORE_EXCLUDING` | значения левее в дупсете: `SUCCESS` (0 = ничего), позиция `R.Vs`-старт дупсета | affected=0 | — |
| `MULTIVAL_BEFORE_INCLUDING` | включая текущее значение: `SUCCESS`, `D.V1`-класс на следующем значении/ключе | affected=1 → `D` | — |
| `MULTIVAL_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | хвост дупсета от текущего (включительно/исключительно): `SUCCESS`, позиция на хвосте → `Xb`-класс если дупсет был последним | — | affected=1 / 0 (eof-soft: курсор остаётся на своём значении) |
| `MULTIVAL_ALL` | весь дупсет текущего ключа: `SUCCESS`, `D`-класс (следующий ключ) | — | `Xb`/`Xv`-класс |
| `DELETE_BEFORE_EXCLUDING` / `_INCLUDING` | всё до текущей (исключая/включая её): `SUCCESS`, affected=n; excluding оставляет `R` на месте, including → `D`; опустошение таблицы → `P-or-H` | — | — |
| `DELETE_AFTER_INCLUDING` / `_AFTER_EXCLUDING` | всё от текущей (включая/исключая): `SUCCESS`, `Xb` на новой последней; INCLUDING опустошение → `P-or-H` | — | affected=1 / 0 (eof-soft: курсор остаётся на записи) |
| `DELETE_WHOLE` | вся таблица: `SUCCESS`; **все курсоры таблицы poor** (`N` остаётся `N` — fresh-бит сохраняется, З7/З5-канонизация) | — | — |

`AFTER_EXCLUDING`, когда за текущей записью ничего нет — affected=0 —
оставляет курсор на этой записи в классе `E`, как неудачный `MDBX_NEXT`.
Входное состояние канонизируется допуском, затем шаг действия (`outer_next`,
`MDBX_NEXT_DUP` или `MDBX_NEXT`) не находит следующей записи и оставляет
`z_eof_hard`, который действие сбрасывает (`eof_hard_clear()` — так же, как
`cursor_ops()` после каждого неудачного хода вперёд). Если флажок оставлен,
`PREV` возвращает текущую запись ещё раз, а `mdbx_cursor_del()` отвечает
`MDBX_ENODATA`. Так было всегда для курсора без отметки eof-soft, а для
курсора, приведённого командами `MDBX_LAST` / `MDBX_LAST_DUP`, — с тех пор,
как допуск стал потреблять эту отметку (@код
`api-cursor.c:mdbx_cursor_bunch_delete`; `nothing_after_keeps_cursor_usable`
в `delete-range-contracts`; golden `bunch` 198/c4677bb4e1c9df1e; [#814](https://github.com/Mithril-mine/libmdbx-devel/issues/814)).

### 5.16 `mdbx_cursor_scan`, `mdbx_cursor_scan_from`

- Старт: позиционирование по правилам 5.9–5.11 (`start_op`/`from_op`);
  `scan_from` не нормализует состояние после from-операции — курсор
  остаётся в её собственном конечном состоянии (например UB-промах,
  остановившийся на последней записи → `Xb`; промах SET_KEY → `H`);
  при `value==NULL` выполняется служебный
  GET_CURRENT (SCF-3).
- Ходы «топора» зовут `outer_next/prev` напрямую и сбрасывают eof-состояние
  неудачного хода вперёд так же, как `cursor_ops()` (`api-cursor.c:scan_continue`;
  [#707](https://github.com/Mithril-mine/libmdbx-devel/issues/707)) —
  исчерпание скана оставляет **`E`**, как пользовательский цикл `NEXT`
  (сам scan не входит в фазы измерителя; состояние пинится сценарием
  issue 707 в `dupsort_seek_value_gh0378`).
- Код возврата предиката: любой код ≠ `RESULT_FALSE` останавливает скан и
  возвращается без изменений (@код `@anchor:api-cursor-scan-predicate-return`).
- `SCAN`-итог: `RESULT_TRUE` (найдено), `RESULT_FALSE` (не найдено/конец),
  иначе — код ошибки позиционирования или пользовательский.

### 5.17 `mdbx_cursor_distribute`

- `is_pointed` begin/last → иначе `ENODATA`; остаточные курсоры
  (обработано ≥ amount) → poor (`be_poor`, `RESULT_TRUE`) (@код
  `@anchor:cursor-distribute-poor-behind`).
- `last`, входящий в массив, клонируется — состояние курсора вызывающего
  сохраняется; `begin` — только источник копии.
- `EINVAL`: оба first+last NULL; `!array || size<1`; NULL-элемент массива;
  разные DBI/txn; нет свободного курсора кроме begin/end.

### 5.18 Углы жизненного цикла

| Случай | Исход | |
|---|---|---|
| `copy` из непривязанного (`U`) | `EINVAL` (@код `@anchor:cursor-check-signature-badsign`; измерено) | |
| неизвестный op в `get` | `EINVAL` (@код `@anchor:cursor-ops-default-unhandled`) | |
| курсор на FREE_DBI (GC) | привязка разрешена в read-транзакции (чтение работает — измерено); в write/nested — `EACCESS` на bind; `put` в любой read → `EACCESS`; `mdbx_put` на FREE_DBI → `BAD_DBI`; `drop(FREE_DBI)` → `EACCESS` (@код `@anchor:cursor-rebind-free-dbi-eaccess`) | |
| `release_all_cursors_ex(unbind=true)` | все курсоры txn и родителей → drown+`ready4dispose` (переиспользуемы), счётчик; `unbind=false` — освобождение памяти (@код `mdbx_txn_release_all_cursors_ex()`) | |
| неудачный commit потомка | восстановление курсоров из теней — как abort (З8; @код `@anchor:cursor-setup-nested-restore-shadow`) | |
| bind/renew/copy родительского курсора, пока он используется активным потомком | через дескриптор **родительской** транзакции — `MDBX_BAD_TXN` (гейт `check_txn` по `MDBX_TXN_HAS_CHILD`, @код `api-cursor.c:mdbx_cursor_bind`); через дескриптор **дочерней** транзакции после затенения `bind`/`renew` на ту же пару txn+DBI — `SUCCESS` no-op (курсор уже приписан потомку), `copy` — успех; на **другой** DBI — `EINVAL` (отказ отвязки курсора с `backup`, @код
`@anchor:cursor-rebind-backup-einval`,
`@anchor:api-cursor-unbind-backup-todo-einval`) | |
| `drop(del=true)` | дескриптор таблицы закрывает вызывающий; курсоры таблицы → poor (см. строку «`drop` таблицы», @код `@anchor:table-purge-dbi-cursors-poor`), ручки закрывает пользователь (OUT-21) | |
| OUSTED/park (read) | park — курсоры не тронуты; auto-unpark — позиции сохранены; OUSTED → reset транзакции, курсоры → `U` (@код `@anchor:txn-ro-unpark-ousted-reset`) | |
| `drop` таблицы | все курсоры таблицы → poor; **fresh (`N`) остаётся fresh** (`z_fresh` переживает `be_poor`) и деградирует в FIRST/LAST как раньше (@код `@anchor:table-purge-dbi-cursors-poor`) | |
| `defrag` в своей транзакции | все курсоры таблицы → poor (в той же транзакции; не `U` — @код `@anchor:defrag-cycle-tables-poor`) | |

### 5.19 `get_batch` / `scan` / прочие — сводка кодов

Сводка кодов отказа по «предсостояние × семейство» — в измеренном логе;
ключевые расхождения с `get`: `get_batch` различает H (`NOTFOUND`) и
N/P (`ENODATA`) по eof-проверке, `scan` останавливается в `Xb`, ходы
`scroll` идут от несвежей позиции.

## 6. Трекинг при структурных событиях

Все коррекции — инлайн по списку `txn->cursors[dbi]`, но фильтр у каждого
события свой: общий `is_related` (`base->top <= scan->top && base != scan`)
у merge/node_move, «уровень+страница» (`ki >=` точки выреза, без
`base != scan`) у выреза (`tree-cutoff.c`), `is_pointed` без `base != scan`
у расщепления — оно корректирует и hollow-курсоры с тёплым стеком
(`page-split.c:page_split`), `!is_poor` у опустошения корня — уже poor
(`N`, `P`) сохраняют свои флаги (`tree-ops.c:tree_rebalance`),
`is_related_include`/«уровень+страница» у канонизации удаления, которая
переписывает и курсор-удалятель (`cursor-mut.c:cursor_del`). Для пар
обрабатывается наружная или внутренняя половина. Клоны-курсоры
временно регистрируются в списке и обязаны сняться с учёта на всех
выходах (INV-CC4/CC5).

| Событие | Правило коррекции чужого курсора | Якорь |
|---|---|---|
| расщепление корня | весь стек (по `top+stash`) сдвигается вверх; `ki[0]` → булево «ребёнок правее точки» (0/1); `top+=1` — измерено (mc-2: depth 2→3, позиция сохранена) | `page-split.c:page_split` |
| расщепление листа/ветки | фильтр `is_pointed` (hollow с тёплым стеком корректируются тоже, `m3 == mc` пропускается); стоящий на расщепляемой странице: сдвиг `ki ≥` точки вставки — `ki+1` (replace-вставка не двигает) применяется **до** сравнения с точкой переезда на сестру; переезд на сестру (`ki−=n`) с копией предков с клона; `pure_left` пропускает постраничную корректировку; на родительском уровне `ki+1` правее новой записи — только когда родитель сам не расщеплялся (`!did_split_parent`) | `page-split.c:page_split` |
| merge (страница уходит) | стоящий на уходящей: страница = назначение, `ki+=dst_nkeys`, родительский слот = слот merge-курсора; правее точки слияния в том же родителе: `ki[top−1]−=1` | `tree-ops.c:page_merge` |
| пустой корень | не-poor курсорам таблицы (фильтр `!is_poor`): poor + `z_after_delete`; уже poor (`N`, `P`) сохраняют свои флаги; дерево обнуляется | `tree-ops.c:tree_rebalance` |
| collapse корня | стек вниз на уровень по `top+stash`, `top−=1`, `top<0` → poor | там же |
| borrow/node_move | стоящий ровно на переносимом узле переносится (`pg`=назначение, `ki`=слот назначения, родительский `ki` ±1); стоящий правее перенесённого на странице-источнике — `ki−1`; правее точки вставки на странице-приёмнике — `ki+1`, и только при переносе **слева** (`fromleft`, `tree-ops.c:node_move`) | `tree-ops.c:node_move` |
| put: рост под-страницы DUPSORT | внешние курсоры с `ki >= numkeys` **страницы-хозяина**: единое eof-состояние + `z_after_delete` + сброс inner (З6); каждому родному курсору на узле дупсета переанкеруется внутренний `pg[0]` на новый образ под-страницы | `cursor-mut.c` |
| del: усадка под-страницы | внешние курсоры с `ki >= numkeys` страницы-хозяина: единое eof-состояние + `z_after_delete` + сброс inner; внутренние, оказавшиеся за хвостом своего под-набора: `z_inner|z_eof_soft|z_eof_hard|z_inner_tail_deleted`; внутренним на живых дупсетах страницы переанкеруется `pg[0]` | `cursor-mut.c` |
| cutout (bunch/delete_range) | выжившие правее вырезанного на том же уровне: только `ki −= удалённые`; `sibling_right` и перепригрузка — для курсоров **внутри** диапазона: их стек опускается на границу выреза, шаг к соседней записи или паркинг за концом, перепуск к первому/последнему, сброс inner, `z_after_delete` | `tree-cutoff.c` |

## 7. Жизненный цикл и вложенные транзакции

- `create` → `U`; `bind`/`open` → регистрация в `txn->cursors[dbi]`,
  состояние `N` (`z_fresh_mark`); повторный `bind` в ту же пару
  txn+DBI — no-op.
- `reset` → `N`; `unbind` → отвязка от списка + poor, `ready4dispose`
  (DBI запоминается для `renew`); `close`/`close2` — отвязка и freeing;
  внутри вложенной транзакции откладывается (`wait4eot`) только закрытие
  **уже затенённого** родительского курсора (с `backup`) — он сбрасывается в
  `N`, и последующие вызовы отвечают `MDBX_EBADSIGN` (`get`/`del`/`put` через
  `cursor_check`) либо `MDBX_EINVAL` (`bind`/`renew`); курсор, привязанный
  только в потомке, освобождается сразу (@код `api-cursor.c:mdbx_cursor_close2`).
- Конец транзакции: список курсоров каждого DBI разбирается; у каждого —
  `drown` + `ready4dispose` (З8). Освобождение объектной памяти — `close*`,
  `mdbx_txn_release_all_cursors_ex` и `cursor_eot` для отложенных
  `wait4eot`-курсоров в конце транзакции (@код `cursor-setup.c:cursor_eot`).
- Вложенная транзакция: курсоры `MAIN_DBI` затеняются при **начале**
  потомка (@код `txn-nested.c:nested_start` →
  `txn_shadow_cursors(parent, MAIN_DBI)`), для именованных таблиц тень
  делается лениво — при первом обращении к DBI (`dbi_check`) — и копирует
  все поля курсора и внутреннего курсора; живой курсор переходит на
  вложенную транзакцию (родительский курсор transparently работает в
  потомке — измерено mc-11/12; формулировка `mdbx.h` приведена в
  соответствие [#671](https://github.com/Mithril-mine/libmdbx-devel/issues/671)).
  Commit потомка: позиция сохраняется, привязка возвращается от тени.
  Abort **и неудачный commit** (`MDBX_TXN_ERROR`): `*cursor = *shadow`
  — полное восстановление (@код `@anchor:cursor-setup-nested-restore-shadow`). Исключение:
  отказ commit'а **после** влития курсоров (`dbi_update()` в хвосте
  `nested_join`) курсоров не восстанавливает — они остаются влитыми в
  родителя (@код `txn-nested.c:txn_nested_commit`). Курсоры,
  привязанные только к родителю и не тронутые потомком, тень не
  получают.
- Read-транзакции: курсор переиспользуется `mdbx_cursor_renew` после
  `mdbx_txn_reset`; park/auto-unpark — позиции сохранены; OUSTED →
  reset, курсоры → `U` (§5.18).

## 8. Контракт (краткие правила для пользователя)

1. Состояние курсора всегда выражается пробой-набором; зона состояния
   (З1) — грубая классификация fastpath/slowpath, а исход операции
   определяется полным состоянием (байт + `top` + `ki` + внутренний), не
   зоной и не историей.
2. Неудача позиционирования не портит курсор: точный промах оставляет
   warm-hollow, промах поиска за концом — единый непрочитываемый eof-слот
   `Xa` (любой путь поиска за концом; сырые-шаговые исключения — 5.8/5.9);
   ход назад из-за конца всегда возможен (З2).
3. Относительный ход — один шаг; после удаления первый внешний ход
   (`NEXT`/`NEXT_NODUP`) и `GET_CURRENT` поглощаются; `*_DUP` ход от
   удаления/eof отвечает `MDBX_NOTFOUND` сразу (З3, З4);
   `NOTFOUND` после удаления означает «записей больше нет», `ENODATA` —
   «позиции не было» (З3).
4. DUPSORT: значения — второй уровень хода, доступный только с
   plain-байта внешнего; `*_DUP` останавливается на
   границе дупсета; `NODUP` — игнорирует значения (З4).
5. Мутации чужие позиции не перемещают — максимум помечают
   (`after_delete`, `ki±1`) и канонизируют за-хвост (З5, З6); массовые
   удаления — тоже; исключения перечислены в З5: чужое удаление последней
   записи переводит `H` в `Xb`/`Xv`, удаление переезжает чужие стеки на
   следующую страницу, конверсия одиночного значения в дупсет сбрасывает
   чужие внутренние позиции, вырез перепускает курсоры внутри диапазона.
6. Структурные перестройки (split/merge/rebalance) прозрачны: позиция
   курсора продолжает указывать на ту же запись (З7).
7. Курсор живёт дольше транзакции: после её конца он отвязан и poor,
   годен к `renew`/`bind`; внутри вложенной — commit переносит
   позицию, abort (и неудачный commit до влития курсоров) откатывает её
   (З8).
8. Все операции возвращают точный код: `SUCCESS`/`NOTFOUND`/`ENODATA`/
   `RESULT_TRUE`/`RESULT_FALSE`/`EINVAL`/`EACCESS`/`EBADSIGN`/`BAD_DBI`/
   `BAD_TXN`/`NO_ROOT`/`INCOMPATIBLE`/`EKEYMISMATCH`/`KEYEXIST`/
   `BAD_VALSIZE` — семантика каждого зафиксирована таблицами раздела 5.

## 9. Верификация

- **Измерение**: `ctest -R '^mechanics-measure$'` записывает `CM|`-строки в
  файл `mechanics-measure.log` в рабочем каталоге теста (запись ctest
  называет файл именем юнита через `MDBX_TST_UNIT_NAME`; прямой запуск
  бинарника — именем исполняемого файла). В файле — фазы
  матрицы «операция × предсостояние × аргумент → исход/состояние» (34 876
  строк по золотым дайджестам: get 34 278, put_del 346, mc 23, bunch 198,
  put_flags_lifecycle 31), 11 строк заголовка setup (окружение и десять
  таблиц) и одна заметка `put_del` — 34 888 строк на зелёном прогоне
  (5 фаз, 0 неопознанных состояний); stdout уносит только строки `CM|golden` (построчный вывод
  через перехватываемый stdout измерен в ~1 мс за строку на части
  раннеров). Файл переживает прогон, а на красной клетке его собирает
  `cell-failure`-артефакт.
  Таблицы раздела 5 сверены с этим логом; утверждения с пометкой «@код» —
  сверены по исходнику с якорями.
- **Честность покрытия**: таблицы §5.1–5.13, §5.15 и mc/bunch-разделы §6 —
  «измерено» (golden-дайджесты); §5.16 (scan), часть §5.14 и §5.18 —
  «@код» (измеритель эти пути не порождает; скан-фаза — кандидат в
  расширение харнесса). Матрица несёт `MDBX_INTEGERKEY`-таблицу `plain_int`
  (строка `INTEGERKEY` в 5.2 измерена) и `MDBX_DUPFIXED`-таблицу
  `dupfix_small` — вся семья MULTIPLE из §5.7 измерена; стартовый набор
  put/del содержит `Xa`/`Xb`; `MDBX_ALLDUPS` put измерен на plain- и на
  dup-таблице; служебные `plain_int`/`dupfix_small` в bunch-фазу не входят —
  её матрица остаётся «plain и dup» (§5.15). Оставшийся известный пробел:
  старт `E_afterLAST` на dup-таблицах фактически даёт `R.Vn` — последний ключ
  всегда несёт три значения, и dup-ячейки от него читаются по колонке
  `state` лога. Регрессионный контракт реализован inline golden-дайджестами фаз
  (проверяются в конце каждой фазы, порядок тестов не важен): любое
  изменение поведения ломает дайджест, пока документ не обновлён. Контракт
  отделён от измерения и не зависит от бюджета: после всех тестов
  прослушиватель глобального тестового окружения (никогда не скипается,
  порядок тестов не важен) сверяет все пять фаз с закреплёнными константами —
  фаза, скипнутая или обрезанная по RUNTIME_LIMIT, валит юнит, а не проходит
  зелёным молчанием ([#746](https://github.com/Mithril-mine/libmdbx-devel/issues/746)).
- **Порождение тестов**: каждая строка таблиц — тест-постусловие:
  рецепт предсостояния (как в харнессе) → операция → assert на
  `(rc, ret, проба-набор)`. Генератор сценария: перебор строк таблицы по
  вершинам состояния (stateful model-based testing).
- **Воссоздание реализации**: разделы 2–3 задают структуру и законы;
  разделы 5–6 — поведение, достаточное для независимой реализации; код
  служит только якорями.
- Правила R1–R5 ([libmdbx-invariants/cursor-determinism.md](libmdbx-invariants/cursor-determinism.md)) и
  PAIR-N6/N7, INV-CC4/CC5 ([libmdbx-invariants/verification-catalog.md](libmdbx-invariants/verification-catalog.md)) сохраняют силу; при изменении любой
  таблицы этого документа — перезапуск измерителя и обновление лога в
  том же PR.

## 10. Открытые вопросы («ask») и исторические расхождения

Каждый вопрос — выявленный дефект/несоответствие, оформлен отдельным issue: [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) (R3-натяжение промаха GBR/TO_KEY_EQUAL). Промах поиска за концом сведён к одному слоту ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689)); вопрос [#669](https://github.com/Mithril-mine/libmdbx-devel/issues/669) о числе past-end-состояний решён с сохранением `Xb`/`Xv`: поисковые промахи за концом — единый непрочитываемый `Xa`, читаемые `Xb`/`Xv` остаются сырым шагам и удалениям (см. 4, 5.5, 5.9 и 5.13). Натяжение [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674) разобрано: `TO_KEY_EQUAL` — вердикт keep с судьбой курсора в контракте `mdbx.h`, промах GBR на одиночном ключе сведён к `H` (запись вердикта — таблица семейства выше, `@anchor:cursor-both-family-tables`, и лемма `cursor-seek-exact-miss-hollow` инвариантов). Раздел — последний намеренно: при решении вопроса его строка удаляется без перенумерации остальных разделов.

| ID | Вопрос | Факт на текущем пине | Вердикт владельца |
|---|---|---|---|
| закрыто (A4-NOOVERWRITE) | «KEYEXIST vs EKEYMISMATCH» для NOOVERWRITE | не подтверждается: NOOVERWRITE → `KEYEXIST` с `data`=старое значение — подтверждает PUT-4 контракта (@код+измерено) | — |
