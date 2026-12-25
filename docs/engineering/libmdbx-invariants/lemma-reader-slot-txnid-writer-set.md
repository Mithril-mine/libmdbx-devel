<!-- @anchor: reader-slot-txnid-writer-set -->
# Лемма `reader-slot-txnid-writer-set`: множество писателей слова txnid слота читателя и непроизводимость сырого нуля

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
