/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#if !(defined(_WIN32) || defined(_WIN64) || defined(_WINDOWS))

/*----------------------------------------------------------------------------*
 * POSIX/non-Windows LCK-implementation */

#include "internals.h"

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
#include <sys/sem.h>
#include <sys/wait.h>
#endif /* MDBX_LOCKING == MDBX_LOCKING_SYSV */

/* Описание реализации блокировок для POSIX & Linux:
 *
 * lck-файл отображается в память, в нём организуется таблица читателей и
 * размещаются совместно используемые posix-мьютексы (futex). Посредством
 * этих мьютексов (см struct lck_t) реализуются:
 *  - Блокировка таблицы читателей для регистрации,
 *    т.е. функции lck_rdt_lock() и lck_rdt_unlock().
 *  - Блокировка БД для пишущих транзакций,
 *    т.е. функции lck_txn_lock() и lck_txn_unlock().
 *
 * Остальной функционал реализуется отдельно посредством файловых блокировок:
 *  - Первоначальный захват БД в режиме exclusive/shared и последующий перевод
 *    в операционный режим, функции lck_seize() и lck_downgrade().
 *  - Проверка присутствия процессов, работающих с БД,
 *    т.е. функции lck_livepid_set(), lck_livepid_clear() и lck_livepid_check().
 *
 * Для блокировки файлов используется fcntl(F_SETLK), так как:
 *  - lockf() оперирует только эксклюзивной блокировкой и требует
 *    открытия файла в RW-режиме.
 *  - flock() не гарантирует атомарности при смене блокировок
 *    и оперирует только всем файлом целиком.
 *  - Для контроля процессов, работающих с БД, используются однобайтовые
 *    range-блокировки lck-файла посредством fcntl(F_SETLK). При этом
 *    в качестве позиции используется pid процесса. Если этот байт свободен,
 *    а процесс есть, проверяется такой же байт dxb-файла.
 *  - Для первоначального захвата и shared/exclusive выполняется блокировка
 *    основного файла БД и при успехе lck-файла.
 *
 * ----------------------------------------------------------------------------
 * УДЕРЖИВАЕМЫЕ БЛОКИРОВКИ В ЗАВИСИМОСТИ ОТ РЕЖИМА И СОСТОЯНИЯ
 *
 * Эксклюзивный режим без lck-файла:
 *   = заблокирован весь dxb-файл посредством F_RDLCK или F_WRLCK,
 *     в зависимости от MDBX_RDONLY.
 *
 * Не-операционный режим на время пере-инициализации и разрушения lck-файла:
 *   = F_WRLCK блокировка первого байта lck-файла, другие процессы ждут её
 *     снятия при получении F_RDLCK через F_SETLKW.
 *   - блокировки dxb-файла могут меняться до снятия эксклюзивной блокировки
 *     lck-файла:
 *       + для НЕ-эксклюзивного режима блокировка pid-байта в dxb-файле
 *         посредством F_RDLCK или F_WRLCK, в зависимости от MDBX_RDONLY.
 *       + для ЭКСКЛЮЗИВНОГО режима блокировка всего dxb-файла
 *         посредством F_RDLCK или F_WRLCK, в зависимости от MDBX_RDONLY.
 *
 * ОПЕРАЦИОННЫЙ режим с lck-файлом:
 *   = F_RDLCK блокировка первого байта lck-файла, другие процессы не могут
 *     получить F_WRLCK и таким образом видят что БД используется.
 *   + F_WRLCK блокировка pid-байта в clk-файле после открытия БД.
 *   + для MDBX_LOCKING_POSIX2001 кратковременная F_WRLCK блокировка байта
 *     LCK_RESCUE_BYTE в lck-файле, пока блокировка забирается у умершего
 *     владельца, см. lck_rescue_begin(). Открывающий БД процесс ждёт её
 *     снятия, см. lck_await_rescuer().
 *   + для НЕ-эксклюзивного режима блокировка pid-байта в dxb-файле
 *     посредством F_RDLCK или F_WRLCK, в зависимости от MDBX_RDONLY.
 *   + для ЭКСКЛЮЗИВНОГО режима блокировка pid-байта всего dxb-файла
 *     посредством F_RDLCK или F_WRLCK, в зависимости от MDBX_RDONLY.
 */

#if MDBX_USE_OFDLOCKS
/* The process's one-shot choice of the fcntl op-codes, packed into a single
 * atomic word: 0 = "not chosen yet", otherwise the chosen triple with the
 * codes in the byte slots [23:16] setlk, [15:8] setlkw, [7:0] getlk. One
 * location carries the codes and the kind together, so the triple's
 * consistency is structural: a reader takes them from one acquire-load, and
 * both writers (the choice and the OFD-to-classic downgrade of lck_op())
 * publish by a single CAS of the whole word. There is no transient state and
 * nobody waits: an entrant that loses the publishing CAS, or one that a fork
 * removed together with the copying of the process, leaves the word as the
 * winner published it, or zero - and the next entrant then makes the choice
 * itself. The statement is the lemma `LEM-LCK-FCNTL-KIND-ONE-SHOT` in
 * docs/engineering/libmdbx-invariants/verification-catalog.md, which cites this anchor. */
/* @anchor: lck-fcntl-kind-one-shot */
enum {
  /* The op-codes' slots of the word. */
  fcntl_ops_setlk_shift = 16,
  fcntl_ops_setlkw_shift = 8,
  fcntl_ops_getlk_shift = 0
};

/* Every code is non-zero and fits its byte's slot, so a published word is
 * never zero (the "not chosen yet" value), and the setlk's codes of the two
 * kinds are distinct - the kind's derivation below relies on both. */
STATIC_ASSERT(MDBX_F_SETLK > 0 && MDBX_F_SETLK < 256);
STATIC_ASSERT(MDBX_F_SETLKW > 0 && MDBX_F_SETLKW < 256);
STATIC_ASSERT(MDBX_F_GETLK > 0 && MDBX_F_GETLK < 256);
STATIC_ASSERT(MDBX_F_OFD_SETLK > 0 && MDBX_F_OFD_SETLK < 256);
STATIC_ASSERT(MDBX_F_OFD_SETLKW > 0 && MDBX_F_OFD_SETLKW < 256);
STATIC_ASSERT(MDBX_F_OFD_GETLK > 0 && MDBX_F_OFD_GETLK < 256);
STATIC_ASSERT(MDBX_F_OFD_SETLK != MDBX_F_SETLK);

/* The word's packed triples of the two kinds. */
enum {
  fcntl_ops_word_ofd =
      (MDBX_F_OFD_SETLK << fcntl_ops_setlk_shift) | (MDBX_F_OFD_SETLKW << fcntl_ops_setlkw_shift) | MDBX_F_OFD_GETLK,
  fcntl_ops_word_classic =
      (MDBX_F_SETLK << fcntl_ops_setlk_shift) | (MDBX_F_SETLKW << fcntl_ops_setlkw_shift) | MDBX_F_GETLK
};
static mdbx_atomic_uint32_t fcntl_ops_word;

/* The code of an op-codes' slot of a word's snapshot: the one implementation
 * shared by the accessors below and by the downgrade of lck_op(). */
static __always_inline int fcntl_ops_code(const uint32_t word, const unsigned shift) {
  return (int)((word >> shift) & 0xff);
}

/* The readers' accessors: one acquire-load of the word, this operation's code
 * out of it. On the leg without the per-descriptor locks these are the
 * literals (there is nothing to choose), so the users' bodies stay shared. */
static __always_inline int op_setlk(void) {
  return fcntl_ops_code(atomic_load32(&fcntl_ops_word, mo_AcquireRelease), fcntl_ops_setlk_shift);
}

static __always_inline int op_setlkw(void) {
  return fcntl_ops_code(atomic_load32(&fcntl_ops_word, mo_AcquireRelease), fcntl_ops_setlkw_shift);
}

static __always_inline int op_getlk(void) {
  return fcntl_ops_code(atomic_load32(&fcntl_ops_word, mo_AcquireRelease), fcntl_ops_getlk_shift);
}

/* The command's classification by value, for the decisions of lck_op(): the
 * call is decided by the code it was passed - the caller's single observation
 * of the word - and lck_op() does not re-read the word, for a concurrent
 * downgrade could flip it between the caller's accessor and the check and
 * turn a decision false (a successful GETLK taken for a SETLK's success, an
 * EINTR of a blocking SETLKW taken for a non-blocking one's). Both kinds'
 * codes are accepted: a code captured before the downgrade keeps its
 * command's meaning, the downgrade changes the kind alone. */
#define cmd_getlk_p(cmd) ((cmd) == MDBX_F_OFD_GETLK || (cmd) == MDBX_F_GETLK)
#define cmd_setlkw_p(cmd) ((cmd) == MDBX_F_OFD_SETLKW || (cmd) == MDBX_F_SETLKW)

/* Whether the process runs on the classic (per-process) fcntl-locks, for which
 * a close of any descriptor of a file drops all the locks the process holds on
 * it: the kind is derived from the word's setlk code, which the choice at
 * runtime by choice_fcntl() below has put there. The relaxed load is enough:
 * the concurrent OFD-to-classic downgrade (the CAS of
 * `@anchor:lck-op-ofd-downgrade`) can only turn a stale view into a
 * pre-downgrade one - "not classic" against a word already classic, never
 * the reverse - and every consumer either follows an acquire observation of
 * the chosen word in its own thread, or needs no ordering for its answer.
 * The consumers, each with its sufficiency:
 *  - the op-code accessors (op_setlk(), op_setlkw(), op_getlk()) read the
 *    word acquire-loaded at every lck_op() entry, and their callers reach
 *    them after choice_fcntl_once() made the word non-zero (osal_lockfile(),
 *    lck_seize(), the choice entries below), so a non-zero read is ordered
 *    and a zero word is the unchosen base the sites already handle;
 *  - lck_classic_locks() (`@anchor:lck-choice-entry-lck-classic-locks`)
 *    makes the choice and acquire-loads before its read; its callers are the
 *    three refusal gates of mdbx_env_deleteW() (src/api-env.c) - the
 *    lck-identity stat gate, the window's re-check after the lck-file's
 *    open, and the dxb gate
 *    (`@anchor:env-delete-dxb-classic-sibling-refusal`) - each reading the
 *    kind fresh at its own point of decision, no cached value in between: a
 *    stale "not classic" at the first gate skips the pathname-keyed lookup
 *    and leaves the lck identity unformed, and the second gate runs exactly
 *    when that identity is still unset, re-reading the word after the
 *    lck-file's open - so the deletion is refused all the same wherever the
 *    lck-file exists (the whole-file lock is no guard under the classic
 *    kind, the per-process locks never conflicting within a process), and
 *    the dxb gate re-reads before its own search;
 *  - lck_sibling_restore()
 *    (`@anchor:lck-choice-entry-lck-sibling-restore`) makes the choice
 *    before its read and returns early on "not classic" - under the
 *    per-descriptor locks a close drops nothing of the sibling's locks;
 *  - lck_classic_chosen() reads the same word with no choice made (the why
 *    is stated at its definition), and its callers are exactly the two
 *    dxb-search gates of rthc_drown() (src/rthc.c,
 *    `@anchor:rthc-drown-lckless-neighbor-fallback` and
 *    `@anchor:rthc-drown-lckless-dxb-neighbor`): each pairs the kind with
 *    the environment's own dxb identity being set, the search handing the
 *    found neighbor to the restore loop of lck_destroy(), which re-reads
 *    the kind under the same drown - a stale "not classic" at a gate leaves
 *    the search unrun in the same two windows the bullets above and below
 *    name, where the process holds no classic locks of its own and the
 *    close drops nothing;
 *  - lck_destroy(): its own-locks drown ops go through the acquire
 *    accessors and run only after a seize of this process made the choice -
 *    unless the process has no seize-made choice at all: an open that fails
 *    between its rthc_register() and the choice - the neighbor refusal of
 *    lck_setup(), a failed lck-file open, the WSL1 refusal at the head of
 *    lck_seize() before its choice_fcntl_once() - reaches lck_destroy()
 *    with the word still zero, where op_setlk() reads 0 and the kernel
 *    takes cmd 0 for F_DUPFD with the flock pointer as its argument: an
 *    EINVAL in the usual case, the pointer out of the descriptor range, or
 *    a success in the rare one, the pointer inside it - logged nowhere
 *    either way (the drown only VERBOSEs its outcome), and
 *    classic_locks_p() reads false skipping the restore - that environment
 *    took no file locks of its own, the seize having refused before any
 *    locking, so there is nothing of its own to restore; the same zero word
 *    gates the dxb restore loop, which the failed-open cleanup reaches from
 *    a process with no seize-made choice as well: no lck_op() of the
 *    process has run before the choice, so the process holds no classic
 *    locks on any file - the siblings' classic locks being this process's
 *    own - and the close dropped nothing;
 *  - two consumers return without lck_op(): the early `return
 *    MDBX_SUCCESS` of lck_sibling_restore() and the skipped inline dxb
 *    restore of lck_destroy() - their safety in that window rests on the
 *    timing argument alone, and a timing argument it is, not a
 *    happens-before relation (an acquire load would not establish it): a
 *    classic-coded lock exists only once an lck_op() that has read the
 *    word after that CAS - the downgrader's own retry or any later caller -
 *    has completed its placing syscall, and a read that still answers "not
 *    classic" past the CAS is one issued within the CAS's propagation delay,
 *    the window its flight over the coherent memory takes and the placing
 *    syscall outlasts; both consumers read the word sequenced after their
 *    own close(), so a skipped restore that was needed would take the
 *    placing syscall to complete inside that propagation delay - the two
 *    windows do not overlap on coherent memory. A stale "not classic" at
 *    lck_classic_locks() is bounded by the gates' re-reads above, not by
 *    timing. The corners this timing does not bound are not proven away
 *    here. */
