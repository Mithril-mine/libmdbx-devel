<!-- @anchor: dxb-resize-txn-begin-same-address-only -->
# Лемма `dxb-resize-txn-begin-same-address-only`: подхват роста при старте транзакции не переотображает и не перемещает базу — рост на месте либо повторяемый отказ; перемещение базы — лишь явному запросу геометрии и вне живых указателей

Инвариант: подхват роста при старте транзакции (`txn_setup_primal()` →
`dxb_resize(…, 0)`, src/txn.c) никогда не перемещает базу отображения и
никогда не переотображает её: запрос передаёт нулевые права — ни
`MDBX_MRESIZE_MAY_UNMAP`, ни `MDBX_MRESIZE_MAY_MOVE` не запрашиваются, — и
`dxb_resize()` ни одного из них не добавляет (ветка приостановки потоков
добавляет `txn_unmap_allowed`, только когда право запрошено вызывающим;
при флагах 0 ни одна её нога не срабатывает). Поэтому подхват растит
отображение только на месте: рост в пределах текущего лимита идёт без
переотображения (POSIX: RDONLY — расширение `map->current`, RW —
`osal_fsetsize()`; родная Windows: RDONLY — расширение вида,
RW — `NtExtendSection`; под Wine in-place-роста RW нет — тот же
повторяемый отказ), а подъём лимита либо удаётся на месте (POSIX:
`mremap()` без `MREMAP_MAYMOVE`, затем довеливка в конец), либо отказывает
повторяемо и с целым отображением. Отказы Windows-подхвата — трёх режимов:
занятая комната над отображением — `MDBX_UNABLE_EXTEND_MAPSIZE` fail-fast
пробой `osal_mresize()` (до всякого un-map); свободная комната —
`MDBX_EPERM` шлюзом «un-map не разрешён», до un-map-ноги дело не доходит;
занятый эксклюзивный remap-lock — `windows_remap_lock_exclusive()` возвращает
`MDBX_UNABLE_EXTEND_MAPSIZE` запросу без shrink-права (случай «Retry» из
дока `mdbx_txn_begin_ex()`: «a read transaction of this process holds the
remap-lock shared»). POSIX-отказ без права на un-map (нога «unmap and map
again») даёт `MDBX_UNABLE_EXTEND_MAPSIZE`, не `MDBX_EPERM`. Тот же класс
нулевых прав — рост при GC-переиспользовании (`gc_alloc_ex()`, src/gc-get.c)
и догоняющий рост при sync (`env_sync()`, src/env.c); коммитные усечения
(src/dxb.c, src/txn-nested.c) запрашивают лишь `txn_shrink_allowed`. Право
на перемещение запрашивает только явный запрос геометрии
(`mdbx_env_set_geometry()`: `txn_shrink_allowed | txn_unmap_or_move_allowed`
— единственный вызывающий с ненулевыми правами на un-map/move), и
перемещение выполняется, лишь когда у процесса нет живых указателей в
отображение: Windows-вето `dxb_resize()` снимает `MDBX_MRESIZE_MAY_MOVE`
при живой write-транзакции процесса и при живом слоте читателя процесса
(чужой слот — с любой транзакцией, свой — с живой, в том числе
припаркованной); POSIX-вето того же класса снимает и
`MDBX_MRESIZE_MAY_UNMAP`, так что подъём с живыми потребителями там
отказывает, а не переотображается по тому же адресу; под
`MDBX_NOSTICKYTHREADS` право на перемещение снимается безусловно на обеих
платформах. Когда права запрошены и перемещение наложено вето,
Windows-ветка приостановки потоков выполняет именно same-address
un-map/remap: добавляет лишь `txn_unmap_allowed`, никогда право на
перемещение, а повторное отображение без `MAY_MOVE` всегда садится на
прежний адрес. Причина запрета — не ограничения ОС, а живые указатели:
снапшоты читателей и стеки курсоров (включая он-стековые) указывают в
старое отображение, перемещение под ними их разрушает
([#315](https://github.com/Mithril-mine/libmdbx-devel/issues/315)); вето —
временная мера до пер-транзакционного указателя базы, когда `dxb_resize()`
будет проверять смену адреса и править стеки курсоров вместо запрета
([#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424), NOTE у
POSIX-вето). Следствие для читателя: `txn->ro.base` захватывается после
возврата `dxb_resize()`, а припаркованная транзакция с разошедшейся базой
отстраняется при распарковке — рост подхвата для читателя прозрачен.
Публичный контракт: `mdbx.h`, док `mdbx_env_set_geometry()` —
«mdbx_txn_begin() never relocates the mapping, while
mdbx_env_set_geometry() relocates it only when the move is permitted …».
Суть запрета контракту соответствует; известное расхождение — код отказа,
и оно пре-существующее: Windows-подхват при флагах 0 при СВОБОДНОЙ комнате
подъёма возвращает `MDBX_EPERM`, тогда как док `mdbx_txn_begin_ex()`
документирует для принятия чужого роста только `MDBX_UNABLE_EXTEND_MAPSIZE`
(открыто
[#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549)).

Места правила:

- `txn_setup_primal()` (src/txn.c, `@anchor:txn-growth-pickup-no-remap-rights`):
  подхват роста с нулевыми правами; тот же класс — `gc_alloc_ex()`
  (src/gc-get.c) и `env_sync()` (src/env.c), оба с нулевыми правами.
- `dxb_resize()` (src/dxb-resize.c): док-контракт («A grow of the limit
  re-creates the mapping and RELOCATES its base when the move is permitted
  and no live transaction of this process holds pointers into the mapping
  …, refusing MDBX_UNABLE_EXTEND_MAPSIZE otherwise»); снятие `MAY_MOVE`
  под `MDBX_NOSTICKYTHREADS`
  `@anchor:dxb-resize-nostickythreads-strip-move`; Windows-вето
  `@anchor:dxb-resize-raise-move-veto` (снимает только `MAY_MOVE`);
  POSIX-вето `@anchor:dxb-resize-raise-move-veto-posix` (снимает и
  `MAY_UNMAP`, с NOTE об issue 424); ветка приостановки потоков
  `@anchor:dxb-resize-suspend-unmap-only` (добавляет только
  `txn_unmap_allowed` и лишь при запрошенных правах); занятый remap-lock —
  `windows_remap_lock_exclusive()` той же функции.
- `osal_mresize()` (src/osal/windows/osal-mmap.c,
  `@anchor:osal-mresize-raise-room-probe`): проба комнаты до `limit`;
  `STATUS_CONFLICTING_ADDRESSES` без `MAY_MOVE` — повторяемый
  `MDBX_UNABLE_EXTEND_MAPSIZE`; шлюз «без `MAY_UNMAP`» — `MDBX_EPERM`;
  un-map-нога при флагах 0 недостижима.
- `osal_mresize()` (src/osal/posix/osal-mmap.c): in-place ноги подъёма
  лимита — `mremap()` без `MREMAP_MAYMOVE` и довеливка в конец, успешные
  при свободной комнате; отказ ноги «unmap and map again» без права на
  un-map — `MDBX_UNABLE_EXTEND_MAPSIZE`.
- `meta_rw_alias_setup()` (src/dxb.c,
  `@anchor:dxb-alias-below-base-keeps-raise-room`): алиас меты ставится
  ниже базы — комната роста над отображением остаётся свободной для
  in-place подхватов, иначе собственный алиас процесса ограничивал бы
  каждый последующий подъём.
- `txn_ro_start()` (src/txn-ro.c): захват `txn->ro.base` после возврата
  resize.
- `txn_ro_unpark()` (src/txn-ro.c,
  `@anchor:txn-ro-unpark-ousted-reset`): отстранение припаркованной
  транзакции с разошедшейся базой.
- `mdbx_env_set_geometry()` (src/api-env.c): единственный запрос
  `txn_unmap_or_move_allowed`.
- `mdbx.h`: доки `mdbx_env_set_geometry()` и `mdbx_txn_begin_ex()` —
  публичная форма контракта и описания возвратов
  `MDBX_UNABLE_EXTEND_MAPSIZE`/`MDBX_EPERM`.

Доказательство — чтение перечисленных мест (каждый тезис сверен с кодом на
anchor-местах; ветки обеих платформ прочитаны, обе ноги каждого вето):
нулевые права видны в самом вызове; не-добавление прав при флагах 0 — в
условии ветки приостановки (обе её ноги читают запрошенные биты);
сохранность адреса при un-map/remap без `MAY_MOVE` — в `osal_mresize()`
Windows (основание вида не стирается, retry по чужому адресу — только под
`MAY_MOVE`); in-place-ноги POSIX и его отказ без права на un-map — в его
`osal_mresize()`. История: рефакторинг прав запроса — коммит `d67266034`,
повторяемый отказ при занятой комнате — коммит `823381e69`; ограничения и
открытый хвост — issues
[#315](https://github.com/Mithril-mine/libmdbx-devel/issues/315),
[#424](https://github.com/Mithril-mine/libmdbx-devel/issues/424),
[#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549); записи
store: `decision:windows-mmap:rdonly-never-moved` (ограничение владельца:
RDONLY-отображение не перемещается), `bug:osal:win-readonly-grow`
(RDONLY-отображение Windows фиксировано на момент открытия, POSIX отражает
рост файла автоматически), `fact:verification:osal` (un-map только с
приостановкой потоков; асимметрия RDONLY-отображения Windows),
`fact:verification:osal-mresize-shrink`. Известные пробелы правила —
ложные отказы `MDBX_UNABLE_EXTEND_MAPSIZE`, когда проба требует свободной
комнаты до `limit`, а same-address un-map/remap достаточно вида длиной
`size`, и расхождение кода отказа Windows-подхвата (`MDBX_EPERM` при
свободной комнате) с доком `mdbx_txn_begin_ex()` — открыты вопросом
[#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549), решение
за владельцем (см. «Известные пробелы» README каталога).
