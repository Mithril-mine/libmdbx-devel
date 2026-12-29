/// \copyright SPDX-License-Identifier: Apache-2.0
/// \note Please refer to the COPYRIGHT file for explanation of license change, credits and acknowledgments.
/// \author Леонид Юрьев aka Leonid Yuriev <leo@yuriev.ru> \date 2015-2026

#pragma once

/*----------------------------------------------------------------------------*/

#include "essentials.h"

#if IS_WINDOWS
/* The POSIX errno/E*-macros poison (the dev-tree tripwire against using
 * POSIX codes outside OSAL) is pushed HERE, in the library-internal entry
 * header, and NOT in essentials.h: essentials is also included by the
 * library's consumers (tests, tools, examples) together with the STL and
 * other non-library headers, which the poison would break. Everything
 * that includes internals.h is library code, for which the poison is
 * intended; a consumer-side unit (e.g. the C++ API in mdbx.c++ or a
 * white-box test) pops the macros right before its non-library headers.
 * The amalgamated (dist) sources carry no poison at all: the dist rules
 * strip the push/pop include lines. */
#include "osal/windows/push-posix-macros.h"
#endif /* Windows */

#ifdef _MSC_VER
#pragma warning(push, 1)
#if _MSC_VER > 1913
#pragma warning(disable : 5054) /* deprecated between enumerations of different types */
#endif
#endif /* MSVC */

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
#define MDBX_SYSVFTOK_SIGN_CHUNKS 6 /* ftok extended signature */
typedef struct mdbx_ftok {
  key_t key;
  /* Extra semaphores whose semval holds the database signature, so a key
   * collision with another database's live set can be detected. */
  unsigned short signature[MDBX_SYSVFTOK_SIGN_CHUNKS];
} mdbx_ftok_t;
#endif /* MDBX_LOCKING_SYSV */

typedef struct dp dp_t;
typedef struct dpl dpl_t;
typedef struct kvx kvx_t;
typedef struct meta_ptr meta_ptr_t;
typedef struct inner_cursor subcur_t;
typedef struct cursor_couple cursor_couple_t;
typedef struct defer_free_item defer_free_item_t;

typedef struct troika {
  uint8_t fsm, recent, prefer_steady, tail_and_flags;
#if MDBX_WORDBITS > 32 /* Workaround for false-positives from Valgrind */
  uint32_t unused_pad;
#endif
#define TROIKA_HAVE_STEADY(troika) ((troika)->fsm & 7u)
#define TROIKA_STRICT_VALID(troika) ((troika)->tail_and_flags & 64u)
#define TROIKA_VALID(troika) ((troika)->tail_and_flags & 128u)
#define TROIKA_TAIL(troika) ((troika)->tail_and_flags & 3u)
  txnid_t txnid[NUM_METAS];
} troika_t;

typedef struct page_get_result {
  page_t *page;
  int err;
} pgr_t;

typedef struct bind_reader_slot_result {
  int err;
  reader_slot_t *slot;
} bsr_t;

#include "atomics-ops.h"
#include "rkl.h"
#include "txl.h"
#include "unaligned.h"

enum signatures {
  env_signature = INT32_C(0x1A899641),
  txn_signature = INT32_C(0x13D53A31),
  cur_signature_live = INT32_C(0x7E05D5B1),
  cur_signature_ready4dispose = INT32_C(0x2817A047),
  cur_signature_wait4eot = INT32_C(0x10E297A7)
};

/*----------------------------------------------------------------------------*/

/* An dirty-page list item is an pgno/pointer pair. */
struct dp {
  page_t *ptr;
  pgno_t pgno;
#if MDBX_DPL_CACHE_NPAGES
  pgno_t npages;
#endif /* MDBX_DPL_CACHE_NPAGES */
};

enum dpl_rules {
  dpl_gap_edging = 2,
  dpl_gap_mergesort = 16,
  dpl_reserve_gap = dpl_gap_mergesort + dpl_gap_edging,
  dpl_insertion_threshold = 42
};

/* An DPL (dirty-page list) is a lazy-sorted array of MDBX_DPs. */
struct dpl {
  size_t sorted;
  size_t length;
  /* number of pages, but not an entries. */
  size_t pages_including_loose;
  /* allocated size excluding the dpl_reserve_gap */
  size_t detent;
  /* dynamic size with holes at zero and after the last */
  dp_t items[dpl_reserve_gap];
};

/*----------------------------------------------------------------------------*/
/* Internal structures */

typedef struct search_foliage_result {
  node_t *node;
  bool exact;
} sfr_t;

typedef size_t (*MDBX_search_branch)(const MDBX_cursor *mc, const MDBX_val *key);
typedef sfr_t (*MDBX_search_foliage)(MDBX_cursor *mc, const MDBX_val *key);

/* Comparing/ordering and length constraints.
 *
 * The instances of the shared kvx-table (env->kvs[dbi].clc) are read by
 * arbitrary threads, while lmin/lmax and the search methods are narrowed
 * from the search hot path (tree_search_*_configure(), the page checks,
 * the cursor setup) by relaxed-atomic stores. Every narrowing is
 * idempotent within a configuration, and each store site is guarded by
 * the fallback checks (the key length within [lmin, lmax], the
 * ordinal == lmin == lmax equality, the dupfix_size against the current
 * bounds). So an observer facing a torn or stale pair either fails the
 * guard - which only re-triggers the lazy re-specialization - or passes
 * benignly: the search itself re-verifies the page content, a false pass
 * is an empty search. The specialized dispatch is granted only under the
 * observer's own page width (the ordinal taken from the page the
 * observer reads), which a torn pair does not forge into an invalid
 * comparator. The relaxed order suffices: no other data depends on the
 * stores' visibility order. */
