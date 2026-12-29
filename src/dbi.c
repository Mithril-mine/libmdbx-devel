/// \copyright SPDX-License-Identifier: Apache-2.0
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#include "internals.h"

static defer_free_item_t *dbi_close_locked(MDBX_env *env, size_t dbi);

struct dbi_snap_result dbi_snap(const MDBX_env *env, const size_t dbi) {
  eASSERT0(env, dbi < env->n_dbi);
  struct dbi_snap_result r;
  uint32_t snap = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
  do {
    r.sequence = snap;
    r.flags = env->dbs_flags[dbi];
    snap = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
  } while (unlikely(snap != r.sequence));
  return r;
}

__cold int dbi_gone(MDBX_txn *txn, const size_t dbi, const int rc) {
  tASSERT0(txn, txn->n_dbi > dbi && F_ISSET(txn->dbi_state[dbi], DBI_LINDO | DBI_VALID));
  for (;;) {
    unsigned state = txn->dbi_state[dbi];
    txn->dbi_state[dbi] = (txn->dbi_state[dbi] & DBI_SLAIN) | DBI_OLDEN | DBI_LINDO;
    if (state & (DBI_FRESH | DBI_CREAT))
      return rc;
    if (!txn->parent)
      break;
    txn = txn->parent;
  }

  txn->dbi_seqs[dbi] = 0;
  return rc;
}

__noinline int dbi_import(MDBX_txn *txn, const size_t dbi) {
  const MDBX_env *const env = txn->env;
  if (dbi >= env->n_dbi || !env->dbs_flags[dbi])
    return MDBX_BAD_DBI;

#if MDBX_ENABLE_DBI_SPARSE
  const size_t bitmap_chunk = CHAR_BIT * sizeof(txn->dbi_sparse[0]);
  const size_t bitmap_indx = dbi / bitmap_chunk;
  const size_t bitmap_mask = (size_t)1 << dbi % bitmap_chunk;
  if (dbi >= txn->n_dbi) {
    for (size_t i = (txn->n_dbi + bitmap_chunk - 1) / bitmap_chunk; bitmap_indx >= i; ++i)
      txn->dbi_sparse[i] = 0;
    eASSERT0(env, (txn->dbi_sparse[bitmap_indx] & bitmap_mask) == 0);
    MDBX_txn *scan = txn;
    do {
      eASSERT0(env, scan->dbi_sparse == txn->dbi_sparse);
      eASSERT0(env, scan->n_dbi < dbi + 1);
      scan->n_dbi = (unsigned)dbi + 1;
      scan->dbi_state[dbi] = 0;
      scan = scan->parent;
    } while (scan /* && scan->dbi_sparse == txn->dbi_sparse */);
    txn->dbi_sparse[bitmap_indx] |= bitmap_mask;
    goto lindo;
  }
  if ((txn->dbi_sparse[bitmap_indx] & bitmap_mask) == 0) {
    MDBX_txn *scan = txn;
    do {
      eASSERT0(env, scan->dbi_sparse == txn->dbi_sparse);
      eASSERT0(env, scan->n_dbi == txn->n_dbi);
      scan->dbi_state[dbi] = 0;
      scan = scan->parent;
    } while (scan /* && scan->dbi_sparse == txn->dbi_sparse */);
    txn->dbi_sparse[bitmap_indx] |= bitmap_mask;
    goto lindo;
  }
#else
  if (dbi >= txn->n_dbi) {
    size_t i = txn->n_dbi;
    do
      txn->dbi_state[i] = 0;
    while (dbi >= ++i);
    txn->n_dbi = i;
    goto lindo;
  }
#endif /* MDBX_ENABLE_DBI_SPARSE */

  if (!txn->dbi_state[dbi]) {
  lindo:
    /* dbi-слот ещё не инициализирован в транзакции, а хендл не использовался */
    txn->cursors[dbi] = nullptr;
    MDBX_txn *const parent = txn->parent;
    if (unlikely(parent)) {
      /* вложенная пишущая транзакция */
      int rc = dbi_check(parent, dbi);
      /* копируем состояние dbi-хендла очищая new-флаги. */
      eASSERT0(env, txn->dbi_seqs == parent->dbi_seqs);
      txn->dbi_state[dbi] = parent->dbi_state[dbi] & ~(DBI_FRESH | DBI_CREAT | DBI_DIRTY);
      if (likely(rc == MDBX_SUCCESS)) {
        txn->dbs[dbi] = parent->dbs[dbi];
        rc = txn_shadow_cursors(parent, dbi);
      }
      return rc;
    }
    txn->dbi_seqs[dbi] = 0;
    txn->dbi_state[dbi] = DBI_LINDO;
  } else {
    eASSERT0(env, txn->dbi_seqs[dbi] != env->dbi_seqs[dbi].weak);
    if (unlikely(txn->cursors[dbi])) {
      /* хендл уже использовался в транзакции и остались висячие курсоры */
      txn->dbi_seqs[dbi] = env->dbi_seqs[dbi].weak;
      txn->dbi_state[dbi] = (DBI_SLAIN & txn->dbi_state[dbi]) | DBI_OLDEN | DBI_LINDO;
      return MDBX_DANGLING_DBI;
    }
    if (unlikely(txn->dbi_state[dbi] & (DBI_OLDEN | DBI_VALID | DBI_SLAIN))) {
      /* хендл уже использовался в транзакции, но был закрыт или переоткрыт,
       * висячих курсоров нет */
      txn->dbi_seqs[dbi] = env->dbi_seqs[dbi].weak;
      txn->dbi_state[dbi] = (DBI_SLAIN & txn->dbi_state[dbi]) | DBI_OLDEN | DBI_LINDO;
      return MDBX_BAD_DBI;
    }
  }

  /* хендл не использовался в транзакции, либо явно пере-отрывается при
   * отсутствии висячих курсоров */
  eASSERT0(env,
           (txn->dbi_state[dbi] & (DBI_LINDO | DBI_SLAIN | DBI_OLDEN | DBI_VALID)) == DBI_LINDO && !txn->cursors[dbi]);

  /* биты «новой таблицы» семьи сохраняются (см. сброс ветки скана dbi_open_locked()) */
  const uint8_t preserved_new_table = txn->dbi_state[dbi] & (DBI_CREAT | DBI_FRESH | DBI_DIRTY);

  /* читаем актуальные флаги и sequence */
  struct dbi_snap_result snap = dbi_snap(env, dbi);
  txn->dbi_seqs[dbi] = snap.sequence;
  if (snap.flags & DB_VALID) {
    txn->dbs[dbi].flags = snap.flags & DB_PERSISTENT_FLAGS;
    txn->dbi_state[dbi] =
        ((dbi >= CORE_DBS) ? DBI_LINDO | DBI_VALID | DBI_STALE : DBI_LINDO | DBI_VALID) | preserved_new_table;
    return MDBX_SUCCESS;
  }

  return MDBX_BAD_DBI;
}

int dbi_defer_release(MDBX_env *const env, defer_free_item_t *const chain) {
  size_t length = 0;
  defer_free_item_t *obsolete_chain = nullptr;
#if MDBX_ENABLE_DBI_LOCKFREE
  const uint64_t now = osal_monotime();
  defer_free_item_t **scan = &env->defer_free;
  if (env->defer_free) {
    const uint64_t threshold_1second = osal_16dot16_to_monotime(1 * 65536);
    do {
      defer_free_item_t *item = *scan;
      if (now - item->timestamp < threshold_1second) {
        scan = &item->next;
        length += 1;
      } else {
        *scan = item->next;
        item->next = obsolete_chain;
        obsolete_chain = item;
      }
    } while (*scan);
  }

  eASSERT0(env, *scan == nullptr);
  if (chain) {
    defer_free_item_t *item = chain;
    do {
      item->timestamp = now;
      item = item->next;
    } while (item);
    *scan = chain;
  }
#else  /* MDBX_ENABLE_DBI_LOCKFREE */
  obsolete_chain = chain;
#endif /* MDBX_ENABLE_DBI_LOCKFREE */

  ENSURE_OBJ(env, osal_fastmutex_release(&env->dbi_lock) == MDBX_SUCCESS);
  if (length > 42)
    osal_yield();
  while (obsolete_chain) {
    defer_free_item_t *item = obsolete_chain;
    obsolete_chain = obsolete_chain->next;
    osal_free(item);
  }
  return chain ? MDBX_SUCCESS : MDBX_BAD_DBI;
}

struct dbi_rename_result {
  defer_free_item_t *defer; /* the old name buffer, to be kept for the abort-undo */
  size_t old_len;           /* the old name length, valid when defer != nullptr */
  int err;
};

/* Отложенный undo переименования таблицы: узлы списка хранят старое имя и
 * восстанавливаются в kvs при abort транзакции, в которой выполнено
 * переименование, либо переносятся в родителя при commit вложенной. */
typedef struct dbi_rename_undo {
  struct dbi_rename_undo *next;
  defer_free_item_t *name_item; /* буфер старого имени (с defer-заголовком) */
  size_t name_len;              /* длина строки старого имени */
  unsigned dbi;
} dbi_rename_undo_t;

static __cold void dbi_rename_undo_discharge(MDBX_env *const env, MDBX_txn *const txn, const bool commit) {
  dbi_rename_undo_t *undo = (dbi_rename_undo_t *)txn->dbi_rename_undo;
  txn->dbi_rename_undo = nullptr;
  if (unlikely(!commit)) {
    /* abort: имена восстанавливаются в kvs. Переименованное имя могло не
     * дожить до commit и не покидать транзакцию: слот мог быть уже slain
     * dbi_update() (таблица создана и переименована в одной abort-транзакции)
     * — установка старого имени в slain-слот намеренна, нулевой текущий
     * буфер просто не попадает в defer-цепочку. */
    ENSURE_OBJ(env, osal_fastmutex_acquire(&env->dbi_lock) == MDBX_SUCCESS);
    defer_free_item_t *defer_chain = nullptr;
    while (undo) {
      dbi_rename_undo_t *next = undo->next;
      if (likely(undo->dbi < env->n_dbi)) {
        defer_free_item_t *item = env->kvs[undo->dbi].name.iov_base;
        env->kvs[undo->dbi].name.iov_base = undo->name_item;
        env->kvs[undo->dbi].name.iov_len = undo->name_len;
        if (item) {
          item->next = defer_chain;
          defer_chain = item;
        }
      } else {
        /* the slot is closed (n_dbi shrank) and its old name buffer is detached
         * from the kvs, but it was published there before the rename - the
         * lockfree scan may still hold its copy, so it goes to the same defer
         * chain: a direct free here would be the same UAF as for the replaced
         * buffers above */
        undo->name_item->next = defer_chain;
        defer_chain = undo->name_item;
      }
      osal_free(undo);
      undo = next;
    }
    /* The lockfree dbi_open scan copies the name pointer and dereferences it
     * before its re-check - a direct free here races that scan (the UAF,
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1129), so all these
     * buffers go to the 1-second defer chain, as in the other name-release
     * paths: the delay merely bounds the hazard window of a stale fastpath
     * snapshot, it is not a happens-before (see the slot-close notes above).
     * dbi_defer_release() releases dbi_lock on every outcome, also with an
     * empty chain. */
    dbi_defer_release(env, defer_chain);
  } else if (txn->parent) {
    /* commit вложенной транзакции: обязательство отката переходит к родителю
     * вместе с изменениями вложенной, undo вложенной предшествует по времени
     * и применяется раньше undo родителя */
    dbi_rename_undo_t *last = undo;
    while (last->next)
      last = last->next;
    last->next = (dbi_rename_undo_t *)txn->parent->dbi_rename_undo;
    txn->parent->dbi_rename_undo = undo;
  } else {
    /* commit базовой транзакции: буферы старых имён уходят в deferred-free */
    defer_free_item_t *names = nullptr;
    while (undo) {
      dbi_rename_undo_t *next = undo->next;
      undo->name_item->next = names;
      names = undo->name_item;
      osal_free(undo);
      undo = next;
    }
    if (names) {
      /* dbi_defer_release() only RELEASES env->dbi_lock: the caller must hold
       * it, so it is acquired here and freed by the deferred call */
      ENSURE_OBJ(env, osal_fastmutex_acquire(&env->dbi_lock) == MDBX_SUCCESS);
      dbi_defer_release(env, names);
    }
  }
}