#define classic_locks_p()                                                                                              \
  (fcntl_ops_code(atomic_load32(&fcntl_ops_word, mo_Relaxed), fcntl_ops_setlk_shift) == MDBX_F_SETLK)

/*> dist-cutoff-begin */
/* The tests' one-shot delay of the choice, armed through the testing API
 * (mdbx_tst_lck_choice_delay(), tests/api.h): the next entrant into the
 * choice sleeps the armed milliseconds between the word's zero-load and the
 * publishing CAS, making the choice's window wide enough for the regression
 * unit to hit the race deterministically - the racing entries and a fork land
 * inside it together. Consumed by the entrant that consults it (one-shot), so
 * a child forked in the window inherits no armed delay and makes its own
 * choice without it; no-op otherwise - no cost beyond one relaxed load on
 * this cold path. Dev-only: the only caller is tests/api.c, which is cut from
 * the amalgamated sources, and the armed state and the consult below follow
 * it under the same cutoff. */
static mdbx_atomic_uint32_t tst_choice_delay_ms;

MDBX_INTERNAL int lck_tst_choice_delay(const unsigned ms) {
  /* The cap keeps the consult's milliseconds-to-microseconds product inside
   * the useconds_t range: the tests arm sane hundreds, the cap is about 71.6
   * minutes. */
  atomic_store32(&tst_choice_delay_ms, (ms < UINT32_MAX / 1000u) ? ms : (UINT32_MAX / 1000u), mo_AcquireRelease);
  return MDBX_SUCCESS;
}

/* The tests' hold of the next lck_op() entry, armed through the testing API
 * (mdbx_tst_lck_op_hold_arm(), tests/api.h): the entrant that finds the arm
 * consumes it, reports itself by the hit word and spins until the test
 * releases it (mdbx_tst_lck_op_hold_release()), holding the window between
 * the caller's capture of the op-code and lck_op()'s decisions - the
 * regression unit lands its forced downgrade inside it. Dev-only: the
 * consult costs one relaxed load on every lck_op() call of the dev tree -
 * the CAS runs only when that load finds the arm - and in the builds
 * without the hooks there is neither a branch nor a barrier of the hold:
 * the state and the consult below follow the testing API under the same
 * cutoff, and the amalgamated lck_op() carries no trace of it. */
static mdbx_atomic_uint32_t tst_op_hold_armed, tst_op_hold_hit, tst_op_hold_release;

MDBX_INTERNAL int lck_tst_lck_op_hold_arm(void) {
  atomic_store32(&tst_op_hold_release, 0, mo_Relaxed);
  atomic_store32(&tst_op_hold_hit, 0, mo_Relaxed);
  atomic_store32(&tst_op_hold_armed, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

MDBX_INTERNAL int lck_tst_lck_op_hold_hit(void) {
  return atomic_load32(&tst_op_hold_hit, mo_AcquireRelease) ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE;
}

MDBX_INTERNAL int lck_tst_lck_op_hold_release(void) {
  atomic_store32(&tst_op_hold_release, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

static __always_inline void tst_op_hold_consult(void) {
  /* The relaxed load gates the CAS: one relaxed load on every call, the
   * locked RMW only when the arm is found. The relaxed order is enough: a
   * stale zero only skips the CAS - the same state as a failed one - and
   * the CAS carries the ordering of the armed path itself. */
  if (unlikely(atomic_load32(&tst_op_hold_armed, mo_Relaxed) != 0) && atomic_cas32(&tst_op_hold_armed, 1, 0)) {
    atomic_store32(&tst_op_hold_hit, 1, mo_AcquireRelease);
    while (atomic_load32(&tst_op_hold_release, mo_AcquireRelease) == 0)
      atomic_yield();
  }
}

/* The tests' read-only probe of the one-shot word's state: MDBX_RESULT_TRUE
 * while the word is unchosen (zero - the next entrant makes the choice with
 * the debug flags of its moment), MDBX_RESULT_FALSE once a triple is
 * published. Unlike the forced downgrade below it writes nothing: the
 * whole-binary premise probe of first-open-choice-race-gh0891 asks for the
 * state the forked children inherit, and the ask must not disturb it - a
 * destructive probe here would make the ask, not the answer, choose the
 * classic leg for the rest of the process. Dev-only: the only caller is
 * tests/api.c, cut from the amalgamated sources. */
MDBX_INTERNAL int lck_tst_fcntl_ops_unchosen(void) {
  return atomic_load32(&fcntl_ops_word, mo_AcquireRelease) == 0 ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE;
}

/* The tests' forced OFD-to-classic downgrade of the one-shot word: the same
 * CAS as the real downgrade of lck_op() (@anchor:lck-op-ofd-downgrade), so
 * the unit's leg lands a real-shaped kind-flip inside the held probe's
 * window. MDBX_NOTFOUND says the word was not the OFD triple and there is
 * nothing to force - the process runs the classic leg already (the run-time
 * downgrade fired at the first locks), or the word is still zero and the
 * choice has not been made yet: the forced downgrade flips an existing OFD
 * choice alone, it never makes the choice. MDBX_NOTFOUND, not
 * MDBX_RESULT_FALSE, for the latter is MDBX_SUCCESS's alias, and a refused
 * force must be distinguishable from a performed one. Dev-only: the only
 * caller is tests/api.c, cut from the amalgamated sources. */
MDBX_INTERNAL int lck_tst_fcntl_ops_downgrade(void) {
  return atomic_cas32(&fcntl_ops_word, fcntl_ops_word_ofd, fcntl_ops_word_classic) ? MDBX_SUCCESS : MDBX_NOTFOUND;
}

/*< dist-cutoff-end */

__cold static void choice_fcntl(void) {
  /* The word is zero only until the choice is published, and a non-zero word
   * is the final answer of this process: there is nothing to wait out, the
   * readers take the winner's word (or a concurrent downgrade's) as it is. */
  if (atomic_load32(&fcntl_ops_word, mo_AcquireRelease) != 0)
    return;
  /*> dist-cutoff-begin */
  /* The one-shot delay armed by the tests, see tst_choice_delay_ms above: it
   * holds this entrant between the zero-load above and the publishing CAS
   * below, so the racing entries and a fork land inside the window together
   * with it. Consumed here, so a child forked in the window inherits no
   * armed delay and makes its own choice without it. */
  const uint32_t delay = atomic_load32(&tst_choice_delay_ms, mo_Relaxed);
  if (unlikely(delay != 0) && atomic_cas32(&tst_choice_delay_ms, delay, 0))
    usleep(delay * 1000u) /* no overflow: the setter caps the armed value */;
  /*< dist-cutoff-end */
  /* Two threads' concurrent first opens (and the other paths that reach the
   * choice, see choice_fcntl_once() below) used to enter this one-shot work
   * in parallel - the loser's assert fired (a MDBX_PANIC in a checked build),
   * and with the process's debug flags changed between the entries the
   * interleaved writes could leave the op-codes mixed, breaking every later
   * lock operation of the process. Here the compute is local and the
   * publication is one CAS of the whole word: the first publisher wins, a
   * loser's CAS fails for the word is no longer zero, and its readers take
   * the winner's word - there is nothing left to interleave. */
  const uint32_t chosen = ((globals.runtime_flags & MDBX_DBG_LEGACY_MULTIOPEN) == 0
#if defined(__linux__) || defined(__gnu_linux__)
                           && globals.linux_kernel_version > 0x030f0000 /* OFD locks are available since 3.15, but
                                                                           engages here only for 3.16 and later kernels
                                                                           (i.e. LTS) because of reliability reasons */
#endif                                                                  /* linux */
                           )
                              ? fcntl_ops_word_ofd
                              : fcntl_ops_word_classic;
  (void)atomic_cas32(&fcntl_ops_word, 0, chosen);
}

/* Makes the process's one-shot choice of the op-codes when it is not made
 * yet, with the debug flags of this moment: a MDBX_DBG_LEGACY_MULTIOPEN set
 * later does not apply to the process any more. The paths that can run
 * before the process's first seize make the choice here: osal_lockfile(),
 * lck_seize() and lck_classic_locks() would otherwise take the unchosen word
 * for the per-descriptor locks, and lck_sibling_restore() makes it for the
 * early one-shot determinism alone, its outcome being the same either way.
 * The other users reach the op-codes only after a seize - except the
 * destruction of an environment whose open failed before the choice (the
 * neighbor refusal of lck_setup(), a failed lck-file open, the WSL1 refusal
 * at the head of lck_seize() above its choice_fcntl_once()): it reaches
 * lck_destroy() with the word still zero, where the accessors read 0 - the
 * kernel takes cmd 0 for F_DUPFD with the flock pointer as its argument,
 * an EINVAL in the usual case or a success where the pointer lands inside
 * the descriptor range (see classic_locks_p() above) - and nothing is
 * logged at the ERROR level - and classic_locks_p() reads false - the
 * behavior of the unchosen base, see classic_locks_p() above. */
__cold static void choice_fcntl_once(void) {
  if (unlikely(atomic_load32(&fcntl_ops_word, mo_AcquireRelease) == 0))
    /* Not chosen yet: make the choice - the publishing CAS of choice_fcntl()
     * puts this entrant's triple, or fails for a concurrent entrant has
     * published its own while this one was computing, and the readers take
     * the winner's word either way. */
    choice_fcntl();
}
#else
#define op_setlk() MDBX_F_SETLK
#define op_setlkw() MDBX_F_SETLKW
#define op_getlk() MDBX_F_GETLK
/* There are no per-descriptor (OFD) locks in the build: only the classic
 * (per-process) fcntl-locks, and nothing to choose. */
#define classic_locks_p() (true)
#define choice_fcntl_once() ((void)0)
/* The classification by value of lck_op(): only the classic codes are ever
 * passed here, so it is the plain literal comparison (the word is not
 * re-read, see the OFD leg above). */
#define cmd_getlk_p(cmd) ((cmd) == MDBX_F_GETLK)
#define cmd_setlkw_p(cmd) ((cmd) == MDBX_F_SETLKW)
/*> dist-cutoff-begin */
/* No choice exists on this leg, so the tests' hooks refuse: the testing
 * API's mdbx_tst_lck_choice_delay(), mdbx_tst_lck_op_hold_arm()/
 * mdbx_tst_lck_op_hold_hit()/mdbx_tst_lck_op_hold_release(),
 * mdbx_tst_lck_fcntl_ops_downgrade() and mdbx_tst_lck_fcntl_ops_unchosen()
 * forward here unchanged, and a zero arming doubles as the choice's
 * availability probe. The consult of
 * lck_op() below is nothing here: there is no armed state to hold.
 * Dev-only: the caller is tests/api.c, cut from the amalgamated sources. */
MDBX_INTERNAL int lck_tst_choice_delay(unsigned ms) {
  (void)ms;
  return MDBX_ENOSYS;
}
MDBX_INTERNAL int lck_tst_lck_op_hold_arm(void) { return MDBX_ENOSYS; }
MDBX_INTERNAL int lck_tst_lck_op_hold_hit(void) { return MDBX_ENOSYS; }
MDBX_INTERNAL int lck_tst_lck_op_hold_release(void) { return MDBX_ENOSYS; }
MDBX_INTERNAL int lck_tst_fcntl_ops_downgrade(void) { return MDBX_ENOSYS; }
MDBX_INTERNAL int lck_tst_fcntl_ops_unchosen(void) { return MDBX_ENOSYS; }
#define tst_op_hold_consult() ((void)0)
/*< dist-cutoff-end */
#endif /* MDBX_USE_OFDLOCKS */

bool lck_classic_locks(void) {
  /* The choice is made here too: the deletion reaches this predicate before
   * the process's first seize when a concurrent first open of another thread
   * has registered the sibling and published its lck descriptor, but has not
   * seized yet. */
  /* @anchor: lck-choice-entry-lck-classic-locks */
  choice_fcntl_once();
  return classic_locks_p();
}

bool lck_classic_chosen(void) {
  /* No choice_fcntl_once() here, unlike lck_classic_locks() above: the
   * callers only skip work the kind keys (the two dxb neighbor searches of
   * the drown, src/rthc.c), and making the choice at such a gate
   * would publish a word the failed-open cleanup paths expect to find zero
   * (see choice_fcntl_once() above for what the unchosen base does). Before
   * the choice no lck_op() of the process has run, so the process holds no
   * classic locks on any file - the siblings' classic locks are this
   * process's own - and there is nothing for the gated work to do. In the
   * build without the per-descriptor locks classic_locks_p() reads true
   * before the choice as well: the classic kind is the only one there, and
   * the gated work is right to run. */
  return classic_locks_p();
}

int lck_op(const mdbx_filehandle_t fd, int cmd, const int lck, const off_t offset, off_t len) {
  STATIC_ASSERT(sizeof(off_t) >= sizeof(void *) && sizeof(off_t) >= sizeof(size_t));
#if defined(__ANDROID_API__) && __ANDROID_API__ < 24
  STATIC_ASSERT_MSG((sizeof(off_t) * CHAR_BIT == MDBX_WORDBITS),
                    "The bitness of system `off_t` type is mismatch. Please "
                    "fix build and/or NDK configuration.");
#endif /* Android && API < 24 */
  ASSERT(offset >= 0 && len > 0);
  ASSERT((uint64_t)offset < (uint64_t)INT64_MAX && (uint64_t)len < (uint64_t)INT64_MAX &&
         (uint64_t)(offset + len) > (uint64_t)offset);

  ASSERT((uint64_t)offset < (uint64_t)OFF_T_MAX && (uint64_t)len <= (uint64_t)OFF_T_MAX &&
         (uint64_t)(offset + len) <= (uint64_t)OFF_T_MAX);

  ASSERT((uint64_t)((off_t)((uint64_t)offset + (uint64_t)len)) == ((uint64_t)offset + (uint64_t)len));

  /*> dist-cutoff-begin */
  /* The tests' hold of this entry, see tst_op_hold_consult() above: consumed
   * here, before the fcntl call, so the window the regression unit lands its
   * downgrade into stretches from the caller's capture of the op-code. */
  tst_op_hold_consult();
  /*< dist-cutoff-end */
  jitter4testing(true);
  for (;;) {
    MDBX_STRUCT_FLOCK lock_op = {.l_type = lck, .l_whence = SEEK_SET, .l_start = offset, .l_len = len};
    STATIC_ASSERT_MSG(sizeof(off_t) <= sizeof(lock_op.l_start) && sizeof(off_t) <= sizeof(lock_op.l_len) &&
                          OFF_T_MAX == (off_t)OFF_T_MAX,
                      "Support for large/64-bit-sized files is misconfigured "
                      "for the target system and/or toolchain. "
                      "Please fix it or at least disable it completely.");
    int rc = MDBX_FCNTL(fd, cmd, &lock_op);
    jitter4testing(true);
    if (rc != -1) {
      if (cmd_getlk_p(cmd)) {
        ASSERT(lock_op.l_pid != getpid());
        /* Checks liveness of a process working with DB, by pid. Returns:
         *   MDBX_RESULT_TRUE   - if pid is live (the process holds a lock).
         *   MDBX_RESULT_FALSE  - if pid is dead (a lock could be placed). */
        return (lock_op.l_type == F_UNLCK) ? MDBX_RESULT_FALSE : MDBX_RESULT_TRUE;
      }
      return MDBX_SUCCESS;
    }
    rc = errno;
#if MDBX_USE_OFDLOCKS
    if (ignore_enosys_and_einval(rc) == MDBX_RESULT_TRUE &&
        (cmd == MDBX_F_OFD_SETLK || cmd == MDBX_F_OFD_SETLKW || cmd == MDBX_F_OFD_GETLK)) {
      /* fallback to non-OFD locks: the one-shot downgrade of the word, the
       * OFD triple to the classic one (the second writer of the one-shot, see
       * `@anchor:lck-fcntl-kind-one-shot`
       * (docs/engineering/libmdbx-invariants/verification-catalog.md)). One CAS publishes the
       * whole word, so no reader can take the two kinds' codes mixed: a
       * failed CAS means a concurrent downgrade has published the same
       * classic triple already, and either way the word carries it now. */
      /* @anchor: lck-op-ofd-downgrade */
      (void)atomic_cas32(&fcntl_ops_word, fcntl_ops_word_ofd, fcntl_ops_word_classic);
      /* The retry takes this operation's code from the word: a downgrade
       * can no longer be concurrent with it (the word's transitions end at
       * the classic triple), so the code read here is the final one of this
       * process. */
      const uint32_t word = atomic_load32(&fcntl_ops_word, mo_AcquireRelease);
      cmd = (cmd == MDBX_F_OFD_SETLK)    ? fcntl_ops_code(word, fcntl_ops_setlk_shift)
            : (cmd == MDBX_F_OFD_SETLKW) ? fcntl_ops_code(word, fcntl_ops_setlkw_shift)
                                         : fcntl_ops_code(word, fcntl_ops_getlk_shift);
      continue;
    }
#endif /* MDBX_USE_OFDLOCKS */
    if (rc != EINTR || cmd_setlkw_p(cmd)) {
      ASSERT(MDBX_IS_ERROR(rc));
      /* EACCES from fcntl() means a lock contention, not a permission problem. */
      return (rc == EACCES) ? EBUSY : rc;
    }
  }
}

static int lck_setlk_with3retries(const mdbx_filehandle_t fd, const int lck, const off_t offset, off_t len) {
  ASSERT(lck != F_UNLCK);
  int retry_left = 3;
#if defined(__ANDROID_API__)
  retry_left *= 3;
#endif /* Android */
  while (true) {
    int rc = lck_op(fd, op_setlk(), lck, offset, len);
    if (!osal_is_sharing_violation_error(rc) || --retry_left < 1)
      return rc;
#if defined(__ANDROID_API__)
    if (retry_left == 5 || retry_left == 3) {
      usleep(1000 * 42 / 2);
      continue;
    }
#endif /* Android */
    if (osal_yield())
      return rc;
  }
}

int osal_lockfile(mdbx_filehandle_t fd, bool wait) {
  /* @anchor: lck-choice-entry-osal-lockfile */
  choice_fcntl_once();
  const int rc = lck_op(fd, wait ? op_setlkw() : op_setlk(), F_WRLCK, 0, OFF_T_MAX);
  return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
}

int lck_livepid_set(MDBX_env *env) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);
  ASSERT(env->pid > 0);
  if (unlikely(osal_getpid() != env->pid))
    return MDBX_PANIC;
  const int rc = lck_op(env->lck_mmap.fd, op_setlk(), F_WRLCK, env->pid, 1);
  return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
}

int lck_livepid_clear(MDBX_env *env) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);
  ASSERT(env->pid > 0);
  return lck_op(env->lck_mmap.fd, op_setlk(), F_UNLCK, env->pid, 1);
}