typedef struct clc {
  MDBX_cmp_func cmp;             /* comparator */
  mdbx_atomic_size_t lmin, lmax; /* min/max length constraints */
  mdbx_atomic_uintptr_t search_branch;
  mdbx_atomic_uintptr_t search_foliage;
  void *reserve_node_add;
  void *reserve_node_del;
} clc_t;

/* Вспомогательная информация о table.
 *
 * Совокупность потребностей:
 * 1. Для транзакций и основного курсора нужны все поля.
 * 2. Для вложенного dupsort-курсора нужен компаратор значений, который изнутри
 *    курсора будет выглядеть как компаратор ключей. Плюс заглушка компаратора
 *    значений, которая не должна использоваться в штатных ситуациях, но
 *    требуется хотя-бы для отслеживания таких обращений.
 * 3. Использование компараторов для курсора и вложенного dupsort-курсора
 *    должно выглядеть одинаково.
 * 4. Желательно минимизировать объём данных размещаемых внутри вложенного
 *    dupsort-курсора.
 * 5. Желательно чтобы объем всей структуры был степенью двойки.
 *
 * Решение:
 *  - не храним в dupsort-курсоре ничего лишнего, а только tree;
 *  - в курсоры помещаем только указатель на clc_t, который будет указывать
 *    на соответствующее clc-поле в общей kvx-таблице привязанной к env;
 *  - компаратор размещаем в начале clc_t, в kvx_t сначала размещаем clc
 *    для ключей, потом для значений, а имя БД в конце kvx_t.
 *  - тогда в курсоре clc[0] будет содержать информацию для ключей,
 *    а clc[1] для значений, причем компаратор значений для dupsort-курсора
 *    будет попадать на MDBX_val с именем, что приведет к SIGSEGV при попытке
 *    использования такого компаратора.
 *  - размер kvx_t становится равным 8 словам (16 словам после добавление функций поиска и т.п).
 *
 * Трюки и прочая экономия на спичках:
 *  - не храним dbi внутри курсора, вместо этого вычисляем его как разницу между
 *    dbi_state курсора и началом таблицы dbi_state в транзакции. Смысл тут в
 *    экономии кол-ва полей при инициализации курсора. Затрат это не создает,
 *    так как dbi требуется для последующего доступа к массивам в транзакции,
 *    т.е. при вычислении dbi разыменовывается тот-же указатель на txn
 *    и читается та же кэш-линия с указателями. */
typedef struct clc_couple {
  clc_t k; /* для ключей */
  clc_t v; /* для значений */
} clc_couple_t;

struct kvx {
  clc_couple_t clc;
  MDBX_val name; /* имя table */
};

/* Non-shared DBI state flags inside transaction */
enum dbi_state {
  DBI_DIRTY = 0x01 /* table was written in this txn */,
  DBI_STALE = 0x02 /* cached table record is outdated and should be reloaded/refreshed */,
  DBI_FRESH = 0x04 /* table handle opened in this txn */,
  DBI_CREAT = 0x08 /* table handle created in this txn */,
  DBI_VALID = 0x10 /* Handle is valid, see also DB_VALID */,
  DBI_SLAIN = 0x20 /* Handle and corresponding table are dropped but not committed yet */,
  DBI_OLDEN = 0x40 /* Handle was closed/reopened outside txn */,
  DBI_LINDO = 0x80 /* Lazy initialization done for DBI-slot */,
};

enum txn_flags {
  txn_ro_flat = MDBX_TXN_RDONLY,
  txn_parked = MDBX_TXN_PARKED,
  txn_shrink_allowed = UINT32_C(0x200),
  txn_unmap_allowed = UINT32_C(0x400),
  txn_mapmove_allowed = UINT32_C(0x800),
  /* The transaction may unmap/remap the database mapping (possibly with an
   * address change) for resize; see dxb_resize()/osal_mresize(). */
  txn_unmap_or_move_allowed = txn_unmap_allowed | txn_mapmove_allowed,
  txn_ro_nested = UINT32_C(0x1000),
  txn_ro_both = txn_ro_flat | txn_ro_nested,
  txn_gc_drained = UINT32_C(0x02000000) /* GC was depleted up to oldest reader */,
  txn_nipped = UINT32_C(0x04000000),
  txn_may_have_cursors = UINT32_C(0x08000000),
  txn_remap_locked = UINT32_C(0x20000000),
  txn_ro_begin_flags = MDBX_TXN_RDONLY | MDBX_TXN_RDONLY_PREPARE,
  txn_rw_begin_flags = MDBX_TXN_NOMETASYNC | MDBX_TXN_NOSYNC | MDBX_TXN_TRY,
  txn_rw_already_locked = MDBX_TXN_RDONLY_PREPARE & ~MDBX_TXN_RDONLY,
  txn_mresize_flags = txn_shrink_allowed | txn_unmap_allowed | txn_mapmove_allowed | txn_remap_locked,
  txn_state_flags = MDBX_TXN_FINISHED | MDBX_TXN_ERROR | MDBX_TXN_DIRTY | MDBX_TXN_SPILLS | MDBX_TXN_HAS_CHILD |
                    MDBX_TXN_INVALID | txn_gc_drained
};

struct dbi_rename_undo;
struct dbi_rebind_tracking;

/* A database transaction.
 * Every operation requires a transaction handle. */
struct MDBX_txn {
  int32_t signature;
  uint32_t flags; /* Transaction Flags */
  size_t n_dbi;
  uintptr_t owner; /* thread ID that owns this transaction */

  MDBX_txn *parent; /* parent of a nested txn */
  MDBX_txn *nested; /* nested txn under this txn,
                       set together with MDBX_TXN_HAS_CHILD */
  geo_t geo;

  /* The ID of this transaction. IDs are integers incrementing from
   * INITIAL_TXNID. Only committed write transactions increment the ID. If a
   * transaction aborts, the ID may be re-used by the next writer. */
  txnid_t txnid, front_txnid;

