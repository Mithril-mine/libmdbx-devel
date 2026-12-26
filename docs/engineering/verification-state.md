/// \file verification-state.md
/// \brief Verification state of the codebase: what is proven, what to watch.

# Состояние верификации кодовой базы (по итогам кампании [#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485))

Итог кампании постанционной верификации
([#485](https://github.com/Mithril-mine/libmdbx-devel/issues/485), закрыта
2026-11-19): statement-level проверка 155/155 файлов, ~8 900 из 9 711
обязательств, 9 реальных дефектов найдено и исправлено (scan4seq-units-false-claim отозван как
ложный), ~48 прочих находок (контракты, документация, харденнинг,
производительность). Этот файл — компактное состояние «что доказано /
на что смотреть»; каталог доказанных инвариантов —
[`libmdbx-invariants/verification-catalog.md`](libmdbx-invariants/verification-catalog.md), контракты примитивов —
[`module-interfaces.md`](module-interfaces.md) §6; опыт методик —
[`testing-methodology.md`](testing-methodology.md) глава 10. Носители
знания в shared-graph-memory: `fact:core:verification-state`,
`bug:issue485:final-rollup`, `proc:verification:methodology-effectiveness`.

## Что доказано хорошо (зоны без открытых дефектов)

| Зона | Основание |
|---|---|
| PNL/DPL/RKL/sort-ядро | леммы PNL-slack/capacity/order, DPL-cap/order, RKL-I1…I5, SORT-*; парный аудит всех call-site (PAIR-N1..N6) |
| Долговечность/мета/формат | двухфазный протокол меты, полнота meta_validate (14 ветвей), карта выходов dxb_sync_locked, two-phase shrink |
| Дерево (tree*.c) | транш дерева: ноль опровергнутых; LEM-V4-1..5, INV-V4-Z |
| Транзакционное ядро | финальная линза: ноль новых опровергнутых; INV-T1..T10 |
| GC (после фиксов gc-store-retired-growth-corruption/gc-dense-solver-unbounded-stall) | store-retired закрыт регресс-тестом; dense-solver заменён на закрытую форму (валидация против брутфорса и независимого DP-оракула) |
| Координация (S9) | INV-S9-1..S9-6, PAIR-N10/N11 |
| API/C++ (после фиксов `cxx-is-printable-ascii-mask-aliasing`, байтов C0/C1 в ASCII-режиме `slice::is_printable`, предикатов пустого источника и семейства `cxx-map-handle-slice-minors`) | INV-CC/INV-E1/INV-CXX*, C++-обёртки zero-overhead; mask-aliasing закрыт [#586](https://github.com/Mithril-mine/libmdbx-devel/pull/586) — передискретизация тегов (LS с 4 на 5), `static_assert` и сдвиг switch, e0-строка несла теги E0..EE и до, и после; байты C0/C1 в ASCII-режиме — `N_` ([#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551)); пустой источник отвергается всеми тремя dump-предикатами единообразно ([#586](https://github.com/Mithril-mine/libmdbx-devel/pull/586)); семейство `cxx-map-handle-slice-minors` закрыто: `slice::assign` проверяет длину до изменения, `map_handle::info` отображает комбинации флагов на объявленные enum-ы, 64-битная оценка длины кодировщиков, условный noexcept `buffer_pair_spec`, доки пустого dump и dirty-page-ограничение `txn::replace` ([#551](https://github.com/Mithril-mine/libmdbx-devel/issues/551)) |

Перформанс-негативы тоже результат: branchless-поиск, cmov-bsearch, DPL
42-window pivot, oldest-scan bound, scan4seq dispatch и др. — проверены
оптимальными (глава 10, §7.8 каталога инвариантов).

## На что смотреть дальше (хвосты кампании — заведённые issues)

1. **Windows RDONLY mapping growth** ([#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549)) — два Windows-only пути:
   - `windows-lck-restored-copy-opener-race` — подмена lck-файла
     восстановленной копией в сочетании с гонкой двух открывателей может
     привести второй открыватель к shared-return seize без эксклюзивного
     dxb-лока → два мира координации → параллельные писатели (тихая
     порча); свежая подмена обезвреживается 2-секундным дедлайном;
     рантаймом на Windows не подтверждён (major-if-confirmed);
   - `windows-readonly-mmap-extent-fixed-at-open` — экстент RDONLY-mapping
     в native-Windows фиксируется на момент открытия (NtCreateSection
     MaximumSize), тогда как POSIX отображает полный лимит: читатель,
     чей новый снапшот требует страниц за экстентом, получает
     MDBX_UNABLE_EXTEND_MAPSIZE (-30785) в `mdbx_txn_begin` — отказ роста
     подтверждён рантаймом (CI run 51903696161: обе читающие ноги клеток
     win-cxx-v145-win32-debug-std23 и win-cxx-v145-x64-release-std23-nodbisp
     упали с этим кодом); внутренняя ветвь отказа установлена разбором
     фикса — veto вычитает MAY_MOVE при живом собственном слоте читателя,
     отказ даёт probe-плечо osal_mresize() (занятый регион над mapping)
     или отказ эксклюзивного remap-lock, а ранний вывод про EPERM
     («хвост cannot-resize-without-un-map») наблюдением опровергнут
     (EPERM — только при свободном регионе над mapping); RDONLY fast path (map->current =
     размер без расширения секции) недостижим через движок и unsound при
     достижении. Археология: вноситель — d672660341ed («refactor:
     dxb_resize() принимает флаги запроса вместо режима»,
     [issue #315](https://github.com/Mithril-mine/libmdbx-devel/issues/315),
     26.11.11; stable-бэкпорт 9e24ded32) — до него pick-up работал с
     2018 (un-map/remap mresize, e7922b65f), форма suspension + MAY_UNMAP
     для неявного роста — с 2023 (a484a1f89); фикс:
     [PR #1197](https://github.com/Mithril-mine/libmdbx-devel/pull/1197) —
     неявный рост запрашивает remap через flag-схему
     [issue #315](https://github.com/Mithril-mine/libmdbx-devel/issues/315);
2. **fix-vs-docs по тройке контрактов defrag** ([#550](https://github.com/Mithril-mine/libmdbx-devel/issues/550), issue [#55](https://github.com/Mithril-mine/libmdbx-devel/issues/55)) — нужно
   решение владельца «фикс или документируем»; тесты перевернутся по
   вердикту:
   - `defrag-stuck-retry-success-verdict` — stuck-retry стоп возвращает
     SUCCESS+no-obstacles; закреплён ut `defrag-contract` с маркером
     known-gap, воспроизведение детерминированное;
   - `defrag-time-limit-unreachable-goal` — time_limit игнорируется, когда
     цель недостижима (машина-проверено);
   - `defrag-adopted-txn-mid-commit-user-writes` — adopted-транзакция
     коммитит записи пользователя mid-txn (put переживает
     mdbx_txn_abort после defrag), недокументировано (машина-проверено);
3. **Инфраструктура** ([#552](https://github.com/Mithril-mine/libmdbx-devel/issues/552)) — Windows RDONLY тест (зависит от [#549](https://github.com/Mithril-mine/libmdbx-devel/issues/549));
   round-trip fuzz инфраструктура mdbx_dump/mdbx_load/mdbx_copy;
4. **chk-interrupt-exit-code** ([#553](https://github.com/Mithril-mine/libmdbx-devel/issues/553)) — SIGINT во время `mdbx_env_chk()`
   давал код 3 на master против 5 после фикса; единственный
   воспроизведённый дефект кампании без suite-теста (shell-probe only) —
   нужен ограниченный дизайн теста (тайминги сигнала).

Институционализировано в CI: UBSan gate-клетка ([#530](https://github.com/Mithril-mine/libmdbx-devel/pull/530)) ловит семейство
bounds-ловушек `root-split-cursor-stack-shift-bound`;
SIMD differential (scan4seq) охраняет семейство scan4seq после
отзыва `scan4seq-units-false-claim`. Машино-самодоказательства активированы
юнитом `troika-fsm` (`tests/ut/details/details_troika_fsm.c++`, testing API
`mdbx_tst_troika_verify_fsm()`/`mdbx_tst_pv2pages_verify()`) — обязательство
L3/troika-fsm-proof-unused закрыто; те же проверки исполняются `mdbx_init()`
в сборках с `MDBX_CHECKING > 0` (`src/global.c`).

## Обязательства

- покрытие: структурная карта и таблицы покрытия в shared-graph-memory
  обновляются CI-пайплайном (артефакты `coverage-<cell>`/
  `cell-metrics-<cell>`); белые пятна — `coverage_gaps` модуля.
