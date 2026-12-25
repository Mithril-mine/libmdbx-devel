<!-- @anchor: explicit-fence-last-resort -->
# Лемма `explicit-fence-last-resort`: явный fence — последнее средство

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