  MDBX_env *env; /* the DB environment */
  tree_t *dbs;   /* Array of tree_t records for each known DB */

#if MDBX_ENABLE_DBI_SPARSE
  unsigned *__restrict dbi_sparse;
#endif /* MDBX_ENABLE_DBI_SPARSE */

  /* Array of non-shared txn's flags of DBI.
   * Модификатор __restrict тут полезен и безопасен в текущем понимании,
   * так как пересечение возможно только с dbi_state курсоров,
   * и происходит по-чтению до последующего изменения/записи. */
  uint8_t *__restrict dbi_state;

  /* Array of sequence numbers for each DB handle. */
  uint32_t *__restrict dbi_seqs;

  /* Массив с головами односвязных списков отслеживания курсоров. */
  MDBX_cursor **cursors;

  /* Отложенный undo переименований таблиц, выполненных в этой транзакции
     (см. dbi_rename_undo_t в dbi.c). */
  struct dbi_rename_undo *dbi_rename_undo;

  /* Отложенный undo переключения реестра окружения при пересоздании таблицы
     в этой транзакции (см. dbi_rebind_tracking_t в dbi.c), при commit вложенной
     обязательство переходит к родителю. */
  struct dbi_rebind_tracking *dbi_rebind_tracking;

  /* "Канареечные" маркеры/счетчики */
  MDBX_canary canary;

  /* User-settable context */
  void *userctx;

#if MDBX_ENABLE_PGET_STAT
  /* Counter of page get operations */
  uint64_t ops_pget;
#endif /* MDBX_ENABLE_PGET_STAT */

  union {
    struct {
      /* For read txns: This thread/txn's slot table slot, or nullptr. */
      reader_slot_t *slot;
      /* The mapped database body base as seen by this transaction: saved at
       * start, checked at unpark to detect a mapping move while parked, when
       * the held pointers become stale. The per-transaction
       * base for forming page addresses is the subject of the refactoring
       *. */
      void *base;
    } ro;
    struct {
      troika_t troika;
      pnl_t __restrict repnl; /* Reclaimed GC pages */
      struct {
        rkl_t reclaimed;   /* The list of reclaimed txn-ids from GC, but not cleared/deleted */
        rkl_t ready4reuse; /* The list of reclaimed txn-ids from GC, and cleared/deleted */
        uint64_t spent;    /* Time spent reading and searching GC */
        rkl_t comeback;    /* The list of ids of records returned into GC during commit, etc */
      } gc;
      bool prefault_write_activated;
      /* Loose-refund waterline: the topmost extent of the loose pages list
       * (max loose pgno + 2) since the last refund. A waterline above
       * the first_unallocated edge means there are loose pages at/near
       * the edge which refund_loose() may return to shrink the geometry.
       * Consulted by txn_refund() and gc_alloc_single(). */
      pgno_t loose_refund_wl;
      /* a sequence to spilling dirty page with LRU policy */
      unsigned dirtylru;
      /* dirtylist room: Dirty array size - dirty pages visible to this txn.
       * Includes ancestor txns' dirty pages not hidden by other txns'
       * dirty/spilled pages. Thus commit(nested txn) has room to merge
       * dirtylist into parent after freeing hidden parent pages. */
      size_t dirtyroom;
      /* For write txns: Modified pages. Sorted when not MDBX_WRITEMAP. */
      dpl_t *__restrict dirtylist;
      /* The list of pages that became unused during this transaction. */
      pnl_t __restrict retired_pages;
      /* The list of loose pages that became unused and may be reused
       * in this transaction, linked through `page_next()`. */
      page_t *__restrict loose_pages;
      /* Number of loose pages (wr.loose_pages) */
      size_t loose_count;
      union {
        struct {
          size_t least_removed;
          /* The sorted list of dirty pages we temporarily wrote to disk
           * because the dirty list was full. page numbers in here are
           * shifted left by 1, deleted slots have the LSB set. */
          pnl_t __restrict list;
        } spilled;
      };
      /* WRITEMAP mode keeps two counters instead of the spilled dirty list above */
      struct {
        size_t dirty_npages;
        size_t spilled_npages;
      } writemap;
      void *preserve_parent_userctx;
      /* In write txns, next is located the array of cursors for each DB */
    } wr;
  };
};

#define CURSOR_STACK_SIZE (16 + MDBX_WORDBITS / 4)

struct MDBX_cursor {
  int32_t signature;
  union {
    /* Некоторые трюки для того, чтобы в большинстве сценариев
     * проверять и обновлять состояние курсора одной операцией сравнения или записи:
     *  - поля flags, top и stash сделаны знаковыми, а их отрицательные значения
     *    используются для обозначения не-установленного состояния курсора;
     *  - для сброса курсора достаточно записать ОДНО отрицательное
     *    значение в объединённое поле combo_state;
     *  - почти все проверки состояния сводятся к сравнению ОДНОГО из полей
     *    flags/top/stash/combo_state.
     *  - при заполнении стека достаточно выполнять запись в поле top_and_stash, что обнуляет stash,
     *    а отдельное чтение stash требуется только в трёх случаях:
     *     1. обновлении страниц на стеках в page_touch_unmodifiable();
     *     2. пометки используемых страниц в spill_cursor_keep();
     *     3. в отладочных проверках, в том числе в txn_probe_dbi_cursors_stacks() при поиске висячих страниц.
     */
    __anonymous_struct_extension__ struct {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
      int16_t flags;
      union {
        __anonymous_struct_extension__ struct {
          /* Позиция вершины стека, меньше нуля для пустого курсора.
           * Может быть меньше общего количество страниц в стеке курсора при перемещении к корню дерева в ходе изменения
           * его структуры. */
          int8_t top;
          /* Количество страниц после текущей позиции вершины стека.
           * Требуется для отслеживания всех используемых в курсорах страниц в том числе при уменьшении top в ходе
           * модификации дерева. */
          int8_t stash;
        };
        int16_t top_and_stash;
      };
#else
      union {
        __anonymous_struct_extension__ struct {
          int8_t stash;
          int8_t top;
        };
        int16_t top_and_stash;
      };
      int16_t flags;
#endif
    };
    int32_t combo_state;
  };