static defer_free_item_t *dbi_rename_undo_attach(MDBX_txn *txn, MDBX_dbi dbi, defer_free_item_t *name_item,
                                                 size_t name_len) {
  dbi_rename_undo_t *undo = osal_malloc(sizeof(dbi_rename_undo_t));
  if (likely(undo)) {
    undo->next = (dbi_rename_undo_t *)txn->dbi_rename_undo;
    undo->name_item = name_item;
    undo->name_len = name_len;
    undo->dbi = (unsigned)dbi;
    txn->dbi_rename_undo = undo;
    /* Гарантирует вызов dbi_update() при завершении транзакции, а в нём —
     * обработку undo. */
    txn->flags |= MDBX_TXN_DIRTY;
    return nullptr;
  }
  /* out-of-memory: буфер возвращается вызывающему для обычного освобождения */
  return name_item;
}

/* Отложенный undo переключения реестра окружения при пересоздании таблицы
 * (см. dbi_bind()): узлы хранят прежние флаги и компараторы слота и
 * восстанавливаются при abort транзакции, в которой выполнено пересоздание,
 * либо переносятся в родителя при commit вложенной; при commit базовой
 * транзакции переключение становится видимым и откат не требуется. */
typedef struct dbi_rebind_tracking {
  struct dbi_rebind_tracking *next;
  MDBX_cmp_func kcmp; /* прежние компараторы слота */
  MDBX_cmp_func vcmp;
  uint16_t old_flags; /* прежние пользовательские флаги таблицы в реестре */
  unsigned dbi;       /* номер слота целиком, слоты ограничены лишь MDBX_MAX_DBI */
  uint32_t post_seq;  /* счётчик слота после переключения, страж целости при разрядке */
  bool restore;       /* вердикт стража разрядки, вычисляется для свежайшего узла слота */
} dbi_rebind_tracking_t;

/* Есть ли у семьи транзакций незакрытое обязательство отката переключения
 * реестра для слота (пересоздание этой семьи): различает собственную
 * пересозданную запись от унаследованной из снимка, которые из данных
 * транзакции неотличимы (и там и там запись пуста и отвечает флагам
 * реестра). Обязательство вложенной при её commit переходит к родителю,
 * поэтому список ищется и у родителей. */
MDBX_NOTHROW_PURE_FUNCTION static bool dbi_rebind_tracking_pending(const MDBX_txn *txn, const size_t dbi) {
  for (const MDBX_txn *t = txn; t; t = t->parent)
    for (const dbi_rebind_tracking_t *undo = (const dbi_rebind_tracking_t *)t->dbi_rebind_tracking; undo;
         undo = undo->next)
      if (undo->dbi == dbi)
        return true;
  return false;
}

/* Восстановление слота реестра после abort пересоздавшей транзакции: прежние
 * флаги и компараторы, пределы и методы поиска пересчитываются по флагам.
 * Счётчик последовательности не откатывается: он был увеличен при
 * переключении, и все, кто мог видеть переключение, обязаны завершиться.
 * Вызывается под env->dbi_lock. */
static __cold void dbi_rebind_rollback(MDBX_env *const env, const size_t dbi, const unsigned old_flags,
                                       MDBX_cmp_func kcmp, MDBX_cmp_func vcmp) {
  tree_t restored;
  memset(&restored, 0, sizeof(restored));
  restored.flags = (uint16_t)old_flags;
  env->kvs[dbi].clc.k.cmp = kcmp;
  env->kvs[dbi].clc.v.cmp = vcmp;
  env->dbs_flags[dbi] = (uint8_t)old_flags | DB_VALID;
  /* Отказ tbl_setup() здесь невозможен: единственная причина отказа - отказ
   * check_table_flags(), а флаги прежние и были приняты тем же вызовом при
   * предыдущем связывании/пересоздании. Вызов выполняется во всех сборках
   * (аргумент eASSERT в release не вычисляется, а пересчёт пределов и методов
   * поиска по восстановленным флагам обязателен - иначе слот остается с
   * пределами последнего пересоздания, ср. dbi_rebind()). */
  const int tbl_setup_rc = tbl_setup(env, &env->kvs[dbi], &restored);
  eASSERT0(env, tbl_setup_rc == MDBX_SUCCESS);
  /* Публикация восстановления не-локинговым читателям (dbi_check()/dbi_changed(),
   * cursor_init()/couple_init(), mdbx_cmp()/mdbx_dcmp()): release-store
   * инкрементированного счётчика несёт край публикации для всех plain-записей
   * выше - иначе читатель с импортированным при переключении post_seq
   * неограниченно наблюдает отменённую конфигурацию как валидную (счётчик
   * совпадает с его снимком, dbi_changed() не срабатывает, а разделяемые
   * компараторы/пределы слота уже прежние). Приращение то же, что и во всех
   * других писателях счётчика (dbi_update(), dbi_rebind(), dbi_close_locked(),
   * dbi_seq_next()) - монотонное смещение вперёд, никогда не сброс: держатели
   * хэндлов, импортированных в окне пересоздания, получают консервативный
   * STALE и пере-валидацию через медленный путь. Синхронизация post_seq
   * ожидающих узлов в предках семьи (dbi_rebind_tracking_discharge()) читает
   * счётчик уже после этого инкремента. */
  atomic_store32(&env->dbi_seqs[dbi], dbi_seq_next(env, dbi), mo_AcquireRelease);
}

static __cold void dbi_rebind_tracking_discharge(MDBX_env *const env, MDBX_txn *const txn, const bool commit) {
  dbi_rebind_tracking_t *undo = (dbi_rebind_tracking_t *)txn->dbi_rebind_tracking;
  txn->dbi_rebind_tracking = nullptr;
  if (unlikely(!commit)) {
    /* abort: реестр окружения восстанавливается, таблица остаётся с прежними
     * флагами и данными. Целость слота стражуется счётчиком, а не буфером
     * имени: имя могло смениться переименованием (не меняет счётчик и не
     * портит восстанавливаемые флаги/компараторы), а закрытие/перевыпуск
     * слота счётчик двигает всегда. Вердикт вычисляется по свежайшему узлу
     * слота - его post_seq, - а старшие узлы слота наследуют его: собственные
     * восстановления счётчик не двигают. */
    ENSURE_OBJ(env, osal_fastmutex_acquire(&env->dbi_lock) == MDBX_SUCCESS);
    for (dbi_rebind_tracking_t *it = undo; it; it = it->next) {
      /* вердикт по счётчику для каждого узла: закрытие или перевыпуск слота
       * увеличил бы счётчик за post_seq переключения */
      it->restore = it->dbi < env->n_dbi && atomic_load32(&env->dbi_seqs[it->dbi], mo_AcquireRelease) == it->post_seq;
    }
    /* Вердикт слота выносит его свежайший узел - первый в списке (список
     * склеен от свежайших к старым): вердикты вычислены до каких-либо
     * восстановлений, а собственные восстановления смещают счётчик вперёд
     * (dbi_rebind_rollback()), поэтому пост-фактум пересчитать вердикт
     * старшего узла по его post_seq нельзя - он наследует вердикт свежайшего.
     * Все проходы - до освобождения узлов. */
    for (dbi_rebind_tracking_t *it = undo; it; it = it->next)
      for (dbi_rebind_tracking_t *newer = undo; newer != it; newer = newer->next)
        if (newer->dbi == it->dbi) {
          it->restore = newer->restore;
          break;
        }
    while (undo) {
      dbi_rebind_tracking_t *next = undo->next;
      if (undo->restore) {
        dbi_rebind_rollback(env, undo->dbi, undo->old_flags, undo->kcmp, undo->vcmp);
        /* Восстановление отменяет лишь последнее пересоздание слота и не
         * откатывает счётчик. Ожидающие узлы этого слота в предках семьи
         * хранят post_seq своего переключения - меньше текущего счётчика,
         * сдвинутого пересозданиями потомков, - и при своей разрядке сочли бы
         * слот перевыпущенным, пропустив восстановление: реестр остался бы с
         * флагами промежуточного пересоздания, а данные таблицы вернулись бы
         * к исходным при abort предка (проявляется, когда abort вложенной со
         * своим пересозданием следует за пересозданием в предке). Синхронизация
         * post_seq с текущим счётчиком сохраняет их стражу: вердикт true здесь
         * означает, что живых переключений после вершины не было, а закрытие/
         * перевыпуск слота после этого аборта по-прежнему сместит счётчик за
         * обновлённый post_seq и отвергнет восстановление. */
        const uint32_t seq = atomic_load32(&env->dbi_seqs[undo->dbi], mo_AcquireRelease);
        /* The family's own handles keep validating. Not because they could not
         * have imported a rebind's configuration - at the commit of a nested
         * rebind the parent's handle inherits the recreated configuration (the
         * parent's dbs[] update of nested_join(), src/txn-nested.c) and may then
         * abort - but because an aborting transaction dies on its own abort,
         * and the rollbacks of this loop, composed from the freshest undo node
         * to the eldest, land the registry on the configuration of the
         * surviving ancestors, whose handles the sync of the family-shared
         * txn->dbi_seqs array keeps valid. The publication edge (see
         * dbi_rebind_rollback()) addresses only the foreign holders that
         * imported the counter in the rebind window - the owner-approved
         * effect. */
        txn->dbi_seqs[undo->dbi] = seq;
        for (MDBX_txn *p = txn->parent; p; p = p->parent)
          for (dbi_rebind_tracking_t *it = (dbi_rebind_tracking_t *)p->dbi_rebind_tracking; it; it = it->next)
            if (it->dbi == undo->dbi)
              it->post_seq = seq;
      }
      osal_free(undo);
      undo = next;
    }
    ENSURE_OBJ(env, osal_fastmutex_release(&env->dbi_lock) == MDBX_SUCCESS);
  } else if (txn->parent) {
    /* commit вложенной транзакции: обязательство отката переходит к родителю
     * вместе с изменениями вложенной. Узлы вложенной моложе ожидающих узлов
     * родителя и в слитом списке восстанавливаются раньше них; возникшие
     * позже обязательства родителя прикрепляются к голове списка, поэтому
     * разрядка всегда идёт от самых молодых узлов к самым старым. */
    dbi_rebind_tracking_t *last = undo;
    while (last->next)
      last = last->next;
    last->next = (dbi_rebind_tracking_t *)txn->parent->dbi_rebind_tracking;
    txn->parent->dbi_rebind_tracking = undo;
  } else {
    /* commit базовой транзакции: переключение реестра стало видимым */
    while (undo) {
      dbi_rebind_tracking_t *next = undo->next;
      osal_free(undo);
      undo = next;
    }
  }
}
/*> dist-cutoff-begin */
/* The tests' hold of the next shared-slot fill and of the next rebind, armed
 * through the testing API (mdbx_tst_dbi_fill_hold_arm()/
 * mdbx_tst_dbi_rebind_hold_arm(), tests/api.h): the entrant that finds the arm
 * consumes it, reports itself by the hit word and spins until the release
 * (mdbx_tst_dbi_fill_hold_release()/mdbx_tst_dbi_rebind_hold_release()),
 * holding its window - the fill's between its baseline sequence read and its
 * stores (the consult lives beside it, src/table.c
 * tst_dbi_fill_hold_consult()), the rebind's between its poison-window bump
 * and its config stores, so the consult below sits right after the bump. The
 * regression units land the other actor's complete run inside the held
 * window, forcing the fill-vs-rebind interleave of the issue
 * https://github.com/Mithril-mine/libmdbx-devel/issues/1094 deterministically
 * (the lck hooks precedent of first-open-choice-race-gh0891). Dev-only: the
 * only caller of these six is tests/api.c, cut from the amalgamated sources;
 * the consult costs one relaxed load on this cold path of the dev tree, and
 * in the amalgamated sources neither these functions nor the state
 * (MDBX_env::tst_dbi_hold, src/internals.h) nor the call sites remain. A
 * debug instrument (the TST_RDT_JOURNAL tier discipline): compiled only at
 * MDBX_DEBUG > 0 - at MDBX_DEBUG < 1 no symbols, no state, no call sites
 * (the call sites go through the gate macros of src/proto.h); the CHECKING
 * tiers carry none of it, the injectors add no assert checks of their own. */
