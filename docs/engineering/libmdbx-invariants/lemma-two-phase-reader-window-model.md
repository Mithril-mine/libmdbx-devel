<!-- @anchor: two-phase-reader-window-model -->
# Лемма `two-phase-reader-window-model`: читательское окно потребления образа меты — выбор, копия, перепроверка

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