  /* Указывает на txn->dbi_state[] для DBI этого курсора.
   * Модификатор __restrict тут полезен и безопасен в текущем понимании,
   * так как пересечение возможно только с dbi_state транзакции,
   * и происходит по-чтению до последующего изменения/записи. */
  uint8_t *__restrict dbi_state;
  /* Связь списка отслеживания курсоров в транзакции. */
  MDBX_txn *txn;
  /* Указывает на tree->dbs[] для DBI этого курсора. */
  tree_t *tree;
  /* Указывает на env->kvs[] для DBI этого курсора. */
  clc_couple_t *clc;
  subcur_t *__restrict subcur;
  page_t *pg[CURSOR_STACK_SIZE]; /* stack of pushed pages */
  indx_t ki[CURSOR_STACK_SIZE];  /* stack of page indices */
  MDBX_cursor *next;
  /* Состояние на момент старта вложенной транзакции */
  MDBX_cursor *backup;

  /* флаги проверки, в том числе биты для проверки типа листовых страниц. */
  uint8_t checking;

#if MDBX_DEBUG_SPILLING > 0
  uint8_t tmp_split_top;
  page_t *tmp_split[CURSOR_STACK_SIZE];
#define CURSOR_TRACING_TMPPAGE_PUSH(mc, mp)                                                                            \
  do {                                                                                                                 \
    MDBX_cursor *_mc = (mc);                                                                                           \
    cASSERT0(_mc, _mc->tmp_split_top < CURSOR_STACK_SIZE - 1);                                                         \
    _mc->tmp_split[_mc->tmp_split_top++] = (mp);                                                                       \
  } while (0)
#define CURSOR_TRACING_TMPPAGE_POP(mc, mp)                                                                             \
  do {                                                                                                                 \
    MDBX_cursor *_mc = (mc);                                                                                           \
    cASSERT0(_mc, _mc->tmp_split_top > 0 && _mc->tmp_split[_mc->tmp_split_top - 1] == (mp));                           \
    _mc->tmp_split[--_mc->tmp_split_top] = nullptr;                                                                    \
  } while (0)
#else
#define CURSOR_TRACING_TMPPAGE_PUSH(mc, mp) ((void)(mc), (void)(mp))
#define CURSOR_TRACING_TMPPAGE_POP(mc, mp) ((void)(mc), (void)(mp))
#endif /* MDBX_DEBUG_SPILLING */

#if MDBX_DEBUG_SEARCH_BRANCHLESS
  unsigned search_step_counter;
#define MDBX_CURSOR_STC_INC(cursor)                                                                                    \
  do                                                                                                                   \
    ((MDBX_cursor *)(cursor))->search_step_counter += 1;                                                               \
  while (0)
#define MDBX_CURSOR_STC_GET(cursor) ((cursor)->search_step_counter)
#else
#define MDBX_CURSOR_STC_INC(cursor) __noop
#define MDBX_CURSOR_STC_GET(cursor) (0)
#endif /* MDBX_DEBUG_SEARCH_BRANCHLESS */
};

struct inner_cursor {
  MDBX_cursor cursor;
  tree_t nested_tree;
};

struct cursor_couple {
  MDBX_cursor outer;
  void *userctx; /* User-settable context */
  subcur_t inner;
};

enum env_flags {
  /* Failed to update the meta page. Probably an I/O error. */
  ENV_FATAL_ERROR = INT32_MIN /* 0x80000000 */,
  /* Some fields are initialized. */
  ENV_ACTIVE = UINT32_C(0x20000000),
  /* me_txkey is set */
  ENV_TXKEY = UINT32_C(0x10000000),
  /* Legacy MDBX_MAPASYNC (prior v0.9) */
  DEPRECATED_MAPASYNC = UINT32_C(0x100000),
  /* Legacy MDBX_COALESCE (prior v0.12) */
  DEPRECATED_COALESCE = UINT32_C(0x2000000),
  ENV_INTERNAL_FLAGS = ENV_FATAL_ERROR | ENV_ACTIVE | ENV_TXKEY,
  /* Only a subset of the mdbx_env flags can be changed
   * at runtime. Changing other flags requires closing the
   * environment and re-opening it with the new flags. */
  ENV_CHANGEABLE_FLAGS = MDBX_SAFE_NOSYNC | MDBX_NOMETASYNC | DEPRECATED_MAPASYNC | MDBX_NOMEMINIT |
                         DEPRECATED_COALESCE | MDBX_PAGEPERTURB | MDBX_ACCEDE | MDBX_VALIDATION,
  ENV_CHANGELESS_FLAGS = MDBX_NOSUBDIR | MDBX_RDONLY | MDBX_WRITEMAP | MDBX_NOSTICKYTHREADS | MDBX_NORDAHEAD |
                         MDBX_LIFORECLAIM | MDBX_EXCLUSIVE,
  ENV_USABLE_FLAGS = ENV_CHANGEABLE_FLAGS | ENV_CHANGELESS_FLAGS,
  /* A flag for checking any non-synchronous mode. The MDBX_SAFE_NOSYNC bit is sufficient here,
   * since it is included in MDBX_UTTERLY_NOSYNC. */
  ENV_UNSYNC = MDBX_SAFE_NOSYNC,
  /* The (non-)durability mode flags recorded in lck->envmode. */
  ENV_DURABILITY_FLAGS = MDBX_SAFE_NOSYNC | MDBX_UTTERLY_NOSYNC | MDBX_NOMETASYNC,
  /* The mode flags recorded in lck->envmode by the first process
   * that opened the database for writing. */
  ENV_MODE_FLAGS = ENV_DURABILITY_FLAGS | MDBX_LIFORECLAIM | MDBX_NORDAHEAD | MDBX_RDONLY | MDBX_WRITEMAP
};