#if MDBX_DEBUG > 0
MDBX_INTERNAL int dbi_tst_fill_hold_arm(MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  atomic_store32(&env->tst_dbi_hold.fill_release, 0, mo_Relaxed);
  atomic_store32(&env->tst_dbi_hold.fill_hit, 0, mo_Relaxed);
  atomic_store32(&env->tst_dbi_hold.fill_armed, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

MDBX_INTERNAL int dbi_tst_fill_hold_hit(const MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  return atomic_load32(&env->tst_dbi_hold.fill_hit, mo_AcquireRelease) ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE;
}

MDBX_INTERNAL int dbi_tst_fill_hold_release(MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  atomic_store32(&env->tst_dbi_hold.fill_release, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

MDBX_INTERNAL int dbi_tst_rebind_hold_arm(MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  atomic_store32(&env->tst_dbi_hold.rebind_release, 0, mo_Relaxed);
  atomic_store32(&env->tst_dbi_hold.rebind_hit, 0, mo_Relaxed);
  atomic_store32(&env->tst_dbi_hold.rebind_armed, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

MDBX_INTERNAL int dbi_tst_rebind_hold_hit(const MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  return atomic_load32(&env->tst_dbi_hold.rebind_hit, mo_AcquireRelease) ? MDBX_RESULT_TRUE : MDBX_RESULT_FALSE;
}

MDBX_INTERNAL int dbi_tst_rebind_hold_release(MDBX_env *const env) {
  if (unlikely(!env))
    return MDBX_EINVAL;
  atomic_store32(&env->tst_dbi_hold.rebind_release, 1, mo_AcquireRelease);
  return MDBX_SUCCESS;
}

static __always_inline void tst_dbi_rebind_hold_consult(MDBX_env *const env) {
  /* The relaxed load gates the CAS: one relaxed load on every call, the
   * locked RMW only when the arm is found. The relaxed order is enough: a
   * stale zero only skips the CAS - the same state as a failed one - and
   * the CAS carries the ordering of the armed path itself. */
  if (unlikely(atomic_load32(&env->tst_dbi_hold.rebind_armed, mo_Relaxed) != 0) &&
      atomic_cas32(&env->tst_dbi_hold.rebind_armed, 1, 0)) {
    atomic_store32(&env->tst_dbi_hold.rebind_hit, 1, mo_AcquireRelease);
    while (atomic_load32(&env->tst_dbi_hold.rebind_release, mo_AcquireRelease) == 0)
      atomic_yield();
  }
}
#endif /* MDBX_DEBUG > 0 */
/*< dist-cutoff-end */

/* Переключение реестра окружения на пересозданную таблицу: «отравление»
 * слота, новые компараторы, флаги и пределы, новый sequence. Не может
 * отказать: check_table_flags() пользовательских флагов выполнен при входе
 * в mdbx_dbi_open(). Выполняется только после успешного пересоздания
 * таблицы, чтобы отказ не трогал реестр (лемма
 * failed-open-keeps-env-handle-state из docs/engineering/libmdbx-invariants/verification-catalog.md). */
static __cold int dbi_rebind(MDBX_txn *txn, const size_t dbi, unsigned user_flags, MDBX_cmp_func keycmp,
                             MDBX_cmp_func datacmp) {
  MDBX_env *const env = txn->env;
  env->dbs_flags[dbi] = DB_POISON;
  atomic_store32(&env->dbi_seqs[dbi], dbi_seq_next(env, dbi), mo_AcquireRelease);
  /*> dist-cutoff-begin */
  /* the tests' mid-rebind hold: dbs_flags here reads DB_POISON and the slot's
   * sequence is the bump's, so the raced fill's repair (tbl_slot_repair(),
   * src/table.c) takes its poison-wait leg while the held window keeps it */
  TST_DBI_REBIND_HOLD_CONSULT(env);
  /*< dist-cutoff-end */

  const uint32_t seq = dbi_seq_next(env, dbi);
  const uint16_t db_flags = user_flags & DB_PERSISTENT_FLAGS;
  env->kvs[dbi].clc.k.cmp = keycmp;
  env->kvs[dbi].clc.v.cmp = datacmp;
  txn->dbs[dbi].flags = db_flags;
  txn->dbs[dbi].dupfix_size = 0;
  /* Отказ tbl_setup() здесь невозможен: единственная причина - отказ
   * check_table_flags() для флагов, а они проверены тем же вызовом на входе
   * в mdbx_dbi_open(), до каких-либо записей. Вызов выполняется во всех
   * сборках (аргумент eASSERT в release не вычисляется - производить
   * привязку реестра внутри assert'а нельзя), реестр в этой точке ещё не
   * тронут после «отравления», поэтому никакой откат не требуется. */
  const int tbl_setup_rc = tbl_setup(env, &env->kvs[dbi], &txn->dbs[dbi]);
  eASSERT0(env, tbl_setup_rc == MDBX_SUCCESS);
  if (unlikely(tbl_setup_rc != MDBX_SUCCESS)) {
    txn->dbi_state[dbi] = DBI_LINDO;
    txn->flags |= MDBX_TXN_ERROR;
    return MDBX_PROBLEM;
  }

  env->dbs_flags[dbi] = (uint8_t)db_flags | DB_VALID;
  atomic_store32(&env->dbi_seqs[dbi], seq, mo_AcquireRelease);
  txn->dbi_seqs[dbi] = seq;
  return MDBX_SUCCESS;
}

/* Отказ честного пересоздания отсутствующей в снимке таблицы (record_absent
 * в dbi_bind()): сброс ветки скана dbi_open_locked() и импорт затёрли метку
 * drop'а на пути к пересозданию, а таблица в снимке по-прежнему отсутствует.
 * Восстанавливаем форму состояния, оставленную mdbx_drop() - DBI_SLAIN плюс
 * биты «новой таблицы» семьи, - как если бы open не выполнялся: commit закроет
 * слот, abort закроет его для созданной в семье таблицы (DBI_CREAT), а
 * повторный open по имени ответит кодами slain-хэндла, как из bailout-ветки
 * create:. Для вызывающих dbi_bind() без сброса ветки скана (fastpath
 * dbi_open() и псевдо-открытия) метка ещё в состоянии - вызов здесь
 * идемпотентен и сохраняет её биты семьи; на пути ветки скана восстановление
 * выполняет выход gone dbi_open_locked() (одна точка на все отказы ноги).
 * Для существующей в снимке записи (ветка tbl_rebind) метка не нужна:
 * таблица жива и слот остаётся за ней. */
static __cold void dbi_bind_fail_slain(MDBX_txn *txn, const size_t dbi) {
  txn->dbi_state[dbi] = (txn->dbi_state[dbi] & (DBI_LINDO | DBI_OLDEN | DBI_CREAT | DBI_FRESH | DBI_DIRTY)) | DBI_SLAIN;
}

/* Export or close DBI handles opened in this txn. */
int dbi_update(MDBX_txn *txn, bool commit) {
  MDBX_env *const env = txn->env;
  bool locked = false;
  defer_free_item_t *defer_chain = nullptr;
  /* Commit вложенной транзакции ничего не разряжает: удаление становится
   * видимым другим транзакциям лишь на коммите базовой, и родитель ещё может
   * откатиться, восстановив таблицу. Метки DBI_SLAIN, перенесённые в родителя
   * вместе с изменениями вложенной, закроют слоты на его завершении — форма
   * «обязательство переходит к родителю», как у undo переименований выше. */
  if (!commit || !txn->parent)
    TXN_FOREACH_DBI_USER(txn, dbi) {
      if (likely((txn->dbi_state[dbi] & (commit ? DBI_SLAIN : DBI_CREAT)) == 0))
        continue;
      if (!locked) {
        int err = osal_fastmutex_acquire(&env->dbi_lock);
        if (unlikely(err != MDBX_SUCCESS))
          return err;
        locked = true;
        if (unlikely(dbi >= env->n_dbi))
          /* хендл был закрыт из другого потока пока захватывали блокировку */
          continue;
      }
      tASSERT0(txn, dbi < env->n_dbi);
      if (dbi_changed(txn, dbi))
        continue;
      /* Синхронизация env->dbs_flags из txn->dbs на коммите (ветка без
       * DBI_SLAIN в прежнем фильтре здесь) никогда не была достижима:
       * фильтр пропускает на коммите лишь DBI_SLAIN-слоты, а переключение
       * реестра при пересоздании выполняется при open, поскольку компараторы
       * слота разделяются курсорами всех транзакций (лемма
       * dropped-table-recreate-honest-binding). */
      {
        uint32_t seq = dbi_seq_next(env, dbi);
        defer_free_item_t *item = env->kvs[dbi].name.iov_base;
        if (item) {
          env->dbs_flags[dbi] = 0;
          env->kvs[dbi].name.iov_len = 0;
          env->kvs[dbi].name.iov_base = nullptr;
          /* the publication of the slot close (all the plain stores above) is
           * carried by the release-store of the sequence itself; the buffer is
           * unreachable as a chain node (next/timestamp) until it is linked
           * into the defer list, which is read only under dbi_lock. Once
           * linked, its first bytes are overwritten by the defer-item header
           * (next/timestamp), and the >= 1 second delay of dbi_defer_release()
           * merely bounds the hazard window of a dereference through a stale
           * fastpath snapshot: a time window is not a happens-before, the
           * delay guarantees neither the content nor the lifetime, and a
           * thread preempted longer than it dereferences freed memory - the
           * known misuse-API hazard class, cf. the hazard-loop note in
           * mdbx_dbi_close() (src/api-dbi.c). The canonical statement of
           * this dependency is the lemma
           * `@anchor:dbi-name-defer-release-hazard-window`
           * (docs/engineering/module-interfaces.md) */
          atomic_store32(&env->dbi_seqs[dbi], seq, mo_AcquireRelease);
          item->next = defer_chain;
          defer_chain = item;
        } else {
          eASSERT0(env, env->kvs[dbi].name.iov_len == 0);
          eASSERT0(env, env->dbs_flags[dbi] == 0);
        }
      }
    }

  if (locked) {
    size_t i = env->n_dbi;
    eASSERT0(env, env->n_dbi >= CORE_DBS);
    while ((env->dbs_flags[i - 1] & DB_VALID) == 0) {
      --i;
      eASSERT0(env, i >= CORE_DBS);
      eASSERT0(env, !env->dbs_flags[i] && !env->kvs[i].name.iov_len && !env->kvs[i].name.iov_base);
    }
    env->n_dbi = (unsigned)i;
    dbi_defer_release(env, defer_chain);
  }

  /* Отложенный undo переименований таблиц: при abort имена
   * восстанавливаются в kvs, при commit базовой транзакции буферы уходят
   * в deferred-free, при commit вложенной — долг отката переходит к родителю. */
  if (unlikely(txn->dbi_rename_undo != nullptr))
    dbi_rename_undo_discharge(env, txn, commit);
  /* Отложенный undo переключения реестра при пересоздании таблицы: при abort
   * прежние флаги и компараторы восстанавливаются, при commit вложенной —
   * долг переходит к родителю, при commit базовой — переключение видимо. */
  if (unlikely(txn->dbi_rebind_tracking != nullptr))
    dbi_rebind_tracking_discharge(env, txn, commit);
  return MDBX_SUCCESS;
}

/* Нога пересоздания dbi_bind(): флаги различаются и задан MDBX_CREATE.
 * Вынесена из dbi_bind() в __cold-хелпер: стековые cursor_couple_t не должны
 * раздувать кадр dbi_bind() для всех вызывающих, включая lockfree-fastpath
 * и псевдо-открытия MAIN_DBI/FREE_DBI. */
static __cold int dbi_bind_recreate(MDBX_txn *txn, const size_t dbi, unsigned user_flags, MDBX_cmp_func keycmp,
                                    MDBX_cmp_func datacmp) {
  const MDBX_env *const env = txn->env;
  const bool family_recreated = dbi_rebind_tracking_pending(txn, dbi);
  bool record_absent = false;
  if ((txn->dbi_state[dbi] & DBI_STALE) || family_recreated) {
    eASSERT0(env, env->dbs_flags[dbi] & DB_VALID);
    /* Присутствие записи проверяется tbl_fetch() напрямую, без
     * dbi_gone(): отсутствие записи в снимке ещё не делает хэндл
     * «погибшим» для всей семьи транзакций - хэндлы родителей остаются
     * при своих снимках, а нечестного состояния (OLDEN) быть не должно
     * ни у кого, пересоздание привязывает слот целиком. */
    cursor_couple_t refresh_cx;
    int err = tbl_fetch(txn, &refresh_cx.outer, dbi, &env->kvs[dbi].name, txn->dbs[dbi].flags);
    if (unlikely(err != MDBX_SUCCESS && err != MDBX_NOTFOUND))
      /* Отказ-ссылка (не MDBX_NOTFOUND) сама по себе не устанавливает
       * отсутствие записи - и потому не является основанием восстановления
       * здесь. Но когда у слота была метка drop'а, отсутствие установлено самим
       * drop'ом (метку пишет mdbx_drop() этой же семьи транзакций): на пути
       * ветки скана сброс/импорт сняли её, и отказ-ссылка доходит до выхода
       * gone dbi_open_locked(), где форма drop'а восстанавливается по снятому
       * снимку (slain_origin/family_bits); прямые вызывающие dbi_bind()
       * доходят сюда с меткой ещё в состоянии - она не теряется. */
      return err;
    /* В пишущей транзакции отсутствие записи означает «таблица удалена в
     * этой или в зафиксированной вложенной транзакции», serialization
     * пишущих транзакций исключает остальные причины. */
    record_absent = err == MDBX_NOTFOUND;
    if (!record_absent) {
      err = tbl_setup_ifneed(txn->env, &env->kvs[dbi], &txn->dbs[dbi], dbi);
      if (unlikely(err != MDBX_SUCCESS))
        return err;
      if (unlikely(dbi_changed(txn, dbi)))
        return MDBX_BAD_DBI;
      txn->dbi_state[dbi] &= (uint8_t)~DBI_STALE;
    }
  }

  /* Запись существует в снимке транзакции с флагами реестра, и это не
   * пересоздание этой семьи: таблица действительно существовала до
   * обращения и пуста - пересоздание прежним образом, с немедленным
   * переключением реестра и DBI_CREAT (abort такой транзакции закрывает
   * слот). Для пересозданной семьёй записи этот путь недоступен: она
   * обязана идти через tbl_rebind()/tbl_create() с undo-узлом, иначе
   * abort оставил бы реестр с чужими флагами. */
  if (!record_absent && !family_recreated &&
      (txn->dbs[dbi].flags & DB_PERSISTENT_FLAGS) == (env->dbs_flags[dbi] & DB_PERSISTENT_FLAGS)) {
    /* Пересоздание существующей пустой таблицы. */
    eASSERT0(env, ((env->dbs_flags[dbi] ^ txn->dbs[dbi].flags) & DB_PERSISTENT_FLAGS) == 0);
    eASSERT0(env, (txn->dbi_state[dbi] & (DBI_LINDO | DBI_VALID | DBI_STALE)) == (DBI_LINDO | DBI_VALID));
    if (unlikely(txn->dbs[dbi].leaf_pages))
      return /* FIXME: return extended info */ MDBX_INCOMPATIBLE;

    /* Пересоздаём table если там пусто */
    if (unlikely(txn->cursors[dbi]))
      return MDBX_DANGLING_DBI;
    eASSERT0(env, txn->dbs[dbi].height == 0 && txn->dbs[dbi].items == 0 && txn->dbs[dbi].root == P_INVALID);
    int err = dbi_rebind(txn, dbi, user_flags, keycmp, datacmp);
    if (unlikely(err != MDBX_SUCCESS)) {
      txn->dbi_state[dbi] = DBI_LINDO;
      txn->flags |= MDBX_TXN_ERROR;
      return err;
    }
    txn->dbi_state[dbi] = DBI_LINDO | DBI_VALID | DBI_CREAT | DBI_DIRTY;
    txn->flags |= MDBX_TXN_DIRTY;
    return MDBX_SUCCESS;
  }

  /* Запись уже несёт запрашиваемые флаги (пересоздана этой семьёй, и не
   * удалена после): обычное связывание - выполняет хвост dbi_bind(), о чём
   * сигнализируем MDBX_RESULT_TRUE (внутренний маркер продолжения, не
   * возвращается наружу mdbx_dbi_open()). Иначе - честное пересоздание
   * таблицы, отсутствующей в снимке транзакции (удалённой в этой или в
   * зафиксированной вложенной транзакции), либо пересозданной этой семьёй
   * с иными флагами. */
  if (!record_absent && ((txn->dbs[dbi].flags ^ user_flags) & DB_PERSISTENT_FLAGS) == 0) {
    eASSERT0(env, (txn->dbi_state[dbi] & (DBI_LINDO | DBI_VALID)) == (DBI_LINDO | DBI_VALID));
    return MDBX_RESULT_TRUE;
  }

  /* N_TREE-запись пишется сразу (tbl_create/tbl_rebind), а
   * переключение реестра выполняется лишь после успеха: отказ не трогает
   * реестр (лемма failed-open-keeps-env-handle-state). Переключение
   * (новые компараторы и sequence) немедленно завершает чужие хэндлы
   * прежней таблицы: курсоры всех транзакций разделяют компараторы слота
   * и не могут читать прежний снимок новыми компараторами. Отложенный
   * undo (dbi_rebind_tracking_t) восстанавливает прежний реестр при abort. */
  if (unlikely(txn->cursors[dbi])) {
    /* Висячие курсоры слота: ответ - MDBX_DANGLING_DBI, но слот обязан
     * сохранить форму drop'а (см. dbi_bind_fail_slain()), иначе commit
     * оставит DB_VALID-слот несуществующей таблицы. В checking-сборках
     * сюда не дойти: висячие курсоры ловит eASSERT0 ветки скана
     * dbi_open_locked() и импорт отвечает раньше. */
    if (record_absent)
      dbi_bind_fail_slain(txn, dbi);
    return MDBX_DANGLING_DBI;
  }
  if (unlikely(txn->dbs[dbi].leaf_pages)) {
    /* Непустая таблица отсутствующей в снимке записи быть не может (запись
     * удалена вместе с деревом), но отказ обязан сохранить форму drop'а -
     * как всякий выход честной ноги после установления отсутствия записи. */
    if (record_absent)
      dbi_bind_fail_slain(txn, dbi);
    return /* FIXME: return extended info */ MDBX_INCOMPATIBLE;
  }

  dbi_rebind_tracking_t *undo = osal_malloc(sizeof(dbi_rebind_tracking_t));
  if (unlikely(!undo)) {
    /* Отказ alloc узла undo: для отсутствующей в снимке таблицы слот обязан
     * закрыться на коммите - восстанавливаем метку drop'а (см.
     * dbi_bind_fail_slain()), иначе commit оставит DB_VALID-слот
     * несуществующей таблицы, а сохранившийся DBI_DIRTY позволил бы
     * txn_basal_update_tbl_roots() вернуть запись (тихое воскрешение). */
    if (record_absent)
      dbi_bind_fail_slain(txn, dbi);
    return MDBX_ENOMEM;
  }
  undo->next = (dbi_rebind_tracking_t *)txn->dbi_rebind_tracking;
  undo->dbi = (unsigned)dbi;
  undo->old_flags = (uint16_t)(env->dbs_flags[dbi] & DB_PERSISTENT_FLAGS);
  undo->kcmp = env->kvs[dbi].clc.k.cmp;
  undo->vcmp = env->kvs[dbi].clc.v.cmp;

  int err;
  if (record_absent) {
    cursor_couple_t maind_cx;
    err = cursor_init(&maind_cx.outer, txn, MAIN_DBI);
    if (likely(err == MDBX_SUCCESS))
      err = tbl_create(txn, &maind_cx.outer, dbi, &env->kvs[dbi].name, user_flags);
  } else {
    /* запись уже есть в этой транзакции с флагами предыдущего
     * пересоздания: тело записи заменяется без изменения формы MAIN_DBI */
    err = tbl_rebind(txn, dbi, user_flags);
  }
  if (unlikely(err != MDBX_SUCCESS)) {
    osal_free(undo);
    /* отказ tbl_create(): таблица отсутствует в снимке, слот обязан
     * закрыться на коммите (см. dbi_bind_fail_slain()); для живой записи
     * (tbl_rebind) метка не нужна */
    if (record_absent)
      dbi_bind_fail_slain(txn, dbi);
    return err;
  }

  err = dbi_rebind(txn, dbi, user_flags, keycmp, datacmp);
  if (unlikely(err != MDBX_SUCCESS)) {
    osal_free(undo);
    if (record_absent)
      dbi_bind_fail_slain(txn, dbi);
    else
      txn->dbi_state[dbi] = DBI_LINDO;
    txn->flags |= MDBX_TXN_ERROR;
    return err;
  }

  undo->post_seq = atomic_load32(&env->dbi_seqs[dbi], mo_AcquireRelease);
  txn->dbi_rebind_tracking = undo;
  /* биты «новой таблицы» семьи сохраняются: созданная здесь таблица
   * обязана закрыть слот на abort (DBI_CREAT), как и любой другой
   * след этой транзакции, иначе abort оставил бы в реестре слот
   * несуществующей таблицы. */
  txn->dbi_state[dbi] = DBI_LINDO | DBI_VALID | DBI_DIRTY | (txn->dbi_state[dbi] & (DBI_CREAT | DBI_FRESH));
  txn->flags |= MDBX_TXN_DIRTY;
  return MDBX_SUCCESS;
}
int dbi_bind(MDBX_txn *txn, const size_t dbi, unsigned user_flags, MDBX_cmp_func keycmp, MDBX_cmp_func datacmp) {
  const MDBX_env *const env = txn->env;
  eASSERT0(env, dbi < txn->n_dbi && dbi < env->n_dbi);
  eASSERT0(env, dbi_state(txn, dbi) & DBI_LINDO);
  eASSERT0(env, env->dbs_flags[dbi] != DB_POISON);
  if ((env->dbs_flags[dbi] & DB_VALID) == 0) {
    eASSERT0(env, !env->kvs[dbi].clc.k.cmp && !env->kvs[dbi].clc.v.cmp && !env->kvs[dbi].name.iov_len &&
                      !env->kvs[dbi].name.iov_base && !atomic_load_size(&env->kvs[dbi].clc.k.lmax, mo_Relaxed) &&
                      !atomic_load_size(&env->kvs[dbi].clc.k.lmin, mo_Relaxed) &&
                      !atomic_load_size(&env->kvs[dbi].clc.v.lmax, mo_Relaxed) &&
                      !atomic_load_size(&env->kvs[dbi].clc.v.lmin, mo_Relaxed));
  } else {
    eASSERT0(env, !(txn->dbi_state[dbi] & DBI_VALID) || (txn->dbs[dbi].flags | DB_VALID) == env->dbs_flags[dbi]);
    eASSERT0(env, env->kvs[dbi].name.iov_base || dbi < CORE_DBS);
  }

  /* Если dbi уже использовался, то корректными считаем четыре варианта:
   * 1) user_flags равны MDBX_DB_ACCEDE
   *   = предполагаем что пользователь открывает существующую table,
   *     при этом код проверки не позволит установить другие компараторы.
   * 2) user_flags нулевые, а оба компаратора пустые/нулевые или равны текущим
   *   = предполагаем что пользователь открывает существующую table
   *     старым способом с нулевыми с флагами по-умолчанию.
   * 3) user_flags совпадают, а компараторы не заданы или те же
   *    = предполагаем что пользователь открывает table указывая все параметры;
   * 4) user_flags отличаются, но table пустая и задан флаг MDBX_CREATE
   *    = предполагаем что пользователь пересоздает table;
   */
  if ((user_flags ^ env->dbs_flags[dbi]) & DB_PERSISTENT_FLAGS) {
    /* flags are differs, check other conditions */
    if (((!keycmp || keycmp == env->kvs[dbi].clc.k.cmp) && (!datacmp || datacmp == env->kvs[dbi].clc.v.cmp)) &&
        (user_flags & MDBX_DB_ACCEDE) != 0) {
      /* ACCEDE связывает хэндл с флагами реестра. Если снимок транзакции
       * несёт иные флаги (пересоздание таблицы ещё не стало видимым), хэндл
       * оказался бы привязан к прежнему дереву новыми компараторами
       * реестра - отвечаем отказом вместо молчаливой порчи. */
      if (unlikely((txn->dbs[dbi].flags & DB_PERSISTENT_FLAGS) != (env->dbs_flags[dbi] & DB_PERSISTENT_FLAGS)))
        return /* FIXME: return extended info */ MDBX_INCOMPATIBLE;
      user_flags = env->dbs_flags[dbi] & DB_PERSISTENT_FLAGS;
    } else if ((user_flags & MDBX_CREATE) == 0)
      return /* FIXME: return extended info */ MDBX_INCOMPATIBLE;
    else {
      /* flags are differs, and MDBX_CREATE is set: the re-create leg.
       * Вынесена в __cold-хелпер: её стековые cursor_couple_t не должны
       * раздувать кадр dbi_bind() для всех вызывающих, включая
       * lockfree-fastpath и псевдо-открытия MAIN_DBI/FREE_DBI. */
      const int rc = dbi_bind_recreate(txn, dbi, user_flags, keycmp, datacmp);
      if (likely(rc != MDBX_RESULT_TRUE))
        return rc;
      /* запись уже несёт запрашиваемые флаги: обычное связывание - хвост ниже */
    }
  }

  if (!keycmp)
    keycmp = (env->dbs_flags[dbi] & DB_VALID) ? env->kvs[dbi].clc.k.cmp : builtin_keycmp(user_flags);
  if (env->kvs[dbi].clc.k.cmp != keycmp) {
    if (env->dbs_flags[dbi] & DB_VALID)
      return MDBX_EINVAL;
    env->kvs[dbi].clc.k.cmp = keycmp;
    clc_reset_methods(&env->kvs[dbi].clc.k);
  }

  if (!datacmp)
    datacmp = (env->dbs_flags[dbi] & DB_VALID) ? env->kvs[dbi].clc.v.cmp : builtin_datacmp(user_flags);
  if (env->kvs[dbi].clc.v.cmp != datacmp) {
    if (env->dbs_flags[dbi] & DB_VALID)
      return MDBX_EINVAL;
    env->kvs[dbi].clc.v.cmp = datacmp;
    clc_reset_methods(&env->kvs[dbi].clc.v);
  }

  return MDBX_SUCCESS;
}

static inline size_t dbi_namelen(const MDBX_val name) {
  return (name.iov_len > sizeof(defer_free_item_t)) ? name.iov_len : sizeof(defer_free_item_t);
}

static inline int dbi_open_locked_fetch_main(MDBX_txn *txn, cursor_couple_t *maindb_cx, size_t slot,
                                             const MDBX_val *name, unsigned user_flags) {
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
  void *preserve_userctx = maindb_cx->userctx;
#endif /* MEMCHECK || ASAN */
  int err = tbl_fetch(txn, &maindb_cx->outer, slot, name, user_flags);
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
  maindb_cx->userctx = preserve_userctx;
#endif /* MEMCHECK || ASAN */
  return err;
}

static int dbi_open_locked(MDBX_txn *txn, cursor_couple_t *maindb_cx, unsigned user_flags, MDBX_cmp_func keycmp,
                           MDBX_cmp_func datacmp, MDBX_val name, const size_t fastpath_slot,
                           defer_free_item_t **defer_chain) {
  MDBX_env *const env = txn->env;
  *defer_chain = nullptr;
  int rc;

  /* Cannot mix named table(s) with DUPSORT flags */
  tASSERT0(txn, (txn->dbi_state[MAIN_DBI] & (DBI_LINDO | DBI_VALID | DBI_STALE)) == (DBI_LINDO | DBI_VALID));
  if (unlikely(txn->dbs[MAIN_DBI].flags & MDBX_DUPSORT)) {
    if (unlikely((user_flags & MDBX_CREATE) == 0))
      return MDBX_NOTFOUND;
    if (unlikely(txn->dbs[MAIN_DBI].leaf_pages))
      /* В MainDB есть записи, либо она уже использовалась. */
      return MDBX_INCOMPATIBLE;

    /* Пересоздаём MainDB когда там пусто. */
    tASSERT0(txn,
             txn->dbs[MAIN_DBI].height == 0 && txn->dbs[MAIN_DBI].items == 0 && txn->dbs[MAIN_DBI].root == P_INVALID);
    if (unlikely(txn->cursors[MAIN_DBI]))
      return MDBX_DANGLING_DBI;
    env->dbs_flags[MAIN_DBI] = DB_POISON;
    atomic_store32(&env->dbi_seqs[MAIN_DBI], dbi_seq_next(env, MAIN_DBI), mo_AcquireRelease);

    const uint32_t seq = dbi_seq_next(env, MAIN_DBI);
    const uint16_t main_flags = txn->dbs[MAIN_DBI].flags & (MDBX_REVERSEKEY | MDBX_INTEGERKEY);
    env->kvs[MAIN_DBI].clc.k.cmp = builtin_keycmp(main_flags);
    env->kvs[MAIN_DBI].clc.v.cmp = builtin_datacmp(main_flags);
    txn->dbs[MAIN_DBI].flags = main_flags;
    txn->dbs[MAIN_DBI].dupfix_size = 0;
    rc = tbl_setup(env, &env->kvs[MAIN_DBI], &txn->dbs[MAIN_DBI]);
    if (unlikely(rc != MDBX_SUCCESS)) {
      txn->dbi_state[MAIN_DBI] = DBI_LINDO;
      txn->flags |= MDBX_TXN_ERROR;
      env_set_fatal_error(env);
      return rc;
    }
    env->dbs_flags[MAIN_DBI] = (uint8_t)main_flags | DB_VALID;
    txn->dbi_seqs[MAIN_DBI] = atomic_store32(&env->dbi_seqs[MAIN_DBI], seq, mo_AcquireRelease);
    txn->dbi_state[MAIN_DBI] |= DBI_DIRTY;
    txn->flags |= MDBX_TXN_DIRTY;
  }

  tASSERT0(txn, env->kvs[MAIN_DBI].clc.k.cmp);
  defer_free_item_t *clone = nullptr;
  /* The slot found by the name scan is a foreign, live one: the failures of the scan-found leg must not
   * touch its registry state (see the gone label). The claim is set when this call allocates a fresh or
   * a released slot, whose poison/name/sequence writes the bailout must roll back. */
  bool slot_claimed = false;
  /* The drop's shape of the name-matched slot, saved before dbi_check() and the scan-branch reset
   * rewrite the transaction's state: every error exit of this leg (the gone label, and the create:
   * leg's bailout) restores DBI_SLAIN plus the family bits, so the commit closes the slot of the
   * dropped table and the abort closes the slot of a table created in this transaction family
   * (the issue https://github.com/Mithril-mine/libmdbx-devel/issues/1003 class). A SLAIN mark is
   * always this family's own recorded drop (mdbx_drop()), never a hypothesis about the snapshot,
   * so the restoration is sound for every refusal on the way - the absent record is established
   * by the drop itself, not by the fetch. False/zero until a name match, and the scan never
   * continues past a match - the bailout of the claimed slots always sees the untouched pair. */
  uint8_t family_bits = 0;
  bool slain_origin = false;

  size_t slot = env->n_dbi;
  /* Is the DB already open? */
  for (size_t scan = CORE_DBS; scan < env->n_dbi; ++scan) {
    if ((env->dbs_flags[scan] & DB_VALID) == 0) {
      /* Remember this free slot */
      slot = (slot < scan) ? slot : scan;
      continue;
    }
    if (env->kvs[MAIN_DBI].clc.k.cmp(&name, &env->kvs[scan].name) == 0) {
      slot = scan;
      /* The drop's shape is saved before dbi_check(): its lazy import rewrites the state
       * (DBI_OLDEN without the family bits) when the slot's sequence has drifted. The guard
       * access yields 0 for a slot this transaction has not imported yet - the correct shape,
       * since a commit-time drop closes the slot (the scan cannot match it) and a family-local
       * drop defines the state itself (the dbi-state-shape-of-unimported-slot lemma of
       * docs/engineering/libmdbx-invariants/verification-catalog.md). A direct read would depend on the recycled
       * transaction's memory, which the setup declares by VALGRIND_MAKE_MEM_UNDEFINED(). */
      const uint8_t drop_shape = dbi_state(txn, slot);
      family_bits = drop_shape & (DBI_CREAT | DBI_FRESH | DBI_DIRTY);
      slain_origin = (drop_shape & DBI_SLAIN) != 0;
      rc = dbi_check(txn, slot);
      if (unlikely(rc != MDBX_SUCCESS)) {
        if (rc != MDBX_BAD_DBI)
          goto gone;
        if (txn->dbi_state[slot] & DBI_SLAIN) {
          /* таблица была удалена в этой или в зафиксированной дочерней транзакции;
           * метка может быть в композиции с CREAT|FRESH|DIRTY родителя - таблица,
           * созданная в этой семье, удалена в зафиксированной вложенной */
          if ((user_flags & MDBX_CREATE) == 0) {
            rc = MDBX_NOTFOUND;
            goto gone;
          }
        } else if (txn->dbi_state[slot] != (DBI_OLDEN | DBI_LINDO) && txn->dbi_state[slot] != DBI_LINDO) {
          goto gone;
        }
        eASSERT0(env, !txn->cursors[slot]);
        /* биты «новой таблицы» семьи сохраняются: пересоздание в этой же
         * транзакции не должно терять сведения о созданной здесь таблице,
         * иначе её abort оставит слот незакрытым */
        txn->dbi_state[slot] = DBI_LINDO | (txn->dbi_state[slot] & (DBI_CREAT | DBI_FRESH | DBI_DIRTY));
        txn->dbi_seqs[slot] = 0;
        rc = dbi_import(txn, slot);
        if (unlikely(rc != MDBX_SUCCESS))
          /* Сброс выше и импорт стёрли метку drop'а на пути к связыванию:
           * форма drop'а (SLAIN + биты семьи, снятые до сброса) восстанавливается
           * единым образом на выходе gone ниже - как и для всех прочих отказов
           * этой ноги. dbi_bind_fail_slain() покрывает те же выходы для
           * вызывающих dbi_bind() без сброса ветки скана - там метка ещё
           * в состоянии и не требует восстановления. */
          goto gone;
      }

      rc = dbi_bind(txn, slot, user_flags, keycmp, datacmp);
      if (unlikely(rc != MDBX_SUCCESS))
        goto gone;

      if (unlikely((txn->dbi_state[slot] & DBI_STALE) == 0))
        goto done;

      if (fastpath_slot /* уже был выполнен поиск посредством tbl_fetch() */) {
        if (slot != fastpath_slot)
          txn->dbs[slot] = txn->dbs[fastpath_slot];
        if (user_flags & MDBX_CREATE) {
          /* значит таблица уже была открытой, но проверка её наличия в fastpath вернула MDBX_NOTFOUND */
          rc = MDBX_NOTFOUND;
        } else {
          /* значит в fastpath был найден пустой слот и проверка наличия таблицы завершилась успешно */
          ASSERT(rc == MDBX_SUCCESS);
        }
      } else {
        rc = dbi_open_locked_fetch_main(txn, maindb_cx, slot, &name, user_flags);
      }

      if (likely(rc == MDBX_SUCCESS)) {
        if (unlikely((user_flags & MDBX_DB_ACCEDE) != 0 &&
                     (txn->dbs[slot].flags & DB_PERSISTENT_FLAGS) != (env->dbs_flags[slot] & DB_PERSISTENT_FLAGS)))
          /* ACCEDE + запись снимка с иными флагами, чем в реестре: см. dbi_bind().
           * tbl_fetch() загрузил тело записи в кэш хэндла - помечаем хэндл
           * «погибшим» для этой транзакции, чтобы не оставлять кэш,
           * разошедшийся с реестром. */
          return dbi_gone(txn, slot, MDBX_INCOMPATIBLE);
        /* The fetch above has refreshed the handle's cache from this transaction's snapshot:
         * discharge the lazy import's stale mark, as the MDBX_ENABLE_DBI_LOCKFREE fastpath
         * of dbi_open() does on the same outcome - an option changes the cost, not the
         * semantics (a leftover DBI_STALE would send mdbx_dbi_flags_ex() of a just opened
         * handle to the snapshot lookup, which refuses a parked transaction). */
        txn->dbi_state[slot] -= DBI_STALE;
        goto done;
      }

      if (rc == MDBX_NOTFOUND && (user_flags & MDBX_CREATE)) {
        name = env->kvs[scan].name;
        goto create;
      }

    gone:
      /* Every arrival here is from the scan above, i.e. the slot was found by its name with the DB_VALID
       * registry state: a foreign, live slot that this call does not own. A failed open must leave the
       * environment's handle state untouched (the failed-open-keeps-env-handle-state lemma of
       * docs/engineering/libmdbx-invariants/verification-catalog.md): whatever this attempt wrote, it wrote to the
       * transaction's own copy only - dbi_import() and the scan-branch resets wrote txn->dbi_state/txn->dbi_seqs/
       * txn->dbs[slot].flags, tbl_fetch() wrote txn->dbs[slot] before its own validation - and
       * dbi_close_locked() rolls none of that back (it only clears the registry's slot). Closing the slot
       * here would break every other holder of the handle: their next touch answers MDBX_BAD_DBI, and the
       * slot is free for a re-allocation under the same number. This covers every failure code that
       * reaches this label with the registry state intact: the MDBX_INCOMPATIBLE/EINVAL answers of
       * dbi_bind() (other flags or comparators), the absent-table MDBX_NOTFOUND (the record is absent from
       * this transaction's snapshot, the codes of
       * https://github.com/Mithril-mine/libmdbx-devel/issues/630), the snapshot-refusal codes of
       * tbl_fetch(), the dangling-cursor and the slain-handle answers - the drop of THIS transaction
       * postpones the slot release to its commit (mdbx_drop()), so the slot is alive here regardless of
       * the DBI_SLAIN mark (the released-slot damage of
       * https://github.com/Mithril-mine/libmdbx-devel/issues/987). The same holds for the re-create leg of
       * dbi_bind() (a drop in the same transaction + an open with MDBX_CREATE and other flags, the defect of
       * https://github.com/Mithril-mine/libmdbx-devel/issues/1003): the honest re-creation writes the N_TREE
       * record (tbl_create/tbl_rebind) before any registry write, so its failures - the record-write refusals
       * and the out-of-memory of the rebind-undo node - arrive here with the registry state intact, and only
       * the successful re-creation switches the registry (dbi_rebind()). */
      if (slain_origin)
        /* The reset above and/or the lazy import stripped the drop's mark on the way to the bind
         * (the arrivals before the reset still carry it - the rewrite below is the same shape):
         * restore what mdbx_drop() left, so the commit closes the slot of the dropped table and
         * the abort closes the slot of a table created in this family. Only a family-local drop
         * can be the origin (a commit-time one closes the slot, the scan cannot match it), so the
         * guard-read shape above never re-marks a foreign live slot. This single point covers
         * every error exit of the leg after the reset - the import's refusal, dbi_bind()'s
         * comparator-tail MDBX_EINVAL and its re-create leg's refusals, and the fetch's
         * snapshot-refusal codes - dbi_bind_fail_slain() is the same restoration for the direct
         * dbi_bind() callers whose state still carries the mark. */
        txn->dbi_state[slot] = (txn->dbi_state[slot] & (DBI_LINDO | DBI_OLDEN)) | DBI_SLAIN | family_bits;
      return rc;
    }
  }

  /* Fail, if no free slot and max hit */
  if (unlikely(slot >= env->max_dbi))
    return MDBX_DBS_FULL;

  if (env->n_dbi == slot)
    eASSERT0(env, !env->dbs_flags[slot] && !env->kvs[slot].name.iov_len && !env->kvs[slot].name.iov_base);

  /* From here the slot is claimed by this call: the poison, the sequence bump, the name reset and the
   * possible n_dbi growth below are this call's own writes to the registry, which the bailout must roll
   * back. The scan-found slots above are foreign and live - their registry state belongs to their
   * holders and is never touched on a failure (see the gone label). */
  slot_claimed = true;
  env->dbs_flags[slot] = DB_POISON;
  atomic_store32(&env->dbi_seqs[slot], dbi_seq_next(env, slot), mo_AcquireRelease);
  memset(&env->kvs[slot], 0, sizeof(env->kvs[slot]));
  if (env->n_dbi == slot)
    env->n_dbi = (unsigned)slot + 1;
  eASSERT0(env, slot < env->n_dbi);

  rc = dbi_check(txn, slot);
  eASSERT0(env, rc == MDBX_BAD_DBI);
  if (unlikely(rc != MDBX_BAD_DBI)) {
    rc = MDBX_PROBLEM;
    goto bailout;
  }

  /* Find the DB info */
  rc = dbi_open_locked_fetch_main(txn, maindb_cx, slot, &name, user_flags);
  if (unlikely(rc != MDBX_SUCCESS)) {
    if (rc != MDBX_NOTFOUND || !(user_flags & MDBX_CREATE))
      goto bailout;
  }

  /* Done here so we cannot fail after creating a new DB */
  clone = osal_malloc(dbi_namelen(name));
  if (unlikely(!clone)) {
    rc = MDBX_ENOMEM;
    goto bailout;
  }
  name.iov_base = memcpy_checklen(clone, name.iov_base, name.iov_len);

create:
  tASSERT0(txn, rc == MDBX_SUCCESS || rc == MDBX_NOTFOUND);
  /* not "dbi_state": that name would shadow the dbi_state() accessor to the end of the function
   * and block the guard accesses below */
  uint8_t state_shape =
      clone ? DBI_LINDO | DBI_VALID | DBI_FRESH : /* re-opened after uncommitted close */ DBI_LINDO | DBI_VALID;
  if (unlikely(rc != MDBX_SUCCESS)) {
    rc = tbl_create(txn, &maindb_cx->outer, slot, &name, user_flags);
    if (unlikely(rc != MDBX_SUCCESS))
      goto bailout;
    state_shape |= clone ? DBI_CREAT | DBI_DIRTY : /* re-created after uncommitted removal */ DBI_DIRTY;
  }

  /* Got info, register DBI in this txn */
  const uint32_t seq = dbi_seq_next(env, slot);
  if (clone)
    eASSERT0(env, env->dbs_flags[slot] == DB_POISON && (txn->dbi_state[slot] & (DBI_LINDO | DBI_VALID)) == DBI_LINDO);
  else
    eASSERT0(env, env->dbs_flags[slot] == (DB_VALID | (user_flags & DB_PERSISTENT_FLAGS)) &&
                      env->dbs_flags[slot] == (DB_VALID | txn->dbs[slot].flags) &&
                      (txn->dbi_state[slot] & ~(DBI_CREAT | DBI_FRESH | DBI_DIRTY)) ==
                          (uint8_t)(DBI_LINDO | DBI_VALID | DBI_STALE));
  eASSERT0(env, !txn->cursors[slot]);
  /* для клонов слот заявлен этим вызовом и битов «новой таблицы» семьи не
   * несёт; для повторного создания на слоте из ветки скана сохраняем их */
  txn->dbi_state[slot] = state_shape | (clone ? 0 : (txn->dbi_state[slot] & (DBI_CREAT | DBI_FRESH | DBI_DIRTY)));
  if (clone) {
    env->dbs_flags[slot] = (uint8_t)txn->dbs[slot].flags;
    rc = dbi_bind(txn, slot, user_flags, keycmp, datacmp);
    if (unlikely(rc != MDBX_SUCCESS))
      goto bailout;
    env->kvs[slot].name = name;
  } else {
    /* Только в случае повторного создания таблицы после её удаления в рамках одной транзакции.
Поэтому в env состояние хэндла обновлять не нужно, а в txn необходимое уже сделано выше, в том числе был вызван
dbi_bind(). */
  }
  if (env->dbs_flags[slot] != (txn->dbs[slot].flags | DB_VALID)) {
    /* the publication order is symmetric with dbi_rebind() (flags first, the
     * seq's release-store last): a reader seeing the new seq sees the valid
     * flags - the window of the {new seq, stale flags} pair is zero-width
     * (the external audit's point,
     * https://github.com/Mithril-mine/libmdbx-devel/issues/1129) */
    env->dbs_flags[slot] = (uint8_t)txn->dbs[slot].flags | DB_VALID;
    txn->dbi_seqs[slot] = atomic_store32(&env->dbi_seqs[slot], seq, mo_AcquireRelease);
  }

done:
  *(MDBX_dbi *)maindb_cx->userctx = (MDBX_dbi)slot;
  tASSERT0(txn, slot < txn->n_dbi && (env->dbs_flags[slot] & DB_VALID) != 0);
  eASSERT0(env, dbi_check(txn, slot) == MDBX_SUCCESS);
  return MDBX_SUCCESS;

bailout:
  /* The txn-side marks of the failed attempt: a slot this call claimed (a fresh or a released one) is
   * reset to its pre-open shape; a slot this call did not claim - the re-create via the scan's
   * SLAIN+CREATE leg - keeps the DBI_SLAIN mark plus the family bits saved before the reset: the
   * scan-branch reset and dbi_import() overwrite the state on the way to tbl_create(), so the bailout
   * sets them back, and the next mdbx_dbi_open() by the same name in this transaction answers the
   * slain-handle codes (MDBX_NOTFOUND without MDBX_CREATE, a fresh re-create attempt with it), while
   * the abort still closes the slot of a table created in this family (DBI_CREAT). */
  txn->dbi_state[slot] =
      (txn->dbi_state[slot] & (DBI_LINDO | DBI_OLDEN)) | (slot_claimed ? 0 : DBI_SLAIN) | family_bits;
  if (slot_claimed) {
    /* The claimed (fresh/free) slot: roll this call's own registry writes back - the poison is cleared
     * and the name is restored for dbi_close_locked() to release the slot via the defer chain. With
     * clone == nullptr the name was never stored (it is assigned only under the clone), so
     * dbi_close_locked() finds no name and does nothing: the sequence bump and the possible n_dbi growth
     * remain - harmless for an unnamed free slot. A foreign slot found by the name scan keeps its
     * registry state: its holders must keep the handle (see the gone label). */
    env->dbs_flags[slot] = 0;
    if (clone) {
      eASSERT0(env, !txn->cursors[slot] && !env->kvs[slot].name.iov_len && !env->kvs[slot].name.iov_base);
      env->kvs[slot].name = name;
    }
    *defer_chain = dbi_close_locked(env, (MDBX_dbi)slot);
  }
  return rc;
}

int dbi_open(MDBX_txn *txn, const MDBX_val *const name, unsigned user_flags, MDBX_dbi *dbi, MDBX_cmp_func keycmp,
             MDBX_cmp_func datacmp) {
  if (unlikely(!dbi))
    return MDBX_EINVAL;
  *dbi = 0;

  if (user_flags != MDBX_ACCEDE && unlikely(!check_table_flags(user_flags & ~MDBX_CREATE)))
    return MDBX_EINVAL;

  int rc = check_txn(txn, MDBX_TXN_BLOCKED);
  if (unlikely(rc != MDBX_SUCCESS))
    return rc;

  if ((user_flags & MDBX_CREATE) && unlikely(txn->flags & txn_ro_both))
    return MDBX_EACCESS;

  /* main table? A pseudo-name is passed either as the pointer itself (by
   * mdbx_dbi_open()) or as iov_base, so compare the pointer without ever
   * dereferencing a pseudo-name whose iov_base would be a bogus address. */
  const void *const pseudo =
      (name == MDBX_CHK_MAIN || name == MDBX_CHK_GC || name == MDBX_CHK_META) ? (const void *)name : name->iov_base;
  if (unlikely(pseudo == MDBX_CHK_MAIN)) {
    rc = dbi_bind(txn, MAIN_DBI, user_flags, keycmp, datacmp);
    if (likely(rc == MDBX_SUCCESS))
      *dbi = MAIN_DBI;
    return rc;
  }
  if (unlikely(pseudo == MDBX_CHK_GC)) {
    if (user_flags & MDBX_CREATE)
      return MDBX_EACCESS /* the GC table must never be re-created */;
    rc = dbi_bind(txn, FREE_DBI, user_flags, keycmp, datacmp);
    if (likely(rc == MDBX_SUCCESS))
      *dbi = FREE_DBI;
    return rc;
  }
  if (unlikely(pseudo == MDBX_CHK_META))
    return MDBX_EINVAL;
  /* Гейт размера имени — тот же предел, что проверяет mdbx_dbi_rename2():
   * helper env_namesize_max(), `@anchor:dbi-name-size-bound` из src/cogs.h. */
  if (unlikely(name->iov_len > env_namesize_max(txn->env)))
    return MDBX_EINVAL;

  cursor_couple_t cx;
  size_t fastpath_slot = 0;
#if MDBX_ENABLE_DBI_LOCKFREE
  /* Is the DB already open? */
  const MDBX_env *const env = txn->env;
  size_t first_free_slot = env->n_dbi;
  for (size_t slot = CORE_DBS; slot < env->n_dbi; ++slot) {
    if ((env->dbs_flags[slot] & DB_VALID) == 0) {
      first_free_slot = (first_free_slot < slot) ? first_free_slot : slot;
      continue;
    }

    struct dbi_snap_result snap = dbi_snap(env, slot);
    const MDBX_val snap_name = env->kvs[slot].name;
    const uint32_t main_seq = atomic_load32(&env->dbi_seqs[MAIN_DBI], mo_AcquireRelease);
    /* A custom comparator reaches MAIN_DBI only through the pseudo-name leg
     * of dbi_open() above (nullptr == MDBX_CHK_MAIN): via dbi_bind(MAIN_DBI)
     * and its recreate leg dbi_bind_recreate() -> dbi_rebind(), which
     * switches the registry while MAIN_DBI is empty. From then on this
     * lockfree scan invokes it here on every named-table open, without
     * dbi_lock and concurrently with other threads - see the purity
     * contract of MDBX_cmp_func in mdbx.h. */
    const MDBX_cmp_func snap_cmp = env->kvs[MAIN_DBI].clc.k.cmp;
    if (unlikely(!(snap.flags & DB_VALID) || !snap_name.iov_base || !snap_name.iov_len || !snap_cmp))
      /* похоже на столкновение с параллельно работающим обновлением */
      goto slowpath_locking;

    const bool name_match = snap_cmp(&snap_name, name) == 0;
    if (unlikely(snap.sequence != atomic_load32(&env->dbi_seqs[slot], mo_AcquireRelease) ||
                 main_seq != atomic_load32(&env->dbi_seqs[MAIN_DBI], mo_AcquireRelease) ||
                 snap.flags != env->dbs_flags[slot] || snap_name.iov_base != env->kvs[slot].name.iov_base ||
                 snap_name.iov_len != env->kvs[slot].name.iov_len))
      /* похоже на столкновение с параллельно работающим обновлением */
      goto slowpath_locking;

    if (!name_match)
      continue;

    /* Re-validate the slot against a possibly stale writeback. The consumer
     * fence anchors the consequential validation reads below to the
     * snap_cmp() call: the user comparator is an opaque code that may store
     * and even re-enter the API mutating the registry (under dbi_lock), so
     * these reads must not be performed before the call has completed.
     * Neither of the weaker anchors carries this edge: the acquire loads of
     * the sequences order the validation reads only against the
     * release-stores publishing the sequences themselves, not against the
     * comparator's completion - its stores are plain user code without a
     * release counterpart to synchronize with; the indirect-call boundary
     * binds the compiler but is not a memory barrier, so on weakly-ordered
     * CPUs the validation loads may be satisfied from the pre-call registry
     * state, and a reentrant mutation performed by the comparator (under
     * dbi_lock) would become visible only after this validation has
     * accepted the slot - exactly the stale writeback the re-validation
     * exists to catch. The seq_cst strength is not required: the
     * comparator's own stores have no cross-thread counterpart, for no
     * observer makes a decision pairing them with this validation's reads -
     * the registry writers read only the registry under dbi_lock, so the
     * full fence would just drain the store buffer; see the lemma
     * `@anchor:explicit-fence-last-resort`
     * (docs/engineering/libmdbx-invariants/lemma-explicit-fence-last-resort.md). The cost advantage holds
     * only for the legs where osal_fence_consumer() resolves to an acquire
     * fence: on the generic fallback leg it calls osal_fence_full() and
     * costs a full barrier. The >= 1 second defer delay of
     * dbi_defer_release() bounds
     * the hazard of dereferencing snap_name, which the comparator
     * dereferences before this validation, but a time window is not a
     * happens-before: the delay stabilizes neither the content (linking
     * overwrites the buffer's first bytes with the defer-item header,
     * item->next/item->timestamp) nor the lifetime (the delayed osal_free()
     * reclaims the buffer) - a thread preempted longer than the delay
     * dereferences freed memory, the known misuse-API hazard class of a
     * concurrent mdbx_dbi_close(), cf. the hazard-loop note in
     * src/api-dbi.c. The dependency is recorded as the lemma
     * `@anchor:dbi-name-defer-release-hazard-window`
     * (docs/engineering/module-interfaces.md). */
    /* @anchor: dbi-open-fastpath-consumer-fence */
    osal_fence_consumer();
    if (user_flags != MDBX_ACCEDE &&
        (((user_flags ^ snap.flags) & DB_PERSISTENT_FLAGS) || (keycmp && keycmp != env->kvs[slot].clc.k.cmp) ||
         (datacmp && datacmp != env->kvs[slot].clc.v.cmp)))
      /* есть подозрение что пользователь открывает таблицу с другими флагами/атрибутами
       * или другими компараторами, поэтому уходим в безопасный режим */
      goto slowpath_locking;

    rc = dbi_check(txn, slot);
    if (unlikely(rc != MDBX_SUCCESS)) {
      if (rc != MDBX_BAD_DBI)
        return rc;
      /* The shape reads of this leg go through the guard: unlike the scan branch (under dbi_lock),
       * this lockfree leg allows the import's real early MDBX_BAD_DBI - a concurrent mdbx_dbi_close()
       * of the same slot between the fastpath validation and dbi_check() frees the slot, the lazy
       * import answers its early refusal without importing, and a direct read would hit the recycled
       * transaction's memory the setup declares by VALGRIND_MAKE_MEM_UNDEFINED(). The guard answers
       * the deterministic 0-shape for the unimported slot: neither DBI_SLAIN nor (DBI_OLDEN|DBI_LINDO)
       * nor DBI_LINDO, so this leg answers its MDBX_BAD_DBI regardless of MDBX_CREATE - the honest,
       * garbage-independent refusal for a slot concurrently closed under this open (a defined,
       * imported shape keeps the branches below as before). Routed to the locking slowpath instead,
       * the collision would silently re-open the table (possibly reusing the just-freed slot) - the
       * early refusal is the smaller surprise (the dbi-state-shape-of-unimported-slot lemma of
       * docs/engineering/libmdbx-invariants/verification-catalog.md). */
      if (dbi_state(txn, slot) & DBI_SLAIN) {
        /* таблица была удалена в этой или в зафиксированной дочерней транзакции,
         * метка может быть в композиции с битами «новой таблицы» семьи */
        if ((user_flags & MDBX_CREATE) == 0)
          return MDBX_NOTFOUND;
        goto slowpath_locking;
      }
      if (dbi_state(txn, slot) != (DBI_OLDEN | DBI_LINDO) && dbi_state(txn, slot) != DBI_LINDO)
        return rc;
      /* хендл использовался, стал невалидным, но теперь явно пере-открывается,
       * либо был инициализирован в дочерней транзакции, но она была прервана */
      goto slowpath_locking;
    }

    if (unlikely(snap.sequence != atomic_load32(&env->dbi_seqs[slot], mo_AcquireRelease) ||
                 main_seq != atomic_load32(&env->dbi_seqs[MAIN_DBI], mo_AcquireRelease) ||
                 snap.flags != env->dbs_flags[slot] || snap_name.iov_base != env->kvs[slot].name.iov_base ||
                 snap_name.iov_len != env->kvs[slot].name.iov_len))
      /* похоже на столкновение с параллельно работающим обновлением */
      goto slowpath_locking;

    rc = dbi_bind(txn, slot, user_flags, keycmp, datacmp);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;

    tASSERT0(txn, F_ISSET(txn->dbi_state[slot], DBI_LINDO | DBI_VALID));
    if (txn->dbi_state[slot] & DBI_STALE) {
      rc = tbl_fetch(txn, &cx.outer, slot, name, user_flags);
      if (unlikely(rc != MDBX_SUCCESS)) {
        /* таблица отсутствует, её нужно создавать (если запрос с MDBX_CREATE),
         * либо отвечать ошибкой, не освобождая слот; при этом fastpath_slot
         * остаётся сброшенным, чтобы медленный путь повторил поиск и вернул
         * реальную ошибку */
        if (rc == MDBX_NOTFOUND && (user_flags & MDBX_CREATE))
          fastpath_slot = slot;
        goto slowpath_locking;
      }
      if (unlikely((user_flags & MDBX_DB_ACCEDE) != 0 &&
                   ((txn->dbs[slot].flags ^ snap.flags) & DB_PERSISTENT_FLAGS) != 0))
        /* ACCEDE + запись снимка с иными флагами, чем в реестре: см. dbi_bind().
         * tbl_fetch() загрузил тело записи в кэш хэндла - помечаем хэндл
         * «погибшим» для этой транзакции (конвенция отсутствующей в снимке
         * таблицы), чтобы не оставлять кэш, разошедшийся с реестром. */
        return dbi_gone(txn, slot, MDBX_INCOMPATIBLE);
      txn->dbi_state[slot] -= DBI_STALE;
    }
    *dbi = (MDBX_dbi)slot;
    return MDBX_SUCCESS;
  }

  /* Fail, if no free slot and max hit */
  if (unlikely(first_free_slot >= env->max_dbi))
    return MDBX_DBS_FULL;

  if (!(user_flags & MDBX_CREATE)) {
    rc = tbl_fetch(txn, &cx.outer, fastpath_slot = first_free_slot, name, user_flags);
    if (unlikely(rc != MDBX_SUCCESS))
      return rc;
  }

slowpath_locking:
#endif /* MDBX_ENABLE_DBI_LOCKFREE */

  cx.userctx = dbi;
  rc = osal_fastmutex_acquire(&txn->env->dbi_lock);
  if (likely(rc == MDBX_SUCCESS)) {
    defer_free_item_t *defer_chain = nullptr;
    rc = dbi_open_locked(txn, &cx, user_flags, keycmp, datacmp, *name, fastpath_slot, &defer_chain);
    dbi_defer_release(txn->env, defer_chain);
  }
  return rc;
}

__cold static struct dbi_rename_result dbi_rename_locked(MDBX_txn *txn, MDBX_dbi dbi, MDBX_val new_name) {
  struct dbi_rename_result pair;
  pair.defer = nullptr;
  pair.old_len = 0;
  pair.err = dbi_check(txn, dbi);
  if (unlikely(pair.err != MDBX_SUCCESS))
    return pair;

  MDBX_env *const env = txn->env;
  MDBX_val old_name = env->kvs[dbi].name;
  if (env->kvs[MAIN_DBI].clc.k.cmp(&new_name, &old_name) == 0)
    return pair;

  cursor_couple_t cx;
  pair.err = cursor_init(&cx.outer, txn, MAIN_DBI);
  if (unlikely(pair.err != MDBX_SUCCESS))
    return pair;
  pair.err = cursor_seek(&cx.outer, &new_name, nullptr, MDBX_SET).err;
  if (unlikely(pair.err != MDBX_NOTFOUND)) {
    pair.err = (pair.err == MDBX_SUCCESS) ? MDBX_KEYEXIST : pair.err;
    return pair;
  }

  pair.defer = osal_malloc(dbi_namelen(new_name));
  if (unlikely(!pair.defer)) {
    pair.err = MDBX_ENOMEM;
    return pair;
  }
  new_name.iov_base = memcpy_checklen(pair.defer, new_name.iov_base, new_name.iov_len);

  cx.outer.next = txn->cursors[MAIN_DBI];
  txn->cursors[MAIN_DBI] = &cx.outer;

  MDBX_val data = {&txn->dbs[dbi], sizeof(tree_t)};
  pair.err = cursor_put_checklen(&cx.outer, &new_name, &data, N_TREE | MDBX_NOOVERWRITE);
  if (likely(pair.err == MDBX_SUCCESS)) {
    pair.err = cursor_seek(&cx.outer, &old_name, nullptr, MDBX_SET).err;
    if (likely(pair.err == MDBX_SUCCESS))
      pair.err = cursor_del(&cx.outer, N_TREE);
    if (likely(pair.err == MDBX_SUCCESS)) {
      /* старое имя отдаётся вызывающему для отката при abort транзакции
       *, новое публикуется сразу */
      pair.defer = env->kvs[dbi].name.iov_base;
      pair.old_len = old_name.iov_len;
      env->kvs[dbi].name = new_name;
    } else
      txn->flags |= MDBX_TXN_ERROR;
  }

  txn->cursors[MAIN_DBI] = cx.outer.next;
  return pair;
}

__cold int dbi_rename_locked_and_release(MDBX_txn *txn, MDBX_dbi dbi, MDBX_val new_name) {
  struct dbi_rename_result pair = dbi_rename_locked(txn, dbi, new_name);
  if (pair.defer) {
    /* старое имя остаётся живым и восстанавливается при abort транзакции
     *: прикрепляем undo вместо освобождения буфера */
    if (likely(pair.err == MDBX_SUCCESS))
      pair.defer = dbi_rename_undo_attach(txn, dbi, pair.defer, pair.old_len);
    if (pair.defer) {
      /* undo не создан (out-of-memory): имя будет потеряно на abort, как
       * и прежде, но буфер освободим корректно. dbi_defer_release()
       * освобождает dbi_lock — больше unlocking не требуется. */
      pair.defer->next = nullptr;
      dbi_defer_release(txn->env, pair.defer);
      return pair.err;
    }
    /* буфер старого имени переехал в undo — освобождать нечего */
  }
  /* dbi_defer_release() здесь не вызывался: отпираем dbi_lock явно
   * (для no-op переименования «в то же имя» pair.defer == nullptr) */
  ENSURE_OBJ(txn->env, osal_fastmutex_release(&txn->env->dbi_lock) == MDBX_SUCCESS);
  return pair.err;
}

static defer_free_item_t *dbi_close_locked(MDBX_env *env, size_t dbi) {
  eASSERT0(env, dbi >= CORE_DBS);
  if (unlikely(dbi >= env->n_dbi))
    return nullptr;

  const uint32_t seq = dbi_seq_next(env, dbi);
  defer_free_item_t *defer_item = env->kvs[dbi].name.iov_base;
  if (likely(defer_item)) {
    env->dbs_flags[dbi] = 0;
    env->kvs[dbi].name.iov_len = 0;
    env->kvs[dbi].name.iov_base = nullptr;
    /* the publication of the slot close (all the plain stores above) is
     * carried by the release-store of the sequence itself; the buffer is
     * unreachable as a chain node (next/timestamp) until it is linked into
     * the defer list, which is read only under dbi_lock. Once linked, its
     * first bytes are overwritten by the defer-item header (next/timestamp),
     * and the >= 1 second delay of dbi_defer_release() merely bounds the
     * hazard window of a dereference through a stale fastpath snapshot: a
     * time window is not a happens-before, the delay guarantees neither the
     * content nor the lifetime, and a thread preempted longer than it
     * dereferences freed memory - the known misuse-API hazard class, cf. the
     * hazard-loop note in mdbx_dbi_close() (src/api-dbi.c). The canonical
     * statement of this dependency is the lemma
     * `@anchor:dbi-name-defer-release-hazard-window`
     * (docs/engineering/module-interfaces.md) */
    atomic_store32(&env->dbi_seqs[dbi], seq, mo_AcquireRelease);
    defer_item->next = nullptr;

    if (env->n_dbi == dbi + 1) {
      size_t i = env->n_dbi;
      do {
        --i;
        eASSERT0(env, i >= CORE_DBS);
        eASSERT0(env, !env->dbs_flags[i] && !env->kvs[i].name.iov_len && !env->kvs[i].name.iov_base);
      } while (i > CORE_DBS && !env->kvs[i - 1].name.iov_base);
      env->n_dbi = (unsigned)i;
    }
  }

  return defer_item;
}

__cold const tree_t *dbi_dig(const MDBX_txn *txn, const size_t dbi, tree_t *fallback) {
  const MDBX_txn *dig = txn;
  do {
    tASSERT0(txn, txn->n_dbi == dig->n_dbi);
    const uint8_t state = dbi_state(dig, dbi);
    if (state & DBI_LINDO)
      switch (state & (DBI_VALID | DBI_STALE | DBI_OLDEN | DBI_SLAIN)) {
      case DBI_VALID:
      case DBI_OLDEN:
      case DBI_SLAIN:
        return dig->dbs + dbi;
      case 0:
        return fallback;
      case DBI_VALID | DBI_STALE:
      case DBI_OLDEN | DBI_STALE:
        break;
      default:
        tASSERT0(txn, !!"unexpected dig->dbi_state[dbi]");
      }
    dig = dig->parent;
  } while (dig);
  return fallback;
}

int dbi_close_release(MDBX_env *env, MDBX_dbi dbi) { return dbi_defer_release(env, dbi_close_locked(env, dbi)); }