int lck_livepid_check(MDBX_env *env, uint32_t pid) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);
  ASSERT(env->lazy_fd != INVALID_HANDLE_VALUE);
  ASSERT(pid > 0);
  const int rc = lck_op(env->lck_mmap.fd, op_getlk(), F_WRLCK, pid, 1);
  if (rc != MDBX_RESULT_FALSE || pid == (uint32_t)env->pid || !osal_pid_exists(pid))
    return rc;
  /* The byte of the lck-file is free, but the process exists, and it is another
   * one. It is a zombie, or a stranger which was given the pid of a dead one, or
   * it is alive and has lost the byte, for a moment or for longer: the classic
   * locks are dropped by a close of any descriptor of the file. But it holds the
   * same byte of the data-file (lck_seize()), and lck_destroy() takes that one
   * back before it closes the lck-file. So who has not found the first byte,
   * finds the second one, if it asks in this order, see
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1318. */
  return lck_op(env->lazy_fd, op_getlk(), F_WRLCK, pid, 1);
}

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
int lck_livepid_lookup(const mdbx_filehandle_t fd, const uint32_t from, const uint32_t to, uint32_t *pid) {
  ASSERT(from > 0 && from < to && to <= LCK_RESCUE_BYTE);
  /* The op-code is settled: the environment has got its own locks by lck_op(). */
  MDBX_STRUCT_FLOCK probe = {
      .l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = (off_t)from, .l_len = (off_t)(to - from)};
  if (unlikely(MDBX_FCNTL(fd, op_getlk(), &probe) == -1))
    return errno;
  if (probe.l_type == F_UNLCK)
    return MDBX_RESULT_FALSE;
  if (unlikely(probe.l_start < (off_t)from || probe.l_start >= (off_t)to))
    return MDBX_BUSY;
  *pid = (uint32_t)probe.l_start;
  return MDBX_RESULT_TRUE;
}

/* The file lock is among the processes. The rthc_lock() is for the threads of this
 * one, and for the classic file locks as well: a close of any descriptor of the
 * lck-file would release the byte, but it is made under the rthc_lock() too. The
 * one who opens the DB, and has not got the liveness byte yet, holds it already. */
int lck_rescue_begin(MDBX_env *env) {
  STATIC_ASSERT(LCK_RESCUE_BYTE < OFF_T_MAX);
  if (env->registered_livepid && !rthc_trylock())
    return MDBX_BUSY;
  int err = MDBX_SUCCESS;
  MPROBE_FAULT(lck_rescue_err, err);
  if (likely(err == MDBX_SUCCESS))
    err = lck_op(env->lck_mmap.fd, op_setlk(), F_WRLCK, LCK_RESCUE_BYTE, 1);
  if (likely(err == MDBX_SUCCESS))
    return MDBX_SUCCESS;
  if (env->registered_livepid)
    rthc_unlock();
  if (osal_is_sharing_violation_error(err))
    return MDBX_BUSY;
  ERROR("%s, err %u", "rescue-lock", err);
  return err;
}

int lck_rescue_end(MDBX_env *env) {
  int err = lck_op(env->lck_mmap.fd, op_setlk(), F_UNLCK, LCK_RESCUE_BYTE, 1);
  MPROBE_FAULT(lck_rescue_end_err, err);
  if (env->registered_livepid)
    rthc_unlock();
  if (unlikely(err != MDBX_SUCCESS))
    ERROR("%s, err %u", "rescue-unlock", err);
  return err;
}
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

/*---------------------------------------------------------------------------*/

#if MDBX_LOCKING > MDBX_LOCKING_SYSV && MDBX_LOCKING != MDBX_LOCKING_FUTEX
int lck_ipclock_stubinit(MDBX_env *env, osal_ipclock_t *ipc) {
  (void)env;
#if MDBX_LOCKING == MDBX_LOCKING_POSIX1988
  return sem_init(ipc, false, 1) ? errno : 0;
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008
  return pthread_mutex_init(ipc, nullptr);
#else
#error "FIXME"
#endif
}

int lck_ipclock_destroy(osal_ipclock_t *ipc) {
#if MDBX_LOCKING == MDBX_LOCKING_POSIX1988
  return sem_destroy(ipc) ? errno : 0;
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008
  const int err = pthread_mutex_destroy(ipc);
  /* A mutex which is still held is left by a dead owner, for only the last
   * user destroys the mutexes, see lck_destroy(). */
  return (MDBX_LOCKING == MDBX_LOCKING_POSIX2001 && err == EBUSY) ? MDBX_SUCCESS : err;
#else
#error "FIXME"
#endif
}
#endif /* MDBX_LOCKING > MDBX_LOCKING_SYSV, != MDBX_LOCKING_FUTEX */

