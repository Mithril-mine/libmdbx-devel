# Детерминизм состояния курсора: правила позиционирования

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
[cursor-mechanics.md](../cursor-mechanics.md),
`@anchor:cursor-both-family-tables`.

**Опорная таблица исходов** (классы исходов каждой строки накрыты ячейками
измерителя `mechanics-measure` — golden-фазы
[_cursor-mechanics.md_](../cursor-mechanics.md) (разделы «Таблицы переходов по семействам»
и «Верификация»), таблицы
`MDBX_DUPSORT`/`DUPFIXED`/`INTEGERKEY`; состояния `Xa`/`Xb`/`Xv` определены
там же, в разделе «Состояния, видимые через API»):

| Команда | Неудачный исход | Состояние | `GET_CURRENT` | `del` |
|---|---|---|---|---|
| `SET`/`SET_KEY` absent (есть больший) | `MDBX_NOTFOUND` | `H` (hollow, стек тёплый) | `ENODATA` | `ENODATA` |
| `SET`/`SET_KEY` absent (за концом) | `MDBX_NOTFOUND` | `H` (hollow, оба пути — быстрый и дерево) | `ENODATA` | `ENODATA` |
| `GET_BOTH` miss (мультиключ) | `MDBX_NOTFOUND` | `H` | `ENODATA` | `ENODATA` |
| `GET_BOTH_RANGE` miss (значение не найдено) | `MDBX_NOTFOUND` | `H` — на мульти- и на одиночном ключе (лемма `cursor-seek-exact-miss-hollow` в [verification-catalog.md](verification-catalog.md); юнит `both-range-single-miss-hollow-gh0674`, [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674); ячейка `key_single_value_above_all` измерителя) | `ENODATA` | `ENODATA` |
| `SET_RANGE`/`UPPERBOUND`/`LOWERBOUND` past-end | `MDBX_NOTFOUND` — никогда `RESULT_TRUE`, он отвечает только неточному попаданию до конца (`@anchor:cursor-ops-upperbound-fixups`) | `Xa` — единый past-the-end слот, любой путь поиска ([#689](https://github.com/Mithril-mine/libmdbx-devel/issues/689)); на последнем мультиключе четвёртый исход — сырой `outer_next`(`NEXT_NODUP`) ноги LB/UB оставляет `Xb` с внутренним за хвостом значений: читается как `Xa` — eof-зона отказывает одинаково ([#691](https://github.com/Mithril-mine/libmdbx-devel/issues/691), `@anchor:cursor-ops-eof-hard-notfound`; [cursor-mechanics.md](../cursor-mechanics.md), раздел «`SET_LOWERBOUND`, `SET_UPPERBOUND`») | `NOTFOUND` | `ENODATA` |
| `TO_KEY_EQUAL` miss | `MDBX_NOTFOUND` | `R` на соседнем большем ключе (натяжение с R3 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)) | читает его | удаляет его |
| `TO_PAIR_EQUAL` miss | `MDBX_NOTFOUND` | промах не делает шага сверх поиска: по ключу — на паре, где остановился поиск (первая большая), по значению на одиночном ключе — на записи искомого ключа (`R.Vs`), она читается (натяжение с R3 — [#674](https://github.com/Mithril-mine/libmdbx-devel/issues/674)); за концом — `Xa`; среди мультизначений — единое past-the-tail внутреннего (`Vx`) | читает её; из `Xa`/`Vx` — `NOTFOUND` | удаляет её; из `Xa`/`Vx` — `ENODATA` |
| `TO_EXACT_KEY_VALUE_EQUAL` miss | `MDBX_NOTFOUND` | ключа нет — `H`; одиночный ключ — курсор остаётся на той же записи, она читается; среди мультизначений — `Vx` | читает её; из `H`/`Vx` — `ENODATA`/`NOTFOUND` | удаляет её; из `H`/`Vx` — `ENODATA` |
| `TO_PAIR_GREATER/LESSER_*` miss | `MDBX_SUCCESS` | соседняя запись | читает её | удаляет её |

Любое изменение таблицы исходов — с прогоном позиционного аудита, обновлением
inline golden-дайджестов фаз измерителя `mechanics-measure` и таблиц переходов
[cursor-mechanics.md](../cursor-mechanics.md).