/* The database environment. */
struct MDBX_env {
  /* ----------------------------------------------------- mostly static part */
  mdbx_atomic_uint32_t signature;
  uint32_t flags;
  unsigned ps;          /* DB page size, initialized from me_os_psize */
  osal_mmap_t dxb_mmap; /* The main data file */
#define lazy_fd dxb_mmap.fd
  mdbx_filehandle_t dsync_fd, fd4meta;
  /* The read-write ALIAS view of the datafile's meta-pages region: a second mapping/view of
   * the same file, through which the commit without MDBX_WRITEMAP writes the metas with
   * direct ordered stores. Exists only under the MDBX_META_RW_ALIAS build option (on by
   * default; the option-off build runs the master's two-write pwrite protocol), i.e. the
   * zero scrambled value below is the regular state of every option-off build. Only the
   * XOR-scrambled base is ever stored and the decoded pointer exists only as a LOCAL of the
   * commit-path and lifecycle functions - see the meta-rw-alias lemma of
   * docs/engineering/libmdbx-invariants/verification-catalog.md. */
  struct {
    /* Only the XOR-scrambled base is ever stored (`base ^ secret`), never the decoded
     * pointer (see the comment above). */
    uintptr_t scrambled;
    /* the XOR-partner of the scrambled base, minted by meta_rw_secret_mint() */
    uintptr_t secret;
    /* the alias view's ACTUAL mapped length: the requested NUM_METAS-pages span clamped to the
     * file/section sizes (a view may not exceed a section on Windows), used for every unmap,
     * guard-span arithmetic and range assert - the clamp is decided once at the open and
     * re-checked by every re-place, both in meta_rw_view_bytes(), and this field is its
     * storage */
    size_t length;
    /* the pre-held slot's whole reservation, when the alias view was placed into it (0 = a
     * candidate/plain placement): the POSIX unmap frees the whole reservation, the Windows one
     * released it before the view was placed - either way the range is freed exactly once */
    size_t slot_span;
    /* whether the alias view was placed inside a guarded span (MDBX_META_RW_GUARD) - the
     * destroy path must free what was actually placed, also for the unguarded fallback */
    bool guarded;
  } meta_rw;
#if IS_WINDOWS
  HANDLE dxb_lock_event;
  HANDLE lck_lock_event;
#endif                  /* Windows */
  osal_mmap_t lck_mmap; /* The lock file */
  lck_t *lck;
  /* This environment's copy of the lock region's wipe-guard (lck_t::wipe_guard,
   * src/layout-lck.h; the lemma `@anchor:lck-region-wipe-guard` of
   * docs/engineering/libmdbx-invariants/lemma-lck-region-wipe-guard.md): minted by the exclusive seize of
   * this environment (src/lck.c), adopted from the region at a cooperative
   * attach, and compared against the region where a reader-table scan runs
   * (mdbx_reader_list(), src/api-extra.c) - a mismatch means the region was
   * initialized again while this environment's scan was in flight, the state
   * of issue https://github.com/Mithril-mine/libmdbx-devel/issues/1117.
   * Zero until the lck is set up, which the lck-less modes keep forever. */
  uint64_t lck_wipe_guard;
  /* The cached identities of the opened files: used by the
   * neighbors-check in lck_setup(), which requires no opening of the lck-file. */
  osal_fileid_t lck_fileid, dxb_fileid;
  /*> dist-cutoff-begin */
  /* The busy-ladders' fault injection armed by the testing API alone
   * (tests/api.{h,c}, mdbx_tst_lck_inject_probe_err()/mdbx_tst_lck_inject_wait_err()):
   * the next probes and waits of the FUTEX flavor's cold acquisition
   * (src/lck-futex.c) answer the armed error. Zero left when unarmed - an
   * acquire load and an untaken branch on that cold path alone (the probe's
   * site sits behind the shared check the probe itself needs), no
   * preprocessor gate, inert unless called
   * (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`). */
  struct {
    mdbx_atomic_uint32_t probe_left, wait_left; /* the remaining injected answers */
    int probe_err, wait_err;
  } tst_lck_inject;
  /*< dist-cutoff-end */
  /*> dist-cutoff-begin */
  /* The dbi registry's hold injectors armed by the testing API alone
   * (tests/api.{h,c}, mdbx_tst_dbi_fill_hold_arm()/mdbx_tst_dbi_rebind_hold_arm()):
   * the next shared-slot fill (tbl_setup_ifneed_shared(), src/table.c) and the
   * next dbi_rebind() (src/dbi.c) freeze at their armed windows - the fill right
   * after its baseline sequence read, the rebind right after its poison-window
   * bump - report themselves by the hit words and spin until the release words,
   * so a regression unit lands the other actor's complete run inside the held
   * window (the fill-vs-rebind interleave of the issue
   * https://github.com/Mithril-mine/libmdbx-devel/issues/1094, the lck hooks
   * precedent of first-open-choice-race-gh0891). Zero armed words when unarmed -
   * one relaxed load and an untaken branch on these cold paths alone, inert
   * unless called (tests/AGENTS.md, `@anchor:tests-agents-md-testing-api`).
   * A debug instrument (the TST_RDT_JOURNAL tier discipline): compiled only at
   * MDBX_DEBUG > 0 - at MDBX_DEBUG < 1 no state in the structure, no traces in
   * the executable code. The env is calloc'd (src/api-env.c), the zeroed state
   * is the unarmed one. */
#if MDBX_DEBUG > 0
  struct {
    mdbx_atomic_uint32_t fill_armed, fill_hit, fill_release;
    mdbx_atomic_uint32_t rebind_armed, rebind_hit, rebind_release;
  } tst_dbi_hold;
#endif /* MDBX_DEBUG > 0 */
  /*< dist-cutoff-end */