static int check_fstat(MDBX_env *env) {
  struct stat st;

  int rc = MDBX_SUCCESS;
  if (fstat(env->lazy_fd, &st)) {
    rc = errno;
    ERROR("fstat(%s), err %d", "DXB", rc);
    return rc;
  }

  if (!S_ISREG(st.st_mode) || st.st_nlink < 1) {
#ifdef EBADFD
    rc = EBADFD;
#else
    rc = EPERM;
#endif
    ERROR("%s %s, err %d", "DXB", (st.st_nlink < 1) ? "file was removed" : "not a regular file", rc);
    return rc;
  }

  if (st.st_size < (off_t)(MDBX_MIN_PAGESIZE * NUM_METAS)) {
    VERBOSE("dxb-file is too short (%u), exclusive-lock needed", (unsigned)st.st_size);
    rc = MDBX_RESULT_TRUE;
  }

  //----------------------------------------------------------------------------

  if (fstat(env->lck_mmap.fd, &st)) {
    rc = errno;
    ERROR("fstat(%s), err %d", "LCK", rc);
    return rc;
  }

  if (!S_ISREG(st.st_mode) || st.st_nlink < 1) {
#ifdef EBADFD
    rc = EBADFD;
#else
    rc = EPERM;
#endif
    ERROR("%s %s, err %d", "LCK", (st.st_nlink < 1) ? "file was removed" : "not a regular file", rc);
    return rc;
  }

  /* Checking file size for detect the situation when we got the shared lock
   * immediately after lck_destroy(). */
  if (st.st_size < (off_t)(sizeof(lck_t) + sizeof(reader_slot_t))) {
    VERBOSE("lck-file is too short (%u), exclusive-lock needed", (unsigned)st.st_size);
    rc = MDBX_RESULT_TRUE;
  }

  return rc;
}

/* The deadline of the lck_seize()'s bounded waits against a dxb-file lock
 * collision, in seconds for osal_16dot16_to_monotime(): the transient holders
 * - a kernel's file-lock recovery or another process's briefly overlapping
 * hold - release within an open's duration, a millisecond-scale affair even
 * under load, while the permanent ones - a without-lck process (it takes the
 * whole dxb and releases nothing until its close), or under the
 * per-description (OFD) op-codes this process's own sibling environment whose
 * descriptions conflict on the byte - never go away. Two seconds cross the
 * transient window with a wide margin and bound the permanent holder's freeze
 * to the budget the user's open already tolerates on the neighboring legs of
 * the same seize. A POSIX-2001 open waits by the same measure for the rescuer
 * of a lock, see lck_await_rescuer(). */
#define LCK_SEIZE_COLLISION_DEADLINE 2 /* seconds */

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
/* The last step of a cooperative seize: the rescuer finishes, if there is one now
 * (lck_rescue_begin()). It could have looked through the processes before this one
 * locked the byte of its pid in the data-file. And if a thread of this process had
 * held the lock before that, then released it and closed the DB, it must not lock
 * the mutex again until the rescuer has finished: it would be taken for a dead
 * owner, and robbed. */
__cold static int lck_await_rescuer(MDBX_env *env) {
  const uint64_t since = osal_monotime();
  int rc;
  while ((rc = lck_op(env->lck_mmap.fd, op_getlk(), F_WRLCK, LCK_RESCUE_BYTE, 1)) == MDBX_RESULT_TRUE) {
    if (osal_monotime() - since > osal_16dot16_to_monotime(LCK_SEIZE_COLLISION_DEADLINE * 65536))
      return MDBX_BUSY /* the rescuer is stopped, otherwise it takes microseconds */;
    usleep(1000);
  }
  return rc;
}
#else
#define lck_await_rescuer(env) MDBX_RESULT_FALSE
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

__cold int lck_seize(MDBX_env *env) {
  ASSERT(env->lazy_fd != INVALID_HANDLE_VALUE);
  if (unlikely(osal_getpid() != env->pid))
    return MDBX_PANIC;

  int rc = MDBX_SUCCESS;
#if defined(__linux__) || defined(__gnu_linux__)
  if (unlikely(globals.running_on_WSL1)) {
    rc = ENOLCK /* No record locks available */;
    ERROR("%s, err %u",
          "WSL1 (Windows Subsystem for Linux) is mad and trouble-full, "
          "injecting failure to avoid data loss",
          rc);
    return rc;
  }
#endif /* Linux */

  /* @anchor: lck-choice-entry-lck-seize */
  choice_fcntl_once();

  if (env->lck_mmap.fd == INVALID_HANDLE_VALUE) {
    /* LY: without-lck mode (e.g. exclusive or on read-only filesystem) */
    rc = lck_setlk_with3retries(env->lazy_fd, (env->flags & MDBX_RDONLY) ? F_RDLCK : F_WRLCK, 0, OFF_T_MAX);
    if (rc != MDBX_SUCCESS) {
      ERROR("%s, err %u", "without-lck", rc);
      eASSERT0(env, MDBX_IS_ERROR(rc));
      return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
    }
    return MDBX_RESULT_TRUE /* Done: return with exclusive locking. */;
  }

  /* The deadline for the dxb-collision retries: we hold the LCK exclusively, so a holder of the dxb is
   * either transient, such as a neighbour restoring its locks, or a process in without-lck mode, which will
   * not go away by retrying. */
  uint64_t dxb_collision_since = 0;
retry:
  if (rc == MDBX_RESULT_TRUE) {
    rc = lck_op(env->lck_mmap.fd, op_setlk(), F_UNLCK, 0, 1);
    if (rc != MDBX_SUCCESS) {
      ERROR("%s, err %u", "unlock-before-retry", rc);
      eASSERT0(env, MDBX_IS_ERROR(rc));
      return rc;
    }
  }

  /* Firstly try to get exclusive locking.  */
  rc = lck_setlk_with3retries(env->lck_mmap.fd, F_WRLCK, 0, 1);
  if (rc == MDBX_SUCCESS) {
    rc = check_fstat(env);
    if (MDBX_IS_ERROR(rc))
      return rc;

  continue_dxb_exclusive:
    rc = lck_setlk_with3retries(env->lazy_fd, (env->flags & MDBX_RDONLY) ? F_RDLCK : F_WRLCK, 0, OFF_T_MAX);
    if (rc == MDBX_SUCCESS)
      return MDBX_RESULT_TRUE /* Done: return with exclusive locking. */;

    int err = check_fstat(env);
    if (MDBX_IS_ERROR(err))
      return err;

    /* the cause may be a collision with POSIX's file-lock recovery. */
    if (!osal_is_sharing_violation_error(rc)) {
      ERROR("%s, err %u", "dxb-exclusive", rc);
      eASSERT0(env, MDBX_IS_ERROR(rc));
      return rc;
    }

    /* Bound the retries: a without-lck holder of the dxb never goes away, so spinning forever here would
     * hang this open forever. The seize is performed without rthc_lock() (lck_setup() releases it before
     * the call, the try-shared step below says so too), so the wait wedges nothing beyond this open, and
     * the deadline is what keeps its MDBX_BUSY refusal timely. */
    /* @anchor: lck-seize-dxb-collision-deadline */
    const uint64_t now = osal_monotime();
    if (!dxb_collision_since)
      dxb_collision_since = now;
    else if (now - dxb_collision_since > osal_16dot16_to_monotime(LCK_SEIZE_COLLISION_DEADLINE * 65536))
      return MDBX_BUSY;

    /* Fallback to lck-shared */
  } else if (!osal_is_sharing_violation_error(rc)) {
    ERROR("%s, err %u", "try-exclusive", rc);
    eASSERT0(env, MDBX_IS_ERROR(rc));
    return rc;
  }

  /* Here could be one of two:
   *  - lck_destroy() from the another process was hold the lock
   *    during a destruction.
   *  - either lck_seize() from the another process was got the exclusive
   *    lock and doing initialization.
   * For distinguish these cases will use size of the lck-file later. */

  /* Wait for lck-shared now. Here may be await during transient processes, for instance until another
   * competing process doesn't call lck_downgrade(). This blocking wait cannot deadlock:
   * the seize is performed without rthc_lock(), so the exclusive holder of the lck is either another
   * process, or a sibling thread that completes its failing open and releases the lck without
   * rthc_lock(). */
  rc = lck_op(env->lck_mmap.fd, op_setlkw(), F_RDLCK, 0, 1);
  if (rc != MDBX_SUCCESS) {
    ERROR("%s, err %u", "try-shared", rc);
    eASSERT0(env, MDBX_IS_ERROR(rc));
    return rc;
  }

  rc = check_fstat(env);
  if (rc == MDBX_RESULT_TRUE)
    goto retry;
  if (rc != MDBX_SUCCESS) {
    ERROR("%s, err %u", "lck_fstat", rc);
    return rc;
  }

  /* got shared, retry exclusive */
  rc = lck_setlk_with3retries(env->lck_mmap.fd, F_WRLCK, 0, 1);
  if (rc == MDBX_SUCCESS)
    goto continue_dxb_exclusive;

  if (!osal_is_sharing_violation_error(rc)) {
    ERROR("%s, err %u", "try-exclusive", rc);
    eASSERT0(env, MDBX_IS_ERROR(rc));
    return rc;
  }

  /* Lock against another process operating in without-lck or exclusive mode.
   * Unlike the dxb-exclusive leg above, a holder of this byte may be this
   * process's own sibling environment (under the per-description OFD
   * op-codes the process's own descriptions conflict, and the holder keeps
   * the byte until its close), so no wait can outlast it: the deadline only
   * crosses a transient hold and bounds the refusal's timing, the refusal
   * itself stays the MDBX_BUSY below. */
  /* @anchor: lck-seize-lock-against-without-lck */
  uint64_t without_lck_since = 0;
  for (;;) {
    rc = lck_setlk_with3retries(env->lazy_fd, (env->flags & MDBX_RDONLY) ? F_RDLCK : F_WRLCK, env->pid, 1);
    if (likely(rc == MDBX_SUCCESS) || !osal_is_sharing_violation_error(rc))
      break;
    /* A whole-dxb holder (MDBX_EXCLUSIVE, without-lck) owns the byte 0, which is never a pid: waiting
     * cannot help, so the refusal must stay immediate. The probe runs after the first refused setlk
     * (the three immediate retries above are microseconds), so a plain join-open pays nothing for it:
     * a whole-dxb holder is refused at once, a transient holder of a single pid byte is waited out by
     * the deadline below. */
    const int probed = lck_op(env->lazy_fd, op_getlk(), F_WRLCK, 0, 1);
    if (probed != MDBX_RESULT_TRUE && probed != MDBX_RESULT_FALSE) {
      /* A failed F_GETLK is reported by its own errno, not merged into the stale sharing violation. */
      ERROR("%s, err %u", "the whole-dxb probe of the byte 0", probed);
      rc = probed;
      break;
    }
    if (probed == MDBX_RESULT_TRUE)
      break /* the whole-dxb holder never goes away: the refusal stays immediate */;
    /* @anchor: lck-seize-without-lck-deadline */
    const uint64_t now = osal_monotime();
    if (!without_lck_since)
      without_lck_since = now;
    else if (now - without_lck_since > osal_16dot16_to_monotime(LCK_SEIZE_COLLISION_DEADLINE * 65536))
      break;
    usleep(1000) /* a transient hold is an open's duration, no need to spin */;
  }
  if (rc != MDBX_SUCCESS) {
    ERROR("%s, err %u", "lock-against-without-lck", rc);
    eASSERT0(env, MDBX_IS_ERROR(rc));
    return osal_is_sharing_violation_error(rc) ? MDBX_BUSY : rc;
  }

  /* Done: return with shared locking. */
  /* @anchor: lck-seize-shared-return-false */
  return lck_await_rescuer(env);
}

int lck_downgrade(MDBX_env *env) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);
  if (unlikely(osal_getpid() != env->pid))
    return MDBX_PANIC;

  int rc = MDBX_SUCCESS;
  if ((env->flags & MDBX_EXCLUSIVE) == 0) {
    rc = lck_op(env->lazy_fd, op_setlk(), F_UNLCK, 0, env->pid);
    if (rc == MDBX_SUCCESS)
      rc = lck_op(env->lazy_fd, op_setlk(), F_UNLCK, env->pid + 1, OFF_T_MAX - env->pid - 1);
  }
  if (rc == MDBX_SUCCESS)
    rc = lck_setlk_with3retries(env->lck_mmap.fd, F_RDLCK, 0, 1);
  if (unlikely(rc != 0)) {
    ERROR("%s, err %u", "lck", rc);
    ASSERT(MDBX_IS_ERROR(rc));
    if (osal_is_sharing_violation_error(rc))
      rc = MDBX_BUSY;
  }
  return rc;
}

