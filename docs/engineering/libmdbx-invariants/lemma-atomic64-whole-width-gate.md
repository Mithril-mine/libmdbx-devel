<!-- @anchor: atomic64-whole-width-gate -->
# Лемма `atomic64-whole-width-gate`: целословный 64-битный доступ легален только при целословной ширине обеих сторон

Целословное чтение или запись слова `mdbx_atomic_uint64_t` (одним 64-битным
доступом) легальны только если обе стороны слова — читатели и писатели —
целословны и lock-free, то есть `MDBX_64BIT_ATOMIC && MDBX_64BIT_CAS`
(для C11-ноги — плюс `MDBX_USE_C11ATOMICS=1`); иначе слово обслуживается
split-протоколом: писатели публикуют половинами (low relaxed, затем high
release — семейство `safe64_*`), читатели читают лестницей двойного
чтения `atomic_load64()` (src/atomics-ops.h). Наличие C11-атомик — или
даже lock-free `long long` (`MDBX_64BIT_CAS`) — само по себе правила не
создаёт: при `MDBX_64BIT_ATOMIC` 0 писатели `safe64_*` пишут половинами
без лока, и целословное чтение — lock-free (ARMv7/thumb2: CAS 1 при
ATOMIC 0) или под скрытым локом llong (armv5/mips32/ppc32/sparcv8: CAS 0,
лок чтения не удерживается половинным писателем) — ловит пару «новый
high + старый low», составленную из разных мгновений, которая проходит
`SAFE64_INVALID_THRESHOLD` и читается валидным txnid; завышенный oldest
позволяет GC переиспользовать страницы живого читателя
([#1087](https://github.com/Mithril-mine/libmdbx-devel/issues/1087)).
Гейт-сайты: C11-нога `atomic_load64()` и её LCC-твин (макроблок `__LCC__`
того же файла), не-C11 целословная нога того же `atomic_load64()` — все
три при нарушении ширины любой из сторон уходят в лестницу; split-члены
`low`/`high` союза существуют во всех таких конфигурациях
(`!MDBX_64BIT_CAS || !MDBX_64BIT_ATOMIC`). Исключение — открытое решение
владельца: `atomic_store64()` остаётся целословным на всех конфигурациях
(вопрос стор-стороны
[#1087](https://github.com/Mithril-mine/libmdbx-devel/issues/1087)); его
поля advisory, fail-closed или перевалидируются читателями (кэш oldest —
перевычитываниями леммы
`@anchor:reader-slot-double-read-validation-fence`).