  uint16_t leaf_nodemax;   /* max size of a leaf-node */
  uint16_t branch_nodemax; /* max size of a branch-node */
  uint16_t subpage_limit;
  uint16_t subpage_room_threshold;
  uint16_t subpage_reserve_prereq;
  uint16_t subpage_reserve_limit;
  atomic_pgno_t mlocked_pgno;
  uint8_t ps2ln;              /* log2 of DB page size */
  int8_t stuck_meta;          /* recovery-only: target meta page or less that zero */
  uint16_t merge_threshold;   /* pages emptier than this are candidates for merging */
  unsigned max_readers;       /* size of the reader table */
  MDBX_dbi max_dbi;           /* size of the DB table */
  mdbx_pid_t pid;             /* process ID of this env */
  osal_thread_key_t me_txkey; /* thread-key for readers */
  struct {                    /* path to the DB files */
    pathchar_t *lck, *dxb, *specified;
    void *buffer;
  } pathname;
  void *page_auxbuf;              /* scratch area for DUPSORT put() */
  MDBX_txn *basal_txn;            /* preallocated write transaction */
  uint32_t wrt_serial;            /* osal_thread_serial() of the one who has taken the write lock */
  kvx_t *kvs;                     /* array of auxiliary key-value properties */
  uint8_t *__restrict dbs_flags;  /* array of flags from tree_t.flags */
  mdbx_atomic_uint32_t *dbi_seqs; /* array of dbi sequence numbers */
  unsigned maxgc_large1page;      /* Number of pgno_t fit in a single large page */
  unsigned maxgc_per_branch;
  mdbx_pid_t registered_livepid; /* have liveness lock (process working with DB) */
  void *userctx;                 /* User-settable context */
  MDBX_hsr_func hsr_callback;    /* Callback for kicking laggard readers */
  size_t madv_threshold;

  struct {
    unsigned dp_reserve_limit;
    unsigned rp_augment_limit;
    unsigned dp_limit;
    unsigned dp_initial;
    uint64_t gc_time_limit;
    uint8_t dp_loose_limit;
    uint8_t spill_max_denominator;
    uint8_t spill_min_denominator;
    uint8_t spill_parent4child_denominator;
    uint16_t merge_threshold_dot16;
    uint16_t split_reserve_dot16;
    /* Minimal period between attempts to shrink the datafile, in monotonic
     * units (see osal_monotime()); zero means no throttling. Affects the
     * current process only. */
    uint64_t shrink_retry_period;
#if !IS_WINDOWS
    unsigned writethrough_threshold;
#endif /* Windows */
    bool prefault_write;
    bool prefer_waf_insteadof_balance; /* Strive to minimize WAF instead of
                                          balancing pages fullment */
    /* MDBX_opt_release_cache_on_close: advise the OS to drop the data file's
     * clean cached pages at the durable last-user close. */
    bool release_cache_on_close;
    bool need_dp_limit_adjust;
    struct {
      uint16_t limit;
      uint16_t room_threshold;
      uint16_t reserve_prereq;
      uint16_t reserve_limit;
    } subpage;

    union {
      unsigned all;
      /* tracks options with non-auto values but tuned by user */
      struct {
        unsigned dp_limit : 1;
        unsigned rp_augment_limit : 1;
        unsigned prefault_write : 1;
      } non_auto;
    } flags;
  } options;

  /* struct geo_in_bytes used for accepting db-geo params from user for the new
   * database creation, i.e. when mdbx_env_set_geometry() was called before
   * mdbx_env_open(). */
  struct {
    size_t lower;  /* minimal size of datafile */
    size_t upper;  /* maximal size of datafile */
    size_t now;    /* current size of datafile */
    size_t grow;   /* step to grow datafile */
    size_t shrink; /* threshold to shrink datafile */
  } geo_in_bytes;

#if MDBX_LOCKING == MDBX_LOCKING_SYSV
  struct {
    int semid;
    mdbx_ftok_t ft;
  } me_sysv_ipc;
#elif MDBX_LOCKING == MDBX_LOCKING_POSIX2001
  /* Where the owner of a lock was found the last time: its process is asked
   * first (src/osal/posix/osal-ipclock.c). */
  mdbx_atomic_uint32_t ipclock_owner_pid;
#endif /* MDBX_LOCKING */
  bool incore;

#if MDBX_ENABLE_DBI_LOCKFREE
  defer_free_item_t *defer_free;
#endif /* MDBX_ENABLE_DBI_LOCKFREE */

  /* -------------------------------------------------------------- debugging */

#ifdef ENABLE_MEMCHECK
  int valgrind_handle;
#endif
#if defined(ENABLE_MEMCHECK) || defined(__SANITIZE_ADDRESS__)
  pgno_t poison_edge;
#endif /* ENABLE_MEMCHECK || __SANITIZE_ADDRESS__ */

#if MDBX_DEBUG_SPILLING == 2
  size_t debug_dirtied_est, debug_dirtied_act;
#endif /* MDBX_DEBUG_SPILLING */

  /* --------------------------------------------------- mostly volatile part */

  MDBX_txn *txn; /* current write transaction */
  struct {
    txnid_t detent;
  } gc;
  osal_fastmutex_t dbi_lock;
  unsigned n_dbi; /* number of DBs opened */

  unsigned shadow_reserve_len;
  page_t *__restrict shadow_reserve; /* list of malloc'ed blocks for re-use */

