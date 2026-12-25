<!-- @anchor: zero-used-never-held-with-valid-txnid -->
# Лемма `zero-used-never-held-with-valid-txnid`: слот читателя никогда не удерживает валидный txnid с нулевым used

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
