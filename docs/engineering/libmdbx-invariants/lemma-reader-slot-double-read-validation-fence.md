<!-- @anchor: reader-slot-double-read-validation-fence -->
# Лемма `reader-slot-double-read-validation-fence`: acquire-якорь на txnid в валидациях слота читателя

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

Пара «номер потока и его `pthread_t`» в той же строке `mdbx_reader_list()`
держится на отдельном доводе, поскольку у слота без транзакции txnid от владельца
к владельцу не меняется: лемма `@anchor:thread-identity`.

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