int lck_upgrade(MDBX_env *env, bool dont_wait) {
  ASSERT(env->lck_mmap.fd != INVALID_HANDLE_VALUE);
  if (unlikely(osal_getpid() != env->pid))
    return MDBX_PANIC;

  const int cmd = dont_wait ? op_setlk() : op_setlkw();
  int rc = lck_op(env->lck_mmap.fd, cmd, F_WRLCK, 0, 1);
  if (rc == MDBX_SUCCESS && (env->flags & MDBX_EXCLUSIVE) == 0) {
    rc = lck_op(env->lazy_fd, cmd, F_WRLCK, 0, env->pid);
    if (rc == MDBX_SUCCESS) {
      rc = lck_op(env->lazy_fd, cmd, F_WRLCK, env->pid + 1, OFF_T_MAX - env->pid - 1);
      if (rc != MDBX_SUCCESS && lck_setlk_with3retries(env->lazy_fd, F_UNLCK, 0, env->pid))
        rc = MDBX_PANIC;
    }
    if (rc != MDBX_SUCCESS && lck_setlk_with3retries(env->lck_mmap.fd, F_RDLCK, 0, 1))
      rc = MDBX_PANIC;
  }
  if (unlikely(rc != 0)) {
    /* map the would-block class to MDBX_BUSY like lck_txn_lock() does,
     * so that callers can portably detect the contention */
    if (osal_is_sharing_violation_error(rc))
      rc = MDBX_BUSY;
    ERROR("%s, err %u", "lck", rc);
    ASSERT(MDBX_IS_ERROR(rc));
  }
  return rc;
}

/* Takes the classic locks of an in-process sibling back after a close of a
 * descriptor of its lck-file (see lck.h for the contract). Under the
 * per-descriptor (OFD) locks a close drops nothing of the sibling's locks and
 * there is nothing to restore. */
__cold int lck_sibling_restore(MDBX_env *const sibling) {
  /* The one-shot choice is made here, before this path reads the op-codes:
   * a pre-seize sibling - one that has published its descriptor but not
   * seized yet, the only one this restore can reach unchosen - holds no lck
   * locks of its own, so the restore's outcome is the same whether the
   * choice stands or the unchosen word reads as "not the classic locks"
   * below. The call makes this path an entrant into the choice under the
   * held rthc_lock(); the choice's single word and its one CAS publication
   * (the fix of
   * https://github.com/Mithril-mine/libmdbx-devel/issues/891) leave nothing
   * to serialize against the concurrent first opens, so the held lock does
   * not matter here. */
  /* @anchor: lck-choice-entry-lck-sibling-restore */
  choice_fcntl_once();
  if (!classic_locks_p())
    return MDBX_SUCCESS;
  /* The process-liveness byte is taken back first, by the non-blocking
   * F_SETLK: while it is absent, only the byte of the data-file tells the live
   * sibling from a dead one, for the stale-reader cleanup and for the flavors
   * that reclaim a dead owner's lock (lck_livepid_check()). The operational
   * byte follows: an opener that has got this byte exclusively in
   * the meantime (lck_seize) makes its F_SETLKW wait, and the liveness byte
   * must not be absent for that long. When the liveness restore fails, the
   * operational byte is not taken back either: the sibling is flagged as
   * failed, and nothing then stays held for an environment that can no longer
   * run. The failure is logged here, once for every caller (lck_destroy() and
   * the closes through lck_closefile_restoring_sibling()): the result of the
   * caller's own operation is not the restore's to change, so a caller that
   * drops the code still leaves the failure in the log and the sibling
   * visibly failed. */
  int rc = sibling->registered_livepid ? lck_livepid_set(sibling) : MDBX_SUCCESS;
  if (rc == MDBX_SUCCESS)
    rc = lck_op(sibling->lck_mmap.fd, op_setlkw(), F_RDLCK, 0, 1);
  if (unlikely(rc != MDBX_SUCCESS)) {
    env_set_fatal_error(sibling);
    ERROR("%s, err %u", "the file locks of an in-process sibling are not restored after a lck-descriptor close", rc);
  }
  return rc;
}

/* The form of the classic data-file locks a neighbor holds: the whole file
 * for a lck-less one (`lck == lckless_stub()`, the same marker txn-ro.c
 * asserts) or an exclusive one, the byte of the process for a cooperative
 * one - read-write or read-only alike, for the downgrade of any
 * non-exclusive open (src/env.c, lck_downgrade()) unlocks the extent around
 * the byte and leaves the byte itself taken, of the type of the whole-file
 * lock the seize placed (`F_RDLCK` for a read-only one, src/lck-posix.c).
 * The read pass takes the read forms, the write pass the write ones
 * (lck_destroy() below): a whole-file R taken over a write byte would turn
 * the byte to the shared type, so no read form may come after a write byte;
 * within the read pass the whole-file and the byte forms are of one shared
 * type and re-take in any order.
 *
 * The take is non-blocking (the `op_setlk()` idiom of the file, never the
 * raw F_SETLK/F_SETLKW macros, which may not be the remapped 64-bit variant
 * on some targets): lck_destroy() runs under the rthc_lock() of the drown
 * that led to it, and a blocking take waiting there would wedge every open
 * and close of the process - a contender that took a conflicting form in
 * the window between the close and the restore would hold the whole process
 * hostage (the one wait kept under rthc_lock() is lck_sibling_restore()'s
 * take of the operational byte by the blocking op_setlkw(), by the design
 * of https://github.com/Mithril-mine/libmdbx-devel/pull/865 - its contender
 * holds the byte form only for the short stretch of its own seize, while a
 * contender on the dxb may be a lck-less or an exclusive environment that
 * holds its form for its entire lifetime; see also lck_seize()'s
 * `@anchor:lck-seize-dxb-collision-deadline`). A
 * contention - the lock is held by another process, the EACCES/EAGAIN class
 * as lck_op() reports it - is a FAILED restore of that neighbor: the caller
 * logs it, flags the neighbor ENV_FATAL_ERROR and goes on with the others,
 * so the neighbor is marked, not left silently bare. */
__cold static int lck_dxb_form_take(MDBX_env *const neighbor, const bool read_pass) {
  const bool whole_file = (neighbor->flags & MDBX_EXCLUSIVE) || neighbor->lck == lckless_stub(neighbor);
  const bool rdonly = (neighbor->flags & MDBX_RDONLY) != 0;
  if (read_pass != rdonly)
    return MDBX_SUCCESS /* the read pass takes the read forms, the write pass - the write forms */;
  return lck_op(neighbor->lazy_fd, op_setlk(), rdonly ? F_RDLCK : F_WRLCK, whole_file ? 0 : neighbor->pid,
                whole_file ? OFF_T_MAX : 1);
}

/* The MDBX_opt_release_cache_on_close act: the whole data file is advised
 * over lazy_fd after it has been unmapped, for the kernel never drops mapped
 * pages (see the option's description and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/53). POSIX_FADV_DONTNEED
 * never discards data: it drops only clean, unmapped pages, so a durable close
 * leaves every page of the data file safe on the disk. Advisory: an error is
 * logged and ignored, the close's return code is never changed. */
/* @anchor: lck-release-cache-on-close-act */
#ifdef POSIX_FADV_DONTNEED
bool lck_release_cache_supported(void) { return true; }

__cold void lck_release_cache_on_close(MDBX_env *env) {
  dxb_munmap(env); /* mapped pages are never dropped, so unmap before the advise */
  const int err = posix_fadvise(env->lazy_fd, 0, 0, POSIX_FADV_DONTNEED);
  if (unlikely(err != 0))
    NOTICE("release-cache: posix_fadvise(DONTNEED) error %d, ignored", err);
}
#else  /* no per-file page-cache mechanism (e.g. macOS) */
bool lck_release_cache_supported(void) { return false; }

__cold void lck_release_cache_on_close(MDBX_env *env) { (void)env; }
#endif /* POSIX_FADV_DONTNEED */

