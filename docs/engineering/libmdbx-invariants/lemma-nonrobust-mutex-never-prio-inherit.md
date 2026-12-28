<!-- @anchor: nonrobust-mutex-never-prio-inherit -->
# Лемма `nonrobust-mutex-never-prio-inherit`: межпроцессный не-robust мьютекс создаётся без наследования приоритета

Утверждение. `ipclock_mutexattr_init()` (src/lck-posix.c) включает
PTHREAD_PRIO_INHERIT только robust-мьютексам флавора `MDBX_LOCKING_POSIX2008`.
Мьютексы `MDBX_LOCKING_POSIX2001` не robust и создаются без него: иначе смерть
держателя блокировки пропускает в критическую секцию несколько процессов сразу
([#562](https://github.com/Mithril-mine/libmdbx-devel/issues/562)).

Почему. Владельца PI-futex ведёт ядро. Когда держатель умирает, ядро снимает его
со своей записи и будит первого ждущего. У robust-мьютекса слово к этому моменту
уже помечено битом FUTEX_OWNER_DIED (`futex_cleanup()`, kernel/futex/core.c). У
не-robust его не помечает никто, и пока первый ждущий не вписал в слово себя,
запись ядра и слово расходятся:

- новому захватчику FUTEX_LOCK_PI отвечает EINVAL (`attach_to_pi_state()`,
  kernel/futex/pi.c, состояние [7]), а `pthread_mutex_lock()` из glibc
  обрабатывает только ESRCH и EDEADLK и на остальные ошибки возвращает успех.
  Процесс входит, не владея блокировкой; таких процессов может быть несколько, и
  их unlock отвечает EPERM;
- стоявший в очереди получает блокировку вместе с битом FUTEX_OWNER_DIED и
  погибает на assert внутри glibc: `robust || (oldval & FUTEX_OWNER_DIED) == 0`.
  Этот assert есть в glibc 2.5, 2.17, 2.28, 2.31, 2.35, 2.39 и 2.41 (сверено по
  исходникам).

Без наследования приоритета ядро о владельце не знает и ничего не передаёт:
блокировка погибшего остаётся занятой, и её забирает следующий претендент
(`@anchor:nonrobust-mutex-takeover`,
docs/engineering/libmdbx-invariants/lemma-nonrobust-mutex-takeover.md).

Границы:

- Вид мьютекса записан в нём самом. Регион, созданный прежней сборкой,
  сохраняет наследование приоритета, пока все процессы не закроют БД и следующий
  не откроет её заново; у мёртвого владельца такой мьютекс не забирают. Новый
  регион защищает и процессы сборки 2008, которые к нему подключились (сигнатура
  lock-файла у флаворов общая), но забрать блокировку мёртвого может только
  процесс сборки 2001.
- Цена — инверсия приоритетов в этом флаворе не предотвращается.

Проверка: `dead_owner.writers_exclude_each_other_after_writer_death`,
`dead_owner.surviving_opener_after_writer_death` и
`lock_events.contention_capture` (tests/ut/durability/) в клетках
`linux-lock-2001-gcc` и `linux-lock-2001-clang`; там же идёт сценарий исходного
инцидента `smoke-fault`.
