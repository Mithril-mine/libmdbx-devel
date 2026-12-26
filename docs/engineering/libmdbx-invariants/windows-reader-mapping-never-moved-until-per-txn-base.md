<!-- @anchor: windows-reader-mapping-never-moved-until-per-txn-base -->
# Лемма `windows-reader-mapping-never-moved-until-per-txn-base`: отображение читателя не перемещается до per-transaction базового указателя

Утверждение. Отображение файла данных в процессе-читателе никогда не
перемещается: ростовая выборка читателя никогда не получает
`MDBX_MRESIZE_MAY_MOVE` — до появления per-transaction базового указателя
страниц ([#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424),
«Per-transaction mapped-base pointer»). Директива владельца (2026-12-27,
связующая): перемещать отображение под живыми потребителями запрещено —
база и захваченные по ней указатели страниц в снимках и стеках курсоров
живых транзакций адресуют старое отображение, и перемещение разрушает их
(инцидент: `mdbx_env_set_geometry()` перемещал отображение под живыми
курсорами с чтениями за краем,
[#315](https://github.com/Mithril-mine/libmdbx-devel/issues/315)). Три
формы замыкания: (а) запрос begin-time выборки сегодня не несёт remap-битов
вовсе — plain in-place grow (`txn_setup_primal()`, src/txn.c); (б) запрос
возможности un-map/remap отсекается вето `dxb_resize()` детерминированно
(см. механизм); (в) при MDBX_NOSTICKYTHREADS `MAY_MOVE` снимается
безусловно — на обеих платформах, выше первой ноги-потребителя — пробы
Windows и POSIX-mremap; эксклюзивный захват выше решает по запросным флагам
(`dxb_resize()`). Следствие для Windows: begin-time growth pickup работает
только по одному адресу — same-address-only.

Механизм. Вето move-strip в `dxb_resize()` (Windows-нога — близнец
POSIX-скана читателей; src/dxb-resize.c) при запросе un-map/remap роста сканирует
слоты читателей своего процесса и снимает `MAY_MOVE` на первом живом слоте
по дизъюнкту `(&rdt[i] != own || safe64_read(&rdt[i].txnid) <
SAFE64_INVALID_THRESHOLD)`. Для begin-time выборки совпадение
детерминировано последовательностью запуска транзакции: `ro_start_continue()`
вызывает `ro_seize()`, публикующий собственный слот вызывающего живым txnid
(`safe64_write(&slot->txnid, head.txnid)`), ДО запуска `txn_setup_primal()`
(src/txn-ro.c), выполняющего выборку, — скан встречает собственный слот уже
живым, вторая ветвь дизъюнкта истинна всегда, и «грант» `MAY_MOVE` к
RDONLY-выборке невыживаем в принципе. Самому вызывающему перемещение было бы
прозрачным — `txn->ro.base` снимается после возврата из запуска
(src/txn-ro.c) — но вето защищает прочих живых потребителей того же
процесса: другие потоки с их транзакциями и припаркованные слоты, чьи
указатели перемещение разрушило бы
([#315](https://github.com/Mithril-mine/libmdbx-devel/issues/315)).

На Windows это делает выборку same-address-only, и даже легальная
same-address форма отказывает в занятой комнате. Same-address un-map/remap
требует свободного места лишь до `size_bytes` за базой — RDONLY-вид
отображается с ViewSize=size (нога retry_mapview в `osal_mresize()`,
src/osal/windows/osal-mmap.c), — а raise-room probe той же `osal_mresize()`
требует свободный диапазон до `limit_bytes` целиком
(`NtAllocateVirtualMemory(MEM_RESERVE)` диапазона
[base+map->limit, base+limit)). Собственные runtime-отображения
процесса-читателя сидят в комнате над главным отображением — класс
занятости, задокументированный комментарием mint'а секрета meta-алиаса в
`dxb_setup()` (src/dxb.c: секции источников энтропии — CoCreateGuid,
CryptoAPI — остаются отображёнными в зоне пробы). Перегружающая проба
получает STATUS_CONFLICTING_ADDRESSES, что при снятом `MAY_MOVE` —
финальный отказ MDBX_UNABLE_EXTEND_MAPSIZE ещё до вооружённой хореографии
un-map/remap. Полная цепочка с наблюдаемым отказом на детерминированном
репродукторе — диагноз
[PR #1197](https://github.com/Mithril-mine/libmdbx-devel/pull/1197),
[комментарий](https://github.com/Mithril-mine/libmdbx-devel/pull/1197#issuecomment-8102567117)
(read-only трассировка на head 62408ad8d ветки PR на момент трассировки,
позднее переписан в 9b6017e8). Требование пробы шире
потребности same-address remap — дефект пробной руки `osal_mresize()`
(её слаг `win-raise-probe-same-address-scope` ставится параллельной
веткой), а не дыра вето.

Условие пересмотра. Перемещение вновь становится обозримым только с
per-transaction базовым указателем
([#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424)): адреса
страниц станут per-transaction, и смена базы перестанет разрушать чужие
стеки — проверка смены базы после resize с поправкой стеков курсоров
(включая стековые) заменит запрет. Это условие именует само вето: NOTE в
POSIX-ноге вето (`dxb_resize()`, ветвь `env->txn`) (src/dxb-resize.c)
называет его временным
workaround'ом, лечащим симптом, подлежащим снятию при рефакторинге по
этому issue.

Сайты: `dxb_resize()` (src/dxb-resize.c) — вето: безусловная
NOSTICKYTHREADS-нога, Windows-скан, POSIX-близнец с NOTE; `ro_seize()` и
`ro_start_continue()` (src/txn-ro.c) — публикация собственного слота до
выборки и снятие `txn->ro.base` после неё; `txn_setup_primal()` (src/txn.c)
— begin-time ростовая выборка; `osal_mresize()`
(src/osal/windows/osal-mmap.c) — raise-room probe и same-address
хореография с ViewSize=size для RDONLY; комментарий `dxb_setup()` (src/dxb.c)
— класс занятости комнаты над отображением.

Источники: директива владельца (2026-12-27); диагноз полной цепочки —
[комментарий PR #1197](https://github.com/Mithril-mine/libmdbx-devel/pull/1197#issuecomment-8102567117);
инцидент —
[#315](https://github.com/Mithril-mine/libmdbx-devel/issues/315); условие
пересмотра —
[#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424).