__cold int lck_destroy(MDBX_env *env, MDBX_env *inprocess_neighbor, const mdbx_pid_t current_pid) {
  eASSERT0(env, osal_getpid() == current_pid);

  int rc = MDBX_SUCCESS;
  if (current_pid != env->pid) {
    VERBOSE("%p skip drown ipc-locks after fork (pid %u -> %u)", __Wpedantic_format_voidptr(env), env->pid,
            current_pid);
  } else if (inprocess_neighbor) {
    VERBOSE("%p has inprocess-neighbor %p, skip drown ipc-locks", __Wpedantic_format_voidptr(env),
            __Wpedantic_format_voidptr(inprocess_neighbor));
  } else {
    if ((env->lck_mmap.fd == INVALID_HANDLE_VALUE ||
         /* acquire LCK exclusive */ lck_op(env->lck_mmap.fd, op_setlk(), F_WRLCK, 0, OFF_T_MAX) == 0) &&
        (env->lazy_fd == INVALID_HANDLE_VALUE ||
         /* acquire DXB exclusive */ lck_op(env->lazy_fd, op_setlk(), (env->flags & MDBX_RDONLY) ? F_RDLCK : F_WRLCK, 0,
                                            OFF_T_MAX) == 0)) {
      VERBOSE("%p got exclusive, drown ipc-locks", __Wpedantic_format_voidptr(env));
#if MDBX_LOCKING == MDBX_LOCKING_SYSV
      if (env->me_sysv_ipc.semid != -1) {
        VERBOSE("sysv-ipc: drown  semid %d, %s ftok-key 0x%08X", env->me_sysv_ipc.semid,
                MDBX_AVOID_FTOK ? "mdbx-flavour" : "system-libc", env->me_sysv_ipc.ft.key);
        rc = semctl(env->me_sysv_ipc.semid, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, IPC_RMID) ? errno : 0;
        if (rc == MDBX_SUCCESS)
          env->me_sysv_ipc.semid = -1;
        else if (rc == EIDRM || rc == EINVAL) {
          NOTICE("sysv-ipc: semctl(semid = %d, IPC_RMID) failed: %d, %s", env->me_sysv_ipc.semid, rc, strerror(rc));
          env->me_sysv_ipc.semid = -1;
        } else
          ERROR("sysv-ipc: semctl(semid = %d, IPC_RMID) failed: %d, %s", env->me_sysv_ipc.semid, rc, strerror(rc));
      }
#else
      if (env->lck_mmap.lck) {
        rc = lck_ipclock_destroy(&env->lck_mmap.lck->rdt_lock);
        if (rc == 0)
          rc = lck_ipclock_destroy(&env->lck_mmap.lck->wrt_lock);
      }
#endif /* MDBX_LOCKING */

      jitter4testing(false);
      struct stat lck_info;
      const bool lck_not_removed =
          env->lck_mmap.fd != INVALID_HANDLE_VALUE && fstat(env->lck_mmap.fd, &lck_info) == 0 && lck_info.st_nlink > 0;
      if (rc == MDBX_SUCCESS && lck_not_removed && env->lck_mmap.lck) {
        const bool synced = env->lck_mmap.lck->unsynced_pages.weak == 0;
        osal_munmap(&env->lck_mmap);
        if (synced && env->lck_mmap.fd != INVALID_HANDLE_VALUE)
          rc = ftruncate(env->lck_mmap.fd, 0) ? errno : 0;
        /* The release-cache-on-close act runs here, inside the exclusive-access
         * branch and while the sync state is at hand: the option is on and this
         * is the durable close of the last user (lck_release_cache_on_close(),
         * above). Advisory, so never changes rc. */
        /* @anchor: lck-destroy-release-cache-on-close */
        if (synced && env->options.release_cache_on_close && env->lazy_fd != INVALID_HANDLE_VALUE)
          lck_release_cache_on_close(env);
        jitter4testing(false);
      }
    } else {
      VERBOSE("%p not got exclusive(), skip drown ipc-locks", __Wpedantic_format_voidptr(env));
    }
  }

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
  env->me_sysv_ipc.semid = -1;
  env->me_sysv_ipc.ft.key = -1;
#endif /* MDBX_LOCKING */

  if (current_pid != env->pid) {
    eASSERT0(env, !inprocess_neighbor);
    NOTICE("drown env %p after-fork pid %zd -> %zd", __Wpedantic_format_voidptr(env), (size_t)env->pid,
           (size_t)current_pid);
    inprocess_neighbor = nullptr;
  }

  /* 1) POSIX's fcntl() locks (i.e. when classic_locks_p()) should be restored
   * after file was closed.
   *
   * 2) File locks would be released (by kernel) while the file-descriptors will
   * be closed. But to avoid false-positive EACCES and EDEADLK from the kernel,
   * locks should be released here explicitly with properly order. */

  /* close dxb and restore lock */
  if (env->dsync_fd != INVALID_HANDLE_VALUE) {
    if (unlikely(close(env->dsync_fd) != 0) && rc == MDBX_SUCCESS)
      rc = errno;
    env->dsync_fd = INVALID_HANDLE_VALUE;
  }
  if (env->lazy_fd != INVALID_HANDLE_VALUE) {
    if (unlikely(close(env->lazy_fd) != 0) && rc == MDBX_SUCCESS)
      rc = errno;
    env->lazy_fd = INVALID_HANDLE_VALUE;
  }
  /* The restore of the neighbors stands after BOTH closes above (the dsync's
   * and the lazy's drop the process's classic locks of the file alike), and
   * is keyed on the identity and the kind alone: it takes the forms through
   * the neighbors' own descriptors, not through this environment's closed
   * one. */
  if (classic_locks_p() && current_pid == env->pid && osal_fileid_is_set(&env->dxb_fileid)) {
    /* Every neighbor on the data file gets its classic form back, not the
     * first-found one: the closes above dropped ALL the classic locks of the
     * process on this file, every neighbor's among them, and one form
     * alone leaves the other neighbors bare - a lck-less sibling's
     * whole-file lock next to a cooperative holder's byte, and the like.
     * The restore runs whatever the closes answered: whether a failed close
     * dropped the bytes is what a failed close leaves unknown, and taking
     * back a form the process still holds changes nothing - the same way
     * the restoring close of the twin
     * (lck_closefile_restoring_sibling(), src/lck.c) runs past its close's
     * failure, whose code is dropped on purpose there. The outcome is the
     * first error across the steps: the close's own error or a restore's
     * failure, whichever came first - a restore's failure becomes the
     * outcome only while the result is still clean, and the close's own
     * error stays the outcome once it is there.
     *
     * The takes are non-blocking (lck_dxb_form_take()): the restore runs
     * under the rthc_lock() of the drown that led here, where a wait wedges
     * every open and close of the process, and a contender that took a
     * conflicting form in the close-to-restore window would hold the whole
     * process hostage. A contention is a failed restore of that neighbor:
     * it is logged below, the neighbor is flagged ENV_FATAL_ERROR - its
     * locks could not be taken back, and it is marked, not left silently
     * bare - and the loop goes on with the rest.
     *
     * The forms are taken in two passes, and the order is load-bearing: a
     * new lock replaces the process's locks on the region it covers, so a
     * whole-file F_RDLCK taken over a write byte would convert the byte to
     * the shared type - all the read forms, the whole-file ones and the
     * byte of a cooperative reader alike, must be back before the write
     * ones re-take their bytes; within the read pass the forms are of one
     * shared type, and the write whole-file form is the write type and
     * sits safely anywhere in the write pass. The locks are
     * taken before the lck-file's descriptor is closed below, and that
     * order is load-bearing as before: the lck close drops the siblings'
     * locks of that file for a moment, and this lock of the dxb-file is
     * what keeps a fresh opener that needs the write lock out of the
     * database while they are being taken back. By the same order the others
     * know that the process is alive: at any moment it holds the byte of its
     * pid in one of the two files at least (lck_livepid_check(), and for the
     * owners of the MDBX_LOCKING_POSIX2001 locks the lemma
     * `@anchor:nonrobust-mutex-takeover`,
     * docs/engineering/libmdbx-invariants/lemma-nonrobust-mutex-takeover.md).
     * The neighbors here may
     * also be the ones found by the dxb identity for an environment with
     * no published lck descriptor (@anchor:rthc-drown-lckless-dxb-neighbor
     * and the fallback @anchor:rthc-drown-lckless-neighbor-fallback),
     * without-lck siblings included - for them there is no lck close below
     * at all. The search runs under the rthc_lock() of the drown that led
     * here; the after-fork leg above has no neighbor of its own and never
     * reaches this loop. */
    for (unsigned pass = 0; pass < 2; ++pass) {
      for (const MDBX_env *prev = nullptr;;) {
        MDBX_env *const neighbor = rthc_sibling_find_by_dxb(env, prev);
        if (!neighbor)
          break;
        const int err = lck_dxb_form_take(neighbor, pass == 0);
        if (unlikely(err != MDBX_SUCCESS)) {
          env_set_fatal_error(neighbor);
          ERROR("%s, err %u", "the data-file locks of an in-process sibling are not restored after a close", err);
          if (rc == MDBX_SUCCESS)
            rc = err;
        }
        prev = neighbor;
      }
    }
  }

  /* close clk and restore locks */
  if (env->lck_mmap.fd != INVALID_HANDLE_VALUE) {
    if (unlikely(close(env->lck_mmap.fd) != 0) && rc == MDBX_SUCCESS)
      rc = errno;
    env->lck_mmap.fd = INVALID_HANDLE_VALUE;
    if (inprocess_neighbor && inprocess_neighbor->lck_mmap.fd != INVALID_HANDLE_VALUE) {
      /* The close has dropped all the classic locks of the process on this
       * file, the sibling's among them (the per-process lock rule): they are
       * taken back by the shared restore, the liveness byte first. The
       * restore follows a failed close as well, the way of the twin
       * (lck_closefile_restoring_sibling(), src/lck.c): whether that close
       * dropped the sibling's bytes is what a failed close leaves unknown,
       * and lck_sibling_restore() logs its failures and flags the sibling
       * itself. Its result is taken only into a still-clean outcome, the
       * way of the dxb restore above: the close's own error stays the
       * outcome, a restore failure becomes the outcome only when this
       * destruction has not failed for its own reason, and the sibling is
       * flagged by the restore either way - so this destruction flags no
       * neighbor of its own at the tail. The gate skips a neighbor with no
       * published lck descriptor - the one found by the dxb identity for a
       * dying environment whose own descriptor is
       * published (@anchor:rthc-drown-lckless-neighbor-fallback): it holds
       * no locks of this file, so this close dropped nothing of its, and
       * there is nothing to take back by the absent descriptor - its
       * data-file locks are what the dxb restore above returned. */
      const int err = lck_sibling_restore(inprocess_neighbor);
      if (rc == MDBX_SUCCESS)
        rc = err;
    }
  }

  return rc;
}

/*---------------------------------------------------------------------------*/

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
/* Error code for a System V IPC key collision: another live database holds a
 * semaphore set under our key, so opening must fail rather than reclaim it. */
#define MDBX_FTOK_COLLISION ENOLCK

/* Decision on EEXIST from semget(key, IPC_CREAT|IPC_EXCL): whether to
 * reclaim the existing semaphore set ("hit") or to bail out with an error
 * ("flee"). The `semid` of the existing set is passed so the ownership can be
 * verified; issues https://github.com/Mithril-mine/libmdbx-devel/issues/80 and
 * https://github.com/Mithril-mine/libmdbx-devel/issues/159.
 *
 * The question arises only when we hold the exclusive access to the LCK-file
 * of our database, so any existing set under our key is either our own stale
 * leftover (safe to reclaim) or a foreign collision — a live database that
 * happens to share the key (must not be touched). Liveness is not judged from
 * the semop() history (GETPID/sem_otime), which does not reflect a database
 * that is open but idle or whose last locking process has exited;
 * instead every set created by libmdbx carries a signature in the semval of
 * its extra semaphores (see lck_ftok()). The signature is set once by SETALL
 * at set creation and never changed by semop(), so it is stable and precise:
 * a mismatch means a foreign set — flee at once, without any retry.
 *
 * semget()/semctl() are not atomic, and a freshly created set has not yet had
 * its signature written by SETALL (sem_ctime changes), so before trusting a
 * signature the set is re-checked by sem_ctime; this only guards the creation
 * race, is bounded and yields between attempts. */
static int sysv_ipc_eexist_decide(const MDBX_env *env, int semid) {
  ENSURE(!env->lck && env->lck_mmap.lck && env->lck_mmap.lck->magic_and_version == MDBX_LOCK_MAGIC &&
         env->lck_mmap.lck->os_and_format == 0 && env->lck_mmap.lck->os_and_format != MDBX_LOCK_FORMAT);

  STATIC_ASSERT(MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE ==
                MDBX_LOCKING_SYSV_NSEM + ARRAY_LENGTH(env->me_sysv_ipc.ft.signature));
  for (unsigned attempt = 0;; ++attempt) {
    struct semid_ds ds;
    if (unlikely(semctl(semid, 0, IPC_STAT, &ds) < 0)) {
      const int err = errno;
      if (err == EIDRM || err == EINVAL)
        return MDBX_RESULT_TRUE; /* the set disappeared; retry creation */
      NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "IPC_STAT", env->me_sysv_ipc.ft.key, semid, strerror(err));
      return MDBX_RESULT_FALSE;
    }

    /* A foreign format (not a set created by libmdbx with the signature
     * extension) must never be reclaimed, whatever it looks like. */
    if (unlikely(ds.sem_nsems != MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE)) {
      NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "check", env->me_sysv_ipc.ft.key, semid,
             "sem_nsems != MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE");
      return MDBX_RESULT_FALSE;
    }

    if (unlikely(attempt > 8)) {
      NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "check", env->me_sysv_ipc.ft.key, semid,
             "the set is unstable, retried too many times");
      return MDBX_RESULT_FALSE;
    }

    unsigned short val_array[MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE];
    if (unlikely(semctl(semid, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, GETALL, &val_array) < 0)) {
      const int err = errno;
      if (err == EIDRM || err == EINVAL)
        return MDBX_RESULT_TRUE; /* the set disappeared; retry creation */
      NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "GETALL", env->me_sysv_ipc.ft.key, semid, strerror(err));
      return MDBX_RESULT_FALSE;
    }

    struct semid_ds ds_retry;
    if (unlikely(semctl(semid, 0, IPC_STAT, &ds_retry) < 0)) {
      const int err = errno;
      if (err == EIDRM || err == EINVAL)
        return MDBX_RESULT_TRUE; /* the set disappeared; retry creation */
      NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "IPC_STAT", env->me_sysv_ipc.ft.key, semid, strerror(err));
      return MDBX_RESULT_FALSE;
    }

    /* A set created but not yet initialized by SETALL changes sem_ctime; a
     * stable sem_ctime/sem_nsems means the signature below is trustworthy. */
    if (unlikely(ds.sem_ctime != ds_retry.sem_ctime || ds.sem_nsems != ds_retry.sem_nsems)) {
      osal_yield();
      continue;
    }

    for (size_t i = 0; i < ARRAY_LENGTH(env->me_sysv_ipc.ft.signature); ++i) {
      if (env->me_sysv_ipc.ft.signature[i] != val_array[MDBX_LOCKING_SYSV_NSEM + i]) {
        NOTICE("sysv-ipc %s failed, key %d, semid %d: %s", "check", env->me_sysv_ipc.ft.key, semid,
               "signature mismatch");
        return MDBX_RESULT_FALSE; /* a foreign database's set; do not touch it */
      }
    }

    VERBOSE("sysv-ipc %s done, key %d, semid %d: %s", "check", env->me_sysv_ipc.ft.key, semid, "signature match");
    return MDBX_RESULT_TRUE;
  }
}

