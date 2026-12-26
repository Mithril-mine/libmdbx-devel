# Инварианты libmdbx — сводный чек-лист

Каталог объединяет сводный чек-лист инвариантов libmdbx: базовые свойства и
подсистемы S1–S14 с матрицей модульных рисков, критические инварианты,
проверяемые в каждом ревью и тесте, границу C/C++ и ABI, правила
детерминизма состояния курсора, каталог инвариантов, доказанных
верификацией, и леммы — подробные доказательства отдельных механизмов.

> Сводный справочник критических инвариантов и границ подсистем libmdbx.
> Источники: [`deep-dive.ru.md`](../../ru/deep-dive/internals.md) (механизмы: «Мета-страницы (тройка) и геометрия», «Инвариант достижимости»,
> «Механизм CoW (touch)», «Детент и чтение GC»),
> [`structure.md`](../structure.md) (карта модулей), [`module-interfaces.md`](../module-interfaces.md).
> Используется как чек-лист при ревью, написании тестов и рефакторинге;
> детальная матрица конфликтов подсистем — [`module-lock-matrix.md`](../module-lock-matrix.md).
> Запись инварианта утверждает правило безопасности — что не может произойти
> никогда, — а не выбор реализации; там, где реализация сознательно принимает
> окно, запись указывает, почему это окно допустимо
> (issue [#791](https://github.com/Mithril-mine/libmdbx-devel/issues/791)).

| Файл | Содержимое |
|---|---|
| [subsystems.md](subsystems.md) | Базовые свойства libmdbx, подсистемы S1–S14 и матрица модульных рисков HIGH/MED/LOW |
| [review-checklist.md](review-checklist.md) | Критические инварианты, проверяемые в каждом ревью и тесте |
| [abi-boundary.md](abi-boundary.md) | Граница C/C++ и ABI, amalgamation-гейт |
| [cursor-determinism.md](cursor-determinism.md) | Правила детерминизма состояния курсора (R1–R5) и опорная таблица исходов |
| [verification-catalog.md](verification-catalog.md) | Каталог инвариантов, доказанных верификацией (2026-11, issue [#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485)) |
| [lemma-reader-slot-double-read-validation-fence.md](lemma-reader-slot-double-read-validation-fence.md) | acquire-якорь на txnid в валидациях слота читателя |
| [lemma-cache-entry-seqlock-publication.md](lemma-cache-entry-seqlock-publication.md) | MT-публикация get-cached — release-записи самих полей и acquire-перечитывания |
| [lemma-zero-used-never-held-with-valid-txnid.md](lemma-zero-used-never-held-with-valid-txnid.md) | Слот читателя не удерживает валидный txnid с нулевым used |
| [lemma-reader-slot-txnid-writer-set.md](lemma-reader-slot-txnid-writer-set.md) | Множество писателей слова txnid слота читателя и непроизводимость сырого нуля |
| [lemma-lck-fileid-publication-ordering.md](lemma-lck-fileid-publication-ordering.md) | Публикация fileid lck-файла — producer-ограда перед стором дескриптора, consumer-ограда после guard-чтения |
| [lemma-meta-two-pwrite-update.md](lemma-meta-two-pwrite-update.md) | Обновление меты вне WRITEMAP — ровно два pwrite, без оград между ними |
| [lemma-reader-slot-txnid-minimum.md](lemma-reader-slot-txnid-minimum.md) | Слот читателя несёт txnid реального снапшота; нулевая голова — re-tap |
| [lemma-two-phase-reader-window-model.md](lemma-two-phase-reader-window-model.md) | Читательское окно потребления образа меты — выбор, копия, перепроверка |
| [lemma-explicit-fence-last-resort.md](lemma-explicit-fence-last-resort.md) | Явный fence — последнее средство |
| [lemma-atomic64-whole-width-gate.md](lemma-atomic64-whole-width-gate.md) | Целословный 64-битный доступ легален только при целословной ширине обеих сторон |
| [lemma-lck-region-wipe-guard.md](lemma-lck-region-wipe-guard.md) | Сторож второй инициализации lock-региона |
| [lemma-dxb-resize-txn-begin-same-address-only.md](lemma-dxb-resize-txn-begin-same-address-only.md) | Подхват роста при старте транзакции — только по тому же адресу; перемещение базы — лишь явному запросу геометрии и вне живых указателей |

Леммы и инварианты цитируются по слагу тега `<!-- @anchor: slug -->` (тег
стоит строкой выше заголовка леммы); при указании пути называй конкретный
файл каталога.

## Известные пробелы (known gaps)

Что этим документом ещё не описано — ведётся по [AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-doc-map`:
отсутствие леммы здесь — не свидетельство отсутствия требования. По состоянию
на 2026-12-25 документ не называет — в тексте каталога до этого раздела
(17 файлов, включая этот README без самого раздела), —
ни именем файла без расширения (регистр не важен, дефис и подчёркивание
опускаются, достаточно подстрочного вхождения), ни именем функции,
определённой в этом файле (достаточно вхождения имени с границами слова), —
13 модулей `src/`: `alloy.c`, `api-gc.c`, `api-key-transform.c`,
`api-opts.c`, `chk-report.c`, `chk-walk.c`, `dml.c`, `histogram.c`,
`page-get.c`, `page-iov.c`, `page-ops.c`, `txl.c`, `utils.c`.

Часть из них покрыта предметными леммами без имени модуля (`page-iov` —
как «iov-запись»), у остальных инварианты
не сформулированы; какая из двух вещей верна, список не различает. Очередной
фоновый раунд ([skynet/AGENTS-swarm.md](../../../skynet/AGENTS-swarm.md),
«The background round») берёт из списка один срез:
называет модуль в лемме, переносит его в каталог [verification-catalog.md](verification-catalog.md) с доказательством или
оставляет здесь. Список сокращает и работа, которая разобралась в модуле
([AGENTS.md](../../../AGENTS.md), `@anchor:agents-md-interrelations`). Гипотеза без доказательства записывается
сюда как открытый вопрос — с источником; доказанной она становится в [verification-catalog.md](verification-catalog.md).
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

Открытый вопрос: проба комнаты роста в `osal_mresize()` на Windows
(src/osal/windows/osal-mmap.c, `@anchor:osal-mresize-raise-room-probe`)
требует свободного диапазона до `limit`, тогда как same-address
un-map/remap достаточно вида длиной `size` (RDONLY-вид `retry_mapview`) —
занятость между `size` и `limit` даёт класс ложных отказов
`MDBX_UNABLE_EXTEND_MAPSIZE` для подъёма с запрошенными правами и
наложенным вето на перемещение (лемма
`@anchor:dxb-resize-txn-begin-same-address-only`). Рядом —
пре-существующее расхождение с публичным контрактом, не предмет этого
замечания: Windows-подхват роста при старте транзакции (флаги 0) при
свободной комнате подъёма возвращает `MDBX_EPERM`, тогда как док
`mdbx_txn_begin_ex()` документирует для принятия чужого роста только
`MDBX_UNABLE_EXTEND_MAPSIZE` — суть запрета верна, контракту противоречит
именно код возврата; подтверждение на живом Windows и форма решения — за
владельцем, открыто
[#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549).