  osal_ioring_t ioring;

#if IS_WINDOWS
  /* Monotonic timestamp of the last datafile-shrink attempt, for the
   * per-process throttling of shrink-through-un-map. Kept here
   * (a per-process field) rather than in the shared lck_t, so no lock-file
   * format/version change is required. */
  uint64_t shrink_last_attempt;
  osal_srwlock_t remap_lock;
  /* Leaf lock serializing concurrent resizers. remap_lock is now
   * taken shared for a plain grow, so two growers (a read txn noticing the file
   * grew by another process, and the writer growing it) could otherwise mutate
   * env->dxb_mmap and call NtExtendSection() concurrently. This mutex makes
   * grow-vs-grow and grow-vs-shrink mutually exclusive without blocking
   * readers, which only ever hold remap_lock shared. Always acquired BEFORE
   * remap_lock and released AFTER it, and never held across a blocking wait on
   * remap_lock, so it stays a leaf (no deadlock cycle). */
  osal_fastmutex_t resize_mutex;
  /* Workaround for LockFileEx and WriteFile multithread bug */
  CRITICAL_SECTION lck_event_cs;
  CRITICAL_SECTION dxb_event_cs;
  char *pathname_char; /* cache of multi-byte representation of pathname
                             to the DB files */
#else
  osal_fastmutex_t remap_lock;
#endif

  /* ------------------------------------------------- stub for lck-less mode */
  mdbx_atomic_uint64_t lckless_placeholder[(sizeof(lck_t) + MDBX_CACHELINE_SIZE - 1) / sizeof(mdbx_atomic_uint64_t)];
};

/*----------------------------------------------------------------------------*/

/* pseudo-error code, not exposed outside libmdbx */
#define MDBX_NO_ROOT (MDBX_LAST_ADDED_ERRCODE + 33)

/* Number of slots in the reader table.
 * This value was chosen somewhat arbitrarily. The 61 is a prime number,
 * and such readers plus a couple mutexes fit into single 4KB page.
 * Applications should set the table size using mdbx_env_set_maxreaders(). */
#define DEFAULT_READERS 61

enum db_flags {
  DB_PERSISTENT_FLAGS =
      MDBX_REVERSEKEY | MDBX_DUPSORT | MDBX_INTEGERKEY | MDBX_DUPFIXED | MDBX_INTEGERDUP | MDBX_REVERSEDUP,

  /* mdbx_dbi_open() flags */
  DB_USABLE_FLAGS = DB_PERSISTENT_FLAGS | MDBX_CREATE | MDBX_DB_ACCEDE,

  DB_VALID = 0x80u /* DB handle is valid, for dbs_flags */,
  DB_POISON = 0x7fu /* update pending */,
  DB_INTERNAL_FLAGS = DB_VALID
};

#if !defined(__cplusplus) || MDBX_CONSTEXPR_ENUM_FLAGS_OPERATIONS
MDBX_MAYBE_UNUSED static void static_checks(void) {
  STATIC_ASSERT(MDBX_WORDBITS == sizeof(void *) * CHAR_BIT);
  STATIC_ASSERT(UINT64_C(0x80000000) == (uint32_t)ENV_FATAL_ERROR);
  STATIC_ASSERT_MSG(INT16_MAX - CORE_DBS == MDBX_MAX_DBI, "Oops, MDBX_MAX_DBI or CORE_DBS?");
  STATIC_ASSERT_MSG((unsigned)(MDBX_DB_ACCEDE | MDBX_CREATE) ==
                        ((DB_USABLE_FLAGS | DB_INTERNAL_FLAGS) & (ENV_USABLE_FLAGS | ENV_INTERNAL_FLAGS)),
                    "Oops, some flags overlapped or wrong");
  STATIC_ASSERT_MSG((DB_INTERNAL_FLAGS & DB_USABLE_FLAGS) == 0, "Oops, some flags overlapped or wrong");
  STATIC_ASSERT_MSG((DB_PERSISTENT_FLAGS & ~DB_USABLE_FLAGS) == 0, "Oops, some flags overlapped or wrong");
  STATIC_ASSERT(DB_PERSISTENT_FLAGS <= UINT8_MAX);
  STATIC_ASSERT_MSG((ENV_INTERNAL_FLAGS & ENV_USABLE_FLAGS) == 0, "Oops, some flags overlapped or wrong");

  STATIC_ASSERT_MSG((txn_state_flags & (txn_rw_begin_flags | txn_ro_begin_flags)) == 0,
                    "Oops, some txn flags overlapped or wrong");
  /* The mresize request bits travel within the txn-flags space and are mixed with the env-flags when passed to
   * dxb_resize()/osal_mresize(), so any overlap would corrupt one flags-domain through another (historically
   * txn_unmap_allowed collided with MDBX_ACCEDE this way). The explicit (unsigned) casts keep MSVC happy with
   * the mixed signed/unsigned enum arithmetics. */
  STATIC_ASSERT_MSG(
      ((unsigned)txn_mresize_flags &
       (unsigned)(txn_state_flags | txn_rw_begin_flags | txn_ro_begin_flags | txn_ro_nested | txn_may_have_cursors |
                  txn_nipped | txn_parked | MDBX_TXN_AUTOUNPARK | MDBX_TXN_OUSTED | MDBX_TXN_TRY)) == 0,
      "Oops, the mresize request bits overlap another txn-flags domain");
  STATIC_ASSERT_MSG(((unsigned)txn_mresize_flags &
                     (unsigned)(MDBX_RDONLY | MDBX_WRITEMAP | MDBX_UTTERLY_NOSYNC | MDBX_NOSTICKYTHREADS)) == 0,
                    "Oops, the mresize request bits overlap the env-flags mixed into mresize_flags");

  STATIC_ASSERT(sizeof(reader_slot_t) == 32);
#if MDBX_LOCKING > 0
  STATIC_ASSERT(offsetof(lck_t, wrt_lock) % MDBX_CACHELINE_SIZE == 0);
  STATIC_ASSERT(offsetof(lck_t, rdt_lock) % MDBX_CACHELINE_SIZE == 0);
#else
  STATIC_ASSERT(offsetof(lck_t, cached_oldest_txnid) % MDBX_CACHELINE_SIZE == 0);
  STATIC_ASSERT(offsetof(lck_t, rdt_length) % MDBX_CACHELINE_SIZE == 0);
#endif /* MDBX_LOCKING */
#if FLEXIBLE_ARRAY_MEMBERS
  STATIC_ASSERT(offsetof(lck_t, rdt) % MDBX_CACHELINE_SIZE == 0);
#endif /* FLEXIBLE_ARRAY_MEMBERS */

#if FLEXIBLE_ARRAY_MEMBERS
  STATIC_ASSERT(NODESIZE == offsetof(node_t, payload));
  STATIC_ASSERT(PAGEHDRSZ == offsetof(page_t, entries));
#endif /* FLEXIBLE_ARRAY_MEMBERS */
  STATIC_ASSERT(sizeof(clc_t) == 7 * sizeof(void *));
  STATIC_ASSERT(sizeof(kvx_t) == 16 * sizeof(void *));

#define KVX_SIZE_LN2 (MDBX_WORDBITS_LN2 + 1)
  STATIC_ASSERT(sizeof(kvx_t) == (1u << KVX_SIZE_LN2));
}
#endif /* Disabled for MSVC 19.0 (VisualStudio 2015) */