MDBX_INTERNAL int lck_ftok(int fd, const char *pathname, mdbx_ftok_t *ft) {
  int rc;
  memset(ft, -1, sizeof(*ft));

  struct stat st;
  if (fstat(fd, &st)) {
    rc = errno;
    ERROR("%s() failed: %d, %s", "fstat", rc, strerror(rc));
    return rc;
  }

  const uint64_t p = stir((uint64_t)st.st_ino, (uint64_t)st.st_dev);
  const uint64_t q = stir((uint64_t)st.st_dev, (uint64_t)st.st_ino);
  const size_t semval_bits = sizeof(short) * CHAR_BIT - 2;
  const size_t semval_mask = (1u << semval_bits) - 1;
  const size_t inode_bits = sizeof(st.st_ino) * CHAR_BIT;
  const size_t device_bits = sizeof(st.st_dev) * CHAR_BIT;
  const size_t signature_bits = semval_bits * ARRAY_LENGTH(ft->signature);
  uint64_t x = p, y = q;
  if (signature_bits > inode_bits + device_bits) {
    /* The inode/device pair cannot fill the whole signature on narrow systems
     * (e.g. 32-bit st_ino/st_dev). Spread its bits by a multiply by odd
     * constants: such a multiply is bijective modulo 2^n on the low bits, so
     * the input is preserved while the high bits diffuse over the range. */
    x = (uint64_t)((ino_t)(st.st_ino * UINT64_C(0x930E2D162AA1D5)));
    y = (uint64_t)((dev_t)(st.st_dev * UINT64_C(0xDDE84704855A93)));
    if (sizeof(x) > sizeof(st.st_ino)) {
      const size_t shift = (sizeof(st.st_ino) % sizeof(y)) * CHAR_BIT;
      x += y << shift;
      y >>= shift;
    }
  }

  for (size_t i = 0; i < ARRAY_LENGTH(ft->signature); ++i) {
    ft->signature[i] = (uint16_t)(semval_mask & x);
    x = x >> semval_bits | y << (sizeof(y) * CHAR_BIT - semval_bits);
    y >>= semval_bits;
  }

#if MDBX_AVOID_FTOK
  (void)pathname;
  const key_t key_mask = ((key_t)1 << (sizeof(key_t) * CHAR_BIT - 2)) - 1;
  ft->key = key_mask & (key_t)(p ^ q);
#else
  (void)fd;
  ft->key = ftok(pathname, 42);
  if (ft->key < 0) {
    rc = errno;
    ERROR("%s() failed: %d, %s", "ftok", rc, strerror(rc));
    return rc;
  }
#endif /* MDBX_AVOID_FTOK */

  int injected = 0;
  MPROBE_FAULT(ftok_key_collide, injected);
  if (injected)
    ft->key = (key_t)injected;
  return MDBX_SUCCESS;
}
#endif /* MDBX_LOCKING == MDBX_LOCKING_SYSV */

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008
/* The attributes of the mutexes in the lck-file. */
__cold static int ipclock_mutexattr_init(pthread_mutexattr_t *ma) {
  int rc = pthread_mutexattr_init(ma);
  if (rc)
    return rc;

  rc = pthread_mutexattr_setpshared(ma, PTHREAD_PROCESS_SHARED);
  if (rc)
    goto bailout;

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2008
#if defined(PTHREAD_MUTEX_ROBUST) || defined(pthread_mutexattr_setrobust)
  rc = pthread_mutexattr_setrobust(ma, PTHREAD_MUTEX_ROBUST);
#elif defined(PTHREAD_MUTEX_ROBUST_NP) || defined(pthread_mutexattr_setrobust_np)
  rc = pthread_mutexattr_setrobust_np(ma, PTHREAD_MUTEX_ROBUST_NP);
#elif _POSIX_THREAD_PROCESS_SHARED < 200809L
  rc = pthread_mutexattr_setrobust_np(ma, PTHREAD_MUTEX_ROBUST_NP);
#else
  rc = pthread_mutexattr_setrobust(ma, PTHREAD_MUTEX_ROBUST);
#endif
  if (rc)
    goto bailout;

  /* The priority inheritance is for the robust mutexes only. The kernel keeps
   * the owner of a PI mutex itself, and after the death of the holder of a
   * non-robust one glibc reports success to the processes the kernel has
   * refused: several of them get into the critical section at once. See the
   * lemma `@anchor:nonrobust-mutex-never-prio-inherit`
   * (docs/engineering/libmdbx-invariants/lemma-nonrobust-mutex-never-prio-inherit.md)
   * and https://github.com/Mithril-mine/libmdbx-devel/issues/562. */
#if defined(_POSIX_THREAD_PRIO_INHERIT) && _POSIX_THREAD_PRIO_INHERIT >= 0 && !defined(MDBX_SAFE4QEMU)
  rc = pthread_mutexattr_setprotocol(ma, PTHREAD_PRIO_INHERIT);
  if (rc == ENOTSUP)
    rc = pthread_mutexattr_setprotocol(ma, PTHREAD_PRIO_NONE);
  if (rc && rc != ENOTSUP)
    goto bailout;
#endif /* PTHREAD_PRIO_INHERIT */
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2008 */

  rc = pthread_mutexattr_settype(ma, PTHREAD_MUTEX_ERRORCHECK);
  if (rc == MDBX_SUCCESS || rc == ENOTSUP)
    return MDBX_SUCCESS;

bailout:
  pthread_mutexattr_destroy(ma);
  return rc;
}
#endif /* MDBX_LOCKING_POSIX2001 || MDBX_LOCKING_POSIX2008 */

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
/* Proves that the C library keeps the owner of a mutex there, where
 * osal_ipclock_owned() looks for it: on a mutex of the same kind as the locks. */
MDBX_MAYBE_UNUSED __cold static int ipclock_selfcheck(void) {
  pthread_mutexattr_t ma;
  int rc = ipclock_mutexattr_init(&ma);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;
  osal_ipclock_t probe;
  rc = pthread_mutex_init(&probe, &ma);
  pthread_mutexattr_destroy(&ma);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  const bool before = osal_ipclock_owned(&probe, false);
  rc = pthread_mutex_lock(&probe);
  const bool locked = osal_ipclock_owned(&probe, false);
  if (likely(rc == MDBX_SUCCESS))
    rc = pthread_mutex_unlock(&probe);
  const bool after = osal_ipclock_owned(&probe, false);
  pthread_mutex_destroy(&probe);
  if (unlikely(rc == MDBX_SUCCESS && (before || !locked || after))) {
    rc = MDBX_INCOMPATIBLE;
    ERROR("the owner of a mutex is not found inside of it (%u%u%u), so a lock of a dead process could not be "
          "recovered: the C library is not compatible with MDBX_LOCKING=%u, err %d",
          before, locked, after, MDBX_LOCKING, rc);
  }
  return rc;
}

/* Frees the locks left by a dead process, when this one opens the DB. The ids of
 * its threads may already belong to the threads of this one, and as soon as the DB
 * is opened here, everybody would take such a lock for held by a live owner. */
__cold static int ipclock_settle(MDBX_env *env) {
  osal_ipclock_t *const locks[] = {&env->lck_mmap.lck->rdt_lock, &env->lck_mmap.lck->wrt_lock};
  for (size_t i = 0; i < ARRAY_LENGTH(locks); ++i) {
    const int err = osal_ipclock_check(env, locks[i], EBUSY, true);
    if (unlikely(err == EOWNERDEAD)) {
      WARNING("%clock owner died, its lock is freed at the open", i ? 'w' : 'r');
      pthread_mutex_unlock(locks[i]);
    } else if (unlikely(err != MDBX_BUSY))
      return err;
  }
  return MDBX_SUCCESS;
}

/* The lock was taken away from its live owner, which must never happen. The
 * environment is out of use then, but the process may go on. */
__cold static int ipclock_lost(MDBX_env *env, const osal_ipclock_t *ipc) {
  ERROR("the %clock has been taken away from its live owner", (ipc == &env->lck->wrt_lock) ? 'w' : 'r');
  env_set_fatal_error(env);
  return MDBX_PANIC;
}
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

#if MDBX_LOCKING != MDBX_LOCKING_FUTEX
__cold int lck_init_flavor(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag) {
#if MDBX_LOCKING == MDBX_LOCKING_SYSV
  int rc = -1, semid = -1;
  /* don't initialize semaphores twice */
  if (!inprocess_neighbor && global_uniqueness_flag == MDBX_RESULT_TRUE) {
    struct stat st;
    if (fstat(env->lazy_fd, &st))
      return errno;
  sysv_retry_create:
    semid = semget(env->me_sysv_ipc.ft.key, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE,
                   IPC_CREAT | IPC_EXCL | (st.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)));
    if (unlikely(semid < 0)) {
      rc = errno;
      if (rc != EEXIST)
        return rc;

      /* Existing set under our key: decide whether to reclaim ("hit") or to
       * bail out ("flee") — a live foreign database collides on the key and
       * its semaphores must not be removed. */
      semid = semget(env->me_sysv_ipc.ft.key, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, 0);
      if (unlikely(semid < 0)) {
        rc = errno;
        if (rc == ENOENT)
          goto sysv_retry_create;
        if (rc == EINVAL)
          goto ftok_collision;
        return rc;
      }
      if (unlikely(sysv_ipc_eexist_decide(env, semid) != MDBX_RESULT_TRUE))
        goto ftok_collision;

      if (semctl(semid, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, IPC_RMID)) {
        rc = errno;
        if (rc == EINVAL)
          goto ftok_collision;
        if (rc != EIDRM)
          return rc;
      }
      goto sysv_retry_create;
    }

    STATIC_ASSERT(MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE ==
                  MDBX_LOCKING_SYSV_NSEM + ARRAY_LENGTH(env->me_sysv_ipc.ft.signature));
    unsigned short val_array[MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE] = {1, 1};
    for (size_t i = 0; i < ARRAY_LENGTH(env->me_sysv_ipc.ft.signature); ++i)
      val_array[MDBX_LOCKING_SYSV_NSEM + i] = env->me_sysv_ipc.ft.signature[i];
    if (semctl(semid, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, SETALL, val_array)) {
      rc = errno;
      /* The set is not stored into env yet, so lck_destroy() will not remove it. */
      if (semctl(semid, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, IPC_RMID))
        ERROR("sysv-ipc: semctl(semid = %d, IPC_RMID) failed: %d, %s", semid, errno, strerror(errno));
      return rc;
    }
  } else {
    semid = semget(env->me_sysv_ipc.ft.key, MDBX_LOCKING_SYSV_NSEM_WITH_SIGNATURE, 0);
    if (unlikely(semid < 0)) {
      rc = errno;
      if (rc == EINVAL) {
      /* A semaphore set already exists, but nsems is larger than the number of semaphores in that set. */
      ftok_collision:
        ERROR("%s, return MDBX_FTOK_COLLISION (%d, %s)", "sysv-ipc ftok collision detected", MDBX_FTOK_COLLISION,
              strerror(MDBX_FTOK_COLLISION));
        return MDBX_FTOK_COLLISION; /* a live set belonging to another database; do not touch it */
      }
      return rc;
    }

    /* check read & write access */
    struct semid_ds data;
    if (semctl(semid, 0, IPC_STAT, &data) || semctl(semid, 0, IPC_SET, &data))
      return errno;
  }

  env->me_sysv_ipc.semid = semid;
  return MDBX_SUCCESS;

#elif MDBX_LOCKING == MDBX_LOCKING_POSIX1988

  /* don't initialize semaphores twice */
  (void)inprocess_neighbor;
  if (global_uniqueness_flag == MDBX_RESULT_TRUE) {
    if (sem_init(&env->lck_mmap.lck->rdt_lock, true, 1))
      return errno;
    if (sem_init(&env->lck_mmap.lck->wrt_lock, true, 1))
      return errno;
  }
  return MDBX_SUCCESS;

#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008
  if (inprocess_neighbor)
    return MDBX_SUCCESS /* don't need any initialization for mutexes
      if LCK already opened/used inside current process */
        ;

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
  int err = MDBX_SUCCESS;
#if defined(__linux__) || defined(__gnu_linux__)
  /* The insides of a mutex are known for the C libraries of Linux, elsewhere the
   * flavor goes without the check of the owner and the recovery after it. */
  err = ipclock_selfcheck();
#endif /* Linux */
  if (likely(err == MDBX_SUCCESS) && global_uniqueness_flag != MDBX_RESULT_TRUE)
    err = ipclock_settle(env);
  if (unlikely(err != MDBX_SUCCESS))
    return err;
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

  /* FIXME: Unfortunately, there is no other reliable way but to long testing
   * on each platform. On the other hand, behavior like FreeBSD is incorrect
   * and we can expect it to be rare. Moreover, even on FreeBSD without
   * additional in-process initialization, the probability of an problem
   * occurring is vanishingly small, and the symptom is a return of EINVAL
   * while locking a mutex. In other words, in the worst case, the problem
   * results in an EINVAL error at the start of the transaction, but NOT data
   * loss, nor database corruption, nor other fatal troubles. Thus, the code
   * below I am inclined to think the workaround for erroneous platforms (like
   * FreeBSD), rather than a defect of libmdbx. */
#if defined(__FreeBSD__) && MDBX_LOCKING != MDBX_LOCKING_POSIX2008
  /* seems that shared mutexes on FreeBSD required in-process initialization
   * for the non-robust mutexes; in the robust case (MDBX_LOCKING_POSIX2008)
   * the kernel maintains the umtx robust lists by itself, no such workaround
   * is needed */
  (void)global_uniqueness_flag;
#else
  /* shared mutexes on many other platforms (including Darwin and Linux's
   * futexes) doesn't need any addition in-process initialization */
  if (global_uniqueness_flag != MDBX_RESULT_TRUE)
    return MDBX_SUCCESS;
#endif

  pthread_mutexattr_t ma;
  int rc = ipclock_mutexattr_init(&ma);
  if (rc)
    return rc;

  rc = pthread_mutex_init(&env->lck_mmap.lck->rdt_lock, &ma);
  if (rc == MDBX_SUCCESS)
    rc = pthread_mutex_init(&env->lck_mmap.lck->wrt_lock, &ma);
  pthread_mutexattr_destroy(&ma);
  return rc;
#else
#error "FIXME"
#endif /* MDBX_LOCKING > 0 */
}