#ifndef __cplusplus

/* The shared-slot search methods are stored as relaxed-atomic pointer-width
 * values and cast back at dispatch (see the benign-race invariant at
 * struct clc above). The function-to-integer cast is implementation-defined
 * but standard-legal (C11 6.3.2.3p6); the ISO-forbidden function-to-object
 * conversion is not taken. */
static inline MDBX_search_branch clc_get_search_branch(const volatile clc_t *clc) {
  return (MDBX_search_branch)atomic_load_uintptr(&clc->search_branch, mo_Relaxed);
}
static inline void clc_set_search_branch(volatile clc_t *clc, MDBX_search_branch fn) {
  atomic_store_uintptr(&clc->search_branch, (uintptr_t)fn, mo_Relaxed);
}
static inline MDBX_search_foliage clc_get_search_foliage(const volatile clc_t *clc) {
  return (MDBX_search_foliage)atomic_load_uintptr(&clc->search_foliage, mo_Relaxed);
}
static inline void clc_set_search_foliage(volatile clc_t *clc, MDBX_search_foliage fn) {
  atomic_store_uintptr(&clc->search_foliage, (uintptr_t)fn, mo_Relaxed);
}

#include "proto.h"

#include "comparators.h"

#include "node.h"

#include "dbi.h"

#include "cogs.h"

#include "cursor.h"

#include "dpl.h"

#include "dml.h"

#include "gc.h"

#include "lck.h"

#include "meta.h"

#include "page-iov.h"

#include "spill.h"

#include "page-ops.h"

#include "rthc.h"

#include "walk.h"

#include "chk-internal.h"

#include "sort.h"

/* cursor.c parts (cursor-setup.c / cursor-nav.c / cursor-mut.c / cursor-seek.c), assembled by the cursor.c umbrella. */
MDBX_INTERNAL int __must_check_result unexpected_dupsort(MDBX_cursor *mc);
MDBX_INTERNAL cdr_t cursor_forward_at(MDBX_cursor *iter, size_t amount, int level);
MDBX_INTERNAL cdr_t cursor_backward_at(MDBX_cursor *iter, size_t amount, int level);

/* The reader-table occupancy counter lives in the externally-writable lock
 * mapping, so a too-large value from a corrupt or hostile lock file must never
 * be used as a loop/allocation bound over the fixed-size rdt[] array. Clamp it
 * to the table capacity (max_readers) at every read site. */
static inline size_t rdt_count(const MDBX_env *env, const lck_t *lck) {
  const size_t n = atomic_load32(&lck->rdt_length, mo_AcquireRelease);
  return (n < env->max_readers) ? n : env->max_readers;
}

/* The place of the mdbx_thread_t of a reader: the array of them follows the whole table. */
static inline mdbx_atomic_uint64_t *rdt_thread(const MDBX_env *env, const reader_slot_t *slot) {
  lck_t *const lck = env->lck_mmap.lck;
  return (mdbx_atomic_uint64_t *)(lck->rdt + env->max_readers) + (slot - lck->rdt);
}

/* It changes together with the owner of the slot, by a release-store between those of the tid and of the pid. To get it
 * of the same thread as the tid, read the tid, the pid, then this, and the tid again: the lemma
 * `@anchor:thread-identity` (docs/engineering/libmdbx-invariants/lemma-thread-identity.md). */
static inline mdbx_thread_t rdt_thread_read(const MDBX_env *env, const reader_slot_t *slot) {
  return (mdbx_thread_t)(uintptr_t)atomic_load64(rdt_thread(env, slot), mo_AcquireRelease);
}

/* Decision point for a failed auxiliary (stub) page write, i.e. the writes that
 * store a placeholder rather than database data: scrubbing a freed page in
 * page_kill() and the best-effort prefault-write in page_alloc_finalize().
 * Such a failure never corrupts the database, but it is the only indication of
 * a failing media/filesystem on these paths, so it must not be dropped.
 *
 * TODO: This is a placeholder for the planned mechanism of user-supplied
 * callbacks that let the application code make decisions at chosen points.
 * Later it is expected to invoke a user callback receiving the very same
 * arguments (env, txn, pgno, bytes, errcode) and returning the final code:
 *   - MDBX_SUCCESS  => ignore the error and continue;
 *   - other code    => break the transaction and return that code;
 *   - MDBX_PANIC    => additionally mark env->flags with a fatal error.
 * For now there is no suitable callback infrastructure, so it just returns the
 * original error code unchanged (i.e. the caller surfaces it and breaks the
 * transaction). See https://github.com/Mithril-mine/libmdbx-devel/issues/203 */
static inline int stub_write_errdecide(const MDBX_env *env, const MDBX_txn *txn, pgno_t pgno, size_t bytes,
                                       int errcode) {
  (void)env;
  (void)txn;
  (void)pgno;
  (void)bytes;
  return errcode;
}

#endif /* !__cplusplus */

#ifdef _MSC_VER
#pragma warning(pop)
#endif /* MSVC */