/*> dist-cutoff-begin */
/* The stubs of the testing API's flavor hooks: this flavor carries no 64-bit
 * lock words, so the entry points refuse - see their contract in src/lck.h
 * and the FUTEX bodies in src/lck-futex.c. Dev-only: the caller is
 * tests/api.c, cut from the amalgamated sources. */
__cold int lck_poke_wrt_owner(MDBX_env *env, uint32_t pid, const bool waiters) {
  (void)env;
  (void)pid;
  (void)waiters;
  return MDBX_ENOSYS;
}

__cold int lck_poke_rdt_owner(MDBX_env *env, uint32_t pid) {
  (void)env;
  (void)pid;
  return MDBX_ENOSYS;
}

__cold int lck_heal_raced_by_waiter(MDBX_env *env) {
  (void)env;
  return MDBX_ENOSYS;
}
/*< dist-cutoff-end */
#endif /* MDBX_LOCKING != MDBX_LOCKING_FUTEX */

/* The liveness byte is taken here at DB open, for every opener regardless
 * of whether it will read or write, and released on close by rthc_drown()
 * (the semantics and its coarseness - see lck_livepid_check() in lck.h). */
__cold int lck_init(MDBX_env *env, MDBX_env *inprocess_neighbor, int global_uniqueness_flag) {
  env->registered_livepid = 0 /* the previous attempt to open this handle could have failed later than here */;
  int rc = lck_init_flavor(env, inprocess_neighbor, global_uniqueness_flag);
  /* The liveness byte is taken unconditionally: for the classic per-process
   * F_SETLK (chosen one-shot by choice_fcntl()) a second hold of the same
   * byte is idempotent (a self-replace), so even concurrent opens under
   * MDBX_DBG_LEGACY_MULTIOPEN cannot leave the process without it. Under
   * OFD locks a sibling's second F_SETLK would self-conflict with
   * MDBX_BUSY — the normal (non-legacy) configuration refuses duplicate
   * envs before reaching here, so the path is unreachable there; the only
   * escape is the flag switched on after the one-shot choice has already
   * selected OFD, and then the open fails with MDBX_BUSY exactly as the
   * pre-change reader registration did. */
  if (likely(rc == MDBX_SUCCESS)) {
    rc = lck_livepid_set(env);
    if (likely(rc == MDBX_SUCCESS))
      env->registered_livepid = env->pid;
  }
  return rc;
}

#if MDBX_LOCKING != MDBX_LOCKING_FUTEX
__cold int osal_ipclock_failed(MDBX_env *env, osal_ipclock_t *ipc, const int err) {
  int rc = err;
#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008 ||                                \
    MDBX_LOCKING == MDBX_LOCKING_SYSV
  if (err == EOWNERDEAD) {
    /* We own the mutex. Clean up after dead previous owner. */
#if MDBX_LOCKING == MDBX_LOCKING_SYSV
    return lck_ipclock_ownerdead_recover(env, ipc);
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2001
    rc = lck_ipclock_ownerdead_recover(env, ipc);
    if (MDBX_IS_ERROR(rc))
      pthread_mutex_unlock(ipc);
    return rc;
#else
    /* The POSIX-2008 arm keeps its own body, for the consistent-marking must
     * run after the reader cleanup and before the unlock-on-failure. */
    rc = lck_ipclock_ownerdead_hosed(env, ipc);
    const bool rlocked = ipc == &env->lck->rdt_lock;

    int check_rc = mvcc_cleanup_dead(env, rlocked, nullptr);
    check_rc = (check_rc == MDBX_SUCCESS) ? MDBX_RESULT_TRUE : check_rc;

#if defined(PTHREAD_MUTEX_ROBUST) || defined(pthread_mutex_consistent)
    int mreco_rc = pthread_mutex_consistent(ipc);
#elif defined(PTHREAD_MUTEX_ROBUST_NP) || defined(pthread_mutex_consistent_np)
    int mreco_rc = pthread_mutex_consistent_np(ipc);
#elif _POSIX_THREAD_PROCESS_SHARED < 200809L
    int mreco_rc = pthread_mutex_consistent_np(ipc);
#else
    int mreco_rc = pthread_mutex_consistent(ipc);
#endif
    check_rc = (mreco_rc == 0) ? check_rc : mreco_rc;

    if (unlikely(mreco_rc))
      ERROR("lock recovery failed, %s", mdbx_strerror(mreco_rc));

    rc = (rc == MDBX_SUCCESS) ? check_rc : rc;
    if (MDBX_IS_ERROR(rc))
      pthread_mutex_unlock(ipc);
    return rc;
#endif /* MDBX_LOCKING == MDBX_LOCKING_SYSV */
  }
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX1988
  (void)ipc;
#else
#error "FIXME"
#endif /* MDBX_LOCKING */

  ERROR("mutex (un)lock failed, %s", mdbx_strerror(err));
  if (rc != EDEADLK)
    env_set_fatal_error(env);
  return rc;
}
#endif /* MDBX_LOCKING != MDBX_LOCKING_FUTEX */

#if defined(__ANDROID_API__) || defined(ANDROID) || defined(BIONIC)
int osal_check_tid4bionic(void) {
  /* avoid 32-bit Bionic bug/hang with 32-bit TID */
  if (sizeof(pthread_mutex_t) < sizeof(pid_t) + sizeof(unsigned)) {
    pid_t tid = gettid();
    if (unlikely(tid > 0xffff)) {
      FATAL("Raise the ENOSYS(%d) error to avoid hang due "
            "the 32-bit Bionic/Android bug with tid/thread_id 0x%08x(%i) "
            "that don’t fit in 16 bits, see "
            "https://android.googlesource.com/platform/bionic/+/master/"
            "docs/32-bit-abi.md#is-too-small-for-large-pids",
            ENOSYS, tid, tid);
      return ENOSYS;
    }
  }
  return 0;
}
#endif /* __ANDROID_API__ || ANDROID) || BIONIC */

#if MDBX_LOCKING != MDBX_LOCKING_FUTEX
int osal_ipclock_lock(MDBX_env *env, osal_ipclock_t *ipc, const bool dont_wait) {
#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
  int rc = osal_check_tid4bionic();
  if (likely(rc == 0)) {
    rc = pthread_mutex_trylock(ipc);
    if (unlikely(rc != MDBX_SUCCESS) || unlikely(!osal_ipclock_owned(ipc, false)))
      rc = osal_ipclock_check(env, ipc, rc, dont_wait);
  }
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2008
  int rc = osal_check_tid4bionic();
  if (likely(rc == 0))
    rc = dont_wait ? pthread_mutex_trylock(ipc) : pthread_mutex_lock(ipc);
  rc = (rc == EBUSY && dont_wait) ? MDBX_BUSY : rc;
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX1988
  int rc = MDBX_SUCCESS;
  if (dont_wait) {
    if (sem_trywait(ipc)) {
      rc = errno;
      if (rc == EAGAIN)
        rc = MDBX_BUSY;
    }
  } else {
    do { /* a signal interrupts the wait with EINTR: wait again */
      rc = sem_wait(ipc) ? errno : MDBX_SUCCESS;
    } while (rc == EINTR);
  }
#elif MDBX_LOCKING == MDBX_LOCKING_SYSV
  struct sembuf op = {
      .sem_num = (ipc != &env->lck->wrt_lock), .sem_op = -1, .sem_flg = dont_wait ? IPC_NOWAIT | SEM_UNDO : SEM_UNDO};
  int rc;
  do { /* a signal interrupts the wait with EINTR: wait again */
    rc = semop(env->me_sysv_ipc.semid, &op, 1) ? errno : MDBX_SUCCESS;
  } while (rc == EINTR);
  if (rc != MDBX_SUCCESS) {
    if (dont_wait && rc == EAGAIN)
      rc = MDBX_BUSY;
  } else {
    rc = *ipc ? EOWNERDEAD : MDBX_SUCCESS;
    *ipc = env->pid;
  }
#else
#error "FIXME"
#endif /* MDBX_LOCKING */

  return lck_ipclock_lock_finish(env, ipc, rc);
}

int osal_ipclock_unlock(MDBX_env *env, osal_ipclock_t *ipc) {
  int err = MDBX_ENOSYS;
#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001 || MDBX_LOCKING == MDBX_LOCKING_POSIX2008
  err = pthread_mutex_unlock(ipc);
#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
  if (unlikely(err == EPERM) && osal_getpid() == env->pid) {
    ipclock_lost(env, ipc);
    err = MDBX_SUCCESS /* there is nothing to release */;
  }
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX1988
  err = sem_post(ipc) ? errno : MDBX_SUCCESS;
#elif MDBX_LOCKING == MDBX_LOCKING_SYSV
  if (unlikely(*ipc != (pid_t)env->pid || env->me_sysv_ipc.ft.key == -1))
    err = EPERM;
  else {
    *ipc = 0;
    struct sembuf op = {.sem_num = (ipc != &env->lck->wrt_lock), .sem_op = 1, .sem_flg = SEM_UNDO};
    err = semop(env->me_sysv_ipc.semid, &op, 1) ? errno : MDBX_SUCCESS;
  }
#else
#error "FIXME"
#endif /* MDBX_LOCKING */
  return lck_ipclock_unlock_finish(env, err);
}
#endif /* MDBX_LOCKING != MDBX_LOCKING_FUTEX */

int lck_rdt_lock(MDBX_env *env) {
  TRACE("%s", ">>");
  jitter4testing(true);
  int rc = osal_ipclock_lock(env, &env->lck->rdt_lock, false);
  TRACE("<< rc %d", rc);
  return rc;
}

void lck_rdt_unlock(MDBX_env *env) {
  TRACE("%s", ">>");
  int err = osal_ipclock_unlock(env, &env->lck->rdt_lock);
  TRACE("<< err %d", err);
  if (unlikely(err != MDBX_SUCCESS))
    panic_fmt(env, "%s-unlock error %d", "rdt", err);
  jitter4testing(true);
}

int lck_txn_lock(MDBX_env *env, bool dont_wait) {
  TRACE("%swait %s", dont_wait ? "dont-" : "", ">>");
  jitter4testing(true);
  const int err = osal_ipclock_lock(env, &env->lck->wrt_lock, dont_wait);
  int rc = err;
  if (likely(env->basal_txn && !MDBX_IS_ERROR(err))) {
    rc = MDBX_SUCCESS;
    if (unlikely(env->basal_txn->owner) && err == MDBX_SUCCESS) {
      /* Другой поток в этом же процессе завершился не освободив блокировку, но
       * её восстановил другой процесс, поэтому здесь она получена как обычно. */
      rc = lck_ipclock_ownerdead_hosed(env, &env->lck->wrt_lock);
      if (rc != MDBX_SUCCESS)
        osal_ipclock_unlock(env, &env->lck->wrt_lock);
    }
    if (likely(rc == MDBX_SUCCESS))
      env->basal_txn->owner = osal_thread_self();
  }
  TRACE("<< err %d, rc %d", err, rc);
  return rc;
}

void lck_txn_unlock(MDBX_env *env) {
  TRACE("%s", ">>");
  if (env->basal_txn) {
    eASSERT1(env, env->basal_txn->owner == osal_thread_self());
    env->basal_txn->owner = 0;
  }
  int err = osal_ipclock_unlock(env, &env->lck->wrt_lock);
  TRACE("<< err %d", err);
  if (unlikely(err != MDBX_SUCCESS))
    panic_fmt(env, "%s-unlock error %d", "wrt", err);
  jitter4testing(true);
}

#if MDBX_LOCKING == MDBX_LOCKING_POSIX2001
int lck_txn_verify(MDBX_env *env) {
  /* Nobody has taken the lock while the environment is being opened. With
   * MDBX_NOSTICKYTHREADS a transaction may be served by another thread than the
   * one that has taken the lock and will release it, but both are of this process. */
  const MDBX_txn *const txn = env->basal_txn;
  if (likely(!txn || !txn->owner || osal_ipclock_owned(&env->lck->wrt_lock, txn->owner != osal_thread_self())))
    return MDBX_SUCCESS;
  return ipclock_lost(env, &env->lck->wrt_lock);
}
#endif /* MDBX_LOCKING == MDBX_LOCKING_POSIX2001 */

/* Shrinking the datafile never needs un-mapping on POSIX (ftruncate works with
 * the mapping in place), so an attempt is never deferred for exclusivity or
 * throttling reasons — see the Windows implementation. */
bool dxb_shrink_attempt_allowed(MDBX_env *env) {
  (void)env;
  return true;
}

#endif /* !Windows LCK-implementation */
